#pragma once

// The Emby browser's pictures kept on disk between runs, so a library opened
// again shows them without asking the server. ThumbnailCache holds what this
// run has shown, in memory; this is behind it, and the server behind this.
//
// One file a picture, named by a hash of the key ThumbnailCache keeps it
// under (item, tag, width), in a folder per server. The key carries the tag,
// which changes when the picture does, so a file never goes stale: it is
// only pushed out, the least recently shown first, once the folders together
// pass the limit. Every read and write is on a thread of this cache's own --
// the window thread once waited 6.4 s inside one WriteFile -- and the answers
// are delivered on the thread that calls pump(), like EmbyClient's.
//
// Beside the pictures, per server, the shapes of the videos whose pixels are
// not square (VideoShape): the few a picture is drawn differently for, so
// they are drawn right before the server has been asked again.

#include "Thumbnails.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace quaddeck {

namespace imagecache {

// What a picture's file begins with, before the key and the picture.
inline constexpr std::string_view kFileMagic = "QDIMG1\n";
inline constexpr std::string_view kFileExtension = ".qimg";
inline constexpr std::string_view kShapesFile = "shapes.txt";
inline constexpr std::size_t kMaximumKeyBytes = 4096;
// A picture larger than this is neither kept nor read back.
inline constexpr std::size_t kMaximumPictureBytes = 16u * 1024u * 1024u;
inline constexpr std::size_t kMaximumShapes = 20000;

inline std::uint64_t hash(std::string_view text) {
    std::uint64_t value = 14695981039346656037ull;   // FNV-1a
    for (const char c : text) {
        value ^= static_cast<unsigned char>(c);
        value *= 1099511628211ull;
    }
    return value;
}

inline std::string hex16(std::uint64_t value) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string text(16, '0');
    for (int i = 15; i >= 0; --i, value >>= 4) text[static_cast<std::size_t>(i)] = digits[value & 0xF];
    return text;
}

// The file a key's picture is kept in. Two keys may share one; the key
// written inside the file tells them apart (decode).
inline std::string fileName(std::string_view key) {
    return hex16(hash(key)) + std::string(kFileExtension);
}

// The folder of one server's pictures: its id where that is fit to be a
// folder's name, as Emby's are, else a hash of the id or of the address.
// Empty for a server that has neither.
inline std::string scopeName(std::string_view serverId, std::string_view serverUrl) {
    const auto plain = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
    };
    if (!serverId.empty() && serverId.size() <= 64 && std::all_of(serverId.begin(), serverId.end(), plain)) {
        return std::string(serverId);
    }
    const auto named = serverId.empty() ? serverUrl : serverId;
    return named.empty() ? std::string() : "h" + hex16(hash(named));
}

inline void appendLength(std::string& out, std::size_t length) {
    for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<char>((length >> shift) & 0xFF));
}

// A picture's file: the magic, the key's length and the key, the picture.
// Empty for a key or picture that is not kept.
inline std::string encode(std::string_view key, std::string_view picture) {
    if (key.empty() || key.size() > kMaximumKeyBytes || picture.empty() || picture.size() > kMaximumPictureBytes) {
        return {};
    }
    std::string file;
    file.reserve(kFileMagic.size() + 4 + key.size() + picture.size());
    file.append(kFileMagic);
    appendLength(file, key.size());
    file.append(key);
    file.append(picture);
    return file;
}

// The picture in a file's bytes, where the file is whole and is this key's;
// the bytes are moved from.
inline std::optional<std::string> decode(std::string_view key, std::string&& file) {
    const std::size_t prefix = kFileMagic.size() + 4;
    if (file.size() <= prefix || std::string_view(file).substr(0, kFileMagic.size()) != kFileMagic) {
        return std::nullopt;
    }
    std::size_t length = 0;
    for (int i = 0; i < 4; ++i) {
        length |= static_cast<std::size_t>(static_cast<unsigned char>(file[kFileMagic.size() + static_cast<std::size_t>(i)]))
                  << (8 * i);
    }
    if (length != key.size() || file.size() <= prefix + length ||
        std::string_view(file).substr(prefix, length) != key) {
        return std::nullopt;
    }
    file.erase(0, prefix + length);
    return std::move(file);
}

// One picture's file as the cache counts it: where it is under the root,
// its size, and when it was last shown (any clock, later is larger).
struct Entry {
    std::wstring name;
    std::uint64_t bytes{};
    std::int64_t used{};
};

// Which entries go, the least recently shown first, when together they are
// more than `maximumBytes`: enough to leave `keepBytes` or less, so the next
// picture does not push out another.
inline std::vector<std::size_t> evictions(const std::vector<Entry>& entries, std::uint64_t maximumBytes,
                                          std::uint64_t keepBytes) {
    std::uint64_t total = 0;
    for (const auto& entry : entries) total += entry.bytes;
    if (total <= maximumBytes) return {};
    std::vector<std::size_t> order(entries.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return entries[a].used != entries[b].used ? entries[a].used < entries[b].used
                                                  : entries[a].name < entries[b].name;
    });
    std::vector<std::size_t> gone;
    for (const std::size_t index : order) {
        if (total <= keepBytes) break;
        total -= entries[index].bytes;
        gone.push_back(index);
    }
    return gone;
}

// Whether a shape is one a picture is drawn differently for
// (pictureDrawAspect): only those are kept.
inline bool shapeWorthKeeping(const VideoShape& shape) {
    return shape.stored > 0.0F && shape.display > 0.0F && std::isfinite(shape.stored) &&
           std::isfinite(shape.display) && std::abs(shape.display / shape.stored - 1.0F) > kVideoShapeTolerance;
}

// The shapes file: a line an item, `id <tab> stored <tab> display`.
inline std::string formatShapes(const std::map<std::string, VideoShape>& shapes) {
    std::string text;
    char number[32];
    const auto append = [&](float value) {
        const auto end = std::to_chars(number, number + sizeof(number), value).ptr;
        text.append(number, end);
    };
    for (const auto& [id, shape] : shapes) {
        if (id.empty() || id.find_first_of("\t\r\n") != std::string::npos) continue;
        text += id;
        text += '\t';
        append(shape.stored);
        text += '\t';
        append(shape.display);
        text += '\n';
    }
    return text;
}

// A line that does not read, or names a shape not worth keeping, is skipped.
inline std::map<std::string, VideoShape> parseShapes(std::string_view text) {
    std::map<std::string, VideoShape> shapes;
    while (!text.empty() && shapes.size() < kMaximumShapes) {
        const auto end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const auto first = line.find('\t');
        const auto second = first == std::string_view::npos ? first : line.find('\t', first + 1);
        if (first == 0 || second == std::string_view::npos) continue;
        const auto number = [](std::string_view field, float& value) {
            const auto result = std::from_chars(field.data(), field.data() + field.size(), value);
            return result.ec == std::errc() && result.ptr == field.data() + field.size();
        };
        VideoShape shape;
        if (!number(line.substr(first + 1, second - first - 1), shape.stored) ||
            !number(line.substr(second + 1), shape.display) || !shapeWorthKeeping(shape)) {
            continue;
        }
        shapes[std::string(line.substr(0, first))] = shape;
    }
    return shapes;
}

}  // namespace imagecache

class ImageDiskCache {
public:
    static constexpr std::uint64_t kMaximumBytes = 2048ull * 1024ull * 1024ull;

    struct Result {
        bool cancelled{};
        // Whether the picture was on disk; `bytes` is it, as the server sent it.
        bool found{};
        std::string bytes;
    };
    // May move the bytes out.
    using Handler = std::function<void(Result&)>;
    using Shapes = std::vector<std::pair<std::string, VideoShape>>;
    using ShapesHandler = std::function<void(const Shapes&)>;
    // What the pictures under a root take on disk.
    struct Usage {
        std::uint64_t bytes{};
        std::size_t pictures{};
    };
    using UsageHandler = std::function<void(const Usage&)>;

    // The pictures of every server together are kept under kMaximumBytes.
    ImageDiskCache();
    // Waits a moment for the read or write in progress, then leaves it to
    // finish on its own, as LocalThumbnailer does; pictures still waiting to
    // be written are not.
    ~ImageDiskCache();
    ImageDiskCache(const ImageDiskCache&) = delete;
    ImageDiskCache& operator=(const ImageDiskCache&) = delete;

    // Reads and keeps from here on in `root`/`scope` (imagecache::scopeName),
    // counting everything under `root` against the limit. What was asked of
    // the folder before is called off. `shapes`, when the folder has any
    // kept, is given them from a later pump().
    void open(const std::filesystem::path& root, const std::string& scope, ShapesHandler shapes = {});
    // Nothing is read or kept until the next open(); reads asked for answer
    // as not found.
    void close();
    bool isOpen() const { return open_; }

    // The picture kept under `key`, to a later pump().
    void read(std::string key, Handler handler);
    // Keeps a picture; returns at once. A null or empty one is not kept.
    void write(std::string key, std::shared_ptr<const std::string> picture);
    // What the server said of an item's shape: kept when a picture is drawn
    // differently for it, forgotten when it no longer is.
    void noteShape(std::string itemId, VideoShape shape);

    // What the pictures of every server under `root` take, to a later
    // pump(); a folder need not be open.
    void measure(const std::filesystem::path& root, UsageHandler handler);
    // Removes every picture and every remembered shape under `root`, the
    // open folder's with the rest, and answers with what would not go --
    // nothing, as a rule. Only this cache's own files are removed, and the
    // folders they leave empty. A folder open stays open.
    void clear(const std::filesystem::path& root, UsageHandler handler);

    // Runs the handlers of finished reads. Call from one thread only, the
    // one that calls everything else here.
    void pump();
    // Drops the reads not yet started; their handlers run from the next
    // pump() with `cancelled` set. Pictures waiting to be written still are.
    void clearPending();
    // Whether nothing waits and nothing is being read or written, waiting up
    // to `timeout` for that.
    bool idle(std::chrono::milliseconds timeout) const;

private:
    // Everything the worker touches, shared with it, so that a worker left
    // to finish a write after the cache has gone still has it.
    struct State;
    static void workerMain(std::shared_ptr<State> state);
    void startWorker();

    std::shared_ptr<State> state_;
    std::thread worker_;
    // Counts open() and close(): an answer from before the last is stale.
    std::uint64_t generation_{};
    bool open_{};
};

}  // namespace quaddeck
