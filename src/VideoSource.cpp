#include "VideoSource.hpp"
#include "AudioDsp.hpp"
#include "AudioSampleTimeline.hpp"
#include "BuildInfo.hpp"
#include "ColorConversion.hpp"
#include "Diagnostics.hpp"
#include "MediaInput.hpp"
#include "TextEncoding.hpp"

#include <windows.h>
#include <algorithm>
#include <bit>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>
#include <utility>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/mathematics.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace quaddeck {
namespace {
// A normal queued hardware frame holds an AVFrame clone that pins
// one surface of the D3D11VA decoder's fixed pool, and that pool must also
// hold the codec's reference frames. Queueing deeply therefore starves the
// very decoder that fills the queue, and with five sources sharing one device
// the effect multiplies. The queue only needs to be a jitter buffer -- four
// frames is already ~66ms at 60Hz.
//
// Software frames are ordinary CPU buffers with no such coupling, so they can
// be queued generously to absorb decode jitter.
constexpr std::size_t kMaxHardwareFrames = 4;
constexpr std::size_t kVfxLookaheadFrames = 10;
constexpr std::size_t kMaxSoftwareFrames = 16;
// Beyond the queue, currentFrame_ holds the frame on screen (heldFrame_ is
// that same frame, or the one left on screen through a seek while
// currentFrame_ is empty), and one slice of slack keeps a decoder from
// blocking on the exact boundary.
constexpr int kHeldHardwareFrames = 2;
// Spare BGRA buffers a source keeps: a whole software queue and the frames
// held on screen, so a seek that empties the queue does not let go of the
// buffers its refill needs again at once.
constexpr std::size_t kSpareBgraBuffers = kMaxSoftwareFrames + kHeldHardwareFrames;
constexpr double kSeekQualityPrerollSeconds = 0.75;
constexpr double kMaximumSeekPreviewLeadSeconds = 15.0;
// Decoder errors in a row that end a stream from which not one frame has
// been decoded since its decoder was opened: four seconds of 25 fps
// pictures all refused is a stream that decoder cannot decode at all. Once
// a frame has come, damage of any length is passed over.
constexpr int kDecodeErrorLimit = 100;
// How much of the stream the sound's run must cover as well. A hundred AAC
// frames are 2.1 s, and a partial download's hole at the start of a file,
// which the picture plays on after, is often longer; ten seconds of sound all
// refused is a stream its decoder cannot decode.
constexpr double kAudioDecodeErrorSeconds = 10.0;
std::atomic<std::uint64_t> gFrameSerial{0};
// XAudio2 SourceVoices outlive individual VideoSource objects. Audio
// generations therefore have to outlive them too: restarting at one after a
// replacement would collide with a generation that the persistent voice has
// already rejected.
std::atomic<std::uint64_t> gAudioGeneration{0};

std::uint64_t nextAudioGeneration() noexcept {
    return gAudioGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
}

std::string ffmpegError(int code) {
    char buffer[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(code, buffer, sizeof(buffer));
    return buffer;
}

// Whether reading again may get further than the read that failed with
// `code`: a share that dropped out, a connection reset, a server restarting.
// Not what the same bytes or the same request would meet again.
bool transientReadError(int code) {
    switch (code) {
    case AVERROR_INVALIDDATA:
    case AVERROR_PATCHWELCOME:
    case AVERROR(ENOMEM):
    case AVERROR(ENOSYS):
    case AVERROR(EACCES):
    case AVERROR_HTTP_BAD_REQUEST:
    case AVERROR_HTTP_UNAUTHORIZED:
    case AVERROR_HTTP_FORBIDDEN:
    case AVERROR_HTTP_NOT_FOUND:
        return false;
    default:
        return true;
    }
}

// The error a read of `format`'s input met, 0 for none. A demuxer may end
// the stream there as if the file did: Matroska's reports the end of the
// file for a connection that dropped, and the pane stopped on its last
// picture with nothing said. AVIO keeps what the read returned until it is
// cleared, which every seek does here.
int inputReadError(const AVFormatContext* format) {
    const AVIOContext* io = format->pb;
    return io && io->error < 0 && io->error != AVERROR_EOF ? io->error : 0;
}

void clearInputReadError(AVFormatContext* format) {
    if (format->pb) {
        format->pb->error = 0;
        format->pb->eof_reached = 0;
    }
}

// Matroska's index (Cues) normally lists the video's keyframes alone, and
// FFmpeg seeks a stream the index leaves out by reading the file from its
// start up to the target: over a minute for a film on a share, with the
// video's reads queued behind it. The audio worker seeks such a file by the
// video's entries instead, which land in the cluster of a keyframe before
// the target. The demuxer drops the audio block that began before that
// keyframe, so the seek aims this far early, past any audio block's length;
// the sample timeline discards what precedes the target.
constexpr double kAudioSeekByVideoLeadSeconds = 1.0;

// A generation's first sound that begins later than it is due is preceded
// by silence: past a millisecond of timestamp rounding, and up to a bound
// that a broken timestamp cannot turn into minutes of it. In 48 kHz samples.
constexpr std::int64_t kLeadingSilenceTolerance = 48;
constexpr std::int64_t kLeadingSilenceLimit = 10 * 48000;

struct AudioSeekPoint {
    int stream{};
    std::int64_t timestamp{};
};

// Where source time 0 lies in an audio stream's own time base. Source time
// is the video's, as the picture and the subtitles count it: from where the
// video stream starts. A file whose audio begins before its first picture --
// by tenths of a second in an MPEG-TS recording, by 70-80 ms in an MP4 with
// B-frames and no edit list -- or after it keeps that offset; counting each
// stream from its own start would shift the sound against the picture by it
// for the whole file, and the drift correction, comparing the audio with
// itself, could not see it. Only without a picture of its own does the audio
// count from its own start.
std::int64_t audioOrigin(AVFormatContext* format, const AVStream* audio) {
    const std::int64_t own = audio->start_time == AV_NOPTS_VALUE ? 0 : audio->start_time;
    // The video worker picks its stream with the same call on its own input.
    const int video = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (video < 0 || (format->streams[video]->disposition & AV_DISPOSITION_ATTACHED_PIC)) return own;
    const AVStream* picture = format->streams[video];
    const std::int64_t start = picture->start_time == AV_NOPTS_VALUE ? 0 : picture->start_time;
    return av_rescale_q_rnd(start, picture->time_base, audio->time_base,
                            static_cast<AVRounding>(AV_ROUND_NEAR_INF | AV_ROUND_PASS_MINMAX));
}

// Where the audio worker's demuxer seek for `seconds` (source time, from
// `audioStart`) goes: `preroll` before it by the audio stream, or by a
// Matroska file's video stream, at least the lead before it.
AudioSeekPoint audioSeekPoint(AVFormatContext* format, int audioStream, std::int64_t audioStart,
                              double seconds, double preroll) {
    const AVStream* audio = format->streams[audioStream];
    // Never before the audio's own first packet, which no index entry
    // precedes. Counted from the picture, that packet may lie before source
    // time 0, and the preroll reaches back to it; or after, and a seek to
    // the start lands on it.
    const std::int64_t audioFirst = audio->start_time == AV_NOPTS_VALUE ? 0 : audio->start_time;
    const auto at = [&](double lead) {
        return std::max(audioFirst, streamTimestampForSeconds(seconds - lead, audioStart,
                                                              audio->time_base.num, audio->time_base.den));
    };
    const AudioSeekPoint own{audioStream, at(preroll)};
    if (!std::strstr(format->iformat->name, "matroska")) return own;
    const int video = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (video < 0 || (format->streams[video]->disposition & AV_DISPOSITION_ATTACHED_PIC)) return own;
    const AVStream* picture = format->streams[video];
    const std::int64_t target = at(std::max(preroll, kAudioSeekByVideoLeadSeconds));
    // Before the video's first frame there is no keyframe to land on; the
    // file's start is near enough to read through.
    const std::int64_t first = picture->start_time == AV_NOPTS_VALUE ? 0 : picture->start_time;
    if (av_compare_ts(target, audio->time_base, first, picture->time_base) < 0) return own;
    return {video, av_rescale_q(target, audio->time_base, picture->time_base)};
}

void lockD3D(void* opaque) { static_cast<std::recursive_mutex*>(opaque)->lock(); }
void unlockD3D(void* opaque) { static_cast<std::recursive_mutex*>(opaque)->unlock(); }

AVPixelFormat chooseD3D11Format(AVCodecContext*, const AVPixelFormat* formats) {
    for (const AVPixelFormat* item = formats; *item != AV_PIX_FMT_NONE; ++item) {
        if (*item == AV_PIX_FMT_D3D11) return *item;
    }
    return AV_PIX_FMT_NONE;
}

AVPixelFormat chooseD3D11OrSoftware(AVCodecContext*, const AVPixelFormat* formats) {
    for (const AVPixelFormat* item = formats; *item != AV_PIX_FMT_NONE; ++item) {
        if (*item == AV_PIX_FMT_D3D11) return *item;
    }
    return formats[0];
}

std::int64_t effectiveVideoFrameDuration(AVStream* stream, AVFrame* frame, AVRational rate) {
    if (frame->duration > 0) return frame->duration;
    if (!stream || stream->time_base.num <= 0 || stream->time_base.den <= 0) {
        return 0;
    }
    if (rate.num <= 0 || rate.den <= 0) return 0;
    const AVRational oneFrame{rate.den, rate.num};
    // A fractional number of stream ticks must cover the whole nominal frame.
    // Rounding 33.333 ticks down to 33 would make a 30fps frame appear to end
    // before it really does and can select the following frame at a seek.
    return std::max<std::int64_t>(0, av_rescale_q_rnd(
        1, oneFrame, stream->time_base, AV_ROUND_UP));
}

// The shape a frame is shown at: its own decoded size, which a software
// frame's BGRA only approximates once presentationSize has rounded it, and
// its own pixels' width. Not the size read at open, which a broadcast going
// from 1920x1080 to 1440x1080 at 4:3 leaves behind (video-decode#4). Zero for
// a frame with no size.
// A frame stored on its side is shown upright, so its shape is the other way
// round.
float shownDisplayAspect(const HardwareVideoFrame& frame) {
    const bool decoded = frame.ownerFrame && frame.ownerFrame->width > 0 && frame.ownerFrame->height > 0;
    return turnedAspect(displayAspect(decoded ? frame.ownerFrame->width : frame.width,
                                      decoded ? frame.ownerFrame->height : frame.height,
                                      static_cast<float>(frame.pixelAspect)),
                        frame.quarterTurns);
}

// The quarter turns clockwise a display matrix asks for, as
// quarterTurnsClockwise counts them; -1 where there is no matrix. A matrix
// that mirrors the picture as well is not followed at all: mirroring is not
// drawn, and a turn without its mirror could stand the picture on its head.
int displayMatrixTurns(const std::uint8_t* data, std::size_t size) {
    std::int32_t matrix[9];
    if (!data || size < sizeof matrix) return -1;
    std::memcpy(matrix, data, sizeof matrix);
    const std::int64_t determinant = static_cast<std::int64_t>(matrix[0]) * matrix[4] -
                                     static_cast<std::int64_t>(matrix[1]) * matrix[3];
    if (determinant < 0) return 0;
    return quarterTurnsClockwise(av_display_rotation_get(matrix));
}

// What the container says of the whole stream: MP4's track matrix, as a
// phone writes it.
int streamDisplayTurns(const AVStream* stream) {
    if (!stream || !stream->codecpar) return 0;
    const AVPacketSideData* matrix = av_packet_side_data_get(
        stream->codecpar->coded_side_data, stream->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    return matrix ? std::max(0, displayMatrixTurns(matrix->data, matrix->size)) : 0;
}

// A frame's own matrix, which the decoder gives it from the container's or
// from the bitstream (H.264's display orientation); the stream's where the
// frame has none.
int frameDisplayTurns(const AVFrame* frame, int streamTurns) {
    if (frame) {
        if (const AVFrameSideData* matrix = av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX)) {
            if (const int turns = displayMatrixTurns(matrix->data, matrix->size); turns >= 0) return turns;
        }
    }
    return streamTurns;
}
}  // namespace

std::vector<std::uint8_t> BgraBufferPool::take(std::size_t bytes) {
    std::vector<std::vector<std::uint8_t>> stale;
    {
        std::scoped_lock lock(mutex_);
        for (auto buffer = free_.begin(); buffer != free_.end(); ++buffer) {
            if (buffer->size() != bytes) continue;
            auto taken = std::move(*buffer);
            free_.erase(buffer);
            return taken;
        }
        // Buffers of another size are from before the pane changed size
        // and are not wanted again soon. Freed outside the lock.
        stale.swap(free_);
    }
    return std::vector<std::uint8_t>(bytes);
}

void BgraBufferPool::give(std::vector<std::uint8_t>&& buffer) {
    if (buffer.empty()) return;
    std::scoped_lock lock(mutex_);
    if (free_.size() < capacity_) free_.push_back(std::move(buffer));
}

HardwareVideoFrame::HardwareVideoFrame() = default;
HardwareVideoFrame::~HardwareVideoFrame() {
    av_frame_free(&ownerFrame);
    if (bgraPool) bgraPool->give(std::move(bgra));
}
std::uint64_t AudioChunk::generationWatermark() noexcept {
    return gAudioGeneration.load(std::memory_order_acquire);
}
VideoSource::VideoSource() = default;
VideoSource::~VideoSource() { close(); }

bool VideoSource::open(const std::wstring& path, ID3D11Device* device,
                       ID3D11DeviceContext* deviceContext,
                       std::recursive_mutex* deviceMutex, DecodeMode decodeMode,
                       AudioSink audioSink, CacheMode cacheMode, SourceOptions options) {
    close();
    options_ = std::move(options);
    path_ = path;
    device_ = device;
    deviceContext_ = deviceContext;
    deviceMutex_ = deviceMutex;
    decodeMode_ = decodeMode;
    audioSink_ = std::move(audioSink);
    videoFramesDecoded_.store(0);
    actualVideoFrameLogged_ = false;
    videoDecodeErrors_ = {};
    videoDecodeFromStart_ = true;
    lastVideoSeek_ = {};
    videoStartProbe_ = StartProbe::None;
    videoReadRetries_ = 0;
    videoLastQueuedPts_.reset();
    videoResumeGate_ = false;
    videoAskedSeconds_.store(-1.0);
    audioChunksDecoded_.store(0);
    duration_.store(0.0);
    videoWidth_.store(0);
    videoHeight_.store(0);
    videoDisplayAspect_.store(0.0F);
    videoQuarterTurns_.store(0);
    undecodedDolbyVision_.store(0);
    audioStreamAvailability_.store(0);
    exactSeekReadyGeneration_.store(0);
    seekEndedWithoutFrame_.store(0);
    eof_.store(false);
    ready_.store(false);
    {
        std::scoped_lock lock(mutex_);
        error_.clear();
        audioTracks_.clear();
        subtitleTracks_.clear();
        fonts_.reset();
        videoSeekPending_ = false;
        audioSeekPending_ = false;
        videoSeekPreviewRequested_ = false;
        videoSeekPreviewPending_ = false;
        videoSeekGeneration_ = 0;
        pendingVideoSeekGeneration_ = 0;
        decodingVideoSeekGeneration_ = 0;
        videoSeekTargetPts_ = 0;
        videoSeekTargetPtsValid_ = false;
        videoSeekFallbackGeneration_ = 0;
        audioSeekGeneration_ = nextAudioGeneration();
        pendingAudioSeekGeneration_ = audioSeekGeneration_;
        audioDecodeState_ = AudioDecodeState::Unknown;
        ownerClock_ = {};
        ownerClockPublished_ = false;
    }
    {
        std::scoped_lock lock(subtitleMutex_);
        gatherSubtitleCuesAnew();
        subtitleEvents_.clear();
    }
    colourMatrix_.store(static_cast<int>(SubtitleMatrix::None));
    videoSkipToKeyframe_ = false;
    appendDiagnostic(std::string("Opening v") + kBuildVersion + ": " + wideToUtf8Text(path));
    if (!device_ || !deviceContext_ || !deviceMutex_) {
        setError("Shared D3D11 device is unavailable");
        return false;
    }
    running_.store(true);
    cache_ = createFileCache(path_, cacheMode);
    videoWorker_ = std::thread(&VideoSource::videoWorkerMain, this);
    audioWorker_ = std::thread(&VideoSource::audioWorkerMain, this);
    return true;
}

void VideoSource::beginClose() {
    {
        // Every flag a cv_ wait tests changes under mutex_. A worker that has
        // just found its condition false still holds mutex_ until it waits;
        // a store made without it could land, and notify, in that gap, and
        // the worker would then wait for good with close()'s join holding
        // its thread.
        std::scoped_lock lock(mutex_);
        running_.store(false);
        audioEnabled_.store(false);
    }
    cv_.notify_all();
    if (cache_) cache_->stop();
}

void VideoSource::close() {
    beginClose();
    if (videoWorker_.joinable()) videoWorker_.join();
    if (audioWorker_.joinable()) audioWorker_.join();
    closeVideoInput();
    audioIo_.reset();
    cache_.reset();
    // Frames still on screen keep the pool, and give their buffers to it,
    // until they are let go; the next open starts a pool of its own.
    bgraPool_.reset();
    std::scoped_lock lock(mutex_);
    videoQueue_.clear();
    vfxLookahead_ = vfxCopyFailed_ = false;
    queuedVideoFrames_.store(0);
    currentFrame_.reset();
    heldFrame_.reset();
    ready_.store(false);
    eof_.store(false);
    videoWidth_.store(0);
    videoHeight_.store(0);
    videoDisplayAspect_.store(0.0F);
    videoQuarterTurns_.store(0);
    undecodedDolbyVision_.store(0);
}

// The video worker giving up: the audio worker's waits test running_, so it
// changes under mutex_ as in close(). The caller notifies.
void VideoSource::stopRunning() {
    std::scoped_lock lock(mutex_);
    running_.store(false);
}

std::uint64_t VideoSource::requestSeek(double seconds, bool showKeyframePreview) {
    return requestSeekInternal(seconds, showKeyframePreview, false, 0);
}

std::uint64_t VideoSource::requestKeyframeSeek(double seconds, int direction) {
    return requestSeekInternal(seconds, false, true, direction);
}

std::optional<VideoSource::SeekLanding> VideoSource::takeSeekLanding() {
    std::scoped_lock lock(mutex_);
    auto landing = seekLanding_;
    seekLanding_.reset();
    return landing;
}

std::uint64_t VideoSource::requestSeekInternal(double seconds, bool showKeyframePreview, bool keyframe,
                                               int direction) {
    std::uint64_t generation{};
    {
        std::scoped_lock lock(mutex_);
        generation = ++videoSeekGeneration_;
        pendingVideoSeekGeneration_ = generation;
        audioSeekGeneration_ = nextAudioGeneration();
        pendingAudioSeekGeneration_ = audioSeekGeneration_;
        audioDecodeState_ = audioStreamAvailability_.load() < 0
            ? AudioDecodeState::Error : AudioDecodeState::Unknown;
        videoSeekTarget_ = audioSeekTarget_ = std::max(0.0, seconds);
        videoSeekPending_ = audioSeekPending_ = true;
        videoSeekPreviewRequested_ = showKeyframePreview;
        videoSeekKeyframeRequested_ = keyframe;
        videoSeekDirectionRequested_ = direction;
        seekLanding_.reset();
        // Asked from this thread, before the seek, of the place it leaves.
        videoAskedSeconds_.store(-1.0, std::memory_order_relaxed);
        videoQueue_.clear();
        queuedVideoFrames_.store(0);
        // heldFrame_ stays: the owner keeps the picture up until this seek's
        // first frame, while frameForTime() hands out nothing older than it.
        currentFrame_.reset();
        pausedFrameLocked_ = false;
        // Cancel old I/O before the worker can consume the new seek. Otherwise
        // a late interrupt could cancel the replacement generation itself.
        if (cache_) {
            if (ready_) cache_->interrupt(0);
            if (hasAudioStream()) cache_->interrupt(1);
        }
    }
    eof_.store(false);
    cv_.notify_all();
    return generation;
}

std::uint64_t VideoSource::requestAudioSeek(double seconds) {
    std::uint64_t generation{};
    {
        std::scoped_lock lock(mutex_);
        generation = nextAudioGeneration();
        audioSeekGeneration_ = generation;
        pendingAudioSeekGeneration_ = generation;
        audioDecodeState_ = audioStreamAvailability_.load() < 0
            ? AudioDecodeState::Error : AudioDecodeState::Unknown;
        audioSeekTarget_ = std::max(0.0, seconds);
        audioSeekPending_ = true;
        if (cache_ && hasAudioStream()) cache_->interrupt(1);
    }
    cv_.notify_all();
    return generation;
}

AudioDecodeStatus VideoSource::audioDecodeStatus() const {
    std::scoped_lock lock(mutex_);
    return {audioSeekGeneration_, audioDecodeState_};
}

void VideoSource::setAudioDecodeState(std::uint64_t generation,
                                      AudioDecodeState state) {
    std::scoped_lock lock(mutex_);
    if (audioSeekGeneration_ == generation) audioDecodeState_ = state;
}

bool VideoSource::audioGenerationIsCurrent(std::uint64_t generation) const {
    std::scoped_lock lock(mutex_);
    return !audioSeekPending_ && audioSeekGeneration_ == generation;
}

int VideoSource::interruptCallback(void* opaque) {
    const auto* source = static_cast<const VideoSource*>(opaque);
    return !source || !source->running_.load(std::memory_order_acquire) ? 1 : 0;
}

std::shared_ptr<const HardwareVideoFrame> VideoSource::frameForTime(double seconds, bool advance) {
    std::shared_ptr<const HardwareVideoFrame> frame;
    bool popped = false;
    videoAskedSeconds_.store(seconds, std::memory_order_relaxed);
    {
        std::scoped_lock lock(mutex_);
        const std::size_t queued = videoQueue_.size();
        if (!advance) {
            // After opening or seeking while paused, advance only until the requested
            // frame is reached and then lock it. A non-increasing timestamp is treated
            // as malformed and locks immediately, preventing post-Pause queue drain.
            while (!pausedFrameLocked_ && !videoQueue_.empty()) {
                const auto& candidate = videoQueue_.front();
                const auto step = pausedFrameStep(
                    candidate->pts, candidate->exactSeekFrame, currentFrame_ != nullptr,
                    currentFrame_ ? currentFrame_->pts : 0.0, seconds);
                if (!step.accept) {
                    pausedFrameLocked_ = true;
                    break;
                }
                currentFrame_ = candidate;
                heldFrame_ = currentFrame_;
                videoQueue_.pop_front();
                queuedVideoFrames_.store(static_cast<unsigned>(videoQueue_.size()));
                pausedFrameLocked_ = step.lock;
            }
        } else {
            pausedFrameLocked_ = false;
            while (!videoQueue_.empty()) {
                const auto& candidate = videoQueue_.front();
                if (candidate->pts > seconds + 0.003 && currentFrame_) break;
                if (candidate->pts > seconds + 0.050 && !currentFrame_) break;
                currentFrame_ = candidate;
                heldFrame_ = currentFrame_;
                videoQueue_.pop_front();
                queuedVideoFrames_.store(static_cast<unsigned>(videoQueue_.size()));
            }
        }
        frame = currentFrame_;
        popped = videoQueue_.size() < queued;
        // The layout and the subtitles go by the shape of the picture on
        // screen, not of one decoded ahead of it.
        if (popped && frame) {
            if (const float aspect = shownDisplayAspect(*frame); aspect > 0.0F) videoDisplayAspect_.store(aspect);
            videoQuarterTurns_.store(frame->quarterTurns);
        }
    }
    // The window thread asks for every pane's frame every tick. Only a frame
    // taken off the queue changes what a worker waits for, the video
    // worker's room in it; waking both workers on every call only had them
    // take the mutex, find nothing changed and sleep again. After the lock,
    // so the woken worker does not wait for it.
    if (popped) cv_.notify_all();
    return frame;
}

std::shared_ptr<const HardwareVideoFrame> VideoSource::heldFrame() const {
    std::scoped_lock lock(mutex_);
    return heldFrame_;
}

void VideoSource::setVfxLookahead(bool enabled) {
    {
        std::scoped_lock lock(mutex_);
        if (vfxLookahead_ == enabled) return;
        vfxLookahead_ = enabled;
        vfxCopyFailed_ = false;
    }
    cv_.notify_all();
}

std::vector<std::shared_ptr<const HardwareVideoFrame>> VideoSource::vfxUpcoming(
    const HardwareVideoFrame& current) const {
    std::vector<std::shared_ptr<const HardwareVideoFrame>> upcoming;
    std::scoped_lock lock(mutex_);
    if (!vfxLookahead_ || vfxCopyFailed_ || !running_ || videoSeekPending_ || currentFrame_.get() != &current ||
        current.seekPreview || !std::isfinite(current.pts) || current.seekGeneration != videoSeekGeneration_ ||
        (current.seekGeneration && !exactSeekReady(current.seekGeneration))) return upcoming;
    double previous = current.pts;
    upcoming.reserve(std::min(videoQueue_.size(), kVfxLookaheadFrames));
    for (const auto& frame : videoQueue_) {
        if (frame->seekGeneration != current.seekGeneration || frame->seekPreview ||
            !std::isfinite(frame->pts) || !(frame->pts > previous)) break;
        // On switching on, let already queued decoder slices drain normally.
        if (frame->hardware && !frame->vfxPool) break;
        upcoming.push_back(frame);
        if (upcoming.size() == kVfxLookaheadFrames) break;
        previous = frame->pts;
    }
    return upcoming;
}

void VideoSource::setAudioEnabled(bool enabled) {
    bool changed = false;
    {
        std::scoped_lock lock(mutex_);  // see close()
        changed = audioEnabled_.exchange(enabled) != enabled;
    }
    // App sets every pane's audio every tick; only a change wakes anyone.
    if (changed) cv_.notify_all();
}

void VideoSource::publishClock(double seconds, double rate, bool advancing, double lead,
                               std::chrono::steady_clock::time_point sampled) {
    bool changed = false;
    {
        std::scoped_lock lock(mutex_);
        // A keyframe landing re-aims the audio itself. Until the owner has
        // taken the landing and moved its clock there, its clock describes
        // the place the seek left.
        const std::uint64_t generation = seekLanding_ ? 0 : audioSeekGeneration_;
        changed = !ownerClockPublished_ || ownerClock_.generation != generation;
        ownerClock_ = {generation, seconds, rate, lead, advancing, sampled};
        ownerClockPublished_ = true;
    }
    if (changed) cv_.notify_all();
}

std::optional<VideoSource::OwnerClock> VideoSource::ownerClockFor(std::uint64_t generation, bool wait) {
    std::unique_lock lock(mutex_);
    if (!ownerClockPublished_) return std::nullopt;
    if (wait && ownerClock_.generation != generation) {
        cv_.wait_for(lock, std::chrono::milliseconds(100), [&] {
            return !running_.load() || !audioEnabled_.load() || audioSeekPending_ ||
                   ownerClock_.generation == generation;
        });
    }
    if (ownerClock_.generation != generation) return std::nullopt;
    return ownerClock_;
}

void VideoSource::setPreferredSize(int width, int height) {
    if (width <= 0 || height <= 0) return;
    preferredWidth_.store(width, std::memory_order_relaxed);
    preferredHeight_.store(height, std::memory_order_relaxed);
}

std::string VideoSource::error() const {
    std::scoped_lock lock(mutex_);
    return error_;
}

void VideoSource::setError(std::string message) {
    appendDiagnostic("ERROR: " + message);
    std::scoped_lock lock(mutex_);
    error_ = std::move(message);
}

namespace {

// Video, photos and audio use one credential boundary, including later
// HTTP seeks/reconnects and any secondary resources a demuxer requests.
int openInputWithOptions(AVFormatContext** context, const std::string& path,
                         const SourceOptions& options) {
    return openMediaInput(context, path, options.httpHeaders);
}

// Before a failed read is tried again: the input opened afresh in place of
// `*format`, which is left as it was when that fails. Seeking the old one
// back is not enough. FFmpeg seeks inside the bytes AVIO holds without
// asking the protocol for anything, leaving a connection the server closed
// as it is; Matroska's demuxer passes over a seek the protocol refused; and
// an HTTP context that was answered 503 once takes the length of that answer
// for the file's, and reads the end of the file from then on. A cached
// file's reads are the cache's own, and it is not opened again: its context
// is the one it was attached to. The streams are the same file's, or it is
// not the stream that was playing: each keeps its decoder, opened from the
// first, and whether it is read at all.
int reopenInput(AVFormatContext** format, const std::string& path, const SourceOptions& options) {
    AVFormatContext* old = *format;
    if (old->flags & AVFMT_FLAG_CUSTOM_IO) {
        clearInputReadError(old);
        return 0;
    }
    AVFormatContext* fresh = avformat_alloc_context();
    if (!fresh) return AVERROR(ENOMEM);
    fresh->interrupt_callback = old->interrupt_callback;
    // Frees the context it is given when it fails.
    int result = openInputWithOptions(&fresh, path, options);
    if (result < 0) return result;
    result = avformat_find_stream_info(fresh, nullptr);
    if (result >= 0 && fresh->nb_streams != old->nb_streams) result = AVERROR_INPUT_CHANGED;
    for (unsigned index = 0; result >= 0 && index < old->nb_streams; ++index) {
        const AVStream* was = old->streams[index];
        const AVStream* is = fresh->streams[index];
        if (was->codecpar->codec_id != is->codecpar->codec_id || av_cmp_q(was->time_base, is->time_base) != 0) {
            result = AVERROR_INPUT_CHANGED;
        }
    }
    if (result < 0) {
        avformat_close_input(&fresh);
        return result;
    }
    for (unsigned index = 0; index < old->nb_streams; ++index) {
        fresh->streams[index]->discard = old->streams[index]->discard;
    }
    avformat_close_input(format);
    *format = fresh;
    return 0;
}

}  // namespace

std::vector<AudioTrackInfo> VideoSource::audioTracks() const {
    std::scoped_lock lock(mutex_);
    return audioTracks_;
}

std::vector<SubtitleTrackInfo> VideoSource::subtitleTracks() const {
    std::scoped_lock lock(mutex_);
    return subtitleTracks_;
}

void VideoSource::setSubtitleTrack(int streamIndex) {
    std::scoped_lock lock(mutex_);
    subtitleTrackSet_ = true;
    shownSubtitleStream_.store(streamIndex);
}

SubtitleLines VideoSource::subtitleLinesAt(double seconds) const {
    const int shown = shownSubtitleStream_.load();
    std::scoped_lock lock(subtitleMutex_);
    for (const auto& [stream, track] : subtitleCues_) {
        if (stream == shown) return quaddeck::subtitleLinesAt(track, seconds);
    }
    return {};
}

std::size_t VideoSource::subtitleCueCount() const {
    const int shown = shownSubtitleStream_.load();
    std::scoped_lock lock(subtitleMutex_);
    for (const auto& [stream, track] : subtitleCues_) {
        if (stream == shown) return track.cues.size();
    }
    return 0;
}

std::uint64_t VideoSource::nextSubtitleCuesOrder() {
    static std::atomic<std::uint64_t> order{};
    return ++order;
}

void VideoSource::gatherSubtitleCuesAnew() {
    subtitleCues_.clear();
    subtitleCuesOrder_ = nextSubtitleCuesOrder();
    subtitleStreamOrders_.clear();
}

SubtitleCuesRead VideoSource::subtitleCuesSince(int streamIndex, SubtitleCuesMark& mark,
                                                std::vector<SubtitleCue>& cues) const {
    cues.clear();
    std::scoped_lock lock(subtitleMutex_);
    const auto found = std::find_if(subtitleCues_.begin(), subtitleCues_.end(),
                                    [streamIndex](const auto& held) { return held.first == streamIndex; });
    const std::size_t count = found == subtitleCues_.end() ? 0 : found->second.cues.size();
    const auto own = subtitleStreamOrders_.find(streamIndex);
    const std::uint64_t order = own == subtitleStreamOrders_.end() ? subtitleCuesOrder_ : own->second;
    const bool same = mark.order == order && mark.stream == streamIndex && mark.count <= count;
    const std::size_t from = same ? mark.count : 0;
    mark = {order, streamIndex, count};
    if (same && from == count) return SubtitleCuesRead::Same;
    if (from < count) {
        const auto& held = found->second.cues;
        cues.assign(held.begin() + static_cast<std::ptrdiff_t>(from), held.end());
    }
    return same ? SubtitleCuesRead::More : SubtitleCuesRead::Anew;
}

bool VideoSource::subtitleStreamHeader(int streamIndex, std::string& header, bool& plain) const {
    std::scoped_lock lock(subtitleMutex_);
    for (const auto& stream : subtitleEvents_) {
        if (stream.streamIndex != streamIndex) continue;
        header = stream.header;
        plain = stream.plain;
        return true;
    }
    return false;
}

bool VideoSource::hasSubtitleReader(int streamIndex) const {
    std::scoped_lock lock(subtitleMutex_);
    return std::any_of(subtitleEvents_.begin(), subtitleEvents_.end(),
                       [streamIndex](const auto& stream) { return stream.streamIndex == streamIndex; }) ||
           std::find(subtitlePictureStreams_.begin(), subtitlePictureStreams_.end(), streamIndex) !=
               subtitlePictureStreams_.end();
}

bool VideoSource::subtitleStreamIsPictures(int streamIndex) const {
    std::scoped_lock lock(subtitleMutex_);
    return std::find(subtitlePictureStreams_.begin(), subtitlePictureStreams_.end(), streamIndex) !=
           subtitlePictureStreams_.end();
}

std::shared_ptr<const SubtitlePicture> VideoSource::subtitlePictureAt(double seconds) const {
    const int shown = shownSubtitleStream_.load();
    std::scoped_lock lock(subtitleMutex_);
    return shown >= 0 && shown == subtitlePicturesStream_ ? subtitlePictures_.at(seconds) : nullptr;
}

std::size_t VideoSource::subtitleEventsSince(int streamIndex, std::size_t from,
                                              std::vector<SubtitleEvent>& events) const {
    std::scoped_lock lock(subtitleMutex_);
    for (const auto& stream : subtitleEvents_) {
        if (stream.streamIndex != streamIndex) continue;
        for (std::size_t index = from; index < stream.events.size(); ++index) events.push_back(stream.events[index]);
        return stream.events.size();
    }
    return 0;
}

std::shared_ptr<const std::vector<SubtitleFont>> VideoSource::fonts() const {
    std::scoped_lock lock(mutex_);
    return fonts_;
}

namespace {

// As many streams of pictures have a decoder; a disc's remux has a dozen or
// two. Only the one shown is decoded.
constexpr std::size_t kMaximumPictureSubtitleReaders = 32;

// More text streams than this are not all read; the rest are listed only.
constexpr std::size_t kMaximumSubtitleReaders = 32;
// How far before the keyframe a seek lands on the demuxer starts reading,
// for the lines that were already on screen there. Most speech is shorter.
// What is read on the way is kept to about 24 MiB at the file's average
// bitrate, so that a seek in a high-bitrate file on a share does not wait on
// it: fewer seconds there, never under two. The seek goes back to a
// keyframe, so the distance to that keyframe is read as well.
constexpr double kSubtitlePrerollSeconds = 8.0;
constexpr double kSubtitlePrerollMinimumSeconds = 2.0;
constexpr double kSubtitlePrerollBits = 24.0 * 1024.0 * 1024.0 * 8.0;

bool textSubtitleCodec(AVCodecID id) {
    const AVCodecDescriptor* descriptor = avcodec_descriptor_get(id);
    return descriptor && (descriptor->props & AV_CODEC_PROP_TEXT_SUB) != 0 &&
           avcodec_find_decoder(id) != nullptr;
}

// A stream of pictures there is a decoder for: Blu-ray's PGS, DVD's VobSub,
// DVB's and XSUB.
bool pictureSubtitleCodec(AVCodecID id) {
    const AVCodecDescriptor* descriptor = avcodec_descriptor_get(id);
    return descriptor && (descriptor->props & AV_CODEC_PROP_BITMAP_SUB) != 0 &&
           avcodec_find_decoder(id) != nullptr;
}

// A decoder for the subtitle stream at `index`, given the stream's
// parameters and time base; null when it cannot be made, and when it does
// not open, which the log says of the `kind` of stream it is.
AVCodecContext* openSubtitleDecoder(const AVStream* stream, unsigned index, const char* kind) {
    const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    AVCodecContext* codec = avcodec_alloc_context3(decoder);
    if (!codec || avcodec_parameters_to_context(codec, stream->codecpar) < 0) {
        avcodec_free_context(&codec);
        return nullptr;
    }
    codec->pkt_timebase = stream->time_base;
    const int result = avcodec_open2(codec, decoder, nullptr);
    if (result < 0) {
        appendDiagnostic(std::string(kind) + " decoder unavailable for stream " + std::to_string(index) + ": " +
                         ffmpegError(result));
        avcodec_free_context(&codec);
        return nullptr;
    }
    return codec;
}

// A stream's metadata entry ("language", "title"); empty when it has none.
std::string streamTag(const AVStream* stream, const char* key) {
    const AVDictionaryEntry* entry = av_dict_get(stream->metadata, key, nullptr, 0);
    return entry ? entry->value : std::string();
}

// A fansub release brings its faces along; a few dozen megabytes is usual,
// and what is past this is not read.
constexpr std::size_t kMaximumFontBytes = 256u * 1024u * 1024u;

// An attachment that is a font: by the codec the demuxer gave it, its MIME
// type, or the end of its name (mkvmerge has written several types).
bool fontAttachment(const AVStream* stream) {
    const AVCodecID codec = stream->codecpar->codec_id;
    if (codec == AV_CODEC_ID_TTF || codec == AV_CODEC_ID_OTF) return true;
    if (const AVDictionaryEntry* type = av_dict_get(stream->metadata, "mimetype", nullptr, 0)) {
        std::string value = type->value;
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        for (const char* known : {"application/x-truetype-font", "application/vnd.ms-opentype",
                                  "application/x-font-ttf", "application/x-font-otf", "application/x-font",
                                  "application/font-sfnt", "font/collection", "font/otf", "font/sfnt", "font/ttf"}) {
            if (value == known) return true;
        }
    }
    if (const AVDictionaryEntry* name = av_dict_get(stream->metadata, "filename", nullptr, 0)) {
        std::string value = name->value;
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        for (const char* extension : {".ttf", ".otf", ".ttc", ".otc"}) {
            const std::size_t length = std::strlen(extension);
            if (value.size() > length && value.compare(value.size() - length, length, extension) == 0) return true;
        }
    }
    return false;
}

}  // namespace

SubtitleMatrix videoColourMatrix(const AVCodecParameters* parameters) {
    // RGB, and the wide gamut of BT.2020 that no script was coloured
    // against, are left alone.
    switch (parameters->color_space) {
    case AVCOL_SPC_RGB:
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL:
    case AVCOL_SPC_ICTCP:
        return SubtitleMatrix::None;
    default: break;
    }
    // Everything else as the picture is decoded: SMPTE 240M, FCC and the
    // rest by its size, as an untagged stream, since neither decode path
    // converts with those matrices.
    const bool full = videoColorFullRange(parameters->color_range,
                                          static_cast<AVPixelFormat>(parameters->format));
    if (videoColorMatrixFor(parameters->color_space, parameters->width, parameters->height) ==
        VideoColorMatrix::Bt709) {
        return full ? SubtitleMatrix::Bt709Pc : SubtitleMatrix::Bt709Tv;
    }
    return full ? SubtitleMatrix::Bt601Pc : SubtitleMatrix::Bt601Tv;
}

void VideoSource::closeSubtitleDecoders() {
    for (auto& reader : subtitleReaders_) avcodec_free_context(&reader.codec);
    subtitleReaders_.clear();
    std::scoped_lock lock(subtitleMutex_);
    gatherSubtitleCuesAnew();
    subtitleEvents_.clear();
    subtitlePictureStreams_.clear();
    subtitlePictures_.clear();
    subtitlePicturesStream_ = -1;
    subtitleRetainedBytes_ = 0;
    subtitleRetainedEntries_ = 0;
    subtitleSaturated_ = false;
}

bool VideoSource::subtitleBudgetAllows(std::size_t bytes, bool entry) {
    if (subtitleSaturated_) return false;
    if ((entry && (subtitleRetainedEntries_ >= subtitleEntryLimit_ ||
                   subtitleRetainedBytes_ >= subtitleByteLimit_)) ||
        subtitleRetainedBytes_ > subtitleByteLimit_ || bytes > subtitleByteLimit_ - subtitleRetainedBytes_) {
        subtitleSaturated_ = true;
        appendDiagnostic("Embedded subtitle cache reached its source budget; retaining previously read subtitles");
        return false;
    }
    return true;
}

void VideoSource::openSubtitleDecoders() {
    closeSubtitleDecoders();
    if (!options_.readSubtitles || !videoFormat_) return;
    std::vector<std::pair<int, SubtitleTrack>> cues;
    std::vector<SubtitleStreamEvents> events;
    bool skippedHeader = false;
    for (unsigned index = 0; index < videoFormat_->nb_streams; ++index) {
        AVStream* stream = videoFormat_->streams[index];
        if (!stream->codecpar || stream->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE ||
            !textSubtitleCodec(stream->codecpar->codec_id)) {
            continue;
        }
        if (subtitleReaders_.size() >= kMaximumSubtitleReaders) break;
        // Check before avcodec_parameters_to_context copies codec extradata.
        const int extraSize = stream->codecpar->extradata_size;
        if (extraSize < 0 || static_cast<std::size_t>(extraSize) > kSubtitleTextBytes) {
            skippedHeader = true;
            continue;
        }
        if (!subtitleBudgetAllows(32 * static_cast<std::size_t>(extraSize) + 1024, false)) break;
        SubtitleReader reader;
        reader.streamIndex = static_cast<int>(index);
        reader.codec = openSubtitleDecoder(stream, index, "Subtitle");
        if (!reader.codec) continue;
        // Every text decoder hands its lines over as ASS events, under a
        // header that names the styles they use: the stream's own for ASS
        // and SSA, a stand-in of FFmpeg's for the rest.
        SubtitleStreamEvents streamText;
        streamText.streamIndex = reader.streamIndex;
        const int headerSize = reader.codec->subtitle_header_size;
        if (headerSize < 0 || static_cast<std::size_t>(headerSize) > kSubtitleTextBytes) {
            skippedHeader = true;
            avcodec_free_context(&reader.codec);
            continue;
        }
        // The UTF-8 header, decoder copies and parsed wide style names and
        // vectors all count, including capacity/metadata for short styles.
        const std::size_t headerCharge = 32 * (static_cast<std::size_t>(extraSize) +
                                              static_cast<std::size_t>(headerSize)) + 1024;
        if (!subtitleBudgetAllows(headerCharge, false)) {
            avcodec_free_context(&reader.codec);
            break;
        }
        if (reader.codec->subtitle_header && reader.codec->subtitle_header_size > 0) {
            streamText.header.assign(reinterpret_cast<const char*>(reader.codec->subtitle_header),
                                        static_cast<std::size_t>(reader.codec->subtitle_header_size));
            reader.header = parseAssHeader(streamText.header);
        }
        const AVCodecID id = stream->codecpar->codec_id;
        reader.plain = id != AV_CODEC_ID_ASS && id != AV_CODEC_ID_SSA;
        streamText.plain = reader.plain;
        stream->discard = AVDISCARD_DEFAULT;
        cues.emplace_back(reader.streamIndex, SubtitleTrack{});
        events.push_back(std::move(streamText));
        subtitleReaders_.push_back(std::move(reader));
        subtitleRetainedBytes_ += headerCharge;
    }
    if (skippedHeader) {
        appendDiagnostic("Embedded subtitle stream skipped: invalid codec header or header exceeds 256 KiB");
    }
    if (!subtitleReaders_.empty()) {
        appendDiagnostic(std::to_string(subtitleReaders_.size()) +
                         " text subtitle stream(s) are read with the video");
    }
    // The streams of pictures after the text, so that none of them takes a
    // text stream's place: a decoder each, and no header to keep. Their
    // packets come with the video like the text's, and all but the shown
    // stream's are passed over undecoded (decodeSubtitlePicture).
    std::vector<int> pictureStreams;
    for (unsigned index = 0; index < videoFormat_->nb_streams; ++index) {
        AVStream* stream = videoFormat_->streams[index];
        if (!stream->codecpar || stream->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE ||
            !pictureSubtitleCodec(stream->codecpar->codec_id)) {
            continue;
        }
        if (pictureStreams.size() >= kMaximumPictureSubtitleReaders) break;
        // A DVD's palette is in the header; no disc's is near this long.
        const int extraSize = stream->codecpar->extradata_size;
        if (extraSize < 0 || static_cast<std::size_t>(extraSize) > kSubtitleTextBytes) continue;
        SubtitleReader reader;
        reader.streamIndex = static_cast<int>(index);
        reader.pictures = true;
        reader.codec = openSubtitleDecoder(stream, index, "Picture subtitle");
        if (!reader.codec) continue;
        stream->discard = AVDISCARD_DEFAULT;
        pictureStreams.push_back(reader.streamIndex);
        subtitleReaders_.push_back(std::move(reader));
    }
    if (!pictureStreams.empty()) {
        appendDiagnostic(std::to_string(pictureStreams.size()) +
                         " picture subtitle stream(s) can be shown from the video");
    }
    std::scoped_lock lock(subtitleMutex_);
    subtitleCues_ = std::move(cues);
    subtitleEvents_ = std::move(events);
    subtitlePictureStreams_ = std::move(pictureStreams);
    subtitlePictures_.clear();
    subtitlePicturesStream_ = -1;
}

void VideoSource::decodeSubtitlePicture(SubtitleReader& reader, const AVPacket* packet) {
    // Only the stream shown: a disc's other languages are passed over. A
    // stream joined part-way shows from its next whole picture on.
    if (packet->stream_index != shownSubtitleStream_.load()) {
        if (!reader.passedOver) {
            reader.passedOver = true;
            // What was kept of it is no longer all of it: its last picture
            // would stay up, back at the stream, over whatever this packet
            // said next.
            std::scoped_lock lock(subtitleMutex_);
            if (subtitlePicturesStream_ == reader.streamIndex) {
                subtitlePictures_.clear();
                subtitlePicturesStream_ = -1;
            }
        }
        return;
    }
    // A Blu-ray stream's picture is built of parts sent before it, and a
    // decoder that missed some would paint the ones it has from before:
    // back at a stream, it starts with nothing.
    if (reader.passedOver) {
        avcodec_flush_buffers(reader.codec);
        reader.passedOver = false;
    }
    if (packet->size <= 0 || static_cast<std::size_t>(packet->size) > kSubtitlePicturePacketBytes) return;
    AVSubtitle subtitle{};
    subtitle.pts = AV_NOPTS_VALUE;
    int got = 0;
    if (avcodec_decode_subtitle2(reader.codec, &subtitle, &got, packet) < 0 || !got) {
        avsubtitle_free(&subtitle);
        return;
    }
    const AVStream* stream = videoFormat_->streams[packet->stream_index];
    // The decoder's own time first: a transport stream sends a Blu-ray
    // picture in several packets, and the time is that of its first.
    double base = 0.0;
    if (subtitle.pts != AV_NOPTS_VALUE) {
        base = static_cast<double>(subtitle.pts) / AV_TIME_BASE;
    } else if (const std::int64_t pts = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
               pts != AV_NOPTS_VALUE) {
        base = static_cast<double>(pts) * av_q2d(stream->time_base);
    } else {
        avsubtitle_free(&subtitle);
        return;
    }
    // Source time is the video's: counted from where its stream starts.
    base -= static_cast<double>(videoStartPts_) * av_q2d(videoFormat_->streams[videoStream_]->time_base);
    double start = base + static_cast<double>(subtitle.start_display_time) / 1000.0;
    // An end the stream names, or the container for it; Blu-ray's name
    // none, and the picture stays until the stream shows its next or
    // clears it (the timeline's rule).
    double end = start;
    if (subtitle.end_display_time != 0 && subtitle.end_display_time != UINT32_MAX &&
        subtitle.end_display_time > subtitle.start_display_time) {
        end = base + static_cast<double>(subtitle.end_display_time) / 1000.0;
    } else if (packet->duration > 0) {
        end = start + static_cast<double>(packet->duration) * av_q2d(stream->time_base);
    }
    // A picture put up a moment before the video's first frame is its.
    if (start < 0.0 && (end <= start || end > 0.0)) {
        if (end <= start) end = 0.0;
        start = 0.0;
    }
    std::shared_ptr<SubtitlePicture> picture;
    if (std::isfinite(start) && start >= 0.0) {
        picture = std::make_shared<SubtitlePicture>();
        // The canvas the decoder read from the stream -- a disc's frame --
        // or, where the stream names none, the video's.
        picture->canvasWidth = reader.codec->width > 0 ? reader.codec->width : videoWidth_.load();
        picture->canvasHeight = reader.codec->height > 0 ? reader.codec->height : videoHeight_.load();
        std::size_t pixels = 0;
        for (unsigned index = 0; index < subtitle.num_rects; ++index) {
            const AVSubtitleRect* rect = subtitle.rects[index];
            if (!rect || rect->type != SUBTITLE_BITMAP || !rect->data[0] || !rect->data[1]) continue;
            if (rect->w <= 0 || rect->h <= 0 || rect->x < -kSubtitlePictureSide || rect->y < -kSubtitlePictureSide ||
                rect->x > 4 * kSubtitlePictureSide || rect->y > 4 * kSubtitlePictureSide) {
                continue;
            }
            pixels += static_cast<std::size_t>(rect->w) * static_cast<std::size_t>(rect->h);
            if (pixels > kSubtitlePicturePixels) break;
            SubtitlePiece piece;
            piece.x = rect->x;
            piece.y = rect->y;
            // The palette is 32-bit words in the machine's order, AARRGGBB.
            if (subtitlePieceFromPalette(rect->data[0], rect->linesize[0], rect->w, rect->h,
                                         reinterpret_cast<const std::uint32_t*>(rect->data[1]),
                                         rect->nb_colors, piece)) {
                picture->pieces.push_back(std::move(piece));
            }
        }
    }
    avsubtitle_free(&subtitle);
    if (!std::isfinite(start) || start < 0.0) return;
    std::scoped_lock lock(subtitleMutex_);
    if (subtitlePicturesStream_ != reader.streamIndex) {
        subtitlePictures_.clear();
        subtitlePicturesStream_ = reader.streamIndex;
    }
    // With nothing in it, this is the stream taking its last picture down.
    subtitlePictures_.show(start, end, std::move(picture));
}

void VideoSource::decodeSubtitlePacket(const AVPacket* packet) {
    if (!packet) return;
    const auto reader = std::find_if(subtitleReaders_.begin(), subtitleReaders_.end(),
        [&](const SubtitleReader& candidate) { return candidate.streamIndex == packet->stream_index; });
    if (reader == subtitleReaders_.end()) return;
    if (reader->pictures) {
        decodeSubtitlePicture(*reader, packet);
        return;
    }
    if (subtitleSaturated_ || reader->saturated) return;
    if (!subtitleBudgetAllows(0, true)) return;
    if (packet->size < 0 || static_cast<std::size_t>(packet->size) > kSubtitlePacketBytes) {
        reader->saturated = true;
        appendDiagnostic("Embedded subtitle reader stopped: invalid packet or packet exceeds 1 MiB");
        return;
    }
    AVSubtitle subtitle{};
    int got = 0;
    if (avcodec_decode_subtitle2(reader->codec, &subtitle, &got, packet) < 0 || !got) {
        avsubtitle_free(&subtitle);
        return;
    }
    const std::int64_t pts = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
    if (pts != AV_NOPTS_VALUE) {
        const AVStream* stream = videoFormat_->streams[packet->stream_index];
        // Source time is the video's: counted from where its stream starts.
        const double origin = static_cast<double>(videoStartPts_) *
                              av_q2d(videoFormat_->streams[videoStream_]->time_base);
        const double base = static_cast<double>(pts) * av_q2d(stream->time_base) - origin;
        double start = base + static_cast<double>(subtitle.start_display_time) / 1000.0;
        double end = start;
        if (subtitle.end_display_time != 0 && subtitle.end_display_time != UINT32_MAX) {
            end = base + static_cast<double>(subtitle.end_display_time) / 1000.0;
        } else if (packet->duration > 0) {
            end = start + static_cast<double>(packet->duration) * av_q2d(stream->time_base);
        }
        // A line a moment before the video's first frame still belongs to it.
        if (start < 0.0 && end > 0.0) start = 0.0;
        retainSubtitle(*reader, subtitle, start, end);
    }
    avsubtitle_free(&subtitle);
}

void VideoSource::retainSubtitle(SubtitleReader& reader, const AVSubtitle& subtitle, double start, double end) {
    if (reader.saturated || subtitleSaturated_ || !std::isfinite(start) || !std::isfinite(end) || start < 0.0) return;
    const double startMs = start * 1000.0;
    const double durationMs = end > start ? (end - start) * 1000.0 : 2000.0;
    // INT64_MAX rounds up to 2^63 as a double; use a strict comparison so
    // llround cannot overflow on a container's extreme timestamps.
    constexpr double maximumMs = static_cast<double>(INT64_MAX);
    if (!(startMs < maximumMs) || !(durationMs < maximumMs)) return;
    // Convert/cache one rectangle at a time: there is no unbudgeted batch of
    // cues/events waiting for the output containers' limits to be checked.
    for (unsigned index = 0; index < subtitle.num_rects; ++index) {
        if (!subtitleBudgetAllows(0, true)) break;
        const AVSubtitleRect* rect = subtitle.rects[index];
        if (!rect) continue;
        const bool ass = rect->type == SUBTITLE_ASS;
        const char* raw = ass ? rect->ass : rect->type == SUBTITLE_TEXT ? rect->text : nullptr;
        if (!raw) continue;
        const std::size_t length = strnlen_s(raw, kSubtitleTextBytes + 1);
        if (length > kSubtitleTextBytes) {
            reader.saturated = true;
            appendDiagnostic("Embedded subtitle reader stopped: decoded text exceeds 256 KiB");
            break;
        }
        const std::string_view chunk(raw, length);
        const auto comma = chunk.find(',');
        if (ass && comma == std::string_view::npos) continue;
        SubtitleEvent event;
        event.startMs = std::llround(startMs);
        event.durationMs = std::llround(durationMs);
        // ASS's read order distinguishes intentional layers. A plain
        // decoder's read order resets on seek and must not enter its key.
        std::string key = std::to_string(event.startMs) + ':' + std::to_string(event.durationMs) +
                          (ass ? ":A:" : ":T:");
        key.append(ass && reader.plain ? chunk.substr(comma) : chunk);
        if (reader.seen.contains(key)) continue;
        // The bounded temporary key lets seek replays skip the reservation:
        // duplicates retain nothing. Account before parsing or retaining a
        // new entry. The multiplier covers key + event + wide cue, spare
        // capacity and the lookup index; the fixed charge covers nodes,
        // buckets, timestamps, SSO strings and per-entry metadata.
        const std::size_t charge = 16 * length + 1024;
        if (!subtitleBudgetAllows(charge, true)) break;
        std::optional<SubtitleCue> cue;
        if (ass) {
            cue = cueFromDecodedAss(reader.header, chunk, start, end);
            event.chunk = reader.plain ? std::to_string(reader.readOrder) + std::string(chunk.substr(comma))
                                      : std::string(chunk);
        } else {
            auto text = subtitle_detail::parseMarkup(utf8ToWideText(chunk), false).text;
            if (text.empty()) continue;
            cue = SubtitleCue{start, end > start ? end : start + 2.0, std::move(text), false};
        }
        std::scoped_lock lock(subtitleMutex_);
        for (auto& [streamIndex, track] : subtitleCues_) {
            if (streamIndex == reader.streamIndex && cue) {
                // Behind every line it has, or among them: read after a seek
                // back to a part not played yet.
                const bool last = track.cues.empty() || track.cues.back().start <= cue->start;
                if (insertSubtitleCue(track, std::move(*cue)) && !last) {
                    subtitleStreamOrders_[streamIndex] = nextSubtitleCuesOrder();
                }
                break;
            }
        }
        if (ass) {
            for (auto& text : subtitleEvents_) {
                if (text.streamIndex == reader.streamIndex) {
                    text.events.push_back(std::move(event));
                    break;
                }
            }
            if (reader.plain) ++reader.readOrder;
        }
        reader.seen.insert(std::move(key));
        subtitleRetainedBytes_ += charge;
        ++subtitleRetainedEntries_;
    }
}

bool VideoSource::openVideoInput() {
    const std::string path = wideToUtf8Text(path_);
    videoFormat_ = avformat_alloc_context();
    if (!videoFormat_) {
        setError("Cannot allocate video format context");
        return false;
    }
    videoFormat_->interrupt_callback.callback = &VideoSource::interruptCallback;
    videoFormat_->interrupt_callback.opaque = this;
    videoIo_ = std::make_unique<CachedAvio>(cache_, 0);
    const int attached = videoIo_->attach(videoFormat_);
    if (attached < 0) {
        if (running_) setError("Cannot open NAS cache input: " + ffmpegError(attached));
        return false;
    }
    int result = openInputWithOptions(&videoFormat_, path, options_);
    if (result < 0) {
        if (running_.load()) setError("Cannot open video input: " + ffmpegError(result));
        return false;
    }
    result = avformat_find_stream_info(videoFormat_, nullptr);
    if (result < 0) {
        if (running_.load()) setError("Cannot read stream info: " + ffmpegError(result));
        return false;
    }
    videoStream_ = av_find_best_stream(videoFormat_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (videoStream_ < 0) { setError("No video stream found"); return false; }
    AVStream* stream = videoFormat_->streams[videoStream_];
    {
        // What the audio-track menu lists. The audio worker opens its own
        // input; the container's stream indices are the same on both.
        std::vector<AudioTrackInfo> tracks;
        for (unsigned index = 0; index < videoFormat_->nb_streams; ++index) {
            const AVStream* candidate = videoFormat_->streams[index];
            if (!candidate->codecpar || candidate->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
            AudioTrackInfo info;
            info.streamIndex = static_cast<int>(index);
            info.language = streamTag(candidate, "language");
            info.title = streamTag(candidate, "title");
            if (const char* codecName = avcodec_get_name(candidate->codecpar->codec_id)) info.codec = codecName;
            info.channels = candidate->codecpar->ch_layout.nb_channels;
            info.isDefault = (candidate->disposition & AV_DISPOSITION_DEFAULT) != 0;
            info.commentary = (candidate->disposition & AV_DISPOSITION_COMMENT) != 0;
            tracks.push_back(std::move(info));
        }
        std::scoped_lock lock(mutex_);
        audioTracks_ = std::move(tracks);
    }
    {
        // What the subtitle menu lists, and the stream shown from the
        // start when the owner left the choice to its options.
        std::vector<SubtitleTrackInfo> tracks;
        std::size_t textStreams = 0;
        std::size_t pictureStreams = 0;
        for (unsigned index = 0; index < videoFormat_->nb_streams; ++index) {
            const AVStream* candidate = videoFormat_->streams[index];
            if (!candidate->codecpar || candidate->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE) continue;
            SubtitleTrackInfo info;
            info.streamIndex = static_cast<int>(index);
            info.language = streamTag(candidate, "language");
            info.title = streamTag(candidate, "title");
            if (const char* codecName = avcodec_get_name(candidate->codecpar->codec_id)) info.codec = codecName;
            // Only as many text streams are read as there are readers for;
            // one past them is listed like a stream that cannot be shown.
            info.text = textSubtitleCodec(candidate->codecpar->codec_id) &&
                        textStreams++ < kMaximumSubtitleReaders;
            // A stream of pictures the same, counted by itself.
            info.pictures = !info.text && pictureSubtitleCodec(candidate->codecpar->codec_id) &&
                            pictureStreams++ < kMaximumPictureSubtitleReaders;
            info.isDefault = (candidate->disposition & AV_DISPOSITION_DEFAULT) != 0;
            info.forced = (candidate->disposition & AV_DISPOSITION_FORCED) != 0;
            tracks.push_back(std::move(info));
        }
        const int chosen = options_.chooseSubtitle && !tracks.empty() ? options_.chooseSubtitle(tracks) : -1;
        std::scoped_lock lock(mutex_);
        subtitleTracks_ = std::move(tracks);
        if (!subtitleTrackSet_ && chosen >= 0) shownSubtitleStream_.store(chosen);
    }
    {
        // The faces a fansub script names, which a release brings along as
        // attachments. Matroska reads them with the header; nothing more is
        // read for them. Kept for a server's stream too: the files beside
        // the video come from the server, their fonts only from here.
        auto fonts = std::make_shared<std::vector<SubtitleFont>>();
        std::size_t total = 0;
        for (unsigned index = 0; index < videoFormat_->nb_streams; ++index) {
            const AVStream* candidate = videoFormat_->streams[index];
            if (!candidate->codecpar || candidate->codecpar->codec_type != AVMEDIA_TYPE_ATTACHMENT ||
                !candidate->codecpar->extradata || candidate->codecpar->extradata_size <= 0 ||
                !fontAttachment(candidate)) {
                continue;
            }
            const auto size = static_cast<std::size_t>(candidate->codecpar->extradata_size);
            if (total + size > kMaximumFontBytes) break;
            total += size;
            SubtitleFont font;
            if (const AVDictionaryEntry* name = av_dict_get(candidate->metadata, "filename", nullptr, 0)) {
                font.name = name->value;
            }
            font.data.assign(reinterpret_cast<const char*>(candidate->codecpar->extradata), size);
            fonts->push_back(std::move(font));
        }
        if (!fonts->empty()) {
            appendDiagnostic(std::to_string(fonts->size()) + " font(s) attached to the video, " +
                             std::to_string(total / 1024) + " KiB");
        }
        colourMatrix_.store(static_cast<int>(videoColourMatrix(stream->codecpar)));
        std::scoped_lock lock(mutex_);
        fonts_ = std::move(fonts);
    }
    for (unsigned index = 0; index < videoFormat_->nb_streams; ++index) {
        videoFormat_->streams[index]->discard =
            static_cast<int>(index) == videoStream_ ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    }
    openSubtitleDecoders();
    const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!codec) { setError("No FFmpeg decoder for this codec"); return false; }

    bool codecOffersD3D11 = false;
    for (int index = 0;; ++index) {
        const AVCodecHWConfig* config = avcodec_get_hw_config(codec, index);
        if (!config) break;
        if (config->device_type == AV_HWDEVICE_TYPE_D3D11VA &&
            (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) {
            codecOffersD3D11 = true;
            break;
        }
    }
    usingHardware_ = decodeMode_ != DecodeMode::Software && codecOffersD3D11;
    if (decodeMode_ == DecodeMode::Hardware && !codecOffersD3D11) {
        setError("This codec does not offer a D3D11VA decoder");
        return false;
    }
    if (decodeMode_ != DecodeMode::Software && !codecOffersD3D11) {
        // Automatic silently used software here, which looks identical from
        // the outside to hardware decoding that is merely slow.
        appendDiagnostic(std::string("No D3D11VA configuration for ") + codec->name +
                         "; Auto is using software decode");
    }
    if (usingHardware_) {
        hardwareDevice_ = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
        if (!hardwareDevice_) { setError("Cannot allocate D3D11VA device context"); return false; }
        auto* base = reinterpret_cast<AVHWDeviceContext*>(hardwareDevice_->data);
        auto* d3d = reinterpret_cast<AVD3D11VADeviceContext*>(base->hwctx);
        d3d->device = device_;
        d3d->device->AddRef();
        d3d->device_context = deviceContext_;
        d3d->device_context->AddRef();
        d3d->lock = lockD3D;
        d3d->unlock = unlockD3D;
        d3d->lock_ctx = deviceMutex_;
        d3d->BindFlags = D3D11_BIND_DECODER;
        result = av_hwdevice_ctx_init(hardwareDevice_);
        if (result < 0) {
            if (decodeMode_ == DecodeMode::Hardware) {
                setError("Cannot initialize shared D3D11VA device: " + ffmpegError(result));
                return false;
            }
            appendDiagnostic("D3D11VA initialization failed; Auto is using software decode");
            av_buffer_unref(&hardwareDevice_);
            usingHardware_ = false;
        }
    }

    videoCodec_ = avcodec_alloc_context3(codec);
    if (!videoCodec_ || avcodec_parameters_to_context(videoCodec_, stream->codecpar) < 0) {
        setError("Cannot allocate video codec context"); return false;
    }
    if (usingHardware_) {
        videoCodec_->hw_device_ctx = av_buffer_ref(hardwareDevice_);
        videoCodec_->get_format = decodeMode_ == DecodeMode::Hardware
            ? chooseD3D11Format : chooseD3D11OrSoftware;
    }
    videoCodec_->thread_count = decodeThreadBudget(
        std::thread::hardware_concurrency(), decodeMode_ == DecodeMode::Hardware);
    if (usingHardware_) {
        // A D3D11VA pool is one texture array of a fixed size, decided when the
        // decoder initializes it and sized for the codec's own reference
        // frames. Every frame this class queues pins one of those slices, so
        // without telling the decoder how many the application intends to hold,
        // a queue deep enough to be useful starves the decoder that fills it.
        // Declaring them here has the pool allocated large enough instead, which
        // is what lets the queue stay a real jitter buffer rather than being
        // shrunk until it stops competing with the decoder.
        videoCodec_->extra_hw_frames =
            static_cast<int>(kMaxHardwareFrames) + kHeldHardwareFrames;
    }
    result = avcodec_open2(videoCodec_, codec, nullptr);
    if (result < 0) {
        setError(std::string(usingHardware_ ? "D3D11VA" : "Software") +
                 " decoder unavailable: " + ffmpegError(result));
        return false;
    }
    decodeFrame_ = av_frame_alloc();
    if (!decodeFrame_) { setError("Cannot allocate video frame"); return false; }
    videoSeekFallbackFrame_ = av_frame_alloc();
    if (!videoSeekFallbackFrame_) {
        setError("Cannot allocate final seek fallback frame");
        return false;
    }
    streamQuarterTurns_ = streamDisplayTurns(stream);
    {
        // This is setup, not proof of the path used by returned frames:
        // Automatic may fall back after D3D11VA was initially selected.
        std::ostringstream summary;
        summary << "Decoder setup " << codec->name << ' ' << videoCodec_->width << 'x'
                 << videoCodec_->height << ' '
                 << (usingHardware_ ? (decodeMode_ == DecodeMode::Hardware
                         ? "D3D11VA-required" : "D3D11VA-preferred") : "software")
                 << " threads=" << videoCodec_->thread_count;
        // A picture stored on its side or on its head, and the turn
        // clockwise that stands it upright.
        if (streamQuarterTurns_ != 0) summary << " turned=" << streamQuarterTurns_ * 90;
        appendDiagnostic(summary.str());
    }
    if (const AVPacketSideData* record = av_packet_side_data_get(
            stream->codecpar->coded_side_data, stream->codecpar->nb_coded_side_data, AV_PKT_DATA_DOVI_CONF);
        record && record->size >= sizeof(AVDOVIDecoderConfigurationRecord)) {
        const auto* dolby = reinterpret_cast<const AVDOVIDecoderConfigurationRecord*>(record->data);
        const bool undecoded = dolbyVisionNeedsItsOwnDecoding(dolby->dv_profile, dolby->dv_bl_signal_compatibility_id);
        std::ostringstream summary;
        summary << "Dolby Vision profile " << static_cast<int>(dolby->dv_profile) << ", base layer compatibility "
                << static_cast<int>(dolby->dv_bl_signal_compatibility_id)
                << (undecoded ? ": no HDR10, HLG or SDR base layer, which this player cannot decode; "
                                "its colours will be wrong"
                              : ": played as its base layer");
        appendDiagnostic(summary.str());
        undecodedDolbyVision_.store(undecoded ? dolby->dv_profile : 0);
    }
    videoStartPts_ = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
    videoWidth_.store(std::max(0, videoCodec_->width));
    videoHeight_.store(std::max(0, videoCodec_->height));
    // Until a frame is shown: the container's ratio (Matroska's display size,
    // MP4's pasp), else the one the stream info read from the bitstream.
    // And the container's turn, which stands a phone's picture upright.
    const AVRational sampleAspect = av_guess_sample_aspect_ratio(videoFormat_, stream, nullptr);
    videoQuarterTurns_.store(streamQuarterTurns_);
    videoDisplayAspect_.store(turnedAspect(
        displayAspect(videoCodec_->width, videoCodec_->height,
                      static_cast<float>(pixelAspectRatio(sampleAspect.num, sampleAspect.den))),
        streamQuarterTurns_));
    if (videoFormat_->duration != AV_NOPTS_VALUE) {
        duration_.store(static_cast<double>(videoFormat_->duration) / AV_TIME_BASE);
    }
    return true;
}

void VideoSource::closeVideoInput() {
    av_frame_free(&decodeFrame_);
    av_frame_free(&videoSeekFallbackFrame_);
    closeSubtitleDecoders();
    avcodec_free_context(&videoCodec_);
    av_buffer_unref(&hardwareDevice_);
    sws_freeContext(sws_);
    sws_ = nullptr;
    if (videoFormat_) avformat_close_input(&videoFormat_);
    videoIo_.reset();
    videoStream_ = -1;
}

void VideoSource::videoWorkerMain() {
    if (!openVideoInput()) {
        stopRunning();
        if (cache_) cache_->stop();
        cv_.notify_all();
        return;
    }
    ready_.store(true);
    bool firstPacket = true;
    AVPacket* packet = av_packet_alloc();
    if (!packet) {
        setError("Cannot allocate video packet");
        stopRunning();
        if (cache_) cache_->stop();
        cv_.notify_all();
        return;
    }
    while (running_.load()) {
        double target = 0;
        bool seek = false;
        bool showKeyframePreview = false;
        bool keyframe = false;
        int direction = 0;
        std::uint64_t seekGeneration{};
        {
            std::scoped_lock lock(mutex_);
            if (videoSeekPending_) {
                target = videoSeekTarget_;
                showKeyframePreview = videoSeekPreviewRequested_;
                keyframe = videoSeekKeyframeRequested_;
                direction = videoSeekDirectionRequested_;
                seekGeneration = pendingVideoSeekGeneration_;
                videoSeekPending_ = false;
                seek = true;
            }
        }
        if (seek) {
            decodingVideoSeekGeneration_ = seekGeneration;
            videoIo_->clearError();
            clearInputReadError(videoFormat_);
            // A read that fails at the new place is the first of its run.
            videoReadRetries_ = 0;
            if (!handleVideoSeek(target, showKeyframePreview, keyframe, direction)) break;
        } else if (videoStartProbe_ == StartProbe::Wanted) {
            if (!beginStartProbe()) break;
        } else if (videoStartProbe_ == StartProbe::Found) {
            // The stream decodes; what the seek met was damage. It goes on
            // from its target again, under the rules for a stream that has
            // given a frame. The errors the look met before its frame go in
            // the log ahead of this line, not into the closing line of the
            // decoding from the target, which would put them there.
            logPassedOverErrors(videoDecodeErrors_, true);
            std::ostringstream line;
            line << "A frame decodes from the start of the stream; the seek to " << std::fixed
                 << std::setprecision(2) << lastVideoSeek_.seconds << " s goes on: " << wideToUtf8Text(path_);
            appendDiagnostic(line.str());
            const auto resumed = lastVideoSeek_;
            if (!handleVideoSeek(resumed.seconds, resumed.showKeyframePreview, resumed.keyframe, resumed.direction)) {
                break;
            }
        }
        if (!waitForVideoCapacity()) break;
        int result = av_read_frame(videoFormat_, packet);
        {
            std::scoped_lock lock(mutex_);
            if (videoSeekPending_) { av_packet_unref(packet); continue; }
        }
        // An end of the stream that a failed read made is the failed read.
        if (result == AVERROR_EOF) {
            if (const int failed = inputReadError(videoFormat_)) result = failed;
        }
        if (result == AVERROR_EOF) {
            if (!decodeVideoPacket(nullptr)) break;
            logPassedOverErrors(videoDecodeErrors_, true);
            // Every packet refused and not one frame decoded since the file
            // was opened, in fewer errors than the run that ends such a
            // stream on the way: a short clip damaged throughout, or Hardware
            // mode on a profile D3D11VA does not take. Ending quietly would
            // leave the pane black with nothing said, and a seek barrier
            // waiting on it. Only when decoding began at the stream's start:
            // from a seek's target it may only have met damage, and the start
            // is decoded first to tell.
            if (videoFramesDecoded_.load() == 0 && !videoDecodeErrors_.last.empty()) {
                const std::string error = videoDecodeErrors_.last + "; no frame decoded before the end of the stream";
                if (videoDecodeFromStart_) {
                    setError(error);
                    break;
                }
                wantStartProbe(error);
            }
            if (videoStartProbe_ != StartProbe::None) continue;
            // A duration endpoint is just outside the final half-open frame
            // interval. It may also be later than the last video timestamp
            // when the container duration includes audio or padding. Promote
            // the last hidden preroll frame so an end seek still completes.
            if (videoSeekTargetPtsValid_ && videoSeekFallbackFrame_ &&
                videoSeekFallbackFrame_->format >= 0 &&
                videoSeekFallbackGeneration_ == decodingVideoSeekGeneration_ &&
                !pushVideoFrame(videoSeekFallbackFrame_, true)) {
                break;
            }
            if ((videoSeekTargetPtsValid_ || videoSeekLandingPending_) && decodingVideoSeekGeneration_ != 0 &&
                !endSeekWithHeldFrame()) {
                break;
            }
            eof_.store(true);
            std::unique_lock lock(mutex_);
            cv_.wait_for(lock, std::chrono::milliseconds(100), [&] { return !running_.load() || videoSeekPending_; });
            continue;
        }
        if (result < 0) {
            if (!running_.load() || !retryVideoRead(result)) break;
            continue;
        }
        if (packet->stream_index == videoStream_ && firstPacket && cache_) {
            auto bitrate = videoFormat_->bit_rate;
            if (bitrate <= 0 && duration_ > 0 && cache_->size() > 0) {
                const long double estimate = static_cast<long double>(cache_->size()) * 8 / duration_.load();
                const auto maximum = std::numeric_limits<std::int64_t>::max();
                bitrate = estimate >= static_cast<long double>(maximum)
                    ? maximum : static_cast<std::int64_t>(estimate);
            }
            cache_->configure(bitrate);
            cache_->prime();
            std::scoped_lock lock(mutex_);
            if (videoSeekPending_) { av_packet_unref(packet); continue; }
            firstPacket = false;
        }
        if (packet->stream_index == videoStream_ && videoSkipToKeyframe_) {
            // Read ahead of the keyframe the seek lands on, for the lines
            // already on screen there: the video before it is passed over.
            const auto timestamp = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
            if (!(packet->flags & AV_PKT_FLAG_KEY) || timestamp == AV_NOPTS_VALUE ||
                timestamp < videoSkipUntilPts_) {
                av_packet_unref(packet);
                continue;
            }
            videoSkipToKeyframe_ = false;
        }
        if (packet->stream_index == videoStream_ && !decodeVideoPacket(packet)) {
            av_packet_unref(packet);
            break;
        }
        if (packet->stream_index != videoStream_ && !subtitleReaders_.empty()) decodeSubtitlePacket(packet);
        av_packet_unref(packet);
    }
    // However the worker stops -- closed, the next file, a read, a seek or a
    // picture failing -- the errors held back go in the log, after whatever
    // ended it; a decode error that ends the pane has had them written ahead.
    logPassedOverErrors(videoDecodeErrors_, true);
    av_packet_free(&packet);
    if (!eof_.load()) {
        stopRunning();
        if (cache_) cache_->stop();
        cv_.notify_all();
    }
}

unsigned VideoSource::videoQueueCapacity() const {
    std::scoped_lock lock(mutex_);
    return videoQueueCapacityLocked();
}

unsigned VideoSource::videoQueueCapacityLocked() const {
    if (!usingHardware_) return static_cast<unsigned>(kMaxSoftwareFrames);
    return static_cast<unsigned>(vfxLookahead_ && !vfxCopyFailed_ ? kVfxLookaheadFrames : kMaxHardwareFrames);
}

bool VideoSource::waitForVideoCapacity() {
    // usingHardware_ is settled by openVideoInput() before this worker starts
    // reading packets, and only this thread touches it. Automatic mode may
    // still deliver software frames under this flag; the smaller queue is the
    // safe side of that, costing a little jitter tolerance rather than risking
    // a starved surface pool.
    std::unique_lock lock(mutex_);
    if (videoQueue_.size() >= videoQueueCapacityLocked()) videoCapacityWaits_.fetch_add(1);
    cv_.wait(lock, [&] {
        return !running_.load() || videoSeekPending_ || videoQueue_.size() < videoQueueCapacityLocked();
    });
    return running_.load();
}

// A read that fails -- the share dropped out, the server closed the
// connection, the Wi-Fi roamed -- ended the pane until 2026-11-24: its last
// picture stayed up for good, though the same file opened again at once. The
// input is opened afresh instead (reopenInput), sought back and read again,
// a few times over half a minute: to where the seek under way began, or the look at the stream's
// start, or, playing, to the keyframe before the last frame queued, what was
// shown already being decoded again on the way and not shown twice. A stream
// away for a while goes on from where the owner's clock is by then. A frame
// queued ends the run of failures; one that fails at the same place every
// time queues none, and ends the pane as before when the tries are spent.
bool VideoSource::retryVideoRead(int result) {
    AVStream* stream = videoFormat_->streams[videoStream_];
    while (running_.load()) {
        const auto now = std::chrono::steady_clock::now();
        if (videoReadRetries_ == 0) videoReadFailedAt_ = now;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - videoReadFailedAt_).count();
        const auto delay = transientReadError(result)
            ? readRetryDelayMs(videoReadRetries_ + 1, elapsed) : std::nullopt;
        if (!delay) {
            setError("Video read error: " + ffmpegError(result));
            return false;
        }
        ++videoReadRetries_;
        appendDiagnostic("Video read failed (" + ffmpegError(result) + "); trying again in " +
                         std::to_string(*delay) + " ms (try " + std::to_string(videoReadRetries_) + "): " +
                         wideToUtf8Text(path_));
        {
            std::unique_lock lock(mutex_);
            cv_.wait_for(lock, std::chrono::milliseconds(*delay), [&] {
                return !running_.load() || videoSeekPending_;
            });
            if (!running_.load()) return false;
            // The seek asked for reads from its own place.
            if (videoSeekPending_) return true;
        }
        result = reopenInput(&videoFormat_, wideToUtf8Text(path_), options_);
        if (result < 0) continue;
        stream = videoFormat_->streams[videoStream_];
        const bool probing = videoStartProbe_ != StartProbe::None;
        const bool startOver = !probing &&
            (videoSeekTargetPtsValid_ || videoSeekLandingPending_ || !videoLastQueuedPts_);
        std::int64_t from = videoStartPts_;
        std::int64_t asked = videoStartPts_;
        if (startOver) {
            from = streamTimestampForSeconds(
                lastVideoSeek_.seconds, videoStartPts_, stream->time_base.num, stream->time_base.den);
        } else if (!probing) {
            from = *videoLastQueuedPts_;
            const double seconds = videoAskedSeconds_.load(std::memory_order_relaxed);
            if (std::isfinite(seconds) && seconds > 0.0) {
                asked = streamTimestampForSeconds(
                    seconds, videoStartPts_, stream->time_base.num, stream->time_base.den);
                from = std::max(from, asked);
            }
        }
        // The seek puts the demuxer in step, whatever the failed read left
        // of one that was not opened again.
        result = av_seek_frame(videoFormat_, videoStream_,
                               videoSeekDecodeTargetPts(from, videoStartPts_, stream->duration),
                               AVSEEK_FLAG_BACKWARD);
        if (result < 0) continue;
        if (probing) {
            videoStartProbe_ = StartProbe::Wanted;
            return true;
        }
        if (startOver) {
            // Nothing of this seek is on screen but, at most, its preview.
            const auto again = lastVideoSeek_;
            return handleVideoSeek(again.seconds, again.showKeyframePreview && !videoLastQueuedPts_,
                                   again.keyframe, again.direction);
        }
        avcodec_flush_buffers(videoCodec_);
        videoDecodeErrors_.restartRun();
        logPassedOverErrors(videoDecodeErrors_, true);
        // The lines read again are known by what they say, and kept once.
        for (auto& reader : subtitleReaders_) avcodec_flush_buffers(reader.codec);
        videoSkipToKeyframe_ = false;
        videoResumeAfterPts_ = *videoLastQueuedPts_;
        videoResumeAtPts_ = asked;
        videoResumeGate_ = true;
        return true;
    }
    return false;
}

bool VideoSource::handleVideoSeek(double seconds, bool showKeyframePreview, bool keyframe, int direction) {
    // A seek replaces any look at the stream's start, and is the one the
    // next look returns to.
    videoStartProbe_ = StartProbe::None;
    lastVideoSeek_ = {seconds, showKeyframePreview, keyframe, direction};
    AVStream* stream = videoFormat_->streams[videoStream_];
    const double timeBase = av_q2d(stream->time_base);
    const auto target = streamTimestampForSeconds(
        seconds, videoStartPts_, stream->time_base.num, stream->time_base.den);
    // Seek from at most the last video-stream tick: some demuxers reject EOF
    // itself, and the requested container position may be later because audio
    // or padding outlives video. The exact gate below deliberately retains the
    // original target so EOF can promote the true final frame.
    auto demuxTarget = videoSeekDecodeTargetPts(
        target, videoStartPts_, stream->duration);
    if (demuxTarget == target && duration_.load() > 0.0 &&
        seconds >= duration_.load() - timeBase) {
        demuxTarget = std::max(videoStartPts_, demuxTarget - 1);
    }
    // A forward keyframe step takes the keyframe at or after the target;
    // past the last one, the one before it.
    const int flags = keyframe && direction > 0 ? 0 : AVSEEK_FLAG_BACKWARD;
    int result = av_seek_frame(videoFormat_, videoStream_, demuxTarget, flags);
    if (result < 0 && flags == 0) {
        result = av_seek_frame(videoFormat_, videoStream_, demuxTarget, AVSEEK_FLAG_BACKWARD);
    }
    if (result < 0) {
        { std::scoped_lock lock(mutex_); if (videoSeekPending_) return true; }
        if (running_.load()) setError("Video seek failed: " + ffmpegError(result));
        return false;
    }
    av_frame_unref(videoSeekFallbackFrame_);
    videoSeekFallbackGeneration_ = 0;
    // Nothing of the new place has been queued, and a read retried goes on
    // from this seek, not from where the stream was before it.
    videoLastQueuedPts_.reset();
    videoResumeGate_ = false;
    avcodec_flush_buffers(videoCodec_);
    // The errors before the seek were for packets it has left behind.
    videoDecodeErrors_.restartRun();
    logPassedOverErrors(videoDecodeErrors_, true);
    videoDecodeFromStart_ = seconds <= 0.0;
    for (auto& reader : subtitleReaders_) avcodec_flush_buffers(reader.codec);
    // The text read so far is kept and known again by what it says; the
    // pictures are of the place left behind, and those of the new place
    // are read again.
    bool subtitlesRead = false;
    {
        std::scoped_lock lock(subtitleMutex_);
        subtitlePictures_.clear();
        const int shown = shownSubtitleStream_.load();
        // A stream of pictures costs a seek its read-ahead only while it
        // is the one shown.
        subtitlesRead = !subtitleEvents_.empty() ||
                        std::find(subtitlePictureStreams_.begin(), subtitlePictureStreams_.end(), shown) !=
                            subtitlePictureStreams_.end();
    }
    videoSkipToKeyframe_ = false;
    if (subtitlesRead && std::strstr(videoFormat_->iformat->name, "matroska")) {
        // Matroska keeps a subtitle line in the cluster of its first moment,
        // so a seek that starts reading at a keyframe never sees the line
        // being spoken there. Where the container's index says which
        // keyframe the seek landed on, start a few seconds before it and
        // pass the video over until that keyframe comes; the subtitle
        // packets on the way are read. Without the index the seek stands
        // as it is.
        const int entry = av_index_search_timestamp(stream, demuxTarget, flags);
        const AVIndexEntry* indexed = entry >= 0 ? avformat_index_get_entry(stream, entry) : nullptr;
        // Taken by value: the entry is FFmpeg's only until the next call on
        // the stream, and the next call is the seek below.
        const std::int64_t landed = indexed ? indexed->timestamp : AV_NOPTS_VALUE;
        if (landed != AV_NOPTS_VALUE) {
            double lead = kSubtitlePrerollSeconds;
            if (videoFormat_->bit_rate > 0) {
                lead = std::clamp(kSubtitlePrerollBits / static_cast<double>(videoFormat_->bit_rate),
                                  kSubtitlePrerollMinimumSeconds, kSubtitlePrerollSeconds);
            }
            const std::int64_t preroll = static_cast<std::int64_t>(lead / timeBase);
            const std::int64_t early = std::max(videoStartPts_, landed - preroll);
            // Nothing earlier to read from when it landed on the first frame.
            if (early < landed) {
                if (av_seek_frame(videoFormat_, videoStream_, early, AVSEEK_FLAG_BACKWARD) >= 0) {
                    videoSkipToKeyframe_ = true;
                    // The keyframe is known by its time; a rounding of that
                    // time between the index and the packet -- Matroska
                    // counts in milliseconds -- must not let it pass.
                    videoSkipUntilPts_ = landed - static_cast<std::int64_t>(0.002 / timeBase);
                } else if (av_seek_frame(videoFormat_, videoStream_, demuxTarget, flags) < 0) {
                    av_seek_frame(videoFormat_, videoStream_, demuxTarget, AVSEEK_FLAG_BACKWARD);
                }
            }
        }
    }
    videoSeekLandingPending_ = keyframe;
    if (keyframe) {
        // Landing on the keyframe itself: no gate and no preroll; the first
        // frame decoded is the frame, wherever it is.
        videoSeekTargetPtsValid_ = false;
        videoSeekPreviewPending_ = false;
        videoFastDecodeUntil_ = -1.0;
        videoCodec_->skip_frame = AVDISCARD_DEFAULT;
        videoCodec_->skip_idct = AVDISCARD_DEFAULT;
        videoCodec_->skip_loop_filter = AVDISCARD_DEFAULT;
        eof_.store(false);
        return true;
    }
    // FFmpeg seeks to the preceding keyframe. Decode those dependency frames,
    // but never publish them: otherwise the renderer visibly fast-forwards
    // from the keyframe (sometimes the beginning of the file) to the target.
    // The exact gate is the target PTS itself. pushVideoFrame uses each frame's
    // presentation duration to decide whether its interval has reached it;
    // unlike the old fixed 50ms gate, this is correct for both low and high
    // frame rates.
    videoSeekTargetPts_ = target;
    videoSeekTargetPtsValid_ = true;
    videoSeekPreviewPending_ = showKeyframePreview;
    videoFastDecodeUntil_ = -1.0;
    videoCodec_->skip_frame = AVDISCARD_DEFAULT;
    videoCodec_->skip_idct = AVDISCARD_DEFAULT;
    videoCodec_->skip_loop_filter = AVDISCARD_DEFAULT;
    videoFastDecodeUntil_ = videoSeekFastDecodeUntilSeconds(
        demuxTarget, videoStartPts_, timeBase, kSeekQualityPrerollSeconds);
    if (videoFastDecodeUntil_ >= 0.0) {
        // None of these frames is rendered, and a non-reference frame by
        // definition reconstructs nothing that follows it, so the whole
        // preroll can skip them. Full quality is restored shortly before the
        // destination so the frame that is actually shown is decoded from a
        // complete stream.
        //
        // This is the dominant cost of a seek. The distance from the preceding
        // keyframe, not the speed of any one frame, is what makes a seek slow:
        // on 4K H.264 with a ten-second keyframe gap, hardware decoding still
        // needed almost three seconds to reach the target.
        // Use the clamped video target, not the container request. Otherwise a
        // container whose audio/padding extends beyond video can leave
        // AVDISCARD_NONREF enabled all the way to EOF and make the fallback a
        // stale reference frame instead of the true last presentation frame.
        videoCodec_->skip_frame = AVDISCARD_NONREF;
        if (!usingHardware_) {
            // Both stages run on the CPU, so they mean nothing to a hardware
            // decoder; skipping a frame there keeps the packet off the GPU
            // decoder entirely, which is where the saving comes from.
            videoCodec_->skip_idct = AVDISCARD_NONREF;
            videoCodec_->skip_loop_filter = AVDISCARD_ALL;
        }
    }
    eof_.store(false);
    return true;
}

// A packet the decoder could not use: a slice or picture header damaged in
// reception, or a stretch of a download that never came. FFmpeg drops it
// and decodes the next one, making up what was lost, and the pane plays on
// as other players do; until 2026-10-26 the first such error ended the
// pane for good, its sound too. Running out of memory still ends it, and so
// does a run of errors while not one frame has been decoded since the
// decoder was opened (for the sound, a run covering ten seconds of the
// stream). Once a frame has come the decoder is known to work on this
// stream, and a hole of any length is played across.
std::optional<std::string> VideoSource::passOverDecodeError(DecodeErrors& errors, std::string error, int result,
                                                            double seconds, bool frameDecoded) const {
    // The errors held back go in the log ahead of the one that ends it all.
    if (result == AVERROR(ENOMEM)) {
        logPassedOverErrors(errors, true);
        return error;
    }
    if (errors.run < std::numeric_limits<int>::max()) ++errors.run;
    if (std::isfinite(seconds)) {
        errors.runFrom = std::isfinite(errors.runFrom) ? std::min(errors.runFrom, seconds) : seconds;
        errors.runTo = std::isfinite(errors.runTo) ? std::max(errors.runTo, seconds) : seconds;
    }
    // A run with no times to measure it by goes by its count alone.
    const bool timed = errors.runSeconds > 0.0 && std::isfinite(errors.runFrom);
    if (errors.run >= kDecodeErrorLimit && !frameDecoded &&
        (!timed || errors.runTo - errors.runFrom >= errors.runSeconds)) {
        logPassedOverErrors(errors, true);
        std::ostringstream reason;
        reason << error << "; " << errors.run << " errors in a row";
        if (timed) reason << " over " << std::fixed << std::setprecision(2) << errors.runTo - errors.runFrom << " s";
        reason << " and no frame decoded";
        return reason.str();
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - errors.logged >= std::chrono::seconds(1)) {
        std::ostringstream line;
        line << std::fixed << std::setprecision(2) << error;
        if (std::isfinite(seconds)) line << " near " << seconds << " s";
        line << ", playing on";
        if (errors.unlogged > 0) {
            line << " (" << errors.unlogged + 1 << " since the last such line";
            if (std::isfinite(errors.unloggedFrom)) line << ", from " << errors.unloggedFrom << " s";
            line << ')';
        }
        appendDiagnostic(line.str() + ": " + wideToUtf8Text(path_));
        errors.logged = now;
        errors.unlogged = 0;
        errors.unloggedFrom = errors.unloggedTo = std::numeric_limits<double>::quiet_NaN();
    } else {
        // Held back, and written out with the next line, or once the run
        // of them ends: a hole is read through far quicker than a second,
        // nothing in it decoding to hold the worker back.
        ++errors.unlogged;
        if (std::isfinite(seconds)) {
            if (!std::isfinite(errors.unloggedFrom)) errors.unloggedFrom = seconds;
            errors.unloggedTo = seconds;
        }
    }
    errors.last = std::move(error);
    return std::nullopt;
}

void VideoSource::logPassedOverErrors(DecodeErrors& errors, bool now) const {
    if (errors.unlogged == 0) return;
    const auto at = std::chrono::steady_clock::now();
    if (!now && at - errors.logged < std::chrono::seconds(1)) return;
    std::ostringstream line;
    line << std::fixed << std::setprecision(2) << errors.unlogged << " more decode error"
         << (errors.unlogged > 1 ? "s" : "") << " passed over";
    if (std::isfinite(errors.unloggedFrom) && errors.unloggedTo > errors.unloggedFrom) {
        line << " from " << errors.unloggedFrom << " s up to " << errors.unloggedTo << " s";
    } else if (std::isfinite(errors.unloggedTo)) {
        line << " near " << errors.unloggedTo << " s";
    }
    line << ", the last: " << errors.last << ": " << wideToUtf8Text(path_);
    appendDiagnostic(line.str());
    errors.logged = at;
    errors.unlogged = 0;
    errors.unloggedFrom = errors.unloggedTo = std::numeric_limits<double>::quiet_NaN();
}

bool VideoSource::passOverVideoDecodeError(const char* what, int result, const AVPacket* packet) {
    double seconds = std::numeric_limits<double>::quiet_NaN();
    const std::int64_t timestamp = !packet ? AV_NOPTS_VALUE
        : packet->dts != AV_NOPTS_VALUE ? packet->dts : packet->pts;
    if (timestamp != AV_NOPTS_VALUE) {
        // With frame threads the packet that failed may be a few before it.
        seconds = static_cast<double>(timestamp - videoStartPts_) *
            av_q2d(videoFormat_->streams[videoStream_]->time_base);
    }
    const auto fatal = passOverDecodeError(videoDecodeErrors_, std::string(what) + ": " + ffmpegError(result),
                                           result, seconds, videoFramesDecoded_.load() != 0);
    if (!fatal) return true;
    // From a seek's target, a run with no frame may be damage that the
    // stream's start does not share: that is decoded first to tell.
    if (result != AVERROR(ENOMEM) && !videoDecodeFromStart_) {
        wantStartProbe(*fatal);
        return true;
    }
    setError(*fatal);
    return false;
}

// Not one frame decoded since the file was opened, but decoding began at a
// seek's target: the opening seek of a pane added to a running deck, an Emby
// resume, a playlist's next file or every pane reopened after device
// recovery, as well as a seek. That target may lie in a hole of a partial
// download, or in a last GOP whose keyframe is damaged, in a stream that
// decodes everywhere else; until 2026-10-26 the pane was ended there for
// good, as if nothing in it decoded. Its start is decoded instead, nothing
// of it shown: a frame there, and the seek goes on from its target, under
// the rules for a stream that has given a frame; none, and the stream
// cannot be decoded, which ends the pane as it would have from the start.
void VideoSource::wantStartProbe(const std::string& error) {
    if (videoStartProbe_ != StartProbe::None) return;
    logPassedOverErrors(videoDecodeErrors_, true);
    std::ostringstream line;
    line << error << " (decoding from " << std::fixed << std::setprecision(2) << lastVideoSeek_.seconds
         << " s); trying the start of the stream: " << wideToUtf8Text(path_);
    appendDiagnostic(line.str());
    videoStartProbe_ = StartProbe::Wanted;
}

bool VideoSource::beginStartProbe() {
    const int result = av_seek_frame(videoFormat_, videoStream_, videoStartPts_, AVSEEK_FLAG_BACKWARD);
    if (result < 0) {
        { std::scoped_lock lock(mutex_); if (videoSeekPending_) return true; }
        if (running_.load()) setError("Video seek failed: " + ffmpegError(result));
        return false;
    }
    avcodec_flush_buffers(videoCodec_);
    videoDecodeErrors_.restartRun();
    logPassedOverErrors(videoDecodeErrors_, true);
    videoSkipToKeyframe_ = false;
    videoResumeGate_ = false;
    videoFastDecodeUntil_ = -1.0;
    videoCodec_->skip_frame = AVDISCARD_DEFAULT;
    videoCodec_->skip_idct = AVDISCARD_DEFAULT;
    videoCodec_->skip_loop_filter = AVDISCARD_DEFAULT;
    videoDecodeFromStart_ = true;
    videoStartProbe_ = StartProbe::Running;
    return true;
}

// A seek that reaches the end of the stream with no frame at its target and
// none before it to fall back on: the keyframe it starts from was damaged,
// and nothing after it decodes. The picture on screen stays up anyway, so it
// stands as the seek's exact frame, which is what lets a seek barrier
// waiting on this pane go; until 2026-10-26 the barrier held every pane for
// its 30 s timeout. With no picture on screen, the seek is marked as ended
// without a frame, and the barrier waits for none from it. Either way
// QuadDeck.log says so: nothing else would tell why the pane shows no
// picture for the seek, or one from before its target.
bool VideoSource::endSeekWithHeldFrame() {
    videoSeekLandingPending_ = false;
    std::shared_ptr<const HardwareVideoFrame> held;
    {
        std::scoped_lock lock(mutex_);
        held = heldFrame_;
    }
    std::ostringstream line;
    line << std::fixed << std::setprecision(2) << "The seek to " << lastVideoSeek_.seconds
         << " s reached the end of the stream with no frame of its own; ";
    if (!held || !held->ownerFrame) {
        videoSeekTargetPtsValid_ = false;
        videoSeekPreviewPending_ = false;
        {
            std::scoped_lock lock(mutex_);
            // Not for a seek a newer one has replaced.
            if (videoSeekPending_) return true;
            seekEndedWithoutFrame_.store(decodingVideoSeekGeneration_, std::memory_order_release);
        }
        line << "no picture is up to stand in, and the seek barrier waits for none from it: " << wideToUtf8Text(path_);
        appendDiagnostic(line.str());
        return true;
    }
    // The picture's own AVFrame, which only references its pixels: the
    // D3D11VA surface is referenced again, and software pixels converted
    // again, as for the end-of-stream fallback.
    if (!pushVideoFrame(held->ownerFrame, true)) return false;
    // Not for a seek a newer one has replaced, which queues nothing.
    if (exactSeekReadyGeneration_.load(std::memory_order_acquire) == decodingVideoSeekGeneration_) {
        line << "the picture up, at " << held->pts << " s, stands as its frame: " << wideToUtf8Text(path_);
        appendDiagnostic(line.str());
    }
    return true;
}

bool VideoSource::decodeVideoPacket(const AVPacket* packet) {
    if (packet && videoFastDecodeUntil_ >= 0.0) {
        const auto timestamp = packet->dts != AV_NOPTS_VALUE ? packet->dts : packet->pts;
        if (timestamp == AV_NOPTS_VALUE) {
            videoFastDecodeUntil_ = -1.0;
        } else {
            const double seconds = static_cast<double>(timestamp - videoStartPts_) *
                av_q2d(videoFormat_->streams[videoStream_]->time_base);
            if (seconds >= videoFastDecodeUntil_) videoFastDecodeUntil_ = -1.0;
        }
        if (videoFastDecodeUntil_ < 0.0) {
            videoCodec_->skip_frame = AVDISCARD_DEFAULT;
            videoCodec_->skip_idct = AVDISCARD_DEFAULT;
            videoCodec_->skip_loop_filter = AVDISCARD_DEFAULT;
        }
    }
    int result = avcodec_send_packet(videoCodec_, packet);
    // A decode error reported here is for a packet the decoder has already
    // taken (this one, or with frame threads one before it), so it is not
    // sent again; the frames the decoder holds are still received below.
    if (result < 0 && result != AVERROR_EOF &&
        !passOverVideoDecodeError("Video packet rejected", result, packet)) {
        return false;
    }
    // The stream's start is to be decoded before anything more of this.
    if (videoStartProbe_ == StartProbe::Wanted) return true;
    int receiveErrors = 0;
    while (running_.load()) {
        result = avcodec_receive_frame(videoCodec_, decodeFrame_);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF) return true;
        if (result < 0) {
            // FFmpeg has dropped what failed, so asking again moves on: to the
            // next frame, or EAGAIN; at the end of the stream the frames after
            // it are still to come. A decoder that fails again and again
            // without moving on is left until the next packet, or the next
            // pass at the end of the stream.
            if (!passOverVideoDecodeError("Video decode failed", result, packet)) return false;
            if (videoStartProbe_ == StartProbe::Wanted || ++receiveErrors >= kDecodeErrorLimit) return true;
            continue;
        }
        videoDecodeErrors_.restartRun();
        logPassedOverErrors(videoDecodeErrors_, false);
        {
            const AVCodecParameters* container = videoFormat_->streams[videoStream_]->codecpar;
            inheritContainerColor(*decodeFrame_, container->color_trc, container->color_primaries,
                                  container->color_space);
        }
        if (!actualVideoFrameLogged_) {
            actualVideoFrameLogged_ = true;
            const bool hardware = decodeFrame_->format == AV_PIX_FMT_D3D11 && decodeFrame_->data[0];
            auto pixelFormat = static_cast<AVPixelFormat>(decodeFrame_->format);
            if (hardware && decodeFrame_->hw_frames_ctx) {
                const auto* frames = reinterpret_cast<const AVHWFramesContext*>(decodeFrame_->hw_frames_ctx->data);
                pixelFormat = frames->sw_format;
            }
            const auto* descriptor = av_pix_fmt_desc_get(pixelFormat);
            const auto nameOrUnknown = [](const char* name) { return name ? name : "unknown"; };
            std::ostringstream summary;
            summary << "Actual video frame decode=" << (hardware ? "D3D11VA" : "CPU")
                    << " format=" << nameOrUnknown(av_get_pix_fmt_name(static_cast<AVPixelFormat>(decodeFrame_->format)))
                    << " pixel-format=" << nameOrUnknown(av_get_pix_fmt_name(pixelFormat))
                    << " size=" << decodeFrame_->width << 'x' << decodeFrame_->height
                    << " depth=" << (descriptor && descriptor->nb_components ? descriptor->comp[0].depth : 0)
                    << " matrix=" << nameOrUnknown(av_color_space_name(decodeFrame_->colorspace))
                    << '(' << decodeFrame_->colorspace << ')'
                    << " transfer=" << nameOrUnknown(av_color_transfer_name(decodeFrame_->color_trc))
                    << '(' << decodeFrame_->color_trc << ')'
                    << " primaries=" << nameOrUnknown(av_color_primaries_name(decodeFrame_->color_primaries))
                    << '(' << decodeFrame_->color_primaries << ')'
                    << " range=" << nameOrUnknown(av_color_range_name(decodeFrame_->color_range))
                    << '(' << decodeFrame_->color_range << ')';
            appendDiagnostic(summary.str());
        }
        if (videoStartProbe_ == StartProbe::Running) {
            // The stream decodes. Its start is not what was asked for, so
            // the frame is not shown, and the seek goes on from its target.
            av_frame_unref(decodeFrame_);
            videoFramesDecoded_.fetch_add(1);
            videoStartProbe_ = StartProbe::Found;
            return true;
        }
        if (!pushVideoFrame(decodeFrame_)) { av_frame_unref(decodeFrame_); return false; }
        videoFramesDecoded_.fetch_add(1);
        av_frame_unref(decodeFrame_);
    }
    return false;
}

AVFrame* VideoSource::copyVfxSurface(const AVFrame& decoded, std::shared_ptr<AVBufferRef>& pool) const {
    if (!decoded.hw_frames_ctx || !hardwareDevice_ || !deviceMutex_ || !deviceContext_) return nullptr;
    const auto* source = reinterpret_cast<const AVHWFramesContext*>(decoded.hw_frames_ctx->data);
    if (!source->device_ref || source->device_ref->data != hardwareDevice_->data) return nullptr;
    auto* texture = reinterpret_cast<ID3D11Texture2D*>(decoded.data[0]);
    const auto slice = reinterpret_cast<std::uintptr_t>(decoded.data[1]);
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    if (slice >= desc.ArraySize || desc.MipLevels != 1 || desc.SampleDesc.Count != 1) return nullptr;

    // A dynamic D3D11VA pool gives out individual reusable textures, away
    // from the decoder's fixed array. Keep its padding for the GPU copy.
    const int width = static_cast<int>(desc.Width);
    const int height = static_cast<int>(desc.Height);
    auto* frames = pool ? reinterpret_cast<AVHWFramesContext*>(pool->data) : nullptr;
    if (!frames || frames->sw_format != source->sw_format || frames->width != width || frames->height != height) {
        pool.reset(av_hwframe_ctx_alloc(hardwareDevice_), [](AVBufferRef* ref) { av_buffer_unref(&ref); });
        if (!pool) return nullptr;
        frames = reinterpret_cast<AVHWFramesContext*>(pool->data);
        frames->format = AV_PIX_FMT_D3D11;
        frames->sw_format = source->sw_format;
        frames->width = width;
        frames->height = height;
        frames->initial_pool_size = 0;
        if (av_hwframe_ctx_init(pool.get()) < 0) return nullptr;
    }
    AVFrame* copy = av_frame_alloc();
    if (!copy) return nullptr;
    const auto failed = [&]() -> AVFrame* { av_frame_free(&copy); return nullptr; };
    if (av_hwframe_get_buffer(pool.get(), copy, 0) < 0 || !copy->data[0] || copy->data[1]) return failed();
    copy->width = decoded.width;
    copy->height = decoded.height;
    if (av_frame_copy_props(copy, &decoded) < 0) return failed();
    auto* destination = reinterpret_cast<ID3D11Texture2D*>(copy->data[0]);
    D3D11_TEXTURE2D_DESC target{};
    destination->GetDesc(&target);
    if (target.Format != desc.Format || target.Width != desc.Width || target.Height != desc.Height) return failed();
    {
        std::scoped_lock lock(*deviceMutex_);
        deviceContext_->CopySubresourceRegion(destination, 0, 0, 0, 0, texture, static_cast<UINT>(slice), nullptr);
    }
    if (FAILED(device_->GetDeviceRemovedReason())) return failed();
    return copy;
}

bool VideoSource::pushVideoFrame(AVFrame* decoded, bool endOfStreamFallback) {
    const bool hardware = decoded->format == AV_PIX_FMT_D3D11 && decoded->data[0];
    std::shared_ptr<AVBufferRef> pool;
    bool copying = false;
    {
        std::scoped_lock lock(mutex_);
        if (videoSeekPending_ || !running_) return true;
        copying = hardware && vfxLookahead_ && !vfxCopyFailed_;
        if (copying) {
            const auto& last = videoQueue_.empty() ? heldFrame_ : videoQueue_.back();
            if (last) pool = last->vfxPool;
        }
    }
    const auto timestamp = decoded->best_effort_timestamp == AV_NOPTS_VALUE
        ? decoded->pts : decoded->best_effort_timestamp;
    AVStream* stream = videoFormat_->streams[videoStream_];
    const double timeBase = av_q2d(stream->time_base);
    const AVRational rate = av_guess_frame_rate(videoFormat_, stream, decoded);
    const std::int64_t frameDuration = effectiveVideoFrameDuration(stream, decoded, rate);
    double seconds = 0.0;
    if (timestamp != AV_NOPTS_VALUE) {
        seconds = static_cast<double>(timestamp - videoStartPts_) * timeBase;
    }
    if (videoResumeGate_ && !endOfStreamFallback) {
        // After a read that failed, the stream was sought back to the
        // keyframe before the place it had got to: what was shown already
        // is decoded again on the way and not shown twice. A frame with no
        // stamp cannot be placed, and ends the gate. Nor is what the owner's
        // clock has passed while the stream was away.
        if (timestamp != AV_NOPTS_VALUE &&
            (timestamp <= videoResumeAfterPts_ ||
             frameEndsAtOrBeforeSeekTarget(timestamp, frameDuration, videoResumeAtPts_))) {
            return true;
        }
        videoResumeGate_ = false;
    }
    bool exactSeekFrame = endOfStreamFallback && decodingVideoSeekGeneration_ != 0;
    bool seekPreview = false;
    bool landed = false;
    if (!endOfStreamFallback && videoSeekLandingPending_ && decodingVideoSeekGeneration_ != 0) {
        // A keyframe seek: this first frame is where it landed.
        videoSeekLandingPending_ = false;
        videoSeekTargetPtsValid_ = false;
        videoSeekPreviewPending_ = false;
        av_frame_unref(videoSeekFallbackFrame_);
        videoSeekFallbackGeneration_ = 0;
        exactSeekFrame = true;
        landed = true;
    } else if (endOfStreamFallback) {
        videoSeekTargetPtsValid_ = false;
        videoSeekPreviewPending_ = false;
        videoSeekFallbackGeneration_ = 0;
    } else if (timestamp != AV_NOPTS_VALUE) {
        const bool seeking = videoSeekTargetPtsValid_ && decodingVideoSeekGeneration_ != 0;
        if (seeking && frameEndsAtOrBeforeSeekTarget(
                           timestamp, frameDuration, videoSeekTargetPts_)) {
            // Keep only a cheap AVFrame reference, not a converted CPU frame.
            // One retained D3D11 surface is covered by extra_hw_frames and is
            // released as soon as a newer preroll or the exact frame arrives.
            av_frame_unref(videoSeekFallbackFrame_);
            videoSeekFallbackGeneration_ = 0;
            const int fallbackResult = av_frame_ref(videoSeekFallbackFrame_, decoded);
            if (fallbackResult < 0) {
                setError("Cannot retain final seek preroll frame: " +
                         ffmpegError(fallbackResult));
                return false;
            }
            videoSeekFallbackGeneration_ = decodingVideoSeekGeneration_;
            if (!videoSeekPreviewPending_) {
                return true;
            }
            // The preview opportunity belongs only to the first decoded
            // keyframe reached by the backward seek. If that keyframe is too
            // old, reject the preview entirely; do not later expose an
            // arbitrary dependency frame merely because it entered the
            // 15-second window.
            videoSeekPreviewPending_ = false;
            const bool keyframe = (decoded->flags & AV_FRAME_FLAG_KEY) != 0;
            const double targetSeconds = static_cast<double>(
                videoSeekTargetPts_ - videoStartPts_) * timeBase;
            if (!seekKeyframePreviewEligible(
                    keyframe, seconds, targetSeconds,
                    kMaximumSeekPreviewLeadSeconds)) {
                return true;
            }
            seekPreview = true;
        } else if (seeking) {
            exactSeekFrame = true;
            videoSeekTargetPtsValid_ = false;
            videoSeekPreviewPending_ = false;
            av_frame_unref(videoSeekFallbackFrame_);
            videoSeekFallbackGeneration_ = 0;
        }
    } else if (videoSeekTargetPtsValid_ && decodingVideoSeekGeneration_ != 0) {
        // With no timestamp there is no interval to compare. Preserve the
        // established fail-open behaviour, but consume the gate exactly once.
        exactSeekFrame = true;
        videoSeekTargetPtsValid_ = false;
        videoSeekPreviewPending_ = false;
        av_frame_unref(videoSeekFallbackFrame_);
        videoSeekFallbackGeneration_ = 0;
    }
    auto frame = std::make_shared<HardwareVideoFrame>();
    frame->quarterTurns = frameDisplayTurns(decoded, streamQuarterTurns_);
    if (hardware) {
        if (copying) {
            frame->ownerFrame = copyVfxSurface(*decoded, pool);
            if (frame->ownerFrame) frame->vfxPool = std::move(pool);
            else appendDiagnostic("VFG lookahead unavailable: using the normal D3D11VA queue");
        }
        if (!frame->ownerFrame) frame->ownerFrame = av_frame_clone(decoded);
        if (!frame->ownerFrame) { setError("Cannot retain D3D11VA surface"); return false; }
        frame->texture = reinterpret_cast<ID3D11Texture2D*>(frame->ownerFrame->data[0]);
        frame->arraySlice = static_cast<unsigned>(reinterpret_cast<std::intptr_t>(frame->ownerFrame->data[1]));
        frame->width = decoded->width;
        frame->height = decoded->height;
        frame->hardware = true;
    } else {
        if (decodeMode_ == DecodeMode::Hardware) {
            setError("Decoder returned a CPU frame while Hardware mode is selected");
            return false;
        }
        frame->ownerFrame = av_frame_clone(decoded);
        if (!frame->ownerFrame) { setError("Cannot retain software video frame"); return false; }
        // The pane's size is the upright picture's; one stored on its side
        // fills it the other way round.
        int paneWidth = preferredWidth_.load(std::memory_order_relaxed);
        int paneHeight = preferredHeight_.load(std::memory_order_relaxed);
        if (turnedSideways(frame->quarterTurns)) std::swap(paneWidth, paneHeight);
        const auto requested = presentationSize(decoded->width, decoded->height, paneWidth, paneHeight);
        frame->width = requested.width;
        frame->height = requested.height;
        frame->stride = frame->width * 4;
        // swscale writes every byte, so a recycled buffer's old contents
        // never show.
        if (!bgraPool_) bgraPool_ = std::make_shared<BgraBufferPool>(kSpareBgraBuffers);
        frame->bgraPool = bgraPool_;
        frame->bgra = bgraPool_->take(static_cast<std::size_t>(frame->stride) * frame->height);
        sws_ = sws_getCachedContext(sws_, decoded->width, decoded->height,
            static_cast<AVPixelFormat>(decoded->format), frame->width, frame->height,
            AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws_) { setError("Cannot create software pixel converter"); return false; }
        if (configureSoftwareColorspace(sws_, *decoded) < 0) {
            setError("Cannot configure software color conversion");
            return false;
        }
        std::uint8_t* destination[] = {frame->bgra.data()};
        int destinationStride[] = {frame->stride};
        if (sws_scale(sws_, decoded->data, decoded->linesize, 0, decoded->height,
                      destination, destinationStride) <= 0) {
            setError("Software pixel conversion failed");
            return false;
        }
    }
    // The container's ratio wins, as in FFmpeg's own tools; without one each
    // frame's is followed, which a broadcast changes between a 4:3 advert
    // and a 16:9 film. A D3D11VA frame carries the decoder's as well.
    const AVRational sampleAspect = av_guess_sample_aspect_ratio(videoFormat_, stream, decoded);
    frame->pixelAspect = pixelAspectRatio(sampleAspect.num, sampleAspect.den);
    frame->pts = seconds;
    frame->nominalFps = rate.num > 0 && rate.den > 0 ? av_q2d(rate) : 0.0;
    frame->duration = frameDuration > 0
        ? static_cast<double>(frameDuration) * timeBase : 0.0;
    frame->seekGeneration = decodingVideoSeekGeneration_;
    frame->exactSeekFrame = exactSeekFrame;
    frame->seekPreview = seekPreview;
    if (endOfStreamFallback) {
        // Hardware frames have been cloned and software pixels copied above,
        // so the worker no longer needs its retained fallback reference.
        av_frame_unref(videoSeekFallbackFrame_);
        videoSeekFallbackGeneration_ = 0;
    }
    {
        std::unique_lock lock(mutex_);
        // A new seek can arrive while a 4K software frame is being converted.
        // Recheck under the enqueue lock so work from the superseded request
        // cannot become visible after requestSeek() cleared the old queue.
        if (videoSeekPending_ || !running_) return true;
        if (copying && vfxLookahead_ && !frame->vfxPool) vfxCopyFailed_ = true;
        // A packet (especially the EOF drain) can produce several frames.
        // Never use the deeper limit for a frame pinning a decoder slice.
        if (frame->hardware && (copying || vfxLookahead_ || (!videoQueue_.empty() && videoQueue_.back()->vfxPool))) {
            cv_.wait(lock, [&] {
                const auto limit = frame->vfxPool && vfxLookahead_ ? kVfxLookaheadFrames : kMaxHardwareFrames;
                return !running_ || videoSeekPending_ || videoQueue_.size() < limit;
            });
            if (videoSeekPending_ || !running_) return true;
        }
        if (exactSeekFrame) {
            exactSeekReadyGeneration_.store(
                decodingVideoSeekGeneration_, std::memory_order_release);
        }
        if (landed) {
            // The audio starts over from where the picture landed, under a
            // generation of its own; the owner learns both from the landing.
            audioSeekGeneration_ = nextAudioGeneration();
            pendingAudioSeekGeneration_ = audioSeekGeneration_;
            audioDecodeState_ = audioStreamAvailability_.load() < 0
                ? AudioDecodeState::Error : AudioDecodeState::Unknown;
            audioSeekTarget_ = seconds;
            audioSeekPending_ = true;
            if (cache_ && hasAudioStream()) cache_->interrupt(1);
            seekLanding_ = SeekLanding{decodingVideoSeekGeneration_, seconds, audioSeekGeneration_};
        }
        frame->serial = gFrameSerial.fetch_add(1, std::memory_order_relaxed) + 1;
        videoQueue_.push_back(std::move(frame));
        queuedVideoFrames_.store(static_cast<unsigned>(videoQueue_.size()));
    }
    // The stream has got further: a read that fails after this goes on from
    // here, as the first of a new run of failures.
    if (!endOfStreamFallback) {
        if (timestamp != AV_NOPTS_VALUE) videoLastQueuedPts_ = timestamp;
        videoReadRetries_ = 0;
    }
    cv_.notify_all();
    return true;
}

int VideoSource::openAudioInput(AVFormatContext** format, AVCodecContext** codec,
                                AVFrame** frame, int* streamIndex, std::int64_t* startPts) {
    const std::string path = wideToUtf8Text(path_);
    *format = avformat_alloc_context();
    if (!*format) return AVERROR(ENOMEM);
    (*format)->interrupt_callback.callback = &VideoSource::interruptCallback;
    (*format)->interrupt_callback.opaque = this;
    audioIo_ = std::make_unique<CachedAvio>(cache_, 1);
    const int attached = audioIo_->attach(*format);
    if (attached < 0) return attached;
    int result = openInputWithOptions(format, path, options_);
    if (result < 0) return result;
    result = avformat_find_stream_info(*format, nullptr);
    if (result < 0) return result;
    // A track in the language the user wants comes first, then a requested
    // track when it names an audio stream of this container, then FFmpeg's
    // notion of the best stream, as before.
    const int wanted = requestedAudioStream_.load();
    *streamIndex = -1;
    if (!options_.audioLanguage.empty()) {
        std::vector<AudioTrackCandidate> candidates;
        std::vector<int> indices;
        for (unsigned index = 0; index < (*format)->nb_streams; ++index) {
            const AVStream* candidate = (*format)->streams[index];
            if (!candidate->codecpar || candidate->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
            AudioTrackCandidate track;
            track.language = streamTag(candidate, "language");
            track.title = streamTag(candidate, "title");
            track.isDefault = (candidate->disposition & AV_DISPOSITION_DEFAULT) != 0;
            track.commentary = (candidate->disposition & AV_DISPOSITION_COMMENT) != 0;
            candidates.push_back(std::move(track));
            indices.push_back(static_cast<int>(index));
        }
        const int chosen = chooseAudioTrack(candidates, options_.audioLanguage);
        if (chosen >= 0) {
            *streamIndex = indices[static_cast<std::size_t>(chosen)];
            // Seeks keep to it, as to a track picked from the menu.
            requestedAudioStream_.store(*streamIndex);
        }
    }
    if (*streamIndex < 0 && wanted >= 0 && wanted < static_cast<int>((*format)->nb_streams) &&
        (*format)->streams[wanted]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
        *streamIndex = wanted;
    }
    if (*streamIndex < 0) {
        *streamIndex = av_find_best_stream(*format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    }
    if (*streamIndex < 0) return *streamIndex;
    result = openAudioCodec(*format, *streamIndex, codec, startPts);
    if (result < 0) return result;
    *frame = av_frame_alloc();
    if (!*frame) return AVERROR(ENOMEM);
    activeAudioStream_.store(*streamIndex);
    return 0;
}

int VideoSource::openAudioCodec(AVFormatContext* format, int streamIndex, AVCodecContext** codec,
                                std::int64_t* startPts) {
    AVStream* stream = format->streams[streamIndex];
    for (unsigned index = 0; index < format->nb_streams; ++index) {
        format->streams[index]->discard =
            static_cast<int>(index) == streamIndex ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    }
    const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!decoder) return AVERROR_DECODER_NOT_FOUND;
    *codec = avcodec_alloc_context3(decoder);
    if (!*codec) return AVERROR(ENOMEM);
    int result = avcodec_parameters_to_context(*codec, stream->codecpar);
    if (result < 0) return result;
    result = avcodec_open2(*codec, decoder, nullptr);
    if (result < 0) return result;
    *startPts = audioOrigin(format, stream);
    return 0;
}

void VideoSource::audioWorkerMain() {
    AVFormatContext* format = nullptr;
    AVCodecContext* codec = nullptr;
    AVFrame* frame = nullptr;
    SwrContext* swr = nullptr;
    // What the resampler was built for. A stream can change its channels,
    // format or rate on the way -- a broadcast's 5.1 programme going to a
    // 2.0 advert -- and one built for six planes reads past a stereo
    // frame's two.
    AVChannelLayout swrLayout{};
    int swrFormat = AV_SAMPLE_FMT_NONE;
    int swrRate = 0;
    int streamIndex = -1;
    std::int64_t startPts = 0;
    // Source time 0 is the video's first picture, so audio from before it is
    // cut even before the first seek.
    AudioSampleTimeline audioTimeline;
    audioTimeline.reset(0);
    // Once a stamp has placed the generation, the later ones are followed
    // by resampling a little faster or slower; the resampler is compensating
    // while that is not nothing.
    AudioStampFollower stampFollower;
    bool compensating = false;
    // What this stream's stamps have put in the log: a few gaps and steps,
    // and once, a rate of their own, when it has held for a while.
    int stampNotes = 0;
    // And a few changes of its channels or rate.
    int inputNotes = 0;
    bool rateNoted = false;
    double followedSeconds = 0.0;
    double rateNoteDue = -1.0;
    // Where the current generation's first sample is due without a running
    // clock to follow: the seek's target.
    std::int64_t gateSample = 0;
    // The owner's clock for this generation has been waited for once.
    bool clockAwaited = false;
    // A buffer of this generation has been cut, accepted or not; only the
    // first can need silence ahead of it.
    bool generationStarted = false;
    // A generation's first sound, when its stamp and the count put it
    // apart: converted, and kept back until the next stamp shows which of
    // the two it follows on from. Nothing is heard yet, so the choice is
    // free; the wrong one would play a stray stamp's silence and then cut
    // as much, or a gap's sound early and then its silence.
    struct HeldSound {
        AudioChunk chunk;
        int converted{};
        std::int64_t stamp{};
        double frames{};
    };
    std::optional<HeldSound> heldSound;
    // What a generation is decoded for, read as it starts: the voices'
    // layout, how much later than the picture the sound plays, and the
    // speed it is stretched to.
    unsigned outputChannels = 2;
    unsigned outputMask = 0x3;
    double delaySeconds = 0.0;
    double tempo = 1.0;
    bool stretching = false;
    TimeStretch stretch;
    // Where the stretch's input began, and the frames it has taken and
    // given since.
    double stretchStart = 0.0;
    std::uint64_t stretchIn = 0;
    std::uint64_t stretchOut = 0;
    auto beginGeneration = [&]() {
        const std::uint64_t layout = audioOutputLayout_.load();
        outputChannels = std::clamp(static_cast<unsigned>(layout >> 32U), 1U, 8U);
        outputMask = static_cast<unsigned>(layout & 0xFFFFFFFFU);
        delaySeconds = std::clamp(audioDelay_.load(), -10.0, 10.0);
        if (!std::isfinite(delaySeconds)) delaySeconds = 0.0;
        tempo = std::isfinite(audioTempo_.load()) ? std::clamp(audioTempo_.load(), 0.25, 4.0) : 1.0;
        stretching = std::abs(tempo - 1.0) > 1e-3;
        if (!stretching) tempo = 1.0;
        stretch.configure(outputChannels);
        stretch.reset(tempo);
        stretchStart = 0.0;
        stretchIn = 0;
        stretchOut = 0;
    };
    beginGeneration();
    const int openResult = openAudioInput(
        &format, &codec, &frame, &streamIndex, &startPts);
    if (openResult < 0) {
        audioStreamAvailability_.store(-1);
        const auto status = audioDecodeStatus();
        setAudioDecodeState(status.generation, AudioDecodeState::Error);
        if (running_.load()) {
            appendDiagnostic("No usable audio stream: " + wideToUtf8Text(path_) +
                             " (" + ffmpegError(openResult) + ")");
        }
        if (format) avformat_close_input(&format);
        avcodec_free_context(&codec);
        av_frame_free(&frame);
        return;
    }
    audioStreamAvailability_.store(1);
    AVPacket* packet = av_packet_alloc();
    if (!packet) {
        audioStreamAvailability_.store(-1);
        const auto status = audioDecodeStatus();
        setAudioDecodeState(status.generation, AudioDecodeState::Error);
        if (running_.load()) {
            appendDiagnostic("Cannot allocate audio packet: " + wideToUtf8Text(path_));
        }
        av_frame_free(&frame);
        avcodec_free_context(&codec);
        avformat_close_input(&format);
        return;
    }

    enum class ReceiveResult {
        NeedInput,
        Ended,
        Superseded,
        // The generation has failed, or its decoding goes on from elsewhere:
        // the stream's start, looked at, or the seek's target again.
        Failed,
    };

    std::uint64_t decodingGeneration{};
    {
        std::scoped_lock lock(mutex_);
        decodingGeneration = audioSeekGeneration_;
    }
    bool terminal = false;
    bool generationPrimed = false;

    // A packet the decoder could not use, damaged in reception or in a
    // broken download, is passed over as the video's are: the frame is lost
    // and the rest is heard. Until 2026-10-26 the first one ended the
    // generation, and the pane was silent until its next seek. Out of memory
    // still ends it, and so does sound nothing is decoded from: while this
    // stream's decoder has given no frame since it was opened, and its
    // decoding began at the stream's start, a run of them covering ten
    // seconds of the stream, or every packet to the end of a shorter one.
    DecodeErrors decodeErrors;
    decodeErrors.runSeconds = kAudioDecodeErrorSeconds;
    bool frameDecoded = false;
    // The stream time of the packet last sent to the decoder, which a
    // receive error, or the end's, is put near (NaN when unknown).
    double sentSeconds = std::numeric_limits<double>::quiet_NaN();

    auto failGeneration = [&](const std::string& message) {
        // The errors held back go in the log ahead of what ends it.
        logPassedOverErrors(decodeErrors, true);
        if (running_.load() && audioGenerationIsCurrent(decodingGeneration)) {
            appendDiagnostic(message + ": " + wideToUtf8Text(path_));
            setAudioDecodeState(decodingGeneration, AudioDecodeState::Error);
        }
        terminal = true;
    };
    // Whether this generation's decoding began at the stream's start, where
    // finding no frame means the stream has none, and not at a seek's target,
    // which may lie inside damage: App opens every pane with a seek of its
    // own, so "no frame since open" is "none since that seek". The target, in
    // source time, a look at the start returns to. That look, as the video's:
    // asked for, decoding from the start with nothing of it heard, or done, a
    // frame having come.
    bool decodeFromStart = true;
    double generationTarget = 0.0;
    StartProbe startProbe = StartProbe::None;
    // Decoding from the seek's target found no frame: `error` says how far
    // it got. The start is decoded next, to tell.
    auto lookAtTheStart = [&](const std::string& error) {
        logPassedOverErrors(decodeErrors, true);
        std::ostringstream line;
        line << error << " (decoding the sound from " << std::fixed << std::setprecision(2) << generationTarget
             << " s); trying the start of the stream: " << wideToUtf8Text(path_);
        appendDiagnostic(line.str());
        startProbe = StartProbe::Wanted;
    };
    // Whether decoding goes on from here: not once the generation has failed,
    // nor while the start is to be looked at first.
    auto passOverAudioDecodeError = [&](std::string error, int result, double seconds) {
        const auto fatal = passOverDecodeError(decodeErrors, std::move(error), result, seconds, frameDecoded);
        if (!fatal) return true;
        if (result != AVERROR(ENOMEM) && !decodeFromStart) {
            lookAtTheStart(*fatal);
        } else {
            failGeneration(*fatal);
        }
        return false;
    };
    // The sound lost with the frames passed over, in 48 kHz samples: their
    // packets' durations, or the last frame's length where a packet gives
    // none. The next frame's stamp is that much ahead of the count, and
    // that step is filled with silence there and then (below), which is
    // what was lost; the follower would ease onto it at 0.5% instead,
    // seconds of the sound playing ahead of its picture for every frame
    // lost.
    std::int64_t lostSamples = 0;
    double lastFrameSamples = 0.0;
    auto creditLost = [&](std::int64_t duration, AVRational timeBase) {
        const std::int64_t samples = duration > 0 ? av_rescale_q(duration, timeBase, AVRational{1, 48000})
                                                  : std::llround(lastFrameSamples);
        lostSamples += samples;
        return samples;
    };
    // Where a refused packet's duration ends, in its stream's time base, until
    // the next packet is read. A parser that finds no frame header in garbled
    // bytes (FFmpeg's MPEG audio one, which Matroska and MPEG-TS read MP2 and
    // MP3 through) joins them to the next frame it finds and gives the packet
    // that one frame's duration: refused, it loses up to the next packet's
    // stamp, which is credited too.
    std::int64_t lostUntil = AV_NOPTS_VALUE;
    // A run of reads that failed, as the video worker's: the tries it has
    // had, none while 0, when it began, and the stream time of the packet
    // last sent before it (NaN when none was), which a packet past it ends
    // the run at. After one, the sound already sent is read again from
    // there, and the first frame's stamp places the count.
    int readRetries = 0;
    std::chrono::steady_clock::time_point readFailedAt{};
    double readRetryFrom = std::numeric_limits<double>::quiet_NaN();
    bool placeAfterRetry = false;

    // Defined below: the voice's end of the pipeline, and the stretch ahead
    // of it.
    std::function<ReceiveResult(AudioChunk&&)> submitChunk;
    std::function<ReceiveResult(AudioChunk&&, bool)> deliver;

    auto submitConverted = [&](AudioChunk& chunk, int converted) -> ReceiveResult {
        if (!audioGenerationIsCurrent(decodingGeneration)) {
            return ReceiveResult::Superseded;
        }
        if (converted < 0) {
            failGeneration("Audio resample failed (" + ffmpegError(converted) + ")");
            return ReceiveResult::Failed;
        }
        // Where this generation's first sample is due: the seek's target, or,
        // while the owner's clock runs, where that clock has got to now. A
        // seek and decode take tens of milliseconds locally and half a second
        // over HTTP, and the clock does not wait; started at the target, the
        // sound would trail the picture by all of it until the 0.5% slew
        // pulled it in over a minute or more. Recomputed for each buffer until
        // one is accepted, so the decode catching up is counted too.
        std::int64_t firstDue = gateSample;
        // Sound already handed to the stretch is not cut again.
        if (!generationPrimed && stretchIn == 0) {
            const auto clock = ownerClockFor(decodingGeneration, !clockAwaited);
            clockAwaited = true;
            if (clock && clock->advancing) {
                const double elapsed = std::max(0.0, std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - clock->sampled).count());
                firstDue = streamTimestampForSeconds(
                    clock->seconds + elapsed * clock->rate + clock->lead, 0, 1, 48000);
                audioTimeline.raiseGate(firstDue);
            }
        }
        const auto slice = audioTimeline.consume(converted);
        if (slice.count == 0) return ReceiveResult::NeedInput;
        chunk.samples.resize(static_cast<std::size_t>(slice.skip + slice.count) * outputChannels);
        chunk.samples.erase(chunk.samples.begin(),
                            chunk.samples.begin() + static_cast<std::ptrdiff_t>(slice.skip) * outputChannels);
        std::int64_t firstSample = slice.firstSample;
        if (!generationStarted && firstSample - firstDue > kLeadingSilenceTolerance) {
            // The sound begins later than it is due: a stream that starts
            // after the picture, or a clock still short of the seek's target.
            // A voice plays what it is given at once, so silence goes first
            // rather than the sound early.
            const std::int64_t silence = std::min(firstSample - firstDue, kLeadingSilenceLimit);
            chunk.samples.insert(chunk.samples.begin(), static_cast<std::size_t>(silence) * outputChannels, 0.0F);
            firstSample -= silence;
        }
        generationStarted = true;
        chunk.pts = static_cast<double>(firstSample) / 48000;
        return deliver(std::move(chunk), false);
    };

    // Hands on the sound kept back: on its own stamp if `next` follows on
    // from there rather than from the count; at the count otherwise, or
    // when no stamp comes.
    auto settleHeldSound = [&](std::optional<std::int64_t> next) -> ReceiveResult {
        if (!heldSound) return ReceiveResult::NeedInput;
        HeldSound held = std::move(*heldSound);
        heldSound.reset();
        if (next) {
            const auto fromStamp = std::abs(
                static_cast<long double>(*next) - held.stamp - held.converted);
            const auto fromCount = std::abs(
                static_cast<long double>(*next) - audioTimeline.position() - held.converted);
            if (fromStamp < fromCount && fromStamp <= AudioStampFollower::tolerance(held.frames)) {
                audioTimeline.locate(held.stamp, 0);
            }
        }
        stampFollower.restart();
        return submitConverted(held.chunk, held.converted);
    };

    // Hands one buffer to the voice, waiting while the voice is full.
    submitChunk = [&](AudioChunk&& chunk) -> ReceiveResult {
        chunk.generation = decodingGeneration;
        chunk.channels = static_cast<int>(outputChannels);
        while (running_.load() && audioEnabled_.load() && audioSink_) {
            if (!audioGenerationIsCurrent(decodingGeneration)) {
                return ReceiveResult::Superseded;
            }
            const auto submitResult = audioSink_(std::move(chunk));
            if (submitResult == AudioSubmitResult::Accepted) {
                audioChunksDecoded_.fetch_add(1);
                if (!generationPrimed) {
                    setAudioDecodeState(decodingGeneration, AudioDecodeState::Primed);
                    generationPrimed = true;
                }
                return ReceiveResult::NeedInput;
            }
            if (submitResult == AudioSubmitResult::Stale) {
                return ReceiveResult::Superseded;
            }
            if (submitResult == AudioSubmitResult::Error) {
                failGeneration("Audio output submission failed");
                return ReceiveResult::Failed;
            }
            std::unique_lock lock(mutex_);
            cv_.wait_for(lock, std::chrono::milliseconds(2), [&] {
                return !running_.load() || !audioEnabled_.load() || audioSeekPending_;
            });
        }
        return ReceiveResult::Superseded;
    };

    // Sound that keeps its pitch at another speed goes through the stretch
    // on its way; each frame out of it stands for `tempo` source frames,
    // counted from where its input began, less its average lead. A gap in
    // the input -- a timestamp jump -- plays out what is queued and starts
    // the stretch again there. `ending` empties it.
    deliver = [&](AudioChunk&& chunk, bool ending) -> ReceiveResult {
        if (!stretching) {
            if (chunk.samples.empty()) return ReceiveResult::NeedInput;
            return submitChunk(std::move(chunk));
        }
        const auto emit = [&](std::vector<float>&& samples) -> ReceiveResult {
            if (samples.empty()) return ReceiveResult::NeedInput;
            AudioChunk out;
            out.pts = stretchStart +
                      (static_cast<double>(stretchOut) * tempo + stretch.meanLeadFrames()) / 48000;
            out.tempo = tempo;
            stretchOut += samples.size() / outputChannels;
            out.samples = std::move(samples);
            return submitChunk(std::move(out));
        };
        const std::size_t frames = chunk.samples.size() / outputChannels;
        if (frames > 0) {
            const double expected = stretchStart + static_cast<double>(stretchIn) / 48000;
            if (stretchIn > 0 && std::abs(chunk.pts - expected) > 0.040) {
                std::vector<float> rest;
                stretch.drain(rest);
                const auto drained = emit(std::move(rest));
                if (drained != ReceiveResult::NeedInput) return drained;
                stretchIn = 0;
                stretchOut = 0;
            }
            if (stretchIn == 0) stretchStart = chunk.pts;
            stretch.push(chunk.samples.data(), frames);
            stretchIn += frames;
        }
        std::vector<float> stretched;
        if (ending) {
            stretch.drain(stretched);
        } else {
            stretch.pull(stretched);
        }
        return emit(std::move(stretched));
    };

    // Plays out what libswresample holds back in its filter, through the
    // same trim and submission path: at the decoder's EOF, which does not
    // drain it, and before a resampler built for another input is let go.
    auto drainResampler = [&]() -> ReceiveResult {
        while (swr && running_.load() && audioEnabled_.load()) {
            if (!audioGenerationIsCurrent(decodingGeneration)) return ReceiveResult::Superseded;
            const int capacity = swr_get_out_samples(swr, 0);
            if (capacity < 0) {
                failGeneration("Cannot size audio resampler flush");
                return ReceiveResult::Failed;
            }
            AudioChunk chunk;
            chunk.samples.resize(static_cast<std::size_t>(std::max(1, capacity)) * outputChannels);
            std::uint8_t* output[] = {
                reinterpret_cast<std::uint8_t*>(chunk.samples.data())};
            const int converted = swr_convert(swr, output, std::max(1, capacity), nullptr, 0);
            const auto submitted = submitConverted(chunk, converted);
            if (submitted == ReceiveResult::Failed ||
                submitted == ReceiveResult::Superseded) return submitted;
            if (converted == 0) break;
        }
        return ReceiveResult::NeedInput;
    };

    auto finishGeneration = [&]() {
        logPassedOverErrors(decodeErrors, true);
        // Sound kept back for a stamp that never came goes at the count.
        const auto settled = settleHeldSound(std::nullopt);
        if (settled == ReceiveResult::Failed || settled == ReceiveResult::Superseded) return;
        // Decoder EOF does not drain libswresample's filter delay. Flush it,
        // especially for short clips whose seek destination lies entirely in
        // that final delayed output.
        const auto flushed = drainResampler();
        if (flushed == ReceiveResult::Failed || flushed == ReceiveResult::Superseded) return;
        if (stretching && stretchIn > 0 && running_.load() && audioEnabled_.load()) {
            if (!audioGenerationIsCurrent(decodingGeneration)) return;
            const auto drained = deliver(AudioChunk{}, true);
            if (drained == ReceiveResult::Failed || drained == ReceiveResult::Superseded) return;
        }
        if (!running_.load() || !audioEnabled_.load() ||
            !audioGenerationIsCurrent(decodingGeneration)) return;
        setAudioDecodeState(decodingGeneration, AudioDecodeState::Ended);
        terminal = true;
    };
    // The end of the stream, the decoder drained. With errors passed over
    // and not one frame decoded since the stream's decoder was opened, in
    // less of the stream than the run that ends such sound on the way -- a
    // short clip garbled throughout -- the generation ends in Error, as the
    // picture's does; it used to end Ended, silent with nothing said. From a
    // seek's target the start is looked at first, as for that run.
    auto endOfStream = [&]() {
        if (!frameDecoded && !decodeErrors.last.empty()) {
            const std::string error = decodeErrors.last + "; no frame decoded before the end of the stream";
            if (decodeFromStart) {
                failGeneration(error);
            } else {
                lookAtTheStart(error);
            }
            return;
        }
        finishGeneration();
    };

    // `samples`: the gap filled, the step eased onto, or how far off the
    // stamp that placed the sound again was.
    auto noteStamps = [&](AudioStampFollower::Action action, std::int64_t samples) {
        if (stampNotes >= 8) return;
        ++stampNotes;
        std::ostringstream line;
        line << std::fixed << std::setprecision(3) << "Audio timestamps ";
        const double seconds = static_cast<double>(std::llabs(samples)) / 48000;
        if (action == AudioStampFollower::Action::Fill) {
            line << "jump " << seconds << " s ahead; filled with silence";
        } else if (action == AudioStampFollower::Action::Ease) {
            line << "step " << seconds << (samples < 0 ? " s back" : " s ahead") << "; "
                 << std::abs(stampFollower.held()) / 48000 << " s now being eased onto at 0.5%, nothing cut";
        } else if (samples < 0) {
            line << "step " << seconds << " s back; sound placed again";
        } else {
            line << "jump " << seconds << " s ahead; sound placed again";
        }
        appendDiagnostic(line.str() + ": " + wideToUtf8Text(path_));
    };
    auto noteRate = [&](double frames) {
        followedSeconds += frames / 48000;
        if (rateNoted) return;
        // Noted once it has stayed over 1% for five seconds of sound.
        if (std::abs(stampFollower.rate()) <= 0.01) {
            rateNoteDue = -1.0;
            return;
        }
        if (rateNoteDue < 0.0) rateNoteDue = followedSeconds + 5.0;
        if (followedSeconds < rateNoteDue) return;
        rateNoted = true;
        std::ostringstream line;
        line << std::fixed << std::setprecision(1) << "Audio timestamps run "
             << std::abs(stampFollower.rate()) * 100.0 << (stampFollower.rate() > 0.0 ? "% ahead of" : "% behind")
             << " the samples; resampling to follow them: " << wideToUtf8Text(path_);
        appendDiagnostic(line.str());
    };

    auto receiveFrames = [&]() -> ReceiveResult {
        int receiveErrors = 0;
        while (running_.load() && audioEnabled_.load()) {
            const int result = avcodec_receive_frame(codec, frame);
            if (result == AVERROR(EAGAIN)) return ReceiveResult::NeedInput;
            if (result == AVERROR_EOF) return ReceiveResult::Ended;
            if (result < 0) {
                // FFmpeg has dropped what failed, so asking again moves on;
                // a decoder that fails again and again without moving on is
                // left until the next packet.
                if (!passOverAudioDecodeError("Audio decode failed (" + ffmpegError(result) + ")", result,
                                              sentSeconds)) {
                    return ReceiveResult::Failed;
                }
                // A frame lost, of no known length but the last one's.
                creditLost(0, AVRational{1, 48000});
                if (++receiveErrors >= kDecodeErrorLimit) return ReceiveResult::NeedInput;
                continue;
            }
            frameDecoded = true;
            decodeErrors.restartRun();
            logPassedOverErrors(decodeErrors, false);
            if (startProbe == StartProbe::Running) {
                // The stream decodes. Its start is not what this generation
                // is for, so nothing of it is heard or counted, and decoding
                // goes back to the seek's target.
                av_frame_unref(frame);
                startProbe = StartProbe::Found;
                return ReceiveResult::Failed;
            }
            // Given to this frame's stamp alone.
            const std::int64_t lost = std::exchange(lostSamples, 0);
            if (!audioGenerationIsCurrent(decodingGeneration)) {
                av_frame_unref(frame);
                return ReceiveResult::Superseded;
            }
            if (frame->sample_rate <= 0) {
                av_frame_unref(frame);
                failGeneration("Audio frame has no valid sample rate");
                return ReceiveResult::Failed;
            }
            if (audioFrameTooLong(frame->nb_samples, frame->sample_rate)) {
                // Before anything counts it at 48 kHz: the buffer it is
                // converted into and the resampler's compensation do in int.
                const std::string length = std::to_string(frame->nb_samples) + " samples at " +
                                           std::to_string(frame->sample_rate) + " Hz";
                av_frame_unref(frame);
                failGeneration("Audio frame is too long (" + length + ")");
                return ReceiveResult::Failed;
            }
            if (swr && (frame->sample_rate != swrRate || frame->format != swrFormat ||
                        av_channel_layout_compare(&frame->ch_layout, &swrLayout) != 0)) {
                // The stream has changed its channels, format or rate, as a
                // broadcast does at an advert. Sound kept back goes first, at
                // the count: it comes before what the old resampler still
                // holds, and the stamp that would settle it is read against
                // the new one. That plays out next, so the count stays on the
                // stamps, and another is built for this frame below. The
                // follower counts 48 kHz samples, which the change leaves
                // alone.
                auto drained = settleHeldSound(std::nullopt);
                if (drained == ReceiveResult::NeedInput) drained = drainResampler();
                if (drained != ReceiveResult::NeedInput) {
                    av_frame_unref(frame);
                    return drained;
                }
                if (inputNotes < 8) {
                    ++inputNotes;
                    char channels[64]{};
                    av_channel_layout_describe(&frame->ch_layout, channels, sizeof(channels));
                    appendDiagnostic("Audio changes to " + std::string(channels) + " at " +
                                     std::to_string(frame->sample_rate) + " Hz; resampler built again: " +
                                     wideToUtf8Text(path_));
                }
                swr_free(&swr);
            }
            if (!swr) {
                // The voices' layout: Windows' speaker bits are FFmpeg's.
                AVChannelLayout layout{};
                if (outputMask != 0 && static_cast<unsigned>(std::popcount(outputMask)) == outputChannels) {
                    av_channel_layout_from_mask(&layout, outputMask);
                } else {
                    av_channel_layout_default(&layout, static_cast<int>(outputChannels));
                }
                const int setup = swr_alloc_set_opts2(
                    &swr, &layout, AV_SAMPLE_FMT_FLT, 48000,
                    &frame->ch_layout, static_cast<AVSampleFormat>(frame->format),
                    frame->sample_rate, 0, nullptr);
                av_channel_layout_uninit(&layout);
                if (setup < 0 || !swr || swr_init(swr) < 0 ||
                    av_channel_layout_copy(&swrLayout, &frame->ch_layout) < 0) {
                    av_frame_unref(frame);
                    swr_free(&swr);
                    failGeneration("Audio resampler setup failed");
                    return ReceiveResult::Failed;
                }
                swrFormat = frame->format;
                swrRate = frame->sample_rate;
                compensating = false;
            }
            const auto timestamp = frame->best_effort_timestamp == AV_NOPTS_VALUE
                ? frame->pts : frame->best_effort_timestamp;
            // What the frame comes to at 48 kHz before any compensation.
            const double nominal = static_cast<double>(frame->nb_samples) * 48000 / frame->sample_rate;
            lastFrameSamples = nominal;
            int compensation = 0;
            std::int64_t fill = 0;
            // Where the stamp puts the first sound, kept back.
            std::optional<std::int64_t> holdAt;
            if (timestamp == AV_NOPTS_VALUE) {
                const auto settled = settleHeldSound(std::nullopt);
                if (settled != ReceiveResult::NeedInput) {
                    av_frame_unref(frame);
                    return settled;
                }
            } else {
                const auto timeBase = format->streams[streamIndex]->time_base;
                // The next PCM buffer starts at the input timestamp minus
                // samples already held in swr. A common multiple gives exact
                // delay units for both input and output rates, avoiding the
                // one-input-sample rounding at 44.1 -> 48 kHz.
                const auto delayBase = static_cast<std::int64_t>(frame->sample_rate) * 48000;
                // Stamped with the delay the user set: a sample plays where
                // its stamp is on the pane's clock.
                const double outputStart =
                    (static_cast<double>(timestamp) - static_cast<double>(startPts)) *
                        av_q2d(timeBase) -
                    static_cast<double>(swr_get_delay(swr, delayBase)) / delayBase + delaySeconds;
                const auto samplePts = streamTimestampForSeconds(outputStart, 0, 1, 48000);
                const auto settled = settleHeldSound(samplePts);
                if (settled != ReceiveResult::NeedInput) {
                    av_frame_unref(frame);
                    return settled;
                }
                if (!audioTimeline.located()) {
                    audioTimeline.locate(samplePts);
                } else if (std::exchange(placeAfterRetry, false) ||
                           (generationStarted
                               ? audioTimeline.discards(nominal)
                               : audioTimeline.discards(nominal) && audioTimeline.discards(samplePts, nominal))) {
                    // None of the frame would be heard: it is before the
                    // seek's target, where the count and, before the first
                    // sound, its stamp put it, or over sound already sent.
                    // Its stamp places it instead, cutting nothing heard. So
                    // it does the first frame read again after a read that
                    // failed, from before the sound already sent: the count
                    // is where that sound ends, and what precedes it is cut.
                    audioTimeline.locate(samplePts, 0);
                    stampFollower.restart();
                } else if (!generationStarted &&
                           std::abs(static_cast<long double>(samplePts) - audioTimeline.position()) >
                               AudioStampFollower::tolerance(nominal)) {
                    // The first sound, with its stamp and the count apart.
                    holdAt = samplePts;
                } else {
                    const auto error = static_cast<std::int64_t>(std::clamp<long double>(
                        static_cast<long double>(samplePts) - static_cast<long double>(audioTimeline.position()),
                        -1e15L, 1e15L));
                    // The stamps step ahead by the sound the decoder refused,
                    // within a stamp's tolerance: silence goes where it was,
                    // and this frame on its stamp, the follower starting over
                    // there as after a gap it fills itself. The decode error
                    // is the log's line for it.
                    const bool refused = lost > 0 && error > kLeadingSilenceTolerance &&
                        error <= AudioStampFollower::kFillLimit &&
                        error <= lost + static_cast<std::int64_t>(AudioStampFollower::tolerance(nominal));
                    if (refused) stampFollower.restart();
                    const auto step = refused ? AudioStampFollower::Step{AudioStampFollower::Action::Fill, error, 0}
                                              : stampFollower.observe(error, nominal);
                    if (step.action == AudioStampFollower::Action::Follow ||
                        step.action == AudioStampFollower::Action::Ease) {
                        compensation = step.compensation;
                        if (step.action == AudioStampFollower::Action::Ease) noteStamps(step.action, step.samples);
                        noteRate(nominal);
                    } else if (step.action == AudioStampFollower::Action::Fill) {
                        if (!refused) noteStamps(step.action, step.samples);
                        fill = step.samples;
                    } else {
                        noteStamps(step.action, error);
                        audioTimeline.locate(samplePts, 0);
                    }
                }
            }
            // The resampler adds or drops the follower's samples across this
            // frame. Sound already at 48 kHz is copied through untouched
            // until the first frame that needs it, which starts the filter.
            if (compensation != 0 || compensating) {
                const int distance = AudioStampFollower::compensationDistance(compensation, nominal);
                if (swr_set_compensation(swr, compensation, distance) < 0) {
                    av_frame_unref(frame);
                    failGeneration("Audio resampler compensation failed");
                    return ReceiveResult::Failed;
                }
                compensating = compensation != 0;
            }
            const int capacity = static_cast<int>(av_rescale_rnd(
                swr_get_delay(swr, frame->sample_rate) + frame->nb_samples,
                48000, frame->sample_rate, AV_ROUND_UP)) + std::abs(compensation) + 32;
            // A gap in the stamps is silence ahead of the frame's sound.
            AudioChunk chunk;
            chunk.samples.resize(static_cast<std::size_t>(fill + capacity) * outputChannels);
            std::uint8_t* output[] = {
                reinterpret_cast<std::uint8_t*>(chunk.samples.data() + static_cast<std::size_t>(fill) * outputChannels)};
            const int converted = swr_convert(swr, output, capacity, frame->extended_data, frame->nb_samples);
            av_frame_unref(frame);
            if (holdAt && converted >= 0) {
                heldSound = HeldSound{std::move(chunk), converted, *holdAt, nominal};
                continue;
            }
            const auto submitted = submitConverted(chunk, converted < 0 ? converted : static_cast<int>(fill) + converted);
            if (submitted != ReceiveResult::NeedInput) return submitted;
        }
        return ReceiveResult::Superseded;
    };

    // Repositions the demuxer for the sound from `seconds` of source time,
    // and empties the decoder and the resampler.
    auto seekDecoder = [&](double seconds) {
        AVStream* stream = format->streams[streamIndex];
        audioIo_->clearError();
        clearInputReadError(format);
        // Even PCM demuxers may seek directly to the requested sample.
        // Prime the resampling filter before that point so near-EOF seeks
        // have enough input to produce their short final output. Respect
        // codecs with a longer declared convergence preroll as well.
        const double preroll = std::max(0.050, codec->sample_rate > 0
            ? static_cast<double>(stream->codecpar->seek_preroll) / codec->sample_rate
            : 0.0);
        const auto point = audioSeekPoint(format, streamIndex, startPts, seconds, preroll);
        const int result = av_seek_frame(format, point.stream, point.timestamp, AVSEEK_FLAG_BACKWARD);
        if (result < 0) return result;
        avcodec_flush_buffers(codec);
        swr_free(&swr);
        stampFollower.restart();
        // The errors before were for packets left behind, and so was the
        // sound they lost.
        decodeErrors.restartRun();
        lostSamples = 0;
        lostUntil = AV_NOPTS_VALUE;
        sentSeconds = std::numeric_limits<double>::quiet_NaN();
        return result;
    };

    // A read that failed with `result`, which ended the generation until
    // 2026-11-24, the pane silent until its next seek. The stream is sought
    // back and read again, as the video's is: a generation heard already
    // from the packet last sent, the sample timeline cutting what was handed
    // on; one not yet heard from its target, as the seek began it; a look at
    // the stream's start from the start. Returns with the stream in place,
    // the generation replaced, or, the tries spent, failed as before. Sound
    // that comes back late is the owner's to aim again, as any that drifts.
    auto retryAudioRead = [&](int result) {
        while (running_.load()) {
            const auto now = std::chrono::steady_clock::now();
            if (readRetries == 0) {
                readFailedAt = now;
                readRetryFrom = sentSeconds;
            }
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - readFailedAt).count();
            // Sound heard with no stamp to its name cannot be found again.
            const bool resumable = !generationStarted ||
                (audioTimeline.located() && std::isfinite(readRetryFrom));
            const auto delay = resumable && transientReadError(result)
                ? readRetryDelayMs(readRetries + 1, elapsed) : std::nullopt;
            if (!delay) {
                failGeneration("Audio read failed (" + ffmpegError(result) + ")");
                return;
            }
            ++readRetries;
            appendDiagnostic("Audio read failed (" + ffmpegError(result) + "); trying again in " +
                             std::to_string(*delay) + " ms (try " + std::to_string(readRetries) + "): " +
                             wideToUtf8Text(path_));
            {
                std::unique_lock lock(mutex_);
                cv_.wait_for(lock, std::chrono::milliseconds(*delay), [&] {
                    return !running_.load() || audioSeekPending_;
                });
            }
            if (!running_.load() || !audioGenerationIsCurrent(decodingGeneration)) return;
            const bool probing = startProbe == StartProbe::Running;
            const bool heard = !probing && generationStarted;
            result = reopenInput(&format, wideToUtf8Text(path_), options_);
            if (result < 0) continue;
            result = seekDecoder(probing ? 0.0 : heard ? readRetryFrom : generationTarget - delaySeconds);
            if (result < 0) continue;
            if (heard) {
                placeAfterRetry = true;
            } else if (!probing) {
                heldSound.reset();
                audioTimeline.reset(gateSample);
            }
            return;
        }
    };

    while (running_.load()) {
        double seekTarget = 0.0;
        bool seek = false;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, [&] {
                return !running_.load() ||
                       (audioEnabled_.load() && (!terminal || audioSeekPending_));
            });
            if (!running_.load()) break;
            if (audioSeekPending_) {
                seekTarget = audioSeekTarget_;
                decodingGeneration = pendingAudioSeekGeneration_;
                audioSeekPending_ = false;
                seek = true;
                terminal = false;
                generationPrimed = false;
                clockAwaited = false;
                generationStarted = false;
                heldSound.reset();
                // A seek replaces any look at the stream's start.
                startProbe = StartProbe::None;
                // And a read that fails at its place is the first of its run.
                readRetries = 0;
                placeAfterRetry = false;
                beginGeneration();
            }
        }
        if (seek) {
            logPassedOverErrors(decodeErrors, true);
            // A track change rides on the seek that App issues with it: the
            // demuxer is repositioned anyway, so the decoder is swapped first.
            const int wantedStream = requestedAudioStream_.load();
            if (wantedStream >= 0 && wantedStream != streamIndex &&
                wantedStream < static_cast<int>(format->nb_streams) &&
                format->streams[wantedStream]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
                AVCodecContext* replacement = nullptr;
                std::int64_t replacementStart = 0;
                const int switched = openAudioCodec(format, wantedStream, &replacement, &replacementStart);
                if (switched < 0) {
                    avcodec_free_context(&replacement);
                    for (unsigned index = 0; index < format->nb_streams; ++index) {
                        format->streams[index]->discard =
                            static_cast<int>(index) == streamIndex ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
                    }
                    // Give the request up rather than fail this and every
                    // later seek on it; the current track keeps playing.
                    requestedAudioStream_.store(streamIndex);
                    appendDiagnostic("Audio track switch to stream " + std::to_string(wantedStream) +
                                     " failed (" + ffmpegError(switched) + "); keeping stream " +
                                     std::to_string(streamIndex) + ": " + wideToUtf8Text(path_));
                } else {
                    avcodec_free_context(&codec);
                    codec = replacement;
                    streamIndex = wantedStream;
                    startPts = replacementStart;
                    // A decoder of its own, which has decoded nothing yet,
                    // nor refused anything; the errors before are written
                    // out at this seek.
                    frameDecoded = false;
                    decodeErrors.last.clear();
                    lastFrameSamples = 0.0;
                    stampFollower.reset();
                    stampNotes = 0;
                    inputNotes = 0;
                    rateNoted = false;
                    followedSeconds = 0.0;
                    rateNoteDue = -1.0;
                    activeAudioStream_.store(streamIndex);
                    appendDiagnostic("Audio track switched to stream " + std::to_string(streamIndex) +
                                     ": " + wideToUtf8Text(path_));
                }
            }
            // The demuxer seeks to the source time that plays at the target,
            // which the delay moves.
            generationTarget = seekTarget;
            decodeFromStart = seekTarget - delaySeconds <= 0.0;
            const int seekResult = seekDecoder(seekTarget - delaySeconds);
            if (seekResult < 0) {
                if (!running_.load()) break;
                if (!audioGenerationIsCurrent(decodingGeneration)) continue;
                failGeneration("Audio seek failed (" + ffmpegError(seekResult) + ")");
                continue;
            }
            gateSample = streamTimestampForSeconds(seekTarget, 0, 1, 48000);
            audioTimeline.reset(gateSample);
            if (!audioGenerationIsCurrent(decodingGeneration)) continue;
        } else if (startProbe == StartProbe::Wanted || startProbe == StartProbe::Found) {
            // A run of errors, or the end of the stream after one, with not
            // one frame since the decoder was opened, from a target that may
            // lie in a partial download's hole, in a stream that decodes
            // everywhere else; until 2026-10-26 the run ended the generation
            // there in Error, and the pane stayed silent until the viewer
            // sought. The start is decoded instead, as from source time 0,
            // nothing of it heard: a frame there, and the sound goes on from
            // the target, its gate and count as the seek left them, under
            // the rules for a stream that has given a frame; none, and the
            // generation ends in Error as it would have from the start.
            const bool toStart = startProbe == StartProbe::Wanted;
            if (!toStart) {
                // The errors the look met before its frame go in the log
                // ahead of this line, not into the closing line of the
                // decoding from the target, which would put them there.
                logPassedOverErrors(decodeErrors, true);
                std::ostringstream line;
                line << "A frame decodes from the start of the stream; the sound from " << std::fixed
                     << std::setprecision(2) << generationTarget << " s goes on: " << wideToUtf8Text(path_);
                appendDiagnostic(line.str());
            }
            const int seekResult = seekDecoder(toStart ? 0.0 : generationTarget - delaySeconds);
            if (seekResult < 0) {
                if (!running_.load()) break;
                if (!audioGenerationIsCurrent(decodingGeneration)) continue;
                failGeneration("Audio seek failed (" + ffmpegError(seekResult) + ")");
                continue;
            }
            decodeFromStart = toStart;
            startProbe = toStart ? StartProbe::Running : StartProbe::None;
            if (!audioGenerationIsCurrent(decodingGeneration)) continue;
        }
        int readResult = av_read_frame(format, packet);
        if (!audioGenerationIsCurrent(decodingGeneration)) {
            av_packet_unref(packet);
            continue;
        }
        // An end of the stream that a failed read made is the failed read.
        if (readResult == AVERROR_EOF) {
            if (const int failed = inputReadError(format)) readResult = failed;
        }
        if (readResult == AVERROR(EAGAIN)) {
            std::unique_lock lock(mutex_);
            cv_.wait_for(lock, std::chrono::milliseconds(2), [&] {
                return !running_.load() || !audioEnabled_.load() ||
                       audioSeekPending_;
            });
            continue;
        }
        if (readResult == AVERROR_EOF) {
            int sendResult = avcodec_send_packet(codec, nullptr);
            if (sendResult == AVERROR(EAGAIN)) {
                const ReceiveResult pending = receiveFrames();
                if (pending == ReceiveResult::Failed ||
                    pending == ReceiveResult::Superseded) {
                    continue;
                }
                if (pending == ReceiveResult::Ended) {
                    endOfStream();
                    continue;
                }
                sendResult = avcodec_send_packet(codec, nullptr);
            }
            // The frames still held come out below, as after a refused packet.
            if (sendResult < 0 && sendResult != AVERROR_EOF &&
                !passOverAudioDecodeError("Audio decoder flush failed (" + ffmpegError(sendResult) + ")",
                                          sendResult, sentSeconds)) {
                continue;
            }
            const ReceiveResult received = sendResult == AVERROR_EOF
                ? ReceiveResult::Ended : receiveFrames();
            if (received == ReceiveResult::Failed ||
                received == ReceiveResult::Superseded) {
                continue;
            }
            endOfStream();
            continue;
        }
        if (readResult < 0) {
            if (!running_.load()) break;
            retryAudioRead(readResult);
            continue;
        }
        if (packet->stream_index != streamIndex) { av_packet_unref(packet); continue; }
        if (!audioGenerationIsCurrent(decodingGeneration)) {
            av_packet_unref(packet);
            continue;
        }
        const auto timeBase = format->streams[streamIndex]->time_base;
        const std::int64_t stamp = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
        const double packetSeconds = stamp == AV_NOPTS_VALUE ? std::numeric_limits<double>::quiet_NaN()
            : (static_cast<double>(stamp) - static_cast<double>(startPts)) * av_q2d(timeBase);
        if (lostUntil != AV_NOPTS_VALUE && stamp != AV_NOPTS_VALUE && stamp > lostUntil) {
            lostSamples += av_rescale_q(stamp - lostUntil, timeBase, AVRational{1, 48000});
        }
        lostUntil = AV_NOPTS_VALUE;
        sentSeconds = packetSeconds;
        if (readRetries > 0 && std::isfinite(packetSeconds)) {
            // The stream has got past where the read failed: the next
            // failure is the first of a new run.
            if (!std::isfinite(readRetryFrom)) {
                readRetryFrom = packetSeconds;
            } else if (packetSeconds > readRetryFrom) {
                readRetries = 0;
            }
        }
        int result = avcodec_send_packet(codec, packet);
        if (result == AVERROR(EAGAIN)) {
            const ReceiveResult received = receiveFrames();
            if (received == ReceiveResult::Failed ||
                received == ReceiveResult::Superseded) {
                av_packet_unref(packet);
                continue;
            }
            result = avcodec_send_packet(codec, packet);
        }
        const std::int64_t packetDuration = packet->duration;
        av_packet_unref(packet);
        // The decoder has taken a packet it reports an error for, so it is
        // not sent again; the frames it holds are still received.
        if (result < 0 && result != AVERROR_EOF) {
            if (!passOverAudioDecodeError("Audio packet rejected (" + ffmpegError(result) + ")", result,
                                          packetSeconds)) {
                continue;
            }
            const std::int64_t credited = creditLost(packetDuration, timeBase);
            if (stamp != AV_NOPTS_VALUE) lostUntil = stamp + av_rescale_q(credited, AVRational{1, 48000}, timeBase);
        }
        const ReceiveResult received = result == AVERROR_EOF
            ? ReceiveResult::Ended : receiveFrames();
        if (received == ReceiveResult::Ended) {
            endOfStream();
        }
    }
    // However the worker stops -- closed, the next file, the picture
    // failing -- the errors held back go in the log.
    logPassedOverErrors(decodeErrors, true);
    av_packet_free(&packet);
    swr_free(&swr);
    av_channel_layout_uninit(&swrLayout);
    av_frame_free(&frame);
    avcodec_free_context(&codec);
    avformat_close_input(&format);
}

}  // namespace quaddeck
