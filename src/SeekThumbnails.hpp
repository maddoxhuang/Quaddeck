#pragma once

// Pictures of a video at the point a rail would seek to: what stands over
// the bar's rail, or a pane's, while the pointer is on it.
//
// Each video's are decoded by a SeekThumbnailer of its own, apart from the
// source that plays it: its own input, opened through openMediaInput as
// every Emby request is, and its own software decoder, told to decode
// keyframes only, on a thread of its own. A request asks for the keyframe at
// or before a time. Only the newest request waiting is served, so a pointer
// sweeping the rail costs one decode at a time and the picture follows it.
// Keyframes already decoded are kept, a few dozen, so going back over the
// rail costs a seek and no decode. Ten seconds after its last request the
// thumbnailer lets the file and the decoder go; the next request opens them
// again.
//
// Destroying one never waits: its thread is told to stop and ends on its
// own. A read a share has stopped answering may hold it, and SourceReaper
// says why that must not be waited for on the window thread.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace quaddeck {

struct SeekThumbnail {
    // The time asked for and the keyframe's own, in the video's seconds.
    double requested{};
    double at{};
    // Top-down BGRA rows, opaque, `width` * 4 bytes each, standing upright.
    int width{};
    int height{};
    std::vector<std::uint8_t> pixels;
};

// The size a picture is scaled to before it is stood upright: `width`
// pixels across once it stands, as high as its shape on screen makes it.
// `storedAspect` is its stored width over its height with its pixels' own
// shape; a picture lying on its side (odd `quarterTurns`) is scaled lying
// down, so its height then is `width`. Never under one pixel, never over
// 4096.
struct ThumbnailScale {
    int width{};
    int height{};
};

inline ThumbnailScale thumbnailScale(float storedAspect, int quarterTurns, int width) {
    if (!std::isfinite(storedAspect) || storedAspect <= 0.0F) storedAspect = 16.0F / 9.0F;
    width = std::clamp(width, 1, 4096);
    const bool sideways = (quarterTurns & 1) != 0;
    const float upright = sideways ? 1.0F / storedAspect : storedAspect;
    const int height = std::clamp(static_cast<int>(std::lround(static_cast<float>(width) / upright)), 1, 4096);
    return sideways ? ThumbnailScale{height, width} : ThumbnailScale{width, height};
}

// BGRA rows turned `quarterTurns` clockwise (0 to 3; other counts as their
// remainder). `width` and `height` are the picture's before the turn and
// become its size after it.
inline std::vector<std::uint8_t> turnBgra(const std::vector<std::uint8_t>& pixels, int& width, int& height,
                                          int quarterTurns) {
    const int turns = ((quarterTurns % 4) + 4) % 4;
    if (turns == 0 || width <= 0 || height <= 0 ||
        pixels.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U) {
        return pixels;
    }
    const int turnedWidth = turns == 2 ? width : height;
    const int turnedHeight = turns == 2 ? height : width;
    std::vector<std::uint8_t> turned(static_cast<std::size_t>(turnedWidth) * static_cast<std::size_t>(turnedHeight) * 4U);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            int toX = x, toY = y;
            if (turns == 1) { toX = height - 1 - y; toY = x; }
            else if (turns == 2) { toX = width - 1 - x; toY = height - 1 - y; }
            else { toX = y; toY = width - 1 - x; }
            const std::size_t from = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                      static_cast<std::size_t>(x)) * 4U;
            const std::size_t to = (static_cast<std::size_t>(toY) * static_cast<std::size_t>(turnedWidth) +
                                    static_cast<std::size_t>(toX)) * 4U;
            std::copy_n(pixels.begin() + static_cast<std::ptrdiff_t>(from), 4,
                        turned.begin() + static_cast<std::ptrdiff_t>(to));
        }
    }
    width = turnedWidth;
    height = turnedHeight;
    return turned;
}

// An HDR picture's codes brought down to SDR for a thumbnail, one 8-bit
// code at a time: PQ's (or HLG's, shown on its nominal 1000-nit display) to
// nits, SDR white (203 nits) to 1, the highlights up to the peak rolled
// off into white (extended Reinhard), then the SDR display's 2.2 gamma.
// The peak is `peakNits` for PQ (1000 when unknown) and that display's for
// HLG. Each channel on its own and the BT.2020 colours left as they are: a
// sketch of the picture, not the renderer's tone map.
inline std::array<std::uint8_t, 256> hdrThumbnailLevels(bool hlg, float peakNits) {
    constexpr double kWhite = 203.0;
    constexpr double kHlgDisplay = 1000.0;
    const double asked = !hlg && std::isfinite(peakNits) ? static_cast<double>(peakNits) : kHlgDisplay;
    const double peak = std::clamp(asked, kWhite, 10000.0);
    const double whiteLevel = peak / kWhite;
    std::array<std::uint8_t, 256> levels{};
    for (std::size_t code = 0; code < levels.size(); ++code) {
        const double signal = static_cast<double>(code) / 255.0;
        double nits = 0.0;
        if (hlg) {
            constexpr double a = 0.17883277, b = 0.28466892, c = 0.55991073;
            const double scene = signal <= 0.5 ? signal * signal / 3.0 : (std::exp((signal - c) / a) + b) / 12.0;
            nits = 1000.0 * std::pow(std::max(0.0, scene), 1.2);
        } else {
            constexpr double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 4096.0 * 128.0;
            constexpr double c1 = 3424.0 / 4096.0, c2 = 2413.0 / 4096.0 * 32.0, c3 = 2392.0 / 4096.0 * 32.0;
            const double power = std::pow(signal, 1.0 / m2);
            nits = 10000.0 * std::pow(std::max(0.0, power - c1) / (c2 - c3 * power), 1.0 / m1);
        }
        const double x = nits / kWhite;
        const double mapped = std::min(1.0, x * (1.0 + x / (whiteLevel * whiteLevel)) / (1.0 + x));
        levels[code] = static_cast<std::uint8_t>(std::lround(255.0 * std::pow(mapped, 1.0 / 2.2)));
    }
    return levels;
}

class SeekThumbnailer {
public:
    static constexpr std::chrono::milliseconds kIdle{10000};
    // `path` and `headers` as the source playing it has them
    // (VideoSource::path, VideoSource::httpHeaders).
    SeekThumbnailer(std::wstring path, std::string headers);
    ~SeekThumbnailer();
    SeekThumbnailer(const SeekThumbnailer&) = delete;
    SeekThumbnailer& operator=(const SeekThumbnailer&) = delete;

    const std::wstring& path() const { return path_; }
    const std::string& headers() const { return headers_; }
    // Asks for the keyframe at or before `seconds`, `width` pixels across as
    // it stands once turned `quarterTurns` clockwise. The same request again
    // asks nothing.
    void request(double seconds, int width, int quarterTurns);
    // The newest picture decoded, which may be for an earlier request; null
    // before the first.
    std::shared_ptr<const SeekThumbnail> latest() const;
    // The video could not be opened or has no picture to decode: no request
    // will bring one.
    bool failed() const;

    struct Shared;

private:
    std::wstring path_;
    std::string headers_;
    std::shared_ptr<Shared> shared_;
};

}  // namespace quaddeck
