// App: the Emby library browser drawn in the sheet. Its rows and
// tiles, pages, views, sort and filters, search, pictures, playlists, and
// what activating an item does. Replies arrive on the window thread
// through EmbyClient::pump(), as described in AppEmby.cpp.

#include "App.hpp"
#include "AppInternal.hpp"
#include "Diagnostics.hpp"
#include "FilePersistence.hpp"
#include "TextEncoding.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <locale>
#include <set>
#include <sstream>
#include <string_view>
#include <thread>

namespace quaddeck {

using namespace app_internal;

namespace {

// A list's first page, there quickly to be read.
constexpr int kEmbyPageSize = 300;
// A list is fetched whole without a scroll, this many entries a request
// after its first page -- a playlist's first page too -- because it is a
// list to play through; one longer than the limit stops there.
constexpr int kEmbyWholePageSize = 1000;
constexpr int kEmbyWholeLimit = 20000;
constexpr int kEmbyEpisodeAutoLimit = 20000;
constexpr int kEmbySearchPerLibrary = 200;
// Tiles at 96 DPI and the widths their pictures are asked for: twice the
// tile, so a 200 % display still gets a sharp picture from one fetch.
constexpr float kEmbyPosterTile = 150.0F;
// A library on the home page: as wide as makes one line of them all, within
// these two.
constexpr float kEmbyLibraryTile = 106.0F;
constexpr float kEmbyLibraryTileWidest = 260.0F;
// A person's whole filmography is fetched, as a playlist is, so its
// sections are whole before they are read; one longer stops here.
constexpr int kEmbyPersonLimit = 2000;
// Pictures queued at once; scrolling past a line does not queue its
// pictures for good.
constexpr std::size_t kEmbyImageQueue = 24;
// Subtitle questions out at once on the client clicks and reports use.
constexpr std::size_t kSubtitleQuestionsAtOnce = 2;
// Videos one shape question names: more than a screenful of tiles.
constexpr std::size_t kEmbyShapeBatch = 48;
// Videos one question about external subtitles names, each answered with
// all its streams; and how many may fail before no more are sent.
constexpr std::size_t kEmbyExternalBatch = 48;
constexpr int kEmbyExternalFailureLimit = 3;
constexpr const char* kEmbyListFields = emby::kBrowserItemFields;
// The home page's shelves: how many titles Continue watching names and how
// many episodes Next up, how many of a library's latest, and of how many
// libraries -- each is a request. The first two are asked with every reading
// of the home page; the libraries' latest, a request each, no oftener than
// this while the page is only kept fresh.
constexpr int kEmbyResumeShown = 12;
constexpr int kEmbyNextUpShown = 12;
constexpr int kEmbyLatestShown = 6;
constexpr std::size_t kEmbyLatestLibraries = 12;
constexpr unsigned long long kEmbyLatestSpacingMs = 5 * 60 * 1000;

std::wstring searchGroupTitle(emby::SearchGroup group) {
    switch (group) {
    case emby::SearchGroup::Movies: return L"Movies";
    case emby::SearchGroup::Series: return L"Series";
    case emby::SearchGroup::Episodes: return L"Episodes";
    case emby::SearchGroup::Videos: return L"Videos";
    case emby::SearchGroup::Photos: return L"Photos";
    case emby::SearchGroup::Other: break;
    }
    return L"Other";
}

// An episode's number in a list: its season with it, but on a season's own
// page, where every one is of that season.
std::wstring itemNumber(const emby::Item& entry, bool ownSeason) {
    if (entry.type != "Episode") return {};
    if (!ownSeason || entry.parentIndexNumber == 0) return utf8ToWideText(emby::episodeCode(entry));
    emby::Item alone;
    alone.indexNumber = entry.indexNumber;
    alone.indexNumberEnd = entry.indexNumberEnd;
    return utf8ToWideText(emby::episodeCode(alone));
}

// And what stands beside it. The same list can hold episodes from several
// shows (a search, Continue watching, a playlist), so there the show leads.
std::wstring itemTitle(const emby::Item& entry, bool ownSeason) {
    if (entry.type != "Episode") return utf8ToWideText(emby::displayTitle(entry));
    // Without a number, the episode's own name is its identifier.
    const bool numbered = entry.indexNumber >= 0;
    std::string title = numbered && !ownSeason ? entry.seriesName : entry.name;
    const std::string& second = ownSeason ? std::string() : numbered ? entry.name : entry.seriesName;
    if (!title.empty() && !second.empty()) title += " \xC2\xB7 ";
    title += second;
    return utf8ToWideText(title.empty() ? "Episode" : title);
}

PanelEntryKind entryKind(const emby::Item& entry) {
    if (emby::isPhoto(entry)) return PanelEntryKind::Photo;
    return emby::isPlayableVideo(entry) ? PanelEntryKind::Video : PanelEntryKind::Folder;
}

std::wstring runtimeLabel(const emby::Item& entry) {
    return entry.runTimeTicks > 0 ? formatTime(emby::secondsFromTicks(entry.runTimeTicks)) : L"";
}

// How far a video was watched, 0 for not started or finished.
float progressFraction(const emby::Item& entry) {
    if (entry.played || entry.positionTicks <= 0 || entry.runTimeTicks <= 0) return 0.0F;
    return std::clamp(static_cast<float>(static_cast<double>(entry.positionTicks) /
                                         static_cast<double>(entry.runTimeTicks)), 0.0F, 1.0F);
}

// What is left of one started: "20:14 left".
std::wstring leftLabel(const emby::Item& entry) {
    if (progressFraction(entry) <= 0.0F) return {};
    return formatTime(emby::secondsFromTicks(std::max<std::int64_t>(0, entry.runTimeTicks - entry.positionTicks))) + L" left";
}

std::wstring entryCount(const emby::Item& entry) {
    if (entry.childCount < 0) return {};
    return std::to_wstring(entry.childCount) + (entry.childCount == 1 ? L" item" : L" items");
}

// What an entry says beside its title: its length, how much there is under
// it, or what it is. How far it was watched is the row's own to show.
std::wstring itemValue(const emby::Item& entry) {
    if (entry.type == "CollectionFolder" || entry.type == "UserView") return utf8ToWideText(entry.collectionType);
    if (emby::isPlaylist(entry)) {
        // How much there is to play: "403 items   22:08:30".
        const std::wstring count = entryCount(entry);
        const std::wstring length = runtimeLabel(entry);
        if (count.empty() && length.empty()) return L"Playlist";
        if (count.empty()) return length;
        if (length.empty()) return count;
        return count + L"   " + length;
    }
    if (entry.type == "Series" || entry.type == "Season") {
        std::wstring value;
        if (entry.type == "Season" && entry.childCount >= 0) {
            value = std::to_wstring(entry.childCount) + (entry.childCount == 1 ? L" episode" : L" episodes");
        }
        if (entry.unplayedCount > 0) {
            if (!value.empty()) value += L"   ";
            value += std::to_wstring(entry.unplayedCount) + L" new";
        }
        if (value.empty()) value = entry.type == "Season" ? L"Season" : L"Series";
        return value;
    }
    if (emby::isPhoto(entry)) return L"photo";
    if (emby::isPlayableVideo(entry)) return runtimeLabel(entry);
    return {};
}

// What a tile says after its title: the length, a new count, or that it opens
// as a folder.
std::wstring tileBadge(const emby::Item& entry) {
    if (entry.type == "CollectionFolder" || entry.type == "UserView") return {};
    if (emby::isPhoto(entry)) return L"photo";
    if (emby::isPlayableVideo(entry)) return runtimeLabel(entry);
    if (entry.type == "Series" || entry.type == "Season") {
        if (entry.unplayedCount > 0) return std::to_wstring(entry.unplayedCount) + L" new";
        return entry.type == "Season" ? L"Season" : L"Series";
    }
    if (emby::isPlaylist(entry)) {
        const std::wstring count = entryCount(entry);
        return count.empty() ? L"Playlist" : count;
    }
    if (emby::isBrowsable(entry)) return L"Folder";
    return {};
}

// The day of a server's time, which is UTC, where the viewer is.
std::wstring localDay(const std::string& time) {
    const std::string date = emby::calendarDate(time);
    std::tm utc{};
    if (!date.empty() && time.back() == 'Z' &&
        sscanf_s(time.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &utc.tm_year, &utc.tm_mon, &utc.tm_mday, &utc.tm_hour,
                 &utc.tm_min, &utc.tm_sec) == 6) {
        utc.tm_year -= 1900;
        utc.tm_mon -= 1;
        const __time64_t seconds = _mkgmtime64(&utc);
        std::tm local{};
        wchar_t text[16];
        if (seconds != -1 && _localtime64_s(&local, &seconds) == 0 &&
            std::wcsftime(text, std::size(text), L"%Y-%m-%d", &local) > 0) return text;
    }
    return utf8ToWideText(date);
}

// What an entry says of the order its list is in; nothing where the server
// has no value for it, or for what only opens.
std::wstring orderValue(const emby::Item& entry, emby::SortKey key) {
    if (entryKind(entry) == PanelEntryKind::Folder) return {};
    switch (key) {
    case emby::SortKey::DateAdded: return localDay(entry.dateCreated);
    case emby::SortKey::LastPlayed: return localDay(entry.lastPlayedDate);
    // A day, not a moment: as the server writes it.
    case emby::SortKey::Release: return utf8ToWideText(emby::calendarDate(entry.premiereDate));
    case emby::SortKey::Size:
        return entry.size > 0 ? formatFileSize(static_cast<std::uintmax_t>(entry.size)) : std::wstring();
    case emby::SortKey::PlayCount:
        return entry.playCount > 0 ? std::to_wstring(entry.playCount) + (entry.playCount == 1 ? L" play" : L" plays")
                                   : std::wstring();
    case emby::SortKey::Resolution:
        return entry.width > 0 && entry.height > 0
            ? std::to_wstring(entry.width) + L"\x00D7" + std::to_wstring(entry.height) : std::wstring();
    case emby::SortKey::Bitrate: return emby::bitrateLabel(entry.bitrate);
    case emby::SortKey::FrameRate: return emby::frameRateLabel(entry.frameRate);
    default: return {};
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// The browser

// A row, a thumbnail and the title's action all use the same playhead.
// A stream still opening has no live duration. Keep its saved progress until
// the decoder has a length, unless it was explicitly started from zero.
App::EmbyProgress App::embyProgress(const emby::Item& item, const ListRowMarks& marks) const {
    const auto it = marks.embyPlaying.find(item.id);
    if (it == marks.embyPlaying.end() || !emby::isPlayableVideo(item)) {
        return {progressFraction(item), leftLabel(item), false};
    }
    const auto pane = paneForPosition(static_cast<std::size_t>(it->second));
    const auto& source = sources_[pane];
    const double duration = source && source->ready() ? source->duration() : 0.0;
    if (duration <= 0.0 && embyPanes_[pane] && embyPanes_[pane]->resolving && !embyPanes_[pane]->fromBeginning) {
        return {progressFraction(item), leftLabel(item), false};
    }
    const float fraction = marks.playheadAt(it->second);
    const double length = duration > 0.0 ? duration : emby::secondsFromTicks(item.runTimeTicks);
    std::wstring left;
    if (length > 0.0 && fraction > 0.0F) {
        const double elapsed = std::floor(length * fraction + 0.0001);
        left = formatTime(std::max(0.0, std::floor(length) - elapsed)) + L" left";
    }
    return {fraction, std::move(left), true, length};
}

// What a tile shows of `entry`, its picture asked for `imageWidth` wide: the
// browser's grid and an information page's episodes alike.
PanelTile App::embyItemTile(const emby::Item& entry, int imageWidth, const ListRowMarks& marks) const {
    PanelTile tile;
    tile.playing = marks.embyPlace(entry.id);
    tile.addAvailable = tile.playing < 0 && emby::isPlayableVideo(entry);
    tile.key = emby::imageKey(entry, imageWidth);
    tile.number = itemNumber(entry, false);
    tile.entry = entryKind(entry);
    // Playing, its playhead; what the server last heard of it says less.
    auto progress = embyProgress(entry, marks);
    tile.badge = progress.duration > 0.0 ? formatTime(progress.duration) : tileBadge(entry);
    tile.progress = progress.fraction;
    tile.left = std::move(progress.left);
    tile.watched = entry.played;
    if (embyHasSubtitles(entry)) tile.tag = L"Sub";
    tile.favorite = entry.favorite && emby::listedAmongFavorites(entry);
    return tile;
}

// The text, marks and pictures of an Item or Tiles row of the list, from the
// items its params name.
void App::fillEmbyRowContent(PanelRow& row, const ListRowMarks& marks) const {
    if (!row.contentPending) return;
    row.contentPending = false;
    row.enabled = marks.embyItemsEnabled;
    const auto entryAt = [&](int param) { return embyParamItem(param); };
    // The item being played, marked wherever it appears, in its video's
    // colour; so is every folder it is in, so a page above shows which way
    // it is.
    const auto playingPosition = [&](const emby::Item& entry) { return marks.embyPlace(entry.id); };
    const bool ownSeason = !embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Season;
    if (row.kind == PanelRowKind::Item || row.kind == PanelRowKind::CompactItem) {
        const emby::Item* entry = entryAt(row.param);
        if (!entry) return;
        row.playingPosition = playingPosition(*entry);
        row.current = row.playingPosition >= 0;
        row.addAvailable = !row.current && emby::isPlayableVideo(*entry);
        row.number = itemNumber(*entry, ownSeason);
        row.label = itemTitle(*entry, ownSeason);
        row.value = itemValue(*entry);
        row.entry = entryKind(*entry);
        auto progress = embyProgress(*entry, marks);
        row.progress = progress.fraction;
        row.left = std::move(progress.left);
        row.watched = entry->played;
        if (embyHasSubtitles(*entry)) row.tag = L"Sub";
        row.favorite = entry->favorite && emby::listedAmongFavorites(*entry);
        row.lineAlone = row.twoLine && !emby::listedInTwoLines(*entry);
        if (marks.embyOrder) {
            row.orderName = emby::sortKeyName(*marks.embyOrder);
            row.order = orderValue(*entry, *marks.embyOrder);
        }
        if (row.kind == PanelRowKind::CompactItem) {
            if (entry->type == "Episode") {
                if (!entry->name.empty()) row.label = utf8ToWideText(entry->name);
                row.lead = utf8ToWideText(entry->seriesName);
            }
            row.tiles = {embyItemTile(*entry, 320, marks)};
            row.tiles.front().opensDetails = embyOpensDetails(*entry, row.param);
        }
        return;
    }
    if (row.kind != PanelRowKind::Tiles) return;
    const bool upright = row.tileAspect < 1.0F;
    const int imageWidth = embyTileImageWidth(row.tileWidth, upright, uiScale_);
    // A home page shelf has one shape for everything on it, so a tile there
    // shows the picture of that shape where the item has one.
    const bool shelf = !embyDetails_ && embyPages_.size() <= 1;
    const std::size_t count = row.tileParams.size();
    row.options.assign(count, std::wstring());
    row.tiles.assign(count, PanelTile{});
    for (std::size_t part = 0; part < count; ++part) {
        const emby::Item* entry = entryAt(row.tileParams[part]);
        if (!entry) continue;
        auto& tile = row.tiles[part];
        tile = embyItemTile(*entry, imageWidth, marks);
        if (marks.embyOrder) tile.order = orderValue(*entry, *marks.embyOrder);
        tile.opensDetails = embyOpensDetails(*entry, row.tileParams[part]);
        if (shelf) tile.key = emby::shelfImageKey(*entry, imageWidth, upright);
        if (ownSeason) tile.number = itemNumber(*entry, true);
        // A library says how much it holds, where the server told: the home
        // page's own items are its libraries.
        if (shelf && row.tileParams[part] >= 0 && entry->childCount >= 0) tile.badge = std::to_wstring(entry->childCount);
        if (tile.playing >= 0 && row.selected < 0) row.selected = static_cast<int>(part);
        row.options[part] = itemTitle(*entry, ownSeason);
    }
}

std::vector<PanelRow> App::buildEmbyRows(float clientWidth, std::vector<PanelListRun>* runs) const {
    if (runs) runs->clear();
    if (embyPendingPlay_) return buildEmbyReplacementRows(clientWidth);
    if (embyDetails_) return buildEmbyDetailRows(clientWidth);
    std::vector<PanelRow> rows;
    PanelRowAppender add(rows);
    // A list as tiles: as many per line as the sheet is wide, every line
    // one row so the sheet scrolls by lines and a hit names one tile.
    const bool posters = embyShownView() == 1;
    const bool tiles = embyPageShowsTiles();
    const PanelMetrics metrics;
    const bool homeTiles = tiles && !embyPages_.empty() && embyPages_.size() <= 1;
    const bool searchResults = !embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Search &&
                               !embyPages_.back().searchTools;
    const float innerWidth = panelListSpan(clientWidth, uiScale_).width;
    // A list is not made row by row: a run says where its rows go and
    // which items they name, and fillEmbyRowContent gives a row its text,
    // marks and pictures (withListRuns, or once it is near the screen).
    // `upright` is the shape of its tiles: the page's view everywhere but
    // on the home page, where each shelf has its own.
    std::vector<PanelListRun> listRuns;
    std::size_t listedRows = 0;
    const auto listing = [&](std::size_t entries, int firstParam, int paramStep, bool upright, float nominal = 0.0F,
                             int lines = 3) {
        if (entries == 0) return;
        PanelListRun run;
        run.at = rows.size() + listedRows;
        run.entries = entries;
        run.kind = searchResults ? PanelRowKind::CompactItem : tiles ? PanelRowKind::Tiles : PanelRowKind::Item;
        run.id = SettingId::EmbyItem;
        run.firstParam = firstParam;
        run.paramStep = paramStep;
        const float room = innerWidth / std::max(uiScale_, .01F);
        if (homeTiles && nominal > 0.0F) {
            run.perLine = std::max(2, panelTilesPerLine(innerWidth, nominal, uiScale_, metrics));
            if (room < 525.0F) run.perLine = room < 274 ? 2 : room < 432 ? 3 : 4;
            else run.perLine = std::max(5, static_cast<int>(std::ceil(room/280)));
        } else if (homeTiles) {
            const float cell = upright ? (room >= 800 ? 151.0F : 109.0F) : (room >= 800 ? 214.0F : 172.0F);
            run.perLine = std::clamp(static_cast<int>(std::round(room/cell)), 2, upright ? 9 : 6);
        } else {
            run.perLine = upright ? panelTilesPerLine(innerWidth, kEmbyPosterTile, uiScale_, metrics)
                                  : panelLandscapeColumns(innerWidth, uiScale_);
        }
        run.tileWidth = panelTileWidthFor(innerWidth, run.perLine, uiScale_, metrics);
        run.tileAspect = upright ? 2.0F / 3.0F : 16.0F / 9.0F;
        run.tileLines = std::min(2, lines);
        listedRows += run.rowCount();
        listRuns.push_back(run);
    };
    // `entries` of the page's own list as it is shown, from the `first`th:
    // narrowed to external subtitles, the run names the entries left.
    const bool externalOnly = embyListsExternalOnly();
    const auto pageRun = [&](std::size_t from, std::size_t entries, bool upright, bool twoLine) {
        if (entries == 0) return;
        listing(entries, externalOnly ? 0 : static_cast<int>(from), 1, upright);
        listRuns.back().twoLine = twoLine;
        if (!externalOnly) return;
        listRuns.back().params = embyExternalList().shown;
        listRuns.back().paramsAt = from;
    };
    // The list of a narrow sheet has two lines a video. The folders, seasons
    // or series leading it keep one, as a run of their own; the look for
    // them ends at the first of the others. A list of nothing else is gone
    // through every frame: about 0.14 ms for 20000 series.
    const bool narrowList = !tiles && browserListInTwoLines(clientWidth, uiScale_);
    const auto pageListing = [&](std::size_t from, std::size_t entries, bool upright) {
        std::size_t leading = 0;
        if (narrowList) {
            const auto* only = externalOnly ? embyExternalList().shown.get() : nullptr;
            const auto opensOnly = [&](std::size_t place) {
                return !emby::listedInTwoLines(embyItems_[only ? static_cast<std::size_t>((*only)[place]) : place]);
            };
            while (leading < entries && opensOnly(from + leading)) ++leading;
        }
        pageRun(from, leading, upright, false);
        pageRun(from + leading, entries - leading, upright, narrowList);
    };

    if (!emby_.session().signedIn()) {
        // The sign-in page: the sheet stays the browser and its boxes are
        // typed into where they are drawn. Under the button, what is
        // happening or what went wrong.
        add.header(L"Sign in");
        add.note(L"Browse an Emby server's libraries and play them in the panes.");
        rows.back().wrapNote = true;
        rows.push_back(embySignInRow(TextFieldId::EmbyServer));
        rows.push_back(embySignInRow(TextFieldId::EmbyUser));
        rows.push_back(embySignInRow(TextFieldId::EmbyPassword));
        add.buttons(SettingId::EmbyAccount, {embyLoading_ ? L"Signing in\x2026" : L"Sign in"});
        rows.back().primary = true;
        rows.back().enabled = !embyLoading_;
        if (!embyNote_.empty()) {
            add.note(embyNote_);
            rows.back().wrapNote = true;
            rows.back().alert = !embyLoading_;
        }
        return rows;
    }

    const bool home = embyPages_.size() <= 1;
    const bool searchPage = !home && embyPages_.back().kind == EmbyPage::Kind::Search;
    const bool searchEmpty = searchPage && embyPages_.back().term.empty();
    const bool personPage = !home && embyPages_.back().kind == EmbyPage::Kind::Person;
    std::wstring crumb = L"Emby";
    std::size_t first = 1;
    if (embyPages_.size() > 3) {
        crumb += L" \x203A \x2026";
        first = embyPages_.size() - 2;
    }
    for (std::size_t i = first; i < embyPages_.size(); ++i) {
        const auto& page = embyPages_[i];
        // The Search page's own box says what it searched for; below a
        // page opened from it, the crumb does.
        const bool top = i + 1 == embyPages_.size();
        crumb += L" \x203A " + (page.kind != EmbyPage::Kind::Search ? utf8ToWideText(page.title)
                                : top || page.term.empty() ? std::wstring(L"Search")
                                : L"\x201C" + utf8ToWideText(page.term) + L"\x201D");
    }
    if (searchPage) {
        rows.push_back(embySearchRow());
    } else {
        if (home) {
            const auto account = utf8ToWideText(emby_.session().userName);
            add.buttons(SettingId::EmbyNav, {L"Search", L"Favorites", (account.empty() ? L"Account" : account) + L" \x25BE",
                                             L"\x21BB"});
        } else {
            add.buttons(SettingId::EmbyNav, {L"\x2190", L"Search", L"Favorites", L"Home", L"\x21BB"});
            rows.back().lead = std::move(crumb);
            rows.back().hint = rows.back().lead;
        }
        rows.back().toolbar = true;
    }
    if (searchPage && !embyPages_.back().scopeId.empty()) rows.push_back(embySearchScopeRow());
    if (embyNewPlaylistShown()) rows.push_back(embyNewPlaylistRow());
    const std::string libraryId = embyCurrentLibraryId();
    const std::string libraryType = embyLibraryType(libraryId);
    const bool arrange = !home && embyPageAcceptsFilters() && !searchEmpty;
    const bool libraryDetails = libraryType == "movies" || libraryType == "tvshows";
    const bool ownOrder = !home && embyPages_.back().kind == EmbyPage::Kind::Playlist && embyPages_.back().ownOrder;
    const auto pageSort = home ? lastChosenSort() : embyPageSort(embyPages_.back());
    const auto sortKey = emby::sortKeyFromIndex(pageSort.sort);
    std::wstring sort = ownOrder ? L"Playlist" : emby::sortKeyName(sortKey);
    if (!ownOrder && sortKey != emby::SortKey::Random) sort += pageSort.descending ? L" \u2193" : L" \u2191";
    const bool flatOffered = arrange && embyPageAcceptsFlat();
    // The favorites page lists nothing else.
    const bool favoritesOffered = arrange && embyPages_.back().kind != EmbyPage::Kind::Favorites;
    const std::wstring view = embyBrowser_.view == 0 ? L"List" : posters ? L"Posters" : L"Thumbs";
    // View and Sort open their drop-downs. Each filter is a button of its
    // own that switches it at once, lit while it is on: Unplayed, In
    // progress beside it (the last of the parts named here, so that the
    // others keep their numbers), the favorites under the page, All videos
    // where the page lists folders, a movie or TV library's information
    // pages. A person's page lists every
    // library's titles, so its Info pages is a switch of its own
    // (EmbyBrowserPrefs::personDetails) and no library's. One the page does
    // not offer leaves its slot empty, so a part always names the same
    // button (embyToolbarAction). A library's Filter opens a drop-down of
    // its genres, years, tags and studios, and is lit, naming what it is
    // narrowed to, while it is.
    // The home page has no such row: nothing there is ordered or filtered,
    // and its shelves are pictures in their own shapes, whatever the view.
    const bool filterOffered = arrange && embyPageTakesFilter();
    if (!home && !searchResults) {
        add.buttons(SettingId::EmbyToolbar,
                    {view + L" \x25BE", arrange ? sort + L" \x25BE" : L"", arrange ? L"Unplayed" : L"",
                     favoritesOffered ? L"\x2665" : L"", flatOffered ? L"All videos" : L"",
                     libraryDetails || personPage ? L"Info pages" : L"",
                     filterOffered ? embyFilterCaption() + L" \x25BE" : L"", arrange ? L"In progress" : L""});
        rows.back().toolbar = true;
        rows.back().value = embyListCountText();
        rows.back().selected = embyShownView();
        rows.back().columnNames = !tiles && !narrowList;
        // Nothing of a list of series or folders alone stands in the
        // order's column; one still on its way may have videos.
        if (const auto order = embyShownOrder();
            order && rows.back().columnNames &&
            (embyItems_.empty() || std::any_of(embyItems_.begin(), embyItems_.end(), [](const emby::Item& entry) {
                return entryKind(entry) != PanelEntryKind::Folder;
            }))) {
            rows.back().orderName = emby::sortKeyName(*order);
        }
        rows.back().buttonsOn = {false, false, arrange && embyBrowser_.unplayed,
                                 favoritesOffered && embyPageFavorites(embyPages_.back()),
                                 flatOffered && embyPageFlat(embyPages_.back()),
                                 personPage ? embyBrowser_.personDetails
                                            : libraryDetails && embyLibraryDetailsEnabled(embyLibraries_,
                                                                                          emby_.session().serverId,
                                                                                          libraryId, libraryType),
                                 filterOffered && embyPages_.back().filter.any(),
                                 arrange && embyPages_.back().inProgress};
        if (externalSubtitleFilter_ && embyPageTakesExternal(embyPages_.back())) {
            rows.back().options.push_back(L"External subs");
            rows.back().buttonsOn.push_back(externalOnly);
        }
    }
    // Navigation and the compact arrangement stay available while the list scrolls.
    for (auto& row : rows) row.pinned = true;
    if (personPage) rows.push_back(embyPersonRow(embyPages_.back()));
    if (searchEmpty) {
        const auto& page = embyPages_.back();
        add.note(page.searchesScope()
                     ? L"Type part of a title: everything under " + utf8ToWideText(page.scopeTitle) +
                           L" is searched as you type."
                     : L"Type part of a title: every library is searched as you type.");
    }
    else if (embyLoading_) add.note(searchPage ? L"Searching\x2026" : L"Loading\x2026");
    else if (!embyNote_.empty()) {
        add.note(embyNote_);
        rows.back().alert = embyNoteError_;
        if (embyNoteError_) add.buttons(SettingId::EmbyRetry, {L"Retry"}).toolbar = true;
    }
    // Who is signed in is beside the sheet's number (embyTitleNote).
    // Shelves use the whole width, with their heading above the pictures.
    const auto section = [&](std::wstring title) {
        PanelRow& row = add.header(std::move(title));
        row.section = true;
        row.indent = 0.0F;
    };
    // The home page's shelves in the shapes the server's own clients give
    // them: what is being watched, what comes next and the libraries lie
    // flat, and what a library took in stands upright where it is posters
    // (emby::latestShelfIsUpright).
    if (home) {
        if (!embyResume_.empty()) {
            section(L"Continue watching");
            listing(embyResume_.size(), -1, -1, false);
            if (embyResumeTotal_ > 0) {
                add.buttons(SettingId::EmbyResumeAll, {L"Show all  (" + std::to_wstring(embyResumeTotal_) + L")"})
                    .toolbar = true;
            }
        }
        // Next up is the first of the other shelves, under what is being
        // watched; the libraries' latest follow the libraries.
        if (!embyShelves_.empty() && !embyShelves_.front().items.empty()) {
            section(embyShelves_.front().title);
            listing(embyShelves_.front().items.size(), embyShelfParam(1, 0), -1, false);
        }
        section(L"Libraries");
        const float each = innerWidth / uiScale_ / static_cast<float>(std::max<std::size_t>(1, embyItems_.size()));
        listing(embyItems_.size(), 0, 1, false, std::clamp(each, kEmbyLibraryTile, kEmbyLibraryTileWidest), 1);
    }
    if (searchPage || personPage) {
        // The results under their sections, as the server's own clients
        // show a search and a person's titles; embySearchArrived and
        // embyListParsed put each section's together.
        const auto* only = externalOnly ? embyExternalList().shown.get() : nullptr;
        const std::size_t shown = only ? only->size() : embyItems_.size();
        const auto groupAt = [&](std::size_t place) {
            return emby::searchGroup(embyItems_[only ? static_cast<std::size_t>((*only)[place]) : place]);
        };
        std::size_t start = 0;
        while (start < shown) {
            const auto group = groupAt(start);
            std::size_t end = start + 1;
            while (end < shown && groupAt(end) == group) ++end;
            if (searchResults && !start && end == shown) {
                const bool episodes = embyItems_[only ? static_cast<std::size_t>((*only)[0]) : 0].type == "Episode";
                section(L"Search results");
                rows.back().value = std::to_wstring(shown) + (episodes ? (shown == 1 ? L" episode" : L" episodes")
                                                                       : (shown == 1 ? L" result" : L" results"));
            } else section(searchGroupTitle(group) + L"  \x00B7  " + std::to_wstring(end - start));
            pageListing(start, end - start, posters);
            start = end;
        }
    } else if (!home) {
        pageListing(0, externalOnly ? embyExternalList().shown->size() : embyItems_.size(), posters);
    }
    // Said under the list, so nothing being read moves as answers come.
    if (externalOnly && !embyItems_.empty() && !embyLoading_) {
        const auto& external = embyExternalList();
        const auto say = [&](std::wstring text, bool alert) {
            add.note(std::move(text));
            rows.back().alert = alert;
        };
        if (external.checking > 0) {
            say(L"Checking " + videoCountText(external.checking) + L" for external subtitles\x2026", false);
        } else if (external.shown->empty() && external.unanswered == 0) {
            say(L"No video here has external subtitles.", false);
        }
        if (external.unanswered > 0) {
            say(videoCountText(external.unanswered) + L" not checked for external subtitles. \x21BB asks again.", true);
        }
    }
    if (home) {
        for (std::size_t shelf = 1; shelf < embyShelves_.size(); ++shelf) {
            const auto& entry = embyShelves_[shelf];
            if (entry.items.empty()) continue;
            section(entry.title);
            listing(entry.items.size(), embyShelfParam(shelf + 1, 0), -1,
                    emby::latestShelfIsUpright(embyLibraryType(entry.libraryId), entry.items));
        }
    }
    // A search still reading leaves its items unpressable: listRowMarks.
    if (embyPageIsPaged() && embyTotal_ > static_cast<int>(embyItems_.size())) {
        const std::wstring count = L"  (" + std::to_wstring(embyItems_.size()) + L" of " +
                                   std::to_wstring(embyTotal_) + L")";
        // On its way, the button says so and takes no press: the same row
        // under the list, so nothing that is being read moves.
        if (embyLoadingMore_ || !embyLoading_) {
            // A page that failed says so here, under the list, and the
            // button asks for that page again.
            const bool failed = !embyLoadingMore_ && embyAutoMoreBlocked_ && !embyMoreError_.empty();
            if (failed) {
                add.note(embyMoreError_);
                rows.back().alert = true;
            }
            add.buttons(SettingId::EmbyMore,
                        {(embyLoadingMore_ ? L"Loading more\x2026" : failed ? L"Retry" : L"Show more") + count});
            rows.back().enabled = !embyLoadingMore_;
            rows.back().toolbar = true;
        }
    }
    return withListRuns(std::move(rows), std::move(listRuns), runs);
}

std::wstring App::embyListCountText() const {
    // How many videos the page lists -- folders are not counted -- or, while
    // a long one has come only in part, how many entries it has in all; for
    // a page of a list, signed in, none for the home page or a search.
    if (embyPendingPlay_ || embyDetails_ || !emby_.session().signedIn()) return {};
    if (embyPages_.size() <= 1 || embyPages_.back().kind == EmbyPage::Kind::Search || embyItems_.empty()) return {};
    const auto held = static_cast<int>(embyItems_.size());
    if (embyPageIsPaged() && embyTotal_ > held) return std::to_wstring(embyTotal_) + L" items";
    if (embyListsExternalOnly()) {
        const auto& external = embyExternalList();
        return std::to_wstring(external.listed) + L" of " + videoCountText(external.videos);
    }
    // A flag of each entry, not its type's name: this runs every frame, over
    // lists of thousands.
    return videoCountText(static_cast<std::size_t>(std::count_if(
        embyItems_.begin(), embyItems_.end(), [](const emby::Item& item) { return !item.isFolder; })));
}

void App::embyEdgeHover(POINT local, const RECT& client, bool inside) {
    constexpr ULONGLONG kOpenDelayMs = 300;
    constexpr ULONGLONG kCloseDelayMs = 500;
    // Nor is it the edge's any more once it fills the window, its last video
    // closed under it.
    if (!settingsOpen_ || !embyBrowserOpen_ || !sheetDocked()) embyBrowserByEdge_ = false;
    bool embyPlaying = false;
    for (const auto& path : paths_) embyPlaying = embyPlaying || emby::isLocator(path);
    // The only video being a local file, the edge brings up its folder.
    const int single = singleLoadedPane();
    const bool localPlaying = single >= 0 && !paths_[static_cast<std::size_t>(single)].empty() &&
                              !emby::isLocator(paths_[static_cast<std::size_t>(single)]);
    // A menu open is the pointer at work too: ours, drawn in the sheet or
    // over the picture, and the system menu Windows opens from the caption,
    // over which the pointer is on another window altogether. So is an
    // input method's composition in the search box: its candidate list is
    // another program's window over the sheet.
    GUITHREADINFO gui{sizeof(GUITHREADINFO)};
    const bool windowsMenu = GetGUIThreadInfo(GetCurrentThreadId(), &gui) &&
                             (gui.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE)) != 0;
    const bool composing = fieldTyping() != TextFieldId::None && !fieldComposition_.empty();
    const bool busy = controlDrag_ != ControlDrag::None || draggingPane_ || pressedBarItem_ >= 0 ||
                      pressedChipPane_ >= 0 || pressedPillPane_ >= 0 ||
                      pressedPanelKind_ != PanelHitKind::None || panelMenu_.has_value() || syncPanel_.has_value() ||
                      windowsMenu || composing;
    // The middle 40% of the right edge, clear of the caption and controls
    // even in a short window.
    const LONG height = client.bottom - client.top;
    const LONG y = local.y - client.top;
    const bool atSide = inside && local.x >= client.right - dp(3) && static_cast<float>(local.y) >= captionInset();
    const bool inZone = atSide && 10 * y >= 3 * height && 10 * y < 7 * height;
    // A Linked strip's keys share the pane in whole pixels and end up to a
    // few short of its edge, which a pointer flung at Close goes on to.
    const bool onEndOfStrip = atSide &&
        (paneStripAt(local, false) >= 0 || paneStripAt({local.x - dp(6), local.y}, false) >= 0);
    const bool atEdge = inZone && !onEndOfStrip &&
                        !barLayout_.row.contains(static_cast<float>(local.x), static_cast<float>(local.y));
    if (!settingsOpen_) {
        // A dismissal lasts until the pointer leaves the trigger. After a
        // drag or a strip action it must also leave the side, so sliding up
        // from the end of a rail cannot bring the list up.
        if (!atSide || (!inZone && embyEdgeBlock_ == EdgeBlock::UntilOutsideZone))
            embyEdgeBlock_ = EdgeBlock::None;
        if (onEndOfStrip) embyEdgeBlock_ = EdgeBlock::UntilOffSide;
        if (!atEdge || embyEdgeBlock_ != EdgeBlock::None || busy ||
            !(localPlaying || (embyPlaying && emby_.session().signedIn()))) {
            embyEdgeEnteredAt_ = 0;
            return;
        }
        const ULONGLONG now = GetTickCount64();
        if (embyEdgeEnteredAt_ == 0) embyEdgeEnteredAt_ = now;
        if (now - embyEdgeEnteredAt_ < kOpenDelayMs) return;
        embyEdgeEnteredAt_ = 0;
        embyEdgeBlock_ = EdgeBlock::UntilOutsideZone;
        if (localPlaying) openLocalList();
        else embyOpenBrowser();
        embyBrowserByEdge_ = settingsOpen_ && embyBrowserOpen_;
        embyEdgeLeftSince_ = 0;
        return;
    }
    embyEdgeEnteredAt_ = 0;
    if (!embyBrowserByEdge_) return;
    // The shared bar runs under the sheet. Its volume and seek handle can
    // reach above the sheet's foot, but hovering them also counts as leaving.
    const bool nearSheet = inside && static_cast<float>(local.x) >= panelLayout_.sheet.x - 8.0F * uiScale_ &&
                           static_cast<float>(local.y) < panelLayout_.sheet.bottom() && !barOverSheetAt(local);
    // Keep the sheet open over a video's own strip when closing it would
    // move that strip's keys or rail.
    // Folded under a pointer at rest it comes back at the next move and
    // holds it still. Not in the hidden bar's place, though, which the
    // lowest Linked strips take then: a pointer left where the bar was holds
    // nothing. Nor does one on the screen's last row, put out of the way.
    POINT onScreen = local;
    ClientToScreen(videoWindow_, &onScreen);
    const bool onlyShown = pointerAtScreenBottom(onScreen) ||
        (dockProgress_ <= 0.05F &&
         barLayout_.row.contains(static_cast<float>(local.x), static_cast<float>(local.y)));
    const int strip = inside ? paneStripAt(local, onlyShown) : -1;
    const bool onStrip = strip >= 0 &&
        chromeCells_[static_cast<std::size_t>(strip)].x + chromeCells_[static_cast<std::size_t>(strip)].width >
            videoAreaWidth(static_cast<float>(client.right)) + 0.5F;
    if (nearSheet || onStrip || busy) {
        embyEdgeLeftSince_ = 0;
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (embyEdgeLeftSince_ == 0) {
        embyEdgeLeftSince_ = now;
        return;
    }
    if (now - embyEdgeLeftSince_ >= kCloseDelayMs) {
        closeSettingsPanel();
        if (!inZone) embyEdgeBlock_ = EdgeBlock::None;
    }
}

void App::embyAccountAction(int part) {
    if (!emby_.session().signedIn()) {
        embySubmitSignIn();
        return;
    }
    if (part == 0) embyOpenBrowser();
    else embySignOut();
}

void App::embyShowAccountMenu() {
    const auto account = embyAccountSerial_;
    PanelMenu menu;
    menu.option(1, L"Sign out");
    openPanelMenu(std::move(menu), SettingId::EmbyNav, 2, -1, [this, account](unsigned command) {
        if (command == 1 && account == embyAccountSerial_) embySignOut();
    });
}

void App::embyNavigate(int part) {
    if (embyPendingPlay_) { embyCancelReplacement(); return; }
    // The cases below are numbered by the longer row: Back, Search,
    // Favorites, Home, Refresh. The home page's own row has no Back, so its
    // parts are one short; an information page always shows the longer
    // row, also over the home page's Continue watching.
    if (embyDetails_) {
        // Back from a page a similar title opened is the page it was on.
        if (part == 0) { embyLeaveDetails(); return; }
        if (part == 4) { embyRequestDetails(); return; }
        embyCloseDetails();
        if (part == 3) { embyGoHome(); return; }
    } else if (embyPages_.size() <= 1) {
        ++part;
    }
    switch (part) {
    case 0:
        if (embyPages_.size() > 1) {
            // A person opened from an information page goes back to it.
            const auto from = std::move(embyPages_.back().fromDetails);
            embyPages_.pop_back();
            if (from) {
                embyReturnToDetails(from);
                break;
            }
            // The page as it was left, at once, going on with what it had
            // out; asked for again only where its list was not kept or no
            // longer answers the arrangement chosen, and then back to where
            // it was left once it has arrived.
            if (embyRestoreKeptList()) {
                embyResumeList();
                break;
            }
            embyRequestPage(0, false, EmbyReturnTo{embyPages_.back().scroll, embyPages_.back().held,
                                                   embyPages_.back().entry});
        }
        break;
    case 1:
        embyOpenSearch();
        break;
    case 2:
        embyOpenFavorites();
        break;
    case 3:
        // The home page's third button is the account; every other page's
        // goes home.
        if (embyPages_.size() <= 1) embyShowAccountMenu();
        else embyGoHome();
        break;
    case 4:
        embyRefreshShown();
        break;
    default:
        break;
    }
}

bool App::embyPageIsPaged() const {
    if (embyDetails_) return false;
    if (embyPages_.empty()) return false;
    const auto kind = embyPages_.back().kind;
    return kind == EmbyPage::Kind::Library || kind == EmbyPage::Kind::Folder || kind == EmbyPage::Kind::Playlist ||
           kind == EmbyPage::Kind::Series || kind == EmbyPage::Kind::Season || kind == EmbyPage::Kind::Favorites ||
           kind == EmbyPage::Kind::Person || kind == EmbyPage::Kind::Resume;
}

bool App::embyPageAcceptsFlat() const {
    if (embyDetails_) return false;
    if (embyPages_.empty()) return false;
    const auto& page = embyPages_.back();
    if (page.kind != EmbyPage::Kind::Library && page.kind != EmbyPage::Kind::Folder) return false;
    return emby::listTakesFlat(embyListPage(page));
}

bool App::embyPageTakesSort(const EmbyPage& page) {
    const auto kind = page.kind;
    // Paging a show's seasons/episodes must not apply the unrelated
    // library's saved sort, Unplayed or Flatten choices to its hierarchy.
    return kind == EmbyPage::Kind::Library || kind == EmbyPage::Kind::Folder ||
           kind == EmbyPage::Kind::Playlist || kind == EmbyPage::Kind::Search ||
           kind == EmbyPage::Kind::Favorites || kind == EmbyPage::Kind::Person;
}

bool App::embyPageAcceptsFilters() const {
    return !embyDetails_ && !embyPages_.empty() && embyPageTakesSort(embyPages_.back());
}

bool App::embyListInServerRandom() const {
    if (!embyPageAcceptsFilters()) return false;
    const auto& page = embyPages_.back();
    // A search merges its replies and keeps their order itself.
    if (page.kind == EmbyPage::Kind::Search || (page.kind == EmbyPage::Kind::Playlist && page.ownOrder)) return false;
    return emby::sortKeyFromIndex(embyPageSort(page).sort) == emby::SortKey::Random;
}

std::string App::embyPageKey(const EmbyPage& page) {
    switch (page.kind) {
    case EmbyPage::Kind::Library: return "library:" + page.id;
    case EmbyPage::Kind::Folder: return "folder:" + page.id;
    case EmbyPage::Kind::Playlist: return "playlist:" + page.id;
    case EmbyPage::Kind::Series: return "series:" + page.id;
    case EmbyPage::Kind::Season: return "season:" + page.seriesId + "/" + page.id;
    case EmbyPage::Kind::Search:
        return page.searchesScope() ? "search:" + page.scopeId + ":" + page.term : "search:" + page.term;
    case EmbyPage::Kind::Favorites: return "favorites";
    case EmbyPage::Kind::Person: return "person:" + page.id;
    // The shelf's own name: a queue from either is the same list.
    case EmbyPage::Kind::Resume: return "resume";
    default: return "home";
    }
}

emby::ListPage App::embyListPage(const EmbyPage& page) {
    emby::ListPage list;
    list.kind = page.kind == EmbyPage::Kind::Library ? emby::ListKind::Library
              : page.kind == EmbyPage::Kind::Playlist ? emby::ListKind::Playlist
              : page.kind == EmbyPage::Kind::Favorites ? emby::ListKind::Favorites
              : page.kind == EmbyPage::Kind::Person ? emby::ListKind::Person
                                                       : emby::ListKind::Folder;
    list.id = page.id;
    list.collectionType = page.collectionType;
    list.itemType = page.itemType;
    list.ownOrder = page.ownOrder;
    return list;
}

std::string App::embyListPath(const EmbyPage& page, int startIndex, int limit) const {
    const auto& userId = emby_.session().userId;
    if (page.kind == EmbyPage::Kind::Resume) return emby::resumePath(userId, limit, kEmbyListFields, startIndex);
    if (page.kind == EmbyPage::Kind::Series) {
        return emby::seasonsPath(page.id, userId, kEmbyListFields, startIndex, limit);
    }
    if (page.kind == EmbyPage::Kind::Season) {
        if (!page.seriesId.empty()) {
            return emby::episodesPath(page.seriesId, userId, page.id, kEmbyListFields, startIndex, limit);
        }
        // A season opened outside its series can lack SeriesId/ParentId.
        // Its own id still identifies its children; do not make it inert
        // or guess that some other page is its parent series.
        emby::ItemsQuery query;
        query.parentId = page.id;
        query.includeTypes = "Episode";
        // IndexNumber is an Emby core ItemSortBy value. A plain title
        // sort would put a season's episodes in alphabetical order.
        query.sortBy = "IndexNumber,SortName";
        query.sortOrder = "Ascending,Ascending";
        query.fields = kEmbyListFields;
        query.startIndex = startIndex;
        query.limit = limit;
        return emby::itemsPath(userId, query);
    }
    emby::ListArrangement arrangement;
    const auto pageSort = embyPageSort(page);
    arrangement.sort = emby::sortKeyFromIndex(pageSort.sort);
    arrangement.descending = pageSort.descending;
    arrangement.unplayed = embyBrowser_.unplayed;
    arrangement.flat = embyPageFlat(page);
    arrangement.favorites = embyPageFavorites(page);
    arrangement.filter = page.filter;
    arrangement.inProgress = page.inProgress;
    // With what its entries then say of that order (embyShownOrder), and by
    // name what puts each under its letter (embyAppendLetters).
    std::string fields = std::string(kEmbyListFields) + (pageSort.ownOrder ? "" : emby::sortFields(arrangement.sort));
    if (embyListsByName(page)) fields += ",SortName";
    return emby::itemsPath(userId, emby::listQuery(embyListPage(page), arrangement, startIndex, limit, fields));
}

std::vector<std::string> App::embySearchParents(const EmbyPage& page) const {
    // Opened in a folder: what is under it, at any depth, is one request.
    if (page.searchesScope()) return {page.scopeId};
    // The server matches the start of words, and honours a library's
    // "exclude from search" only when asked without a ParentId; asking
    // each library by name finds everything the account can see.
    std::vector<std::string> libraries;
    for (const auto& view : embyViews_) {
        if (view.type == "CollectionFolder" || view.type == "UserView") libraries.push_back(view.id);
    }
    if (libraries.empty()) libraries.push_back({});
    return libraries;
}

std::string App::embySearchPath(const std::string& parentId, const std::string& term) const {
    return emby::itemsPath(emby_.session().userId,
                           emby::searchQuery(parentId, term,
                                             emby::arrangementFilters(embyBrowser_.unplayed, embyListsFavoritesOnly(),
                                                                      embyListsInProgress()),
                                             kEmbySearchPerLibrary,
                                             // The merged results are put in order here.
                                             std::string(kEmbyListFields) +
                                                 emby::sortFields(emby::sortKeyFromIndex(embyBrowser_.sort)),
                                             embyListsInProgress() ? emby::kInProgressItemTypes
                                                                   : emby::kSearchItemTypes));
}

namespace {
// Sort's commands for letters start past its orders'.
constexpr unsigned kLetterCommand = 1000;
// Fewer entries are found by looking, as in Emby's own client.
constexpr std::size_t kLettersOver = 30;
constexpr std::size_t kLettersPerLine = 9;
constexpr std::string_view kLetters = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ";
struct ScriptLine {
    char letter;
    const wchar_t* label;
};
constexpr ScriptLine kScriptLines[]{
    {'h', L"Chinese characters"}, {'k', L"Kana"}, {'g', L"Hangul"}, {'o', L"Other scripts"}};
}  // namespace

bool App::embyListsByName(const EmbyPage& page) const {
    using Kind = EmbyPage::Kind;
    if (page.kind != Kind::Library && page.kind != Kind::Folder && page.kind != Kind::Playlist &&
        page.kind != Kind::Favorites) return false;
    return !emby::listInOwnOrder(embyListPage(page)) &&
           emby::sortKeyFromIndex(embyPageSort(page).sort) == emby::SortKey::Name;
}

std::vector<App::EmbyLetterTarget> App::embyAppendLetters(PanelMenu& menu) const {
    std::vector<EmbyLetterTarget> targets;
    if (embyPages_.empty() || !embyListsByName(embyPages_.back()) || embyLoading_) return targets;
    const auto* only = embyListsExternalOnly() ? embyExternalList().shown.get() : nullptr;
    const std::size_t shown = only ? only->size() : embyItems_.size();
    const auto indexAt = [&](std::size_t place) { return only ? (*only)[place] : static_cast<int>(place); };
    const auto itemAt = [&](std::size_t place) -> const emby::Item& {
        return embyItems_[static_cast<std::size_t>(indexAt(place))];
    };
    // Folders first, then the videos, each in order from its first letter
    // again; a list that mixes them is one run.
    std::size_t folders = 0;
    while (folders < shown && itemAt(folders).isFolder) ++folders;
    for (std::size_t place = folders; place < shown; ++place) {
        if (itemAt(place).isFolder) {
            folders = 0;
            break;
        }
    }
    const auto top = panelListPlaceAt(panelLayout_, panelRuns_, panelLayout_.scroll, uiScale_);
    const auto topRow = top ? panelListRowOf(panelRuns_, SettingId::EmbyItem, top->param) : std::nullopt;
    const auto append = [&](std::size_t begin, std::size_t end, const wchar_t* label) {
        if (end - begin <= kLettersOver) return;
        std::array<int, 128> first;
        first.fill(-1);
        int found = 0;
        for (std::size_t place = begin; place < end; ++place) {
            const auto letter = static_cast<std::size_t>(itemAt(place).letter);
            if (!letter || first[letter] >= 0) continue;
            first[letter] = indexAt(place);
            ++found;
        }
        if (found < 2) return;
        // The letter the list's top line is in, or the last to start there.
        std::size_t current = 0;
        if (topRow && top->param >= indexAt(begin) && top->param <= indexAt(end - 1)) {
            for (std::size_t letter = 1; letter < first.size(); ++letter) {
                if (first[letter] < 0 || (current && first[letter] < first[current])) continue;
                const auto row = panelListRowOf(panelRuns_, SettingId::EmbyItem, first[letter]);
                if (row && *row <= *topRow) current = letter;
            }
        }
        if (targets.empty()) menu.separator();
        const auto commandFor = [&](std::size_t letter) {
            const int index = first[letter];
            targets.push_back({index, embyItems_[static_cast<std::size_t>(index)].id});
            return kLetterCommand + static_cast<unsigned>(targets.size() - 1);
        };
        PanelMenu card;
        for (std::size_t i = 0; i < kLetters.size(); ++i) {
            if (i && i % kLettersPerLine == 0) card.separator();
            const auto letter = static_cast<std::size_t>(kLetters[i]);
            const bool has = first[letter] >= 0;
            card.segment(has ? commandFor(letter) : 0, std::wstring(1, static_cast<wchar_t>(kLetters[i])),
                         letter == current, has);
        }
        card.separator();
        for (const auto& line : kScriptLines) {
            const auto letter = static_cast<std::size_t>(line.letter);
            if (first[letter] >= 0) card.option(commandFor(letter), line.label, letter == current);
        }
        if (embyTotal_ > static_cast<int>(embyItems_.size())) {
            card.separator().option(0, embyLoadingMore_ ? L"Loading more\x2026" : L"Not all loaded", false, {}, false);
        }
        menu.submenu(label, std::move(card));
    };
    const bool both = folders > kLettersOver && shown - folders > kLettersOver;
    append(0, folders, both ? L"Go to folder" : L"Go to letter");
    append(folders, shown, both ? L"Go to video" : L"Go to letter");
    return targets;
}

void App::embyGoToEntry(const EmbyLetterTarget& to) {
    // By its id: a page that came under the open menu may have moved it.
    const auto param = listEntryParam(utf8ToWideText(to.id), to.index);
    if (!param) return;
    const auto scroll = panelScrollToListPlace(panelLayout_, panelRuns_, SettingId::EmbyItem,
                                               PanelListPlace{*param}, uiScale_);
    if (!scroll) return;
    listFollow_.reset();
    settingsScroll_ = *scroll;
}

void App::embyToolbarAction(int part) {
    if (!emby_.session().signedIn() || embyDetails_ || embyPages_.empty() || part < 0 || part > kPanelViewTiles) return;
    if (part == kPanelViewList || part == kPanelViewTiles) {
        if (embyPages_.size() > 1) embySetView(part == kPanelViewList ? 0 : 2);
        return;
    }
    if (part == 6) {
        embyOpenFilterMenu();
        return;
    }
    if (part == 8) {
        if (embyPageTakesExternal(embyPages_.back())) setExternalSubtitlesOnly(!embyBrowser_.externalSubtitles);
        return;
    }
    const auto account = embyAccountSerial_;
    const auto pageKey = embyPageKey(embyPages_.back());
    const bool home = embyPages_.size() <= 1;
    // The home page has no toolbar.
    if (home) return;
    const bool searchEmpty = embyPages_.back().kind == EmbyPage::Kind::Search && embyPages_.back().term.empty();
    const bool arrange = !home && embyPageAcceptsFilters() && !searchEmpty;
    const bool playlist = embyPages_.back().kind == EmbyPage::Kind::Playlist;
    const bool ownOrder = playlist && embyPages_.back().ownOrder;
    // The filters, each its own button, switch at once; the row saves them
    // (activatePanelRow). Information pages are only a movie or TV
    // library's, which embyToggleLibraryDetails checks, but for a person's
    // page, which has its own switch over every library's titles.
    if (part >= 2) {
        if (part == 2 && arrange) embyToggleUnplayed();
        else if (part == 7 && arrange) embyToggleInProgress();
        else if (part == 3 && arrange && embyPages_.back().kind != EmbyPage::Kind::Favorites) {
            embyToggleFavoritesFilter();
        } else if (part == 4 && arrange && embyPageAcceptsFlat()) embyToggleFlat();
        else if (part == 5 && embyPages_.back().kind == EmbyPage::Kind::Person) {
            embyBrowser_.personDetails = !embyBrowser_.personDetails;
        } else if (part == 5) embyToggleLibraryDetails();
        return;
    }
    if (part == 1 && !arrange) return;
    PanelMenu menu;
    std::vector<EmbyLetterTarget> letters;
    if (part == 0) {
        const int view = embyShownView();
        menu.option(1, L"List", view == 0);
        if (embyPageHasPosters()) menu.option(2, L"Posters", view == 1);
        menu.option(3, L"Thumbnails", view == 2);
    } else {
        if (playlist) menu.option(1, L"Playlist order", ownOrder);
        const int pageSort = embyPageSort(embyPages_.back()).sort;
        for (int index = 0; index < emby::kSortKeyCount; ++index) {
            const auto key = emby::sortKeyFromIndex(index);
            menu.option(static_cast<unsigned>(10 + index), emby::sortKeyName(key),
                        !ownOrder && pageSort == index, sortShortcut(key));
        }
        letters = embyAppendLetters(menu);
    }
    openPanelMenu(std::move(menu), SettingId::EmbyToolbar, part, -1,
                  [this, part, account, pageKey, playlist, letters](unsigned command) {
        // Chosen later: replies may have moved the account or the page on.
        if (!command || account != embyAccountSerial_ || embyDetails_ || embyPages_.empty() ||
            pageKey != embyPageKey(embyPages_.back()) || !settingsOpen_ || !embyBrowserOpen_ ||
            browserSource_ != BrowserSource::Emby) return;
        // A letter moves the list; there is nothing to save.
        if (command >= kLetterCommand) {
            if (command - kLetterCommand < letters.size()) embyGoToEntry(letters[command - kLetterCommand]);
            return;
        }
        // The thumbnails shown over the browser's Posters leave it alone when
        // chosen, so the view already shown is no choice at all.
        if (part == 0 && command <= 3) {
            if (static_cast<int>(command) - 1 != embyShownView()) embySetView(static_cast<int>(command) - 1);
        } else if (part == 1) {
            if (command == 1 && playlist) embyChooseSort(0);
            // The checked order chosen again reverses it, as its key does;
            // Random reshuffles.
            else if (command >= 10 && command < 10 + emby::kSortKeyCount) {
                embyChooseSort(static_cast<int>(command) - 10 + (playlist ? 1 : 0));
            }
        }
        scheduleAppSettingsSave();
    });
}

bool App::embyPageTakesFilter() const {
    if (embyDetails_ || embyPages_.size() <= 1) return false;
    return emby::listTakesFilter(embyListPage(embyPages_.back()), embyPages_.back().inProgress);
}

std::wstring App::embyFilterCaption() const {
    if (embyPages_.empty()) return L"Filter";
    const auto& filter = embyPages_.back().filter;
    const std::size_t count = filter.count();
    if (count == 0) return L"Filter";
    if (count > 1) return L"Filter: " + std::to_wstring(count);
    // The one value it is narrowed to, cut where it would crowd the row.
    constexpr std::size_t kShown = 18;
    for (const auto& value : filter.values) {
        if (value.name.empty()) continue;
        std::wstring name = utf8ToWideText(value.name);
        if (name.size() > kShown) name = name.substr(0, kShown - 1) + L"\x2026";
        return L"Filter: " + name;
    }
    return L"Filter";
}

// The drop-down's commands: Clear, then for each kind a thousand of its
// own -- Any, and the values in the order listed.
namespace {
constexpr unsigned kFilterClearCommand = 1;
constexpr unsigned kFilterKindSpan = 1000;
constexpr unsigned filterCommand(std::size_t kind, std::size_t place) {
    return static_cast<unsigned>((kind + 1) * kFilterKindSpan + place);
}
}  // namespace

void App::embyOpenFilterMenu() {
    if (!emby_.session().signedIn() || !embyPageTakesFilter()) return;
    const EmbyPage& page = embyPages_.back();
    // Not asked yet -- a page restored, or its lists dropped: asked now, and
    // the drop-down says they are on their way.
    embyRequestFilterOptions(page);
    const auto found = embyFilterOptions_.find(page.id);
    const EmbyFilterOptions options = found != embyFilterOptions_.end() ? found->second : EmbyFilterOptions{};
    PanelMenu menu;
    for (std::size_t kind = 0; kind < emby::kFilterKindCount; ++kind) {
        const auto& chosen = page.filter.values[kind];
        const auto& values = options.values[kind];
        PanelMenu choices;
        choices.option(filterCommand(kind, 0), L"Any", chosen.name.empty());
        choices.separator();
        if (!options.loaded[kind]) {
            choices.option(0, L"Loading\x2026", false, {}, false);
        } else if (values.empty()) {
            choices.option(0, L"None in this library", false, {}, false);
        }
        bool listed = chosen.name.empty();
        for (std::size_t place = 0; place < values.size() && place + 1 < kFilterKindSpan; ++place) {
            const bool checked = values[place].name == chosen.name;
            listed = listed || checked;
            std::wstring text = utf8ToWideText(values[place].name);
            std::replace(text.begin(), text.end(), L'\t', L' ');
            choices.option(filterCommand(kind, place + 1), std::move(text), checked);
        }
        // What it is narrowed to stays in sight where the list, read
        // again since, no longer names it.
        if (!listed) choices.option(0, utf8ToWideText(chosen.name), true, {}, false);
        std::wstring caption = emby::filterKindName(static_cast<emby::FilterKind>(kind));
        if (!chosen.name.empty()) caption += L": " + utf8ToWideText(chosen.name);
        menu.submenu(std::move(caption), std::move(choices));
    }
    menu.separator();
    menu.option(kFilterClearCommand, L"Clear filters", false, {}, page.filter.any());
    const auto account = embyAccountSerial_;
    const auto pageKey = embyPageKey(page);
    openPanelMenu(std::move(menu), SettingId::EmbyToolbar, 6, -1,
                  [this, account, pageKey, options](unsigned command) {
        // Chosen later: replies may have moved the account or the page on.
        if (!command || account != embyAccountSerial_ || embyDetails_ || embyPages_.empty() ||
            pageKey != embyPageKey(embyPages_.back()) || !settingsOpen_ || !embyBrowserOpen_ ||
            browserSource_ != BrowserSource::Emby) return;
        if (command == kFilterClearCommand) {
            embyClearFilter();
            return;
        }
        if (command < kFilterKindSpan) return;
        const std::size_t kind = command / kFilterKindSpan - 1;
        const std::size_t place = command % kFilterKindSpan;
        if (kind >= emby::kFilterKindCount) return;
        // The value as the drop-down listed it, not as the list reads now.
        if (place == 0) embySetFilter(static_cast<emby::FilterKind>(kind), {});
        else if (place - 1 < options.values[kind].size()) {
            embySetFilter(static_cast<emby::FilterKind>(kind), options.values[kind][place - 1]);
        }
    });
}

void App::embySetFilter(emby::FilterKind kind, const emby::FilterValue& value) {
    if (!embyPageTakesFilter()) return;
    auto& chosen = embyPages_.back().filter.of(kind);
    if (chosen == value) return;
    chosen = value;
    if (embyBrowserOpen_) embyRequestPage();
}

void App::embyClearFilter() {
    if (embyPages_.empty() || !embyPages_.back().filter.any()) return;
    embyPages_.back().filter = {};
    if (embyBrowserOpen_ && embyPageTakesFilter()) embyRequestPage();
}

void App::embyRequestFilterOptions(const EmbyPage& page) {
    const auto session = emby_.session();
    const auto list = embyListPage(page);
    if (!session.signedIn() || page.id.empty() || !emby::listTakesFilter(list)) return;
    // Once a library: its lists are kept until it is refreshed by hand.
    if (!embyFilterOptions_.try_emplace(page.id).second) return;
    const auto account = embyAccountSerial_;
    for (std::size_t index = 0; index < emby::kFilterKindCount; ++index) {
        const auto kind = static_cast<emby::FilterKind>(index);
        emby_.request("GET", emby::filterValuesPath(kind, session.userId, list), "",
                      [this, account, library = page.id, kind](const EmbyClient::Response& response) {
            embyFilterValuesArrived(account, library, kind, response);
        });
    }
}

void App::embyFilterValuesArrived(std::uint64_t account, const std::string& libraryId, emby::FilterKind kind,
                                  const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    const auto found = embyFilterOptions_.find(libraryId);
    if (found == embyFilterOptions_.end()) return;
    const std::size_t index = static_cast<std::size_t>(kind);
    auto values = response.ok ? emby::parseFilterValues(response.body, kind) : std::nullopt;
    if (!values) {
        // A list that did not come is an empty one: the drop-down says the
        // library has none of that kind rather than wait for good.
        if (response.status != 401 && response.error != "Cancelled") {
            appendDiagnostic("Emby: the filter values of library " + libraryId + " failed: " +
                             (response.ok ? std::string("unreadable reply") : response.error));
        }
        values.emplace();
    }
    found->second.values[index] = std::move(*values);
    found->second.loaded[index] = true;
}

void App::embySetView(int view) {
    view = std::clamp(view, 0, 2);
    // The list stays at its entry in its new shape (HeldEntry).
    embyBrowser_.view = view;
}

bool App::embyPageHasPosters() const {
    return emby::libraryHasPosters(embyLibraryType(embyCurrentLibraryId()));
}

int App::embyShownView() const {
    return embyBrowser_.view == 1 && !embyPageHasPosters() ? 2 : embyBrowser_.view;
}

bool App::embyPageShowsTiles() const {
    return embyPages_.size() <= 1 || embyBrowser_.view != 0;
}

void App::embyChooseSort(int part) {
    // A sort chosen here is the sort chosen last, which the F6 list shows
    // where its folder keeps none of its own: it follows now, as it does a
    // sort key (sortListBy).
    if (embyPages_.empty() || embyPages_.back().kind != EmbyPage::Kind::Playlist) {
        embySetSort(part);
        orderLocalList();
        return;
    }
    if (part > 0) {
        embySetSort(part - 1);
        orderLocalList();
        return;
    }
    if (embyPages_.back().ownOrder) return;
    embyPages_.back().ownOrder = true;
    // Kept as the playlist's own sort, with the order the browser's would
    // have been, so that leaving its own order starts from there.
    if (ownFolderSorts_) {
        recordFolderSort(folderSorts_, embyPageSortKey(embyPages_.back()), embyPageSort(embyPages_.back()));
        // Kept past the last of kMaxFolderSorts, it may have forgotten the
        // F6 folder's own sort.
        orderLocalList();
    }
    if (embyBrowserOpen_ && browserSource_ == BrowserSource::Emby) {
        embyRequestPage();
        const auto pane = embyPlaybackTarget();
        if (embyPaneAccountMatches(pane)) embyPanes_[pane]->queueReorderSerial = embyRequestSerial_;
    }
}

void App::embySetSort(int sort) {
    const bool closedDetails = embyDetails_.has_value();
    if (closedDetails) embyCloseDetails();
    sort = std::clamp(sort, 0, emby::kSortKeyCount - 1);
    // Measured against the page's sort, its own where it keeps one: the
    // order in force chosen again reverses it. A playlist shown in its own
    // order takes the order as newly chosen: the first choice sorts by it,
    // only the next one reverses.
    const auto current = embyPages_.empty() ? lastChosenSort() : embyPageSort(embyPages_.back());
    if (current.ownOrder) embyPages_.back().ownOrder = false;
    const auto key = emby::sortKeyFromIndex(sort);
    const auto next = chosenFolderSort(current, sort, key != emby::SortKey::Random, emby::sortDescendsByDefault(key));
    embyBrowser_.sort = next.sort;
    embyBrowser_.descending = next.descending;
    if (ownFolderSorts_ && !embyPages_.empty()) {
        recordFolderSort(folderSorts_, embyPageSortKey(embyPages_.back()), next);
    }
    if (embyPages_.size() <= 1 || !embyPageTakesSort(embyPages_.back())) {
        // The home page is in no sort, nor are all of Continue watching, a
        // show's seasons and a season's episodes: nothing is asked for
        // them, but what the information page closed over them dropped --
        // the libraries, Continue watching and the shelves, the list --
        // goes on.
        if (closedDetails) embyResumeList();
        return;
    }
    // Choosing Random again is an explicit reshuffle. Hidden sort keys
    // retire the old page instead: reopening must fetch the new choice
    // once, without moving the scroll of Settings or the local list now.
    if (settingsOpen_ && embyBrowserOpen_ && browserSource_ == BrowserSource::Emby) {
        embyRequestPage();
        const auto pane = embyPlaybackTarget();
        if (embyPaneAccountMatches(pane)) embyPanes_[pane]->queueReorderSerial = embyRequestSerial_;
    } else {
        embyRetireHiddenList();
    }
}

static_assert(emby::kSortKeyCount == kFolderSortKeyCount, "FolderSort keeps an emby::SortKey");

FolderSort App::lastChosenSort() const {
    return FolderSort{embyBrowser_.sort, embyBrowser_.descending, false};
}

std::string App::embyPageSortKey(const EmbyPage& page) const {
    switch (page.kind) {
    case EmbyPage::Kind::Library:
    case EmbyPage::Kind::Folder:
    case EmbyPage::Kind::Playlist:
    case EmbyPage::Kind::Favorites:
    case EmbyPage::Kind::Person:
        break;
    default:
        return {};
    }
    return embyPageKeySortKey(embyPageKey(page));
}

std::string App::embyPageKeySortKey(const std::string& pageKey) const {
    const auto& session = emby_.session();
    return embyFolderSortKey(session.serverId.empty() ? session.serverUrl : session.serverId, session.userId, pageKey);
}

bool App::embyQueueFollowsSort(const std::string& sortedPage) const {
    const auto pane = embyPlaybackTarget();
    if (!embyPaneAccountMatches(pane)) return true;
    // A list stays in the order its page shows, which Next steps through:
    // the server's own, whatever page the key is pressed on
    // (emby::queueHasFixedOrder says which and why), ...
    const auto& page = embyPanes_[pane]->queue.page;
    if (emby::queueHasFixedOrder(page)) return false;
    if (page == sortedPage) return true;
    // ... and, on another page, a playlist's own order, or, while each
    // folder keeps its own sort, the sort of a page that keeps one. One
    // that keeps none shows the sort chosen last, which this is.
    if (page.starts_with("playlist:") && embyPlaylistInOwnOrder(page)) return false;
    return !ownFolderSorts_ || !findFolderSort(folderSorts_, embyPageKeySortKey(page));
}

bool App::embyPlaylistInOwnOrder(const std::string& page) const {
    for (auto open = embyPages_.rbegin(); open != embyPages_.rend(); ++open) {
        if (embyPageKey(*open) == page) return open->ownOrder;
    }
    // Not open: it opens in its own order, unless it keeps a sort
    // (embyPushPage).
    if (ownFolderSorts_) {
        if (const auto* own = findFolderSort(folderSorts_, embyPageKeySortKey(page))) return own->ownOrder;
    }
    return true;
}

FolderSort App::embyPageSort(const EmbyPage& page) const {
    auto sort = lastChosenSort();
    if (ownFolderSorts_) {
        if (const auto* own = findFolderSort(folderSorts_, embyPageSortKey(page))) sort = *own;
    }
    sort.ownOrder = page.kind == EmbyPage::Kind::Playlist && page.ownOrder;
    return sort;
}

std::optional<emby::SortKey> App::embyShownOrder() const {
    // The home page, a show's seasons and a playlist in its own order are in none.
    if (embyPages_.size() <= 1 || !embyPageAcceptsFilters()) return std::nullopt;
    const auto sort = embyPageSort(embyPages_.back());
    const auto key = emby::sortKeyFromIndex(sort.sort);
    return sort.ownOrder || !emby::sortShowsValue(key) ? std::nullopt : std::optional(key);
}

bool App::embyPageFlat(const EmbyPage& page) const {
    if (page.kind != EmbyPage::Kind::Library && page.kind != EmbyPage::Kind::Folder) return false;
    if (!emby::listTakesFlat(embyListPage(page))) return false;
    // A page never switched to All videos shows its folders, whatever was
    // chosen last elsewhere.
    if (ownFolderSorts_) return folderShownFlat(folderFlats_, embyPageSortKey(page));
    return embyBrowser_.flat;
}

void App::setOwnFolderSorts(bool on) {
    if (on == ownFolderSorts_) return;
    const bool embyPage = embyPages_.size() > 1;
    const auto before = embyPage ? embyPageSort(embyPages_.back()) : FolderSort{};
    const bool flatBefore = embyPage && embyPageFlat(embyPages_.back());
    ownFolderSorts_ = on;
    // A playlist last left in its own order, or sorted, is shown so again.
    if (on && embyPage && embyPages_.back().kind == EmbyPage::Kind::Playlist) {
        if (const auto* own = findFolderSort(folderSorts_, embyPageSortKey(embyPages_.back()))) {
            embyPages_.back().ownOrder = own->ownOrder;
        }
    }
    // A page now in another order, or now All videos or its folders, is
    // asked for again, as a choice made for it would be; a hidden one when
    // it is shown again.
    if (embyPage && (embyPageSort(embyPages_.back()) != before || embyPageFlat(embyPages_.back()) != flatBefore)) {
        if (embyDetails_) embyCloseDetails();
        if (settingsOpen_ && embyBrowserOpen_ && browserSource_ == BrowserSource::Emby) embyRequestPage();
        else embyRetireHiddenList();
    }
    orderLocalList();
    // The F6 folder, read again where it is now the other arrangement.
    if (!localDirectory_.empty() && localFolderFlat(localDirectory_) != localListRequestFlat_) {
        listLocalFolder(localDirectory_);
    }
}

void App::setExternalSubtitleFilter(bool offered) {
    if (offered == externalSubtitleFilter_) return;
    // Turned off, every video is listed again, and is when it is next
    // turned on: the button that would say otherwise is gone.
    if (!offered) setExternalSubtitlesOnly(false);
    externalSubtitleFilter_ = offered;
}

void App::setExternalSubtitlesOnly(bool on) {
    if (!externalSubtitleFilter_ || on == embyBrowser_.externalSubtitles) return;
    embyBrowser_.externalSubtitles = on;
    orderLocalList();
    // Both lists from their tops, the one shown and the one hidden. Under a
    // chooser of a pane to replace, the place the chooser puts back.
    localListScroll_ = 0.0F;
    localHeldEntry_.reset();
    if (localPendingPlay_) {
        const auto& pending = *localPendingPlay_;
        if (!pending.external ||
            (pending.sheetOpen && pending.browserOpen && pending.browserSource == BrowserSource::Local)) {
            localPendingPlay_->scroll = 0.0F;
        }
    } else if (settingsOpen_ && embyBrowserOpen_ && browserSource_ == BrowserSource::Local) {
        settingsScroll_ = 0.0F;
    }
    embyExternalList_.reset();
    if (embyPages_.empty() || !embyPageTakesExternal(embyPages_.back())) return;
    embyListPlace() = 0.0F;
    embyHeldEntry_.reset();
    if (on) {
        embyRetryExternals();
        embyAskSubtitles(embyItems_, false);
    }
    embyAdoptPlaylist(false);
}

void App::embyRetireHiddenList() {
    ++embyRequestSerial_;
    embyItems_.clear();
    embyTotal_ = 0;
    embyLoading_ = embyLoadingMore_ = embyRefreshing_ = embyRefreshQuiet_ = false;
    embyMoreError_.clear();
    embyListAskedTick_ = 0;
    embyReturnPlace_.reset();
    embyListDropped_ = {};
}

void App::embyAskRetiredList() {
    if (!settingsOpen_ || !embyBrowserOpen_ || browserSource_ != BrowserSource::Emby || embyPages_.empty() ||
        embyDetails_ || !emby_.session().signedIn()) {
        return;
    }
    if (embyLoading_ || embyLoadingMore_ || embyRefreshing_) return;
    // What an information page dropped of it goes on: of a list not
    // retired, or of one retired waiting for a page closed under the
    // chooser, the place Back was taking it to.
    embyResumeList();
    if (embyLoading_ || embyLoadingMore_ || embyRefreshing_) return;
    if (!embyItems_.empty() || embyListAskedTick_ != 0) return;
    embyRequestPage();
}

std::string App::embyPageArrangement(const EmbyPage& page) const {
    if (page.kind == EmbyPage::Kind::Home) return "home\n" + emby_.session().userId;
    if (page.kind == EmbyPage::Kind::Search) {
        // What the search asks each library, and the order it puts the
        // answers in itself.
        std::string arrangement = "search\n" + std::to_string(embyBrowser_.sort) +
                                  (embyBrowser_.descending ? "\ndescending" : "\nascending");
        if (page.term.empty()) return arrangement;
        for (const auto& parent : embySearchParents(page)) arrangement += "\n" + embySearchPath(parent, page.term);
        return arrangement;
    }
    return embyListPath(page, 0, 0);
}

App::EmbyListOut App::embyListOut() const {
    if (embyLoading_) return EmbyListOut::First;
    if (embyLoadingMore_) return EmbyListOut::More;
    if (embyRefreshing_) return EmbyListOut::Refresh;
    return embyListDropped_.out;
}

void App::embyResumeList() {
    // Only where the list is the face shown: behind another face, or with
    // the sheet closed, it waits for embyOpenBrowser.
    if (!settingsOpen_ || !embyBrowserOpen_ || browserSource_ != BrowserSource::Emby || embyPages_.empty() ||
        embyDetails_ || !emby_.session().signedIn()) {
        return;
    }
    const EmbyDroppedList dropped = std::exchange(embyListDropped_, EmbyDroppedList{});
    if (dropped.out == EmbyListOut::None) return;
    // Something newer is out already.
    if (embyLoading_ || embyLoadingMore_ || embyRefreshing_) return;
    const EmbyPage& page = embyPages_.back();
    const int held = static_cast<int>(embyItems_.size());
    switch (dropped.out) {
    case EmbyListOut::More:
        // A sort or a switch changed behind the information page makes the
        // list another: it is asked for from its start, not added to.
        if (dropped.arrangement != embyPageArrangement(page)) {
            embyRequestPage(0, false, EmbyReturnTo{embyListPlace(), held, embyHeldEntry_});
        } else if (held < embyTotal_) {
            embyRequestPage(held);
        }
        break;
    case EmbyListOut::Refresh:
        // By the usual schedule, with its spacing and its checks; at once
        // where it was still to land where Back was taking it -- the home
        // page whose first page had already been dropped once and was
        // being asked in place.
        if (dropped.returnTo) embyRequestPage(0, true, dropped.returnTo);
        else embyWantRefresh(0);
        break;
    case EmbyListOut::First:
        if (page.kind == EmbyPage::Kind::Home) {
            // In place: Continue watching and the shelves stay as they are
            // shown, and the page where it is, until the replies come. The
            // shelves are asked with the libraries' reply, their last ask
            // having been dropped with the page's. A first page was asked
            // anew, and asks again which videos have subtitles.
            embySubtitlesAgain_ = true;
            embyRequestPage(0, true, dropped.returnTo);
            break;
        }
        embyRequestPage(0, false, dropped.returnTo ? *dropped.returnTo
                                                   : EmbyReturnTo{embyListPlace(), page.held, embyHeldEntry_});
        break;
    case EmbyListOut::None:
        break;
    }
}

float& App::embyListPlace() {
    if (embyDetails_) return embyDetails_->sourceScroll;
    if (embyPendingPlay_) return embyPendingPlay_->scroll;
    // Explorer's chooser shows as the F6 list over the Emby list it covers.
    if (localPendingPlay_ && localPendingPlay_->external && localPendingPlay_->sheetOpen &&
        localPendingPlay_->browserOpen && localPendingPlay_->browserSource == BrowserSource::Emby) {
        return localPendingPlay_->scroll;
    }
    if (settingsOpen_ && embyBrowserOpen_ && browserSource_ == BrowserSource::Emby) return settingsScroll_;
    return embyListScroll_;
}

void App::sortListBy(int sort) {
    // While each folder keeps its own sort, the choice is the folder's of
    // the browser shown or last shown where that shows a folder: the F6
    // list (the browser's source is Local only once F6 has shown), or an
    // Emby page past the home page (an information page counts as the page
    // beneath it). Where it shows none -- no browser yet this run, the Emby
    // sign-in or home page last, or pages a session that ended took with
    // it -- a local video
    // playing has the choice for its folder: the F6 list's where that
    // covers the video, else the video's own. Anything else (an Emby video,
    // a stream, an empty deck) has it as with the switch off.
    // Explorer's chooser of a pane to replace shows over the browser as
    // Local and puts back what it covers when it closes: the key is for
    // what it covers, as if it were not there.
    const bool covered = localPendingPlay_ && localPendingPlay_->external;
    const auto source = covered ? localPendingPlay_->browserSource : browserSource_;
    const bool browserOpen = covered ? localPendingPlay_->sheetOpen && localPendingPlay_->browserOpen
                                     : settingsOpen_ && embyBrowserOpen_;
    const auto target = embyPlaybackTarget();
    const auto& targetPath = paths_[target];
    const bool targetLocal = !embyPanes_[target] && !targetPath.empty() && !emby::isLocator(targetPath) &&
                             targetPath.find(L"://") == std::wstring::npos;
    const bool folderShown = source == BrowserSource::Local || embyPages_.size() > 1;
    const bool local = ownFolderSorts_ && (folderShown ? source == BrowserSource::Local : targetLocal);
    // The page the choice is made on, for the list being played below.
    const std::string sortedPage = embyPages_.empty() ? std::string() : embyPageKey(embyPages_.back());
    if (local) {
        localSetSort(sort, !folderShown && !localListCovers(targetPath) ? localDirectory(targetPath) : localDirectory_);
    } else {
        embySetSort(sort);
    }
    const auto key = emby::sortKeyFromIndex(embyBrowser_.sort);
    // A search's or a person's list keeps the sections its page shows it in.
    const bool sections = embyPaneAccountMatches(target) && emby::queueShownInSections(embyPanes_[target]->queue.page);
    // The list being played follows at once where its page takes the sort,
    // in QuadDeck's own reckoning of it; its page's first answer in that
    // sort that still holds every entry, whenever it lands -- the browser
    // asks at once when it shows the page, else when it is shown again --
    // gives the exact order (embyAdoptPlaylist).
    if (!local && !(browserOpen && source == BrowserSource::Local) && embyQueueFollowsSort(sortedPage)) {
        embyReorderPlaylist([&](std::vector<emby::Item>& list) {
            if (key == emby::SortKey::Random) std::shuffle(list.begin(), list.end(), shuffleRandom_);
            else emby::sortItems(list, key, embyBrowser_.descending);
            if (sections) emby::groupSearchResults(list);
        });
        if (embyPaneAccountMatches(target)) {
            auto& queue = embyPanes_[target]->queue;
            queue.sortedHere = key;
            queue.sortedHereDescending = embyBrowser_.descending;
        }
    }
    // A local folder follows the same key.
    orderLocalList();
    std::wstring notice = std::wstring(L"Sort: ") + emby::sortKeyName(key);
    if (key != emby::SortKey::Random) notice += embyBrowser_.descending ? L", descending" : L", ascending";
    // The lists that stay as they are, where one is on show.
    if (browserOpen && source == BrowserSource::Emby && !embyPages_.empty()) {
        const auto kind = embyPages_.back().kind;
        if (kind == EmbyPage::Kind::Resume) notice += L"  (Continue watching keeps its own order)";
        else if (kind == EmbyPage::Kind::Series) notice += L"  (Seasons keep their own order)";
        else if (kind == EmbyPage::Kind::Season) notice += L"  (Episodes keep their own order)";
    }
    showNotice(notice);
    scheduleAppSettingsSave();
}

void App::embyAdoptPlaylist(bool reply) {
    const std::string page = embyPages_.empty() ? std::string() : embyPageKey(embyPages_.back());
    // The order the page's answer is in: a list a key sorted here in it,
    // on this page or another, shown or hidden, takes it as exact.
    const auto shown = embyPages_.empty() ? lastChosenSort() : embyPageSort(embyPages_.back());
    const auto shownKey = emby::sortKeyFromIndex(shown.sort);
    std::vector<emby::Item> narrowed;
    std::size_t none = embyItems_.size();
    const auto& listed = *embyListAsShown(&embyItems_, none, narrowed);
    for (std::size_t pane = 0; pane < embyPanes_.size(); ++pane) {
        if (!embyPaneAccountMatches(pane)) continue;
        auto& slot = *embyPanes_[pane];
        const bool explicitOrder =
            reply && ((slot.queueReorderSerial != 0 && slot.queueReorderSerial == embyRequestSerial_) ||
                      (!shown.ownOrder && emby::sortedHereAs(slot.queue, shownKey, shown.descending)));
        if (emby::adoptQueue(slot.queue, listed, slot.itemId, page, explicitOrder)) slot.queueReorderSerial = 0;
    }
}

void App::embyTakePlaylist(const std::vector<emby::Item>& list, int chosen, std::size_t pane,
                           const std::string& page) {
    if (pane < embyPanes_.size() && embyPanes_[pane]) embyPanes_[pane]->queue = emby::takeQueue(list, chosen, page);
}

int App::embyPlaylistIndex(const std::string& itemId, std::size_t pane) const {
    return pane < embyPanes_.size() && embyPanes_[pane] ? emby::queueIndex(embyPanes_[pane]->queue, itemId) : -1;
}

void App::embyPlayFromPlaylist(int index, std::size_t pane, bool selectTarget) {
    if (!embyPaneAccountMatches(pane)) return;
    auto queue = embyPanes_[pane]->queue;
    if (index < 0 || index >= static_cast<int>(queue.items.size())) return;
    const emby::Item entry = queue.items[static_cast<std::size_t>(index)];
    const int existing = embyPlayingPane(entry.id);
    if (existing == static_cast<int>(pane)) {
        // Repeated playlist entries are distinct queue positions, even
        // though the item still has just one decoder/reporting session.
        emby::moveQueueCursor(embyPanes_[pane]->queue, index);
        if (embyPanes_[pane]->endHandled && sources_[pane]) {
            sourcePaused_[pane] = false;
            seekPaneTo(pane, 0.0);
        }
        if (selectTarget) embySelectTarget(pane);
        return;
    }
    if (existing >= 0) {
        if (selectTarget) embySelectTarget(static_cast<std::size_t>(existing));
        showNotice(L"Already open in V" + std::to_wstring(positionForPane(static_cast<std::size_t>(existing)) + 1));
        return;
    }
    emby::moveQueueCursor(queue, index);
    embyPlayItem(entry, pane, false, false, selectTarget);
    if (embyPanes_[pane] && embyPanes_[pane]->itemId == entry.id) embyPanes_[pane]->queue = std::move(queue);
}

void App::embyReorderPlaylist(const std::function<void(std::vector<emby::Item>&)>& order) {
    const auto pane = embyPlaybackTarget();
    if (embyPaneAccountMatches(pane)) emby::reorderQueue(embyPanes_[pane]->queue, order);
}

void App::embyToggleUnplayed() {
    embyBrowser_.unplayed = !embyBrowser_.unplayed;
    if (embyBrowserOpen_ && embyPageAcceptsFilters()) embyRequestPage();
}

void App::embyToggleInProgress() {
    if (!embyPageAcceptsFilters()) return;
    embyPages_.back().inProgress = !embyPages_.back().inProgress;
    if (embyBrowserOpen_) embyRequestPage();
}

bool App::embyListsInProgress() const {
    return !embyPages_.empty() && embyPages_.back().inProgress;
}

std::string App::embyFavoriteFilterKey(const EmbyPage& page) const {
    if (page.kind == EmbyPage::Kind::Search) {
        // Keep the choice for the search scope, independent of the words typed.
        return embyPageKeySortKey(page.searchesScope() ? "search:" + page.scopeId : "search");
    }
    if (page.kind == EmbyPage::Kind::Favorites) return {};
    return embyPageSortKey(page);
}

bool App::embyPageFavorites(const EmbyPage& page) const {
    return embyFavoriteFilters_.contains(embyFavoriteFilterKey(page));
}

void App::embyToggleFavoritesFilter() {
    if (!embyPageAcceptsFilters()) return;
    const auto key = embyFavoriteFilterKey(embyPages_.back());
    if (key.empty()) return;
    if (!embyFavoriteFilters_.erase(key)) embyFavoriteFilters_.insert(key);
    if (embyBrowserOpen_) embyRequestPage();
}

bool App::embyListsFavoritesOnly() const {
    // The list under an information page counts too: what is unmarked
    // there leaves it.
    if (embyPages_.empty()) return false;
    const auto& page = embyPages_.back();
    return page.kind == EmbyPage::Kind::Favorites || embyPageFavorites(page);
}

void App::embySetFlat(bool flat) {
    const bool takes = embyPageAcceptsFlat();
    // Measured against the page's own while each folder keeps its own, and
    // kept for it; the choice is the one chosen last too, which every page
    // shows with the switch off.
    if (ownFolderSorts_ && takes) {
        if (flat == embyPageFlat(embyPages_.back())) return;
        recordFolderFlat(folderFlats_, embyPageSortKey(embyPages_.back()), flat);
    } else if (flat == embyBrowser_.flat) {
        return;
    }
    embyBrowser_.flat = flat;
    if (embyBrowserOpen_ && takes) embyRequestPage();
}

void App::embyToggleFlat() {
    embySetFlat(!(embyPageAcceptsFlat() ? embyPageFlat(embyPages_.back()) : embyBrowser_.flat));
}

void App::embyRequestVisibleImages() {
    const bool signedIn = emby_.session().signedIn();
    const auto& content = panelLayout_.content;
    // One line above and below the sheet too, so a scroll finds them there.
    const float margin = content.height;
    const float top = content.y - margin;
    const float bottom = content.bottom() + margin;
    if (signedIn) embyAskVisibleShapes(top, bottom);
    // A picture not in memory is looked for on disk first, and the server
    // asked only for one not there.
    const bool onDisk = signedIn && embyImageCache_.isOpen();
    // False once every queue is full.
    const auto requestImages = [&](const std::vector<std::string>& keys) {
        for (const auto& key : keys) {
            // A full server queue does not stop the rows after it being
            // looked for on disk: those kept show while the others load.
            if (embyImagesInFlight_.size() >= kEmbyImageQueue &&
                localThumbnailsInFlight_.size() >= kLocalThumbnailQueue &&
                (!onDisk || embyDiskReads_.size() >= kEmbyDiskReadQueue)) return false;
            if (key.empty() || thumbnails_.contains(key)) continue;
            if (const auto local = parseLocalThumbnailKey(key)) {
                // A local file's picture is the shell's, made off this thread
                // and queued apart from the server's (kLocalThumbnailQueue).
                if (localThumbnailsInFlight_.count(key) || localThumbnailsInFlight_.size() >= kLocalThumbnailQueue) {
                    continue;
                }
                localThumbnailsInFlight_.insert(key);
                localThumbnails_.request(local->path, local->width, std::max(1, local->width * 9 / 16),
                                         [this, key](const LocalThumbnailer::Result& result) {
                    localThumbnailsInFlight_.erase(key);
                    if (result.cancelled) return;
                    thumbnails_.insert(key, result.bytes);
                });
                continue;
            }
            if (embyImagesInFlight_.count(key) || embyDiskReads_.count(key)) continue;
            if (!signedIn) continue;
            const auto parsed = emby::parseImageKey(key);
            if (!parsed) continue;
            const auto accountSerial = embyAccountSerial_;
            if (onDisk && !embyNotOnDisk_.contains(key)) {
                if (embyDiskReads_.size() >= kEmbyDiskReadQueue) continue;
                embyDiskReads_.insert(key);
                embyImageCache_.read(key, [this, key, accountSerial](ImageDiskCache::Result& result) {
                    if (accountSerial != embyAccountSerial_) return;
                    embyDiskReads_.erase(key);
                    // Called off with the sheet closed: looked for again
                    // when it shows.
                    if (result.cancelled) return;
                    if (result.found) {
                        thumbnails_.insert(key, std::move(result.bytes));
                        return;
                    }
                    // Far more than a session's browsing misses; past it
                    // they are looked for once more.
                    if (embyNotOnDisk_.size() >= 20000) embyNotOnDisk_.clear();
                    embyNotOnDisk_.insert(key);
                });
                continue;
            }
            if (embyImagesInFlight_.size() >= kEmbyImageQueue) continue;
            embyImagesInFlight_.insert(key);
            embyImages_.request("GET", emby::imagePath(*parsed), "",
                                [this, key, accountSerial](const EmbyClient::Response& response) {
                embyImageArrived(accountSerial, key, response);
            });
        }
        return true;
    };
    if (signedIn && fullEmby_ && panelMenu_ && panelMenu_->menu.embyCover) {
        requestImages({*panelMenu_->menu.embyCover});
    }
    const auto requestRow = [&](std::size_t i) {
        const auto& row = panelRows_[i];
        if (row.kind != PanelRowKind::Tiles && row.kind != PanelRowKind::CompactItem &&
            row.kind != PanelRowKind::MediaDetail) return true;
        const auto& box = panelLayout_.rows[i].row;
        if (box.bottom() < top || box.y > bottom) return true;
        std::vector<std::string> keys;
        if (row.kind == PanelRowKind::MediaDetail) {
            keys = {row.mediaDetail.backdropKey, row.mediaDetail.posterKey};
        } else {
            for (const auto& tile : row.tiles) keys.push_back(tile.key);
        }
        return requestImages(keys);
    };
    // The pinned rows, then the content's from the first reaching the band:
    // they follow each other down, so the rest of a long list is not looked at.
    const std::size_t count = std::min(panelRows_.size(), panelLayout_.rows.size());
    const std::size_t pinned = std::min(panelLayout_.pinnedRows, count);
    for (std::size_t i = 0; i < pinned; ++i) {
        if (!requestRow(i)) return;
    }
    for (std::size_t i = std::max(pinned, panelFirstRowReaching(panelLayout_, top));
         i < count && panelLayout_.rows[i].row.y <= bottom; ++i) {
        if (!requestRow(i)) return;
    }
}

void App::embyImageArrived(std::uint64_t account, const std::string& key, const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    embyImagesInFlight_.erase(key);
    if (response.error == "Cancelled") return;
    // A failure is kept as no picture: the tile shows its title instead of
    // asking again every frame.
    thumbnails_.insert(key, response.ok ? response.body : std::string());
    if (!response.ok || response.body.empty()) return;
    // Kept for the next run, and for when memory lets it go: from now it is
    // on disk, so that is where it is looked for.
    embyImageCache_.write(key, thumbnails_.find(key));
    embyNotOnDisk_.erase(key);
}

// The server takes a video's picture from its frame as stored, so a video
// whose pixels are not square (a 9:16 phone clip stored as 1280x720) has a
// stretched one; the painter draws it in the video's shape once that is
// known (pictureDrawAspect). The videos -- and the children whose pictures
// folders borrow -- of the tiles in the band are asked about once each, a
// screenful at a time, one question out.
void App::embyAskVisibleShapes(float top, float bottom) {
    if (embyShapeQuestionOut_ || !emby_.session().signedIn()) return;
    std::vector<std::string> ids;
    const auto consider = [&](const emby::Item& entry) {
        if (entry.primaryImageTag.empty()) return;
        const bool borrowed = !entry.primaryImageItemId.empty();
        if (!borrowed && !emby::isPlayableVideo(entry)) return;
        const std::string& source = borrowed ? entry.primaryImageItemId : entry.id;
        if (source.empty() || thumbnails_.knowsVideoShape(source) ||
            std::find(ids.begin(), ids.end(), source) != ids.end()) {
            return;
        }
        ids.push_back(source);
    };
    const std::size_t count = std::min(panelRows_.size(), panelLayout_.rows.size());
    for (std::size_t i = panelFirstRowReaching(panelLayout_, top);
         i < count && panelLayout_.rows[i].row.y <= bottom && ids.size() < kEmbyShapeBatch; ++i) {
        const auto& row = panelRows_[i];
        if (row.kind != PanelRowKind::Tiles) continue;
        // An information page's episodes, trailers, extras and similar
        // titles are tiles of its own lists.
        if (const auto* own = embyDetailRowItems(row.id)) {
            for (const int param : row.tileParams) {
                if (param >= 0 && static_cast<std::size_t>(param) < own->size()) {
                    consider((*own)[static_cast<std::size_t>(param)]);
                }
            }
            continue;
        }
        if (row.id != SettingId::EmbyItem) continue;
        for (const int param : row.tileParams) {
            if (const emby::Item* entry = embyParamItem(param)) consider(*entry);
        }
    }
    if (ids.empty()) return;
    if (ids.size() > kEmbyShapeBatch) ids.resize(kEmbyShapeBatch);
    embyShapeQuestionOut_ = true;
    const auto session = emby_.session();
    emby_.request("GET", emby::videoShapesPath(session.userId, ids), "",
                  [this, account = embyAccountSerial_, asked = ids](const EmbyClient::Response& response) {
        embyShapesArrived(account, asked, response);
    });
}

void App::embyShapesArrived(std::uint64_t account, const std::vector<std::string>& asked,
                            const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    embyShapeQuestionOut_ = false;
    // Called off with a page left: asked again when they show.
    if (response.error == "Cancelled") return;
    const auto list = response.ok ? emby::parseItems(response.body) : std::nullopt;
    if (!list) {
        // Unanswered, their pictures are drawn as they came, and they are
        // not asked about again every frame; a 401 is the list's to report.
        if (response.status != 401) {
            appendDiagnostic("Emby: could not ask the shape of " + std::to_string(asked.size()) +
                             " videos: " + (response.ok ? std::string("unreadable reply") : response.error));
        }
        // One remembered from an earlier run is drawn as remembered.
        for (const auto& id : asked) {
            if (!thumbnails_.settleRememberedShape(id)) thumbnails_.setVideoShape(id, VideoShape{});
        }
        return;
    }
    for (const auto& item : list->items) {
        if (std::find(asked.begin(), asked.end(), item.id) == asked.end()) continue;
        const VideoShape shape{item.storedAspect, item.displayAspect};
        if (shape.stored > 0.0F && shape.display > 0.0F &&
            std::abs(shape.display / shape.stored - 1.0F) > kVideoShapeTolerance) {
            appendDiagnostic("Emby: item " + item.id + " is stored at " + std::to_string(shape.stored) +
                             " and shown at " + std::to_string(shape.display) + ", its picture drawn so");
        }
        embyNoteVideoShape(item.id, shape);
    }
    // One the reply left out has nothing to say about its shape.
    for (const auto& id : asked) {
        if (!thumbnails_.knowsVideoShape(id)) embyNoteVideoShape(id, VideoShape{});
    }
}

void App::embyNoteVideoShape(const std::string& itemId, VideoShape shape) {
    thumbnails_.setVideoShape(itemId, shape);
    embyImageCache_.noteShape(itemId, shape);
}

void App::openFullEmby(bool expand) {
    if (fullEmby_) return;
    closePanelMenu();
    localCancelReplacement();
    embyCancelReplacement();
    auto& saved = fullEmbyReturn_;
    saved.sheet = settingsOpen_;
    saved.face = shownSheetFace();
    saved.expanded = expand && saved.sheet && saved.face == SheetFace::Emby;
    saved.controls = syncPanel_.has_value();
    saved.edge = embyBrowserByEdge_;
    saved.account = embyAccountSerial_;
    closeSyncPanel();
    if (!saved.expanded) blurField();
    if (saved.sheet) rememberSheetScroll();
    saved.scroll = settingsScroll_;
    if (saved.sheet && saved.face == SheetFace::Emby && !embyPages_.empty() && emby_.session().signedIn()) {
        // Expansion keeps the live page, including an in-flight search, and
        // lets the list's usual held-entry logic handle the change of width.
        // A fresh Home instead parks the list just as opening a child does.
        saved.pages = embyPages_;
        auto& page = saved.pages.back();
        page.scroll = embyListPlace();
        page.held = static_cast<int>(embyItems_.size());
        page.entry = embyHeldEntry_;
        if (!saved.expanded) page.kept = embyKeepList();
        if (embyDetails_) saved.details = std::make_shared<EmbyDetails>(*embyDetails_);
    }
    fullEmby_ = true;
    embyBrowserByEdge_ = false;
    listFollow_.reset();
    if (!saved.expanded) {
        if (emby_.session().signedIn()) {
            openSheet();
            embyBrowserOpen_ = true;
            browserSource_ = BrowserSource::Emby;
            embyGoHome();
        } else {
            embyOpenSignIn();
        }
    }
    settingsAlpha_ = 1.0F;
    controlsLastInteraction_ = GetTickCount64();
}

void App::returnFromFullEmby() {
    if (!fullEmby_) return;
    fullEmby_ = false;
    auto saved = std::exchange(fullEmbyReturn_, FullEmbyReturn{});
    closePanelMenu();
    blurField();
    embyCancelReplacement();
    if (localPendingPlay_ && localPendingPlay_->external) localWithdrawExternalChooser();
    if (controlDrag_ == ControlDrag::PanelScroll || controlDrag_ == ControlDrag::PanelScrollbar) endControlDrag(false);
    panelPressArmed_ = false;
    pressedPanelKind_ = PanelHitKind::None;
    listFollow_.reset();
    if (!saved.sheet) {
        closeSettingsPanel();
        settingsAlpha_ = 0.0F;
    } else if (saved.face != SheetFace::Emby) {
        // The other faces stayed alive behind the browser. In particular,
        // reopening the folder by command would follow the new video.
        rememberSheetScroll();
        embyBrowserOpen_ = saved.face == SheetFace::Folder;
        if (embyBrowserOpen_) browserSource_ = BrowserSource::Local;
        settingsScroll_ = saved.scroll;
    } else if (saved.account == embyAccountSerial_) {
        if (!saved.pages.empty() && emby_.session().signedIn()) {
            auto& page = saved.pages.back();
            const bool same = saved.expanded && !embyPages_.empty() &&
                embyPageKey(embyPages_.back()) == embyPageKey(page);
            if (!same || !saved.details) embyCloseDetails();
            if (!same) {
                // A child of the expanded page may still have that exact
                // ordered list. Prefer it to re-running a search or shuffle.
                if (saved.expanded && embyPages_.size() > saved.pages.size()) {
                    auto& ancestor = embyPages_[saved.pages.size() - 1];
                    if (embyPageKey(ancestor) == embyPageKey(page)) page.kept = std::move(ancestor.kept);
                }
                const EmbyReturnTo landing{page.scroll, page.held, page.entry};
                // Back inside the expanded page may have consumed one of
                // these shared lists already. A later Back must reload it.
                for (auto& savedPage : saved.pages) {
                    if (savedPage.kept && savedPage.kept->items.empty()) savedPage.kept.reset();
                }
                embyPages_ = std::move(saved.pages);
                if (!embyRestoreKeptList()) {
                    if (saved.details) {
                        ++embyRequestSerial_;
                        embyLoading_ = embyLoadingMore_ = embyRefreshing_ = embyRefreshQuiet_ = false;
                        embyItems_.clear();
                        embyListDropped_ = {EmbyListOut::First, landing, embyPageArrangement(embyPages_.back())};
                    } else {
                        embyRequestPage(0, false, landing);
                    }
                }
            } else {
                embyHeldEntry_ = page.entry;
            }
            if (saved.details) {
                if (!embyDetails_ || embyDetails_->serial != saved.details->serial ||
                    embyDetails_->seasonId != saved.details->seasonId) embyRestoreDetails(*saved.details);
            } else {
                embyResumeList();
            }
        }
        settingsScroll_ = saved.scroll;
    }
    embyBrowserByEdge_ = saved.sheet && saved.edge;
    embyEdgeLeftSince_ = 0;
    embyEdgeBlock_ = EdgeBlock::UntilOutsideZone;
    controlsLastInteraction_ = GetTickCount64();
    setControlsVisible(true);
    if (saved.controls && severalPanesLoaded() && !syncPanel_) {
        RECT client{};
        if (GetClientRect(videoWindow_, &client)) refreshChromeGeometry(client);
        toggleSyncPanel();
    }
}

void App::embyOpenBrowser() {
    localCancelReplacement();
    if (!emby_.session().signedIn()) {
        // The browser opens on its home page once the sign-in succeeds.
        embyOpenSignIn();
        return;
    }
    if (settingsOpen_) rememberSheetScroll();
    openSheet();
    embyBrowserOpen_ = true;
    browserSource_ = BrowserSource::Emby;
    // Where the browser was left, not its top: the page shown stays and is
    // asked for again in place where that keeps its order. Opening the
    // sheet is not a request to reshuffle Random or repeat a search.
    restoreSheetScroll();
    if (embyDetails_) return;
    if (embyPages_.empty()) {
        embyGoHome();
        return;
    }
    // Reopening must not supersede a page already on its way.
    if (embyLoading_ || embyLoadingMore_ || embyRefreshing_) return;
    // What an information page dropped of the list goes on now that the
    // list shows again.
    embyResumeList();
    if (embyLoading_ || embyLoadingMore_ || embyRefreshing_) return;
    if (embyItems_.empty()) {
        // The page a failed Back was going to still lands where it was left.
        embyRequestPage(0, false, embyCurrentReturnTo());
    } else if (embyRefreshState(GetTickCount64()).keepsOrder) {
        embyRequestPage(0, true, embyCurrentReturnTo());
    }
}

void App::embyGoHome() {
    embyCloseDetails();
    embyPages_.clear();
    embyPages_.push_back(EmbyPage{});
    embyRequestPage();
}

void App::embyOpenContinueWatching() {
    if (!emby_.session().signedIn()) return;
    EmbyPage page;
    page.kind = EmbyPage::Kind::Resume;
    page.title = "Continue watching";
    embyPushPage(std::move(page));
}

void App::embyOpenFavorites() {
    if (!emby_.session().signedIn()) return;
    // Pressed again on its own page, it is asked for again: what was marked
    // elsewhere since shows.
    if (!embyDetails_ && !embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Favorites) {
        embyRefreshShown();
        return;
    }
    EmbyPage page;
    page.kind = EmbyPage::Kind::Favorites;
    page.title = "Favorites";
    embyPushPage(std::move(page));
}

void App::embyPushPage(EmbyPage page) {
    // Leaving the Search page, what was typed and not yet searched for is
    // its term, so Back finds the box and the results agreeing.
    blurField();
    embyCloseDetails();
    if (!embyPages_.empty()) {
        auto& left = embyPages_.back();
        // A list not there yet -- Back still bringing it, or an
        // information page having dropped it before it came -- is to land
        // where Back was taking it, at the length it had: Back to it lands
        // there still. One shown is left where it is.
        std::optional<EmbyReturnTo> landing;
        if (embyItems_.empty()) {
            landing = embyCurrentReturnTo();
            if (!landing) landing = embyListDropped_.returnTo;
        }
        noteHeldEntry();
        left.scroll = landing ? landing->place : settingsScroll_;
        left.held = landing ? landing->held : static_cast<int>(embyItems_.size());
        left.entry = landing ? landing->entry : embyHeldEntry_;
        // Its list goes with it: the request below empties the browser's.
        left.kept = embyKeepList();
    }
    // A playlist opens in its own order, but where its own sort says it was
    // last sorted by one of the browser's orders.
    if (page.kind == EmbyPage::Kind::Playlist && ownFolderSorts_) {
        if (const auto* own = findFolderSort(folderSorts_, embyPageSortKey(page))) page.ownOrder = own->ownOrder;
    }
    embyPages_.push_back(std::move(page));
    embyCapKeptLists();
    embyRequestPage();
}

std::shared_ptr<App::EmbyKeptList> App::embyKeepList() {
    // A first page still on its way is nothing whole to keep: Back asks.
    if (embyPages_.empty() || embyItems_.empty() || embyListOut() == EmbyListOut::First) return nullptr;
    auto kept = std::make_shared<EmbyKeptList>();
    kept->total = embyTotal_;
    kept->reply = embyListReply_;
    kept->drawnWith = embyListDrawnWith_;
    kept->autoMoreBlocked = embyAutoMoreBlocked_;
    kept->moreError = embyMoreError_;
    kept->out = embyListOut();
    kept->note = embyNote_;
    kept->noteError = embyNoteError_;
    kept->askedTick = embyListAskedTick_;
    kept->account = embyAccountSerial_;
    kept->serial = embyRequestSerial_;
    kept->arrangement = embyListArrangement_;
    kept->narrowsFavourites = embyListsFavoritesOnly();
    kept->narrowsPlayed = (embyBrowser_.unplayed || embyListsInProgress()) && embyPageAcceptsFilters();
    kept->upTo = embyListUpTo_;
    kept->items = std::move(embyItems_);
    embyItems_.clear();
    return kept;
}

void App::embyCapKeptLists() {
    // From the page on top down: the pages nearest are the ones Back
    // reaches first.
    std::size_t held = 0;
    for (auto page = embyPages_.rbegin(); page != embyPages_.rend(); ++page) {
        if (!page->kept) continue;
        held += page->kept->items.size();
        if (held > kEmbyKeptItems) page->kept.reset();
    }
}

bool App::embyRestoreKeptList() {
    if (embyPages_.empty()) return false;
    EmbyPage& page = embyPages_.back();
    const auto kept = std::exchange(page.kept, nullptr);
    if (!kept || kept->account != embyAccountSerial_ || !emby_.session().signedIn() ||
        kept->arrangement != embyPageArrangement(page)) {
        return false;
    }
    // Asked again from its start, a list in the server's random order is
    // drawn anew and a search run again: a list in either is not, and
    // what this client changed meanwhile is asked of its titles by id.
    // That cannot say what has joined or left a list of the unplayed or
    // of favorites alone, which is then asked for.
    const bool keepsOrder = page.kind != EmbyPage::Kind::Search && !embyListInServerRandom();
    const bool changed = embyListOutOfDate(kept->upTo);
    if (changed && !keepsOrder && (kept->narrowsFavourites || kept->narrowsPlayed)) return false;
    // What is out for the page left is overtaken, as by a page asked for.
    const std::uint64_t serial = ++embyRequestSerial_;
    if (embySearchDropped_) embySearchDropped_->store(true);
    embySearchDropped_.reset();
    embyImages_.clearPending();
    embyDropSubtitleQuestions();
    embyReturnPlace_.reset();
    const std::string pressed = embyPressedItem();
    embyItems_ = std::move(kept->items);
    embyExternalList_.reset();
    embyKeepPressOn(pressed);
    embyTotal_ = kept->total;
    embyListReply_ = kept->reply;
    embyListDrawnWith_ = kept->drawnWith;
    embyAutoMoreBlocked_ = kept->autoMoreBlocked;
    embyMoreError_ = kept->moreError;
    embyNote_ = kept->note;
    embyNoteError_ = kept->noteError;
    embyLoading_ = embyLoadingMore_ = embyRefreshing_ = embyRefreshQuiet_ = false;
    // Asked when it was asked: the half-minute refresh keeps a list in a
    // kept order fresh from then, in place and unasked, so one left long
    // ago is asked again at once; the server's random order and a search
    // are never asked again that way.
    embyListAskedTick_ = std::max<unsigned long long>(1, kept->askedTick);
    // What it had out goes on in the arrangement it was asked in, once the
    // list is the face shown (embyResumeList).
    embyListArrangement_ = kept->arrangement;
    embyListDropped_ = EmbyDroppedList{kept->out, std::nullopt, kept->arrangement};
    embyListUpTo_ = kept->upTo;
    // A list a sort key ordered on this page is still the page's exact
    // order for the further pages to come.
    for (auto& slot : embyPanes_) {
        if (slot && slot->queueReorderSerial == kept->serial && slot->queue.page == embyPageKey(page)) {
            slot->queueReorderSerial = serial;
        }
    }
    embyListPlace() = page.scroll;
    embyHeldEntry_ = page.entry;
    // Not the server's answer: a list being played from this page keeps
    // the order it has, a reshuffle made on the page left included
    // (embyAdoptPlaylist is for a reply).
    embyAskSubtitles(embyItems_, false);
    if (page.kind == EmbyPage::Kind::Favorites || page.kind == EmbyPage::Kind::Person ||
        page.kind == EmbyPage::Kind::Resume) {
        embyResolveLibraries(embyItems_);
    }
    if (page.kind == EmbyPage::Kind::Home) {
        // The home page is come back to as fresh as when Back asked for it:
        // its libraries, Continue watching and every shelf are asked again,
        // in place, with what has subtitles.
        embyLatestAskedTick_ = 0;
        embySubtitlesAgain_ = true;
        embyWantRefresh(0);
    } else if (changed) {
        // Behind a change this client made -- a title marked, a video
        // played: a series' count, a mark, what Unplayed lists -- it is
        // asked again now, unasked and in place, however long it is; in an
        // order asking would not keep, its titles' marks are.
        if (keepsOrder) embyWantRefresh(0);
        else embyAskHeldTitles();
    }
    return true;
}

void App::embyListsChanged() {
    // Every list held shows fewer changes than have now been made.
    ++embyServerChanges_;
}

void App::embyAskHeldTitles() {
    embyHeldTitles_.reset();
    if (!emby_.session().signedIn() || embyPages_.empty() || embyItems_.empty()) return;
    std::vector<std::string> ids;
    std::unordered_set<std::string> seen;
    for (const auto& item : embyItems_) {
        if (!item.id.empty() && seen.insert(item.id).second) ids.push_back(item.id);
    }
    // The list shows what this client changed so far once every batch has
    // come: one left out -- another page opened meanwhile, a batch that
    // failed -- leaves it out of date, and Back asks again.
    EmbyHeldTitles asked;
    // A list of the unplayed, of those in progress or of favorites alone
    // stays out of date: no title says what has left or joined it, and Back
    // asks for it.
    const auto& page = embyPages_.back();
    const bool narrowed = embyListsFavoritesOnly() ||
                          ((embyBrowser_.unplayed || embyListsInProgress()) && embyPageTakesSort(page));
    asked.upTo = narrowed ? 0 : embyServerChanges_;
    asked.serial = ++embyHeldTitlesSerial_;
    asked.account = embyAccountSerial_;
    asked.page = embyPageKey(page);
    // In batches a request line holds, one out at a time, so a page asked
    // for meanwhile does not wait behind a long list's worth.
    asked.batches = emby::subtitleBatches(ids);
    embyHeldTitles_ = std::move(asked);
    embyAskNextHeldTitles();
}

void App::embyAskNextHeldTitles() {
    if (!embyHeldTitles_) return;
    const auto session = emby_.session();
    if (!session.signedIn() || embyHeldTitles_->next >= embyHeldTitles_->batches.size()) {
        embyHeldTitles_.reset();
        return;
    }
    const auto serial = embyHeldTitles_->serial;
    emby_.request("GET", emby::userDataByIdPath(session.userId, embyHeldTitles_->batches[embyHeldTitles_->next]), "",
                  [this, serial](const EmbyClient::Response& response) { embyHeldTitlesArrived(serial, response); });
}

void App::embyHeldTitlesArrived(std::uint64_t serial, const EmbyClient::Response& response) {
    if (!embyHeldTitles_ || embyHeldTitles_->serial != serial) return;
    const std::string page = embyHeldTitles_->page;
    // Another account, or another page shown since: not this list's.
    if (embyHeldTitles_->account != embyAccountSerial_ || embyPages_.empty() ||
        embyPageKey(embyPages_.back()) != page) {
        embyHeldTitles_.reset();
        return;
    }
    const auto list = response.ok ? emby::parseItems(response.body) : std::nullopt;
    if (!list) {
        embyHeldTitles_.reset();
        if (response.status == 401) {
            embySessionExpired();
            return;
        }
        appendDiagnostic("Emby: the marks of " + page + " could not be asked again: " +
                         (response.ok ? std::string("unreadable reply") : response.error));
        return;
    }
    emby::takeUserData(embyItems_, list->items);
    if (++embyHeldTitles_->next >= embyHeldTitles_->batches.size()) {
        embyListUpTo_ = std::max(embyListUpTo_, embyHeldTitles_->upTo);
        embyHeldTitles_.reset();
        return;
    }
    embyAskNextHeldTitles();
}

void App::embyDropNarrowedKeptLists(const std::string& itemId, bool EmbyKeptList::* narrows) {
    const auto drop = [&](EmbyPage& page) {
        if (!page.kept || !((*page.kept).*narrows)) return;
        const auto& items = page.kept->items;
        if (std::any_of(items.begin(), items.end(), [&](const emby::Item& item) { return item.id == itemId; })) {
            page.kept.reset();
        }
    };
    for (auto& page : embyPages_) drop(page);
    if (fullEmby_ && fullEmbyReturn_.account == embyAccountSerial_) {
        for (auto& page : fullEmbyReturn_.pages) drop(page);
    }
}

void App::embyLoadMore() {
    if (embyDetails_) {
        embyRequestDetailChildren(static_cast<int>(embyDetails_->seasonId.empty()
            ? embyDetails_->seasons.size() : embyDetails_->episodes.size()));
        return;
    }
    embyAutoMoreBlocked_ = false;
    embyRequestPage(static_cast<int>(embyItems_.size()));
}

void App::embyRefreshShown() {
    if (!emby_.session().signedIn()) return;
    // Asked by hand: titles whose library could not be found are asked again.
    embyLibraryUnknown_.clear();
    if (embyDetails_) { embyRequestDetails(); return; }
    if (embyPages_.empty()) {
        embyGoHome();
        return;
    }
    thumbnails_.forgetFailures();
    // What has subtitles is asked again with it: a file put beside a video
    // shows once the server has found it.
    embySubtitlesAgain_ = true;
    // So is which of them are files; the answers held are shown meanwhile.
    embyExternalAsked_.clear();
    embyExternalFailures_ = 0;
    embyExternalList_.reset();
    // Asked by hand, the list is read again whatever came back, and the
    // home page's latest with it.
    embyListReply_.reset();
    embyLatestAskedTick_ = 0;
    // And what the library can be narrowed by.
    if (embyPages_.back().kind == EmbyPage::Kind::Library) {
        embyFilterOptions_.erase(embyPages_.back().id);
        embyRequestFilterOptions(embyPages_.back());
    }
    // A person's page asks again who they are, too.
    embyRequestPerson();
    // A search is several requests merged and is run again; any other
    // page is asked for in place, the list staying where it is.
    // Retry after Back's page failed still lands where that page was left.
    if (embyPages_.back().kind == EmbyPage::Kind::Search || embyItems_.empty()) {
        embyRequestPage(0, false, embyCurrentReturnTo());
    } else {
        embyRequestPage(0, true, embyCurrentReturnTo());
    }
}

void App::embyWantRefresh(unsigned delayMs) {
    const unsigned long long wanted = GetTickCount64() + delayMs;
    if (embyRefreshWantedTick_ == 0 || wanted < embyRefreshWantedTick_) embyRefreshWantedTick_ = wanted;
}

emby::ListRefreshState App::embyRefreshState(unsigned long long now) const {
    emby::ListRefreshState state;
    state.shown = settingsOpen_ && embyBrowserOpen_ && browserSource_ == BrowserSource::Emby &&
                  emby_.session().signedIn() && !embyPages_.empty() && !embyDetails_;
    state.busy = embyLoading_ || embyLoadingMore_ || embyRefreshing_ || controlDrag_ != ControlDrag::None ||
                 pressedPanelKind_ != PanelHitKind::None || panelPressArmed_;
    if (state.shown) {
        state.keepsOrder = embyPages_.back().kind != EmbyPage::Kind::Search && !embyListInServerRandom();
    }
    state.held = static_cast<int>(embyItems_.size());
    state.now = now;
    state.asked = embyListAskedTick_;
    state.wanted = embyRefreshWantedTick_;
    return state;
}

void App::embyRefreshWhenDue(unsigned long long now) {
    if (!emby::listRefreshDue(embyRefreshState(now))) return;
    embyRequestPage(0, true, embyCurrentReturnTo());
    // Nobody asked for this one: should it fail, the list stays as it is.
    embyRefreshQuiet_ = true;
}

const std::vector<emby::Item>* App::embyParamList(int param, std::size_t& index, std::string* page) const {
    const std::vector<emby::Item>* list = nullptr;
    if (param >= 0) {
        list = &embyItems_;
        index = static_cast<std::size_t>(param);
        if (page) *page = embyPages_.empty() ? std::string("resume") : embyPageKey(embyPages_.back());
    } else {
        const auto place = static_cast<std::size_t>(-(static_cast<long long>(param) + 1));
        const std::size_t shelf = place / kEmbyShelfSpan;
        index = place % kEmbyShelfSpan;
        if (shelf == 0) {
            list = &embyResume_;
            if (page) *page = "resume";
        } else if (shelf - 1 < embyShelves_.size()) {
            list = &embyShelves_[shelf - 1].items;
            if (page) *page = embyShelves_[shelf - 1].key;
        }
    }
    return list && index < list->size() ? list : nullptr;
}

const emby::Item* App::embyParamItem(int param) const {
    std::size_t index = 0;
    const auto* list = embyParamList(param, index);
    return list ? &(*list)[index] : nullptr;
}

void App::embyRequestShelves(bool askAgain) {
    const auto session = emby_.session();
    if (!session.signedIn()) return;
    // The shelves in their order, each keeping what it showed until its
    // reply comes: Next up, then a shelf for each library of videos.
    std::vector<EmbyShelf> shelves;
    const auto keep = [&](std::string key, std::wstring title, std::string libraryId = {}) {
        EmbyShelf shelf;
        shelf.key = std::move(key);
        shelf.title = std::move(title);
        shelf.libraryId = std::move(libraryId);
        for (auto& old : embyShelves_) {
            if (old.key == shelf.key) shelf.items = std::move(old.items);
        }
        shelves.push_back(std::move(shelf));
    };
    const std::string pressed = embyPressedItem();
    keep("home:nextup", L"Next up");
    std::vector<std::string> libraries;
    for (const auto& view : embyViews_) {
        if (!emby::libraryHasLatest(view) || libraries.size() >= kEmbyLatestLibraries) continue;
        libraries.push_back(view.id);
        keep("home:latest:" + view.id, L"Latest in " + utf8ToWideText(emby::displayTitle(view)), view.id);
    }
    embyShelves_ = std::move(shelves);
    embyKeepPressOn(pressed);
    const auto account = embyAccountSerial_;
    emby_.request("GET", emby::nextUpPath(session.userId, kEmbyNextUpShown), "",
                  [this, account, askAgain](const EmbyClient::Response& response) {
        embyShelfArrived(account, "home:nextup", {}, response, askAgain);
    });
    // The page opened, or refreshed by hand, asks every library; kept
    // fresh on its own, only once in a while.
    const unsigned long long now = GetTickCount64();
    if (embyLatestAskedTick_ != 0 && now - embyLatestAskedTick_ < kEmbyLatestSpacingMs) return;
    embyLatestAskedTick_ = std::max<unsigned long long>(1, now);
    for (const auto& library : libraries) {
        emby_.request("GET", emby::latestPath(session.userId, library, kEmbyLatestShown), "",
                      [this, account, library, askAgain](const EmbyClient::Response& response) {
            embyShelfArrived(account, "home:latest:" + library, library, response, askAgain);
        });
    }
}

void App::embyShelfArrived(std::uint64_t account, const std::string& key,
                           const std::string& libraryId, const EmbyClient::Response& response, bool askAgain) {
    if (account != embyAccountSerial_) return;
    const auto shelf = std::find_if(embyShelves_.begin(), embyShelves_.end(),
                                    [&](const EmbyShelf& entry) { return entry.key == key; });
    if (shelf == embyShelves_.end()) return;
    auto list = response.ok ? emby::parseItems(response.body) : std::nullopt;
    if (!list) {
        // The shelf keeps what it showed; the libraries' own reply is what
        // says the server cannot be reached, and a 401 is its to report.
        if (response.status != 401 && response.error != "Cancelled") {
            appendDiagnostic("Emby: the home page's shelf " + key + " could not be read: " +
                             (response.ok ? std::string("unreadable reply") : response.error));
        }
        return;
    }
    const std::string pressed = embyPressedItem();
    shelf->items = std::move(list->items);
    embyKeepPressOn(pressed);
    // What a library took in is in that library: its films and series open
    // their information pages as they do from its own page.
    if (!libraryId.empty()) {
        for (const auto& item : shelf->items) embyRememberLibrary(item, libraryId);
    }
    embyAskSubtitles(shelf->items, askAgain);
}

std::string App::embyPressedItem() const {
    if (pressedPanelKind_ == PanelHitKind::None) return {};
    // A tile of an information page's lists names its item by its place in
    // that list, as a row of the browser's does.
    if (const auto* listed = embyDetailRowItems(pressedPanelId_)) {
        return pressedPanelParam_ >= 0 && static_cast<std::size_t>(pressedPanelParam_) < listed->size()
                   ? (*listed)[static_cast<std::size_t>(pressedPanelParam_)].id : std::string();
    }
    if (pressedPanelId_ != SettingId::EmbyItem) return {};
    const emby::Item* item = embyParamItem(pressedPanelParam_);
    return item ? item->id : std::string();
}

void App::embyKeepPressOn(const std::string& item) {
    if (item.empty() || embyPressedItem() == item) return;
    // The list changed under the press: its release would choose whatever
    // has come to stand where the pressed item stood.
    pressedPanelKind_ = PanelHitKind::None;
    pressedPanelRow_ = pressedPanelPart_ = -1;
    pressedPanelId_ = SettingId::None;
    pressedPanelParam_ = -1;
    pressedPanelCaption_.clear();
}

void App::embyLoadMoreNearEnd() {
    // A page being asked for again in place is not overtaken by its next
    // page: the newer request would be the only one whose reply counts.
    if (embyRefreshing_) return;
    // Under the chooser of a pane to replace the sheet's layout and scroll
    // are the chooser's: its short page would read as the list's end every
    // frame, and the list beneath would be fetched to its end while a pane
    // is chosen. The list's own chain (embyListParsed) still fills it to
    // its limit meanwhile; the frame after the chooser closes judges the
    // list's own end again.
    if (embyPendingPlay_) return;
    if (embyLoading_ || embyLoadingMore_ || embyAutoMoreBlocked_ || !embyPageIsPaged()) return;
    if (embyItems_.empty() || embyTotal_ <= static_cast<int>(embyItems_.size())) return;
    if (embyPages_.back().kind == EmbyPage::Kind::Season &&
        embyItems_.size() >= static_cast<std::size_t>(kEmbyEpisodeAutoLimit)) return;
    // Narrowed to external subtitles a list is short however much of it has
    // come, and its end always near: past what comes whole, Show more asks.
    if (embyListsExternalOnly() && embyItems_.size() >= static_cast<std::size_t>(kEmbyWholeLimit)) return;
    if (!emby_.session().signedIn()) return;
    // Within a sheet's height of the list's end: the next page is there by
    // the time the scroll reaches it. Or while a video played from this list
    // has yet to come -- sorted again, it may be pages down -- so the
    // scrollbar can mark it without the list being scrolled to it.
    const auto playedFromHereStillToCome = [&] {
        const auto& shown = embyPages_.back();
        // Narrowed -- Unplayed, In progress, the favorites alone, a filter
        // -- the list can lack the video for good: watched since it was
        // taken, unmarked, never matching. Chased, the list would be
        // fetched to its end for it.
        if ((embyBrowser_.unplayed && embyPageAcceptsFilters()) || embyListsInProgress() ||
            embyListsFavoritesOnly() || embyListsExternalOnly() ||
            (embyPageTakesFilter() && shown.filter.any())) {
            return false;
        }
        const std::string page = embyPageKey(shown);
        for (std::size_t pane = 0; pane < embyPanes_.size(); ++pane) {
            if (!embyPaneAccountMatches(pane)) continue;
            const auto& slot = *embyPanes_[pane];
            if (slot.itemId.empty() || slot.queue.page != page) continue;
            if (std::none_of(embyItems_.begin(), embyItems_.end(),
                             [&](const emby::Item& item) { return item.id == slot.itemId; })) return true;
        }
        return false;
    };
    if (settingsScroll_ < panelLayout_.maxScroll - panelLayout_.content.height && !playedFromHereStillToCome()) return;
    embyRequestPage(static_cast<int>(embyItems_.size()));
}

std::optional<App::EmbyReturnTo> App::embyCurrentReturnTo() const {
    return embyReturnPlace_ && embyReturnPlace_->serial == embyRequestSerial_ ? std::optional(embyReturnPlace_->to)
                                                                             : std::nullopt;
}

void App::embyRequestPage(int startIndex, bool inPlace, std::optional<EmbyReturnTo> returnTo) {
    if (embyPages_.empty()) embyPages_.push_back(EmbyPage{});
    const EmbyPage page = embyPages_.back();
    const auto session = emby_.session();
    if (!session.signedIn()) {
        embyLoading_ = false;
        embyNote_ = L"Not signed in.";
        embyNoteError_ = false;
        return;
    }
    const bool more = startIndex > 0;
    // Whatever an information page dropped is overtaken by this request;
    // a further page goes on in the arrangement its list was asked in.
    embyListDropped_ = {};
    if (!more) embyListArrangement_ = embyPageArrangement(page);
    // A page asked for anew, or by hand (Refresh), asks again about every
    // video it shows -- the home page's resume row and shelves too, whose
    // replies come after the libraries' reply has spent the flag
    // (embyListParsed).
    const bool askAgain = !inPlace || embySubtitlesAgain_;
    if (!more && !inPlace) {
        embyItems_.clear();
        embyTotal_ = 0;
        // The page asked for opens at its top, wherever it shows next: under
        // a chooser of a pane to replace -- a sort key pressed there -- when
        // the chooser closes, the chooser keeping its own place; behind
        // another face, when the list is shown again, that face's left alone.
        embyListPlace() = 0.0F;
        embyHeldEntry_.reset();
        embyImages_.clearPending();
        // The questions about the page left that are not out yet.
        embyDropSubtitleQuestions();
        embyListReply_.reset();
    }
    embyLoadingMore_ = more;
    embyRefreshing_ = inPlace;
    embyRefreshQuiet_ = false;
    // Whatever is asked for, a further page's failure is no longer the
    // last thing that happened to the list.
    embyMoreError_.clear();
    if (!more) {
        embyAutoMoreBlocked_ = false;
        embyListAskedTick_ = GetTickCount64();
        embyRefreshWantedTick_ = 0;
        // The list comes as the server holds it after the changes made so
        // far, once its answer has come (embyListParsed, embySearchArrived):
        // one that fails leaves it out of date. The titles' marks asked for
        // the list before are overtaken.
        embyListAskingUpTo_ = embyServerChanges_;
        embyHeldTitles_.reset();
    }
    if (!inPlace) {
        // Asked anew, or a further page: its videos are asked about anyway,
        // and a Refresh this request overtakes leaves nothing for the next
        // list to ask again.
        embySubtitlesAgain_ = false;
        if (!more) embyRetryExternals();
        embyNote_.clear();
        embyNoteError_ = false;
        // In place nothing says "Loading", and a further page says so under
        // the list: a row appearing above it and going would move the list
        // that is meant to stay where it is.
        embyLoading_ = !more;
    }
    // In the server's random order a further page asks the length that
    // drew the list instead (below).
    // Continue watching in few pages too: its order moves as a video plays,
    // and a title could then stand on two of them.
    const int pageSize = page.kind == EmbyPage::Kind::Playlist || page.kind == EmbyPage::Kind::Resume || more
                             ? kEmbyWholePageSize : kEmbyPageSize;
    // In place the whole list shown is asked for again, not its first page;
    // asked again by Back, as much as it held when it was left (up to what
    // a list comes whole to), so the place it was left at is there when
    // the reply gives it back.
    int pageLimit = std::max({pageSize, inPlace ? static_cast<int>(embyItems_.size()) : 0,
                              returnTo ? std::min(returnTo->held, kEmbyWholeLimit) : 0});
    if (!inPlace && page.kind == EmbyPage::Kind::Season && startIndex < kEmbyEpisodeAutoLimit) {
        pageLimit = std::min(pageLimit, kEmbyEpisodeAutoLimit - startIndex);
    }
    // A further page of the server's random order goes on through the draw
    // the list came from only at the length that drew it.
    if (more) pageLimit = emby::furtherPageLimit(pageLimit, embyListDrawnWith_, embyListInServerRandom());
    embyListAskedWith_ = pageLimit;
    const std::uint64_t serial = ++embyRequestSerial_;
    // Back's place is its own request's: a reply to any other -- a sort
    // pressed before it came, a further page, a refresh after an
    // information page dropped it -- leaves the list where it is.
    embyReturnPlace_.reset();
    if (returnTo) embyReturnPlace_ = EmbyReturnPlace{serial, *returnTo};
    // A search still out is overtaken: the libraries it had yet to ask,
    // queued on the one worker ahead of this page, are not asked.
    if (embySearchDropped_) embySearchDropped_->store(true);
    embySearchDropped_.reset();
    if (more) {
        for (auto& slot : embyPanes_) {
            if (slot && slot->queueReorderSerial == serial - 1 && slot->queue.page == embyPageKey(page)) {
                slot->queueReorderSerial = serial;
            }
        }
    }
    const auto sortKey = emby::sortKeyFromIndex(embyBrowser_.sort);
    const auto listHandler = [this, serial, startIndex](const EmbyClient::Response& response) {
        embyListArrived(serial, startIndex, response);
    };
    const std::string& userId = session.userId;
    switch (page.kind) {
    case EmbyPage::Kind::Home:
        // Opened, not only kept fresh: the libraries' latest are asked too.
        if (!inPlace) embyLatestAskedTick_ = 0;
        emby_.request("GET", emby::viewsPath(userId), "",
                      [this, serial, listHandler, askAgain,
                       account = embyAccountSerial_](const EmbyClient::Response& response) {
            listHandler(response);
            embyViewsArrived(serial, account, response, askAgain);
        });
        emby_.request("GET", emby::resumePath(userId, kEmbyResumeShown), "",
                      [this, serial, askAgain](const EmbyClient::Response& response) {
            embyResumeArrived(serial, askAgain, response);
        });
        break;
    case EmbyPage::Kind::Library:
    case EmbyPage::Kind::Folder:
    case EmbyPage::Kind::Playlist:
    case EmbyPage::Kind::Series:
    case EmbyPage::Kind::Season:
    case EmbyPage::Kind::Favorites:
    case EmbyPage::Kind::Person:
    case EmbyPage::Kind::Resume:
        // Who the person is, asked before their titles when the page is
        // opened or come back to; kept fresh, only the titles are asked.
        if (page.kind == EmbyPage::Kind::Person && !more && !inPlace) embyRequestPerson();
        // The path builder keeps the library's arrangement separate from
        // a show's server-ordered seasons and episodes.
        emby_.request("GET", embyListPath(page, startIndex, pageLimit), "",
                      [this, serial, startIndex](EmbyClient::Response& response) {
            embyReceiveList(serial, startIndex, response);
        });
        // After its list, what a library opened can be narrowed by.
        if (page.kind == EmbyPage::Kind::Library && !more && !inPlace) embyRequestFilterOptions(page);
        break;
    case EmbyPage::Kind::Search: {
        // Nothing typed yet: nothing to ask, and the box says so.
        if (page.term.empty()) {
            embyLoading_ = false;
            break;
        }
        const auto parents = embySearchParents(page);
        auto search = std::make_shared<EmbySearch>();
        search->libraries = search->remaining = parents.size();
        search->sortKey = sortKey;
        // A folder's results are in the library the folder is in.
        if (page.searchesScope()) search->folder = page.scopeId;
        const std::string folderLibrary = page.searchesScope() ? embyPageLibraryId() : std::string();
        const auto dropped = std::make_shared<std::atomic<bool>>(false);
        embySearchDropped_ = dropped;
        for (const auto& parent : parents) {
            const std::string library = page.searchesScope() ? folderLibrary : parent;
            emby_.request("GET", embySearchPath(parent, page.term), "",
                          [this, serial, search, library](const EmbyClient::Response& response) {
                embySearchArrived(serial, search, library, response);
            }, dropped);
        }
        break;
    }
    }
}

void App::embySearchArrived(std::uint64_t serial, const std::shared_ptr<EmbySearch>& search,
                            const std::string& library, const EmbyClient::Response& response) {
    if (serial != embyRequestSerial_) return;
    if (response.status == 401) {
        embySessionExpired();
        return;
    }
    auto list = response.ok ? emby::parseItems(response.body) : std::nullopt;
    if (list) {
        for (auto& entry : list->items) {
            embyRememberLibrary(entry, library);
            if (search->seen.insert(entry.id).second) embyItems_.push_back(std::move(entry));
        }
    } else {
        // Said in the log by the library's id alone: the words searched for
        // may be a title, and the log goes into bug reports.
        const std::string error = response.ok ? std::string("unreadable reply") : response.error;
        appendDiagnostic("Emby: search in " +
                         (!search->folder.empty() ? "folder " + search->folder
                          : "library " + (library.empty() ? std::string("(all)") : library)) +
                         " failed: " + error);
        if (search->failed++ == 0) search->firstError = error;
    }
    if (--search->remaining != 0) return;
    embyLoading_ = false;
    // The libraries answered one by one; the list is ordered here the way
    // one library's reply would have been, within the sections it is shown
    // in, which is also the order it plays in.
    emby::sortItems(embyItems_, search->sortKey, embyBrowser_.descending);
    emby::groupSearchResults(embyItems_);
    embyExternalList_.reset();
    embyAdoptPlaylist();
    embyAskSubtitles(embyItems_, true);
    embyTotal_ = static_cast<int>(embyItems_.size());
    // Back's place, once the whole search is in: the results are sorted
    // and grouped above, so the place finds the rows it was left on. A
    // search no library answered keeps it for Retry.
    if (search->failed < search->libraries && embyReturnPlace_ && embyReturnPlace_->serial == serial) {
        embyListPlace() = embyReturnPlace_->to.place;
        embyHeldEntry_ = embyReturnPlace_->to.entry;
        embyReturnPlace_.reset();
    }
    // Every library answered: the results show the changes made when the
    // search was run.
    if (search->failed == 0) embyListUpTo_ = embyListAskingUpTo_;
    if (search->failed == search->libraries) {
        // Not "nothing found": nothing could be asked.
        EmbyClient::Response failure;
        failure.error = search->firstError;
        embyFailure(failure);
    } else if (search->failed != 0) {
        embyNote_ = std::to_wstring(search->failed) + L" of " + std::to_wstring(search->libraries) +
                    L" libraries could not be searched.";
        embyNoteError_ = true;
    } else {
        embyNote_ = !embyItems_.empty()  ? L"Matches the start of a word in a title."
                  : embyListsInProgress() && (embyBrowser_.unplayed || embyListsFavoritesOnly())
                      ? L"No title in progress that matches these filters starts a word with that."
                  : embyListsInProgress() ? L"No title in progress starts a word with that."
                  : embyListsFavoritesOnly() ? L"No favorite's title starts a word with that."
                                           : L"No title starts a word with that.";
        embyNoteError_ = false;
    }
}

void App::embyResumeArrived(std::uint64_t serial, bool askAgain, const EmbyClient::Response& response) {
    if (serial != embyRequestSerial_ || !response.ok) return;
    auto list = emby::parseItems(response.body);
    if (!list) return;
    const std::string pressed = embyPressedItem();
    embyResume_ = std::move(list->items);
    embyResumeTotal_ = list->total > static_cast<int>(embyResume_.size()) ? list->total : 0;
    embyKeepPressOn(pressed);
    embyResolveResumeLibraries();
    embyAskSubtitles(embyResume_, askAgain);
}

void App::embyViewsArrived(std::uint64_t serial, std::uint64_t account, const EmbyClient::Response& response,
                           bool askAgain) {
    if (account != embyAccountSerial_ || !response.ok) return;
    // Read here rather than taken from the list: a reply that cannot be
    // read keeps the libraries already known -- searches, the favorites'
    // and a person's titles and the latest shelves go on by them -- while
    // the list says it could not read it (embyListParsed).
    auto views = emby::parseItems(response.body);
    if (!views) return;
    embyViews_ = std::move(views->items);
    // The home page's own reply: its shelves are asked for now that the
    // libraries are known. A page opened before the libraries came -- the
    // favorites, a search -- still needs them to place its titles.
    if (serial == embyRequestSerial_ && embyPages_.size() <= 1) embyRequestShelves(askAgain);
    // A press held through this reply stays: the list's own handler and
    // the shelves have given it up already where the tile pressed has
    // come to name another item (embyKeepPressOn).
    embyResolveShownLibraries();
}

void App::embyListArrived(std::uint64_t serial, int startIndex, const EmbyClient::Response& response) {
    if (serial != embyRequestSerial_) return;
    embyListParsed(serial, startIndex, response,
                   response.ok ? embyParseList(response.body, std::nullopt) : EmbyListParse{});
}

App::EmbyListParse App::embyParseList(std::string body, const std::optional<EmbyListReplyPrint>& shown) {
    EmbyListParse parsed;
    parsed.hash = std::hash<std::string>{}(body);
    parsed.bytes = body.size();
    if (shown && shown->hash == parsed.hash && shown->bytes == parsed.bytes) {
        parsed.unchanged = true;
        parsed.body = std::move(body);
    } else {
        parsed.list = emby::parseItems(body);
    }
    return parsed;
}

void App::embyReceiveList(std::uint64_t serial, int startIndex, EmbyClient::Response& response) {
    if (serial != embyRequestSerial_) return;
    if (!response.ok) {
        embyListArrived(serial, startIndex, response);
        return;
    }
    // Read off this thread: a playlist of 20000 entries asked for again in
    // place is some 10 MB and a third of a second of parsing. What comes back
    // is taken only while it answers the request still out, which keeps the
    // list's Loading and refresh state until then.
    const auto shown = startIndex == 0 && embyRefreshing_ ? embyListReply_ : std::nullopt;
    std::string body = std::move(response.body);
    EmbyClient::Response status = response;
    std::thread([queue = mainQueue_, this, serial, startIndex, shown, status = std::move(status),
                 body = std::move(body)]() mutable {
        auto parsed = embyParseList(std::move(body), shown);
        queue->post([this, serial, startIndex, status = std::move(status), parsed = std::move(parsed)]() mutable {
            embyListParsed(serial, startIndex, status, std::move(parsed));
        });
    }).detach();
}

void App::embyListParsed(std::uint64_t serial, int startIndex, const EmbyClient::Response& response,
                         EmbyListParse parsed) {
    if (serial != embyRequestSerial_) return;
    embyLoading_ = false;
    embyLoadingMore_ = false;
    const bool more = startIndex > 0;
    const bool refreshed = embyRefreshing_;
    const bool quiet = embyRefreshQuiet_;
    embyRefreshing_ = false;
    embyRefreshQuiet_ = false;
    if (!response.ok) {
        // Not asked for again by the scroll that asked for it: a server
        // that is away would be asked every frame.
        embyAutoMoreBlocked_ = more;
        if (more && response.status != 401) {
            // Said under the list, on the row that asks for this page
            // again: nothing above what is being read moves, and the list
            // stays as it is.
            embyMoreError_ = L"Emby: " + utf8ToWideText(response.error);
            appendDiagnostic("Emby: the next page of " + embyPageKey(embyPages_.back()) +
                             " could not be read: " + response.error);
            return;
        }
        if (quiet && response.status != 401) {
            appendDiagnostic("Emby: the list could not be asked for again: " + response.error);
            return;
        }
        embyFailure(response);
        return;
    }
    // A refresh that brought the bytes the list shown came from leaves the
    // list as it is, while that list is still all it holds; otherwise the
    // reply is read now after all.
    const bool unchanged = parsed.unchanged && refreshed && !more && embyListReply_ &&
                           embyListReply_->hash == parsed.hash && embyListReply_->bytes == parsed.bytes &&
                           embyListReply_->items == embyItems_.size();
    if (parsed.unchanged && !unchanged) parsed.list = emby::parseItems(parsed.body);
    auto& list = parsed.list;
    if (!unchanged && !list) {
        embyAutoMoreBlocked_ = more;
        if (more) {
            embyMoreError_ = L"The server sent a reply QuadDeck cannot read.";
            appendDiagnostic("Emby: the next page of " + embyPageKey(embyPages_.back()) + " was unreadable");
            return;
        }
        if (!quiet) {
            embyNote_ = L"The server sent a reply QuadDeck cannot read.";
            embyNoteError_ = true;
        }
        return;
    }
    // Should the server have lost the draw a further page of its random
    // order goes on through -- restarted, or asked the same query from
    // elsewhere -- what that page repeats of the list shown is left out.
    if (more && embyListInServerRandom()) emby::keepUnlisted(list->items, embyItems_);
    // The list is now the draw this request made, at the length it asked.
    if (!more) embyListDrawnWith_ = embyListAskedWith_;
    const bool person = !embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Person;
    // A person's titles are shown under their sections, films first, each
    // in the order asked for; the list plays in that shown order.
    if (person && !unchanged) emby::groupSearchResults(list->items);
    const std::vector<emby::Item>& replied = unchanged ? embyItems_ : list->items;
    const int total = unchanged ? embyListReply_->total : list->total;
    const bool nothingNew = replied.empty();
    if (!unchanged) {
        // The page's own library: an information page restored over the
        // list (embyReturnToDetails) is not where the list's titles are.
        // A box set and a playlist only point at theirs, whatever library
        // they are listed in.
        const std::string libraryId =
            !embyPages_.empty() && emby::listHoldsItsTitles(embyListPage(embyPages_.back())) ? embyPageLibraryId()
                                                                                              : std::string();
        for (const auto& entry : replied) embyRememberLibrary(entry, libraryId);
    }
    const std::string pressed = embyPressedItem();
    // A list looked at anew asks again what has subtitles; one kept fresh
    // unasked asks only about videos it had not shown.
    const bool askAgain = !refreshed || embySubtitlesAgain_;
    embySubtitlesAgain_ = false;
    embyAskSubtitles(replied, askAgain);
    if (more) {
        embyItems_.insert(embyItems_.end(), list->items.begin(), list->items.end());
        // A further page's titles join their sections; those already shown
        // keep their order among themselves, which a queue playing from the
        // page needs (emby::adoptQueue).
        if (person) emby::groupSearchResults(embyItems_);
        if (nothingNew) embyAutoMoreBlocked_ = true;
        // The list now holds more than any one reply.
        embyListReply_.reset();
    } else {
        if (quiet) {
            // The log says once for a page that it is kept fresh, and
            // then whenever the server had news for it.
            const std::string page = embyPages_.empty() ? std::string() : embyPageKey(embyPages_.back());
            const bool news = !unchanged && !emby::sameListing(embyItems_, replied);
            if (news || page != embyRefreshLoggedPage_) {
                appendDiagnostic("Emby: asked again for " + page + ", " + std::to_string(replied.size()) +
                                 (news ? " items, changed on the server" : " items, nothing new"));
            }
            embyRefreshLoggedPage_ = page;
        }
        if (!unchanged) {
            embyItems_ = std::move(list->items);
            embyListReply_ = EmbyListReplyPrint{parsed.hash, parsed.bytes, embyItems_.size(), total};
        }
        // As the server held it when asked, the changes made by then with it.
        embyListUpTo_ = embyListAskingUpTo_;
        if (!embyPages_.empty()) embyPages_.back().entriesStale = false;
    }
    embyExternalList_.reset();
    embyKeepPressOn(pressed);
    embyAskExternals();
    embyTotal_ = std::max(total, static_cast<int>(embyItems_.size()));
    // A page that has come back says nothing of the failure before it.
    embyNoteError_ = false;
    const bool favorites = !embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Favorites;
    if (embyItems_.empty()) {
        const bool narrowed = !embyPages_.empty() && embyPageTakesFilter() && embyPages_.back().filter.any();
        const bool alsoNarrowed = embyBrowser_.unplayed || narrowed || (!favorites && embyListsFavoritesOnly());
        embyNote_ = embyListsInProgress() ? (alsoNarrowed ? L"No video in progress matches these filters."
                                                          : L"No video here is in progress.")
                  : embyBrowser_.unplayed && embyPageAcceptsFilters() ? L"No unplayed videos match these filters."
                  : narrowed ? L"Nothing matches the filter."
                  : favorites ? L"No favorites yet. Right-click an item to add it."
                  : embyListsFavoritesOnly() ? L"No favorites here."
                  : person && !embyBrowser_.unplayed ? L"No title in these libraries names this person."
                                                     : L"Nothing here.";
    } else if (refreshed || !embyNote_.empty()) {
        embyNote_.clear();
    }
    // Favorites, a person's titles and Continue watching come from every
    // library: which one holds a movie or a series decides whether it opens
    // an information page.
    const bool resume = !embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Resume;
    if (favorites || person || resume) embyResolveLibraries(embyItems_);
    // A pane playing from this page takes the reply as its list only on
    // emby::adoptQueue's terms: every entry it holds still there in its
    // order (new ones may join), but for the one playing that was taken out
    // of the playlist, and reordered only by the sort chosen for that pane.
    // A reply that lacks another held entry -- Unplayed only, an item gone
    // from the server -- leaves the list being played as it was.
    embyAdoptPlaylist();
    // Back's place for the page it went to, which may no longer be the face
    // shown.
    if (embyReturnPlace_ && embyReturnPlace_->serial == serial) {
        embyListPlace() = embyReturnPlace_->to.place;
        embyHeldEntry_ = embyReturnPlace_->to.entry;
        embyReturnPlace_.reset();
    }
    // A list is a sequence to play through: the rest is fetched without
    // needing a scroll, the sheet up or not, so Shuffle picks among all of
    // it, In order and Repeat the list reach its end and a season's episode
    // navigation is not cut off at the first 300. A person's titles come
    // whole too, so a later page does not put films above series being
    // read. Past its limit, or after a page that failed or came back empty
    // (embyAutoMoreBlocked_), the scroll or Show more asks for the rest.
    // The home page and a search come in one reply.
    const int held = static_cast<int>(embyItems_.size());
    const auto kind = embyPages_.empty() ? EmbyPage::Kind::Home : embyPages_.back().kind;
    const bool paged = kind != EmbyPage::Kind::Home && kind != EmbyPage::Kind::Search;
    const int wholeLimit = kind == EmbyPage::Kind::Season ? kEmbyEpisodeAutoLimit
                         : person ? kEmbyPersonLimit : kEmbyWholeLimit;
    if (paged && !nothingNew && held < embyTotal_ && held < wholeLimit) embyRequestPage(held);
}

void App::embyAskSubtitles(const std::vector<emby::Item>& items, bool again) {
    const auto session = emby_.session();
    if (!session.signedIn()) return;
    const auto ids = emby::subtitleQuestions(items, embySubtitled_, embySubtitleAsking_, again);
    for (auto& batch : emby::subtitleBatches(ids)) {
        for (const auto& id : batch) embySubtitleAsking_.insert(id);
        embySubtitleQuestions_.push_back(std::move(batch));
    }
    embyExternalList_.reset();
    embyAskNextSubtitles();
    embyAskExternals();
}

void App::embyAskNextSubtitles() {
    const auto session = emby_.session();
    if (!session.signedIn()) {
        embyDropSubtitleQuestions();
        return;
    }
    while (embySubtitleQuestionsOut_ < kSubtitleQuestionsAtOnce && !embySubtitleQuestions_.empty()) {
        auto batch = std::move(embySubtitleQuestions_.front());
        embySubtitleQuestions_.pop_front();
        ++embySubtitleQuestionsOut_;
        const std::string path = emby::subtitledItemsPath(session.userId, batch);
        emby_.request("GET", path, "",
                      [this, account = embyAccountSerial_, asked = std::move(batch)](const EmbyClient::Response& response) {
            embySubtitlesArrived(account, asked, response);
        });
    }
}

void App::embyDropSubtitleQuestions() {
    // Not asked, so asked again by the next list that shows them.
    for (const auto& batch : embySubtitleQuestions_) {
        for (const auto& id : batch) embySubtitleAsking_.erase(id);
    }
    embySubtitleQuestions_.clear();
    embyExternalList_.reset();
}

void App::embySubtitlesArrived(std::uint64_t account, const std::vector<std::string>& asked,
                               const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    for (const auto& id : asked) embySubtitleAsking_.erase(id);
    if (embySubtitleQuestionsOut_ != 0) --embySubtitleQuestionsOut_;
    embyExternalList_.reset();
    embyAskNextSubtitles();
    const auto list = response.ok ? emby::parseItems(response.body) : std::nullopt;
    if (!list) {
        // Unanswered, the videos show no mark and are asked about with
        // the next list that shows them; a 401 is the list's to report.
        if (response.status != 401) {
            appendDiagnostic("Emby: could not ask which of " + std::to_string(asked.size()) +
                             " videos have subtitles: " + (response.ok ? std::string("unreadable reply") : response.error));
        }
        return;
    }
    std::unordered_set<std::string> subtitled;
    for (const auto& item : list->items) subtitled.insert(item.id);
    for (const auto& id : asked) {
        const bool has = subtitled.contains(id);
        bool& known = embySubtitled_[id];
        // Subtitles it did not have before: whether they are files is asked
        // whatever was said of it then.
        if (has && !known) embyExternalAsked_.erase(id);
        known = has;
    }
    embyAskExternals();
}

bool App::embyHasSubtitles(const emby::Item& item) const {
    if (!emby::isPlayableVideo(item)) return false;
    const auto known = embySubtitled_.find(item.id);
    return known != embySubtitled_.end() && known->second;
}

// ---------------------------------------------------------------------------
// Only the videos with external subtitles

bool App::embyPageTakesExternal(const EmbyPage& page) const {
    switch (page.kind) {
    case EmbyPage::Kind::Folder:
    case EmbyPage::Kind::Playlist:
    case EmbyPage::Kind::Season:
    case EmbyPage::Kind::Favorites:
    case EmbyPage::Kind::Resume:
    case EmbyPage::Kind::Person: return true;
    case EmbyPage::Kind::Search: return !page.term.empty();
    case EmbyPage::Kind::Library:
        if (page.collectionType == "boxsets" || page.collectionType == "playlists") return false;
        // Its favorites can be episodes, and what is in progress is; else
        // it lists its series.
        return page.collectionType != "tvshows" || embyPageFavorites(page) || page.inProgress;
    default: return false;
    }
}

bool App::embyListsExternalOnly() const {
    return externalSubtitlesOnly() && embyPages_.size() > 1 && embyPageTakesExternal(embyPages_.back());
}

const App::EmbyExternalList& App::embyExternalList() const {
    if (embyExternalList_ && embyExternalList_->data == embyItems_.data() &&
        embyExternalList_->size == embyItems_.size()) {
        return *embyExternalList_;
    }
    EmbyExternalList list;
    list.data = embyItems_.data();
    list.size = embyItems_.size();
    std::vector<int> shown;
    for (std::size_t index = 0; index < embyItems_.size(); ++index) {
        const auto& item = embyItems_[index];
        if (item.isFolder) {
            shown.push_back(static_cast<int>(index));
            continue;
        }
        ++list.videos;
        if (!emby::isPlayableVideo(item)) continue;
        const auto subtitled = embySubtitled_.find(item.id);
        if (subtitled == embySubtitled_.end()) {
            ++(embySubtitleAsking_.contains(item.id) ? list.checking : list.unanswered);
            continue;
        }
        if (!subtitled->second) continue;
        if (const auto external = embyExternal_.find(item.id); external != embyExternal_.end()) {
            if (!external->second) continue;
            ++list.listed;
            shown.push_back(static_cast<int>(index));
        } else if (embyExternalOut_.contains(item.id) ||
                   (!embyExternalAsked_.contains(item.id) && embyExternalFailures_ < kEmbyExternalFailureLimit)) {
            ++list.checking;
        } else {
            ++list.unanswered;
        }
    }
    list.shown = std::make_shared<const std::vector<int>>(std::move(shown));
    embyExternalList_ = std::move(list);
    return *embyExternalList_;
}

const std::vector<emby::Item>* App::embyListAsShown(const std::vector<emby::Item>* list, std::size_t& index,
                                                    std::vector<emby::Item>& narrowed) const {
    if (list != &embyItems_ || !embyListsExternalOnly()) return list;
    const auto& shown = *embyExternalList().shown;
    const auto place = std::lower_bound(shown.begin(), shown.end(), static_cast<int>(index));
    // An entry no longer listed is taken with the whole list.
    if (index < list->size() && (place == shown.end() || static_cast<std::size_t>(*place) != index)) return list;
    index = static_cast<std::size_t>(place - shown.begin());
    narrowed.reserve(shown.size());
    for (const int entry : shown) narrowed.push_back((*list)[static_cast<std::size_t>(entry)]);
    return &narrowed;
}

void App::embyRetryExternals() {
    embyExternalFailures_ = 0;
    std::erase_if(embyExternalAsked_, [&](const std::string& id) {
        return !embyExternal_.contains(id) && !embyExternalOut_.contains(id);
    });
    embyExternalList_.reset();
}

void App::embyAskExternals() {
    if (!embyExternalOut_.empty() || embyExternalFailures_ >= kEmbyExternalFailureLimit || !embyListsExternalOnly()) {
        return;
    }
    const auto session = emby_.session();
    if (!session.signedIn()) return;
    std::vector<std::string> ids;
    for (const auto& item : embyItems_) {
        if (!embyHasSubtitles(item) || !embyExternalAsked_.insert(item.id).second) continue;
        ids.push_back(item.id);
        if (ids.size() >= kEmbyExternalBatch) break;
    }
    if (ids.empty()) return;
    embyExternalOut_.insert(ids.begin(), ids.end());
    embyExternalList_.reset();
    const std::string path = emby::externalSubtitlesPath(session.userId, ids);
    emby_.request("GET", path, "",
                  [this, account = embyAccountSerial_, asked = std::move(ids)](EmbyClient::Response& response) {
        if (account != embyAccountSerial_) return;
        if (!response.ok) {
            embyExternalsArrived(account, asked, response, std::nullopt);
            return;
        }
        // Read off this thread: a video with a hundred subtitle files names
        // each, and a batch can run to megabytes.
        std::string body = std::move(response.body);
        std::thread([queue = mainQueue_, this, account, asked, status = response, body = std::move(body)] {
            auto list = emby::parseItems(body);
            queue->post([this, account, asked, status, list = std::move(list)] {
                embyExternalsArrived(account, asked, status, list);
            });
        }).detach();
    });
}

void App::embyExternalsArrived(std::uint64_t account, const std::vector<std::string>& asked,
                               const EmbyClient::Response& response, const std::optional<emby::ItemList>& list) {
    if (account != embyAccountSerial_) return;
    embyExternalOut_.clear();
    embyExternalList_.reset();
    if (!list) {
        // The page says how many were not checked; a 401 is the list's to
        // report.
        ++embyExternalFailures_;
        if (response.status != 401) {
            appendDiagnostic("Emby: could not ask which of " + std::to_string(asked.size()) +
                             " videos have external subtitles: " +
                             (response.ok ? std::string("unreadable reply") : response.error));
        }
    } else {
        std::unordered_set<std::string> external;
        for (const auto& item : list->items) {
            if (item.externalSubtitle) external.insert(item.id);
        }
        for (const auto& id : asked) embyExternal_[id] = external.contains(id);
        // A video playing from this page goes on to those found since.
        if (embyListsExternalOnly()) embyAdoptPlaylist(false);
    }
    embyAskExternals();
}

// ---------------------------------------------------------------------------
// Favorites

void App::embySetFavorite(const std::string& itemId, const std::wstring& title, bool favorite) {
    const auto session = emby_.session();
    if (!session.signedIn() || itemId.empty()) return;
    // A second change before the first is answered could be applied in
    // either order; the first one's answer comes before another is taken.
    if (!embyFavoriteAsking_.insert(itemId).second) {
        showNotice(L"Emby is still saving the last change to this favorite");
        return;
    }
    emby_.request("POST", emby::favoritePath(session.userId, itemId, favorite), "",
                  [this, account = embyAccountSerial_, itemId, title, favorite](const EmbyClient::Response& response) {
        embyFavoriteArrived(account, itemId, title, favorite, response);
    });
}

void App::embyFavoriteArrived(std::uint64_t account, const std::string& itemId, const std::wstring& title,
                              bool wanted, const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    embyFavoriteAsking_.erase(itemId);
    if (!response.ok) {
        if (response.status == 401) {
            embySessionExpired();
            return;
        }
        appendDiagnostic("Emby: could not " + std::string(wanted ? "mark" : "unmark") + " item " + itemId +
                         " as a favorite: " + response.error);
        showNotice(L"Emby: the favorite was not changed (" + utf8ToWideText(response.error) + L")");
        return;
    }
    // The reply is the item's user data as the server now holds it; a
    // server that says nothing is taken to have done what it was asked.
    const bool favorite = emby::parseFavoriteReply(response.body).value_or(wanted);
    embyApplyFavorite(itemId, favorite);
    embyListsChanged();
    appendDiagnostic("Emby: item " + itemId + (favorite ? " is a favorite" : " is not a favorite"));
    if (favorite != wanted) showNotice(L"Emby did not change the favorite: " + title);
    else showNotice((favorite ? L"\x2665 Added to Emby favorites: " : L"Removed from Emby favorites: ") + title);
    // The favorites page, or a page showing only its favorites, drops what
    // was unmarked, and shows what was marked from its information pages,
    // when it is next kept fresh.
    if (embyListsFavoritesOnly()) embyWantRefresh();
}

void App::embyApplyFavorite(const std::string& itemId, bool favorite) {
    // A list of favorites alone kept for Back would go on showing what was
    // unmarked: Back asks for that page again.
    embyDropNarrowedKeptLists(itemId, &EmbyKeptList::narrowsFavourites);
    const auto mark = [&](std::vector<emby::Item>& items) {
        for (auto& item : items) {
            if (item.id == itemId) item.favorite = favorite;
        }
    };
    embyForEachHeldCopy([&](std::vector<emby::Item>& items, int*) { mark(items); },
                        [&](EmbyDetails& details) {
        if (details.item.id == itemId) details.item.favorite = favorite;
        mark(details.sourceItems);
        mark(details.seasons);
        mark(details.episodes);
        for (auto& list : details.lists) mark(list);
    });
    for (auto& slot : embyPanes_) {
        if (!slot) continue;
        if (slot->itemId == itemId) slot->favorite = favorite;
        mark(slot->queue.items);
    }
    if (embyPendingPlay_) {
        if (embyPendingPlay_->item.id == itemId) embyPendingPlay_->item.favorite = favorite;
        mark(embyPendingPlay_->queue.items);
    }
}

// ---------------------------------------------------------------------------
// The played mark

void App::embySetPlayed(const std::string& itemId, const std::wstring& title, bool played) {
    const auto session = emby_.session();
    if (!session.signedIn() || itemId.empty()) return;
    // As a favorite: one change per item out at a time.
    if (!embyPlayedAsking_.insert(itemId).second) {
        showNotice(L"Emby is still saving the last change to this played mark");
        return;
    }
    emby_.request("POST", emby::playedPath(session.userId, itemId, played), "",
                  [this, account = embyAccountSerial_, itemId, title, played](const EmbyClient::Response& response) {
        embyPlayedArrived(account, itemId, title, played, response);
    });
}

void App::embyPlayedArrived(std::uint64_t account, const std::string& itemId, const std::wstring& title,
                            bool wanted, const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    embyPlayedAsking_.erase(itemId);
    if (!response.ok) {
        if (response.status == 401) {
            embySessionExpired();
            return;
        }
        appendDiagnostic("Emby: could not mark item " + itemId + (wanted ? " played: " : " unplayed: ") +
                         response.error);
        showNotice(L"Emby: the played mark was not changed (" + utf8ToWideText(response.error) + L")");
        return;
    }
    // The reply is the item's user data as the server now holds it; a
    // server that says nothing is taken to have done what it was asked.
    const bool played = emby::parsePlayedReply(response.body).value_or(wanted);
    embyApplyPlayed(itemId, played);
    embyListsChanged();
    appendDiagnostic("Emby: item " + itemId + (played ? " is marked played" : " is marked unplayed"));
    if (played != wanted) showNotice(L"Emby did not change the played mark: " + title);
    else showNotice((played ? L"\x2713 Marked played: " : L"Marked unplayed: ") + title);
    // What stands above or under it -- a series' count of new episodes, a
    // season's episodes -- and a list of the unplayed alone are the
    // server's to say: the list shown is asked again in place.
    embyWantRefresh();
    // A search is not, being several requests merged: its titles' marks are,
    // and with them the plays and the date it may show each by.
    if (!embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Search) embyAskHeldTitles();
}

void App::embyApplyPlayed(const std::string& itemId, bool played) {
    // And a list of the unplayed alone, what was marked played.
    embyDropNarrowedKeptLists(itemId, &EmbyKeptList::narrowsPlayed);
    embyForEachHeldCopy([&](std::vector<emby::Item>& items, int*) { emby::applyPlayedMark(items, itemId, played); },
                        [&](EmbyDetails& details) {
        std::vector<emby::Item> own{details.item};
        emby::applyPlayedMark(own, itemId, played);
        details.item = std::move(own.front());
        emby::applyPlayedMark(details.sourceItems, itemId, played);
        emby::applyPlayedMark(details.seasons, itemId, played);
        emby::applyPlayedMark(details.episodes, itemId, played);
        for (auto& list : details.lists) emby::applyPlayedMark(list, itemId, played);
    });
    for (auto& slot : embyPanes_) {
        if (slot) emby::applyPlayedMark(slot->queue.items, itemId, played);
    }
    if (embyPendingPlay_) emby::applyPlayedMark(embyPendingPlay_->queue.items, itemId, played);
}

// ---------------------------------------------------------------------------
// Continue watching

void App::embyHideFromResume(const std::string& itemId, const std::wstring& title) {
    const auto session = emby_.session();
    if (!session.signedIn() || itemId.empty()) return;
    // As a favorite: one change per item out at a time.
    if (!embyHideAsking_.insert(itemId).second) {
        showNotice(L"Emby is still saving the last change to Continue watching");
        return;
    }
    emby_.request("POST", emby::hideFromResumePath(session.userId, itemId), "",
                  [this, account = embyAccountSerial_, itemId, title](const EmbyClient::Response& response) {
        embyHideFromResumeArrived(account, itemId, title, response);
    });
}

void App::embyHideFromResumeArrived(std::uint64_t account, const std::string& itemId, const std::wstring& title,
                                    const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    embyHideAsking_.erase(itemId);
    if (!response.ok) {
        if (response.status == 401) {
            embySessionExpired();
            return;
        }
        appendDiagnostic("Emby: could not take item " + itemId + " off Continue watching: " + response.error);
        showNotice(L"Emby: Continue watching was not changed (" + utf8ToWideText(response.error) + L")");
        return;
    }
    // Off that shelf and the page of all of it, and the press with it where
    // it was pressed.
    const std::string pressed = embyPressedItem();
    const auto hidden = [&](const emby::Item& item) { return item.id == itemId; };
    std::erase_if(embyResume_, hidden);
    const bool listed = !embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Resume;
    if (listed) {
        const auto gone = static_cast<int>(std::erase_if(embyItems_, hidden));
        embyTotal_ = std::max(static_cast<int>(embyItems_.size()), embyTotal_ - gone);
        embyListReply_.reset();
        embyExternalList_.reset();
    }
    embyKeepPressOn(pressed);
    // Under another page, Back asks for it again.
    const auto outOfDate = [](EmbyPage& page) {
        if (page.kind == EmbyPage::Kind::Resume) page.kept.reset();
    };
    for (auto& page : embyPages_) outOfDate(page);
    if (fullEmby_ && fullEmbyReturn_.account == embyAccountSerial_) {
        for (auto& page : fullEmbyReturn_.pages) outOfDate(page);
    }
    appendDiagnostic("Emby: item " + itemId + " was taken off Continue watching");
    showNotice(L"Removed from Continue watching: " + title);
    // The title the shelf now has room for is the server's to name. Another
    // page does not show the shelf, and Back to the home page asks anyway.
    if (embyPages_.size() <= 1 || listed) embyWantRefresh();
}

std::optional<int> App::embyListedParam(const PanelHit& hit) const {
    if (embyDetails_ || hit.row < 0 || static_cast<std::size_t>(hit.row) >= panelRows_.size()) return std::nullopt;
    const auto& row = panelRows_[static_cast<std::size_t>(hit.row)];
    // A part outside the line's would read as -1, Continue watching's first
    // title.
    if (row.id != SettingId::EmbyItem ||
        (row.kind == PanelRowKind::Tiles &&
         (hit.part < 0 || static_cast<std::size_t>(hit.part) >= row.tileParams.size()))) {
        return std::nullopt;
    }
    return panelRowParam(row, hit.part);
}

bool App::embyOnContinueWatching(const PanelHit& hit) const {
    const auto param = embyListedParam(hit);
    std::size_t index = 0;
    const auto* list = param ? embyParamList(*param, index) : nullptr;
    return list && (list == &embyResume_ ||
                    (!embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Resume));
}

std::optional<emby::Item> App::embyItemAtHit(const PanelHit& hit) const {
    if (!settingsOpen_ || !embyBrowserOpen_ || browserSource_ != BrowserSource::Emby || embyPendingPlay_ ||
        !emby_.session().signedIn()) {
        return std::nullopt;
    }
    if (hit.row < 0 || static_cast<std::size_t>(hit.row) >= panelRows_.size()) return std::nullopt;
    const auto& row = panelRows_[static_cast<std::size_t>(hit.row)];
    if (!row.enabled) return std::nullopt;
    // The home page's libraries are listed as items too; the favorites
    // page would never show one marked.
    const auto offered = [](const emby::Item& item) -> std::optional<emby::Item> {
        if (!emby::listedAmongFavorites(item)) return std::nullopt;
        return item;
    };
    if (row.id == SettingId::EmbyItem) {
        const bool onItem = hit.kind == PanelHitKind::Item || hit.kind == PanelHitKind::Add ||
                            hit.kind == PanelHitKind::Tile || (hit.kind == PanelHitKind::Trailing && panelEntryClosesVideo(row));
        if (!onItem || embyDetails_) return std::nullopt;
        // A tile outside the line's would read as -1, the first resume item.
        if (row.kind == PanelRowKind::Tiles &&
            (hit.part < 0 || static_cast<std::size_t>(hit.part) >= row.tileParams.size())) {
            return std::nullopt;
        }
        // The home page's shelves count down from -1, the list's up from 0,
        // as the rows were built.
        const emby::Item* item = embyParamItem(panelRowParam(row, hit.part));
        return item ? offered(*item) : std::nullopt;
    }
    if (!embyDetails_) return std::nullopt;
    if (const int episode = embyDetailEpisodeAtHit(hit); episode >= 0) {
        return offered(embyDetails_->episodes[static_cast<std::size_t>(episode)]);
    }
    if (hit.kind == PanelHitKind::Button && row.id == SettingId::EmbyDetailAction) return offered(embyDetails_->item);
    return std::nullopt;
}

int App::embyDetailEpisodeAtHit(const PanelHit& hit) const {
    if (!embyDetails_ || (hit.kind != PanelHitKind::Tile && hit.kind != PanelHitKind::Add)) return -1;
    if (hit.row < 0 || static_cast<std::size_t>(hit.row) >= panelRows_.size()) return -1;
    const auto& row = panelRows_[static_cast<std::size_t>(hit.row)];
    if (row.id != SettingId::EmbyDetailEpisode) return -1;
    const int index = panelRowParam(row, hit.part);
    return index >= 0 && static_cast<std::size_t>(index) < embyDetails_->episodes.size() ? index : -1;
}

std::optional<emby::Item> App::embyItemAt(POINT local) const {
    PanelHit hit = panelHitAt(local);
    // An information page's title answers anywhere on its row -- the
    // poster, the synopsis -- not only on its buttons, which are all the hit
    // test names. An episode is its tile, which the hit test names itself.
    const float x = static_cast<float>(local.x);
    const float y = static_cast<float>(local.y);
    if (hit.kind == PanelHitKind::Sheet && embyDetails_ && panelLayout_.content.contains(x, y)) {
        for (std::size_t i = 0; i < panelLayout_.rows.size() && i < panelRows_.size(); ++i) {
            if (!panelLayout_.rows[i].row.contains(x, y)) continue;
            if (panelRows_[i].id == SettingId::EmbyDetailAction) {
                hit = {PanelHitKind::Button, static_cast<int>(i), -1};
            }
            break;
        }
    }
    return embyItemAtHit(hit);
}

void App::showEmbyItemMenu(POINT local) {
    // A copy: the lists can be replaced by a reply while the menu is up.
    const auto item = embyItemAt(local);
    if (!item || item->id.empty()) return;
    const auto account = embyAccountSerial_;
    PanelMenu menu;
    // An information page's episode from its beginning, which its tile has
    // no button for: the tile itself resumes, its Add adds and resumes.
    const int episode = emby::isPlayableVideo(*item) ? embyDetailEpisodeAtHit(panelHitAt(local)) : -1;
    if (episode >= 0) {
        menu.option(CmdEmbyPlayFromBeginning,
                    L"Play from beginning \x2192 V" + std::to_wstring(positionForPane(embyPlaybackTarget()) + 1))
            .option(CmdEmbyAddFromBeginning, L"Add from beginning")
            .separator();
    }
    menu.option(CmdEmbyFavorite, item->favorite ? L"Remove from favorites" : L"Add to favorites");
    menu.items.back().enabled = !embyFavoriteAsking_.contains(item->id);
    if (emby::takesPlayedMark(*item)) {
        menu.option(CmdEmbyPlayed, item->played ? L"Mark unplayed" : L"Mark played");
        menu.items.back().enabled = !embyPlayedAsking_.contains(item->id);
    }
    if (embyOnContinueWatching(panelHitAt(local))) {
        menu.option(CmdEmbyHideFromResume, L"Remove from Continue watching");
        menu.items.back().enabled = !embyHideAsking_.contains(item->id);
    }
    std::shared_ptr<std::vector<EmbyPlaylistChoice>> playlists;
    if (emby::takesPlaylist(*item)) playlists = appendEmbyPlaylistMenu(menu);
    const auto entry = embyPlaylistEntryAt(panelHitAt(local));
    if (entry) {
        menu.option(CmdEmbyPlaylistRemove, L"Remove from this playlist");
        menu.items.back().enabled = embyPlaylistEntryCurrent(*entry) && !embyPlaylistAsking_.contains(entry->playlistId);
    }
    // A favorite is never deleted: the entry says so rather than leave.
    if (embyDeleteEnabled_ && emby::deletableType(*item)) {
        menu.separator();
        menu.option(CmdEmbyDelete,
                    item->favorite ? L"Delete from server  (a favorite)" : L"Delete from server\x2026", false, {},
                    !item->favorite && !embyPendingDelete_);
    }
    openPanelMenuAt(std::move(menu), local,
                    [this, account, episode, item = *item, playlists, entry](unsigned command) {
        // What the menu offered, for the account it was offered under.
        if (account != embyAccountSerial_) return;
        if (command == CmdEmbyPlayFromBeginning || command == CmdEmbyAddFromBeginning) {
            // The episode the menu named, where the page still lists it.
            if (!embyDetails_ || !settingsOpen_ || !embyBrowserOpen_ || episode < 0 ||
                static_cast<std::size_t>(episode) >= embyDetails_->episodes.size() ||
                embyDetails_->episodes[static_cast<std::size_t>(episode)].id != item.id) return;
            embyDetailEpisodeAction(episode, command == CmdEmbyAddFromBeginning ? 3 : 1);
            return;
        }
        if (command == CmdEmbyFavorite) {
            embySetFavorite(item.id, utf8ToWideText(emby::displayTitle(item)), !item.favorite);
        }
        if (command == CmdEmbyPlayed) {
            embySetPlayed(item.id, utf8ToWideText(emby::displayTitle(item)), !item.played);
        }
        if (command == CmdEmbyHideFromResume) {
            embyHideFromResume(item.id, utf8ToWideText(emby::displayTitle(item)));
        }
        if (command == CmdEmbyNewPlaylist) embyBeginNewPlaylist(item.id, utf8ToWideText(emby::displayTitle(item)));
        // The account can have more than the menu lists, and the commands
        // after the last are other lines'.
        if (playlists && command >= CmdEmbyPlaylistFirst && command <= CmdEmbyPlaylistLast &&
            command - CmdEmbyPlaylistFirst < playlists->size()) {
            const auto& chosen = (*playlists)[command - CmdEmbyPlaylistFirst];
            embyAddToPlaylist({chosen.id, chosen.name, item.id, utf8ToWideText(emby::displayTitle(item)), {}});
        }
        if (command == CmdEmbyPlaylistRemove && entry) embyRemoveFromPlaylist(*entry);
        if (command == CmdEmbyDelete) embyAskDelete(item);
    });
}

void App::embyActivateItem(int param) {
    if (embyLoading_ && !embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Search) return;
    const emby::Item* pointer = embyParamItem(param);
    if (!pointer) return;
    // A copy: the lists are replaced by the request the choice starts.
    const emby::Item entry = *pointer;
    if (embyTryOpenDetails(entry, param)) return;
    if (emby::isPlayableVideo(entry) || emby::isPhoto(entry)) {
        // The list it was chosen from, as shown, is what Page Up/Down walk:
        // a playlist, a search's results or a sorted folder, not the
        // server's order.
        std::size_t index = 0;
        std::string page;
        std::vector<emby::Item> narrowed;
        const auto* list = embyListAsShown(embyParamList(param, index, &page), index, narrowed);
        if (!list) return;
        embyRequestPlay(entry, emby::takeQueue(*list, static_cast<int>(index), page), false, false, param);
        return;
    }
    EmbyPage page;
    page.id = entry.id;
    page.title = emby::displayTitle(entry);
    page.itemType = entry.type;
    if (emby::isPlaylist(entry)) {
        page.kind = EmbyPage::Kind::Playlist;
    } else if (entry.type == "Series") {
        page.kind = EmbyPage::Kind::Series;
    } else if (entry.type == "Season") {
        page.kind = EmbyPage::Kind::Season;
        page.seriesId = entry.seriesId.empty() ? entry.parentId : entry.seriesId;
        if (page.seriesId.empty() && !embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Series) {
            page.seriesId = embyPages_.back().id;
        }
    } else if (entry.type == "CollectionFolder" || entry.type == "UserView") {
        page.kind = EmbyPage::Kind::Library;
        page.collectionType = entry.collectionType;
    } else if (emby::isBrowsable(entry)) {
        page.kind = EmbyPage::Kind::Folder;
    } else {
        return;
    }
    embyPushPage(std::move(page));
}

}  // namespace quaddeck
