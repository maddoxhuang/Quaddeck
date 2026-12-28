#pragma once

#include "Core.hpp"
#include "ReadAheadCache.hpp"
#include "SubtitlePictures.hpp"
#include "Subtitles.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <optional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <d3d11.h>

struct AVBufferRef;
struct AVCodecContext;
struct AVCodecParameters;
struct AVFormatContext;
struct AVFrame;
struct AVPacket;
struct AVSubtitle;
struct SwrContext;
struct SwsContext;

namespace quaddeck {

// Software frames' BGRA buffers, given back when the last holder of a frame
// lets it go and handed out again for a later frame of the same size. A
// fresh buffer of several megabytes is zero-filled and then faults in every
// page as swscale writes it, which at 3840x2160 costs more than the
// conversion itself; a recycled one has neither cost. A source makes one,
// and each of its frames keeps it alive, since a frame can outlive its source
// on screen.
class BgraBufferPool {
public:
    explicit BgraBufferPool(std::size_t capacity) : capacity_(capacity) {}
    // A buffer of exactly `bytes`. A recycled one keeps whatever it held; a
    // new one is zero-filled.
    std::vector<std::uint8_t> take(std::size_t bytes);
    // Kept for the next take(), up to the capacity.
    void give(std::vector<std::uint8_t>&& buffer);

private:
    std::mutex mutex_;
    std::size_t capacity_;
    std::vector<std::vector<std::uint8_t>> free_;
};

struct HardwareVideoFrame {
    HardwareVideoFrame();
    ~HardwareVideoFrame();
    HardwareVideoFrame(const HardwareVideoFrame&) = delete;
    HardwareVideoFrame& operator=(const HardwareVideoFrame&) = delete;

    double pts{};
    // Effective presentation duration in seconds. The decoder-provided value
    // is preferred; a guessed stream frame rate fills it when that is absent.
    // Zero means neither source was available.
    double duration{};
    double nominalFps{};
    int width{};
    int height{};
    // How wide each of those pixels is shown against its height: 1 for
    // square ones, 64/45 for a 16:9 PAL DVD stored at 720x576. A software
    // frame is scaled alike in both directions, so it holds for its BGRA.
    double pixelAspect{1.0};
    // The quarter turns clockwise that stand the picture upright, 0 to 3,
    // as its display matrix asks: a phone's upright video is stored lying
    // on its side. The pixels above stay as they are stored, on both paths;
    // the renderer turns them as it draws.
    int quarterTurns{};
    std::uint64_t serial{};
    std::uint64_t seekGeneration{};
    bool exactSeekFrame{};
    bool seekPreview{};
    ID3D11Texture2D* texture{};
    unsigned arraySlice{};
    // Retains original pixels/metadata for both decode paths. CPU frames also
    // keep their existing presentation-sized BGRA fallback below.
    AVFrame* ownerFrame{};
    bool hardware{};
    int stride{};
    std::vector<std::uint8_t> bgra;
    // Where bgra goes back to when the frame is let go; null for a frame
    // that did not take it from a pool.
    std::shared_ptr<BgraBufferPool> bgraPool;
    // Set only on private D3D11 copies. A paused queue keeps its pool for
    // resume, and letting the last copy go releases all its spare textures.
    std::shared_ptr<AVBufferRef> vfxPool;
};

// How far a reader of a stream's cues has come (VideoSource::
// subtitleCuesSince): `order` names one gathering of them, which only grows
// at its end; made anew, or given a line between two it had, it is another.
struct SubtitleCuesMark {
    std::uint64_t order{};
    int stream{-1};
    std::size_t count{};
};

// What there was to read since: nothing, more after the cues had already, or
// all of them again.
enum class SubtitleCuesRead { Same, More, Anew };

// One subtitle stream of the container, as the menu lists it: a stream of
// text, one of pictures (PGS, VobSub, DVB), or one of neither that is
// listed so the menu can say it is there.
struct SubtitleTrackInfo {
    int streamIndex{-1};
    std::string language;
    std::string title;
    std::string codec;
    bool text{};
    // Pictures the source decodes while this is the stream shown.
    bool pictures{};
    bool isDefault{};
    bool forced{};
};

// How to open the input beyond its path. HTTP streams from a media server
// carry their credentials in request headers so no token sits in the URL a
// log or a session file would keep.
struct SourceOptions {
    std::string httpHeaders;  // "Name: value\r\n" pairs, empty for local files
    // Reads the container's text subtitle streams as the video is read: a
    // local file's, and an Emby file's as the server sends it. Off for a
    // photo, which has none.
    bool readSubtitles{};
    // Picks the subtitle stream shown from the start, -1 for none. It is
    // asked on the decoder's thread the moment the container's streams are
    // known; it must hold what it needs by value.
    std::function<int(const std::vector<SubtitleTrackInfo>&)> chooseSubtitle;
    // The language the sound starts in when the container has a track in
    // it ("ja", "zh"), ahead of the track the owner asked for; empty leaves
    // the choice to that request and then to FFmpeg.
    std::string audioLanguage;
};

// One audio stream of the container, as the menu lists it.
struct AudioTrackInfo {
    int streamIndex{-1};
    std::string language;
    std::string title;
    std::string codec;
    int channels{};
    bool isDefault{};
    bool commentary{};
};

struct AudioChunk {
    double pts{};
    int sampleRate{48000};
    int channels{2};
    // Process-wide and monotonically increasing. AudioOutput keeps persistent
    // voices across VideoSource replacement, so a source-local counter would
    // eventually collide with a generation already invalidated by flush().
    std::uint64_t generation{};
    // Source seconds each frame stands for, times the sample rate: above 1
    // when the decoder stretched the sound to keep its pitch at a faster
    // speed, 1 when the voice is to speed it up itself.
    double tempo{1.0};
    std::vector<float> samples;

    // The latest generation allocated by any VideoSource in this process.
    // AudioOutput samples this while holding a voice's submission lock so a
    // flush rejects every chunk whose decode began before that flush.
    static std::uint64_t generationWatermark() noexcept;
};

enum class AudioSubmitResult : std::uint8_t {
    Accepted,
    Backpressure,
    Stale,
    Error,
};

enum class AudioDecodeState : std::uint8_t {
    Unknown,
    Primed,
    Ended,
    Error,
};

struct AudioDecodeStatus {
    std::uint64_t generation{};
    AudioDecodeState state{AudioDecodeState::Unknown};
};

class VideoSource {
public:
    using AudioSink = std::function<AudioSubmitResult(AudioChunk&&)>;

    VideoSource();
    ~VideoSource();
    VideoSource(const VideoSource&) = delete;
    VideoSource& operator=(const VideoSource&) = delete;

    bool open(const std::wstring& path, ID3D11Device* device,
              ID3D11DeviceContext* deviceContext,
              std::recursive_mutex* deviceMutex, DecodeMode decodeMode,
              AudioSink audioSink = {}, CacheMode cacheMode = CacheMode::Network,
              SourceOptions options = {});
    void close();
    // The first half of close(): tells the workers, and the cache's reads,
    // to stop, without waiting for them. close() may then run on another
    // thread.
    void beginClose();
    std::uint64_t requestSeek(double seconds, bool showKeyframePreview = false);
    std::uint64_t requestAudioSeek(double seconds);
    // A seek that lands on a keyframe instead of decoding forward to the
    // exact target: as quick as the demuxer's seek, at the cost of landing
    // up to a keyframe interval away. `direction` > 0 takes the keyframe at
    // or after the target (a forward step), otherwise the one at or before
    // it. The frame it lands on is the exact frame, the audio is re-aimed at
    // that frame's time, and takeSeekLanding() says where it landed.
    std::uint64_t requestKeyframeSeek(double seconds, int direction);
    struct SeekLanding {
        std::uint64_t generation{};
        double seconds{};
        std::uint64_t audioGeneration{};
    };
    std::optional<SeekLanding> takeSeekLanding();
    std::shared_ptr<const HardwareVideoFrame> frameForTime(double seconds, bool advance = true);
    // The last frame frameForTime() handed out, kept through a seek: the
    // owner leaves it on screen until the seek's own first frame instead of
    // a blank pane for the length of the keyframe landing or the exact
    // preroll. Never a frame frameForTime() has not returned; close() lets
    // it go.
    std::shared_ptr<const HardwareVideoFrame> heldFrame() const;
    void setVfxLookahead(bool enabled);
    std::vector<std::shared_ptr<const HardwareVideoFrame>> vfxUpcoming(const HardwareVideoFrame& current) const;
    void setAudioEnabled(bool enabled);
    // Where the owner's clock has this source: `seconds` of source time at
    // `sampled`, moving at `rate`, and whether the clock is running with
    // this source heard. The owner publishes it every frame. The first audio
    // of a generation decoded while that clock runs then starts where the
    // clock has got to by then, plus `lead` (the output's latency), and not
    // at the seek's target, which the clock left behind while the seek and
    // the decode took their time; audio that would come early is preceded
    // by silence instead. A source nobody publishes to, or a stopped clock,
    // keeps the exact target.
    void publishClock(double seconds, double rate, bool advancing, double lead,
                      std::chrono::steady_clock::time_point sampled);
    void setAudioOutputPane(std::size_t pane) { audioOutputPane_.store(pane); }
    std::size_t audioOutputPane() const { return audioOutputPane_.load(); }
    // Hint from the renderer: how many pixels this pane currently occupies.
    // Software frames are converted at that size instead of a fixed 1080p.
    void setPreferredSize(int width, int height);

    bool ready() const { return ready_.load(); }
    bool eof() const { return eof_.load(); }
    double duration() const { return duration_.load(); }
    int videoWidth() const { return videoWidth_.load(); }
    int videoHeight() const { return videoHeight_.load(); }
    // The picture's shape on screen, its width over its height: at open the
    // stored size with the container's or the stream's pixel aspect, then
    // the frame last handed out, by its own decoded size and pixel aspect,
    // since a broadcast may change either as it plays. It is never the size
    // read at open with a later frame's ratio: videoWidth() and videoHeight()
    // stay what they were at open. Zero until a video is open. A picture
    // stored on its side is given upright: a phone's 1920x1080 a quarter
    // turn round is 9:16.
    float videoDisplayAspect() const { return videoDisplayAspect_.load(); }
    // The quarter turns clockwise that stand the picture upright, 0 to 3:
    // the stream's display matrix at open, then the shown frame's own.
    // videoWidth() and videoHeight() are the stored size whatever it is.
    int videoQuarterTurns() const { return videoQuarterTurns_.load(); }
    // The Dolby Vision profile of an open video this player cannot decode
    // (dolbyVisionNeedsItsOwnDecoding: no HDR10, HLG or SDR base layer), so
    // that its colours are wrong; 0 for any other video.
    int undecodedDolbyVision() const { return undecodedDolbyVision_.load(); }
    bool audioStreamKnown() const { return audioStreamAvailability_.load() != 0; }
    bool hasAudioStream() const { return audioStreamAvailability_.load() > 0; }
    AudioDecodeStatus audioDecodeStatus() const;
    bool exactSeekReady(std::uint64_t generation) const {
        return generation != 0 && exactSeekReadyGeneration_.load() >= generation;
    }
    // The last seek this source ended with no frame to show for it, 0 for
    // none: nothing from its target to the end of the stream decodes, and no
    // picture was up to stand in. A seek barrier has no frame to wait for
    // from that generation.
    std::uint64_t seekEndedWithoutFrame() const { return seekEndedWithoutFrame_.load(); }
    std::uint64_t videoFramesDecoded() const { return videoFramesDecoded_.load(); }
    // Queue occupancy separates a decoder that cannot keep up from one that is
    // being held back: a queue sitting empty means the renderer is starved,
    // while a queue sitting at capacity means the decoder is throttled and has
    // headroom to spare.
    unsigned queuedVideoFrames() const { return queuedVideoFrames_.load(); }
    unsigned videoQueueCapacity() const;
    std::uint64_t videoCapacityWaits() const { return videoCapacityWaits_.load(); }
    std::uint64_t audioChunksDecoded() const { return audioChunksDecoded_.load(); }
    const std::wstring& path() const { return path_; }
    // The HTTP headers it was opened with, an Emby stream's credential: what
    // another input of the same video (SeekThumbnailer) is opened with too.
    // Both are set by open, on the thread that opens it.
    const std::string& httpHeaders() const { return options_.httpHeaders; }
    std::string error() const;
    CacheStats cacheStats() const { return cache_ ? cache_->stats() : CacheStats{}; }
    // The container's audio streams, known once the video input is open.
    std::vector<AudioTrackInfo> audioTracks() const;
    // Chooses the audio stream by container index. Before open() it decides
    // the first stream decoded; afterwards the audio worker switches at its
    // next seek, so follow it with requestAudioSeek.
    void setAudioTrack(int streamIndex) { requestedAudioStream_.store(streamIndex); }
    int requestedAudioTrack() const { return requestedAudioStream_.load(); }
    // The layout the sound is mixed to for the voices: its channel count and
    // Windows' speaker mask for them. Read when a generation starts, so a
    // change goes with the seek that follows it.
    void setAudioOutputLayout(unsigned channels, unsigned mask) {
        audioOutputLayout_.store(static_cast<std::uint64_t>(channels) << 32U | mask);
    }
    // How much later than its picture the sound plays, negative for earlier.
    // Each sample is stamped that much later, so the sound's clock and the
    // pane's stay comparable. Read when a generation starts.
    void setAudioDelay(double seconds) { audioDelay_.store(seconds); }
    // The speed the sound is stretched to, keeping its pitch; 1 leaves the
    // speed to the voice. Read when a generation starts.
    void setAudioTempo(double tempo) { audioTempo_.store(tempo); }
    // The stream the audio worker is actually decoding, -1 before it opens.
    int activeAudioTrack() const { return activeAudioStream_.load(); }
    // The container's subtitle streams, known once the video input is open.
    std::vector<SubtitleTrackInfo> subtitleTracks() const;
    // Chooses the subtitle stream whose lines subtitleLinesAt answers with,
    // -1 for none. Every text stream is gathered as the demuxer passes its
    // packets -- nothing is read twice, which on a share would be the whole
    // file -- so a change of stream shows at once what was read of it, and
    // what lies ahead arrives as the video reaches it. A seek reads from a
    // little before where it lands, for the line being spoken there.
    void setSubtitleTrack(int streamIndex);
    int subtitleTrack() const { return shownSubtitleStream_.load(); }
    // The chosen stream's lines at a source time, of the cues read so far.
    SubtitleLines subtitleLinesAt(double seconds) const;
    std::size_t subtitleCueCount() const;
    // The cues of that stream read since `mark`, which is moved on to now,
    // into `cues`: those after the ones it had, or all of them where they
    // are no longer the same with more behind (SubtitleCuesRead). Sorted by
    // start; nothing is copied while nothing has come.
    SubtitleCuesRead subtitleCuesSince(int streamIndex, SubtitleCuesMark& mark, std::vector<SubtitleCue>& cues) const;
    // Whether its budget for subtitles is spent: no more lines are read from
    // this video until it is opened again.
    bool subtitlesCutShort() const { return subtitleSaturated_; }
    // A text stream as libass is to be given it: the header its decoder
    // hands over, and whether the stream is plain (anything but ASS or SSA,
    // so the header is FFmpeg's stand-in rather than the stream's own).
    // False for a stream that is not read.
    bool subtitleStreamHeader(int streamIndex, std::string& header, bool& plain) const;
    // Whether that stream is read, without copying its header: what the
    // sheet's subtitle labels ask of every stream each frame. A stream of
    // pictures is one that is read, though only while it is the one shown.
    bool hasSubtitleReader(int streamIndex) const;
    // Whether that stream is one of pictures that is read.
    bool subtitleStreamIsPictures(int streamIndex) const;
    // The chosen stream's picture at a source time, null for none or for a
    // stream of text. Unlike text, only what was read while the stream was
    // the one shown is there, and only the last pictures of that: a stream
    // chosen while playing shows from its next picture on, and a seek
    // starts over (with what Matroska's read-ahead of a seek brings back).
    std::shared_ptr<const SubtitlePicture> subtitlePictureAt(double seconds) const;
    // The events of that stream read so far, from the `from`th on, in the
    // order the demuxer passed them; each once, however often a seek reads
    // it again. Returns how many there are in all.
    std::size_t subtitleEventsSince(int streamIndex, std::size_t from, std::vector<SubtitleEvent>& events) const;
    // The fonts the container brought (Matroska attachments), known once
    // the video input is open; null before.
    std::shared_ptr<const std::vector<SubtitleFont>> fonts() const;
    // The matrix the video's colours are decoded with, as far as a
    // subtitle's colours care: what its stream says, or what its size
    // suggests when it says nothing.
    SubtitleMatrix colourMatrix() const { return static_cast<SubtitleMatrix>(colourMatrix_.load()); }

private:
    struct SubtitleReader;
    void stopRunning();
    void videoWorkerMain();
    void audioWorkerMain();
    bool openVideoInput();
    int openAudioInput(AVFormatContext**, AVCodecContext**, AVFrame**, int*, std::int64_t*);
    // Opens the decoder for one audio stream of an already opened input and
    // discards every other stream; the seek path uses it to switch tracks.
    int openAudioCodec(AVFormatContext* format, int streamIndex, AVCodecContext** codec,
                       std::int64_t* startPts);
    void closeVideoInput();
    bool handleVideoSeek(double seconds, bool showKeyframePreview, bool keyframe, int direction);
    // A read of the video's input failed with `result`. Waits and seeks the
    // stream back to where the picture had got to, again and again while
    // readRetryDelayMs gives another try, and returns true once it is there,
    // or a seek asked for meanwhile is to take over. False when the pane
    // cannot go on: closed, or the tries spent and the source's error set.
    bool retryVideoRead(int result);
    std::uint64_t requestSeekInternal(double seconds, bool showKeyframePreview, bool keyframe, int direction);
    bool decodeVideoPacket(const AVPacket* packet);
    // Errors a decoder reported for packets it could not use, which its
    // worker passes over. Each worker keeps its own, touched by it alone.
    struct DecodeErrors {
        // In a row since the last frame decoded or the last seek, counted
        // towards the limit that ends a stream nothing has been decoded
        // from, and the earliest and the latest stream times they came near
        // (NaN while unknown).
        int run{};
        double runFrom{std::numeric_limits<double>::quiet_NaN()};
        double runTo{std::numeric_limits<double>::quiet_NaN()};
        // How much of the stream such a run must cover as well before it
        // ends the stream, where its times say; none for the picture's.
        double runSeconds{};
        // The last one passed over, as logged; empty until there is one.
        std::string last;
        // The log line about them, written at most once a second: the ones
        // held back since the line before, and the stream times the first
        // and the last of those came near (NaN while unknown).
        std::uint64_t unlogged{};
        double unloggedFrom{std::numeric_limits<double>::quiet_NaN()};
        double unloggedTo{std::numeric_limits<double>::quiet_NaN()};
        std::chrono::steady_clock::time_point logged{};
        // A frame decoded, or a seek: the run starts over.
        void restartRun() {
            run = 0;
            runFrom = runTo = std::numeric_limits<double>::quiet_NaN();
        }
    };
    // Takes an error, worded for the log, that a decoder reported with
    // `result` for a packet at `seconds` (NaN when unknown). Returns the
    // error to end on: out of memory, or a run of them with no frame decoded
    // since the decoder was opened, of kDecodeErrorLimit and, for the sound,
    // covering errors.runSeconds of the stream. Otherwise the error is
    // logged, or held back for a later line, and the packet passed over.
    std::optional<std::string> passOverDecodeError(DecodeErrors& errors, std::string error, int result,
                                                   double seconds, bool frameDecoded) const;
    // Writes the line about the errors held back since the last one, if
    // any: at once when `now` (a seek, the end of the stream), otherwise
    // (a frame decoded) only once a second has passed since that line.
    void logPassedOverErrors(DecodeErrors& errors, bool now) const;
    // The video decoder's error for a packet, or for the drain when null.
    // Returns false, with the source's error set, when the pane cannot go on.
    bool passOverVideoDecodeError(const char* what, int result, const AVPacket* packet);
    // Decoding that began at a seek's target, not at the stream's start,
    // found no frame: `error` says how far it got. Asks for the start to be
    // decoded, which tells a stream with nothing decodable from one opened
    // or sought into damage.
    void wantStartProbe(const std::string& error);
    bool beginStartProbe();
    // Ends a seek the end of the stream left with no frame of its own.
    bool endSeekWithHeldFrame();
    // The video worker's: a decoder for each text subtitle stream, and a
    // packet's lines added to its stream's cues.
    void openSubtitleDecoders();
    void closeSubtitleDecoders();
    void decodeSubtitlePacket(const AVPacket* packet);
    void decodeSubtitlePicture(SubtitleReader& reader, const AVPacket* packet);
    void retainSubtitle(SubtitleReader& reader, const AVSubtitle& subtitle, double start, double end);
    bool subtitleBudgetAllows(std::size_t bytes, bool entry);
    bool pushVideoFrame(AVFrame* decoded, bool endOfStreamFallback = false);
    AVFrame* copyVfxSurface(const AVFrame& decoded, std::shared_ptr<AVBufferRef>& pool) const;
    unsigned videoQueueCapacityLocked() const;
    bool waitForVideoCapacity();
    void setError(std::string message);
    static int interruptCallback(void* opaque);
    void setAudioDecodeState(std::uint64_t generation, AudioDecodeState state);
    bool audioGenerationIsCurrent(std::uint64_t generation) const;
    struct OwnerClock {
        // The audio generation the owner had requested, or seen land, when
        // it published: a clock sampled before a seek describes the place
        // the seek left.
        std::uint64_t generation{};
        double seconds{};
        double rate{1.0};
        double lead{};
        bool advancing{};
        std::chrono::steady_clock::time_point sampled{};
    };
    // The owner's clock as published for this generation. With `wait`, the
    // audio worker gives the owner up to a frame or so to publish one after
    // a seek; nothing comes back if the owner never publishes at all.
    std::optional<OwnerClock> ownerClockFor(std::uint64_t generation, bool wait);

    std::wstring path_;
    std::shared_ptr<ReadAheadCache> cache_;
    std::unique_ptr<CachedAvio> videoIo_;
    std::unique_ptr<CachedAvio> audioIo_;
    SourceOptions options_;
    AudioSink audioSink_;
    DecodeMode decodeMode_{DecodeMode::Automatic};
    ID3D11Device* device_{};
    ID3D11DeviceContext* deviceContext_{};
    std::recursive_mutex* deviceMutex_{};
    std::thread videoWorker_;
    std::thread audioWorker_;
    std::atomic<bool> running_{false};
    std::atomic<bool> ready_{false};
    std::atomic<bool> eof_{false};
    std::atomic<bool> audioEnabled_{false};
    std::atomic<std::size_t> audioOutputPane_{0};
    std::atomic<double> duration_{0.0};
    std::atomic<int> videoWidth_{0};
    std::atomic<int> videoHeight_{0};
    std::atomic<float> videoDisplayAspect_{0.0F};
    std::atomic<int> videoQuarterTurns_{0};
    std::atomic<int> undecodedDolbyVision_{0};
    // The stream's own display matrix, read at open, for a frame that
    // carries none. The video worker's.
    int streamQuarterTurns_{0};
    std::atomic<int> audioStreamAvailability_{0};
    // Seeded with the previous fixed ceiling so frames decoded before the
    // first layout hint arrives are no larger than they used to be.
    std::atomic<int> preferredWidth_{1920};
    std::atomic<int> preferredHeight_{1080};
    std::atomic<std::uint64_t> exactSeekReadyGeneration_{0};
    std::atomic<std::uint64_t> seekEndedWithoutFrame_{0};
    std::atomic<std::uint64_t> videoFramesDecoded_{0};
    bool actualVideoFrameLogged_{};  // Video worker only; reset before open.
    DecodeErrors videoDecodeErrors_;  // Video worker only; reset before open.
    // Video worker only, reset before open. Whether decoding since the last
    // seek began at the stream's start, where finding no frame means the
    // stream has none, and not at a target inside damage. The seek last
    // handled, which a look at the start returns to. That look: asked for,
    // decoding from the start without showing anything, or done, a frame
    // having come.
    bool videoDecodeFromStart_{true};
    struct VideoSeekRequest {
        double seconds{};
        bool showKeyframePreview{};
        bool keyframe{};
        int direction{};
    };
    VideoSeekRequest lastVideoSeek_;
    enum class StartProbe { None, Wanted, Running, Found };
    StartProbe videoStartProbe_{StartProbe::None};
    // Video worker only, reset before open. A run of reads that failed: the
    // tries it has had, none while 0, and when it began. The stamp of the
    // last frame queued since the last seek, where the stream goes on from
    // after one; while the gate is up, frames stamped at or before
    // videoResumeAfterPts_, decoded again on the way there, are not shown
    // twice, nor those that end at or before videoResumeAtPts_, where the
    // owner's clock has got to meanwhile.
    int videoReadRetries_{};
    std::chrono::steady_clock::time_point videoReadFailedAt_{};
    std::optional<std::int64_t> videoLastQueuedPts_;
    std::int64_t videoResumeAfterPts_{};
    std::int64_t videoResumeAtPts_{};
    bool videoResumeGate_{};
    // The source time the owner last asked a frame for, -1 before any: a
    // stream that has been away goes on from there, not from where it stopped.
    std::atomic<double> videoAskedSeconds_{-1.0};
    std::atomic<unsigned> queuedVideoFrames_{0};
    std::atomic<std::uint64_t> videoCapacityWaits_{0};
    std::atomic<std::uint64_t> audioChunksDecoded_{0};
    std::atomic<int> requestedAudioStream_{-1};
    std::atomic<int> activeAudioStream_{-1};
    std::atomic<std::uint64_t> audioOutputLayout_{std::uint64_t{2} << 32U | 0x3U};
    std::atomic<double> audioDelay_{0.0};
    std::atomic<double> audioTempo_{1.0};
    std::atomic<int> shownSubtitleStream_{-1};
    // The video worker's own: a decoder per text subtitle stream, and one
    // per stream of pictures.
    struct SubtitleReader {
        int streamIndex{-1};
        AVCodecContext* codec{};
        AssHeader header;
        bool plain{};
        // A stream of pictures: decoded only while it is the one shown,
        // into subtitlePictures_, and none of the text's budget is its.
        bool pictures{};
        // A packet of it went by undecoded since its decoder last ran.
        bool passedOver{};
        // What its events were, so that a seek back adds none twice; and the
        // read order handed to libass for a plain stream, whose decoder
        // counts from 0 again after every seek.
        std::unordered_set<std::string> seen;
        int readOrder{};
        bool saturated{};
    };
    std::vector<SubtitleReader> subtitleReaders_;
    // Worker-owned, shared by every subtitle reader. Charges conservatively
    // cover retained strings, cue/index/event storage and hash-table overhead;
    // they are not a measurement of FFmpeg or libass's internal allocations.
    static constexpr std::size_t kSubtitlePacketBytes = 1024 * 1024;
    static constexpr std::size_t kSubtitleTextBytes = 256 * 1024;
    std::size_t subtitleByteLimit_{64 * 1024 * 1024};
    std::size_t subtitleEntryLimit_{200000};
    std::size_t subtitleRetainedBytes_{};
    std::size_t subtitleRetainedEntries_{};
    // Written by the worker alone, asked by the window thread.
    std::atomic<bool> subtitleSaturated_{};
    // The cues read so far of each of those streams, under their own lock:
    // the window thread asks for the lines of every frame.
    mutable std::mutex subtitleMutex_;
    std::vector<std::pair<int, SubtitleTrack>> subtitleCues_;
    // SubtitleCuesMark::order, a number no other source and no earlier
    // gathering has had: one for all the streams, and one of its own for
    // each that was given a line between two it had, which says nothing of
    // the others. Under the same lock.
    static std::uint64_t nextSubtitleCuesOrder();
    void gatherSubtitleCuesAnew();
    std::uint64_t subtitleCuesOrder_{nextSubtitleCuesOrder()};
    std::unordered_map<int, std::uint64_t> subtitleStreamOrders_;
    // The same streams for libass: header, plainness and events. Under the
    // same lock.
    struct SubtitleStreamEvents {
        int streamIndex{-1};
        std::string header;
        bool plain{};
        std::vector<SubtitleEvent> events;
    };
    std::vector<SubtitleStreamEvents> subtitleEvents_;
    // The streams of pictures that are read, and the last pictures of the
    // one of them that is shown (`subtitlePicturesStream_` says which they
    // are of). Under the same lock.
    static constexpr std::size_t kSubtitlePicturePacketBytes = 8 * 1024 * 1024;
    std::vector<int> subtitlePictureStreams_;
    SubtitlePictureTimeline subtitlePictures_;
    int subtitlePicturesStream_{-1};
    std::atomic<int> colourMatrix_{static_cast<int>(SubtitleMatrix::None)};
    // While a seek reads ahead of the keyframe it is to land on, for the
    // subtitle lines that began before it: video packets are passed over
    // until the keyframe at this timestamp. Worker-owned.
    bool videoSkipToKeyframe_{};
    std::int64_t videoSkipUntilPts_{};

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::shared_ptr<HardwareVideoFrame>> videoQueue_;
    bool vfxLookahead_{};
    bool vfxCopyFailed_{};
    std::shared_ptr<HardwareVideoFrame> currentFrame_;
    // The same frame as currentFrame_ whenever that is set, and the frame
    // from before a seek while it is not: the pair pins at most one surface.
    std::shared_ptr<HardwareVideoFrame> heldFrame_;
    bool pausedFrameLocked_{};
    bool videoSeekPending_{};
    bool audioSeekPending_{};
    bool videoSeekPreviewRequested_{};
    bool videoSeekKeyframeRequested_{};
    int videoSeekDirectionRequested_{};
    // Worker-owned: the next decoded frame is where a keyframe seek lands.
    bool videoSeekLandingPending_{};
    std::optional<SeekLanding> seekLanding_;
    bool videoSeekPreviewPending_{};
    std::uint64_t videoSeekGeneration_{};
    std::uint64_t pendingVideoSeekGeneration_{};
    std::uint64_t decodingVideoSeekGeneration_{};
    std::uint64_t audioSeekGeneration_{};
    std::uint64_t pendingAudioSeekGeneration_{};
    AudioDecodeState audioDecodeState_{AudioDecodeState::Unknown};
    OwnerClock ownerClock_;
    bool ownerClockPublished_{};
    double videoSeekTarget_{};
    double audioSeekTarget_{};
    std::int64_t videoSeekTargetPts_{};
    bool videoSeekTargetPtsValid_{};
    std::uint64_t videoSeekFallbackGeneration_{};
    double videoFastDecodeUntil_{-1.0};
    std::string error_;
    std::vector<AudioTrackInfo> audioTracks_;
    std::vector<SubtitleTrackInfo> subtitleTracks_;
    std::shared_ptr<const std::vector<SubtitleFont>> fonts_;
    // Set once the owner has chosen a subtitle stream, or none: the open no
    // longer chooses for it.
    bool subtitleTrackSet_{};
    AVFormatContext* videoFormat_{};
    AVCodecContext* videoCodec_{};
    AVFrame* decodeFrame_{};
    // The most recent hidden preroll frame. If a seek lands at/past the final
    // presentation interval, EOF promotes this one frame instead of leaving
    // the exact-seek generation unresolved (or stranded on its keyframe preview).
    AVFrame* videoSeekFallbackFrame_{};
    AVBufferRef* hardwareDevice_{};
    SwsContext* sws_{};
    // The video worker's, made with its first software frame; close() lets
    // it go once the worker has stopped, and frames still on screen keep it
    // until they are let go too.
    std::shared_ptr<BgraBufferPool> bgraPool_;
    bool usingHardware_{};
    int videoStream_{-1};
    std::int64_t videoStartPts_{};
};

// The matrix and range a video's colours are decoded with, for the colour
// correction of a subtitle script: the decode paths' own choice
// (videoColorMatrixFor and videoColorFullRange in ColorConversion.hpp), or
// None for RGB, BT.2020 and ICtCp. What VideoSource::colourMatrix reports.
SubtitleMatrix videoColourMatrix(const AVCodecParameters* parameters);

}  // namespace quaddeck
