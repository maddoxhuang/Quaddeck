// App: the folder of a local video as the F6 list, and Explorer's file
// types. Playing one local file loads its folder -- every video beside it --
// into the same docked sheet the Emby browser uses: the list to pick from,
// what each pane's Page Up/Down and step buttons walk, in the order captured
// when that pane starts playing. Folder listing and length probing run off
// the window thread, as a share that has gone away must not freeze the
// player; both arrive through the main-thread queue.

#include "App.hpp"
#include "AppInternal.hpp"
#include "Diagnostics.hpp"
#include "TextEncoding.hpp"

#include <shlwapi.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iterator>
#include <thread>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}

namespace quaddeck {

using namespace app_internal;

namespace {

// Tiles at 96 DPI, as the Emby browser's thumbnails.
// Lengths are delivered as they are read, a few at a time.
constexpr std::size_t kDurationBatch = 8;
constexpr auto kDurationBatchInterval = std::chrono::milliseconds(300);

struct ProbeInterrupt {
    const std::atomic<std::uint64_t>* token{};
    std::uint64_t serial{};
};

int probeInterrupted(void* opaque) {
    const auto* interrupt = static_cast<const ProbeInterrupt*>(opaque);
    return interrupt && interrupt->token->load(std::memory_order_relaxed) != interrupt->serial ? 1 : 0;
}

// A stream the list's Sub mark counts: text, with a decoder, as
// VideoSource's textSubtitleCodec reads them. A stream of pictures is
// shown too since 2026-11-24, and the mark still leaves it out.
bool textSubtitleStream(const AVStream* stream) {
    if (!stream->codecpar || stream->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE) return false;
    const AVCodecDescriptor* descriptor = avcodec_descriptor_get(stream->codecpar->codec_id);
    return descriptor && (descriptor->props & AV_CODEC_PROP_TEXT_SUB) != 0 &&
           avcodec_find_decoder(stream->codecpar->codec_id) != nullptr;
}

// How long a subtitle file with no video of its name open waits, from its
// launch's arrival, for a launch bringing that video.
constexpr ULONGLONG kExternalSubtitleWaitMs = 750;

// A folder the list shows: not one Explorer hides, such as a drive's recycle
// bin, and, walked for All videos, not a link to a folder elsewhere, which
// can lead back above itself.
bool listedFolder(const std::wstring& path, bool walking) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) {
        return false;
    }
    if (walking && (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        WIN32_FIND_DATAW found{};
        const HANDLE find = FindFirstFileW(path.c_str(), &found);
        if (find == INVALID_HANDLE_VALUE) return false;
        FindClose(find);
        // A junction or a symbolic link; a cloud file's folder is walked.
        if (IsReparseTagNameSurrogate(found.dwReserved0)) return false;
    }
    return true;
}

bool explorerOrder(const std::wstring& left, const std::wstring& right) {
    return StrCmpLogicalW(left.c_str(), right.c_str()) < 0;
}

}  // namespace

std::vector<LocalEntry> App::scanLocalFolder(const std::wstring& directory, std::wstring* error,
                                             std::vector<std::wstring>* folders, bool walking) {
    if (error) error->clear();
    if (folders) folders->clear();
    std::vector<LocalEntry> entries;
    if (directory.empty()) return entries;
    std::vector<std::wstring> subtitles;
    std::error_code code;
    for (std::filesystem::directory_iterator entry(std::filesystem::path(localListingPath(directory)), code), end;
         !code && entry != end; entry.increment(code)) {
        // An entry that cannot be looked at -- a link whose target is gone
        // or out of reach, one access to is refused -- is left out, not the
        // listing, and is looked at once: a link to a share that has gone
        // away waits out its timeout each time. Only an error of the listing
        // itself fails it.
        std::error_code kind;
        if (folders) {
            if (entry->is_directory(kind) && !kind) {
                if (listedFolder(entry->path().wstring(), walking)) folders->push_back(entry->path().wstring());
                continue;
            }
            if (kind) continue;
        }
        const bool regular = entry->is_regular_file(kind);
        if (kind || !regular) continue;
        const std::wstring extension = entry->path().extension().wstring();
        if (isSubtitleExtension(extension)) {
            subtitles.push_back(entry->path().wstring());
            continue;
        }
        if (!isMediaExtension(extension)) continue;
        LocalEntry item;
        item.path = entry->path().wstring();
        item.size = entry->file_size(code);
        if (code) { item.size = 0; code.clear(); }
        const auto written = entry->last_write_time(code);
        if (code) code.clear();
        else item.written = static_cast<std::int64_t>(written.time_since_epoch().count());
        entries.push_back(std::move(item));
    }
    if (code) {
        // A partial listing must not become the folder's playback queue.
        // Keep the error separate from a successful, genuinely empty folder.
        if (error) {
            if (code == std::errc::permission_denied) *error = L"Access to this folder was denied.";
            else if (code == std::errc::no_such_file_or_directory || code == std::errc::not_a_directory)
                *error = L"This folder could not be found.";
            else *error = L"This folder could not be read. Check the drive or network connection.";
        }
        if (folders) folders->clear();
        return {};
    }
    // Explorer's ordering, so that "(2)" precedes "(10)" as it does on screen.
    std::sort(entries.begin(), entries.end(), [](const LocalEntry& left, const LocalEntry& right) {
        return explorerOrder(left.path, right.path);
    });
    if (folders) std::sort(folders->begin(), folders->end(), explorerOrder);
    markSubtitleFiles(entries, subtitles);
    return entries;
}

LocalListing App::scanLocalListing(const std::wstring& directory, bool flat,
                                   const std::atomic<std::uint64_t>* token, std::uint64_t serial) {
    LocalListing listing;
    std::vector<std::wstring> folders;
    listing.entries = scanLocalFolder(directory, &listing.error, &folders, flat);
    if (!listing.error.empty() || !flat) {
        listing.folders = std::move(folders);
        return listing;
    }
    if (listing.entries.size() > kLocalFlatLimit) {
        listing.entries.resize(kLocalFlatLimit);
        listing.capped = true;
        return listing;
    }
    // Every video under it, as the tree is walked: each folder's own, then
    // those of the folders in it, in turn. A folder in it that cannot be
    // read is left out rather than the list.
    struct Branch {
        std::wstring path;
        int depth{};
    };
    std::vector<Branch> pending;
    const auto branchOut = [&](std::vector<std::wstring>& found, int depth) {
        for (auto folder = found.rbegin(); folder != found.rend(); ++folder) pending.push_back({std::move(*folder), depth});
    };
    branchOut(folders, 1);
    while (!pending.empty()) {
        if (listing.entries.size() >= kLocalFlatLimit) {
            listing.capped = true;
            break;
        }
        // Superseded, or the player is gone.
        if (token && token->load(std::memory_order_relaxed) != serial) return {};
        Branch branch = std::move(pending.back());
        pending.pop_back();
        std::vector<std::wstring> inner;
        auto videos = scanLocalFolder(branch.path, nullptr, branch.depth < kLocalFlatDepth ? &inner : nullptr, true);
        const std::size_t room = kLocalFlatLimit - listing.entries.size();
        if (videos.size() > room) {
            videos.resize(room);
            listing.capped = true;
        }
        listing.entries.insert(listing.entries.end(), std::make_move_iterator(videos.begin()),
                               std::make_move_iterator(videos.end()));
        branchOut(inner, branch.depth + 1);
    }
    return listing;
}

// The container's own idea of its length, in seconds, and whether it holds
// a text subtitle stream; nothing when it has neither or the scan this
// belongs to has been superseded. Opening is all an MP4 or a Matroska file
// needs, its streams included; the rest are looked into a little further.
LocalProbe App::probeLocalFile(const std::wstring& path, const std::atomic<std::uint64_t>& token,
                               std::uint64_t serial) {
    LocalProbe probe;
    AVFormatContext* format = avformat_alloc_context();
    if (!format) return probe;
    ProbeInterrupt interrupt{&token, serial};
    format->interrupt_callback.callback = &probeInterrupted;
    format->interrupt_callback.opaque = &interrupt;
    const std::string utf8 = wideToUtf8Text(path);
    // A failed open frees the context itself.
    if (avformat_open_input(&format, utf8.c_str(), nullptr, nullptr) < 0) return probe;
    probe.opened = true;
    if (format->duration == AV_NOPTS_VALUE || format->duration <= 0) {
        format->probesize = 2 * 1024 * 1024;
        format->max_analyze_duration = 2 * AV_TIME_BASE;
        avformat_find_stream_info(format, nullptr);
    }
    if (format->duration != AV_NOPTS_VALUE && format->duration > 0) {
        probe.duration = static_cast<double>(format->duration) / static_cast<double>(AV_TIME_BASE);
    }
    for (unsigned index = 0; index < format->nb_streams; ++index) {
        if (textSubtitleStream(format->streams[index])) {
            probe.subtitleStream = true;
            break;
        }
    }
    avformat_close_input(&format);
    return probe;
}

void App::refreshLocalList(const std::wstring& path, bool force) {
    if (path.empty() || emby::isLocator(path) || path.find(L"://") != std::wstring::npos) return;
    listLocalFolder(localDirectory(path), force);
}

void App::localFollowVideo(const std::wstring& path) {
    if (path.empty() || emby::isLocator(path) || path.find(L"://") != std::wstring::npos) return;
    // The same video again, or one the list already shows: the folder stays
    // where the viewer took it, read again only if it was found empty.
    const bool followed = !localDirectory_.empty() && path == localFollowedPath_;
    localFollowedPath_ = path;
    if (followed || localListHolds(path)) listLocalFolder(localDirectory_);
    else refreshLocalList(path);
}

bool App::localListCovers(const std::wstring& path) const {
    if (path.empty() || emby::isLocator(path)) return false;
    return sameLocalDirectory(localDirectory(path), localDirectory_) ||
           (localListFlat_ && localPathUnder(path, localDirectory_));
}

bool App::localListHolds(const std::wstring& path) const {
    if (!localListCovers(path)) return false;
    return localEntryIndex(localList_, path) >= 0 ||
           (externalSubtitlesOnly() && localEntryIndex(localEntries_, path) >= 0);
}

bool App::localFolderHasVideos() const {
    return !localList_.empty() || (externalSubtitlesOnly() && !localEntries_.empty());
}

std::vector<LocalEntry> App::localWalk(const std::wstring& path) const {
    if (!externalSubtitlesOnly() || localEntryIndex(localList_, path) >= 0) return localList_;
    auto entries = localEntries_;
    orderLocalFolder(entries, localDirectory_);
    return entries;
}

void App::orderLocalFolder(std::vector<LocalEntry>& entries, const std::wstring& folder) const {
    const auto sort = localFolderSort(folder);
    orderLocalEntries(entries, emby::sortKeyFromIndex(sort.sort), sort.descending,
                      sessionSeed_ ^ std::hash<std::wstring>{}(folder));
}

void App::listLocalFolder(const std::wstring& directory, bool force) {
    if (directory.empty()) return;
    const bool sameFolder = sameLocalDirectory(directory, localDirectory_);
    const bool flat = localFolderFlat(directory);
    // Read with the folders, the folder is not read for every video under
    // it, nor the other way round.
    if (!force && sameFolder && flat == localListRequestFlat_ &&
        (!localEntries_.empty() || !localFolders_.empty() || localListLoading_)) return;
    if (!sameFolder) {
        // Another folder: nothing of the old one applies.
        localEntries_.clear();
        localList_.clear();
        localFolders_.clear();
        localListCapped_ = false;
        localProbes_.clear();
    }
    if (!sameFolder || flat != localListRequestFlat_) {
        // Another folder, or another list of it: its place in the list goes
        // too. What was read of its files is kept.
        localListScroll_ = 0.0F;
        localHeldEntry_.reset();
        if (embyBrowserOpen_ && browserSource_ == BrowserSource::Local) {
            settingsScroll_ = 0.0F;
            panelPressArmed_ = false;
            pressedPanelKind_ = PanelHitKind::None;
        }
    }
    localDirectory_ = directory;
    localListError_.clear();
    localListLoading_ = true;
    localListRequestFlat_ = flat;
    // A step that was waiting for the folder F6 showed until now is read
    // for on its own.
    if (!sameFolder && pendingFolderStep_) requestSiblingFolder(pendingFolderStep_->path);
    const std::uint64_t serial = ++localListSerial_;
    localScanToken_.value->store(serial);
    // A file already read is not read again by a refresh unless its size or
    // date changed since -- a download or a copy that has finished -- or,
    // on a forced Refresh, it did not open.
    std::thread([queue = mainQueue_, token = localScanToken_.value, known = localProbes_, this, serial,
                 directory, flat, force] {
        auto listing = scanLocalListing(directory, flat, token.get(), serial);
        if (token->load(std::memory_order_relaxed) != serial) return;   // superseded, or the player is gone
        std::vector<LocalEntry> unread;
        for (const auto& entry : listing.entries) {
            const auto found = known.find(entry.path);
            if (found == known.end() || !localProbeCurrent(found->second, entry) ||
                (force && !found->second.opened)) {
                unread.push_back(entry);
            }
        }
        queue->post([this, serial, directory, listing = std::move(listing)]() mutable {
            applyLocalList(serial, directory, std::move(listing.entries), std::move(listing.error),
                           std::move(listing.folders), listing.capped);
        });
        std::vector<std::pair<std::wstring, LocalProbe>> batch;
        auto lastPost = std::chrono::steady_clock::now();
        const auto flush = [&] {
            if (batch.empty()) return;
            queue->post([this, serial, directory, batch = std::move(batch)]() mutable {
                applyLocalProbes(serial, directory, std::move(batch));
            });
            batch.clear();
            lastPost = std::chrono::steady_clock::now();
        };
        for (const auto& file : unread) {
            if (token->load(std::memory_order_relaxed) != serial) return;   // superseded, or the player is gone
            LocalProbe probe = probeLocalFile(file.path, *token, serial);
            probe.size = file.size;
            probe.written = file.written;
            batch.emplace_back(file.path, probe);
            if (batch.size() >= kDurationBatch ||
                std::chrono::steady_clock::now() - lastPost >= kDurationBatchInterval) {
                flush();
            }
        }
        if (token->load(std::memory_order_relaxed) == serial) flush();
    }).detach();
}

void App::applyLocalList(std::uint64_t serial, std::wstring directory, std::vector<LocalEntry> entries,
                        std::wstring error, std::vector<std::wstring> folders, bool capped) {
    if (serial != localListSerial_ || !sameLocalDirectory(directory, localDirectory_)) return;
    localListLoading_ = false;
    localListError_ = std::move(error);
    if (!localListError_.empty()) {
        // A refresh failure leaves the last complete list usable. Changing
        // folders already cleared it before this request was started.
        appendDiagnostic("Folder list failed: " + wideToUtf8Text(localListError_));
        runPendingFolderStep();
        return;
    }
    // A folder row is its place among the folders: one pressed must not
    // come to open another when a folder appears ahead of it. The chooser
    // of a full deck shows no folder: a press on it stands.
    if (folders != localFolders_ && !localPendingPlay_ && settingsOpen_ && embyBrowserOpen_ &&
        browserSource_ == BrowserSource::Local) {
        panelPressArmed_ = false;
        pressedPanelKind_ = PanelHitKind::None;
    }
    localFolders_ = std::move(folders);
    localListFlat_ = localListRequestFlat_;
    localListCapped_ = capped;
    localEntries_ = std::move(entries);
    // A file changed since it was read shows no length until it is read
    // again, rather than the old one.
    for (auto& entry : localEntries_) {
        if (const auto known = localProbes_.find(entry.path);
            known != localProbes_.end() && localProbeCurrent(known->second, entry)) {
            entry.duration = known->second.duration;
            entry.subtitleStream = known->second.subtitleStream;
        }
    }
    orderLocalList();
    appendDiagnostic("Folder list: " + std::to_string(localEntries_.size()) +
                     (localListFlat_ ? " videos under " : " videos and " + std::to_string(localFolders_.size()) +
                                                              " folders in ") +
                     wideToUtf8Text(localDirectory_) + (localListCapped_ ? " (stopped at the limit)" : ""));
    // A step key or an end may have been waiting for this folder.
    runPendingFolderStep();
}

void App::requestSiblingFolder(const std::wstring& path) {
    if (path.empty() || emby::isLocator(path) || path.find(L"://") != std::wstring::npos) return;
    const std::wstring directory = localDirectory(path);
    if (directory.empty()) return;
    // The F6 list of the same folder, read or being read, answers instead.
    if (sameLocalDirectory(directory, localDirectory_) && (localFolderHasVideos() || localListLoading_)) return;
    // Only the folders the panes are in are kept.
    std::erase_if(siblingFolders_, [&](const SiblingFolder& folder) {
        if (sameLocalDirectory(folder.directory, directory)) return false;
        return std::none_of(paths_.begin(), paths_.end(), [&](const std::wstring& held) {
            return sameLocalDirectory(localDirectory(held), folder.directory);
        });
    });
    auto found = std::find_if(siblingFolders_.begin(), siblingFolders_.end(),
        [&](const SiblingFolder& folder) { return sameLocalDirectory(folder.directory, directory); });
    if (found == siblingFolders_.end()) {
        siblingFolders_.push_back(SiblingFolder{directory});
        found = std::prev(siblingFolders_.end());
    }
    // Read again for each video opened, so a file added since is walked;
    // the copy already read serves meanwhile.
    if (found->listing) return;
    found->listing = true;
    const std::uint64_t serial = found->serial = ++siblingFolderSerial_;
    std::thread([queue = mainQueue_, this, serial, directory] {
        auto entries = scanLocalFolder(directory);
        queue->post([this, serial, directory, entries = std::move(entries)]() mutable {
            applySiblingFolder(serial, directory, std::move(entries));
        });
    }).detach();
}

void App::applySiblingFolder(std::uint64_t serial, const std::wstring& directory, std::vector<LocalEntry> entries) {
    const auto found = std::find_if(siblingFolders_.begin(), siblingFolders_.end(),
        [&](const SiblingFolder& folder) { return folder.serial == serial && sameLocalDirectory(folder.directory, directory); });
    if (found == siblingFolders_.end()) return;
    found->listing = false;
    found->listed = true;
    found->entries = std::move(entries);
    runPendingFolderStep();
}

void App::applyLocalProbes(std::uint64_t serial, std::wstring directory,
                           std::vector<std::pair<std::wstring, LocalProbe>> batch) {
    if (serial != localListSerial_ || !sameLocalDirectory(directory, localDirectory_)) return;
    for (auto& [file, probe] : batch) {
        localProbes_[file] = probe;
        for (auto& entry : localEntries_) {
            if (entry.path == file) {
                entry.duration = probe.duration;
                entry.subtitleStream = probe.subtitleStream;
                break;
            }
        }
    }
    // By name, size, date or the session's shuffle this changes nothing; by
    // length the files take their places as their lengths arrive.
    orderLocalList();
}

void App::orderLocalList() {
    const auto previous = std::move(localList_);
    localList_ = localEntries_;
    orderLocalFolder(localList_, localDirectory_);
    // After the order, so a shuffle is the same with the filter and without.
    if (externalSubtitlesOnly()) std::erase_if(localList_, [](const LocalEntry& entry) { return !entry.subtitleFile; });
    const bool sameOrder = previous.size() == localList_.size() &&
        std::equal(previous.begin(), previous.end(), localList_.begin(), [](const LocalEntry& left, const LocalEntry& right) {
            return left.path == right.path;
        });
    // Lengths arrive asynchronously. A pressed index must not become a
    // different file before release when one of those lengths changes sort.
    // While the chooser of a full deck is up the rows name panes and Cancel,
    // not files: a press on one stands, and its release checks the row's id
    // and pane (releasePanelPress).
    if (!sameOrder && !localPendingPlay_ && settingsOpen_ && embyBrowserOpen_ &&
        browserSource_ == BrowserSource::Local) {
        panelPressArmed_ = false;
        pressedPanelKind_ = PanelHitKind::None;
    }
}

void App::openLocalList() {
    localCancelReplacement();
    embyCancelReplacement();
    if (settingsOpen_) rememberSheetScroll();
    localFollowVideo(paths_[embyPlaybackTarget()]);
    // The sheet's Folder tab comes here for a video of a server's too: with no
    // folder listed yet, that of another video beside it.
    for (std::size_t pane = 0; pane < kMaxPanes && localDirectory_.empty(); ++pane) localFollowVideo(paths_[pane]);
    openSheet();
    embyBrowserOpen_ = true;
    browserSource_ = BrowserSource::Local;
    // Where the list was left, not its top.
    restoreSheetScroll();
}

void App::localNavigate(int part) {
    if (localPendingPlay_) { localCancelReplacement(); return; }
    switch (part) {
    case 0:
        localOpenFolder(localParentFolder(localDirectory_));
        break;
    case 1:
        embyOpenBrowser();
        break;
    case 2:
        retryLocalList();
        break;
    default:
        break;
    }
}

void App::localOpenFolder(const std::wstring& directory) {
    if (directory.empty() || sameLocalDirectory(directory, localDirectory_)) return;
    listLocalFolder(directory);
}

void App::retryLocalList() {
    // The folder this sheet shows, even if another pane became the
    // playback target.
    listLocalFolder(localDirectory_, true);
}

FolderSort App::localFolderSort(const std::wstring& folder) const {
    if (ownFolderSorts_) {
        if (const auto* own = findFolderSort(folderSorts_, localFolderSortKey(folder))) return *own;
    }
    return lastChosenSort();
}

void App::localSetSort(int sort, const std::wstring& folder) {
    sort = std::clamp(sort, 0, emby::kSortKeyCount - 1);
    const auto key = emby::sortKeyFromIndex(sort);
    const auto next = chosenFolderSort(localFolderSort(folder), sort, key != emby::SortKey::Random,
                                       emby::sortDescendsByDefault(key));
    // A hidden Emby page with no sort of its own shows the sort chosen last,
    // which this is now; it is asked for again when it next shows, as an
    // Emby choice made while hidden has it (embySetSort). One in an order of
    // its own, as a show's seasons are and a playlist can be, stays.
    const auto before = embyPages_.size() > 1 ? embyPageSort(embyPages_.back()) : FolderSort{};
    const bool embyPage = embyPages_.size() > 1 && embyPageTakesSort(embyPages_.back()) && !before.ownOrder;
    embyBrowser_.sort = next.sort;
    embyBrowser_.descending = next.descending;
    recordFolderSort(folderSorts_, localFolderSortKey(folder), next);
    if (embyPage && embyPageSort(embyPages_.back()) != before) {
        if (embyDetails_) embyCloseDetails();
        embyRetireHiddenList();
    }
}

// Shared with the Emby browser's All videos, as the view is, unless each
// folder keeps its own, as the sort is: the folder is read again for the
// other arrangement, from its top.
void App::localSetFlat(bool flat) {
    if (flat == localFolderFlat(localDirectory_)) return;
    const bool embyPage = embyPageAcceptsFlat();
    const bool embyBefore = embyPage && embyPageFlat(embyPages_.back());
    // The folder's own while each folder keeps its own, and the one chosen
    // last, which every folder shows with the switch off.
    if (ownFolderSorts_) recordFolderFlat(folderFlats_, localFolderSortKey(localDirectory_), flat);
    embyBrowser_.flat = flat;
    // The Emby page behind this list asks for the choice when it next shows,
    // where it is the page's too.
    if (embyPage && embyPageFlat(embyPages_.back()) != embyBefore) embyRetireHiddenList();
    listLocalFolder(localDirectory_);
}

bool App::localFolderFlat(const std::wstring& folder) const {
    // A folder never switched to All videos shows its folders, whatever was
    // chosen last elsewhere.
    if (ownFolderSorts_) return folderShownFlat(folderFlats_, localFolderSortKey(folder));
    return embyBrowser_.flat;
}

void App::localToolbarAction(int part) {
    if (part == kPanelViewList || part == kPanelViewTiles) {
        localSetView(part == kPanelViewList ? 0 : 1);
        return;
    }
    if (part < 0 || part > 3) return;
    // Thumbnails, All videos and External subs are buttons of their own and
    // switch at once; the row saves them (activatePanelRow).
    if (part == 0) {
        localSetView(embyBrowser_.view == 0 ? 1 : 0);
        return;
    }
    if (part == 2) {
        localSetFlat(!localFolderFlat(localDirectory_));
        return;
    }
    if (part == 3) {
        setExternalSubtitlesOnly(!embyBrowser_.externalSubtitles);
        return;
    }
    const auto key = emby::sortKeyFromIndex(localFolderSort(localDirectory_).sort);
    const int selected = std::max(0, localSortChoice(key));
    PanelMenu menu;
    for (int choice = 0; choice < kLocalSortCount; ++choice) {
        menu.option(static_cast<unsigned>(choice + 1), localSortName(choice), choice == selected);
    }
    openPanelMenu(std::move(menu), SettingId::LocalToolbar, part, -1, [this, folder = localDirectory_](unsigned command) {
        // Chosen later: a video ending may have moved the list to another
        // folder, whose own sort this choice is not.
        if (ownFolderSorts_ && folder != localDirectory_ && !sameLocalDirectory(folder, localDirectory_)) return;
        // The checked key chosen again reverses it; Random reshuffles.
        // sortListBy saves for itself.
        if (command >= 1 && command <= kLocalSortCount) {
            sortListBy(static_cast<int>(localSortKey(static_cast<int>(command - 1))));
        }
    });
}

// A folder has no posters: the shell's thumbnail is a frame of the video,
// which a portrait tile only letterboxes. The folder is a list or
// thumbnails, the toolbar's Thumbnails switching between them; the
// browser's Posters shows as thumbnails here and stays the browser's choice
// until the list is chosen.
void App::localSetView(int part) {
    if (part == 0) embySetView(0);
    else if (part == 1 && embyBrowser_.view == 0) embySetView(2);
}

void App::activateLocalItem(int index, bool add) {
    if (index <= kLocalFolderParam) {
        // A folder opens in the list; it has nothing to add.
        const auto folder = static_cast<std::size_t>(kLocalFolderParam - index);
        if (!add && folder < localFolders_.size()) localOpenFolder(std::wstring(localFolders_[folder]));
        return;
    }
    if (index < 0 || static_cast<std::size_t>(index) >= localList_.size()) return;
    // Copies: opening the file may refresh the browser, and each pane owns
    // the order from which it was started even when another folder is shown.
    const std::wstring file = localList_[static_cast<std::size_t>(index)].path;
    const auto& queue = localList_;
    std::size_t pane = embyPlaybackTarget();
    if (add) {
        pane = kMaxPanes;
        for (std::size_t candidate = 0; candidate < kMaxPanes; ++candidate) {
            if (!paneLogicallyLoaded(candidate) && paths_[candidate].empty() && !embyPanes_[candidate]) {
                pane = candidate;
                break;
            }
        }
        if (pane == kMaxPanes) {
            LocalPendingPlay pending;
            pending.path = file;
            pending.queue = queue;
            pending.scroll = settingsScroll_;
            pending.paths = paths_;
            pending.mediaSerials = subtitleSerial_;
            localPendingPlay_ = std::move(pending);
            settingsScroll_ = 0.0F;
            panelPressArmed_ = false;
            pressedPanelKind_ = PanelHitKind::None;
            return;
        }
    }
    const bool first = !anyPaneLoaded();
    localPlayItem(file, queue, pane, add);
    if (first) centreFirstVideo(pane, index, file);
}

void App::localPlayItem(const std::wstring& path, const std::vector<LocalEntry>& queue,
                        std::size_t pane, bool add, bool selectTarget) {
    if (pane >= sources_.size() || path.empty() || emby::isLocator(path) ||
        path.find(L"://") != std::wstring::npos) return;
    // Callers can pass this destination's queue and path. openSource retires
    // both, so preserve the requested media before changing the destination.
    const std::wstring file = path;
    auto capturedQueue = queue;
    // Explorer's sole local video already had a folder sequence. Keep that
    // sequence when the browser adds a second pane, so its EOF no longer
    // depends on whichever folder the browser visits next. A manually
    // opened multi-pane deck retains its existing linked playback policy.
    const int single = singleLoadedPane();
    if (single >= 0 && static_cast<std::size_t>(single) != pane) {
        const auto legacyPane = static_cast<std::size_t>(single);
        const auto& legacyPath = paths_[legacyPane];
        if (!localPanes_[legacyPane] && !embyPanes_[legacyPane] && !legacyPath.empty() &&
            !emby::isLocator(legacyPath) && legacyPath.find(L"://") == std::wstring::npos) {
            LocalPanePlayback legacy;
            if (localListHolds(legacyPath)) {
                legacy.queue = localWalk(legacyPath);
            } else {
                // The old folder can be an unavailable share. Capture its
                // sole known item immediately, then enumerate off the UI
                // thread without changing the folder the browser is showing.
                legacy.queue.push_back(LocalEntry{legacyPath});
                const std::uint64_t serial = ++localQueueLoadSerial_;
                legacy.queueLoadSerial = serial;
                const std::wstring directory = localDirectory(legacyPath);
                const auto folderSort = localFolderSort(directory);
                const auto sort = emby::sortKeyFromIndex(folderSort.sort);
                const bool descending = folderSort.descending;
                const auto seed = sessionSeed_ ^ std::hash<std::wstring>{}(directory);
                std::thread([queue = mainQueue_, this, path = legacyPath, directory, serial, sort, descending, seed] {
                    auto entries = scanLocalFolder(directory);
                    orderLocalEntries(entries, sort, descending, seed);
                    queue->post([this, path, serial, entries = std::move(entries)]() mutable {
                        localApplyAdoptedQueue(serial, path, std::move(entries));
                    });
                }).detach();
            }
            // Linked single-video playback ignored this saved repeat flag.
            // Adoption must not suddenly wrap its current presentation time.
            legacy.suppressInheritedRepeat = sourceAutoRepeat_[legacyPane];
            localPanes_[legacyPane] = std::move(legacy);
        }
    }
    const bool emptyDeck = !anyPaneLoaded();
    const bool startPlaying = emptyDeck || playbackIntended();
    const bool retainedMute = (localPanes_[pane] && localPanes_[pane]->addedMuted) ||
                              (embyPanes_[pane] && embyPanes_[pane]->addedMuted);
    detachPaneSeekBarrier(pane);
    // Unlike Emby resolution, a local source can enable audio during open.
    // Clear only this bit first so an Add can never start an audible voice.
    if (add) setAudioMask(audioMask_ & ~(1U << pane));
    // Before the file opens: opening it sets its sound's tempo from the
    // speed (prepareSourceAudio), and put back to 1x only afterwards, a file
    // played after a video at 2x sounded an octave low for its whole length.
    startDelays_[pane] = 0.0;
    playbackRates_[pane] = 1.0;
    audio_.setRate(pane, 1.0F);
    openSource(pane, file);
    LocalPanePlayback state;
    state.queue = std::move(capturedQueue);
    state.addedMuted = add || retainedMute;
    localPanes_[pane] = std::move(state);
    // The unchanged master clock/barrier carries All pause. A separate
    // pane pause here would survive the viewer's later All Play action.
    sourcePaused_[pane] = false;
    sourcePausedTimes_[pane] = 0.0;
    // A deferred device-recovery open has no decoder for seekPaneTo yet;
    // preserve the same zero origin in that case as in the normal seek.
    syncAdjustments_[pane] = -clock_.position();
    seekPaneTo(pane, 0.0, true);
    if (!add && emptyDeck) setAudioMask(1U << pane);
    if (emptyDeck && !deviceRecoveryPending_) clock_.play();
    // Add leaves Solo before its video is selected: selecting moves the
    // video alone, and while the sound follows Solo that would be heard.
    if (add) {
        soloPane_ = -1;
        soloAudioFollow();
    }
    if (selectTarget) embySelectTarget(pane);
    if (add) expandedPane_ = retainedExpandedPane(expandedPane_, activePanes());
    showNotice(L"V" + std::to_wstring(positionForPane(pane) + 1) + L": " + localFileName(file) +
               (add ? L" \x2014 muted" : L"") + (startPlaying ? L"" : L" \x2014 paused with all panes"));
    layoutHoverControls();
    updateHoverControls();
    updateControls();
    updateTitle();
}

void App::localApplyAdoptedQueue(std::uint64_t serial, const std::wstring& path,
                               std::vector<LocalEntry> queue) {
    if (serial == 0) return;
    // The request follows a pane swap or device recovery, but replacement
    // retires its serial with the state. It never changes browser contents.
    for (std::size_t pane = 0; pane < localPanes_.size(); ++pane) {
        auto& state = localPanes_[pane];
        if (!state || state->queueLoadSerial != serial || paths_[pane] != path) continue;
        if (localEntryIndex(queue, path) < 0) queue.push_back(LocalEntry{path});
        state->queue = std::move(queue);
        state->queueLoadSerial = 0;
        break;
    }
}

void App::enqueueExternalFiles(std::vector<std::wstring> files, SingleInstance::RequestId id, bool startup) {
    externalOpenBatches_.push_back(ExternalOpenBatch{id, std::move(files), 0, startup, GetTickCount64()});
}

void App::activateExternalWindow() {
    if (!window_ || !IsWindow(window_)) return;
    if (IsIconic(window_)) ShowWindow(window_, SW_RESTORE);
    else if (!IsWindowVisible(window_)) ShowWindow(window_, SW_SHOW);
    if (!SetForegroundWindow(window_)) {
        FLASHWINFO flash{sizeof(FLASHWINFO), window_, FLASHW_TRAY | FLASHW_TIMERNOFG, 3, 0};
        FlashWindowEx(&flash);
    }
}

void App::drainExternalRequests() {
    if (!singleInstance_) return;
    for (auto& request : singleInstance_->takeRequests()) {
        enqueueExternalFiles(std::move(request.files), request.id);
        activateExternalWindow();
    }
}

void App::completeExternalBatch() {
    if (externalOpenBatches_.empty()) return;
    const auto& batch = externalOpenBatches_.front();
    if (singleInstance_ && !batch.startup) singleInstance_->completeRequest(batch.id);
    externalOpenBatches_.pop_front();
}

int App::externalLocalPane(const std::wstring& path) const {
    std::wstring normalized, error;
    if (!SingleInstance::normalizeLocalPath(path, normalized, error)) return -1;
    for (std::size_t pane = 0; pane < paths_.size(); ++pane) {
        if (paths_[pane].empty() || embyPanes_[pane] || emby::isLocator(paths_[pane]) ||
            paths_[pane].find(L"://") != std::wstring::npos) continue;
        std::wstring candidate;
        if (SingleInstance::normalizeLocalPath(paths_[pane], candidate, error) &&
            CompareStringOrdinal(normalized.c_str(), -1, candidate.c_str(), -1, TRUE) == CSTR_EQUAL) {
            // A path reserves its pane even before probing or recovery has
            // constructed the decoder. Focusing it never issues another seek.
            return static_cast<int>(pane);
        }
    }
    return -1;
}

void App::focusExternalPane(std::size_t pane) {
    if (pane >= kMaxPanes) return;
    if (soloPane_ >= 0 && soloPane_ != static_cast<int>(pane)) {
        soloPane_ = -1;
        soloAudioFollow();
    }
    if (expandedPane_ >= 0 && expandedPane_ != static_cast<int>(pane)) expandedPane_ = -1;
    embySelectTarget(pane);
    lastPointerPane_ = static_cast<int>(pane);
    showNotice(L"Already open in " + embyTargetLabel());
    layoutHoverControls();
    updateControls();
}

int App::externalSubtitleVideoPane(const std::wstring& path, std::size_t* length) const {
    const std::wstring directory = localDirectory(path);
    const std::wstring stem = localStem(path);
    const int target = subtitlePane();
    int best = -1;
    std::size_t bestLength = 0;
    for (std::size_t pane = 0; pane < paths_.size(); ++pane) {
        if (!paneLogicallyLoaded(pane) || embyPanes_[pane] || emby::isLocator(paths_[pane]) ||
            paths_[pane].find(L"://") != std::wstring::npos ||
            !sameLocalDirectory(localDirectory(paths_[pane]), directory)) continue;
        const std::wstring video = localStem(paths_[pane]);
        if (!subtitleNameFitsVideo(stem, video)) continue;
        // The longest name it fits, as in its folder; of panes playing that
        // video, the one subtitle keys act on.
        if (video.size() > bestLength || (video.size() == bestLength && static_cast<int>(pane) == target)) {
            best = static_cast<int>(pane);
            bestLength = video.size();
        }
    }
    if (length) *length = bestLength;
    return best;
}

bool App::deferExternalSubtitle(const std::wstring& path, std::size_t openLength) {
    const std::wstring directory = localDirectory(path);
    const std::wstring stem = localStem(path);
    std::size_t bestBatch = 0;
    std::size_t bestIndex = 0;
    std::size_t bestLength = openLength;
    bool found = false;
    auto& front = externalOpenBatches_.front();
    for (std::size_t b = 0; b < externalOpenBatches_.size(); ++b) {
        const auto& batch = externalOpenBatches_[b];
        for (std::size_t i = b == 0 ? front.next + 1 : batch.next; i < batch.files.size(); ++i) {
            const auto& file = batch.files[i];
            if (isSessionFile(file) || isSubtitleFile(file)) continue;
            std::wstring video, error;
            if (!SingleInstance::normalizeLocalPath(file, video, error) ||
                !sameLocalDirectory(localDirectory(video), directory)) continue;
            // Only a name it fits better than any video already open.
            const std::wstring name = localStem(video);
            if (name.size() > bestLength && subtitleNameFitsVideo(stem, name)) {
                bestBatch = b;
                bestIndex = i;
                bestLength = name.size();
                found = true;
            }
        }
    }
    if (!found) return false;
    // Which entries were moved to wait for a video, kept beside the files.
    const auto marks = [](ExternalOpenBatch& entry) -> std::vector<bool>& {
        entry.deferred.resize(entry.files.size());
        return entry.deferred;
    };
    std::wstring subtitle = std::move(front.files[front.next]);
    auto& frontMarks = marks(front);
    front.files.erase(front.files.begin() + static_cast<std::ptrdiff_t>(front.next));
    frontMarks.erase(frontMarks.begin() + static_cast<std::ptrdiff_t>(front.next));
    if (bestBatch == 0) --bestIndex;   // the subtitle was ahead of it
    auto& batch = externalOpenBatches_[bestBatch];
    auto& batchMarks = marks(batch);
    // After the subtitles moved there before it and ahead of those that came
    // with the video, which came later: they go on it in the order they
    // came, the last one shown.
    std::size_t at = bestIndex + 1;
    while (at < batch.files.size() && batchMarks[at]) ++at;
    batch.files.insert(batch.files.begin() + static_cast<std::ptrdiff_t>(at), std::move(subtitle));
    batchMarks.insert(batchMarks.begin() + static_cast<std::ptrdiff_t>(at), true);
    return true;
}

void App::openExternalSubtitle(const std::wstring& path) {
    int pane = externalSubtitleVideoPane(path);
    if (pane < 0) pane = subtitlePane();
    if (pane < 0) {
        showNotice(L"Open a video first, then its subtitles");
        return;
    }
    // An Emby item still being resolved has nothing to show them on, and
    // another pane did not ask for them.
    if (!paneLogicallyLoaded(static_cast<std::size_t>(pane))) {
        showNotice(L"The video is still opening; open its subtitles again once it plays");
        return;
    }
    addSubtitleFile(static_cast<std::size_t>(pane), path);
}

void App::findExternalSubtitleVideo(const std::wstring& requested, const std::wstring& subtitle) {
    const std::uint64_t serial = externalSubtitleLookup_ = ++externalSubtitleSerial_;
    externalSubtitleLookupSince_ = GetTickCount64();
    // Later launches wait for it, so say what the player is doing.
    showNotice(L"Looking beside " + localFileName(subtitle) + L" for its video\x2026");
    // The folder can be an unavailable share. Its parent path, not the text
    // before the last slash: "D:" alone is that drive's current folder.
    std::thread([queue = mainQueue_, this, serial, requested, subtitle] {
        const auto videos = scanLocalFolder(std::filesystem::path(subtitle).parent_path().wstring());
        const int found = videoForSubtitle(subtitle, videos);
        std::wstring video = found >= 0 ? videos[static_cast<std::size_t>(found)].path : std::wstring();
        queue->post([this, serial, requested, subtitle, video = std::move(video)] {
            applyExternalSubtitleVideo(serial, requested, subtitle, video);
        });
    }).detach();
}

void App::applyExternalSubtitleVideo(std::uint64_t serial, const std::wstring& requested,
                                     const std::wstring& subtitle, const std::wstring& video) {
    if (serial == 0 || serial != externalSubtitleLookup_) return;
    externalSubtitleLookup_ = 0;
    if (externalOpenBatches_.empty()) return;
    auto& batch = externalOpenBatches_.front();
    if (batch.next >= batch.files.size() || batch.files[batch.next] != requested) return;
    // A video opened meanwhile takes the subtitles on the next pass, and
    // one launched meanwhile is the one meant rather than the folder's.
    if (anyPaneLoaded() || deferExternalSubtitle(subtitle, 0)) return;
    if (video.empty()) {
        showNotice(L"No video beside " + localFileName(requested) + L" has its name");
        ++batch.next;
        return;
    }
    // As if it had come with the launch: the deck opens it, and the
    // subtitles go on it.
    if (!batch.deferred.empty()) {
        batch.deferred.resize(batch.files.size());
        batch.deferred.insert(batch.deferred.begin() + static_cast<std::ptrdiff_t>(batch.next), false);
    }
    batch.files.insert(batch.files.begin() + static_cast<std::ptrdiff_t>(batch.next), video);
}

void App::loadExternalLocalQueue(std::size_t pane, const std::wstring& path,
                                emby::SortKey sort, bool descending) {
    if (pane >= localPanes_.size() || !localPanes_[pane] || paths_[pane] != path) return;
    const std::uint64_t serial = ++localQueueLoadSerial_;
    localPanes_[pane]->queueLoadSerial = serial;
    const std::wstring directory = localDirectory(path);
    const auto seed = sessionSeed_ ^ std::hash<std::wstring>{}(directory);
    // The folder can be an unavailable share. Its late result follows this
    // pane's media serial/path without replacing the browser's current page.
    std::thread([queue = mainQueue_, this, path, directory, serial, sort, descending, seed] {
        auto entries = scanLocalFolder(directory);
        orderLocalEntries(entries, sort, descending, seed);
        queue->post([this, path, serial, entries = std::move(entries)]() mutable {
            localApplyAdoptedQueue(serial, path, std::move(entries));
        });
    }).detach();
}

// An empty deck -- a fresh launch, or a window whose videos were all closed
// -- opens the launch the way the command line always has: one deck of up to
// five in the saved Linked/Independent mode with the saved audio panes, then
// a synchronized start. Several files given to one launch (dropped on the
// executable, Send to) are meant to be compared, not added one by one.
// Subtitle files in the launch are left at the end of it, in their order,
// for the passes after: by then its videos are open, and one of a later
// launch can still take them.
void App::openExternalDeck() {
    auto& batch = externalOpenBatches_.front();
    std::vector<std::wstring> files;
    // Those moved here from earlier launches first, as they came first.
    std::vector<std::wstring> subtitles;
    std::vector<std::wstring> ownSubtitles;
    std::size_t leftOut = 0;
    for (; batch.next < batch.files.size(); ++batch.next) {
        const auto& requested = batch.files[batch.next];
        if (isSessionFile(requested)) {
            importVideoSets(requested);
            continue;
        }
        std::wstring path, error;
        if (!SingleInstance::normalizeLocalPath(requested, path, error)) {
            showNotice(L"Could not add this file: " + error);
            continue;
        }
        if (isSubtitleFile(path)) {
            const bool moved = batch.next < batch.deferred.size() && batch.deferred[batch.next];
            (moved ? subtitles : ownSubtitles).push_back(std::move(path));
        } else if (files.size() < kMaxPanes) {
            files.push_back(std::move(path));
        } else {
            ++leftOut;
        }
    }
    subtitles.insert(subtitles.end(), std::make_move_iterator(ownSubtitles.begin()),
                     std::make_move_iterator(ownSubtitles.end()));
    if (!files.empty()) {
        loadFiles(files);
        // loadFiles leaves the deck paused at zero; this is Space's start.
        togglePlayback();
    }
    if (leftOut > 0) {
        showNotice(L"Five videos fit at once; " + std::to_wstring(leftOut) +
                   (leftOut == 1 ? L" file was not opened." : L" files were not opened."));
    }
    if (subtitles.empty()) {
        completeExternalBatch();
        return;
    }
    batch.files.insert(batch.files.end(), std::make_move_iterator(subtitles.begin()),
                       std::make_move_iterator(subtitles.end()));
}

void App::processExternalFiles() {
    // Modal timers also tick while a menu/common dialog is open. Wait until
    // its owner is enabled and no press/drag or replacement choice is armed,
    // nor a menu of ours open, whose choice is about the panes as it shows
    // them.
    GUITHREADINFO gui{sizeof(GUITHREADINFO)};
    const bool menuOpen = GetGUIThreadInfo(GetCurrentThreadId(), &gui) &&
                          (gui.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE));
    // A subtitle's folder still being read holds the launches behind it, so
    // that its own video opens first and takes it. A folder that does not
    // answer -- a share asleep, a huge listing -- holds them only so long:
    // with a launch waiting past the hold, the read's answer is let go and
    // the subtitle goes behind that launch, which then opens and, with
    // nothing open of the subtitle's name, takes it, as a video opened by
    // hand meanwhile would. Nothing waiting, it waits as long as the read.
    if (externalSubtitleLookup_ && externalOpenBatches_.size() > 1 &&
        GetTickCount64() - externalSubtitleLookupSince_ >= kExternalSubtitleLookupHoldMs) {
        externalSubtitleLookup_ = 0;
        auto aside = std::move(externalOpenBatches_.front());
        externalOpenBatches_.pop_front();
        externalOpenBatches_.push_back(std::move(aside));
        showNotice(L"The subtitle's folder is still being read; opening the next file first");
    }
    if (externalFilesProcessing_ || externalSubtitleLookup_ || localPendingPlay_ || embyPendingPlay_ ||
        panelMenu_.has_value() || menuOpen || (window_ && !IsWindowEnabled(window_)) ||
        controlDrag_ != ControlDrag::None || panelPressArmed_ || draggingPane_ || pressedBarItem_ >= 0 ||
        pressedChipPane_ >= 0) return;
    externalFilesProcessing_ = true;
    struct ProcessingGuard {
        bool& processing;
        ~ProcessingGuard() { processing = false; }
    } guard{externalFilesProcessing_};
    // A long packet consisting of duplicates must not monopolize a frame.
    for (unsigned processed = 0; processed < 16 && !externalOpenBatches_.empty(); ++processed) {
        auto& batch = externalOpenBatches_.front();
        if (batch.next >= batch.files.size()) {
            completeExternalBatch();
            continue;
        }
        const auto& requested = batch.files[batch.next];
        // Into an empty deck the launch's videos open as one deck. A launch
        // with subtitles and no video waits for the video the first of them
        // belongs to, from its folder.
        const bool videoLeft = std::any_of(
            batch.files.begin() + static_cast<std::ptrdiff_t>(batch.next), batch.files.end(),
            [](const std::wstring& file) { return !isSessionFile(file) && !isSubtitleFile(file); });
        if (!anyPaneLoaded() && videoLeft) {
            openExternalDeck();
            continue;
        }
        if (isSessionFile(requested)) {
            importVideoSets(requested);
            ++batch.next;
            continue;
        }
        std::wstring path, error;
        if (!SingleInstance::normalizeLocalPath(requested, path, error)) {
            showNotice(L"Could not add this file: " + error);
            ++batch.next;
            continue;
        }
        if (isSubtitleFile(path)) {
            // A video of its name on its way -- later in this launch, or in a
            // launch behind it -- takes it, unless one open fits it as well.
            std::size_t openLength = 0;
            const int openPane = externalSubtitleVideoPane(path, &openLength);
            if (deferExternalSubtitle(path, openLength)) continue;
            // Explorer starts one launch per file selected, and the video's
            // can reach the player a little after its subtitles'. Worth
            // waiting for when no open video fits, or only one with a
            // shorter name than another could have: with "Show.mkv" open,
            // "Show.S01E01.chs.ass" is likely "Show.S01E01.mkv"'s.
            const std::wstring stem = localStem(path);
            const auto lastDot = stem.rfind(L'.');
            const bool betterPossible = openPane < 0 || (lastDot != std::wstring::npos && lastDot > openLength);
            if (betterPossible && GetTickCount64() - batch.arrived < kExternalSubtitleWaitMs) break;
            if (!anyPaneLoaded()) {
                findExternalSubtitleVideo(requested, path);
                break;
            }
            openExternalSubtitle(path);
            ++batch.next;
            continue;
        }
        if (const int existing = externalLocalPane(path); existing >= 0) {
            focusExternalPane(static_cast<std::size_t>(existing));
            ++batch.next;
            continue;
        }
        std::vector<LocalEntry> queue;
        const bool queueCached = localListHolds(path);
        const auto folderSort = localFolderSort(localDirectory(path));
        const auto queueSort = emby::sortKeyFromIndex(folderSort.sort);
        const bool queueDescending = folderSort.descending;
        if (queueCached) {
            queue = localWalk(path);
        } else {
            queue.push_back(LocalEntry{path});
        }
        std::size_t pane = kMaxPanes;
        for (std::size_t candidate = 0; candidate < kMaxPanes; ++candidate) {
            if (!paneLogicallyLoaded(candidate) && paths_[candidate].empty() && !embyPanes_[candidate]) {
                pane = candidate;
                break;
            }
        }
        if (pane < kMaxPanes) {
            // The deck already shows something (an empty one was opened
            // above), so this is explicit Add: muted, other panes untouched.
            localPlayItem(path, queue, pane, true);
            if (!queueCached) loadExternalLocalQueue(pane, path, queueSort, queueDescending);
            ++batch.next;
            continue;
        }
        LocalPendingPlay pending;
        pending.path = std::move(path);
        pending.queue = std::move(queue);
        pending.external = true;
        pending.sheetOpen = settingsOpen_;
        pending.browserOpen = embyBrowserOpen_;
        pending.browserByEdge = embyBrowserByEdge_;
        pending.browserSource = browserSource_;
        pending.queueNeedsLoad = !queueCached;
        pending.queueSort = queueSort;
        pending.queueDescending = queueDescending;
        pending.scroll = settingsScroll_;
        pending.paths = paths_;
        pending.mediaSerials = subtitleSerial_;
        if (settingsOpen_) rememberSheetScroll();
        localPendingPlay_ = std::move(pending);
        settingsOpen_ = embyBrowserOpen_ = true;
        browserSource_ = BrowserSource::Local;
        embyBrowserByEdge_ = false;
        settingsScroll_ = 0.0F;
        panelPressArmed_ = false;
        pressedPanelKind_ = PanelHitKind::None;
        controlsLastInteraction_ = GetTickCount64();
        setControlsVisible(true);
        break;
    }
}

void App::leaveExternalChooser(const LocalPendingPlay& pending) {
    settingsOpen_ = pending.sheetOpen;
    embyBrowserOpen_ = pending.browserOpen;
    embyBrowserByEdge_ = pending.browserByEdge;
    browserSource_ = pending.browserSource;
    // What these name was not on the screen: a shut sheet fades out with the
    // chooser's own rows on it, not with another face's.
    chooserFading_ = !settingsOpen_;
}

void App::localCancelReplacement() {
    if (!localPendingPlay_) return;
    const bool external = localPendingPlay_->external;
    if (external) leaveExternalChooser(*localPendingPlay_);
    settingsScroll_ = localPendingPlay_->scroll;
    localPendingPlay_.reset();
    panelPressArmed_ = false;
    pressedPanelKind_ = PanelHitKind::None;
    // A drag of the chooser's content or of its thumb goes with it: what
    // stands there next -- the list it covered, or no sheet at all -- is not
    // what was grabbed, and is not scrolled by it.
    if (controlDrag_ == ControlDrag::PanelScroll || controlDrag_ == ControlDrag::PanelScrollbar) endControlDrag(false);
    // So does one of the sheet's edge, where the sheet goes too.
    if (controlDrag_ == ControlDrag::SheetEdge && !settingsOpen_) endControlDrag(true);
    if (external) embyAskRetiredList();
    // Dropping only this batch leaves later independently accepted launches
    // intact. Their next chooser is created by a later frame, never here.
    if (external) completeExternalBatch();
}

void App::localWithdrawExternalChooser() {
    if (!localPendingPlay_ || !localPendingPlay_->external) return;
    leaveExternalChooser(*localPendingPlay_);
    settingsScroll_ = localPendingPlay_->scroll;
    localPendingPlay_.reset();
    panelPressArmed_ = false;
    pressedPanelKind_ = PanelHitKind::None;
    // A drag of its content or of its thumb goes with it, as when it is
    // cancelled: the sheet put back is not what was grabbed.
    if (controlDrag_ == ControlDrag::PanelScroll || controlDrag_ == ControlDrag::PanelScrollbar) endControlDrag(false);
    if (controlDrag_ == ControlDrag::SheetEdge && !settingsOpen_) endControlDrag(true);
    // The batch stays at the file the chooser was for: the next pass of
    // processExternalFiles opens it in a pane freed meanwhile, or asks
    // again.
}

void App::localConfirmReplacement(std::size_t pane) {
    if (!localPendingPlay_ || pane >= kMaxPanes) return;
    auto pending = std::move(*localPendingPlay_);
    // Restore the browser's position before discarding the moved snapshot.
    if (pending.external) leaveExternalChooser(pending);
    settingsScroll_ = pending.scroll;
    localPendingPlay_.reset();
    panelPressArmed_ = false;
    pressedPanelKind_ = PanelHitKind::None;
    if (pending.external) embyAskRetiredList();
    if (pending.external) {
        if (const int existing = externalLocalPane(pending.path); existing >= 0) {
            focusExternalPane(static_cast<std::size_t>(existing));
            if (!externalOpenBatches_.empty()) ++externalOpenBatches_.front().next;
            return;
        }
    }
    if (paths_[pane] != pending.paths[pane] || subtitleSerial_[pane] != pending.mediaSerials[pane]) {
        showNotice(pending.external ? L"That pane changed. Choose its replacement again."
                                    : L"That pane changed. Add again to choose its replacement.");
        return;
    }
    localPlayItem(pending.path, pending.queue, pane, true);
    if (pending.external) {
        if (pending.queueNeedsLoad)
            loadExternalLocalQueue(pane, pending.path, pending.queueSort, pending.queueDescending);
        if (!externalOpenBatches_.empty()) ++externalOpenBatches_.front().next;
    }
}

std::vector<PanelRow> App::buildLocalReplacementRows(float) const {
    std::vector<PanelRow> rows;
    if (!localPendingPlay_) return rows;
    PanelRow heading;
    heading.kind = PanelRowKind::Header;
    heading.label = L"All five panes are occupied";
    rows.push_back(std::move(heading));
    PanelRow note;
    note.kind = PanelRowKind::Note;
    note.wrapNote = true;
    note.label = L"Replace one pane with " + localFileName(localPendingPlay_->path) +
                 L" from the beginning (muted).";
    if (localPendingPlay_->external && !externalOpenBatches_.empty()) {
        const auto& batch = externalOpenBatches_.front();
        const auto remaining = batch.files.size() - std::min(batch.next, batch.files.size());
        note.label += L" " + std::to_wstring(remaining) +
                      (remaining == 1 ? L" file remains in this launch." : L" files remain in this launch.") +
                      L" Cancel skips the remaining files from this launch and keeps all panes. Later launches stay queued.";
    }
    rows.push_back(std::move(note));
    PanelRow cancel;
    cancel.kind = PanelRowKind::Buttons;
    cancel.id = SettingId::LocalReplaceCancel;
    cancel.options = {L"Cancel \x2014 keep all panes"};
    rows.push_back(std::move(cancel));
    const auto order = panesByPosition();
    for (std::size_t position = 0; position < kMaxPanes; ++position) {
        const auto pane = static_cast<std::size_t>(order[position]);
        const auto& slot = embyPanes_[pane];
        const auto title = slot ? slot->title : localFileName(paths_[pane]);
        PanelRow row;
        row.kind = PanelRowKind::CompactItem;
        row.id = SettingId::LocalReplaceChoice;
        row.param = static_cast<int>(pane);
        row.label = L"V" + std::to_wstring(position + 1) + L" \x2014 " + title;
        row.video = static_cast<int>(position);
        row.value = audioPaneEnabled(pane) ? L"Audio on" : L"Muted";
        row.tiles.push_back({.key = slot ? slot->imageKey : localThumbnailKey(paths_[pane], 400)});
        rows.push_back(std::move(row));
    }
    return rows;
}

// The text, marks and pictures of an Item or Tiles row of the folder, from
// the files its params name.
void App::fillLocalRowContent(PanelRow& row, const ListRowMarks& marks) const {
    if (!row.contentPending) return;
    row.contentPending = false;
    const auto entryAt = [&](int param) -> const LocalEntry* {
        return param >= 0 && static_cast<std::size_t>(param) < localList_.size()
            ? &localList_[static_cast<std::size_t>(param)] : nullptr;
    };
    const auto folderAt = [&](int param) -> const std::wstring* {
        if (param > kLocalFolderParam) return nullptr;
        const auto index = static_cast<std::size_t>(kLocalFolderParam - param);
        return index < localFolders_.size() ? &localFolders_[index] : nullptr;
    };
    // Every video under the folder: one in a folder further in says which,
    // after its own name, so a narrow sheet still shows the name.
    const auto title = [&](const LocalEntry& entry) {
        std::wstring name = localFileName(entry.path);
        if (localListFlat_) {
            const std::wstring folder = localRelativeFolder(entry.path, localDirectory_);
            if (!folder.empty()) name += L"  \x00B7  " + folder;
        }
        return name;
    };
    // Every local file being played is marked, including the same file
    // independently opened in more than one pane, and so is the folder of
    // the list it is in further down: in the colour of the first of them on
    // the screen.
    const auto markedPosition = [&](const PaneArray<int>& rows, int param) {
        int position = -1;
        for (std::size_t pane = 0; pane < kMaxPanes && param != -1; ++pane) {
            const int place = marks.localPositions[pane];
            if (rows[pane] == param && place >= 0 && (position < 0 || place < position)) position = place;
        }
        return position;
    };
    const auto playingPosition = [&](int param) { return markedPosition(marks.localPlaying, param); };
    const auto holdingPosition = [&](int param) { return markedPosition(marks.localHolding, param); };
    const auto length = [](const LocalEntry& entry) {
        return entry.duration > 0.0 ? formatTime(entry.duration) : std::wstring();
    };
    // A video with subtitles to show is marked, so which ones have them can
    // be seen before choosing.
    const auto subtitleTag = [](const LocalEntry& entry) {
        return localHasSubtitles(entry) ? std::wstring(L"Sub") : std::wstring();
    };
    if (row.kind == PanelRowKind::Item) {
        // A folder opens, as an Emby folder's row does.
        if (const std::wstring* folder = folderAt(row.param)) {
            row.playingPosition = holdingPosition(row.param);
            row.current = row.playingPosition >= 0;
            row.label = localFileName(*folder);
            row.entry = PanelEntryKind::Folder;
            return;
        }
        const LocalEntry* entry = entryAt(row.param);
        if (!entry) return;
        row.playingPosition = playingPosition(row.param);
        row.current = row.playingPosition >= 0;
        row.addAvailable = true;
        if (row.current) row.progress = marks.playheadAt(row.playingPosition);
        row.label = title(*entry);
        row.hint = row.label;
        // A narrow sheet cuts the folder off the label: the pointer resting
        // on the row shows where the file is.
        if (localListFlat_) {
            const std::wstring folder = localRelativeFolder(entry->path, localDirectory_);
            if (!folder.empty()) row.hint = folder + L"\\" + localFileName(entry->path);
        }
        // Length and size side by side; the size alone until the length is read.
        const std::wstring time = length(*entry);
        row.value = time.empty() ? formatFileSize(entry->size) : time + L"   " + formatFileSize(entry->size);
        row.tag = subtitleTag(*entry);
        return;
    }
    if (row.kind != PanelRowKind::Tiles) return;
    const int imageWidth = std::max(200, static_cast<int>(std::ceil(row.tileWidth * uiScale_ * 2.0F / 100.0F)) * 100);
    const std::size_t count = row.tileParams.size();
    row.options.assign(count, std::wstring());
    row.tiles.assign(count, PanelTile{});
    for (std::size_t part = 0; part < count; ++part) {
        auto& tile = row.tiles[part];
        const LocalEntry* entry = entryAt(row.tileParams[part]);
        if (!entry) continue;
        tile.addAvailable = true;
        tile.playing = playingPosition(row.tileParams[part]);
        if (tile.playing >= 0) tile.progress = marks.playheadAt(tile.playing);
        if (tile.playing >= 0 && row.selected < 0) row.selected = static_cast<int>(part);
        row.options[part] = title(*entry);
        tile.key = localThumbnailKey(entry->path, imageWidth);
        // Its length and size, as a row has them.
        const std::wstring time = length(*entry);
        tile.badge = time.empty() ? formatFileSize(entry->size) : time + L"   " + formatFileSize(entry->size);
        tile.tag = subtitleTag(*entry);
    }
}

std::vector<PanelRow> App::buildLocalRows(float sheetWidth, std::vector<PanelListRun>* runs) const {
    if (runs) runs->clear();
    if (localPendingPlay_) return buildLocalReplacementRows(sheetWidth);
    std::vector<PanelRow> rows;
    PanelRowAppender add(rows);
    const PanelMetrics metrics;
    const float innerWidth = panelListSpan(sheetWidth, uiScale_).width;

    if (localDirectory_.empty() && !localListLoading_) {
        add.header(L"Folder");
        rows.back().pinned = true;
        add.note(L"Open a video file, and the folder it is in is listed here.");
        return rows;
    }
    // Up stays away at the top of a drive or a share, the others in their
    // places; toolbars as the Emby browser's, Up beside the folder's name.
    {
        PanelRow& way = add.buttons(SettingId::LocalNav,
                                    {localParentFolder(localDirectory_).empty() ? L"" : L"\x2191", L"Emby\x2026", L"\x21BB"});
        way.toolbar = true;
        way.lead = localFolderCrumb(localDirectory_);
        way.hint = localDirectory_;
    }
    {
        const auto folderSort = localFolderSort(localDirectory_);
        const auto key = emby::sortKeyFromIndex(folderSort.sort);
        const int choice = localSortChoice(key);
        std::wstring sort = localSortName(std::max(0, choice));
        if (key != emby::SortKey::Random) sort += choice >= 0 && folderSort.descending ? L" \x2193" : L" \x2191";
        // Sort opens its drop-down; Thumbnails and All videos switch at once,
        // lit while they are on, as the Emby browser's filters do.
        PanelRow& toolbar = add.buttons(SettingId::LocalToolbar, {L"Thumbnails", sort + L" \x25BE", L"All videos"});
        toolbar.buttonsOn = {embyBrowser_.view != 0, false, localFolderFlat(localDirectory_)};
        toolbar.selected = embyBrowser_.view;
        toolbar.columnNames = !embyBrowser_.view && !browserListInTwoLines(sheetWidth, uiScale_);
        if (externalSubtitleFilter_) {
            toolbar.options.push_back(L"External subs");
            toolbar.buttonsOn.push_back(externalSubtitlesOnly());
        }
        toolbar.toolbar = true;
    }
    // The folder, the way around and the view stay under the header while
    // the list scrolls, as in the Emby browser.
    for (auto& row : rows) row.pinned = true;
    // The folders of a folder listed with them; every video under it lists
    // none.
    const std::size_t folders = localListFlat_ ? 0 : localFolders_.size();
    const bool nothing = localList_.empty() && folders == 0;
    if (localListLoading_) add.note(nothing ? L"Reading the folder\x2026" : L"Refreshing the folder\x2026");
    else if (!localListError_.empty()) {
        add.note(localListError_ + (nothing ? std::wstring() : L" Showing the last successful list."));
        rows.back().alert = true;
        PanelRow retry;
        retry.kind = PanelRowKind::Buttons;
        retry.id = SettingId::LocalRetry;
        retry.options = {L"Retry"};
        retry.toolbar = true;
        rows.push_back(std::move(retry));
    } else if (localList_.empty() && localFolderHasVideos()) {
        add.note(localListFlat_ ? L"No video in this folder or its subfolders has external subtitles."
                                : L"No video in this folder has external subtitles.");
    } else if (nothing) add.note(localListFlat_ ? L"No videos in this folder or its subfolders." : L"No videos in this folder.");
    if (!nothing) {
        std::wstring count;
        if (folders > 0) count = std::to_wstring(folders) + (folders == 1 ? L" folder" : L" folders");
        if (!localList_.empty()) {
            if (!count.empty()) count += L"  \x00B7  ";
            // Narrowed, how many of the folder's it lists.
            const std::size_t videos = externalSubtitlesOnly() ? localEntries_.size() : localList_.size();
            if (externalSubtitlesOnly()) count += std::to_wstring(localList_.size()) + L" of ";
            count += std::to_wstring(videos) + (videos == 1 ? L" video" : L" videos");
            if (localListFlat_) count += L", subfolders included";
        }
        rows[1].value = std::move(count);
    }
    // Narrowed, also of a list that shows none: the rest were not looked at.
    if (localListCapped_ && (!nothing || localFolderHasVideos())) {
        add.note(L"Only the first " + std::to_wstring(kLocalFlatLimit) +
                 (externalSubtitlesOnly() ? L" were checked." : L" are listed.") +
                 L" Open a folder further in for the rest.");
    }

    // The folder is not made row by row: a run says where its rows go and
    // which files they name, and fillLocalRowContent gives a row its text,
    // marks and pictures (withListRuns, or once it is near the screen).
    // Its folders lead, as an Emby folder's do.
    std::vector<PanelListRun> listRuns;
    std::size_t listedRows = 0;
    const int perLine = panelLandscapeColumns(innerWidth, uiScale_);
    const auto listing = [&](std::size_t entries, int firstParam, int paramStep, bool twoLine) {
        if (entries == 0) return;
        PanelListRun run;
        run.at = rows.size() + listedRows;
        run.entries = entries;
        // A folder has no picture to show: it is a line of the list in either
        // view, over the videos' tiles.
        run.kind = embyBrowser_.view == 0 || paramStep < 0 ? PanelRowKind::Item : PanelRowKind::Tiles;
        run.id = SettingId::LocalItem;
        run.firstParam = firstParam;
        run.paramStep = paramStep;
        run.perLine = perLine;
        run.tileWidth = panelTileWidthFor(innerWidth, perLine, uiScale_, metrics);
        run.tileAspect = 16.0F / 9.0F;
        run.tileLines = 2;
        run.twoLine = twoLine && run.kind == PanelRowKind::Item;
        listedRows += run.rowCount();
        listRuns.push_back(run);
    };
    // In a narrow sheet the list has two lines a video, and its folders one,
    // as the Emby browser's.
    listing(folders, kLocalFolderParam, -1, false);
    listing(localList_.size(), 0, 1, browserListInTwoLines(sheetWidth, uiScale_));
    return withListRuns(std::move(rows), std::move(listRuns), runs);
}

// ---------------------------------------------------------------------------
// Explorer's file types

void App::refreshFileTypesStatus() {
    fileTypes_ = fileAssociationStatus(currentExecutablePath());
}

void App::fileTypesAction(int part) {
    std::wstring error;
    if (part == 0) {
        if (registerFileAssociations(currentExecutablePath(), error)) {
            appendDiagnostic("File types registered for " + wideToUtf8Text(currentExecutablePath()));
            showNotice(L"Registered: choose QuadDeck in Default apps");
            // Windows keeps the choice of default to the user.
            openDefaultAppsSettings();
        } else {
            appendDiagnostic("File types not registered: " + wideToUtf8Text(error));
            showNotice(L"Could not register: " + error);
        }
    } else {
        if (unregisterFileAssociations(error)) {
            appendDiagnostic("File types removed");
            showNotice(L"QuadDeck removed from Explorer's file types");
        } else {
            appendDiagnostic("File types not fully removed: " + wideToUtf8Text(error));
            showNotice(L"Could not remove everything: " + error);
        }
    }
    refreshFileTypesStatus();
}

}  // namespace quaddeck
