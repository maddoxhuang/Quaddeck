// App: Emby. The sign-in and its file, progress reports back to the server,
// the per-frame Emby tick, the subtitle streams the server hands over (the
// rest of subtitles is AppSubtitles.cpp), and the audio-track choice that
// applies to any pane, Emby or local. The library browser is
// AppEmbyBrowser.cpp, playing an item into a pane AppEmbyPlayback.cpp and the
// Movie/Series pages AppEmbyDetails.cpp.
//
// Every reply from the server arrives through EmbyClient::pump() on the
// window thread, inside tick(). Handlers carry a serial and do nothing when
// the browser has moved on or the pane has been reused since they were
// queued; that is the whole concurrency story.

#include "App.hpp"
#include "AppInternal.hpp"
#include "Diagnostics.hpp"
#include "FilePersistence.hpp"
#include "TextEncoding.hpp"

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <locale>
#include <set>
#include <sstream>
#include <string_view>
#include <thread>

namespace quaddeck {

using namespace app_internal;

namespace {

constexpr auto kEmbyProgressInterval = std::chrono::seconds(10);

}  // namespace

// ---------------------------------------------------------------------------
// Sign-in and its file

std::filesystem::path App::embyAuthPath() const {
    const auto settings = settingsPath();
    if (settings.empty()) return {};
    return settings.parent_path() / L"emby.qauth";
}

std::optional<emby::StoredAuth> App::embyStoredAuth() const {
    const auto path = embyAuthPath();
    std::wstring text;
    if (path.empty() || !readUtf8File(path, text)) return std::nullopt;
    std::wistringstream input(text);
    input.imbue(std::locale::classic());
    emby::StoredAuth stored;
    if (!emby::readStoredAuth(input, stored)) {
        appendDiagnostic("Emby: the sign-in file could not be read");
        return std::nullopt;
    }
    return stored;
}

void App::embyLoadAuth() {
    const auto file = embyStoredAuth();
    if (!file) return;
    const emby::StoredAuth& stored = *file;
    emby::Session session;
    session.serverUrl = stored.serverUrl;
    session.serverId = stored.serverId;
    session.serverName = stored.serverName;
    session.userId = stored.userId;
    session.userName = stored.userName;
    session.deviceId = stored.deviceId.empty() ? EmbyClient::newDeviceId() : stored.deviceId;
    session.token = EmbyClient::unprotectSecret(stored.protectedToken);
    if (!stored.protectedToken.empty() && session.token.empty()) {
        appendDiagnostic("Emby: the stored token could not be unprotected; sign in again");
    }
    embyConfigure(session);
    appendDiagnostic(session.signedIn()
        ? "Emby: signed in as " + session.userName + " on " + session.serverUrl
        : "Emby: server remembered (" + session.serverUrl + "), not signed in");
}

bool App::embySaveAuth() const {
    const auto path = embyAuthPath();
    if (path.empty()) return false;
    const auto& session = emby_.session();
    emby::StoredAuth stored;
    stored.serverUrl = session.serverUrl;
    stored.serverId = session.serverId;
    stored.serverName = session.serverName;
    stored.userId = session.userId;
    stored.userName = session.userName;
    stored.deviceId = session.deviceId;
    stored.protectedToken = EmbyClient::protectSecret(session.token);
    if (!session.token.empty() && stored.protectedToken.empty()) {
        appendDiagnostic("Emby: Windows could not protect the token; this sign-in will not be remembered");
        return false;
    }
    std::error_code code;
    std::filesystem::create_directories(path.parent_path(), code);
    if (!writeUtf8FileAtomically(path, [&](std::wostream& output) {
            return emby::writeStoredAuth(output, stored);
        })) {
        appendDiagnostic("Emby: could not save the sign-in file");
        return false;
    }
    return true;
}

std::wstring App::embyNotSavedReason() const {
    const DWORD attributes = GetFileAttributesW(embyAuthPath().c_str());
    const bool readOnly = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0;
    return readOnly ? L" (emby.qauth is read-only)" : L"";
}

void App::embyConfigure(const emby::Session& session) {
    const bool changed = session.userId != emby_.session().userId ||
                         session.serverUrl != emby_.session().serverUrl ||
                         session.serverId != emby_.session().serverId ||
                         session.token != emby_.session().token;
    if (changed) {
        embyCancelReplacement();
        // Another account's deletion, confirmed or not, is not this one's;
        // its window goes with it.
        embyDropDelete();
        embyDetachPlayback();
        embyCloseDetails();
        ++embyAccountSerial_;
        ++embyRequestSerial_;
        embyReturnPlace_.reset();
        embyListDropped_ = {};
        embyItemLibraries_.clear();
        embyItemLibraryOrder_.clear();
        embyLibraryLookups_.clear();
        embyLibraryUnknown_.clear();
        // Those out are dropped by the account serial when they come.
        embyPlayingAncestors_.clear();
        embyPlayingAncestorsAsking_.clear();
        // Another account's answers name other videos.
        embySubtitled_.clear();
        embySubtitleAsking_.clear();
        // Those out are dropped by the account serial when they come.
        embySubtitleQuestions_.clear();
        embySubtitleQuestionsOut_ = 0;
        embyExternal_.clear();
        embyExternalAsked_.clear();
        embyExternalOut_.clear();
        embyExternalFailures_ = 0;
        embyExternalList_.reset();
        // So is a shape question; the shapes go with the pictures below.
        embyShapeQuestionOut_ = false;
        // A favorite change still out was the old account's; its answer is
        // dropped by the account serial.
        embyFavoriteAsking_.clear();
        embyPlayedAsking_.clear();
        embyHideAsking_.clear();
        // The playlists were the old account's, and so is a new one named.
        embyPlaylistAsking_.clear();
        embyPlaylists_.clear();
        embyPlaylistsLoaded_ = embyPlaylistsWhole_ = embyPlaylistsAsking_ = false;
        embyPlaylistsAskedTick_ = 0;
        embyPlaylistMenuWaiting_.reset();
        embyNewPlaylist_.reset();
        embyPlaylistUnanswered_.reset();
        embyPlaylistDoubted_.reset();
    }
    emby_.configure(session);
    embyImages_.setAccept("image/*");
    embyImages_.configure(session);
    embySubtitles_.setBodyLimit(kSubtitleByteLimit);
    embySubtitles_.configure(session);
    if (changed) {
        // Another account or server: its pictures are not this one's.
        embyImages_.clearPending();
        embyImagesInFlight_.clear();
        thumbnails_.clear();
        // Nor are those on disk: each server has a folder of its own.
        embyDiskReads_.clear();
        embyNotOnDisk_.clear();
        embyOpenImageCache();
    }
}

void App::embyOpenImageCache() {
    const auto& session = emby_.session();
    const auto scope = imagecache::scopeName(session.serverId, session.serverUrl);
    if (embyImageCacheRoot_.empty() || !session.signedIn() || scope.empty()) {
        embyImageCache_.close();
        return;
    }
    embyImageCache_.open(embyImageCacheRoot_, scope,
                         [this, account = embyAccountSerial_](const ImageDiskCache::Shapes& shapes) {
        if (account != embyAccountSerial_) return;
        for (const auto& [itemId, shape] : shapes) thumbnails_.rememberVideoShape(itemId, shape);
    });
}

void App::embyMeasureImageCache() {
    if (embyImageCacheRoot_.empty() || embyImageCacheMeasuring_ || embyImageCacheClearing_) return;
    embyImageCacheMeasuring_ = true;
    embyImageCache_.measure(embyImageCacheRoot_, [this](const ImageDiskCache::Usage& usage) {
        embyImageCacheMeasuring_ = false;
        // A clear asked for since says what is left itself.
        if (!embyImageCacheClearing_) embyImageCacheUsage_ = usage;
    });
}

std::wstring App::embyImageCacheNote() const {
    const std::wstring what = L"Posters, thumbnails and backdrops kept between runs";
    if (embyImageCacheClearing_) return what + L": clearing\x2026";
    if (!embyImageCacheUsage_) return what + L".";
    if (embyImageCacheUsage_->pictures == 0) return what + L": none now.";
    return what + L": " + formatFileSize(embyImageCacheUsage_->bytes) + L" in " +
           std::to_wstring(embyImageCacheUsage_->pictures) +
           (embyImageCacheUsage_->pictures == 1 ? L" picture." : L" pictures.");
}

void App::embyClearImageCache() {
    if (embyImageCacheRoot_.empty() || embyImageCacheClearing_) return;
    embyImageCacheClearing_ = true;
    // The pictures in memory stay shown; from here each is looked for on
    // disk again when memory lets it go, found gone, and asked of the server.
    embyImageCache_.clear(embyImageCacheRoot_, [this](const ImageDiskCache::Usage& left) {
        embyImageCacheClearing_ = false;
        embyImageCacheUsage_ = left;
        showNotice(left.pictures == 0 ? L"Emby pictures cleared from disk"
                                      : L"Some Emby pictures could not be removed from disk");
    });
}

// Who is signed in and where: the account's name, then the server's -- its address where it gave
// no name.
std::wstring App::embyAccountText() const {
    const auto& session = emby_.session();
    const std::wstring user = utf8ToWideText(session.userName);
    const std::wstring server = utf8ToWideText(session.serverName.empty() ? session.serverUrl : session.serverName);
    return user.empty() || server.empty() ? user + server : user + L" \x00B7 " + server;
}

std::wstring App::embyTitleNote() const {
    if (!emby_.session().signedIn() || embyPendingPlay_) return {};
    // Across the window the home page's own key says it.
    if (!sheetDocked() && !embyDetails_ && embyPages_.size() <= 1) return {};
    return embyAccountText();
}

bool App::embySignInPage() const {
    return embyBrowserOpen_ && browserSource_ == BrowserSource::Emby && !emby_.session().signedIn();
}

bool App::embySignInShown() const { return settingsOpen_ && embySignInPage(); }

void App::embyOpenSignIn() {
    if (settingsOpen_) rememberSheetScroll();
    openSheet();
    embyBrowserOpen_ = true;
    browserSource_ = BrowserSource::Emby;
    restoreSheetScroll();
    // The boxes start from the account last used; what was typed in them
    // since stays.
    const auto seed = [](TextFieldState& field, const std::string& value) {
        if (!field.text.empty()) return;
        field.text = utf8ToWideText(value);
        field.caret = field.anchor = field.text.size();
    };
    seed(embySignInForm_.server, emby_.session().serverUrl);
    seed(embySignInForm_.user, emby_.session().userName);
    // The first box still empty takes the typing; with all three filled,
    // the password, which is the one not remembered.
    focusField(embySignInForm_.server.text.empty() ? TextFieldId::EmbyServer
               : embySignInForm_.user.text.empty() ? TextFieldId::EmbyUser : TextFieldId::EmbyPassword, false);
}

PanelRow App::embySignInRow(TextFieldId id) const {
    PanelRow row;
    row.kind = PanelRowKind::TextField;
    row.id = SettingId::EmbySignInField;
    switch (id) {
    case TextFieldId::EmbyServer:
        row.param = 0;
        row.label = L"Server";
        // An example's shape, not anyone's address.
        row.field.placeholder = L"http://server:8096";
        break;
    case TextFieldId::EmbyUser:
        row.param = 1;
        row.label = L"User name";
        break;
    default:
        row.param = 2;
        row.label = L"Password";
        break;
    }
    // Held as they were sent while the server answers.
    row.enabled = !embyLoading_;
    fieldDecorate(row, id);
    return row;
}

void App::embySubmitSignIn() {
    if (emby_.session().signedIn() || embyLoading_) return;
    const std::wstring server = textFieldTrimmed(embySignInForm_.server.text);
    const std::wstring user = textFieldTrimmed(embySignInForm_.user.text);
    if (server.empty()) {
        embySignInFailed(L"Enter the server's address, as http://server:8096.", TextFieldId::EmbyServer);
        return;
    }
    if (user.empty()) {
        embySignInFailed(L"Enter the user name.", TextFieldId::EmbyUser);
        return;
    }
    blurField();
    embySignIn(wideToUtf8Text(server), wideToUtf8Text(user), wideToUtf8Text(embySignInForm_.password.text));
}

void App::embySignInFailed(std::wstring note, TextFieldId field) {
    embyLoading_ = false;
    embyNote_ = std::move(note);
    embyNoteError_ = false;
    // On the sheet, the page puts the typing where the fault most likely
    // is; closed meanwhile, it says so when it opens again.
    if (embySignInShown()) focusField(field, true);
}

void App::embySignIn(const std::string& serverUrl, const std::string& userName, const std::string& password) {
    emby::Session session = emby_.session();
    session.serverUrl = emby::normalizeServerUrl(serverUrl);
    session.token.clear();
    session.userId.clear();
    session.userName = userName;
    if (session.deviceId.empty()) session.deviceId = EmbyClient::newDeviceId();
    if (session.serverUrl.empty()) {
        embySignInFailed(L"Enter the server's address, as http://server:8096.", TextFieldId::EmbyServer);
        return;
    }
    embyConfigure(session);
    embyPages_.clear();
    embyItems_.clear();
    embyResume_.clear();
    embyShelves_.clear();
    embyFilterOptions_.clear();
    embyLatestAskedTick_ = 0;
    embyViews_.clear();
    embyNote_ = L"Connecting to " + utf8ToWideText(session.serverUrl) + L"\x2026";
    embyNoteError_ = false;
    embyLoading_ = true;
    if (settingsOpen_) rememberSheetScroll();
    openSheet();
    embyBrowserOpen_ = true;
    browserSource_ = BrowserSource::Emby;
    settingsScroll_ = 0.0F;
    const std::uint64_t serial = ++embyRequestSerial_;
    emby_.request("GET", emby::publicInfoPath(), "", [this, serial, userName, password](const EmbyClient::Response& response) {
        embyServerInfoArrived(serial, userName, password, response);
    });
}

void App::embyServerInfoArrived(std::uint64_t serial, const std::string& userName,
                              const std::string& password, const EmbyClient::Response& response) {
    if (serial != embyRequestSerial_) return;
    // A failure leaves the sign-in page up, saying why.
    if (!response.ok) {
        embySignInFailed(L"Cannot reach the server: " + utf8ToWideText(response.error), TextFieldId::EmbyServer);
        showNotice(L"Emby: cannot reach the server");
        return;
    }
    const auto info = emby::parseServerInfo(response.body);
    if (!info) {
        embySignInFailed(L"That address does not answer like an Emby server.", TextFieldId::EmbyServer);
        showNotice(L"Emby: not an Emby server");
        return;
    }
    auto session = emby_.session();
    session.serverId = info->id;
    session.serverName = info->name;
    embyConfigure(session);
    const auto authenticationSerial = embyRequestSerial_;
    appendDiagnostic("Emby: server " + info->name + " version " + info->version);
    emby_.request("POST", emby::authenticatePath(), emby::authenticateBody(userName, password),
                  [this, authenticationSerial](const EmbyClient::Response& reply) {
        embyAuthenticationArrived(authenticationSerial, reply);
    });
}

void App::embyAuthenticationArrived(std::uint64_t serial, const EmbyClient::Response& response) {
    if (serial != embyRequestSerial_) return;
    embyLoading_ = false;
    if (!response.ok) {
        embySignInFailed(response.status == 401 ? L"Wrong user name or password."
                                                : L"Sign-in failed: " + utf8ToWideText(response.error),
                         TextFieldId::EmbyPassword);
        showNotice(L"Emby: sign-in failed");
        return;
    }
    const auto auth = emby::parseAuthentication(response.body);
    if (!auth) {
        embySignInFailed(L"The server's sign-in reply could not be read.", TextFieldId::EmbyServer);
        return;
    }
    auto session = emby_.session();
    session.token = auth->token;
    session.userId = auth->userId;
    if (!auth->userName.empty()) session.userName = auth->userName;
    if (!auth->serverId.empty()) session.serverId = auth->serverId;
    embyConfigure(session);
    const bool saved = embySaveAuth();
    embyNote_.clear();
    embyNoteError_ = false;
    // The password is not kept once it has done its work.
    embySignInForm_.password = TextFieldState{};
    appendDiagnostic("Emby: signed in as " + session.userName + " on " + session.serverUrl);
    const auto signedIn = L"Emby: signed in as " + utf8ToWideText(session.userName);
    if (saved) showNotice(signedIn);
    else showNotice(signedIn + L", but this could not be saved: the next start will not know it" + embyNotSavedReason(), 6000);
    embyGoHome();
}

void App::embySignOut() {
    const bool saved = embyForgetAccount(true);
    embyNote_.clear();
    embyNoteError_ = false;
    appendDiagnostic("Emby: signed out");
    // One left in a file that takes nothing is said. What the next start gets
    // with it is the server's word: it was told to end it. A file with none
    // is as good as written.
    const auto left = saved ? std::nullopt : embyStoredAuth();
    if (left && !left->protectedToken.empty()) {
        showNotice(L"Emby: signed out, but the old sign-in is still saved" + embyNotSavedReason(), 6000);
    } else {
        showNotice(L"Emby: signed out");
    }
}

void App::embySessionExpired() {
    embyForgetAccount(false);
    embyNote_ = L"The Emby sign-in has expired. Sign in again.";
    embyNoteError_ = false;
    appendDiagnostic("Emby: the server refused the token; signed out");
    showNotice(L"Emby sign-in expired");
}

bool App::embyForgetAccount(bool logOut) {
    // Whatever plays from this account stops under it; nothing queued for
    // it may run under the next one.
    embyDetachPlayback();
    auto session = emby_.session();
    if (logOut && session.signedIn()) emby_.request("POST", emby::logoutPath(), "", {});
    session.token.clear();
    session.userId.clear();
    embyConfigure(session);
    const bool saved = embySaveAuth();
    // Explorer's chooser goes first, so the face it covered decides below,
    // and its file waits for the panes this account's videos just freed.
    localWithdrawExternalChooser();
    // The sheet showing the browser closes: there is no settings face
    // behind it to fall back on any more.
    if (settingsOpen_ && embyBrowserOpen_) closeSettingsPanel();
    embyPages_.clear();
    embyItems_.clear();
    embyResume_.clear();
    embyShelves_.clear();
    embyFilterOptions_.clear();
    embyLatestAskedTick_ = 0;
    embyViews_.clear();
    embyLoading_ = false;
    embyLoadingMore_ = false;
    return saved;
}

void App::embyDetachPlayback() {
    for (std::size_t pane = 0; pane < embyPanes_.size(); ++pane) {
        if (!embyPanes_[pane]) continue;
        // Enqueue Stopped with the old client's captured credentials before
        // configure changes accounts. Local panes keep playing untouched.
        closePane(pane);
    }
    ++embyRequestSerial_;
}

std::optional<std::size_t> App::embyPaneWithSerial(std::uint64_t serial) const {
    if (serial == 0) return std::nullopt;
    for (std::size_t pane = 0; pane < embyPanes_.size(); ++pane) {
        if (embyPanes_[pane] && embyPanes_[pane]->serial == serial && embyPaneAccountMatches(pane)) return pane;
    }
    return std::nullopt;
}

bool App::paneOpening(std::size_t pane) const {
    if (pane >= sources_.size()) return false;
    const auto& source = sources_[pane];
    if (source) return !source->ready() && source->error().empty();
    return embyPanes_[pane].has_value() && embyPanes_[pane]->resolving;
}

void App::resetPaneMediaState(std::size_t pane, bool sameMedia) {
    if (pane >= sources_.size()) return;
    embyClearPane(pane);
    localPanes_[pane].reset();
    subtitles_[pane].reset();
    // The player's own subtitle choice is made again for the new source; a
    // kept one of the viewer's is given to it by the caller. Kept, the
    // player's would read as already made: an Emby reply would ask nothing
    // of the server, and the pane would show no lines.
    if (!sameMedia || !subtitleChosenByViewer_[pane]) subtitleSelection_[pane] = {};
    if (!sameMedia) {
        subtitleFiles_[pane].clear();
        subtitleFilesFailed_[pane].clear();
        subtitleChosenByViewer_[pane] = false;
        subtitleDelay_[pane] = 0.0;
        audioDelays_[pane] = 0.0;
        audioTrackChoices_[pane] = -1;
    }
    subtitleCycleAnchor_[pane] = {};
    skipBackSubtitles_[pane] = {};
    subtitleEmbeddedPending_[pane] = false;
    // New media retires the serial. The same video opened again keeps it;
    // its libass is made again all the same, as it counts the events of the
    // source it was fed by.
    if (!sameMedia || subtitleSerial_[pane] == 0) subtitleSerial_[pane] = ++subtitleSerialCounter_;
    assPanes_[pane] = {};
    picturePanes_[pane] = {};
}

void App::embyFailure(const EmbyClient::Response& response) {
    if (response.status == 401) {
        embySessionExpired();
        return;
    }
    embyNote_ = L"Emby: " + utf8ToWideText(response.error);
    embyNoteError_ = true;
    appendDiagnostic("Emby: request failed: " + response.error);
}

// ---------------------------------------------------------------------------
// Reports

emby::TrackChoice App::embyTracksToReport(std::size_t pane) const {
    const auto& state = *embyPanes_[pane];
    auto viewer = state.viewerTracks;
    // A track the source gave up, or the sound's language took the place
    // of, is not the one playing.
    if (viewer.audio && sources_[pane] && sources_[pane]->requestedAudioTrack() != *viewer.audio) viewer.audio.reset();
    return emby::reportedTracks(state.namedTracks, viewer, state.streams);
}

void App::embyRenumberChoices(std::size_t pane, const std::vector<emby::MediaStream>& before,
                              const std::vector<emby::MediaStream>& after) {
    auto& state = *embyPanes_[pane];
    state.viewerTracks = emby::renumberedTracks(state.viewerTracks, before, after);
    state.subtitlesRefused.clear();
    // The one chosen or, with none, the one a step back borrowed.
    const bool chosen = subtitleSelection_[pane].kind != SubtitleKind::None;
    auto& selection = chosen ? subtitleSelection_[pane] : skipBackSubtitles_[pane].borrowed;
    if (selection.kind != SubtitleKind::EmbyStream) return;
    const auto now = emby::renumberedTracks({std::nullopt, selection.stream}, before, after).subtitle;
    if (now == selection.stream) return;
    if (now) {
        // Its text still on its way is asked for by the new number; the
        // answer to the old one no longer finds it.
        const bool waiting = !subtitles_[pane] && state.subtitleStream == selection.stream && !state.subtitleFailed;
        if (state.subtitleStream == selection.stream) state.subtitleStream = *now;
        selection.stream = *now;
        if (waiting) embyLoadSubtitle(pane, *now);
        return;
    }
    selection = {};
    if (chosen) subtitleChosenByViewer_[pane] = false;
    state.subtitleStream = -1;
    subtitles_[pane].reset();
}

std::optional<emby::Report> App::embyReportForPane(std::size_t pane) const {
    if (!embyPaneAccountMatches(pane)) return std::nullopt;
    const auto& state = *embyPanes_[pane];
    if (state.mediaSourceId.empty() || state.photo) return std::nullopt;
    // Defensive uniqueness for old session files / direct locator callers.
    if (embyPlayingPane(state.itemId) != static_cast<int>(pane)) return std::nullopt;
    emby::Report report;
    report.itemId = state.itemId;
    report.mediaSourceId = state.mediaSourceId;
    report.playSessionId = state.playSessionId;
    report.positionTicks = emby::ticksFromSeconds(currentSourceTime(pane));
    report.paused = !clock_.isPlaying() || sourcePaused_[pane];
    report.tracks = embyTracksToReport(pane);
    return report;
}

void App::embyReport(std::size_t pane, const char* kind, const std::string& eventName) {
    auto prepared = embyReportForPane(pane);
    if (!prepared) return;
    auto& state = *embyPanes_[pane];
    const std::string_view what(kind);
    const bool stopped = what == "stopped";
    if (stopped && !state.started) return;
    auto& report = *prepared;
    report.eventName = eventName;
    const std::string path = stopped ? emby::stoppedPath()
                           : what == "playing" ? emby::playingPath() : emby::progressPath();
    EmbyClient::Handler answered;
    if (what == "progress") {
        state.toldTracks = report.tracks;
        if (state.heldTracks != report.tracks) state.heldTracks.reset();
        // Only the last one's answer says what the server is left with.
        answered = [this, serial = state.serial, sent = ++state.progressSent,
                    tracks = report.tracks](const EmbyClient::Response& response) {
            const auto found = embyPaneWithSerial(serial);
            if (!response.ok || !found || embyPanes_[*found]->progressSent != sent) return;
            embyPanes_[*found]->heldTracks = tracks;
        };
    }
    emby_.request("POST", path, emby::reportBody(report), std::move(answered));
    state.lastReport = std::chrono::steady_clock::now();
    state.lastPaused = report.paused;
    if (what == "playing") state.started = true;
    if (stopped) state.started = false;
    // What the list says of this video -- how far it was watched, when it
    // was last played -- has just changed on the server. The request goes
    // out behind the report, on the same queue.
    if (stopped || what == "playing") {
        embyListsChanged();
        embyWantRefresh(250);
    }
}

void App::embyReportStoppedAtExit() {
    // Subtitle questions, a page, a refresh: no answer is read after this,
    // and the reports must not wait behind them for the drain to run out.
    emby_.clearPending();
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        // The tracks the server is not known to have, back to its own ones
        // too: what told them may have been among the requests dropped, or
        // not been made yet, and a server keeps what a Progress says, not a
        // Stopped.
        if (pane < embyPanes_.size() && embyPanes_[pane] && embyPanes_[pane]->started) {
            const auto& state = *embyPanes_[pane];
            const auto tracks = embyTracksToReport(pane);
            if (state.heldTracks != tracks) {
                const auto before = state.heldTracks.value_or(state.namedTracks);
                const bool audio = before == tracks ? state.viewerTracks.audio.has_value() : before.audio != tracks.audio;
                embyReport(pane, "progress", audio ? "AudioTrackChange" : "SubtitleTrackChange");
            }
        }
        embyReport(pane, "stopped");
    }
}

void App::embyTick() {
    emby_.pump();
    // The pictures' replies too; without this pump no thumbnail ever lands.
    embyImages_.pump();
    embyImageCache_.pump();
    embySubtitles_.pump();
    localThumbnails_.pump();
    embyRefreshWhenDue(GetTickCount64());
    fieldsWhenDue(GetTickCount64());
    const auto now = std::chrono::steady_clock::now();
    for (std::size_t pane = 0; pane < embyPanes_.size(); ++pane) {
        auto& slot = embyPanes_[pane];
        if (!slot || slot->endHandled || !embyPaneAccountMatches(pane) || slot->mediaSourceId.empty() ||
            slot->photo || !sources_[pane] || !sources_[pane]->ready()) {
            continue;
        }
        const bool paused = !clock_.isPlaying() || sourcePaused_[pane];
        if (!slot->started) {
            embyReport(pane, "playing");
            continue;
        }
        if (paused != slot->lastPaused) {
            embyReport(pane, "progress", paused ? "Pause" : "Unpause");
            continue;
        }
        if (const auto tracks = embyTracksToReport(pane); tracks != slot->toldTracks) {
            embyReport(pane, "progress", emby::trackChangeEvent(slot->toldTracks, tracks));
            continue;
        }
        if (now - slot->lastReport >= kEmbyProgressInterval) embyReport(pane, "progress", "TimeUpdate");
    }
}

void App::embyClearPane(std::size_t pane) {
    if (pane < embyPanes_.size()) embyPanes_[pane].reset();
}

// ---------------------------------------------------------------------------
// An Emby item's subtitle streams, and audio tracks

void App::embyLoadSubtitle(std::size_t pane, int streamIndex, bool converted) {
    if (pane >= embyPanes_.size() || !embyPanes_[pane]) return;
    auto& state = *embyPanes_[pane];
    state.subtitleStream = streamIndex;
    state.subtitleFailed.reset();
    subtitles_[pane].reset();
    if (streamIndex < 0 || state.mediaSourceId.empty()) return;
    // An ASS stream is asked for as it is: the server's conversion to SRT
    // keeps a line's words but only some of where its script put it, and
    // leaves a shape's outline behind as if it were speech. Anything else,
    // and an ASS stream the server would not hand over so, comes as SRT.
    bool ass = false;
    for (const auto& stream : state.streams) {
        if (stream.index == streamIndex && !converted) ass = emby::isAssSubtitleCodec(stream.codec);
    }
    const std::uint64_t serial = state.serial;
    // On its own client: the server may take half a minute to pull a stream
    // out of a file the first time it is asked, and a click in the browser
    // or a progress report must not wait behind that.
    embySubtitles_.request("GET", emby::subtitlePath(state.itemId, state.mediaSourceId, streamIndex, ass ? "ass" : "srt"), "",
                  [this, serial, streamIndex, ass](EmbyClient::Response& response) {
        embySubtitleArrived(serial, streamIndex, ass, response);
    });
}

std::optional<std::size_t> App::embySubtitleWanted(std::uint64_t serial, int streamIndex) const {
    const auto found = embyPaneWithSerial(serial);
    if (!found || embyPanes_[*found]->subtitleStream != streamIndex) return std::nullopt;
    const SubtitleSelection asked{SubtitleKind::EmbyStream, streamIndex, {}};
    if (!(drawnSubtitle(*found) == asked)) return std::nullopt;
    return found;
}

void App::embySubtitleArrived(std::uint64_t serial, int streamIndex, bool ass, EmbyClient::Response& response) {
    const auto found = embySubtitleWanted(serial, streamIndex);
    if (!found) return;
    if (response.status == 401) {
        if (subtitleSelection_[*found].kind == SubtitleKind::None) skipBackSubtitles_[*found] = {};
        else embyPanes_[*found]->subtitleFailed = SubtitleRead::Unreadable;
        embySessionExpired();
        return;
    }
    if (!response.ok) {
        // The client stops a reply at the size a subtitle file may be.
        embySubtitleRead(*found, streamIndex, ass,
                         response.tooLarge ? SubtitleReadResult{SubtitleRead::TooLarge, nullptr}
                                           : SubtitleReadResult{SubtitleRead::Unreadable, nullptr},
                         response.error, response.status != 0);
        return;
    }
    // Decoded, checked and parsed off this thread, as a file is; what comes
    // back finds the pane again by its serial and is dropped when the
    // stream or the choice changed meanwhile.
    std::thread([queue = mainQueue_, this, serial, streamIndex, ass, body = std::move(response.body)]() mutable {
        auto read = readSubtitleReply(std::move(body), ass);
        queue->post([this, serial, streamIndex, ass, read = std::move(read)]() mutable {
            const auto found = embySubtitleWanted(serial, streamIndex);
            if (found) embySubtitleRead(*found, streamIndex, ass, std::move(read), {});
        });
    }).detach();
}

void App::embySubtitleRead(std::size_t pane, int streamIndex, bool ass, SubtitleReadResult read,
                           const std::string& error, bool answered) {
    if (ass && !read.track) {
        appendDiagnostic("Emby: subtitle stream " + std::to_string(streamIndex) +
                         " did not come as ASS; asking for SRT");
        embyLoadSubtitle(pane, streamIndex, true);
        return;
    }
    if (!read.track) {
        auto& state = *embyPanes_[pane];
        if (subtitleSelection_[pane].kind == SubtitleKind::None) {
            // Borrowed by a step back: nobody chose it, so nothing is said.
            // The next step asks again where the server was not reached, and
            // otherwise takes another.
            if (answered) state.subtitlesRefused[streamIndex] = read.result;
            state.subtitleStream = -1;
            skipBackSubtitles_[pane] = {};
            return;
        }
        state.subtitleFailed = read.result;
        showNotice(read.result == SubtitleRead::TooLarge ? std::wstring(L"The subtitle stream is too large (over 16 MiB)")
                   : read.result == SubtitleRead::Unreadable ? L"Subtitles unavailable: " + utf8ToWideText(error)
                                                             : L"The subtitle stream has no lines");
        return;
    }
    // One refused before reads now, and is lent again.
    embyPanes_[pane]->subtitlesRefused.erase(streamIndex);
    appendDiagnostic("Emby: subtitle stream " + std::to_string(streamIndex) + " loaded as " +
                     (ass ? "ASS, " : "SRT, ") + std::to_string(read.track->cues.size()) + " cues");
    subtitles_[pane] = std::move(read.track);
}

void App::selectAudioTrack(std::size_t pane, int streamIndex, bool byViewer) {
    if (pane >= sources_.size()) return;
    if (!sources_[pane]) {
        // The video is being opened again -- an Emby item asked of the
        // server once more, one waiting for the device -- and an audio menu
        // left open over it was answered: there is no source to switch, so
        // the one it is given starts on the track (startSourceStream).
        if (paths_[pane].empty() || streamIndex < 0) return;
        audioTrackChoices_[pane] = streamIndex;
        if (byViewer && embyPanes_[pane]) embyPanes_[pane]->viewerTracks.audio = streamIndex;
        appendDiagnostic("Audio track requested: stream " + std::to_string(streamIndex) + " pane=" +
                         std::to_string(pane + 1) + ", for the source it opens with");
        showNotice(L"Audio track " + std::to_wstring(streamIndex));
        return;
    }
    sources_[pane]->setAudioTrack(streamIndex);
    audioTrackChoices_[pane] = streamIndex;
    if (byViewer && embyPanes_[pane]) embyPanes_[pane]->viewerTracks.audio = streamIndex;
    std::wstring label = L"Audio track " + std::to_wstring(streamIndex);
    const auto tracks = sources_[pane]->audioTracks();
    for (std::size_t index = 0; index < tracks.size(); ++index) {
        if (tracks[index].streamIndex == streamIndex) label = audioTrackLabel(tracks[index], index);
    }
    appendDiagnostic("Audio track requested: stream " + std::to_string(streamIndex) + " pane=" +
                     std::to_string(pane + 1));
    if (seekBarrier_.active()) {
        // The barrier owns every generation right now; rebuilding it at the
        // same target carries the new track through.
        seekAbsolute(clock_.position());
        showNotice(label);
        return;
    }
    // The worker swaps decoders on its next seek; give it one at the
    // current time, the way an audio-output change does.
    reaimPaneAudio(pane);
    showNotice(label);
}

}  // namespace quaddeck
