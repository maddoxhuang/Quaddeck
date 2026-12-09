#include "SeekThumbnails.hpp"

#include "ColorConversion.hpp"
#include "Core.hpp"
#include "MediaInput.hpp"
#include "TextEncoding.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <exception>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libswscale/swscale.h>
}

namespace quaddeck {

struct SeekThumbnailer::Shared {
    std::string path;
    std::string headers;
    std::chrono::milliseconds idle{kIdle};

    std::mutex mutex;
    std::condition_variable wake;
    bool stopping{};
    // A request has been made, and one is waiting to be served.
    bool asked{};
    bool pending{};
    double seconds{};
    int width{};
    int turns{};
    std::shared_ptr<const SeekThumbnail> latest;

    // Read by FFmpeg's interrupt callback and by the window thread, without
    // the lock.
    std::atomic<bool> stop{};
    std::atomic<bool> failed{};
};

namespace {

// A file and a decoder of keyframes, open while requests come.
class KeyframeReader {
public:
    explicit KeyframeReader(SeekThumbnailer::Shared& shared) : shared_(shared) {}
    KeyframeReader(const KeyframeReader&) = delete;
    KeyframeReader& operator=(const KeyframeReader&) = delete;
    ~KeyframeReader() { close(); }

    bool isOpen() const { return format_ != nullptr; }

    bool open() {
        close();
        format_ = avformat_alloc_context();
        if (!format_) return false;
        format_->interrupt_callback.callback = &KeyframeReader::interrupted;
        format_->interrupt_callback.opaque = &shared_;
        if (openMediaInput(&format_, shared_.path, shared_.headers) < 0) {
            // avformat_open_input frees what it was given when it fails;
            // a request refused before it is left to free here.
            if (format_) avformat_free_context(format_);
            format_ = nullptr;
            return false;
        }
        if (avformat_find_stream_info(format_, nullptr) < 0) return fail();
        stream_ = av_find_best_stream(format_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (stream_ < 0) return fail();
        for (unsigned index = 0; index < format_->nb_streams; ++index) {
            if (static_cast<int>(index) != stream_) format_->streams[index]->discard = AVDISCARD_ALL;
        }
        const AVStream* stream = format_->streams[stream_];
        const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
        if (!decoder) return fail();
        codec_ = avcodec_alloc_context3(decoder);
        if (!codec_ || avcodec_parameters_to_context(codec_, stream->codecpar) < 0) return fail();
        codec_->pkt_timebase = stream->time_base;
        // Keyframes alone, without the loop filter, on two slice threads:
        // nothing a picture this small shows is lost, and frame threads
        // would hold the one frame back.
        codec_->skip_frame = AVDISCARD_NONKEY;
        codec_->skip_loop_filter = AVDISCARD_ALL;
        codec_->flags2 |= AV_CODEC_FLAG2_FAST;
        codec_->thread_type = FF_THREAD_SLICE;
        codec_->thread_count = 2;
        if (avcodec_open2(codec_, decoder, nullptr) < 0) return fail();
        packet_ = av_packet_alloc();
        frame_ = av_frame_alloc();
        if (!packet_ || !frame_) return fail();
        startPts_ = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
        timeBase_ = av_q2d(stream->time_base);
        return true;
    }

    void close() {
        cache_.clear();
        sws_freeContext(sws_);
        sws_ = nullptr;
        av_frame_free(&frame_);
        av_packet_free(&packet_);
        avcodec_free_context(&codec_);
        if (format_) avformat_close_input(&format_);
        format_ = nullptr;
        stream_ = -1;
    }

    std::shared_ptr<const SeekThumbnail> keyframeAt(double seconds, int width, int turns) {
        if (!isOpen()) return nullptr;
        seconds = std::max(0.0, seconds);
        // A keyframe already decoded whose requests reach this far: the
        // pointer is still within its group.
        for (auto& kept : cache_) {
            if (kept.width == width && kept.turns == turns && kept.picture->at <= seconds && seconds <= kept.reach) {
                return kept.picture;
            }
        }
        const AVStream* stream = format_->streams[stream_];
        const std::int64_t target = streamTimestampForSeconds(seconds, startPts_, stream->time_base.num,
                                                              stream->time_base.den);
        if (av_seek_frame(format_, stream_, target, AVSEEK_FLAG_BACKWARD) < 0 &&
            avformat_seek_file(format_, stream_, std::numeric_limits<std::int64_t>::min(), target, target, 0) < 0) {
            return nullptr;
        }
        avcodec_flush_buffers(codec_);
        // The first keyframe from there, sent alone and drained: one packet
        // decoded, nothing held back for the frames after it.
        for (int read = 0; read < kPacketsToKeyframe; ++read) {
            if (shared_.stop) return nullptr;
            if (av_read_frame(format_, packet_) < 0) return nullptr;
            if (packet_->stream_index != stream_ || !(packet_->flags & AV_PKT_FLAG_KEY)) {
                av_packet_unref(packet_);
                continue;
            }
            const std::int64_t packetPts = packet_->pts != AV_NOPTS_VALUE ? packet_->pts : packet_->dts;
            // Seen before, by a request further back in its group: its
            // picture again, no decode.
            for (auto& kept : cache_) {
                if (packetPts != AV_NOPTS_VALUE && kept.pts == packetPts && kept.width == width && kept.turns == turns) {
                    av_packet_unref(packet_);
                    kept.reach = std::max(kept.reach, seconds);
                    return kept.picture;
                }
            }
            const int sent = avcodec_send_packet(codec_, packet_);
            av_packet_unref(packet_);
            if (sent < 0) return nullptr;
            int received = avcodec_receive_frame(codec_, frame_);
            if (received == AVERROR(EAGAIN)) {
                avcodec_send_packet(codec_, nullptr);
                received = avcodec_receive_frame(codec_, frame_);
            }
            if (received < 0) return nullptr;
            auto picture = convert(seconds, width, turns, packetPts);
            av_frame_unref(frame_);
            if (!picture) return nullptr;
            cache_.push_back({packetPts, width, turns, seconds, picture});
            if (cache_.size() > kKeptKeyframes) cache_.pop_front();
            return picture;
        }
        return nullptr;
    }

private:
    static constexpr int kPacketsToKeyframe = 2000;
    static constexpr std::size_t kKeptKeyframes = 24;

    struct Kept {
        std::int64_t pts{};
        int width{};
        int turns{};
        // The furthest request it has answered.
        double reach{};
        std::shared_ptr<const SeekThumbnail> picture;
    };

    static int interrupted(void* opaque) {
        return static_cast<SeekThumbnailer::Shared*>(opaque)->stop.load() ? 1 : 0;
    }

    bool fail() {
        close();
        return false;
    }

    std::shared_ptr<const SeekThumbnail> convert(double requested, int width, int turns, std::int64_t packetPts) {
        AVFrame& frame = *frame_;
        if (frame.width <= 0 || frame.height <= 0) return nullptr;
        AVStream* stream = format_->streams[stream_];
        // What the bitstream leaves unsaid of its colours, the container
        // says, as for the source playing it.
        inheritContainerColor(frame, stream->codecpar->color_trc, stream->codecpar->color_primaries,
                              stream->codecpar->color_space);
        const AVRational sampleAspect = av_guess_sample_aspect_ratio(format_, stream, &frame);
        const float pixelAspect = sampleAspect.num > 0 && sampleAspect.den > 0
            ? static_cast<float>(av_q2d(sampleAspect)) : 1.0F;
        const auto scale = thumbnailScale(displayAspect(frame.width, frame.height, pixelAspect), turns, width);
        sws_ = sws_getCachedContext(sws_, frame.width, frame.height, static_cast<AVPixelFormat>(frame.format),
                                    scale.width, scale.height, AV_PIX_FMT_BGRA, SWS_AREA, nullptr, nullptr, nullptr);
        if (!sws_ || configureSoftwareColorspace(sws_, frame) < 0) return nullptr;
        auto picture = std::make_shared<SeekThumbnail>();
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(scale.width) * static_cast<std::size_t>(scale.height) * 4U);
        std::uint8_t* destination[] = {pixels.data()};
        int destinationStride[] = {scale.width * 4};
        if (sws_scale(sws_, frame.data, frame.linesize, 0, frame.height, destination, destinationStride) <= 0) {
            return nullptr;
        }
        const auto color = videoColorDescription(&frame, frame.width, frame.height);
        const auto levels = color.hdr() ? hdrThumbnailLevels(color.hlg, hdrPicturePeakNits(&frame))
                                        : std::array<std::uint8_t, 256>{};
        for (std::size_t at = 0; at + 3 < pixels.size(); at += 4) {
            if (color.hdr()) {
                pixels[at] = levels[pixels[at]];
                pixels[at + 1] = levels[pixels[at + 1]];
                pixels[at + 2] = levels[pixels[at + 2]];
            }
            pixels[at + 3] = 255;
        }
        int pictureWidth = scale.width;
        int pictureHeight = scale.height;
        picture->pixels = turnBgra(pixels, pictureWidth, pictureHeight, turns);
        picture->width = pictureWidth;
        picture->height = pictureHeight;
        picture->requested = requested;
        const std::int64_t shownPts = frame.best_effort_timestamp != AV_NOPTS_VALUE ? frame.best_effort_timestamp
                                    : packetPts != AV_NOPTS_VALUE ? packetPts : startPts_;
        picture->at = std::max(0.0, static_cast<double>(shownPts - startPts_) * timeBase_);
        return picture;
    }

    SeekThumbnailer::Shared& shared_;
    AVFormatContext* format_{};
    AVCodecContext* codec_{};
    SwsContext* sws_{};
    AVPacket* packet_{};
    AVFrame* frame_{};
    int stream_{-1};
    std::int64_t startPts_{};
    double timeBase_{};
    std::deque<Kept> cache_;
};

void serveThumbnails(const std::shared_ptr<SeekThumbnailer::Shared>& shared) {
    KeyframeReader reader(*shared);
    for (;;) {
        double seconds{};
        int width{};
        int turns{};
        {
            std::unique_lock lock(shared->mutex);
            const auto asked = [&] { return shared->stopping || shared->pending; };
            if (!shared->wake.wait_for(lock, shared->idle, asked)) {
                // Idle: the file and the decoder go until the next request.
                lock.unlock();
                reader.close();
                lock.lock();
                shared->wake.wait(lock, asked);
            }
            if (shared->stopping) break;
            shared->pending = false;
            seconds = shared->seconds;
            width = shared->width;
            turns = shared->turns;
        }
        if (shared->failed) continue;
        if (!reader.isOpen() && !reader.open()) {
            if (!shared->stop) shared->failed = true;
            continue;
        }
        auto picture = reader.keyframeAt(seconds, width, turns);
        std::scoped_lock lock(shared->mutex);
        if (picture) shared->latest = std::move(picture);
    }
}

}  // namespace

SeekThumbnailer::SeekThumbnailer(std::wstring path, std::string headers)
    : path_(std::move(path)), headers_(std::move(headers)), shared_(std::make_shared<Shared>()) {
    shared_->path = wideToUtf8Text(path_);
    shared_->headers = headers_;
    try {
        std::thread([shared = shared_] {
            try {
                serveThumbnails(shared);
            } catch (...) {
                shared->failed = true;
            }
        }).detach();
    } catch (const std::exception&) {
        shared_->failed = true;
    }
}

SeekThumbnailer::~SeekThumbnailer() {
    shared_->stop = true;
    {
        std::scoped_lock lock(shared_->mutex);
        shared_->stopping = true;
    }
    shared_->wake.notify_all();
}

void SeekThumbnailer::request(double seconds, int width, int quarterTurns) {
    if (!std::isfinite(seconds)) return;
    {
        std::scoped_lock lock(shared_->mutex);
        if (shared_->asked && shared_->seconds == seconds && shared_->width == width &&
            shared_->turns == quarterTurns) {
            return;
        }
        shared_->asked = true;
        shared_->seconds = seconds;
        shared_->width = width;
        shared_->turns = quarterTurns;
        shared_->pending = true;
    }
    shared_->wake.notify_one();
}

std::shared_ptr<const SeekThumbnail> SeekThumbnailer::latest() const {
    std::scoped_lock lock(shared_->mutex);
    return shared_->latest;
}

bool SeekThumbnailer::failed() const { return shared_->failed; }

}  // namespace quaddeck
