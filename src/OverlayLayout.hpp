#pragma once

// Geometry of the drawn user interface: the transport bar along the bottom
// of the window and the chrome each video pane wears (the strip along its
// bottom: its seek rail, its tag and its buttons). Pure functions on floats
// keep the layout independent of a window, a device or a font. Everything is
// in pixels; every 96-DPI metric is multiplied by `scale` here, once.
//
// Overlay.cpp draws these rectangles and App hit-tests them. Neither has
// any other geometry of its own.

#include "Core.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>

namespace quaddeck {

struct OverlayRect {
    float x{};
    float y{};
    float width{};
    float height{};
    bool visible() const { return width > 0.0F && height > 0.0F; }
    float right() const { return x + width; }
    float bottom() const { return y + height; }
    bool contains(float px, float py) const {
        return visible() && px >= x && py >= y && px < right() && py < bottom();
    }
};

inline OverlayRect overlayRect(const RectF& rect) {
    return {rect.x, rect.y, rect.width, rect.height};
}

// ---------------------------------------------------------------------------
// Transport bar

// In the order they sit on the bar, the clock and the rail above the keys.
// Previous and Next are there with one video loaded: they step through its
// folder or its Emby list, and Subtitles is that video's switch; among
// several each has its own on its strip. While a video set plays, Previous
// and Next are there whatever is loaded, and step to the set before or after
// it. The videos' buttons are there only with several: SoloV1 to SoloV5 show
// one alone, a button for each video loaded, so one alone gives way to
// another without the grid between, and All videos shows every one. So are
// Mode, which turns the seek bars Linked and Independent, Sync, which opens
// the sync panel (each video's offset and repeat, and the mode with what it
// means), and Layout, the arrangement menu. Sets opens the video sets in the
// sheet, Library the folder's list or Emby, as F6 does. There is no menu
// button: a right-click opens the menu anywhere on the picture. Nor is there
// a settings button: F5 and the menu open the settings window.
enum class BarItem {
    Play,
    Previous,
    Next,
    Stop,
    SoloV1,
    SoloV2,
    SoloV3,
    SoloV4,
    SoloV5,
    AllVideos,
    Mode,
    Sync,
    Audio,
    Volume,
    Subtitles,
    Layout,
    Sets,
    Library,
    Fullscreen,
    Emby, Target, Solo, Track, Rate, View, More,
    Time,
    Seek,
};
inline constexpr std::size_t kBarItemCount = static_cast<std::size_t>(BarItem::Seek) + 1;

// The button that shows the video at a place on the screen alone (0 for
// V1), and back: the place a button shows alone, or -1 for any other.
inline BarItem soloBarItem(std::size_t position) {
    return static_cast<BarItem>(static_cast<std::size_t>(BarItem::SoloV1) + std::min(position, kMaxPanes - 1));
}

inline int barItemSoloPosition(BarItem item) {
    const int index = static_cast<int>(item) - static_cast<int>(BarItem::SoloV1);
    return index >= 0 && index < static_cast<int>(kMaxPanes) ? index : -1;
}

struct TransportBarLayout {
    // All of it: what a press between its keys is taken by, and what the
    // pointer inside keeps the bar open for. Along the window's bottom edge,
    // or, as a `capsule`, a block of its own over the pictures.
    OverlayRect row;
    // The keys' row in it.
    OverlayRect keys;
    std::array<OverlayRect, kBarItemCount> items{};
    // Among several videos with no shared timeline: the keys alone, as one
    // block standing clear of the videos' own strips.
    bool capsule{};
    // Too narrow for the volume's block among the keys: it stands up on the
    // speaker while the pointer is on either, and is dragged up and down.
    bool volumeUpright{};
    const OverlayRect& operator[](BarItem item) const {
        return items[static_cast<std::size_t>(item)];
    }
};

// 96-DPI metrics of the bar.
struct BarMetrics {
    float keyRow{42.0F};
    float railRow{16.0F};
    // Between two parts that touch, and along the bar's top edge.
    float seam{2.0F};
    // What sets two groups of keys apart, a seam at either side of it.
    float spacer{14.0F};
    // The time with the length after it, and the time alone.
    float clock{234.0F};
    float clockShort{164.0F};
    // The clock leaves a rail shorter than this, then play's place beside it.
    float railPreferred{160.0F};
    // The volume standing on its speaker.
    float volumeHeight{120.0F};
    // The block: its bottom's height over the client's, 6 clear of a pane's
    // strip (PaneChromeMetrics: row 44, railOpen 22), and how near the sides
    // it comes.
    float capsuleLift{72.0F};
    float side{16.0F};
};

namespace detail {

// How wide a key is, and where the row is short of room -- the block always
// -- how wide it is then: Mode its sign alone, the volume a shorter block.
inline float barKeyWidth(BarItem item, bool compact, bool severalVideos) {
    switch (item) {
    case BarItem::Play: return compact ? 68.0F : 96.0F;
    case BarItem::SoloV1:
    case BarItem::SoloV2:
    case BarItem::SoloV3:
    case BarItem::SoloV4:
    case BarItem::SoloV5: return compact ? 52.0F : 62.0F;
    case BarItem::AllVideos: return 66.0F;
    case BarItem::Mode: return compact ? 48.0F : 144.0F;
    case BarItem::Volume: return compact ? 88.0F : severalVideos ? 138.0F : 200.0F;
    case BarItem::Sets: return 52.0F;
    case BarItem::Library: return 58.0F;
    case BarItem::Fullscreen: return compact ? 48.0F : 56.0F;
    default: return compact ? 48.0F : 52.0F;
    }
}

// Which keys stand together: play and the steps; stop; the videos'; how they
// are timed; the sound; the views.
inline int barKeyGroup(BarItem item) {
    if (item <= BarItem::Next) return 0;
    if (item == BarItem::Stop) return 1;
    if (item <= BarItem::AllVideos) return 2;
    if (item <= BarItem::Sync) return 3;
    if (item <= BarItem::Volume) return 4;
    return 5;
}

}  // namespace detail

// A moving pointer wakes the bar from the bottom edge, but where a video's
// own rail lies there; the block also where it stands, `margin` around it included, so it is found where it is seen.
// Hidden or not, its layout is there to be looked up.
inline bool capsuleRevealWanted(const TransportBarLayout& bar, float px, float py, float margin) {
    if (!bar.capsule || !bar.row.visible()) return false;
    margin = std::max(0.0F, margin);
    return px >= bar.row.x - margin && px < bar.row.right() + margin &&
           py >= bar.row.y - margin && py < bar.row.bottom() + margin;
}

// How far up from the bottom of a client `height` tall a pointer keeps the
// bar up: all of it and a little over.
inline float barKeepHeight(const TransportBarLayout& bar, float height, float scale) {
    return bar.row.visible() ? std::max(0.0F, height - bar.row.y + 8.0F * std::max(0.0F, scale)) : 0.0F;
}

// Where a menu or a card opened from a key hangs: over the key, but from the
// bar's top, so that it covers neither another key nor the rail.
inline OverlayRect barKeyAnchor(const TransportBarLayout& bar, BarItem item) {
    const OverlayRect& key = bar[item];
    if (!key.visible() || bar.row.y >= key.bottom()) return key;
    return {key.x, bar.row.y, key.width, key.bottom() - bar.row.y};
}

// Lay the bar out for a client of `width` x `height`: keys edge to edge, a
// seam between two and a wider gap between two groups. It has three forms.
//
// With a shared timeline -- one video's, or several videos' Linked -- it is a
// deck along the whole bottom edge: the clock and the rail over the keys,
// play at the left end as tall as both. The groups before the videos' keys
// stand at the left, those after them at the right, the videos' in the middle
// of what is left between. With nothing loaded it is the row of keys alone.
// Among several videos with no shared timeline (`severalVideos` without
// `showTimeline`) it would have nothing over the keys, and each pane's strip
// would have to stand on it: the keys are then one block, centred on
// `capsuleCentreX` (the middle of `width` when negative) -- the window's
// middle, so a sheet docked over the right of the picture does not move it;
// only one that would cover it pushes it left, just clear -- and floating
// above the strips, which keep to their own bottom edges.
//
// `singleVideo` puts the step buttons and the subtitle switch on the bar,
// `severalVideos` the mode, sync and arrangement buttons, and with them
// `videos` of two or more the videos' own, one for each of V1 up to that
// many and All videos. `setSteps` puts the step buttons on the bar however
// many videos there are, while a video set plays; `setsButton` the video
// sets' button.
//
// Too narrow, the mode's button first lets go of its word, then the volume
// and then every key of some of its width -- the block starts there -- and
// the volume its place in the row, to stand up on the speaker instead
// (`volumeOpen` says whether it does). Only then do keys leave, whole and in
// a fixed order, each still in the menu or on the keyboard: the sets, the
// library, the arrangement, the mode, sync, the videos' (all of them at
// once), the steps where a set has them among several, the subtitles, stop,
// sound, fullscreen and the only video's steps; play stays. The clock lets go
// of the length and then leaves where the rail would be short, and where it
// still is play stands among the keys and the rail has the whole width. What
// is out never comes back at a narrower width. All of it stands on whole
// pixels, so that no seam is blurred.
inline TransportBarLayout transportBarLayout(
    float width, float height, float scale, bool volumeOpen, bool singleVideo = false,
    const BarMetrics& metrics = {}, bool showTimeline = true, bool severalVideos = false,
    float capsuleCentreX = -1.0F, std::size_t videos = 0, bool setSteps = false, bool setsButton = false) {
    TransportBarLayout result;
    if (width <= 0 || height <= 0 || scale <= 0) return result;
    (void)capsuleCentreX;
    (void)videos;
    const float rail = std::min(height, std::round(metrics.railRow * scale));
    const float keys = std::min(height - rail, std::round(metrics.keyRow * scale));
    const float top = height - keys - rail;
    result.row = {0, top, width, keys + rail};
    result.keys = {0, top + rail, width, keys};
    (void)showTimeline; // Independent and Linked both use the bottom rail.
    auto put = [&](BarItem item, OverlayRect box) { result.items[static_cast<std::size_t>(item)] = box; };
    put(BarItem::Seek, {0, top, width, rail});
    if (keys <= 0) return result;
    const float dip = width / scale;
    const bool wide = dip >= 1100;
    const float key = dip < 540 ? 30.0F : dip < 770 ? 32.0F : 36.0F;
    float left = std::min(6.0F * scale, width * .04F), right = width - left;
    const auto insert = [&](BarItem item, float length, bool atEnd) {
        const float desired = std::round(length * scale);
        const float size = item == BarItem::Play ? std::min(right - left, std::max(1.0F, desired)) : desired;
        if (size > right - left || size <= 0) return;
        if (atEnd) right -= size;
        put(item, {atEnd ? right : left, top + rail, size, keys});
        if (!atEnd) left += size;
    };
    const auto start = [&](BarItem item, float length) { insert(item, length, false); };
    const auto finish = [&](BarItem item, float length) { insert(item, length, true); };
    start(BarItem::Play, std::min(dip * .85F, wide ? 90.0F : key));
    if (dip >= 400 && !severalVideos) finish(BarItem::Fullscreen, key);
    if (dip >= 465 && severalVideos) finish(BarItem::Fullscreen, key);
    finish(BarItem::Library, key);
    finish(BarItem::Emby, dip >= 965 ? 78.0F : key);
    if (severalVideos) {
        if (setsButton && dip >= 890) finish(BarItem::Sets, key);
        if (dip >= 780) finish(BarItem::Layout, key);
        if (dip >= 610) right -= std::round(10 * scale);
        finish(BarItem::Sync, dip >= 580 ? 104.0F : key);
        finish(BarItem::Mode, dip >= 1060 ? 134.0F : key);
    } else if (singleVideo) {
        finish(BarItem::More, key);
        if (dip >= 630) finish(BarItem::View, wide ? 83.0F : key);
        if (dip >= 475) finish(BarItem::Rate, 56.0F);
        finish(BarItem::Subtitles, wide ? 110.0F : key);
        if (dip >= 495) finish(BarItem::Track, wide ? 115.0F : key);
    } else if (setsButton) finish(BarItem::Sets, key);
    if (!severalVideos && (singleVideo || setSteps) && dip >= 465) {
        start(BarItem::Previous, key);
        start(BarItem::Next, key);
    }
    if (dip >= (severalVideos ? 640 : 800)) start(BarItem::Stop, key);
    start(BarItem::Audio, key);
    const float reserve = (severalVideos ? 55.0F + 2.0F * key : 0.0F) + 150.0F;
    const float volume = std::min(110.0F, (right - left) / scale - reserve);
    if (volume >= 60.0F) {
        start(BarItem::Volume, volume);
        left += std::round(8 * scale);
    } else {
        result.volumeUpright = true;
        const auto& audio = result[BarItem::Audio];
        const float h = std::min(top, metrics.volumeHeight * scale);
        if (volumeOpen && audio.visible()) put(BarItem::Volume, {audio.x, top - h, audio.width, h});
    }
    if (severalVideos) start(BarItem::Target, 49.0F);
    const float room = (right - left - (severalVideos ? std::round(key * scale) : 0.0F)) / scale;
    if (room >= 65) start(BarItem::Time, std::min(152.0F, std::floor(room)));
    if (severalVideos) {
        if (right - left >= 4 * std::round(key * scale)) {
            start(BarItem::Previous, key);
            start(BarItem::Next, key);
        }
        if (right - left >= 2 * std::round(key * scale)) start(BarItem::Subtitles, key);
        start(BarItem::Solo, right - left >= 96 * scale ? 96.0F : key);
    }
    return result;
}

// ---------------------------------------------------------------------------
// Window caption

// The window has no Windows title bar. As in PotPlayer with "auto hide main
// skin while video screen is active", a strip drawn over the top of the
// picture carries the title and the window buttons, and comes and goes with
// the transport bar -- in fullscreen too, where nothing on it moves the window.
enum class CaptionItem { Minimize, Maximize, Close };
inline constexpr std::size_t kCaptionItemCount = 3;

struct CaptionLayout {
    // The gradient scrim behind the strip. Not a control.
    OverlayRect band;
    // The strip: whatever in it is not a button drags the window.
    OverlayRect row;
    OverlayRect title;
    std::array<OverlayRect, kCaptionItemCount> items{};
    const OverlayRect& operator[](CaptionItem item) const {
        return items[static_cast<std::size_t>(item)];
    }
};

// 96-DPI metrics of the caption, those of Windows 11's own.
struct CaptionMetrics {
    float rowHeight{32.0F};
    float button{46.0F};
    float bandHeight{72.0F};
    float titleInset{14.0F};
};

// The buttons stand at the right, Close outermost; a window too narrow for
// all three keeps Close, then Maximize.
inline CaptionLayout captionLayout(float width, float height, float scale,
                                   const CaptionMetrics& metrics = {}) {
    CaptionLayout result;
    const float s = std::max(0.0F, scale);
    width = std::max(0.0F, width);
    height = std::max(0.0F, height);
    if (width <= 0.0F || height <= 0.0F || s <= 0.0F) return result;
    const float rowHeight = std::min(metrics.rowHeight * s, height);
    result.row = {0.0F, 0.0F, width, rowHeight};
    result.band = {0.0F, 0.0F, width, std::min(metrics.bandHeight * s, height)};
    const float button = metrics.button * s;
    float right = width;
    for (const auto item : {CaptionItem::Close, CaptionItem::Maximize, CaptionItem::Minimize}) {
        if (right < button) break;
        right -= button;
        result.items[static_cast<std::size_t>(item)] = {right, 0.0F, button, rowHeight};
    }
    const float inset = metrics.titleInset * s;
    if (right > inset * 2.0F) result.title = {inset, 0.0F, right - inset * 2.0F, rowHeight};
    return result;
}

// What the window manager is told a point in the client is. The sides and
// the bottom keep Windows' own resize frame, outside the picture; only the
// top, where the title bar was, has its resize band inside it.
// `resizeBand` is 0 for a maximized or fullscreen window, and `corner` is
// how far along the top edge a corner reaches.
enum class WindowFrameHit { Client, Caption, Top, TopLeft, TopRight };

inline WindowFrameHit windowFrameHitTest(
    float px, float py, float width, float resizeBand, float corner,
    const CaptionLayout& caption, bool captionActive) {
    if (px < 0.0F || py < 0.0F || px >= width) return WindowFrameHit::Client;
    if (py < resizeBand) {
        if (px < corner) return WindowFrameHit::TopLeft;
        if (px >= width - corner) return WindowFrameHit::TopRight;
        return WindowFrameHit::Top;
    }
    if (!captionActive || !caption.row.contains(px, py)) return WindowFrameHit::Client;
    for (const auto& item : caption.items) {
        if (item.contains(px, py)) return WindowFrameHit::Client;
    }
    return WindowFrameHit::Caption;
}

// The caption button under a point, -1 for none or while the strip is hidden.
inline int captionItemAt(float px, float py, const CaptionLayout& caption, bool captionActive) {
    if (!captionActive) return -1;
    for (std::size_t i = 0; i < kCaptionItemCount; ++i) {
        if (caption.items[i].contains(px, py)) return static_cast<int>(i);
    }
    return -1;
}

// ---------------------------------------------------------------------------
// The empty window

// With nothing loaded the picture is a drop hint: a title, the keys under
// it, and a row of buttons: Open file, the O key's dialog, and beside it --
// `withEmby`, while signed in to Emby -- one that opens the browser, so a
// video or the library is a click away before anything plays. They stand
// as one group about the middle, the row centred under the keys; it keeps
// above `barTop`, the bar's row, and is left out where it would not fit.
// A window too narrow for both keeps Open file alone.
struct EmptyHintLayout {
    OverlayRect title;
    OverlayRect keys;
    OverlayRect open;
    OverlayRect emby;
};

// 96-DPI metrics of the hint.
struct EmptyHintMetrics {
    float titleHeight{36.0F};
    float keysGap{6.0F};
    float keysHeight{24.0F};
    float buttonGap{18.0F};
    float buttonWidth{148.0F};
    float buttonHeight{36.0F};
    float buttonSpacing{12.0F};
};

inline EmptyHintLayout emptyHintLayout(float width, float height, float scale, float barTop, bool withEmby,
                                       const EmptyHintMetrics& metrics = {}) {
    EmptyHintLayout result;
    const float s = std::max(0.0F, scale);
    width = std::max(0.0F, width);
    height = std::max(0.0F, height);
    if (width <= 0.0F || height <= 0.0F || s <= 0.0F) return result;
    const float titleHeight = metrics.titleHeight * s;
    const float keysTop = titleHeight + metrics.keysGap * s;
    const float keysBottom = keysTop + metrics.keysHeight * s;
    const float buttonTop = keysBottom + metrics.buttonGap * s;
    const float buttonHeight = metrics.buttonHeight * s;
    const float top = height * 0.5F - (buttonTop + buttonHeight) * 0.5F;
    result.title = {0.0F, top, width, titleHeight};
    result.keys = {0.0F, top + keysTop, width, metrics.keysHeight * s};
    const float buttonWidth = metrics.buttonWidth * s;
    const float y = top + buttonTop;
    if (y + buttonHeight > std::min(height, barTop)) return result;
    const float pairWidth = buttonWidth * 2.0F + metrics.buttonSpacing * s;
    if (withEmby && pairWidth <= width) {
        const float x = (width - pairWidth) * 0.5F;
        result.open = {x, y, buttonWidth, buttonHeight};
        result.emby = {x + buttonWidth + metrics.buttonSpacing * s, y, buttonWidth, buttonHeight};
    } else if (buttonWidth <= width) {
        result.open = {(width - buttonWidth) * 0.5F, y, buttonWidth, buttonHeight};
    }
    return result;
}

// Position along a vertical rail, 0 at the bottom and 1 at the top.
inline float verticalRailFraction(float py, const OverlayRect& rail, float inset) {
    const float top = rail.y + inset;
    const float bottom = rail.bottom() - inset;
    if (bottom <= top) return 0.0F;
    return std::clamp((bottom - py) / (bottom - top), 0.0F, 1.0F);
}

// ---------------------------------------------------------------------------
// Pane chrome

// A pane's keys, in the order they are kept in, not the order they stand in
// on its strip. Subtitles is the video's own subtitle switch.
enum class PaneChip { Audio, Pause, Solo, Repeat, Close, Subtitles };
inline constexpr std::size_t kPaneChipCount = 6;
inline constexpr std::array<bool, kPaneChipCount> kEveryPaneChip{true, true, true, true, true, true};

// What a video among several says of itself while the pointer moves and is
// on another: a block at the bottom left of its picture with its number,
// its name and its place in the list it plays from, and the signs of its
// subtitles and its repeat while they are on. With a rail of its own also
// the time, the rail under it all.
struct PaneLabelLayout {
    // The block's ground, round where it ends over the picture.
    OverlayRect block;
    // The number's tile, the pole's width in it. `wide`: a video being heard
    // has its speaker beside the number, else under it.
    OverlayRect number;
    bool wide{};
    // A pause sign, while the video alone is paused.
    OverlayRect paused;
    // The time, from the edge its words stand in from, and its length.
    OverlayRect time;
    OverlayRect length;
    OverlayRect name;
    OverlayRect place;
    OverlayRect subtitles;
    OverlayRect repeat;
    OverlayRect rail;
};

// Each video among several wears a block at the bottom left of its picture,
// in its own colour and flush with the picture's edges: the label above, and
// on the pane under the pointer its strip -- the number, which opens the
// video's menu, then keys edge to edge: pause, the time, sound, subtitles,
// repeat, Solo and close. The video that the keys and Emby act on has a pole
// down the whole left side of its picture, which the number stands on.
//
// With a rail of its own the strip is as wide as the pane: the time at the
// left, the keys at the right, the video's name between them where it finds
// room, and the rail under the row along the pane's bottom edge. While the
// videos share one timeline the bar's rail is theirs: the strip is the row
// alone and ends after its last key.
struct PaneChromeLayout {
    // Down the picture's left side, for the video being acted on alone.
    OverlayRect pole;
    PaneLabelLayout label;
    // The ground the strip's keys stand on. `joined`: it ends after the last
    // of them over the picture, and is round there.
    OverlayRect row;
    bool joined{};
    // The number's tile at the left end. The only video has none. As wide
    // whether or not the pole stands under it and the video is heard: a
    // press that makes it the one acted on, or heard, moves no key.
    OverlayRect pill;
    // The keys. One left out, or dropped because the pane is too narrow for
    // it, takes no room.
    std::array<OverlayRect, kPaneChipCount> chips{};
    // The video's volume: beside its speaker in a wide pane with a rail,
    // and there as long as the strip is. Elsewhere it stands on the speaker
    // while it is asked for, only for a video being heard, its last
    // `volumeSeam` the gap between the two, there so that a pointer climbing
    // from one to the other never leaves both. `volumeInFront`: the floating
    // bar may be where it stands, so it is asked before that.
    OverlayRect volume;
    bool volumeUpright{};
    bool volumeInFront{};
    float volumeSeam{};
    // Where a click turns the time to the time left and back; the words of
    // the length in it. `timeShort` when only the current time fits.
    // `timeOnRail`: the row has no room for it, so it is written on the
    // rail, where a press seeks.
    OverlayRect time;
    OverlayRect length;
    bool timeShort{};
    bool timeOnRail{};
    OverlayRect name;
    // The seek rail, under the row. What it does not reach of the pane at
    // its left is the foot of the pole.
    OverlayRect timeline;
    // The rail and the row: a press there on none of the controls is the
    // strip's, not the picture's.
    OverlayRect strip;
    const OverlayRect& operator[](PaneChip chip) const {
        return chips[static_cast<std::size_t>(chip)];
    }
};

// 96-DPI metrics of it.
struct PaneChromeMetrics {
    float row{44.0F};
    float seam{2.0F};
    float pole{12.0F};
    // The rail under a label, and under the strip.
    float railRest{12.0F};
    float railOpen{22.0F};
    // The number's tile, without the pole, and with the speaker beside it;
    // under `narrow` and `narrowest` the strip's is narrower.
    float number{48.0F};
    float numberHeard{92.0F};
    float numberNarrow{41.0F};
    float numberNarrowest{34.0F};
    float narrow{340.0F};
    float narrowest{281.0F};
    // A key; how narrow it gets before the time leaves the row, and before
    // keys do.
    float key{44.0F};
    float keyClose{36.0F};
    float keyLeast{28.0F};
    // The volume beside the speaker, from this width of the pane on -- the
    // same whatever the video's length -- and standing on it, folded where
    // the pane leaves it less than the least.
    float volume{72.0F};
    float volumeFrom{620.0F};
    float volumeHeight{118.0F};
    float volumeLeast{48.0F};
    // Before a block's words, after them, and between two of them.
    float lead{14.0F};
    float trail{16.0F};
    float timeTrail{10.0F};
    float lengthGap{6.0F};
    float gap{8.0F};
    // Two signs, and what sets them off from the words.
    float sign{16.0F};
    float signLead{12.0F};
    // The least of a name worth showing.
    float nameLeast{72.0F};
    // The time's and the length's room before they are measured.
    float time{100.0F};
    float length{70.0F};
    // The room between the caption's strip and the bottom that the bar
    // leaves that the rail needs, itself, the row and some picture.
    float minimumHeightForRail{96.0F};
};

struct PaneChromeOptions {
    // The time's longest words, of a video as long as this one: the time
    // alone, the length after it, and what stands for both where only one
    // fits, the time left. 0, not yet measured, gives them their full room.
    float timeTextWidth{};
    float lengthTextWidth{};
    float timeShortTextWidth{};
    // The name whole, and its place in its list, 0 for none.
    float nameTextWidth{};
    float placeTextWidth{};
    // One of several videos: it has a label, and a number on its strip.
    bool withPill{true};
    bool withTime{true};
    // Its time is known: a label says none before.
    bool timeKnown{true};
    // It has a rail of its own.
    bool withTimeline{true};
    // It is the one acted on, it is heard, it alone is paused, its
    // subtitles show, it repeats.
    bool targeted{};
    bool heard{};
    bool paused{};
    bool subtitlesOn{};
    bool repeats{};
    // The volume may stand on the speaker: while `volumeOpen`.
    bool withVolume{};
    bool volumeOpen{};
    // How far right the pane is not covered by the docked sheet; all of it
    // while negative.
    float visibleRight{-1.0F};
    // How far right its label may reach, short of what stands beside it; as
    // far as the pane while negative.
    float labelRight{-1.0F};
    // How many pixels of the pane's bottom the transport bar covers now; the
    // strip stands on it.
    float coveredBottom{};
    // How far down from the pane's top the window caption reaches; the
    // strip stays below it.
    float coveredTop{};
    std::array<bool, kPaneChipCount> chipsShown = kEveryPaneChip;
};

namespace detail {

// The part of a pane its block has: whole pixels, and `rail` if it has one.
struct PaneBlockFrame {
    float left{};
    float right{};
    float top{};
    float bottom{};
    float scale{};
    bool rail{};
    float width() const { return right - left; }
    float px(float value) const { return std::max(1.0F, std::round(value * scale)); }
};

// Lay a pane's label out, as wide as what it says. Too wide for the pane,
// its name is cut first; then go its place, the signs, the name, the length
// and the time. The number stays.
inline PaneLabelLayout paneLabelLayout(const PaneBlockFrame& frame, const PaneChromeOptions& options,
                                       const PaneChromeMetrics& metrics) {
    PaneLabelLayout result;
    const auto px = [&](float value) { return frame.px(value); };
    const float width = options.labelRight >= 0.0F
        ? std::clamp(std::floor(options.labelRight) - frame.left, 1.0F, frame.width()) : frame.width();
    const float seam = px(metrics.seam);
    const float key = px(metrics.key);
    const float lead = px(metrics.lead);
    const float gap = px(metrics.gap);
    const float sign = px(metrics.sign);
    const float height = px(metrics.row);
    const float pole = options.targeted ? px(metrics.pole) : 0.0F;
    const float railHeight = frame.rail ? px(metrics.railRest) : 0.0F;
    const float top = frame.bottom - railHeight - height;
    result.wide = options.heard && width >= metrics.narrow * frame.scale;
    const float number = std::min(width, pole + px(result.wide ? metrics.numberHeard : metrics.number));
    const float lengthText = options.lengthTextWidth > 0.0F ? options.lengthTextWidth : px(metrics.length);
    bool paused = options.paused;
    bool time = options.withTime && options.withTimeline && options.timeKnown;
    bool length = time;
    // Alone it may be the time left, with its minus.
    const auto timeText = [&] {
        const float measured = length ? options.timeTextWidth : options.timeShortTextWidth;
        return measured > 0.0F ? measured : px(metrics.time);
    };
    bool name = options.nameTextWidth > 0.0F;
    bool place = name && options.placeTextWidth > 0.0F;
    bool signs = name && (options.subtitlesOn || options.repeats);
    float nameText = options.nameTextWidth;
    const auto signsWidth = [&] {
        return px(metrics.signLead) + sign + (options.subtitlesOn && options.repeats ? gap + sign : 0.0F);
    };
    const auto required = [&] {
        float across = number;
        if (paused) across += seam + key;
        if (time) across += seam + lead + timeText() + (length ? px(metrics.lengthGap) + lengthText : 0.0F);
        if (name) {
            across += (time ? 0.0F : seam) + lead + nameText + (place ? gap + options.placeTextWidth : 0.0F) +
                      (signs ? signsWidth() : 0.0F);
        }
        return across + (time || name ? px(metrics.trail) : 0.0F);
    };
    if (const float over = required() - width; name && over > 0.0F) {
        nameText = std::max(std::min(nameText, px(metrics.nameLeast)), std::floor(nameText - over));
    }
    for (bool* part : {&place, &signs, &name, &length, &time, &paused}) {
        if (required() <= width) break;
        *part = false;
        if (!name) place = signs = false;
        else nameText = std::clamp(std::floor(nameText + width - required()), std::min(nameText, px(metrics.nameLeast)),
                                   options.nameTextWidth);
    }
    result.number = {frame.left, top, number, height};
    float x = result.number.right();
    if (paused) {
        result.paused = {x + seam, top, key, height};
        x = result.paused.right();
    }
    if (time) {
        result.time = {x + seam, top, lead + timeText(), height};
        x = result.time.right();
        if (length) {
            result.length = {x + px(metrics.lengthGap), top, lengthText, height};
            x = result.length.right();
        }
    }
    if (name) {
        result.name = {x + (time ? 0.0F : seam) + lead, top, nameText, height};
        x = result.name.right();
        if (place) {
            result.place = {x + gap, top, options.placeTextWidth, height};
            x = result.place.right();
        }
        if (signs) {
            x += px(metrics.signLead);
            for (const bool subtitles : {true, false}) {
                if (!(subtitles ? options.subtitlesOn : options.repeats)) continue;
                (subtitles ? result.subtitles : result.repeat) = {x, top, sign, height};
                x += sign + gap;
            }
            x -= gap;
        }
    }
    if (time || name) x += px(metrics.trail);
    result.block = {frame.left, top, std::min(x - frame.left, width), height};
    if (frame.rail) result.rail = {frame.left + pole, top + height, frame.width() - pole, railHeight};
    return result;
}

}  // namespace detail

// Lay a pane's label and strip out, on whole pixels. Where the strip's row
// is too narrow for everything, the volume first leaves its place beside the
// speaker, then the length goes, then the keys stand closer. Where even that
// is too wide the time goes to the rail, or, with none, away, and then keys
// leave in a fixed order -- Solo, repeat, close, subtitles, sound, pause --
// each still in the pane's menu; the number stays.
inline PaneChromeLayout paneChromeLayout(const RectF& cell, float scale, const PaneChromeOptions& options = {},
                                         const PaneChromeMetrics& metrics = {}) {
    PaneChromeLayout result;
    const float s = std::max(0.0F, scale);
    if (cell.width <= 0.0F || cell.height <= 0.0F || s <= 0.0F) return result;
    detail::PaneBlockFrame frame;
    frame.scale = s;
    frame.left = std::round(cell.x);
    frame.right = std::round(cell.x + cell.width);
    if (options.visibleRight >= 0.0F) frame.right = std::min(frame.right, std::round(options.visibleRight));
    const float width = frame.width();
    if (width < 1.0F) return result;
    const auto px = [&](float value) { return frame.px(value); };
    const float pole = options.withPill ? std::min(px(metrics.pole), width) : 0.0F;
    if (options.withPill && options.targeted) {
        const float top = std::round(cell.y);
        result.pole = {frame.left, top, pole, std::round(cell.y + cell.height) - top};
    }
    frame.top = cell.y + std::clamp(options.coveredTop, 0.0F, cell.height);
    frame.bottom = std::round(cell.y + cell.height - std::clamp(options.coveredBottom, 0.0F, cell.height));
    const float room = frame.bottom - frame.top;
    const float height = px(metrics.row);
    if (room < height) return result;
    frame.rail = options.withTimeline && room >= metrics.minimumHeightForRail * s && width >= 4.0F * pole;
    if (options.withPill) result.label = detail::paneLabelLayout(frame, options, metrics);

    const float seam = px(metrics.seam);
    const float railHeight = frame.rail ? px(metrics.railOpen) : 0.0F;
    const float top = frame.bottom - railHeight - height;
    const float number = std::min(width, pole + px(width < metrics.narrowest * s ? metrics.numberNarrowest
                                                   : width < metrics.narrow * s ? metrics.numberNarrow
                                                                                : metrics.number));
    // In the row's order; the volume, beside the speaker, comes after it.
    constexpr std::array<PaneChip, kPaneChipCount> order{PaneChip::Pause,  PaneChip::Audio, PaneChip::Subtitles,
                                                         PaneChip::Repeat, PaneChip::Solo,  PaneChip::Close};
    std::array<bool, kPaneChipCount> present = options.chipsShown;
    const auto shown = [&](PaneChip chip) -> bool& { return present[static_cast<std::size_t>(chip)]; };
    bool time = options.withPill && options.withTime;
    bool length = time;
    bool beside = frame.rail && options.withPill && shown(PaneChip::Audio) && width >= metrics.volumeFrom * s;
    float key = px(metrics.key);
    const float volume = px(metrics.volume);
    const auto timeText = [&] {
        const float measured = length ? options.timeTextWidth : options.timeShortTextWidth;
        return measured > 0.0F ? measured : px(metrics.time);
    };
    const float lengthText = options.lengthTextWidth > 0.0F ? options.lengthTextWidth : px(metrics.length);
    const auto timeWidth = [&] {
        return px(metrics.lead) + timeText() + (length ? px(metrics.lengthGap) + lengthText : 0.0F) +
               px(metrics.timeTrail);
    };
    const auto keys = [&] { return static_cast<float>(std::count(present.begin(), present.end(), true)); };
    // All but the keys themselves, a seam between any two parts.
    const auto fixed = [&] {
        const float parts = keys() + (options.withPill ? 1.0F : 0.0F) + (time ? 1.0F : 0.0F) + (beside ? 1.0F : 0.0F);
        return (options.withPill ? number : 0.0F) + (time ? timeWidth() : 0.0F) + (beside ? volume : 0.0F) +
               std::max(0.0F, parts - 1.0F) * seam;
    };
    const auto fits = [&] { return fixed() + keys() * key <= width; };
    // The keys as wide as the row lets them be, no narrower than `least`.
    const auto closer = [&](float least) {
        if (keys() > 0.0F) {
            key = std::clamp(std::floor((width - fixed()) / keys()), px(least), px(metrics.key));
        }
    };
    if (!fits()) beside = false;
    if (!fits()) length = false;
    if (!fits()) closer(metrics.keyClose);
    if (!fits() && time) {
        time = false;
        result.timeOnRail = frame.rail;
        closer(metrics.keyLeast);
    }
    for (const auto chip : {PaneChip::Solo, PaneChip::Repeat, PaneChip::Close, PaneChip::Subtitles, PaneChip::Audio,
                            PaneChip::Pause}) {
        if (fits()) break;
        shown(chip) = false;
        closer(metrics.keyLeast);
    }
    result.timeShort = time && !length;

    float x = frame.left;
    const auto place = [&](float across) {
        const OverlayRect box{x, top, across, height};
        x += across + seam;
        return box;
    };
    if (options.withPill) result.pill = place(number);
    // The keys after the time stand at the right end of a strip with a rail.
    const auto placeKeys = [&](bool first) {
        for (const auto chip : order) {
            if ((chip == PaneChip::Pause) != first || !shown(chip)) continue;
            result.chips[static_cast<std::size_t>(chip)] = place(key);
            if (chip == PaneChip::Audio && beside) result.volume = place(volume);
        }
    };
    placeKeys(true);
    if (time) {
        result.time = place(timeWidth());
        if (length) {
            result.length = {result.time.x + px(metrics.lead) + timeText() + px(metrics.lengthGap), top, lengthText,
                             height};
        }
    }
    if (frame.rail) {
        const float rest = keys() - (shown(PaneChip::Pause) ? 1.0F : 0.0F);
        const float after = rest * (key + seam) + (beside ? volume + seam : 0.0F) - seam;
        const float words = x;
        x = rest > 0.0F ? std::max(x, frame.right - after) : frame.right + seam;
        // The name between them, where a readable part of it finds room.
        const float left = words + (time ? 0.0F : px(metrics.lead));
        const float free = x - seam - px(metrics.trail) - left;
        if (options.nameTextWidth > 0.0F && free >= std::min(options.nameTextWidth, px(metrics.nameLeast))) {
            result.name = {left, top, std::min(free, options.nameTextWidth), height};
        }
        placeKeys(false);
        result.row = {frame.left, top, width, height};
        result.timeline = {frame.left + pole, top + height, width - pole, railHeight};
        result.strip = {frame.left, top, width, height + railHeight};
    } else {
        placeKeys(false);
        const float across = x - seam - frame.left;
        if (across > 0.0F) result.row = {frame.left, top, std::min(across, width), height};
        result.joined = true;
        if (options.withPill) result.strip = result.row;
    }
    // Standing on the speaker the volume takes no room from the row; inside
    // the pane, or not at all.
    if (const OverlayRect& speaker = result[PaneChip::Audio];
        !beside && options.withVolume && options.volumeOpen && speaker.visible()) {
        const float highest = std::max(std::ceil(frame.top), top - seam - px(metrics.volumeHeight));
        if (top - seam - highest >= metrics.volumeLeast * s) {
            result.volume = {speaker.x, highest, speaker.width, top - highest};
            result.volumeUpright = true;
            result.volumeInFront = options.withTimeline;
            result.volumeSeam = seam;
        }
    }
    return result;
}

// The standing volume as drawn and dragged: down to the gap over its
// speaker, which is there for the pointer alone.
inline OverlayRect uprightVolumeBlock(const PaneChromeLayout& chrome) {
    if (!chrome.volumeUpright || !chrome.volume.visible()) return {};
    return {chrome.volume.x, chrome.volume.y, chrome.volume.width,
            std::max(0.0F, chrome.volume.height - chrome.volumeSeam)};
}

// How a pane's block shows: `alpha` all of it, and `open` how far it is from
// its label, 0, to its strip, 1. The two fade together, so that a pointer
// gone still leaves by one fade and not over the label, and crossing from
// one pane to the next grows the one out of its label as the other closes.
struct PaneBlockLook {
    float alpha{};
    float open{};
};

inline PaneBlockLook paneBlockLook(const PaneChromeLayout& chrome, float chromeAlpha, float stripAlpha) {
    stripAlpha = chrome.row.visible() ? std::clamp(stripAlpha, 0.0F, 1.0F) : 0.0F;
    const float label = chrome.label.block.visible() ? std::clamp(chromeAlpha, 0.0F, 1.0F) : 0.0F;
    const float alpha = std::max(label, stripAlpha);
    return {alpha, alpha > 0.0F ? stripAlpha / alpha : 0.0F};
}

// How much of a pane's bottom its block takes up as it shows: the label's or
// the strip's row and rail. Nothing for the only video's keys, which stand
// at the picture's left edge.
inline float paneBlockHeight(const PaneChromeLayout& chrome, const PaneBlockLook& look) {
    if (!chrome.strip.visible()) return 0.0F;
    const float label = chrome.label.block.height + chrome.label.rail.height;
    return (label + (chrome.strip.height - label) * look.open) * look.alpha;
}

// `name` as much of it as `room` holds by `measure`, its width in that
// face: cut in the middle, so that a file's last characters -- its episode,
// its type -- are still read; where even they find no room, and for a name
// that is no file's, at its end.
template <typename Measure>
std::wstring paneNameCut(const std::wstring& name, float room, Measure&& measure) {
    if (name.empty() || room <= 0.0F) return {};
    if (measure(name) <= room) return name;
    constexpr wchar_t kEllipsis = L'\x2026';
    // No half of a character of two units is left standing.
    const auto low = [&](std::size_t at) { return at < name.size() && name[at] >= 0xDC00 && name[at] <= 0xDFFF; };
    const auto fitted = [&](const std::wstring& tail) {
        std::size_t fitting = 0;
        std::size_t over = name.size() - tail.size();
        while (fitting + 1 < over) {
            const std::size_t middle = (fitting + over) / 2;
            (measure(name.substr(0, middle) + kEllipsis + tail) <= room ? fitting : over) = middle;
        }
        if (low(fitting)) --fitting;
        while (fitting > 0 && name[fitting - 1] == L' ') --fitting;
        return fitting;
    };
    const auto dot = name.rfind(L'.');
    const bool file = dot != std::wstring::npos && dot + 1 < name.size() && name.size() - dot <= 6 &&
                      name.find(L' ', dot) == std::wstring::npos;
    constexpr std::size_t kTail = 9;
    constexpr std::size_t kTailMost = 12;
    if (file && name.size() > kTailMost + 1) {
        std::size_t from = name.size() - kTail;
        // Its last word whole, where that is a little longer: S02E11.
        const auto space = name.rfind(L' ', from);
        if (space != std::wstring::npos && name.size() - space <= kTailMost) from = space;
        if (low(from)) ++from;
        const std::wstring tail = name.substr(from);
        if (const std::size_t head = fitted(tail); head > 0) return name.substr(0, head) + kEllipsis + tail;
    }
    const std::size_t head = fitted({});
    return head > 0 ? name.substr(0, head) + kEllipsis : std::wstring{};
}

// Position along a rail, 0..1, for a pointer x inside the rail's hit band.
// `inset` is the horizontal padding between the band and the drawn line.
inline float railFraction(float px, const OverlayRect& rail, float inset) {
    const float left = rail.x + std::max(0.0F, inset);
    const float right = rail.right() - std::max(0.0F, inset);
    if (right <= left) return 0.0F;
    return std::clamp((px - left) / (right - left), 0.0F, 1.0F);
}

// The x of a share of a rail: railFraction the other way.
inline float railPointX(const OverlayRect& rail, float inset, float share) {
    const float left = rail.x + std::max(0.0F, inset);
    const float right = rail.right() - std::max(0.0F, inset);
    if (right <= left) return left;
    return left + (right - left) * std::clamp(share, 0.0F, 1.0F);
}

// ---------------------------------------------------------------------------
// Fine seeking

// Near its rail a seek drag takes the time from the pointer's place along
// it. Pulled up, the same way sideways moves the time 4, then 16, then 64
// times less, so that a second of a long video can be met on a short rail.
// All in 96-DPI pixels above the rail's top edge.
struct FineSeekMetrics {
    std::array<float, 3> above{64.0F, 112.0F, 160.0F};
    std::array<int, 3> divisors{4, 16, 64};
    // How much lower a step is left than it is entered, so that an unsteady
    // hand does not go back and forth over its edge.
    float leave{6.0F};
    // What the steps need above the rail. With less between the rail and the
    // window's top they all move closer, in proportion.
    float room{168.0F};
    // A pixel worth less than this in a step is fine enough: the next step
    // would only feel stuck.
    double enough{0.1};
};

// A seek drag's step -- 0 at the rail, 1 to 3 above it -- and whether it has
// had one since the press; `x` is where the pointer was last. `loose`: the
// mark is no longer under the pointer, since what the rail stands for got
// another length during the drag (fineSeekRescaled), or the rail another
// place in its window or the window on the screen. As made, at its rail.
struct FineSeek {
    int step{};
    bool used{};
    float x{};
    bool loose{};
};

// How many times less than at the rail the time moves in a step.
inline int fineSeekDivisor(int step, const FineSeekMetrics& metrics = {}) {
    return step <= 0 ? 1 : metrics.divisors[static_cast<std::size_t>(std::min(step, 3) - 1)];
}

// The steps a rail has where one of its pixels is worth `secondsPerPixel`,
// at 96 DPI: 0 to 3.
inline int fineSeekSteps(double secondsPerPixel, const FineSeekMetrics& metrics = {}) {
    int steps = 0;
    while (steps < 3 && secondsPerPixel / fineSeekDivisor(steps, metrics) >= metrics.enough) ++steps;
    return steps;
}

// The step of a pointer at `y`, from the step it was in.
inline int fineSeekStep(float y, const OverlayRect& rail, int step, int steps, float scale,
                        const FineSeekMetrics& metrics = {}) {
    const float s = std::max(0.0F, scale);
    if (s <= 0.0F || rail.y <= 0.0F) return 0;
    const float fit = std::min(1.0F, rail.y / (metrics.room * s));
    int now = 0;
    for (int next = 1; next <= std::min(steps, 3); ++next) {
        const float edge = metrics.above[static_cast<std::size_t>(next - 1)] - (next <= step ? metrics.leave : 0.0F);
        if (rail.y - y >= edge * fit * s) now = next;
    }
    return now;
}

// A seek drag's share of its rail with the pointer at `x`, `y`, `share`
// being the one before; `duration` is what the whole rail stands for. Until
// it has been pulled up into a step, or is loose, that is the pointer's place
// on the rail. From then on it goes by the way moved sideways, at the slower of the
// steps moved between, so moving up or down changes nothing, nor does
// reaching or leaving a step: the mark keeps its distance from the pointer
// until the button is let go, at the rail again too. While the length is not
// known -- the video being opened again -- the step stays the one it was.
inline float fineSeekShare(FineSeek& drag, float share, float x, float y, const OverlayRect& rail, float inset,
                           double duration, float scale, const FineSeekMetrics& metrics = {}) {
    const float length = rail.width - 2.0F * std::max(0.0F, inset);
    const double worth = length > 0.0F && duration > 0.0 ? duration * scale / length : 0.0;
    const int before = drag.step;
    if (duration > 0.0) drag.step = fineSeekStep(y, rail, before, fineSeekSteps(worth, metrics), scale, metrics);
    drag.used = drag.used || drag.step > 0;
    const float moved = x - std::exchange(drag.x, x);
    if (!drag.used && !drag.loose) return railFraction(x, rail, inset);
    if (length <= 0.0F) return share;
    const int slower = std::max(fineSeekDivisor(before, metrics), fineSeekDivisor(drag.step, metrics));
    return std::clamp(share + moved / length / static_cast<float>(slower), 0.0F, 1.0F);
}

// The share of the same time once the rail stands for `now` seconds instead
// of `before`, and counts `later` more at the same moment: a drag keeps the
// time it chose, not its place. Its mark is then no longer under the pointer,
// so from there the drag goes by the way moved, as after a step; where the
// place is the same in both, as at the very start, it is not.
inline float fineSeekRescaled(FineSeek& drag, float share, double before, double now, double later = 0.0) {
    if (before <= 0.0 || now <= 0.0) return share;
    const auto same = static_cast<float>(std::clamp((share * before + later) / now, 0.0, 1.0));
    drag.loose = drag.loose || same != share;
    return same;
}

// ---------------------------------------------------------------------------
// A-B loop points on a rail

// Where a loop's A and B stand along a rail, as shares of it, while the
// loop runs: a tab at each, the stretch between them lighter, and
// either dragged along the rail to move it. Not `shown`: no loop to mark.
struct RailLoop {
    bool shown{};
    float a01{};
    float b01{};
};

// `loopA` and `end` (loopEnd's) in the rail's seconds, of `duration`.
inline RailLoop railLoopShares(double loopA, double end, double duration) {
    if (!(duration > 0.0) || !std::isfinite(loopA) || !std::isfinite(end) || !(end > loopA)) return {};
    return {true, static_cast<float>(std::clamp(loopA / duration, 0.0, 1.0)),
            static_cast<float>(std::clamp(end / duration, 0.0, 1.0))};
}

// The handle on the bar's rail, where it has played to: as tall as the rail
// and standing out over it, there too to be taken. A pane's rail has no more
// than the rail's own height of it (paneRailHandle).
inline OverlayRect barRailHandle(const OverlayRect& rail, float share, float scale) {
    if (!rail.visible()) return {};
    const float width = std::max(1.0F, std::round(6.0F * scale));
    return {std::round(railPointX(rail, 0.0F, share)) - std::round(width * 0.5F), rail.y - width, width,
            rail.height + width};
}

inline OverlayRect paneRailHandle(const OverlayRect& rail, float share, float scale) {
    OverlayRect handle = barRailHandle(rail, share, scale);
    if (!handle.visible()) return {};
    handle.y = rail.y;
    handle.height = rail.height;
    handle.x = std::clamp(handle.x, rail.x, std::max(rail.x, rail.right() - handle.width));
    return handle;
}

// A rail is a block, and a loop's points on it are tabs with their letters,
// A before its point and B after its own, so that the stretch between them
// stays clear; at an end of the rail a tab stands inside it.
inline constexpr float kRailTabWidth = 17.0F;

inline std::array<OverlayRect, 2> railLoopTabs(const OverlayRect& rail, const RailLoop& loop, float scale) {
    if (!loop.shown || !rail.visible()) return {};
    const float width = std::min(std::max(1.0F, std::round(kRailTabWidth * scale)), rail.width);
    const auto tab = [&](float x) {
        return OverlayRect{std::clamp(std::round(x), rail.x, rail.right() - width), rail.y, width, rail.height};
    };
    return {tab(railPointX(rail, 0.0F, loop.a01) - width), tab(railPointX(rail, 0.0F, loop.b01))};
}

// Which of the two lies over the other. They meet only where an end of the
// rail pushes one in: at its start B, at its end A -- the one that can still
// be pulled away from there.
inline int railLoopTabOnTop(const OverlayRect& rail, const std::array<OverlayRect, 2>& tabs) {
    return tabs[0].x <= rail.x ? 1 : 0;
}

// The tab a press at `px` on that rail takes, the one seen there: 0 for A, 1
// for B, -1 for neither.
inline int railLoopTabAt(float px, const OverlayRect& rail, const RailLoop& loop, float scale) {
    const auto tabs = railLoopTabs(rail, loop, scale);
    const auto on = [&](int point) {
        const OverlayRect& tab = tabs[static_cast<std::size_t>(point)];
        return tab.visible() && px >= tab.x && px < tab.right();
    };
    const int top = railLoopTabOnTop(rail, tabs);
    return on(top) ? top : on(1 - top) ? 1 - top : -1;
}

// Where a loop's point goes with the pointer that drags its tab: as far from
// it as it was taken (`grab`, the pointer's x less the point's when it was at
// `taken`). A tab lies beside its point, though, and a rail may end where the
// window, `window` wide, and with it the screen does: held on that side the
// tab would leave the point short of the end, the pointer able to go no
// further. There the distance closes on the last of the way, evenly, so that
// the point passes every time and is at the end with the window's last pixel,
// or its first; the faster, the nearer to that pixel the tab was taken. Not
// where the rail moved from under the pointer and left the point far from it.
inline float railLoopPointX(const OverlayRect& rail, float x, float grab, float taken, float window, float scale) {
    float point = x - grab;
    if (!rail.visible() || std::abs(grab) > std::round(kRailTabWidth * scale) + 1.0F) return point;
    // How much of what is `missing` with no `room` left is made up, over a
    // way no longer than there was from where the tab was taken.
    const auto closed = [](float missing, float room, float from) {
        const float way = std::max(1.0F, std::min(2.0F * std::abs(missing), from));
        return room < way ? missing * (1.0F - std::max(0.0F, room) / way) : 0.0F;
    };
    const float last = window - 1.0F;
    if (const float missing = rail.right() - (last - grab); missing > 0.0F && taken <= last) {
        point += closed(missing, last - x, last - taken);
    }
    if (const float missing = rail.x + grab; missing < 0.0F && taken >= 0.0F) point += closed(missing, x, taken);
    return point;
}

// Where the time stands on a pane's own rail, whose row has no room for it
// (PaneChromeLayout::timeOnRail). No width: nowhere.
struct RailWords {
    float left{};
    float width{};
    // The length after it.
    bool both{};
    // On the played part, else on what is still to come.
    bool played{};
    bool visible() const { return width > 0.0F; }
};

// `both` and `alone` are how wide the time is with its length and without,
// 0 for none. It keeps clear of the mark and of a loop's tabs: at the far end
// of the longer side, or beside the tab that stands there, or on the other
// side; with its length first, then alone.
inline RailWords railWords(const OverlayRect& rail, const RailLoop& loop, float played, float both, float alone,
                           float scale) {
    if (!rail.visible()) return {};
    const float inset = std::max(1.0F, std::round(10.0F * scale));
    const float gap = std::max(1.0F, std::round(6.0F * scale));
    const float mark = std::round(railPointX(rail, 0.0F, played));
    const auto tabs = railLoopTabs(rail, loop, scale);
    const auto place = [&](float width, bool left) -> std::optional<float> {
        const float from = left ? rail.x + inset : mark + inset;
        const float to = (left ? mark : rail.right()) - inset;
        const auto free = [&](float x) {
            return x >= from && x + width <= to && std::none_of(tabs.begin(), tabs.end(), [&](const OverlayRect& tab) {
                return tab.visible() && x < tab.right() + gap && x + width > tab.x - gap;
            });
        };
        std::optional<float> found;
        const auto consider = [&](float x) {
            if (free(x) && (!found || (left ? x < *found : x > *found))) found = x;
        };
        consider(left ? from : to - width);
        for (const OverlayRect& tab : tabs) {
            if (tab.visible()) consider(left ? tab.right() + gap : tab.x - gap - width);
        }
        return found;
    };
    const bool longer = played >= 0.55F;
    for (const float width : {both, alone}) {
        if (width <= 0.0F) continue;
        for (const bool left : {longer, !longer}) {
            if (const auto x = place(width, left)) return {*x, width, both > 0.0F && width == both, left};
        }
    }
    return {};
}

// How strongly a pane's mark is drawn, the pole of the video being acted on:
// only among several panes, and it fades with that pane's chrome, so a still
// pointer leaves the picture bare.
inline float paneMarkAlpha(bool marked, int activePaneCount, float chromeAlpha) {
    if (!marked || activePaneCount <= 1) return 0.0F;
    return std::clamp(chromeAlpha, 0.0F, 1.0F);
}

// ---------------------------------------------------------------------------
// The progress line

// While the controls are hidden, how far a rail has played stays along the
// bottom edge as a thin line: the bar's across the video area, an
// Independent video's across its own cell. It is not a control, and nothing
// hits it. `thickness` high, never taller than the area.
inline OverlayRect progressLineRect(const OverlayRect& area, float thickness) {
    if (!area.visible() || !(thickness > 0.0F)) return {};
    const float height = std::min(thickness, area.height);
    return {area.x, area.bottom() - height, area.width, height};
}

// A keyboard seek's flash of the line: whole until `until`, fading over its
// last `fadeMs`, nothing once that has passed.
inline float flashStrength(unsigned long long now, unsigned long long until, unsigned long long fadeMs) {
    if (now >= until) return 0.0F;
    if (fadeMs == 0) return 1.0F;
    return std::min(1.0F, static_cast<float>(until - now) / static_cast<float>(fadeMs));
}

// How thick the line is and how clearly it shows. `kept` is the viewer's
// switch, `flash` a keyboard seek's (flashStrength), `hidden` how far the
// controls it stands in for have gone, 0 up to 1. Kept, it is 2 DIP and
// swells to 4 as it flashes; otherwise it shows only while it flashes, at
// 4. It comes in as the controls go, so the two never stand together.
struct ProgressLineLook {
    float thickness{};
    float alpha{};
};

inline ProgressLineLook progressLineLook(bool kept, float flash, float hidden, float scale) {
    flash = std::clamp(flash, 0.0F, 1.0F);
    hidden = std::clamp(hidden, 0.0F, 1.0F);
    const float strength = std::max(kept ? 1.0F : 0.0F, flash);
    if (strength <= 0.0F || hidden <= 0.0F) return {};
    return {(kept ? 2.0F + 2.0F * flash : 4.0F) * scale, strength * hidden};
}

// ---------------------------------------------------------------------------
// Seek previews

// The pictures over a rail under the pointer, one for each video a seek
// there shows, side by side in their order: each in its own shape on screen
// (`aspects`, width over height; 16:9 for an unknown one), as wide as
// `width` and as high as `maxHeight` at most, `gap` apart. The row's
// bottoms stand on `bottom`, its middle on `centerX`, kept between `left`
// and `right`; a row too wide for that, or too tall to stay below `top`,
// is drawn smaller as a whole. Nothing for a row that would then be lower
// than `minHeight`: a picture that small shows nothing.
struct SeekPreviewMetrics {
    float width{160.0F};
    float maxHeight{120.0F};
    float gap{6.0F};
    float minHeight{24.0F};
};

inline PaneArray<OverlayRect> seekPreviewRects(const PaneArray<float>& aspects, std::size_t count, float centerX,
                                               float bottom, float left, float right, float top, float scale,
                                               const SeekPreviewMetrics& metrics = {}) {
    PaneArray<OverlayRect> pictures{};
    count = std::min(count, pictures.size());
    if (count == 0 || right <= left || bottom <= top) return pictures;
    const float s = scale;
    PaneArray<float> widths{};
    PaneArray<float> heights{};
    float total = metrics.gap * s * static_cast<float>(count - 1);
    float tallest = 0.0F;
    for (std::size_t index = 0; index < count; ++index) {
        const float aspect = std::isfinite(aspects[index]) && aspects[index] > 0.0F ? aspects[index] : 16.0F / 9.0F;
        widths[index] = metrics.width * s;
        heights[index] = widths[index] / aspect;
        if (heights[index] > metrics.maxHeight * s) {
            heights[index] = metrics.maxHeight * s;
            widths[index] = heights[index] * aspect;
        }
        total += widths[index];
        tallest = std::max(tallest, heights[index]);
    }
    const float factor = std::min({1.0F, (right - left) / total, (bottom - top) / tallest});
    if (!(factor > 0.0F) || tallest * factor < metrics.minHeight * s) return pictures;
    total *= factor;
    float x = std::clamp(centerX - total * 0.5F, left, std::max(left, right - total));
    for (std::size_t index = 0; index < count; ++index) {
        const float width = widths[index] * factor;
        const float height = heights[index] * factor;
        pictures[index] = {x, bottom - height, width, height};
        x += width + metrics.gap * s * factor;
    }
    return pictures;
}

// What stands on the bar over its rail where it is pointed at or dragged: a
// block with the time there and, above that, the pictures of the videos a
// seek there shows. `words` is the time's line, along the block's bottom.
struct BarRailBlock {
    OverlayRect block;
    OverlayRect words;
    PaneArray<OverlayRect> pictures{};
};

// 96-DPI metrics of it. The picture of a video that is the only one is
// larger than those of several.
struct BarRailBlockMetrics {
    float words{28.0F};
    // Beside the time, at either side.
    float padding{12.0F};
    SeekPreviewMetrics only{256.0F, 144.0F, 2.0F, 24.0F};
    SeekPreviewMetrics several{160.0F, 120.0F, 2.0F, 24.0F};
};

// It stands on `bottom`, the bar's top edge, its middle over `x`, inside
// `right` and below `top`. The pictures are cut to their shapes
// (`aspects`, of which `count`) and side by side, in the block's middle where the time
// is wider than they are.
inline BarRailBlock barRailBlock(const PaneArray<float>& aspects, std::size_t count, float x, float textWidth,
                                 float bottom, float right, float top, float scale, bool onlyVideo,
                                 const BarRailBlockMetrics& metrics = {}) {
    BarRailBlock result;
    const float s = std::max(0.0F, scale);
    if (right <= 0.0F || s <= 0.0F) return result;
    const float line = std::round(metrics.words * s);
    result.pictures = seekPreviewRects(aspects, count, x, bottom - line, 0.0F, right, top, s,
                                       onlyVideo ? metrics.only : metrics.several);
    float left = 0.0F;
    float end = 0.0F;
    float highest = bottom - line;
    for (const OverlayRect& picture : result.pictures) {
        if (!picture.visible()) continue;
        if (end <= 0.0F) left = picture.x;
        end = picture.right();
        highest = std::min(highest, picture.y);
    }
    const float pictures = end - left;
    const float width = std::min(right, std::ceil(std::max(pictures, std::max(0.0F, textWidth) + 2.0F * metrics.padding * s)));
    const float start = std::round(std::clamp(x - width * 0.5F, 0.0F, right - width));
    const float moved = start + (width - pictures) * 0.5F - left;
    for (OverlayRect& picture : result.pictures) if (picture.visible()) picture.x += moved;
    result.block = {start, highest, width, bottom - highest};
    result.words = {start, bottom - line, width, line};
    return result;
}

// What stands on a pane's strip where its rail is pointed at or dragged: a
// block with the time there and, on that, the picture there. On the strip
// the floating bar would hide most of it while it is up, so over the bar it
// stands above that instead, the rail and the bar staying where they are.
// `reached` is how far it has come up, 0 on the strip to 1 clear of the bar.
// Where the pane is too low for that it stays on the strip and lies in front
// of the bar.
struct RailBlockLayout {
    OverlayRect block;
    // The time's line, along the block's bottom.
    OverlayRect words;
    // Not visible where none was asked for or none finds room.
    OverlayRect picture;
    float reached{};
};

struct RailBlockOptions {
    // Where on the rail it points, the rail's own x.
    float x{};
    // The strip's top, which it stands on.
    float foot{};
    // The measured width of its words.
    float textWidth{};
    // The picture's shape, width over height (seekPreviewRects).
    bool withPicture{};
    float pictureAspect{};
    // The highest anything of the pane may stand: its top, or the bottom of
    // the caption's strip over it.
    float top{};
    // The capsule as laid out this frame, whether it shows or not, and how
    // far it has come in. Not visible: there is none.
    OverlayRect capsule{};
    float capsuleShown{};
    // `reached` of the frame before while the pointer has not left the
    // rail since, else 0. Up once, it stays up: the capsule goes sooner
    // under a resting pointer than the strip does, and it must not drop
    // under it.
    float reached{};
};

// 96-DPI metrics of the block and of its way over the capsule: its line, and
// beside the words, as the bar's.
struct RailBlockMetrics {
    float words{BarRailBlockMetrics{}.words};
    float padding{BarRailBlockMetrics{}.padding};
    // From it to the pane's top.
    float side{6.0F};
    // Above the capsule.
    float clear{4.0F};
    // Sideways of the capsule: from where it begins to rise, and how near
    // it is all the way up -- as near as it must come to a pane to
    // concern it at all.
    float risesWithin{64.0F};
    float upWithin{8.0F};
    // It counts as at least this wide, so that longer words -- a fine
    // step's, 225 with it at the most -- move nothing.
    float leastWidth{228.0F};
};

// `pane` is the part of the pane the docked sheet leaves free. How far up
// it is follows from the mark's place, with no clock of its own.
inline RailBlockLayout railBlockLayout(const OverlayRect& pane, const RailBlockOptions& options, float scale,
                                       const RailBlockMetrics& metrics = {}) {
    const float s = std::max(0.0F, scale);
    if (!pane.visible() || s <= 0.0F) return {};
    const float line = std::round(metrics.words * s);
    const auto standing = [&](float lift) {
        RailBlockLayout placed;
        const float bottom = options.foot - lift;
        if (options.withPicture) {
            PaneArray<float> aspects{};
            aspects[0] = options.pictureAspect;
            placed.picture = seekPreviewRects(aspects, 1, options.x, bottom - line, pane.x, pane.right(),
                                              options.top + metrics.side * s, s)[0];
        }
        const float width = std::min(pane.width, std::ceil(std::max(
            placed.picture.width, std::max(0.0F, options.textWidth) + 2.0F * metrics.padding * s)));
        const float x = std::round(std::clamp(options.x - width * 0.5F, pane.x, pane.right() - width));
        placed.words = {x, bottom - line, width, line};
        // The narrower of the two in the middle of the other.
        if (placed.picture.visible()) placed.picture.x = x + (width - placed.picture.width) * 0.5F;
        const float top = placed.picture.visible() ? placed.picture.y : placed.words.y;
        placed.block = {x, top, width, bottom - top};
        return placed;
    };
    RailBlockLayout block = standing(0.0F);
    const OverlayRect& capsule = options.capsule;
    if (!capsule.visible()) return block;
    // At another height it is clear of it where it is: a pane that does not
    // reach the window's bottom.
    if (block.block.bottom() <= capsule.y || block.block.y >= capsule.bottom()) return block;

    // What it takes up sideways, at least `leastWidth` of the pane.
    const float least = metrics.leastWidth * s;
    float left = std::clamp(options.x - least * 0.5F, pane.x, std::max(pane.x, pane.right() - least));
    float right = std::min(left + least, pane.right());
    left = std::min(left, block.block.x);
    right = std::max(right, block.block.right());
    // A pane the capsule is not over, nor next to, is left alone.
    const bool concerned = capsule.x - std::max(right, pane.right()) < metrics.upWithin * s &&
                           std::min(left, pane.x) - capsule.right() < metrics.upWithin * s;
    float reached = std::clamp(options.reached, 0.0F, 1.0F);
    if (concerned) {
        const float away = std::max({0.0F, capsule.x - right, left - capsule.right()});
        const float t = std::clamp((metrics.risesWithin * s - away) / ((metrics.risesWithin - metrics.upWithin) * s),
                                   0.0F, 1.0F);
        reached = std::max(reached, std::clamp(options.capsuleShown, 0.0F, 1.0F) * t * t * (3.0F - 2.0F * t));
    }
    block.reached = reached;
    if (reached <= 0.0F) return block;

    // Up, the picture may be smaller for want of room, down to half; in a
    // pane lower than that it all stays on the strip.
    const float whole = std::max(0.0F, block.block.bottom() - (capsule.y - metrics.clear * s));
    const RailBlockLayout above = standing(whole);
    if (above.words.y < options.top + metrics.side * s ||
        (block.picture.visible() && above.picture.height < block.picture.height * 0.5F)) {
        block.reached = 0.0F;
        return block;
    }
    block = standing(std::round(whole * reached));
    block.reached = reached;
    return block;
}

// ---------------------------------------------------------------------------
// Hit testing

enum class OverlayHitKind {
    None, Video, BarItem, PanePill, PaneChip, PaneVolume, PaneTimeline, CaptionItem, EmptyEmby, EmptyOpen,
    // A strip's time, which a click turns to the time left and back.
    PaneTime,
    // A pane's Skip button, over its picture while there is an opening or
    // credits to skip.
    PaneSkip
};

// A pane's Skip button: a capsule round its caption at the pane's bottom
// right, standing clear of what the strip and the bar cover of the pane's
// bottom (`clearance`), closer to that and to the pane's top where there is
// little between them. None in a pane too small for it.
inline OverlayRect paneSkipButtonRect(const OverlayRect& cell, float textWidth, float clearance, float scale) {
    const float margin = 14.0F * scale;
    const float height = 32.0F * scale;
    const float width = textWidth + 30.0F * scale;
    const float room = cell.height - std::max(0.0F, clearance);
    if (!cell.visible() || width > cell.width - 2.0F * margin || room < height) return {};
    const float below = std::min(margin, std::floor((room - height) * 0.5F));
    return {cell.right() - margin - width, cell.y + room - below - height, width, height};
}

struct OverlayHit {
    OverlayHitKind kind{OverlayHitKind::None};
    int pane{-1};
    int item{-1};
};

// The bar wins over the panes beneath it, but for a volume standing on its
// speaker over the pane's own rail, which reaches higher than the bar's
// block and lies in front of it. Within a pane the strip's keys and volume
// win over its number, and that over the rail; the rest of the strip is its
// own, not the picture's. `barActive` is false while the bar is hidden, so
// its invisible row does not swallow clicks; `chromeActive` is the same for
// each pane's number and `stripActive` for the rest of its strip. A label's
// words are the picture's: the pane they are on is not the one pointed at.
//
// A pane's strip is up while the pointer is over the pane, moving, in the
// foreground player, and not over the bar, the caption or the sheet -- or
// while it is `held`: a drag or a press on it, a menu opened from it, or a
// pointer resting on its upright volume.
inline bool paneTimelineRevealWanted(bool eligible, bool fresh, bool inside, bool foreground,
                                     bool held, bool overPane, bool occluded) {
    return eligible && (held || (fresh && inside && foreground && overPane && !occluded));
}

// A name tip's box: over the middle of what it names, or under it where there
// is no room above; within the window's sides.
inline OverlayRect tooltipBox(const OverlayRect& anchor, float width, float sceneWidth, float scale) {
    const float height = 24.0F * scale;
    const float gap = 6.0F * scale;
    const float edge = 4.0F * scale;
    OverlayRect box{anchor.x + (anchor.width - width) * 0.5F, anchor.y - height - gap, width, height};
    box.x = std::clamp(box.x, edge, std::max(edge, sceneWidth - width - edge));
    if (box.y < edge) box.y = anchor.bottom() + gap;
    return box;
}

// The pane whose open standing volume is at a point, -1 for none, whether it
// has a rail of its own or is Linked.
inline int uprightVolumeHit(float px, float py, const PaneArray<PaneChromeLayout>& chrome,
                            const PaneArray<bool>& active, const PaneArray<bool>& stripActive) {
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        if (active[pane] && stripActive[pane] && chrome[pane].volumeUpright && chrome[pane].volume.contains(px, py)) {
            return static_cast<int>(pane);
        }
    }
    return -1;
}

// The pane whose open volume, standing where the floating bar may be, is at a
// point, -1 for none: it lies in front of everything else on the picture.
inline int standingVolumeHit(float px, float py, const PaneArray<PaneChromeLayout>& chrome,
                             const PaneArray<bool>& active, const PaneArray<bool>& stripActive) {
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        if (active[pane] && stripActive[pane] && chrome[pane].volumeInFront && chrome[pane].volume.contains(px, py)) {
            return static_cast<int>(pane);
        }
    }
    return -1;
}

inline OverlayHit overlayHitTest(
    float px, float py,
    const TransportBarLayout& bar, bool barActive,
    const PaneArray<PaneChromeLayout>& chrome, const PaneArray<bool>& chromeActive,
    const PaneArray<RectF>& cells, const PaneArray<bool>& active,
    const PaneArray<bool>* stripActive = nullptr) {
    if (const int pane = standingVolumeHit(px, py, chrome, active, stripActive ? *stripActive : chromeActive);
        pane >= 0) {
        return {OverlayHitKind::PaneVolume, pane, -1};
    }
    if (barActive) {
        for (std::size_t i = 0; i < kBarItemCount; ++i) {
            if (bar.items[i].contains(px, py)) {
                return {OverlayHitKind::BarItem, -1, static_cast<int>(i)};
            }
        }
        // Between its keys the bar is its own too: a press there is neither
        // a click on the picture nor the start of a drag to swap.
        if (bar.row.contains(px, py)) return {};
    }
    for (std::size_t pane = 0; pane < kMaxPanes; ++pane) {
        if (!active[pane] || !overlayRect(cells[pane]).contains(px, py)) continue;
        const int index = static_cast<int>(pane);
        const bool strip = stripActive ? (*stripActive)[pane] : chromeActive[pane];
        if (strip) {
            for (std::size_t chip = 0; chip < kPaneChipCount; ++chip) {
                if (chrome[pane].chips[chip].contains(px, py)) {
                    return {OverlayHitKind::PaneChip, index, static_cast<int>(chip)};
                }
            }
            if (chrome[pane].volume.contains(px, py)) return {OverlayHitKind::PaneVolume, index, -1};
            if (chrome[pane].time.contains(px, py)) return {OverlayHitKind::PaneTime, index, -1};
        }
        if ((chromeActive[pane] || strip) && chrome[pane].pill.contains(px, py)) {
            return {OverlayHitKind::PanePill, index, -1};
        }
        if (strip) {
            // The rail, and the foot of the pole before it, which is its start.
            if (chrome[pane].timeline.visible() && py >= chrome[pane].timeline.y && chrome[pane].strip.contains(px, py)) {
                return {OverlayHitKind::PaneTimeline, index, -1};
            }
            // Between its controls: neither a click on the picture nor the
            // start of a drag to swap.
            if (chrome[pane].strip.contains(px, py)) return {};
        }
        return {OverlayHitKind::Video, index, -1};
    }
    return {};
}

// ---------------------------------------------------------------------------
// The sync panel

// What the Sync key opens, standing over it: the seek bars' mode as two
// segments, Linked and Independent, with a line saying what that means;
// a row for each video -- its tag, its offset, steps of a second and of a
// tenth either way, and its repeat; and at its foot a button that sets
// every offset back to zero, beside a line of help. A card of its own, not
// a menu: a press on it acts and leaves it open, so a video can be nudged
// a few times running.
inline constexpr std::size_t kSyncSteps = 4;

struct SyncPanelRowLayout {
    // The whole row: the wheel anywhere on it steps the offset.
    OverlayRect row;
    OverlayRect tag;
    OverlayRect value;
    // -1 s, -0.1 s, +0.1 s, +1 s.
    OverlayRect name, time, pause, sound, volume, track, subtitles, rate, view, solo, close, more;
    std::array<OverlayRect, kSyncSteps> steps{};
    OverlayRect repeat;
};

struct SyncPanelLayout {
    OverlayRect card;
    OverlayRect title;
    // The segments' track, and in it Linked and Independent, by SeekMode.
    OverlayRect track;
    std::array<OverlayRect, 2> modes{};
    OverlayRect hint;
    OverlayRect rule;
    std::array<SyncPanelRowLayout, kMaxPanes> rows{};
    std::size_t rowCount{};
    OverlayRect footRule;
    OverlayRect reset;
    OverlayRect footHint;
};

// 96-DPI metrics of the panel.
struct SyncPanelMetrics {
    float width{414.0F};
    float padding{12.0F};
    float headerHeight{36.0F};
    float trackWidth{222.0F};
    float trackHeight{32.0F};
    float segmentInset{3.0F};
    float segmentGap{2.0F};
    float hintGap{2.0F};
    float hintHeight{18.0F};
    float ruleGap{12.0F};
    float rowsGap{6.0F};
    float rowHeight{36.0F};
    float tagWidth{40.0F};
    float tagHeight{24.0F};
    float valueWidth{76.0F};
    float stepWidth{52.0F};
    float stepHeight{28.0F};
    float stepGap{4.0F};
    float repeat{30.0F};
    float footHeight{30.0F};
    float resetWidth{168.0F};
    // Between the card and its key, and the window's edges.
    float keyGap{6.0F};
    float edge{8.0F};
};

// The panel for `rowCount` videos over `key`, kept inside `bounds` -- the
// window under the caption's strip. Where the room above the key is too
// short it reaches down over the key rather than leave the top.
inline SyncPanelLayout syncPanelLayout(const OverlayRect& key, const OverlayRect& bounds, std::size_t rowCount,
                                       float scale, const SyncPanelMetrics& metrics = {}) {
    SyncPanelLayout result;
    if (!key.visible() || !bounds.visible() || scale <= 0 || rowCount < 2) return result;
    const float s = scale;
    const float width = bounds.width / s;
    result.rowCount = std::min(kMaxPanes, rowCount);
    const float bottom = std::min(bounds.bottom(), key.y);
    const float head = std::min(34 * s, std::max(0.0F, (bottom - bounds.y) / 4));
    const float h = std::min((width >= 1100 ? 41.0F : metrics.rowHeight) * s,
                             (bottom - bounds.y - head) / static_cast<float>(result.rowCount));
    if (h <= 0) return {};
    const float total = head + h * static_cast<float>(result.rowCount);
    result.card = {bounds.x, bottom - total, bounds.width, total};
    result.title = {bounds.x + 12*s, result.card.y, std::min(88*s, bounds.width), head};
    for (std::size_t n = 0; n < result.rowCount; ++n) {
        auto& r = result.rows[n];
        const float y = result.card.y + head + static_cast<float>(n) * h;
        r.row = {bounds.x, y, bounds.width, h};
        float right = bounds.right() - 6*s;
        const auto take = [&](float size) -> OverlayRect {
            if (right - size*s < bounds.x + 46*s) return {};
            right -= size*s;
            return {right, y, size*s, h};
        };
        if (width >= 1170) { r.close = take(33); r.solo = take(41); }
        else r.more = take(36);
        if (width >= 945) r.repeat = take(48);
        if (width >= 780) {
            const bool all = width >= 1170;
            if (all) r.steps[3] = take(28);
            r.steps[2] = take(27); r.value = take(66); r.steps[1] = take(27);
            if (all) r.steps[0] = take(28);
            if (!n) result.reset = {r.steps[2].right() - 58*s, result.card.y, 58*s, head};
        }
        if (width >= 1170) r.view = take(85);
        if (width >= 945) r.rate = take(76);
        r.subtitles = take(width >= 1100 ? 140.0F : width >= 550 ? 104.0F : 84.0F);
        if (width >= 575) r.track = take(width >= 1100 ? 135.0F : 100.0F);
        if (width >= 450) r.volume = take(width >= 1100 ? 135.0F : 96.0F);
        r.sound = take(30);
        r.pause = take(32);
        if (right - bounds.x > 254*s) r.time = take(75);
        r.tag = {bounds.x + 10*s, y + h*.23F, 26*s, h*.54F};
        r.name = {bounds.x, y, right - bounds.x, h};
    }
    return result;
}

enum class SyncPanelHitKind { None, Card, Mode, Step, Repeat, Reset, Select, Pause, Sound, Volume, Track,
                              Subtitles, Rate, View, Solo, Close, More };

// What a point of the panel is: off it None; a segment (`part` its
// SeekMode); a step (`part` 0..3) or the repeat of row `row`; the reset; or
// the card -- `row` the row it is in, if any, for the wheel.
struct SyncPanelHit {
    SyncPanelHitKind kind{SyncPanelHitKind::None};
    int row{-1};
    int part{-1};
    bool operator==(const SyncPanelHit&) const = default;
};

inline SyncPanelHit syncPanelHitTest(const SyncPanelLayout& layout, float px, float py) {
    if (!layout.card.contains(px, py)) return {};
    for (std::size_t mode = 0; mode < layout.modes.size(); ++mode) {
        if (layout.modes[mode].contains(px, py)) return {SyncPanelHitKind::Mode, -1, static_cast<int>(mode)};
    }
    for (std::size_t index = 0; index < layout.rowCount; ++index) {
        const auto& row = layout.rows[index];
        if (!row.row.contains(px, py)) continue;
        for (std::size_t step = 0; step < kSyncSteps; ++step) {
            if (row.steps[step].contains(px, py)) {
                return {SyncPanelHitKind::Step, static_cast<int>(index), static_cast<int>(step)};
            }
        }
        if (row.repeat.contains(px, py)) return {SyncPanelHitKind::Repeat, static_cast<int>(index), -1};
        if (row.pause.contains(px, py)) return {SyncPanelHitKind::Pause, static_cast<int>(index)};
        if (row.sound.contains(px, py)) return {SyncPanelHitKind::Sound, static_cast<int>(index)};
        if (row.volume.contains(px, py)) return {SyncPanelHitKind::Volume, static_cast<int>(index)};
        if (row.track.contains(px, py)) return {SyncPanelHitKind::Track, static_cast<int>(index)};
        if (row.subtitles.contains(px, py)) return {SyncPanelHitKind::Subtitles, static_cast<int>(index)};
        if (row.rate.contains(px, py)) return {SyncPanelHitKind::Rate, static_cast<int>(index)};
        if (row.view.contains(px, py)) return {SyncPanelHitKind::View, static_cast<int>(index)};
        if (row.solo.contains(px, py)) return {SyncPanelHitKind::Solo, static_cast<int>(index)};
        if (row.close.contains(px, py)) return {SyncPanelHitKind::Close, static_cast<int>(index)};
        if (row.more.contains(px, py)) return {SyncPanelHitKind::More, static_cast<int>(index)};
        if (row.name.contains(px, py)) return {SyncPanelHitKind::Select, static_cast<int>(index)};
        return {SyncPanelHitKind::Card, static_cast<int>(index), -1};
    }
    if (layout.reset.contains(px, py)) return {SyncPanelHitKind::Reset, -1, -1};
    return {SyncPanelHitKind::Card, -1, -1};
}

}  // namespace quaddeck
