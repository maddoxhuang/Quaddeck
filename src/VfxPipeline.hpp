#pragma once

#include "Diagnostics.hpp"
#include "NvidiaVfx.hpp"
#include "VfxSurface.hpp"
#include "VideoSource.hpp"

#include <algorithm>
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
    using Format = NvidiaVfx::Format;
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
        explicit Engine(std::recursive_mutex& mutex) : cuda(mutex), output(mutex) {}
        VfxCuda cuda, output;
        NvidiaVfx effects;
        struct Cached { std::uint64_t serial{}; void* pixels{}; };
        Cached first, second;
        void* scratch{};
        void* generated{};
        void* scaled{};
        void* pq{};

        bool open(ID3D11Device* device, const std::filesystem::path& path, Stream& stream) {
            const auto f = stream.format;
            if (!cuda.open(path, device, f.width, f.height) ||
                !effects.open(path, cuda.ordinal(), f))
                return false;
            if (f.scale() && !output.open(path, device, f.outputWidth, f.outputHeight)) return false;
            if (f.scale() && !(scaled = output.allocate())) return false;
            if (f.hdr && !(pq = (f.scale() ? output : cuda).allocate())) return false;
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
            return effects.finish(result, scaled, pq) &&
                   job.output->surface.write(scaled ? output : cuda, result);
        }
    };

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    std::recursive_mutex& deviceMutex_;
    std::filesystem::path directory_;
    VfxPacking packing_;
    std::shared_ptr<Stream> stream_;
    std::deque<Task> scheduled_;
    Picture lastOutput_;
    double lastOutputTime_{};
    bool stalled_{};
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
                        appendDiagnostic("NVIDIA VFX unavailable: " + engine->cuda.error() + " " +
                                         engine->output.error() + " " + engine->effects.error());
                        engine.reset();
                    } else {
                        const auto& f = active->format;
                        appendDiagnostic("NVIDIA VFX loaded: " + std::to_string(f.width) + "x" +
                            std::to_string(f.height) + (engine->effects.hasDenoise() ? " Denoise Medium" : "") +
                            (engine->effects.hasVfg() ? " VFG Medium 60 fps" : "") +
                            (f.scale() ? " VSR Medium" : "") + (f.hdr ? " TrueHDR" : "") + " -> " +
                            std::to_string(f.outputWidth) + "x" + std::to_string(f.outputHeight));
                    }
                } else if (engine && active->status == task->mode) {
                    if (engine->run(*task)) task->ready.store(true, std::memory_order_release);
                    else {
                        const auto old = active->status.load();
                        engine->updateStatus(*active);
                        if (old == active->status.load()) active->status = Status::Failed;
                        engine->first.serial = engine->second.serial = 0;
                        appendDiagnostic("NVIDIA VFX frame failed: " + engine->cuda.error() + " " +
                                         engine->output.error() + " " + engine->effects.error());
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
        lastOutput_.reset();
        stalled_ = false;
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
        // One expired job can still be on the GPU, and the display may
        // retain the last completed output across a short gap.
        if (pool.size() >= depth + (output ? 2 : 3)) return {};
        auto image = std::make_shared<Image>();
        const auto f = stream_->format;
        if (!image->surface.create(device_.Get(), output ? f.outputWidth : f.width,
                output ? f.outputHeight : f.height, output ? f.output() : f.input, output)) {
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
        return !stream_ || (stream_->status.load() != Status::Failed && !stalled_);
    }

    template<class Capture>
    ID3D11ShaderResourceView* select(ID3D11DeviceContext* context, const VfxPlayback& play,
            const HardwareVideoFrame& current, Format f, RenderStats& stats, Capture capture) {
        const bool below60 = current.nominalFps > 0 ? current.nominalFps < 60.0 :
            (current.duration <= 0 || current.duration > 1.0 / 60.0 + 0.00001);
        f.generate = f.generate && below60;
        if (!f.generate && !f.clean) {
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
        const bool vfg = f.generate && play.playing && status != Status::NoGeneration;
        const bool clean = f.clean && status != Status::NoDenoise;
        if (!vfg && !clean && !f.scale() && !f.hdr) {
            if (pane_ >= 0) { flush(); pane_ = -1; }
            note_ = L"VFG paused.";
            return nullptr;
        }
        const bool sameTimeline = pane_ == play.pane && video_ == play.video &&
            generation_ == current.seekGeneration && play.seconds >= lastTime_ - 0.003 &&
            play.seconds <= lastTime_ + play.rate;
        if (!sameTimeline || rate_ != play.rate || vfg != generating_ || clean != cleaning_ ||
            playing_ != play.playing) {
            // Pause/resume changes the queue's time keys, not the picture's
            // colour space. Never carry an image across a seek or pane change.
            Picture held;
            if (sameTimeline && play.seconds - lastTime_ <= 0.1 * play.rate)
                held = std::move(lastOutput_);
            flush();
            lastOutput_ = std::move(held);
            anchor_ = current.pts;
            pane_ = play.pane;
            video_ = play.video;
            generation_ = current.seekGeneration;
            rate_ = play.rate;
            generating_ = vfg;
            cleaning_ = clean;
            playing_ = play.playing;
            lastOutputTime_ = play.seconds;
        }
        lastTime_ = play.seconds;
        if (stalled_) return nullptr;
        // The phase is measured on a 60 Hz grid, not by halving every pair.
        // E.g. at 24 fps this visits 0, .4, .8, .2, .6 over two intervals.
        const double step = play.rate / 60.0;
        // Match frameForTime's 3 ms tolerance so a tick coinciding with an
        // original picture never selects the preceding decoder frame.
        const auto tick = vfg ? static_cast<std::int64_t>(std::floor((play.seconds - anchor_ + 0.003) / step))
                              : static_cast<std::int64_t>(current.serial);
        // The clock keeps advancing even when inference takes more than a tick.
        // Keep the job in flight until it publishes a result. Discard queued
        // work that has expired and take the newest completed picture due now.
        Picture output;
        bool generated = false;
        for (auto it = scheduled_.begin(); it != scheduled_.end() && (*it)->tick < tick;) {
            if ((*it)->ready.load(std::memory_order_acquire)) {
                output = (*it)->output;
                generated = (*it)->b != nullptr;
            } else if (it->use_count() > 1) {
                ++it;
                continue;
            }
            it = scheduled_.erase(it);
        }
        // When inference is behind, spend the next two ticks on work that
        // can still meet its deadline. Keep completed pictures and the job
        // already running. A short source queue must always make progress.
        if (vfg && lastOutput_ && !scheduled_.empty() && scheduled_.back()->tick >= tick + 4 &&
            (scheduled_.front()->tick < tick || !scheduled_.front()->ready.load(std::memory_order_acquire))) {
            std::scoped_lock lock(mutex_);
            std::erase_if(scheduled_, [tick](const Task& task) {
                return task->tick < tick + 2 && task.use_count() == 1 &&
                    !task->ready.load(std::memory_order_acquire);
            });
        }
        const auto& next = play.upcoming;
        const auto* left = &current;
        std::size_t n = 0;
        for (std::int64_t offset = 0; offset < static_cast<std::int64_t>(depth); ++offset) {
            const HardwareVideoFrame* right = nullptr;
            std::int64_t key = tick + offset;
            float phase = 0;
            if (vfg) {
                const double instant = anchor_ + static_cast<double>(key) * step;
                constexpr double nearPts = 0.0006;
                while (n < next.size() && next[n]->pts <= instant + nearPts) left = next[n++].get();
                if (instant < left->pts - nearPts && offset != 0) continue;
                if (instant > left->pts + nearPts) {
                    if (n < next.size()) {
                        const double gap = next[n]->pts - left->pts;
                        if (gap > 0.0 && gap <= std::max(0.125, left->duration * 2.5)) {
                            right = next[n].get();
                            phase = static_cast<float>((instant - left->pts) / gap);
                        }
                    }
                    // No next endpoint yet. The current source picture must
                    // still get the same denoise, upscale and HDR treatment.
                    if (!right && offset != 0) break;
                }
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
        if (!scheduled_.empty() && scheduled_.front()->tick == tick &&
            scheduled_.front()->ready.load(std::memory_order_acquire)) {
            output = scheduled_.front()->output;
            generated = scheduled_.front()->b != nullptr;
        }
        if (output) {
            if (output == lastOutput_) generated = false;
            lastOutput_ = output;
            lastOutputTime_ = play.seconds;
        } else if (play.playing && play.seconds - lastOutputTime_ > play.rate) {
            // A full second without a result is a stall, not an occasional
            // late tick. Resume only on a new timeline or settings change.
            flush();
            stalled_ = true;
            note_ = L"NVIDIA effects stalled. Playback continues without VFX until a seek or restart.";
            ++stats.vfxMisses;
            return nullptr;
        } else {
            output = lastOutput_;
        }
        auto* result = output ? output->surface.present(context, packing_) : nullptr;
        if (output && !result) stream_->status = Status::Failed;
        if (status == Status::NoGeneration) note_ = L"VFG unavailable. AI Denoise only.";
        else if (status == Status::NoDenoise) note_ = L"AI Denoise unavailable. VFG only.";
        else if (vfg && clean) note_ = L"AI Denoise + VFG to 60 fps (10-frame buffer).";
        else if (vfg) note_ = L"VFG to 60 fps (10-frame buffer).";
        else if (clean) note_ = L"AI Denoise only.";
        else note_ = L"VFG paused.";
        if (result && clean) ++stats.denoisedFrames;
        if (result && generated) ++stats.vfgFrames;
        if (!result) {
            ++stats.vfxMisses;
            note_ = L"Buffering NVIDIA video effects...";
        } else {
            if (f.scale()) note_ += L" VSR Medium.";
            if (f.hdr) note_ += L" TrueHDR.";
        }
        return result;
    }

private:
    bool generating_{}, cleaning_{}, playing_{};
};

}  // namespace quaddeck
