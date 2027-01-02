// Emby information pages, their cast and crew, and a person's page. Browsing
// details is read-only; the explicit play actions alone adopt a playback
// sequence and enter the existing player.
#include "App.hpp"
#include "AppInternal.hpp"
#include "Diagnostics.hpp"
#include "TextEncoding.hpp"

#include <algorithm>
#include <iomanip>
#include <memory>
#include <sstream>

namespace quaddeck {
using namespace app_internal;
namespace {
constexpr int kDetailPageSize = 300;
constexpr int kDetailSequenceLimit = 20000;
// Library lookups out at once. The server's requests go one at a time
// through one queue, so more would not answer sooner, only keep a click
// waiting behind them.
constexpr std::size_t kLibraryLookupsAtOnce = 4;
// A card of the cast at 96 DPI, two of them on a line of the narrowest sheet,
// and its picture's width and shape. Four are shown until asked for the rest,
// in whole lines.
constexpr float kEmbyCastTile = 190.0F;
constexpr float kEmbyCastPicture = 48.0F;
constexpr float kEmbyCastAspect = 48.0F / 82.0F;
constexpr std::size_t kEmbyCastShown = 4;
// An episode's tile at 96 DPI, as the browser's thumbnails; a trailer's and
// an extra's are the same.
constexpr float kEmbyEpisodeTile = kPanelFlatTile;
// Under this an episode's name has two lines, as in the browser.
constexpr float kEmbyNarrowTile = 190.0F;
// A similar title's, as the browser's posters.
constexpr float kEmbySimilarTile = 150.0F;
// How many information pages Back walks through, each opened from the one
// before by a similar title.
constexpr std::size_t kDetailChain = 16;

void addPart(std::wstring& text, const std::wstring& part, const wchar_t* separator = L"  \u00B7  ") {
    if (part.empty()) return;
    if (!text.empty()) text += separator;
    text += part;
}

std::wstring joined(const std::vector<std::string>& values, std::size_t limit = 12) {
    std::wstring result;
    for (std::size_t i = 0; i < values.size() && i < limit; ++i) {
        addPart(result, utf8ToWideText(values[i]), L", ");
    }
    return result;
}

std::wstring rating(double value) {
    std::wostringstream text;
    text.imbue(std::locale::classic());
    text << std::fixed << std::setprecision(1) << value;
    return text.str();
}

std::wstring sideTitle(const emby::Item& item) {
    return item.originalTitle == item.name ? std::wstring{} : utf8ToWideText(item.originalTitle);
}

std::wstring timeLeft(const emby::Item& item) {
    return formatTime(emby::secondsFromTicks(std::max<std::int64_t>(0, item.runTimeTicks - item.positionTicks))) + L" left";
}

bool hasResume(const emby::Item& item) {
    const double position = emby::secondsFromTicks(item.positionTicks);
    const double duration = emby::secondsFromTicks(item.runTimeTicks);
    return position > 5.0 && (duration <= 0.0 || position < duration - 5.0);
}

// Under a person's picture: the name, and on the second line the part an
// actor plays, or what the rest of the crew did.
std::wstring creditCaption(const emby::Person& person) {
    std::wstring caption = utf8ToWideText(person.name);
    std::string part = person.role;
    if (part.empty() && !emby::isCast(person)) part = person.type;
    if (part.empty() && person.type == "GuestStar") part = "Guest star";
    if (!part.empty()) caption += L"\n" + utf8ToWideText(part);
    return caption;
}
}

std::string App::embyCurrentLibraryId() const {
    return embyDetails_ ? embyDetails_->libraryId : embyPageLibraryId();
}

std::string App::embyPageLibraryId() const {
    for (auto page = embyPages_.rbegin(); page != embyPages_.rend(); ++page) {
        // A search, the favorites, a person's titles and Continue watching
        // list every library at once: what was opened from them is not known
        // to be in the library beneath. A search in the folder beneath stays
        // in it.
        if (page->kind == EmbyPage::Kind::Search && page->searchesScope()) continue;
        if (page->kind == EmbyPage::Kind::Search || page->kind == EmbyPage::Kind::Favorites ||
            page->kind == EmbyPage::Kind::Person || page->kind == EmbyPage::Kind::Resume) {
            return {};
        }
        if (page->kind == EmbyPage::Kind::Library) return page->id;
    }
    return {};
}

std::string App::embyLibraryType(const std::string& libraryId) const {
    if (libraryId.empty()) return {};
    for (const auto& library : embyViews_) {
        if (library.id == libraryId && (library.type == "CollectionFolder" || library.type == "UserView")) {
            return library.collectionType;
        }
    }
    return {};
}

bool App::embyRememberLibrary(const emby::Item& item, const std::string& libraryId) {
    if (item.id.empty() || libraryId.empty()) return false;
    // Only a film's or a series' library is ever asked for
    // (embyTryOpenDetails): a season's episodes take no room here.
    if (item.type != "Movie" && item.type != "Series") return false;
    // Collections, Playlists and the folders view list what other
    // libraries hold: seen there, a title is not placed.
    if (!emby::libraryHoldsItsTitles(embyLibraryType(libraryId))) return false;
    auto found = embyItemLibraries_.find(item.id);
    if (found == embyItemLibraries_.end()) {
        // Full, the title remembered first makes room: one just placed is
        // always kept.
        while (embyItemLibraries_.size() >= kEmbyRememberedLibraries && !embyItemLibraryOrder_.empty()) {
            embyItemLibraries_.erase(embyItemLibraryOrder_.front());
            embyItemLibraryOrder_.pop_front();
        }
        found = embyItemLibraries_.emplace(item.id, std::set<std::string>{}).first;
        embyItemLibraryOrder_.push_back(item.id);
    }
    found->second.insert(libraryId);
    return true;
}

std::string App::embyItemLibraryId(const emby::Item& item) const {
    const auto current = embyCurrentLibraryId();
    if (!current.empty()) return current;
    const auto parentType = embyLibraryType(item.parentId);
    if (!parentType.empty() && emby::libraryHoldsItsTitles(parentType)) return item.parentId;
    const auto found = embyItemLibraries_.find(item.id);
    return found != embyItemLibraries_.end() && found->second.size() == 1 ? *found->second.begin() : std::string();
}

void App::embyResolveResumeLibraries() { embyResolveLibraries(embyResume_); }

void App::embyResolveShownLibraries() {
    if (embyPages_.size() <= 1) embyResolveLibraries(embyResume_);
    else if (embyPages_.back().kind == EmbyPage::Kind::Favorites || embyPages_.back().kind == EmbyPage::Kind::Person ||
             embyPages_.back().kind == EmbyPage::Kind::Resume) {
        embyResolveLibraries(embyItems_);
    }
}

void App::embyResolveLibraries(const std::vector<emby::Item>& items) {
    if (!emby_.session().signedIn() || embyViews_.empty()) return;
    for (const auto& item : items) {
        if (item.type != "Movie" && item.type != "Series") continue;
        // A parent that is a library places the title, unless it is one
        // that only points at it: that title is asked about like the rest.
        if (!embyLibraryType(item.parentId).empty() && embyRememberLibrary(item, item.parentId)) continue;
        if (embyItemLibraries_.contains(item.id) || embyLibraryLookups_.contains(item.id) ||
            embyLibraryUnknown_.contains(item.id)) {
            continue;
        }
        // A long favorites list asks a few at a time, so a click queues
        // behind no more than those; the rest keep the original browsing
        // path until an answer frees a slot.
        if (embyLibraryLookups_.size() >= kLibraryLookupsAtOnce) break;
        embyLibraryLookups_.insert(item.id);
        const auto account = embyAccountSerial_;
        emby_.request("GET", emby::ancestorsPath(item.id, emby_.session().userId), "",
                      [this, item, account](const EmbyClient::Response& response) {
            embyLibraryLookupArrived(account, item, response);
        });
    }
}

void App::embyLibraryLookupArrived(std::uint64_t account, const emby::Item& item,
                                   const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    embyLibraryLookups_.erase(item.id);
    if (response.status == 401) { embySessionExpired(); return; }
    const auto ancestors = response.ok ? emby::parseAncestorsArray(response.body) : std::nullopt;
    const auto library = ancestors ? emby::uniqueAncestorLibraryId(*ancestors, embyViews_) : std::string();
    // Unknown, or in a library that is not kept, a title stays on the
    // original browsing path and is set aside: not asked about on every
    // reply, where it would hold a slot a title that can be placed needs.
    // Full, the set starts again, as Refresh starts it.
    if (library.empty() || !embyRememberLibrary(item, library)) {
        if (embyLibraryUnknown_.size() >= kEmbyRememberedLibraries) embyLibraryUnknown_.clear();
        embyLibraryUnknown_.insert(item.id);
    }
    // The slot goes to the next title of the list shown. A list as long
    // as everything remembered does not go on from here: each title it
    // placed would make room by forgetting another of the same list, to
    // be asked about again without end. Its next reply asks the next few.
    if (embyItems_.size() < kEmbyRememberedLibraries &&
        (embyItemLibraries_.contains(item.id) || embyLibraryUnknown_.contains(item.id))) {
        embyResolveShownLibraries();
    }
}

void App::embyAskPlayingAncestors() {
    if (!emby_.session().signedIn()) return;
    const auto played = [this](const std::string& id) {
        for (std::size_t pane = 0; pane < embyPanes_.size(); ++pane) {
            if (embyPaneAccountMatches(pane) && embyPanes_[pane]->itemId == id) return true;
        }
        return false;
    };
    // What no pane plays any more goes, so the answers stay a few.
    std::erase_if(embyPlayingAncestors_, [&](const auto& known) { return !played(known.first); });
    for (std::size_t pane = 0; pane < embyPanes_.size(); ++pane) {
        if (!embyPaneAccountMatches(pane)) continue;
        const std::string& id = embyPanes_[pane]->itemId;
        if (id.empty() || embyPlayingAncestors_.contains(id) || embyPlayingAncestorsAsking_.contains(id)) continue;
        embyPlayingAncestorsAsking_.insert(id);
        const auto account = embyAccountSerial_;
        emby_.request("GET", emby::ancestorsPath(id, emby_.session().userId), "",
                      [this, account, id](const EmbyClient::Response& response) {
            embyPlayingAncestorsArrived(account, id, response);
        });
    }
}

void App::embyPlayingAncestorsArrived(std::uint64_t account, const std::string& itemId,
                                      const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    embyPlayingAncestorsAsking_.erase(itemId);
    if (response.status == 401) { embySessionExpired(); return; }
    // A failed answer is kept as none: the folders the list and the item's
    // reply named are still marked, and it is not asked for every frame.
    std::vector<std::string> ids;
    if (const auto ancestors = response.ok ? emby::parseAncestorsArray(response.body) : std::nullopt) {
        for (const auto& ancestor : *ancestors) ids.push_back(ancestor.id);
    } else {
        appendDiagnostic("Emby: the folders above a played item could not be read (status " +
                         std::to_string(response.status) + ")");
    }
    embyPlayingAncestors_[itemId] = std::move(ids);
}

void App::embyToggleLibraryDetails(const std::string& libraryId) {
    const auto library = libraryId.empty() ? embyCurrentLibraryId() : libraryId;
    const auto type = embyLibraryType(library);
    if (type != "movies" && type != "tvshows") return;
    const auto& server = emby_.session().serverId;
    const bool enabled = embyLibraryDetailsEnabled(embyLibraries_, server, library, type);
    if (!setEmbyLibraryDetailsEnabled(embyLibraries_, server, library, !enabled)) {
        showNotice(L"Cannot save another library preference");
        return;
    }
    if (enabled && embyDetails_ && embyDetails_->libraryId == library) {
        embyCloseDetails();
        embyResumeList();
    }
    scheduleAppSettingsSave();
}

bool App::embyOpensDetails(const emby::Item& item, int param) const {
    if (item.type != "Movie" && item.type != "Series") return false;
    // A person's page has its own switch: off, its titles play (a series
    // lists its seasons) whatever their libraries say. The resume row is
    // the home page's, never a person's.
    if (param >= 0 && !embyBrowser_.personDetails && !embyPages_.empty() &&
        embyPages_.back().kind == EmbyPage::Kind::Person) {
        return false;
    }
    const auto library = embyItemLibraryId(item);
    return embyLibraryDetailsEnabled(embyLibraries_, emby_.session().serverId, library, embyLibraryType(library));
}

bool App::embyTryOpenDetails(const emby::Item& item, int param) {
    if (!embyOpensDetails(item, param)) return false;
    const auto library = embyItemLibraryId(item);
    // Freeze the source list. A queued page/refresh may finish, but cannot
    // change what Back returns to or reorder a sequence behind the detail.
    // What it had out is asked for again once the list shows
    // (embyResumeList); with nothing out, what an earlier page dropped
    // stays noted.
    if (embyLoading_ || embyLoadingMore_ || embyRefreshing_) {
        embyListDropped_ = EmbyDroppedList{embyListOut(), embyCurrentReturnTo(), embyListArrangement_};
    }
    ++embyRequestSerial_;
    embyLoading_ = embyLoadingMore_ = embyRefreshing_ = embyRefreshQuiet_ = false;
    // A search still asking its libraries stops asking: its replies would
    // be dropped anyway.
    if (embySearchDropped_) embySearchDropped_->store(true);
    embySearchDropped_.reset();
    EmbyDetails detail;
    detail.item = item;
    detail.libraryId = library;
    noteHeldEntry();
    detail.sourceScroll = settingsScroll_;
    if (const auto* listed = embyParamItem(param); listed && listed->id == item.id) detail.sourceEntry = param;
    // The list it was opened from: the page's, or one of the home page's
    // shelves. A param that names nothing leaves the page's.
    std::size_t chosen = 0;
    std::string sourcePage;
    std::vector<emby::Item> narrowed;
    if (const auto* source = embyListAsShown(embyParamList(param, chosen, &sourcePage), chosen, narrowed)) {
        detail.sourceItems = *source;
        detail.sourceChosen = static_cast<int>(chosen);
        detail.sourcePage = std::move(sourcePage);
    } else {
        detail.sourceItems = param < 0 ? embyResume_ : embyItems_;
        detail.sourceChosen = param < 0 ? -param - 1 : param;
        detail.sourcePage = param < 0 || embyPages_.empty() ? "resume" : embyPageKey(embyPages_.back());
    }
    embyDetails_ = std::move(detail);
    settingsScroll_ = 0.0F;
    panelPressArmed_ = false;
    pressedPanelKind_ = PanelHitKind::None;
    embyRequestDetails();
    return true;
}

float* App::embyDetailsPlaceSlot() {
    if (settingsOpen_ && embyBrowserOpen_ && browserSource_ == BrowserSource::Emby) {
        return embyPendingPlay_ ? &embyPendingPlay_->scroll : &settingsScroll_;
    }
    if (localPendingPlay_ && localPendingPlay_->external && localPendingPlay_->sheetOpen &&
        localPendingPlay_->browserOpen && localPendingPlay_->browserSource == BrowserSource::Emby) {
        return &localPendingPlay_->scroll;
    }
    return nullptr;
}

void App::embyCloseDetails() {
    ++embyDetailsSerial_;
    ++embyDetailChildrenSerial_;
    if (!embyDetails_) return;
    embyListScroll_ = embyDetails_->sourceScroll;
    // Under a chooser of a pane to replace -- the Emby browser's own, or
    // Explorer's -- the scroll is the chooser's, and the list it puts back
    // when it closes shows where the information page was opened from,
    // unless that page is asked for again (embyRequestPage).
    if (auto* slot = embyDetailsPlaceSlot()) *slot = embyListScroll_;
    embyDetails_.reset();
    panelPressArmed_ = false;
    pressedPanelKind_ = PanelHitKind::None;
}

void App::embyRequestDetails() {
    if (!embyDetails_ || !emby_.session().signedIn()) return;
    thumbnails_.forgetFailures();
    auto& detail = *embyDetails_;
    detail.loading = true;
    detail.error.clear();
    detail.serial = ++embyDetailsSerial_;
    const auto serial = detail.serial;
    emby_.request("GET", emby::itemDetailsPath(emby_.session().userId, detail.item.id), "",
                  [this, serial](const EmbyClient::Response& response) { embyDetailsArrived(serial, response); });
    if (detail.item.type == "Series") {
        detail.preferredSeasonId = detail.seasonId;
        detail.seasonId.clear();
        detail.episodes.clear();
        embyRequestDetailChildren();
    }
    embyRequestDetailLists();
}

void App::embyRequestDetailLists() {
    if (!embyDetails_ || !emby_.session().signedIn()) return;
    auto& detail = *embyDetails_;
    const auto serial = detail.serial;
    const std::string user = emby_.session().userId;
    detail.listsOut = emby::kDetailListCount;
    for (int index = 0; index < emby::kDetailListCount; ++index) {
        const auto list = static_cast<emby::DetailList>(index);
        emby_.request("GET", emby::detailListPath(list, user, detail.item.id), "",
                      [this, serial, list](const EmbyClient::Response& response) {
            embyDetailListArrived(serial, list, response);
        });
    }
}

void App::embyDetailListArrived(std::uint64_t serial, emby::DetailList list, const EmbyClient::Response& response) {
    if (!embyDetails_ || embyDetails_->serial != serial || embyDetailsSerial_ != serial) return;
    auto& detail = *embyDetails_;
    detail.listsOut = std::max(0, detail.listsOut - 1);
    if (response.status == 401) { embySessionExpired(); return; }
    const auto result = response.ok ? emby::parseItems(response.body) : std::nullopt;
    if (!result) {
        // The page is whole without it: the log says so, and what an
        // earlier answer listed stays.
        appendDiagnostic(std::string("Emby: ") + emby::detailListName(list) + " of item " + detail.item.id +
                         " could not be read (status " + std::to_string(response.status) + ")");
        return;
    }
    // A page asked for again still shows what it listed: a tile pressed
    // there is given up when the answer puts another title in its place.
    const std::string pressed = embyPressedItem();
    detail.lists[static_cast<std::size_t>(list)] = emby::detailListItems(list, result->items, detail.item.id);
    embyKeepPressOn(pressed);
}

void App::embyDetailListAction(emby::DetailList list, int index, bool add) {
    if (!embyDetails_ || index < 0) return;
    const auto& detail = *embyDetails_;
    const auto& items = detail.lists[static_cast<std::size_t>(list)];
    if (static_cast<std::size_t>(index) >= items.size()) return;
    if (list == emby::DetailList::Similar && !add) { embyOpenSimilar(index); return; }
    // A copy: the request it starts may replace the page.
    const auto item = items[static_cast<std::size_t>(index)];
    if (!emby::isPlayableVideo(item)) return;
    const auto queue = emby::takeQueue(items, index, emby::detailListPage(list, detail.item.id));
    embyRequestPlay(item, queue, add, false);
}

void App::embyOpenSimilar(int index) {
    if (!embyDetails_ || !emby_.session().signedIn() || index < 0) return;
    auto& current = *embyDetails_;
    const auto& similar = current.lists[static_cast<std::size_t>(emby::DetailList::Similar)];
    if (static_cast<std::size_t>(index) >= similar.size()) return;
    current.scroll = settingsScroll_;
    EmbyDetails next;
    next.item = similar[static_cast<std::size_t>(index)];
    // Titles like one of a library are taken to be that library's.
    next.libraryId = current.libraryId;
    // Page Up and Page Down from it walk the titles it was chosen among.
    next.sourceItems = similar;
    next.sourceChosen = index;
    next.sourcePage = emby::detailListPage(emby::DetailList::Similar, current.item.id);
    // Closed for the list, it leaves the list where the first page found it.
    next.sourceScroll = current.sourceScroll;
    // Back walks the pages it came through. Past a long walk the newest
    // page takes the place of the one it was opened from.
    std::size_t depth = 0;
    for (auto above = current.from; above; above = above->from) ++depth;
    next.from = depth < kDetailChain ? std::make_shared<EmbyDetails>(current) : current.from;
    embyDetails_ = std::move(next);
    settingsScroll_ = 0.0F;
    panelPressArmed_ = false;
    pressedPanelKind_ = PanelHitKind::None;
    embyRequestDetails();
}

void App::embyLeaveDetails() {
    if (!embyDetails_) return;
    // Held here: the page it names replaces the one holding it.
    const auto from = embyDetails_->from;
    if (from) {
        embyRestoreDetails(*from);
    } else {
        embyCloseDetails();
        // The list beneath goes on with what this page dropped of it.
        embyResumeList();
    }
}

void App::embyRestoreDetails(const EmbyDetails& details) {
    embyDetails_ = details;
    // What it had out when it was left was dropped with it.
    embyDetails_->serial = ++embyDetailsSerial_;
    // Its place goes where the Emby face's is kept now; behind another
    // face, or under a chooser, that is not the sheet's scroll, which is
    // theirs.
    if (auto* slot = embyDetailsPlaceSlot()) *slot = embyDetails_->scroll;
    panelPressArmed_ = false;
    pressedPanelKind_ = PanelHitKind::None;
    if (embyDetails_->loading || embyDetails_->childrenLoading) embyRequestDetails();
    else if (embyDetails_->listsOut > 0) embyRequestDetailLists();
}

const std::vector<emby::Item>* App::embyDetailRowItems(SettingId id) const {
    if (!embyDetails_) return nullptr;
    const auto list = [this](emby::DetailList which) {
        return &embyDetails_->lists[static_cast<std::size_t>(which)];
    };
    switch (id) {
    case SettingId::EmbyDetailEpisode: return &embyDetails_->episodes;
    case SettingId::EmbyDetailSimilar: return list(emby::DetailList::Similar);
    case SettingId::EmbyDetailTrailer: return list(emby::DetailList::Trailers);
    case SettingId::EmbyDetailExtra: return list(emby::DetailList::Extras);
    default: return nullptr;
    }
}

void App::embyDetailsArrived(std::uint64_t serial, const EmbyClient::Response& response) {
    if (!embyDetails_ || embyDetails_->serial != serial || embyDetailsSerial_ != serial) return;
    auto& detail = *embyDetails_;
    detail.loading = false;
    if (response.status == 401) { embySessionExpired(); return; }
    const auto item = response.ok ? emby::parseItem(response.body) : std::nullopt;
    if (!item || item->id != detail.item.id || item->type != detail.item.type) {
        detail.error = L"Details could not be loaded. Choose Refresh to try again.";
        return;
    }
    const std::string entryId = detail.item.playlistItemId;
    detail.item = *item;
    detail.item.playlistItemId = entryId;
    // The page's poster of a video is drawn in the video's shape.
    if (item->streamsRead && item->primaryImageItemId.empty()) {
        embyNoteVideoShape(item->id, VideoShape{item->storedAspect, item->displayAspect});
    }
}

void App::embyRequestDetailChildren(int startIndex) {
    if (!embyDetails_ || embyDetails_->item.type != "Series" || !emby_.session().signedIn()) return;
    auto& detail = *embyDetails_;
    const auto serial = detail.serial;
    const auto childSerial = ++embyDetailChildrenSerial_;
    const auto seasonId = detail.seasonId;
    detail.childrenLoading = true;
    detail.childrenBlocked = false;
    detail.childrenError.clear();
    if (startIndex == 0) {
        detail.playlistAdopted = false;
        if (seasonId.empty()) detail.seasons.clear();
        else detail.episodes.clear();
        detail.childrenTotal = 0;
    }
    const int limit = startIndex < kDetailSequenceLimit
        ? std::min(kDetailPageSize, kDetailSequenceLimit - startIndex) : kDetailPageSize;
    const auto& user = emby_.session().userId;
    const auto path = seasonId.empty()
        ? emby::seasonsPath(detail.item.id, user, emby::kBrowserItemFields, startIndex, limit)
        : emby::episodesPath(detail.item.id, user, seasonId, emby::kBrowserItemFields, startIndex, limit);
    emby_.request("GET", path, "", [this, serial, childSerial, seasonId, startIndex](const EmbyClient::Response& response) {
        embyDetailChildrenArrived(serial, childSerial, seasonId, startIndex, response);
    });
}

void App::embyDetailChildrenArrived(std::uint64_t serial, std::uint64_t childSerial,
                                  const std::string& seasonId, int startIndex,
                                  const EmbyClient::Response& response) {
    if (!embyDetails_ || embyDetails_->serial != serial || serial != embyDetailsSerial_ ||
        childSerial != embyDetailChildrenSerial_ || seasonId != embyDetails_->seasonId) return;
    auto& detail = *embyDetails_;
    detail.childrenLoading = false;
    if (response.status == 401) { embySessionExpired(); return; }
    const auto result = response.ok ? emby::parseItems(response.body) : std::nullopt;
    if (!result) {
        detail.childrenBlocked = true;
        detail.childrenError = L"The season or episode list could not be loaded.";
        return;
    }
    auto& items = seasonId.empty() ? detail.seasons : detail.episodes;
    for (const auto& item : result->items) {
        if (item.type == (seasonId.empty() ? "Season" : "Episode")) items.push_back(item);
    }
    detail.childrenTotal = std::max(result->total, startIndex + static_cast<int>(result->items.size()));
    if (!seasonId.empty()) {
        const std::string page = "detail-season:" + detail.item.id + "/" + seasonId;
        for (std::size_t pane = 0; pane < embyPanes_.size(); ++pane) {
            if (!embyPaneAccountMatches(pane) || embyPanes_[pane]->queue.page != page) continue;
            emby::adoptQueue(embyPanes_[pane]->queue, items, embyPanes_[pane]->itemId, page);
        }
    }
    const int next = startIndex + static_cast<int>(result->items.size());
    if (next < detail.childrenTotal && next < kDetailSequenceLimit && !result->items.empty()) {
        embyRequestDetailChildren(next);
        return;
    }
    if (result->items.empty() && next < detail.childrenTotal) detail.childrenBlocked = true;
    if (seasonId.empty() && !detail.seasons.empty()) {
        auto first = std::find_if(detail.seasons.begin(), detail.seasons.end(),
            [&detail](const emby::Item& item) { return item.id == detail.preferredSeasonId; });
        if (first == detail.seasons.end()) first = std::find_if(detail.seasons.begin(), detail.seasons.end(),
            [](const emby::Item& item) { return item.indexNumber > 0; });
        detail.preferredSeasonId.clear();
        embyChooseDetailSeason(first == detail.seasons.end() ? 0 : static_cast<int>(first - detail.seasons.begin()));
    }
}

void App::embyChooseDetailSeason(int index) {
    if (!embyDetails_ || index < 0 || index >= static_cast<int>(embyDetails_->seasons.size())) return;
    const auto id = embyDetails_->seasons[static_cast<std::size_t>(index)].id;
    if (id == embyDetails_->seasonId && !embyDetails_->childrenBlocked) return;
    embyDetails_->seasonId = id;
    panelPressArmed_ = false;
    pressedPanelKind_ = PanelHitKind::None;
    embyRequestDetailChildren();
}

void App::embyDetailAction(int action) {
    if (!embyDetails_) return;
    auto& detail = *embyDetails_;
    if (action == 2) { detail.expanded = !detail.expanded; return; }
    if (action == 5) {
        embySetFavorite(detail.item.id, utf8ToWideText(emby::displayTitle(detail.item)), !detail.item.favorite);
        return;
    }
    if (action == 6) {
        if (!emby::takesPlayedMark(detail.item)) return;
        embySetPlayed(detail.item.id, utf8ToWideText(emby::displayTitle(detail.item)), !detail.item.played);
        return;
    }
    if (detail.item.type == "Series") {
        if (action == 3 && !detail.seasonId.empty()) {
            const auto season = std::find_if(detail.seasons.begin(), detail.seasons.end(),
                [&](const emby::Item& item) { return item.id == detail.seasonId; });
            if (season == detail.seasons.end()) return;
            EmbyPage page;
            page.kind = EmbyPage::Kind::Season;
            page.id = season->id;
            page.seriesId = detail.item.id;
            page.itemType = "Season";
            page.title = emby::displayTitle(*season);
            detail.scroll = settingsScroll_;
            page.fromDetails = std::make_shared<EmbyDetails>(detail);
            embyPushPage(std::move(page));
            return;
        }
        if (action != 0) return;
        if (const int next = embyDetailNextEpisode(); next >= 0) {
            embyDetailEpisodeAction(next, 0);
            return;
        }
        // None to go on with here: to where one is chosen.
        for (std::size_t i = 0; i < panelRows_.size() && i < panelLayout_.rows.size(); ++i) {
            if (panelRows_[i].id == SettingId::EmbyDetailSeason || panelRows_[i].id == SettingId::EmbyDetailEpisode) {
                settingsScroll_ = std::clamp(settingsScroll_ + panelLayout_.rows[i].row.y - panelLayout_.content.y,
                                               0.0F, panelLayout_.maxScroll);
                break;
            }
        }
        return;
    }
    if (action < 0 || action > 4 || !emby::isPlayableVideo(detail.item)) return;
    const auto item = detail.item;
    auto queue = emby::takeQueue(detail.sourceItems, detail.sourceChosen, detail.sourcePage);
    const bool add = action >= 3;
    if (action == 1 || action == 4) {
        const auto account = embyAccountSerial_;
        const auto serial = detail.serial;
        PanelMenu menu;
        menu.option(1, hasResume(item) ? L"Resume" : L"Play").option(2, L"From beginning");
        openPanelMenu(std::move(menu), SettingId::EmbyDetailAction, action, -1,
                      [this, account, serial, item, queue = std::move(queue), add](unsigned command) mutable {
            if (!command || command > 2 || account != embyAccountSerial_ || !embyDetails_ ||
                !settingsOpen_ || !embyBrowserOpen_ ||
                embyDetails_->serial != serial || embyDetails_->item.id != item.id) return;
            embyRequestPlay(item, std::move(queue), add, command == 2);
        });
        return;
    }
    embyRequestPlay(item, std::move(queue), add, false);
}

int App::embyDetailNextEpisode() const {
    if (!embyDetails_ || embyDetails_->item.type != "Series") return -1;
    const auto& episodes = embyDetails_->episodes;
    // While the selected video is on this season, show the actual episode
    // rather than the last one whose progress the server happened to send.
    const auto target = embyPlaybackTarget();
    if (embyPaneAccountMatches(target) && !embyPanes_[target]->endHandled) {
        const auto& id = embyPanes_[target]->itemId;
        const auto active = std::find_if(episodes.begin(), episodes.end(), [&](const auto& episode) {
            return !id.empty() && episode.id == id && emby::isPlayableVideo(episode);
        });
        if (active != episodes.end()) return static_cast<int>(active - episodes.begin());
    }
    const auto place = [&](const auto& wanted) {
        const auto found = std::find_if(episodes.begin(), episodes.end(), [&](const emby::Item& episode) {
            return emby::isPlayableVideo(episode) && !episode.played && wanted(episode);
        });
        return found == episodes.end() ? -1 : static_cast<int>(found - episodes.begin());
    };
    const int started = place(hasResume);
    return started >= 0 ? started : place([](const emby::Item&) { return true; });
}

void App::embyDetailEpisodeAction(int index, int action) {
    if (!embyDetails_ || index < 0 || index >= static_cast<int>(embyDetails_->episodes.size())) return;
    auto& detail = *embyDetails_;
    const auto item = detail.episodes[static_cast<std::size_t>(index)];
    if (!emby::isPlayableVideo(item)) return;
    if (action < 0 || action > 3) return;
    auto queue = emby::takeQueue(detail.episodes, index, "detail-season:" + detail.item.id + "/" + detail.seasonId);
    const bool add = action >= 2;
    const bool fromBeginning = action == 1 || action == 3;
    embyRequestPlay(item, std::move(queue), add, fromBeginning);
}

std::vector<PanelRow> App::buildEmbyDetailRows(float clientWidth) const {
    std::vector<PanelRow> rows;
    if (!embyDetails_) return rows;
    const auto& detail = *embyDetails_;
    const auto& item = detail.item;
    PanelRowAppender add(rows);
    const auto note = [&add](const std::wstring& label, bool alert = false) {
        if (!label.empty()) add.note(label).alert = alert;
    };
    PanelRow navigation;
    navigation.kind = PanelRowKind::Buttons;
    navigation.id = SettingId::EmbyNav;
    // The list pages' toolbar (buildEmbyRows). Across the window it stands
    // beside the sheet's tabs, Back with the name of the page it goes to.
    navigation.options = {L"\u2190", L"Search", L"Favorites", L"Home", L"\u21bb"};
    navigation.toolbar = true;
    navigation.lead = embyDetailBackName() + L" \x203A " + utf8ToWideText(item.name);
    // Stays under the header while the page and its episodes scroll.
    navigation.pinned = true;
    rows.push_back(std::move(navigation));
    if (embyNewPlaylistShown()) rows.push_back(embyNewPlaylistRow());
    PanelRow hero;
    hero.kind = PanelRowKind::MediaDetail;
    hero.id = SettingId::EmbyDetailAction;
    auto& media = hero.mediaDetail;
    media.compactActions = true;
    media.series = item.type == "Series";
    media.title = utf8ToWideText(item.name.empty() ? item.type : item.name);
    media.original = sideTitle(item);
    if (item.communityRating) media.rating = rating(*item.communityRating);
    if (item.productionYear > 0) addPart(media.metadata, std::to_wstring(item.productionYear));
    if (item.type == "Series" && !detail.seasons.empty()) {
        addPart(media.metadata, std::to_wstring(detail.seasons.size()) + (detail.seasons.size() == 1 ? L" season" : L" seasons"));
    }
    if (item.runTimeTicks > 0) addPart(media.metadata, formatTime(emby::secondsFromTicks(item.runTimeTicks)));
    addPart(media.metadata, utf8ToWideText(item.officialRating));
    if (item.criticRating) addPart(media.metadata, L"Critics " + rating(*item.criticRating) + L"%");
    media.genres = joined(item.genres);
    if (!item.videoInfo.empty()) addPart(media.mediaInfo, L"Video  " + utf8ToWideText(item.videoInfo), L"\n");
    if (!item.audioInfo.empty()) addPart(media.mediaInfo, L"Audio  " + utf8ToWideText(item.audioInfo), L"\n");
    if (!item.studios.empty()) addPart(media.mediaInfo, L"Studio  " + joined(item.studios, 3), L"\n");
    // The cast are the pictures under the synopsis, each opening its person.
    std::vector<std::string> directors;
    for (const auto& person : item.people) {
        if (person.type == "Director") directors.push_back(person.name);
    }
    if (!directors.empty()) addPart(media.mediaInfo, L"Director  " + joined(directors, 3), L"\n");
    const bool technicalDetails = !media.mediaInfo.empty();
    if (!detail.expanded) media.mediaInfo.clear();
    media.overview = utf8ToWideText(item.overview);
    if (!item.taglines.empty()) media.overview = utf8ToWideText(item.taglines.front()) +
        (media.overview.empty() ? L"" : L"\n\n" + media.overview);
    media.expanded = detail.expanded;
    media.posterKey = emby::imageKey(item, 600);
    for (int index = 0; index < static_cast<int>(emby::kMaximumBackdropImages) && media.backdropKey.empty(); ++index) {
        media.backdropKey = emby::backdropImageKey(item, clientWidth > 1200.0F ? 1920 : 1280, index);
    }
    // What the large button plays: the film itself, or the episode a series
    // goes on with -- how much of it is left, and as far as it was watched the
    // button is filled. While a video plays it, by that one's playhead.
    const auto marks = listRowMarks();
    const int next = embyDetailNextEpisode();
    const emby::Item* plays = item.type != "Series" ? &item
        : next >= 0 ? &detail.episodes[static_cast<std::size_t>(next)] : nullptr;
    std::wstring playLabel = L"Choose episode";
    if (plays) {
        const auto progress = embyProgress(*plays, marks);
        const bool resume = progress.live ? progress.fraction > 0.0F : hasResume(*plays);
        playLabel = resume ? L"Resume" : L"Play";
        if (item.type == "Series") {
            media.episode = utf8ToWideText(plays->name.empty() ? "Episode" : plays->name);
            addPart(playLabel, embyDetailEpisodeNumber(*plays), L" ");
        }
        if (progress.live) {
            media.progress = progress.fraction;
            media.progressText = progress.left;
        } else if (resume && plays->runTimeTicks > 0) {
            media.progress = std::clamp(static_cast<float>(static_cast<double>(plays->positionTicks) /
                                                           static_cast<double>(plays->runTimeTicks)), 0.0F, 1.0F);
            addPart(media.progressText, timeLeft(*plays));
        }
        if (media.progressText.empty() && plays->runTimeTicks > 0) {
            addPart(media.progressText, formatTime(emby::secondsFromTicks(plays->runTimeTicks)));
        }
        const int playing = marks.embyPlace(plays->id);
        media.targetPosition = playing >= 0 ? playing : static_cast<int>(positionForPane(embyPlaybackTarget()));
    }
    hero.options = {playLabel,
                    item.type == "Movie" ? L"\u25BE" : L"",
                    media.overview.empty() && !technicalDetails ? L"" : detail.expanded ? L"Less" : L"More details",
                    item.type == "Movie" ? L"+ Add" : media.series && !detail.seasonId.empty() ? L"Episodes" : L"",
                    item.type == "Movie" ? L"\u25BE" : L"",
                    item.favorite ? L"♥" : L"♡",
                    emby::takesPlayedMark(item) ? L"\x2713" : L""};
    hero.on = item.favorite;
    // A series is watched once nothing under it is left unplayed.
    media.watched = item.played;
    // On a page with the room its rows start under its words, else at the
    // sheet's pole as a list's do.
    const bool wide = panelTitlePageIsWide(panelRowSpan(hero, clientWidth, uiScale_).width, uiScale_);
    const float indent = wide ? kPanelTitlePageInset : -1.0F;
    rows.push_back(std::move(hero));
    if (detail.loading) note(L"Loading details\u2026");
    if (!detail.error.empty()) {
        note(detail.error, true);
        PanelRow retry; retry.kind = PanelRowKind::Buttons; retry.id = SettingId::EmbyRetry;
        retry.options = {L"Retry details"}; retry.toolbar = true; rows.push_back(std::move(retry));
    }
    const auto appendCast = [&] {
        const auto people = embyDetailPeople();
        if (people.empty()) return;
        PanelRow heading;
        heading.kind = PanelRowKind::Header;
        heading.label = L"Cast & Crew";
        heading.section = true;
        rows.push_back(std::move(heading));
        // Cards, the picture beside the name, as many to a line as the sheet
        // is wide, filling it; the first lines only until asked for all.
        const PanelMetrics metrics;
        const float innerWidth = panelListSpan(clientWidth, uiScale_, indent).width;
        const int perLine = panelTilesPerLine(innerWidth, kEmbyCastTile, uiScale_, metrics);
        const float tileWidth = panelTileWidthFor(innerWidth, perLine, uiScale_, metrics);
        const int imageWidth = embyTileImageWidth(kEmbyCastPicture, true, uiScale_);
        const auto line = static_cast<std::size_t>(perLine);
        const std::size_t firstLines = std::max(line, (kEmbyCastShown + line - 1) / line * line);
        const std::size_t shown = detail.castExpanded ? people.size() : std::min(people.size(), firstLines);
        for (std::size_t start = 0; start < shown; start += line) {
            PanelRow castLine;
            castLine.kind = PanelRowKind::Tiles;
            castLine.id = SettingId::EmbyDetailPerson;
            castLine.tileWidth = tileWidth;
            castLine.tileSide = kEmbyCastPicture;
            castLine.tileAspect = kEmbyCastAspect;
            for (std::size_t i = start; i < shown && i < start + line; ++i) {
                castLine.tileParams.push_back(static_cast<int>(i));
                castLine.options.push_back(creditCaption(people[i]));
                castLine.tiles.push_back({.key = emby::personImageKey(people[i], imageWidth)});
            }
            rows.push_back(std::move(castLine));
        }
        if (people.size() > firstLines) {
            PanelRow all;
            all.kind = PanelRowKind::Buttons;
            all.id = SettingId::EmbyDetailCast;
            all.options = {detail.castExpanded ? std::wstring(L"Fewer")
                                               : L"All cast & crew  (" + std::to_wstring(people.size()) + L")"};
            all.toolbar = true;
            rows.push_back(std::move(all));
        }
    };
    // Under the cast, each with its heading while it has any: what else
    // there is to watch of the title -- its trailer files, its extras, as
    // episodes are shown -- and then the titles like it, as posters, each
    // opening its own page over this one.
    const auto appendLists = [&] {
        const PanelMetrics metrics;
        const float innerWidth = panelListSpan(clientWidth, uiScale_, indent).width;
        for (const auto list : {emby::DetailList::Trailers, emby::DetailList::Extras, emby::DetailList::Similar}) {
            const auto& items = detail.lists[static_cast<std::size_t>(list)];
            if (items.empty()) continue;
            const bool posters = list == emby::DetailList::Similar;
            PanelRow heading;
            heading.kind = PanelRowKind::Header;
            heading.label = utf8ToWideText(emby::detailListName(list));
            heading.section = true;
            rows.push_back(std::move(heading));
            const int perLine = panelTilesPerLine(innerWidth, posters ? kEmbySimilarTile : kEmbyEpisodeTile,
                                                  uiScale_, metrics);
            const float tileWidth = panelTileWidthFor(innerWidth, perLine, uiScale_, metrics);
            const int imageWidth = embyTileImageWidth(tileWidth, posters, uiScale_);
            const auto line = static_cast<std::size_t>(perLine);
            for (std::size_t start = 0; start < items.size(); start += line) {
                PanelRow tiles;
                tiles.kind = PanelRowKind::Tiles;
                tiles.id = posters ? SettingId::EmbyDetailSimilar
                         : list == emby::DetailList::Trailers ? SettingId::EmbyDetailTrailer
                                                              : SettingId::EmbyDetailExtra;
                tiles.tileWidth = tileWidth;
                tiles.tileAspect = posters ? 2.0F / 3.0F : 16.0F / 9.0F;
                tiles.tileLines = posters || tileWidth < kEmbyNarrowTile ? 3 : 2;
                for (std::size_t i = start; i < items.size() && i < start + line; ++i) {
                    tiles.tileParams.push_back(static_cast<int>(i));
                    tiles.options.push_back(utf8ToWideText(emby::displayTitle(items[i])));
                    tiles.tiles.push_back(embyItemTile(items[i], imageWidth, marks));
                    tiles.tiles.back().opensDetails = posters;
                }
                rows.push_back(std::move(tiles));
            }
        }
    };
    // Its rows of words and pictures stand where the page's do.
    const auto indented = [&] {
        for (std::size_t i = 2; i < rows.size(); ++i) rows[i].indent = indent;
    };
    if (item.type != "Series") {
        appendCast();
        appendLists();
        indented();
        return rows;
    }
    // A series of one season has nothing to choose: its episodes follow
    // the hero at once, each saying its season in its code.
    if (detail.seasons.size() > 1) {
        PanelRow seasons;
        seasons.kind = PanelRowKind::Choice;
        seasons.id = SettingId::EmbyDetailSeason;
        // As words, the chosen one's in the sheet's colour, and how many
        // episodes it has at the right.
        seasons.words = true;
        if (!detail.episodes.empty() && clientWidth >= 350*uiScale_) {
            const auto count = std::max(static_cast<int>(detail.episodes.size()), detail.childrenTotal);
            seasons.value = std::to_wstring(count) + (count == 1 ? L" episode" : L" episodes");
        }
        for (const auto& season : detail.seasons) {
            if (season.id == detail.seasonId) seasons.selected = static_cast<int>(seasons.options.size());
            seasons.options.push_back(utf8ToWideText(emby::displayTitle(season)));
        }
        rows.push_back(std::move(seasons));
    }
    // The season's episodes as the browser's thumbnails, as many to a line
    // as the sheet is wide and filling it: a tile plays its episode where
    // it was left, the Add on it adds it, and its right-click menu has both
    // from the beginning (showEmbyItemMenu). The line under the picture says
    // the rest -- watched, length, favorite, how far the video playing it is.
    if (!detail.episodes.empty()) {
        const PanelMetrics metrics;
        const float innerWidth = panelListSpan(clientWidth, uiScale_, indent).width;
        const int perLine = std::max(2, panelLandscapeColumns(innerWidth, uiScale_));
        const float tileWidth = panelTileWidthFor(innerWidth, perLine, uiScale_, metrics);
        const int imageWidth = embyTileImageWidth(tileWidth, false, uiScale_);
        const auto line = static_cast<std::size_t>(perLine);
        for (std::size_t start = 0; start < detail.episodes.size(); start += line) {
            PanelRow episodeLine;
            episodeLine.kind = PanelRowKind::Tiles;
            episodeLine.id = SettingId::EmbyDetailEpisode;
            episodeLine.tileWidth = tileWidth;
            episodeLine.tileAspect = 16.0F / 9.0F;
            episodeLine.tileLines = 2;
            for (std::size_t i = start; i < detail.episodes.size() && i < start + line; ++i) {
                const auto& episode = detail.episodes[i];
                episodeLine.tileParams.push_back(static_cast<int>(i));
                episodeLine.options.push_back(utf8ToWideText(episode.name.empty() ? "Episode" : episode.name));
                episodeLine.tiles.push_back(embyItemTile(episode, imageWidth, marks));
                episodeLine.tiles.back().number = embyDetailEpisodeNumber(episode);
                // Which of a season's episodes have subtitles is not asked.
                episodeLine.tiles.back().tag.clear();
            }
            rows.push_back(std::move(episodeLine));
        }
    }
    if (detail.childrenLoading) note(L"Loading seasons / episodes\u2026");
    else if (detail.childrenError.empty() && detail.seasons.empty()) note(L"No seasons are available.");
    else if (detail.childrenError.empty() && detail.episodes.empty()) note(L"No episodes are available in this season.");
    note(detail.childrenError, true);
    const auto held = detail.seasonId.empty() ? detail.seasons.size() : detail.episodes.size();
    if (!detail.childrenLoading && (detail.childrenBlocked || held < static_cast<std::size_t>(detail.childrenTotal))) {
        PanelRow more;
        more.kind = PanelRowKind::Buttons;
        more.id = SettingId::EmbyMore;
        more.options = {detail.childrenBlocked ? L"Retry" : L"Show more"};
        more.toolbar = true;
        rows.push_back(std::move(more));
    }
    // Choosing what to watch precedes secondary credits on a series page.
    appendCast();
    appendLists();
    indented();
    return rows;
}

std::wstring App::embyDetailEpisodeNumber(const emby::Item& episode) const {
    // The page names the season where there are several to choose from; an
    // only one says which it is, but for the first.
    emby::Item shown;
    shown.indexNumber = episode.indexNumber;
    shown.indexNumberEnd = episode.indexNumberEnd;
    if (episode.parentIndexNumber == 0 ||
        (embyDetails_ && embyDetails_->seasons.size() <= 1 && episode.parentIndexNumber != 1)) {
        shown.parentIndexNumber = episode.parentIndexNumber;
    }
    return utf8ToWideText(emby::episodeCode(shown));
}

std::wstring App::embyDetailBackName() const {
    if (embyDetails_ && embyDetails_->from) return utf8ToWideText(embyDetails_->from->item.name);
    if (embyPages_.size() <= 1) return L"Home";
    const auto& page = embyPages_.back();
    return page.title.empty() ? std::wstring(L"Back") : utf8ToWideText(page.title);
}

// ---------------------------------------------------------------------------
// People

std::vector<emby::Person> App::embyDetailPeople() const {
    return embyDetails_ ? emby::castAndCrew(embyDetails_->item.people) : std::vector<emby::Person>{};
}

void App::embyOpenPerson(int index) {
    if (!embyDetails_ || !emby_.session().signedIn()) return;
    const auto people = embyDetailPeople();
    if (index < 0 || static_cast<std::size_t>(index) >= people.size()) return;
    const auto& person = people[static_cast<std::size_t>(index)];
    if (person.id.empty()) {
        showNotice(L"Emby did not say which of its people " + utf8ToWideText(person.name) + L" is");
        return;
    }
    EmbyPage page;
    page.kind = EmbyPage::Kind::Person;
    page.id = person.id;
    page.title = person.name;
    // What the credit says shows at once; their own item adds the rest.
    page.person.id = person.id;
    page.person.name = person.name;
    page.person.type = "Person";
    page.person.primaryImageTag = person.primaryImageTag;
    embyDetails_->scroll = settingsScroll_;
    page.fromDetails = std::make_shared<EmbyDetails>(*embyDetails_);
    embyPushPage(std::move(page));
}

void App::embyReturnToDetails(const std::shared_ptr<EmbyDetails>& details) {
    if (!details) return;
    // The list beneath as it was left. Not kept, it is asked for when the
    // information page closes (embyResumeList), at the place and length it
    // was left with, never under the page. Nothing moves the information
    // page: its own place is what shows, and closing it gives the list back
    // the place it was left at (sourceScroll).
    if (!embyRestoreKeptList()) {
        embyRetireHiddenList();
        if (!embyPages_.empty()) {
            embyListDropped_ = EmbyDroppedList{EmbyListOut::First,
                                               EmbyReturnTo{embyPages_.back().scroll, embyPages_.back().held,
                                                            embyPages_.back().entry}, {}};
        }
    }
    embyRestoreDetails(*details);
}

void App::embyRequestPerson() {
    if (embyPages_.empty() || embyPages_.back().kind != EmbyPage::Kind::Person || !emby_.session().signedIn()) return;
    const std::string id = embyPages_.back().id;
    emby_.request("GET", emby::itemDetailsPath(emby_.session().userId, id), "",
                  [this, id, account = embyAccountSerial_](const EmbyClient::Response& response) {
        embyPersonArrived(account, id, response);
    });
}

void App::embyPersonArrived(std::uint64_t account, const std::string& personId,
                            const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    if (!response.ok) {
        // The page's list is asked for beside it and says what went wrong,
        // a 401 included; the person keeps what their credit said.
        if (response.status != 401) appendDiagnostic("Emby: person " + personId + " could not be read: " + response.error);
        return;
    }
    const auto person = emby::parseItem(response.body);
    if (!person || person->id != personId) return;
    // Whichever pages show this person, opened from one film or another.
    for (auto& page : embyPages_) {
        if (page.kind == EmbyPage::Kind::Person && page.id == personId) page.person = *person;
    }
}

PanelRow App::embyPersonRow(const EmbyPage& page) const {
    const auto& person = page.person;
    PanelRow row;
    row.kind = PanelRowKind::MediaDetail;
    row.id = SettingId::EmbyPersonAction;
    auto& media = row.mediaDetail;
    media.title = utf8ToWideText(person.name.empty() ? page.title : person.name);
    const auto born = emby::calendarDate(person.premiereDate);
    const auto died = emby::calendarDate(person.endDate);
    if (!born.empty()) addPart(media.metadata, L"Born " + utf8ToWideText(born));
    if (!person.productionLocations.empty()) addPart(media.metadata, utf8ToWideText(person.productionLocations.front()));
    if (!died.empty()) addPart(media.metadata, L"Died " + utf8ToWideText(died));
    media.overview = utf8ToWideText(person.overview);
    media.expanded = page.expanded;
    media.posterKey = emby::imageKey(person, 600);
    // Nothing to play here: only the biography's More / Less.
    row.options = {L"", L"", media.overview.empty() ? L"" : page.expanded ? L"Less" : L"More"};
    return row;
}

void App::embyPersonAction(int action) {
    if (action != 2 || embyDetails_ || embyPages_.empty() || embyPages_.back().kind != EmbyPage::Kind::Person) return;
    embyPages_.back().expanded = !embyPages_.back().expanded;
}
}  // namespace quaddeck
