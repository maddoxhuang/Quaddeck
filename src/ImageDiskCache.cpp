#include "ImageDiskCache.hpp"

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>
#include <unordered_map>

namespace quaddeck {

namespace {

// How long closing waits for a read or write in progress before leaving it.
constexpr auto kStopWait = std::chrono::seconds(1);
constexpr DWORD kStopPollMs = 50;
// A picture shown again within this of when its file was last marked is not
// marked again: the order pictures go in needs no finer a clock, and a page
// of pictures read is then not a page of files written.
constexpr auto kMarkEvery = std::chrono::hours(24);
constexpr std::size_t kMaximumShapesFileBytes = 4u * 1024u * 1024u;

std::int64_t ticks(std::filesystem::file_time_type time) { return time.time_since_epoch().count(); }

std::optional<std::string> readWhole(const std::filesystem::path& path, std::size_t limit) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return std::nullopt;
    const std::streamoff size = input.tellg();
    if (size <= 0 || static_cast<std::uint64_t>(size) > limit) return std::nullopt;
    std::string bytes(static_cast<std::size_t>(size), '\0');
    input.seekg(0);
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size))) return std::nullopt;
    return bytes;
}

// Through a sibling and a rename, so the file is whole or is not there.
bool writeWhole(const std::filesystem::path& path, std::string_view bytes) {
    auto temporary = path;
    temporary += L".tmp";
    std::error_code code;
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) return false;
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.close();
        if (!output) {
            std::filesystem::remove(temporary, code);
            return false;
        }
    }
    std::filesystem::rename(temporary, path, code);
    if (code) {
        std::filesystem::remove(temporary, code);
        return false;
    }
    return true;
}

std::wstring wide(std::string_view ascii) { return std::wstring(ascii.begin(), ascii.end()); }

}  // namespace

struct ImageDiskCache::State {
    enum class Kind { Open, Read, Write, Shape, Measure, Clear };
    struct Job {
        Kind kind{};
        std::uint64_t generation{};
        std::filesystem::path root;
        // The scope, the key or the item, by kind.
        std::string text;
        std::shared_ptr<const std::string> picture;
        VideoShape shape;
        Handler handler;
        ShapesHandler shapesHandler;
        UsageHandler usageHandler;
    };
    struct Done {
        std::uint64_t generation{};
        Handler handler;
        Result result;
        ShapesHandler shapesHandler;
        Shapes shapes;
        UsageHandler usageHandler;
        Usage usage;
    };

    explicit State(std::uint64_t maximum) : maximumBytes(maximum) {}

    const std::uint64_t maximumBytes;
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::condition_variable settled;
    std::deque<Job> pending;
    std::deque<Done> completed;
    bool stop{};
    bool busy{};

    // The worker's own from here: nothing else reads or writes them.
    std::uint64_t generation{};
    std::filesystem::path root, directory;
    std::wstring scope;
    // Every picture under the root, by its name under it, once counted.
    bool counted{};
    std::unordered_map<std::wstring, imagecache::Entry> files;
    std::uint64_t totalBytes{};
    std::map<std::string, VideoShape> shapes;

    std::wstring nameUnderRoot(const std::string& key) const {
        return scope + L"\\" + wide(imagecache::fileName(key));
    }

    void open(Job& job, std::optional<Done>& done) {
        generation = job.generation;
        shapes.clear();
        directory.clear();
        scope.clear();
        if (job.text.empty()) return;
        if (root != job.root) {
            root = job.root;
            counted = false;
            files.clear();
            totalBytes = 0;
        }
        scope = wide(job.text);
        directory = root / scope;
        if (auto text = readWhole(directory / wide(imagecache::kShapesFile), kMaximumShapesFileBytes)) {
            shapes = imagecache::parseShapes(*text);
        }
        if (job.shapesHandler && !shapes.empty()) {
            done.emplace();
            done->generation = job.generation;
            done->shapesHandler = std::move(job.shapesHandler);
            done->shapes.assign(shapes.begin(), shapes.end());
        }
    }

    void read(Job& job, Result& result) {
        if (directory.empty() || job.generation != generation) return;
        const auto name = nameUnderRoot(job.text);
        const auto path = root / name;
        auto file = readWhole(path, imagecache::kMaximumPictureBytes + imagecache::kMaximumKeyBytes + 64);
        if (!file) return;
        auto picture = imagecache::decode(job.text, std::move(*file));
        if (!picture) return;
        result.found = true;
        result.bytes = std::move(*picture);
        // Shown: it goes last among those to be pushed out.
        const auto now = std::filesystem::file_time_type::clock::now();
        std::error_code code;
        const auto marked = std::filesystem::last_write_time(path, code);
        if (!code && now - marked > kMarkEvery) std::filesystem::last_write_time(path, now, code);
        if (const auto known = files.find(name); known != files.end()) known->second.used = ticks(now);
    }

    void write(Job& job) {
        if (directory.empty() || job.generation != generation || !job.picture) return;
        const auto file = imagecache::encode(job.text, *job.picture);
        if (file.empty()) return;
        std::error_code code;
        std::filesystem::create_directories(directory, code);
        count();
        const auto name = nameUnderRoot(job.text);
        if (!writeWhole(root / name, file)) return;
        auto& entry = files[name];
        totalBytes -= entry.bytes;
        entry.name = name;
        entry.bytes = file.size();
        entry.used = ticks(std::filesystem::file_time_type::clock::now());
        totalBytes += entry.bytes;
        evict();
    }

    void noteShape(Job& job) {
        if (directory.empty() || job.generation != generation || job.text.empty()) return;
        bool changed = false;
        const auto known = shapes.find(job.text);
        if (imagecache::shapeWorthKeeping(job.shape)) {
            if (known == shapes.end()) {
                // Far more than a library has; past it they are learnt again.
                if (shapes.size() >= imagecache::kMaximumShapes) shapes.clear();
                shapes[job.text] = job.shape;
                changed = true;
            } else if (known->second.stored != job.shape.stored || known->second.display != job.shape.display) {
                known->second = job.shape;
                changed = true;
            }
        } else if (known != shapes.end()) {
            shapes.erase(known);
            changed = true;
        }
        if (!changed) return;
        std::error_code code;
        std::filesystem::create_directories(directory, code);
        writeWhole(directory / wide(imagecache::kShapesFile), imagecache::formatShapes(shapes));
    }

    // Counts what the folders hold, once a root: before the first picture is
    // written, not before the first is read, so a library's pictures show
    // without waiting for it.
    void count() {
        if (counted) return;
        counted = true;
        scan(root, files, totalBytes);
    }

    // Every picture in the folders of `under`, by its name under it; a
    // write an earlier run did not finish is removed on the way.
    static void scan(const std::filesystem::path& under, std::unordered_map<std::wstring, imagecache::Entry>& files,
                     std::uint64_t& totalBytes) {
        files.clear();
        totalBytes = 0;
        std::vector<std::filesystem::path> leftovers;
        std::error_code code;
        std::filesystem::recursive_directory_iterator it(
            under, std::filesystem::directory_options::skip_permission_denied, code);
        const std::filesystem::recursive_directory_iterator end;
        for (; !code && it != end; it.increment(code)) {
            std::error_code entryCode;
            if (it->is_directory(entryCode)) {
                if (it.depth() >= 1) it.disable_recursion_pending();
                continue;
            }
            if (it.depth() != 1 || !it->is_regular_file(entryCode)) continue;
            const auto& path = it->path();
            const auto extension = path.extension().wstring();
            if (extension == L".tmp") {
                // A write the last run did not finish.
                leftovers.push_back(path);
                continue;
            }
            if (extension != wide(imagecache::kFileExtension)) continue;
            imagecache::Entry entry;
            entry.name = path.parent_path().filename().wstring() + L"\\" + path.filename().wstring();
            entry.bytes = it->file_size(entryCode);
            if (entryCode) continue;
            const auto written = it->last_write_time(entryCode);
            entry.used = entryCode ? 0 : ticks(written);
            totalBytes += entry.bytes;
            files[entry.name] = std::move(entry);
        }
        for (const auto& path : leftovers) std::filesystem::remove(path, code);
    }

    void evict() {
        if (totalBytes <= maximumBytes) return;
        std::vector<imagecache::Entry> entries;
        entries.reserve(files.size());
        for (const auto& [name, entry] : files) entries.push_back(entry);
        for (const std::size_t index : imagecache::evictions(entries, maximumBytes, maximumBytes / 10 * 9)) {
            std::error_code code;
            std::filesystem::remove(root / entries[index].name, code);
            // One that would not go is counted again by the next run.
            totalBytes -= entries[index].bytes;
            files.erase(entries[index].name);
        }
    }

    // Takes `wanted` as this cache's root, where it is or may become it:
    // not while a folder under another root is open.
    bool adopt(const std::filesystem::path& wanted) {
        if (root == wanted) return true;
        if (!directory.empty()) return false;
        root = wanted;
        counted = false;
        files.clear();
        totalBytes = 0;
        return true;
    }

    void measure(Job& job, Usage& usage) {
        if (adopt(job.root)) {
            count();
            usage.bytes = totalBytes;
            usage.pictures = files.size();
            return;
        }
        std::unordered_map<std::wstring, imagecache::Entry> found;
        scan(job.root, found, usage.bytes);
        usage.pictures = found.size();
    }

    // Only what this cache wrote goes: the pictures, each folder's shapes
    // and the folders left empty. `usage` is what would not go.
    void clearAll(Job& job, Usage& usage) {
        const bool own = adopt(job.root);
        std::unordered_map<std::wstring, imagecache::Entry> found;
        std::uint64_t foundBytes = 0;
        if (own) count();
        else scan(job.root, found, foundBytes);
        auto& pictures = own ? files : found;
        auto& bytes = own ? totalBytes : foundBytes;
        std::error_code code;
        for (auto it = pictures.begin(); it != pictures.end();) {
            const auto path = job.root / it->first;
            std::filesystem::remove(path, code);
            if (code && std::filesystem::exists(path, code)) {
                ++it;
                continue;
            }
            bytes -= it->second.bytes;
            it = pictures.erase(it);
        }
        std::vector<std::filesystem::path> folders;
        for (std::filesystem::directory_iterator it(job.root, code), end; !code && it != end; it.increment(code)) {
            std::error_code entryCode;
            if (it->is_directory(entryCode)) folders.push_back(it->path());
        }
        for (const auto& folder : folders) {
            std::filesystem::remove(folder / wide(imagecache::kShapesFile), code);
            // Not what is in it: a folder holding anything else stays.
            std::filesystem::remove(folder, code);
        }
        if (own) shapes.clear();
        usage.bytes = bytes;
        usage.pictures = pictures.size();
    }
};

ImageDiskCache::ImageDiskCache() : state_(std::make_shared<State>(kMaximumBytes)) {}

// A write cannot be called off: the disk may be holding it back, as it once
// held the settings file's for 6.4 s. So closing waits a moment, cancelling
// the synchronous I/O the worker started, and then leaves it: it holds its
// own share of the state, and no handler runs off the calling thread.
ImageDiskCache::~ImageDiskCache() {
    {
        std::scoped_lock lock(state_->mutex);
        state_->stop = true;
        state_->pending.clear();
    }
    state_->wake.notify_all();
    if (!worker_.joinable()) return;
    const HANDLE thread = worker_.native_handle();
    const auto deadline = std::chrono::steady_clock::now() + kStopWait;
    while (WaitForSingleObject(thread, kStopPollMs) == WAIT_TIMEOUT) {
        if (std::chrono::steady_clock::now() >= deadline) {
            worker_.detach();
            return;
        }
        CancelSynchronousIo(thread);
    }
    worker_.join();
}

void ImageDiskCache::open(const std::filesystem::path& root, const std::string& scope, ShapesHandler shapes) {
    if (root.empty() || scope.empty()) {
        close();
        return;
    }
    ++generation_;
    open_ = true;
    State::Job job;
    job.kind = State::Kind::Open;
    job.generation = generation_;
    job.root = root;
    job.text = scope;
    job.shapesHandler = std::move(shapes);
    {
        std::scoped_lock lock(state_->mutex);
        state_->pending.push_back(std::move(job));
    }
    startWorker();
    state_->wake.notify_one();
}

void ImageDiskCache::startWorker() {
    if (!worker_.joinable()) worker_ = std::thread(&ImageDiskCache::workerMain, state_);
}

void ImageDiskCache::measure(const std::filesystem::path& root, UsageHandler handler) {
    if (root.empty()) return;
    State::Job job;
    job.kind = State::Kind::Measure;
    job.root = root;
    job.usageHandler = std::move(handler);
    {
        std::scoped_lock lock(state_->mutex);
        state_->pending.push_back(std::move(job));
    }
    startWorker();
    state_->wake.notify_one();
}

void ImageDiskCache::clear(const std::filesystem::path& root, UsageHandler handler) {
    if (root.empty()) return;
    State::Job job;
    job.kind = State::Kind::Clear;
    job.root = root;
    job.usageHandler = std::move(handler);
    {
        std::scoped_lock lock(state_->mutex);
        state_->pending.push_back(std::move(job));
    }
    startWorker();
    state_->wake.notify_one();
}

void ImageDiskCache::close() {
    ++generation_;
    open_ = false;
    if (!worker_.joinable()) return;
    State::Job job;
    job.kind = State::Kind::Open;
    job.generation = generation_;
    {
        std::scoped_lock lock(state_->mutex);
        state_->pending.push_back(std::move(job));
    }
    state_->wake.notify_one();
}

void ImageDiskCache::read(std::string key, Handler handler) {
    if (!open_) {
        // Not found, and said from pump() like any other answer.
        State::Done done;
        done.generation = generation_;
        done.handler = std::move(handler);
        std::scoped_lock lock(state_->mutex);
        state_->completed.push_back(std::move(done));
        return;
    }
    State::Job job;
    job.kind = State::Kind::Read;
    job.generation = generation_;
    job.text = std::move(key);
    job.handler = std::move(handler);
    {
        std::scoped_lock lock(state_->mutex);
        state_->pending.push_back(std::move(job));
    }
    state_->wake.notify_one();
}

void ImageDiskCache::write(std::string key, std::shared_ptr<const std::string> picture) {
    if (!open_ || !picture || picture->empty()) return;
    State::Job job;
    job.kind = State::Kind::Write;
    job.generation = generation_;
    job.text = std::move(key);
    job.picture = std::move(picture);
    {
        std::scoped_lock lock(state_->mutex);
        state_->pending.push_back(std::move(job));
    }
    state_->wake.notify_one();
}

void ImageDiskCache::noteShape(std::string itemId, VideoShape shape) {
    if (!open_ || itemId.empty()) return;
    State::Job job;
    job.kind = State::Kind::Shape;
    job.generation = generation_;
    job.text = std::move(itemId);
    job.shape = shape;
    {
        std::scoped_lock lock(state_->mutex);
        state_->pending.push_back(std::move(job));
    }
    state_->wake.notify_one();
}

void ImageDiskCache::pump() {
    std::deque<State::Done> ready;
    {
        std::scoped_lock lock(state_->mutex);
        ready.swap(state_->completed);
    }
    for (auto& done : ready) {
        // How much the disk holds is true whatever folder is open.
        if (done.usageHandler) {
            done.usageHandler(done.usage);
            continue;
        }
        const bool stale = done.generation != generation_;
        if (done.shapesHandler) {
            if (!stale) done.shapesHandler(done.shapes);
            continue;
        }
        if (!done.handler) continue;
        if (stale) {
            // Asked of a folder since left.
            done.result = Result{};
            done.result.cancelled = true;
        }
        done.handler(done.result);
    }
}

void ImageDiskCache::clearPending() {
    std::scoped_lock lock(state_->mutex);
    std::deque<State::Job> kept;
    for (auto& job : state_->pending) {
        if (job.kind != State::Kind::Read) {
            kept.push_back(std::move(job));
            continue;
        }
        State::Done done;
        done.generation = job.generation;
        done.handler = std::move(job.handler);
        done.result.cancelled = true;
        state_->completed.push_back(std::move(done));
    }
    state_->pending.swap(kept);
}

bool ImageDiskCache::idle(std::chrono::milliseconds timeout) const {
    std::unique_lock lock(state_->mutex);
    return state_->settled.wait_for(lock, timeout, [&] { return state_->pending.empty() && !state_->busy; });
}

void ImageDiskCache::workerMain(std::shared_ptr<State> state) {
    for (;;) {
        State::Job job;
        {
            std::unique_lock lock(state->mutex);
            state->wake.wait(lock, [&] { return state->stop || !state->pending.empty(); });
            if (state->stop) break;
            job = std::move(state->pending.front());
            state->pending.pop_front();
            state->busy = true;
        }
        std::optional<State::Done> done;
        switch (job.kind) {
        case State::Kind::Open:
            state->open(job, done);
            break;
        case State::Kind::Read:
            done.emplace();
            done->generation = job.generation;
            done->handler = std::move(job.handler);
            state->read(job, done->result);
            break;
        case State::Kind::Write:
            state->write(job);
            break;
        case State::Kind::Shape:
            state->noteShape(job);
            break;
        case State::Kind::Measure:
        case State::Kind::Clear:
            done.emplace();
            done->usageHandler = std::move(job.usageHandler);
            if (job.kind == State::Kind::Measure) state->measure(job, done->usage);
            else state->clearAll(job, done->usage);
            break;
        }
        {
            std::scoped_lock lock(state->mutex);
            state->busy = false;
            // After closing, a handler is only let go, never run, here.
            if (done && !state->stop) state->completed.push_back(std::move(*done));
        }
        state->settled.notify_all();
    }
}

}  // namespace quaddeck
