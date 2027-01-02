// App: the account's playlists edited from the Emby browser. A video's
// right-click menu adds it to one of them or to a new one, named in a box
// of the sheet; a playlist's own page takes one of its entries out. Before a
// video is added the server is asked whether the playlist holds it already,
// as Emby's own web client does, and then it is not added again. An entry is
// named by its PlaylistItemId, never by its video: a playlist can hold one
// twice. Nothing shows as changed before the server has answered. Replies
// arrive on the window thread through EmbyClient::pump(), as described in
// AppEmby.cpp.

#include "App.hpp"
#include "AppInternal.hpp"
#include "Diagnostics.hpp"
#include "TextEncoding.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace quaddeck {

using namespace app_internal;

static_assert(CmdEmbyPlaylistLast - CmdEmbyPlaylistFirst + 1 == emby::kMaximumPlaylistChoices);

namespace {

// Asked again by a menu opened this long after the last answer: a playlist
// made on another client is listed then.
constexpr unsigned long long kPlaylistsKeptMs = 30'000;

// What is said of a playlist sent without a clear answer where the list
// cannot tell: one of its name is listed, or not all of them are.
std::wstring playlistDoubt(const std::wstring& name, bool listed) {
    return listed ? L"Emby has a playlist named " + name + L", perhaps the new one"
                  : L"Emby has too many playlists to tell whether " + name + L" was created";
}

}  // namespace

// ---------------------------------------------------------------------------
// The menus

PanelMenu App::embyPlaylistLines(const std::vector<EmbyPlaylistChoice>* playlists) const {
    PanelMenu lines;
    lines.option(CmdEmbyNewPlaylist, L"New playlist\x2026", false, {}, !embyNewPlaylist_ || !embyNewPlaylist_->sending);
    lines.separator();
    if (!playlists) {
        lines.option(0, L"Loading\x2026", false, {}, false);
        return lines;
    }
    const auto listed = std::min(playlists->size(), static_cast<std::size_t>(emby::kMaximumPlaylistChoices));
    for (std::size_t i = 0; i < listed; ++i) {
        std::wstring name = (*playlists)[i].name;
        std::replace(name.begin(), name.end(), L'\t', L' ');
        lines.option(CmdEmbyPlaylistFirst + static_cast<unsigned>(i), std::move(name), false, {},
                     !embyPlaylistAsking_.contains((*playlists)[i].id));
    }
    return lines;
}

std::shared_ptr<std::vector<App::EmbyPlaylistChoice>> App::appendEmbyPlaylistMenu(PanelMenu& menu) {
    embyAskPlaylists();
    // The menu's own copy, which its command reads: an answer that comes
    // under it fills one that had nothing to list yet, and moves no line of
    // one that had.
    auto listed = std::make_shared<std::vector<EmbyPlaylistChoice>>(embyPlaylists_);
    menu.submenu(L"Add to playlist", embyPlaylistLines(embyPlaylistsLoaded_ ? listed.get() : nullptr));
    if (!embyPlaylistsLoaded_) embyPlaylistMenuWaiting_ = listed;
    return listed;
}

void App::embyAskPlaylists(bool now) {
    const auto session = emby_.session();
    if (!session.signedIn() || embyPlaylistsAsking_) return;
    const auto tick = GetTickCount64();
    if (!now && embyPlaylistsLoaded_ && tick - embyPlaylistsAskedTick_ < kPlaylistsKeptMs) return;
    embyPlaylistsAsking_ = true;
    embyPlaylistsAskedTick_ = tick;
    emby_.request("GET", emby::playlistsPath(session.userId), "",
                  [this, account = embyAccountSerial_](const EmbyClient::Response& response) {
        embyPlaylistsArrived(account, response);
    });
}

void App::embyPlaylistsArrived(std::uint64_t account, const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    embyPlaylistsAsking_ = false;
    const auto list = response.ok ? emby::parseItems(response.body) : std::nullopt;
    if (!list) {
        if (response.status == 401) {
            embySessionExpired();
            return;
        }
        // The next menu asks again.
        embyPlaylistsAskedTick_ = 0;
        appendDiagnostic("Emby: the playlists could not be listed: " +
                         (response.ok ? std::string("unreadable reply") : response.error));
        if (embyPlaylistUnanswered_ && embyNewPlaylistShown()) {
            showNotice(L"Emby did not say whether " + embyPlaylistUnanswered_->name + L" was created" +
                       (fieldTyping() == TextFieldId::EmbyPlaylistName ? L"; Enter asks again" : L""));
        }
    } else {
        embyPlaylists_.clear();
        for (const auto& item : list->items) {
            // One of music takes no video.
            if (!emby::isPlaylist(item) || item.mediaType == "Audio" || !emby::singleItemId(item.id)) continue;
            embyPlaylists_.push_back({item.id, utf8ToWideText(emby::displayTitle(item))});
        }
        embyPlaylistsLoaded_ = true;
        embyPlaylistsWhole_ = list->total <= static_cast<int>(list->items.size());
        embyPlaylistFoundMade();
    }
    // A menu that is open and still says Loading.
    const auto waiting = std::exchange(embyPlaylistMenuWaiting_, {}).lock();
    if (!waiting || !panelMenu_) return;
    for (auto& item : panelMenu_->menu.items) {
        if (!PanelMenu::find(item.children, CmdEmbyNewPlaylist)) continue;
        if (list) *waiting = embyPlaylists_;
        PanelMenu lines = embyPlaylistLines(waiting.get());
        if (!list) lines.option(0, L"The server did not list them", false, {}, false);
        // Longer than it was, the card may have to stand higher.
        const auto place = [&] {
            return panelMenu_->submenus.empty() ? 0.0F : panelMenu_->submenus.front().layout.card.y;
        };
        const float before = place();
        item.children = std::move(lines.items);
        layoutPanelMenu();
        if (panelMenu_ && place() != before) {
            panelMenu_->pressing = false;
            panelMenu_->pressed = -1;
            panelMenu_->movedAt = GetTickCount64();
        }
        return;
    }
}

// ---------------------------------------------------------------------------
// Adding to a playlist

void App::embyAddToPlaylist(const EmbyPlaylistChange& change) {
    const auto session = emby_.session();
    if (!session.signedIn() || !emby::singleItemId(change.playlistId) || !emby::singleItemId(change.itemId)) return;
    // One change to a playlist out at a time, as for a favorite.
    if (!embyPlaylistAsking_.insert(change.playlistId).second) {
        showNotice(L"Emby is still saving the last change to this playlist");
        return;
    }
    emby_.request("GET", emby::addToPlaylistInfoPath(change.playlistId, session.userId, change.itemId), "",
                  [this, account = embyAccountSerial_, change](const EmbyClient::Response& response) {
        embyPlaylistChecked(account, change, response);
    });
}

void App::embyPlaylistChecked(std::uint64_t account, const EmbyPlaylistChange& change,
                              const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    if (response.ok && emby::parsePlaylistHolds(response.body)) {
        embyPlaylistAsking_.erase(change.playlistId);
        showNotice(L"Already in " + change.playlist + L": " + change.title);
        return;
    }
    if (!response.ok && (response.status == 0 || response.status == 401)) {
        // Not reached, or signed out: adding would fare no better.
        embyPlaylistFailed(change, response);
        return;
    }
    // A server that cannot say is asked to add it all the same.
    emby_.request("POST", emby::addToPlaylistPath(change.playlistId, emby_.session().userId, change.itemId), "",
                  [this, account, change](const EmbyClient::Response& added) {
        embyPlaylistAdded(account, change, added);
    });
}

void App::embyPlaylistAdded(std::uint64_t account, const EmbyPlaylistChange& change,
                            const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    if (!response.ok) {
        embyPlaylistFailed(change, response);
        return;
    }
    embyPlaylistAsking_.erase(change.playlistId);
    embyListsChanged();
    if (emby::parsePlaylistReply(response.body).added.value_or(1) <= 0) {
        appendDiagnostic("Emby: item " + change.itemId + " was not taken into playlist " + change.playlistId);
        showNotice(L"Emby did not add it to " + change.playlist + L": " + change.title);
        return;
    }
    appendDiagnostic("Emby: item " + change.itemId + " was added to playlist " + change.playlistId);
    showNotice(L"Added to " + change.playlist + L": " + change.title);
    embyRefreshPlaylistPage(change.playlistId);
}

void App::embyPlaylistFailed(const EmbyPlaylistChange& change, const EmbyClient::Response& response) {
    embyPlaylistAsking_.erase(change.playlistId);
    if (response.status == 401) {
        embySessionExpired();
        return;
    }
    appendDiagnostic("Emby: playlist " + change.playlistId + " could not be changed: " + response.error);
    showNotice((response.status == 0 ? L"Emby did not answer about the playlist (" : L"Emby: the playlist was not changed (") +
               utf8ToWideText(response.error) + L")");
}

// The page shown, where it is that playlist or lists the playlists with how
// much each holds.
void App::embyRefreshPlaylistPage(const std::string& playlistId) {
    if (embyPages_.empty()) return;
    const auto& page = embyPages_.back();
    if ((page.kind == EmbyPage::Kind::Playlist && page.id == playlistId) || page.collectionType == "playlists") {
        embyWantRefresh(0);
    }
}

// ---------------------------------------------------------------------------
// A new playlist, named in a box of the sheet

PanelRow App::embyNewPlaylistRow() const {
    PanelRow row;
    row.kind = PanelRowKind::TextField;
    row.id = SettingId::EmbyPlaylistName;
    row.label = L"New playlist  (Enter creates it, Esc leaves it)";
    row.field.placeholder = L"Name";
    row.pinned = true;
    fieldDecorate(row, TextFieldId::EmbyPlaylistName);
    return row;
}

bool App::embyNewPlaylistShown() const {
    return embyNewPlaylist_ && !embyNewPlaylist_->sending && settingsOpen_ && embyBrowserOpen_ &&
           browserSource_ == BrowserSource::Emby && !embyPendingPlay_ && emby_.session().signedIn();
}

void App::embyBeginNewPlaylist(const std::string& itemId, const std::wstring& title) {
    if (!emby_.session().signedIn() || !emby::singleItemId(itemId) ||
        (embyNewPlaylist_ && embyNewPlaylist_->sending)) {
        return;
    }
    blurField();
    embyNewPlaylist_.emplace();
    embyNewPlaylist_->page = embyPages_.empty() ? std::string{} : embyPageKey(embyPages_.back());
    embyNewPlaylist_->itemId = itemId;
    embyNewPlaylist_->title = title;
    // Typed in, the sheet no longer goes with the pointer.
    embyBrowserByEdge_ = false;
    focusField(TextFieldId::EmbyPlaylistName, false);
}

void App::embyCancelNewPlaylist() {
    if (!embyNewPlaylist_ || embyNewPlaylist_->sending) return;
    embyNewPlaylist_.reset();
    if (typingField_ == TextFieldId::EmbyPlaylistName) blurField();
}

void App::embyCreatePlaylist() {
    const auto session = emby_.session();
    if (!embyNewPlaylist_ || embyNewPlaylist_->sending || !session.signedIn()) return;
    const std::wstring name = cleanVideoSetName(embyNewPlaylist_->name.text);
    // One without a name is not made: the box waits for it.
    if (name.empty()) return;
    // The last one sent got no clear answer: whether it was made is asked
    // before another is, of the same name or another.
    if (embyPlaylistUnanswered_) {
        embyAskPlaylists(true);
        showNotice(L"Asking Emby first whether the playlist was created\x2026");
        return;
    }
    // Nor is another of a name that may just have been made, before that has
    // been said with the name in the box.
    if (embyPlaylistDoubted_ == name) {
        embyPlaylistDoubted_.reset();
        const bool listed = std::any_of(embyPlaylists_.begin(), embyPlaylists_.end(),
                                        [&](const EmbyPlaylistChoice& each) { return each.name == name; });
        if (listed || !embyPlaylistsWhole_) {
            showNotice(playlistDoubt(name, listed) + L"; Enter creates another");
            return;
        }
    }
    embyNewPlaylist_->sending = true;
    embyNewPlaylist_->page = embyPages_.empty() ? std::string{} : embyPageKey(embyPages_.back());
    embyNewPlaylist_->before.reset();
    if (embyPlaylistsLoaded_ && embyPlaylistsWhole_) {
        auto& before = embyNewPlaylist_->before.emplace();
        for (const auto& listed : embyPlaylists_) {
            if (listed.name == name) before.push_back(listed.id);
        }
    }
    if (typingField_ == TextFieldId::EmbyPlaylistName) blurField();
    emby_.request("POST", emby::createPlaylistPath(session.userId, wideToUtf8Text(name), embyNewPlaylist_->itemId), "",
                  [this, account = embyAccountSerial_, name](const EmbyClient::Response& response) {
        embyPlaylistCreated(account, name, response);
    });
}

void App::embyPlaylistCreated(std::uint64_t account, const std::wstring& name, const EmbyClient::Response& response) {
    if (account != embyAccountSerial_ || !embyNewPlaylist_) return;
    if (!response.ok) {
        if (response.status == 401) {
            embyNewPlaylist_.reset();
            embySessionExpired();
            return;
        }
        // The box comes back with the name as it was typed, and the typing
        // with it where nothing else has been turned to meanwhile.
        embyNewPlaylist_->sending = false;
        if (typingField_ == TextFieldId::None && !embyPages_.empty() && !embyDetails_ &&
            embyNewPlaylist_->page == embyPageKey(embyPages_.back()) && embyNewPlaylistShown()) {
            // Typed in, the sheet no longer goes with the pointer.
            embyBrowserByEdge_ = false;
            focusField(TextFieldId::EmbyPlaylistName, false);
        }
        appendDiagnostic("Emby: a playlist could not be created: " + response.error);
        const std::wstring error = L" (" + utf8ToWideText(response.error) + L")";
        // Only a refusal says that it was not. With no answer, one that broke
        // off, or an error of the server's or of a proxy before it, it may
        // have been: the playlists, listed again, say.
        if (response.status >= 300 && response.status < 500) {
            showNotice(L"Emby: the playlist was not created" + error);
            return;
        }
        embyPlaylistUnanswered_ = {name, embyNewPlaylist_->itemId, embyNewPlaylist_->before};
        embyPlaylistsLoaded_ = false;
        embyAskPlaylists(true);
        showNotice((response.status == 0 ? L"Emby did not answer; the playlist may have been created"
                                         : L"Emby: the playlist may have been created") + error);
        return;
    }
    const auto made = std::exchange(embyNewPlaylist_, std::nullopt);
    const auto reply = emby::parsePlaylistReply(response.body);
    appendDiagnostic("Emby: playlist " + reply.id + " was created with item " + made->itemId);
    // A reply that does not say how many it took is taken as done.
    if (reply.added.value_or(1) > 0) showNotice(L"Created " + name + L" with " + made->title);
    else showNotice(L"Created " + name + L", but Emby did not add " + made->title);
    // The menus list it from the next answer on; until then they say that
    // the list is on its way.
    embyPlaylistsLoaded_ = false;
    embyAskPlaylists(true);
    embyListsChanged();
    embyRefreshPlaylistPage({});
}

// The playlists have been listed since a new one got no clear answer: one of
// its name that was not there before is it, and its box goes; otherwise Enter
// sends it again. Where what was there before is not known, or the list is
// not whole, the viewer is told and decides: at once in a box that has the
// typing with the name still in it, and otherwise when the name is next
// entered there.
void App::embyPlaylistFoundMade() {
    if (!embyPlaylistUnanswered_) return;
    const auto sent = std::move(*embyPlaylistUnanswered_);
    embyPlaylistUnanswered_.reset();
    bool named = false;
    bool made = false;
    for (const auto& listed : embyPlaylists_) {
        if (listed.name != sent.name) continue;
        named = true;
        made = made || (sent.before && std::find(sent.before->begin(), sent.before->end(), listed.id) == sent.before->end());
    }
    if (!made) {
        // Enter is spoken of only where it does what is said of it: in the
        // box on show that has the typing, with that name still in it. It
        // comes back without the typing on another page than it was sent from.
        const bool typed = fieldTyping() == TextFieldId::EmbyPlaylistName &&
                           cleanVideoSetName(embyNewPlaylist_->name.text) == sent.name;
        const bool perhaps = named && !sent.before;
        if (perhaps || !embyPlaylistsWhole_) {
            if (!typed) embyPlaylistDoubted_ = sent.name;
            showNotice(playlistDoubt(sent.name, perhaps) + (typed ? L"; Enter creates another" : L""));
            return;
        }
        // Given up meanwhile: there is nothing to send again.
        if (!embyNewPlaylist_) return;
        // An older one of the name may be listed.
        const std::wstring none = (named ? L"Emby did not create " : L"Emby lists no playlist named ") + sent.name;
        showNotice(none + (typed && embyNewPlaylist_->itemId == sent.itemId ? L"; Enter tries again" : L""));
        return;
    }
    appendDiagnostic("Emby: a playlist that got no answer was created");
    // A name typed over it since, or a box opened for another video, is
    // another playlist's.
    if (embyNewPlaylist_ && embyNewPlaylist_->itemId == sent.itemId &&
        cleanVideoSetName(embyNewPlaylist_->name.text) == sent.name) {
        embyCancelNewPlaylist();
    }
    showNotice(L"Created " + sent.name);
    embyListsChanged();
    embyRefreshPlaylistPage({});
}

// ---------------------------------------------------------------------------
// Taking an entry out of the playlist shown

std::optional<App::EmbyPlaylistChange> App::embyPlaylistEntryAt(const PanelHit& hit) const {
    if (embyDetails_ || embyPages_.empty() || embyPages_.back().kind != EmbyPage::Kind::Playlist) return std::nullopt;
    const auto param = embyListedParam(hit);
    if (!param || *param < 0) return std::nullopt;
    const emby::Item* item = embyParamItem(*param);
    if (!item || !emby::singleItemId(item->playlistItemId) || !emby::singleItemId(embyPages_.back().id)) {
        return std::nullopt;
    }
    return EmbyPlaylistChange{embyPages_.back().id, utf8ToWideText(embyPages_.back().title), item->id,
                              utf8ToWideText(emby::displayTitle(*item)), item->playlistItemId};
}

// Whether the page shown still lists that entry as the server names it. An
// entry taken out may have given the others new names, so none is taken out
// by the names read before that until the list has come again.
bool App::embyPlaylistEntryCurrent(const EmbyPlaylistChange& change) const {
    if (embyDetails_ || embyPages_.empty()) return false;
    const auto& page = embyPages_.back();
    return page.kind == EmbyPage::Kind::Playlist && page.id == change.playlistId && !page.entriesStale &&
           std::any_of(embyItems_.begin(), embyItems_.end(), [&](const emby::Item& item) {
               return item.id == change.itemId && item.playlistItemId == change.entryId;
           });
}

void App::embyRemoveFromPlaylist(const EmbyPlaylistChange& change) {
    const auto session = emby_.session();
    const std::string path = emby::removeFromPlaylistPath(change.playlistId, change.entryId);
    if (!session.signedIn() || path.empty()) return;
    if (!embyPlaylistEntryCurrent(change)) {
        showNotice(L"The playlist changed while the menu was open; choose again");
        return;
    }
    if (!embyPlaylistAsking_.insert(change.playlistId).second) {
        showNotice(L"Emby is still saving the last change to this playlist");
        return;
    }
    emby_.request("POST", path, "", [this, account = embyAccountSerial_, change](const EmbyClient::Response& response) {
        embyPlaylistEntryRemoved(account, change, response);
    });
}

void App::embyPlaylistEntryRemoved(std::uint64_t account, const EmbyPlaylistChange& change,
                                   const EmbyClient::Response& response) {
    if (account != embyAccountSerial_) return;
    if (!response.ok) embyPlaylistFailed(change, response);
    else embyPlaylistAsking_.erase(change.playlistId);
    // Without an answer the server may have done it: the list is asked
    // again, and says.
    if (!response.ok && response.status != 0) return;
    const auto outOfDate = [&](EmbyPage& page) {
        if (page.kind != EmbyPage::Kind::Playlist || page.id != change.playlistId) return;
        page.entriesStale = true;
        page.kept.reset();
    };
    for (auto& page : embyPages_) outOfDate(page);
    if (fullEmby_ && fullEmbyReturn_.account == embyAccountSerial_) {
        for (auto& page : fullEmbyReturn_.pages) outOfDate(page);
    }
    const bool shown = !embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Playlist &&
                       embyPages_.back().id == change.playlistId;
    if (response.ok) {
        if (shown) {
            const std::string pressed = embyPressedItem();
            const auto entry = std::find_if(embyItems_.begin(), embyItems_.end(), [&](const emby::Item& item) {
                return item.id == change.itemId && item.playlistItemId == change.entryId;
            });
            if (entry != embyItems_.end()) {
                embyItems_.erase(entry);
                embyTotal_ = std::max(static_cast<int>(embyItems_.size()), embyTotal_ - 1);
                embyListReply_.reset();
                embyExternalList_.reset();
                embyKeepPressOn(pressed);
            }
        }
        // And out of what plays on from that playlist, but for the entry
        // playing, which Next goes on from.
        const std::string key = "playlist:" + change.playlistId;
        for (auto& slot : embyPanes_) {
            if (slot && slot->queue.page == key) {
                emby::removeEntryFromQueue(slot->queue, change.itemId, change.entryId);
            }
        }
        if (embyPendingPlay_ && embyPendingPlay_->queue.page == key) {
            emby::removeEntryFromQueue(embyPendingPlay_->queue, change.itemId, change.entryId);
        }
        // And out of what an information page opened from that playlist
        // would play on from, but for the entry it was opened from.
        embyForEachHeldCopy([](std::vector<emby::Item>&, int*) {}, [&](EmbyDetails& details) {
            if (details.sourcePage != key) return;
            for (std::size_t i = 0; i < details.sourceItems.size(); ++i) {
                const auto& entry = details.sourceItems[i];
                if (entry.id != change.itemId || entry.playlistItemId != change.entryId) continue;
                const int at = static_cast<int>(i);
                if (at == details.sourceChosen) return;
                details.sourceItems.erase(details.sourceItems.begin() + at);
                if (at < details.sourceChosen) --details.sourceChosen;
                return;
            }
        });
        appendDiagnostic("Emby: entry " + change.entryId + " was taken out of playlist " + change.playlistId);
        showNotice(L"Removed from " + change.playlist + L": " + change.title);
    }
    embyListsChanged();
    if (!shown) {
        embyRefreshPlaylistPage(change.playlistId);
        return;
    }
    const bool hidden = !settingsOpen_ || !embyBrowserOpen_ || browserSource_ != BrowserSource::Emby;
    if (embyDetails_ || (hidden && !embyLoading_ && !embyLoadingMore_ && !embyRefreshing_)) {
        embyWantRefresh(0);
        return;
    }
    // At once, for the entries as the server names them now; an answer on
    // its way from before is dropped with it, out of sight too: what plays
    // on from the playlist would take it, with the entry taken out in it.
    // A list in the server's random order would be drawn anew, and waits to
    // be asked for by hand; of a further page on its way only that page is
    // asked for again, from where the list ends without the entry.
    const auto out = embyListOut();
    if (embyListInServerRandom() && (out == EmbyListOut::None || out == EmbyListOut::More)) {
        if (out == EmbyListOut::More) embyRequestPage(static_cast<int>(embyItems_.size()));
        return;
    }
    const bool quiet = out != EmbyListOut::First;
    const auto overtaken = embyRequestSerial_;
    embyRequestPage(0, quiet, embyCurrentReturnTo());
    embyRefreshQuiet_ = quiet;
    // A sort chosen while the change was on its way still reaches what
    // plays from the playlist, with the answer now asked for.
    for (auto& slot : embyPanes_) {
        if (slot && slot->queueReorderSerial == overtaken && slot->queue.page == "playlist:" + change.playlistId) {
            slot->queueReorderSerial = embyRequestSerial_;
        }
    }
}

}  // namespace quaddeck
