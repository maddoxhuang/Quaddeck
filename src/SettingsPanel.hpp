#pragma once

// The sheet: a column of rows that slides in over the right edge of the
// video, and the settings window, which is the same column in a window of
// its own. This header is the row model, the geometry and the hit test,
// all independent of the native window. App fills the rows from its state each frame
// (AppPanel.cpp, AppSettingsWindow.cpp) and Overlay paints them. The
// settings are split over tabs (SettingsTab): a column down the window's
// left, one tab a line under its title, beside the chosen tab's rows. A
// page's leading rows can stay put while the rest scroll (PanelRow::pinned):
// the browsers' title, way around and view. The sheet has a frame of its own
// (SheetFrame) with a tab for each of its faces (SheetFace).

#include "OverlayIcons.hpp"
#include "OverlayLayout.hpp"
#include "SubtitleList.hpp"
#include "TextField.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace quaddeck {

// Item is a list entry: the Emby browser's libraries, folders, episodes.
// Tiles is one line of the browser's grid: pictures with titles under them.
// TextField is a one-line box typed into where it is drawn: the browser's
// search, the Emby sign-in's server, user and password.
// Shortcut is one action of the Keys tab: its name, and at the right a box
// for each of its keys (`options`, empty for a free one); `selected` is the
// box waiting for a key press, and `on` says its keys are not the defaults.
// Equalizer is a graphic equalizer: an upright slider per band side by
// side, each with its value over it and its caption under it.
enum class PanelRowKind { Header, Note, Toggle, Choice, Slider, Buttons, Item, Tiles, MediaDetail, TextField, CompactItem,
                          Shortcut, Equalizer };

// The pages of the settings window, in the order of its tabs. Emby
// is not one: the browser is a face of the sheet, with a tab there, and its
// account lives on it. General first, as a program's settings start; then
// what a video plays, sounds, reads and looks like, and the keys.
enum class SettingsTab { General, Playback, Audio, Subtitles, Picture, Video, Keys };
inline constexpr int kSettingsTabCount = 7;

inline const wchar_t* settingsTabName(SettingsTab tab) {
    switch (tab) {
    case SettingsTab::Playback: return L"Playback";
    case SettingsTab::Audio: return L"Audio";
    case SettingsTab::Subtitles: return L"Subtitles";
    case SettingsTab::Picture: return L"Picture";
    case SettingsTab::Video: return L"Video";
    case SettingsTab::General: return L"General";
    case SettingsTab::Keys: return L"Keys";
    }
    return L"";
}

// The icon beside a tab's name: a Segoe Fluent Icons / MDL2 Assets code
// point, the same in both faces.
inline wchar_t settingsTabGlyph(SettingsTab tab) {
    switch (tab) {
    case SettingsTab::Playback: return L'\xE768';  // Play
    case SettingsTab::Audio: return L'\xE767';     // Volume
    case SettingsTab::Subtitles: return L'\xED1E'; // Subtitles
    case SettingsTab::Picture: return L'\xE8B9';   // Picture
    case SettingsTab::Video: return L'\xE7F4';     // TVMonitor
    case SettingsTab::General: return L'\xE713';   // Setting
    case SettingsTab::Keys: return L'\xE765';      // KeyboardClassic
    }
    return L'\0';
}

// The sheet's faces, a tab of its header each, in the tabs' order: the Emby
// browser, the folder of the video that is playing, the video sets, the lines
// of a video's subtitle. The settings are not
// one: they are a window of their own, which F5 and the menu bring up. Until
// 2026-12-26 a switch beside the close glyph led to one other face at a time.
enum class SheetFace { Emby, Folder, VideoSets, Subtitles };
inline constexpr std::array<SheetFace, 4> kSheetFaces{SheetFace::Emby, SheetFace::Folder, SheetFace::VideoSets,
                                                      SheetFace::Subtitles};

inline const wchar_t* sheetFaceName(SheetFace face) {
    switch (face) {
    case SheetFace::Emby: return L"Emby";
    case SheetFace::Folder: return L"Folder";
    case SheetFace::VideoSets: return L"Video sets";
    case SheetFace::Subtitles: return L"Subtitles";
    }
    return L"";
}

enum class SettingId {
    None,
    RepeatAll,
    SeekMode,
    Decoder,
    MasterVolume,
    Mute,
    PaneAudio,
    PaneVolume,
    PaneOffset,
    ResetOffsets,
    PaneRepeat,
    Layout,
    AllView,
    ZoomAll,
    Shader,
    Vibrance,
    PinBar,
    NasCache,
    SuperResolution,
    RtxHdr,
    FrameGeneration,
    AiDenoise,
    // Under them: downloads NVIDIA's files both need, and stops that.
    NvidiaRuntime,
    EmbyAccount,
    EmbyNav,
    EmbyItem,
    EmbyMore,
    EmbyView,
    EmbySort,
    EmbyUnplayed,
    EmbyFlat,
    PlayOrder,
    LoopList,
    KeyframeSeek,
    LocalNav,
    LocalView,
    LocalSort,
    LocalItem,
    LocalReplaceChoice,
    LocalReplaceCancel,
    FileTypes,
    Style,
    VideoSets,
    SubtitleShow,
    SubtitleLanguage,
    SubtitleSize,
    SubtitlePosition,
    SubtitleBackground,
    SubtitleAfterSkipBack,
    SubtitleTrack,
    SubtitleDelay,
    EmbyDetailAction,
    EmbyDetailSeason,
    EmbyDetailEpisode,
    EmbyLibraryDetails,
    EmbyReplaceChoice,
    EmbyReplaceCancel,
    // F5 > General's switch "Each folder keeps its own sort and All videos".
    OwnFolderSorts,
    // F5 > General's switch for the browsers' "External subs" button.
    ExternalSubtitleFilter,
    // F5 > General's switch for deleting from the Emby server.
    EmbyDeleteAllowed,
    // F5 > General's button clearing the Emby pictures kept on disk.
    EmbyPictureCache,
    // F5 > General's seek bar switches: the progress line while the controls
    // are hidden, and the picture over a rail under the pointer.
    ProgressLine,
    SeekThumbnails,
    // The browser's search box; its clear button is the row's Trailing hit.
    EmbySearch,
    // Under it, on a search opened in a folder: part 0 searches that
    // folder, part 1 every library.
    EmbySearchScope,
    // The sign-in page's boxes: `param` 0 the server, 1 the user, 2 the
    // password. Its Sign in button is an EmbyAccount row.
    EmbySignInField,
    // An information page's cast and crew: a line of pictures (a tile's
    // param is the person's index), and the button that shows all of them.
    EmbyDetailPerson,
    EmbyDetailCast,
    // Its lines of tiles under the cast (a tile's param is the item's index
    // in its list): the titles like it, its trailer files, its extras.
    EmbyDetailSimilar,
    EmbyDetailTrailer,
    EmbyDetailExtra,
    // A person's page: the information row at its top (More / Less).
    EmbyPersonAction,
    // Under the home page's Continue watching: opens all of it as a page.
    EmbyResumeAll,
    EmbyToolbar, EmbyRetry, LocalToolbar, LocalRetry,
    // The Keys tab: an action's key boxes (`param` is the KeyAction, a hit's
    // part the box), and the buttons over the list -- Reset all keys, or,
    // while a box waits for a key, Clear this key, Default keys and Cancel.
    ShortcutKey,
    ShortcutCommand,
    // The Audio tab's own rows (AppAudio.cpp): the output and its speakers,
    // how loud it may go, whether the sound follows the video shown alone,
    // every video's delay; the effects; the equalizer, whose bands are
    // EqualizerBand rows (`param` the band, -1 the preamp); and a video's
    // track and timing (`param` its place on the screen).
    AudioDevice,
    AudioSpeakers,
    AudioMaxVolume,
    AudioSolo,
    AudioDelayAll,
    AudioNormalize,
    AudioNightMode,
    AudioChannels,
    AudioVoice,
    AudioCrossfeed,
    AudioWidening,
    AudioPitch,
    AudioLanguage,
    Equalizer,
    EqualizerPreset,
    EqualizerBand,
    PaneAudioTrack,
    PaneAudioDelay,
    // The Video tab's rows (AppVideo.cpp): the renderer, the graphics card,
    // the display fullscreen goes to, the output's depth, deinterlacing, the
    // scaler, the levels, and the colour controls (`param` the control) with
    // the button that sets them back.
    VideoRenderer,
    VideoAdapter,
    VideoDisplay,
    VideoDepth,
    VideoDeinterlace,
    VideoScaling,
    VideoLevels,
    VideoColor,
    VideoColorReset,
    // The video sets' face (AppVideoSets.cpp): the row over the list -- add
    // what plays, import, export -- the row under it with what follows a
    // set's end, each set's Play and its menu (`param` the set), and the box
    // one is renamed in.
    VideoSetsToolbar,
    VideoSetEntry,
    VideoSetName,
    VideoSetsOrder,
    // The box a new Emby playlist is named in, over the browser's list.
    EmbyPlaylistName,
    // A line of the subtitle browser (AppSubtitleBrowser.cpp), `param` its
    // place in the list.
    SubtitleSource,
    SubtitleLine,
    // The switch on the Audio and Subtitles tabs' Selected video header: which
    // video's card they show (a part's `tileParams` its place on the screen).
    SettingsVideo,
    // A line of the settings window's search results (`param` the result).
    SettingsSearchResult,
};

// One movie/series information surface. Text stays separate from cached
// image identities; missing artwork never prevents navigation or playback.
struct PanelMediaDetail {
    std::wstring title, metadata, mediaInfo, overview, progressText;
    std::wstring rating, genres, original, episode;
    std::string posterKey, backdropKey;
    bool expanded{};
    // A film's or a series' page, across the sheet: its title over the
    // picture and its actions in blocks. A person's has neither.
    bool compactActions{};
    // A series': its episodes are what the page is for, so beside a video it
    // shows less of the synopsis until asked for all of it.
    bool series{};
    float progress{};
    // The place on the screen (0 for V1, -1 for none) its Play button names,
    // whose colour the button is.
    int targetPosition{-1};
    // Whether the account has watched it: its played button is lit.
    bool watched{};
    // DirectWrite measurements at the current text-column width/scale.
    // The pure layout also works without a renderer, using conservative
    // text heights. App measures after building rows, before hit geometry.
    std::array<float, 3> measuredTextHeights{}; // metadata, mediaInfo, overview
    float measuredTextWidth{};
    float measuredScale{};
};

// A TextField row: what has been typed with its caret and selection, the
// grey words shown while it is empty, and what an input method is still
// composing at the caret -- drawn there, underlined, with its own caret.
// The row's label, when it has one, stands above the box.
struct PanelTextField {
    TextFieldState edit;
    std::wstring placeholder;
    std::wstring composition;
    std::size_t compositionCaret{};
    // Typed into now; the caret shows only then, and only in the blink's
    // visible half (App keeps the time).
    bool focused{};
    bool caretShown{};
    // A magnifier at the box's left (a search); a clear button at its right
    // while it holds anything; every character shown as a dot (a password).
    bool magnifier{};
    bool clearable{};
    bool masked{};
};

// What an entry of a browser's list is: one that plays, one that only opens
// -- a folder, a series, a playlist -- or a photo. It says which sign stands
// where an episode has its number, and what the pointer turns that into.
enum class PanelEntryKind { Video, Folder, Photo };

// What one tile of a Tiles row shows under its picture, besides its title.
struct PanelTile {
    std::string key;         // picture cache key, empty for none
    std::wstring number;     // an episode's: "E3", "S2E3" among several seasons'
    std::wstring badge;      // "23:40", "3 new", "Folder"
    std::wstring order;      // what its list is sorted by, where nothing else says it: "594 MB"
    std::wstring left;       // of one started: "20:14 left"
    float progress{};        // 0..1 of it watched, 0 for none; its playhead while it plays
    bool watched{};          // a check
    std::wstring tag;        // "Sub": the subtitles' sign; empty for none
    bool favorite{};         // the account's Emby favorite: a heart
    bool addAvailable{};     // an Add of its own; the tile itself still opens or plays
    PanelEntryKind entry{PanelEntryKind::Video};
    // The video playing it, by its place on the screen (0 for V1), whose
    // colour it is then in and whose number stands on its picture: -1 for
    // none.
    int playing{-1};
    bool opensDetails{};
    bool operator==(const PanelTile&) const = default;
};

enum class SheetTool {
    None, SetTools, SetHeading, SetVideo, SubtitleSource
};

struct PanelRow {
    PanelRowKind kind{PanelRowKind::Note};
    SettingId id{SettingId::None};
    // Display position for per-pane rows, option index for others.
    int param{-1};
    // Item and Tiles of a browser list: built bare -- what lays the row out
    // and names its items, none of its text, marks or pictures -- for App
    // to fill only while it is on screen or near it, so a long list costs a
    // frame what the screen shows rather than its length. Beside `kind`, as
    // the layout reads both for every row.
    bool contentPending{};
    SheetTool tool{SheetTool::None};
    // Item, of a browser's list in a narrow sheet: two lines high, the
    // title alone and under it what else the row says (panelEntryLayout).
    // The whole list's, from its run (PanelListRun::twoLine), never decided
    // by what a row says: bare rows are laid out by it.
    bool twoLine{};
    // On such a row an entry that only opens, a folder among videos: its
    // one line in the middle.
    bool lineAlone{};
    // Item, of a browser's list (panelBrowserEntry), as a tile's: an
    // episode's number, in a column of its own at the row's left; how much of
    // it was watched, or where its video is while it plays; that it was
    // watched to the end; how much of one started is left; and what it is.
    std::wstring number;
    float progress{};
    bool watched{};
    std::wstring left;
    PanelEntryKind entry{PanelEntryKind::Video};
    // How far right of the sheet's pole the row starts, in 96-DPI units: a
    // shelf's pictures beside its title, an information page's rows under its
    // words. Negative for where rows of its kind start (panelRowSpan).
    float indent{-1.0F};
    std::wstring label;
    std::wstring hint;
    // Right-aligned text on a slider or buttons row: "65%", "+0.50 s".
    std::wstring value;
    // Item, of the subtitle browser: when its line is said, small and dim in
    // a column of `leadWidth` 96-DPI units at the row's left, 0 on any other
    // row. The line has the rest (panelTimedLine): `label`, and on a row of
    // two lines `value` under it as the line's second, or the label over
    // both where it is too long for one. `current` while it is on screen, in
    // the colour of `video` where there are several.
    // A spin box uses this for the range printed before its editable value.
    std::wstring lead;
    float leadWidth{};
    bool on{};
    bool enabled{true};
    // Segments of a Choice row, or the captions of a Buttons row.
    std::vector<std::wstring> options;
    int selected{-1};
    float slider01{};
    // A slider may carry one small toggle at its right end (per-pane mute).
    bool trailingToggle{};
    bool trailingOn{};
    // Tiles: `options` are the titles and `tileParams` the items, one per
    // tile from when the row is built; `tiles` what each shows, one per tile
    // once the row's content is filled. A CompactItem's picture is the key
    // of its one tile.
    std::vector<int> tileParams;            // the item each tile (or band) stands for
    std::vector<PanelTile> tiles;
    float tileWidth{220.0F};                // 96-DPI width of one tile
    float tileAspect{16.0F / 9.0F};         // picture width over height
    int tileLines{2};                       // of words under the picture (panelTileWords)
    // A card instead: the picture this wide at the tile's left, the words
    // beside it -- one of the cast. 0 for a picture over its words.
    float tileSide{};
    // Choice: the options as words, the chosen one in the sheet's colour,
    // `value` at the row's right -- a series' seasons.
    bool words{};
    // Choice: segments on one line, 0 for the sheet's default of three.
    int segmentsPerLine{};
    // Choice: a drop-down rather than segments, for a long list or long
    // captions -- the chosen option in a box at the row's right, the list
    // in a card that opens under it. `value` is what the box says while no
    // option is chosen.
    bool dropDown{};
    // Choice: what each option stands for, one per option, where its place
    // in the list is not enough: a device that may come or go between the
    // row being built and the choice (the Video tab's cards by name, its
    // displays by device name). Empty for an option that stands for no
    // device, and left empty by a row whose options are a fixed list.
    std::vector<std::wstring> optionKeys;
    // Choice: a drop-down's options its list shows greyed, one per option;
    // empty where every one can be chosen.
    std::vector<bool> optionsGreyed;
    // Choice: a button after a drop-down's box, at the row's right end --
    // what adds to the list, as a file loaded: a Trailing hit, and the
    // ring's next stop. Its caption's width as measured.
    std::wstring trailingButton;
    float trailingButtonWidth{-1.0F};
    // Buttons: `value` between a minus and a plus, itself the button that
    // sets it back: `options` name the three as they stand, the minus, the
    // value and the plus. A row too narrow has them as three buttons.
    bool stepper{};
    // Buttons: the label gives way to the buttons, cut short beside them
    // rather than sending them to a line of their own: a video's name.
    bool labelCuts{};
    // Header: `options` holds a button at its right, for the rows of its
    // card, rather than a switch's segments.
    bool headerButton{};
    // Buttons: a spin box rather than buttons -- `value` in a box at the
    // row's right, the arrow up over the arrow down at its right end (parts
    // 0 and 1, named by `options`). `slider01` is where the value stands
    // between its least and its most: an arrow is dimmed at its end. Its
    // number is a `Field` hit; while it is typed, `field` holds the digits
    // and is `focused`, and the box shows them in place of `value`.
    bool spinBox{};
    // Equalizer: one band per caption in `options`, `levels` where each
    // stands from 0 at the bottom to 1 at the top, `levelTexts` its value
    // over it and `tileParams` what each stands for; the first `apartBands`
    // stand apart from the rest (a preamp). `on` lights the levels in the
    // accent, as an equalizer switched on.
    std::vector<float> levels;
    std::vector<std::wstring> levelTexts;
    int apartBands{};
    // A Choice or Buttons row laid out compact (PanelMetrics::compactControls):
    // the width of each caption in `options`, of the label and of the value,
    // in 96-DPI units, as the painter measures them (Overlay::measureCaptions).
    // A width missing or negative is estimated from its text.
    std::vector<float> captionWidths;
    float labelWidth{-1.0F};
    float valueWidth{-1.0F};
    // Item: this row is the item being played. Tiles: `selected` is the
    // first tile being played (-1 for none), each tile's `playing` its own.
    // A row on a card (PanelMetrics::cards): the card is edged in the
    // accent -- a video set being played.
    bool current{};
    // The video playing it, by its place on the screen (0 for V1), whose
    // colour the mark is drawn in: -1 for none.
    int playingPosition{-1};
    // Toggle, Slider, Buttons and CompactItem rows about one video: its
    // place on the screen (0 for V1), -1 for none. Its name is in a pale
    // shade of that video's colour -- on cards in the text's own, the tag
    // or the card saying whose it is -- a switch, slider or picture frame
    // of it in the colour. A Note about one video has the video's tag, "V1",
    // in its colour at its left, within `noteIndent`.
    int video{-1};
    // Toggle, Slider, Choice and Buttons rows about one video: the video's
    // tag, "V1" in its colour, before the label, as a note's
    // (kPanelLabelTagSpace) -- the first row of a video's card, or a row of
    // one card that names the videos one a row.
    bool videoTag{};
    // Note: room at its left before its text, in 96-DPI units: for a
    // video's tag, or under one for what is said of that video.
    float noteIndent{};
    // Item: "Sub", the subtitles' sign beside the length; a tile's is its own.
    std::wstring tag;
    // Item and Buttons: the account's Emby favorite, a heart beside the
    // subtitles' sign or at the end of the label line; a tile's is its own.
    // Painted only; it takes no click of its own.
    bool favorite{};
    // MediaDetail: 0 primary, 1 from beginning, 2 more/less, 3 add,
    // 4 add from beginning, 5 favorite (`on` while it is one). Empty
    // captions hide slots without renumbering.
    PanelMediaDetail mediaDetail;
    PanelTextField field;
    // Item: an independent add action; the ordinary entry still opens
    // details or plays. A tile's is its own.
    bool addAvailable{};
    // Buttons only: opt into wrapping at this minimum width in DIPs.
    // Zero preserves existing fixed one-line rows. Empty slots stay hidden.
    float buttonMinWidth{};
    // Buttons: drawn in the accent, the action a form's Enter takes.
    bool primary{};
    // Buttons: the one button drawn in the accent, the page's own action
    // among the others; -1 for none.
    int accentPart{-1};
    // Buttons on a sheet whose rows are not compact: this one is, as the
    // settings window's (PanelMetrics::compactControls) -- the label at the
    // left, each button its caption's width at the right -- and its buttons
    // are edged.
    bool compact{};
    // On cards (PanelMetrics::cards): this row starts a card of its own, as
    // a header does, with no title over it -- a video set's.
    bool newCard{};
    // On cards: this row stands on none, at the content's width, closing
    // the card open over it -- a note about all of a page's cards, a
    // browser's "Loading..." or its Show more.
    bool offCard{};
    // Buttons: a toolbar -- tiles joined across the sheet, each its caption's
    // sign and word (panelToolbarFace), on as few lines as they fit
    // (panelToolbarRow). A browser's way around and its arrangement.
    bool toolbar{};
    // A toolbar under the page's heading: its first tile, Back or Up, stands
    // in that heading, at the left of its words.
    bool leadAbove{};
    bool columnNames{};
    // While the Emby browser's list is sorted by something an entry does not
    // say anyway: an Item's `order`, "594 MB", and the name of its column,
    // "Size" -- on the toolbar with the columns' names too. Null for none.
    std::wstring order;
    const wchar_t* orderName{};
    // A toolbar that stands on the sheet's upper line, right of the tabs,
    // where the sheet fills the window and has the room; its Back then left of
    // them, with the word of `lead` (panelStripRow).
    bool strip{};
    // Header: a path, "Emby > Films": the last step, the page shown, large,
    // and the way there small over it, `value` at the right. Item: a settings
    // search's result, "Audio > Sound > Night mode", its last step the
    // setting found.
    bool crumb{};
    // Header: a browser's, over a shelf or a section of a page: large, with no
    // rule over it. With `beside` it stands at the left of the rows it is
    // over instead, and is only the gap above them, that high in 96-DPI units.
    bool section{};
    float beside{};
    // Buttons, a toolbar's: one per caption, a tile that switches
    // something on and off -- a browser toolbar's filter -- lit as a chosen
    // segment while it is on. The settings window's compact buttons do not
    // light.
    std::vector<bool> buttonsOn;
    // Note: in the warning colour -- something went wrong.
    bool alert{};
    // Note only: reserve its complete wrapped text height before laying out
    // later rows. Ordinary notes retain the fixed height on existing pages.
    bool wrapNote{};
    float measuredNoteHeight{};
    float measuredNoteWidth{};
    float measuredNoteScale{};
    // A row with its control at the right -- a switch, a drop-down, a spin
    // box, compact segments or buttons, the settings window's: what it does,
    // in small dim text under its label, wrapping in the label's column, the
    // control upright in the middle of both, as Windows' settings have it.
    // Measured as a note is (Overlay::measureDescription), at the width the
    // layout gives it (panelDescriptionTextWidth).
    std::wstring description;
    float measuredDescriptionHeight{};
    float measuredDescriptionWidth{};
    float measuredDescriptionScale{};
    // The keys that do what the row does, each in a cap after its label as a
    // menu line's key: the label is cut first, a cap shown where it leaves
    // room.
    std::vector<std::wstring> keys;
    // The leading rows marked so stay under the header, below any tab
    // strip, while the rest scroll beneath them. Only a leading run counts:
    // a pinned row after one that scrolls scrolls too.
    bool pinned{};
};

// How a page puts its plain rows down: each call appends one row of its
// kind with what every page gives such a row, and returns it for whatever
// else the page sets on it. The reference holds until the next row is added.
// A note wraps unless told not to; a Choice or Buttons row without `param`
// keeps the row's default.
class PanelRowAppender {
public:
    explicit PanelRowAppender(std::vector<PanelRow>& rows) : rows_(rows) {}

    PanelRow& header(std::wstring label) {
        PanelRow& row = add(PanelRowKind::Header, SettingId::None, -1);
        row.label = std::move(label);
        return row;
    }
    PanelRow& note(std::wstring label, bool wrap = true) {
        PanelRow& row = add(PanelRowKind::Note, SettingId::None, -1);
        row.label = std::move(label);
        row.wrapNote = wrap;
        return row;
    }
    PanelRow& toggle(SettingId id, int param, std::wstring label, bool on, bool enabled = true) {
        PanelRow& row = add(PanelRowKind::Toggle, id, param);
        row.label = std::move(label);
        row.on = on;
        row.enabled = enabled;
        return row;
    }
    // A few short options are segments beside the label; a long list, or
    // long names, a drop-down.
    PanelRow& choice(SettingId id, int param, std::wstring label, std::vector<std::wstring> options, int selected,
                     bool dropDown = false) {
        PanelRow& row = add(PanelRowKind::Choice, id, param);
        row.label = std::move(label);
        row.options = std::move(options);
        row.selected = selected;
        row.dropDown = dropDown;
        return row;
    }
    PanelRow& choice(SettingId id, std::wstring label, std::vector<std::wstring> options, int selected,
                     bool dropDown = false) {
        return choice(id, -1, std::move(label), std::move(options), selected, dropDown);
    }
    PanelRow& slider(SettingId id, int param, std::wstring label, float value01, std::wstring value,
                     bool enabled = true) {
        PanelRow& row = add(PanelRowKind::Slider, id, param);
        row.label = std::move(label);
        row.slider01 = std::clamp(value01, 0.0F, 1.0F);
        row.value = std::move(value);
        row.enabled = enabled;
        return row;
    }
    PanelRow& buttons(SettingId id, int param, std::wstring label, std::vector<std::wstring> captions,
                      std::wstring value = {}, bool enabled = true) {
        PanelRow& row = add(PanelRowKind::Buttons, id, param);
        row.label = std::move(label);
        row.options = std::move(captions);
        row.value = std::move(value);
        row.enabled = enabled;
        return row;
    }
    PanelRow& buttons(SettingId id, std::vector<std::wstring> captions) {
        return buttons(id, -1, {}, std::move(captions));
    }

private:
    PanelRow& add(PanelRowKind kind, SettingId id, int param) {
        PanelRow& row = rows_.emplace_back();
        row.kind = kind;
        row.id = id;
        row.param = param;
        return row;
    }

    std::vector<PanelRow>& rows_;
};

// A browser list among the sheet's rows: one Item row per entry, or one
// Tiles row per line of `perLine` entries, the entries named by params
// counting from `firstParam` in steps of `paramStep`. App keeps a list's
// rows from frame to frame while the run keeps its shape, and fills only
// those near the screen.
struct PanelListRun {
    std::size_t at{};  // the index of its first row among the sheet's rows
    std::size_t entries{};
    PanelRowKind kind{PanelRowKind::Item};
    SettingId id{SettingId::None};
    int firstParam{};
    int paramStep{1};
    int perLine{1};
    float tileWidth{220.0F};
    float tileAspect{16.0F / 9.0F};
    // As the rows' own (PanelRow).
    int tileLines{2};
    float indent{-1.0F};
    // Item rows of two lines each (PanelRow::twoLine).
    bool twoLine{};
    // A list narrowed to some of its entries names them here instead, in
    // rising order: entry i is (*params)[paramsAt + i], and firstParam and
    // paramStep say nothing.
    std::shared_ptr<const std::vector<int>> params;
    std::size_t paramsAt{};

    int paramOf(std::size_t entry) const {
        return params ? (*params)[paramsAt + entry] : firstParam + static_cast<int>(entry) * paramStep;
    }
    std::size_t rowCount() const {
        if (kind != PanelRowKind::Tiles) return entries;
        const auto line = static_cast<std::size_t>(std::max(1, perLine));
        return (entries + line - 1) / line;
    }
    bool contains(std::size_t row) const { return row >= at && row - at < rowCount(); }
    // Everything but where it starts.
    bool sameShape(const PanelListRun& other) const {
        return entries == other.entries && kind == other.kind && id == other.id && firstParam == other.firstParam &&
               paramStep == other.paramStep && twoLine == other.twoLine && indent == other.indent && sameParams(other) &&
               (kind != PanelRowKind::Tiles ||
               (perLine == other.perLine && tileWidth == other.tileWidth && tileAspect == other.tileAspect &&
                tileLines == other.tileLines));
    }
    // Asked with `entries` known to be equal.
    bool sameParams(const PanelListRun& other) const {
        if (!params || !other.params) return !params && !other.params;
        if (params == other.params && paramsAt == other.paramsAt) return true;
        const auto first = params->begin() + static_cast<std::ptrdiff_t>(paramsAt);
        return std::equal(first, first + static_cast<std::ptrdiff_t>(entries),
                          other.params->begin() + static_cast<std::ptrdiff_t>(other.paramsAt));
    }
    // Its `index`-th row, bare: kind, id and the params of its entries; a
    // Tiles row also its tiles' size and one empty title per tile.
    PanelRow bareRow(std::size_t index) const {
        PanelRow row;
        row.kind = kind;
        row.id = id;
        row.contentPending = true;
        row.indent = indent;
        if (kind != PanelRowKind::Tiles) {
            row.param = paramOf(index);
            row.twoLine = twoLine;
            return row;
        }
        const auto line = static_cast<std::size_t>(std::max(1, perLine));
        const std::size_t start = index * line;
        const std::size_t end = std::min(entries, start + line);
        row.tileWidth = tileWidth;
        row.tileAspect = tileAspect;
        row.tileLines = tileLines;
        row.options.resize(end > start ? end - start : 0);
        row.tileParams.reserve(row.options.size());
        for (std::size_t entry = start; entry < end; ++entry) {
            row.tileParams.push_back(paramOf(entry));
        }
        return row;
    }
};

// `rows` with each run's rows put in, bare, where the run says.
inline std::vector<PanelRow> panelRowsWithRuns(std::vector<PanelRow> rows, const std::vector<PanelListRun>& runs) {
    if (runs.empty()) return rows;
    std::size_t total = rows.size();
    for (const auto& run : runs) total += run.rowCount();
    std::vector<PanelRow> result;
    result.reserve(total);
    std::size_t next = 0;
    for (const auto& run : runs) {
        while (result.size() < run.at && next < rows.size()) result.push_back(std::move(rows[next++]));
        for (std::size_t index = 0; index < run.rowCount(); ++index) result.push_back(run.bareRow(index));
    }
    while (next < rows.size()) result.push_back(std::move(rows[next++]));
    return result;
}

// The row that shows the entry `param` names in the list `id`; none when
// no run of it lists the entry.
inline std::optional<std::size_t> panelListRowOf(const std::vector<PanelListRun>& runs, SettingId id, int param) {
    for (const auto& run : runs) {
        if (run.id != id || run.paramStep == 0) continue;
        std::size_t index = 0;
        if (run.params) {
            const auto first = run.params->begin() + static_cast<std::ptrdiff_t>(run.paramsAt);
            const auto last = first + static_cast<std::ptrdiff_t>(run.entries);
            const auto found = std::lower_bound(first, last, param);
            if (found == last || *found != param) continue;
            index = static_cast<std::size_t>(found - first);
        } else {
            const long long offset = static_cast<long long>(param) - run.firstParam;
            if (offset % run.paramStep != 0) continue;
            const long long entry = offset / run.paramStep;
            if (entry < 0 || static_cast<unsigned long long>(entry) >= run.entries) continue;
            index = static_cast<std::size_t>(entry);
        }
        if (run.kind != PanelRowKind::Tiles) return run.at + index;
        return run.at + index / static_cast<std::size_t>(std::max(1, run.perLine));
    }
    return std::nullopt;
}

// Calls `visit` with the index of every row that belongs to no run.
template <typename Visit>
void forEachRowOutsideRuns(std::size_t rowCount, const std::vector<PanelListRun>& runs, Visit visit) {
    std::size_t index = 0;
    for (const auto& run : runs) {
        for (; index < run.at && index < rowCount; ++index) visit(index);
        index = std::max(index, run.at + run.rowCount());
    }
    for (; index < rowCount; ++index) visit(index);
}

inline constexpr float kPanelWrappedNoteLineHeight = 20.0F;
inline constexpr float kPanelWrappedNoteTopPad = 2.0F;
inline constexpr float kPanelWrappedNoteBottomPad = 6.0F;

// A video's tag at the left of a note about it (PanelRow::video), on the
// note's first line, and how far the note's text then stands in.
inline constexpr float kPanelNoteTagWidth = 28.0F;
inline constexpr float kPanelNoteTagHeight = 18.0F;
inline constexpr float kPanelNoteTagIndent = 38.0F;

// `indent` is the note's own (PanelRow::noteIndent), in 96-DPI units.
inline OverlayRect panelWrappedNoteTextBox(const OverlayRect& row, float scale, float indent = 0.0F) {
    const float in = std::clamp(indent * scale, 0.0F, std::max(0.0F, row.width));
    return {row.x + in, row.y + kPanelWrappedNoteTopPad * scale, row.width - in,
        std::max(0.0F, row.height - (kPanelWrappedNoteTopPad + kPanelWrappedNoteBottomPad) * scale)};
}

// The tag of a note about one video, upright on its first line.
inline OverlayRect panelNoteTagBox(const OverlayRect& row, float scale) {
    const float width = std::min(kPanelNoteTagWidth * scale, std::max(0.0F, row.width));
    return {row.x, row.y + (kPanelWrappedNoteTopPad + (kPanelWrappedNoteLineHeight - kPanelNoteTagHeight) * 0.5F) * scale,
            width, kPanelNoteTagHeight * scale};
}

// A row's label after its video's tag (PanelRow::videoTag): the tag as a
// note's, then a gap, in 96-DPI units; nothing for a row without one.
inline constexpr float kPanelLabelTagSpace = 36.0F;

inline float panelLabelTagSpace(const PanelRow& row) {
    return row.videoTag && row.video >= 0 ? kPanelLabelTagSpace : 0.0F;
}

// The tag at the left of a label's box, upright in its middle.
inline OverlayRect panelLabelTagBox(const OverlayRect& label, float scale) {
    const float width = std::min(kPanelNoteTagWidth * scale, std::max(0.0F, label.width));
    const float height = std::min(kPanelNoteTagHeight * scale, std::max(0.0F, label.height));
    return {label.x, label.y + (label.height - height) * 0.5F, width, height};
}

// A browser's list whose sheet is narrower than this, in 96-DPI units, has
// two lines a video: on one, a length, a mark or two and + Add leave a title
// next to nothing.
inline constexpr float kBrowserTwoLineBelow = 480.0F;
inline constexpr float kBrowserCompactBelow = 300.0F;
inline constexpr int kSheetExpand = static_cast<int>(kSheetFaces.size());

// Asked in whole units, as the width is saved: an edge let go half a unit
// short of 480 must not have two lines until the next start and one after.
inline bool browserListInTwoLines(float sheetWidth, float scale) {
    return scale > 0.0F && std::round(sheetWidth / scale) < kBrowserTwoLineBelow;
}

// Subtitles still need two lines at narrow widths. Only video lists use
// the third, compact layout. Include the pole and scrollbar in the test.
inline bool compactVideoRow(float rowWidth, float scale) {
    return scale > 0.0F && rowWidth > 0.0F && std::round(rowWidth / scale + 26.0F) < kBrowserCompactBelow;
}

// Whether a row is an entry of a browser's list: it reaches from the sheet's
// pole to its scrollbar, on no card, with a column for its number.
inline bool panelBrowserEntry(const PanelRow& row) {
    return row.kind == PanelRowKind::Item && (row.id == SettingId::EmbyItem || row.id == SettingId::LocalItem);
}

inline bool panelEmbyVideoEntry(const PanelRow& row) {
    return row.kind == PanelRowKind::Item && row.id == SettingId::EmbyItem && row.entry == PanelEntryKind::Video;
}

inline bool panelEntryClosesVideo(const PanelRow& row) {
    return panelEmbyVideoEntry(row) && !row.addAvailable && row.playingPosition >= 0;
}

// An entry's parts, in 96-DPI units: the number's column; its Add, over the
// row's right end while the pointer is on it; a sign after its title; and the
// tile with the number of the video playing it, on a row of one line or two.
inline constexpr float kPanelEntryNumber = 52.0F;
inline constexpr float kPanelEntryAdd = 60.0F;
inline float panelEntryAddWidth(float rowWidth, float s) {
    return std::min(rowWidth, (compactVideoRow(rowWidth, s) ? 28.0F : kPanelEntryAdd) * s);
}
inline constexpr float kPanelEntrySign = 15.0F;
inline constexpr float kPanelEntryOrder = 76.0F;  // the column of what the list is sorted by
inline constexpr float kPanelEntryVideo = 22.0F;
inline constexpr float kPanelEntryVideoTall = 26.0F;
// Between two entries, or two tiles.
inline constexpr float kPanelEntrySeam = 1.0F;

struct PanelEntryLayout {
    OverlayRect face;    // the row but the seam under it
    OverlayRect number;
    OverlayRect title;
    OverlayRect value;   // at the right end, or on the second line
    OverlayRect heart;
    OverlayRect subtitles;
    OverlayRect check;
    OverlayRect video;
    OverlayRect progress;
    OverlayRect add;
    OverlayRect watched;
    OverlayRect order;   // on one line: what the list is sorted by, left of the length
};

// An entry's length and what its list is sorted by, as a local file's length
// and size stand together.
inline std::wstring panelEntryValue(const PanelRow& row) {
    if (row.order.empty()) return row.value;
    return row.value.empty() ? row.order : row.value + L"   " + row.order;
}

// What an entry of two lines says on its second: its length with what its
// list is sorted by, and what is left of one started.
inline std::wstring panelEntrySecond(const PanelRow& row) {
    std::wstring said = panelEntryValue(row);
    const std::wstring more = row.left.empty() && row.progress > 0 && !row.watched
        ? std::to_wstring(static_cast<int>(std::round(100*row.progress))) + L"%" : row.left;
    if (!said.empty() && !more.empty()) said += L"  \x00B7  ";
    return said + more;
}

// An episode's number as its column takes it: on one line, or the season over
// the episode where the two are too long for it -- "S12" and "E103".
inline std::array<std::wstring, 2> panelEntryNumberLines(const std::wstring& number, bool fits) {
    const auto episode = number.find(L'E');
    if (fits || episode == std::wstring::npos || episode == 0) return {number, std::wstring()};
    return {number.substr(0, episode), number.substr(episode)};
}

// The boxes of the browser's entry `row` in `box`, a box left out empty.
// `valueWidth` is what it says beside its title -- its value, on two lines
// panelEntrySecond -- as measured, 0 for nothing; `add` while its Add shows.
// On one line the title gives way to what stands at its right. On two it has
// the first to itself, and of the second a sign there is no whole room for is
// left out: cut, a length reads as another.
inline PanelEntryLayout panelEntryLayout(const PanelRow& row, const OverlayRect& box, float valueWidth, bool add,
                                         float scale) {
    const float s = std::max(0.0F, scale);
    PanelEntryLayout out;
    out.face = {box.x, box.y, box.width, std::max(0.0F, box.height - kPanelEntrySeam * s)};
    const bool compact = compactVideoRow(box.width, s);
    const bool two = !compact && row.twoLine && !row.lineAlone;
    const float middle = box.y + out.face.height * 0.5F;
    const float numberWidth = std::min((compact ? 27.0F : kPanelEntryNumber) * s, box.width);
    out.number = {box.x, box.y, numberWidth, out.face.height};
    if (row.playingPosition >= 0 && numberWidth >= 24.0F * s) {
        const float width = std::min(numberWidth, 26.0F * s);
        out.video = {box.x + (numberWidth - width) * 0.5F, middle - 9.0F * s, width, 18.0F * s};
    }
    const float left = out.number.right() + (compact ? 4.0F : 6.0F) * s;
    const bool embyVideo = panelEmbyVideoEntry(row);
    const bool ordered = !compact && !two && row.orderName && row.entry != PanelEntryKind::Folder;
    const float addWidth = add || (compact && row.watched) || (!embyVideo && !compact && !two && row.entry == PanelEntryKind::Video)
        ? panelEntryAddWidth(box.width, s) : 0.0F;
    out.add = {box.right() - addWidth, box.y, addWidth, out.face.height};
    float right = out.add.x - (compact ? 3.0F : 8.0F) * s;
    const float sign = kPanelEntrySign * s;
    const std::array<std::pair<bool, OverlayRect*>, 3> signs{{
        {row.favorite, &out.heart}, {!row.tag.empty(), &out.subtitles}, {row.watched, &out.check}}};
    if (two) {
        const float top = middle - 20.5F * s;
        out.title = {left, top, std::max(0.0F, right - left), 22.0F * s};
        const float line = top + 22.0F * s, height = 19.0F * s;
        float next = left;
        if (valueWidth > 0.0F && right > left) {
            out.value = {left, line, std::min(valueWidth, right - left), height};
            next = out.value.right() + 8.0F * s;
        }
        for (const auto& [shown, place] : signs) {
            if (!shown || next + sign > right) continue;
            *place = {next, line + (height - sign) * 0.5F, sign, sign};
            next += sign + 8.0F * s;
        }
    } else {
        const bool showProgress = !compact && !row.watched && row.progress > 0.0F;
        const bool shareLength = embyVideo && (showProgress || ordered);
        if (shareLength) right = box.right() - 8.0F * s;
        if (valueWidth > 0.0F && right > left) {
            const float width = std::min(valueWidth, (right - left) * (!compact ? 0.5F : row.order.empty() ? 0.37F : 0.45F));
            if (!shareLength || !add) out.value = {right - width, box.y, width, out.face.height};
            right -= width + 8.0F * s;
        }
        if (shareLength || ordered) right = std::min(right, box.right() - (kPanelEntryAdd + 8.0F) * s);
        // At one place down the list, whatever the length beside it.
        if (ordered) {
            const float width = std::min(kPanelEntryOrder * s, std::max(0.0F, right - left));
            out.order = {right - width, box.y, width, out.face.height};
            right -= width + 8.0F * s;
        }
        if (showProgress && right - left >= 160.0F * s) {
            out.watched = {right - 48.0F * s, box.y, 48.0F * s, out.face.height};
            right -= 58.0F * s;
        }
        for (auto it = signs.rbegin(); !compact && it != signs.rend(); ++it) {
            if (!it->first || right - left < sign + 36.0F * s) continue;
            *it->second = {right - sign, middle - sign * 0.5F, sign, sign};
            right -= sign + 9.0F * s;
        }
        out.title = {left, box.y, std::max(0.0F, right - left), out.face.height};
    }
    if (compact && row.watched) out.check = out.add;
    if (row.progress > 0.0F && out.title.visible()) {
        const auto& span = out.watched.visible() ? out.watched : out.title;
        out.progress = {span.x, out.face.bottom() - 2.0F * s, span.width, 2.0F * s};
    }
    return out;
}

// Where a row of the subtitle browser has what it says, in 96-DPI units:
// the gap after the time, and on a row of two lines each line's height.
inline constexpr float kPanelTimedLineGap = 12.0F;
inline constexpr float kPanelTimedLineHeight = 21.0F;

struct PanelTimedLine {
    OverlayRect time;    // the row's height
    OverlayRect text;    // the row's height
    OverlayRect first;   // on two lines: the upper, and the one under it
    OverlayRect second;
};

// The boxes of the subtitle browser's row `row`, its time in a column of
// `leadWidth`. The two lines stand together in the row's middle.
inline PanelTimedLine panelTimedLine(const OverlayRect& row, float leadWidth, float scale) {
    const float s = std::max(0.0F, scale);
    PanelTimedLine boxes;
    boxes.time = {row.x + 8.0F * s, row.y, std::min(leadWidth * s, std::max(0.0F, row.width - 16.0F * s)), row.height};
    const float left = boxes.time.right() + kPanelTimedLineGap * s;
    boxes.text = {left, row.y, std::max(0.0F, row.right() - 8.0F * s - left), row.height};
    const float height = kPanelTimedLineHeight * s;
    boxes.first = {left, row.y + row.height * 0.5F - height, boxes.text.width, height};
    boxes.second = {left, row.y + row.height * 0.5F, boxes.text.width, height};
    return boxes;
}

// The label's text in its box: right of the tag, if it has one.
inline OverlayRect panelLabelTextBox(const PanelRow& row, const OverlayRect& label, float scale) {
    const float in = std::min(panelLabelTagSpace(row) * scale, std::max(0.0F, label.width));
    return {label.x + in, label.y, label.width - in, label.height};
}

// Whether a row stands on a card when the sheet has them (PanelMetrics::
// cards): every row of the content but a header and one that asks for none.
// The layout counts the pinned rows by their run; a note is measured at a
// card's width or the content's by this.
inline bool panelRowStandsOnCard(const PanelRow& row) {
    return !row.pinned && !row.offCard && row.kind != PanelRowKind::Header;
}

// Of the videos a tab has a card for, by their places on the screen, the
// one whose card it shows: the one chosen while it is among them, else the
// first. -1 for none.
inline int panelShownVideo(const std::vector<int>& positions, int chosen) {
    if (positions.empty()) return -1;
    return std::find(positions.begin(), positions.end(), chosen) != positions.end() ? chosen : positions.front();
}

// The Selected video header over those cards. With two or more it carries their
// tags (V1, V2...) as a switch at its right, `tileParams` the place each
// stands for and the one shown chosen; the tab shows that one's card alone,
// and the header says that video's name.
inline PanelRow& panelVideosHeader(PanelRowAppender& add, const std::vector<int>& positions, int shown,
                                   std::wstring name = {}) {
    PanelRow& row = add.header(L"Selected video");
    row.value = std::move(name);
    if (positions.size() < 2) return row;
    row.id = SettingId::SettingsVideo;
    for (const int position : positions) {
        if (position == shown) row.selected = static_cast<int>(row.options.size());
        row.options.push_back(L"V" + std::to_wstring(position + 1));
        row.tileParams.push_back(position);
    }
    return row;
}

// ---------------------------------------------------------------------------
// The settings window's search (App::buildSettingsSearchRows)

// A character as the search compares it: a letter in lower case, and a
// full-width one, as an input method may give, as its ASCII one.
inline wchar_t panelSearchFold(wchar_t c) {
    if (c >= 0xFF01 && c <= 0xFF5E) c = static_cast<wchar_t>(c - 0xFF01 + 0x21);
    else if (c == 0x3000) c = L' ';
    if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    return c;
}

inline std::wstring panelSearchFolded(std::wstring_view text) {
    std::wstring folded(text);
    for (auto& c : folded) c = panelSearchFold(c);
    return folded;
}

// What a search box's text looks for: folded, without the spaces at its
// ends; empty for nothing.
inline std::wstring panelSearchQuery(std::wstring_view typed) {
    const std::wstring folded = panelSearchFolded(typed);
    const auto first = folded.find_first_not_of(L" \t");
    if (first == std::wstring::npos) return {};
    const auto last = folded.find_last_not_of(L" \t");
    return folded.substr(first, last - first + 1);
}

// Whether a search lists a row: one that sets something -- a switch, a
// choice, a slider, buttons, an action's keys, the equalizer -- with a
// name, or buttons to name it by; not a note or a header, which only say,
// unless the header has a button.
inline bool panelSearchable(const PanelRow& row) {
    switch (row.kind) {
    case PanelRowKind::Header:
        return row.headerButton && !row.options.empty();
    case PanelRowKind::Toggle:
    case PanelRowKind::Choice:
    case PanelRowKind::Slider:
    case PanelRowKind::Shortcut:
        return !row.label.empty();
    case PanelRowKind::Buttons:
    case PanelRowKind::Equalizer:
        return !row.label.empty() || !row.options.empty();
    default:
        return false;
    }
}

// Whether a query (panelSearchQuery) is in what a row says of itself: its
// name, what it says under it, its hint, its options or captions -- a Keys
// row's keys among them -- and the keys in its caps.
inline bool panelSearchMatches(const PanelRow& row, const std::wstring& query) {
    if (query.empty()) return false;
    const auto in = [&](const std::wstring& text) {
        return !text.empty() && panelSearchFolded(text).find(query) != std::wstring::npos;
    };
    if (in(row.label) || in(row.description) || in(row.hint) || in(row.trailingButton)) return true;
    return std::any_of(row.options.begin(), row.options.end(), in) || std::any_of(row.keys.begin(), row.keys.end(), in);
}

// A row's name in a result: its label, or for buttons or the equalizer's
// bands without one the caption the query is in, else their first. A
// header's button goes by its caption; the header is named before it.
inline std::wstring panelSearchName(const PanelRow& row, const std::wstring& query) {
    if (!row.label.empty() && !row.headerButton) return row.label;
    for (const auto& option : row.options) {
        if (!option.empty() && !query.empty() && panelSearchFolded(option).find(query) != std::wstring::npos) {
            return option;
        }
    }
    for (const auto& option : row.options) {
        if (!option.empty()) return option;
    }
    return {};
}

// What a hit on a row means: a Tiles row has one item per tile, an
// Equalizer row one per band.
inline int panelRowParam(const PanelRow& row, int part) {
    // A header's switch, as tiles, has one per segment (panelVideosHeader).
    const bool switched = row.kind == PanelRowKind::Header && !row.tileParams.empty();
    if (row.kind != PanelRowKind::Tiles && row.kind != PanelRowKind::Equalizer && !switched) return row.param;
    if (part < 0 || static_cast<std::size_t>(part) >= row.tileParams.size()) return -1;
    return row.tileParams[static_cast<std::size_t>(part)];
}

struct PanelMediaDetailGeometry {
    OverlayRect poster, title, metadata, mediaInfo, overview;
    OverlayRect picture, original;
    std::array<OverlayRect, 7> actions{};
    float height{};
    bool stacked{};
    // How wide the synopsis' column is, whether or not there is one.
    float words{};
};

// Font-free fallback for the time before DWrite is ready.
// One em per code unit deliberately reserves more than ordinary Latin text.
inline float panelMediaTextHeight(const std::wstring& value, float width, float fontSize, float lineHeight) {
    if (value.empty() || width <= 0.0F) return 0.0F;
    const float capacity = std::max(1.0F, std::floor(width / std::max(1.0F, fontSize)));
    float lines = 1.0F, used = 0.0F;
    for (const wchar_t c : value) {
        if (c == L'\r') continue;
        if (c == L'\n') { lines += 1.0F; used = 0.0F; continue; }
        if (used >= capacity) { lines += 1.0F; used = 0.0F; }
        used += 1.0F;
    }
    return lines * lineHeight;
}

// The strip at the sheet's right edge that its scrollbar has to be held by,
// in 96-DPI units: a browser's entries and pictures end at it.
inline constexpr float kPanelScrollStrip = 14.0F;

inline constexpr float kPanelTitlePageWide = 820.0F;
inline constexpr float kPanelTitlePageInset = 10.0F;
inline constexpr float kPanelOverviewLine = 25.0F;
inline constexpr float kPanelOverviewLines = 4.0F;

inline bool panelTitlePageIsWide(float width, float scale) {
    return scale > 0.0F && width >= kPanelTitlePageWide * scale;
}

// The primary action stays with the title. On a docked sheet the remaining
// actions and synopsis use the full width below the portrait.
inline PanelMediaDetailGeometry panelTitlePageLayout(const PanelRow& row, const OverlayRect& rowBox, float s) {
    PanelMediaDetailGeometry result;
    const auto& detail = row.mediaDetail;
    const bool wide = panelTitlePageIsWide(rowBox.width, s);
    result.stacked = !wide;
    const bool slim = rowBox.width < 294*s;
    const float edge = wide ? kPanelTitlePageInset*s : 0.0F;
    const float left = rowBox.x + edge, top = rowBox.y + (wide ? 15 : 9)*s;
    const float room = std::max(0.0F, rowBox.width - kPanelScrollStrip*s - edge);
    const float poster = detail.posterKey.empty() ? 0.0F : std::min((wide ? 154 : slim ? 66 : 90)*s, room*.32F);
    result.poster = {left, top, poster, poster*1.5F};
    const float offset = poster > 0 ? poster + (wide ? 20 : 10)*s : 0.0F;
    const float tx = left + offset, available = std::max(0.0F, room - offset);
    result.title = {tx, top, available, (wide ? 39 : slim ? 21 : 26)*s};
    result.original = {tx, result.title.bottom(), available, (detail.original.empty() && detail.rating.empty() ? 0 : wide ? 27 : 20)*s};
    result.metadata = {tx, wide ? result.title.bottom() : result.original.bottom(), available, (wide ? 27 : slim ? 20 : 39)*s};

    result.words = wide ? std::min(available, 560*s) : room;
    const float bodyX = wide ? tx : left;
    const auto height = [&](int slot, const std::wstring& text, float line) {
        if (text.empty()) return 0.0F;
        const float measured = detail.measuredTextHeights[slot];
        if (std::abs(detail.measuredTextWidth - result.words) < .5F && std::abs(detail.measuredScale - s) < .001F &&
            std::isfinite(measured) && measured > 0.0F) return measured;
        return panelMediaTextHeight(text, result.words, 13*s, line*s);
    };
    const auto words = [&](float y) {
        const float whole = height(2, detail.overview, 19);
        const float collapsed = (wide ? 4 : detail.series ? 2 : 3)*19*s;
        result.overview = {bodyX, y, result.words, detail.expanded ? whole : std::min(whole, collapsed)};
        const float technical = height(1, detail.mediaInfo, 20);
        result.mediaInfo = {bodyX, result.overview.bottom() + (technical > 0 ? 6*s : 0), result.words, technical};
        return result.mediaInfo.bottom();
    };
    const auto has = [&](std::size_t slot) { return slot < row.options.size() && !row.options[slot].empty(); };
    const float gap = detail.series ? 6*s : 2*s, h = 32*s;
    float y = wide ? std::max(top + 199*s, words(result.metadata.bottom() + 6*s) + 12*s)
                   : std::max(result.metadata.bottom() + 5*s, result.poster.bottom() - h);
    float x = tx;
    if (has(0)) {
        const float dropdown = has(1) ? std::min(26*s, available*.22F) : 0;
        result.actions[0] = {tx, y, std::max(0.0F, std::min(190*s, available - dropdown - (has(1) ? gap : 0))), h};
        x = result.actions[0].right() + gap;
        if (has(1)) {
            result.actions[1] = {x, y, dropdown, h};
            x += dropdown + gap;
        }
    }
    if (!wide) {
        y = words(std::max(result.poster.bottom(), y + h) + 8*s) + 7*s;
        x = left;
    }
    const float free = std::max(0.0F, left + room - x);
    const auto slots = detail.series ? std::array{5, 6, 3, 4, 2} : std::array{3, 4, 5, 6, 2};
    const std::array<float, 7> widths{0, 0, detail.series ? 28.0F : 83.0F, detail.series ? 86.0F : 68.0F, 26,
                                      detail.series && slim ? 34.0F : 86.0F, 76};
    float total = 0;
    int count = 0;
    for (int i : slots) if (has(i)) { total += widths[i]*s; ++count; }
    const float ratio = total > 0 ? std::clamp((free - gap*(count - 1))/total, 0.0F, 1.0F) : 0;
    for (int i : slots) if (has(i)) {
        const float width = widths[i]*s*ratio;
        result.actions[i] = {x, y, width, h};
        x += width + gap;
    }
    result.height = std::max(result.poster.bottom(), y + (count > 0 || wide ? h : 0)) - rowBox.y + 10*s;
    if (wide && !detail.backdropKey.empty()) result.picture = {rowBox.x + rowBox.width*.38F, rowBox.y, rowBox.width*.62F, result.height};
    return result;
}

// All rectangles are in pixels and share the same source for paint and hit
// testing. rowBox.height is ignored; the content determines the row's height.
inline PanelMediaDetailGeometry panelMediaDetailLayout(const PanelRow& row, const OverlayRect& rowBox,
                                                       float scale) {
    PanelMediaDetailGeometry result;
    if (!std::isfinite(scale) || !std::isfinite(rowBox.width) || scale <= 0.0F || rowBox.width <= 0.0F) return result;
    const auto& detail = row.mediaDetail;
    if (detail.compactActions) return panelTitlePageLayout(row, rowBox, scale);
    // A person's: the picture beside the words, a small one in a sheet beside
    // a video. The name is the page's own, in its heading.
    const float s = scale, width = rowBox.width;
    const bool narrow = width < 680.0F * s;
    const float top = rowBox.y + 12.0F * s;
    const float posterWidth = narrow ? std::min(96.0F * s, width * 0.4F) : 160.0F * s;
    result.poster = {rowBox.x, top, posterWidth, posterWidth * 1.5F};
    const float textX = result.poster.right() + (narrow ? 16.0F : 32.0F) * s;
    const float textWidth = std::max(0.0F, std::min(rowBox.right() - textX, 760.0F * s));
    result.words = textWidth;
    float y = top;
    const bool measured = std::abs(detail.measuredTextWidth - textWidth) < 0.5F &&
                          std::abs(detail.measuredScale - s) < 0.001F;
    const auto textHeight = [&](std::size_t index, const std::wstring& value, float size, float line) {
        if (value.empty()) return 0.0F;
        const float known = detail.measuredTextHeights[index];
        if (measured && std::isfinite(known) && known > 0.0F) return known;
        return panelMediaTextHeight(value, textWidth, size * s, line * s);
    };
    const auto block = [&](OverlayRect& box, float height, float gap) {
        if (height <= 0.0F) return;
        box = {textX, y, textWidth, height};
        y += height + gap * s;
    };
    block(result.metadata, textHeight(0, detail.metadata, 16.0F, kPanelOverviewLine), 10.0F);
    const float overviewHeight = textHeight(2, detail.overview, 16.0F, kPanelOverviewLine);
    block(result.overview, detail.expanded ? overviewHeight
                                           : std::min(kPanelOverviewLines * kPanelOverviewLine * s, overviewHeight), 10.0F);
    if (row.options.size() > 2 && !row.options[2].empty()) {
        result.actions[2] = {textX, y, std::min(112.0F * s, textWidth), 32.0F * s};
        y += 40.0F * s;
    }
    result.height = std::max(y, result.poster.bottom()) - rowBox.y + 12.0F * s;
    return result;
}

struct PanelRowGeometry {
    OverlayRect row;
    // The switch of a Toggle row, the rail band of a Slider row.
    OverlayRect control;
    // Segments or buttons.
    std::vector<OverlayRect> parts;
    // Item: slot zero. Tiles: slots match parts/tileParams, including
    // empty rectangles for entries without an Add action.
    std::vector<OverlayRect> addParts;
    OverlayRect trailing;
    PanelMediaDetailGeometry mediaDetail;
    // A Choice or Buttons row laid out compact: its label's box and a
    // Buttons row's value's, beside the controls or on the line above them.
    bool compact{};
    // A Buttons row's value between its minus and its plus (PanelRow::stepper).
    bool stepper{};
    OverlayRect label;
    OverlayRect value;
    // A row's description (PanelRow::description) under its label; a
    // switch's label then has its line in `label` too.
    OverlayRect description;
};

// A row's description (PanelRow::description), in 96-DPI units: its lines,
// the label's line over them, and the room above the label and under the
// description, which leaves the words as far from the row's edges as the
// label of a row without one.
inline constexpr float kPanelDescriptionLineHeight = 18.0F;
inline constexpr float kPanelDescriptionLabelLine = 22.0F;
inline constexpr float kPanelDescriptionPad = 6.0F;

// A description's height wrapped `width` wide: as measured at that width,
// or estimated until DirectWrite is ready; nothing for a row without one.
inline float panelDescriptionHeight(const PanelRow& row, float width, float scale) {
    if (row.description.empty() || !(width > 0.0F)) return 0.0F;
    if (std::abs(row.measuredDescriptionWidth - width) < 0.5F && std::abs(row.measuredDescriptionScale - scale) < 0.001F &&
        std::isfinite(row.measuredDescriptionHeight) && row.measuredDescriptionHeight > 0.0F) {
        return row.measuredDescriptionHeight;
    }
    return panelMediaTextHeight(row.description, width, 12.0F * scale, kPanelDescriptionLineHeight * scale);
}

// The height of a row with its control at the right, `base` without a
// description: with one, no less than the label's line and the description
// wrapped `width` wide under it, with room above and under.
inline float panelDescribedHeight(float base, const PanelRow& row, float width, float scale) {
    if (row.description.empty()) return base;
    return std::max(base, (2.0F * kPanelDescriptionPad + kPanelDescriptionLabelLine) * scale +
                              panelDescriptionHeight(row, width, scale));
}

// A described row's label line and its description under it, in the label's
// column at `x`, `width` wide, the two together upright in the row's middle.
inline void panelDescribe(PanelRowGeometry& geometry, const PanelRow& row, float x, float width, float scale) {
    if (row.description.empty()) return;
    const float column = std::max(0.0F, width);
    const float words = panelDescriptionHeight(row, column, scale);
    const float line = kPanelDescriptionLabelLine * scale;
    const float top = geometry.row.y + std::max(0.0F, (geometry.row.height - line - words) * 0.5F);
    geometry.label = {x, top, column, line};
    geometry.description = {x, top + line, column, words};
}

// A card the settings window's rows stand on (PanelMetrics::cards), or the
// video sets' each set does: its box and the rows on it, `first` up to
// `end`; `current` when one of them is (PanelRow::current), edged in the
// accent.
struct PanelCard {
    OverlayRect box;
    std::size_t first{};
    std::size_t end{};
    bool current{};
};

struct PanelLayout {
    OverlayRect sheet;
    OverlayRect header;
    OverlayRect close;
    OverlayRect minimize;
    OverlayRect expand;
    bool fullEmby{};
    bool noPlayer{};
    bool docked{};
    bool framed{};
    // Only the docked sheet has a resize grip. Empty players have no pane to label.
    OverlayRect pole;
    std::vector<OverlayRect> faceTabs;
    bool faceSigns{};
    bool faceWord{};
    OverlayRect note;
    OverlayRect windowButtons;
    // Of a page that fills the window: the pinned toolbar that stands on the
    // upper line (PanelRow::strip), its Back left of the tabs and its other
    // keys right of them, and which row it is. -1 where it has no room there
    // and lies with the pinned rows.
    OverlayRect stripBack;
    OverlayRect stripKeys;
    int stripRow{-1};
    // The column of tabs down the settings window's left, top to bottom, and
    // one rectangle per tab in it; the header, the content and the rows take
    // the rest of the width. Empty for a sheet without tabs.
    OverlayRect tabColumn;
    std::vector<OverlayRect> tabs;
    // The search box over the tabs (PanelMetrics::tabSearch) and its clear
    // button inside its right end; empty without them.
    OverlayRect search;
    OverlayRect searchClear;
    // The settings window's own caption strip across its top, as the
    // player's: the title at its left and `close` square at its right end.
    // Empty for the sheet over the videos.
    OverlayRect caption;
    OverlayRect captionTitle;
    // The band of pinned rows under the header, and how
    // many of the leading rows lie in it; empty and zero when none do, or
    // when they would take more than half of the room below the header.
    OverlayRect pinned;
    std::size_t pinnedRows{};
    OverlayRect content;
    // What of it is painted: down to the window's foot while the bar over it
    // is only part there (SheetFrame::paintFoot), else the same.
    OverlayRect shown;
    // The strip at the content's right edge that takes the scrollbar; empty
    // when everything fits.
    OverlayRect scrollbar;
    std::vector<PanelRowGeometry> rows;
    // The cards down the content, scrolled with their rows; empty for a
    // sheet laid out without them.
    std::vector<PanelCard> cards;
    float contentHeight{};
    // The content's height with the bar over its foot, whether or not the bar
    // is up: how far the rows scroll and where their middle is go by it, so
    // that they stay where they are as the bar comes and goes. The content's
    // own height where no bar comes over it.
    float steadyHeight{};
    float maxScroll{};
    // The scroll the rows were laid out with, clamped.
    float scroll{};
};

// The scrollbar's thumb: as tall as the share of the content seen with the
// bar up, at least 24 px, placed by the scroll. By that share even while the
// bar is away and the track is longer: what scrolls goes by it too, and the
// thumb always has the way to go. The whole strip's width, for hitting.
inline OverlayRect panelScrollThumb(const PanelLayout& layout, float scale) {
    if (!layout.scrollbar.visible() || layout.maxScroll <= 0.0F || layout.contentHeight <= 0.0F) return {};
    const float track = layout.scrollbar.height;
    const float height = std::min(track, std::max(24.0F * std::max(0.0F, scale),
                                                  track * layout.steadyHeight / layout.contentHeight));
    const float y = layout.scrollbar.y + (track - height) * std::clamp(layout.scroll / layout.maxScroll, 0.0F, 1.0F);
    return {layout.scrollbar.x, y, layout.scrollbar.width, height};
}

// The scroll that puts the thumb's top at `thumbTop`: dragging the thumb.
inline float panelScrollForThumbTop(const PanelLayout& layout, float scale, float thumbTop) {
    const OverlayRect thumb = panelScrollThumb(layout, scale);
    if (!thumb.visible()) return 0.0F;
    const float travel = layout.scrollbar.height - thumb.height;
    if (travel <= 0.0F) return 0.0F;
    return std::clamp((thumbTop - layout.scrollbar.y) / travel, 0.0F, 1.0F) * layout.maxScroll;
}

// A video being played, marked on the scrollbar where the list shows it:
// `y` is the mark's middle, `position` the video's place on the screen
// (0 for V1), whose colour it is drawn in, and `scroll` the scroll that
// shows its row in the middle of the list.
struct PanelScrollMark {
    float y{};
    int position{};
    float scroll{};
};

// The scroll that brings the row `row`'s middle to the content's, as far as
// the list's ends let it.
inline float panelScrollCentring(const PanelLayout& layout, std::size_t row) {
    const OverlayRect& box = layout.rows[row].row;
    const float middle = box.y - layout.content.y + layout.scroll + box.height * 0.5F;
    return std::clamp(middle - layout.steadyHeight * 0.5F, 0.0F, layout.maxScroll);
}

// Whether the row `row` is in view: its middle within the content, where the
// list scrolls. A pinned row always is; one not laid out never.
inline bool panelRowInView(const PanelLayout& layout, std::size_t row) {
    if (row >= layout.rows.size()) return false;
    if (row < layout.pinnedRows) return true;
    const OverlayRect& box = layout.rows[row].row;
    const float middle = box.y + box.height * 0.5F;
    return middle >= layout.content.y && middle <= layout.content.bottom();
}

// The scroll that follows a video to the middle of the list: of the rows
// showing it, `rows`, the one nearest where the list is, as far as the
// list's ends let it. None where no row of them scrolls -- none laid out,
// or only pinned ones, which show it already.
inline std::optional<float> panelFollowScroll(const PanelLayout& layout, const std::vector<std::size_t>& rows) {
    std::optional<float> best;
    for (const std::size_t row : rows) {
        if (row < layout.pinnedRows || row >= layout.rows.size()) continue;
        const float scroll = panelScrollCentring(layout, row);
        if (!best || std::abs(scroll - layout.scroll) < std::abs(*best - layout.scroll)) best = scroll;
    }
    return best;
}

// Where the scrollbar marks the row `row`: the thumb's middle once that row
// is scrolled to the middle of the content, so a press on the mark, which
// brings the thumb's middle under the pointer, shows the row. Negative for
// a pinned row, one not laid out, or a sheet with nothing to scroll.
inline float panelScrollMarkY(const PanelLayout& layout, std::size_t row, float scale) {
    const OverlayRect thumb = panelScrollThumb(layout, scale);
    if (!thumb.visible() || row < layout.pinnedRows || row >= layout.rows.size()) return -1.0F;
    const float travel = std::max(0.0F, layout.scrollbar.height - thumb.height);
    return layout.scrollbar.y + travel * (panelScrollCentring(layout, row) / layout.maxScroll) + thumb.height * 0.5F;
}

// A press at `y` on the scrollbar: how far below the thumb's top the
// pointer holds it while it is dragged. On a mark, or within a few pixels
// of one, the thumb goes where that mark's row is in the middle exactly --
// a pixel of a long list's track is many rows. Else on the thumb it is
// held where it was pressed, and on the track by its middle.
inline float panelThumbGrab(const PanelLayout& layout, float scale, float y,
                            const std::vector<PanelScrollMark>& marks) {
    const OverlayRect thumb = panelScrollThumb(layout, scale);
    const PanelScrollMark* nearest = nullptr;
    for (const auto& mark : marks) {
        const float distance = std::abs(mark.y - y);
        if (distance <= 5.0F * scale && (!nearest || distance < std::abs(nearest->y - y))) nearest = &mark;
    }
    if (nearest && thumb.visible() && layout.maxScroll > 0.0F) {
        const float travel = std::max(0.0F, layout.scrollbar.height - thumb.height);
        return y - (layout.scrollbar.y + travel * (nearest->scroll / layout.maxScroll));
    }
    return y >= thumb.y && y <= thumb.bottom() ? y - thumb.y : thumb.height * 0.5F;
}

// 96-DPI metrics.
struct PanelMetrics {
    float pad{20.0F};
    float headerRow{44.0F};
    float noteRow{30.0F};
    float toggleRow{44.0F};
    float itemRow{40.0F};
    // Its two lines (PanelRow::twoLine) and 5 under them; a browser's entry's.
    float itemTwoLineRow{60.0F};
    float entryTwoLineRow{48.0F};
    // A browser's page's name over its list, with the way there and Back
    // (PanelRow::crumb), and its header over a section (PanelRow::section).
    float headingRow{64.0F};
    float sectionRow{44.0F};
    float sliderRow{62.0F};
    float sliderBand{24.0F};
    float buttonsRow{46.0F};
    float labelLine{24.0F};
    float segment{34.0F};
    float segmentGap{6.0F};
    // A switch as wide and tall as a menu's (PanelMenuMetrics).
    float switchWidth{40.0F};
    float switchHeight{20.0F};
    float trailingSize{32.0F};
    float bottomPad{24.0F};
    int segmentsPerLine{3};
    float tileGap{8.0F};
    // Under a picture: a name alone; a line of it over a line of what else
    // there is to say; and a name of up to two lines over that.
    float tileLine{24.0F};
    float tileTwoLines{40.0F};
    float tileThreeLines{62.0F};
    float tabColumnWidth{200.0F};
    float tabInset{10.0F};    // between the tabs and the column's sides
    float tabHeight{40.0F};
    float tabGap{4.0F};
    // The settings window's header, under a caption strip of its own, its
    // first tab level with it (settingsPanelLayoutInto).
    float windowHeaderHeight{48.0F};
    // A search box at the top of the tabs' column, level with the header, the
    // tabs under it (PanelLayout::search); its clear button at its right end
    // while it holds anything.
    bool tabSearch{};
    bool tabSearchClear{};
    float tabSearchHeight{36.0F};
    // The settings window's rows on cards, as Windows' own settings: the
    // rows between two headers on one card, inset from its sides, and each
    // header a title over its card. The pinned rows stand on none.
    bool cards{};
    float cardPad{16.0F};        // between a card's sides and its rows
    float cardEdge{4.0F};        // above its first row and under its last
    float cardGap{12.0F};        // under a card, and above one the content starts with
    float cardHeaderRow{36.0F};  // a header over a card
    float cardRadius{8.0F};
    float textFieldRow{60.0F};
    float textFieldHeight{40.0F};
    float shortcutRow{40.0F};
    float shortcutKeyWidth{104.0F};
    float shortcutKeyHeight{28.0F};
    // The settings window's Choice and Buttons rows: each segment or button
    // as wide as its caption, not a share of the row. They stand at the
    // row's right with the label at its left, as a toggle's switch does,
    // when all of them fit there; else on lines of their own under the
    // label, from the left. A Choice row's segments are joined in a track.
    bool compactControls{};
    float compactRow{44.0F};
    float compactTrack{32.0F};
    float compactInset{3.0F};
    float compactSegmentGap{2.0F};
    // As tall as the track, a drop-down's box and a spin box beside them.
    float compactButton{32.0F};
    float compactCaptionPad{14.0F};
    float compactSegmentMinimum{56.0F};
    float compactButtonMinimum{64.0F};
    float compactLabelGap{24.0F};
    float compactValueGap{12.0F};
    float compactLineGap{6.0F};
    // Above and under a toolbar that scrolls with the rows, and under the
    // last of those pinned over them (panelToolbarRow).
    float toolbarPad{6.0F};
    // Between two of its tiles, and two lines of them; the least either side
    // of what one says, and how wide one with a sign alone is.
    float toolbarSeam{2.0F};
    float toolbarCaptionPad{6.0F};
    float toolbarSign{40.0F};
    // From this width on its tiles do not share all of the line, but grow by
    // no more than this each.
    float toolbarWide{900.0F};
    float toolbarGrowth{40.0F};
    // Either side of what one says on the sheet's upper line (PanelRow::strip).
    float stripCaptionPad{10.0F};
    // A drop-down's box at the row's right: as wide as its widest option
    // with the padding and the chevron, but no narrower than the minimum
    // and no wider than its share of the row. The two pads and the chevron
    // are as wide as a list's tick column, inset and card padding
    // (PanelMenuMetrics), so the list hung from the box is the box's width.
    float dropDownHeight{32.0F};
    float dropDownMinimum{150.0F};
    float dropDownShare{0.55F};
    float dropDownPad{12.0F};
    float dropDownChevron{34.0F};
    // A spin box's at the row's right, as high as a drop-down's box, its
    // arrows in a column at its right end.
    float spinBoxWidth{96.0F};
    float spinBoxArrows{26.0F};
    // A graphic equalizer: the line of values over its sliders, the line of
    // captions under them, and the gap that sets the leading bands apart.
    float equalizerRow{236.0F};
    float equalizerValueLine{26.0F};
    float equalizerCaptionLine{30.0F};
    float equalizerApartGap{24.0F};
};

// The separate F5 window uses a narrower tab column and compact cards.
// Keep these out of the metrics used for the overlaid browsers.
inline PanelMetrics settingsWindowMetrics() {
    PanelMetrics metrics{};
    metrics.compactControls = true;
    metrics.cards = true;
    metrics.tabColumnWidth = 184.0F;
    metrics.tabHeight = 32.0F;
    metrics.tabGap = 3.0F;
    metrics.tabSearchHeight = 30.0F;
    metrics.cardPad = 14.0F;
    metrics.cardGap = 9.0F;
    metrics.cardEdge = 0.0F;
    metrics.cardHeaderRow = 32.0F;
    metrics.tabInset = 9.0F;
    metrics.compactRow = 40.0F;
    metrics.toggleRow = 40.0F;
    metrics.compactButton = 26.0F;
    metrics.dropDownHeight = 26.0F;
    return metrics;
}

// The width of the column of tabs down a sheet `sheetWidth` wide: what the
// metrics ask, but never more than half of the sheet.
inline float panelTabColumnWidth(float sheetWidth, float scale, const PanelMetrics& m = {}) {
    if (m.compactControls && scale > 0) {
        const float w = sheetWidth / scale;
        const float tabs = w < 400 ? 87.0F : w < 525 ? 116.0F : w < 675 ? 148.0F : m.tabColumnWidth;
        return std::min(tabs * scale, std::max(0.0F, sheetWidth) * 0.5F);
    }
    return std::clamp(m.tabColumnWidth * std::max(0.0F, scale), 0.0F, std::max(0.0F, sheetWidth) * 0.5F);
}

// The sheet header shares its top line with the window caption.
struct SheetFrame {
    // How wide each tab's word is, in pixels, and which face is shown.
    std::vector<float> tabWords;
    int face{};
    // Filling the window, with nothing playing: the tabs stand on the upper
    // line where they have room there.
    bool wholePage{};
    bool fullEmby{};
    bool noPlayer{};
    // Where the sheet ends now, and where it ends with the bar up, from the
    // window's top.
    float foot{};
    float steadyFoot{};
    // How far down its rows are painted while the bar fades over them, where
    // that is further than it ends: they are seen through it.
    float paintFoot{};
    // The widest its rows get, in 96-DPI units, under the tabs: a form reads
    // badly across a whole window. 0 for the sheet's own width.
    float column{};
    // Width and line count are known before the transcript's visible rows are filled.
    const SubtitleList* transcript{};
};

// 96-DPI metrics of the frame.
struct SheetFrameMetrics {
    float pole{12.0F};
    float tabsRow{36.0F};
    float hideKey{46.0F};
    // From the content edge to the first tab, and from the last to the sheet's edge.
    float tabsInset{14.0F};
    float tabsEnd{16.0F};
    // Between two words; more of it is left at the end.
    float wordGapLeast{10.0F};
    float wordGapMost{26.0F};
    // The widest a tab's sign gets, and the narrowest beside the chosen one's
    // word: with less than that for them, it is a sign like them.
    float sign{48.0F};
    float signLeast{24.0F};
    // Either side of the chosen tab's word among signs.
    float signWordPad{8.0F};
    // The rows' own inset, in place of PanelMetrics::pad.
    float pad{16.0F};
};

// Where a sheet's rows stand across it: from its left edge, and how wide. A
// column (SheetFrame::column) shares the same inset as the tabs.
struct PanelRowsSpan {
    float left{};
    float width{};
};
inline PanelRowsSpan panelRowsSpan(float sheetWidth, float scale, float column = 0.0F, const SheetFrameMetrics& f = {}) {
    const float s = std::max(0.0F, scale);
    const float least = (f.pole + f.pad) * s;
    const float room = sheetWidth - f.pad * s;
    const float width = std::max(0.0F, room - least);
    return {least, column > 0.0F ? std::min(width, column * s) : width};
}


// Where a browser's entries and tiles stand: from the pole, or `indent`
// 96-DPI units right of it, to the scrollbar.
inline PanelRowsSpan panelListSpan(float sheetWidth, float scale, float indent = 0.0F, const SheetFrameMetrics& f = {}) {
    const float s = std::max(0.0F, scale);
    const float left = (f.pole + std::max(0.0F, indent)) * s;
    return {left, std::max(0.0F, sheetWidth - kPanelScrollStrip * s - left)};
}

inline bool browserToolbar(const PanelRow& row) {
    return row.toolbar && row.pinned && !row.strip && !row.leadAbove && (row.id == SettingId::EmbyNav || row.id == SettingId::LocalNav ||
           row.id == SettingId::EmbyToolbar || row.id == SettingId::LocalToolbar);
}

// The halves of View, numbered past the toolbar's own parts.
inline constexpr int kPanelViewList = 9, kPanelViewTiles = 10;
// The Emby toolbar's In progress: the part it is, and not where it stands
// (browserToolbarLayout).
inline constexpr std::size_t kEmbyInProgressPart = 7;
// Narrower than this a browser toolbar's key shows its sign, not its word.
inline constexpr float kBrowserSignBelow = 42.0F;

// Where a row of the sheet in its frame stands: a browser's entries, its
// tiles and a toolbar among them so; the toolbars over them, the heading and
// an information page from the pole to the sheet's edge; and any other among the sheet's rows (panelRowsSpan).
inline PanelRowsSpan panelRowSpan(const PanelRow& row, float sheetWidth, float scale, float column = 0.0F,
                                  const SheetFrameMetrics& f = {}) {
    const float s = std::max(0.0F, scale);
    if (row.tool != SheetTool::None || row.id == SettingId::SubtitleLine) {
        const float left = (row.id == SettingId::SubtitleLine ? 6.0F : 14.0F) * s;
        const float end = (row.id == SettingId::SubtitleLine ? 8.0F : 16.0F) * s;
        const float room = std::max(0.0F, sheetWidth - left - end);
        return {left, column > 0.0F ? std::min(room, column * s) : room};
    }
    const bool toolbar = row.kind == PanelRowKind::Buttons && row.toolbar;
    if (browserToolbar(row) || row.id == SettingId::EmbySearch || row.id == SettingId::EmbyItem)
        return panelListSpan(sheetWidth, scale, row.indent, f);
    if (row.kind == PanelRowKind::Tiles || panelBrowserEntry(row) || (toolbar && !row.pinned)) {
        return panelListSpan(sheetWidth, scale, row.indent, f);
    }
    const bool heading = row.kind == PanelRowKind::Header && row.crumb;
    const bool page = row.kind == PanelRowKind::MediaDetail && row.mediaDetail.compactActions;
    if (heading || page || toolbar) return {f.pole * s, std::max(0.0F, sheetWidth - f.pole * s)};
    PanelRowsSpan span = panelRowsSpan(sheetWidth, scale, column, f);
    if (row.indent >= 0.0F && column <= 0.0F) {
        const float right = span.left + span.width;
        span.left = std::min(right, (f.pole + row.indent) * s);
        span.width = right - span.left;
    }
    return span;
}

// How far a row on a card stands in from either side of the content: the
// card's padding, nothing for a sheet without cards.
inline float panelCardInset(float scale, const PanelMetrics& m = {}) {
    return m.cards ? m.cardPad * std::max(0.0F, scale) : 0.0F;
}

// The sheet docked at the right beside a video (App::embyDockWidth): a
// quarter of the window by itself, or as wide as the viewer dragged its edge
// to -- `chosen`, in 96-DPI units, 0 for none. Never narrower than its tabs
// and a tile need, and never so wide that less than a third of the window is
// left to the picture, unless the window itself is narrower than that.
inline constexpr float kDockedSheetLeast = 356.0F; // initial width, before resizing
inline constexpr float kDockedSheetMinimum = 240.0F;
inline constexpr float kDockedSheetMostShare = 2.0F / 3.0F;
// How much of the picture beside the docked sheet's pole drags its edge too.
inline constexpr float kDockedSheetGrip = 4.0F;

inline float dockedSheetWidth(float clientWidth, float scale, float chosen) {
    const float client = std::isfinite(clientWidth) ? std::max(0.0F, clientWidth) : 0.0F;
    const float s = std::isfinite(scale) ? std::max(0.0F, scale) : 0.0F;
    const bool custom = std::isfinite(chosen) && chosen > 0.0F;
    const float least = std::min(client, (custom ? kDockedSheetMinimum : kDockedSheetLeast) * s);
    const float most = std::max(least, client * kDockedSheetMostShare);
    const float wanted = custom ? chosen * s : client * 0.25F;
    return std::clamp(wanted, least, most);
}

// How many tiles of about `tileWidth` go on one line of a sheet
// `innerWidth` wide: the count that fits, one more when more than half of
// another would, so the line is then filled by stretching or shrinking
// the tiles (panelTileWidthFor) instead of leaving a gap at the right.
inline int panelTilesPerLine(float innerWidth, float tileWidth, float scale, const PanelMetrics& m = {}) {
    const float tile = (tileWidth + m.tileGap) * scale;
    if (tile <= 0.0F) return 1;
    const float ratio = (innerWidth + m.tileGap * scale) / tile;
    const int whole = static_cast<int>(ratio);
    return std::max(1, ratio - static_cast<float>(whole) >= 0.5F ? whole + 1 : whole);
}

// About how wide a flat picture is: the most that still puts two of them on a
// line of the narrowest docked sheet (kDockedSheetLeast).
inline constexpr float kPanelFlatTile = 218.0F;
inline int panelLandscapeColumns(float width, float scale) {
    if (scale <= 0.0F || compactVideoRow(width, scale)) return 1;
    return std::clamp(static_cast<int>(std::round(width / (164.0F * scale))), 2, 7);
}

// As many posters to a line of a home page's shelf as leave no line of it
// half empty: a library's latest are six, so three or all of them where two,
// four or five would fit.
inline int panelShelfPerLine(int perLine, std::size_t entries) {
    if (entries <= static_cast<std::size_t>(std::max(0, perLine))) return perLine;
    return perLine == 2 ? 3 : perLine == 4 || perLine == 5 ? 6 : perLine;
}

// The 96-DPI width that makes `perLine` tiles fill `innerWidth` exactly.
inline float panelTileWidthFor(float innerWidth, int perLine, float scale, const PanelMetrics& m = {}) {
    if (perLine <= 0 || scale <= 0.0F) return 0.0F;
    const float gaps = m.tileGap * scale * static_cast<float>(perLine - 1);
    return std::max(1.0F, (innerWidth - gaps) / static_cast<float>(perLine) / scale);
}

// Segments of a Choice row on one line for a sheet `innerWidth` wide: as
// many as keep each at least `segmentMinimum` wide, three to nine -- a
// playlist's page has its own order beside the browser's eight.
inline int panelSegmentsPerLine(float innerWidth, float scale, int wanted, float segmentMinimum = 64.0F,
                                const PanelMetrics& m = {}) {
    const float segment = (segmentMinimum + m.segmentGap) * scale;
    if (segment <= 0.0F) return std::clamp(wanted, 1, 9);
    const int fit = static_cast<int>((innerWidth + m.segmentGap * scale) / segment);
    return std::clamp(std::min(wanted, fit), std::min(3, std::max(1, wanted)), 9);
}

inline int panelChoiceLines(int options, int perLine) {
    if (options <= 0) return 0;
    return (options + std::max(1, perLine) - 1) / std::max(1, perLine);
}

inline int panelButtonCount(const PanelRow& row) {
    if (row.buttonMinWidth <= 0.0F) return static_cast<int>(row.options.size());
    return static_cast<int>(std::count_if(row.options.begin(), row.options.end(),
        [](const std::wstring& caption) { return !caption.empty(); }));
}

inline int panelButtonsPerLine(const PanelRow& row, float rowWidth, float scale, const PanelMetrics& m = {}) {
    const int count = panelButtonCount(row);
    if (!std::isfinite(row.buttonMinWidth) || row.buttonMinWidth <= 0.0F || scale <= 0.0F) return std::max(1, count);
    const float unit = (row.buttonMinWidth + m.segmentGap) * scale;
    return std::clamp(static_cast<int>((std::max(0.0F, rowWidth) + m.segmentGap * scale) / unit), 1, std::max(1, count));
}

// A line of text's width before DirectWrite has measured it, in 96-DPI
// units at `em`: a little over half of it for a Latin letter, the whole of
// it for a CJK character, so the estimate errs wide.
inline float panelTextWidthEstimate(const std::wstring& text, float em = 14.0F) {
    float width = 0.0F;
    for (const wchar_t c : text) width += (c >= 0x2E80 ? 1.0F : 0.56F) * em;
    return width;
}

// A key cap after a label (PanelRow::keys), in 96-DPI units: as a menu
// line's, its caption's width and padding either side, but no narrower than
// it is tall; a gap before the first cap and between two.
inline constexpr float kPanelKeyCapHeight = 20.0F;
inline constexpr float kPanelKeyCapPad = 6.0F;
inline constexpr float kPanelKeyCapLead = 8.0F;
inline constexpr float kPanelKeyCapGap = 4.0F;

inline float panelKeyCapWidth(float caption) {
    return std::max(kPanelKeyCapHeight, caption + 2.0F * kPanelKeyCapPad);
}

// The caps after a label with their gaps, `captions` the keys' widths as
// measured, a missing one estimated from its text; nothing without keys.
inline float panelKeyCapsWidth(const PanelRow& row, const std::vector<float>& captions = {}) {
    float width = 0.0F;
    for (std::size_t i = 0; i < row.keys.size(); ++i) {
        const float caption = i < captions.size() && captions[i] >= 0.0F ? captions[i]
                                                                         : panelTextWidthEstimate(row.keys[i], 12.0F);
        width += (i == 0 ? kPanelKeyCapLead : kPanelKeyCapGap) + panelKeyCapWidth(caption);
    }
    return width;
}

// A slider on one line (PanelMetrics::compactControls): its label at the
// left, then the rail, the value and the small button at the row's right.
// The rail is as long on every page.
inline constexpr float kPanelSliderLineLeast = 320.0F;
inline constexpr float kPanelSliderRail = 204.0F;
inline constexpr float kPanelSliderRailShare = 0.36F;
inline constexpr float kPanelSliderValue = 44.0F;
inline constexpr float kPanelSliderLabelGap = 8.0F;

struct PanelSliderLine {
    float rail{};
    float trailing{};  // the button's room with the gap before it
    float label{};
};
inline PanelSliderLine panelSliderLine(const PanelRow& row, float width, float s, const PanelMetrics& m) {
    PanelSliderLine line;
    line.rail = std::min(kPanelSliderRail * s, std::floor(width * kPanelSliderRailShare));
    line.trailing = row.trailingToggle ? (m.trailingSize + 8.0F) * s : 0.0F;
    line.label = std::max(0.0F, width - line.trailing - (kPanelSliderValue + kPanelSliderLabelGap) * s - line.rail);
    return line;
}

// Whether it stands so: where the row is wide enough and its name with its
// keys fits beside the rail; else they have a line of their own over it.
inline bool panelSliderOnOneLine(const PanelRow& row, float width, float s, const PanelMetrics& m) {
    if (!m.compactControls || width < kPanelSliderLineLeast * s) return false;
    const float label = row.labelWidth >= 0.0F ? row.labelWidth
        : panelTextWidthEstimate(row.label, 13.0F) + panelKeyCapsWidth(row);
    return label * s <= panelSliderLine(row, width, s, m).label;
}

// How much of its name a row that cuts it (PanelRow::labelCuts) keeps
// beside its buttons before they go to a line of their own.
inline constexpr float kPanelCutLabelLeast = 110.0F;

// A compact Choice or Buttons row (PanelMetrics::compactControls) in a row
// `innerWidth` wide at `x`, `y`: its height and, given a geometry, its parts,
// label and value. Every part is its caption's width and the padding either
// side, no less than the minimum; a Buttons row's value stands just left of
// its buttons. Beside the label they end at the row's right, one line at the
// row's own height. Under it, with the value at the label line's right end,
// they are one line when they fit there; else they are a grid of cells all
// as wide as the widest, as many columns as fit and then as few as that many
// lines allow, so every line but the last is full. The line or the grid ends
// at the row's right too, and starts at its left only when wider than the
// row. A Choice row's segments, on one line or in a grid, share one track.
inline float panelCompactRow(const PanelRow& row, float x, float y, float innerWidth, float s,
                             const PanelMetrics& m, PanelRowGeometry* geometry = nullptr) {
    // The minus, the value and the plus of a stepper, as wide on every row.
    if (row.stepper && row.options.size() == 3 && innerWidth >= 240*s) {
        if (geometry) {
            geometry->compact = geometry->stepper = true;
            geometry->label = {x, y, innerWidth - 142*s, m.compactRow*s};
            const float right = x + innerWidth;
            const float top = y + (m.compactRow - 26)*s/2;
            geometry->parts = {{right - 132*s, top, 26*s, 26*s}, {right - 103*s, top, 74*s, 26*s},
                               {right - 26*s, top, 26*s, 26*s}};
        }
        return m.compactRow*s;
    }
    const bool choice = row.kind == PanelRowKind::Choice;
    const std::size_t count = row.options.size();
    // As the sheet's Buttons rows, an empty caption hides its slot only
    // where the row asks to wrap.
    const auto shown = [&](std::size_t i) { return choice || row.buttonMinWidth <= 0.0F || !row.options[i].empty(); };
    const float minimum = (choice ? m.compactSegmentMinimum : m.compactButtonMinimum) * s;
    const auto partWidth = [&](std::size_t i) {
        const float caption = i < row.captionWidths.size() && row.captionWidths[i] >= 0.0F
            ? row.captionWidths[i] : panelTextWidthEstimate(row.options[i]);
        return std::max(minimum, (caption + 2.0F * m.compactCaptionPad) * s);
    };
    const auto textWidth = [](float measured, const std::wstring& text, float em) {
        if (text.empty()) return 0.0F;
        return measured >= 0.0F ? measured : panelTextWidthEstimate(text, em);
    };
    const float gap = (choice ? m.compactSegmentGap : m.segmentGap) * s;
    const float inset = choice ? m.compactInset * s : 0.0F;
    const float partHeight = (choice ? m.compactTrack - 2.0F * m.compactInset : m.compactButton) * s;
    // Between a grid's lines: a Choice's segments inside their track, a
    // Buttons row's buttons as far apart as lines of them always were.
    const float lineGap = choice ? gap : m.compactLineGap * s;
    int shownCount = 0;
    float parts = 0.0F;
    float widest = 0.0F;
    for (std::size_t i = 0; i < count; ++i) {
        if (!shown(i)) continue;
        const float width = partWidth(i);
        parts += (shownCount > 0 ? gap : 0.0F) + width;
        widest = std::max(widest, width);
        ++shownCount;
    }
    const float controls = shownCount > 0 ? parts + 2.0F * inset : 0.0F;
    // The video's tag, if any, stands before the label's text, its keys'
    // caps after it; a measured label's width has its caps.
    const float words = textWidth(row.labelWidth, row.label, 14.0F) + (row.labelWidth >= 0.0F ? 0.0F : panelKeyCapsWidth(row));
    const float label = row.label.empty() ? 0.0F
        : ((row.labelCuts ? std::min(words, kPanelCutLabelLeast) : words) + panelLabelTagSpace(row)) * s;
    const float value = choice ? 0.0F : textWidth(row.valueWidth, row.value, 12.0F) * s;
    const float labelSpace = label > 0.0F ? label + m.compactLabelGap * s : 0.0F;
    const float valueSpace = value > 0.0F ? value + m.compactValueGap * s : 0.0F;
    const bool beside = labelSpace + valueSpace + controls <= innerWidth;
    // A description wraps in the label's column beside the controls, or
    // across the row between the label's line and the controls under it.
    const float labelColumn = beside
        ? std::max(0.0F, innerWidth - controls - valueSpace - (label > 0.0F ? m.compactLabelGap * s : 0.0F))
        : innerWidth;
    const float described = panelDescriptionHeight(row, labelColumn, s);
    const float room = std::max(0.0F, innerWidth - 2.0F * inset);
    const bool oneLine = beside || parts <= room;
    int columns = shownCount;
    int lines = shownCount > 0 ? 1 : 0;
    if (!oneLine) {
        const int fit = std::max(1, static_cast<int>((room + gap) / (widest + gap)));
        lines = (shownCount + fit - 1) / fit;
        columns = (shownCount + lines - 1) / lines;
    }
    const float block = lines > 0
        ? 2.0F * inset + static_cast<float>(lines) * partHeight + static_cast<float>(lines - 1) * lineGap : 0.0F;

    float height = 0.0F;
    float top = 0.0F;
    float left = x;
    if (beside) {
        height = panelDescribedHeight(m.compactRow * s, row, labelColumn, s);
        top = (height - block) * 0.5F;
        left = x + innerWidth - controls;
    } else {
        top = (label > 0.0F || value > 0.0F ? m.labelLine * s : 6.0F * s) + (described > 0.0F ? described + 4.0F * s : 0.0F);
        height = top + block + 8.0F * s;
        const float span = oneLine ? controls
            : 2.0F * inset + static_cast<float>(columns) * widest + static_cast<float>(columns - 1) * gap;
        left = x + std::max(0.0F, innerWidth - span);
    }
    if (!geometry) return height;

    geometry->compact = true;
    if (beside) {
        const float valueX = left - valueSpace;
        geometry->label = {x, y, labelColumn, height};
        if (value > 0.0F) geometry->value = {valueX, y, value, height};
        if (described > 0.0F) {
            const float line = kPanelDescriptionLabelLine * s;
            const float textTop = y + std::max(0.0F, (height - line - described) * 0.5F);
            geometry->label = {x, textTop, labelColumn, line};
            geometry->description = {x, textTop + line, labelColumn, described};
        }
    } else {
        geometry->label = {x, y, innerWidth, m.labelLine * s};
        if (value > 0.0F) geometry->value = geometry->label;
        if (described > 0.0F) geometry->description = {x, y + m.labelLine * s, innerWidth, described};
    }
    geometry->parts.assign(count, OverlayRect{});
    int placed = 0;
    float cursor = 0.0F;
    for (std::size_t i = 0; i < count; ++i) {
        if (!shown(i)) continue;
        if (oneLine) {
            const float width = partWidth(i);
            geometry->parts[i] = {left + inset + cursor, y + top + inset, width, partHeight};
            cursor += width + gap;
        } else {
            const auto column = static_cast<float>(placed % columns);
            const auto line = static_cast<float>(placed / columns);
            geometry->parts[i] = {left + inset + column * (widest + gap), y + top + inset + line * (partHeight + lineGap),
                                  widest, partHeight};
        }
        ++placed;
    }
    return height;
}

// What a toolbar's tile shows for its caption: a sign, a word, or both, and
// the mark of one that opens a list. The captions stay words and arrows, as
// the pages name them.
struct PanelToolbarFace {
    std::optional<DeckIcon> sign;
    std::wstring_view word;
    bool drop{};
};

inline PanelToolbarFace panelToolbarFace(std::wstring_view caption) {
    PanelToolbarFace face;
    constexpr std::wstring_view kDrop = L" \x25BE";
    if (caption.size() > kDrop.size() && caption.ends_with(kDrop)) {
        face.drop = true;
        caption.remove_suffix(kDrop.size());
    }
    if (caption == L"\x2190") face.sign = DeckIcon::Back;
    else if (caption == L"\x2191") face.sign = DeckIcon::Up;
    else if (caption == L"\x21BB") face.sign = DeckIcon::Refresh;
    else if (caption == L"\x2665") face.sign = DeckIcon::Heart;
    if (face.sign) return face;
    face.word = caption;
    if (caption == L"Search") face.sign = DeckIcon::Search;
    else if (caption == L"Favorites") face.sign = DeckIcon::Heart;
    else if (caption == L"Home") face.sign = DeckIcon::Home;
    else if (caption == L"List") face.sign = DeckIcon::Rows;
    else if (caption == L"Posters") face.sign = DeckIcon::Grid;
    else if (caption == L"Thumbs" || caption == L"Thumbnails") face.sign = DeckIcon::Thumbs;
    return face;
}

// Its parts, in 96-DPI units: the sign, the gap to the word, the gap before a
// list's mark and that mark.
inline constexpr float kPanelToolSign = 15.0F;
inline constexpr float kPanelToolSignGap = 7.0F;
inline constexpr float kPanelToolDropGap = 6.0F;
inline constexpr float kPanelToolDrop = 10.0F;

// How wide what a tile shows is, its word `word` wide.
inline float panelToolbarFaceWidth(const PanelToolbarFace& face, float word) {
    return (face.sign ? kPanelToolSign : 0.0F) + (face.sign && !face.word.empty() ? kPanelToolSignGap : 0.0F) +
           (face.word.empty() ? 0.0F : word) + (face.drop ? kPanelToolDropGap + kPanelToolDrop : 0.0F);
}

// A tile's least width in 96-DPI units, `pad` either side of what it says;
// a sign alone has one of its own. `captionWidths` holds what each shows as
// measured (Overlay::measureCaptions).
inline std::optional<DeckIcon> compactEmbyTool(const PanelRow& row, std::size_t part, float width, float scale) {
    if (width >= kBrowserCompactBelow * scale || part >= row.options.size() ||
        (row.id != SettingId::EmbyNav && row.id != SettingId::EmbyToolbar)) return std::nullopt;
    const auto& label = row.options[part];
    if (label == L"Unplayed") return DeckIcon::Play;
    if (label == L"In progress") return DeckIcon::InProgress;
    if (label == L"All videos") return DeckIcon::Library;
    return panelToolbarFace(label).sign;
}

inline float panelToolbarTile(const PanelRow& row, std::size_t part, float pad, const PanelMetrics& m) {
    const PanelToolbarFace face = panelToolbarFace(row.options[part]);
    if (face.word.empty() && !face.drop) return m.toolbarSign;
    const float shown = part < row.captionWidths.size() && row.captionWidths[part] >= 0.0F
        ? row.captionWidths[part] : panelToolbarFaceWidth(face, panelTextWidthEstimate(std::wstring(face.word)));
    return shown + 2.0F * pad;
}

// Keep each command in its original slot when compacting the two rows.
inline float browserToolbarLayout(const PanelRow& row, float x, float y, float width, float s,
                                  PanelRowGeometry* geometry) {
    const bool slim = compactVideoRow(width, s);
    const auto count = row.options.size();
    if (geometry) {
        geometry->compact = true;
        geometry->parts.assign(count, OverlayRect{});
    }
    if (row.id == SettingId::EmbyNav || row.id == SettingId::LocalNav) {
        const bool home = row.id == SettingId::EmbyNav && count == 4 && row.options.front() == L"Search";
        const float height = (home ? 42.0F : 38.0F) * s;
        if (!geometry || count < 3) return height;
        auto& parts = geometry->parts;
        const float side = std::min((slim ? 22.0F : 27.0F)*s, width / static_cast<float>(count));
        const float top = y + (height - 28*s)/2;
        if (home) {
            const float account = std::min(width * .25F, width > 600*s ? 124*s : side);
            const float field = std::min(424*s, std::max(0.0F, width - account - 2*side - 4*s));
            parts[0] = {x, top, field, 28*s};
            parts[1] = {x + field + 4*s, top, side, 28*s};
            parts[3] = {parts[1].right(), top, side, 28*s};
            parts[2] = {x + width - account, top, account, 28*s};
        } else {
            float left = x, right = x + width;
            if (!row.options[0].empty()) {
                parts[0] = {x, top, side, 28*s};
                left += side;
            }
            for (std::size_t part = count; part-- > 1;) {
                if (row.options[part].empty()) continue;
                right -= side;
                parts[part] = {right, top, side, 28*s};
            }
            geometry->label = {left, top, std::max(0.0F, right - left), 28*s};
        }
        return height;
    }
    const bool local = row.id == SettingId::LocalToolbar;
    const float reserved = (slim ? 32.0F : 69.0F)*s;
    const float button = (slim ? 22.0F : 25.0F)*s;
    float used = 0.0F;
    float top = y + 2*s;
    for (std::size_t place = 0; place < count; ++place) {
        // In progress stands beside Unplayed, before the parts numbered
        // ahead of it.
        std::size_t i = place;
        if (!local && count > kEmbyInProgressPart && place > 2 && place <= kEmbyInProgressPart) {
            i = place == 3 ? kEmbyInProgressPart : place - 1;
        }
        if (row.options[i].empty()) continue;
        float w = button;
        if (i == 0) w = (slim ? 48 : 60)*s;
        else if (i == 1) w = std::min((slim ? 63 : 94)*s, std::max(64*s, panelToolbarTile(row, i, 3, {})*s));
        else if (i == 2 && (!slim || local)) w = (slim ? 58 : 71)*s;
        else if (i == 6 || width >= 590*s) w = std::min(128*s, panelToolbarTile(row, i, 5, {})*s);
        else if (i == 5) w = 38*s;
        w = std::min(w, width);
        if (used > 0 && used + w > width + .01F) { top += 29*s; used = 0.0F; }
        if (geometry) geometry->parts[i] = {x + used, top, w, 26*s};
        used += w + 2*s;
    }
    if (geometry) {
        // Beside the last key where it has room for a number, and else
        // not shown at all.
        float end = std::max(0.0F, std::min(reserved, width - used));
        if (end < 20*s) end = 0.0F;
        geometry->value = {x + width - end, top, end, 26*s};
    }
    return top - y + (row.columnNames ? 59.0F : 33.0F)*s;
}

// A toolbar (PanelRow::toolbar) in a row `innerWidth` wide at `x`, `y`: its
// height and, given a geometry, its parts. Its tiles stand joined on as few
// lines as they go on at their least width, broken so that the fullest line
// is as short as it can be, and then share out what is left of each line,
// one with a sign alone keeping its width beside others. An empty caption
// hides its slot, so a part always names the same button; Back in the
// heading over the row (PanelRow::leadAbove) takes no place among them.
inline float panelToolbarRow(const PanelRow& row, float x, float y, float innerWidth, float s,
                             const PanelMetrics& m, PanelRowGeometry* geometry = nullptr) {
    if (browserToolbar(row)) return browserToolbarLayout(row, x, y, innerWidth, s, geometry);
    const float seam = m.toolbarSeam * s;
    const float partHeight = m.compactButton * s;
    const float pad = row.pinned ? 0.0F : m.toolbarPad * s;
    if (geometry) {
        geometry->compact = true;
        geometry->parts.assign(row.options.size(), OverlayRect{});
    }
    std::vector<std::size_t> shown;
    std::vector<float> widths;
    for (std::size_t i = 0; i < row.options.size(); ++i) {
        if (row.options[i].empty()) continue;
        if (i == 0 && row.leadAbove) {
            if (geometry) geometry->parts[0] = {x, y - m.headingRow * s, 52.0F * s, 60.0F * s};
            continue;
        }
        shown.push_back(i);
        const float tile = compactEmbyTool(row, i, innerWidth, s) ? 31.0F
            : panelToolbarTile(row, i, m.toolbarCaptionPad, m);
        widths.push_back(std::min(std::max(0.0F, innerWidth), tile * s));
    }
    if (shown.empty()) return 0.0F;
    // How many lines they take with none longer than `most`.
    const auto linesFor = [&](float most) {
        int lines = 1;
        float used = 0.0F;
        for (const float width : widths) {
            if (used > 0.0F && used + seam + width > most + 0.01F) {
                ++lines;
                used = 0.0F;
            }
            used += (used > 0.0F ? seam : 0.0F) + width;
        }
        return lines;
    };
    const int lines = linesFor(innerWidth);
    const float height = 2.0F * pad + static_cast<float>(lines) * (partHeight + seam);
    if (!geometry) return height;
    float most = innerWidth;
    for (std::size_t from = 0; lines > 1 && from < widths.size(); ++from) {
        float sum = 0.0F;
        for (std::size_t to = from; to < widths.size(); ++to) {
            sum += (to > from ? seam : 0.0F) + widths[to];
            if (sum < most && linesFor(sum) == lines && *std::max_element(widths.begin(), widths.end()) <= sum + 0.01F) most = sum;
        }
    }
    const bool wide = innerWidth >= m.toolbarWide * s;
    std::size_t from = 0;
    for (int line = 0; line < lines; ++line) {
        std::size_t to = from;
        float used = 0.0F;
        while (to < widths.size() && (to == from || used + seam + widths[to] <= most + 0.01F)) {
            used += (to > from ? seam : 0.0F) + widths[to];
            ++to;
        }
        const auto grows = [&](std::size_t at) { return !panelToolbarFace(row.options[shown[at]]).word.empty(); };
        std::size_t growing = 0;
        for (std::size_t at = from; at < to; ++at) growing += grows(at) ? 1 : 0;
        const bool all = growing == 0;
        float extra = std::max(0.0F, innerWidth - used) / static_cast<float>(all ? to - from : growing);
        if (wide) extra = all ? 0.0F : std::min(extra, m.toolbarGrowth * s);
        float at = x;
        const float top = y + pad + static_cast<float>(line) * (partHeight + seam);
        for (std::size_t each = from; each < to; ++each) {
            const float width = widths[each] + (all || grows(each) ? extra : 0.0F);
            const float left = std::round(at), right = std::round(at + width);
            geometry->parts[shown[each]] = {left, top, right - left, partHeight};
            at += width + seam;
        }
        from = to;
    }
    return height;
}

// How much of the sheet's upper line a toolbar standing there takes
// (PanelRow::strip), in pixels: its Back, with the word of `lead`, unless the
// heading has it, and its other keys.
struct PanelStrip {
    float back{};
    float keys{};
};
inline float panelStripKey(const PanelRow& row, std::size_t part, const PanelMetrics& m) {
    if (part == 0 && !row.lead.empty()) {
        return kPanelToolSign + kPanelToolSignGap + 2.0F * m.stripCaptionPad +
               (row.leadWidth > 0.0F ? row.leadWidth : panelTextWidthEstimate(row.lead));
    }
    return panelToolbarTile(row, part, m.stripCaptionPad, m);
}
inline bool panelStripBack(const PanelRow& row) {
    return !row.options.empty() && panelToolbarFace(row.options[0]).sign == DeckIcon::Back;
}
inline PanelStrip panelStripWidths(const PanelRow& row, float s, const PanelMetrics& m) {
    PanelStrip strip;
    for (std::size_t i = 0; i < row.options.size(); ++i) {
        if (row.options[i].empty() || (i == 0 && row.leadAbove)) continue;
        if (i == 0 && panelStripBack(row)) strip.back = panelStripKey(row, 0, m) * s;
        else strip.keys += (strip.keys > 0.0F ? m.toolbarSeam * s : 0.0F) + panelStripKey(row, i, m) * s;
    }
    return strip;
}

// The page's heading (PanelRow::crumb) in its row's box, `back` with a key at
// its left (PanelRow::leadAbove): the way there small over the page's name,
// and what the page holds at the right of the name, or over it where the
// name needs the whole width. The widths are as measured.
struct PanelHeading {
    OverlayRect way;
    OverlayRect title;
    OverlayRect count;
};
inline PanelHeading panelHeading(const OverlayRect& row, bool back, float wayWidth, float titleWidth, float countWidth,
                                 float s) {
    PanelHeading out;
    const float left = row.x + (back ? 52.0F : 16.0F) * s;
    const float right = std::max(left, row.right() - 16.0F * s);
    const float top = row.y + 7.0F * s;
    const bool way = wayWidth > 0.0F;
    out.title = {left, way ? top + 16.0F * s : row.y + 15.0F * s, right - left, 30.0F * s};
    if (way) out.way = {left, top, right - left, 16.0F * s};
    if (countWidth <= 0.0F) return out;
    const float width = std::min(countWidth, right - left);
    const bool over = way && titleWidth + 16.0F * s + countWidth > right - left;
    out.count = {right - width, over ? top : out.title.y + 10.0F * s, width, (over ? 16.0F : 18.0F) * s};
    OverlayRect& beside = over ? out.way : out.title;
    beside.width = std::max(0.0F, out.count.x - 16.0F * s - left);
    return out;
}

// The words of a Choice row (PanelRow::words) in a row `innerWidth` wide at
// `x`, `y`: its height and, given a geometry, its parts, each reaching half
// way to the next word, on as many lines as they take, and its value's room
// at the first line's right end. `captionWidths` are of the chosen one's face.
inline constexpr float kPanelWordsLine = 34.0F;
inline constexpr float kPanelWordsGap = 18.0F;
inline float panelWordsRow(const PanelRow& row, float x, float y, float innerWidth, float s,
                           PanelRowGeometry* geometry = nullptr) {
    const float value = row.value.empty() ? 0.0F
        : (row.valueWidth >= 0.0F ? row.valueWidth : panelTextWidthEstimate(row.value)) * s;
    const float gap = kPanelWordsGap * s;
    const float room = std::max(0.0F, innerWidth - (value > 0.0F ? value + gap : 0.0F));
    int line = 0;
    float at = 0.0F;
    for (std::size_t i = 0; i < row.options.size(); ++i) {
        const float word = std::min(innerWidth, (i < row.captionWidths.size() && row.captionWidths[i] >= 0.0F
            ? row.captionWidths[i] : panelTextWidthEstimate(row.options[i], 13.0F)) * s);
        if (at > 0.0F && at + word > (line == 0 ? room : innerWidth)) {
            ++line;
            at = 0.0F;
        }
        if (geometry) {
            geometry->parts.push_back({x + at - gap * 0.5F, y + static_cast<float>(line) * kPanelWordsLine * s,
                                       word + gap, kPanelWordsLine * s});
        }
        at += word + gap;
    }
    if (geometry && value > 0.0F) geometry->value = {x + innerWidth - value, y, value, kPanelWordsLine * s};
    return (static_cast<float>(line + 1) * kPanelWordsLine + 4.0F) * s;
}

// The height of the words under a tile's picture, in 96-DPI units: one line
// is a name alone, two a name over its details, three a name of up to two
// lines over them.
inline float panelTileWords(int lines, const PanelMetrics& m = {}) {
    return lines <= 1 ? m.tileLine : lines == 2 ? m.tileTwoLines : m.tileThreeLines;
}

// A tile's height in 96-DPI units: its picture and its words' lines, or a
// card's, its picture's (PanelRow::tileSide).
inline float panelTileHeight(const PanelRow& row, const PanelMetrics& m = {}) {
    const float aspect = std::max(0.1F, row.tileAspect);
    if (row.tileSide > 0.0F) return row.tileSide / aspect;
    return row.tileWidth / aspect + panelTileWords(row.tileLines, m);
}

// A tile's picture and the words under it or beside it.
struct PanelTileParts {
    OverlayRect picture;
    OverlayRect words;
};
inline PanelTileParts panelTileParts(const PanelRow& row, const OverlayRect& tile, float s, const PanelMetrics& m = {}) {
    if (row.tileSide > 0.0F) {
        const float side = std::min(row.tileSide * s, tile.width);
        return {{tile.x, tile.y, side, tile.height}, {tile.x + side, tile.y, tile.width - side, tile.height}};
    }
    const float words = std::min(panelTileWords(row.tileLines, m) * s, tile.height);
    return {{tile.x, tile.y, tile.width, tile.height - words}, {tile.x, tile.bottom() - words, tile.width, words}};
}

// The keys over a tile's picture while the pointer is on it: what a press on
// the tile does, at the picture's lower left, and its Add at the right.
inline constexpr float kPanelTilePlay = 52.0F;
inline constexpr float kPanelTileKey = 40.0F;
inline OverlayRect panelTileKey(const OverlayRect& picture, bool add, float s) {
    const float width = std::min((add ? kPanelEntryAdd : kPanelTilePlay) * s, picture.width * 0.5F);
    const float height = std::min(kPanelTileKey * s, picture.height * 0.5F);
    return {add ? picture.right() - width : picture.x, picture.bottom() - height, width, height};
}

// A drop-down Choice row in its box: the label at the left, as a toggle's,
// and the box at the right, upright in the middle of the row.
// A drop-down's box in a row `rowWidth` wide: as wide as its widest option
// with the padding and the chevron, but no narrower than the minimum and no
// wider than its share of the row (PanelMetrics).
inline float panelDropDownWidth(const PanelRow& row, float rowWidth, float s, const PanelMetrics& m) {
    float widest = 0.0F;
    for (std::size_t i = 0; i < row.options.size(); ++i) {
        widest = std::max(widest, i < row.captionWidths.size() && row.captionWidths[i] >= 0.0F
            ? row.captionWidths[i] : panelTextWidthEstimate(row.options[i]));
    }
    if (row.selected < 0 && !row.value.empty()) {
        widest = std::max(widest, row.valueWidth >= 0.0F ? row.valueWidth : panelTextWidthEstimate(row.value));
    }
    const float minimum = std::min(std::max(0.0F, rowWidth), m.dropDownMinimum * s);
    return std::clamp((widest + 2.0F * m.dropDownPad + m.dropDownChevron) * s, minimum,
                      std::max(minimum, rowWidth * m.dropDownShare));
}

// The button after a drop-down's box (PanelRow::trailingButton): as wide as
// its caption, and with the gap before it; nothing for a row without one.
inline float panelTrailingButtonWidth(const PanelRow& row, float s, const PanelMetrics& m) {
    if (row.trailingButton.empty()) return 0.0F;
    const float caption = row.trailingButtonWidth >= 0.0F ? row.trailingButtonWidth
                                                          : panelTextWidthEstimate(row.trailingButton);
    return std::max(m.compactButtonMinimum, caption + 2.0F * m.compactCaptionPad) * s;
}

inline float panelTrailingButtonRoom(const PanelRow& row, float s, const PanelMetrics& m) {
    return row.trailingButton.empty() ? 0.0F : panelTrailingButtonWidth(row, s, m) + m.segmentGap * s;
}

// A spin box's in a row `rowWidth` wide.
inline float panelSpinBoxWidth(float rowWidth, float s, const PanelMetrics& m) {
    return std::min(m.spinBoxWidth * s, std::max(0.0F, rowWidth));
}

// A drop-down Choice row in its box: the label at the left, as a toggle's,
// and the box at the right, upright in the middle of the row, its button
// after it; a description under the label in its column.
inline void panelDropDownRow(const PanelRow& row, PanelRowGeometry& geometry, float s, const PanelMetrics& m) {
    const OverlayRect& box = geometry.row;
    const float room = panelTrailingButtonRoom(row, s, m);
    const float width = panelDropDownWidth(row, std::max(0.0F, box.width - room), s, m);
    const float height = std::min(m.dropDownHeight * s, box.height);
    geometry.compact = true;
    geometry.control = {box.right() - room - width, box.y + (box.height - height) * 0.5F, width, height};
    if (room > 0.0F) {
        const float button = panelTrailingButtonWidth(row, s, m);
        geometry.trailing = {box.right() - button, geometry.control.y, button, height};
    }
    geometry.label = {box.x, box.y, std::max(0.0F, geometry.control.x - m.compactLabelGap * s - box.x), box.height};
    panelDescribe(geometry, row, box.x, geometry.label.width, s);
}

// A spin box: the label at the left, as a toggle's, and the box at the
// right, upright in the middle of the row; its arrows split the column at
// its right end, the one up over the one down. A description under the
// label in its column.
inline void panelSpinBoxRow(const PanelRow& row, PanelRowGeometry& geometry, float s, const PanelMetrics& m) {
    const OverlayRect& box = geometry.row;
    const float width = panelSpinBoxWidth(box.width, s, m);
    const float height = std::min(m.dropDownHeight * s, box.height);
    const float arrows = std::min(m.spinBoxArrows * s, width);
    geometry.compact = true;
    geometry.control = {box.right() - width, box.y + (box.height - height) * 0.5F, width, height};
    const float half = std::round(height * 0.5F);
    geometry.parts = {{geometry.control.right() - arrows, geometry.control.y, arrows, half},
                      {geometry.control.right() - arrows, geometry.control.y + half, arrows, height - half}};
    geometry.value = {geometry.control.x, geometry.control.y, width - arrows, height};
    geometry.label = {box.x, box.y, std::max(0.0F, geometry.control.x - m.compactLabelGap * s - box.x), box.height};
    panelDescribe(geometry, row, box.x, geometry.label.width, s);
}

// The width a row's description wraps at in a row `rowWidth` wide: its
// label's column, left of the control at the row's right, or the whole row
// where a compact row's controls go under its label. Nothing for a row that
// has no such column: a slider, a toolbar, the sheet's own rows.
inline float panelDescriptionTextWidth(const PanelRow& row, float rowWidth, float scale, const PanelMetrics& m = {}) {
    const float s = std::max(0.0F, scale);
    const float width = std::max(0.0F, rowWidth);
    const float gap = m.compactLabelGap * s;
    switch (row.kind) {
    case PanelRowKind::Toggle:
        return std::max(0.0F, width - m.switchWidth * s - gap);
    case PanelRowKind::Choice:
        if (row.dropDown) {
            const float room = panelTrailingButtonRoom(row, s, m);
            return std::max(0.0F, width - room - panelDropDownWidth(row, std::max(0.0F, width - room), s, m) - gap);
        }
        break;
    case PanelRowKind::Buttons:
        if (row.spinBox) return std::max(0.0F, width - panelSpinBoxWidth(width, s, m) - gap);
        if (row.toolbar) return 0.0F;
        break;
    default:
        return 0.0F;
    }
    if (!m.compactControls && !row.compact) return 0.0F;
    PanelRowGeometry geometry;
    geometry.row = {0.0F, 0.0F, width, 0.0F};
    panelCompactRow(row, 0.0F, 0.0F, width, s, m, &geometry);
    return geometry.description.width;
}

// A graphic equalizer's bands: as many columns as captions across the row,
// those set apart a gap from the rest, each column's band of travel between
// the line of values and the line of captions. `control` is that band
// across the row.
inline void panelEqualizerRow(const PanelRow& row, PanelRowGeometry& geometry, float s, const PanelMetrics& m) {
    const OverlayRect& box = geometry.row;
    const std::size_t count = row.options.size();
    if (count == 0) return;
    const bool apart = row.apartBands > 0 && static_cast<std::size_t>(row.apartBands) < count;
    const float gap = apart ? m.equalizerApartGap * s : 0.0F;
    const float column = std::max(0.0F, (box.width - gap) / static_cast<float>(count));
    const float top = box.y + m.equalizerValueLine * s;
    const float bottom = std::max(top, box.bottom() - m.equalizerCaptionLine * s);
    geometry.control = {box.x, top, box.width, bottom - top};
    geometry.parts.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const float x = box.x + static_cast<float>(i) * column +
                        (apart && i >= static_cast<std::size_t>(row.apartBands) ? gap : 0.0F);
        geometry.parts.push_back({x, top, column, bottom - top});
    }
}

// Where a header's band starts under its row's top: over a card nearer it,
// as its title; over a list further, under the rule above it. The label
// and a switch stand in the band.
inline float panelHeaderTop(const PanelMetrics& m) { return m.cards ? 8.0F : 12.0F; }

// A header switch's segment: its caption's width and a compact segment's
// padding, but no narrower than this.
inline constexpr float kPanelHeaderSwitchMinimum = 44.0F;

// A header's switch (panelVideosHeader): its segments joined in a track as
// a compact Choice row's, at the row's right, centred in the header's band.
// `control` is the track. A header's button (PanelRow::headerButton) stands
// there alone, with no track: `control` is its box.
inline constexpr float kPanelHeaderButtonHeight = 26.0F;

inline void panelHeaderSwitch(const PanelRow& row, PanelRowGeometry& geometry, float s, const PanelMetrics& m) {
    const std::size_t count = row.options.size();
    if (count == 0) return;
    if (row.headerButton) {
        const float caption = !row.captionWidths.empty() && row.captionWidths[0] >= 0.0F
            ? row.captionWidths[0] : panelTextWidthEstimate(row.options[0]);
        const float width = std::min(std::max(m.compactButtonMinimum, caption + 2.0F * m.compactCaptionPad) * s,
                                     geometry.row.width);
        const float height = std::min(kPanelHeaderButtonHeight * s, geometry.row.height);
        geometry.control = {geometry.row.right() - width, geometry.row.y + (geometry.row.height - height) * 0.5F,
                            width, height};
        geometry.parts.push_back(geometry.control);
        return;
    }
    if (m.compactControls && row.id == SettingId::SettingsVideo && geometry.row.width >= 155 * s) {
        const float span = 34.0F * static_cast<float>(count) - 4.0F;
        const float x = std::min(geometry.row.x + 113*s, geometry.row.right() - span*s);
        const float top = geometry.row.y + (geometry.row.height - 22*s) * 0.5F;
        geometry.control = {x, top, span*s, 22*s};
        for (std::size_t i = 0; i < count; ++i)
            geometry.parts.push_back({x + static_cast<float>(i) * 34*s, top, 30*s, 22*s});
        return;
    }
    const float inset = m.compactInset * s;
    const float gap = m.compactSegmentGap * s;
    std::vector<float> widths(count);
    float total = 0.0F;
    for (std::size_t i = 0; i < count; ++i) {
        const float caption = i < row.captionWidths.size() && row.captionWidths[i] >= 0.0F
            ? row.captionWidths[i] : panelTextWidthEstimate(row.options[i]);
        widths[i] = std::max(kPanelHeaderSwitchMinimum, caption + 2.0F * m.compactCaptionPad) * s;
        total += (i > 0 ? gap : 0.0F) + widths[i];
    }
    const float track = m.compactTrack * s;
    const float top = geometry.row.y + panelHeaderTop(m) * s;
    const float band = std::max(0.0F, geometry.row.bottom() - top);
    geometry.control = {geometry.row.right() - total - 2.0F * inset, top + (band - track) * 0.5F,
                        total + 2.0F * inset, track};
    geometry.parts.reserve(count);
    float x = geometry.control.x + inset;
    for (std::size_t i = 0; i < count; ++i) {
        geometry.parts.push_back({x, geometry.control.y + inset, widths[i], std::max(0.0F, track - 2.0F * inset)});
        x += widths[i] + gap;
    }
}

// A tool uses the same geometry to measure its row, paint its buttons and route a press.
inline float sheetToolLayout(const PanelRow& row, float width, float s, PanelRowGeometry* geometry = nullptr) {
    const float w = std::max(0.0F, width) / std::max(s, 0.001F);
    const bool narrow = w < 280;
    const auto key = [&](float left, float y, float length, float height = 26.0F) {
        if (!geometry) return;
        const float x = std::clamp(left, 0.0F, w);
        geometry->parts.push_back({geometry->row.x + x * s, geometry->row.y + y * s,
            std::max(0.0F, std::min(w, left + length) - x) * s, height * s});
    };
    switch (row.tool) {
    case SheetTool::SetTools: {
        const float save = std::clamp(w - 154.0F, 24.0F, 109.0F);
        key(0, 8, save);
        key(save + 2, 8, 60);
        key(save + 62, 8, 60);
        key(save + 122, 8, w - save - 122);
        return 43 * s;
    }
    case SheetTool::SetHeading: {
        const float play = row.current ? (narrow ? 84.0F : 94.0F) : 62.0F;
        key(w - play - (narrow ? 0.0F : 52.0F), narrow ? 28.0F : 2.0F, play);
        key(w - 50, 2, 24);
        key(w - 25, 2, 25);
        return (narrow ? 60.0F : 49.0F) * s;
    }
    case SheetTool::SetVideo: return (!row.value.empty() && narrow ? 41.0F : 23.0F) * s;
    case SheetTool::SubtitleSource: {
        const float end = row.current ? 85.0F : 27.0F;
        const float reserve = narrow ? (row.current ? 0.0F : end) : (row.current ? end + 5.0F : 117.0F);
        key(0, 5, w - reserve, narrow && row.current ? 28.0F : 32.0F);
        key(w - end, narrow && row.current ? 34.0F : 8.0F, end);
        return (narrow ? 66.0F : 42.0F) * s;
    }
    case SheetTool::None: break;
    }
    return 0;
}

// How high a row `rowWidth` wide is, in pixels: the width counts for one whose
// words wrap or whose buttons take more lines where it is narrow.
inline float panelRowHeight(const PanelRow& row, float scale, const PanelMetrics& m = {}, float rowWidth = 0.0F) {
    if (row.tool != SheetTool::None) return sheetToolLayout(row, rowWidth, scale);
    switch (row.kind) {
    case PanelRowKind::Header: {
        if (row.crumb) return m.headingRow * scale;
        if (row.beside > 0.0F) return row.beside * scale;
        if (row.section) return (rowWidth < 700*scale ? 35.0F : 42.0F)*scale;
        // With a switch, tall enough for its track in the band.
        const float base = m.cards ? m.cardHeaderRow : m.headerRow;
        if (row.options.empty()) return base * scale;
        if (row.headerButton) return std::max(base, kPanelHeaderButtonHeight + 8.0F) * scale;
        if (m.compactControls && row.id == SettingId::SettingsVideo) return 38.0F * scale;
        return std::max(base, panelHeaderTop(m) + m.compactTrack + 4.0F) * scale;
    }
    case PanelRowKind::Note: {
        if (!row.wrapNote) return m.noteRow * scale;
        // Measured at the row's width, the text at that less its indent.
        const bool measured = row.measuredNoteWidth == rowWidth && row.measuredNoteScale == scale &&
            std::isfinite(row.measuredNoteHeight) && row.measuredNoteHeight > 0.0F;
        // Until DirectWrite is ready, one em per code unit plus another
        // line's share covers the space lost at word-wrap boundaries.
        const float textHeight = measured ? row.measuredNoteHeight :
            2.0F * panelMediaTextHeight(row.label, std::max(0.0F, rowWidth - row.noteIndent * scale), 12.0F * scale,
                                        kPanelWrappedNoteLineHeight * scale);
        return std::max(m.noteRow * scale,
            textHeight + (kPanelWrappedNoteTopPad + kPanelWrappedNoteBottomPad) * scale);
    }
    case PanelRowKind::Toggle:
        return panelDescribedHeight(m.toggleRow * scale, row, panelDescriptionTextWidth(row, rowWidth, scale, m), scale);
    case PanelRowKind::Item:
        if (panelBrowserEntry(row) && compactVideoRow(rowWidth, scale)) return 36.0F * scale;
        if (panelBrowserEntry(row)) return (row.twoLine ? m.entryTwoLineRow : 34.0F) * scale;
        return (row.twoLine ? m.itemTwoLineRow : m.itemRow) * scale;
    case PanelRowKind::CompactItem:
        if (row.id == SettingId::EmbyItem) return (compactVideoRow(rowWidth, scale) ? 52 : rowWidth < 600*scale ? 64 : 81)*scale;
        return 84.0F * scale;
    case PanelRowKind::Tiles:
        return (panelTileHeight(row, m) + m.tileGap) * scale;
    case PanelRowKind::Slider:
        return (panelSliderOnOneLine(row, rowWidth, scale, m) ? m.compactRow : m.sliderRow) * scale;
    case PanelRowKind::Equalizer: return m.equalizerRow * scale;
    case PanelRowKind::Choice: {
        if (row.dropDown) {
            return panelDescribedHeight(m.compactRow * scale, row, panelDescriptionTextWidth(row, rowWidth, scale, m), scale);
        }
        if (row.words) return panelWordsRow(row, 0.0F, 0.0F, rowWidth, scale);
        if (m.compactControls) return panelCompactRow(row, 0.0F, 0.0F, rowWidth, scale, m);
        const int lines = panelChoiceLines(static_cast<int>(row.options.size()),
                                           row.segmentsPerLine > 0 ? row.segmentsPerLine : m.segmentsPerLine);
        return (m.labelLine + lines * m.segment + std::max(0, lines - 1) * m.segmentGap + 8.0F) * scale;
    }
    case PanelRowKind::Buttons: {
        if (row.spinBox) {
            return panelDescribedHeight(m.compactRow * scale, row, panelDescriptionTextWidth(row, rowWidth, scale, m), scale);
        }
        if (row.toolbar) return panelToolbarRow(row, 0.0F, 0.0F, rowWidth, scale, m);
        if (m.compactControls || row.compact) return panelCompactRow(row, 0.0F, 0.0F, rowWidth, scale, m);
        const int lines = panelChoiceLines(panelButtonCount(row), panelButtonsPerLine(row, rowWidth, scale, m));
        return ((row.label.empty() ? m.buttonsRow : m.buttonsRow + m.labelLine) +
            std::max(0, lines - 1) * (m.segment + m.segmentGap)) * scale;
    }
    case PanelRowKind::MediaDetail:
        return panelMediaDetailLayout(row, {0.0F, 0.0F, rowWidth, 0.0F}, scale).height;
    case PanelRowKind::TextField:
        if (row.id == SettingId::EmbySearch) return 42*scale;
        // A label stands above a sign-in box; the search box has none.
        return (row.label.empty() ? m.textFieldRow : m.labelLine + m.textFieldHeight + 12.0F) * scale;
    case PanelRowKind::Shortcut: return m.shortcutRow * scale;
    }
    return 0.0F;
}

// A row's parts, placed from its box (`geometry.row`): a toggle's switch, a
// slider's band and trailing toggle, segments, buttons, tiles and their Add
// buttons, an information page's blocks. Whatever the geometry held goes.
inline void panelRowParts(PanelRowGeometry& geometry, const PanelRow& row, float scale, const PanelMetrics& m = {}) {
    const float s = std::max(0.0F, scale);
    geometry.control = {};
    geometry.trailing = {};
    geometry.parts.clear();
    geometry.addParts.clear();
    geometry.mediaDetail = {};
    geometry.compact = geometry.stepper = false;
    geometry.label = {};
    geometry.value = {};
    geometry.description = {};
    const float innerX = geometry.row.x;
    const float innerWidth = geometry.row.width;
    const float y = geometry.row.y;
    const float rowHeight = geometry.row.height;
    if (row.tool != SheetTool::None) {
        sheetToolLayout(row, innerWidth, s, &geometry);
        return;
    }
    switch (row.kind) {
    case PanelRowKind::Header:
        if (!row.options.empty()) panelHeaderSwitch(row, geometry, s, m);
        break;
    case PanelRowKind::CompactItem:
        if (row.id == SettingId::EmbyItem) {
            const float w = std::min(innerWidth * .27F, (compactVideoRow(innerWidth, s) ? 56 : innerWidth < 600*s ? 80 : 112)*s);
            const float h = w * 9/16;
            geometry.control = {innerX, y + (rowHeight - h)/2, w, h};
            if (row.addAvailable) geometry.addParts.push_back({geometry.row.right() - 28*s, y, 28*s, rowHeight});
            break;
        }
        geometry.control = {innerX + 8.0F * s, y + 14.0F * s,
            std::min(100.0F * s, std::max(0.0F, innerWidth * 0.3F)), 56.0F * s};
        break;
    case PanelRowKind::Item:
        // At the row's right end, as high as it is but for the seam under it.
        if (row.addAvailable || panelEntryClosesVideo(row)) {
            const float buttonWidth = row.id == SettingId::SubtitleLine ? std::min(61.0F * s, innerWidth * 0.33F)
                                                                         : panelEntryAddWidth(innerWidth, s);
            const OverlayRect action{innerX + innerWidth - buttonWidth, y, buttonWidth,
                                     std::max(0.0F, rowHeight - kPanelEntrySeam * s)};
            if (row.addAvailable) geometry.addParts.push_back(action);
            else geometry.trailing = action;
        }
        break;
    case PanelRowKind::MediaDetail:
        geometry.mediaDetail = panelMediaDetailLayout(row, geometry.row, s);
        geometry.parts.assign(geometry.mediaDetail.actions.begin(), geometry.mediaDetail.actions.end());
        break;
    case PanelRowKind::TextField: {
        // The box across the row, under its label if it has one; its clear
        // button at the right end only while there is something to clear.
        const bool search = row.id == SettingId::EmbySearch;
        const float h = std::min((search ? 28.0F : m.textFieldHeight) * s, rowHeight);
        const float top = row.label.empty() ? y + (rowHeight - h) * 0.5F : y + m.labelLine * s;
        geometry.control = {innerX, top, innerWidth, h};
        if (search) {
            const bool slim = innerWidth < 315*s && !row.on;
            const float button = std::min(30*s, innerWidth * (slim ? .105F : .09F));
            const float field = std::min(424*s, std::max(0.0F, innerWidth - (slim ? 3 : 5)*button));
            geometry.control = {innerX + button, top, field, h};
            geometry.parts.resize(5);
            geometry.parts[0] = {innerX, top, button, h};
            float x = geometry.control.right();
            for (int i = 1; i <= 4; ++i) {
                if (slim && (i == 2 || i == 3)) continue;
                geometry.parts[i] = {x, top, button, h};
                x += button;
            }
        }
        if (row.field.clearable && (!row.field.edit.text.empty() || !row.field.composition.empty())) {
            const float size = std::min(m.trailingSize * s, h);
            geometry.trailing = {geometry.control.right() - 4.0F * s - size,
                                 geometry.control.y + (h - size) * 0.5F, size, size};
        }
        break;
    }
    case PanelRowKind::Toggle: {
        const float w = m.switchWidth * s;
        const float h = m.switchHeight * s;
        geometry.control = {innerX + innerWidth - w, y + (rowHeight - h) * 0.5F, w, h};
        panelDescribe(geometry, row, innerX, panelDescriptionTextWidth(row, innerWidth, s, m), s);
        break;
    }
    case PanelRowKind::Slider: {
        const float trailing = row.trailingToggle ? m.trailingSize * s + 8.0F * s : 0.0F;
        if (panelSliderOnOneLine(row, innerWidth, s, m)) {
            // Keep the live value and mute target clear of the drag rail.
            const PanelSliderLine line = panelSliderLine(row, innerWidth, s, m);
            const float middle = y + rowHeight * 0.5F;
            const float value = kPanelSliderValue * s;
            geometry.compact = true;
            if (row.trailingToggle) {
                const float size = m.trailingSize * s;
                geometry.trailing = {innerX + innerWidth - size, middle - size * 0.5F, size, size};
            }
            geometry.value = {innerX + innerWidth - trailing - value, y, value, rowHeight};
            geometry.control = {geometry.value.x - line.rail, middle - m.sliderBand * s * 0.5F, line.rail, m.sliderBand * s};
            geometry.label = {innerX, y, line.label, rowHeight};
            break;
        }
        const float bandY = y + m.labelLine * s + 6.0F * s;
        geometry.control = {innerX, bandY, std::max(0.0F, innerWidth - trailing), m.sliderBand * s};
        if (row.trailingToggle) {
            const float size = m.trailingSize * s;
            geometry.trailing = {innerX + innerWidth - size,
                                 bandY + (m.sliderBand * s - size) * 0.5F, size, size};
        }
        break;
    }
    case PanelRowKind::Equalizer:
        panelEqualizerRow(row, geometry, s, m);
        break;
    case PanelRowKind::Choice: {
        if (row.dropDown) {
            panelDropDownRow(row, geometry, s, m);
            break;
        }
        if (row.words) {
            panelWordsRow(row, innerX, y, innerWidth, s, &geometry);
            break;
        }
        if (m.compactControls) {
            panelCompactRow(row, innerX, y, innerWidth, s, m, &geometry);
            break;
        }
        const int count = static_cast<int>(row.options.size());
        const int perLine = std::max(1, row.segmentsPerLine > 0 ? row.segmentsPerLine : m.segmentsPerLine);
        const float gap = m.segmentGap * s;
        const float columnWidth = std::max(
            0.0F, (innerWidth - gap * static_cast<float>(perLine - 1)) / static_cast<float>(perLine));
        for (int i = 0; i < count; ++i) {
            const int line = i / perLine;
            const int column = i % perLine;
            geometry.parts.push_back({
                innerX + column * (columnWidth + gap),
                y + m.labelLine * s + line * (m.segment + m.segmentGap) * s,
                columnWidth, m.segment * s});
        }
        break;
    }
    case PanelRowKind::Tiles: {
        const float tileWidth = row.tileWidth * s;
        const float tileHeight = panelTileHeight(row, m) * s;
        const float gap = m.tileGap * s;
        for (std::size_t i = 0; i < row.options.size(); ++i) {
            geometry.parts.push_back({innerX + static_cast<float>(i) * (tileWidth + gap), y, tileWidth, tileHeight});
            geometry.addParts.push_back(i < row.tiles.size() && row.tiles[i].addAvailable
                ? panelTileKey(panelTileParts(row, geometry.parts.back(), s, m).picture, true, s) : OverlayRect{});
        }
        break;
    }
    case PanelRowKind::Buttons: {
        if (row.spinBox) {
            panelSpinBoxRow(row, geometry, s, m);
            break;
        }
        if (row.toolbar) {
            panelToolbarRow(row, innerX, y, innerWidth, s, m, &geometry);
            break;
        }
        if (m.compactControls || row.compact) {
            panelCompactRow(row, innerX, y, innerWidth, s, m, &geometry);
            break;
        }
        const int count = panelButtonCount(row);
        if (count > 0) {
            const float gap = m.segmentGap * s;
            const int perLine = panelButtonsPerLine(row, innerWidth, s, m);
            const float buttonWidth = std::max(
                0.0F, (innerWidth - gap * static_cast<float>(perLine - 1)) / static_cast<float>(perLine));
            const float top = y + (row.label.empty() ? 6.0F * s : m.labelLine * s + 4.0F * s);
            geometry.parts.resize(row.options.size());
            int placed = 0;
            for (std::size_t i = 0; i < row.options.size(); ++i) {
                if (row.buttonMinWidth > 0.0F && row.options[i].empty()) continue;
                geometry.parts[i] = {innerX + (placed % perLine) * (buttonWidth + gap),
                    top + (placed / perLine) * (m.segment + m.segmentGap) * s, buttonWidth, m.segment * s};
                ++placed;
            }
        }
        break;
    }
    case PanelRowKind::Shortcut: {
        // The key boxes side by side at the right end, together no more
        // than three fifths of the row; the action's name has the rest.
        const int count = static_cast<int>(row.options.size());
        if (count <= 0) break;
        const float gap = m.segmentGap * s;
        const float keyWidth = std::min(m.shortcutKeyWidth * s,
            std::max(0.0F, (innerWidth * 0.6F - gap * static_cast<float>(count - 1)) / static_cast<float>(count)));
        const float keyHeight = std::min(m.shortcutKeyHeight * s, rowHeight);
        const float top = y + (rowHeight - keyHeight) * 0.5F;
        for (int i = 0; i < count; ++i) {
            geometry.parts.push_back({innerX + innerWidth - static_cast<float>(count - i) * keyWidth -
                                          static_cast<float>(count - 1 - i) * gap,
                                      top, keyWidth, keyHeight});
        }
        break;
    }
    default:
        break;
    }
}

// Where a TextField's text runs: after the magnifier, if any, at the box's
// left, before the clear button or the box's rounded end. The painter draws
// the text here and App places the caret of a press and the input method's
// windows by it, so both measure from the same edge.
inline OverlayRect panelTextFieldTextBox(const PanelRow& row, const PanelRowGeometry& geometry, float scale) {
    const float s = std::max(0.0F, scale);
    const OverlayRect& box = geometry.control;
    const float left = box.x + (row.id == SettingId::EmbySearch ? 29.0F : row.field.magnifier ? 42.0F : 14.0F) * s;
    const float right = geometry.trailing.visible() ? geometry.trailing.x - 4.0F * s : box.right() - 16.0F * s;
    return {left, box.y, std::max(0.0F, right - left), box.height};
}

// A password's dot: the black circle Windows' own password box shows; a
// bullet is too small to count at the box's size.
inline constexpr wchar_t kPanelPasswordDot = L'\x25CF';

// The text a TextField shows: what was typed with an input method's
// composition at the caret, or, for a password, a dot for each code unit,
// so the caret's index into either counts the same.
inline std::wstring panelTextFieldShown(const PanelTextField& field) {
    std::wstring shown = textFieldShown(field.edit, field.composition);
    if (field.masked) shown.assign(shown.size(), kPanelPasswordDot);
    return shown;
}

// The drawn caret's width, which a long line's scroll leaves room for.
inline float panelTextFieldCaretWidth(float scale) { return std::max(1.0F, std::round(scale)); }

// The tabs fit beside the window controls or move to the line below.
// `strip` is what a toolbar asks of the upper line (panelStripWidths): it has
// it where the tabs stand there and all of it goes beside their words.
inline void sheetFrameLayout(PanelLayout& layout, const SheetFrame& frame, const CaptionLayout& window, float upper,
                             float lower, float s, const SheetFrameMetrics& f = {}, const PanelStrip& strip = {}) {
    const OverlayRect sheet = layout.sheet;
    layout.header = {sheet.x + f.pole * s, 0.0F, std::max(0.0F, sheet.width - f.pole * s), upper + lower};
    layout.framed = true;
    // The window's buttons do not slide with the sheet, nor the key beside
    // them, which would pass under them.
    const float edge = window.row.right();
    float buttons = edge;
    for (const auto& item : window.items) if (item.visible()) buttons = std::min(buttons, item.x);
    layout.windowButtons = {buttons, 0.0F, edge - buttons, upper};
    layout.fullEmby = frame.fullEmby;
    layout.noPlayer = frame.noPlayer;
    layout.docked = !frame.wholePage;
    if (layout.fullEmby) {
        // Only the return action shares the title strip in full-window Emby.
        const float inset = std::min(8.0F * s, sheet.width * 0.04F);
        const float room = std::max(0.0F, buttons - sheet.x - 2.0F * inset);
        layout.close = {sheet.x + inset, 0.0F, std::min((layout.noPlayer ? 77.0F : 136.0F) * s, room), upper};
        layout.header.height = upper;
        return;
    }
    if (layout.docked) {
        layout.pole = {sheet.x, upper, std::min(f.pole * s, sheet.width), std::max(0.0F, sheet.height - upper)};
        const float sign = std::min(30.0F * s, layout.header.width / 7.0F);
        const float right = sheet.right() - sign;
        layout.close = {right, upper, sign, lower};
        const bool canExpand = frame.face == static_cast<int>(SheetFace::Emby);
        if (canExpand) layout.expand = {right - sign, upper, sign, lower};
        const float left = layout.header.x;
        const float room = std::max(0.0F, right - sign - left);
        const float n = static_cast<float>(std::max<std::size_t>(1, frame.tabWords.size()));
        const float words = std::accumulate(frame.tabWords.begin(), frame.tabWords.end(), 0.0F);
        layout.faceSigns = room < 280.0F * s;
        const float gap = std::min(20.0F * s, (room - words) / n);
        float x = left;
        for (const float word : frame.tabWords) {
            const float width = layout.faceSigns ? std::min(f.sign * s, room / n) : word + gap;
            layout.faceTabs.push_back({x, upper, width, lower});
            x += width;
        }
        return;
    }
    const float hide = f.hideKey * s;
    const float start = layout.header.x;
    const bool keyBelow = buttons - hide < start;
    layout.close = keyBelow ? OverlayRect{std::max(edge - hide, start), upper,
                                          std::clamp(edge - start, 0.0F, hide), lower}
                            : OverlayRect{buttons - hide, 0.0F, hide, upper};

    float left = start + f.tabsInset * s;
    const std::size_t count = frame.tabWords.size();
    const float words = std::accumulate(frame.tabWords.begin(), frame.tabWords.end(), 0.0F);
    const float gaps = count > 1 ? static_cast<float>(count - 1) : 1.0F;
    const auto wordsFit = [&](float right) { return words + gaps * f.wordGapLeast * s <= right - left; };
    float beside = layout.close.x - f.tabsEnd * s;
    const float noteLeft = left;
    if (strip.keys > 0.0F && !keyBelow && frame.wholePage) {
        const float seam = 2.0F * s;
        const float back = strip.back > 0.0F ? start + seam + strip.back + 30.0F * s : left;
        const float keys = layout.close.x - seam - strip.keys;
        if (words + gaps * f.wordGapLeast * s <= keys - f.wordGapMost * s - back) {
            if (strip.back > 0.0F) layout.stripBack = {start + seam, 0.0F, strip.back, upper};
            layout.stripKeys = {keys, 0.0F, strip.keys, upper};
            left = back;
            beside = keys - f.wordGapMost * s;
        }
    }
    const bool above = !keyBelow && frame.wholePage && wordsFit(beside);
    const float right = above ? beside : keyBelow ? layout.close.x : sheet.right() - f.tabsEnd * s;
    const float top = above ? 0.0F : upper;
    const float height = above ? upper : lower;
    const float room = std::max(0.0F, right - left);
    layout.faceTabs.reserve(count);
    if (wordsFit(right)) {
        // Each tab reaches half way to the next word.
        const float gap = std::min((room - words) / gaps, f.wordGapMost * s);
        float x = left - gap * 0.5F;
        for (const float word : frame.tabWords) {
            layout.faceTabs.push_back({x, top, word + gap, height});
            x += word + gap;
        }
    } else {
        layout.faceSigns = true;
        const std::size_t face = static_cast<std::size_t>(std::max(0, frame.face));
        const float word = (face < count ? frame.tabWords[face] : 0.0F) + 2.0F * f.signWordPad * s;
        layout.faceWord = room - word >= f.signLeast * s * gaps;
        const float sign = std::min(f.sign * s, layout.faceWord ? (room - word) / gaps
                                                                : room / static_cast<float>(std::max<std::size_t>(1, count)));
        float x = left - f.signWordPad * s;
        for (std::size_t i = 0; i < count; ++i) {
            const float width = i == face && layout.faceWord ? word : sign;
            layout.faceTabs.push_back({x, top, width, height});
            x += width;
        }
    }
    // What the face holds, on the line without the tabs, where a few words
    // have room.
    const float noteEnd = above ? sheet.right() - f.tabsEnd * s
                                : (keyBelow ? buttons : layout.close.x) - f.signWordPad * s;
    if (noteEnd - noteLeft >= f.sign * s) {
        layout.note = {noteLeft, above ? upper : 0.0F, noteEnd - noteLeft, above ? lower : upper};
    }
}

// The parts of the toolbar on the sheet's upper line, over what its row's box
// gave them: Back left of the tabs and the others in line right of them. Back
// in the heading over the row stays there.
inline void panelStripParts(PanelRowGeometry& geometry, const PanelRow& row, const PanelLayout& layout, float s,
                            const PanelMetrics& m) {
    float at = layout.stripKeys.x;
    for (std::size_t i = 0; i < geometry.parts.size() && i < row.options.size(); ++i) {
        if (row.options[i].empty() || (i == 0 && row.leadAbove)) continue;
        if (i == 0 && panelStripBack(row)) {
            geometry.parts[0] = layout.stripBack;
            continue;
        }
        const float width = panelStripKey(row, i, m) * s;
        geometry.parts[i] = {std::round(at), layout.stripKeys.y, std::round(at + width) - std::round(at),
                             layout.stripKeys.height};
        at += width + m.toolbarSeam * s;
    }
}

// `slide` is 0 while the sheet is off screen and 1 when fully in; the sheet
// travels a short distance rather than its whole width so the fade carries
// the motion. `scroll` is clamped to what the content allows.
// `sheetWidth` is how wide it is: the whole client with nothing playing, and
// the right part of it -- docked, as PotPlayer's playlist -- beside a video.
// `frame` lays the sheet over the videos out in its frame (SheetFrame), whose
// two lines are the header; `captionTop`, the player's caption strip, is the
// upper one. Without one it is a window of its own, the settings': a caption
// strip across its top, as tall as the player's with the same square close at
// its right end (CaptionMetrics) and its title small at its left, and the
// header under that. `tabCount` puts that many tabs in a column down its left,
// the header and rows beside it; their captions are App's (settingsTabName)
// and the rows are the chosen tab's.
// Laid out into `layout`, whose rows' storage is used again: App lays the
// sheet out every frame, a long list's rows with it. A bare row
// (contentPending) gets its box alone; App places the parts of those it
// fills (panelRowParts).
inline void settingsPanelLayoutInto(
    PanelLayout& layout, float width, float height, float scale, const std::vector<PanelRow>& rows,
    float scroll, float slide, const PanelMetrics& m, float sheetWidth,
    float captionTop = 0.0F, int tabCount = 0, const SheetFrame* frame = nullptr) {
    {
        std::vector<PanelRowGeometry> kept = std::move(layout.rows);
        layout = PanelLayout{};
        layout.rows = std::move(kept);
    }
    const float s = std::max(0.0F, scale);
    if (width <= 0.0F || height <= 0.0F || s <= 0.0F) {
        layout.rows.clear();
        return;
    }
    const CaptionMetrics caption{};
    const float headerTop = std::clamp(frame ? captionTop : caption.rowHeight * s, 0.0F, height);
    sheetWidth = std::clamp(sheetWidth, 0.0F, width);
    const float travel = 48.0F * s * (1.0F - std::clamp(slide, 0.0F, 1.0F));
    // The bar stands under a sheet in its frame while it is up.
    const float foot = frame ? std::clamp(frame->foot, 0.0F, height) : height;
    const float steadyFoot = frame ? std::clamp(frame->steadyFoot, 0.0F, foot) : height;
    layout.sheet = {width - sheetWidth + travel, 0.0F, sheetWidth, foot};
    // With tabs, their column takes the sheet's left and the header, the
    // content and the rows the rest.
    const float tabColumnWidth = tabCount > 0 ? panelTabColumnWidth(sheetWidth, s, m) : 0.0F;
    const SheetFrameMetrics f{};
    const float headerHeight = std::min((frame ? f.tabsRow : m.windowHeaderHeight) * s, height - headerTop);
    layout.header = {layout.sheet.x + tabColumnWidth, headerTop, sheetWidth - tabColumnWidth, headerHeight};
    // The leading pinned rows, and of a page that fills the window the one
    // among them that stands on the sheet's upper line.
    std::size_t leading = 0;
    int strip = -1;
    while (leading < rows.size() && rows[leading].pinned) {
        if (strip < 0 && rows[leading].strip) strip = static_cast<int>(leading);
        ++leading;
    }
    if (frame) {
        sheetFrameLayout(layout, *frame, captionLayout(width, height, s), headerTop, headerHeight, s, f,
                         strip >= 0 ? panelStripWidths(rows[static_cast<std::size_t>(strip)], s, m) : PanelStrip{});
        if (layout.stripKeys.visible()) layout.stripRow = strip;
    } else {
        // Close square at the strip's right end and the title small at its
        // left, inset as the player's (captionLayout).
        layout.caption = {layout.sheet.x, 0.0F, sheetWidth, headerTop};
        const float button = std::min(caption.button * s, sheetWidth);
        layout.close = {layout.sheet.right() - button, 0.0F, button, headerTop};
        if (tabCount > 0)
            layout.minimize = {layout.close.x - button, 0.0F, button, headerTop};
        const float inset = tabCount > 0 ? 35.0F * s : caption.titleInset * s;
        layout.captionTitle = {layout.sheet.x + inset, 0.0F,
                               std::max(0.0F, layout.close.x - layout.minimize.width - layout.sheet.x - 2.0F * inset), headerTop};
    }
    const float pad = m.pad * s;
    float innerX = layout.header.x + pad;
    float innerWidth = std::max(0.0F, layout.header.width - pad * 2.0F);
    if (frame) {
        const PanelRowsSpan span = panelRowsSpan(sheetWidth, s, frame->column, f);
        innerX = layout.sheet.x + span.left;
        innerWidth = span.width;
    }
    if (frame && m.cards && !rows.empty() && rows.front().tool == SheetTool::SetTools) {
        innerX = layout.sheet.x + 8.0F * s;
        innerWidth = std::max(0.0F, sheetWidth - 17 * s);
        if (frame->column > 0.0F) innerWidth = std::min(innerWidth, frame->column * s);
    }
    // Home already shows the account in its toolbar. Only wrapped tabs need a second line.
    if (!layout.docked && !layout.faceTabs.empty() && layout.faceTabs.front().y == 0.0F &&
        !rows.empty() && rows.front().id == SettingId::EmbyNav && !panelStripBack(rows.front())) {
        layout.header.height = headerTop;
        layout.note = {};
    }
    float contentTop = layout.header.bottom();
    if (tabCount > 0) {
        // The column reaches the window's top and bottom, and the tabs stand
        // in it one a line, as a window's navigation, the first level with
        // the header.
        layout.tabColumn = {layout.sheet.x, layout.sheet.y, tabColumnWidth, height};
        const float inset = m.tabInset * s;
        const float tabHeight = m.tabHeight * s;
        const float gap = m.tabGap * s;
        // A search box takes that place, and the tabs follow under the header.
        const float firstTab = m.tabSearch ? contentTop + gap : headerTop + (headerHeight - tabHeight) * 0.5F;
        if (m.tabSearch) {
            const float boxHeight = std::min(m.tabSearchHeight * s, headerHeight);
            layout.search = {layout.sheet.x + inset, headerTop + (headerHeight - boxHeight) * 0.5F,
                             std::max(0.0F, tabColumnWidth - 2.0F * inset), boxHeight};
            if (m.tabSearchClear) {
                const float size = std::min(m.trailingSize * s, boxHeight) - 4.0F * s;
                layout.searchClear = {layout.search.right() - 4.0F * s - size,
                                      layout.search.y + (boxHeight - size) * 0.5F, size, size};
            }
        }
        layout.tabs.reserve(static_cast<std::size_t>(tabCount));
        for (int i = 0; i < tabCount; ++i) {
            layout.tabs.push_back({layout.sheet.x + inset, firstTab + static_cast<float>(i) * (tabHeight + gap),
                                   std::max(0.0F, tabColumnWidth - 2.0F * inset), tabHeight});
        }
    }
    // Where a row stands across the sheet: in its frame some reach further
    // than the others.
    const auto spanOf = [&](const PanelRow& row) {
        return frame ? panelRowSpan(row, sheetWidth, s, frame->column, f) : PanelRowsSpan{innerX - layout.sheet.x, innerWidth};
    };
    const auto heightOf = [&](std::size_t index, float rowWidth) {
        if (static_cast<int>(index) == layout.stripRow) return 0.0F;
        const auto& row = rows[index];
        if (frame && frame->transcript && row.id == SettingId::SubtitleLine && row.twoLine &&
            row.param >= 0 && rowWidth >= 296.0F * s) {
            const auto& lines = frame->transcript->entries();
            const auto at = static_cast<std::size_t>(row.param);
            if (at < lines.size() && lines[at].rest.empty()) return m.itemRow * s;
        }
        return panelRowHeight(row, s, m, rowWidth);
    };
    // The leading pinned rows, unless they would leave the rest less than
    // half of the room: a short window scrolls everything as before.
    float pinnedHeight = 0.0F;
    for (; layout.pinnedRows < leading; ++layout.pinnedRows) {
        pinnedHeight += heightOf(layout.pinnedRows, spanOf(rows[layout.pinnedRows]).width);
    }
    if (pinnedHeight > 0.0F && rows[leading - 1].toolbar && !browserToolbar(rows[leading - 1])) pinnedHeight += m.toolbarPad * s;
    // The information page can begin directly below the top toolbar.
    if (layout.stripRow >= 0 && pinnedHeight <= 0.0F && leading < rows.size() &&
        rows[leading].kind == PanelRowKind::MediaDetail && rows[leading].mediaDetail.compactActions) {
        contentTop = headerTop;
        layout.note = {};
    }
    if (pinnedHeight > std::max(0.0F, steadyFoot - contentTop) * 0.5F) {
        layout.pinnedRows = 0;
    } else if (layout.pinnedRows > 0) {
        layout.pinned = {layout.header.x, contentTop, layout.header.width, pinnedHeight};
        contentTop += pinnedHeight;
    }
    layout.content = {layout.header.x, contentTop, layout.header.width, std::max(0.0F, foot - contentTop)};
    layout.steadyHeight = std::max(0.0F, steadyFoot - contentTop);
    layout.shown = layout.content;
    if (frame) layout.shown.height = std::max(0.0F, std::clamp(frame->paintFoot, foot, height) - contentTop);

    // With cards, a row of the content but a header stands on one, inset
    // from its sides; a card opens at the first such row after a header,
    // or at the content's top, and closes at the next header or the end. A
    // row that asks for a card of its own (newCard) closes the one open and
    // opens the next, a gap under it; one that asks for none (offCard)
    // closes it and stands at the content's width.
    const float cardInset = panelCardInset(s, m);
    const float cardEdge = m.cardEdge * s;
    const float cardGap = m.cardGap * s;
    // A row asking to be pinned that a short sheet scrolls stands on none
    // either (panelRowStandsOnCard).
    const auto onCard = [&](std::size_t index) {
        return m.cards && index >= layout.pinnedRows && panelRowStandsOnCard(rows[index]);
    };
    const auto closesCard = [&](std::size_t index, bool card) { return !card || rows[index].newCard; };
    // A card opening at the content's top, or under a row standing on none
    // but a header, has the gap above it that one under a card has.
    const auto gapAbove = [&](std::size_t index) {
        return index == layout.pinnedRows || rows[index - 1].offCard || rows[index - 1].pinned ? cardGap : 0.0F;
    };

    // Each row's box but its place first, the content's height with them.
    // Summed in double: over thousands of lines a float's rounding adds up
    // to more than a line, another sum at every width.
    layout.rows.resize(rows.size());
    double total = 0.0;
    bool cardOpen = false;
    for (std::size_t index = 0; index < rows.size(); ++index) {
        const bool card = onCard(index);
        const PanelRowsSpan span = card ? PanelRowsSpan{innerX - layout.sheet.x + cardInset,
                                                        std::max(0.0F, innerWidth - 2.0F * cardInset)}
                                        : spanOf(rows[index]);
        const float rowHeight = heightOf(index, span.width);
        layout.rows[index].row = {layout.sheet.x + span.left, 0.0F, span.width, rowHeight};
        if (index < layout.pinnedRows) continue;
        if (cardOpen && closesCard(index, card)) {
            total += cardEdge + cardGap;
            cardOpen = false;
        }
        if (card && !cardOpen) total += gapAbove(index) + cardEdge;
        cardOpen = card;
        total += rowHeight;
    }
    if (cardOpen) total += cardEdge;
    layout.contentHeight = static_cast<float>(total + m.bottomPad * s);
    layout.maxScroll = std::max(0.0F, layout.contentHeight - layout.steadyHeight);
    const float clampedScroll = std::clamp(scroll, 0.0F, layout.maxScroll);
    layout.scroll = clampedScroll;
    if (layout.maxScroll > 0.0F) {
        const float wide = kPanelScrollStrip * s;
        layout.scrollbar = {layout.sheet.right() - wide, layout.content.y, wide, layout.content.height};
    }

    // Pinned rows go down their band unscrolled, the others down the content
    // and their cards with them.
    double pinnedY = layout.pinned.y;
    double scrolledY = static_cast<double>(layout.content.y) - clampedScroll;
    cardOpen = false;
    const auto closeCard = [&](std::size_t end) {
        PanelCard& open = layout.cards.back();
        open.end = end;
        open.box.height = static_cast<float>(scrolledY + cardEdge - open.box.y);
    };
    for (std::size_t index = 0; index < rows.size(); ++index) {
        const auto& row = rows[index];
        auto& geometry = layout.rows[index];
        double& cursor = index < layout.pinnedRows ? pinnedY : scrolledY;
        if (index >= layout.pinnedRows) {
            const bool card = onCard(index);
            if (cardOpen && closesCard(index, card)) {
                closeCard(index);
                cursor += cardEdge + cardGap;
                cardOpen = false;
            }
            if (card && !cardOpen) {
                cursor += gapAbove(index);
                layout.cards.push_back({{innerX, static_cast<float>(cursor), innerWidth, 0.0F}, index, index});
                cursor += cardEdge;
            }
            // A card opened by the row of what plays is marked, as a video
            // set's; a list's card holding a playing entry among others is
            // not, the entry wearing its video's tag instead.
            if (card && row.current && row.kind != PanelRowKind::Item && layout.cards.back().first == index) {
                layout.cards.back().current = true;
            }
            cardOpen = card;
        }
        geometry.row.y = static_cast<float>(cursor);
        cursor += geometry.row.height;
        if (!row.contentPending) {
            panelRowParts(geometry, row, s, m);
            if (static_cast<int>(index) == layout.stripRow) panelStripParts(geometry, row, layout, s, m);
            continue;
        }
        // A bare row: its box alone, whatever the slot held before.
        geometry.control = {};
        geometry.trailing = {};
        geometry.compact = false;
        geometry.label = {};
        geometry.value = {};
        geometry.description = {};
        if (!geometry.parts.empty()) geometry.parts.clear();
        if (!geometry.addParts.empty()) geometry.addParts.clear();
        // Only a laid-out information page has a height (or NaN).
        if (!(geometry.mediaDetail.height == 0.0F)) geometry.mediaDetail = {};
    }
    if (cardOpen) closeCard(rows.size());
}

inline PanelLayout settingsPanelLayout(
    float width, float height, float scale, const std::vector<PanelRow>& rows,
    float scroll, float slide, const PanelMetrics& m, float sheetWidth,
    float captionTop = 0.0F, int tabCount = 0, const SheetFrame* frame = nullptr) {
    PanelLayout layout;
    settingsPanelLayoutInto(layout, width, height, scale, rows, scroll, slide, m, sheetWidth, captionTop,
                            tabCount, frame);
    return layout;
}

// The first of the rows laid down the content -- those after the pinned
// ones, which follow each other in order -- whose bottom is at `y` or below:
// where a scan of what shows from `y` down starts.
inline std::size_t panelFirstRowReaching(const PanelLayout& layout, float y) {
    const auto begin = layout.rows.begin() + static_cast<std::ptrdiff_t>(std::min(layout.pinnedRows, layout.rows.size()));
    return static_cast<std::size_t>(std::partition_point(begin, layout.rows.end(), [y](const PanelRowGeometry& geometry) {
        return geometry.row.bottom() < y;
    }) - layout.rows.begin());
}

// Where a browser's list stands: its first entry in view (panelRowInView),
// by the number its run gives it, how much of its line -- its row, or the
// tiles beside it -- is scrolled over the content's top, as a share, and how
// far under that top the line begins, in 96-DPI units: under a header or
// what a page says above its list. One of the two is 0.
struct PanelListPlace {
    int param{};
    float share{};
    float below{};
    friend bool operator==(const PanelListPlace&, const PanelListPlace&) = default;
};

// The place of the list laid out in `layout` when it is scrolled to
// `scroll`, which need not be where it was laid out. Where no line's middle
// shows, as in a sheet lower than a tile, the line reaching the content's
// top; one that only touches it, as the line above one scrolled to it does,
// is not shown. None without a list, nor where the list has not come up into
// the content yet, as under a long biography being read: what is read there
// is no entry's place.
inline std::optional<PanelListPlace> panelListPlaceAt(const PanelLayout& layout, const std::vector<PanelListRun>& runs,
                                                      float scroll, float scale) {
    if (runs.empty() || scale <= 0.0F) return std::nullopt;
    const auto& content = layout.content;
    const float moved = layout.scroll - scroll;
    std::optional<std::size_t> reaching;
    std::optional<std::size_t> shown;
    auto run = runs.begin();
    for (std::size_t row = panelFirstRowReaching(layout, content.y + 1.0F - moved); row < layout.rows.size(); ++row) {
        while (run != runs.end() && row >= run->at + run->rowCount()) ++run;
        if (run == runs.end()) break;
        const OverlayRect& box = layout.rows[row].row;
        if (box.y + moved >= content.bottom()) break;
        if (!run->contains(row)) continue;
        if (!reaching) reaching = row;
        const float middle = box.y + moved + box.height * 0.5F;
        if (middle < content.y || middle > content.bottom()) continue;
        shown = row;
        break;
    }
    if (!shown) shown = reaching;
    if (!shown) return std::nullopt;
    const auto of = std::find_if(runs.begin(), runs.end(), [&](const PanelListRun& each) { return each.contains(*shown); });
    const OverlayRect& box = layout.rows[*shown].row;
    const float top = box.y + moved - content.y;
    const std::size_t line = of->kind == PanelRowKind::Tiles ? static_cast<std::size_t>(std::max(1, of->perLine)) : 1;
    return PanelListPlace{of->paramOf((*shown - of->at) * line),
                          box.height > 0.0F ? std::clamp(-top / box.height, 0.0F, 1.0F) : 0.0F,
                          std::max(0.0F, top) / scale};
}

// The scroll at which the list `id` would stand at `place`, also past its
// ends, whatever the scroll it is laid out at: the same as long as nothing
// over the entry comes, goes or changes its height. None where the list does
// not have that entry.
inline std::optional<double> panelListPlaceScroll(const PanelLayout& layout, const std::vector<PanelListRun>& runs,
                                                  SettingId id, const PanelListPlace& place, float scale) {
    const auto row = panelListRowOf(runs, id, place.param);
    if (!row || *row >= layout.rows.size()) return std::nullopt;
    const OverlayRect& box = layout.rows[*row].row;
    return static_cast<double>(box.y) - layout.content.y + layout.scroll + place.share * box.height - place.below * scale;
}

// The scroll that puts it there as far as its ends let it.
inline std::optional<float> panelScrollToListPlace(const PanelLayout& layout, const std::vector<PanelListRun>& runs,
                                                   SettingId id, const PanelListPlace& place, float scale) {
    const auto scroll = panelListPlaceScroll(layout, runs, id, place, scale);
    if (!scroll) return std::nullopt;
    return std::clamp(static_cast<float>(*scroll), 0.0F, layout.maxScroll);
}

// Field is a TextField's box, which takes the caret on the press itself;
// a search box's clear button is Trailing, a click like any other.
// Switch is a tab of the sheet's faces, Tab one of the settings window's.
// DropDown is a drop-down Choice's box, which opens its list. A band of an
// Equalizer row is a Slider with the band in `part` and its level, from the
// bottom up, in `fraction`.
// Search is the settings window's search box over its tabs, SearchClear
// the clear button inside it.
enum class PanelHitKind { None, Outside, Sheet, Close, Minimize, Toggle, Segment, Button, Slider, Trailing, Item, Tile, Scrollbar, Add, Tab, Switch, Field,
                          DropDown, Search, SearchClear };

struct PanelHit {
    PanelHitKind kind{PanelHitKind::None};
    int row{-1};
    int part{-1};
    float fraction{};
};

// The greyed row under a point in the pinned band or the content; -1 for
// none, or for a row that is not greyed. The hit test answers a greyed row
// as the sheet, but a pointer resting on one still shows its hint, which
// can say why it is greyed (until 2026-11-07 it was never shown).
inline int panelGreyedRowAt(float px, float py, const PanelLayout& layout, const std::vector<PanelRow>& rows) {
    const bool pinned = layout.pinned.contains(px, py);
    if (!pinned && !layout.content.contains(px, py)) return -1;
    const std::size_t first = pinned ? 0 : panelFirstRowReaching(layout, py);
    const std::size_t last = pinned ? std::min(layout.pinnedRows, layout.rows.size()) : layout.rows.size();
    for (std::size_t i = first; i < last && i < rows.size(); ++i) {
        const auto& row = layout.rows[i].row;
        if (!pinned && row.y > py) break;
        if (row.contains(px, py)) {
            const bool hasToolHint = rows[i].tool != SheetTool::None && !rows[i].hint.empty();
            return rows[i].enabled && !hasToolHint ? -1 : static_cast<int>(i);
        }
    }
    return -1;
}

// Rows are only live inside the content clip; a disabled row swallows the
// click as "Sheet" so nothing beneath it reacts.
inline PanelHit settingsPanelHitTest(
    float px, float py, const PanelLayout& layout, const std::vector<PanelRow>& rows,
    float railInset = 0.0F) {
    if (!layout.sheet.contains(px, py)) return {PanelHitKind::Outside};
    if (layout.close.contains(px, py)) return {PanelHitKind::Close};
    if (layout.minimize.contains(px, py)) return {PanelHitKind::Minimize};
    if (layout.expand.contains(px, py)) return {PanelHitKind::Switch, -1, kSheetExpand};
    // A face's tab is hit by its index in `part`.
    for (std::size_t i = 0; i < layout.faceTabs.size(); ++i) {
        if (layout.faceTabs[i].contains(px, py)) return {PanelHitKind::Switch, -1, static_cast<int>(i)};
    }
    // The toolbar on their line; Back in the heading under it is that row's.
    if (layout.stripRow >= 0 && static_cast<std::size_t>(layout.stripRow) < std::min(rows.size(), layout.rows.size()) &&
        rows[static_cast<std::size_t>(layout.stripRow)].enabled) {
        const auto& parts = layout.rows[static_cast<std::size_t>(layout.stripRow)].parts;
        for (std::size_t part = 0; part < parts.size(); ++part) {
            if (parts[part].contains(px, py)) return {PanelHitKind::Button, layout.stripRow, static_cast<int>(part)};
        }
    }
    // The search box over the tabs, its clear button first.
    if (layout.searchClear.visible() && layout.searchClear.contains(px, py)) return {PanelHitKind::SearchClear};
    if (layout.search.visible() && layout.search.contains(px, py)) return {PanelHitKind::Search};
    // A tab is hit by its index in `part`; the column around the tabs is
    // the sheet.
    for (std::size_t i = 0; i < layout.tabs.size(); ++i) {
        if (layout.tabs[i].contains(px, py)) return {PanelHitKind::Tab, -1, static_cast<int>(i)};
    }
    if (layout.tabColumn.contains(px, py)) return {PanelHitKind::Sheet};
    if (layout.scrollbar.visible() && layout.scrollbar.contains(px, py)) return {PanelHitKind::Scrollbar};
    // The pinned band holds the leading rows, the content the others.
    const bool pinned = layout.pinned.contains(px, py);
    if (!pinned && !layout.content.contains(px, py)) return {PanelHitKind::Sheet};
    // The content's rows follow each other down, so the search starts at the
    // first one reaching the point and stops at the first one below it.
    const std::size_t first = pinned ? 0 : panelFirstRowReaching(layout, py);
    const std::size_t last = pinned ? std::min(layout.pinnedRows, layout.rows.size()) : layout.rows.size();
    for (std::size_t i = first; i < last && i < rows.size(); ++i) {
        const auto& geometry = layout.rows[i];
        if (!pinned && geometry.row.y > py) break;
        if (!geometry.row.contains(px, py)) continue;
        const int index = static_cast<int>(i);
        if (!rows[i].enabled) return {PanelHitKind::Sheet};
        switch (rows[i].kind) {
        case PanelRowKind::Header:
            // The Back of the toolbar under a page's heading.
            if (rows[i].crumb && i + 1 < rows.size() && i + 1 < layout.rows.size() && rows[i + 1].leadAbove &&
                rows[i + 1].enabled && !layout.rows[i + 1].parts.empty() && layout.rows[i + 1].parts[0].contains(px, py)) {
                return {PanelHitKind::Button, index + 1, 0};
            }
            // A switch's segment, as a Choice row's, or its button.
            for (std::size_t part = 0; part < geometry.parts.size(); ++part) {
                if (geometry.parts[part].contains(px, py)) {
                    return {rows[i].headerButton ? PanelHitKind::Button : PanelHitKind::Segment, index,
                            static_cast<int>(part)};
                }
            }
            return {PanelHitKind::Sheet};
        case PanelRowKind::Toggle:
            // The whole row flips a toggle, not just the switch.
            return {PanelHitKind::Toggle, index};
        case PanelRowKind::CompactItem:
        case PanelRowKind::Item:
            if (geometry.trailing.contains(px, py)) return {PanelHitKind::Trailing, index, rows[i].playingPosition};
            if (!geometry.addParts.empty() && geometry.addParts[0].contains(px, py)) {
                return {PanelHitKind::Add, index, 0};
            }
            return {PanelHitKind::Item, index};
        case PanelRowKind::Tiles:
            for (std::size_t part = 0; part < geometry.parts.size(); ++part) {
                if (part < geometry.addParts.size() && geometry.addParts[part].contains(px, py)) {
                    return {PanelHitKind::Add, index, static_cast<int>(part)};
                }
                if (geometry.parts[part].contains(px, py)) {
                    return {PanelHitKind::Tile, index, static_cast<int>(part)};
                }
            }
            return {PanelHitKind::Sheet};
        case PanelRowKind::Slider:
            if (geometry.trailing.contains(px, py)) return {PanelHitKind::Trailing, index};
            if (geometry.control.contains(px, py)) {
                return {PanelHitKind::Slider, index, -1, railFraction(px, geometry.control, railInset)};
            }
            return {PanelHitKind::Sheet};
        case PanelRowKind::Equalizer:
            for (std::size_t part = 0; part < geometry.parts.size(); ++part) {
                if (geometry.parts[part].contains(px, py)) {
                    return {PanelHitKind::Slider, index, static_cast<int>(part),
                            verticalRailFraction(py, geometry.parts[part], railInset)};
                }
            }
            return {PanelHitKind::Sheet};
        case PanelRowKind::Choice:
            if (rows[i].dropDown) {
                if (geometry.trailing.contains(px, py)) return {PanelHitKind::Trailing, index};
                return geometry.control.contains(px, py) ? PanelHit{PanelHitKind::DropDown, index}
                                                         : PanelHit{PanelHitKind::Sheet};
            }
            for (std::size_t part = 0; part < geometry.parts.size(); ++part) {
                if (geometry.parts[part].contains(px, py)) {
                    return {PanelHitKind::Segment, index, static_cast<int>(part)};
                }
            }
            return {PanelHitKind::Sheet};
        case PanelRowKind::MediaDetail:
        case PanelRowKind::Buttons:
        case PanelRowKind::Shortcut:
            // A spin box's number is typed into, as a text box is.
            if (rows[i].spinBox && geometry.value.contains(px, py)) return {PanelHitKind::Field, index};
            for (std::size_t part = 0; part < geometry.parts.size(); ++part) {
                if (geometry.parts[part].contains(px, py)) {
                    if (part == 0 && (rows[i].id == SettingId::EmbyToolbar || rows[i].id == SettingId::LocalToolbar)) {
                        const auto& view = geometry.parts[0];
                        const bool tiles = px >= view.x + view.width/2;
                        if (rows[i].id == SettingId::LocalToolbar || tiles != (rows[i].selected > 0))
                            return {PanelHitKind::Button, index, tiles ? kPanelViewTiles : kPanelViewList};
                    }
                    return {PanelHitKind::Button, index, static_cast<int>(part)};
                }
            }
            return {PanelHitKind::Sheet};
        case PanelRowKind::TextField:
            if (rows[i].id == SettingId::EmbySearch) {
                for (std::size_t part = 0; part < geometry.parts.size(); ++part)
                    if (geometry.parts[part].contains(px, py)) return {PanelHitKind::Button, index, static_cast<int>(part)};
            }
            if (geometry.trailing.visible() && geometry.trailing.contains(px, py)) return {PanelHitKind::Trailing, index};
            if (geometry.control.contains(px, py)) return {PanelHitKind::Field, index};
            return {PanelHitKind::Sheet};
        default:
            return {PanelHitKind::Sheet};
        }
    }
    return {PanelHitKind::Sheet};
}

// ---------------------------------------------------------------------------
// The ring: the settings window by the keyboard (AppSettingsKeys.cpp)

// Where the ring can stand among the rows: on one control of a row -- the
// row's place, and which of its segments, buttons, key boxes or bands -- or,
// `trailing`, on the small button at the end of a slider or after a
// drop-down's box.
struct PanelRingStop {
    int row{-1};
    int part{};
    bool trailing{};
    bool operator==(const PanelRingStop&) const = default;
};

inline bool panelRingHasTrailing(const PanelRow& row) {
    return row.trailingToggle || (row.dropDown && !row.trailingButton.empty());
}

// How many places the ring has along a row, for Left and Right: one a
// segment, button, key box or band; one in all for a switch, a rail, a line
// and for a drop-down's or a spin box's box; none for a row that only says
// something. A greyed row has as many as when it is live.
inline int panelRingParts(const PanelRow& row) {
    switch (row.kind) {
    case PanelRowKind::Toggle:
    case PanelRowKind::Slider:
    case PanelRowKind::Item:
        return 1;
    case PanelRowKind::Choice:
        // An empty list's box still, where a button follows it.
        return row.dropDown ? (row.options.empty() && row.trailingButton.empty() ? 0 : 1)
                            : static_cast<int>(row.options.size());
    case PanelRowKind::Buttons:
        return row.spinBox ? 1 : static_cast<int>(row.options.size());
    case PanelRowKind::Header:
    case PanelRowKind::Shortcut:
    case PanelRowKind::Equalizer:
        return static_cast<int>(row.options.size());
    default:
        return 0;
    }
}

// Whether the ring stops at a row as it goes up and down: a live control,
// but never the buttons over the Keys tab's list. Those put every key back,
// or clear one, at once and with no way back, so they are the mouse's alone.
inline bool panelRingStopsAt(const PanelRow& row) {
    return row.enabled && row.id != SettingId::ShortcutCommand && panelRingParts(row) > 0;
}

// The part the ring comes to a row on: of segments the one chosen, so a key
// pressed out of habit there chooses what is chosen already; else the first.
inline int panelRingFirstPart(const PanelRow& row) {
    const bool segments = row.kind == PanelRowKind::Header || (row.kind == PanelRowKind::Choice && !row.dropDown);
    return segments && row.selected >= 0 && row.selected < panelRingParts(row) ? row.selected : 0;
}

// The next stop down (`direction` 1) or up (-1) from one, or the first or
// the last from none: every live control in the rows' order, a slider's
// button right after its rail, a drop-down's after its box. None past the
// last.
inline std::optional<PanelRingStop> panelRingStep(const std::vector<PanelRow>& rows, std::optional<PanelRingStop> from,
                                                  int direction) {
    const int count = static_cast<int>(rows.size());
    if (from && from->row >= 0 && from->row < count) {
        const PanelRow& row = rows[static_cast<std::size_t>(from->row)];
        if (direction > 0 && !from->trailing && panelRingHasTrailing(row) && panelRingStopsAt(row)) {
            return PanelRingStop{from->row, 0, true};
        }
        if (direction < 0 && from->trailing) return PanelRingStop{from->row, 0, false};
    }
    for (int i = from ? from->row + direction : direction > 0 ? 0 : count - 1; i >= 0 && i < count; i += direction) {
        const PanelRow& row = rows[static_cast<std::size_t>(i)];
        if (panelRingStopsAt(row)) return PanelRingStop{i, panelRingFirstPart(row), direction < 0 && panelRingHasTrailing(row)};
    }
    return std::nullopt;
}

// The part beside one along its row, the same at an end.
inline int panelRingStepPart(const PanelRow& row, int part, int direction) {
    const int to = part + direction;
    return to >= 0 && to < panelRingParts(row) ? to : part;
}

// Where the ring goes when its row does: the stop now where the row was, or
// after it, else the last one left. None when no control is.
inline std::optional<PanelRingStop> panelRingNear(const std::vector<PanelRow>& rows, int wasRow) {
    for (std::size_t i = static_cast<std::size_t>(std::max(0, wasRow)); i < rows.size(); ++i) {
        if (panelRingStopsAt(rows[i])) return PanelRingStop{static_cast<int>(i), panelRingFirstPart(rows[i])};
    }
    return panelRingStep(rows, std::nullopt, -1);
}

// What a press on the ring's control is: the hit the mouse has there, so
// both go the same way (App::activateSettingsHit). A spin box's is its
// number, a slider's its rail, which has nothing to press.
inline PanelHit panelRingHit(const std::vector<PanelRow>& rows, const PanelRingStop& stop) {
    if (stop.row < 0 || stop.row >= static_cast<int>(rows.size())) return {};
    const PanelRow& row = rows[static_cast<std::size_t>(stop.row)];
    if (stop.trailing) return {PanelHitKind::Trailing, stop.row};
    switch (row.kind) {
    case PanelRowKind::Toggle: return {PanelHitKind::Toggle, stop.row};
    case PanelRowKind::Item: return {PanelHitKind::Item, stop.row};
    case PanelRowKind::Slider: return {PanelHitKind::Slider, stop.row};
    case PanelRowKind::Equalizer: return {PanelHitKind::Slider, stop.row, stop.part};
    case PanelRowKind::Header:
        return {row.headerButton ? PanelHitKind::Button : PanelHitKind::Segment, stop.row, stop.part};
    case PanelRowKind::Choice:
        return row.dropDown ? PanelHit{PanelHitKind::DropDown, stop.row}
                            : PanelHit{PanelHitKind::Segment, stop.row, stop.part};
    case PanelRowKind::Buttons:
    case PanelRowKind::Shortcut:
        return row.spinBox ? PanelHit{PanelHitKind::Field, stop.row} : PanelHit{PanelHitKind::Button, stop.row, stop.part};
    default: return {};
    }
}

// The control the ring is round, as the layout has it.
inline OverlayRect panelRingControl(const PanelLayout& layout, const std::vector<PanelRow>& rows,
                                    const PanelRingStop& stop) {
    const auto index = static_cast<std::size_t>(std::max(0, stop.row));
    if (stop.row < 0 || index >= rows.size() || index >= layout.rows.size()) return {};
    const PanelRow& row = rows[index];
    const PanelRowGeometry& geometry = layout.rows[index];
    if (stop.trailing) return geometry.trailing;
    if (row.kind == PanelRowKind::Item) return geometry.row;
    if (row.kind == PanelRowKind::Toggle || row.kind == PanelRowKind::Slider || row.dropDown || row.spinBox) {
        return geometry.control;
    }
    return stop.part >= 0 && static_cast<std::size_t>(stop.part) < geometry.parts.size()
        ? geometry.parts[static_cast<std::size_t>(stop.part)] : OverlayRect{};
}

// The ring as it is drawn: its outer edge and how round that is, and
// whether it is cut off with the rows as they scroll. Empty for none.
inline constexpr float kPanelRingWidth = 2.0F;
struct PanelRing {
    OverlayRect box;
    float radius{};
    bool withRows{};
};

// Round a control the ring stands just outside it, its corners the
// control's (Overlay's controlRadius, a switch's its half height) and its
// own width more. A page's name, a result and a band of the equalizer fill
// their place, so there it runs along their own edge, inside.
inline PanelRing panelRingInside(const OverlayRect& box, float scale, bool withRows) {
    return {box, 8.0F * scale, withRows};
}

inline PanelRing panelRingRound(const PanelLayout& layout, const std::vector<PanelRow>& rows, const PanelRingStop& stop,
                                float scale) {
    const OverlayRect box = panelRingControl(layout, rows, stop);
    if (!box.visible()) return {};
    const PanelRowKind kind = rows[static_cast<std::size_t>(stop.row)].kind;
    if (kind == PanelRowKind::Item || kind == PanelRowKind::Equalizer) return panelRingInside(box, scale, true);
    const float width = kPanelRingWidth * scale;
    const float corner = kind == PanelRowKind::Toggle ? box.height * 0.5F : std::min(8.0F * scale, box.height * 0.25F);
    return {{box.x - width, box.y - width, box.width + 2.0F * width, box.height + 2.0F * width}, corner + width, true};
}

// Whether the ring's control is on the screen: its middle within the
// content; the ring stands on no pinned row (panelRingStopsAt). A key does
// nothing to one the wheel took away but show it again.
inline bool panelRingInView(const PanelLayout& layout, const std::vector<PanelRow>& rows, const PanelRingStop& stop) {
    const OverlayRect box = panelRingControl(layout, rows, stop);
    if (!box.visible()) return false;
    const float middle = box.y + box.height * 0.5F;
    return middle >= layout.content.y && middle <= layout.content.bottom();
}

// The least scroll that shows a row, 12 DIPs clear of the content's edges:
// with its heading, where the row is the first under one -- a note between
// them, which speaks for the rows under it, goes along -- and room for both.
inline float panelRingScroll(const PanelLayout& layout, const std::vector<PanelRow>& rows, int row, float scale) {
    const auto index = static_cast<std::size_t>(std::max(0, row));
    if (row < 0 || index < layout.pinnedRows || index >= layout.rows.size() || index >= rows.size()) return layout.scroll;
    const float margin = 12.0F * scale;
    const OverlayRect& box = layout.rows[index].row;
    const float bottom = box.bottom() + margin;
    float top = box.y - margin;
    std::size_t over = index;
    while (over > layout.pinnedRows && rows[over - 1].kind == PanelRowKind::Note) --over;
    if (over > layout.pinnedRows && rows[over - 1].kind == PanelRowKind::Header) {
        const float heading = layout.rows[over - 1].row.y;
        if (bottom - heading <= layout.content.height) top = heading;
    }
    float moved = std::max(0.0F, bottom - layout.content.bottom());
    if (top - moved < layout.content.y) moved = top - layout.content.y;
    return std::clamp(layout.scroll + moved, 0.0F, layout.maxScroll);
}

// Where the ring comes onto a page from the page names: the first control
// all in view, so a page scrolled down is not taken back to its top; else
// the first with its middle in view, else the page's first.
inline std::optional<PanelRingStop> panelRingFirstInView(const PanelLayout& layout, const std::vector<PanelRow>& rows) {
    std::optional<PanelRingStop> partly;
    for (auto stop = panelRingStep(rows, std::nullopt, 1); stop; stop = panelRingStep(rows, stop, 1)) {
        const OverlayRect box = panelRingControl(layout, rows, *stop);
        if (box.y >= layout.content.bottom()) break;
        if (box.y >= layout.content.y && box.bottom() <= layout.content.bottom()) return stop;
        if (!partly && panelRingInView(layout, rows, *stop)) partly = stop;
    }
    return partly ? partly : panelRingStep(rows, std::nullopt, 1);
}

// About one view further up or down, for the page keys: the farthest stop
// whose middle is within the content's height of this one's, but at least
// the next. The same stop at an end.
inline PanelRingStop panelRingPage(const PanelLayout& layout, const std::vector<PanelRow>& rows, PanelRingStop from,
                                   int direction) {
    const auto middle = [&](const PanelRingStop& stop) {
        const OverlayRect box = panelRingControl(layout, rows, stop);
        return box.y + box.height * 0.5F;
    };
    const float start = middle(from);
    PanelRingStop at = from;
    for (auto stop = panelRingStep(rows, from, direction); stop; stop = panelRingStep(rows, stop, direction)) {
        if (at != from && std::abs(middle(*stop) - start) > layout.content.height) break;
        at = *stop;
    }
    return at;
}

// ---------------------------------------------------------------------------
// The settings window

// What the window manager is told a point of the settings window is. Its
// sheet fills the window and has no Windows title bar over it: the sides
// and the bottom keep Windows' own resize frame, a band of `resizeBand`
// along the top edge sizes it (`corner` how far along that edge a corner
// reaches), and its caption strip and the header outside its close
// button move it, as a caption would.
inline WindowFrameHit settingsWindowFrameHitTest(float px, float py, float width, float resizeBand, float corner,
                                                 const PanelLayout& layout) {
    if (px < 0.0F || py < 0.0F || px >= width) return WindowFrameHit::Client;
    if (py < resizeBand) {
        if (px < corner) return WindowFrameHit::TopLeft;
        if (px >= width - corner) return WindowFrameHit::TopRight;
        return WindowFrameHit::Top;
    }
    if (layout.close.contains(px, py) || layout.minimize.contains(px, py)) return WindowFrameHit::Client;
    return layout.caption.contains(px, py) || layout.header.contains(px, py) ? WindowFrameHit::Caption
                                                                             : WindowFrameHit::Client;
}

// Where the settings window first stands, in screen pixels: `width` by
// `height`, centred over the player's window (`player`), as a dialog of
// its owner's, but not above the bottom of `insideTop` (the player's
// caption strip, whose buttons it leaves uncovered where the player is tall
// enough). Kept to the work area, and no larger than it. Later it opens
// where it was left.
inline OverlayRect settingsWindowPlacement(const OverlayRect& player, const OverlayRect& workArea, float width,
                                           float height, float insideTop) {
    const float w = std::max(0.0F, std::min(width, workArea.width));
    const float h = std::max(0.0F, std::min(height, workArea.height));
    float x = player.x + (player.width - w) * 0.5F;
    float y = std::max(player.y + (player.height - h) * 0.5F, player.y + insideTop);
    x = std::clamp(x, workArea.x, std::max(workArea.x, workArea.right() - w));
    y = std::clamp(y, workArea.y, std::max(workArea.y, workArea.bottom() - h));
    return {x, y, w, h};
}

}  // namespace quaddeck
