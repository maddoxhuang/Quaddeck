#pragma once

#include "Diagnostics.hpp"
#include "NvidiaVfx.hpp"
#include "VfxSurface.hpp"
#include "VideoSource.hpp"

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <thread>

namespace quaddeck {

// All presentation times are source times. The queue is expendable: it never
// owns a decoder surface, advances the media clock or satisfies a seek.
class VfxPipeline {
    static constexpr std::size_t depth = 10;
    struct Format {
        int width, height;
        bool rgb10, generate, clean;
        bool operator==(const Format&) const = default;
    };
    struct Image {
        VfxSurface surface;
        std::uint64_t serial{};
    };
    using Picture = std::shared_ptr<Image>;
    enum class Status { Loading, Ready, NoGeneration, NoDenoise, Failed };
    struct Stream {
        Format format;
        std::atomic<Status> status{Status::Loading};
        std::vector<Picture> inputs, outputs;
        explicit Stream(Format f) : format(f) {}
    };
    struct Job {
        Picture a, b, output;
        Status mode{};
        float phase{};
        std::int64_t tick{};
        std::atomic<bool> ready{};
    };
    using Task = std::shared_ptr<Job>;

    // CUDA and the model instances stay on a single worker. Adjacent pairs
    // share a source frame, so retain both processed endpoints, keyed by
    // globally unique decoder serial, even across multiple output phases.
    struct Engine {
        explicit Engine(std::recursive_mutex& mutex) : cuda(mutex) {}
        VfxCuda cuda;
        NvidiaVfx effects;
        struct Cached { std::uint64_t serial{}; void* pixels{}; };
        Cached first, second;
        void* scratch{};
        void* generated{};

        bool open(ID3D11Device* device, const std::filesystem::path& path, Stream& stream) {
            const auto f = stream.format;
            if (!cuda.open(path, device, f.width, f.height) ||
                !effects.open(path, cuda.ordinal(), f.width, f.height, f.rgb10, f.generate, f.clean))
                return false;
            first.pixels = cuda.allocate();
            if (effects.hasVfg()) {
                second.pixels = cuda.allocate();
                generated = cuda.allocate();
                if (!second.pixels || !generated) return false;
            }
            if (effects.hasDenoise()) scratch = cuda.allocate();
            if (!first.pixels || (effects.hasDenoise() && !scratch)) return false;
            updateStatus(stream);
            return true;
        }

        void updateStatus(Stream& stream) const {
            if (!effects.hasVfg() && !effects.hasDenoise()) stream.status = Status::Failed;
            else if (stream.format.generate && !effects.hasVfg()) stream.status = Status::NoGeneration;
            else if (stream.format.clean && !effects.hasDenoise()) stream.status = Status::NoDenoise;
            else stream.status = Status::Ready;
        }

        bool prepare(const Picture& image, Cached& slot) {
            if (slot.serial == image->serial) return true;
            slot.serial = 0;
            const bool clean = effects.hasDenoise();
            if (!image->surface.read(cuda, clean ? scratch : slot.pixels)) return false;
            if (clean && !effects.denoise(scratch, slot.pixels)) return false;
            slot.serial = image->serial;
            return true;
        }

        bool run(Job& job) {
            if (job.b && !effects.hasVfg()) return false;
            if (job.a->serial == second.serial) std::swap(first, second);
            if (!prepare(job.a, first)) return false;
            void* result = first.pixels;
            if (job.b) {
                if (!prepare(job.b, second) ||
                    !effects.generate(first.pixels, second.pixels, job.phase, generated)) return false;
                result = generated;
            }
            return job.output->surface.write(cuda, result);
        }
    };

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    std::recursive_mutex& deviceMutex_;
    std::filesystem::path directory_;
    VfxPacking packing_;
    std::shared_ptr<Stream> stream_;
    std::deque<Task> scheduled_;
    unsigned lateFrames_{};
    std::uint64_t video_{}, generation_{};
    int pane_{-1};
    double anchor_{}, rate_{}, lastTime_{};
    std::wstring note_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::shared_ptr<Stream> wanted_;
    std::deque<std::weak_ptr<Job>> pending_;
    bool stop_{};
    std::thread worker_;

    void work() {
        std::shared_ptr<Stream> active;
        std::unique_ptr<Engine> engine;
        for (;;) {
            Task task;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock, [&]{ return stop_ || wanted_ != active || !pending_.empty(); });
                if (stop_) return;
                if (wanted_ == active) {
                    task = pending_.front().lock();
                    pending_.pop_front();
                    if (!task) continue;
                } else {
                    active = wanted_;
                }
            }
            try {
                if (!task) {
                    engine.reset();
                    if (!active) continue;
                    engine = std::make_unique<Engine>(deviceMutex_);
                    if (!engine->open(device_.Get(), directory_, *active)) {
                        active->status = Status::Failed;
                        appendDiagnostic("NVIDIA VFX unavailable: " + engine->cuda.error() + " " + engine->effects.error());
                        engine.reset();
                    } else {
                        appendDiagnostic("NVIDIA VFX loaded: " + std::to_string(active->format.width) + "x" +
                            std::to_string(active->format.height) + (active->format.rgb10 ? " RGB10A2" : " BGRA8") +
                            (engine->effects.hasVfg() ? " VFG Medium 60 fps" : "") +
                            (engine->effects.hasDenoise() ? " Denoise Medium" : ""));
                    }
                } else if (engine && active->status == task->mode) {
                    if (engine->run(*task)) task->ready.store(true, std::memory_order_release);
                    else {
                        const auto old = active->status.load();
                        engine->updateStatus(*active);
                        if (old == active->status.load()) active->status = Status::Failed;
                        engine->first.serial = engine->second.serial = 0;
                        appendDiagnostic("NVIDIA VFX frame failed: " + engine->cuda.error() + " " + engine->effects.error());
                    }
                }
            } catch (...) {
                if (active) active->status = Status::Failed;
                engine.reset();
            }
        }
    }

    void flush() {
        scheduled_.clear();
        lateFrames_ = 0;
        std::scoped_lock lock(mutex_);
        pending_.clear();
    }

    void bind(std::shared_ptr<Stream> next) {
        flush();
        stream_ = std::move(next);
        pane_ = -1;
        {
            std::scoped_lock lock(mutex_);
            wanted_ = stream_;
        }
        cv_.notify_one();
    }

    Picture acquire(bool output) {
        auto& pool = output ? stream_->outputs : stream_->inputs;
        for (auto& p : pool) if (p.use_count() == 1) return p;
        // One job may still be on the GPU after it expires on the CPU.
        if (pool.size() >= depth + (output ? 1 : 3)) return {};
        auto image = std::make_shared<Image>();
        const auto f = stream_->format;
        if (!image->surface.create(device_.Get(), f.width, f.height, f.rgb10, output)) {
            stream_->status = Status::Failed;
            appendDiagnostic("NVIDIA VFX could not allocate D3D11 staging resources");
            return {};
        }
        pool.push_back(image);
        return image;
    }

    template<class Capture>
    Picture input(const HardwareVideoFrame& frame, Capture& capture) {
        for (auto& p : stream_->inputs) if (p->serial == frame.serial) return p;
        auto p = acquire(false);
        if (!p) return {};
        p->serial = 0;
        if (!capture(frame, p->surface, packing_)) return {};
        p->serial = frame.serial;
        return p;
    }

    template<class Capture>
    bool enqueue(Status mode, std::int64_t tick, const HardwareVideoFrame& a, const HardwareVideoFrame* b,
                 float phase, Capture& capture) {
        auto job = std::make_shared<Job>();
        job->mode = mode;
        job->tick = tick;
        job->phase = phase;
        job->a = input(a, capture);
        if (!job->a) return false;
        if (b) {
            job->b = input(*b, capture);
            if (!job->b) return false;
        }
        job->output = acquire(true);
        if (!job->output) return false;
        scheduled_.push_back(job);
        {
            std::scoped_lock lock(mutex_);
            while (!pending_.empty() && pending_.front().expired()) pending_.pop_front();
            pending_.push_back(job);
        }
        cv_.notify_one();
        return true;
    }

public:
    VfxPipeline(ID3D11Device* device, std::recursive_mutex& mutex) : device_(device), deviceMutex_(mutex) {
        std::wstring exe(32768, L'\0');
        const auto count = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
        if (count && count < exe.size()) {
            exe.resize(count);
            directory_ = std::filesystem::path(exe).parent_path() / L"nvvfx" / L"libs";
        }
        worker_ = std::thread([this] { work(); });
    }

    ~VfxPipeline() {
        {
            std::scoped_lock lock(mutex_);
            stop_ = true;
        }
        cv_.notify_one();
        worker_.join();
    }

    void idle() {
        if (stream_) bind(nullptr);
        note_ = L"NVIDIA effects waiting for a single video or Solo.";
    }

    void seeking() {
        if (pane_ >= 0) { flush(); pane_ = -1; }
        note_ = L"NVIDIA effects paused during seek.";
    }

    const std::wstring& note() const { return note_; }
    bool canPrefetch() const {
        return !stream_ || stream_->status.load() != Status::Failed;
    }

    template<class Capture>
    ID3D11ShaderResourceView* select(ID3D11DeviceContext* context, const VfxPlayback& play,
            const VideoEnhancementSettings& settings, const HardwareVideoFrame& current,
            int width, int height, DXGI_FORMAT format, RenderStats& stats, Capture capture) {
        const bool below60 = current.nominalFps > 0 ? current.nominalFps < 60.0 :
            (current.duration <= 0 || current.duration > 1.0 / 60.0 + 0.00001);
        const bool generate = settings.frameGeneration && below60;
        const Format f{width, height, format == DXGI_FORMAT_R10G10B10A2_UNORM, generate, settings.aiDenoise};
        if (!generate && !f.clean) {
            idle();
            note_ = L"VFG idle at 60 fps or above.";
            return nullptr;
        }
        if (!stream_ || stream_->format != f) bind(std::make_shared<Stream>(f));
        const auto status = stream_->status.load();
        if (status == Status::Loading) {
            note_ = L"Loading NVIDIA video effects...";
            return nullptr;
        }
        if (status == Status::Failed) {
            note_ = L"NVIDIA effects unavailable. Check the GPU and nvvfx runtime.";
            return nullptr;
        }
        const bool vfg = generate && play.playing && status != Status::NoGeneration;
        const bool clean = f.clean && status != Status::NoDenoise;
        if (!vfg && !clean) {
            if (pane_ >= 0) { flush(); pane_ = -1; }
            note_ = L"VFG paused.";
            return nullptr;
        }
        if (pane_ != play.pane || video_ != play.video || generation_ != current.seekGeneration ||
            play.seconds < lastTime_ - 0.003 || play.seconds > lastTime_ + 0.5 ||
            rate_ != play.rate || vfg != generating_ || clean != cleaning_) {
            flush();
            anchor_ = current.pts;
            pane_ = play.pane;
            video_ = play.video;
            generation_ = current.seekGeneration;
            rate_ = play.rate;
            generating_ = vfg;
            cleaning_ = clean;
        }
        lastTime_ = play.seconds;
        // The phase is measured on a 60 Hz grid, not by halving every pair.
        // E.g. at 24 fps this visits 0, .4, .8, .2, .6 over two intervals.
        const double step = play.rate / 60.0;
        // Match frameForTime's 3 ms tolerance so a tick coinciding with an
        // original picture never selects the preceding decoder frame.
        const auto tick = vfg ? static_cast<std::int64_t>(std::floor((play.seconds - anchor_ + 0.003) / step))
                              : static_cast<std::int64_t>(current.serial);
        while (!scheduled_.empty() && scheduled_.front()->tick < tick) scheduled_.pop_front();
        const auto& next = play.upcoming;
        const auto* left = &current;
        std::size_t n = 0;
        bool needResult = clean;
        for (std::int64_t offset = 0; offset < static_cast<std::int64_t>(depth); ++offset) {
            const HardwareVideoFrame* right = nullptr;
            std::int64_t key = tick + offset;
            float phase = 0;
            if (vfg) {
                const double instant = anchor_ + static_cast<double>(key) * step;
                constexpr double nearPts = 0.0006;
                while (n < next.size() && next[n]->pts <= instant + nearPts) left = next[n++].get();
                if (instant < left->pts - nearPts) continue;
                if (instant > left->pts + nearPts) {
                    if (n == next.size()) break;
                    right = next[n].get();
                    const double gap = right->pts - left->pts;
                    if (gap <= 0.0 || gap > std::max(0.125, left->duration * 2.5)) break;
                    phase = static_cast<float>((instant - left->pts) / gap);
                    if (offset == 0) needResult = true;
                } else if (!clean) continue;
            } else {
                if (offset != 0) {
                    if (n == next.size()) break;
                    left = next[n++].get();
                }
                key = static_cast<std::int64_t>(left->serial);
            }
            if (!scheduled_.empty() && scheduled_.back()->tick >= key) continue;
            if (!enqueue(status, key, *left, right, phase, capture)) break;
        }
        ID3D11ShaderResourceView* result = nullptr;
        if (!scheduled_.empty() && scheduled_.front()->tick == tick) {
            auto& job = scheduled_.front();
            if (job->ready.load(std::memory_order_acquire)) {
                lateFrames_ = 0;
                result = job->output->surface.present(context, packing_);
                if (!result) stream_->status = Status::Failed;
            } else if (play.playing && ++lateFrames_ >= 2 && scheduled_.size() >= 5) {
                // A worker just behind the clock could otherwise keep spending
                // every frame on an image that expires mid-inference. Give it
                // a short lead again. The display keeps using original frames.
                lateFrames_ = 0;
                for (int skipped = 0; skipped < 3 && !scheduled_.front()->ready.load(); ++skipped)
                    scheduled_.pop_front();
            }
        }
        if (status == Status::NoGeneration) note_ = L"VFG unavailable. AI Denoise only.";
        else if (status == Status::NoDenoise) note_ = L"AI Denoise unavailable. VFG only.";
        else if (vfg && clean) note_ = L"AI Denoise + VFG to 60 fps (10-frame buffer).";
        else if (vfg) note_ = L"VFG to 60 fps (10-frame buffer).";
        else note_ = L"AI Denoise only.";
        if (result && clean) ++stats.denoisedFrames;
        if (result && scheduled_.front()->b) ++stats.vfgFrames;
        if (needResult && !result) {
            ++stats.vfxMisses;
            note_ += L" Showing original frame.";
        }
        return result;
    }

private:
    bool generating_{}, cleaning_{};
};

}  // namespace quaddeck
