// App: the sheet and the settings' rows. Fills the SettingsPanel rows from
// player state -- the settings tabs' for their window, the sheet's faces'
// through their own builders -- turns hits on them into the same state
// changes the popup menu and keys make, and owns the sheet's open/close,
// scroll and slide.

#include "App.hpp"
#include "AppInternal.hpp"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <optional>
#include <sstream>
#include <tuple>
#include <utility>

namespace quaddeck {

using namespace app_internal;

namespace {

// Smart Vibrance Plus slider ranges, matching clampSmartVibranceSettings.
constexpr std::array<float, 4> kVibranceMin{0.0F, 0.2F, 0.0005F, 5.0F};
constexpr std::array<float, 4> kVibranceMax{3.0F, 1.0F, 0.01F, 80.0F};

// All videos' choices in the order the picture's menu has them; ViewMode's
// own order is the files'.
constexpr std::array kViewModesListed{ViewMode::Fit, ViewMode::Fill, ViewMode::SmartFill, ViewMode::Stretch};

// How far, in pixels, a list may be from the place it is held at before it
// counts as standing elsewhere: more than a float's rounding far down a long
// list, less than any row.
constexpr double kHeldPlaceSlack = 2.0;

// How wide a page of settings and notes gets in the whole window, in 96-DPI
// units.
constexpr float kSheetPageColumn = 520.0F;

std::wstring seconds(double value, int precision = 2) {
    std::wostringstream text;
    text << std::showpos << std::fixed << std::setprecision(precision) << value << L" s";
    return text.str();
}

}  // namespace

void App::openSheet() {
    if (settingsOpen_) return;
    // The face the sheet closed with stays set while it fades out, or another
    // would show there: it is let go of here, for the one asked for.
    embyBrowserOpen_ = false;
    videoSetsOpen_ = false;
    subtitleBrowserOpen_ = false;
    settingsOpen_ = true;
    controlsLastInteraction_ = GetTickCount64();
    setControlsVisible(true);
}

void App::toggleEmbyBrowser() {
    if (settingsOpen_ && embyBrowserOpen_) {
        closeSettingsPanel();
        return;
    }
    // F6 follows the explicitly selected video, including in a mixed deck.
    const auto target = embyPlaybackTarget();
    if (!paths_[target].empty() && !emby::isLocator(paths_[target])) openLocalList();
    else if (!anyPaneLoaded()) openFullEmby(false);
    else embyOpenBrowser();
}

bool App::sheetDocked() const { return anyPaneLoaded() && !fullEmby_; }

float App::embyDockWidth(float clientWidth) const {
    // A quarter of the window, or as wide as its edge was dragged to; never
    // so narrow that a tile does not fit (dockedSheetWidth).
    return dockedSheetWidth(clientWidth, uiScale_, embyBrowser_.dockWidth);
}

float App::videoAreaWidth(float clientWidth) const {
    if (!settingsOpen_ || !sheetDocked()) return clientWidth;
    return std::max(0.0F, clientWidth - embyDockWidth(clientWidth));
}

bool App::sheetEdgeAt(POINT local) const {
    // The sheet shown and docked, nothing over it, and the pointer on its
    // pole, under the number, or beside it.
    if (!sheetTakesPointer() || !sheetDocked() || panelMenu_) return false;
    const OverlayRect& pole = panelLayout_.pole;
    const float x = static_cast<float>(local.x);
    const float y = static_cast<float>(local.y);
    // The floating bar can end beside the pole: while it is up its last key
    // is its own to the end.
    if (dockProgress_ > 0.05F && barLayout_.row.contains(x, y)) return false;
    // What stands on the bar along the bottom reaches over the pole.
    if (barOverSheetAt(local)) return false;
    // So can the strip of a video under the sheet, folded or not: the grip
    // under the pointer would keep it from coming up again.
    if (paneStripAt(local, false) >= 0) return false;
    return pole.visible() && x >= pole.x - kDockedSheetGrip * uiScale_ && x < pole.right() &&
           y >= pole.y && y < pole.bottom();
}

bool App::sheetKeyAt(POINT local) const {
    if (emptyTabAt(local) >= 0) return true;
    const PanelHit hit = panelHitAt(local);
    // A page's own keys on that line among them.
    return hit.kind == PanelHitKind::Close || hit.kind == PanelHitKind::Switch ||
           (hit.kind == PanelHitKind::Button && hit.row >= 0 && hit.row == panelLayout_.stripRow);
}

int App::sheetPosition() const { return static_cast<int>(positionForPane(embyPlaybackTarget())); }

SheetFrame App::sheetFrame(float clientHeight) {
    SheetFrame frame;
    frame.tabWords.reserve(kSheetFaces.size());
    for (const auto face : kSheetFaces) {
        const std::wstring name = sheetFaceName(face);
        // In the chosen tab's face, the wider, so that no tab moves as
        // another is chosen.
        frame.tabWords.push_back(overlay_.ready() ? overlay_.measureText(name, OverlayTextStyle::DeckTab, uiScale_)
                                                  : 7.0F * uiScale_ * static_cast<float>(name.size()));
    }
    const SheetFace face = shownSheetFace();
    frame.face = static_cast<int>(face);
    frame.wholePage = !sheetDocked();
    frame.fullEmby = fullEmby_;
    frame.noPlayer = !anyPaneLoaded();
    frame.steadyFoot = std::max(0.0F, clientHeight - barLayout_.row.height);
    frame.foot = dockProgress_ > 0.05F ? frame.steadyFoot : clientHeight;
    frame.paintFoot = dockProgress_ < 1.0F ? clientHeight : frame.foot;
    if (fullEmby_) {
        frame.foot = frame.steadyFoot = frame.paintFoot = clientHeight;
    } else if (syncPanel_ && syncPanel_->layout.card.visible()) {
        const float top = std::max(0.0F, syncPanel_->layout.card.y);
        frame.foot = frame.paintFoot = std::min(frame.foot, top);
        frame.steadyFoot = std::min(frame.steadyFoot, frame.foot);
    }
    // A page of settings and notes across the whole window would read badly;
    // the browser's lists and pictures use it all.
    const bool browses = (face == SheetFace::Emby && !embySignInPage()) || face == SheetFace::Folder;
    if (frame.wholePage && !browses) frame.column = kSheetPageColumn;
    return frame;
}

void App::setEmbyDockWidth(float width) {
    RECT client{};
    if (!videoWindow_ || !GetClientRect(videoWindow_, &client)) return;
    const float scale = uiScale_ > 0.0F ? uiScale_ : 1.0F;
    const float clientWidth = static_cast<float>(client.right);
    const float chosen = width > 0.0F
        ? dockedSheetWidth(clientWidth, scale, width / scale) / scale : 0.0F;
    if (chosen == embyBrowser_.dockWidth) return;
    embyBrowser_.dockWidth = chosen;
    refreshPanelGeometry(client);
}

float& App::sheetScrollSlot() {
    if (subtitleBrowserFace()) return subtitleBrowserScroll_;
    if (!embyBrowserOpen_) return videoSetsScroll_;
    if (browserSource_ == BrowserSource::Emby && embyDetails_) return embyDetails_->scroll;
    return browserSource_ == BrowserSource::Local ? localListScroll_ : embyListScroll_;
}

void App::rememberSheetScroll() {
    noteHeldEntry();
    sheetScrollSlot() = settingsScroll_;
}

void App::restoreSheetScroll() { settingsScroll_ = sheetScrollSlot(); }

SheetFace App::shownSheetFace() const {
    if (chooserFades()) return SheetFace::Folder;
    if (embyBrowserOpen_) return browserSource_ == BrowserSource::Local ? SheetFace::Folder : SheetFace::Emby;
    if (videoSetsOpen_) return SheetFace::VideoSets;
    return subtitleBrowserOpen_ ? SheetFace::Subtitles : SheetFace::Emby;
}

void App::switchSheet(int part) {
    if (settingsOpen_ && part == kSheetExpand && sheetDocked() && shownSheetFace() == SheetFace::Emby) {
        openFullEmby(true);
        return;
    }
    if (!settingsOpen_ || part < 0 || static_cast<std::size_t>(part) >= kSheetFaces.size()) return;
    const SheetFace face = kSheetFaces[static_cast<std::size_t>(part)];
    // Explorer's chooser given up for a face: its Cancel says that the files
    // are not opened, a tab does not.
    std::wstring dropped;
    if (localPendingPlay_ && localPendingPlay_->external) {
        dropped = L"Not opened: " + localFileName(localPendingPlay_->path);
        if (!externalOpenBatches_.empty()) {
            const auto& batch = externalOpenBatches_.front();
            const std::size_t left = batch.files.size() - std::min(batch.next, batch.files.size());
            if (left > 1) dropped = std::to_wstring(left) + L" files not opened";
        }
    }
    const bool own = face == shownSheetFace();
    if (own) {
        // Its own tab leads back from a chooser of the video to replace.
        embyCancelReplacement();
        localCancelReplacement();
    }
    // Explorer's gives back what it covered, another face or no sheet at all:
    // the tab is still for its own.
    if (!own || !settingsOpen_ || shownSheetFace() != face) showSheetFace(face);
    if (!dropped.empty()) showNotice(dropped);
    // Chosen by hand, the sheet is no more the edge's, to go with the pointer.
    embyBrowserByEdge_ = false;
}

// Signed out, the Emby side is the sign-in page, as Ctrl+E.
void App::showSheetFace(SheetFace face) {
    controlsLastInteraction_ = GetTickCount64();
    if (face == SheetFace::Emby) {
        if (!anyPaneLoaded()) openFullEmby(false);
        else embyOpenBrowser();
        return;
    }
    if (face == SheetFace::Folder) {
        openLocalList();
        return;
    }
    if (face == SheetFace::VideoSets) {
        showVideoSets();
        return;
    }
    if (face == SheetFace::Subtitles) {
        // The lines of the video the sheet is for.
        showSubtitleBrowser(subtitleBrowserPane());
        return;
    }
}

void App::selectSettingsTab(SettingsTab tab) {
    if (!settingsWindow_.open || tab == settingsTab_) return;
    settingsTab_ = tab;
    // The ring was on the page before, or its name; whoever chose this one
    // by key puts it back.
    dropSettingsRing();
    if (tab == SettingsTab::General) {
        refreshFileTypesStatus();
        embyMeasureImageCache();
    }
    if (tab == SettingsTab::Video) refreshVideoDevices();
}

void App::closeSettingsPanel() {
    if (fullEmby_) {
        returnFromFullEmby();
        return;
    }
    embyCancelReplacement();
    localCancelReplacement();
    if (!settingsOpen_) return;
    embyCancelNewPlaylist();
    // Its drop-down goes with it; a menu over the picture stays.
    if (panelMenu_ && panelMenu_->inSheet) closePanelMenu();
    rememberSheetScroll();
    settingsOpen_ = false;
    // Closing by key while parked on the trigger must not reopen the list.
    embyBrowserByEdge_ = false;
    embyEdgeBlock_ = EdgeBlock::UntilOutsideZone;
    embyEdgeEnteredAt_ = 0;
    embyEdgeLeftSince_ = 0;
    listFollow_.reset();
    if (controlDrag_ == ControlDrag::PanelSlider || controlDrag_ == ControlDrag::SheetEdge) endControlDrag(true);
    sheetEdgeHot_ = false;
    if (controlDrag_ == ControlDrag::PanelScroll || controlDrag_ == ControlDrag::PanelScrollbar) endControlDrag(false);
    panelPressArmed_ = false;
    pressedPanelKind_ = PanelHitKind::None;
    pressedPanelRow_ = pressedPanelPart_ = -1;
    // Pictures still queued for the browser are not worth the bandwidth
    // once a video is starting under it.
    embyImages_.clearPending();
    embyImageCache_.clearPending();
    localThumbnails_.clearPending();
}

std::vector<PanelRow> App::buildSettingsRows(float clientWidth, std::vector<PanelListRun>* runs) const {
    if (runs) runs->clear();
    if (embyBrowserOpen_) {
        return browserSource_ == BrowserSource::Local ? buildLocalRows(clientWidth, runs)
                                                      : buildEmbyRows(clientWidth, runs);
    }
    if (videoSetsOpen_) return buildVideoSetRows();
    if (subtitleBrowserOpen_) return buildSubtitleBrowserRows(clientWidth, runs);
    return buildSettingsTabRows();
}

std::vector<PanelRow> App::buildSettingsTabRows() const { return buildSettingsTabRows(settingsTab_, settingsVideo_); }

std::vector<PanelRow> App::buildSettingsTabRows(SettingsTab tab, int video) const {
    std::vector<PanelRow> rows;
    PanelRowAppender add(rows);
    const auto positionName = [](std::size_t position) {
        return L"V" + std::to_wstring(position + 1);
    };

    // A button's caption with the key that does the same, as a menu line has it.
    const auto captionWithKey = [&](const wchar_t* caption, KeyAction action) {
        const std::wstring key = shortcut(action);
        return key.empty() ? std::wstring(caption) : caption + std::wstring(L"  ") + key;
    };

    switch (tab) {
    case SettingsTab::Playback: {
        add.choice(SettingId::SeekMode, L"Seek bars", {L"Linked", L"Independent"},
                   static_cast<int>(perPaneTimelines() ? browserSeekMode_ : seekMode_));
        rows.back().hint = perPaneTimelines()
            ? L"Linked aligns source times. Independent uses each video's lower edge. Queues remain separate."
            : L"Linked moves the shared timeline. Independent uses each video's lower edge.";
        // The decoder is on the Video tab, beside the card that decodes.
        add.toggle(SettingId::RepeatAll, -1, L"Restart all when the set finishes", repeatAll_);
        rows.back().enabled = !perPaneTimelines();
        add.toggle(SettingId::KeyframeSeek, -1, L"Fast seeking for one video",
                   keyframeSeek_);
        rows.back().hint = L"Land on a nearby keyframe for faster seeking. Turn off for exact positioning.";
        // In kEndOrders' order.
        add.choice(SettingId::PlayOrder, L"When a video ends", {L"Stop", L"Repeat it", L"Next, then stop", L"Shuffle"},
                   endOrderIndex(playOrder_), true);
        add.toggle(SettingId::LoopList, -1, L"Loop the list", loopList_);
        rows.back().hint = L"After the last video comes the first, and before the first the last. "
                           L"Repeat it still plays a video again at its end.";

        // Its button, once for the whole card.
        add.header(L"Offset");
        rows.back().value = L"Seconds ahead of the master timeline";
        rows.back().id = SettingId::ResetOffsets;
        rows.back().headerButton = true;
        rows.back().options = {L"Reset all"};
        rows.back().enabled = anyPaneOffset();
        {
            const std::wstring key = shortcut(KeyAction::ResetOffsets);
            rows.back().hint = L"Reset all offsets to zero" + (key.empty() ? L"." : L"  (" + key + L").");
        }
        // Each video's row says which it is by its tag, as its strip does by
        // its number, and its name.
        const auto named = [&](PanelRow& row, std::size_t position) {
            row.video = static_cast<int>(position);
            row.videoTag = true;
            row.labelCuts = true;
        };
        std::size_t videos = 0;
        for (std::size_t position = 0; position < kMaxPanes; ++position) {
            const auto pane = paneForPosition(position);
            if (!sources_[pane]) continue;
            ++videos;
            PanelRow& row = add.buttons(SettingId::PaneOffset, static_cast<int>(position), paneName(pane),
                                        {L"−1 s", L"−0.1 s", L"+0.1 s", L"+1 s"}, seconds(paneOffsetSeconds(pane)));
            row.hint = L"Offset: this video sits that far ahead of the master timeline; a negative one keeps it waiting.";
            named(row, position);
        }
        if (videos == 0) {
            add.note(L"Open a video to set its offset.");
            break;
        }
        // Whether each repeats on its own, listed only where that is each
        // one's to say.
        std::size_t repeating = 0;
        for (std::size_t position = 0; videos > 1 && position < kMaxPanes; ++position) {
            const auto pane = paneForPosition(position);
            if (!sources_[pane] || activeSeekMode() != SeekMode::Independent ||
                !paneRepeatFlagInForce(paneOrigins(), pane, seekMode_)) continue;
            if (repeating++ == 0) add.header(L"Repeat");
            PanelRow& row = add.toggle(SettingId::PaneRepeat, static_cast<int>(position), paneName(pane),
                                       sourceAutoRepeat_[pane]);
            row.hint = L"Repeat: this video starts again when it ends.";
            named(row, position);
        }
        if (repeating < videos) {
            add.note(perPaneTimelines()
                    ? L"F6 and Emby videos repeat on their own, or with Linked seek bars all together once the "
                      L"last has ended; a video opened by hand repeats only among several opened by hand, with "
                      L"Independent seek bars."
                    : L"With Independent seek bars and several videos, each one's repeat is set here.");
            rows.back().offCard = true;
        }
        break;
    }

    case SettingsTab::Audio:
        // Its rows are AppAudio.cpp's, beside what they act on.
        appendAudioSettingsRows(rows, video);
        break;

    case SettingsTab::Subtitles: {
        {
            std::vector<std::wstring> languages;
            for (int language = 0; language < kSubtitleLanguageCount; ++language) {
                languages.emplace_back(subtitleLanguageName(clampSubtitleLanguage(language)));
            }
            add.choice(SettingId::SubtitleLanguage, L"Preferred language",
                       std::move(languages), subtitleSettings_.language, true);
            rows.back().description = L"Auto: the languages Windows lists, those other than English first.";
        }
        add.toggle(SettingId::SubtitleAfterSkipBack, -1, L"Show after skipping back", subtitleSettings_.afterSkipBack);
        rows.back().description = L"Subtitles that are off show until the video is back where it was.";
        rows.back().hint = L"After a step back of up to a minute, with the keys or a seek bar. "
                           L"The Subtitles switch stays off.";
        add.slider(SettingId::SubtitleSize, -1, L"Size",
                   (subtitleSettings_.size - kSubtitleSizeMinimum) / (kSubtitleSizeMaximum - kSubtitleSizeMinimum),
                   std::to_wstring(static_cast<int>(std::lround(subtitleSettings_.size * 100.0F))) + L"%");
        rows.back().keys = shortcutKeys({KeyAction::SubtitleBigger, KeyAction::SubtitleSmaller});
        add.slider(SettingId::SubtitlePosition, -1, L"Raise subtitles",
                   subtitleSettings_.position / kSubtitlePositionMaximum, percent(subtitleSettings_.position));
        rows.back().keys = shortcutKeys({KeyAction::SubtitleRaise, KeyAction::SubtitleLower});
        add.toggle(SettingId::SubtitleBackground, -1, L"Subtitle background", subtitleSettings_.background);
        rows.back().hint = L"Dark background for plain text subtitles. Styled ASS subtitles keep their script's design.";
        add.note(L"ASS subtitles are drawn as their script says: its fonts, colours and places, and the fonts the "
                 L"video brought. Size and raising apply to their speech, not to the signs the script places.");
        rows.back().wrapNote = true;
        // One video's card at a time under the Selected video header, as on
        // the Audio tab, the same one: whether its subtitles are shown,
        // which, and how late.
        std::vector<int> videos;
        for (std::size_t position = 0; position < kMaxPanes; ++position) {
            if (paneLogicallyLoaded(paneForPosition(position))) videos.push_back(static_cast<int>(position));
        }
        const int shownVideo = panelShownVideo(videos, video);
        if (shownVideo < 0) {
            add.note(L"Open a video to choose its subtitles, or drop a subtitle file on it.");
            break;
        }
        const auto pane = paneForPosition(static_cast<std::size_t>(shownVideo));
        panelVideosHeader(add, videos, shownVideo, paneName(pane));
        add.toggle(SettingId::SubtitleShow, shownVideo, L"Subtitles", subtitlesSwitchedOn(static_cast<int>(pane)));
        rows.back().keys = shortcutKeys({KeyAction::SubtitlesToggle});
        rows.back().video = shownVideo;
        rows.back().newCard = true;
        {
            // What the Subtitles menu lists but its Off, which the switch
            // above is; each line's key is what it stands for.
            PanelRow& row = add.choice(SettingId::SubtitleTrack, shownVideo, L"Subtitle track", {}, -1, true);
            for (const auto& option : subtitleOptions(pane)) {
                if (option.what == subtitleSelection_[pane]) row.selected = static_cast<int>(row.options.size());
                row.options.push_back(option.label);
                row.optionKeys.push_back(subtitleOptionKey(option.what));
                row.optionsGreyed.push_back(!option.usable);
            }
            row.value = subtitleSelection_[pane].kind != SubtitleKind::None ? subtitleLabel(pane)
                : row.options.empty() ? L"No subtitles" : L"None chosen";
            row.trailingButton = L"Load\x2026";
            row.video = shownVideo;
            row.keys = shortcutKeys({KeyAction::SubtitleNext});
            const std::wstring key = shortcut(KeyAction::SubtitleLoad);
            row.hint = L"Load\x2026 adds a subtitle file" + (key.empty() ? std::wstring() : L"  (" + key + L")") +
                       L"; one dropped on the video is added too.";
        }
        {
            PanelRow& row = add.buttons(SettingId::SubtitleDelay, shownVideo, L"Subtitle delay",
                                        {L"Earlier", L"In step", L"Later"}, seconds(subtitleDelay_[pane]));
            row.stepper = true;
            row.video = shownVideo;
            row.keys = shortcutKeys({KeyAction::SubtitleEarlier, KeyAction::SubtitleLater});
            const std::wstring key = shortcut(KeyAction::SubtitleTimingReset);
            row.hint = L"0.5 s a press. Click the time for the file's own timing" +
                       (key.empty() ? std::wstring() : L"  (" + key + L")") + L".";
        }
        break;
    }

    case SettingsTab::Picture: {
        add.header(L"Layout");
        {
            std::vector<std::wstring> arrangements;
            for (int mode = 0; mode < 6; ++mode) arrangements.emplace_back(layoutModeName(static_cast<LayoutMode>(mode)));
            add.choice(SettingId::Layout, L"Arrangement",
                       std::move(arrangements), static_cast<int>(layoutMode_), true);
        }
        // The views in use: a video alone in the window has the one view of
        // a video alone, and the rows show and set that alone (the others
        // are not on screen); else the loaded videos' own.
        const int alone = shownAlonePane();
        std::size_t reference = 0;
        for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
            if (paneLogicallyLoaded(pane)) { reference = pane; break; }
        }
        const PaneView& shown = alone >= 0 ? aloneView_ : paneViews_[reference];
        bool commonViewMode = true, commonZoom = true;
        for (std::size_t pane = 0; alone < 0 && pane < kMaxPanes; ++pane) {
            if (!paneLogicallyLoaded(pane)) continue;
            commonViewMode = commonViewMode && paneViews_[pane].mode == shown.mode;
            commonZoom = commonZoom && std::abs(paneViews_[pane].zoom - shown.zoom) < 0.001F;
        }
        {
            const auto listed = std::find(kViewModesListed.begin(), kViewModesListed.end(), shown.mode);
            PanelRow& row = add.choice(SettingId::AllView, L"All videos",
                                       {L"Fit", L"Fill / crop", L"Smart fill / crop up to 10%", L"Stretch"},
                                       commonViewMode ? static_cast<int>(listed - kViewModesListed.begin()) : -1, true);
            row.value = L"Mixed";
        }
        std::wostringstream zoom;
        if (commonZoom) zoom << std::fixed << std::setprecision(2) << shown.zoom << L"×";
        else zoom << L"Mixed";
        add.buttons(SettingId::ZoomAll, -1, L"Zoom all", {L"Zoom out", L"Reset zoom", L"Zoom in"}, zoom.str())
            .stepper = true;

        add.header(L"Shader");
        std::vector<std::wstring> shaders{L"Normal", L"Sharpen", L"Grayscale", L"Invert", L"Vibrance+"};
        int selectedShader = customShaderPath_.empty() ? static_cast<int>(shaderPreset_) : 5;
        if (!customShaderPath_.empty()) {
            shaders.push_back(std::filesystem::path(customShaderPath_).filename().wstring());
        }
        add.choice(SettingId::Shader, L"Pixel shader", std::move(shaders), selectedShader, true);
        rows.back().trailingButton = L"Load\x2026";
        rows.back().hint = L"Load\x2026 opens a pixel shader of your own, a .txt or .hlsl file. Normal disables it.";
        if (!customShaderPath_.empty()) add.note(customShaderPath_);
        if (customShaderUnloaded_) {
            add.note(L"Remembered but not loaded: the file could not be read, so the preset runs. "
                     L"Choose it above to try again; the next start tries it too.");
        }
        // Only the Vibrance+ shader reads these four values, so they are
        // listed only while it is the one running.
        if (selectedShader == static_cast<int>(ShaderPreset::SmartVibrancePlus)) {
            const auto vibrance = clampSmartVibranceSettings(smartVibrance_);
            const std::array<float, 4> vibranceValues{
                vibrance.intensity, vibrance.saturationPivot, vibrance.grayPivot, vibrance.graySharpness};
            constexpr std::array<const wchar_t*, 4> vibranceLabels{
                L"Vibrance intensity", L"Saturation pivot", L"Gray pivot", L"Gray sharpness"};
            constexpr std::array<int, 4> vibrancePrecision{2, 2, 4, 0};
            for (std::size_t index = 0; index < 4; ++index) {
                std::wostringstream value;
                value << std::fixed << std::setprecision(vibrancePrecision[index]) << vibranceValues[index];
                const float fraction = (vibranceValues[index] - kVibranceMin[index]) /
                                       (kVibranceMax[index] - kVibranceMin[index]);
                add.slider(SettingId::Vibrance, static_cast<int>(index), vibranceLabels[index], fraction, value.str());
            }
            add.note(L"The four Vibrance+ values are saved with settings and visual presets.");
            add.note(L"Vibrance+: RTX HDR enhanced; native HDR unchanged. 1.00 = neutral.");
        }
        // The graphics card's own work on the picture, whatever the shader.
        add.header(L"Enhancement");
        add.toggle(SettingId::SuperResolution, -1, L"NVIDIA RTX Video Super Resolution", rtxVideo_.superResolution);
        add.toggle(SettingId::RtxHdr, -1, L"NVIDIA RTX Video HDR", rtxVideo_.rtxHdr);
        rows.back().description = L"SDR video shown as HDR.";
        add.note(videoEnhancementNote(rtxVideo_, renderer_.enhancementStatus()));
        add.toggle(SettingId::FrameGeneration, -1, L"NVIDIA VFG (60 fps, Medium)", rtxVideo_.frameGeneration);
        rows.back().description = L"Single video or Solo below 60 fps. Buffers 10 output frames.";
        add.toggle(SettingId::AiDenoise, -1, L"NVIDIA VFX AI Denoise (Medium)", rtxVideo_.aiDenoise);
        rows.back().description = L"Single video or Solo. Runs before frame generation when both are on.";
        appendNvidiaRuntimeRow(rows);
        // While the files are on their way the row above says all there is.
        if ((rtxVideo_.frameGeneration || rtxVideo_.aiDenoise) && !nvidiaRuntimeJob_.progress)
            add.note(renderer_.vfxNote());
        break;
    }

    case SettingsTab::Video:
        // Its rows are AppVideo.cpp's, beside what they act on.
        appendVideoSettingsRows(rows);
        break;

    case SettingsTab::General: {
        add.header(L"Control bar");
        add.toggle(SettingId::PinBar, -1, L"Keep the control bar visible", controlsPinned_);
        rows.back().keys = shortcutKeys({KeyAction::PinBar});
        add.toggle(SettingId::ProgressLine, -1, L"Progress line at the bottom while the controls are hidden",
                   progressLine_);
        add.toggle(SettingId::SeekThumbnails, -1, L"Preview pictures over the seek bar", seekThumbnails_);

        add.header(L"Files");
        add.toggle(SettingId::NasCache, -1, L"NAS read-ahead cache for new videos", nasCacheEnabled_);
        {
            // Under its switch, what the cache holds now.
            std::wostringstream status;
            std::size_t total = 0;
            bool any = false;
            for (std::size_t position = 0; position < kMaxPanes; ++position) {
                const auto pane = paneForPosition(position);
                if (!sources_[pane]) continue;
                const auto cache = sources_[pane]->cacheStats();
                if (!cache.enabled) continue;
                total += cache.residentBytes;
                if (any) status << L"   ";
                any = true;
                status << positionName(position) << L" " << static_cast<int>(cache.aheadSeconds) << L"s";
            }
            if (any) status << L"   (" << total / (1024 * 1024) << L" MiB)";
            else status << L"No video is reading through the cache";
            rows.back().description = status.str();
        }
        add.buttons(SettingId::FileTypes, -1, L"Open videos with QuadDeck from Explorer",
                    {L"Register\x2026", L"Remove"});
        rows.back().description = associationNote(fileTypes_);
        // Short labels, so their buttons stay on their lines; what they keep
        // is said under them.
        add.buttons(SettingId::Style, -1, L"Visual preset", {L"Load…", L"Save…"});
        rows.back().description = L"Layout, view and shader; no videos.";
        add.buttons(SettingId::VideoSets, -1, L"Video sets",
                    {captionWithKey(L"Show", KeyAction::VideoSets),
                     captionWithKey(L"Add what plays", KeyAction::AddVideoSet)});
        rows.back().description = L"Videos played together, in their layout.";

        // What each does in a line; the rest in its hint.
        add.header(L"Lists and Emby");
        add.toggle(SettingId::OwnFolderSorts, -1, L"Each folder keeps its own sort and All videos", ownFolderSorts_);
        rows.back().description = L"When off, every folder uses the sort and All videos chosen last.";
        rows.back().hint = L"Emby and F6 folders show the sort last chosen in them, and All videos only where it was "
                           L"turned on in them. A folder never sorted shows the sort chosen last.";
        add.toggle(SettingId::ExternalSubtitleFilter, -1, L"Filter by external subtitles", externalSubtitleFilter_);
        rows.back().description = L"Adds an External subs button to the F6 and Emby toolbars.";
        rows.back().hint = L"While the button is lit, only videos with a subtitle file beside them are listed; "
                           L"folders stay.";
        add.toggle(SettingId::EmbyDeleteAllowed, -1, L"Delete videos from the Emby server", embyDeleteEnabled_);
        rows.back().description = L"Right-click a video to delete its files from the server's disk. Favorites are kept.";
        rows.back().hint = L"A favorite, and an episode of a favorite series or season, is never deleted.";
        // Only where pictures are kept: an App with no folder named has
        // none to clear.
        if (!embyImageCacheRoot_.empty()) {
            add.buttons(SettingId::EmbyPictureCache, -1, L"Emby pictures on disk", {L"Clear"});
            rows.back().description = embyImageCacheNote();
        }
        break;
    }

    case SettingsTab::Keys:
        appendKeyRows(rows);
        break;
    }
    return rows;
}

App::ListRowMarks App::listRowMarks() const {
    ListRowMarks marks;
    for (std::size_t pane = 0; pane < embyPanes_.size(); ++pane) {
        if (!embyPaneAccountMatches(pane) || embyPanes_[pane]->itemId.empty()) continue;
        const auto& state = *embyPanes_[pane];
        const int position = static_cast<int>(positionForPane(pane));
        const auto mark = [position](std::map<std::string, int>& marked, const std::string& id) {
            if (id.empty()) return;
            const auto [entry, added] = marked.try_emplace(id, position);
            if (!added) entry->second = std::min(entry->second, position);
        };
        mark(marks.embyPlaying, state.itemId);
        // Its folders: those the list and the item's reply named at once,
        // then every one above it once the server has said.
        for (const auto* id : {&state.parentId, &state.seasonId, &state.seriesId}) mark(marks.embyHolding, *id);
        if (const auto known = embyPlayingAncestors_.find(state.itemId); known != embyPlayingAncestors_.end()) {
            for (const auto& id : known->second) mark(marks.embyHolding, id);
        }
    }
    const double timeline = clock_.position();
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        if (!sources_[pane] || !sources_[pane]->ready()) continue;
        const double length = sources_[pane]->duration();
        const auto place = static_cast<std::size_t>(positionForPane(pane));
        if (length > 0.0 && place < marks.playheads.size()) {
            marks.playheads[place] =
                static_cast<float>(std::clamp(mappedSourceTime(pane, timeline) / length, 0.0, 1.0));
        }
    }
    marks.localPlaying.fill(-1);
    marks.localHolding.fill(-1);
    marks.localPositions.fill(-1);
    if (browserSource_ == BrowserSource::Local) {
        for (std::size_t pane = 0; pane < paths_.size(); ++pane) {
            const auto& path = paths_[pane];
            if (localListCovers(path)) {
                marks.localPlaying[pane] = localEntryIndex(localList_, path);
            } else if (const int folder = localFolderHolding(localFolders_, path); folder >= 0) {
                marks.localHolding[pane] = kLocalFolderParam - folder;
            }
            if (marks.localPlaying[pane] >= 0 || marks.localHolding[pane] != -1) {
                marks.localPositions[pane] = static_cast<int>(positionForPane(pane));
            }
        }
    }
    marks.embyOrder = embyShownOrder();
    // All libraries must finish before an item's provenance or final
    // position is known. Opening a partial result would retire the
    // remaining replies and leave Back with an incomplete search.
    marks.embyItemsEnabled =
        !(embyLoading_ && !embyPages_.empty() && embyPages_.back().kind == EmbyPage::Kind::Search);
    return marks;
}

void App::fillListRow(PanelRow& row, const ListRowMarks& marks) const {
    if (row.id == SettingId::SubtitleLine) fillSubtitleLineRow(row);
    else if (row.id == SettingId::LocalItem) fillLocalRowContent(row, marks);
    else fillEmbyRowContent(row, marks);
}

// The builders' rows with their lists' runs: handed back for
// refreshPanelGeometry, or put in and filled, every row whole.
std::vector<PanelRow> App::withListRuns(std::vector<PanelRow> rows, std::vector<PanelListRun> listRuns,
                                        std::vector<PanelListRun>* runs) const {
    if (runs) {
        *runs = std::move(listRuns);
        return rows;
    }
    if (listRuns.empty()) return rows;
    auto all = panelRowsWithRuns(std::move(rows), listRuns);
    const auto marks = listRowMarks();
    for (const auto& run : listRuns) {
        for (std::size_t index = run.at; index < run.at + run.rowCount() && index < all.size(); ++index) {
            fillListRow(all[index], marks);
        }
    }
    return all;
}

// This frame's rows into panelRows_. While the lists keep their shape --
// the same runs in the same places -- their rows stay as they are and only
// the others are replaced, so a long list costs a frame nothing for the rows
// it does not show. Those filled last frame go back to bare here; the ones
// near the screen are filled again once laid out (fillListWindow), from
// whatever their entries hold now.
void App::composePanelRows(std::vector<PanelRow> rows, std::vector<PanelListRun> runs) {
    // The subtitle browser's list, which ends its sheet, grows a few lines at
    // a time while a stream is read. A bare row says only which line it is,
    // so the new ones go behind those there are.
    if (runs.size() == 1 && panelRuns_.size() == 1 && runs[0].id == SettingId::SubtitleLine &&
        runs[0].entries > panelRuns_[0].entries && runs[0].at == panelRuns_[0].at && rows.size() == runs[0].at &&
        panelRows_.size() == panelRuns_[0].at + panelRuns_[0].rowCount()) {
        PanelListRun grown = panelRuns_[0];
        grown.entries = runs[0].entries;
        if (runs[0].sameShape(grown)) {
            for (std::size_t index = panelRuns_[0].rowCount(); index < runs[0].rowCount(); ++index) {
                panelRows_.push_back(runs[0].bareRow(index));
            }
            panelRuns_[0] = std::move(grown);
        }
    }
    std::size_t listed = 0;
    for (const auto& run : runs) listed += run.rowCount();
    const bool keep = !runs.empty() && runs.size() == panelRuns_.size() &&
        rows.size() + listed == panelRows_.size() &&
        std::equal(runs.begin(), runs.end(), panelRuns_.begin(), [](const PanelListRun& left, const PanelListRun& right) {
            return left.at == right.at && left.sameShape(right);
        });
    if (!keep) {
        panelRows_ = panelRowsWithRuns(std::move(rows), runs);
        panelRuns_ = std::move(runs);
        panelFilledRows_.clear();
        return;
    }
    std::size_t next = 0;
    forEachRowOutsideRuns(panelRows_.size(), panelRuns_, [&](std::size_t index) {
        panelRows_[index] = std::move(rows[next++]);
    });
    for (const std::size_t index : panelFilledRows_) {
        for (const auto& run : panelRuns_) {
            if (!run.contains(index)) continue;
            panelRows_[index] = run.bareRow(index - run.at);
            break;
        }
    }
    panelFilledRows_.clear();
}

// The bare list rows the sheet shows, and a screen above and below so a
// scroll finds them filled: an Item or Tiles row's height does not depend on
// its text, so the layout made without it stands and only their parts are
// placed now. The content's rows follow each other down, so the search
// starts at the first one reaching the band and ends below it.
void App::fillListWindow(const ListRowMarks& marks) {
    if (panelRuns_.empty()) return;
    const auto& content = panelLayout_.content;
    const float margin = content.height;
    const float top = content.y - margin;
    const float bottom = std::max(content.bottom() + margin, panelLayout_.shown.bottom());
    const std::size_t count = std::min(panelRows_.size(), panelLayout_.rows.size());
    for (std::size_t i = panelFirstRowReaching(panelLayout_, top); i < count; ++i) {
        auto& geometry = panelLayout_.rows[i];
        if (geometry.row.y > bottom) break;
        const auto run = std::find_if(panelRuns_.begin(), panelRuns_.end(),
                                      [i](const PanelListRun& candidate) { return candidate.contains(i); });
        if (run == panelRuns_.end()) continue;
        auto& row = panelRows_[i];
        // From bare, whatever the row was given since it was composed.
        if (!row.contentPending) row = run->bareRow(i - run->at);
        fillListRow(row, marks);
        panelRowParts(geometry, row, uiScale_);
        panelFilledRows_.push_back(i);
    }
}

// The videos being played, marked on the scrollbar where the list shows
// them or a folder they are in, near the screen or not: found by the
// entries the list's runs name, so no row is filled for it. One mark per
// entry, in the colour its row or tile is marked in -- a file in two panes
// the first one's -- in the rows' order and then the videos' places on the
// screen.
void App::placePanelScrollMarks(const ListRowMarks& marks) {
    panelScrollMarks_.clear();
    if (!panelLayout_.scrollbar.visible()) return;
    struct Found {
        std::size_t row;
        int param;
        int position;
    };
    std::vector<Found> found;
    const auto mark = [&](SettingId id, int param, int position) {
        if (const auto row = panelListRowOf(panelRuns_, id, param)) found.push_back({*row, param, position});
    };
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        if (marks.localPlaying[pane] >= 0) mark(SettingId::LocalItem, marks.localPlaying[pane], marks.localPositions[pane]);
        if (marks.localHolding[pane] != -1) mark(SettingId::LocalItem, marks.localHolding[pane], marks.localPositions[pane]);
    }
    const bool embyListed = std::any_of(panelRuns_.begin(), panelRuns_.end(),
                                        [](const PanelListRun& run) { return run.id == SettingId::EmbyItem; });
    if (embyListed && !marks.embyPlaying.empty()) {
        // Wherever the item or a folder holding it appears: Continue
        // watching and the list below it.
        const auto look = [&](const std::vector<emby::Item>& items, int shelf) {
            for (std::size_t index = 0; index < items.size(); ++index) {
                const int place = marks.embyPlace(items[index].id);
                if (place < 0) continue;
                mark(SettingId::EmbyItem,
                     shelf >= 0 ? embyShelfParam(static_cast<std::size_t>(shelf), index) : static_cast<int>(index),
                     place);
            }
        };
        embyForEachShelf([&](const std::vector<emby::Item>& items, std::size_t shelf) {
            look(items, static_cast<int>(shelf));
        });
        look(embyItems_, -1);
    }
    if (subtitleBrowserFace() && subtitleBrowser_.at) {
        if (const auto current = subtitleListPlace(subtitleBrowser_.list.entries(), *subtitleBrowser_.at)) {
            mark(SettingId::SubtitleLine, static_cast<int>(*current), sheetPosition());
        }
    }
    const auto byRowAndPlace = [](const Found& left, const Found& right) {
        return std::tie(left.row, left.position, left.param) < std::tie(right.row, right.position, right.param);
    };
    std::sort(found.begin(), found.end(), byRowAndPlace);
    // The first of an entry's marks in its row is the lowest place's.
    std::vector<Found> kept;
    for (const auto& candidate : found) {
        const bool seen = std::any_of(kept.begin(), kept.end(), [&](const Found& other) {
            return other.row == candidate.row && other.param == candidate.param;
        });
        if (!seen) kept.push_back(candidate);
    }
    for (const auto& entry : kept) {
        const float y = panelScrollMarkY(panelLayout_, entry.row, uiScale_);
        if (y >= 0.0F) panelScrollMarks_.push_back({y, entry.position, panelScrollCentring(panelLayout_, entry.row)});
    }
}

std::vector<std::size_t> App::listRowsShowing(std::size_t pane) const {
    if (pane >= kMaxPanes || panelRuns_.empty()) return {};
    std::vector<std::size_t> playing;
    std::vector<std::size_t> holding;
    const auto add = [&](std::vector<std::size_t>& rows, SettingId id, int param) {
        if (const auto row = panelListRowOf(panelRuns_, id, param)) rows.push_back(*row);
    };
    const auto& path = paths_[pane];
    if (browserSource_ == BrowserSource::Local) {
        if (localListCovers(path)) {
            if (const int index = localEntryIndex(localList_, path); index >= 0) add(playing, SettingId::LocalItem, index);
        } else if (const int folder = localFolderHolding(localFolders_, path); folder >= 0) {
            add(holding, SettingId::LocalItem, kLocalFolderParam - folder);
        }
    } else if (embyPaneAccountMatches(pane) && !embyPanes_[pane]->itemId.empty()) {
        // As listRowMarks marks it: the item, then the folders the list and
        // the item's reply named, and those the server has said are above.
        const auto& state = *embyPanes_[pane];
        std::vector<std::string> folders{state.parentId, state.seasonId, state.seriesId};
        if (const auto known = embyPlayingAncestors_.find(state.itemId); known != embyPlayingAncestors_.end()) {
            folders.insert(folders.end(), known->second.begin(), known->second.end());
        }
        const auto look = [&](const std::vector<emby::Item>& items, int shelf) {
            for (std::size_t index = 0; index < items.size(); ++index) {
                const auto& id = items[index].id;
                if (id.empty()) continue;
                const int param = shelf >= 0 ? embyShelfParam(static_cast<std::size_t>(shelf), index)
                                             : static_cast<int>(index);
                if (id == state.itemId) add(playing, SettingId::EmbyItem, param);
                else if (std::find(folders.begin(), folders.end(), id) != folders.end()) add(holding, SettingId::EmbyItem, param);
            }
        };
        embyForEachShelf([&](const std::vector<emby::Item>& items, std::size_t shelf) {
            look(items, static_cast<int>(shelf));
        });
        look(embyItems_, -1);
    }
    return playing.empty() ? holding : playing;
}

void App::followStepInList(std::size_t pane, bool asked) {
    if (pane >= kMaxPanes || !settingsOpen_ || !embyBrowserOpen_) return;
    if (!asked) {
        // The viewer has the list in hand, or is looking elsewhere in it.
        if (panelPressArmed_ || controlDrag_ == ControlDrag::PanelScroll ||
            controlDrag_ == ControlDrag::PanelScrollbar) return;
        const auto rows = listRowsShowing(pane);
        if (std::none_of(rows.begin(), rows.end(), [&](std::size_t row) { return panelRowInView(panelLayout_, row); })) {
            return;
        }
    }
    listFollow_ = ListFollow{pane, paths_[pane], GetTickCount64() + kListFollowWaitMs};
}

// Run with the sheet laid out: the new video's row is looked for in what the
// list shows now, so a folder read for it, or a page come, finds it as soon
// as it is there. A step that changed nothing (the end of the list, a queue
// of one) lapses.
void App::applyListFollow() {
    if (!listFollow_) return;
    const auto& follow = *listFollow_;
    if (!settingsOpen_ || !embyBrowserOpen_ || GetTickCount64() > follow.until || paths_[follow.pane].empty()) {
        listFollow_.reset();
        return;
    }
    if (paths_[follow.pane] == follow.from) return;
    const auto scroll = panelFollowScroll(panelLayout_, listRowsShowing(follow.pane));
    if (!scroll) return;
    settingsScroll_ = *scroll;
    listFollow_.reset();
}

std::optional<App::HeldEntry>* App::shownHeldEntry() {
    if (!settingsOpen_ || !embyBrowserOpen_) return nullptr;
    if (browserSource_ == BrowserSource::Local) return localPendingPlay_ ? nullptr : &localHeldEntry_;
    return embyDetails_ || embyPendingPlay_ ? nullptr : &embyHeldEntry_;
}

std::wstring App::listEntryKey(int param) const {
    if (browserSource_ != BrowserSource::Local) {
        const emby::Item* item = embyParamItem(param);
        return item ? utf8ToWideText(item->id) : std::wstring();
    }
    if (param <= kLocalFolderParam) {
        const auto folder = static_cast<std::size_t>(kLocalFolderParam - param);
        return folder < localFolders_.size() ? localFolders_[folder] : std::wstring();
    }
    return param >= 0 && static_cast<std::size_t>(param) < localList_.size()
        ? localList_[static_cast<std::size_t>(param)].path : std::wstring();
}

std::optional<int> App::listEntryParam(const std::wstring& key, int beside) const {
    if (key.empty() || panelRuns_.empty()) return std::nullopt;
    std::optional<int> nearest;
    const auto consider = [&](int param) {
        // Not one the list is narrowed to leave out.
        if (!panelListRowOf(panelRuns_, panelRuns_.front().id, param)) return;
        if (!nearest || std::abs(static_cast<long long>(param) - beside) <
                            std::abs(static_cast<long long>(*nearest) - beside)) nearest = param;
    };
    if (browserSource_ == BrowserSource::Local) {
        for (std::size_t i = 0; i < localFolders_.size(); ++i) {
            if (localFolders_[i] == key) consider(kLocalFolderParam - static_cast<int>(i));
        }
        for (std::size_t i = 0; i < localList_.size(); ++i) {
            if (localList_[i].path == key) consider(static_cast<int>(i));
        }
        return nearest;
    }
    const std::string id = wideToUtf8Text(key);
    embyForEachShelf([&](const std::vector<emby::Item>& items, std::size_t shelf) {
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].id == id) consider(embyShelfParam(shelf, i));
        }
    });
    for (std::size_t i = 0; i < embyItems_.size(); ++i) {
        if (embyItems_[i].id == id) consider(static_cast<int>(i));
    }
    return nearest;
}

App::ListShape App::shownListShape(float sheetWidth) const {
    // A folder has no posters (localSetView).
    const int view = browserSource_ != BrowserSource::Local ? embyShownView() : embyBrowser_.view == 0 ? 0 : 2;
    return {sheetWidth, panelLayout_.steadyHeight, uiScale_, view};
}

void App::noteHeldEntry() {
    auto* const slot = shownHeldEntry();
    if (!slot || !*slot || panelRuns_.empty()) return;
    HeldEntry& held = **slot;
    // Only from this list's own layout, which its entry was held for.
    const auto listed = browserSource_ == BrowserSource::Local ? SettingId::LocalItem : SettingId::EmbyItem;
    if (panelRuns_.front().id != listed || held.scroll != panelLayout_.scroll || held.scroll == settingsScroll_) return;
    const float scroll = std::clamp(settingsScroll_, 0.0F, panelLayout_.maxScroll);
    const auto place = panelListPlaceAt(panelLayout_, panelRuns_, scroll, held.shape.scale);
    // Scrolled to where no entry shows, it is let go of in returnToHeldEntry.
    if (!place) return;
    held.place = *place;
    held.key = listEntryKey(place->param);
    held.atTop = scroll <= 0.0F;
    held.from = held.shape;
    held.before.reset();
    held.centre.reset();
    held.scroll = settingsScroll_;
    held.at = scroll;
}

bool App::returnToHeldEntry(float asked, const ListShape& shape) {
    auto* const slot = shownHeldEntry();
    if (!slot || !*slot || panelRuns_.empty()) return false;
    // Put elsewhere since, the list stays where it stands.
    if ((*slot)->scroll != asked) {
        slot->reset();
        return false;
    }
    const SettingId id = panelRuns_.front().id;
    // Whether `param` is still what stands for `key`; in a list changed
    // meanwhile it is looked for, and one gone leaves its place to whatever
    // has it now.
    const auto find = [&](int& param, const std::wstring& key) {
        if (listEntryKey(param) == key) return true;
        const auto found = listEntryParam(key, param);
        if (found) param = *found;
        return found.has_value();
    };
    std::optional<float> to;
    auto first = std::exchange((*slot)->centre, std::nullopt);
    if (first && subtitlePaneWithSerial(first->video)) {
        find(first->param, first->key);
        slot->reset();
        if (const auto row = panelListRowOf(panelRuns_, id, first->param); row && *row < panelLayout_.rows.size()) {
            to = panelScrollCentring(panelLayout_, *row);
        }
    } else {
        HeldEntry& held = **slot;
        if (held.key.empty()) {
            slot->reset();
            return false;
        }
        if (held.shape == shape) {
            // Nothing to go back for. The list changed, or came lower or
            // higher with the rows over it, and the entry is no longer the
            // one in view here: another is read. All of a list that fits its
            // sheet is in view, which says nothing of the entry.
            const auto at = panelListPlaceScroll(panelLayout_, panelRuns_, id, held.place, uiScale_);
            const bool there = at && listEntryKey(held.place.param) == held.key;
            if (there && (panelLayout_.maxScroll <= 0.0F || !held.at ||
                          std::abs(*at - *held.at) <= kHeldPlaceSlack)) return false;
            const auto shown = panelListPlaceAt(panelLayout_, panelRuns_, panelLayout_.scroll, uiScale_);
            // Another has its place, or it stood there: the viewer has seen
            // it go. With one before it, which the viewer chose, that one is
            // still gone back to, and only what the list shows is read again.
            const bool gone = !there || std::abs(*held.at - asked) <= kHeldPlaceSlack;
            if (!shown || (gone && !held.before)) {
                slot->reset();
                return false;
            }
            if (!held.before) held.before = static_cast<const HeldPlace&>(held);
            held.place = *shown;
            held.key = listEntryKey(shown->param);
            held.atTop = panelLayout_.scroll <= 0.0F;
            held.from = shape;
            return false;
        }
        if (held.before && held.before->from == shape) {
            HeldPlace before = std::move(*held.before);
            held.before.reset();
            if (find(before.place.param, before.key)) static_cast<HeldPlace&>(held) = std::move(before);
        }
        const bool there = find(held.place.param, held.key);
        to = held.atTop ? 0.0F : panelScrollToListPlace(panelLayout_, panelRuns_, id, held.place, uiScale_);
        // Gone, its place is read again where the list comes to stand
        // (holdListEntry), beside the one before it.
        if (!there && held.before) held.key.clear();
        else if (!there) slot->reset();
    }
    if (!to) return false;
    // A list being dragged by hand goes on from where it is put.
    panelPressScroll_ += *to - asked;
    if (*to == settingsScroll_) return false;
    settingsScroll_ = *to;
    return true;
}

void App::holdListEntry(const ListShape& shape) {
    auto* const slot = shownHeldEntry();
    if (!slot || panelRuns_.empty()) return;
    if (!*slot || (*slot)->key.empty()) {
        const auto place = panelListPlaceAt(panelLayout_, panelRuns_, panelLayout_.scroll, uiScale_);
        if (!place) {
            slot->reset();
            return;
        }
        if (!*slot) slot->emplace();
        HeldEntry& held = **slot;
        held.place = *place;
        held.key = listEntryKey(place->param);
        held.atTop = panelLayout_.scroll <= 0.0F;
        held.from = shape;
    }
    HeldEntry& held = **slot;
    held.scroll = settingsScroll_;
    held.shape = shape;
    held.at = panelListPlaceScroll(panelLayout_, panelRuns_, panelRuns_.front().id, held.place, uiScale_);
}

void App::centreFirstVideo(std::size_t pane, int param, std::wstring key) {
    if (!settingsOpen_ || !embyBrowserOpen_ || !anyPaneLoaded()) return;
    noteHeldEntry();
    const bool local = browserSource_ == BrowserSource::Local;
    auto& slot = local ? localHeldEntry_ : embyHeldEntry_;
    // The list's own place, also under the information page it was opened
    // from: the list comes to it when that closes.
    const float scroll = local ? settingsScroll_ : embyListPlace();
    if (!slot || slot->scroll != scroll) {
        slot.emplace();
        slot->scroll = scroll;
    }
    slot->centre = HeldEntry::Centre{param, std::move(key), subtitleSerial_[pane]};
}

void App::refreshPanelGeometry(const RECT& client) {
    const float clientWidth = static_cast<float>(client.right);
    // The whole window with nothing playing, docked at the right beside a
    // video.
    const float sheetWidth = sheetDocked() ? embyDockWidth(clientWidth) : clientWidth;
    if (chooserFades()) {
        const SheetFrame frame = sheetFrame(static_cast<float>(client.bottom));
        const float scroll = panelLayout_.scroll;
        settingsPanelLayoutInto(panelLayout_, clientWidth, static_cast<float>(client.bottom), uiScale_, panelRows_,
                                scroll, settingsAlpha_, {}, sheetWidth, captionInset(), 0, &frame);
        layoutPanelMenu();
        return;
    }
    noteHeldEntry();
    refreshSubtitleBrowser();
    SheetFrame frame = sheetFrame(static_cast<float>(client.bottom));
    if (subtitleBrowserFace()) frame.transcript = &subtitleBrowser_.list;
    // Every frame: the rows but a browser list's, which come as runs and
    // whose rows stay while the list keeps its shape.
    std::vector<PanelListRun> runs;
    auto rows = buildSettingsRows(sheetWidth, &runs);
    // Saved sets are grouped on cards. The transcript uses the whole list width.
    PanelMetrics metrics{};
    metrics.cards = videoSetsFaceShown();
    if (metrics.cards) {
        metrics.cardGap = 6.0F;
        metrics.cardPad = 10.0F;
        metrics.cardEdge = 8.0F;
    }
    if (subtitleBrowserFace()) {
        metrics.itemRow = 34.0F;
        metrics.itemTwoLineRow = 51.0F;
    }
    const float rowWidth = panelRowsSpan(sheetWidth, uiScale_, frame.column).width;
    // A note on a card is narrower by the card's padding; a pinned one, or
    // one standing on none, has the content's width.
    const float cardRowWidth = std::max(0.0F, rowWidth - 2.0F * panelCardInset(uiScale_, metrics));
    for (auto& row : rows) {
        if (row.kind == PanelRowKind::MediaDetail) {
            overlay_.measureMediaDetail(row, panelRowSpan(row, sheetWidth, uiScale_, frame.column).width, uiScale_);
        }
        if (row.kind == PanelRowKind::Note && row.wrapNote) {
            overlay_.measureWrappedNote(row, metrics.cards && panelRowStandsOnCard(row)
                                                 ? cardRowWidth : panelRowSpan(row, sheetWidth, uiScale_, frame.column).width,
                                        uiScale_);
        }
        // A compact row's buttons, a toolbar's and a page's seasons are their
        // captions' width.
        if ((row.kind == PanelRowKind::Buttons && (row.compact || row.toolbar)) ||
            (row.kind == PanelRowKind::Choice && row.words)) {
            overlay_.measureCaptions(row, uiScale_);
        }
    }
    composePanelRows(std::move(rows), std::move(runs));
    const auto layOut = [&] {
        settingsPanelLayoutInto(
            panelLayout_, clientWidth, static_cast<float>(client.bottom), uiScale_,
            panelRows_, settingsScroll_, settingsAlpha_, metrics, sheetWidth, captionInset(), 0, &frame);
        settingsScroll_ = std::clamp(settingsScroll_, 0.0F, panelLayout_.maxScroll);
    };
    const float asked = settingsScroll_;
    layOut();
    // A browser's list keeps its place whatever it is laid out for anew: a
    // second time where that moves it, before its rows are filled and
    // pictures or further pages are asked for.
    const ListShape shape = shownListShape(sheetWidth);
    if (returnToHeldEntry(asked, shape)) layOut();
    holdListEntry(shape);
    if (returnToSubtitlePlace()) layOut();
    panelScrollMarks_.clear();
    if (!panelRuns_.empty()) {
        const auto marks = listRowMarks();
        fillListWindow(marks);
        placePanelScrollMarks(marks);
    }
    // The next frame lays the list out where a followed step took it, or
    // the line being said.
    applyListFollow();
    applySubtitleFollow();
    if (embyBrowserOpen_ && settingsOpen_) embyRequestVisibleImages();
    if (embyBrowserOpen_ && settingsOpen_ && browserSource_ == BrowserSource::Emby) {
        embyLoadMoreNearEnd();
        embyAskPlayingAncestors();
    }
    layoutPanelMenu();
}

bool App::sheetTakesPointer() const { return settingsOpen_ && settingsAlpha_ > 0.05F; }

bool App::barOverSheetAt(POINT local) const {
    if (dockProgress_ <= 0.05F || !barLayout_.row.visible()) return false;
    const float x = static_cast<float>(local.x);
    const float y = static_cast<float>(local.y);
    if (barLayout_.volumeUpright && barLayout_[BarItem::Volume].contains(x, y)) return true;
    return scene_.seekable && barRailHandle(barLayout_[BarItem::Seek], scene_.seek01, uiScale_).contains(x, y);
}

PanelHit App::panelHitAt(POINT local) const {
    if (!sheetTakesPointer()) return {};
    if (barOverSheetAt(local)) return {PanelHitKind::Outside};
    return settingsPanelHitTest(static_cast<float>(local.x), static_cast<float>(local.y),
                                panelLayout_, panelRows_, kPanelRailInset * uiScale_);
}

void App::scrollSettingsPanel(int wheelDelta) {
    listFollow_.reset();
    endSubtitleFollow();
    settingsScroll_ = std::clamp(
        settingsScroll_ - static_cast<float>(wheelDelta) / WHEEL_DELTA * 56.0F * uiScale_,
        0.0F, panelLayout_.maxScroll);
}

void App::applyPanelSlider(int rowIndex, float fraction) {
    if (rowIndex < 0 || rowIndex >= static_cast<int>(panelRows_.size())) return;
    applyPanelSlider(panelRows_[static_cast<std::size_t>(rowIndex)], fraction);
}

void App::applyPanelSlider(const PanelRow& row, float fraction, int part) {
    fraction = std::clamp(fraction, 0.0F, 1.0F);
    switch (row.id) {
    case SettingId::MasterVolume:
        setMasterVolume(fraction * maxMasterVolume());
        break;
    case SettingId::PaneVolume:
        if (row.param >= 0) audio_.setPaneVolume(paneForPosition(static_cast<std::size_t>(row.param)), fraction);
        break;
    case SettingId::EqualizerBand:
        // A band of the graphic equalizer, or a slider of its own.
        setEqualizerGain(panelRowParam(row, part), kEqualizerRange * (2.0F * fraction - 1.0F));
        break;
    case SettingId::Vibrance:
        if (row.param >= 0 && row.param < 4) {
            const auto index = static_cast<std::size_t>(row.param);
            const float value = kVibranceMin[index] + (kVibranceMax[index] - kVibranceMin[index]) * fraction;
            switch (index) {
            case 0: smartVibrance_.intensity = value; break;
            case 1: smartVibrance_.saturationPivot = value; break;
            case 2: smartVibrance_.grayPivot = value; break;
            default: smartVibrance_.graySharpness = value; break;
            }
            smartVibrance_ = clampSmartVibranceSettings(smartVibrance_);
            renderer_.setSmartVibranceSettings(smartVibrance_);
        }
        break;
    case SettingId::SubtitleSize:
        // In steps of five per cent, so the same size can be found again.
        subtitleSettings_.size = std::round(
            (kSubtitleSizeMinimum + (kSubtitleSizeMaximum - kSubtitleSizeMinimum) * fraction) * 20.0F) / 20.0F;
        subtitleSettings_ = clampSubtitleSettings(subtitleSettings_);
        break;
    case SettingId::SubtitlePosition:
        subtitleSettings_.position = std::round(kSubtitlePositionMaximum * fraction * 100.0F) / 100.0F;
        subtitleSettings_ = clampSubtitleSettings(subtitleSettings_);
        break;
    case SettingId::VideoColor:
        // A whole step at a time, 0 in the middle of the rail.
        if (row.param >= 0 && row.param < kVideoColorControlCount) {
            const auto control = static_cast<VideoColorControl>(row.param);
            const int range = videoColorControlRange(control);
            setVideoColor(control, static_cast<int>(std::lround((2.0F * fraction - 1.0F) * static_cast<float>(range))));
        }
        break;
    default:
        break;
    }
}

void App::takePointerAndKeysForPanelMenu(bool keepTyping) {
    // A Windows menu took the capture, which ended whatever the left button
    // was doing (a right-click can open one mid-drag), and its loop took the
    // keys from the box typed into. The drawn one does both itself. A box's
    // own menu leaves it the typing, for the menu to act on, and what was
    // being composed goes into it, finished: the menu has the keys while it
    // is up, and the input method is off meanwhile (fieldSyncIme). Until
    // 2026-11-07 the composition was dropped.
    if (videoWindow_ && GetCapture() == videoWindow_) ReleaseCapture();
    pressedPanelId_ = SettingId::None;
    pressedPanelParam_ = -1;
    pressedPanelCaption_.clear();
    if (keepTyping) fieldCompleteComposition();
    else blurField();
    // One card over the picture at a time.
    // A row menu is layered over Controls. Leave the table open underneath it.
}

void App::openPanelMenu(PanelMenu menu, SettingId id, int part, int param, std::function<void(unsigned)> choose) {
    closePanelMenu();
    if (menu.items.empty() || !choose) return;
    takePointerAndKeysForPanelMenu();
    OpenPanelMenu open;
    open.menu = std::move(menu);
    open.id = id;
    open.part = part;
    open.param = param;
    open.choose = std::move(choose);
    open.openedAt = GetTickCount64();
    GetCursorPos(&open.pointer);
    if (videoWindow_) ScreenToClient(videoWindow_, &open.pointer);
    panelMenu_ = std::move(open);
    layoutPanelMenu();
}

void App::openPanelMenuAt(PanelMenu menu, POINT local, std::function<void(unsigned)> choose, bool keepTyping) {
    closePanelMenu();
    if (menu.items.empty() || !choose) return;
    takePointerAndKeysForPanelMenu(keepTyping);
    OpenPanelMenu open;
    if (menu.embyCover) open.placement = PanelMenuPlacement::EmbyDestination;
    open.menu = std::move(menu);
    open.anchor = {static_cast<float>(local.x), static_cast<float>(local.y), 0.0F, 0.0F};
    open.choose = std::move(choose);
    open.openedAt = GetTickCount64();
    open.pointer = local;
    panelMenu_ = std::move(open);
    layoutPanelMenu();
    fieldSyncIme();
}

void App::openWindowMenu(PanelMenu menu, WindowMenuAnchor anchor, std::function<void(unsigned)> choose, int pane) {
    closePanelMenu();
    if (menu.items.empty() || !choose) return;
    takePointerAndKeysForPanelMenu();
    OpenPanelMenu open;
    open.menu = std::move(menu);
    open.inSheet = false;
    open.barItem = anchor.barItem >= 0 && anchor.barItem < static_cast<int>(kBarItemCount) ? anchor.barItem : -1;
    open.pillPane = anchor.pillPane >= 0 && anchor.pillPane < static_cast<int>(kMaxPanes) ? anchor.pillPane : -1;
    if (anchor.chipPane >= 0 && anchor.chipPane < static_cast<int>(kMaxPanes) &&
        anchor.chip >= 0 && anchor.chip < static_cast<int>(kPaneChipCount)) {
        open.chipPane = anchor.chipPane;
        open.chip = anchor.chip;
    }
    open.pane = pane >= 0 && pane < static_cast<int>(kMaxPanes) ? pane : -1;
    open.placement = open.barItem >= 0 || open.pillPane >= 0 || open.chipPane >= 0 ? PanelMenuPlacement::Below
                                                             : PanelMenuPlacement::AtPoint;
    open.metrics = PanelMenuMetrics::compact();
    open.anchor = {static_cast<float>(anchor.point.x), static_cast<float>(anchor.point.y), 0.0F, 0.0F};
    open.choose = std::move(choose);
    open.openedAt = GetTickCount64();
    GetCursorPos(&open.pointer);
    if (videoWindow_) ScreenToClient(videoWindow_, &open.pointer);
    // As long as a Windows menu waits under a resting pointer to open a
    // submenu or close one the pointer has left.
    DWORD delay = 400;
    if (SystemParametersInfoW(SPI_GETMENUSHOWDELAY, 0, &delay, 0)) open.delay = std::min<ULONGLONG>(delay, 2000);
    panelMenu_ = std::move(open);
    layoutPanelMenu();
}

void App::closePanelMenu() {
    panelMenu_.reset();
    // Back on for a box's menu closed over the box still typed into.
    fieldSyncIme();
}

OverlayRect App::windowMenuBounds() const {
    RECT client{};
    if (!videoWindow_ || !GetClientRect(videoWindow_, &client)) return {};
    // Under the caption's strip whether or not it is up: up, a press there
    // is the frame's (WM_NCHITTEST), and a menu opened while it was down
    // would come to lie under it.
    const float height = static_cast<float>(client.bottom);
    const float top = std::min(captionInset(), height);
    return {0.0F, top, static_cast<float>(client.right), height - top};
}

OverlayRect App::panelMenuBounds() const {
    if (panelMenu_ && !panelMenu_->inSheet) return windowMenuBounds();
    const auto& sheet = panelLayout_.sheet;
    if (!sheet.visible()) return {};
    // Below the caption's strip, which stands over the sheet's column.
    const float top = std::clamp(captionInset(), sheet.y, sheet.bottom());
    return {sheet.x, top, sheet.width, sheet.bottom() - top};
}

void App::layoutPanelMenu() {
    if (!panelMenu_) return;
    auto& open = *panelMenu_;
    if (open.inSheet && !sheetTakesPointer()) {
        closePanelMenu();
        return;
    }
    if (open.inSheet && open.id != SettingId::None) {
        // The rows are rebuilt every frame: the button is looked for again,
        // by what it is rather than by its place in the list.
        open.anchorRow = -1;
        for (std::size_t i = 0; i < panelRows_.size() && i < panelLayout_.rows.size(); ++i) {
            if (panelRows_[i].id != open.id || (open.param >= 0 && panelRows_[i].param != open.param)) continue;
            const auto& parts = panelLayout_.rows[i].parts;
            if (open.part >= 0 && open.part < static_cast<int>(parts.size()) &&
                parts[static_cast<std::size_t>(open.part)].visible()) {
                open.anchor = parts[static_cast<std::size_t>(open.part)];
                open.anchorRow = static_cast<int>(i);
            }
            break;
        }
        if (open.anchorRow < 0) {
            closePanelMenu();
            return;
        }
        // Nor does it hang from a button moved out of the band it is shown
        // in -- the window made shorter under it, the page reflowed.
        const OverlayRect& band = open.anchorRow == panelLayout_.stripRow ? panelLayout_.header
            : open.anchorRow < static_cast<int>(panelLayout_.pinnedRows) ? panelLayout_.pinned : panelLayout_.content;
        if (open.anchor.bottom() <= band.y || open.anchor.y >= band.bottom()) {
            closePanelMenu();
            return;
        }
    }
    if (!open.inSheet && !open.menu.items.empty() && open.menu.items.front().skipOffer) {
        const auto button = std::find_if(paneSkipRects_.begin(), paneSkipRects_.end(),
                                         [](const OverlayRect& box) { return box.visible(); });
        if (button == paneSkipRects_.end()) {
            closePanelMenu();
            return;
        }
        open.anchor = *button;
        open.placement = PanelMenuPlacement::Below;
    } else if (!open.inSheet && (open.barItem >= 0 || open.pillPane >= 0 || open.chipPane >= 0)) {
        // A bar button, a pane's number or a key on its strip, looked for
        // again as the sheet's button is: the menu goes with it -- the bar
        // narrowed past it, the pane closed.
        const OverlayRect button = open.barItem >= 0 ? barKeyAnchor(barLayout_, static_cast<BarItem>(open.barItem))
            : open.pillPane >= 0 ? paneChrome_[static_cast<std::size_t>(open.pillPane)].pill
            : paneChrome_[static_cast<std::size_t>(open.chipPane)].chips[static_cast<std::size_t>(open.chip)];
        if (!button.visible()) {
            closePanelMenu();
            return;
        }
        open.anchor = button;
    }
    const OverlayRect bounds = panelMenuBounds();
    std::vector<float> labelWidths;
    std::vector<float> shortcutWidths;
    overlay_.measurePanelMenu(open.menu.items, uiScale_, labelWidths, shortcutWidths);
    open.layout = panelMenuLayout(open.menu.items, labelWidths, shortcutWidths, open.anchor, bounds,
                                  uiScale_, open.layout.scroll, open.placement, open.metrics);
    // Each submenu beside the line it opened from; with those past it, it
    // closes when that line has been scrolled out of its card's view.
    for (std::size_t depth = 1; depth <= open.submenus.size(); ++depth) {
        const OverlayRect from = panelSubmenuAnchor(open.layoutAt(depth - 1), open.submenus[depth - 1].from);
        if (!from.visible()) {
            closePanelSubmenus(depth - 1);
            break;
        }
        const auto& items = open.itemsAt(depth);
        overlay_.measurePanelMenu(items, uiScale_, labelWidths, shortcutWidths);
        auto& submenu = open.submenus[depth - 1];
        submenu.layout = panelMenuLayout(items, labelWidths, shortcutWidths, from, bounds, uiScale_,
                                         submenu.layout.scroll, PanelMenuPlacement::Beside, open.metrics);
    }
}

void App::closePanelSubmenus(std::size_t depth) {
    if (!panelMenu_ || panelMenu_->submenus.size() <= depth) return;
    auto& open = *panelMenu_;
    open.submenus.resize(depth);
    open.keyDepth = std::min(open.keyDepth, depth);
    if (open.pressedDepth > depth) {
        open.pressed = -1;
        open.pressedDepth = 0;
    }
    if (open.restDepth > depth) open.restSince = 0;
}

void App::openPanelSubmenu(std::size_t depth, int index, bool byKeyboard) {
    if (!panelMenu_) return;
    auto& open = *panelMenu_;
    if (depth > open.submenus.size()) return;
    const auto& items = open.itemsAt(depth);
    if (index < 0 || index >= static_cast<int>(items.size())) return;
    const auto& item = items[static_cast<std::size_t>(index)];
    if (item.kind != PanelMenuItemKind::Submenu || !panelMenuSelectable(item)) return;
    open.restSince = 0;
    open.highlightedAt(depth) = index;
    // A line at the edge of a card cut to a short window, lit though less
    // than half of it shows, comes into view first: a submenu hangs only
    // from a line in view.
    open.layoutAt(depth).scroll = panelMenuScrollToShow(open.layoutAt(depth), index);
    const bool opened = depth == open.submenus.size() || open.submenus[depth].from != index;
    if (opened) {
        closePanelSubmenus(depth);
        open.submenus.push_back({index, {}, -1, GetTickCount64()});
    }
    if (byKeyboard) {
        open.keyDepth = depth + 1;
        open.highlightedAt(depth + 1) = panelMenuStep(open.itemsAt(depth + 1), -1, 1);
    }
    layoutPanelMenu();
    // Laid out, a card cut to its room is known: it opens at what is ticked.
    // The layout may have closed the menu.
    if ((!opened && !byKeyboard) || !panelMenu_ || panelMenu_->submenus.size() <= depth) return;
    auto& laid = *panelMenu_;
    const int ticked = panelMenuOpeningLine(laid.layoutAt(depth + 1), laid.itemsAt(depth + 1));
    if (ticked < 0) return;
    laid.layoutAt(depth + 1).scroll = panelMenuScrollToCentre(laid.layoutAt(depth + 1), ticked);
    if (byKeyboard) laid.highlightedAt(depth + 1) = ticked;
    layoutPanelMenu();
}

int App::panelMenuCardAt(POINT local) const {
    if (!panelMenu_) return -1;
    const auto& open = *panelMenu_;
    const float x = static_cast<float>(local.x);
    const float y = static_cast<float>(local.y);
    // The deepest first: a submenu's card lies over the edge of the one it
    // opened from.
    for (std::size_t depth = open.submenus.size() + 1; depth-- > 0;) {
        if (open.layoutAt(depth).card.contains(x, y)) return static_cast<int>(depth);
    }
    return -1;
}

OverlayHit App::panelMenuAnchorHit() const {
    if (!panelMenu_ || panelMenu_->inSheet) return {};
    if (panelMenu_->barItem >= 0) return {OverlayHitKind::BarItem, -1, panelMenu_->barItem};
    if (panelMenu_->pillPane >= 0) return {OverlayHitKind::PanePill, panelMenu_->pillPane, -1};
    if (panelMenu_->chipPane >= 0) return {OverlayHitKind::PaneChip, panelMenu_->chipPane, panelMenu_->chip};
    return {};
}

bool App::wheelZoomRow(int wheelDelta) {
    const auto keyOf = [this](unsigned command) {
        const auto& items = panelMenu_->menu.items;
        const auto found = std::find_if(items.begin(), items.end(), [&](const PanelMenuItem& item) {
            return item.kind == PanelMenuItemKind::Segment && item.command == command;
        });
        return found == items.end() ? -1 : static_cast<int>(found - items.begin());
    };
    const int key = keyOf(CmdZoomIn);
    if (key < 0 || panelMenuCardAt(panelMenu_->pointer) != 0) return false;
    const OverlayRect line = panelMenu_->layout.items[static_cast<std::size_t>(key)];
    const auto y = static_cast<float>(panelMenu_->pointer.y);
    if (!line.visible() || y < line.y || y >= line.bottom()) return false;
    wheelDeltaRemainder_ += wheelDelta;
    const int notches = wheelDeltaRemainder_ / WHEEL_DELTA;
    wheelDeltaRemainder_ %= WHEEL_DELTA;
    // Each press opens the menu again, its keys greyed as they then are.
    for (int left = std::abs(notches); left > 0 && panelMenu_; --left) {
        choosePanelMenuItem(keyOf(notches > 0 ? CmdZoomIn : CmdZoomOut));
    }
    return true;
}

void App::scrollPanelMenu(int wheelDelta) {
    if (!panelMenu_) return;
    if (wheelZoomRow(wheelDelta)) return;
    auto& open = *panelMenu_;
    // The card under the pointer, or else the one the keys are in.
    const int card = panelMenuCardAt(open.pointer);
    const std::size_t depth = card >= 0 ? static_cast<std::size_t>(card) : std::min(open.keyDepth, open.submenus.size());
    if (open.layoutAt(depth).maxScroll <= 0.0F) return;
    // No submenu hangs from a line scrolling away.
    closePanelSubmenus(depth);
    // Two lines a notch.
    open.layoutAt(depth).scroll -= static_cast<float>(wheelDelta) / WHEEL_DELTA * 2.0F * open.metrics.itemHeight * uiScale_;
    layoutPanelMenu();
    if (!panelMenu_) return;
    // The line under the pointer is another one now, and only it may open
    // a submenu: the one the pointer rested on before has moved away.
    auto& scrolled = *panelMenu_;
    const int line = panelMenuItemAt(scrolled.layoutAt(depth), scrolled.itemsAt(depth),
                                     static_cast<float>(scrolled.pointer.x), static_cast<float>(scrolled.pointer.y));
    scrolled.highlightedAt(depth) = line;
    scrolled.restSince = 0;
    if (card >= 0) panelMenuRest(depth, line);
}

void App::panelMenuHover(POINT local) {
    if (!panelMenu_) return;
    auto& open = *panelMenu_;
    if (local.x == open.pointer.x && local.y == open.pointer.y) return;
    open.pointer = local;
    const int card = panelMenuCardAt(local);
    // Lines go dark where the pointer is not. A submenu stays open, its
    // line lit, as in a Windows menu.
    for (std::size_t depth = 0; depth <= open.submenus.size(); ++depth) {
        if (static_cast<int>(depth) != card) open.highlightedAt(depth) = -1;
    }
    if (card < 0) {
        open.restSince = 0;
        return;
    }
    const auto depth = static_cast<std::size_t>(card);
    const auto& items = open.itemsAt(depth);
    const int line = panelMenuItemAt(open.layoutAt(depth), items, static_cast<float>(local.x),
                                     static_cast<float>(local.y));
    open.highlightedAt(depth) = line;
    open.keyDepth = depth;
    panelMenuRest(depth, line);
}

void App::panelMenuRest(std::size_t depth, int line) {
    if (!panelMenu_ || depth > panelMenu_->submenus.size()) return;
    auto& open = *panelMenu_;
    const auto& items = open.itemsAt(depth);
    // Resting on a submenu's line opens it; on another line of a card whose
    // submenu is open, closes that. On the open one's line, or between
    // lines, nothing waits.
    const bool opener = depth < open.submenus.size() && open.submenus[depth].from == line;
    if (line < 0 || line >= static_cast<int>(items.size()) || opener) {
        open.restSince = 0;
        return;
    }
    int wanted = -1;
    if (items[static_cast<std::size_t>(line)].kind == PanelMenuItemKind::Submenu) {
        wanted = line;
    } else if (depth == open.submenus.size()) {
        open.restSince = 0;
        return;
    }
    if (open.restSince == 0 || open.restDepth != depth || open.restLine != wanted) {
        open.restDepth = depth;
        open.restLine = wanted;
        open.restSince = std::max<ULONGLONG>(GetTickCount64(), 1);
    }
}

void App::panelMenuTick() {
    if (!panelMenu_ || panelMenu_->restSince == 0) return;
    auto& open = *panelMenu_;
    if (GetTickCount64() - open.restSince < open.delay) return;
    const std::size_t depth = open.restDepth;
    const int line = open.restLine;
    open.restSince = 0;
    if (line >= 0) openPanelSubmenu(depth, line, false);
    else closePanelSubmenus(depth);
}

void App::panelMenuPress(POINT local) {
    if (!panelMenu_) return;
    auto& open = *panelMenu_;
    const int card = panelMenuCardAt(local);
    if (card < 0) {
        // Anywhere else a press only closes it, as a Windows menu's does:
        // on its own button too, which would otherwise open it again.
        closePanelMenu();
        return;
    }
    if (panelMenuJustMoved()) return;
    const auto depth = static_cast<std::size_t>(card);
    open.pressing = true;
    open.pressedDepth = depth;
    open.pressedAt = local;
    open.pressed = panelMenuItemAt(open.layoutAt(depth), open.itemsAt(depth), static_cast<float>(local.x),
                                   static_cast<float>(local.y));
    if (open.pressed >= 0) {
        open.highlightedAt(depth) = open.pressed;
        open.keyDepth = depth;
    }
    // Its release comes here wherever it is let go, off the window too.
    if (videoWindow_) SetCapture(videoWindow_);
    // A submenu's line opens under a press at once, without the delay.
    if (open.pressed >= 0) openPanelSubmenu(depth, open.pressed, false);
}

void App::panelMenuRelease(POINT local) {
    if (!panelMenu_) return;
    auto& open = *panelMenu_;
    const bool pressing = open.pressing;
    const int pressed = open.pressed;
    const std::size_t pressedDepth = open.pressedDepth;
    open.pressing = false;
    open.pressed = -1;
    if (videoWindow_ && GetCapture() == videoWindow_) ReleaseCapture();
    if (!panelMenu_ || !pressing) return;
    // Let go on the submenu's line it was pressed on -- or where it was
    // pressed, that line scrolled into view from under it -- the press
    // opened that submenu and the release chooses nothing, not a line of
    // its card wherever that stands. Dragged into the card, it chooses there.
    if (pressedDepth <= open.submenus.size() && pressed >= 0 &&
        pressed < static_cast<int>(open.itemsAt(pressedDepth).size()) &&
        open.itemsAt(pressedDepth)[static_cast<std::size_t>(pressed)].kind == PanelMenuItemKind::Submenu &&
        ((local.x == open.pressedAt.x && local.y == open.pressedAt.y) ||
         open.layoutAt(pressedDepth).items[static_cast<std::size_t>(pressed)].contains(static_cast<float>(local.x),
                                                                                        static_cast<float>(local.y)))) {
        return;
    }
    // Let go on an item, wherever on the menu the press was.
    const int card = panelMenuCardAt(local);
    if (card < 0) return;
    const auto depth = static_cast<std::size_t>(card);
    const int index = panelMenuItemAt(panelMenu_->layoutAt(depth), panelMenu_->itemsAt(depth),
                                      static_cast<float>(local.x), static_cast<float>(local.y));
    if (index >= 0) choosePanelMenuItem(index, depth);
}

void App::panelMenuRightClick(POINT local) {
    layoutPanelMenu();
    if (!panelMenu_) return;
    // The right button chooses as the left does, as it did in the Windows
    // menus these replace; off the cards it only closes the menu.
    const int card = panelMenuCardAt(local);
    if (card < 0) {
        closePanelMenu();
        return;
    }
    if (panelMenuJustMoved()) return;
    const auto depth = static_cast<std::size_t>(card);
    const int index = panelMenuItemAt(panelMenu_->layoutAt(depth), panelMenu_->itemsAt(depth),
                                      static_cast<float>(local.x), static_cast<float>(local.y));
    if (index >= 0) choosePanelMenuItem(index, depth);
}

// A card an answer has just laid out anew somewhere else takes no press for
// a moment: one made then was on its way to the line that stood there.
bool App::panelMenuJustMoved() const {
    return panelMenu_ && panelMenu_->movedAt != 0 && GetTickCount64() - panelMenu_->movedAt < GetDoubleClickTime();
}

void App::panelMenuKey(WPARAM key) {
    if (!panelMenu_) return;
    auto& open = *panelMenu_;
    // The keys take over from a pointer resting on a line.
    open.restSince = 0;
    const std::size_t depth = std::min(open.keyDepth, open.submenus.size());
    open.keyDepth = depth;
    const auto& items = open.itemsAt(depth);
    const int lit = open.highlightedAt(depth);
    const bool onItem = lit >= 0 && lit < static_cast<int>(items.size());
    const bool onSegment = onItem && items[static_cast<std::size_t>(lit)].kind == PanelMenuItemKind::Segment;
    const bool onSubmenu = onItem && items[static_cast<std::size_t>(lit)].kind == PanelMenuItemKind::Submenu &&
                           panelMenuSelectable(items[static_cast<std::size_t>(lit)]);
    // Out of a submenu, back to the line it opened from.
    const auto back = [&] {
        const int from = open.submenus[depth - 1].from;
        closePanelSubmenus(depth - 1);
        open.keyDepth = depth - 1;
        open.highlightedAt(depth - 1) = from;
    };
    switch (key) {
    case VK_ESCAPE: {
        // The deepest card closes alone, as a Windows submenu does, however
        // it was opened -- by the keys, the pointer or a press; the menu's
        // own closes the menu.
        if (open.submenus.empty()) {
            closePanelMenu();
            return;
        }
        const std::size_t deepest = open.submenus.size();
        const int from = open.submenus[deepest - 1].from;
        closePanelSubmenus(deepest - 1);
        open.keyDepth = deepest - 1;
        open.highlightedAt(deepest - 1) = from;
        break;
    }
    case VK_UP:
    case VK_DOWN:
    case VK_HOME:
    case VK_END: {
        // Walking a card closes the submenus past it.
        closePanelSubmenus(depth);
        int& line = open.highlightedAt(depth);
        line = key == VK_UP ? panelMenuRowStep(open.layoutAt(depth), items, line, -1)
             : key == VK_DOWN ? panelMenuRowStep(open.layoutAt(depth), items, line, 1)
             : key == VK_HOME ? panelMenuStep(items, -1, 1)
             : panelMenuStep(items, -1, -1);
        break;
    }
    // Along a row of segments; into a submenu and out of it, which is where
    // Left goes from the start of a row in one.
    case VK_LEFT:
    case VK_RIGHT:
        if (onSegment && !(key == VK_LEFT && depth > 0 && panelMenuRowBegins(items, lit))) {
            const int next = panelMenuStep(items, lit, key == VK_LEFT ? -1 : 1);
            if (next >= 0 && items[static_cast<std::size_t>(next)].kind == PanelMenuItemKind::Segment) {
                open.highlightedAt(depth) = next;
            }
        } else if (key == VK_RIGHT && onSubmenu) {
            openPanelSubmenu(depth, lit, true);
        } else if (key == VK_LEFT && depth > 0) {
            back();
        }
        break;
    case VK_RETURN:
    case VK_SPACE:
        // Its character is dropped (WM_CHAR), whatever the choice opens.
        if (key == VK_SPACE) menuSpaceTaken_ = true;
        if (onSubmenu) {
            openPanelSubmenu(depth, lit, true);
            break;
        }
        if (onItem) choosePanelMenuItem(lit, depth);
        return;
    default:
        // Every other key is the menu's too, and does nothing.
        return;
    }
    // A line the keyboard reaches in a card cut to a short window is
    // scrolled into view.
    if (!panelMenu_) return;
    auto& keyed = *panelMenu_;
    const std::size_t at = std::min(keyed.keyDepth, keyed.submenus.size());
    if (keyed.layoutAt(at).maxScroll > 0.0F) {
        // Home also brings the video title above the first command back into view.
        const bool title = key == VK_HOME && !keyed.itemsAt(at).empty() &&
                           keyed.itemsAt(at).front().kind == PanelMenuItemKind::Heading;
        keyed.layoutAt(at).scroll = title ? 0.0F
            : panelMenuScrollToShow(keyed.layoutAt(at), keyed.highlightedAt(at));
        layoutPanelMenu();
    }
}

void App::choosePanelMenuItem(int index, std::size_t depth) {
    if (!panelMenu_ || depth > panelMenu_->submenus.size()) return;
    const auto& items = panelMenu_->itemsAt(depth);
    if (index < 0 || index >= static_cast<int>(items.size())) return;
    const auto& item = items[static_cast<std::size_t>(index)];
    if (!panelMenuSelectable(item)) return;
    // A submenu's line opens it, and the menu stays.
    if (item.kind == PanelMenuItemKind::Submenu) {
        openPanelSubmenu(depth, index, false);
        return;
    }
    const unsigned command = item.command;
    const auto& layout = panelMenu_->layoutAt(depth);
    const POINT pointer = panelMenu_->pointer;
    ChosenMenuLine chosen{panelMenu_->layout.scroll, layout.scroll, depth > 0, std::nullopt};
    if (layout.items[static_cast<std::size_t>(index)].contains(static_cast<float>(pointer.x),
                                                                static_cast<float>(pointer.y))) {
        chosen.pointer = pointer;
    }
    // Closed first: what the choice does may open another.
    auto choose = std::move(panelMenu_->choose);
    closePanelMenu();
    chosenMenuLine_ = chosen;
    if (choose) choose(command);
    chosenMenuLine_.reset();
}

void App::activatePanelHit(const PanelHit& hit) {
    switch (hit.kind) {
    case PanelHitKind::Close:
        closeSettingsPanel();
        return;
    case PanelHitKind::Switch:
        switchSheet(hit.part);
        return;
    case PanelHitKind::Toggle:
    case PanelHitKind::Segment:
    case PanelHitKind::Button:
    case PanelHitKind::Trailing:
    case PanelHitKind::Item:
    case PanelHitKind::Tile:
    case PanelHitKind::Add:
        break;
    default:
        return;
    }
    if (hit.row < 0 || hit.row >= static_cast<int>(panelRows_.size())) return;
    // A copy: what the row does can rebuild the rows.
    const PanelRow row = panelRows_[static_cast<std::size_t>(hit.row)];
    activatePanelRow(row, hit);
}

void App::activatePanelRow(const PanelRow& row, const PanelHit& hit, std::optional<KeyCapture> ended) {
    const std::size_t position = row.param >= 0 ? static_cast<std::size_t>(row.param) : 0;
    const std::size_t pane = row.param >= 0 && position < kMaxPanes ? paneForPosition(position) : 0;
    switch (row.id) {
    case SettingId::RepeatAll:
        repeatAll_ = !repeatAll_;
        showNotice(repeatAll_ ? L"Restart all when finished: on" : L"Restart all when finished: off");
        break;
    case SettingId::SeekMode:
        if (hit.part >= 0 && hit.part <= 1) chooseSeekMode(static_cast<SeekMode>(hit.part));
        break;
    case SettingId::Mute:
        toggleMute();
        break;
    case SettingId::MasterVolume:
        if (hit.kind == PanelHitKind::Trailing) toggleMute();
        break;
    case SettingId::PaneAudio:
        toggleAudioPane(pane);
        break;
    case SettingId::PaneVolume:
        if (hit.kind == PanelHitKind::Trailing) togglePaneMute(pane);
        break;
    case SettingId::PaneOffset: {
        constexpr std::array<double, 4> steps{-1.0, -0.1, 0.1, 1.0};
        if (hit.part >= 0 && hit.part < 4 && sources_[pane]) {
            setPaneOffset(pane, paneOffsetSeconds(pane) + steps[static_cast<std::size_t>(hit.part)]);
        }
        break;
    }
    case SettingId::ResetOffsets:
        resetAllOffsets();
        break;
    case SettingId::PaneRepeat:
        setSourceAutoRepeat(pane, !sourceAutoRepeat_[pane]);
        break;
    case SettingId::Layout:
        if (hit.part >= 0 && hit.part <= 5) chooseLayout(static_cast<LayoutMode>(hit.part));
        break;
    case SettingId::SettingsVideo:
        // The Selected video header's tag: the card of that video, on both tabs.
        if (const int video = panelRowParam(row, hit.part); video >= 0 && video < static_cast<int>(kMaxPanes)) {
            settingsVideo_ = video;
            embySelectTarget(paneForPosition(static_cast<std::size_t>(video)));
        }
        break;
    case SettingId::SettingsSearchResult:
        // A result of the settings search: its setting on its tab.
        revealSettingsResult(row.param);
        break;
    case SettingId::AllView:
        // Alone in the window, the video alone's view; else every pane's
        // own. Neither touches the other.
        if (hit.part >= 0 && hit.part < static_cast<int>(kViewModesListed.size())) {
            const ViewMode mode = kViewModesListed[static_cast<std::size_t>(hit.part)];
            if (shownAlonePane() >= 0) aloneView_.mode = mode;
            else for (auto& view : paneViews_) view.mode = mode;
            showNotice(L"All videos  " + std::wstring(viewModeName(mode)));
        }
        break;
    case SettingId::ZoomAll: {
        const auto step = [&](PaneView& view) {
            view.zoom = hit.part == 1 ? 1.0F : steppedZoom(view.zoom, hit.part == 2 ? 1 : -1);
        };
        if (shownAlonePane() >= 0) step(aloneView_);
        else for (auto& view : paneViews_) step(view);
        break;
    }
    case SettingId::Shader:
        if (hit.kind == PanelHitKind::Trailing) {
            loadShaderDialog();
        } else if (hit.part >= 0 && hit.part <= 4) {
            if (applyShaderPreset(static_cast<ShaderPreset>(hit.part))) {
                showNotice(L"Shader: " + row.options[static_cast<std::size_t>(hit.part)]);
            }
        } else if (hit.part == 5 && !customShaderPath_.empty() && !deviceRecoveryPending_ &&
                   !renderer_.deviceLost()) {
            if (renderer_.loadPixelShader(customShaderPath_)) customShaderUnloaded_ = false;
            else MessageBoxA(window_, renderer_.error().c_str(), "Pixel shader error", MB_ICONERROR);
        }
        break;
    case SettingId::PinBar:
        toggleControls();
        break;
    case SettingId::ProgressLine:
        progressLine_ = !progressLine_;
        showNotice(progressLine_ ? L"Progress line on" : L"Progress line off");
        break;
    case SettingId::SeekThumbnails:
        seekThumbnails_ = !seekThumbnails_;
        showNotice(seekThumbnails_ ? L"Seek bar previews on" : L"Seek bar previews off");
        break;
    case SettingId::NasCache:
        nasCacheEnabled_ = !nasCacheEnabled_;
        showNotice(nasCacheEnabled_ ? L"NAS cache on for new videos" : L"NAS cache off for new videos");
        break;
    case SettingId::SuperResolution:
        rtxVideo_.superResolution = !rtxVideo_.superResolution;
        renderer_.setVideoEnhancements(rtxVideo_);
        showNotice(rtxVideo_.superResolution ? L"RTX Super Resolution on" : L"RTX Super Resolution off");
        break;
    case SettingId::RtxHdr:
        rtxVideo_.rtxHdr = !rtxVideo_.rtxHdr;
        renderer_.setVideoEnhancements(rtxVideo_);
        showNotice(rtxVideo_.rtxHdr ? L"RTX Video HDR on" : L"RTX Video HDR off");
        break;
    case SettingId::FrameGeneration:
        rtxVideo_.frameGeneration = !rtxVideo_.frameGeneration;
        renderer_.setVideoEnhancements(rtxVideo_);
        showNotice(rtxVideo_.frameGeneration ? L"NVIDIA VFG requested" : L"NVIDIA VFG off");
        break;
    case SettingId::AiDenoise:
        rtxVideo_.aiDenoise = !rtxVideo_.aiDenoise;
        renderer_.setVideoEnhancements(rtxVideo_);
        showNotice(rtxVideo_.aiDenoise ? L"NVIDIA VFX AI Denoise requested" : L"NVIDIA VFX AI Denoise off");
        break;
    case SettingId::NvidiaRuntime:
        downloadNvidiaRuntime();
        break;
    case SettingId::Style:
        if (hit.part == 0) loadStyleDialog();
        else saveStyleDialog();
        break;
    case SettingId::VideoSets:
        if (hit.part == 0) showVideoSets();
        else addVideoSet();
        break;
    case SettingId::EmbyAccount:
        embyAccountAction(hit.part);
        break;
    case SettingId::EmbyNav:
        embyNavigate(hit.part);
        break;
    case SettingId::EmbyItem:
        if (hit.kind == PanelHitKind::Trailing) {
            if (!panelEntryClosesVideo(row)) break;
            const auto* item = embyParamItem(row.param);
            const auto target = paneForPosition(static_cast<std::size_t>(row.playingPosition));
            if (item && emby::isPlayableVideo(*item) && embyPaneAccountMatches(target) &&
                embyPanes_[target]->itemId == item->id) closePane(target);
        } else if (hit.kind == PanelHitKind::Add) {
            embyAddItem(panelRowParam(row, hit.part));
        } else {
            embyActivateItem(panelRowParam(row, hit.part));
        }
        break;
    case SettingId::EmbyReplaceChoice:
        embyConfirmReplacement(static_cast<std::size_t>(panelRowParam(row, hit.part)));
        break;
    case SettingId::EmbyReplaceCancel:
        embyCancelReplacement();
        break;
    case SettingId::OwnFolderSorts:
        setOwnFolderSorts(!ownFolderSorts_);
        showNotice(ownFolderSorts_ ? L"Each folder keeps its own sort and All videos"
                                   : L"Every folder shows the sort and All videos chosen last");
        break;
    case SettingId::ExternalSubtitleFilter:
        setExternalSubtitleFilter(!externalSubtitleFilter_);
        showNotice(externalSubtitleFilter_ ? L"External subs is on the F6 and Emby toolbars"
                                           : L"External subs is off the toolbars; every video is listed");
        break;
    case SettingId::EmbyDeleteAllowed:
        embyDeleteEnabled_ = !embyDeleteEnabled_;
        if (!embyDeleteEnabled_) embyCancelDelete();
        showNotice(embyDeleteEnabled_ ? L"Deleting videos from the Emby server is on"
                                      : L"Deleting videos from the Emby server is off");
        break;
    case SettingId::EmbyPictureCache:
        embyClearImageCache();
        break;
    case SettingId::EmbyLibraryDetails:
        if (row.param >= 0 && static_cast<std::size_t>(row.param) < embyViews_.size()) {
            embyToggleLibraryDetails(embyViews_[static_cast<std::size_t>(row.param)].id);
        } else if (row.param < 0) {
            embyToggleLibraryDetails();
        }
        break;
    case SettingId::EmbyDetailAction:
        embyDetailAction(hit.part);
        break;
    case SettingId::EmbyDetailSeason:
        embyChooseDetailSeason(hit.part);
        break;
    case SettingId::EmbyDetailEpisode:
        // The tile plays its episode where it was left; the Add on it adds it.
        embyDetailEpisodeAction(panelRowParam(row, hit.part), hit.kind == PanelHitKind::Add ? 2 : 0);
        break;
    case SettingId::EmbyDetailPerson:
        embyOpenPerson(panelRowParam(row, hit.part));
        break;
    case SettingId::EmbyDetailCast:
        if (embyDetails_) embyDetails_->castExpanded = !embyDetails_->castExpanded;
        break;
    case SettingId::EmbyDetailSimilar:
    case SettingId::EmbyDetailTrailer:
    case SettingId::EmbyDetailExtra:
        embyDetailListAction(row.id == SettingId::EmbyDetailSimilar ? emby::DetailList::Similar
                             : row.id == SettingId::EmbyDetailTrailer ? emby::DetailList::Trailers
                                                                      : emby::DetailList::Extras,
                             panelRowParam(row, hit.part), hit.kind == PanelHitKind::Add);
        break;
    case SettingId::EmbyPersonAction:
        embyPersonAction(hit.part);
        break;
    case SettingId::EmbyResumeAll:
        embyOpenContinueWatching();
        break;
    case SettingId::EmbyMore:
        embyLoadMore();
        break;
    case SettingId::EmbyView:
        embySetView(hit.part);
        break;
    case SettingId::EmbyToolbar:
        embyToolbarAction(hit.part);
        break;
    case SettingId::EmbyRetry:
        embyRefreshShown();
        break;
    case SettingId::EmbySort:
        embyChooseSort(hit.part);
        break;
    case SettingId::EmbyUnplayed:
        embyToggleUnplayed();
        break;
    case SettingId::EmbyFlat:
        embySetFlat(hit.part == 1);
        break;
    case SettingId::EmbySearch:
        if (hit.kind == PanelHitKind::Trailing) embyClearSearch();
        else if (hit.kind == PanelHitKind::Button && embySearchShown()) {
            if (hit.part == 4) embyPages_.back().searchTools = !embyPages_.back().searchTools;
            else embyNavigate(hit.part == 0 ? 0 : hit.part + 1);
        }
        break;
    case SettingId::EmbySearchScope:
        embyChooseSearchScope(hit.part);
        break;
    case SettingId::PlayOrder:
        if (hit.part >= 0 && hit.part < static_cast<int>(kEndOrders.size())) setPlayOrder(endOrderAt(hit.part));
        break;
    case SettingId::LoopList:
        setLoopList(!loopList_);
        break;
    case SettingId::KeyframeSeek:
        keyframeSeek_ = !keyframeSeek_;
        showNotice(keyframeSeek_ ? L"One video seeks to keyframes" : L"One video seeks exactly");
        break;
    case SettingId::LocalNav:
        localNavigate(hit.part);
        break;
    case SettingId::LocalToolbar:
        localToolbarAction(hit.part);
        break;
    case SettingId::LocalRetry:
        retryLocalList();
        break;
    case SettingId::LocalView:
        localSetView(hit.part);
        break;
    case SettingId::LocalSort:
        if (hit.part >= 0 && hit.part < kLocalSortCount) sortListBy(static_cast<int>(localSortKey(hit.part)));
        break;
    case SettingId::LocalItem:
        activateLocalItem(panelRowParam(row, hit.part), hit.kind == PanelHitKind::Add);
        break;
    case SettingId::LocalReplaceChoice:
        localConfirmReplacement(static_cast<std::size_t>(panelRowParam(row, hit.part)));
        break;
    case SettingId::LocalReplaceCancel:
        localCancelReplacement();
        break;
    case SettingId::FileTypes:
        fileTypesAction(hit.part);
        break;
    case SettingId::SubtitleShow:
        if (row.param >= 0 && paneLogicallyLoaded(pane)) toggleSubtitles(static_cast<int>(pane));
        break;
    case SettingId::SubtitleLanguage:
        if (hit.part >= 0 && hit.part < kSubtitleLanguageCount) setSubtitleLanguage(hit.part);
        break;
    case SettingId::SubtitleBackground:
        subtitleSettings_.background = !subtitleSettings_.background;
        scheduleAppSettingsSave();
        break;
    case SettingId::SubtitleAfterSkipBack:
        subtitleSettings_.afterSkipBack = !subtitleSettings_.afterSkipBack;
        if (!subtitleSettings_.afterSkipBack) {
            for (auto& back : skipBackSubtitles_) back.until = 0.0;
        }
        scheduleAppSettingsSave();
        break;
    case SettingId::SubtitleTrack:
        if (!paneLogicallyLoaded(pane)) break;
        if (hit.kind == PanelHitKind::Trailing) {
            loadSubtitleDialog(pane);
        } else if (hit.part >= 0 && static_cast<std::size_t>(hit.part) < row.optionKeys.size()) {
            chooseSubtitleOption(pane, row.optionKeys[static_cast<std::size_t>(hit.part)]);
        }
        break;
    case SettingId::SubtitleDelay:
        if (paneLogicallyLoaded(pane)) {
            if (hit.part == 0) nudgeSubtitleDelay(pane, -0.5);
            else if (hit.part == 1) resetSubtitleDelay(pane);
            else if (hit.part == 2) nudgeSubtitleDelay(pane, 0.5);
        }
        break;
    case SettingId::ShortcutKey:
        keyBoxClicked(row, hit.part, ended);
        break;
    case SettingId::ShortcutCommand:
        keyCommand(hit.part, ended);
        break;
    case SettingId::PaneAudioTrack:
        // Its tracks as the video lists them.
        if (sources_[pane] && hit.part >= 0) {
            const auto tracks = sources_[pane]->audioTracks();
            if (static_cast<std::size_t>(hit.part) < tracks.size()) {
                selectAudioTrack(pane, tracks[static_cast<std::size_t>(hit.part)].streamIndex);
            }
        }
        break;
    case SettingId::PaneAudioDelay:
        if (paneLogicallyLoaded(pane)) {
            if (hit.part == 0) nudgePaneAudioDelay(pane, -kAudioDelayStepMs / 1000.0);
            else if (hit.part == 1) resetPaneAudioDelay(pane);
            else if (hit.part == 2) nudgePaneAudioDelay(pane, kAudioDelayStepMs / 1000.0);
        }
        break;
    case SettingId::AudioDevice:
        // Windows' default, then the outputs as listed; the one not
        // connected, last, is already the choice.
        if (hit.part == 0) chooseAudioOutput({});
        else if (hit.part > 0 && static_cast<std::size_t>(hit.part) <= audioOutputs_.size()) {
            chooseAudioOutput(audioOutputs_[static_cast<std::size_t>(hit.part) - 1].id);
        }
        break;
    case SettingId::AudioSpeakers:
        if (hit.part == 0 || hit.part == 1) setAudioDeviceChannels(hit.part == 1);
        break;
    case SettingId::AudioMaxVolume:
        // The spin box's arrows, a percent a step.
        if (hit.part == 0 || hit.part == 1) {
            setSpinBoxValue(row.id, audioSettings_.maxVolume + (hit.part == 0 ? 1 : -1));
        }
        break;
    case SettingId::AudioDelayAll:
        if (hit.part == 0) nudgeAllAudioDelay(-kAudioDelayStepMs);
        else if (hit.part == 1) nudgeAllAudioDelay(0);
        else if (hit.part == 2) nudgeAllAudioDelay(kAudioDelayStepMs);
        break;
    case SettingId::AudioNormalize:
        toggleNormalizer();
        break;
    case SettingId::AudioNightMode:
        if (hit.part >= 0 && hit.part < kAudioStrengthCount) setNightMode(hit.part);
        break;
    case SettingId::AudioChannels:
        if (hit.part >= 0 && hit.part < kAudioStereoModeCount) setStereoMode(static_cast<AudioStereoMode>(hit.part));
        break;
    case SettingId::AudioVoice:
        toggleVoiceEmphasis();
        break;
    case SettingId::AudioCrossfeed:
        toggleCrossfeed();
        break;
    case SettingId::AudioWidening:
        if (hit.part >= 0 && hit.part < kAudioStrengthCount) setStereoWidening(hit.part);
        break;
    case SettingId::AudioPitch:
        setPitchCorrection(!audioSettings_.pitchCorrection);
        break;
    case SettingId::AudioSolo:
        setSoloAudio(!soloAudio_);
        break;
    case SettingId::AudioLanguage:
        if (hit.part >= 0 && hit.part < kAudioLanguageCount) setAudioLanguage(static_cast<AudioLanguage>(hit.part));
        break;
    case SettingId::Equalizer:
        toggleEqualizer();
        break;
    case SettingId::EqualizerPreset:
        if (hit.part >= 0) chooseEqualizerPreset(static_cast<std::size_t>(hit.part));
        break;
    case SettingId::VideoRenderer:
    case SettingId::VideoAdapter:
    case SettingId::VideoDisplay:
    case SettingId::VideoDepth:
    case SettingId::VideoDeinterlace:
    case SettingId::VideoScaling:
    case SettingId::VideoLevels:
    case SettingId::VideoColorReset:
    case SettingId::Decoder:
        videoPanelAction(row, hit.part);
        break;
    case SettingId::VideoSetsToolbar:
    case SettingId::VideoSetsOrder:
    case SettingId::VideoSetEntry:
    case SettingId::VideoSetName:
        videoSetPanelAction(row, hit.part);
        break;
    case SettingId::SubtitleSource:
        subtitleListAction(hit.part);
        break;
    case SettingId::SubtitleLine:
        if (hit.kind == PanelHitKind::Add) alignSubtitleLine(row.param);
        else activateSubtitleLine(row.param);
        break;
    default:
        break;
    }
    updateTitle();
    scheduleAppSettingsSave();
}

std::optional<int> App::spinBoxValue(SettingId id) const {
    if (id == SettingId::AudioMaxVolume) return audioSettings_.maxVolume;
    return std::nullopt;
}

void App::setSpinBoxValue(SettingId id, int value) {
    // Held to its range by what it sets.
    if (id == SettingId::AudioMaxVolume) setMaxMasterVolume(value);
}

std::optional<App::RepeatControl> App::panelRepeatControl(const PanelHit& hit, const std::vector<PanelRow>& rows) {
    if (hit.kind == PanelHitKind::Scrollbar) return RepeatControl{1, static_cast<int>(hit.kind)};
    if (hit.row < 0 || hit.row >= static_cast<int>(rows.size())) return std::nullopt;
    const auto& row = rows[static_cast<std::size_t>(hit.row)];
    const bool repeats =
        hit.kind == PanelHitKind::Slider ||
        (hit.kind == PanelHitKind::Button &&
         (row.id == SettingId::PaneOffset || row.id == SettingId::ZoomAll ||
          (row.stepper && (hit.part == 0 || hit.part == 2)) ||
          (row.spinBox && (hit.part == 0 || hit.part == 1))));
    if (!repeats) return std::nullopt;
    return RepeatControl{1, static_cast<int>(hit.kind), static_cast<int>(row.id), hit.part,
                         panelRowParam(row, hit.part)};
}

std::wstring App::panelPressCaption(const PanelRow& row, PanelHitKind kind, int part) {
    if (kind != PanelHitKind::Button || row.kind != PanelRowKind::Buttons || part < 0 ||
        static_cast<std::size_t>(part) >= row.options.size()) return {};
    return row.options[static_cast<std::size_t>(part)];
}

void App::releasePanelPress(POINT local) {
    const PanelHitKind kind = pressedPanelKind_;
    const int row = pressedPanelRow_;
    const int part = pressedPanelPart_;
    const SettingId id = pressedPanelId_;
    const int param = pressedPanelParam_;
    const std::wstring caption = std::move(pressedPanelCaption_);
    const auto closeSerial = std::exchange(pressedEmbyCloseSerial_, 0);
    pressedPanelKind_ = PanelHitKind::None;
    pressedPanelRow_ = pressedPanelPart_ = -1;
    pressedPanelId_ = SettingId::None;
    pressedPanelParam_ = -1;
    pressedPanelCaption_.clear();
    if (GetCapture() == videoWindow_) ReleaseCapture();
    const PanelHit panelHit = panelHitAt(local);
    if (panelHit.kind != kind || panelHit.row != row || panelHit.part != part) return;
    // The rows are rebuilt every frame and a reply from the server can
    // insert some between press and release; the same row number must
    // still be the same row.
    if (row >= 0 && row < static_cast<int>(panelRows_.size())) {
        const auto& current = panelRows_[static_cast<std::size_t>(row)];
        if (current.id != id || panelRowParam(current, part) != param) return;
        if (id == SettingId::EmbyItem && kind == PanelHitKind::Trailing) {
            const auto pane = embyPaneWithSerial(closeSerial);
            if (!pane || positionForPane(*pane) != static_cast<std::size_t>(part)) return;
        }
        // And the same button: a row of buttons can keep its id and its item
        // while a reply changes what it offers, and the button now under the
        // pointer is then another action.
        if (panelPressCaption(current, kind, part) != caption) return;
    }
    activatePanelHit(panelHit);
}

}  // namespace quaddeck
