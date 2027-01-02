// The subtitle browser: PotPlayer's Alt+E without its editor. Every line of
// the subtitle the selected video shows, on the sheet beside the videos: the
// ones on screen marked, the list following them, a click playing from a
// line and its right-click menu lining the subtitle up with it. The list
// itself is SubtitleList.hpp's; nothing here writes a file.
#include "App.hpp"
#include "AppInternal.hpp"

namespace quaddeck {

using namespace app_internal;

namespace {

// How often a stream inside the video is asked for the lines read since, and
// how many times what that cost is left between two askings: a script of tens
// of thousands of drawn lines takes a while to go through.
constexpr ULONGLONG kSubtitleReadMs = 250;
constexpr ULONGLONG kSubtitleReadShare = 50;

// The time's column, for a video under an hour and for a longer one.
constexpr float kSubtitleTimeWidth = 34.0F;
constexpr float kSubtitleLongTimeWidth = 46.0F;

// Closer to the video's end than this there is no line left to play.
constexpr double kSubtitleEndSlack = 0.05;

}  // namespace

// --- the face ----------------------------------------------------------------

bool App::subtitleBrowserFace() const {
    return subtitleBrowserOpen_ && !embyBrowserOpen_ && !videoSetsOpen_;
}

bool App::subtitleBrowserShown() const { return settingsOpen_ && subtitleBrowserFace(); }

int App::subtitleBrowserPane() const {
    return anyPaneLoaded() ? static_cast<int>(embyPlaybackTarget()) : -1;
}

void App::showSubtitleBrowser(int pane) {
    // Asked before the sheet changes: the video the keys are for now.
    if (pane < 0) pane = subtitlePane();
    controlsLastInteraction_ = GetTickCount64();
    // A chooser of a pane to replace goes first, as for Video sets.
    embyCancelReplacement();
    localCancelReplacement();
    const bool wasOpen = settingsOpen_;
    if (wasOpen) rememberSheetScroll();
    openSheet();
    embyBrowserOpen_ = false;
    videoSetsOpen_ = false;
    subtitleBrowserOpen_ = true;
    // The video listed is the selected one from here on. Not
    // embySelectTarget, as soloVideoAt: the controls need not come up.
    if (pane >= 0 && pane < static_cast<int>(kMaxPanes)) embyTargetPane_ = pane;
    subtitleBrowser_ = {};
    restoreSheetScroll();
}

void App::toggleSubtitleBrowser() {
    if (subtitleBrowserShown()) closeSettingsPanel();
    else showSubtitleBrowser();
}

// --- the list ------------------------------------------------------------------

bool App::subtitleLinesInTwo(float sheetWidth) const {
    return subtitleBrowser_.list.twoLine() || browserListInTwoLines(sheetWidth, uiScale_);
}

void App::refreshSubtitleBrowser() {
    if (!subtitleBrowserFace()) return;
    auto& browser = subtitleBrowser_;
    const int pane = subtitleBrowserPane();
    const auto index = static_cast<std::size_t>(std::max(0, pane));
    const std::uint64_t serial = pane >= 0 ? subtitleSerial_[index] : 0;
    const SubtitleSelection selection = pane >= 0 ? subtitleSelection_[index] : SubtitleSelection{};
    const auto dropPress = [this] {
        if (pressedPanelId_ != SettingId::SubtitleLine && pressedPanelId_ != SettingId::SubtitleSource) return;
        panelPressArmed_ = false;
        pressedPanelKind_ = PanelHitKind::None;
    };
    noteSubtitlePlace();
    if (serial != browser.serial || !(selection == browser.selection)) {
        SubtitleBrowser next;
        next.serial = serial;
        next.selection = selection;
        if (serial == browser.serial && selection.kind == SubtitleKind::None) {
            next.left = SubtitleBrowser::Left{browser.selection, std::move(browser.held), browser.follow};
        } else if (serial == browser.serial && browser.left && browser.left->selection == selection) {
            next.held = std::move(browser.left->held);
            next.follow = browser.left->follow;
        }
        browser = std::move(next);
        settingsScroll_ = 0.0F;
        dropPress();
    }
    browser.at.reset();
    if (pane < 0) return;
    const VideoSource* source = sources_[index].get();
    const bool ready = source && source->ready();

    // The list made anew. A press on a line goes on only where that line has
    // kept its number: under another, the one that came to stand there would
    // be played from.
    const auto replaceList = [&](SubtitleList list) {
        const auto& before = browser.list.entries();
        const auto& after = list.entries();
        const auto pressed = static_cast<std::size_t>(std::max(0, pressedPanelParam_));
        if (pressed >= before.size() || pressed >= after.size() || !(before[pressed] == after[pressed])) dropPress();
        browser.list = std::move(list);
    };

    if (selection.kind == SubtitleKind::Embedded) {
        const ULONGLONG now = GetTickCount64();
        if (ready && now >= browser.readAt && !source->subtitleStreamIsPictures(selection.stream)) {
            const auto began = std::chrono::steady_clock::now();
            std::vector<SubtitleCue> cues;
            const auto read = source->subtitleCuesSince(selection.stream, browser.mark, cues);
            if (read == SubtitleCuesRead::Anew) {
                replaceList(subtitleListOf(cues));
            } else {
                for (const auto& cue : cues) browser.list.add(cue);
            }
            const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - began).count();
            browser.readAt = now + kSubtitleReadMs + kSubtitleReadShare * static_cast<ULONGLONG>(took);
        }
    } else if (const auto track = selection.kind == SubtitleKind::None ? nullptr : subtitles_[index];
               browser.track != track) {  // a borrowed one is not the video's choice
        browser.track = track;
        replaceList(browser.track ? subtitleListOf(browser.track->cues) : SubtitleList{});
    }

    // Where the video is, in the subtitle's own time (buildOverlayScene).
    if (ready && source->duration() > 0.0 &&
        sourceIsActive(clock_.position(), startDelays_[index], syncAdjustments_[index], playbackRates_[index])) {
        browser.at = currentSourceTime(index) - subtitleDelay_[index];
    }
}

// Before anything of the list changes: the line it stands at, once the
// viewer has scrolled it there. Not while it is empty, as between a subtitle
// let go of and the same one read again.
void App::noteSubtitlePlace() {
    auto& browser = subtitleBrowser_;
    if (browser.follow) {
        browser.held.reset();
        return;
    }
    const auto& entries = browser.list.entries();
    if (entries.empty() || panelRuns_.empty() || panelRuns_.front().id != SettingId::SubtitleLine ||
        panelLayout_.rows.empty() || (browser.held && browser.held->scroll == settingsScroll_)) return;
    const auto place = panelListPlaceAt(panelLayout_, panelRuns_,
                                        std::clamp(settingsScroll_, 0.0F, panelLayout_.maxScroll), uiScale_);
    // Scrolled to where no line shows, as over a note in a very low window,
    // it stands at none.
    if (!place || place->param < 0 || static_cast<std::size_t>(place->param) >= entries.size()) {
        browser.held.reset();
        return;
    }
    browser.held = SubtitleBrowser::Held{entries[static_cast<std::size_t>(place->param)], *place, settingsScroll_,
                                         settingsScroll_ <= 0.0F};
}

// With the sheet laid out: back to that line, where lines read before it, a
// row of another height or a list read again have moved it. Whether the list
// has to be laid out once more.
bool App::returnToSubtitlePlace() {
    auto& browser = subtitleBrowser_;
    if (!subtitleBrowserFace() || !browser.held || browser.list.entries().empty()) return false;
    auto& held = *browser.held;
    const bool first = held.place.param == 0;
    held.place.param = static_cast<int>(subtitleEntryAgain(browser.list.entries(), held.entry));
    auto to = panelScrollToListPlace(panelLayout_, panelRuns_, SettingId::SubtitleLine, held.place, uiScale_);
    if (!to) return false;
    // At the very top it stays there, whatever the note over the list takes.
    if (held.atTop && first && held.place.param == 0) to = 0.0F;
    const bool moved = std::abs(*to - settingsScroll_) > 0.5F;
    if (moved) {
        // A drag of the list goes on from where it now is.
        panelPressScroll_ += *to - held.scroll;
        settingsScroll_ = *to;
    }
    held.scroll = settingsScroll_;
    return moved;
}

// Under the tabs, the subtitle's name, pinned; then its lines on a card, a
// list as F6's: only those near the screen are ever filled. Where there is
// nothing to list, a note says why.
std::vector<PanelRow> App::buildSubtitleBrowserRows(float sheetWidth, std::vector<PanelListRun>* runs) const {
    std::vector<PanelRow> rows;
    PanelRowAppender add(rows);
    const int pane = subtitleBrowserPane();
    if (pane < 0) {
        add.note(L"Open a video first: the lines of its subtitle are listed here.");
        return rows;
    }
    const auto index = static_cast<std::size_t>(pane);
    const auto& browser = subtitleBrowser_;
    const auto& entries = browser.list.entries();
    auto& source = add.buttons(SettingId::SubtitleSource, pane, paneName(index),
                               {L"Switch video", std::abs(subtitleDelay_[index]) > 0.0001 ? L"Reset sync" : L"Subtitles"});
    source.tool = SheetTool::SubtitleSource;
    source.video = static_cast<int>(positionForPane(index));
    source.on = severalPanesLoaded();
    source.current = std::abs(subtitleDelay_[index]) > 0.0001;
    source.value = subtitleLabel(index);
    source.hint = source.label + L"  \x00B7  " + source.value;
    source.pinned = true;
    const bool ready = sources_[index] && sources_[index]->ready();
    const bool failed = sources_[index] && !sources_[index]->error().empty();
    const wchar_t* const opening = failed ? L"The video could not be opened." : L"The video is still opening.";
    if (browser.selection.kind == SubtitleKind::None) {
        const std::wstring next = shortcut(KeyAction::SubtitleNext);
        add.note(paneOpening(index) || (failed && !ready) ? std::wstring(opening)
                                    : L"No subtitle is chosen for this video. Choose one from the Subtitles menu" +
                                          (next.empty() ? std::wstring(L".") : L", or with " + next + L"."));
        return rows;
    }
    if (browser.selection.kind == SubtitleKind::Embedded) {
        if (entries.empty() && !ready) {
            add.note(opening);
            return rows;
        }
        if (ready && sources_[index]->subtitleStreamIsPictures(browser.selection.stream)) {
            add.note(L"This subtitle is made of pictures, not text, so there are no lines to list.");
            return rows;
        }
        // Reading them all at once would be reading the whole video.
        add.note(failed ? entries.empty() ? L"No lines were read before the video failed."
                                          : L"The lines read so far. The video failed, and no others are read."
                 : ready && sources_[index]->subtitlesCutShort()
                     ? L"The lines read so far. This video has more subtitles than are kept, and no others are read."
                 : entries.empty()
                     ? L"No lines yet. A subtitle inside the video is read as the video plays, and listed as it is read."
                     : L"The lines read so far. The others are listed as the video plays.").offCard = true;
    } else if (!browser.track) {
        if (browser.selection.kind != SubtitleKind::EmbyStream) {
            add.note(L"Reading the subtitle\x2026");
            return rows;
        }
        const auto refused = embyPanes_[index] ? embyPanes_[index]->subtitleFailed : std::nullopt;
        add.note(!refused ? L"The server has not sent this subtitle's text yet."
                 : *refused == SubtitleRead::TooLarge ? L"This subtitle is too large to read (over 16 MiB)."
                 : *refused == SubtitleRead::Unreadable ? L"The server could not send this subtitle's text."
                                                        : L"This subtitle has no lines.");
        return rows;
    } else if (entries.empty()) {
        add.note(L"This subtitle has no lines of text, only drawings.");
        return rows;
    }
    std::vector<PanelListRun> listRuns;
    if (!entries.empty()) {
        PanelListRun run;
        run.at = rows.size();
        run.entries = entries.size();
        run.kind = PanelRowKind::Item;
        run.id = SettingId::SubtitleLine;
        run.twoLine = subtitleLinesInTwo(sheetWidth);
        listRuns.push_back(run);
    }
    return withListRuns(std::move(rows), std::move(listRuns), runs);
}

void App::fillSubtitleLineRow(PanelRow& row) const {
    if (!row.contentPending) return;
    row.contentPending = false;
    const auto& entries = subtitleBrowser_.list.entries();
    const int pane = subtitleBrowserPane();
    if (pane < 0 || row.param < 0 || static_cast<std::size_t>(row.param) >= entries.size()) return;
    const auto index = static_cast<std::size_t>(pane);
    const auto& entry = entries[static_cast<std::size_t>(row.param)];
    // The time in the video, as its rail counts it, not in the file.
    const double delay = subtitleDelay_[index];
    row.lead = formatTime(entry.start + delay);
    row.leadWidth = entries.back().start + delay >= 3600.0 ? kSubtitleLongTimeWidth : kSubtitleTimeWidth;
    if (row.twoLine) {
        row.label = entry.text;
        row.value = entry.rest;
    } else {
        row.label = subtitleEntryLine(entry);
    }
    row.current = subtitleBrowser_.at && subtitleEntryShown(entry, *subtitleBrowser_.at);
    row.video = severalPanesLoaded() ? static_cast<int>(positionForPane(index)) : -1;
    // Until the video can be sought there is nowhere to go.
    row.enabled = sources_[index] && sources_[index]->ready() && sources_[index]->duration() > 0.0;
    row.addAvailable = row.enabled && subtitleBrowser_.at.has_value();
    // A line the sheet cuts short is whole under the pointer resting on it.
    const float room = panelLayout_.content.width / std::max(0.1F, uiScale_) -
                       2.0F * (SheetFrameMetrics{}.pad + PanelMetrics{}.cardPad + 8.0F) - row.leadWidth -
                       kPanelTimedLineGap;
    const bool cut = row.value.empty()
        ? panelTextWidthEstimate(row.label) > (row.twoLine ? 1.9F : 1.0F) * room
        : std::max(panelTextWidthEstimate(row.label), panelTextWidthEstimate(row.value)) > room;
    if (cut) row.hint = subtitleEntryLine(entry);
}

// --- following -------------------------------------------------------------------

void App::applySubtitleFollow() {
    const auto& browser = subtitleBrowser_;
    if (!subtitleBrowserShown() || !browser.follow || !browser.at || browser.list.entries().empty()) return;
    // Not from under a press or a line's menu.
    if (panelPressArmed_ || panelMenu_ || controlDrag_ == ControlDrag::PanelScroll ||
        controlDrag_ == ControlDrag::PanelScrollbar) return;
    float scroll = 0.0F;
    if (const auto place = subtitleListPlace(browser.list.entries(), *browser.at)) {
        const auto row = panelListRowOf(panelRuns_, SettingId::SubtitleLine, static_cast<int>(*place));
        if (!row || *row >= panelLayout_.rows.size()) return;
        scroll = panelScrollCentring(panelLayout_, *row);
    }
    // The next frame lays the list out there.
    settingsScroll_ = scroll;
}

void App::endSubtitleFollow() {
    if (subtitleBrowserFace() && panelLayout_.maxScroll > 0.0F) subtitleBrowser_.follow = false;
}

void App::resumeSubtitleFollow(int pane) {
    const int listed = subtitleBrowserPane();
    if (!subtitleBrowserShown() || listed < 0) return;
    // Paused on its own beside others, a video keeps its picture while the
    // deck's time moves.
    const bool stays = !perPaneTimelines() && sourcePaused_[static_cast<std::size_t>(listed)] &&
                       singleLoadedPane() != listed;
    if (pane == listed || (pane < 0 && !stays)) subtitleBrowser_.follow = true;
}

// --- a line ------------------------------------------------------------------------

void App::subtitleListAction(int part) {
    const auto pane = subtitlePaneWithSerial(subtitleBrowser_.serial);
    if (!pane || static_cast<int>(*pane) != subtitleBrowserPane()) return;
    if (part == 0 && severalPanesLoaded()) {
        PanelMenu menu;
        PaneArray<PaneVideo> targets{};
        std::size_t count = 0;
        for (std::size_t pos = 0; pos < kMaxPanes; ++pos) {
            const auto at = paneForPosition(pos);
            if (at >= kMaxPanes || !paneLogicallyLoaded(at)) continue;
            targets[count++] = paneVideo(at);
            menu.option(static_cast<unsigned>(count), paneLabel(at) + L"   " + paneName(at), at == *pane);
        }
        openPanelMenu(std::move(menu), SettingId::SubtitleSource, 0, static_cast<int>(*pane),
                      [this, targets, count](unsigned cmd) {
            if (!cmd || cmd > count || !subtitleBrowserShown()) return;
            if (const auto target = paneOfVideo(targets[cmd - 1])) embySelectTarget(*target);
        });
    } else if (part == 1 && std::abs(subtitleDelay_[*pane]) > 0.0001) {
        resetSubtitleDelay(*pane);
        subtitleBrowser_.follow = true;
    } else {
        PanelMenu menu;
        appendSubtitleMenu(menu, *pane);
        openPanelMenu(std::move(menu), SettingId::SubtitleSource, part, static_cast<int>(*pane),
                      [this, snapshot = takePaneMenuSnapshot(), pane](unsigned command) {
            runPaneMenuCommand(snapshot, command, static_cast<int>(*pane));
        });
    }
}

void App::alignSubtitleLine(int line) {
    auto& browser = subtitleBrowser_;
    const auto pane = subtitlePaneWithSerial(browser.serial);
    const auto& entries = browser.list.entries();
    if (!pane || !browser.at || !(subtitleSelection_[*pane] == browser.selection) || !sources_[*pane] ||
        line < 0 || static_cast<std::size_t>(line) >= entries.size()) return;
    if (lineUpSubtitle(*pane, entries[static_cast<std::size_t>(line)].start, currentSourceTime(*pane))) {
        browser.follow = true;
    }
}

void App::activateSubtitleLine(int line) {
    auto& browser = subtitleBrowser_;
    const auto& entries = browser.list.entries();
    const auto pane = subtitlePaneWithSerial(browser.serial);
    if (!pane || !(subtitleSelection_[*pane] == browser.selection) || line < 0 ||
        static_cast<std::size_t>(line) >= entries.size() || !sources_[*pane]) return;
    const auto& entry = entries[static_cast<std::size_t>(line)];
    // One begun before the video, still on at its start, is played from there.
    if (entry.end + subtitleDelay_[*pane] <= kSubtitleTimeSlack) {
        showNotice(L"This line is before the video's start");
        return;
    }
    // A hair into the line: a clock a rounding short of it would show the
    // picture without it.
    const double target = entry.start + subtitleDelay_[*pane] + 2.0 * kSubtitleTimeSlack;
    // At the video's end the next one would open.
    if (target >= sources_[*pane]->duration() - kSubtitleEndSlack) {
        showNotice(L"This line is after the video's end");
        return;
    }
    browser.follow = true;
    controlsLastInteraction_ = GetTickCount64();
    // As a chapter chosen from the menu, but to the line itself: a keyframe
    // near it may lie several lines before.
    seekFromSourceBar(*pane, target, SeekStyle::Exact);
}

void App::showSubtitleLineMenu(POINT local) {
    const PanelHit hit = panelHitAt(local);
    if ((hit.kind != PanelHitKind::Item && hit.kind != PanelHitKind::Add) || hit.row < 0 || hit.row >= static_cast<int>(panelRows_.size())) return;
    const auto& row = panelRows_[static_cast<std::size_t>(hit.row)];
    const auto& entries = subtitleBrowser_.list.entries();
    if (row.id != SettingId::SubtitleLine || row.param < 0 ||
        static_cast<std::size_t>(row.param) >= entries.size()) return;
    const auto pane = subtitlePaneWithSerial(subtitleBrowser_.serial);
    if (!pane) return;
    // The moment the line was pointed out, as it was heard: the video plays
    // on under the menu.
    const double start = entries[static_cast<std::size_t>(row.param)].start;
    const double now = currentSourceTime(*pane);
    PanelMenu menu;
    menu.option(1, L"Line up with now  (" + formatTimeTenths(now) + L")", false, {}, subtitleBrowser_.at.has_value());
    openPanelMenuAt(std::move(menu), local,
                    [this, start, now, serial = subtitleBrowser_.serial,
                     selection = subtitleBrowser_.selection](unsigned command) {
        if (command != 1) return;
        const auto at = subtitlePaneWithSerial(serial);
        if (!at || !(subtitleSelection_[*at] == selection)) {
            showNotice(L"The video changed while the menu was open; choose again");
            return;
        }
        // The line lined up is the one being said: the list goes to it.
        if (lineUpSubtitle(*at, start, now)) subtitleBrowser_.follow = true;
    });
}

}  // namespace quaddeck
