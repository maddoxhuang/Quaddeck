#pragma once

// The drawn user interface. Everything the player shows besides the video --
// the transport bar, each pane's label, chips and timeline, notices, the
// empty-window hint -- is painted here with Direct2D and DirectWrite onto the
// swap chain's back buffer, after the frames and before Present. There are
// no child windows: the picture is never covered by a control's background,
// every element can be translucent and fade, and hit-testing is the
// geometry in OverlayLayout.hpp rather than a stack of HWNDs.
//
// App describes one frame's worth of state in an OverlayScene and this class
// only draws it. It owns no player state and makes no decisions.

#include "AssSubtitles.hpp"
#include "Core.hpp"
#include "DeleteDialog.hpp"
#include "OverlayIcons.hpp"
#include "OverlayLayout.hpp"
#include "PanelMenu.hpp"
#include "SeekThumbnails.hpp"
#include "SettingsPanel.hpp"
#include "Thumbnails.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace quaddeck {

// How far a rail has played, kept along the bottom edge as a thin line while
// the controls are hidden (progressLineRect, progressLineLook).
struct OverlayProgressLine {
    // The whole line, its track; invisible for none.
    OverlayRect track{};
    float position01{};
    float alpha{};
    // The place whose colour fills it, -1 for the accent's.
    int position{-1};
    // Its rail's A-B loop, a tick at each point.
    RailLoop loop{};
};

// A picture over a rail under the pointer (seekPreviewRects): the video's
// keyframe at the point a seek there reaches, framed in its colour. The
// frame stands empty while the picture is still being decoded.
struct OverlaySeekPreview {
    OverlayRect rect{};
    std::shared_ptr<const SeekThumbnail> picture;
    int position{-1};
    // The pane it is of, whose bitmap is kept for it.
    int pane{-1};
};

struct OverlayPaneScene {
    bool active{};
    RectF cell{};
    PaneChromeLayout chrome{};
    // Its label shows on every pane while the pointer moves (chromeAlpha);
    // its strip on the pane under it (timelineAlpha).
    float chromeAlpha{};
    float timelineAlpha{};
    bool hovered{};
    // Explicit playback destination, independent of pointer and audio.
    bool targeted{};
    // Its place on the screen, 0 for V1: its number, and the colour of its
    // block, its pole, its rail and a drop's outline, as of the browser's
    // marks of what it plays.
    int position{};
    // What it plays, cut to the room its label and its strip have for it
    // (paneNameCut), and its place in the list it plays from, in brackets.
    std::wstring name;
    std::wstring stripName;
    std::wstring place;
    bool audioOn{};
    bool paused{};
    bool waiting{};
    bool solo{};
    bool repeat{};
    // Repeat applies to this video alone, where it is: Independent.
    bool repeatInForce{};
    // Repeat is saved for this video but does not apply where it is: its key
    // is dimmer.
    bool repeatIdle{};
    bool seekable{};
    float position01{};
    // End of the NAS cache's buffered range, 0 when there is none.
    float buffered01{};
    // Where the video's chapters begin along its rail, as shares of it.
    std::vector<float> railMarks;
    // Its own A-B loop while it runs, and which of its points is under the
    // pointer or dragged: 0 for A, 1 for B, -1 for neither.
    RailLoop railLoop{};
    int railLoopHot{-1};
    bool railHot{};
    bool railDragging{};
    // An Independent video's line along its own bottom edge.
    OverlayProgressLine progressLine;
    // Over the time there.
    OverlaySeekPreview railPreview;
    // The time, and after it "/ " and the length, or what is left; and what
    // stands where there is room for one: the time or, once the viewer has
    // chosen it, the time left.
    std::wstring timeText;
    std::wstring lengthText;
    std::wstring shortTimeText;
    bool timeHot{};
    // Over the rail while it is pointed at or dragged: the time there and
    // what a seek reaches, at `railX` on it.
    std::wstring railText;
    float railX{};
    RailBlockLayout railBlock{};
    // Its subtitle switch: lines shown and one chosen.
    bool subtitlesOn{};
    int hotChip{-1};
    int pressedChip{-1};
    bool pillHot{};
    bool pillPressed{};
    // The shared Skip button is attached to the first offer; invisible
    // while there is nothing to skip. Not part of the chrome: it shows
    // whether or not the pointer moves.
    OverlayRect skip{};
    std::wstring skipText;
    int skipCount{};
    bool skipHot{};
    bool skipPressed{};
    float volume01{1.0F};
    bool volumeHot{};
    bool volumeDragging{};
    bool dragSource{};
    bool dropTarget{};
    // The subtitle line(s) on screen at this frame, empty for none: those
    // at the bottom of the picture, and those their file puts at its top.
    std::wstring subtitle;
    std::wstring subtitleTop;
    // How far above the pane's bottom the bottom lines stand at least: clear
    // of what the bar and the pane's block cover right now, and a little over
    // it (App::paneSubtitleClearance).
    float subtitleLift{};
    // The subtitles as libass drew them, its frame's top left corner at
    // (subtitleImageX, subtitleImageY) of the window. When this is set the
    // plain lines above are not drawn.
    std::shared_ptr<const SubtitleBitmap> subtitleImage;
    int subtitleImageX{};
    int subtitleImageY{};
    // How much higher the pieces low in the pane stand (subtitlePieceIsLow):
    // a stream's own pictures, clear of the bar and of the pane's label or
    // strip.
    int subtitleImageLift{};
};

// Whether a piece of a subtitle picture is about the bottom of its pane, a
// line of what is said, not a sign near the top: by its middle.
inline bool subtitlePieceIsLow(const SubtitlePiece& piece, const OverlayRect& cell) {
    return static_cast<float>(piece.y) + static_cast<float>(piece.height) * 0.5F > cell.y + cell.height * 0.5F;
}

struct OverlayPanelScene {
    float alpha{};
    std::uint32_t tileTimeMs{};
    std::wstring title{L"Settings"};
    // Small and dim beside the sheet's number: how many the face holds
    // ("4 sets"), whose server it is; empty for none.
    std::wstring titleNote;
    // The place of the video the sheet is for, whose colours it wears and
    // whose number stands on it (PanelLayout::tile); -1 for a sheet of no
    // video's, the settings window's.
    int position{-1};
    // The face shown, whose tab is lit (kSheetFaces); -1 without tabs.
    int face{-1};
    PanelLayout layout{};
    std::vector<PanelRow> rows;
    // App's own layout and rows, which the scene points at rather than
    // copying a long list every frame: both owned by App and changed only on
    // the window thread, which is also the thread that draws. When set they
    // stand for `layout` and `rows`.
    const PanelLayout* sharedLayout{};
    const std::vector<PanelRow>* sharedRows{};
    const PanelLayout& shownLayout() const { return sharedLayout ? *sharedLayout : layout; }
    const std::vector<PanelRow>& shownRows() const { return sharedRows ? *sharedRows : rows; }
    // The settings window's tabs' captions and the chosen one, which heads
    // the rows; empty for the sheet, whose tabs are its faces (`face`).
    std::vector<std::wstring> tabs;
    int tab{-1};
    // Heads the rows in place of a tab's caption while no tab is chosen:
    // the settings window's search results. Empty for none.
    std::wstring heading;
    // The search box over the tabs, where the layout has one
    // (PanelLayout::search): what it holds, its caret and its placeholder.
    PanelTextField search;
    // A row lit over its own face, fading as `flash` goes from 1 to 0: the
    // setting a search result led to. -1 for none.
    int flashRow{-1};
    float flash{};
    // The ring round what the keyboard is on, the settings window's alone:
    // empty for none (panelRingRound).
    PanelRing ring;
    // One icon a tab, beside its caption (settingsTabGlyph), drawn where the
    // icon face is installed; empty for none.
    std::wstring tabGlyphs;
    // The pictures the Tiles rows name, owned by App and filled on the
    // window thread, which is also the thread that draws.
    const ThumbnailCache* thumbnails{};
    PanelHitKind hotKind{PanelHitKind::None};
    int hotRow{-1};
    int hotPart{-1};
    PanelHitKind pressedKind{PanelHitKind::None};
    int pressedRow{-1};
    int pressedPart{-1};
    int dragRow{-1};
    // The band of an Equalizer row being dragged.
    int dragPart{-1};
    bool scrollbarHot{};
    bool scrollbarDragging{};
    // The docked sheet's pole under the pointer or being dragged: drawn
    // lighter, as a grip (App::sheetEdgeAt).
    bool edgeHot{};
    // The videos being played, where the list shows them, marked across the
    // scrollbar: sorted by `y`, those of one row side by side.
    std::vector<PanelScrollMark> scrollMarks;
};

// A submenu that is open, beside the line `from` of the card before it.
// Its items are that line's children.
struct OverlayPanelSubmenuScene {
    int from{-1};
    PanelMenuLayout layout{};
    int highlighted{-1};
    int pressed{-1};
    float alpha{};
};

// The menu that is open (PanelMenu.hpp), the sheet's or one over the
// picture; no items when none is.
struct OverlayPanelMenuScene {
    std::string embyCover;
    std::vector<PanelMenuItem> items;
    PanelMenuLayout layout{};
    // What it hangs from and is kept inside, and how, for a fixture that
    // measures its text again.
    OverlayRect anchor{};
    OverlayRect bounds{};
    PanelMenuPlacement placement{PanelMenuPlacement::Below};
    PanelMenuMetrics metrics{};
    // Under the pointer or the keyboard, and pressed.
    int highlighted{-1};
    int pressed{-1};
    // Fading in -- with the sheet's own alpha, for its drop-down -- and the
    // distance it still has to slide to its place, in pixels.
    float alpha{};
    float offset{};
    // Outermost first.
    std::vector<OverlayPanelSubmenuScene> submenus;
    // The place of the video it is about (0 for V1), whose colour its
    // ticks, switches and chosen segments are lit in; -1 for none.
    int position{-1};
    // The video whose sheet it hangs in, whose colours its card wears
    // (OverlayPanelScene::position); -1 over the picture.
    int surface{-1};
};

// One video's row of the sync panel.
struct OverlaySyncPanelRowScene {
    // Its place on the screen, 0 for V1: its tag and lit marks are in that
    // place's colour.
    int position{};
    std::wstring label;
    // Its offset as read, and whether it has one: then it is lit.
    std::wstring name, time, track, subtitles, rate, view;
    bool selected{}, paused{}, heard{}, solo{};
    float volume{};
    std::wstring offset;
    bool offsetSet{};
    // Its repeat flag, and whether the flag acts where it is: dimmed if not.
    bool repeat{};
    bool repeatInForce{};
};

// The sync panel that is open; an invisible card when none is.
struct OverlaySyncPanelScene {
    SyncPanelLayout layout{};
    // Fading in, and the distance it still has to rise to its place.
    float alpha{};
    float offset{};
    // The seek bars' mode chosen, by SeekMode, and what it means.
    int mode{};
    std::wstring hint;
    std::array<OverlaySyncPanelRowScene, kMaxPanes> rows{};
    bool resetEnabled{};
    // The key that sets every offset to zero, as the viewer has it.
    std::wstring resetKey;
    std::wstring footHint;
    SyncPanelHit hot{};
    SyncPanelHit pressed{};
};

// What the bar shows of the video at a place on the screen: a lane of its own
// on the rail, and on its key whether it is heard and whether it is the one
// Emby, the list and the keys act on.
struct OverlayBarVideo {
    bool lane{};
    bool heard{};
    bool targeted{};
};

struct OverlayScene {
    float width{};
    float height{};
    float scale{1.0F};
    bool anyLoaded{};

    TransportBarLayout bar{};
    float barAlpha{};
    PaneArray<OverlayBarVideo> barVideos{};
    // The place of the video the library and the sets are opened for, in
    // whose colour their keys are; -1 with nothing loaded.
    int targetPosition{-1};
    // Whether the sheet shows the video sets now, or any other of its faces:
    // the sets' key is lit, or the library's.
    bool libraryOpen{};
    std::wstring track, subtitleName, speed, view;
    bool multiple{}, controlsOpen{};
    bool setsOpen{};
    bool playing{};
    bool muted{};
    bool fullscreen{};
    bool seekable{};
    float volume01{1.0F};
    bool volumeOpen{};
    bool volumeDragging{};
    float seek01{};
    // The place of the video the rail is the timeline of, whose colour it
    // is filled in; -1 while it is all of them.
    int seekPosition{-1};
    // While the rail is the timeline of several videos: where each ends on
    // it, by its place on the screen, as a share of the rail; negative for
    // none marked (no video there, or one that ends with the rail).
    PaneArray<float> seekEnds{-1.0F, -1.0F, -1.0F, -1.0F, -1.0F};
    // While it is one video's own: where that video's chapters begin.
    std::vector<float> seekMarks;
    // The A-B loop that runs on the rail's time -- the shared time's, or
    // the one video's own -- and which of its points is under the pointer
    // or dragged: 0 for A, 1 for B, -1 for neither.
    RailLoop seekLoop{};
    int seekLoopHot{-1};
    // The mode chosen for several videos' seek bars, which the mode's key
    // names: Linked, or Independent.
    bool syncLinked{};
    // The video sets' key: lit while a set plays, and Previous and Next go
    // from set to set.
    bool videoSetPlaying{};
    // The place of the video shown alone, whose button on the bar is lit;
    // -1 while every video shows, and All videos is lit.
    int soloPosition{-1};
    bool seekHot{};
    bool seekDragging{};
    // Pointer x over the rail for the block saying the time; negative when absent.
    float seekHoverX{-1.0F};
    std::wstring seekHoverText;
    std::wstring timeText;
    // The bar's rail along the window's bottom edge while the bar is hidden.
    OverlayProgressLine progressLine;
    // On the bar over the rail: the block the time there is written in, and
    // in it a picture for each video a seek there shows; those with no
    // rectangle are not shown.
    BarRailBlock seekBlock{};
    PaneArray<OverlaySeekPreview> seekPreviews{};
    int hotBarItem{-1};
    int pressedBarItem{-1};

    // The window caption: empty in fullscreen. It shows with the bar and
    // with the sheet, whichever is further in.
    CaptionLayout caption{};
    float captionAlpha{};
    std::wstring captionTitle;
    bool maximized{};
    int hotCaptionItem{-1};
    int pressedCaptionItem{-1};

    PaneArray<OverlayPaneScene> panes{};
    // Accent border only means something when there is more than one pane.
    int activePaneCount{};
    // Subtitles: their size as a share of the default, how far the bottom
    // lines stand above a pane's bottom edge in pane heights, whether a
    // dark box is drawn behind them, and whether the bar's button is lit as
    // on or greyed as off.
    float subtitleSize{1.0F};
    float subtitlePosition{};
    bool subtitleBackground{};
    bool subtitlesOn{};
    // The language the lines are most likely in, as DirectWrite names it
    // ("zh-Hans", "ja-JP"), empty for none: Chinese, Japanese and Korean
    // share their characters but not the shapes they are drawn in, and the
    // font that stands in for Segoe UI is chosen by this.
    std::wstring subtitleLocale;

    std::wstring notice;
    float noticeAlpha{};
    // A level drawn in the notice after its text, 0 to 1, as the volume's;
    // below 0 for none.
    float noticeLevel{-1.0F};

    std::wstring tooltip;
    OverlayRect tooltipAnchor{};

    bool showEmptyHint{};
    // The hint's line of keys, as the viewer has them.
    std::wstring emptyFileKey, emptyEmbyKey;
    int hotEmptyTab{-1};
    int pressedEmptyTab{-1};
    // Where the hint's lines and its Open file and Open Emby buttons stand,
    // how far the buttons show (they fade under the sheet) and their
    // pointer states.
    EmptyHintLayout emptyHint{};
    float emptyButtonsAlpha{};
    bool emptyOpenHot{};
    bool emptyOpenPressed{};
    bool emptyEmbyHot{};
    bool emptyEmbyPressed{};

    OverlayPanelScene panel;
    OverlayPanelMenuScene panelMenu;
    OverlaySyncPanelScene syncPanel;
};

// The window that asks to confirm deleting from the Emby server: what it
// says and where (DeleteDialog.hpp), owned by App, and the pointer's state.
struct OverlayDeleteDialogScene {
    float width{};
    float height{};
    float scale{1.0F};
    const DeleteDialogContent* content{};
    const DeleteDialogLayout* layout{};
    DeleteDialogHit hot{DeleteDialogHit::None};
    DeleteDialogHit pressed{DeleteDialogHit::None};
    bool thumbDragging{};
};

// Those from DeckTime on are the bar's and the videos' blocks', in their own
// face (Overlay.cpp: kDeckFaces).
enum class OverlayTextStyle {
    Body, BodyBold, Small, Title, Icon, MediaTitle, MediaTitleCompact, CaptionIcon,
    ListName, ListNameBold, TileName,
    DeckTime, DeckLength, DeckNumber, DeckNumberHeard, DeckAll, DeckWord, DeckNote, DeckTab,
    DeckPaneTime, DeckPaneLength, DeckPaneNumber, DeckPaneNumberHeard,
    DeckEntry, DeckEntrySeen, DeckEntryNumber, DeckTile, DeckTileSeen, DeckKey, DeckShelf, DeckSection,
    DeckSectionOther, DeckHeading, DeckRating, DeckOriginal,
    DeckTitle32, DeckTitle40, DeckTitle56, DeckTitle72, DeckTitle96, DeckTitle120,
};
inline constexpr std::size_t kDeckStyleCount = 30;

class Overlay {
public:
    Overlay() = default;
    ~Overlay() = default;
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    // Builds the Direct2D device on the renderer's D3D11 device. Call again
    // after the renderer recovers from a lost device.
    bool initialize(ID3D11Device* device);
    void release();
    // Lets go of everything made on the D3D device, the Direct2D device
    // first, before the renderer rebuilds it; text is still measured until
    // initialize runs again on the new one.
    void releaseDeviceResources();
    bool ready() const { return context_ != nullptr; }
    // True when an icon face is installed; otherwise buttons show words.
    bool hasIconFont() const { return !iconFamily_.empty(); }

    // Width in pixels of `text` at this scale, for laying out pills.
    float measureText(const std::wstring& text, OverlayTextStyle style, float scale);

    // The same of the words over the bar's rail (OverlayScene::seekHoverText):
    // the time, and smaller what is said after it.
    float measureRailWords(const std::wstring& words, float scale);

    // Measure wrapped detail text before settingsPanelLayout. rowWidth is
    // the sheet's inner width in pixels (after its two padding margins).
    // Without a ready renderer, the pure layout keeps its safe fallback.
    void measureMediaDetail(PanelRow& row, float rowWidth, float scale);

    // Opt-in wrapped notes use the same layout for measurement and paint.
    void measureWrappedNote(PanelRow& row, float rowWidth, float scale);

    // A row's description wrapped `textWidth` wide, as it is painted
    // (panelDescriptionTextWidth gives the width); left to its estimate where
    // no font is ready.
    void measureDescription(PanelRow& row, float textWidth, float scale);

    // A Choice or Buttons row's caption, label and value widths, in the
    // styles a compact row is drawn in, for panelCompactRow; left to its
    // estimate where no font is ready.
    void measureCaptions(PanelRow& row, float scale);

    // A drop-down's text widths by item, in the styles it is drawn in, for
    // panelMenuLayout; 0 where no font is ready.
    void measurePanelMenu(const std::vector<PanelMenuItem>& items, float scale,
                          std::vector<float>& labelWidths, std::vector<float>& shortcutWidths);

    // The window confirming a deletion, `width` pixels wide: its text in
    // the styles it is drawn in, for deleteDialogLayout; left at 0 where no
    // font is ready.
    void measureDeleteDialog(const DeleteDialogContent& content, float width, float scale,
                             DeleteDialogMeasures& measures);

    // Paints the scene onto the swap chain's current back buffer. Called by
    // the renderer inside its device lock, between the last pane and Present.
    // With transparentLayer the surface is not the back buffer but an empty
    // BGRA layer the renderer composites itself (its 10-bit PQ output mode):
    // it is cleared first and drawn with premultiplied alpha.
    void draw(IDXGISurface* surface, const OverlayScene& scene, bool transparentLayer = false);
    // Paints the settings window: the scene's sheet over the whole of a
    // surface of its own, cleared to the shared ground first, and the
    // tooltip over it; nothing else of the scene. Called with the device
    // lock held, as draw is.
    void drawSheetWindow(IDXGISurface* surface, const OverlayScene& scene);
    // Paints a drop-down's list in a window of its own: the scene's menu,
    // its card the whole surface -- the window's corners, frame and shadow
    // are Windows' -- with a hairline round it where Windows draws no frame
    // (`border`). Called with the device lock held, as draw is.
    void drawMenuWindow(IDXGISurface* surface, const OverlayScene& scene, bool border);
    // Paints the window confirming a deletion over the whole of a surface
    // of its own, on the shared ground, as the settings window. Called with
    // the device lock held, as draw is.
    void drawDeleteDialog(IDXGISurface* surface, const OverlayDeleteDialogScene& scene);

private:
    // Points the context at `surface` and begins drawing; false when the
    // surface cannot be drawn on. endFrame finishes what beginFrame began.
    bool beginFrame(IDXGISurface* surface, bool transparentLayer);
    void endFrame();
    struct Formats {
        float scale{};
        Microsoft::WRL::ComPtr<IDWriteTextFormat> body;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> bodyBold;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> smallText;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> title;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> icon;
        // The window buttons' glyphs, at Windows' own 10 px.
        Microsoft::WRL::ComPtr<IDWriteTextFormat> captionIcon;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> mediaTitle;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> mediaTitleCompact;
        // The bar's, from OverlayTextStyle::DeckTime on.
        std::array<Microsoft::WRL::ComPtr<IDWriteTextFormat>, kDeckStyleCount> deck;
    };
    bool ensureFormats(float scale);
    IDWriteTextFormat* format(OverlayTextStyle style) const;
    void text(const std::wstring& value, OverlayTextStyle style, const OverlayRect& box,
              D2D1_COLOR_F color, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_CENTER,
              bool clip = false, bool wrap = false);
    // The layout `text` draws `value` with in a box of that size, or with
    // `media` the wrapped one an information page and a wrapped note are
    // measured and drawn with, at that line height; from textLayouts_,
    // made on first use. Null for empty text or an empty box.
    IDWriteTextLayout* textLayout(const std::wstring& value, OverlayTextStyle style, float width, float height,
                                  DWRITE_TEXT_ALIGNMENT align, bool wrap, bool media, float lineHeight);
    IDWriteTextLayout* mediaTextLayout(const std::wstring& value, OverlayTextStyle style, float width,
                                       float height, float lineHeight);
    void deckRuns(IDWriteTextLayout* layout, OverlayTextStyle style, const std::wstring& value) const;
    void trimTextCaches();
    void clearTextCaches();
    void mediaText(const std::wstring& value, OverlayTextStyle style, const OverlayRect& box,
                   float lineHeight, D2D1_COLOR_F color);
    // On, it is lit in the accent, or in the colour of the video at place
    // `video` (0 for V1) when it is about one.
    // Greyed, it is drawn at `strength` of its colours.
    void toggleSwitch(const OverlayRect& box, bool on, bool hot, float alpha, float scale, int video = -1,
                      float strength = 1.0F);
    // A one-line box: its label, the search's magnifier, the text (dots for
    // a password) or its grey placeholder, an input method's composition,
    // the selection, the caret and the clear button, all placed by
    // panelTextFieldTextBox. `onCard`: it stands on a card.
    void drawTextField(const PanelRow& row, const PanelRowGeometry& geometry, bool hot, bool clearHot,
                       bool clearPressed, float alpha, float scale, bool onCard = false);
    void glyph(wchar_t code, const wchar_t* fallback, const OverlayRect& box, D2D1_COLOR_F color);
    void fillRound(const OverlayRect& box, float radius, D2D1_COLOR_F color);
    void strokeRound(const OverlayRect& box, float radius, D2D1_COLOR_F color, float width);
    // `toggled` lights a switch that is on in the accent, or in the colour
    // of the video at place `video` when it is one of its; `dimmed` greys
    // the glyph of one that is off; one that does nothing now is drawn at
    // `strength` of its colours.
    void button(const OverlayRect& box, wchar_t code, const wchar_t* fallback,
                bool hot, bool pressed, bool toggled, float alpha, float scale, bool dimmed = false,
                int video = -1, float strength = 1.0F);
    // What is behind a button's glyph or words: lit, pressed, under the pointer.
    void buttonGround(const OverlayRect& box, bool hot, bool pressed, bool toggled, float alpha, float scale,
                      int video);
    // The faces every surface draws its controls with, so the bar, the
    // menus, the sync panel, the sheet and the settings window are one
    // app's (Overlay.cpp has the palette they take their colours from).
    // A button with a face at rest, a little lighter under the pointer and
    // pressed; `edged` outlines it where it stands over a picture.
    void quietButton(const OverlayRect& box, bool hot, bool pressed, float alpha, float scale, bool edged = false);
    // A form's own button, the one its Enter presses: in the accent, or in
    // the colour of the video at place `video` it acts for.
    void primaryButton(const OverlayRect& box, bool hot, bool pressed, float alpha, float scale, int video = -1);
    // A button that destroys something: in a close button's red.
    void dangerButton(const OverlayRect& box, bool hot, bool pressed, float alpha, float scale);
    // What is chosen -- a segment, a filter that is on, a key being set --
    // in the video's colour (the accent for none); its words in its ink.
    void chosenFace(const OverlayRect& box, bool hot, float alpha, float scale, int video = -1, bool pressed = false);
    // A line or a segment not chosen: bare at rest, lit under the pointer
    // and while pressed. A list's lines, a menu's, the tabs.
    void litFace(const OverlayRect& box, bool hot, bool pressed, float alpha, float scale);
    // A line, value or key of a quick menu: chosen, it is brighter than
    // under the pointer alone.
    void popupFace(const OverlayRect& box, bool chosen, bool hot, bool pressed, float alpha, float scale);
    // `value` as much of it as `room` holds, its end kept (paneNameCut).
    std::wstring textCut(const std::wstring& value, OverlayTextStyle style, float room, float scale, bool keepEnd);
    // The track a line of segments is cut from.
    void segmentTrack(const OverlayRect& box, float alpha, float scale);
    // A box something is chosen or typed in -- a drop-down's, a spin box's,
    // a text box -- ringed in the video's colour while it is `active`: open,
    // or being typed into.
    void fieldBox(const OverlayRect& box, bool hot, bool active, float alpha, float scale, int video = -1);
    // A key in a dim cap, as a menu shows a line's key; brighter where the line or
    // the button it is on is `lit` under the pointer.
    void keyCap(const OverlayRect& box, const std::wstring& key, float alpha, float scale, bool lit = false);
    // A card in the page, as the settings window's rows stand on: a raised
    // card's ground and edge, `radius` round, with no shadow.
    void flatCard(const OverlayRect& box, float radius, float alpha, float scale);
    // What the keyboard is on in the settings window: a ring in the words'
    // colour with a dark line inside it, which no other mark has. What is
    // chosen, open or being typed into is in the accent, nearly that colour,
    // and may have the ring round it: the line keeps the two apart.
    void focusRing(const PanelRing& ring, float alpha, float scale);
    // What is being played, or the tab being shown: tinted in the video's
    // colour, or on a lighter ground (`solid`), with a bar at its left.
    void currentMark(const OverlayRect& box, int video, float alpha, float scale, bool solid = false);
    // A video's tag, "V1": a pill in its colour, its place in its ink. A note
    // about one video starts with it, as does a row's label (PanelRow::
    // videoTag) and the list's item being played.
    // On a greyed row at its `strength`.
    void videoTag(const OverlayRect& box, int video, float alpha, float strength = 1.0F);
    // A row's label in its box: the video's tag first, if it has one; then
    // its words in `color`, and what it says in brackets after two spaces --
    // a key, "(Alt+H)", or a word on it -- dim after them.
    void rowLabel(const PanelRow& row, const OverlayRect& box, D2D1_COLOR_F color, float alpha, float scale);
    // A window's caption button: square, edge to edge, Close turning red.
    void captionButton(const OverlayRect& box, wchar_t code, const wchar_t* fallback, bool close, bool hot,
                       bool pressed, float alpha);
    // A scrolled list's thumb, `right` its right edge: thin, wider while it
    // is under the pointer or dragged.
    void scrollThumb(float right, float y, float height, bool active, float alpha, float scale);
    // Filled to the playhead in the accent, or in the video's colour.
    void rail(const OverlayRect& band, float inset, float thickness, float position01,
              float buffered01, bool showThumb, float thumbRadius, float alpha, int video = -1);
    // Subtitle text at the bottom of a pane or at its top, sized to the
    // pane, outlined in black so it reads over any picture, on a dark box
    // where `background` asks for one. `margin` is the distance from that
    // edge in pixels.
    void drawSubtitle(const OverlayRect& cell, const std::wstring& value, float scale, bool top,
                      float size, float margin, bool background);
    // A pane's libass picture, pixel for pixel, clipped to the pane.
    void drawSubtitleImage(std::size_t pane, const OverlayPaneScene& scene, const OverlayRect& cell);
    // The Direct2D bitmap of a cached picture, decoded on first use and
    // scaled down to the width its key names; null while the bytes are not
    // there yet, failed to decode or are too large to (refused from the
    // size in their header), or this frame's decode budget is spent.
    ID2D1Bitmap* bitmapFor(const std::string& key, const ThumbnailCache& cache);
    void trimBitmaps();
    // A browser's: its page's heading, a toolbar's tile, an entry of its list
    // and a tile of its pictures, the ground of either's words, and their Add.
    void pageHeading(const PanelRow& row, const OverlayRect& box, const PanelRow* keys, const OverlayRect& back, bool hot,
                     bool pressed, float alpha, float scale);
    void toolbarTile(const OverlayRect& box, const std::wstring& caption, const std::wstring& lead, bool on, bool hot,
                     bool pressed, float alpha, float strength, float scale);
    void drawEntry(const PanelRow& row, const OverlayRect& box, bool hot, bool pressed, bool addHot, bool addPressed,
                   float fade, float strength, float scale, std::uint32_t now);
    void drawTile(const PanelRow& row, std::size_t part, const OverlayRect& box, const OverlayRect& add, bool hot,
                  bool pressed, bool addHot, bool addPressed, float fade, float strength, float scale,
                  const ThumbnailCache* cache, std::uint32_t tileTimeMs);
    void drawTileTitle(const std::wstring& title, OverlayTextStyle style, const OverlayRect& box,
                       D2D1_COLOR_F color, float scale, std::uint32_t now);
    void entryGround(const OverlayRect& box, int playing, float progress, bool hot, bool pressed, float alpha, float scale);
    void addKey(const OverlayRect& box, int playing, bool hot, bool pressed, float alpha, float scale, bool close = false);
    void drawEqualizer(const PanelRow& row, const PanelRowGeometry& geometry, int hotPart, int dragPart,
                       float alpha, float scale);
    // The picture `key` over all of `box`, what does not go in it cut: of its
    // height, `top` of the cut from the top, 0 to 1.
    void coverPicture(const std::string& key, const OverlayRect& box, float top, float alpha, const ThumbnailCache* cache);
    void drawMediaDetail(const PanelRow& row, const PanelRowGeometry& geometry,
                         int hotPart, int pressedPart, float alpha, float scale,
                         const ThumbnailCache* cache);
    void drawTitlePage(const PanelRow& row, const PanelMediaDetailGeometry& geometry, int hotPart, int pressedPart,
                       float alpha, float scale, const ThumbnailCache* cache);
    void playBlock(const PanelMediaDetail& detail, const std::wstring& caption, const OverlayRect& box, bool hot,
                   bool pressed, float alpha, float scale);

    // The dark gradient the caption stands on, from
    // `clear` (transparent) to `dark`.
    void fillScrim(const OverlayRect& band, float clear, float dark, float alpha);
    void drawPanes(const OverlayScene& scene);
    void drawProgressLines(const OverlayScene& scene);
    void progressLine(const OverlayProgressLine& line, float scale);
    // Its picture as a bitmap; null while it is still being decoded.
    ID2D1Bitmap* seekPreviewBitmap(const OverlaySeekPreview& preview);
    void drawBar(const OverlayScene& scene);
    // The bar's keys, its rail with a lane for each video, and over the rail
    // the block with the time and the pictures there: drawn solid, the bar
    // fading as one.
    void drawBarKeys(const OverlayScene& scene);
    void drawBarRail(const OverlayScene& scene);
    void drawBarRailBlock(const OverlayScene& scene);
    // The volume standing on its speaker, where the bar has no room for it
    // among the keys.
    void drawBarVolume(const OverlayScene& scene, float alpha);
    // Words in the bar's face: their capitals' middle on the box's, or
    // standing on `baseline` where it is not negative.
    void deckText(const std::wstring& value, OverlayTextStyle style, const OverlayRect& box, D2D1_COLOR_F color,
                  float scale, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_CENTER, float baseline = -1.0F);
    float deckBaseline(OverlayTextStyle style, const OverlayRect& box, float scale) const;
    // A sign `size` pixels across in the middle of `box`.
    void deckIcon(DeckIcon icon, const OverlayRect& box, float size, D2D1_COLOR_F color);
    ID2D1PathGeometry1* deckIconGeometry(DeckIcon icon, std::size_t part);
    enum class BlockCorners { All, Upper };
    // From here to PopLayer only what is in `bounds` shows, faded to `alpha`
    // as one, its upper corners -- or all four -- `radius` round.
    void pushBlock(const OverlayRect& bounds, float radius, BlockCorners corners, float alpha);
    // On a rail that is a block: the letters of a loop's two points, the
    // `hot` one (0 or 1) lit, and a line where the pointer would seek to.
    void railTabs(const OverlayRect& rail, const RailLoop& loop, int hot, float scale);
    void railPointer(const OverlayRect& rail, float x, float scale);
    // The block over a rail: `words` along its bottom and over them the
    // pictures there. `free`: it stands on nothing.
    void railBlock(const OverlayRect& block, const OverlayRect& words, const OverlaySeekPreview* previews,
                   std::size_t count, const std::wstring& says, int video, bool free, float alpha, float scale);
    // A volume standing on its speaker, filled from the bottom; the number
    // on it for the video at place `video`, none for all of them.
    void standingVolume(const OverlayRect& box, float level01, D2D1_COLOR_F around, D2D1_COLOR_F track,
                        D2D1_COLOR_F fill, D2D1_COLOR_F edge, int video, float alpha, float scale);
    // The caption's scrim lies under the sheet; its title and buttons over it.
    void drawCaptionBand(const OverlayScene& scene);
    void drawCaption(const OverlayScene& scene);
    void drawNotice(const OverlayScene& scene);
    void drawTooltip(const OverlayScene& scene);
    void drawEmptyHint(const OverlayScene& scene);
    void drawPanel(const OverlayScene& scene);
    void drawSheetTool(const PanelRow& row, const PanelRowGeometry& geometry, int hot, int pressed, float alpha, float scale);
    void drawSheetFrame(const OverlayPanelScene& panel, float alpha, float scale);
    void drawPanelMenu(const OverlayScene& scene);
    void drawEmbyDestination(const OverlayScene& scene);
    // One card of it: `opened` is the line whose submenu is open. Not
    // `raised`, the card is a window's whole surface, already its colour.
    // `popup`: one of the bar's and Controls' quick menus or its submenu.
    void drawPanelMenuCard(const std::vector<PanelMenuItem>& items, const PanelMenuLayout& layout, int highlighted,
                           int pressed, int opened, float alpha, float offset, float scale, int video,
                           bool raised = true, bool popup = false);
    // The shadow under a raised card, softer away from it.
    void cardShadow(const OverlayRect& card, float radius, float alpha, float scale);
    // A menu's raised card, softly shadowed: the sync panel's too.
    void raisedCard(const OverlayRect& card, float alpha, float scale);
    void embyLogo(const OverlayRect& box, float alpha);
    void drawSyncPanel(const OverlayScene& scene);

    Microsoft::WRL::ComPtr<ID2D1Factory1> factory_;
    Microsoft::WRL::ComPtr<ID2D1Device> device_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> scrim_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    std::wstring iconFamily_;
    // The bar's face, and how tall its capitals are, as a share of its size.
    std::wstring deckFamily_;
    float deckCapitals_{0.7F};
    // Its digits all of one width.
    Microsoft::WRL::ComPtr<IDWriteTypography> deckDigits_;
    std::array<std::array<Microsoft::WRL::ComPtr<ID2D1PathGeometry1>, 2>, kDeckIconCount> deckIcons_{};
    Formats formats_;
    // Subtitle formats by pixel size; a pane's size changes rarely. All are
    // of one locale and go when it changes.
    std::map<int, Microsoft::WRL::ComPtr<IDWriteTextFormat>> subtitleFormats_;
    std::wstring subtitleLocale_;
    // DirectWrite layouts and widths, made once and used again while the
    // text, its style and its box's size stay the same: a frame draws a few
    // hundred strings, nearly all as they were the frame before. Where the
    // box lies is no part of a layout, so a scroll finds them too. Kept
    // while used; one unused for a while goes (trimTextCaches), and all go
    // with the formats -- a new scale -- and with the factory.
    struct TextLayoutKey {
        std::wstring text;
        OverlayTextStyle style{};
        float width{};
        float height{};
        DWRITE_TEXT_ALIGNMENT align{};
        bool wrap{};
        bool media{};
        float lineHeight{};
        bool operator==(const TextLayoutKey&) const = default;
    };
    struct TextLayoutKeyHash {
        std::size_t operator()(const TextLayoutKey& key) const noexcept;
    };
    struct CachedTextLayout {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        std::uint64_t used{};
    };
    struct TextWidthKey {
        std::wstring text;
        OverlayTextStyle style{};
        bool operator==(const TextWidthKey&) const = default;
    };
    struct TextWidthKeyHash {
        std::size_t operator()(const TextWidthKey& key) const noexcept;
    };
    struct CachedTextWidth {
        float width{};
        std::uint32_t scrollStartMs{};
        std::uint64_t used{};
        std::uint64_t scrollFrame{};
    };
    CachedTextWidth* cachedTextWidth(const std::wstring& value, OverlayTextStyle style, float scale);
    std::unordered_map<TextLayoutKey, CachedTextLayout, TextLayoutKeyHash> textLayouts_;
    std::unordered_map<TextWidthKey, CachedTextWidth, TextWidthKeyHash> textWidths_;
    // Each pane's libass picture as bitmaps, one a piece, made again only
    // when libass hands over a new picture; refilled in place where a piece
    // keeps its size.
    struct SubtitlePieceSurface {
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
        int width{};
        int height{};
    };
    struct SubtitleSurface {
        std::shared_ptr<const SubtitleBitmap> source;
        std::vector<SubtitlePieceSurface> pieces;
    };
    PaneArray<SubtitleSurface> subtitleSurfaces_{};
    // Each pane's seek preview as a bitmap, made again when its picture is
    // another.
    struct SeekPreviewSurface {
        std::shared_ptr<const SeekThumbnail> source;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    };
    PaneArray<SeekPreviewSurface> seekPreviewSurfaces_{};
    // Decoded browser pictures by cache key; an entry with no bitmap
    // remembers bytes that would not decode. After every frame, shown sheet
    // or not, the least recently drawn go while they are past
    // kBitmapBudget bytes of pixels (or kBitmapsLimit entries) -- never one
    // this frame drew -- so a closed sheet keeps one screenful for its next
    // reveal and no more.
    static constexpr std::size_t kBitmapBudget = 96u * 1024u * 1024u;
    struct CachedBitmap {
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
        std::uint64_t used{};
        std::size_t bytes{};
    };
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic_;
    std::unordered_map<std::string, CachedBitmap> bitmaps_;
    std::uint64_t frame_{};
    int decodesThisFrame_{};
};

}  // namespace quaddeck
