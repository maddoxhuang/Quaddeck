// App: the drawn interface. Builds the OverlayScene each frame from player
// state, hit-tests the pointer against OverlayLayout geometry, owns hover and
// drag state, the transport bar's reveal/auto-hide and notices.

#include "App.hpp"
#include "AppInternal.hpp"
#include "Diagnostics.hpp"

#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <iterator>

namespace quaddeck {

using namespace app_internal;

namespace {

// How long a pane's chrome and the bar take to fade.
constexpr float kChromeFadeMs = 160.0F;
// Notices fade over their last stretch rather than vanishing.
constexpr ULONGLONG kNoticeFadeMs = 300;
// A keyboard seek's flash of the progress line: whole for most of it, then
// fading as a notice does.
constexpr ULONGLONG kSeekFlashMs = 1500;
constexpr ULONGLONG kSeekFlashFadeMs = 300;
// The rails and the volumes on the picture are blocks, dragged from edge to
// edge.
constexpr float kRailInset = 0.0F;
constexpr float kVolumeInset = 0.0F;
constexpr float kPanelSlideMs = 200.0F;
// A sheet's drop-down fades in and slides this far from its button.
constexpr float kPanelMenuFadeMs = 110.0F;
constexpr float kPanelMenuSlide = 6.0F;

// The Skip button for what it skips: its words, its width with them, and
// what goes before a video's name in its menu where the videos offer
// different things. None is the button for several that do.
struct SkipWords {
    const wchar_t* caption;
    const wchar_t* prefix;
    float width;
};

SkipWords skipWords(emby::SkipOffer offer) {
    switch (offer) {
    case emby::SkipOffer::Intro: return {L"Skip intro", L"Intro / ", 150.0F};
    case emby::SkipOffer::Credits: return {L"Skip credits", L"Credits / ", 164.0F};
    case emby::SkipOffer::Commercials: return {L"Skip commercials", L"Commercials / ", 198.0F};
    case emby::SkipOffer::None: break;
    }
    return {L"Skip", L"", 164.0F};
}

// The pointer is on the top row of its monitor, as far up as a pointer
// pushed out of the way goes.
bool pointerAtScreenTop(POINT cursor) {
    MONITORINFO monitor{sizeof(monitor)};
    return GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor) &&
           cursor.y <= monitor.rcMonitor.top;
}

// A control's tooltip: its name, then the first key of the action it does
// as the viewer has the keys (App::withShortcut), then any further words.
const wchar_t* barItemName(BarItem item) {
    switch (item) {
    case BarItem::Previous: return L"Previous video";
    case BarItem::Next: return L"Next video";
    case BarItem::Play: return L"Play / Pause";
    case BarItem::Stop: return L"Stop";
    case BarItem::Audio: return L"Mute";
    case BarItem::Volume: return L"Master volume  (mouse wheel)";
    case BarItem::Subtitles: return L"Subtitles on / off";
    case BarItem::AllVideos: return L"All videos";
    case BarItem::SoloV1: return L"Solo V1 / back to grid";
    case BarItem::SoloV2: return L"Solo V2 / back to grid";
    case BarItem::SoloV3: return L"Solo V3 / back to grid";
    case BarItem::SoloV4: return L"Solo V4 / back to grid";
    case BarItem::SoloV5: return L"Solo V5 / back to grid";
    case BarItem::Mode: return L"Seek bars Linked / Independent";
    case BarItem::Sync: return L"Controls for all videos";
    case BarItem::Target: return L"Select a video";
    case BarItem::Solo: return L"Solo / show all";
    case BarItem::Emby: return L"Open Emby in this window";
    case BarItem::Track: return L"Audio track";
    case BarItem::Rate: return L"Playback speed";
    case BarItem::View: return L"View / zoom";
    case BarItem::More: return L"More for this video";
    case BarItem::Layout: return L"Arrangement of the videos";
    case BarItem::Sets: return L"Video sets";
    case BarItem::Library: return L"Folder list / Emby";
    case BarItem::Fullscreen: return L"Fullscreen";
    default: return L"";
    }
}

std::optional<KeyAction> barItemKey(BarItem item) {
    switch (item) {
    case BarItem::Previous: return KeyAction::PreviousFile;
    case BarItem::Next: return KeyAction::NextFile;
    case BarItem::Play: return KeyAction::PlayPause;
    case BarItem::Audio: return KeyAction::Mute;
    case BarItem::Subtitles: return KeyAction::SubtitlesToggle;
    case BarItem::AllVideos: return KeyAction::AllVideos;
    case BarItem::Sets: return KeyAction::VideoSets;
    case BarItem::Library: return KeyAction::List;
    case BarItem::Fullscreen: return KeyAction::Fullscreen;
    default:
        if (const int position = barItemSoloPosition(item); position >= 0) {
            return soloKeyAction(static_cast<std::size_t>(position));
        }
        return std::nullopt;
    }
}

const wchar_t* captionItemName(CaptionItem item, bool maximized, bool fullscreen) {
    switch (item) {
    case CaptionItem::Minimize: return L"Minimize";
    case CaptionItem::Maximize:
        return fullscreen ? L"Exit fullscreen" : maximized ? L"Restore" : L"Maximize";
    case CaptionItem::Close: return L"Close  (Alt+F4)";
    default: return L"";
    }
}

const wchar_t* chipName(PaneChip chip) {
    switch (chip) {
    case PaneChip::Audio: return L"Output this video's audio";
    case PaneChip::Pause: return L"Pause / resume this video";
    case PaneChip::Solo: return L"Solo this video / back to grid";
    case PaneChip::Repeat: return L"Repeat this video  (Independent mode)";
    case PaneChip::Close: return L"Close this video";
    case PaneChip::Subtitles: return L"This video's subtitles on / off";
    default: return L"";
    }
}

constexpr const wchar_t* kRightClickToChoose = L"  \x00B7  right-click to choose";

// An offset as the sync panel reads it: signed, to the hundredth, its minus
// the steps' own; zero bare.
std::wstring syncOffsetText(double seconds) {
    if (std::abs(seconds) < 0.005) return L"0.00 s";
    wchar_t text[32]{};
    std::swprintf(text, std::size(text), L"%+.2f s", seconds);
    std::wstring result = text;
    if (!result.empty() && result.front() == L'-') result.front() = L'\x2212';
    return result;
}

// The sync panel's steps of an offset, and the wheel's a notch.
constexpr std::array<double, kSyncSteps> kSyncOffsetSteps{-1.0, -0.1, 0.1, 1.0};
constexpr double kSyncWheelStep = 0.1;

}  // namespace

// ---------------------------------------------------------------------------
// Setup

void App::createControls() {
    if (!overlay_.initialize(renderer_.device())) {
        appendDiagnostic("Direct2D overlay unavailable; the interface will not be drawn");
    }
    renderer_.setOverlayPainter([this](IDXGISurface* surface, bool transparentLayer) {
        overlay_.draw(surface, scene_, transparentLayer);
    });
    RECT client{};
    GetClientRect(window_, &client);
    dockAnimationTick_ = GetTickCount64();
    layoutControls(static_cast<unsigned>(client.right), static_cast<unsigned>(client.bottom));
    updateHoverControls();
}

void App::layoutControls(unsigned width, unsigned height) {
    contentHeight_ = height;
    if (videoWindow_) {
        SetWindowPos(videoWindow_, HWND_BOTTOM, 0, 0, static_cast<int>(width),
                     static_cast<int>(height), SWP_NOACTIVATE);
    }
}

void App::applyDpi(unsigned dpi) {
    uiScale_ = dpi > 0 ? static_cast<float>(dpi) / 96.0F : 1.0F;
    if (!window_) return;
    // The drawn interface rescales itself from uiScale_ on the next frame.
    if (IsIconic(window_)) return;  // WM_SIZE lays it out on restore.
    RECT client{};
    GetClientRect(window_, &client);
    layoutControls(static_cast<unsigned>(client.right), static_cast<unsigned>(client.bottom));
}

// Kept for their call sites: the drawn interface reads player state when the
// scene is built, so there is nothing to push into a control any more.
void App::updateControls() {}
void App::layoutHoverControls() {}

// ---------------------------------------------------------------------------
// Bar reveal and fading

void App::toggleControls() {
    controlsPinned_ = !controlsPinned_;
    controlsLastInteraction_ = GetTickCount64();
    setControlsVisible(true);
    showNotice(controlsPinned_ ? L"Control bar pinned" : L"Control bar auto-hides");
    updateTitle();
    scheduleAppSettingsSave();
}

void App::setControlsVisible(bool visible) {
    // The fades' clock is updateDockAnimation's alone: restarted here, a
    // change made every frame left them no time to move.
    controlsVisible_ = visible;
}

void App::updateDockAnimation() {
    const ULONGLONG now = GetTickCount64();
    if (dockAnimationTick_ == 0) dockAnimationTick_ = now;
    const float elapsed = static_cast<float>(std::min<ULONGLONG>(now - dockAnimationTick_, 50));
    dockAnimationTick_ = now;
    dockProgress_ = advanceOverlayAnimation(dockProgress_, controlsVisible_, elapsed, kDockAnimationMs);
    settingsAlpha_ = advanceOverlayAnimation(settingsAlpha_, settingsOpen_, elapsed, kPanelSlideMs);
    if (settingsOpen_ || settingsAlpha_ <= 0.0F) chooserFading_ = false;
    // Off the screen, the subtitle browser lets go of its list and the
    // subtitle; it starts from neither when it is opened. Not while it is
    // only covered: a chooser of a pane to replace gives the sheet back.
    if (subtitleBrowser_.serial != 0 && !(subtitleBrowserOpen_ && (settingsOpen_ || settingsAlpha_ > 0.0F))) {
        subtitleBrowser_ = {};
    }
    for (std::size_t pane = 0; pane < paneChromeAlpha_.size(); ++pane) {
        paneChromeAlpha_[pane] = advanceOverlayAnimation(
            paneChromeAlpha_[pane], paneChromeWanted_[pane], elapsed, kChromeFadeMs);
        paneTimelineAlpha_[pane] = advanceOverlayAnimation(
            paneTimelineAlpha_[pane], paneTimelineWanted_[pane], elapsed, kChromeFadeMs);
    }
}

void App::updateAutoHideControls() {
    if (!window_) return;
    POINT cursor{};
    GetCursorPos(&cursor);
    updateAutoHideControls(cursor);
}

void App::updateAutoHideControls(POINT cursor) {
    if (!window_) return;
    POINT local = cursor;
    ScreenToClient(window_, &local);
    RECT client{};
    GetClientRect(window_, &client);
    // Over the settings window the pointer is not on the picture beneath.
    const bool inside = local.x >= 0 && local.y >= 0 && local.x < client.right && local.y < client.bottom &&
                        !pointerOverSettingsWindow(cursor);
    // The bar wakes when a moving pointer reaches the bottom strip, and while
    // it is up all of it keeps it up, and a little over it.
    const int bandHeight = static_cast<int>(std::lround(
        barKeepHeight(barLayout_, static_cast<float>(client.bottom), uiScale_)));
    // Over the bottom of a sheet, wake the controls only from the edge.
    const bool overSheetFoot = inside && sheetTakesPointer() && static_cast<float>(local.x) >= panelLayout_.sheet.x;
    const bool inInteractiveBand = inside && pointerInDockInteractiveBand(
        local.y, client.bottom, dockProgress_, bandHeight, dp(overSheetFoot ? kSheetRevealZone : kControlRevealZone));
    // The caption wakes the same way from the top edge, and while it is up
    // its strip keeps it up.
    const float captionZone = dockProgress_ > 0.05F ? captionInset() : static_cast<float>(dp(kControlRevealZone));
    const bool inCaptionBand = inside && static_cast<float>(local.y) < captionZone;
    const bool onStandingVolume = inside && standingVolumeAt(local) >= 0;
    const ULONGLONG now = GetTickCount64();
    // An open menu or sync panel holds the bar and the pointer.
    if (panelMenu_ || syncPanel_) {
        pointerLastMoved_ = controlsLastInteraction_ = now;
        if (cursorHidden_) { ShowCursor(TRUE); cursorHidden_ = false; }
        return;
    }
    const bool moved = cursor.x != lastPointerScreen_.x || cursor.y != lastPointerScreen_.y;
    if (moved) {
        lastPointerScreen_ = cursor;
        pointerLastMoved_ = now;
        if (cursorHidden_) {
            ShowCursor(TRUE);
            cursorHidden_ = false;
        }
    } else if ((!inside || !playerForeground()) && cursorHidden_) {
        ShowCursor(TRUE);
        cursorHidden_ = false;
    }
    const bool editing = controlDrag_ != ControlDrag::None || draggingPane_ ||
                         pressedBarItem_ >= 0 || GetCapture() != nullptr;
    // A pointer resting on the caption's strip keeps it up in a window,
    // beside its buttons as on them: the strip is what moves the window, the
    // picture never does (paneDragHasTarget). Until 2026-11-07 it hid under a
    // still pointer, and a press where it had been was the picture's. Beside
    // the buttons only QuadDeck's own strip under the pointer holds it, not
    // another window over it -- one QuadDeck owns neither, as a dialog or a
    // settings list -- and not a pointer pushed against the top of the
    // screen out of the way, as over a maximized window or one snapped to
    // the top: that one, and fullscreen, where nothing moves the window,
    // still let the strip and the bar go. A button lit under the pointer --
    // lit only with QuadDeck's own window there (updateHoverControls) --
    // holds them anywhere, the screen's top and fullscreen too, as before
    // (hotCaptionItem_): Close in a maximized window's corner is where a
    // pointer is flung to close it.
    const bool onShownCaption = inside && !fullscreen_ && onCaptionStrip(local) && !pointerAtScreenTop(cursor) &&
                                pointerOnPlayer(cursor, false);
    // And one on a Linked strip's volume, which stands clear of the bar: the
    // bar gone, the strip would come down and take the volume from under a
    // still pointer. Resting there it is held (updateHoverControls).
    const int linkedVolume = inside && !onStandingVolume ? uprightVolumeAt(local) : -1;
    const bool holdsStrip = linkedVolume >= 0 && linkedVolume == hotVolumePane_ && pointerOnPlayer(cursor, false) &&
                            paneCoveredBottom(chromeCells_[static_cast<std::size_t>(linkedVolume)], true) > 0.0F;
    // A key of the bar lit under the pointer holds it too, but not one lit
    // by a pointer pushed down to the screen's last row: the keys reach that
    // row, where a pointer is put out of the way. Close in the top corner is
    // aimed at by a throw, and holds its strip there (above).
    const bool holdsBar = hotBarItem_ >= 0 && !pointerAtScreenBottom(cursor);
    if (controlDrag_ != ControlDrag::None || pressedBarItem_ >= 0 || holdsBar ||
        pressedCaptionItem_ >= 0 || hotCaptionItem_ >= 0 || onShownCaption || holdsStrip) {
        controlsLastInteraction_ = now;
    }
    if (moved && !editing && (inCaptionBand || (!onStandingVolume && inInteractiveBand))) {
        controlsLastInteraction_ = now;
        setControlsVisible(true);
    }
    // PotPlayer hides its skin only while there is video to look at: an
    // empty window keeps its title and its controls, never hidden first
    // and shown again.
    const bool keepControls = controlsPinned_ || !anyPaneLoaded();
    if (!keepControls && !editing && controlsVisible_ &&
        now - controlsLastInteraction_ >= kControlHideDelayMs) {
        setControlsVisible(false);
    }
    if (keepControls) setControlsVisible(true);
    // The pointer holding the caption up in a window, below the screen's
    // top, is shown with it, so what holds the controls is seen -- hidden
    // already too, as when the strip comes up under a still pointer; until
    // 2026-11-07 it went after its delay, nothing lit. One that holds them
    // only by a lit button, at the screen's top or in fullscreen, still
    // hides after its delay, the button staying lit.
    if (onShownCaption && cursorHidden_) {
        ShowCursor(TRUE);
        cursorHidden_ = false;
    } else if (inside && playerForeground() && !cursorHidden_ && !editing && !onShownCaption &&
               now - pointerLastMoved_ >= kPointerHideDelayMs) {
        ShowCursor(FALSE);
        cursorHidden_ = true;
    }
}

// ---------------------------------------------------------------------------
// Geometry and hover

std::wstring App::paneLabel(std::size_t pane) const {
    return L"V" + std::to_wstring(positionForPane(pane) + 1);
}

std::wstring App::paneName(std::size_t pane) const {
    if (pane >= paths_.size() || paths_[pane].empty()) return {};
    if (embyPanes_[pane] && !embyPanes_[pane]->title.empty()) return embyPanes_[pane]->title;
    return std::filesystem::path(paths_[pane]).filename().wstring();
}

std::wstring App::panePlace(std::size_t pane) const {
    if (pane >= paths_.size() || paths_[pane].empty() || panePlaces_[pane].path != paths_[pane]) return {};
    return panePlaces_[pane].text;
}

float App::paneCoveredBottom(const RectF& cell, bool settled) const {
    if ((!settled && dockProgress_ <= 0.001F) || !barLayout_.row.visible()) return 0.0F;
    return std::max(0.0F, cell.y + cell.height - barLayout_.row.y) * (settled ? 1.0F : dockProgress_);
}

float App::paneSubtitleClearance(std::size_t pane, bool settled) const {
    if (pane >= kMaxPanes) return 0.0F;
    const RectF& cell = chromeCells_[pane];
    const float bar = settled ? (dockProgress_ > 0.5F ? paneCoveredBottom(cell, true) : 0.0F)
                              : paneCoveredBottom(cell);
    return bar + std::min(bar, 8.0F * uiScale_);
}

float App::captionAlpha() const {
    return std::max(dockProgress_, settingsAlpha_);
}

float App::captionInset() const {
    return (fullEmby_ ? 44.0F : CaptionMetrics{}.rowHeight) * uiScale_;
}

bool App::onCaptionStrip(POINT local) const {
    return captionAlpha() > 0.05F &&
           captionLayout_.row.contains(static_cast<float>(local.x), static_cast<float>(local.y)) &&
           !sheetKeyAt(local);
}

bool App::emptyHintShown() const {
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        if (paneLogicallyLoaded(pane)) return false;
    }
    return true;
}

int App::emptyTabAt(POINT local) const {
    if (settingsOpen_ || !emptyHintShown() || settingsAlpha_ > 0.05F) return -1;
    for (std::size_t i = 0; i < emptyHint_.tabs.size(); ++i) {
        if (emptyHint_.tabs[i].contains(static_cast<float>(local.x), static_cast<float>(local.y)))
            return static_cast<int>(i);
    }
    return -1;
}

bool App::emptyOpenButtonActive() const {
    return emptyHintShown() && !sheetTakesPointer() && emptyHint_.open.visible();
}

bool App::emptyEmbyButtonActive() const {
    return emptyHintShown() && !sheetTakesPointer() && emptyHint_.emby.visible();
}

bool App::bottomTimelineVisible() const {
    return !fullEmby_ && !emptyHintShown();
}

bool App::paneDragHasTarget() const {
    const auto active = activePanes();
    int visible = 0;
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        if (active[pane] && chromeCells_[pane].width > 0.0F && chromeCells_[pane].height > 0.0F) ++visible;
    }
    return visible > 1;
}

// The widths of a pane's longest time, `whole` its length: of the time, of
// the length or the time left after it, and of the time left alone, at the
// scale drawn now; the overlay keeps a string's width while it is asked for
// every frame. A waiting video says "wait" for its time. Until the overlay
// can measure they are 0, and the layout gives them their full room.
void App::measurePaneTime(std::size_t pane, const std::wstring& whole) {
    if (pane >= kMaxPanes) return;
    // While its rail or its volume is dragged nothing may move under the
    // pointer.
    if (controlDrag_ != ControlDrag::None && dragPane_ == static_cast<int>(pane)) return;
    const auto measure = [&](const std::wstring& text, OverlayTextStyle style) {
        return overlay_.ready() ? overlay_.measureText(text, style, uiScale_) : 0.0F;
    };
    const float waiting = measure(L"wait", OverlayTextStyle::DeckPaneTime);
    timeTextWidths_[pane] = std::max(waiting, measure(whole, OverlayTextStyle::DeckPaneTime));
    lengthTextWidths_[pane] = measure(L"/ \x2212" + whole, OverlayTextStyle::DeckPaneLength);
    timeShortTextWidths_[pane] = std::max(waiting, measure(L"\x2212" + whole, OverlayTextStyle::DeckPaneTime));
}

void App::refreshChromeGeometry(const RECT& client) {
    const auto aspects = paneAspectRatios();
    chromeCells_ = currentLayoutCells(
        static_cast<float>(client.right), static_cast<float>(client.bottom), aspects);
    const float width = static_cast<float>(client.right), height = static_cast<float>(client.bottom);
    const bool empty = emptyHintShown();
    CaptionMetrics caption;
    if (fullEmby_) caption.rowHeight = 44.0F;
    else if (empty && !settingsOpen_ && width > 610 * uiScale_) caption.rowHeight = 36.0F;
    captionLayout_ = captionLayout(width, height, uiScale_, caption);
    barLayout_ = empty || fullEmby_ ? TransportBarLayout{} : transportBarLayout(
        width, height, uiScale_, volumeOpen_, singleLoadedPane() >= 0, BarMetrics{}, true,
        severalPanesLoaded(), -1.0F, soloButtonCount(), videoSetPlaying() >= 0, true,
        (perPaneTimelines() ? browserSeekMode_ : seekMode_) == SeekMode::Linked);
    emptyHint_ = empty ? emptyHintLayout(width, height, uiScale_) : EmptyHintLayout{};
    // A picture is a selection surface. All the controls are on the shared bar.
    paneChrome_ = {};
    layoutSyncPanel();
    if (settingsOpen_ || settingsAlpha_ > 0.0F) refreshPanelGeometry(client);
    // Which lays an open menu out; one over the picture follows its button
    // without the sheet too.
    else layoutPanelMenu();
}

OverlayHit App::hitTestAt(POINT local) const {
    if (const int item = captionItemAt(static_cast<float>(local.x), static_cast<float>(local.y),
                                       captionLayout_, captionAlpha() > 0.05F);
        item >= 0) {
        return {OverlayHitKind::CaptionItem, -1, item};
    }
    if (emptyOpenButtonActive() &&
        emptyHint_.open.contains(static_cast<float>(local.x), static_cast<float>(local.y))) {
        return {OverlayHitKind::EmptyOpen, -1, -1};
    }
    if (emptyEmbyButtonActive() &&
        emptyHint_.emby.contains(static_cast<float>(local.x), static_cast<float>(local.y))) {
        return {OverlayHitKind::EmptyEmby, -1, -1};
    }
    PaneArray<bool> chromeActive{};
    PaneArray<bool> timelineActive{};
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        chromeActive[pane] = paneChromeAlpha_[pane] > 0.05F;
        timelineActive[pane] = paneTimelineWanted_[pane] && paneTimelineAlpha_[pane] > 0.05F;
    }
    const OverlayHit hit = overlayHitTest(static_cast<float>(local.x), static_cast<float>(local.y),
                                          barLayout_, dockProgress_ > 0.05F, paneChrome_, chromeActive,
                                          chromeCells_, activePanes(), &timelineActive);
    // The rail's handle stands out over the bar, and is the rail there too.
    if (hit.kind != OverlayHitKind::BarItem && dockProgress_ > 0.05F && scene_.seekable &&
        barRailHandle(barLayout_[BarItem::Seek], scene_.seek01, uiScale_)
            .contains(static_cast<float>(local.x), static_cast<float>(local.y))) {
        return {OverlayHitKind::BarItem, -1, static_cast<int>(BarItem::Seek)};
    }
    // A pane's Skip button stands on its picture, clear of its strip and
    // of the bar: where the hit is the picture's, it is the button's.
    if (!fullEmby_ && hit.kind == OverlayHitKind::Video) {
        for (std::size_t i = 0; i < paneSkipRects_.size(); ++i) {
            if (paneSkipRects_[i].contains(static_cast<float>(local.x), static_cast<float>(local.y)))
                return {OverlayHitKind::PaneSkip, static_cast<int>(i), -1};
        }
    }
    return hit;
}

// The pane whose open volume, standing where the floating bar may be, is at
// a point of the window and up, -1 for none (PaneChromeLayout::volumeInFront).
int App::standingVolumeAt(POINT local) const {
    PaneArray<bool> up{};
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        up[pane] = paneTimelineWanted_[pane] && paneTimelineAlpha_[pane] > 0.05F;
    }
    return standingVolumeHit(static_cast<float>(local.x), static_cast<float>(local.y), paneChrome_, activePanes(), up);
}

// The same of any standing volume, a Linked video's too
// (PaneChromeLayout::volumeUpright).
int App::uprightVolumeAt(POINT local) const {
    PaneArray<bool> up{};
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        up[pane] = paneTimelineWanted_[pane] && paneTimelineAlpha_[pane] > 0.05F;
    }
    return uprightVolumeHit(static_cast<float>(local.x), static_cast<float>(local.y), paneChrome_, activePanes(), up);
}

// The pane whose strip, or the volume standing on it, is at a point of the
// window, -1 for none: while it is `up`, or up or not. What listens at the
// window's or a sheet's edge leaves it out, for its last key and its rail
// reach that edge.
int App::paneStripAt(POINT local, bool up) const {
    const float x = static_cast<float>(local.x);
    const float y = static_cast<float>(local.y);
    const auto active = activePanes();
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        const PaneChromeLayout& chrome = paneChrome_[pane];
        if (!active[pane] || (up && !(paneTimelineWanted_[pane] && paneTimelineAlpha_[pane] > 0.05F))) continue;
        if (chrome.strip.contains(x, y) || (chrome.volumeUpright && chrome.volume.contains(x, y))) {
            return static_cast<int>(pane);
        }
    }
    return -1;
}

// The pane whose own rail a pointer at that point is on or brings up, -1 for
// none: not under a sheet over it, nor while another program has the keys, for
// then no strip comes up.
int App::paneRailAt(POINT local) const {
    if (!playerForeground()) return -1;
    if (const PanelHitKind sheet = panelHitAt(local).kind;
        sheet != PanelHitKind::None && sheet != PanelHitKind::Outside) return -1;
    const int pane = paneStripAt(local, false);
    if (pane < 0) return -1;
    const OverlayRect& rail = paneChrome_[static_cast<std::size_t>(pane)].timeline;
    return rail.visible() && static_cast<float>(local.y) >= rail.y ? pane : -1;
}

void App::updateHoverControls() {
    POINT cursor{};
    GetCursorPos(&cursor);
    updateHoverControls(cursor);
}

// The window under the pointer is QuadDeck's -- its own or a child of it --
// or, `owned`, one it owns too, such as a dialog it opened or a list the
// settings window drops down.
bool App::pointerOnPlayer(POINT cursor, bool owned) const {
    const HWND hit = WindowFromPoint(cursor);
    return hit && window_ && GetAncestor(hit, owned ? GA_ROOTOWNER : GA_ROOT) == window_;
}

// QuadDeck's window is the one in front, with the keys.
bool App::playerForeground() const {
    return window_ && GetForegroundWindow() == window_;
}

void App::updateHoverControls(POINT cursor) {
    if (!videoWindow_) return;
    POINT local = cursor;
    ScreenToClient(videoWindow_, &local);
    RECT client{};
    GetClientRect(videoWindow_, &client);
    const auto active = activePanes();
    const bool pointerFresh = GetTickCount64() - pointerLastMoved_ < kPointerHideDelayMs;
    // The settings window over the picture is not the picture: nothing
    // beneath it lights, and the right edge under it opens no browser.
    const bool pointerInsidePlayer = local.x >= 0 && local.y >= 0 &&
                                     local.x < client.right && local.y < client.bottom &&
                                     !pointerOverSettingsWindow(cursor);
    const bool playerForeground = GetForegroundWindow() == window_;
    refreshChromeGeometry(client);

    const bool barUp = dockProgress_ > 0.05F;
    const int standingVolume = pointerInsidePlayer ? standingVolumeAt(local) : -1;
    const bool overBar = barUp && barLayout_.row.visible() && pointerInsidePlayer && standingVolume < 0 &&
                         static_cast<float>(local.y) >= barLayout_.row.y;
    const bool overCaption = pointerInsidePlayer && onCaptionStrip(local);
    const int uprightVolume = pointerInsidePlayer && !overBar ? uprightVolumeAt(local) : -1;
    // Keyboard targeting follows the pointer even while the bar hides the
    // chrome. Only the bar's and the caption's own footprints exclude a pane.
    const int geometricPane = overBar || overCaption ? -1 : activePaneAt(
        static_cast<float>(local.x), static_cast<float>(local.y),
        static_cast<float>(client.right), static_cast<float>(client.bottom), active,
        layoutMode_, expandedPane_, soloPane_, paneAspectRatios(),
        autoLayoutFocus_, autoLayoutFocusPane_);
    // The chrome fades with the pointer, but which pane was last pointed at
    // has to outlive that: a keyboard command aimed at "the pane I am looking
    // at" would otherwise stop working after the pointer sat still.
    if (geometricPane >= 0) lastPointerPane_ = geometricPane;
    // Under an open menu the pane it was opened over keeps its chrome.
    if (!panelMenu_) hoverPane_ = pointerFresh && pointerInsidePlayer ? geometricPane : -1;

    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        const bool eligible = active[pane] && chromeCells_[pane].width > 0.0F &&
                              chromeCells_[pane].height > 0.0F;
        const bool dragging = (controlDrag_ == ControlDrag::PaneSeek || controlDrag_ == ControlDrag::LoopPoint) &&
                              dragPane_ == static_cast<int>(pane);
        paneChromeWanted_[pane] = shouldShowPaneTimeline(
            eligible, pointerFresh, pointerInsidePlayer, playerForeground, dragging);
    }

    // The sheet, when up, takes the pointer before anything under
    // it; only the caption's strip stands above its column, but for the
    // sheet's own keys there.
    PanelHit panelHit = pointerInsidePlayer && !overCaption ? panelHitAt(local) : PanelHit{};
    // A greyed row is the sheet's, lit by nothing, but its hint is shown.
    if (panelHit.kind == PanelHitKind::Sheet && panelHit.row < 0) {
        panelHit.row = panelGreyedRowAt(static_cast<float>(local.x), static_cast<float>(local.y), panelLayout_,
                                        panelRows_);
    }
    // Behind another window -- another program's, a dialog QuadDeck opened,
    // a settings list -- no row lights or shows its hint, as no bar button
    // does; until 2026-11-07 one did. The sheet still takes the pointer
    // there, so nothing beneath it lights either.
    if (panelHit.kind != PanelHitKind::None && panelHit.kind != PanelHitKind::Outside &&
        !pointerOnPlayer(cursor, false)) {
        panelHit = PanelHit{PanelHitKind::Sheet, -1, -1};
    }
    // An open menu holds the pointer: nothing under it lights, and the
    // button it hangs from stays lit until it closes.
    if (panelMenu_) {
        panelMenuHover(local);
        panelMenuTick();
    }
    // So does the sync panel: only its own controls light.
    if (syncPanel_) {
        const bool overVolume = barLayout_.volumeUpright && barLayout_[BarItem::Volume].contains(
            static_cast<float>(local.x), static_cast<float>(local.y));
        syncPanel_->hot = pointerInsidePlayer && !overVolume && !panelMenu_ && pointerOnPlayer(cursor, false) ? syncPanelHitTest(syncPanel_->layout, static_cast<float>(local.x),
                                                                 static_cast<float>(local.y))
                                              : SyncPanelHit{};
    }
    if (panelMenu_ && panelMenu_->inSheet) {
        panelHit = panelMenu_->anchorRow >= 0
            ? PanelHit{PanelHitKind::Button, panelMenu_->anchorRow, panelMenu_->part}
            : PanelHit{PanelHitKind::Sheet, -1, -1};
    } else if (panelMenu_ || (syncPanel_ && syncPanel_->hot.kind != SyncPanelHitKind::None)) {
        panelHit = sheetTakesPointer() ? PanelHit{PanelHitKind::Sheet, -1, -1} : PanelHit{};
    }
    // Nor does a row of the sheet light under a rail or a volume dragged
    // across it.
    if (draggingRailOrVolume() && panelHit.kind != PanelHitKind::None && panelHit.kind != PanelHitKind::Outside) {
        panelHit = PanelHit{PanelHitKind::Sheet, -1, -1};
    }
    // The docked sheet's pole takes the pointer from the sheet and the
    // picture either side of it: neither lights while it is under the
    // pointer or dragged, and the pole does (OverlayPanelScene::edgeHot).
    const bool onSheetEdge = controlDrag_ == ControlDrag::SheetEdge ||
        (controlDrag_ == ControlDrag::None && pointerInsidePlayer && !overCaption && pointerOnPlayer(cursor, false) &&
         sheetEdgeAt(local));
    if (onSheetEdge) panelHit = PanelHit{PanelHitKind::Sheet, -1, -1};
    const bool edgeChanged = onSheetEdge != sheetEdgeHot_;
    sheetEdgeHot_ = onSheetEdge;
    const bool overSheet = panelHit.kind != PanelHitKind::None && panelHit.kind != PanelHitKind::Outside;
    const bool panelChanged = hotPanelRow_ != (overSheet ? panelHit.row : -1) ||
        hotPanelKind_ != (overSheet ? panelHit.kind : PanelHitKind::None) ||
        hotPanelPart_ != (overSheet ? panelHit.part : -1);
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        const int index = static_cast<int>(pane);
        const PaneChromeLayout& chrome = paneChrome_[pane];
        bool controls = chrome.timeline.visible() || chrome.volume.visible();
        for (const auto& chip : chrome.chips) controls = controls || chip.visible();
        // A pointer resting on the pane's upright volume holds it up, as a
        // lit key holds the bar: folded under a still pointer, the next
        // press there would be the picture's or, in front of the capsule,
        // one of its keys'. Only with QuadDeck's own window under the
        // pointer, as for that key. Until 2026-12-23 a Linked strip's folded.
        const bool resting = uprightVolume == index && !overSheet && !overCaption && !panelMenu_ && !syncPanel_ &&
                             pointerOnPlayer(cursor, false);
        // The pane's strip is up under the pointer, and held up by a drag or
        // a press on it, or a menu opened from it or over its pane.
        const bool held = ((controlDrag_ == ControlDrag::PaneSeek || controlDrag_ == ControlDrag::PaneVolume ||
                            controlDrag_ == ControlDrag::LoopPoint) &&
                           dragPane_ == index) ||
                          pressedChipPane_ == index || pressedPillPane_ == index || resting ||
                          (panelMenu_ && !panelMenu_->inSheet && panelMenu_->pane == index);
        paneTimelineWanted_[pane] = paneTimelineRevealWanted(
            active[pane] && controls, pointerFresh, pointerInsidePlayer, playerForeground, held,
            geometricPane == index,
            overSheet || overBar || overCaption || panelMenu_.has_value() || syncPanel_.has_value());
    }
    hotPanelKind_ = overSheet ? panelHit.kind : PanelHitKind::None;
    hotPanelRow_ = overSheet ? panelHit.row : -1;
    hotPanelPart_ = overSheet ? panelHit.part : -1;
    if (controlDrag_ == ControlDrag::PanelSlider) {
        hotPanelKind_ = PanelHitKind::Slider;
        hotPanelRow_ = panelDragRow_;
    }
    if (controlDrag_ == ControlDrag::PanelScrollbar) hotPanelKind_ = PanelHitKind::Scrollbar;

    // Hot states. A drag keeps its own target hot regardless of the pointer,
    // and nothing else lights then, nor does another volume open: dragged up
    // from its rail, the pointer crosses the capsule's keys and the strips
    // beside it on the way.
    const OverlayHit hit = panelMenu_ ? panelMenuAnchorHit()
                         : syncPanel_ && syncPanel_->hot.kind != SyncPanelHitKind::None ? OverlayHit{}
                         : pointerInsidePlayer && !overSheet && !dragTakesPointer() ? hitTestAt(local) : OverlayHit{};
    int hotBar = -1;
    int hotCaption = -1;
    int hotChipPane = -1;
    int hotChip = -1;
    int hotPill = -1;
    int hotSkip = -1;
    int hotRail = -1;
    int hotVolume = -1;
    int hotTime = -1;
    // A bar or caption button lights from the pointer only with QuadDeck's
    // own window under it: one behind another window -- another program's,
    // a dialog QuadDeck opened, a settings list -- was lit there until
    // 2026-11-07, and, lit, held the strip and the bar up for good. The
    // button an open menu or the sync panel hangs from stays lit as before.
    // The empty window's two buttons light the same way, which until then
    // lit and named themselves behind another window.
    const auto lightsFromPointer = [&] { return panelMenu_ || pointerOnPlayer(cursor, false); };
    const int hotEmptyTab = pointerInsidePlayer && !panelMenu_ && lightsFromPointer() ? emptyTabAt(local) : -1;
    const bool hotEmptyOpen = hit.kind == OverlayHitKind::EmptyOpen && lightsFromPointer();
    const bool hotEmptyEmby = hit.kind == OverlayHitKind::EmptyEmby && lightsFromPointer();
    switch (hit.kind) {
    case OverlayHitKind::BarItem:
        if (lightsFromPointer()) hotBar = hit.item;
        break;
    case OverlayHitKind::CaptionItem:
        if (lightsFromPointer()) hotCaption = hit.item;
        break;
    case OverlayHitKind::PaneChip: hotChipPane = hit.pane; hotChip = hit.item; break;
    case OverlayHitKind::PanePill: hotPill = hit.pane; break;
    case OverlayHitKind::PaneSkip: hotSkip = hit.pane; break;
    case OverlayHitKind::PaneVolume: hotVolume = hit.pane; break;
    case OverlayHitKind::PaneTimeline: hotRail = hit.pane; break;
    case OverlayHitKind::PaneTime: hotTime = hit.pane; break;
    default: break;
    }
    if (controlDrag_ == ControlDrag::MasterSeek) hotBar = static_cast<int>(BarItem::Seek);
    if (controlDrag_ == ControlDrag::Volume) hotBar = static_cast<int>(BarItem::Volume);
    if (controlDrag_ == ControlDrag::PaneSeek) hotRail = dragPane_;
    if (controlDrag_ == ControlDrag::PaneVolume) hotVolume = dragPane_;
    // A loop's point on a rail under the pointer, which a press there takes
    // instead of seeking; dragged, it keeps its rail lit as a seek does.
    int hotBarLoop = -1;
    int hotPaneLoop = -1;
    if (controlDrag_ == ControlDrag::LoopPoint) {
        if (dragPane_ < 0) {
            hotBar = static_cast<int>(BarItem::Seek);
            hotBarLoop = loopDragPoint_;
        } else {
            hotRail = dragPane_;
            hotPaneLoop = loopDragPoint_;
        }
    } else if (controlDrag_ == ControlDrag::None) {
        if (hotBar == static_cast<int>(BarItem::Seek)) hotBarLoop = barLoopPointAt(static_cast<float>(local.x));
        if (hotRail >= 0) hotPaneLoop = paneLoopPointAt(static_cast<std::size_t>(hotRail), static_cast<float>(local.x));
    }
    const bool hotChanged = panelChanged || edgeChanged || hotBar != hotBarItem_ || hotCaption != hotCaptionItem_ || hotChipPane != hotChipPane_ ||
                            hotChip != hotChip_ || hotPill != hotPillPane_ || hotSkip != hotSkipPane_ ||
                            hotRail != hotRailPane_ || hotBarLoop != hotBarLoopPoint_ || hotPaneLoop != hotPaneLoopPoint_ ||
                            hotVolume != hotVolumePane_ || hotEmptyOpen != hotEmptyOpen_ ||
                            hotEmptyEmby != hotEmptyEmby_ || hotEmptyTab != hotEmptyTab_;
    hotEmptyTab_ = hotEmptyTab;
    hotBarItem_ = hotBar;
    hotCaptionItem_ = hotCaption;
    hotEmptyOpen_ = hotEmptyOpen;
    hotEmptyEmby_ = hotEmptyEmby;
    hotChipPane_ = hotChipPane;
    hotChip_ = hotChip;
    hotPillPane_ = hotPill;
    hotSkipPane_ = hotSkip;
    hotRailPane_ = hotRail;
    hotBarLoopPoint_ = hotBarLoop;
    hotPaneLoopPoint_ = hotPaneLoop;
    hotVolumePane_ = hotVolume;
    hotTimePane_ = hotTime;
    seekHot_ = hotBar == static_cast<int>(BarItem::Seek);
    lastLocalPointer_ = local;
    pointerInsidePlayer_ = pointerInsidePlayer;
    // Only QuadDeck under the pointer, not its rectangle: another window over
    // the right edge neither opens the browser behind it nor holds one open.
    embyEdgeHover(local, client, pointerInsidePlayer && pointerOnPlayer(cursor));

    // The volume rail unfolds while the pointer is on the speaker or the rail
    // itself, and stays out for a drag.
    const auto& volume = barLayout_[BarItem::Volume];
    const bool crossingRail = volumeOpen_ && barLayout_.volumeUpright && volume.visible() &&
        hotBar == static_cast<int>(BarItem::Seek) && local.x >= volume.x && local.x < volume.right();
    const bool wantVolume = crossingRail || hotBar == static_cast<int>(BarItem::Audio) ||
                            hotBar == static_cast<int>(BarItem::Volume) ||
                            controlDrag_ == ControlDrag::Volume;
    // A heard video's volume stands on its speaker the same way, where it is
    // not beside it. It reaches down to the speaker, so the pointer crosses
    // no gap between them.
    int wantPaneVolume = controlDrag_ == ControlDrag::PaneVolume ? dragPane_ : hotVolume;
    // Not for a picture dragged across the speaker to swap its video.
    if (wantPaneVolume < 0 && hotChipPane >= 0 && hotChip == static_cast<int>(PaneChip::Audio) &&
        audioPaneEnabled(static_cast<std::size_t>(hotChipPane)) && !(draggingPane_ && !bottomTimelineVisible())) {
        wantPaneVolume = hotChipPane;
    }
    if (wantVolume != volumeOpen_ || wantPaneVolume != paneVolumeOpen_) {
        volumeOpen_ = wantVolume;
        paneVolumeOpen_ = wantPaneVolume;
        refreshChromeGeometry(client);
    }

    const ULONGLONG now = GetTickCount64();
    if (hotChanged) hotSince_ = now;
    tooltipText_.clear();
    tooltipAnchor_ = {};
    // With its volume standing on it the speaker's name goes above that, not
    // over its foot and its 0 % mark; and under the speaker where there is no
    // room above. In a window too low for either it stays over the speaker,
    // on the volume, where it can at least be read.
    const auto standOnVolume = [&](int pane) {
        const PaneChromeLayout& chrome = paneChrome_[static_cast<std::size_t>(pane)];
        if (!chrome.volumeUpright || !chrome.volume.visible()) return;
        const OverlayRect& speaker = chrome[PaneChip::Audio];
        const OverlayRect both{speaker.x, chrome.volume.y, speaker.width, speaker.bottom() - chrome.volume.y};
        const bool room = tooltipBox(both, 0.0F, static_cast<float>(client.right), uiScale_).bottom() <=
                          static_cast<float>(client.bottom);
        tooltipAnchor_ = room ? both : speaker;
    };
    if (controlDrag_ == ControlDrag::None && pressedBarItem_ < 0 && pressedCaptionItem_ < 0 &&
        !pressedEmptyOpen_ && !pressedEmptyEmby_ && !panelMenu_ && now - hotSince_ >= kTooltipDelayMs) {
        if (overSheet) {
            const int row = panelHit.row;
            if (row >= 0 && row < static_cast<int>(panelRows_.size()) &&
                row < static_cast<int>(panelLayout_.rows.size())) {
                tooltipText_ = panelRows_[row].hint;
                tooltipAnchor_ = panelLayout_.rows[row].row;
                if (panelRows_[row].id == SettingId::SubtitleLine && panelHit.kind == PanelHitKind::Add) {
                    tooltipText_ = L"Align this line to the current video time";
                    if (!panelLayout_.rows[row].addParts.empty()) tooltipAnchor_ = panelLayout_.rows[row].addParts.front();
                }
                if (panelHit.kind == PanelHitKind::Button && panelHit.part >= 0) {
                    const auto part = static_cast<std::size_t>(panelHit.part);
                    const auto& entry = panelRows_[row];
                    if (part < panelLayout_.rows[row].parts.size() && part < entry.options.size() &&
                        entry.tool != SheetTool::None) {
                        tooltipAnchor_ = panelLayout_.rows[row].parts[part];
                        if (entry.tool == SheetTool::SetTools && part < 3)
                            tooltipText_ = part == 0 ? withShortcut(entry.options[part], KeyAction::AddVideoSet)
                                                     : entry.options[part];
                        if (entry.tool == SheetTool::SetHeading) tooltipText_ = entry.options[part];
                        if (entry.tool == SheetTool::SubtitleSource)
                            tooltipText_ = part == 0 && !entry.on ? L"Subtitles" : entry.options[part];
                    } else if (part < panelLayout_.rows[row].parts.size() &&
                               (compactEmbyTool(entry, part, tooltipAnchor_.width, uiScale_) ||
                                // A sign of its own at any width its word has no room in.
                                (entry.id == SettingId::EmbyToolbar && part == kEmbyInProgressPart &&
                                 panelLayout_.rows[row].parts[part].width < kBrowserSignBelow * uiScale_))) {
                        tooltipAnchor_ = panelLayout_.rows[row].parts[part];
                        tooltipText_ = entry.options[part];
                        if (tooltipText_ == L"\x2665") tooltipText_ = L"Favorites";
                        if (tooltipText_ == L"\x21BB") tooltipText_ = L"Refresh";
                        if (tooltipText_ == L"\x2190") tooltipText_ = L"Back";
                    }
                }
            } else if (panelHit.kind == PanelHitKind::Close) {
                tooltipText_ = withShortcut(fullEmby_ ? (panelLayout_.noPlayer ? L"Back" : L"Back to player") : L"Hide", KeyAction::Back);
                tooltipAnchor_ = panelLayout_.close;
            } else if (panelHit.kind == PanelHitKind::Switch && panelHit.part == kSheetExpand) {
                tooltipText_ = L"Open Emby in full window";
                tooltipAnchor_ = panelLayout_.expand;
            } else if (panelHit.kind == PanelHitKind::Switch) {
                const SheetFace face = kSheetFaces[static_cast<std::size_t>(panelHit.part)];
                tooltipText_ = sheetFaceName(face);
                switch (face) {
                case SheetFace::Emby: tooltipText_ = withShortcut(tooltipText_, KeyAction::Emby); break;
                case SheetFace::Folder: tooltipText_ = L"Folder of the video"; break;
                case SheetFace::VideoSets: tooltipText_ = withShortcut(tooltipText_, KeyAction::VideoSets); break;
                case SheetFace::Subtitles: tooltipText_ = withShortcut(tooltipText_, KeyAction::SubtitleBrowser); break;
                }
                tooltipAnchor_ = panelLayout_.faceTabs[static_cast<std::size_t>(panelHit.part)];
            }
        } else if (hotCaption >= 0) {
            tooltipText_ = captionItemName(static_cast<CaptionItem>(hotCaption), window_ && IsZoomed(window_),
                                           fullscreen_);
            if (fullscreen_ && hotCaption == static_cast<int>(CaptionItem::Maximize)) {
                tooltipText_ = withShortcut(tooltipText_, KeyAction::Fullscreen);
            }
            tooltipAnchor_ = captionLayout_.items[static_cast<std::size_t>(hotCaption)];
        } else if (hotEmptyTab >= 0 && emptyHint_.compact) {
            const auto index = static_cast<std::size_t>(hotEmptyTab);
            tooltipText_ = sheetFaceName(kSheetFaces[index]);
            tooltipAnchor_ = emptyHint_.tabs[index];
        } else if (hotEmptyOpen) {
            tooltipText_ = withShortcut(L"Open video files", KeyAction::OpenFiles);
            tooltipAnchor_ = emptyHint_.open;
        } else if (hotEmptyEmby) {
            tooltipText_ = withShortcut(L"Emby browser", KeyAction::Emby);
            tooltipAnchor_ = emptyHint_.emby;
        } else if (hotBar >= 0 && hotBar != static_cast<int>(BarItem::Seek) &&
            hotBar != static_cast<int>(BarItem::Time)) {
            const auto item = static_cast<BarItem>(hotBar);
            tooltipText_ = barItemName(item);
            if ((item == BarItem::Previous || item == BarItem::Next) && videoSetPlaying() >= 0) {
                tooltipText_ = item == BarItem::Previous ? L"Previous video set" : L"Next video set";
            }
            // With the subtitle page up it puts that away,
            // where F6 would show the list in its place.
            const SheetFace face = shownSheetFace();
            if (item == BarItem::Library && settingsOpen_ && face == SheetFace::Subtitles) {
                tooltipText_ = withShortcut(L"Hide", KeyAction::Back);
            } else if (const auto key = barItemKey(item)) {
                tooltipText_ = withShortcut(tooltipText_, *key);
            }
            if (item == BarItem::Solo) {
                const auto position = positionForPane(embyPlaybackTarget());
                tooltipText_ = withShortcut(barItemName(soloBarItem(position)), soloKeyAction(position));
            }
            if (item == BarItem::Subtitles) {
                if (singleLoadedPane() >= 0) tooltipText_ = L"Choose subtitles";
                else tooltipText_ += kRightClickToChoose;
            }
            if (singleLoadedPane() < 0 && anyPaneLoaded() &&
                (hotBar == static_cast<int>(BarItem::Play) || hotBar == static_cast<int>(BarItem::Stop) ||
                 hotBar == static_cast<int>(BarItem::Audio) || hotBar == static_cast<int>(BarItem::Volume))) tooltipText_ = L"All panes: " + tooltipText_;
            // Over the whole bar, not over its rail and its time; the volume
            // standing on the speaker, over that, for either of the two. In
            // a window too low for that, over the key, where it can be read.
            tooltipAnchor_ = barLayout_.volumeUpright && barLayout_[BarItem::Volume].visible() &&
                                     (item == BarItem::Audio || item == BarItem::Volume)
                ? barLayout_[BarItem::Volume] : barKeyAnchor(barLayout_, item);
            if (tooltipBox(tooltipAnchor_, 0.0F, static_cast<float>(client.right), uiScale_).bottom() >
                static_cast<float>(client.bottom)) {
                tooltipAnchor_ = barLayout_[item];
            }
        } else if (hotChip >= 0 && hotChipPane >= 0) {
            const bool repeatChip = static_cast<PaneChip>(hotChip) == PaneChip::Repeat;
            tooltipText_ = repeatChip && singleLoadedPane() >= 0
                ? L"Repeat this video when it ends"
                : repeatChip && !paneRepeatFlagInForce(paneOrigins(), static_cast<std::size_t>(hotChipPane), seekMode_)
                ? L"Repeat this video  (not beside F6 or Emby videos)"
                : repeatChip && linkedBrowserSeekBars()
                ? L"Repeat with the others once all have ended  (Linked)"
                : chipName(static_cast<PaneChip>(hotChip));
            // This video's own audio and Solo keys, by its place on the screen.
            if (static_cast<PaneChip>(hotChip) == PaneChip::Audio) {
                const auto position = positionForPane(static_cast<std::size_t>(hotChipPane));
                tooltipText_ = withShortcut(tooltipText_, audioKeyAction(position));
            } else if (static_cast<PaneChip>(hotChip) == PaneChip::Solo) {
                const auto position = positionForPane(static_cast<std::size_t>(hotChipPane));
                tooltipText_ = withShortcut(tooltipText_, soloKeyAction(position));
            } else if (static_cast<PaneChip>(hotChip) == PaneChip::Subtitles) {
                tooltipText_ = withShortcut(tooltipText_, KeyAction::SubtitlesToggle) + kRightClickToChoose;
            }
            tooltipAnchor_ = paneChrome_[static_cast<std::size_t>(hotChipPane)]
                .chips[static_cast<std::size_t>(hotChip)];
            if (static_cast<PaneChip>(hotChip) == PaneChip::Audio) standOnVolume(hotChipPane);
        } else if (hotPill >= 0) {
            // Alone (Solo) it has no pane beside it to swap with.
            tooltipText_ = paneDragHasTarget() ? L"Video menu  ·  drag the picture to swap panes" : L"Video menu";
            tooltipAnchor_ = paneChrome_[static_cast<std::size_t>(hotPill)].pill;
        } else if (hotVolume >= 0) {
            tooltipText_ = L"This video's volume";
            tooltipAnchor_ = paneChrome_[static_cast<std::size_t>(hotVolume)].volume;
            standOnVolume(hotVolume);
        }
    }
}

// ---------------------------------------------------------------------------
// The scene

void App::buildOverlayScene() {
    // What a dragged rail stands for may have changed since the last frame.
    followSeekDrag();
    followLoopDrag();
    RECT client{};
    GetClientRect(videoWindow_, &client);
    OverlayScene& scene = scene_;
    scene.width = static_cast<float>(client.right);
    scene.height = static_cast<float>(client.bottom);
    scene.scale = uiScale_;
    const auto active = activePanes();
    scene.activePaneCount = static_cast<int>(std::count(active.begin(), active.end(), true));
    const bool anyLoaded = !emptyHintShown();
    scene.anyLoaded = anyLoaded;
    scene.showEmptyHint = !anyLoaded;
    if (!anyLoaded) {
        scene.emptyFileKey = shortcut(KeyAction::OpenFiles);
        scene.emptyEmbyKey = shortcut(KeyAction::Emby);
        scene.hotEmptyTab = hotEmptyTab_;
        scene.pressedEmptyTab = pressedEmptyTab_;
    }
    scene.emptyHint = emptyHint_;
    // The sheet lies over the buttons, the browser over the whole window.
    scene.emptyButtonsAlpha = 1.0F - settingsAlpha_;
    scene.emptyOpenHot = hotEmptyOpen_;
    scene.emptyOpenPressed = pressedEmptyOpen_;
    scene.emptyEmbyHot = hotEmptyEmby_;
    scene.emptyEmbyPressed = pressedEmptyEmby_;

    scene.bar = barLayout_;
    scene.barAlpha = fullEmby_ || !anyLoaded ? 0.0F : dockProgress_;
    scene.multiple = severalPanesLoaded();
    scene.controlsOpen = syncPanel_.has_value();
    scene.playing = playbackIntended();
    scene.muted = audio_.muted();
    if (const int only = singleLoadedPane(); only >= 0) {
        const auto pane = static_cast<std::size_t>(only);
        scene.muted = scene.muted || !audioPaneEnabled(pane) || audio_.paneMuted(pane);
        scene.playing = scene.playing && !sourcePaused_[pane];
    }
    scene.fullscreen = fullscreen_;
    scene.videoSetPlaying = videoSetPlaying() >= 0;
    scene.seekable = duration_ > 0.0;
    scene.volume01 = std::clamp(audio_.volume() / maxMasterVolume(), 0.0F, 1.0F);
    scene.volumeOpen = volumeOpen_;
    scene.volumeDragging = controlDrag_ == ControlDrag::Volume;
    const double timeline = clock_.position();
    auto barShown = barTime();
    if (controlDrag_ == ControlDrag::MasterSeek) barShown.duration = seekDragLength();
    const double shownTimeline = barShown.position;
    const double shownDuration = barShown.duration;
    scene.seekable = barLayout_[BarItem::Seek].visible() && shownDuration > 0.0;
    const double shownMaster = controlDrag_ == ControlDrag::MasterSeek && shownDuration > 0.0
        ? dragFraction_ * shownDuration : shownTimeline;
    scene.seek01 = shownDuration > 0.0
        ? static_cast<float>(std::clamp(shownMaster / shownDuration, 0.0, 1.0)) : 0.0F;
    // One video's own rail, or the one video's, is in its colour.
    const int seekPane = barShown.pane >= 0 ? barShown.pane : singleLoadedPane();
    scene.seekPosition = seekPane >= 0 ? static_cast<int>(positionForPane(static_cast<std::size_t>(seekPane))) : -1;
    scene.syncLinked = severalPanesLoaded() &&
                       (perPaneTimelines() ? browserSeekMode_ : seekMode_) == SeekMode::Linked;
    scene.soloPosition = soloPane_ >= 0 && static_cast<std::size_t>(soloPane_) < kMaxPanes &&
                                 active[static_cast<std::size_t>(soloPane_)]
        ? static_cast<int>(positionForPane(static_cast<std::size_t>(soloPane_))) : -1;
    // Each video on the bar, those Solo hides too, by its place: its lane on
    // the rail, which a photo has none of, and its key's marks.
    const std::size_t targetPane = embyPlaybackTarget();
    const auto barOrigins = paneOrigins();
    scene.barVideos = {};
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        if (!paneLogicallyLoaded(pane) && paths_[pane].empty()) continue;
        OverlayBarVideo& video = scene.barVideos[positionForPane(pane)];
        video.lane = barOrigins[pane] != PaneOrigin::EmbyPhoto && (scene.syncLinked || pane == targetPane);
        video.heard = audioPaneEnabled(pane);
        video.targeted = pane == targetPane;
    }
    scene.targetPosition = anyLoaded ? static_cast<int>(positionForPane(targetPane)) : -1;
    scene.setsOpen = settingsOpen_ && videoSetsFaceShown();
    scene.libraryOpen = settingsOpen_ && !scene.setsOpen;
    // The rail several videos share marks where each of them ends: on the
    // master timeline, or in source time where the browser's videos align.
    scene.seekEnds.fill(-1.0F);
    if (scene.syncLinked && scene.seekable) {
        const bool sourceTimes = linkedBrowserSeekBars();
        for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
            // While the device comes back no video has a source: each lane
            // stays as it was.
            if (!sources_[pane] && (deviceRecoveryPending_ || renderer_.deviceLost())) continue;
            // Not open yet, or never to be, an Emby video still asked for
            // among them: it plays nowhere on the rail.
            if (!sources_[pane] || !sources_[pane]->ready() || sources_[pane]->duration() <= 0.0) {
                scene.seekEnds[positionForPane(pane)] = 0.0F;
                continue;
            }
            const double end = sourceTimes ? sources_[pane]->duration() - browserOffsets_[pane]
                : timelineDuration(sources_[pane]->duration(), startDelays_[pane], syncAdjustments_[pane],
                                   playbackRates_[pane]);
            const double fraction = end / shownDuration;
            // The longest ends with the rail itself.
            if (fraction < 0.999) scene.seekEnds[positionForPane(pane)] = static_cast<float>(std::max(0.0, fraction));
        }
    }
    // One video's own rail marks where its chapters begin.
    scene.seekMarks.clear();
    if (scene.seekable && barShown.pane >= 0) {
        scene.seekMarks = paneChapterMarks(static_cast<std::size_t>(barShown.pane), shownDuration);
    }
    // The loop that runs on the rail's time: its two points, the one a
    // drag has where the drag has it.
    const bool barLoopDragging = controlDrag_ == ControlDrag::LoopPoint && dragPane_ < 0;
    const RailLoopTimes barLoopShown = scene.seekable ? barLoop(barShown) : RailLoopTimes{};
    double barLoopA = barLoopShown.a;
    double barLoopEnd = barLoopShown.end;
    int barLoopPoint = -1;
    scene.seekLoop = {};
    if (barLoopShown.shown) {
        if (barLoopDragging && barLoopShown.owner == loopDragOwner_) {
            barLoopPoint = loopDragPoint_;
            (barLoopPoint == 1 ? barLoopEnd : barLoopA) = loopDragSeconds(barLoopShown);
        } else if (controlDrag_ == ControlDrag::None && seekHot_) {
            barLoopPoint = hotBarLoopPoint_;
        }
        scene.seekLoop = railLoopShares(barLoopA, barLoopEnd, shownDuration);
    }
    if (!scene.seekLoop.shown) barLoopPoint = -1;
    scene.seekLoopHot = barLoopPoint;
    scene.seekHot = seekHot_;
    scene.seekDragging = controlDrag_ == ControlDrag::MasterSeek || barLoopDragging;
    scene.seekHoverX = -1.0F;
    scene.seekHoverText.clear();
    scene.seekBlock = {};
    scene.seekPreviews = {};
    if ((scene.seekHot || scene.seekDragging) && shownDuration > 0.0 && barLayout_[BarItem::Seek].visible()) {
        // Over a loop's point, or dragging one, the time and the picture
        // are that point's, where it stands.
        const bool seeking = controlDrag_ == ControlDrag::MasterSeek;
        const float fraction = barLoopPoint >= 0 ? (barLoopPoint == 1 ? scene.seekLoop.b01 : scene.seekLoop.a01)
            : seeking ? dragFraction_
            : railFraction(static_cast<float>(lastLocalPointer_.x), barLayout_[BarItem::Seek],
                           kRailInset * uiScale_);
        float x = barLoopPoint >= 0 || seeking
            ? railPointX(barLayout_[BarItem::Seek], kRailInset * uiScale_, fraction)
            : static_cast<float>(lastLocalPointer_.x);
        if (seeking && fineSeek_.used) {
            // The mark goes by parts of a pixel then: drawn on whole ones,
            // or the time over it would shimmer.
            x = std::round(x);
            scene.seek01 = railFraction(x, barLayout_[BarItem::Seek], kRailInset * uiScale_);
        }
        scene.seekHoverX = x;
        if (barLoopPoint >= 0) {
            scene.seekHoverText = (barLoopPoint == 1 ? L"Loop B  " : L"Loop A  ") +
                formatTime(loopSecondsOnRail(barLoopShown, barLoopPoint == 1 ? barLoopEnd : barLoopA));
        } else {
            scene.seekHoverText = (scene.syncLinked ? L"All: " : scene.multiple ? paneLabel(targetPane) + L": " : std::wstring{}) +
                (seeking ? draggedTimeText(fraction * shownDuration, shownDuration, barLayout_[BarItem::Seek],
                                           kRailInset * uiScale_)
                         : formatTime(fraction * shownDuration));
            // One video's own rail names the chapter there too, but for a
            // fine step, which says itself instead.
            if (seeking && fineSeek_.step > 0) {
                scene.seekHoverText += fineSeekNote();
            } else if (barShown.pane >= 0) {
                scene.seekHoverText +=
                    paneChapterNote(static_cast<std::size_t>(barShown.pane), fraction * shownDuration);
            }
        }
        // Over the time, a picture of each video there, side by side: the
        // only video's or the rail's own, or each linked one's that plays
        // at that point, in its own time.
        const double at = fraction * shownDuration;
        PaneArray<float> aspects{};
        PaneArray<OverlaySeekPreview> previews{};
        std::size_t count = 0;
        const auto preview = [&](std::size_t pane, double seconds) {
            bool shown = false;
            auto picture = requestSeekPreview(pane, seconds, shown);
            if (!shown) return;
            previews[count] = {{}, std::move(picture), static_cast<int>(positionForPane(pane)), static_cast<int>(pane)};
            aspects[count] = sources_[pane]->videoDisplayAspect();
            ++count;
        };
        if (barShown.pane >= 0) {
            preview(static_cast<std::size_t>(barShown.pane), at);
        } else {
            const bool sourceTimes = linkedBrowserSeekBars();
            const auto origins = paneOrigins();
            for (std::size_t position = 0; position < kMaxPanes; ++position) {
                const std::size_t pane = paneForPosition(position);
                if (pane >= sources_.size() || !sources_[pane] || !sources_[pane]->ready() ||
                    origins[pane] == PaneOrigin::Empty || origins[pane] == PaneOrigin::EmbyPhoto) continue;
                const double duration = sources_[pane]->duration();
                if (sourceTimes) {
                    const double own = at + browserOffsets_[pane];
                    if (own >= 0.0 && own <= duration) preview(pane, own);
                } else if (sourceIsActive(at, startDelays_[pane], syncAdjustments_[pane], playbackRates_[pane])) {
                    preview(pane, std::clamp(mappedSourceTime(pane, at), 0.0, duration));
                }
            }
        }
        // One block standing on the bar, no lower than its top.
        const float s = uiScale_;
        scene.seekBlock = barRailBlock(aspects, count, x, railTextWidth(scene.seekHoverText), barLayout_.row.y,
                                       barLayout_.row.right(), captionInset() + 8.0F * s, s,
                                       singleLoadedPane() >= 0);
        for (std::size_t index = 0; index < count; ++index) previews[index].rect = scene.seekBlock.pictures[index];
        scene.seekPreviews = std::move(previews);
    }
    scene.timeText = barLayout_[BarItem::Time].visible()
        ? timeAndLengthText(shownMaster, shownDuration, remainingTime_)
        : L"";
    // While the bar is hidden its rail stays along the window's bottom edge
    // as a thin line, if the viewer keeps it, and flashes there as a key
    // seeks. Among Independent videos each has its own (below), and the
    // flash is the one moved.
    const float seekFlash = flashStrength(GetTickCount64(), seekFlashUntil_, kSeekFlashFadeMs);
    const bool linkedLine = bottomTimelineVisible();
    scene.progressLine = {};
    if (linkedLine && shownDuration > 0.0) {
        const auto look = progressLineLook(progressLine_, seekFlash, 1.0F - dockProgress_, uiScale_);
        scene.progressLine.track = progressLineRect({0.0F, 0.0F, videoAreaWidth(scene.width), scene.height},
                                                    look.thickness);
        scene.progressLine.position01 = scene.seek01;
        scene.progressLine.alpha = look.alpha;
        scene.progressLine.position = scene.seekPosition;
        scene.progressLine.loop = scene.seekLoop;
    }
    scene.hotBarItem = hotBarItem_;
    scene.pressedBarItem = pressedBarItem_;
    scene.caption = captionLayout_;
    // The title ends where the sheet begins.
    if (settingsAlpha_ > 0.0F) {
        auto& title = scene.caption.title;
        title.width = std::clamp(panelLayout_.sheet.x - 8.0F * uiScale_ - title.x, 0.0F, title.width);
    }
    scene.captionAlpha = captionAlpha();
    scene.captionTitle = anyLoaded ? paneName(targetPane) : std::wstring{};
    if (!anyLoaded && windowTitle_.size() > 8) scene.captionTitle = windowTitle_.substr(8);
    if (anyLoaded) {
        const auto place = panePlace(targetPane);
        if (!place.empty()) scene.captionTitle += L"   \x00b7   " + place;
        if (scene.soloPosition >= 0 && !fullEmby_) scene.captionTitle += L"   /   Solo";
    }
    if (fullEmby_ && anyLoaded) scene.timeText = formatTime(currentSourceTime(targetPane));
    scene.maximized = window_ && IsZoomed(window_);
    scene.hotCaptionItem = hotCaptionItem_;
    scene.pressedCaptionItem = pressedCaptionItem_;
    scene.subtitleSize = subtitleSettings_.size;
    scene.subtitlePosition = subtitleSettings_.position;
    scene.subtitleBackground = subtitleSettings_.background;
    // The bar's switch is the only video's; beside others each has its own.
    scene.subtitlesOn = anyLoaded && subtitlesSwitchedOn(static_cast<int>(targetPane));
    const auto trackName = [&](std::size_t pane) -> std::wstring {
        const int selected = paneAudioTrack(pane);
        if (sources_[pane] && sources_[pane]->ready()) {
            const auto tracks = sources_[pane]->audioTracks();
            for (std::size_t index = 0; index < tracks.size(); ++index) {
                if (tracks[index].streamIndex == selected) {
                    return audioTrackKeyName(tracks[index].language, tracks[index].title, index + 1);
                }
            }
        }
        return L"Audio";
    };
    const auto speedName = [&](std::size_t pane) {
        wchar_t rate[32]{};
        swprintf_s(rate, L"%.3g\x00d7", playbackRates_[pane]);
        return std::wstring(rate);
    };
    const auto viewName = [&](std::size_t pane) {
        const auto mode = shownView(pane).mode;
        // The bar's key has no room for both of Smart fill's words.
        if (mode == ViewMode::SmartFill) return L"Smart";
        return mode == ViewMode::Fit ? L"Fit" : mode == ViewMode::Stretch ? L"Stretch" : L"Fill";
    };
    if (anyLoaded && !scene.multiple && scene.barAlpha > 0) {
        scene.track = trackName(targetPane);
        scene.subtitleName = scene.subtitlesOn ? subtitleLabel(targetPane) : L"Off";
        scene.speed = speedName(targetPane);
        scene.view = viewName(targetPane);
    }
    scene.subtitleLocale = subtitleLocale();

    bool railBlockShown = false;
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        OverlayPaneScene& out = scene.panes[pane];
        out = {};
        paneSkipRects_[pane] = {};
        out.active = active[pane];
        // A closed pane's libass goes, with the fonts its video brought.
        if (pane >= sources_.size() || !sources_[pane]) {
            assPanes_[pane] = {};
            picturePanes_[pane] = {};
        }
        // So does its thumbnailer, and every one with the switch off.
        if (!seekThumbnails_ || pane >= sources_.size() || !sources_[pane]) seekThumbnailers_[pane].reset();
        if (!out.active) continue;
        out.cell = chromeCells_[pane];
        out.chrome = paneChrome_[pane];
        out.chromeAlpha = paneChromeAlpha_[pane];
        out.timelineAlpha = paneTimelineAlpha_[pane];
        out.hovered = static_cast<int>(pane) == hoverPane_;
        out.targeted = pane == embyPlaybackTarget();
        out.position = static_cast<int>(positionForPane(pane));
        const PaneChromeLayout& chrome = paneChrome_[pane];
        if (chrome.pill.visible()) {
            const auto cutTo = [&](const std::wstring& name, const OverlayRect& room) {
                if (!room.visible()) return std::wstring();
                return paneNameCut(name, room.width, [&](const std::wstring& text) {
                    return overlay_.measureText(text, OverlayTextStyle::DeckWord, uiScale_);
                });
            };
            const std::wstring name = paneName(pane);
            out.name = cutTo(name, chrome.label.name);
            out.stripName = cutTo(name, chrome.name);
            out.place = panePlace(pane);
        }
        out.audioOn = audioPaneEnabled(pane);
        out.paused = sourcePaused_[pane];
        out.solo = soloPane_ == static_cast<int>(pane);
        // One video's repeat is what happens when it ends; among several
        // it is the video's own flag.
        out.repeat = singleLoadedPane() == static_cast<int>(pane) ? playOrder_ == PlayOrder::RepeatOne
                                                                   : sourceAutoRepeat_[pane];
        out.repeatIdle = paneRepeatSavedButIdle(pane);
        out.repeatInForce = out.repeat && !out.repeatIdle && chrome.pill.visible() &&
                            activeSeekMode() == SeekMode::Independent;
        out.timeHot = hotTimePane_ == static_cast<int>(pane);
        const bool usable = sources_[pane] && sources_[pane]->ready() && sources_[pane]->duration() > 0.0;
        out.seekable = usable;
        if (usable) {
            const double sourceDuration = sources_[pane]->duration();
            const bool isActive = sourceIsActive(timeline, startDelays_[pane],
                                                 syncAdjustments_[pane], playbackRates_[pane]);
            out.waiting = !isActive;
            double shown = 0.0;
            if (controlDrag_ == ControlDrag::PaneSeek && dragPane_ == static_cast<int>(pane)) {
                shown = dragFraction_ * sourceDuration;
            } else if (isActive) {
                shown = std::clamp(mappedSourceTime(pane, timeline), 0.0, sourceDuration);
            }
            out.position01 = static_cast<float>(shown / sourceDuration);
            out.railMarks = paneChapterMarks(pane, sourceDuration);
            // Its own loop while it runs, on its own rail and its line.
            const bool loopDragging = controlDrag_ == ControlDrag::LoopPoint && dragPane_ == static_cast<int>(pane);
            const RailLoopTimes ownLoop = paneRailLoop(pane);
            double ownLoopA = ownLoop.a;
            double ownLoopEnd = ownLoop.end;
            int ownLoopPoint = -1;
            if (ownLoop.shown) {
                if (loopDragging && ownLoop.owner == loopDragOwner_) {
                    ownLoopPoint = loopDragPoint_;
                    (ownLoopPoint == 1 ? ownLoopEnd : ownLoopA) = loopDragSeconds(ownLoop);
                } else if (controlDrag_ == ControlDrag::None && hotRailPane_ == static_cast<int>(pane)) {
                    ownLoopPoint = hotPaneLoopPoint_;
                }
                out.railLoop = railLoopShares(ownLoopA, ownLoopEnd, sourceDuration);
            }
            if (!out.railLoop.shown) ownLoopPoint = -1;
            out.railLoopHot = ownLoopPoint;
            if (!linkedLine) {
                const auto look = progressLineLook(
                    progressLine_, seekFlashPane_ < 0 || seekFlashPane_ == static_cast<int>(pane) ? seekFlash : 0.0F,
                    1.0F - paneBlockLook(chrome, paneChromeAlpha_[pane], paneTimelineAlpha_[pane]).alpha, uiScale_);
                out.progressLine = {progressLineRect(overlayRect(out.cell), look.thickness), out.position01,
                                    look.alpha, out.position, out.railLoop};
            }
            if (subtitlesDrawn(pane) && isActive) {
                const SubtitleSelection& drawnNow = drawnSubtitle(pane);
                const double at = shown - subtitleDelay_[pane];
                bool drawn = false;
                if (drawnNow.kind == SubtitleKind::Embedded &&
                    sources_[pane]->subtitleStreamIsPictures(drawnNow.stream)) {
                    // A stream of pictures: what it painted, where it
                    // painted it; there is no line of text to fall back on.
                    out.subtitleImage = renderPictureSubtitles(pane, at);
                    drawn = true;
                    // What of it stands low rises clear of the bar and of
                    // the pane's label or strip, as lines of text do, where
                    // they would cover it; together, and not off the pane's
                    // top.
                    if (out.subtitleImage) {
                        const float clear = out.cell.y + out.cell.height - paneSubtitleClearance(pane);
                        float cover = 0.0F;
                        float over = out.cell.height;
                        for (const SubtitlePiece& piece : out.subtitleImage->pieces) {
                            if (!subtitlePieceIsLow(piece, overlayRect(out.cell))) continue;
                            cover = std::max(cover, static_cast<float>(piece.y + piece.height) - clear);
                            over = std::min(over, static_cast<float>(piece.y) - out.cell.y);
                        }
                        out.subtitleImageLift = static_cast<int>(std::max(0.0F, std::min(std::ceil(cover), over)));
                    }
                } else {
                    // As their script draws them, where libass can.
                    POINT origin{};
                    out.subtitleImage = renderAssSubtitles(pane, at, drawn, origin);
                    out.subtitleImageX = origin.x;
                    out.subtitleImageY = origin.y;
                }
                if (!drawn) {
                    // Plain lines otherwise. A stream inside the file is
                    // asked of the source, which is still reading it;
                    // anything else was parsed whole.
                    SubtitleLines lines;
                    if (drawnNow.kind == SubtitleKind::Embedded) {
                        lines = sources_[pane]->subtitleLinesAt(at);
                    } else if (subtitles_[pane]) {
                        lines = subtitleLinesAt(*subtitles_[pane], at);
                    }
                    out.subtitle = std::move(lines.bottom);
                    out.subtitleTop = std::move(lines.top);
                    out.subtitleLift = paneSubtitleClearance(pane);
                }
            }
            const auto cache = sources_[pane]->cacheStats();
            if (cache.enabled && cache.aheadSeconds > 0.0) {
                out.buffered01 = static_cast<float>(
                    std::min(sourceDuration, shown + cache.aheadSeconds) / sourceDuration);
            }
            // The time and the length after it, or what is left once the
            // viewer has clicked it; alone, the time or that. A video that
            // waits for its turn says so, but while its rail is dragged.
            const bool seeking = controlDrag_ == ControlDrag::PaneSeek && dragPane_ == static_cast<int>(pane);
            const std::wstring left = remainingTimeText(shown, sourceDuration);
            const std::wstring whole = formatTime(sourceDuration);
            const bool waits = !isActive && !seeking;
            out.timeText = waits ? std::wstring(L"wait") : formatTime(shown);
            out.lengthText = L"/ " + (remainingTime_ ? left : whole);
            out.shortTimeText = remainingTime_ && !waits ? left : out.timeText;
            // The room is for the longest of them, whichever is shown: the
            // time never reads longer, so nothing moves as it counts, nor
            // when a click on it changes what it counts.
            measurePaneTime(pane, whole);
            // Over the rail, where the pointer is on it or drags it: the time
            // there, and what a seek there reaches -- this video or all.
            const OverlayRect& rail = chrome.timeline;
            const bool dragging = seeking;
            if ((dragging || loopDragging || hotRailPane_ == static_cast<int>(pane)) && rail.visible()) {
                const float inset = kRailInset * uiScale_;
                // Over a loop's point, or dragging one: that point's time.
                const float fraction = ownLoopPoint >= 0 ? (ownLoopPoint == 1 ? out.railLoop.b01 : out.railLoop.a01)
                    : dragging ? dragFraction_
                    : railFraction(static_cast<float>(lastLocalPointer_.x), rail, inset);
                const double target = fraction * sourceDuration;
                out.railX = railPointX(rail, inset, fraction);
                if (dragging && fineSeek_.used) {
                    // On whole pixels, as on the bar's rail.
                    out.railX = std::round(out.railX);
                    out.position01 = railFraction(out.railX, rail, inset);
                }
                const std::wstring time = dragging ? draggedTimeText(target, sourceDuration, rail, inset)
                                                   : formatTime(target);
                const bool fineStep = dragging && fineSeek_.step > 0;
                out.railText = ownLoopPoint >= 0
                    ? (ownLoopPoint == 1 ? L"Loop B  " : L"Loop A  ") +
                          formatTime(ownLoopPoint == 1 ? ownLoopEnd : ownLoopA)
                    : (paneSeekAffectsAll(pane, target) ? std::wstring(L"All linked  ")
                                                        : paneLabel(pane) + L" only  ") +
                          time + (fineStep ? fineSeekNote() : paneChapterNote(pane, target));
                if (fineStep) {
                    // Wider than the pane it does without what the seek
                    // reaches, then without the word.
                    const float room = uncoveredCell(pane).width - 2.0F * RailBlockMetrics{}.padding * uiScale_;
                    if (railTextWidth(out.railText) > room) out.railText = time + fineSeekNote();
                    if (railTextWidth(out.railText) > room) out.railText = time + fineSeekNote(true);
                }
                // Above that, the picture there, kept inside the part of the
                // pane the docked sheet leaves free, and both clear of the
                // floating bar while it is up.
                bool previewShown = false;
                auto picture = requestSeekPreview(pane, target, previewShown);
                const RailBlockLayout block = layOutRailBlock(
                    pane, out.railX, out.railText,
                    previewShown ? std::optional<float>(sources_[pane]->videoDisplayAspect()) : std::nullopt);
                out.railBlock = block;
                if (previewShown) {
                    out.railPreview = {block.picture, std::move(picture), out.position, static_cast<int>(pane)};
                }
                railBlockPane_ = static_cast<int>(pane);
                railBlockReached_ = block.reached;
                railBlockShown = true;
            }
            // Its opening or its credits, while it plays them: the
            // button that skips them, clear of the strip and the bar.
        } else {
            // Not open yet, its length unknown: its strip keeps the room of a
            // video over an hour, so opening it moves nothing on a narrow
            // one, or brings back a button.
            out.timeText = out.shortTimeText = L"\x2014";
            measurePaneTime(pane, L"0:00:00");
        }
        out.subtitlesOn = subtitlesSwitchedOn(static_cast<int>(pane));
        out.railHot = hotRailPane_ == static_cast<int>(pane);
        out.railDragging = (controlDrag_ == ControlDrag::PaneSeek || controlDrag_ == ControlDrag::LoopPoint) &&
                           dragPane_ == static_cast<int>(pane);
        out.hotChip = hotChipPane_ == static_cast<int>(pane) ? hotChip_ : -1;
        out.pressedChip = pressedChipPane_ == static_cast<int>(pane) ? pressedChip_ : -1;
        out.pillHot = hotPillPane_ == static_cast<int>(pane);
        out.pillPressed = pressedPillPane_ == static_cast<int>(pane);
        out.volume01 = controlDrag_ == ControlDrag::PaneVolume && dragPane_ == static_cast<int>(pane)
            ? dragFraction_ : std::clamp(audio_.paneVolume(pane), 0.0F, 1.0F);
        out.volumeHot = hotVolumePane_ == static_cast<int>(pane);
        out.volumeDragging = controlDrag_ == ControlDrag::PaneVolume && dragPane_ == static_cast<int>(pane);
        out.dragSource = draggingPane_ && dragSourcePane_ == static_cast<int>(pane);
        out.dropTarget = draggingPane_ && dropTargetPane_ == static_cast<int>(pane) &&
                         dropTargetPane_ != dragSourcePane_;
    }
    // Off the rail, or with its strip gone, the next one starts on the strip.
    if (!railBlockShown) {
        railBlockPane_ = -1;
        railBlockReached_ = 0.0F;
    }

    // Collect the offers in one stable corner, including when the bar is hidden.
    if (!fullEmby_ && !settingsOpen_ && settingsAlpha_ <= 0.0F && !syncPanel_) {
        int first = -1;
        int count = 0;
        auto kind = emby::SkipOffer::None;
        bool mixed = false;
        for (std::size_t i = 0; i < kMaxPanes; ++i) {
            const auto offer = paneSkipOffer(i);
            if (offer == emby::SkipOffer::None || !scene.panes[i].active || !overlayRect(scene.panes[i].cell).visible()) continue;
            if (first < 0) {
                first = static_cast<int>(i);
                kind = offer;
            }
            mixed |= offer != kind;
            ++count;
        }
        if (first >= 0) {
            const auto i = static_cast<std::size_t>(first);
            auto& item = scene.panes[i];
            const float bottom = barLayout_.row.visible() ? barLayout_.row.y : scene.height;
            const SkipWords words = skipWords(mixed ? emby::SkipOffer::None : kind);
            item.skip = skipButtonRect({0, captionInset(), scene.width, bottom - captionInset()}, uiScale_, words.width);
            item.skipCount = count;
            item.skipText = words.caption;
            item.skipHot = hotSkipPane_ == first;
            item.skipPressed = pressedSkipPane_ == first;
            paneSkipRects_[i] = item.skip;
        }
    }
    scene.notice = noticeText_;
    scene.noticeLevel = noticeLevel_;
    scene.noticeAlpha = 0.0F;
    if (noticeUntil_ > 0) {
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG remaining = noticeUntil_ > now ? noticeUntil_ - now : 0;
        scene.noticeAlpha = std::min(1.0F, static_cast<float>(remaining) / static_cast<float>(kNoticeFadeMs));
    }
    scene.tooltip = tooltipText_;
    scene.tooltipAnchor = tooltipAnchor_;

    OverlayPanelScene& panel = scene.panel;
    panel.alpha = settingsAlpha_;
    panel.tileTimeMs = static_cast<std::uint32_t>(lastRenderTick_);
    const SheetFace face = shownSheetFace();
    panel.title = sheetFaceName(face);
    panel.position = sheetPosition();
    switch (face) {
    case SheetFace::Emby: panel.titleNote = embyTitleNote(); break;
    case SheetFace::VideoSets: panel.titleNote = videoSetCountText(); break;
    // While it does: not once it is scrolled away from there, nor with
    // nothing listed.
    case SheetFace::Subtitles:
        panel.titleNote = subtitleBrowser_.follow && !subtitleBrowser_.list.entries().empty() ? L"Follows what plays" : L"";
        break;
    case SheetFace::Folder: panel.titleNote.clear(); break;
    }
    panel.thumbnails = &thumbnails_;
    // App's rows and layout, not a copy: a long list would cost a copy of
    // every row each frame.
    const bool shown = settingsAlpha_ > 0.0F;
    panel.sharedLayout = shown ? &panelLayout_ : nullptr;
    panel.sharedRows = shown ? &panelRows_ : nullptr;
    // Its faces, by their own signs; the column of tabs is the settings
    // window's.
    panel.tabs.clear();
    panel.tabGlyphs.clear();
    panel.tab = -1;
    panel.face = static_cast<int>(face);
    panel.hotKind = hotPanelKind_;
    panel.hotRow = hotPanelRow_;
    panel.hotPart = hotPanelPart_;
    panel.pressedKind = pressedPanelKind_;
    panel.pressedRow = pressedPanelRow_;
    panel.pressedPart = pressedPanelPart_;
    panel.dragRow = controlDrag_ == ControlDrag::PanelSlider ? panelDragRow_ : -1;
    panel.scrollbarHot = hotPanelKind_ == PanelHitKind::Scrollbar;
    panel.scrollbarDragging = controlDrag_ == ControlDrag::PanelScrollbar;
    panel.edgeHot = sheetEdgeHot_ && sheetDocked();
    if (shown) panel.scrollMarks = panelScrollMarks_;
    else panel.scrollMarks.clear();

    OverlayPanelMenuScene& menu = scene.panelMenu;
    if (panelMenu_ && (shown || !panelMenu_->inSheet)) {
        const auto& open = *panelMenu_;
        const ULONGLONG now = GetTickCount64();
        const auto fadeIn = [&](ULONGLONG since) {
            const float t = std::clamp(static_cast<float>(now - since) / kPanelMenuFadeMs, 0.0F, 1.0F);
            return 1.0F - (1.0F - t) * (1.0F - t);
        };
        const float eased = fadeIn(open.openedAt);
        // The sheet's drop-down fades with the sheet.
        const float alpha = open.inSheet ? settingsAlpha_ : 1.0F;
        menu.surface = open.inSheet ? panel.position : -1;
        menu.items = open.menu.items;
        if (open.menu.embyCover) menu.embyCover = *open.menu.embyCover;
        else menu.embyCover.clear();
        menu.layout = open.layout;
        menu.anchor = open.anchor;
        menu.bounds = panelMenuBounds();
        menu.placement = open.placement;
        menu.metrics = open.metrics;
        menu.highlighted = open.highlighted;
        menu.pressed = open.pressedDepth == 0 ? open.pressed : -1;
        menu.position = open.pane >= 0 && open.pane < static_cast<int>(kMaxPanes)
            ? static_cast<int>(positionForPane(static_cast<std::size_t>(open.pane))) : -1;
        menu.alpha = eased * alpha;
        // Out of its button: down from one above it, up from one below.
        menu.offset = (1.0F - eased) * kPanelMenuSlide * uiScale_ * (open.layout.above ? 1.0F : -1.0F);
        // Its submenus fade in where they stand.
        menu.submenus.clear();
        for (std::size_t depth = 1; depth <= open.submenus.size(); ++depth) {
            const auto& submenu = open.submenus[depth - 1];
            menu.submenus.push_back({submenu.from, submenu.layout, submenu.highlighted,
                                     open.pressedDepth == depth ? open.pressed : -1,
                                     fadeIn(submenu.openedAt) * alpha});
        }
    } else {
        menu = {};
    }

    OverlaySyncPanelScene& sync = scene.syncPanel;
    sync = {};
    if (syncPanel_) {
        const auto& open = *syncPanel_;
        const float t = std::clamp(static_cast<float>(GetTickCount64() - open.openedAt) / kPanelMenuFadeMs, 0.0F, 1.0F);
        const float eased = 1.0F - (1.0F - t) * (1.0F - t);
        sync.layout = open.layout;
        sync.alpha = eased;
        // It rises out of its key, as a menu above its button comes down.
        sync.offset = (1.0F - eased) * kPanelMenuSlide * uiScale_;
        const SeekMode mode = perPaneTimelines() ? browserSeekMode_ : seekMode_;
        sync.mode = static_cast<int>(mode);
        sync.hint = mode == SeekMode::Independent ? L"Seek the selected video" : L"Seek all videos";
        const bool independent = mode == SeekMode::Independent;
        for (std::size_t index = 0; index < open.layout.rowCount; ++index) {
            const std::size_t pane = open.panes[index];
            auto& row = sync.rows[index];
            row.position = static_cast<int>(positionForPane(pane));
            row.label = paneLabel(pane);
            row.name = paneName(pane);
            row.selected = targetPane == pane;
            row.heard = audioPaneEnabled(pane) && !audio_.paneMuted(pane);
            row.volume = std::clamp(audio_.paneVolume(pane), 0.0F, 1.0F);
            row.paused = sourcePaused_[pane];
            row.solo = soloPane_ == static_cast<int>(pane);
            row.track = trackName(pane);
            row.subtitles = subtitlesSwitchedOn(static_cast<int>(pane)) ? subtitleLabel(pane) : L"Off";
            row.rate = speedName(pane);
            row.view = viewName(pane);
            row.time = sources_[pane] && sources_[pane]->ready() ? formatTime(currentSourceTime(pane)) : L"\x2014";
            const double offset = paneOffsetSeconds(pane);
            row.offsetSet = offset != 0.0;
            row.offset = syncOffsetText(offset);
            row.repeat = sourceAutoRepeat_[pane];
            row.repeatInForce = independent && !paneRepeatSavedButIdle(pane) &&
                                paneRepeatFlagInForce(paneOrigins(), pane, seekMode_);
        }
        sync.resetEnabled = anyPaneOffset();
        sync.resetKey = shortcut(KeyAction::ResetOffsets);
        sync.footHint = independent ? L"Wheel on offset: \x00B1" L"0.1 s" : L"Repeat needs Independent";
        sync.hot = open.hot;
        sync.pressed = open.pressing ? open.pressed : SyncPanelHit{};
    }
}

// ---------------------------------------------------------------------------
// Notices

void App::showNotice(const std::wstring& text, ULONGLONG milliseconds) {
    noticeText_ = text;
    noticeUntil_ = GetTickCount64() + milliseconds;
    noticeLevel_ = -1.0F;
}

std::wstring App::draggedTimeText(double target, double duration, const OverlayRect& rail, float inset) const {
    const float length = rail.width - 2.0F * inset;
    const bool tenths = fineSeek_.used && length > 0.0F &&
                        duration / (static_cast<double>(length) * fineSeekDivisor(fineSeek_.step)) < 1.0;
    return tenths ? formatTimeTenths(target) : formatTime(target);
}

std::wstring App::fineSeekNote(bool shortened) const {
    if (fineSeek_.step <= 0) return {};
    return std::wstring(L"  \x00B7  ") + (shortened ? L"1/" : L"Fine 1/") +
           std::to_wstring(fineSeekDivisor(fineSeek_.step));
}

float App::railTextWidth(const std::wstring& text) {
    return overlay_.ready() ? overlay_.measureRailWords(text, uiScale_)
                            : 8.0F * uiScale_ * static_cast<float>(text.size());
}

OverlayRect App::uncoveredCell(std::size_t pane) const {
    OverlayRect cell = overlayRect(chromeCells_[pane]);
    cell.width = std::min(cell.right(), videoAreaWidth(scene_.width)) - cell.x;
    return cell;
}

RailBlockLayout App::layOutRailBlock(std::size_t pane, float x, const std::wstring& text,
                                     std::optional<float> pictureAspect) {
    RailBlockOptions options;
    options.x = x;
    options.foot = paneChrome_[pane].strip.y;
    options.textWidth = railTextWidth(text);
    options.withPicture = pictureAspect.has_value();
    options.pictureAspect = pictureAspect.value_or(0.0F);
    options.top = std::max(chromeCells_[pane].y, captionInset());
    options.reached = railBlockPane_ == static_cast<int>(pane) ? railBlockReached_ : 0.0F;
    return railBlockLayout(uncoveredCell(pane), options, uiScale_);
}

std::shared_ptr<const SeekThumbnail> App::requestSeekPreview(std::size_t pane, double seconds, bool& shown) {
    shown = false;
    if (!seekThumbnails_ || pane >= sources_.size() || !sources_[pane] || !sources_[pane]->ready() ||
        !(sources_[pane]->duration() > 0.0)) {
        return nullptr;
    }
    const VideoSource& source = *sources_[pane];
    if (source.path().empty()) return nullptr;
    auto& thumbnailer = seekThumbnailers_[pane];
    if (!thumbnailer || thumbnailer->path() != source.path() || thumbnailer->headers() != source.httpHeaders()) {
        thumbnailer = std::make_unique<SeekThumbnailer>(source.path(), source.httpHeaders());
    }
    if (thumbnailer->failed()) return nullptr;
    shown = true;
    thumbnailer->request(std::clamp(seconds, 0.0, source.duration()),
                         // The only video's is on the bar, and larger.
                         static_cast<int>(std::lround((singleLoadedPane() >= 0 ? BarRailBlockMetrics{}.only
                                                                              : SeekPreviewMetrics{}).width * uiScale_)),
                         source.videoQuarterTurns());
    return thumbnailer->latest();
}

void App::toggleRemainingTime() {
    remainingTime_ = !remainingTime_;
    controlsLastInteraction_ = GetTickCount64();
    scheduleAppSettingsSave();
}

void App::flashSeekLine(int pane) {
    seekFlashPane_ = pane;
    seekFlashUntil_ = GetTickCount64() + kSeekFlashMs;
}

void App::expireNotice(ULONGLONG now) {
    if (noticeUntil_ && now >= noticeUntil_) {
        noticeUntil_ = 0;
        noticeText_.clear();
    }
    // A build's WARP fallback, once run() has loaded the settings and a
    // session and queued the launch's files, none of them is left to open
    // and no notice is up: after the launch's or the rebuild's own notices,
    // for its whole time.
    if (warpFallbackNoticeDue_ && noticeText_.empty() && externalOpenReady_ &&
        std::none_of(externalOpenBatches_.begin(), externalOpenBatches_.end(),
                     [](const ExternalOpenBatch& batch) { return batch.startup; })) {
        warpFallbackNoticeDue_ = false;
        noticeWarpFallback();
    }
}

void App::toggleMute() {
    audio_.setMuted(!audio_.muted());
    showNotice(audio_.muted() ? L"Muted" : L"Unmuted");
    updateTitle();
    scheduleAppSettingsSave();
}

void App::toggleSolo(int pane) {
    if (pane < 0 || pane >= static_cast<int>(kMaxPanes)) return;
    soloPane_ = soloPane_ == pane ? -1 : pane;
    // The video shown alone is the one the keys are for (soloVideoAt).
    if (soloPane_ >= 0) embyTargetPane_ = soloPane_;
    soloAudioFollow();
    showNotice(soloPane_ >= 0
        ? L"Solo V" + std::to_wstring(positionForPane(static_cast<std::size_t>(pane)) + 1)
        : L"Back to grid");
}

std::size_t App::soloButtonCount() const {
    const auto active = activePanes();
    const auto count = static_cast<std::size_t>(std::count(active.begin(), active.end(), true));
    return count >= 2 ? count : 0;
}

void App::soloVideoAt(std::size_t position) {
    // The loaded videos have the first places (panesByPosition), numbered
    // as in the grid whatever is alone now.
    if (position >= soloButtonCount()) return;
    const int pane = static_cast<int>(paneForPosition(position));
    if (soloPane_ == pane) {
        showAllVideos();
        return;
    }
    soloPane_ = pane;
    // Among F6 and Emby videos the keys are for the selected one, and the
    // one alone on the screen is it: selected without a click, the arrows,
    // Home and Page Down moved the hidden one that was selected before. Not
    // embySelectTarget, which brings the controls up.
    embyTargetPane_ = pane;
    soloAudioFollow();
    showNotice(L"Solo V" + std::to_wstring(position + 1));
}

void App::soloAudioFollow() {
    unsigned loaded = 0;
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        if (paneLogicallyLoaded(pane)) loaded |= 1U << pane;
    }
    const unsigned mask = soloAudioMask(soloAudio_, soloPane_, audioMask_, loaded, soloAudioMemory_);
    if (mask != audioMask_) setAudioMask(mask);
}

void App::showAllVideos() {
    if (soloPane_ < 0) return;
    soloPane_ = -1;
    soloAudioFollow();
    showNotice(L"Back to grid");
}

void App::stepSoloVideo(int direction) {
    std::optional<std::size_t> alone;
    if (soloPane_ >= 0 && soloPane_ < static_cast<int>(kMaxPanes)) {
        alone = positionForPane(static_cast<std::size_t>(soloPane_));
    }
    // A step's place is never the one alone, so soloVideoAt never turns it
    // back into the grid.
    if (const auto position = soloStepPosition(alone, soloButtonCount(), direction)) soloVideoAt(*position);
}

// ---------------------------------------------------------------------------
// Seeking from the drawn rails

const std::vector<emby::Chapter>& App::paneChapters(std::size_t pane) const {
    static const std::vector<emby::Chapter> none;
    return pane < embyPanes_.size() && embyPanes_[pane] ? embyPanes_[pane]->chapters : none;
}

std::vector<float> App::paneChapterMarks(std::size_t pane, double duration) const {
    std::vector<float> marks;
    if (!(duration > 0.0)) return marks;
    for (const auto& chapter : paneChapters(pane)) {
        const double share = emby::secondsFromTicks(chapter.startTicks) / duration;
        if (share > 0.0 && share < 1.0) marks.push_back(static_cast<float>(share));
    }
    return marks;
}

std::wstring App::paneChapterNote(std::size_t pane, double seconds) const {
    const auto& chapters = paneChapters(pane);
    const int at = emby::chapterAt(chapters, emby::ticksFromSeconds(seconds));
    if (at < 0) return {};
    return L"  \x00B7  " + utf8ToWideText(emby::chapterTitle(chapters[static_cast<std::size_t>(at)],
                                                                 static_cast<std::size_t>(at)));
}

emby::SkipRange App::paneSkipRange(std::size_t pane) const {
    if (pane >= embyPanes_.size() || !embyPanes_[pane] || !embyPaneAccountMatches(pane)) return {};
    const auto& state = *embyPanes_[pane];
    if (state.photo || state.resolving || state.endHandled || !sources_[pane] || !sources_[pane]->ready() ||
        sources_[pane]->duration() <= 0.0 ||
        !sourceIsActive(clock_.position(), startDelays_[pane], syncAdjustments_[pane], playbackRates_[pane])) {
        return {};
    }
    return emby::skipRangeAt(state.skip, emby::ticksFromSeconds(currentSourceTime(pane)),
                             emby::ticksFromSeconds(sources_[pane]->duration()));
}

void App::activatePaneSkip(std::size_t pane) {
    // What there is to skip now, not when the button was drawn.
    const auto range = paneSkipRange(pane);
    if (range.endTicks >= 0) {
        // On with what comes after it: the programme, or the scene after the
        // credits.
        seekFromSourceBar(pane, emby::secondsFromTicks(range.endTicks));
    } else if (range.kind != emby::SkipOffer::None) {
        // The video is over for the viewer: it ends as it would at its last
        // frame, and what plays next is the playback order's to say.
        embyFinishPane(pane);
    }
    controlsLastInteraction_ = GetTickCount64();
}

bool App::paneSeekAffectsAll(std::size_t pane, double target) const {
    if (pane >= sources_.size() || !sources_[pane] || sources_[pane]->duration() <= 0.0) return false;
    if (linkedBrowserSeekBars()) return true;
    return activeSeekMode() == SeekMode::Linked &&
        sourceIsActive(clock_.position(), startDelays_[pane], syncAdjustments_[pane], playbackRates_[pane]) &&
        !sourcePaused_[pane] && linkedTimelineCanReachSourceTime(target, syncAdjustments_[pane]);
}

void App::seekFromSourceBar(std::size_t pane, double target, SeekStyle style) {
    if (pane >= sources_.size() || !sources_[pane] || sources_[pane]->duration() <= 0.0) return;
    const double sourceDuration = sources_[pane]->duration();
    target = std::clamp(target, 0.0, sourceDuration);

    if (linkedBrowserSeekBars()) {
        // This video at that time, the others at it less its offset.
        if (alignBrowserPanesToTime(target - browserOffsets_[pane])) resumeSubtitleFollow();
        return;
    }
    resumeSubtitleFollow(paneSeekAffectsAll(pane, target) ? -1 : static_cast<int>(pane));

    if (paneSeekAffectsAll(pane, target)) {
        // Dragging a rail is coarse positioning. Avoid waiting for every
        // pane to finish exact decoding before showing the requested position.
        seekAbsolute(timelineForSourceTime(
            target, startDelays_[pane], syncAdjustments_[pane], playbackRates_[pane]),
            style);
        return;
    }
    // A waiting or paused source is always shifted directly, even in Linked
    // mode. The same applies when a positive Offset makes the chosen source
    // time earlier than anything the non-negative master clock can represent.
    seekPaneTo(pane, target);
}

App::BarTime App::barTime() const {
    BarTime shown{clock_.position(), duration_, -1};
    if (linkedBrowserSeekBars()) {
        // In browser-linked seek mode the bottom rail offers source seconds,
        // not the master clock that predates separately added videos.
        // Until a video is ready, neither its time nor the aggregate master
        // extent is a usable range for this rail.
        shown.position = 0.0;
        shown.duration = 0.0;
        if (const int reference = linkedBrowserReferencePane(); reference >= 0) {
            // Its own time less its offset is where it stands among the others,
            // counted from before its start while it waits.
            const auto index = static_cast<std::size_t>(reference);
            const double own = std::min(mappedSourceTime(index, clock_.position()), sources_[index]->duration());
            shown.position = browserSeekAligned_ ? clock_.position()
                                                 : std::max(0.0, own - browserOffsets_[index]);
            // The rail runs to where the last of them ends among the others,
            // each counted from its offset, and the set starts over there.
            shown.duration = 0.0;
            const auto origins = paneOrigins();
            for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
                if (origins[pane] == PaneOrigin::Empty || origins[pane] == PaneOrigin::EmbyPhoto ||
                    !sources_[pane] || !sources_[pane]->ready()) continue;
                shown.duration = std::max(shown.duration, sources_[pane]->duration() - browserOffsets_[pane]);
            }
        }
        if (deviceRecoveryPending_) {
            shown.position = browserSeekAligned_ ? clock_.position() : deviceRecoveryBrowserPosition_;
            double longest = 0.0;
            const auto origins = paneOrigins();
            for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
                if (origins[pane] == PaneOrigin::Empty || origins[pane] == PaneOrigin::EmbyPhoto) continue;
                longest = std::max(longest, (sources_[pane] ? sources_[pane]->duration()
                                                           : deviceRecoverySourceDurations_[pane]) -
                                                browserOffsets_[pane]);
            }
            shown.duration = longest;
            if (longest <= 0.0) shown.position = 0.0;
        }
        return shown;
    }
    // The only F6 or Emby video starts at its own zero (or its resume point)
    // under a master clock that runs on from whatever the pane played before,
    // so the bar shows where this video is. Until it is ready there is no
    // time of its own to show, and the master clock would be the old one's.
    const int own = severalPanesLoaded() ? (activeSeekMode() == SeekMode::Independent
        ? static_cast<int>(embyPlaybackTarget()) : -1) : barTimelinePane(paneOrigins());
    if (own >= 0) {
        const auto index = static_cast<std::size_t>(own);
        shown.pane = own;
        const bool ready = sources_[index] && sources_[index]->ready();
        shown.position = ready ? currentSourceTime(index) : 0.0;
        shown.duration = ready ? sources_[index]->duration() : 0.0;
        return shown;
    }
    // One video is the timeline. Looping between its own A and B it wraps
    // under a clock that runs on, and the bar shows where the video is.
    if (const int single = singleLoadedPane(); single >= 0) {
        const auto index = static_cast<std::size_t>(single);
        // Paused on its own it stays where it was while the clock runs on,
        // so the bar is its own rail and a drag on it moves the held frame.
        if (heldOnlyPane() == single && sources_[index] && sources_[index]->ready()) {
            shown.pane = single;
            shown.position = currentSourceTime(index);
            shown.duration = sources_[index]->duration();
            return shown;
        }
        if (sourceLoopEnabled_[index] && sources_[index] && sources_[index]->ready()) {
            shown.position = timelineForSourceTime(currentSourceTime(index), startDelays_[index],
                                                   syncAdjustments_[index], playbackRates_[index]);
        }
    }
    return shown;
}

// The loop a rail marks is the one that wraps the time it counts, while it
// runs. The bar's rail: the video's own where the rail is that video's (the
// only F6 or Emby video's, the only video's held on its own); the shared
// time's otherwise; and, with neither, the own loop of the one video opened
// as the deck, whose points the deck's time shows where the video reaches
// them. Several videos on one rail show no video's own loop there, and the
// F6 and Emby videos' linked rail none at all: nothing wraps its time.
App::RailLoopTimes App::barLoop(const BarTime& shown) const {
    if (!(shown.duration > 0.0) || !bottomTimelineVisible() || linkedBrowserSeekBars()) return {};
    if (shown.pane >= 0) {
        RailLoopTimes loop = paneRailLoop(static_cast<std::size_t>(shown.pane));
        loop.duration = shown.duration;
        return loop;
    }
    if (masterLoopRuns()) {
        return {true, -1, masterLoopA_, loopEnd(masterLoopA_, masterLoopB_, duration_), shown.duration, false};
    }
    if (const int single = singleLoadedPane(); single >= 0) {
        const auto pane = static_cast<std::size_t>(single);
        const RailLoopTimes own = paneRailLoop(pane);
        if (!own.shown) return {};
        const auto onRail = [&](double seconds) {
            return timelineForSourceTime(seconds, startDelays_[pane], syncAdjustments_[pane], playbackRates_[pane]);
        };
        return {true, single, onRail(own.a), onRail(own.end), shown.duration, true};
    }
    return {};
}

// A video's own loop, in its own time: on its own rail among Independent
// videos, and along its own edge while its strip is hidden.
App::RailLoopTimes App::paneRailLoop(std::size_t pane) const {
    if (pane >= sources_.size() || !sources_[pane] || !sources_[pane]->ready() || !sourceLoopEnabled_[pane]) return {};
    const double duration = sources_[pane]->duration();
    if (!loopArmed(sourceLoopA_[pane], sourceLoopB_[pane], duration)) return {};
    return {true, static_cast<int>(pane), sourceLoopA_[pane], loopEnd(sourceLoopA_[pane], sourceLoopB_[pane], duration),
            duration, false};
}

App::RailLoopTimes App::loopDragRail() const {
    if (controlDrag_ != ControlDrag::LoopPoint) return {};
    return dragPane_ < 0 ? barLoop(barTime()) : paneRailLoop(static_cast<std::size_t>(dragPane_));
}

double App::loopDragSeconds(const RailLoopTimes& loop) const {
    return draggedLoopPoint(loopDragPoint_ == 1, static_cast<double>(dragFraction_) * loop.duration, loop.a, loop.end,
                            loop.duration);
}

double App::loopSecondsOnRail(const RailLoopTimes& loop, double railSeconds) const {
    if (!loop.timeline || loop.owner < 0) return railSeconds;
    const auto pane = static_cast<std::size_t>(loop.owner);
    if (pane >= sources_.size() || !sources_[pane]) return railSeconds;
    return std::clamp(sourceTime(railSeconds, startDelays_[pane], syncAdjustments_[pane], playbackRates_[pane]), 0.0,
                      std::max(0.0, sources_[pane]->duration()));
}

int App::barLoopPointAt(float x) const {
    const OverlayRect& rail = barLayout_[BarItem::Seek];
    if (!rail.visible()) return -1;
    const RailLoopTimes loop = barLoop(barTime());
    return railLoopTabAt(x, rail, railLoopShares(loop.a, loop.end, loop.duration), uiScale_);
}

int App::paneLoopPointAt(std::size_t pane, float x) const {
    if (pane >= kMaxPanes || !paneChrome_[pane].timeline.visible()) return -1;
    const RailLoopTimes loop = paneRailLoop(pane);
    return railLoopTabAt(x, paneChrome_[pane].timeline, railLoopShares(loop.a, loop.end, loop.duration), uiScale_);
}

void App::beginLoopPointDrag(int pane, int point, POINT local) {
    const bool onBar = pane < 0;
    if (!onBar && pane >= static_cast<int>(kMaxPanes)) return;
    const RailLoopTimes loop = onBar ? barLoop(barTime()) : paneRailLoop(static_cast<std::size_t>(pane));
    const RailLoop shares = railLoopShares(loop.a, loop.end, loop.duration);
    if (!loop.shown || !shares.shown || (point != 0 && point != 1)) return;
    const OverlayRect& rail = onBar ? barLayout_[BarItem::Seek] : paneChrome_[static_cast<std::size_t>(pane)].timeline;
    const float inset = kRailInset * uiScale_;
    loopDragPoint_ = point;
    loopDragOwner_ = loop.owner;
    loopDragGrab_ = static_cast<float>(local.x) - railPointX(rail, inset, point == 1 ? shares.b01 : shares.a01);
    loopDragTakenX_ = local.x;
    loopDragOff_ = loopDragMoved_ = false;
    loopDrag_ = {};
    beginControlDrag(ControlDrag::LoopPoint, pane, local);
}

void App::moveLoopPoint(int owner, bool pointB, double seconds) {
    if (owner < 0) {
        // The clock wraps at the next tick where the new B is behind it.
        if (!masterLoopRuns()) return;
        double& point = pointB ? masterLoopB_ : masterLoopA_;
        point = std::clamp(seconds, 0.0, std::max(0.0, duration_));
        showNotice((pointB ? L"Loop B  " : L"Loop A  ") + formatTime(point));
        updateTitle();
        return;
    }
    const auto pane = static_cast<std::size_t>(owner);
    if (pane >= sources_.size() || !sources_[pane]) return;
    movePaneLoopPoint(pane, pointB, seconds);
    showNotice(L"V" + std::to_wstring(positionForPane(pane) + 1) + (pointB ? L"  loop B  " : L"  loop A  ") +
               formatTime(pointB ? sourceLoopB_[pane] : sourceLoopA_[pane]));
    updateTitle();
}

void App::movePaneLoopPoint(std::size_t pane, bool pointB, double seconds) {
    if (pane >= sources_.size() || !sources_[pane]) return;
    const double duration = sources_[pane]->duration();
    double timeline = clock_.position();
    const double before = duration > 0.0 ? std::clamp(mappedSourceTime(pane, timeline), 0.0, duration)
                                         : mappedSourceTime(pane, timeline);
    double& point = pointB ? sourceLoopB_[pane] : sourceLoopA_[pane];
    point = duration > 0.0 ? std::clamp(seconds, 0.0, duration) : std::max(0.0, seconds);
    // A looping video's time is counted from the clock, which ran on through
    // every round it has played; from there the new points would put it
    // anywhere in the loop. So the count starts again from the frame it
    // shows -- from A, where B is now behind that frame -- as it does when
    // a pause of its own ends (placeHeldSourceTime): the clock under the
    // one video that is the timeline, its own adjustment under any other.
    // A held or waiting video, and one inside a seek all wait on, keep
    // their count: the first two are moved by nothing, the last is placed
    // by that seek.
    if (sourceLoopEnabled_[pane] && sources_[pane]->ready() && !sourcePaused_[pane] && !seekBarrier_.active() &&
        sourceIsActive(timeline, startDelays_[pane], syncAdjustments_[pane], playbackRates_[pane])) {
        const double end = loopEnd(sourceLoopA_[pane], sourceLoopB_[pane], duration);
        const double keep = before < end ? before : sourceLoopA_[pane];
        const auto placed = placeHeldSourceTime(paneIsTheTimeline(paneOrigins(), pane), keep, timeline,
                                                startDelays_[pane], syncAdjustments_[pane], playbackRates_[pane]);
        syncAdjustments_[pane] = placed.adjustment;
        if (placed.clockMoved) {
            moveClockUnderTimelineVideo(pane, placed.timeline, playbackRates_[pane]);
            timeline = placed.timeline;
        }
    }
    // Only where the frame itself changed is the decoder sent anywhere.
    realignPaneAfterMappingChange(pane, timeline, before);
}

// The bar of the only F6 or Emby video is that video's own rail. Nothing else
// is on the deck, so an F6 file still moves with the master clock and lands
// on a keyframe as one video does; an Emby stream, a paused pane and a time
// the clock cannot reach (a point ahead of the pane's offset) move the pane.
void App::seekBarTimelinePane(std::size_t pane, double target, SeekStyle style) {
    if (pane >= sources_.size() || !sources_[pane]) return;
    if (severalPanesLoaded()) {
        seekFromSourceBar(pane, target, style);
        return;
    }
    if (localPanes_[pane] && !sourcePaused_[pane] &&
        linkedTimelineCanReachSourceTime(target, syncAdjustments_[pane])) {
        seekAbsolute(timelineForSourceTime(
            target, startDelays_[pane], syncAdjustments_[pane], playbackRates_[pane]),
            style);
        return;
    }
    seekPaneTo(pane, target);
}

// ---------------------------------------------------------------------------
// Input

bool App::draggingRailOrVolume() const {
    return controlDrag_ == ControlDrag::MasterSeek || controlDrag_ == ControlDrag::PaneSeek ||
           controlDrag_ == ControlDrag::LoopPoint || controlDrag_ == ControlDrag::Volume ||
           controlDrag_ == ControlDrag::PaneVolume;
}

// A rail or a volume dragged has the pointer to itself: pulled up for a fine
// seek it crosses the capsule, a volume beside the rail, other videos'
// strips, the browser. Among videos on their own clocks so has whatever
// else is dragged; elsewhere the pointer goes on lighting what the sheet's
// edge, say, is dragged across, as it always has.
bool App::dragTakesPointer() const {
    return draggingRailOrVolume() || (controlDrag_ != ControlDrag::None && !bottomTimelineVisible());
}

void App::beginControlDrag(ControlDrag kind, int pane, POINT local) {
    controlDrag_ = kind;
    dragPane_ = pane;
    fineSeek_ = {};
    seekDrag_ = {};
    POINT corner{};
    ClientToScreen(videoWindow_, &corner);
    dragWindowX_ = corner.x;
    if (kind == ControlDrag::MasterSeek || kind == ControlDrag::PaneSeek) {
        const auto origins = paneOrigins();
        for (std::size_t each = 0; each < kMaxPanes; ++each) {
            if (origins[each] == PaneOrigin::EmbyPhoto) continue;
            const int own = kind == ControlDrag::MasterSeek ? barTime().pane : pane;
            if (own < 0 || own == static_cast<int>(each)) {
                seekDrag_.videos[each] = paneVideo(each);
            }
        }
        followSeekDrag();
    }
    SetCapture(videoWindow_);
    updateControlDrag(local);
}

OverlayRect App::draggedRail() const {
    if (controlDrag_ != ControlDrag::MasterSeek && controlDrag_ != ControlDrag::PaneSeek &&
        controlDrag_ != ControlDrag::LoopPoint) return {};
    if (controlDrag_ == ControlDrag::MasterSeek || dragPane_ < 0) return barLayout_[BarItem::Seek];
    return dragPane_ < static_cast<int>(kMaxPanes) ? paneChrome_[static_cast<std::size_t>(dragPane_)].timeline
                                                  : OverlayRect{};
}

bool App::followDraggedWindow() {
    POINT corner{};
    if (!ClientToScreen(videoWindow_, &corner)) return false;
    const LONG moved = std::exchange(dragWindowX_, corner.x) - corner.x;
    if (moved == 0) return false;
    const float way = static_cast<float>(moved);
    fineSeek_.x += way;
    fineSeek_.loose = true;
    loopDragTakenX_ += moved;
    loopDragGrab_ += way;
    loopDrag_.x += way;
    return true;
}

RailClock App::deckClock(std::size_t pane) const {
    return deckRailClock(startDelays_[pane], syncAdjustments_[pane], playbackRates_[pane]);
}

double App::seekDragLength() const {
    if (controlDrag_ == ControlDrag::MasterSeek) {
        const double length = barTime().duration;
        if (!linkedBrowserSeekBars()) return length;
        // The rail several F6 or Emby videos share runs to the last end of
        // those that are ready. While one is being opened it keeps the
        // length it had, as the deck's own time does (tick): shorter for a
        // moment, it would lose a time chosen past the others' ends. A photo
        // has no part in the rail, however long its picture takes.
        const auto origins = paneOrigins();
        bool opening = false;
        for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
            opening = opening || (origins[pane] != PaneOrigin::EmbyPhoto && paneOpening(pane));
        }
        return stableTimelineDuration(seekDrag_.length, length, opening);
    }
    const auto pane = static_cast<std::size_t>(std::max(0, dragPane_));
    return controlDrag_ == ControlDrag::PaneSeek && pane < sources_.size() && sources_[pane]
        ? sources_[pane]->duration() : 0.0;
}

void App::followSeekDrag() {
    if (controlDrag_ != ControlDrag::MasterSeek && controlDrag_ != ControlDrag::PaneSeek) return;
    bool begunOnVideo = false;
    bool there = false;
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        const PaneVideo& video = seekDrag_.videos[pane];
        if (video.serial == 0) continue;
        begunOnVideo = true;
        // A pane's own rail is dragged for the video in that pane; the bar's
        // for any that are left of those it was for.
        const auto now = paneOfVideo(video);
        const int own = controlDrag_ == ControlDrag::MasterSeek ? barTime().pane : dragPane_;
        there = there || (now && (own < 0 || static_cast<int>(*now) == own));
    }
    if (begunOnVideo && !there) {
        endControlDrag(false);
        return;
    }
    // A rail that another place or another width moved from under a pointer
    // that rests -- a video closed, the window sized or moved -- still has
    // the mark at the time chosen: from there the drag goes by the way moved.
    // The share would else be read anew from wherever the pointer is.
    followDraggedWindow();
    if (const OverlayRect rail = draggedRail(); rail.visible()) {
        const OverlayRect& was = seekDrag_.rail;
        if (was.visible() && (rail.x != was.x || rail.width != was.width)) fineSeek_.loose = true;
        seekDrag_.rail = rail;
    }
    const double length = seekDragLength();
    if (length <= 0.0) return;
    BarRail counts = BarRail::Deck;
    PaneArray<std::optional<RailClock>> clocks{};
    if (controlDrag_ == ControlDrag::MasterSeek) {
        const int own = barTime().pane;
        counts = linkedBrowserSeekBars() ? BarRail::Shared : own >= 0 ? BarRail::Own : BarRail::Deck;
        for (std::size_t each = 0; each < kMaxPanes; ++each) {
            const auto pane = paneOfVideo(seekDrag_.videos[each]);
            if (!pane) continue;
            // The videos F6 or Emby opened share a time that is each one's
            // own less its offset.
            if (counts == BarRail::Shared) clocks[each] = RailClock{1.0, browserOffsets_[*pane]};
            else if (counts == BarRail::Deck) clocks[each] = deckClock(*pane);
            else if (static_cast<int>(*pane) == own) clocks[each] = RailClock{};
        }
    }
    if (seekDrag_.length > 0.0) {
        const double stands = dragFraction_ * seekDrag_.length;
        const double chosen = dragFraction_ == seekDrag_.shown ? seekDrag_.kept : stands;
        // The same moment of a video that was on the rail and still is, where
        // the rail counts another time now. While it counts the same one, an
        // offset set or reset meanwhile moves nothing on it. Of several, one
        // that has a frame at that moment, neither over nor yet to begin, and
        // of those the one whose number changes least; with none, the time
        // stays the number it was. The only one goes to its end or its start.
        double now = chosen;
        if (counts != seekDrag_.counts) {
            int both = 0;
            for (std::size_t each = 0; each < kMaxPanes; ++each) both += clocks[each] && seekDrag_.clocks[each] ? 1 : 0;
            std::optional<double> same;
            for (std::size_t each = 0; each < kMaxPanes; ++each) {
                if (!clocks[each] || !seekDrag_.clocks[each]) continue;
                const RailClock& was = *seekDrag_.clocks[each];
                const auto pane = paneOfVideo(seekDrag_.videos[each]);
                const double ends = pane && sources_[*pane] ? sources_[*pane]->duration() : 0.0;
                const double at = chosen * was.rate + was.start;
                constexpr double kRounding = 0.001;
                if (both > 1 && (at < -kRounding || (ends > 0.0 && at > ends + kRounding))) continue;
                const double moment = railTimeOf(chosen, was, *clocks[each]);
                if (!same || std::abs(moment - chosen) < std::abs(*same - chosen)) same = moment;
            }
            now = same.value_or(chosen);
        }
        if (length != seekDrag_.length || now != chosen) {
            dragFraction_ = fineSeekRescaled(fineSeek_, dragFraction_, seekDrag_.length, length, now - stands);
            seekDrag_.kept = now;
            seekDrag_.shown = dragFraction_;
        }
    }
    seekDrag_.length = length;
    seekDrag_.counts = counts;
    seekDrag_.clocks = clocks;
}

void App::followLoopDrag() {
    if (controlDrag_ != ControlDrag::LoopPoint) return;
    const bool windowMoved = followDraggedWindow();
    const RailLoopTimes loop = loopDragRail();
    // Another's loop there, or none: let go now, it moves nothing.
    if (!loop.shown || loop.owner != loopDragOwner_ || loop.duration <= 0.0) return;
    auto& drag = loopDrag_;
    const RailClock clock = loop.timeline ? deckClock(static_cast<std::size_t>(loop.owner)) : RailClock{};
    const bool begun = drag.length > 0.0;
    if (begun) {
        // An offset set by a key is the clock's at once and the deck's length
        // only with the next frame: a time past the rail's end is kept, as a
        // seek's is, for the length that reaches it.
        const double stands = dragFraction_ == drag.shown ? drag.kept : static_cast<double>(dragFraction_) * drag.length;
        const double now = railTimeOf(stands, drag.clock, clock);
        if (loop.duration != drag.length || now != stands) {
            dragFraction_ = static_cast<float>(std::clamp(now / loop.duration, 0.0, 1.0));
            drag.kept = now;
            drag.shown = dragFraction_;
        }
    }
    drag.length = loop.duration;
    drag.clock = clock;
    const OverlayRect rail = draggedRail();
    if (!rail.visible()) return;
    // Its mark moved from under the pointer, by that, with the rail or with
    // the window: taken again where it is now, so that a pointer at rest
    // moves nothing.
    if (begun && (windowMoved || dragFraction_ != drag.share || rail.x != drag.rail.x ||
                  rail.width != drag.rail.width)) {
        // Of a time past the rail's end, from where that would be.
        const float inset = kRailInset * uiScale_;
        const float past = dragFraction_ == drag.shown
            ? static_cast<float>(drag.kept / loop.duration) - dragFraction_ : 0.0F;
        loopDragGrab_ = drag.x - railPointX(rail, inset, dragFraction_) - past * std::max(0.0F, rail.width - 2.0F * inset);
        loopDragTakenX_ = static_cast<int>(std::lround(drag.x));
        loopDragOff_ = false;
    }
    drag.rail = rail;
    drag.share = dragFraction_;
}

void App::updateControlDrag(POINT local) {
    followSeekDrag();
    followLoopDrag();
    const float x = static_cast<float>(local.x);
    const float y = static_cast<float>(local.y);
    switch (controlDrag_) {
    case ControlDrag::MasterSeek:
        dragFraction_ = fineSeekShare(fineSeek_, dragFraction_, x, y, barLayout_[BarItem::Seek],
                                      kRailInset * uiScale_, seekDragLength(), uiScale_);
        break;
    case ControlDrag::PaneSeek:
        // The pane's own rail goes when the other videos do and this one is
        // left alone; the drag then keeps where it was, and its release
        // seeks there, rather than read the start from an empty rail.
        if (dragPane_ >= 0 && paneChrome_[static_cast<std::size_t>(dragPane_)].timeline.visible()) {
            const auto pane = static_cast<std::size_t>(dragPane_);
            dragFraction_ = fineSeekShare(fineSeek_, dragFraction_, x, y, paneChrome_[pane].timeline,
                                          kRailInset * uiScale_, sources_[pane] ? sources_[pane]->duration() : 0.0,
                                          uiScale_);
        }
        break;
    case ControlDrag::LoopPoint: {
        // Along the rail it was taken on, less where on its tab it was
        // taken; a rail that has gone keeps the point where it was.
        loopDragOff_ = loopDragOff_ || local.x != loopDragTakenX_;
        loopDragMoved_ = loopDragMoved_ || loopDragOff_;
        if (const OverlayRect rail = draggedRail(); rail.visible()) {
            const float inset = kRailInset * uiScale_;
            RECT client{};
            GetClientRect(videoWindow_, &client);
            dragFraction_ = railFraction(
                loopDragOff_ ? railLoopPointX(rail, x, loopDragGrab_, static_cast<float>(loopDragTakenX_),
                                              static_cast<float>(client.right), uiScale_)
                             : x - loopDragGrab_,
                rail, inset);
            loopDrag_.share = dragFraction_;
        }
        loopDrag_.x = x;
        // The window has the pointer captured, which asks for no cursor.
        SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
        break;
    }
    case ControlDrag::Volume: {
        // Along its block among the keys, or up and down where it stands on
        // the speaker. A window narrowed meanwhile keeps the level it had.
        if (const OverlayRect& volume = barLayout_[BarItem::Volume]; volume.visible()) {
            dragFraction_ = barLayout_.volumeUpright
                ? verticalRailFraction(y, volume, kVolumeInset * uiScale_)
                : railFraction(x, volume, kVolumeInset * uiScale_);
            setMasterVolume(dragFraction_ * maxMasterVolume());
        }
        break;
    }
    case ControlDrag::PaneVolume:
        // Its volume rail goes the same way; the drag keeps its value
        // rather than read zero. Standing on the speaker it is dragged up and
        // down.
        if (dragPane_ >= 0 && paneChrome_[static_cast<std::size_t>(dragPane_)].volume.visible()) {
            const PaneChromeLayout& chrome = paneChrome_[static_cast<std::size_t>(dragPane_)];
            dragFraction_ = chrome.volumeUpright
                ? verticalRailFraction(y, uprightVolumeBlock(chrome), kVolumeInset * uiScale_)
                : railFraction(x, chrome.volume, kVolumeInset * uiScale_);
            audio_.setPaneVolume(static_cast<std::size_t>(dragPane_), dragFraction_);
        }
        break;
    case ControlDrag::PanelSlider:
        if (panelDragRow_ >= 0 && panelDragRow_ < static_cast<int>(panelLayout_.rows.size())) {
            dragFraction_ = railFraction(
                x, panelLayout_.rows[static_cast<std::size_t>(panelDragRow_)].control,
                kPanelRailInset * uiScale_);
            applyPanelSlider(panelDragRow_, dragFraction_);
        }
        break;
    case ControlDrag::PanelScroll:
        // The content follows the pointer, as a page dragged by hand.
        endSubtitleFollow();
        settingsScroll_ = std::clamp(
            panelPressScroll_ - static_cast<float>(local.y - panelPressPoint_.y), 0.0F, panelLayout_.maxScroll);
        break;
    case ControlDrag::PanelScrollbar:
        // Let go where it was held, the thumb leaves the list where it is,
        // though lines read meanwhile have moved the thumb.
        if (subtitleBrowserFace()) {
            if (local.y == subtitleBrowser_.thumbPointer) break;
            subtitleBrowser_.thumbPointer = local.y;
        }
        endSubtitleFollow();
        settingsScroll_ = panelScrollForThumbTop(panelLayout_, uiScale_,
                                                 static_cast<float>(local.y) - panelThumbGrab_);
        break;
    case ControlDrag::SheetEdge: {
        // The edge where the pointer is, less where it was grabbed; the
        // sheet spans from there to the window's right.
        sheetEdgeMoved_ = sheetEdgeMoved_ || local.x != sheetEdgePressX_;
        // The window has the pointer captured, which asks for no cursor.
        SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
        RECT client{};
        if (sheetEdgeMoved_ && videoWindow_ && GetClientRect(videoWindow_, &client)) {
            setEmbyDockWidth(static_cast<float>(client.right) - (x - sheetEdgeGrab_));
        }
        break;
    }
    default:
        break;
    }
    controlsLastInteraction_ = GetTickCount64();
}

void App::endControlDrag(bool commit) {
    const ControlDrag kind = controlDrag_;
    const int pane = dragPane_;
    // Read while the drag still says which rail and which point.
    const RailLoopTimes loopRail = loopDragRail();
    const int loopPoint = std::exchange(loopDragPoint_, -1);
    const double loopRailSeconds = loopPoint >= 0 && loopRail.shown ? draggedLoopPoint(
        loopPoint == 1, static_cast<double>(dragFraction_) * loopRail.duration, loopRail.a, loopRail.end,
        loopRail.duration) : 0.0;
    // The length the share is of. Read again below, it could be another one:
    // the opening threads make a video ready at any moment.
    const double railLength = seekDragLength();
    // Fine at some point, it chose its time to the tenth of a second. Only
    // where one video is alone does a seek land anywhere but exactly: on the
    // bar's rail, or on its own when the others closed during the drag.
    const SeekStyle style = std::exchange(fineSeek_, {}).used ? SeekStyle::Exact : SeekStyle::Fast;
    controlDrag_ = ControlDrag::None;
    dragPane_ = -1;
    // Let go at the window's edge, it was not going there for the list.
    embyEdgeBlock_ = EdgeBlock::UntilOffSide;
    if (GetCapture() == videoWindow_) ReleaseCapture();
    if (kind == ControlDrag::SheetEdge) {
        // Called off, the edge goes back to where it was pressed; let go,
        // the width is kept.
        if (!commit && embyBrowser_.dockWidth != sheetEdgeFrom_) {
            embyBrowser_.dockWidth = sheetEdgeFrom_;
            RECT client{};
            if (videoWindow_ && GetClientRect(videoWindow_, &client)) refreshPanelGeometry(client);
        } else if (commit && sheetEdgeMoved_) {
            scheduleAppSettingsSave();
        }
        sheetEdgeMoved_ = false;
        return;
    }
    if (!commit) return;
    const auto from = currentSourceTimes();
    switch (kind) {
    case ControlDrag::MasterSeek:
        if (!bottomTimelineVisible()) break;
        // The time several F6 or Emby videos share is not the deck's: while
        // any of them is being opened, all of them too, nothing is sought and
        // why is said.
        if (linkedBrowserSeekBars()) {
            if (alignBrowserPanesToTime(dragFraction_ * railLength)) resumeSubtitleFollow();
            break;
        }
        resumeSubtitleFollow();
        if (const auto shown = barTime(); shown.pane >= 0) {
            if (shown.duration > 0.0) {
                seekBarTimelinePane(static_cast<std::size_t>(shown.pane), dragFraction_ * shown.duration, style);
            }
            break;
        }
        if (duration_ > 0.0) {
            // Coarse positioning, so the same fast style the pane rails use.
            seekAbsolute(dragFraction_ * duration_, style);
        }
        break;
    case ControlDrag::PaneSeek:
        if (pane >= 0 && sources_[static_cast<std::size_t>(pane)]) {
            const auto index = static_cast<std::size_t>(pane);
            seekFromSourceBar(index, dragFraction_ * sources_[index]->duration(), style);
        }
        break;
    case ControlDrag::LoopPoint:
        // Let go where it was taken, nothing moves. Nor where the loop it
        // was taken from has gone meanwhile: switched off, or its video
        // closed or joined by another.
        if (loopDragMoved_ && loopPoint >= 0 && loopRail.shown && loopRail.owner == loopDragOwner_) {
            moveLoopPoint(loopRail.owner, loopPoint == 1, loopSecondsOnRail(loopRail, loopRailSeconds));
        }
        break;
    case ControlDrag::Volume:
        showNotice(L"Volume " + std::to_wstring(static_cast<int>(std::lround(audio_.volume() * 100.0F))) + L"%");
        scheduleAppSettingsSave();
        break;
    case ControlDrag::PaneVolume:
        // Not for a video closed while its volume was held: the number would
        // be another's.
        if (pane >= 0 && paneLogicallyLoaded(static_cast<std::size_t>(pane))) {
            showNotice(L"V" + std::to_wstring(positionForPane(static_cast<std::size_t>(pane)) + 1) +
                       L" volume " + std::to_wstring(static_cast<int>(std::lround(dragFraction_ * 100.0F))) + L"%");
        }
        scheduleAppSettingsSave();
        break;
    case ControlDrag::PanelSlider:
        panelDragRow_ = -1;
        scheduleAppSettingsSave();
        break;
    default:
        break;
    }
    if (kind == ControlDrag::MasterSeek || kind == ControlDrag::PaneSeek) showSubtitlesSkippedBack(from);
    updateTitle();
}

void App::chooseVideoTarget(bool skipping) {
    PanelMenu menu;
    PaneArray<PaneVideo> choices{};
    PaneArray<emby::SkipOffer> offers{};
    bool mixedOffers = false;
    std::size_t count = 0;
    POINT at = lastLocalPointer_;
    for (std::size_t pos = 0; pos < kMaxPanes; ++pos) {
        const auto pane = paneForPosition(pos);
        if (pane >= kMaxPanes || (!paneLogicallyLoaded(pane) && paths_[pane].empty())) continue;
        auto label = paneName(pane);
        if (skipping) {
            const auto offer = paneSkipOffer(pane);
            if (offer == emby::SkipOffer::None || !overlayRect(chromeCells_[pane]).visible()) continue;
            offers[count] = offer;
            mixedOffers |= offer != offers[0];
        }
        choices[count] = paneVideo(pane);
        menu.option(static_cast<unsigned>(count + 1), label, !skipping && pane == embyPlaybackTarget());
        menu.items.back().headingVideo = static_cast<int>(pos);
        menu.items.back().skipOffer = skipping;
        ++count;
    }
    if (!count) return;
    if (skipping && count == 1) {
        if (const auto pane = paneOfVideo(choices[0])) activatePaneSkip(*pane);
        return;
    }
    if (mixedOffers) {
        for (std::size_t i = 0; i < count; ++i) {
            menu.items[i].label.insert(0, skipWords(offers[i]).prefix);
        }
    }
    menu.items.front().quickWidth = 244.0F;
    openWindowMenu(std::move(menu), WindowMenuAnchor{at, skipping ? -1 : static_cast<int>(BarItem::Target)},
        [this, choices, count, skipping](unsigned cmd) {
            if (!cmd || cmd > count) return;
            if (const auto pane = paneOfVideo(choices[cmd - 1])) {
                if (skipping) activatePaneSkip(*pane);
                else embySelectTarget(*pane);
            }
        });
}

void App::showVideoControl(BarItem item, std::size_t pane, WindowMenuAnchor anchor) {
    if (pane >= kMaxPanes) return;
    const int index = static_cast<int>(pane);
    PanelMenu menu;
    const auto rates = [&] {
        PanelMenu speed;
        for (const auto& [id, rate] : {std::pair{CmdSpeed025, 0.25}, {CmdSpeed050, 0.5},
                                       {CmdSpeed075, 0.75}, {CmdSpeed100, 1.0}, {CmdSpeed125, 1.25},
                                       {CmdSpeed150, 1.5}, {CmdSpeed200, 2.0}}) {
            wchar_t label[32]{};
            swprintf_s(label, L"%.3g\x00d7", rate);
            speed.option(id, label, std::abs(playbackRates_[pane] - rate) < .001);
        }
        return speed;
    };
    // On the bar and in Controls the zoom is one row, which stays open; in a
    // submenu, as in the picture's menu, three commands, of which a step
    // leaves that row open in the submenu's place.
    const auto views = [&](bool row) {
        const auto mode = shownView(pane).mode;
        const float zoom = shownView(pane).zoom;
        PanelMenu view;
        view.option(CmdViewFit, L"Fit", mode == ViewMode::Fit)
            .option(CmdViewFill, L"Fill", mode == ViewMode::Fill)
            .option(CmdViewSmartFill, L"Smart fill", mode == ViewMode::SmartFill)
            .option(CmdViewStretch, L"Stretch", mode == ViewMode::Stretch)
            .separator();
        if (row) {
            view.segment(0, L"Zoom", false, false)
                .segment(CmdZoomOut, L"\x2212", false, zoom > 1.0F)
                .segment(CmdZoomReset, std::to_wstring(std::lround(zoom * 100.0F)) + L"%", false, zoom != 1.0F)
                .segment(CmdZoomIn, L"+", false, zoom < 4.0F);
        } else {
            view.option(CmdZoomIn, L"Zoom in").option(CmdZoomOut, L"Zoom out").option(CmdZoomReset, L"Reset zoom");
        }
        return view;
    };
    const auto chosen = [](const PanelMenu& options) {
        for (const auto& option : options.items) if (option.checked) return option.label;
        return std::wstring{};
    };
    if (item == BarItem::Track) {
        menu.heading(L"Audio track", -1);
        if (!appendAudioTrackMenu(menu, pane)) menu.option(0, L"No audio track", false, {}, false);
    } else if (item == BarItem::Subtitles) {
        menu.heading(L"Subtitles", -1);
        appendSubtitleMenu(menu, pane);
        const auto end = std::find_if(menu.items.begin(), menu.items.end(), [](const auto& option) {
            return option.kind == PanelMenuItemKind::Separator;
        });
        menu.items.erase(end, menu.items.end());
        if (subtitleMenuOptions_.empty()) {
            clearPaneMenuSnapshot();
            showNotice(L"This video has no subtitles  (Alt+O loads a file)");
            return;
        }
    } else if (item == BarItem::Rate || item == BarItem::View) {
        const bool rate = item == BarItem::Rate;
        menu.heading(rate ? L"Playback speed" : L"Picture sizing", -1);
        auto options = rate ? rates() : views(true);
        for (auto& option : options.items) menu.items.push_back(std::move(option));
    } else {
        const bool group = severalPanesLoaded();
        const auto speed = [&] {
            auto options = rates();
            auto label = chosen(options);
            menu.submenu(L"Speed", std::move(options), true, std::move(label));
        };
        const auto view = [&] {
            auto options = views(false);
            auto label = chosen(options);
            menu.submenu(group ? L"View" : L"Picture sizing", std::move(options), true, std::move(label));
        };
        const auto tracks = [&] {
            PanelMenu options;
            const bool found = appendAudioTrackMenu(options, pane) != 0;
            auto label = chosen(options);
            menu.submenu(L"Audio track", std::move(options), found, std::move(label));
        };
        if (group) {
            menu.heading(paneName(pane), static_cast<int>(positionForPane(pane)));
            menu.separator().option(CmdToggleSolo, soloPane_ == index ? L"Show all videos" : L"Solo");
            speed();
            view();
            if (syncPanel_ && !syncPanel_->layout.rows[0].track.visible()) tracks();
            const bool independent = (perPaneTimelines() ? browserSeekMode_ : seekMode_) == SeekMode::Independent;
            const bool enabled = independent && paneRepeatFlagInForce(paneOrigins(), pane, seekMode_) &&
                                 !paneRepeatSavedButIdle(pane);
            menu.option(CmdTogglePaneRepeat, L"Repeat", false, !independent ? L"Independent only" :
                !enabled ? L"Inactive" : sourceAutoRepeat_[pane] ? L"On" : L"Off", enabled);
            menu.segment(0, L"Time offset", false, false)
                .segment(102, L"\x2212", false)
                .segment(CmdResetPaneOffset, syncOffsetText(paneOffsetSeconds(pane)), false)
                .segment(103, L"+", false);
        } else {
            if (!barLayout_[BarItem::Previous].visible()) {
                const bool sets = videoSetPlaying() >= 0;
                menu.option(CmdPreviousFile, sets ? L"Previous video set" : L"Previous video", false,
                            shortcut(KeyAction::PreviousFile));
                menu.option(CmdNextFile, sets ? L"Next video set" : L"Next video", false, shortcut(KeyAction::NextFile));
            }
            if (!barLayout_[BarItem::Track].visible()) tracks();
            if (!barLayout_[BarItem::Rate].visible()) speed();
            if (!barLayout_[BarItem::View].visible()) view();
            menu.option(CmdTogglePaneRepeat, L"Repeat video", false, playOrder_ == PlayOrder::RepeatOne ? L"On" : L"Off")
                .option(CmdVideoSets, L"Video sets", false, shortcut(KeyAction::VideoSets))
                .option(CmdSubtitleBrowser, L"Subtitle browser", false, shortcut(KeyAction::SubtitleBrowser))
                .option(CmdSettings, L"Settings...", false, shortcut(KeyAction::Settings));
            subtitleMenuPane_ = index;
            subtitleMenuSerial_ = subtitleSerial_[pane];
        }
    }
    menu.items.front().quickWidth = item == BarItem::More ? (severalPanesLoaded() ? 234.0F : 224.0F) : 182.0F;
    // Wider for the names of a file's tracks, up to where they are cut.
    if (item == BarItem::Track || item == BarItem::Subtitles) menu.items.front().quickMaxWidth = 320.0F;
    auto snapshot = takePaneMenuSnapshot();
    snapshot.video = paneVideo(pane);
    const bool zoomRow = item == BarItem::View;
    openWindowMenu(std::move(menu), anchor,
                   [this, snapshot = std::move(snapshot), index, anchor, item, zoomRow](unsigned command) {
        if (command == 102 || command == 103 || command == CmdResetPaneOffset) {
            if (const auto current = paneOfVideo(snapshot.video); current && sources_[*current]) {
                if (command == CmdResetPaneOffset) resetPaneOffset(*current);
                else {
                    const double offset = paneOffsetSeconds(*current) + kSyncOffsetSteps[command - 101];
                    setPaneOffset(*current, std::abs(offset) < 0.0005 ? 0.0 : offset);
                }
                scheduleAppSettingsSave();
                updateTitle();
                if (syncPanel_) showVideoControl(BarItem::More, *current, anchor);
            }
            return;
        }
        runPaneMenuCommand(snapshot, command, index);
        // From a submenu too: one step is seldom enough, and the zoom's own row
        // is left open for the next.
        if (command == CmdZoomIn || command == CmdZoomOut || (zoomRow && command == CmdZoomReset)) {
            if (const auto current = paneOfVideo(snapshot.video)) {
                reopenZoomRow(*current, anchor, command, [&] { showVideoControl(item, *current, anchor); });
            }
        }
    }, index);
}

void App::reopenSubmenuOf(unsigned command) {
    if (!panelMenu_ || !chosenMenuLine_) return;
    const auto at = [](const std::vector<PanelMenuItem>& items, const auto& wanted) {
        const auto found = std::find_if(items.begin(), items.end(), wanted);
        return found == items.end() ? -1 : static_cast<int>(found - items.begin());
    };
    const int line = at(panelMenu_->menu.items, [&](const PanelMenuItem& each) {
        return each.kind == PanelMenuItemKind::Submenu && PanelMenu::find(each.children, command);
    });
    if (line < 0) return;
    panelMenu_->layout.scroll = chosenMenuLine_->menuScroll;
    layoutPanelMenu();
    openPanelSubmenu(0, line, false);
    if (!panelMenu_ || panelMenu_->submenus.empty()) return;
    panelMenu_->submenus.front().layout.scroll = chosenMenuLine_->scroll;
    layoutPanelMenu();
    if (!panelMenu_ || panelMenu_->submenus.empty()) return;
    auto& open = *panelMenu_;
    // The cards that were there: they do not fade in again.
    open.openedAt = open.submenus.front().openedAt = 0;
    open.keyDepth = 1;
    open.submenus.front().highlighted = at(open.itemsAt(1), [&](const PanelMenuItem& each) {
        return each.command == command && panelMenuSelectable(each);
    });
}

void App::reopenZoomRow(std::size_t pane, WindowMenuAnchor anchor, unsigned pressed,
                        const std::function<void()>& menuAgain) {
    const auto chosen = chosenMenuLine_;
    showVideoControl(BarItem::View, pane, anchor);
    if (!panelMenu_) return;
    const auto keyAt = [&] {
        const auto& items = panelMenu_->menu.items;
        const auto key = std::find_if(items.begin(), items.end(), [&](const auto& each) { return each.command == pressed; });
        return key == items.end() ? -1 : static_cast<int>(key - items.begin());
    };
    const int index = keyAt();
    if (index < 0) return;
    const auto middle = [&] {
        const OverlayRect& key = panelMenu_->layout.items[static_cast<std::size_t>(index)];
        return std::pair{key.x + key.width / 2.0F, key.y + key.height / 2.0F};
    };
    const bool underPointer = chosen && chosen->submenu && chosen->pointer;
    if (underPointer) {
        // Opened anew rather than moved, so that the next step finds it here
        // again. Kept in the window by its anchor: a card past the edge is
        // turned to the other side of it.
        const OverlayRect card = panelMenu_->layout.card;
        const OverlayRect bounds = windowMenuBounds();
        const float margin = panelMenu_->metrics.margin * uiScale_;
        const auto [x, y] = middle();
        const auto corner = [margin](float wanted, float from, float to, float size) {
            return static_cast<LONG>(std::floor(std::max(from + margin, std::min(wanted, to - margin - size))));
        };
        showVideoControl(BarItem::View, pane, WindowMenuAnchor{POINT{
            corner(static_cast<float>(chosen->pointer->x) - (x - card.x), bounds.x, bounds.right(), card.width),
            corner(static_cast<float>(chosen->pointer->y) - (y - card.y), bounds.y, bounds.bottom(), card.height)}});
        if (!panelMenu_ || keyAt() != index) return;
    }
    // In a card cut to a short window the row stays where it was, and comes
    // into view where it was not.
    const float scroll = underPointer ? middle().second - static_cast<float>(chosen->pointer->y)
                         : chosen && !chosen->submenu ? chosen->scroll
                                                      : panelMenuScrollToShow(panelMenu_->layout, index);
    if (panelMenu_->layout.maxScroll > 0.0F) {
        panelMenu_->layout.scroll = scroll;
        layoutPanelMenu();
        if (!panelMenu_) return;
    }
    if (underPointer) {
        // Near a side of the window or in a short one the row cannot lie
        // there, and the next press would be on another key or line: the
        // submenu then stays instead, the same line under the pointer.
        const auto& laid = panelMenu_->layout;
        const auto x = static_cast<float>(chosen->pointer->x);
        const auto y = static_cast<float>(chosen->pointer->y);
        if (!laid.view.contains(x, y) || !laid.items[static_cast<std::size_t>(index)].contains(x, y)) {
            menuAgain();
            reopenSubmenuOf(pressed);
            if (!panelMenu_) return;
            // The menu may be a line shorter than it was, another video
            // having failed to open meanwhile: a second press on its way is
            // for none of what lies under the pointer then.
            const auto under = [&](const PanelMenuLayout& card, const std::vector<PanelMenuItem>& lines) {
                for (std::size_t i = 0; i < lines.size(); ++i) {
                    if (lines[i].command == pressed) return card.view.contains(x, y) && card.items[i].contains(x, y);
                }
                return false;
            };
            if (panelMenu_->submenus.empty() || !under(panelMenu_->layoutAt(1), panelMenu_->itemsAt(1))) {
                panelMenu_->movedAt = GetTickCount64();
            }
            return;
        }
    }
    auto& open = *panelMenu_;
    // The menu that was there: it does not fade in again.
    open.openedAt = 0;
    const auto& items = open.menu.items;
    const auto key = items.begin() + index;
    if (panelMenuSelectable(*key)) {
        open.highlighted = index;
        return;
    }
    // At the end of the zoom, or back at none, that key is greyed: Enter
    // goes on with the next one, and the pointer lights nothing where it is.
    const auto x = static_cast<float>(open.pointer.x);
    const auto y = static_cast<float>(open.pointer.y);
    if (!open.layout.items[static_cast<std::size_t>(index)].contains(x, y)) {
        open.highlighted = panelMenuStep(items, index, pressed == CmdZoomIn ? -1 : 1);
    }
}

void App::updateRowVolume(POINT local) {
    if (!syncPanel_ || !syncPanel_->pressing || syncPanel_->pressed.kind != SyncPanelHitKind::Volume) return;
    const auto row = static_cast<std::size_t>(syncPanel_->pressed.row);
    if (row >= syncPanel_->layout.rowCount) return;
    const auto pane = syncPanel_->panes[row];
    const auto& box = syncPanel_->layout.rows[row].volume;
    if (!box.visible() || paneOfVideo(syncPanel_->pressedVideo) != pane) return;
    const OverlayRect rail{box.x + 4 * uiScale_, box.y, box.width - 47 * uiScale_, box.height};
    audio_.setPaneVolume(pane, railFraction(static_cast<float>(local.x), rail, 0.0F));
    scheduleAppSettingsSave();
}

void App::activateBarItem(BarItem item) {
    controlsLastInteraction_ = GetTickCount64();
    switch (item) {
    case BarItem::Previous: openAdjacentFile(-1, static_cast<int>(embyPlaybackTarget())); break;
    case BarItem::Target: chooseVideoTarget(false); break;
    case BarItem::Solo: toggleSolo(static_cast<int>(embyPlaybackTarget())); break;
    case BarItem::Track:
    case BarItem::Rate:
    case BarItem::View:
    case BarItem::More:
        showVideoControl(item, embyPlaybackTarget(), WindowMenuAnchor{{}, static_cast<int>(item)});
        break;
    case BarItem::Emby: openFullEmby(false); break;
    case BarItem::Play:
        if (const int only = singleLoadedPane(); only >= 0 && sourcePaused_[static_cast<std::size_t>(only)]) {
            toggleSourcePause(static_cast<std::size_t>(only));
            if (playbackIntended()) break;
        }
        togglePlayback();
        break;
    case BarItem::Next: openAdjacentFile(1, static_cast<int>(embyPlaybackTarget())); break;
    case BarItem::Stop: stopPlayback(); break;
    case BarItem::Audio:
        if (const int only = singleLoadedPane(); only >= 0) {
            const auto pane = static_cast<std::size_t>(only);
            if (!audioPaneEnabled(pane) || audio_.paneMuted(pane)) {
                if (!audioPaneEnabled(pane)) toggleAudioPane(pane);
                if (audio_.paneMuted(pane)) togglePaneMute(pane);
                if (audio_.muted()) toggleMute();
                scheduleAppSettingsSave();
                break;
            }
        }
        toggleMute();
        break;
    case BarItem::Subtitles:
        if (singleLoadedPane() >= 0) showVideoControl(item, embyPlaybackTarget(), WindowMenuAnchor{{}, static_cast<int>(item)});
        else toggleSubtitles(static_cast<int>(embyPlaybackTarget()));
        break;
    // A video's button shows it alone whatever is shown now, and the grid
    // again once it is, as its key does.
    case BarItem::AllVideos: showAllVideos(); break;
    case BarItem::Mode: {
        const SeekMode mode = perPaneTimelines() ? browserSeekMode_ : seekMode_;
        chooseSeekMode(mode == SeekMode::Linked ? SeekMode::Independent : SeekMode::Linked);
        break;
    }
    case BarItem::Sync: toggleSyncPanel(); break;
    case BarItem::Layout: showLayoutMenu(); break;
    case BarItem::Sets: toggleVideoSets(); break;
    // Lit for every face but the video sets', which have a key of their own,
    // it puts the sheet away.
    case BarItem::Library:
        if (settingsOpen_ && !videoSetsFaceShown()) closeSettingsPanel();
        else toggleEmbyBrowser();
        break;
    case BarItem::Fullscreen: toggleFullscreen(); break;
    default:
        if (const int position = barItemSoloPosition(item); position >= 0) {
            soloVideoAt(static_cast<std::size_t>(position));
        }
        break;
    }
}

// ---------------------------------------------------------------------------
// The sync panel

void App::toggleSyncPanel() {
    if (!severalPanesLoaded() || fullEmby_) return;
    if (syncPanel_) {
        closeSyncPanel();
        return;
    }
    closePanelMenu();
    syncPanel_.emplace();
    syncPanel_->openedAt = GetTickCount64();
    layoutSyncPanel();
}

void App::closeSyncPanel() {
    const bool captured = syncPanel_ && syncPanel_->pressing;
    syncPanel_.reset();
    if (captured && videoWindow_ && GetCapture() == videoWindow_) ReleaseCapture();
}

void App::layoutSyncPanel() {
    if (!syncPanel_) return;
    // It goes with its key: one video left, the bar narrowed past it.
    const OverlayRect key = barKeyAnchor(barLayout_, BarItem::Sync);
    if (!key.visible()) {
        closeSyncPanel();
        return;
    }
    auto& open = *syncPanel_;
    std::size_t rows = 0;
    for (std::size_t position = 0; position < kMaxPanes; ++position) {
        const std::size_t pane = paneForPosition(position);
        if (pane < sources_.size() && (sources_[pane] || paneLogicallyLoaded(pane))) open.panes[rows++] = pane;
    }
    open.layout = syncPanelLayout(key, windowMenuBounds(), rows, uiScale_);
}

void App::syncPanelPress(POINT local) {
    if (!syncPanel_) return;
    const SyncPanelHit hit = syncPanelHitTest(syncPanel_->layout, static_cast<float>(local.x),
                                              static_cast<float>(local.y));
    // Anywhere else a press only closes it, as one off a menu does: on its
    // key too, which would otherwise open it again.
    if (hit.kind == SyncPanelHitKind::None) {
        closeSyncPanel();
        return;
    }
    controlsLastInteraction_ = GetTickCount64();
    syncPanel_->pressed = hit;
    if (hit.row >= 0) syncPanel_->pressedVideo = paneVideo(syncPanel_->panes[static_cast<std::size_t>(hit.row)]);
    syncPanel_->pressing = true;
    if (videoWindow_) SetCapture(videoWindow_);
    updateRowVolume(local);
}

void App::syncPanelRelease(POINT local) {
    if (!syncPanel_ || !syncPanel_->pressing) return;
    updateRowVolume(local);
    const SyncPanelHit pressed = syncPanel_->pressed;
    syncPanel_->pressing = false;
    syncPanel_->pressed = {};
    if (videoWindow_ && GetCapture() == videoWindow_) ReleaseCapture();
    // The control it was pressed on, let go on.
    if (!syncPanel_ || pressed.kind == SyncPanelHitKind::Card) return;
    if (pressed.row >= 0) {
        const auto i = static_cast<std::size_t>(pressed.row);
        if (i >= syncPanel_->layout.rowCount || paneOfVideo(syncPanel_->pressedVideo) != syncPanel_->panes[i]) return;
    }
    if (syncPanelHitTest(syncPanel_->layout, static_cast<float>(local.x), static_cast<float>(local.y)) == pressed) {
        activateSyncPanel(pressed);
    }
}

bool App::syncPanelWheel(POINT local, int wheelDelta) {
    if (!syncPanel_) return false;
    layoutSyncPanel();
    if (!syncPanel_) return false;
    const SyncPanelHit hit = syncPanelHitTest(syncPanel_->layout, static_cast<float>(local.x),
                                              static_cast<float>(local.y));
    if (hit.kind == SyncPanelHitKind::None) return false;
    if (hit.row < 0 || hit.row >= static_cast<int>(syncPanel_->layout.rowCount) || wheelDelta == 0) return true;
    const std::size_t pane = syncPanel_->panes[static_cast<std::size_t>(hit.row)];
    if (!sources_[pane]) return true;
    controlsLastInteraction_ = GetTickCount64();
    const double notches = static_cast<double>(wheelDelta) / WHEEL_DELTA;
    if (hit.kind == SyncPanelHitKind::Volume || hit.kind == SyncPanelHitKind::Sound) {
        nudgePaneVolume(pane, static_cast<float>(notches) * .05F);
        return true;
    }
    const auto& row = syncPanel_->layout.rows[static_cast<std::size_t>(hit.row)];
    if (hit.kind != SyncPanelHitKind::Step &&
        !row.value.contains(static_cast<float>(local.x), static_cast<float>(local.y))) return true;
    double offset = paneOffsetSeconds(pane) + notches * kSyncWheelStep;
    // Tenths added up drift off zero; zero is zero.
    if (std::abs(offset) < 0.0005) offset = 0.0;
    setPaneOffset(pane, offset);
    updateTitle();
    scheduleAppSettingsSave();
    return true;
}

void App::activateSyncPanel(const SyncPanelHit& hit) {
    if (!syncPanel_) return;
    controlsLastInteraction_ = GetTickCount64();
    const auto& open = *syncPanel_;
    const bool onRow = hit.row >= 0 && hit.row < static_cast<int>(open.layout.rowCount);
    const std::size_t pane = onRow ? open.panes[static_cast<std::size_t>(hit.row)] : 0;
    if (onRow && !sources_[pane] && hit.kind != SyncPanelHitKind::Close &&
        hit.kind != SyncPanelHitKind::Select) return;
    switch (hit.kind) {
    case SyncPanelHitKind::Select: if (onRow) embySelectTarget(pane); return;
    case SyncPanelHitKind::Pause: if (onRow) activateChip(pane, PaneChip::Pause); return;
    case SyncPanelHitKind::Sound:
        if (onRow && audio_.paneMuted(pane)) {
            if (!audioPaneEnabled(pane)) toggleAudioPane(pane);
            togglePaneMute(pane);
            scheduleAppSettingsSave();
        } else if (onRow) activateChip(pane, PaneChip::Audio);
        return;
    case SyncPanelHitKind::Solo: if (onRow) activateChip(pane, PaneChip::Solo); return;
    case SyncPanelHitKind::Close: if (onRow) activateChip(pane, PaneChip::Close); return;
    case SyncPanelHitKind::Track:
    case SyncPanelHitKind::Subtitles:
    case SyncPanelHitKind::Rate:
    case SyncPanelHitKind::View:
    case SyncPanelHitKind::More:
        if (onRow) {
            const auto item = hit.kind == SyncPanelHitKind::Track ? BarItem::Track :
                              hit.kind == SyncPanelHitKind::Subtitles ? BarItem::Subtitles :
                              hit.kind == SyncPanelHitKind::Rate ? BarItem::Rate :
                              hit.kind == SyncPanelHitKind::View ? BarItem::View : BarItem::More;
            showVideoControl(item, pane, WindowMenuAnchor{lastLocalPointer_});
        }
        return;
    case SyncPanelHitKind::Mode:
        if (hit.part == 0 || hit.part == 1) chooseSeekMode(static_cast<SeekMode>(hit.part));
        break;
    case SyncPanelHitKind::Step:
        if (onRow && sources_[pane] && hit.part >= 0 && hit.part < static_cast<int>(kSyncSteps)) {
            double offset = paneOffsetSeconds(pane) + kSyncOffsetSteps[static_cast<std::size_t>(hit.part)];
            if (std::abs(offset) < 0.0005) offset = 0.0;
            setPaneOffset(pane, offset);
        }
        break;
    case SyncPanelHitKind::Repeat:
        if (onRow && (perPaneTimelines() ? browserSeekMode_ : seekMode_) == SeekMode::Independent &&
            paneRepeatFlagInForce(paneOrigins(), pane, seekMode_) && !paneRepeatSavedButIdle(pane)) {
            activateChip(pane, PaneChip::Repeat);
        }
        return;
    case SyncPanelHitKind::Reset:
        resetAllOffsets();
        break;
    default:
        return;
    }
    updateTitle();
    scheduleAppSettingsSave();
}

// The bar's subtitle button's right click: the Subtitles menu, over the
// button.
void App::showBarSubtitleMenu() {
    controlsLastInteraction_ = GetTickCount64();
    showSubtitleMenu(static_cast<int>(embyPlaybackTarget()), WindowMenuAnchor{{}, static_cast<int>(BarItem::Subtitles), -1});
}

void App::activateCaptionItem(CaptionItem item) {
    controlsLastInteraction_ = GetTickCount64();
    // Through the system commands, as the title bar's own buttons go, so
    // Windows animates them and the restore size is its own.
    switch (item) {
    case CaptionItem::Minimize: PostMessageW(window_, WM_SYSCOMMAND, SC_MINIMIZE, 0); break;
    case CaptionItem::Maximize:
        // In fullscreen it leaves fullscreen, as the bar's button does.
        if (fullscreen_) toggleFullscreen();
        else PostMessageW(window_, WM_SYSCOMMAND, IsZoomed(window_) ? SC_RESTORE : SC_MAXIMIZE, 0);
        break;
    case CaptionItem::Close: PostMessageW(window_, WM_SYSCOMMAND, SC_CLOSE, 0); break;
    }
}

void App::activateChip(std::size_t pane, PaneChip chip) {
    if (pane >= sources_.size()) return;
    switch (chip) {
    case PaneChip::Audio: toggleAudioPane(pane); break;
    case PaneChip::Pause: toggleSourcePause(pane); break;
    case PaneChip::Solo: toggleSolo(static_cast<int>(pane)); break;
    case PaneChip::Repeat: {
        if (singleLoadedPane() == static_cast<int>(pane)) {
            // The one rule for the only video: "When the only video ends".
            setPlayOrder(playOrder_ == PlayOrder::RepeatOne ? PlayOrder::InOrder : PlayOrder::RepeatOne);
            break;
        }
        const bool enabled = !sourceAutoRepeat_[pane];
        setSourceAutoRepeat(pane, enabled);
        showNotice(L"V" + std::to_wstring(positionForPane(pane) + 1) +
                   (!enabled ? L" repeat off"
                    : paneRepeatSavedButIdle(pane) ? L" repeat saved; not in force beside F6 or Emby videos"
                    : linkedBrowserSeekBars() ? L" repeats with the others once all have ended"
                    : L" repeats (Independent mode)"));
        break;
    }
    case PaneChip::Close: closePane(pane); break;
    // A switch, as the bar's is for the only video; its menu is on the
    // right button.
    case PaneChip::Subtitles: toggleSubtitles(static_cast<int>(pane)); break;
    }
    updateTitle();
    scheduleAppSettingsSave();
}

std::optional<App::RepeatControl> App::repeatControlAt(POINT local) const {
    const float x = static_cast<float>(local.x);
    const float y = static_cast<float>(local.y);
    if (captionItemAt(x, y, captionLayout_, captionAlpha() > 0.05F) >= 0 || onCaptionStrip(local)) {
        return std::nullopt;
    }
    // The same order as a press: the sheet first, unless the point is off
    // it, on the videos beside it or the bar under it.
    if (sheetTakesPointer()) {
        const PanelHit hit = panelHitAt(local);
        if (hit.kind != PanelHitKind::Outside) return panelRepeatControl(hit, panelRows_);
    }
    const OverlayHit hit = hitTestAt(local);
    switch (hit.kind) {
    case OverlayHitKind::BarItem:
        if (hit.item == static_cast<int>(BarItem::Previous) || hit.item == static_cast<int>(BarItem::Next) ||
            hit.item == static_cast<int>(BarItem::Seek) || hit.item == static_cast<int>(BarItem::Volume)) {
            return RepeatControl{2, static_cast<int>(hit.kind), hit.item};
        }
        return std::nullopt;
    case OverlayHitKind::PaneVolume:
    case OverlayHitKind::PaneTimeline:
        return RepeatControl{3, static_cast<int>(hit.kind), hit.pane};
    default:
        return std::nullopt;
    }
}

LRESULT App::handleVideoMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_NCHITTEST:
        // The top resize band and the caption's drag area are the main
        // window's to answer for; this child covers its whole client.
        if (frameHitTest({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}) != HTCLIENT) return HTTRANSPARENT;
        return DefWindowProcW(videoWindow_, message, wParam, lParam);
    case WM_SIZE:
        renderer_.resize(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_DROPFILES:
    {
        const HDROP drop = reinterpret_cast<HDROP>(wParam);
        POINT point{};
        int targetPane = -1;
        int pointerPane = -1;
        if (DragQueryPoint(drop, &point)) {
            RECT client{};
            GetClientRect(videoWindow_, &client);
            pointerPane = activePaneAt(static_cast<float>(point.x), static_cast<float>(point.y),
                static_cast<float>(client.right), static_cast<float>(client.bottom), activePanes(),
                layoutMode_, expandedPane_, soloPane_, paneAspectRatios(),
                autoLayoutFocus_, autoLayoutFocusPane_);
            bool hasEmptySlot = false;
            for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
                hasEmptySlot = hasEmptySlot || !paneLogicallyLoaded(pane);
            }
            targetPane = incomingDropTarget(hasEmptySlot, pointerPane);
            // On the subtitle browser a subtitle is for the video it lists,
            // not for the one beneath the sheet (subtitlePane).
            const auto over = panelHitAt(point).kind;
            if (subtitleBrowserShown() && over != PanelHitKind::None && over != PanelHitKind::Outside) pointerPane = -1;
        }
        onDrop(drop, targetPane, pointerPane);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        SetFocus(window_);
        const POINT local{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        // Not the picture's until the picture's own branch below says so.
        pressPicturePane_ = -1;
        // An open drop-down takes the press: on it an item's, anywhere else
        // only its closing. Its button may have gone since the last frame.
        if (panelMenu_) {
            layoutPanelMenu();
            if (panelMenu_) {
                menuTookPress_ = true;
                panelMenuPress(local);
                return 0;
            }
        }
        // So does the sync panel: on it a control's, elsewhere its closing.
        if (syncPanel_) {
            layoutSyncPanel();
            if (syncPanel_ && syncPanel_->layout.card.contains(static_cast<float>(local.x), static_cast<float>(local.y)) &&
                !barLayout_[BarItem::Volume].contains(static_cast<float>(local.x), static_cast<float>(local.y))) {
                menuTookPress_ = false;
                syncPanelPress(local);
                return 0;
            }
        }
        menuTookPress_ = false;
        // A press anywhere but on the box typed into or its clear button
        // takes the typing away from it.
        if (typingField_ != TextFieldId::None && fieldAt(panelHitAt(local)) != typingField_) blurField();
        updateHoverControls([&] { POINT p = local; ClientToScreen(videoWindow_, &p); return p; }());
        pressedBarItem_ = -1;
        pressedCaptionItem_ = -1;
        pressedEmptyOpen_ = false;
        pressedEmptyEmby_ = false;
        pressedChipPane_ = pressedChip_ = -1;
        pressedPillPane_ = -1;
        pressedSkipPane_ = -1;
        pressedPanelKind_ = PanelHitKind::None;
        pressedPanelRow_ = pressedPanelPart_ = -1;
        pressedPanelId_ = SettingId::None;
        pressedPanelParam_ = -1;
        pressedPanelCaption_.clear();
        releasedControl_.reset();
        // The window buttons stand above the sheet's column as well.
        if (const int item = captionItemAt(static_cast<float>(local.x), static_cast<float>(local.y),
                                           captionLayout_, captionAlpha() > 0.05F);
            item >= 0) {
            pressedCaptionItem_ = item;
            SetCapture(videoWindow_);
            return 0;
        }
        pressedEmptyTab_ = emptyTabAt(local);
        if (pressedEmptyTab_ >= 0) {
            SetCapture(videoWindow_);
            return 0;
        }
        // Beside the buttons the strip drags a window, and the main window
        // takes those presses. In fullscreen it hands them here; they are
        // still the strip's, not the sheet's or the picture's beneath it.
        if (onCaptionStrip(local)) return 0;
        // The docked sheet's pole and a grip beside it: pressed, it follows
        // the pointer from where it was grabbed. Nothing changes
        // until the pointer moves, so a click leaves a quarter of the window
        // a quarter.
        if (sheetEdgeAt(local)) {
            listFollow_.reset();
            sheetEdgeGrab_ = static_cast<float>(local.x) - panelLayout_.sheet.x;
            sheetEdgeFrom_ = embyBrowser_.dockWidth;
            sheetEdgePressX_ = local.x;
            sheetEdgeMoved_ = false;
            beginControlDrag(ControlDrag::SheetEdge, -1, local);
            return 0;
        }
        // The videos beside the sheet and the bar under it are still the
        // player: a click there leaves the sheet open.
        if (const PanelHit panelHit = panelHitAt(local);
            sheetTakesPointer() && panelHit.kind != PanelHitKind::Outside) {
            // The viewer takes the list: a step it was following gives way.
            listFollow_.reset();
            switch (panelHit.kind) {
            case PanelHitKind::Slider:
                panelDragRow_ = panelHit.row;
                beginControlDrag(ControlDrag::PanelSlider, -1, local);
                return 0;
            case PanelHitKind::Scrollbar: {
                // On the thumb it is grabbed where it is; on the track the
                // thumb jumps under the pointer; on a playing video's mark,
                // to that video.
                panelThumbGrab_ = panelThumbGrab(panelLayout_, uiScale_, static_cast<float>(local.y), panelScrollMarks_);
                subtitleBrowser_.thumbPointer = local.y - 1;
                beginControlDrag(ControlDrag::PanelScrollbar, -1, local);
                return 0;
            }
            case PanelHitKind::Sheet:
                // Empty sheet: only a drag of the content can come of it.
                panelPressArmed_ = true;
                panelPressPoint_ = local;
                panelPressScroll_ = settingsScroll_;
                SetCapture(videoWindow_);
                return 0;
            case PanelHitKind::Field:
                // A text box takes the caret on the press, where it fell.
                focusFieldAt(fieldAt(panelHit), static_cast<float>(local.x));
                return 0;
            case PanelHitKind::Close:
            case PanelHitKind::Switch:
            case PanelHitKind::Tab:
            case PanelHitKind::Toggle:
            case PanelHitKind::Segment:
            case PanelHitKind::Button:
            case PanelHitKind::Trailing:
            case PanelHitKind::Item:
            case PanelHitKind::Tile:
            case PanelHitKind::Add:
                pressedPanelKind_ = panelHit.kind;
                pressedPanelRow_ = panelHit.row;
                pressedPanelPart_ = panelHit.part;
                if (panelHit.row >= 0 && panelHit.row < static_cast<int>(panelRows_.size())) {
                    const auto& row = panelRows_[static_cast<std::size_t>(panelHit.row)];
                    pressedPanelId_ = row.id;
                    pressedPanelParam_ = panelRowParam(row, panelHit.part);
                    pressedPanelCaption_ = panelPressCaption(row, panelHit.kind, panelHit.part);
                    if (panelHit.kind == PanelHitKind::Trailing && panelEntryClosesVideo(row)) {
                        const auto pane = paneForPosition(static_cast<std::size_t>(row.playingPosition));
                        pressedEmbyCloseSerial_ = embyPaneAccountMatches(pane) ? embyPanes_[pane]->serial : 0;
                    }
                }
                // A press that moves on becomes a scroll, not a click.
                panelPressArmed_ = true;
                panelPressPoint_ = local;
                panelPressScroll_ = settingsScroll_;
                SetCapture(videoWindow_);
                return 0;
            default:
                return 0;
            }
        }
        const OverlayHit hit = hitTestAt(local);
        if (hit.pane >= 0 && hit.pane < static_cast<int>(kMaxPanes) &&
            hit.kind != OverlayHitKind::BarItem && hit.kind != OverlayHitKind::None && hit.kind != OverlayHitKind::PaneSkip) {
            embySelectTarget(static_cast<std::size_t>(hit.pane));
        }
        switch (hit.kind) {
        case OverlayHitKind::BarItem:
            if (hit.item == static_cast<int>(BarItem::Seek)) {
                // On a loop's point the press takes the point, not a seek.
                if (const int point = barLoopPointAt(static_cast<float>(local.x)); point >= 0) {
                    beginLoopPointDrag(-1, point, local);
                } else if (barTime().duration > 0.0) {
                    beginControlDrag(ControlDrag::MasterSeek, -1, local);
                }
            } else if (hit.item == static_cast<int>(BarItem::Volume)) {
                beginControlDrag(ControlDrag::Volume, -1, local);
            } else if (hit.item == static_cast<int>(BarItem::Time)) {
                toggleRemainingTime();
            } else {
                pressedBarItem_ = hit.item;
                SetCapture(videoWindow_);
            }
            controlsLastInteraction_ = GetTickCount64();
            return 0;
        case OverlayHitKind::EmptyOpen:
            pressedEmptyOpen_ = true;
            SetCapture(videoWindow_);
            return 0;
        case OverlayHitKind::EmptyEmby:
            pressedEmptyEmby_ = true;
            SetCapture(videoWindow_);
            return 0;
        case OverlayHitKind::PaneChip:
            pressedChipPane_ = hit.pane;
            pressedChip_ = hit.item;
            SetCapture(videoWindow_);
            return 0;
        case OverlayHitKind::PanePill:
            pressedPillPane_ = hit.pane;
            SetCapture(videoWindow_);
            return 0;
        case OverlayHitKind::PaneSkip:
            pressedSkipPane_ = hit.pane;
            SetCapture(videoWindow_);
            return 0;
        case OverlayHitKind::PaneVolume: {
            // A press on the gap between a standing volume and its speaker
            // does nothing rather than silence the video. A drag begun
            // higher still goes down to 0 %.
            const PaneChromeLayout& chrome = paneChrome_[static_cast<std::size_t>(hit.pane)];
            if (chrome.volumeUpright && static_cast<float>(local.y) >= uprightVolumeBlock(chrome).bottom()) return 0;
            beginControlDrag(ControlDrag::PaneVolume, hit.pane, local);
            return 0;
        }
        case OverlayHitKind::PaneTime:
            toggleRemainingTime();
            return 0;
        case OverlayHitKind::PaneTimeline: {
            const auto index = static_cast<std::size_t>(hit.pane);
            if (sources_[index] && sources_[index]->ready() && sources_[index]->duration() > 0.0) {
                if (const int point = paneLoopPointAt(index, static_cast<float>(local.x)); point >= 0) {
                    beginLoopPointDrag(hit.pane, point, local);
                } else {
                    beginControlDrag(ControlDrag::PaneSeek, hit.pane, local);
                }
            }
            return 0;
        }
        case OverlayHitKind::Video:
            pressPicturePane_ = hit.pane;
            dragSourcePane_ = hit.pane;
            dragStart_ = local;
            draggingPane_ = false;
            dropTargetPane_ = -1;
            if (dragSourcePane_ >= 0) SetCapture(videoWindow_);
            return 0;
        default:
            return 0;
        }
    }
    case WM_MOUSEMOVE: {
        updateAutoHideControls();
        const POINT local{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (syncPanel_ && syncPanel_->pressing) {
            updateRowVolume(local);
            return 0;
        }
        if (controlDrag_ != ControlDrag::None) {
            updateControlDrag(local);
            return 0;
        }
        if ((wParam & MK_LBUTTON) && panelPressArmed_) {
            if (std::abs(local.y - panelPressPoint_.y) >= GetSystemMetrics(SM_CYDRAG) &&
                panelLayout_.maxScroll > 0.0F) {
                panelPressArmed_ = false;
                pressedPanelKind_ = PanelHitKind::None;
                pressedPanelRow_ = pressedPanelPart_ = -1;
                pressedPanelId_ = SettingId::None;
                pressedPanelParam_ = -1;
                pressedPanelCaption_.clear();
                beginControlDrag(ControlDrag::PanelScroll, -1, local);
            }
            return 0;
        }
        if ((wParam & MK_LBUTTON) && dragSourcePane_ >= 0) {
            const int dx = std::abs(local.x - dragStart_.x);
            const int dy = std::abs(local.y - dragStart_.y);
            if (dx >= GetSystemMetrics(SM_CXDRAG) || dy >= GetSystemMetrics(SM_CYDRAG)) {
                if (!draggingPane_ && !paneDragHasTarget()) {
                    // No other pane to drop it on: the press comes to
                    // nothing. The window moves by its caption strip, not
                    // by the picture (until 2026-11-07 the picture moved
                    // it here, as in PotPlayer).
                    dragSourcePane_ = -1;
                    if (GetCapture() == videoWindow_) ReleaseCapture();
                    return 0;
                }
                draggingPane_ = true;
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            }
            if (draggingPane_) {
                RECT client{};
                GetClientRect(videoWindow_, &client);
                dropTargetPane_ = activePaneAt(
                    static_cast<float>(local.x), static_cast<float>(local.y),
                    static_cast<float>(client.right), static_cast<float>(client.bottom), activePanes(),
                    layoutMode_, expandedPane_, soloPane_, paneAspectRatios(),
                    autoLayoutFocus_, autoLayoutFocusPane_);
            }
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const POINT local{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (panelMenu_) {
            panelMenuRelease(local);
            return 0;
        }
        if (syncPanel_ && syncPanel_->pressing) {
            syncPanelRelease(local);
            return 0;
        }
        // Read before the click acts: what it opens may stand here next.
        releasedControl_ = repeatControlAt(local);
        const bool sheetPress = panelPressArmed_;
        panelPressArmed_ = false;
        if (controlDrag_ != ControlDrag::None) {
            updateControlDrag(local);
            endControlDrag(true);
            return 0;
        }
        if (pressedEmptyTab_ >= 0) {
            const int tab = std::exchange(pressedEmptyTab_, -1);
            if (GetCapture() == videoWindow_) ReleaseCapture();
            if (emptyTabAt(local) == tab && static_cast<std::size_t>(tab) < kSheetFaces.size())
                showSheetFace(kSheetFaces[static_cast<std::size_t>(tab)]);
            return 0;
        }
        if (pressedCaptionItem_ >= 0) {
            const int item = pressedCaptionItem_;
            pressedCaptionItem_ = -1;
            if (GetCapture() == videoWindow_) ReleaseCapture();
            if (captionItemAt(static_cast<float>(local.x), static_cast<float>(local.y),
                              captionLayout_, captionAlpha() > 0.05F) == item) {
                activateCaptionItem(static_cast<CaptionItem>(item));
            }
            return 0;
        }
        if (pressedPanelKind_ != PanelHitKind::None) {
            releasePanelPress(local);
            return 0;
        }
        if (sheetPress) {
            if (GetCapture() == videoWindow_) ReleaseCapture();
            return 0;
        }
        const OverlayHit hit = hitTestAt(local);
        if (pressedBarItem_ >= 0) {
            const int item = pressedBarItem_;
            pressedBarItem_ = -1;
            if (GetCapture() == videoWindow_) ReleaseCapture();
            if (hit.kind == OverlayHitKind::BarItem && hit.item == item) {
                activateBarItem(static_cast<BarItem>(item));
            }
            return 0;
        }
        if (pressedEmptyOpen_) {
            pressedEmptyOpen_ = false;
            if (GetCapture() == videoWindow_) ReleaseCapture();
            if (hit.kind == OverlayHitKind::EmptyOpen) {
                controlsLastInteraction_ = GetTickCount64();
                openFilesDialog();
            }
            return 0;
        }
        if (pressedEmptyEmby_) {
            pressedEmptyEmby_ = false;
            if (GetCapture() == videoWindow_) ReleaseCapture();
            if (hit.kind == OverlayHitKind::EmptyEmby) {
                controlsLastInteraction_ = GetTickCount64();
                openFullEmby(false);
            }
            return 0;
        }
        if (pressedChipPane_ >= 0) {
            const int pane = pressedChipPane_;
            const int chip = pressedChip_;
            pressedChipPane_ = pressedChip_ = -1;
            // Close at the window's edge, its strip gone with its video, was
            // not pressed for the list.
            embyEdgeBlock_ = EdgeBlock::UntilOffSide;
            if (GetCapture() == videoWindow_) ReleaseCapture();
            if (hit.kind == OverlayHitKind::PaneChip && hit.pane == pane && hit.item == chip) {
                activateChip(static_cast<std::size_t>(pane), static_cast<PaneChip>(chip));
            }
            return 0;
        }
        if (pressedPillPane_ >= 0) {
            const int pane = pressedPillPane_;
            pressedPillPane_ = -1;
            if (GetCapture() == videoWindow_) ReleaseCapture();
            if (hit.kind == OverlayHitKind::PanePill && hit.pane == pane) {
                showContextMenu(pane, WindowMenuAnchor{{}, -1, pane});
            }
            return 0;
        }
        if (pressedSkipPane_ >= 0) {
            const int pane = pressedSkipPane_;
            pressedSkipPane_ = -1;
            if (GetCapture() == videoWindow_) ReleaseCapture();
            if (hit.kind == OverlayHitKind::PaneSkip && hit.pane == pane) {
                chooseVideoTarget(true);
            }
            return 0;
        }
        // The drop is read before the capture goes: ReleaseCapture sends
        // WM_CAPTURECHANGED here first, and that handler cancels the drag,
        // as it must when the pointer is taken by another window mid-drag.
        const int source = draggingPane_ ? dragSourcePane_ : -1;
        dragSourcePane_ = -1;
        draggingPane_ = false;
        dropTargetPane_ = -1;
        if (GetCapture() == videoWindow_) ReleaseCapture();
        if (source >= 0) {
            RECT client{};
            GetClientRect(videoWindow_, &client);
            const int destination = activePaneAt(
                static_cast<float>(local.x), static_cast<float>(local.y),
                static_cast<float>(client.right), static_cast<float>(client.bottom), activePanes(),
                layoutMode_, expandedPane_, soloPane_, paneAspectRatios(),
                autoLayoutFocus_, autoLayoutFocusPane_);
            if (destination >= 0 && destination != source) {
                swapPanes(static_cast<std::size_t>(source), static_cast<std::size_t>(destination));
            }
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lParam) != videoWindow_) {
            if (controlDrag_ != ControlDrag::None) endControlDrag(false);
            pressedBarItem_ = -1;
            pressedCaptionItem_ = -1;
            pressedEmptyTab_ = -1;
            pressedEmptyOpen_ = false;
            pressedEmptyEmby_ = false;
            pressedChipPane_ = pressedChip_ = -1;
            pressedPillPane_ = -1;
            pressedSkipPane_ = -1;
            pressedPanelKind_ = PanelHitKind::None;
            pressedPanelRow_ = pressedPanelPart_ = -1;
            panelPressArmed_ = false;
            dragSourcePane_ = -1;
            draggingPane_ = false;
            dropTargetPane_ = -1;
            if (panelMenu_) {
                panelMenu_->pressing = false;
                panelMenu_->pressed = -1;
            }
            if (syncPanel_) {
                syncPanel_->pressing = false;
                syncPanel_->pressed = {};
            }
        }
        return 0;
    case WM_RBUTTONUP: {
        SetFocus(window_);
        const POINT local{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (panelMenu_) {
            panelMenuRightClick(local);
            return 0;
        }
        // A Controls row owns its menu even when another video is selected.
        if (syncPanel_ && syncPanel_->layout.card.contains(static_cast<float>(local.x), static_cast<float>(local.y))) {
            const auto row = syncPanelHitTest(syncPanel_->layout, static_cast<float>(local.x), static_cast<float>(local.y));
            if (row.row >= 0) showContextMenu(static_cast<int>(syncPanel_->panes[static_cast<std::size_t>(row.row)]),
                                              WindowMenuAnchor{local});
            return 0;
        }
        if (sheetTakesPointer()) {
            const PanelHit panelHit = panelHitAt(local);
            if (panelHit.kind != PanelHitKind::Outside) {
                // On a text box: cut, copy, paste and the rest. On an Emby
                // item: mark or unmark it. On a subtitle's line: line it up.
                // Anywhere else on the sheet a right-click does nothing.
                const TextFieldId field =
                    panelHit.kind == PanelHitKind::Field ? fieldAt(panelHit) : TextFieldId::None;
                if (field != TextFieldId::None && fieldShown(field)) showFieldMenu(field, local);
                else if (subtitleBrowserShown()) showSubtitleLineMenu(local);
                else showEmbyItemMenu(local);
                return 0;
            }
        }
        // A subtitle switch's choices are on its right button: the bar's for
        // the only video, a strip's for its own.
        if (const OverlayHit hit = hitTestAt(local);
            hit.kind == OverlayHitKind::BarItem && hit.item == static_cast<int>(BarItem::Subtitles)) {
            showBarSubtitleMenu();
            return 0;
        } else if (hit.kind == OverlayHitKind::PaneChip && hit.item == static_cast<int>(PaneChip::Subtitles)) {
            embySelectTarget(static_cast<std::size_t>(hit.pane));
            showSubtitleMenu(hit.pane, WindowMenuAnchor{{}, -1, -1, hit.pane, hit.item});
            return 0;
        }
        const float x = static_cast<float>(local.x);
        const float y = static_cast<float>(local.y);
        if (dockProgress_ > 0.05F && (barLayout_.row.contains(x, y) ||
            (barLayout_.volumeUpright && barLayout_[BarItem::Volume].contains(x, y)))) {
            showContextMenu(commandPane(), WindowMenuAnchor{local});
            return 0;
        }
        RECT client{};
        GetClientRect(videoWindow_, &client);
        const int pane = activePaneAt(
            static_cast<float>(GET_X_LPARAM(lParam)), static_cast<float>(GET_Y_LPARAM(lParam)),
            static_cast<float>(client.right), static_cast<float>(client.bottom), activePanes(),
            layoutMode_, expandedPane_, soloPane_, paneAspectRatios(),
            autoLayoutFocus_, autoLayoutFocusPane_);
        if (pane >= 0) embySelectTarget(static_cast<std::size_t>(pane));
        showContextMenu(pane, WindowMenuAnchor{local});
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        const POINT local{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        // The second of two quick clicks is a press for an open drop-down,
        // and after one the first click closed: a Windows menu took that
        // click in its own window, so it was never half a double-click.
        if (panelMenu_ || menuTookPress_) return handleVideoMessage(WM_LBUTTONDOWN, wParam, lParam);
        // The sync panel's steps take quick presses one by one, as presses.
        if (syncPanel_ && syncPanel_->layout.card.contains(static_cast<float>(local.x), static_cast<float>(local.y))) {
            const auto hit = syncPanelHitTest(syncPanel_->layout, static_cast<float>(local.x), static_cast<float>(local.y));
            if (hit.kind == SyncPanelHitKind::Step) return handleVideoMessage(WM_LBUTTONDOWN, wParam, lParam);
            return 0;
        }
        // A double-click is the first click's: on a picture it is that
        // video's, though the press brought the bar, its rail or the
        // fullscreen caption up under the second click. The only video has
        // no others to leave: it plays and pauses, as Space does.
        if (const int pane = std::exchange(pressPicturePane_, -1); pane >= 0) {
            if (pane < static_cast<int>(kMaxPanes) && sources_[static_cast<std::size_t>(pane)]) {
                if (singleLoadedPane() == pane) togglePlayback();
                else toggleSolo(pane);
            }
            return 0;
        }
        // The window class asks for double-clicks, so the second of two
        // quick clicks comes here rather than as a press. On the stepper
        // or rail the first one let go on, it is a second click like the
        // first; anywhere else it stays a double-click.
        if (const auto control = repeatControlAt(local); control && control == releasedControl_) {
            return handleVideoMessage(WM_LBUTTONDOWN, wParam, lParam);
        }
        if (onCaptionStrip(local)) return 0;
        // Twice on the docked sheet's pole: a quarter of the window again.
        if (sheetEdgeAt(local)) {
            if (embyBrowser_.dockWidth != 0.0F) {
                setEmbyDockWidth(0.0F);
                scheduleAppSettingsSave();
            }
            return 0;
        }
        if (sheetTakesPointer()) {
            const PanelHit panelHit = panelHitAt(local);
            // Twice on a text box selects what it holds, to type over.
            if (panelHit.kind == PanelHitKind::Field) focusField(fieldAt(panelHit), true);
        }
        // What the first click was on took it -- a Close chip, Skip, the
        // bar's Fullscreen, the caption's Maximize: the second is not the
        // picture's, though the picture stands under it now.
        return 0;
    }
    case WM_KEYDOWN:
    case WM_CHAR:
        return SendMessageW(window_, message, wParam, lParam);
    case WM_SYSKEYDOWN:
    case WM_MOUSEWHEEL:
        return SendMessageW(window_, message, wParam, lParam);
    case WM_SETCURSOR:
        // The sizing cursor on a loop's point, which is dragged along its
        // rail; on the docked sheet's pole; the text cursor over a text
        // box.
        if (LOWORD(lParam) == HTCLIENT &&
            (controlDrag_ == ControlDrag::LoopPoint ||
             (controlDrag_ == ControlDrag::None && (hotBarLoopPoint_ >= 0 || hotPaneLoopPoint_ >= 0)))) {
            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            return TRUE;
        }
        if (LOWORD(lParam) == HTCLIENT && sheetTakesPointer() && !panelMenu_) {
            POINT pointer{};
            GetCursorPos(&pointer);
            ScreenToClient(videoWindow_, &pointer);
            if (controlDrag_ == ControlDrag::SheetEdge || sheetEdgeAt(pointer)) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
            const PanelHit hit = panelHitAt(pointer);
            if (hit.kind == PanelHitKind::Field && fieldAt(hit) != TextFieldId::None) {
                SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                return TRUE;
            }
        }
        return DefWindowProcW(videoWindow_, message, wParam, lParam);
    case WM_APPCOMMAND:
        return SendMessageW(window_, message, wParam, lParam);
    case WM_ERASEBKGND:
        return 1;
    default:
        return DefWindowProcW(videoWindow_, message, wParam, lParam);
    }
}

}  // namespace quaddeck
