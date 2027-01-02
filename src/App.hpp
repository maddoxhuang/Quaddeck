#pragma once

#include "AssSubtitles.hpp"
#include "AudioDevices.hpp"
#include "AudioOutput.hpp"
#include "Core.hpp"
#include "D3DRenderer.hpp"
#include "EmbyClient.hpp"
#include "EmbyPlayback.hpp"
#include "MainThreadQueue.hpp"
#include "Subtitles.hpp"
#include "Thumbnails.hpp"
#include "ImageDiskCache.hpp"
#include "LocalPlaylist.hpp"
#include "LocalThumbnails.hpp"
#include "FileAssociations.hpp"
#include "FilePersistence.hpp"
#include "HangWatchdog.hpp"
#include "Overlay.hpp"
#include "OverlayLayout.hpp"
#include "Session.hpp"
#include "SettingsPanel.hpp"
#include "SingleInstance.hpp"
#include "SourceReaper.hpp"
#include "SubtitleList.hpp"
#include "SyncState.hpp"
#include "VfxRuntime.hpp"
#include "VideoSets.hpp"
#include "VideoSource.hpp"
#include "WindowSurface.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

namespace quaddeck {

// How a timeline move trades latency against precision.
//
// Synchronized freezes the clock until every pane has decoded its own exact
// destination frame, so playback resumes with all participating panes aligned.
// The keyframe interval bounds this latency: useful when starting playback,
// while timeline scrubbing needs the faster presentation path below.
//
// Fast keeps the clock running: each pane shows the nearest keyframe at once
// and converges on the exact position as it decodes. Panes disagree for a
// moment afterwards, which is the price of the timeline responding
// immediately to a drag. The only video, playing from a file, stays on the
// keyframe where that is chosen (`keyframeSeek_`).
//
// Exact is Fast without that last: a drag that used a fine step (FineSeek)
// chose its time to the tenth of a second and lands on it.
enum class SeekStyle { Synchronized, Fast, Exact };

// The one-line boxes typed into where the sheet draws them
// (AppTextFields.cpp): the Emby browser's search and the Emby sign-in's
// server, user and password.
enum class TextFieldId { None, EmbySearch, EmbyServer, EmbyUser, EmbyPassword, VideoSetName, EmbyPlaylistName };

class App {
public:
    int run(HINSTANCE instance, int showCommand, const std::vector<std::wstring>& initialFiles,
            SingleInstance* singleInstance = nullptr);

private:
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK videoWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    // A short on-screen notice for actions that otherwise only change the
    // title bar: audio selection, speed, mute, volume, seeks from the keyboard.
    // It is up for 1.5 seconds unless said otherwise.
    void showNotice(const std::wstring& text, ULONGLONG milliseconds = 1500);
    // A keyboard seek flashes the progress line for a moment, whether or not
    // it is kept: the bar's, or among Independent videos the one moved.
    void flashSeekLine(int pane);
    // Each tick: takes the notice down once its time is up, and then shows
    // the start's WARP fallback when it is due and nothing else is up.
    void expireNotice(ULONGLONG now);
    void toggleMute();
    void toggleSolo(int pane);
    // Among several videos: the one at a place on the screen (0 for V1)
    // alone, from the grid or straight from another alone -- its key and
    // its button on the bar -- or, alone already, every video again, as its
    // Solo chip does; and every video again. A place with no video there,
    // or a single video, changes nothing.
    void soloVideoAt(std::size_t position);
    void showAllVideos();
    // While the sound follows Solo (soloAudio_), makes the video now alone
    // the only one heard, and back in the grid puts back what was heard
    // before the first one alone (soloAudioMask). Called wherever soloPane_
    // comes to name another video or none.
    void soloAudioFollow();
    // Among several videos: the next one alone (`direction` 1) or the
    // previous (-1), by place, round from the last to the first; from the
    // grid the first or the last (soloStepPosition). Never the grid.
    void stepSoloVideo(int direction);
    // How many places the bar's buttons for the videos cover: the videos
    // loaded among several, none for one or none.
    std::size_t soloButtonCount() const;
    // Setting A arms the master loop to the end of the timeline until B
    // narrows it; both report what they did as a notice.
    void setMasterLoopA(double seconds);
    void setMasterLoopB(double seconds);
    // The loop keys: the deck's shared time, or the selected video's own
    // among F6 and Emby videos, which share none.
    void runLoopKey(KeyAction action);
    // DPI. Every pixel constant in AppInternal.hpp is a 96-DPI value; dp()
    // converts one to this window's pixels. applyDpi re-derives the scale,
    // fonts and layout when the window moves to a monitor with another DPI.
    int dp(int logical) const {
        return static_cast<int>(std::lround(logical * uiScale_));
    }
    void applyDpi(unsigned dpi);
    // The drawn interface (AppChrome.cpp).
    // A video's number in words, e.g. "V1".
    std::wstring paneLabel(std::size_t pane) const;
    // What a pane plays, as its block says it: an Emby item's title, a
    // file's name.
    std::wstring paneName(std::size_t pane) const;
    // Its place in the list it plays from, "(3/14)"; empty where that says
    // nothing.
    std::wstring panePlace(std::size_t pane) const;
    // How much of the cell's bottom the transport bar covers now, or -- with
    // `settled` -- will cover once it is fully in.
    float paneCoveredBottom(const RectF& cell, bool settled = false) const;
    // Subtitle lift follows the shared bar. Libass uses the settled distance.
    float paneSubtitleClearance(std::size_t pane, bool settled = false) const;
    void refreshChromeGeometry(const RECT& client);
    void measurePaneTime(std::size_t pane, const std::wstring& whole);
    OverlayHit hitTestAt(POINT local) const;
    int standingVolumeAt(POINT local) const;
    int uprightVolumeAt(POINT local) const;
    int paneStripAt(POINT local, bool up) const;
    int paneRailAt(POINT local) const;
    void buildOverlayScene();
    // PanelScroll drags the sheet's content; PanelScrollbar drags its thumb;
    // SheetEdge drags the docked sheet's left edge (sheetEdgeAt).
    // LoopPoint drags an A-B loop's A or B along the rail that shows it
    // (beginLoopPointDrag): the bar's with `dragPane_` -1, else that pane's.
    enum class ControlDrag {
        None, MasterSeek, PaneSeek, Volume, PaneVolume, PanelSlider, PanelScroll, PanelScrollbar, SheetEdge,
        LoopPoint
    };
    bool draggingRailOrVolume() const;
    bool dragTakesPointer() const;
    void beginControlDrag(ControlDrag kind, int pane, POINT local);
    // The rail a seek or a loop's point is dragged on: the bar's, or its
    // pane's own; nothing where that one is not up.
    OverlayRect draggedRail() const;
    // The window it is in moved on the screen, to fullscreen, say: a pointer
    // at rest there has another x in the window, which is no way moved.
    bool followDraggedWindow();
    // How long what the dragged seek rail stands for is, 0 while not known.
    double seekDragLength() const;
    // A seek's drag keeps the time it chose when that changes, or what the
    // bar's rail counts, and its mark when the rail moves; it is called off
    // once none of the videos it was begun on is there: a file opened in
    // their place is not sought at the old one's time.
    void followSeekDrag();
    // So does the drag of a loop's point, for as long as the rail shows the
    // loop it was taken from.
    void followLoopDrag();
    void updateControlDrag(POINT local);
    void endControlDrag(bool commit);
    void activateBarItem(BarItem item);
    void showBarSubtitleMenu();
    void activateChip(std::size_t pane, PaneChip chip);
    // The window caption drawn in place of the Windows title bar, in a
    // window and in fullscreen alike, as PotPlayer's: up with the bar or the
    // sheet. In fullscreen it moves and sizes no window.
    float captionAlpha() const;
    // How far down the caption's strip reaches. The sheet and the panes'
    // labels and strips keep below it.
    float captionInset() const;
    // A point in the video window on the caption's strip while it is up.
    bool onCaptionStrip(POINT local) const;
    void activateCaptionItem(CaptionItem item);
    // The empty window's drop hint and its Open file and Open Emby buttons:
    // there while nothing is loaded, Open Emby only while signed in to
    // Emby; they fade under the sheet and answer the pointer only while no
    // sheet takes it.
    bool emptyHintShown() const;
    bool emptyOpenButtonActive() const;
    bool emptyEmbyButtonActive() const;
    // The control at `local` whose clicks add up or set what is under the
    // pointer: an Offset, delay or zoom stepper, Previous and Next, a rail
    // or slider. The second of two quick clicks there is a press again,
    // unless the first was pressed on a picture, whose double-click it then
    // is (pressPicturePane_). Anything that opens, plays, navigates or flips
    // has none, so a double-click on it still acts once.
    struct RepeatControl {
        int area{};
        int kind{};
        int id{};
        int part{-1};
        int param{-1};
        bool operator==(const RepeatControl&) const = default;
    };
    std::optional<RepeatControl> repeatControlAt(POINT local) const;
    // What WM_NCHITTEST answers for a point in the client: the top resize
    // band and the caption's drag area, HTCLIENT elsewhere and everywhere
    // in fullscreen.
    LRESULT frameHitTest(POINT screen) const;
    // A video dragged over the picture swaps with another shown beside it.
    // With one shown -- the only video, or one alone (Solo) -- there is none
    // to go to, and a drag on the picture does nothing.
    bool paneDragHasTarget() const;
    // F5 and Settings in the menu: the settings window (AppSettingsWindow.cpp)
    // shown, or put away when it is up. The sheet beside it is left as it is.
    void toggleSettingsPanel();
    // The sheet (AppPanel.cpp), one of its faces (SheetFace) over the right
    // of the picture. openSheet shows it for the face its caller then sets;
    // closeSettingsPanel puts it away.
    void openSheet();
    void closeSettingsPanel();
    // The sheet is each of its faces in turn; each keeps its own place, left
    // where it was when it comes back.
    float& sheetScrollSlot();
    void rememberSheetScroll();
    void restoreSheetScroll();
    // F6: the Emby browser, docked beside a playing video like PotPlayer's
    // playlist, or the whole window when nothing plays.
    void toggleEmbyBrowser();
    // What the F6 sheet lists: the Emby library, or the folder of the only
    // local video (AppLocal.cpp).
    enum class BrowserSource { Emby, Local };
    void openLocalList();
    // Shows the folder of a file, or a folder; read off this thread, and not
    // again for the same folder and arrangement unless forced.
    void refreshLocalList(const std::wstring& path, bool force = false);
    void listLocalFolder(const std::wstring& directory, bool force = false);
    // The list follows the video it is opened for to its folder, unless it
    // already holds that video or was taken elsewhere since it last
    // followed the same one.
    void localFollowVideo(const std::wstring& path);
    // Whether the list shown is of the file's folder, or of one it is under
    // with every video under it; and whether the file is among its videos.
    bool localListCovers(const std::wstring& path) const;
    bool localListHolds(const std::wstring& path) const;
    void localOpenFolder(const std::wstring& directory);
    // Folders, or every video under the folder shown with its folders left
    // out: that folder's own choice while each folder keeps its own, and the
    // one chosen last.
    void localSetFlat(bool flat);
    void applyLocalList(std::uint64_t serial, std::wstring directory, std::vector<LocalEntry> entries,
                        std::wstring error = {}, std::vector<std::wstring> folders = {}, bool capped = false);
    // A button of the F6 list's toolbar: Thumbnails and All videos switch
    // at once, Sort opens its drop-down.
    void localToolbarAction(int part);
    void retryLocalList();
    void embyToolbarAction(int part);
    void applyLocalProbes(std::uint64_t serial, std::wstring directory,
                          std::vector<std::pair<std::wstring, LocalProbe>> batch);
    static LocalProbe probeLocalFile(const std::wstring& path, const std::atomic<std::uint64_t>& token,
                                     std::uint64_t serial);
    void orderLocalList();
    // `entries`, as read from `folder`, in the order that folder shows.
    void orderLocalFolder(std::vector<LocalEntry>& entries, const std::wstring& folder) const;
    // Whether the F6 folder was read and holds videos, listed or left out
    // by the external subtitle filter.
    bool localFolderHasVideos() const;
    // What is walked from a video of the F6 folder: the list shown, or for
    // a video the external subtitle filter leaves out of it the whole folder.
    std::vector<LocalEntry> localWalk(const std::wstring& path) const;
    // What a browser list row's marks come from besides its own entry,
    // gathered once a frame: the items and files being played, and whether
    // a search still reads (its items take no press until it is whole). An
    // item is marked in the colour of the first video playing it by place
    // on the screen: the place of each pane's file, -1 where it plays none.
    // The folders they are in are marked the same way, so a page or a
    // folder above shows which way the video is: an Emby item's folders by
    // id (`embyHolding`), and for each pane the param of the local list's
    // folder row its file is in, at any depth (`localHolding`, -1 none).
    struct ListRowMarks {
        std::map<std::string, int> embyPlaying;
        std::map<std::string, int> embyHolding;
        PaneArray<int> localPlaying{};
        PaneArray<int> localHolding{};
        PaneArray<int> localPositions{};
        bool embyItemsEnabled{true};
        // What the Emby list's entries say they are sorted by.
        std::optional<emby::SortKey> embyOrder;
        // How far the video at each place on the screen has come, 0 to 1.
        PaneArray<float> playheads{};
        float playheadAt(int place) const {
            return place >= 0 && static_cast<std::size_t>(place) < playheads.size()
                ? playheads[static_cast<std::size_t>(place)] : 0.0F;
        }
        // The place an item is marked in: played, or a folder holding one.
        int embyPlace(const std::string& id) const {
            if (const auto played = embyPlaying.find(id); played != embyPlaying.end()) return played->second;
            const auto holding = embyHolding.find(id);
            return holding == embyHolding.end() ? -1 : holding->second;
        }
    };
    std::vector<PanelRow> buildLocalRows(float sheetWidth, std::vector<PanelListRun>* runs = nullptr) const;
    void fillLocalRowContent(PanelRow& row, const ListRowMarks& marks) const;
    void localNavigate(int part);
    void localSetView(int part);
    void activateLocalItem(int index, bool add = false);
    void localPlayItem(const std::wstring& path, const std::vector<LocalEntry>& queue,
                       std::size_t pane, bool add = false, bool selectTarget = true);
    void localCancelReplacement();
    // Explorer's chooser goes as if it had not come: what it covered put
    // back, a press or a drag of its content or thumb ended, and its launch
    // kept for a later pass of processExternalFiles.
    void localWithdrawExternalChooser();
    // Explorer/command-line opens retain launch boundaries through the
    // replacement chooser. Only this entry point deduplicates local paths;
    // ordinary F6 Add may still open the same file in several panes.
    void enqueueExternalFiles(std::vector<std::wstring> files, SingleInstance::RequestId id = {},
                              bool startup = false);
    void drainExternalRequests();
    void openExternalDeck();
    void processExternalFiles();
    void completeExternalBatch();
    int externalLocalPane(const std::wstring& path) const;
    void focusExternalPane(std::size_t pane);
    // A subtitle file from Explorer is shown on the video it belongs to by
    // the sidecar rule, else on the pane subtitle keys act on. A video of
    // its name still queued, or arriving shortly after (Explorer starts one
    // launch per file), takes it when it fits better than any open one.
    // Into an empty deck it brings that video from its folder, read off this
    // thread.
    int externalSubtitleVideoPane(const std::wstring& path, std::size_t* length = nullptr) const;
    bool deferExternalSubtitle(const std::wstring& path, std::size_t openLength);
    void openExternalSubtitle(const std::wstring& path);
    void findExternalSubtitleVideo(const std::wstring& requested, const std::wstring& subtitle);
    void applyExternalSubtitleVideo(std::uint64_t serial, const std::wstring& requested,
                                    const std::wstring& subtitle, const std::wstring& video);
    void activateExternalWindow();
    void loadExternalLocalQueue(std::size_t pane, const std::wstring& path,
                                emby::SortKey sort, bool descending);
    void localApplyAdoptedQueue(std::uint64_t serial, const std::wstring& path, std::vector<LocalEntry> queue);
    void localConfirmReplacement(std::size_t pane);
    std::vector<PanelRow> buildLocalReplacementRows(float sheetWidth) const;
    // The videos of a folder, and with `folders` the folders in it; `walking`
    // leaves out a link to a folder elsewhere, as All videos does.
    static std::vector<LocalEntry> scanLocalFolder(const std::wstring& directory, std::wstring* error = nullptr,
                                                   std::vector<std::wstring>* folders = nullptr, bool walking = false);
    // What the list shows of a folder: its videos and folders, or every
    // video under it. A walk under way ends when `token` is no longer `serial`.
    static LocalListing scanLocalListing(const std::wstring& directory, bool flat,
                                         const std::atomic<std::uint64_t>* token = nullptr, std::uint64_t serial = 0);
    // Explorer's file types: registered at the user's request only.
    void refreshFileTypesStatus();
    void fileTypesAction(int part);
    // The sheet stands docked over the right of the videos, whichever face it
    // shows; with nothing playing it is the whole window. Until 2026-12-26
    // Video sets and the sign-in page lay over the videos, and a
    // click beside them closed them.
    bool sheetDocked() const;
    float embyDockWidth(float clientWidth) const;
    // The docked sheet's pole under `local`, or the picture just beside it,
    // while nothing lies over the sheet: dragged, it widens or narrows the
    // sheet (setEmbyDockWidth); double-clicked, it is a quarter of the window
    // again.
    bool sheetEdgeAt(POINT local) const;
    // A tab of the sheet or the key that hides it under `local`: in the
    // caption's strip they are its own, not what the window is dragged by.
    bool sheetKeyAt(POINT local) const;
    // The place on the screen of the video the sheet is for, where a choice in
    // it plays: its number and its colour are the sheet's. With nothing
    // playing, the first.
    int sheetPosition() const;
    // The sheet's frame for a window this high.
    SheetFrame sheetFrame(float clientHeight);
    // The sheet `width` device pixels wide, kept in 96-DPI units for the
    // settings; 0 for a quarter of the window. The list keeps its place
    // (holdListEntry).
    void setEmbyDockWidth(float width);
    // How many the Emby page lists, as its heading says it beside its name;
    // empty for the home page, a search, an information page and the sign-in page.
    std::wstring embyListCountText() const;
    // What the browser has said beside the sheet's number: that count, or on
    // the home page who is signed in and where (embyAccountText).
    std::wstring embyTitleNote() const;
    // How much of the client's width the docked sheet leaves uncovered: what a
    // video's strip and the floating bar keep to. The bar along the bottom has
    // the whole width, the sheet standing on it, and the video itself is never
    // shrunk: the sheet lies over its right part.
    float videoAreaWidth(float clientWidth) const;
    // The rows of the sheet for a client this wide: the browser's grid
    // takes as many tiles per line as fit. Given `runs`, a browser list's
    // rows are left out and described there (PanelListRun) for
    // refreshPanelGeometry to keep and fill near the screen; without, every
    // row comes whole. With neither face set they are the settings tab's.
    std::vector<PanelRow> buildSettingsRows(float clientWidth, std::vector<PanelListRun>* runs = nullptr) const;
    // The chosen settings tab's rows, which the settings window shows; and
    // any tab's, the Audio and Subtitles tabs' with the card of `video` (by
    // its place on the screen, as settingsVideo_).
    std::vector<PanelRow> buildSettingsTabRows() const;
    std::vector<PanelRow> buildSettingsTabRows(SettingsTab tab, int video) const;
    ListRowMarks listRowMarks() const;
    void fillListRow(PanelRow& row, const ListRowMarks& marks) const;
    std::vector<PanelRow> withListRuns(std::vector<PanelRow> rows, std::vector<PanelListRun> listRuns,
                                       std::vector<PanelListRun>* runs) const;
    void composePanelRows(std::vector<PanelRow> rows, std::vector<PanelListRun> runs);
    void fillListWindow(const ListRowMarks& marks);
    void placePanelScrollMarks(const ListRowMarks& marks);
    // The list shown beside the video follows a step of the video `pane`
    // to what it plays next: the step keys, the bar's Previous and Next,
    // the media keys and the menu (`asked`), and the playback order at its
    // end, which only while the row of the video it replaces is in view --
    // a list scrolled away to look at something else stays there.
    void followStepInList(std::size_t pane, bool asked);
    // The rows of the list shown that show what `pane` plays: its own row
    // or tile, each place an Emby item is listed, or else the rows of the
    // folders it is in, as the scrollbar marks them.
    std::vector<std::size_t> listRowsShowing(std::size_t pane) const;
    // Once the followed video has changed and the list shows the new one,
    // its row comes to the middle of the list (panelFollowScroll).
    void applyListFollow();
    // The entry the list shown is held at (HeldEntry); null while the sheet
    // shows no browser list: closed, on another face, or with an information
    // page or a chooser of a pane to replace over the list.
    struct HeldEntry;
    struct ListShape;
    std::optional<HeldEntry>* shownHeldEntry();
    // What a row or tile of the browser shown stands for, by its param: an
    // Emby item's id or a file's or folder's path, empty for none; and the
    // param of the list laid out that stands for `key`, the nearest to
    // `beside` where the list has it more than once.
    std::wstring listEntryKey(int param) const;
    std::optional<int> listEntryParam(const std::wstring& key, int beside) const;
    ListShape shownListShape(float sheetWidth) const;
    // A list scrolled since it was last laid out -- the wheel, a drag, a
    // followed step -- is held at what it has come to, read from that
    // layout before the list is laid out anew or left.
    void noteHeldEntry();
    // The sheet just laid out at the scroll `asked`: whether the list, in
    // another shape than when it was last laid out, moves to where it is
    // held, for the sheet to be laid out again there. A held entry that says
    // nothing of the list is let go, and holdListEntry, once the list stands
    // where it is to, reads another there.
    bool returnToHeldEntry(float asked, const ListShape& shape);
    void holdListEntry(const ListShape& shape);
    // The first video, in `pane`, was opened from the entry `param` (what it
    // stands for: `key`) of a browser that had the whole window: the entry
    // comes to the middle of the list, once, when the list is next laid out,
    // now beside the video. With that gone before, the list is as it was left.
    void centreFirstVideo(std::size_t pane, int param, std::wstring key);
    void refreshPanelGeometry(const RECT& client);
    // Whether the sheet takes the pointer: only while it is open and
    // drawn. Closing, it still fades out for a moment, but a click, a
    // right-click, a double-click or the wheel then reaches what lies
    // beneath; the fade (settingsAlpha_) is for the painting alone.
    bool sheetTakesPointer() const;
    PanelHit panelHitAt(POINT local) const;
    // What of the bar along the bottom reaches over the sheet standing on it:
    // the rail's handle, and a volume upright on its speaker.
    bool barOverSheetAt(POINT local) const;
    void scrollSettingsPanel(int wheelDelta);
    // A slider of the sheet's row `rowIndex`, or of a row of either, at
    // `fraction` of its rail.
    void applyPanelSlider(int rowIndex, float fraction);
    // `part` is the band of an Equalizer row.
    void applyPanelSlider(const PanelRow& row, float fraction, int part = -1);
    // A hit on the sheet: the key that hides it, a tab, or one of its rows, which
    // activatePanelRow (below) acts on.
    void activatePanelHit(const PanelHit& hit);
    // The control a hit on these rows is, when its clicks add up (see
    // repeatControlAt): a slider, a stepper, the scrollbar.
    static std::optional<RepeatControl> panelRepeatControl(const PanelHit& hit, const std::vector<PanelRow>& rows);

    // The keyboard (AppKeys.cpp). A key press is a chord -- the key with
    // Ctrl, Shift and Alt as they are held -- looked up in keyBindings_;
    // the Keys tab edits that table and settings.qconfig keeps it.
    struct KeyCapture {
        KeyAction action{};
        std::size_t slot{};
    };
    KeyChord keyChordOf(WPARAM key, bool alt) const;
    // Whether Ctrl, Shift or Alt is held as a key press arrives: Windows'
    // word for the window's thread.
    static bool keyHeld(int virtualKey);
    // Does what the key's chord is bound to; false when it is bound to
    // nothing. A held key repeats only a step (KeyActionInfo::repeats).
    bool runShortcut(WPARAM key, LPARAM lParam, bool alt);
    void runKeyAction(KeyAction action);
    // A key box of the Keys tab waits for a key: the next press is its new
    // key, Esc gives up (Default keys is the way back to an Esc cleared).
    // Only while the tab is shown -- not a search's results in its place --
    // with no drop-down.
    // captureKey is false for a chord that cannot be a shortcut, which the
    // caller hands on to Windows (Alt+F4 still closes the window).
    bool keysTabShown() const;
    bool capturingKey() const;
    bool captureKey(WPARAM key, LPARAM lParam, bool alt);
    void appendKeyRows(std::vector<PanelRow>& rows) const;
    void keyBoxClicked(const PanelRow& row, int part, std::optional<KeyCapture> ended);
    void keyCommand(int part, std::optional<KeyCapture> ended);
    // An action's first key as a menu line shows it, empty while it has
    // none; a tooltip's name with that key after it in brackets.
    std::wstring shortcut(KeyAction action) const;
    std::wstring withShortcut(std::wstring text, KeyAction action) const;
    // The keys of a settings row's caps (PanelRow::keys): each action's
    // first key, those with none left out.
    std::vector<std::wstring> shortcutKeys(std::initializer_list<KeyAction> actions) const;
    std::wstring sortShortcut(emby::SortKey key) const;
    // The empty window's line of keys.
    int emptyTabAt(POINT local) const;
    // What a row of the sheet or of the settings window does when it is
    // hit: the same state change the menu and the keys make. `ended` is a
    // key box's wait the click ended, which the Keys tab's buttons act on.
    void activatePanelRow(const PanelRow& row, const PanelHit& hit, std::optional<KeyCapture> ended = std::nullopt);

    // The settings window (AppSettingsWindow.cpp): the seven tabs in a window
    // of their own, owned by the player's, so it stays over it and goes
    // with it; the user moves and sizes it, and it opens again where it was
    // left. The sheet's rows, layout and hit test, painted by an Overlay of
    // its own on the renderer's device. With no renderer it is state alone:
    // open, rows, layout and hits, but no window.
    static LRESULT CALLBACK settingsWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handleSettingsWindowMessage(UINT message, WPARAM wParam, LPARAM lParam);
    void openSettingsWindow();
    void closeSettingsWindow();
    bool createSettingsWindow();
    // This frame's rows and layout for a client this large, then what is
    // under the pointer and its tooltip.
    void refreshSettingsWindowGeometry(const RECT& client);
    void buildSettingsWindowScene(const RECT& client);
    void renderSettingsWindow();
    PanelHit settingsWindowHitAt(POINT local) const;
    void settingsWindowHover();
    void settingsWindowPress(POINT local);
    void settingsWindowMove(POINT local, bool leftDown);
    void settingsWindowRelease(POINT local);
    void settingsWindowCancelPress();
    // The slider being dragged, found again among the rows as they stand:
    // dragRow is its place now, -1 while it is not among them. A band of
    // the equalizer is not followed to another place: its drag sets no more.
    void followSettingsSliderDrag();
    // A spin box's arrow held: the timer's step, and its end.
    void settingsSpinStep();
    void stopSettingsSpin();
    // A spin box's number typed (SettingsWindow::spinEdit): begun by a press
    // on it -- all of it chosen, or once typing the caret put at `x` -- its
    // keys and characters, and its end, setting what was typed or not.
    void beginSpinEdit(int row, float x);
    void spinEditKey(WPARAM key, bool ctrl, bool shift);
    void spinEditCharacter(wchar_t character);
    void endSpinEdit(bool apply);
    // What the keys and its right-click menu do to the number typed, as to
    // a text box (textFieldApplyEdit), a paste taking its digits alone; and
    // a right-click on it, which opens that menu (DropDown::editMenu), the
    // number taking the typing first if it had not. True when the digits
    // changed.
    bool spinEditApply(TextFieldEdit edit);
    void settingsWindowRightClick(POINT local);
    // A spin box's number as it stands, and set; nothing for a row that is
    // not one.
    std::optional<int> spinBoxValue(SettingId id) const;
    void setSpinBoxValue(SettingId id, int value);
    void scrollSettingsWindow(int wheelDelta);
    void activateSettingsHit(const PanelHit& hit);
    // The search box over the settings window's tabs (SettingsWindow::
    // search). While it holds more than spaces the content is what it finds
    // in every tab (buildSettingsSearchRows), scrolled on its own; a result
    // clicked shows its setting on its tab (revealSettingsResult). The box
    // takes the typing from a press on it -- the caret put at `x` -- and the
    // input method with it; a press elsewhere or the keyboard leaving the
    // window takes it away, the text staying; Esc empties it and takes it,
    // the clear button empties it.
    bool settingsSearching() const;
    float& settingsScroll();
    void focusSettingsSearch(float x);
    void blurSettingsSearch();
    void clearSettingsSearch(bool blur);
    void settingsSearchKey(WPARAM key, bool ctrl, bool shift);
    void settingsSearchCharacter(wchar_t character);
    void settingsSearchEdited();
    // The box as the painter draws it, and where its caret stands; the input
    // method's windows are put there, and it is on only while the box has
    // the typing.
    PanelRow settingsSearchRow() const;
    PanelRowGeometry settingsSearchGeometry() const;
    std::optional<OverlayRect> settingsSearchCaretBox();
    void settingsSearchPlaceIme();
    void settingsSearchSyncIme();
    void revealSettingsResult(int index);
    // A drop-down Choice row's list, hanging from its box's bottom-left in
    // a window of its own as a Windows combo box's does, free to reach past
    // the settings window: its options, the chosen one ticked; a click on
    // one chooses it as a click on its segment would, a click anywhere else
    // only closes it, and the arrows, Enter and Esc act on it while it is
    // open, the settings window keeping the keys.
    void openSettingsDropDown(int row);
    void closeSettingsDropDown();
    // Hung again from its row, found by what it is, once the rows are built
    // anew -- following the window when it moves -- and closed when the row
    // is gone or out of sight.
    void layoutSettingsDropDown();
    void chooseSettingsDropDown(int index);
    void settingsDropDownKey(WPARAM key);
    // The list's window: a popup that never takes the keys, made the first
    // time a list opens and hidden between lists. With no settings window
    // there is none, and handleSettingsListMessage is called with the list's
    // own coordinates.
    static LRESULT CALLBACK settingsListWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handleSettingsListMessage(UINT message, WPARAM wParam, LPARAM lParam);
    bool createSettingsListWindow();
    void buildSettingsListScene();
    // Drawn after the settings window, and shown once it has been.
    void renderSettingsList(ID3D11Device* device);

    // A key pressed in the window: the player's shortcut, but Esc (Back)
    // puts the window away, the ring and a search first. False for a key
    // bound to nothing.
    bool settingsWindowShortcut(WPARAM key, LPARAM lParam, bool alt);
    // The settings window by the keyboard (AppSettingsKeys.cpp): from Tab on
    // a ring stands round a page's name or a control (SettingsWindow::ring),
    // and Tab, the arrows, Home, End, Page Up, Page Down, Enter, Space and
    // Esc are its own, and on a number the digits; every other key is the
    // player's as before. True for a key the ring took. An open list,
    // a number being typed, the search box and a waiting key box have the
    // keys before it.
    bool settingsRingKey(WPARAM key, LPARAM lParam, bool alt);
    // Down, Enter and Tab in the search box, which lead out of it.
    bool settingsSearchRingKey(WPARAM key, LPARAM lParam, bool alt);
    // A key let go: what Enter or Space went down on is pressed now.
    void settingsRingKeyUp(WPARAM key);
    // A file dialog or a message a key press opened, on the ring's control
    // or a list's line or as the player's shortcut for it, has closed: it is
    // the player's, so Windows gave the player the keyboard, as the player
    // took it going to fullscreen or back. The settings window has it back,
    // or the ring's next key would be the player's.
    void keepSettingsKeyboard();
    // Any other key drops what Enter or Space went down on.
    void settingsRingOtherKey(WPARAM key);
    // An open list, a number being typed, the search box or a waiting key
    // box has the keys.
    bool settingsKeysElsewhere() const;
    // The ring and its keys gone, as a press of the mouse leaves them; and
    // the keys alone, as the keyboard leaving the window does.
    void dropSettingsRing();
    void dropSettingsRingKeys();
    // Esc, or the key Back has, lets go of the band held, else takes the
    // ring away: false with none.
    bool settingsRingBack();
    // A key held on from a press that was the ring's, or went into a key box
    // with the ring there, and is done with: nobody's.
    bool settingsRingKeySpent(WPARAM key, LPARAM lParam) const;
    void spendSettingsRingKey(WPARAM key);
    // It has the keys, and is drawn: not under a list, a number being typed
    // or a waiting key box, nor while another window has the keyboard.
    bool settingsRingShown() const;
    PanelRing settingsRingMark() const;
    // The rows and the layout as they stand now, before a key acts on them.
    void refreshSettingsRing();
    // The ring's row found again among the rows just built; gone, the ring
    // is on the nearest control left. A video's row keeps its video's card
    // shown when the video moves (keepSettingsRingVideo, before the rows),
    // and goes with it to another pane (swapPanes).
    void followSettingsRing();
    void keepSettingsRingVideo();
    void swapSettingsRingPanes(int first, int second);
    int settingsRingPane(const PanelRow& row, int part) const;
    void ringOnSettingsPages();
    void ringOnSettingsStop(const PanelRingStop& stop);
    void ringOnSettingsSearch();
    void showSettingsRing();
    void enterSettingsPage();
    void stepSettingsRing(int direction, bool round);
    void settingsRingPagesKey(WPARAM key, bool repeat, int direction);
    void settingsRingSideways(int direction);
    // The ring is on a number, which a digit starts to type.
    bool settingsRingOnNumber() const;
    // The ring's band of the equalizer moved by a step, while it is held.
    void settingsRingBandStep(int direction);
    // One step of a slider for a key, as a share of its rail.
    float settingsRingSliderStep(const PanelRow& row) const;
    // The window is up and the pointer is on it, whatever lies beneath.
    bool pointerOverSettingsWindow(POINT screen) const;
    LRESULT settingsWindowFrameHit(POINT screen) const;
    // The sheet's drop-down (PanelMenu.hpp), drawn in the sheet: opened
    // under the `part`-th box of the row with this id (and param, when it
    // is not -1), or at a point of the sheet. It is not modal: `choose`
    // runs later with the command of the item picked, and not at all when
    // it closes unpicked.
    void openPanelMenu(PanelMenu menu, SettingId id, int part, int param, std::function<void(unsigned)> choose);
    // With `keepTyping` the box typed into keeps the typing under it, as a
    // box's own menu needs; any other menu takes it.
    void openPanelMenuAt(PanelMenu menu, POINT local, std::function<void(unsigned)> choose, bool keepTyping = false);
    // What a menu over the picture hangs from: a bar button (a BarItem), a
    // pane's number, a button on a pane's strip (`chip` of `chipPane`), or
    // else a point of the client -- a right-click's.
    struct WindowMenuAnchor {
        POINT point{};
        int barItem{-1};
        int pillPane{-1};
        int chipPane{-1};
        int chip{-1};
    };
    // A menu over the picture -- its right-click and a pane's number, the
    // Subtitles menu of a strip's or the bar's subtitle button, the bar's
    // arrangement menu -- drawn in the window under the caption's strip, not
    // in the sheet, with the shorter lines of PanelMenuMetrics::compact. It
    // hangs from a bar button, a number or a strip's button, followed as they
    // move and closed when they go, or at a point.
    // Otherwise it is the sheet's drop-down: not modal, `choose` later or
    // not at all. A menu about one pane's video is lit in that video's
    // colour.
    void openWindowMenu(PanelMenu menu, WindowMenuAnchor anchor, std::function<void(unsigned)> choose,
                        int pane = -1);
    void takePointerAndKeysForPanelMenu(bool keepTyping = false);
    void closePanelMenu();
    // Each frame and on opening: where it stands now, under its button; it
    // closes when the button has gone (another page, the sheet closed) or
    // left the sheet's view. Its open submenus stand beside their lines.
    void layoutPanelMenu();
    // The sheet under its caption's strip, or for a menu over the picture
    // the whole window under the strip.
    OverlayRect panelMenuBounds() const;
    OverlayRect windowMenuBounds() const;
    // While it is open the pointer and the keyboard are its own, as a
    // Windows menu's are: a press elsewhere only closes it. The wheel
    // scrolls one cut to a short window, and nothing else.
    void panelMenuHover(POINT local);
    void panelMenuPress(POINT local);
    void panelMenuRelease(POINT local);
    void panelMenuRightClick(POINT local);
    bool panelMenuJustMoved() const;
    void panelMenuKey(WPARAM key);
    void scrollPanelMenu(int wheelDelta);
    // Over the zoom row of the picture's menu a notch is a press of its plus
    // or minus; false anywhere else.
    bool wheelZoomRow(int wheelDelta);
    // Opens the submenu a line rested on and closes those the pointer has
    // left, once the menu delay has passed; every frame.
    void panelMenuTick();
    // The pointer now on line `line` of the card at `depth` (-1 between
    // lines): what panelMenuTick waits to open or close, if anything.
    void panelMenuRest(std::size_t depth, int line);
    // The item at `index` of the card at `depth` (0 the menu, k its k-th
    // open submenu): a submenu's line opens it, any other choice closes the
    // menu and runs `choose`.
    void choosePanelMenuItem(int index, std::size_t depth = 0);
    // The submenu of line `index` of the card at `depth` opened beside it,
    // any other past that card closed; by the keyboard, its first line lit
    // and the keys in it.
    void openPanelSubmenu(std::size_t depth, int index, bool byKeyboard);
    // Keeps the card at `depth` and those before it.
    void closePanelSubmenus(std::size_t depth);
    // The deepest open card a point is on: 0 the menu, k its k-th
    // submenu; -1 off them all.
    int panelMenuCardAt(POINT local) const;
    // A menu over the picture keeps its button lit: the bar's, a pane's number.
    OverlayHit panelMenuAnchorHit() const;
    // The sync panel (syncPanelLayout) over the Sync key of the bar or the
    // capsule: the seek bars' mode, each video's offset and repeat, all
    // offsets to zero, without the settings window. A press on it acts and
    // leaves it open; one anywhere else, Escape, Alt or the player going to
    // the background closes it, as they do a menu. The wheel on a video's
    // row steps its offset a tenth of a second a notch.
    void toggleSyncPanel();
    void showVideoControl(BarItem item, std::size_t pane, WindowMenuAnchor anchor);
    // The View menu again after `pressed` of its zoom row, with the new
    // zoom and that key still lit: where it stood and as far scrolled, or,
    // after a step chosen in a submenu with the pointer, with that key under
    // the pointer. Where the window has no room for that, `menuAgain` opens
    // the submenu's menu and the submenu stands as it was.
    void reopenZoomRow(std::size_t pane, WindowMenuAnchor anchor, unsigned pressed,
                       const std::function<void()>& menuAgain);
    // The submenu of the menu just opened again that `command` was chosen in
    // (chosenMenuLine_), both as far scrolled as they were.
    void reopenSubmenuOf(unsigned command);
    void chooseVideoTarget(bool skipping);
    void updateRowVolume(POINT local);
    void closeSyncPanel();
    // Each frame and on opening: over its key, a row for each video by its
    // place on the screen; it closes when its key has gone.
    void layoutSyncPanel();
    void syncPanelPress(POINT local);
    void syncPanelRelease(POINT local);
    // True when the wheel was the panel's: over it.
    bool syncPanelWheel(POINT local, int wheelDelta);
    void activateSyncPanel(const SyncPanelHit& hit);
    void selectSettingsTab(SettingsTab tab);
    // The face the sheet shows, and a press on the `part`-th tab of its header
    // (kSheetFaces). Emby is shown as Ctrl+E shows it (the sign-in page when
    // signed out).
    SheetFace shownSheetFace() const;
    void switchSheet(int part);
    void showSheetFace(SheetFace face);
    // What a browser's list is laid out for: the sheet's width, its
    // content's height with the bar up, the display scale and the view its
    // entries are drawn in.
    struct ListShape {
        float width{};
        float height{};
        float scale{};
        int view{};
        friend bool operator==(const ListShape&, const ListShape&) = default;
    };
    // Where a browser's list is held: its first entry in view when the
    // viewer last scrolled it. A new layout of the same list -- another
    // view, width, window or display scale -- goes back to that entry, so
    // no number of trips out and back moves the list. It counts only while
    // the scroll is still the one it set (`scroll`) and the same item is
    // still there, at that scroll; else it is read again where the list
    // stands and nothing moves, so what else scrolls or changes a list, or
    // the rows over it, need not know of it.
    struct HeldPlace {
        PanelListPlace place;
        // What the entry is (listEntryKey); empty for no place, with only
        // `centre` to say.
        std::wstring key;
        // Read with the list at its very top, which stays its top. Noted
        // then and not when the list is put back: one that fits its sheet
        // for a while is at its top too, and still goes back to its entry.
        bool atTop{};
        // The shape the list had when it was read.
        ListShape from;
    };
    struct HeldEntry : HeldPlace {
        // The one before, where rows came or went over a list that stopped
        // short of it at its end: for another shape the list is held at what
        // it then showed, and in the shape the first was read in it goes
        // back to that. So a line more of Continue watching while a video is
        // stopped does not cost the place it was opened from, nor does what
        // the list then shows changing in its turn.
        std::optional<HeldPlace> before;
        // The entry the first video was opened from: to the middle, once,
        // when the list is next laid out, if a pane still has that video
        // (`video`: its subtitleSerial_). Kept apart from the place, where
        // the list stays when it has been closed or another took its pane.
        struct Centre {
            int param{};
            std::wstring key;
            std::uint64_t video{};
        };
        std::optional<Centre> centre;
        float scroll{};
        // The scroll that would have stood the list at the place when it was
        // last laid out, also past its ends (panelListPlaceScroll): another
        // one now, and something came or went over the entry. A list that
        // stops at its end does not stand there, so its own scroll, which
        // stays, would not say so.
        std::optional<double> at;
        ListShape shape;
    };
    // Emby (AppEmby.cpp): one page of the browser, and what a pane playing
    // an Emby item remembers for its progress reports.
    struct EmbyDetails;
    struct EmbyKeptList;
    struct EmbyPage {
        enum class Kind { Home, Library, Series, Season, Folder, Search, Playlist, Favorites, Person, Resume };
        Kind kind{Kind::Home};
        std::string id, title, seriesId, collectionType, term;
        // What was opened to get here: Folder, BoxSet, PhotoAlbum, ...
        std::string itemType;
        // A playlist opens in the order it was put together; choosing one
        // of the browser's orders on its page gives that up for the page.
        bool ownOrder{true};
        // An entry was taken out of this playlist and the list has not come
        // again since: what the server calls its entries may have changed.
        bool entriesStale{};
        // A library's page narrowed to a genre, a year, a tag, a studio:
        // the page's own, for as long as it is one of the pages open.
        emby::ListFilter filter;
        // Only the videos watched part way: the page's own, as the filter is.
        bool inProgress{};
        // Where the page was left when another was opened from it, and how
        // many entries its list held then: Back asks for as many, so the
        // place is there when the reply gives it back.
        float scroll{};
        int held{};
        // The entry it was held at there, for a page come back to in
        // another view or at another width.
        std::optional<HeldEntry> entry;
        // The list itself as it was left, which Back shows again without
        // asking; none where it had not come, or where the lists kept ran
        // past what is kept (embyCapKeptLists).
        std::shared_ptr<EmbyKeptList> kept;
        // A Search page's box: what has been typed there, which becomes
        // `term` once the typing pauses; kept with the page, so Back to it
        // finds the box as it was left.
        TextFieldState field;
        bool searchTools{};
        // A Search page opened from a library, folder, show or season: that
        // page's id and title. What is under it alone is searched, unless
        // `everyLibrary` was chosen on the page.
        std::string scopeId, scopeTitle;
        bool everyLibrary{};
        bool searchesScope() const { return !scopeId.empty() && !everyLibrary; }
        // A Person page's person: first what the credit said (name,
        // picture), then their own item (birth, biography) once it comes;
        // `expanded` is its biography's More / Less.
        emby::Item person;
        bool expanded{};
        // The information page a Person page was opened from, as it was
        // left, which Back from the person returns to. Written through
        // only by what must reach every held copy (embyForEachHeldCopy)
        // and by a deletion taking a page out of the chain.
        std::shared_ptr<EmbyDetails> fromDetails;
    };
    // Where Back returns to on the page it asks for: the place the list
    // was left at.
    struct EmbyReturnTo {
        float place{};
        int held{};
        std::optional<HeldEntry> entry{};
    };
    // Back's place, and the request it belongs to: applied by that
    // request's reply alone.
    struct EmbyReturnPlace {
        std::uint64_t serial{};
        EmbyReturnTo to;
    };
    // What the list shown has out: its first page, a further page, or the
    // list asked for again in place.
    enum class EmbyListOut { None, First, More, Refresh };
    // What the list had out when an information page opened over it and
    // froze it (embyTryOpenDetails): the place that request was to return
    // to, and the arrangement the list was asked in, so a further page is
    // not added to a list a sort or a switch has since made another.
    struct EmbyDroppedList {
        EmbyListOut out{EmbyListOut::None};
        std::optional<EmbyReturnTo> returnTo;
        std::string arrangement;
    };
    struct EmbyPane {
        std::string itemId, mediaSourceId, playSessionId, seriesId, seasonId, parentId;
        std::string serverId, serverUrl, userId;
        std::string imageKey;
        emby::PlaybackQueue queue;
        std::uint64_t accountSerial{};
        std::uint64_t queueReorderSerial{};
        std::wstring title;
        // What a video set keeps of the item, to find it again should the
        // server give it another id; from the item's reply.
        emby::RefindKey refind;
        std::int64_t runTimeTicks{};
        std::int64_t resumeTicks{};
        // The chapters the video is shown with (emby::shownChapters): marks
        // on its rail and the menu's Chapters. From the item's reply, then
        // the version played where the server names that one's own.
        std::vector<emby::Chapter> chapters;
        // Its opening, its credits and its commercial breaks, from the same
        // replies.
        std::vector<emby::SkipRange> skip;
        std::vector<emby::MediaStream> streams;
        // Those of before the same video was opened again, until the new
        // reply has come: what the viewer chose goes by their numbers.
        std::vector<emby::MediaStream> streamsBefore;
        int subtitleStream{-1};
        // Why that stream's text has not come and will not: said where its
        // lines would be listed.
        std::optional<SubtitleRead> subtitleFailed;
        // Streams a step back asked the server for and got no lines of, by
        // number: the next step takes another.
        std::map<int, SubtitleRead> subtitlesRefused;
        // The account's favorite mark as the item reply gave it, then as
        // QuadDeck set it; nothing until the item has come.
        std::optional<bool> favorite;
        // The item's type as the item reply gave it, for the menu's Delete.
        std::string itemType;
        bool photo{};
        bool autoplay{};
        bool startPlaying{};
        bool endHandled{};
        bool addedMuted{};  // automatic handoff cannot enable a newly added pane
        bool fromBeginning{};  // explicit details action wins over a fresh resume position
        // True from the item request until the stream opens or fails; the
        // deck treats such a pane as a source still opening.
        bool resolving{};
        bool started{};
        bool lastPaused{};
        // The tracks its reports name: those the server's reply named,
        // those the viewer picked since, and what the last Progress said.
        emby::TrackChoice namedTracks, viewerTracks, toldTracks;
        // What the server is known to have: what it named, then what the
        // last Progress said, once answered; nothing while one that changes
        // it is out. That last one's number, counted in the pane.
        std::optional<emby::TrackChoice> heldTracks{emby::TrackChoice{}};
        std::uint64_t progressSent{};
        std::uint64_t serial{};
        // A step to the server's neighbour asked for and not yet answered
        // (embyOpenAdjacent): one request an item, which the presses made,
        // and the end reached, before it answers add to rather than asking
        // again. Kept with the pane's serial when it was asked: a reopen
        // that renumbers the pane (openSource while the device is rebuilt)
        // leaves it behind, as its answer no longer finds the pane.
        struct NeighbourStep {
            std::uint64_t serial{};
            int step{};           // the keys' presses, added up, from the item playing
            bool atEnd{};         // the end asked for the next item (advanceAtEnd)
            bool selectTarget{};  // a key asked: the item opened becomes the target
        };
        std::optional<NeighbourStep> neighbourStep;
        std::uint64_t embyAccountSerial{};
        std::chrono::steady_clock::time_point lastReport{};
    };
    struct EmbyPendingPlay {
        emby::Item item;
        emby::PlaybackQueue queue;
        std::uint64_t accountSerial{};
        bool fromBeginning{};
        float scroll{};
        PaneArray<std::wstring> paths;
        PaneArray<std::uint64_t> mediaSerials{};
    };
    struct LocalPanePlayback {
        std::vector<LocalEntry> queue;
        bool endHandled{};
        bool addedMuted{};
        bool suppressInheritedRepeat{};
        std::uint64_t queueLoadSerial{};
    };
    struct LocalPendingPlay {
        std::wstring path;
        std::vector<LocalEntry> queue;
        bool external{};
        bool sheetOpen{};
        bool browserOpen{};
        bool browserByEdge{};
        BrowserSource browserSource{BrowserSource::Local};
        bool queueNeedsLoad{};
        emby::SortKey queueSort{emby::SortKey::Name};
        bool queueDescending{};
        float scroll{};
        PaneArray<std::wstring> paths;
        PaneArray<std::uint64_t> mediaSerials{};
    };
    // What Explorer's chooser covered, put back as it goes (AppLocal.cpp).
    void leaveExternalChooser(const LocalPendingPlay& pending);
    // A details page is layered over an unchanged browser list. Its own
    // requests cannot replace the source list or a playlist already playing.
    struct EmbyDetails {
        emby::Item item;
        std::string libraryId;
        std::vector<emby::Item> sourceItems;
        int sourceChosen{-1};
        std::string sourcePage;
        float sourceScroll{};
        // The entry of the list beneath it was opened from.
        std::optional<int> sourceEntry;
        float scroll{};
        bool loading{};
        bool expanded{};
        // Every one of its cast and crew shown, not only the first lines.
        bool castExpanded{};
        std::wstring error;
        std::vector<emby::Item> seasons, episodes;
        std::string seasonId;
        std::string preferredSeasonId;
        bool playlistAdopted{};
        bool childrenLoading{};
        bool childrenBlocked{};
        int childrenTotal{};
        std::wstring childrenError;
        std::uint64_t serial{};
        // Under the title, by emby::DetailList: the titles like it, its
        // trailer files, its extras. Each is asked with the title and has
        // its heading only while it holds any; `listsOut` is how many of
        // the three answers are still awaited.
        std::array<std::vector<emby::Item>, emby::kDetailListCount> lists;
        int listsOut{};
        // The page one of whose similar titles opened this one, as it was
        // left: Back returns to it before the list beneath. Written
        // through only as EmbyPage::fromDetails is.
        std::shared_ptr<EmbyDetails> from;
    };
    std::filesystem::path embyAuthPath() const;
    void embyLoadAuth();
    // What the sign-in file says, nothing where it is not there or is not one.
    std::optional<emby::StoredAuth> embyStoredAuth() const;
    // False where the sign-in as it stands is not in its file: the next
    // start then has what the file still says.
    bool embySaveAuth() const;
    // Why, for a notice, where it can be told.
    std::wstring embyNotSavedReason() const;
    std::wstring embyAccountText() const;
    std::vector<PanelRow> buildEmbyRows(float clientWidth, std::vector<PanelListRun>* runs = nullptr) const;
    void fillEmbyRowContent(PanelRow& row, const ListRowMarks& marks) const;
    PanelTile embyItemTile(const emby::Item& entry, int imageWidth, const ListRowMarks& marks) const;
    void embyConfigure(const emby::Session& session);
    // The browser's arrangement: view, order, filters. A change of order or
    // filter asks the server again; a change of view only redraws.
    void embySetView(int view);
    // Whether the page is in a library with posters, and the view it is
    // drawn in: where there are none the browser's Posters shows as
    // thumbnails and stays the browser's choice.
    bool embyPageHasPosters() const;
    int embyShownView() const;
    // Whether the page's list is pictures: the home page's always is, each
    // shelf in its own shape, and has no View to choose.
    bool embyPageShowsTiles() const;
    void embySetSort(int sort);
    // A segment of the Sort row: on a playlist's page the first one is the
    // playlist's own order and the browser's orders follow it.
    void embyChooseSort(int part);
    // PotPlayer's playlist sort keys: the browser's order, and the list
    // being played re-sorted at once where its page takes the sort
    // (embyQueueFollowsSort), the same key again reversing it; its page's
    // first answer in that sort that still holds every entry then gives it
    // the exact order that page shows: the server's, but a search's, which
    // QuadDeck orders itself. While each
    // folder keeps its own sort, the choice is the folder's that the
    // browser last showed, or the playing local video's where it showed
    // none. Explorer's chooser over the browser counts as not there.
    void sortListBy(int sort);
    // The sort last chosen anywhere: every folder's while each folder does
    // not keep its own, and a folder's that has none of its own.
    FolderSort lastChosenSort() const;
    // The key a page's own sort is kept under: its server, account and page
    // for a library, folder, playlist, favorites or person page; empty for
    // any other page, which takes the sort last chosen.
    std::string embyPageSortKey(const EmbyPage& page) const;
    // The same key for a page named as embyPageKey names it, a list being
    // played's: kept for no page but those above.
    std::string embyPageKeySortKey(const std::string& pageKey) const;
    // Whether the list being played takes a sort key just pressed on the
    // page `sortedPage` (embyPageKey): not where its page keeps an order
    // the key does not change -- the server's own (emby::queueHasFixedOrder)
    // on any page, or, on another page, a playlist in its own order or,
    // while each folder keeps its own sort, a page that keeps one.
    bool embyQueueFollowsSort(const std::string& sortedPage) const;
    // Whether the playlist page `page` (embyPageKey) is shown in its own
    // order: as it is open, else as it would open.
    bool embyPlaylistInOwnOrder(const std::string& page) const;
    // The sort a page is shown in: its own while each folder keeps its own
    // and it has one, else the sort last chosen. ownOrder is the page's.
    FolderSort embyPageSort(const EmbyPage& page) const;
    // The order of the page shown where its entries say what it goes by.
    std::optional<emby::SortKey> embyShownOrder() const;
    // The sort a local folder is listed and stepped through in, as
    // embyPageSort is for a page.
    FolderSort localFolderSort(const std::wstring& folder) const;
    // A sort chosen for a local folder while each folder keeps its own --
    // the F6 list's, or the playing video's where the browser last showed
    // no folder: the choice is that folder's, and the sort last chosen.
    void localSetSort(int sort, const std::wstring& folder);
    // Whether a library or folder page that can be is shown as All videos:
    // while each folder keeps its own, only where it was turned on in it;
    // else as last chosen (EmbyBrowserPrefs::flat). False for any other page.
    bool embyPageFlat(const EmbyPage& page) const;
    // The same for a local folder, as embyPageFlat is for a page.
    bool localFolderFlat(const std::wstring& folder) const;
    // The switch "Each folder keeps its own sort and All videos": the lists
    // shown, or hidden to be shown again, follow at once.
    void setOwnFolderSorts(bool on);
    // Only the videos with a subtitle file of their own are listed, in F6
    // and on the Emby pages that take it: chosen with the toolbars'
    // "External subs", which F5 > General's switch offers. Turned off, the
    // switch lists every video again.
    bool externalSubtitlesOnly() const { return externalSubtitleFilter_ && embyBrowser_.externalSubtitles; }
    void setExternalSubtitleFilter(bool offered);
    void setExternalSubtitlesOnly(bool on);
    // The list on screen becomes the list being played when it holds the
    // playing item and is the page that item was chosen from, or when
    // nothing was chosen from a list at all; in its own order only where the
    // viewer sorted that list (queueReorderSerial, PlaybackQueue::sortedHere).
    // `reply`: the list is the server's answer just come, whose order a
    // list sorted here takes; not when only what is listed of it changed.
    void embyAdoptPlaylist(bool reply = true);
    // The playable part of `list` becomes the list being played, the entry
    // at `chosen` (an index into `list`, -1 for none) the one playing.
    void embyTakePlaylist(const std::vector<emby::Item>& list, int chosen, std::size_t pane,
                          const std::string& page = {});
    // Where the playing item is in the list being played, -1 when it is not.
    int embyPlaylistIndex(const std::string& itemId, std::size_t pane) const;
    // Plays the entry of the list being played at `index`.
    void embyPlayFromPlaylist(int index, std::size_t pane, bool selectTarget = true);
    // Re-orders the list being played; the entry playing stays the one playing.
    void embyReorderPlaylist(const std::function<void(std::vector<emby::Item>&)>& order);
    void embyToggleUnplayed();
    void embyToggleInProgress();
    // Whether the list shown, or the one under an information page, is
    // narrowed to the videos watched part way.
    bool embyListsInProgress() const;
    // The toolbar's Filter: whether the page shown offers it, what its
    // button says, its drop-down, and a choice made there -- a value of
    // one kind (an empty one for any), or none of any kind.
    bool embyPageTakesFilter() const;
    std::wstring embyFilterCaption() const;
    void embyOpenFilterMenu();
    void embySetFilter(emby::FilterKind kind, const emby::FilterValue& value);
    void embyClearFilter();
    // The values a library's titles can be narrowed by are asked of the
    // server once the library is opened, and again when it is refreshed by
    // hand; a reply fills its kind.
    void embyRequestFilterOptions(const EmbyPage& page);
    void embyFilterValuesArrived(std::uint64_t account, const std::string& libraryId, emby::FilterKind kind,
                                 const EmbyClient::Response& response);
    // The whole page, or only the account's favorites under it.
    std::string embyFavoriteFilterKey(const EmbyPage& page) const;
    bool embyPageFavorites(const EmbyPage& page) const;
    void embyToggleFavoritesFilter();
    // The page lists only favorites: the Favorites page, or a page the
    // filter is on for.
    bool embyListsFavoritesOnly() const;
    // Folders, or every video under the page with its folders left out:
    // the page's own choice while each folder keeps its own, and the one
    // chosen last.
    void embySetFlat(bool flat);
    void embyToggleFlat();
    // A choice of order or arrangement made while the Emby list is hidden
    // retires its page, so that showing it again asks for that choice once.
    void embyRetireHiddenList();
    // A retired list shown again without the browser being opened --
    // Explorer's chooser closing over the Emby page it covered -- is asked
    // for, as opening the browser asks for it.
    void embyAskRetiredList();
    bool embyPageAcceptsFlat() const;
    bool embyPageAcceptsFilters() const;
    // Whether a page's list is in the browser's sort: not the home page, all
    // of Continue watching, a show's seasons or a season's episodes.
    static bool embyPageTakesSort(const EmbyPage& page);
    // Lists and TV hierarchy pages are asked for page by page.
    bool embyPageIsPaged() const;
    // The page shown is in the server's random order, drawn anew by every
    // request from its start (emby::furtherPageLimit).
    bool embyListInServerRandom() const;
    // What tells one page from another: the list being played remembers
    // the page it was taken from.
    static std::string embyPageKey(const EmbyPage& page);
    static emby::ListPage embyListPage(const EmbyPage& page);
    // The request a list or TV hierarchy page makes, without the server.
    std::string embyListPath(const EmbyPage& page, int startIndex, int limit) const;
    // The page's list is in the order of the server's SortName.
    bool embyListsByName(const EmbyPage& page) const;
    // Sort's ways to a letter, and where each goes: an entry's place, and
    // its id for a list that changes under the open menu.
    struct EmbyLetterTarget {
        int index{};
        std::string id;
    };
    std::vector<EmbyLetterTarget> embyAppendLetters(PanelMenu& menu) const;
    void embyGoToEntry(const EmbyLetterTarget& to);
    // What a Search page asks under: every library, one request each, or
    // the folder it was opened in alone.
    std::vector<std::string> embySearchParents(const EmbyPage& page) const;
    // A search under one library or folder, at any depth.
    std::string embySearchPath(const std::string& parentId, const std::string& term) const;
    // A list reply for the page shown, `startIndex` on from its start, read
    // here for the home page's immediate reply.
    void embyListArrived(std::uint64_t serial, int startIndex, const EmbyClient::Response& response);
    // What tells one list reply from another without reading it, kept for
    // the reply the list shown came from: a refresh that brings the same
    // bytes is not read again.
    struct EmbyListReplyPrint {
        std::size_t hash{}, bytes{}, items{};
        int total{};
    };
    // The list of a page another was opened from, as it was left: Back
    // shows it again as it is, in its order -- the server's random draw, a
    // search's merged results -- instead of asking for the page again.
    struct EmbyKeptList {
        std::vector<emby::Item> items;
        int total{};
        std::optional<EmbyListReplyPrint> reply;
        int drawnWith{};
        bool autoMoreBlocked{};
        std::wstring moreError;
        // What it had out when it was left, which goes on once it shows.
        EmbyListOut out{EmbyListOut::None};
        std::wstring note;
        bool noteError{};
        unsigned long long askedTick{};
        std::uint64_t account{};
        // The request it came by, for the list a sort key ordered on its
        // page (EmbyPane::queueReorderSerial).
        std::uint64_t serial{};
        // The arrangement it was asked in: a sort, a switch or a filter
        // changed since makes the page another list, which is asked for.
        std::string arrangement;
        // It lists favorites alone, or the unplayed or those watched part
        // way alone (narrowsPlayed): a mark changed on one of its titles
        // leaves it out of date, and it is dropped.
        bool narrowsFavourites{};
        bool narrowsPlayed{};
        // How many of this client's changes on the server (a mark, a video
        // played: embyServerChanges_) its titles are known to show. Fewer
        // than have been made, and a series' count, a title's mark or what
        // Unplayed or Favorites lists may be out of date: Back asks again
        // (embyRestoreKeptList).
        std::uint64_t upTo{};
    };
    // How many titles the pages beneath the one shown keep between them
    // for Back; past it the deepest pages are asked for again.
    static constexpr std::size_t kEmbyKeptItems = 40000;
    struct EmbyListParse {
        std::optional<emby::ItemList> list;
        std::size_t hash{}, bytes{};
        // The same bytes as the list shown came from: not read; the body is
        // kept should the list have moved on meanwhile.
        bool unchanged{};
        std::string body;
    };
    static EmbyListParse embyParseList(std::string body, const std::optional<EmbyListReplyPrint>& shown);
    // A list page's reply: a failure is answered here, a body read off the
    // window thread and taken by embyListParsed while its serial is current.
    void embyReceiveList(std::uint64_t serial, int startIndex, EmbyClient::Response& response);
    void embyListParsed(std::uint64_t serial, int startIndex, const EmbyClient::Response& response,
                        EmbyListParse parsed);
    // A search asks every library at once, or the one folder it was opened
    // in (`folder`); what the answers so far came to.
    struct EmbySearch {
        std::string folder;
        std::size_t libraries{};
        std::size_t remaining{};
        std::size_t failed{};
        std::string firstError;
        std::set<std::string> seen;
        emby::SortKey sortKey{};
    };
    // One library's answer to a search; the last shows what came, says
    // when some libraries could not be searched and fails the page only
    // when none could.
    void embySearchArrived(std::uint64_t serial, const std::shared_ptr<EmbySearch>& search,
                           const std::string& library, const EmbyClient::Response& response);
    // The libraries, kept for this account even when another page has
    // been opened since they were asked for.
    // `askAgain`: the home page was asked for anew or by hand, and its
    // shelves ask again about the subtitles of every video they show.
    // Continue watching's answer for the home page's shelf.
    void embyResumeArrived(std::uint64_t serial, bool askAgain, const EmbyClient::Response& response);
    void embyViewsArrived(std::uint64_t serial, std::uint64_t account, const EmbyClient::Response& response,
                          bool askAgain = false);
    // Asks for the next page when the list is scrolled near its end.
    void embyLoadMoreNearEnd();
    // Asks again for the page shown, at the viewer's word: what changed on
    // the server since is shown, and pictures that failed are tried again.
    void embyRefreshShown();
    // Which videos of a list have subtitles to show, asked for by id once
    // the list has come (emby::subtitledItemsPath); `again` asks for those
    // already answered too.
    void embyAskSubtitles(const std::vector<emby::Item>& items, bool again);
    // Sends queued batches while fewer than a few are out; forgets the
    // queued ones of a page that has been left.
    void embyAskNextSubtitles();
    void embyDropSubtitleQuestions();
    void embySubtitlesArrived(std::uint64_t account, const std::vector<std::string>& asked,
                              const EmbyClient::Response& response);
    bool embyHasSubtitles(const emby::Item& item) const;
    // Whether the page can list only the videos with external subtitles --
    // one of videos, not of series, seasons, box sets or playlists alone --
    // and whether the one shown does. Its folders stay listed.
    bool embyPageTakesExternal(const EmbyPage& page) const;
    bool embyListsExternalOnly() const;
    // Which of embyItems_ such a page lists, and what is not known yet. The
    // list itself stays whole, so paging, refreshing and Back are the same
    // with the filter and without it.
    struct EmbyExternalList {
        std::shared_ptr<const std::vector<int>> shown;
        // The entries that are no folders, all of them and those listed.
        std::size_t videos{}, listed{};
        // Videos whose answer is on its way, and those not answered for.
        std::size_t checking{}, unanswered{};
        // The list it was made of.
        const emby::Item* data{};
        std::size_t size{};
    };
    const EmbyExternalList& embyExternalList() const;
    // `list` as the page lists it, `index` following its entry: `list`
    // itself unless it is the page's and narrowed, then `narrowed`.
    const std::vector<emby::Item>* embyListAsShown(const std::vector<emby::Item>* list, std::size_t& index,
                                                   std::vector<emby::Item>& narrowed) const;
    // Asks which of the page's videos with text subtitles have them in
    // files, a batch at a time, while the page lists only those.
    void embyAskExternals();
    void embyExternalsArrived(std::uint64_t account, const std::vector<std::string>& asked,
                              const EmbyClient::Response& response, const std::optional<emby::ItemList>& list);
    // What could not be asked is asked again.
    void embyRetryExternals();
    // Favorites: an item marked or unmarked for this account, the server's
    // answer applied to every copy of the item QuadDeck holds -- lists,
    // the information page, the panes and their queues -- once it comes.
    // One change per item is out at a time.
    void embySetFavorite(const std::string& itemId, const std::wstring& title, bool favorite);
    void embyFavoriteArrived(std::uint64_t account, const std::string& itemId, const std::wstring& title,
                             bool wanted, const EmbyClient::Response& response);
    void embyApplyFavorite(const std::string& itemId, bool favorite);
    // The played mark: a video, a series or a season marked played or
    // unplayed for this account, as a favorite is -- the server's answer
    // applied to every copy QuadDeck holds once it comes, one change per
    // item out at a time. A series or a season takes its episodes with it;
    // the list shown is then asked again for the counts above them.
    void embySetPlayed(const std::string& itemId, const std::wstring& title, bool played);
    void embyPlayedArrived(std::uint64_t account, const std::string& itemId, const std::wstring& title,
                           bool wanted, const EmbyClient::Response& response);
    void embyApplyPlayed(const std::string& itemId, bool played);
    // Off the account's Continue watching: once the server has answered, the
    // item leaves that shelf and the page of all of it. Every other copy of
    // it keeps its resume position, as the server does.
    void embyHideFromResume(const std::string& itemId, const std::wstring& title);
    void embyHideFromResumeArrived(std::uint64_t account, const std::string& itemId, const std::wstring& title,
                                   const EmbyClient::Response& response);
    // What `hit` names of the lists shown, as embyParamList counts them;
    // none for anything else of the sheet.
    std::optional<int> embyListedParam(const PanelHit& hit) const;
    // Whether `hit` is on a title of Continue watching: the home page's
    // shelf, or the page of all of it.
    bool embyOnContinueWatching(const PanelHit& hit) const;
    // The account's playlists edited from the browser (AppEmbyPlaylists.cpp).
    // A playlist a menu lists; and a change to one: the video, and the entry
    // it is there where one is taken out.
    struct EmbyPlaylistChoice {
        std::string id;
        std::wstring name;
    };
    struct EmbyPlaylistChange {
        std::string playlistId;
        std::wstring playlist;
        std::string itemId;
        std::wstring title;
        std::string entryId;
    };
    // The submenu that adds a video to one: its lines, none listed yet where
    // `playlists` is null, and the playlists its commands count from
    // CmdEmbyPlaylistFirst.
    PanelMenu embyPlaylistLines(const std::vector<EmbyPlaylistChoice>* playlists) const;
    std::shared_ptr<std::vector<EmbyPlaylistChoice>> appendEmbyPlaylistMenu(PanelMenu& menu);
    void embyAskPlaylists(bool now = false);
    void embyPlaylistsArrived(std::uint64_t account, const EmbyClient::Response& response);
    // Asked first whether the playlist holds the video, which is then left
    // as it is; otherwise it goes in at the end.
    void embyAddToPlaylist(const EmbyPlaylistChange& change);
    void embyPlaylistChecked(std::uint64_t account, const EmbyPlaylistChange& change,
                             const EmbyClient::Response& response);
    void embyPlaylistAdded(std::uint64_t account, const EmbyPlaylistChange& change,
                           const EmbyClient::Response& response);
    void embyPlaylistFailed(const EmbyPlaylistChange& change, const EmbyClient::Response& response);
    void embyRefreshPlaylistPage(const std::string& playlistId);
    // A new playlist is named in a box over the list: Enter makes it with
    // the video it was asked for, Esc gives it up. Leaving the box sends
    // nothing; a name typed stays in it, and a box left empty goes.
    void embyBeginNewPlaylist(const std::string& itemId, const std::wstring& title);
    void embyCancelNewPlaylist();
    void embyCreatePlaylist();
    void embyPlaylistCreated(std::uint64_t account, const std::wstring& name, const EmbyClient::Response& response);
    void embyPlaylistFoundMade();
    bool embyNewPlaylistShown() const;
    PanelRow embyNewPlaylistRow() const;
    // The entry of the playlist shown that `hit` names, whether the list
    // still names it so, and that entry taken out: of the list and what
    // plays on from it once the server has answered, and the list is asked
    // for again.
    std::optional<EmbyPlaylistChange> embyPlaylistEntryAt(const PanelHit& hit) const;
    bool embyPlaylistEntryCurrent(const EmbyPlaylistChange& change) const;
    void embyRemoveFromPlaylist(const EmbyPlaylistChange& change);
    void embyPlaylistEntryRemoved(std::uint64_t account, const EmbyPlaylistChange& change,
                                  const EmbyClient::Response& response);
    // The item under a right-click in the browser: a list row or tile, or on
    // an information page an episode's tile or anywhere on its title's row;
    // nothing elsewhere, and nothing the favorites page would not list.
    std::optional<emby::Item> embyItemAtHit(const PanelHit& hit) const;
    std::optional<emby::Item> embyItemAt(POINT local) const;
    // The information page's episode whose tile, or the Add on it, `hit`
    // names: its index in the season's list, -1 for none.
    int embyDetailEpisodeAtHit(const PanelHit& hit) const;
    // A right-click on a browser item offers to mark or unmark it, with
    // deleting allowed to delete it from the server, an information page's
    // episode to play or add it from its beginning, a title of Continue
    // watching to take it off that shelf, and a video to put it in a
    // playlist or, on a playlist's page, to take it out.
    void showEmbyItemMenu(POINT local);
    // Deleting a video from the server (AppEmbyDelete.cpp). Asked from the
    // browser item's menu or the menu of a pane playing it, the server is
    // asked first whether the item, its series and its season are favorites
    // and which files go with it; a window of its own then asks to confirm,
    // naming them, the player held still behind it (AppEmbyDeleteWindow.cpp).
    // Confirmed, the marks and the files are asked again -- other files than
    // the window named, and nothing is deleted -- and the video, closed where
    // it plays, is deleted. One deletion at a time.
    void embyAskDelete(const emby::Item& item);
    void embyDeleteCheck(std::uint64_t serial);
    void embyDeleteItemArrived(std::uint64_t serial, const EmbyClient::Response& response);
    void embyDeleteGuardsArrived(std::uint64_t serial, const EmbyClient::Response& response);
    void embyDeleteJudge(std::uint64_t serial, const std::vector<emby::Item>& guards);
    bool embyDeleteCurrent(std::uint64_t serial) const;
    void embyDeleteInfoArrived(std::uint64_t serial, const EmbyClient::Response& response);
    void embyDeleteSend(std::uint64_t serial);
    void embyDeleteArrived(std::uint64_t serial, const EmbyClient::Response& response);
    void embyDeleteFailed(std::uint64_t serial, const std::wstring& reason, const EmbyClient::Response* response);
    void embyConfirmDelete();
    // Gives up a deletion not yet confirmed; embyDropDelete one confirmed too.
    void embyCancelDelete();
    void embyDropDelete();
    void embyRemoveDeleted(const std::string& itemId);
    bool embyDeleteAsking() const;
    // What the window says: the item and its type, the pane it plays in,
    // the files, the warning.
    DeleteDialogContent embyDeleteDialogContent() const;
    // The pane menu's entry for the video the pane plays, under its
    // favorite entry: there only with deleting allowed and the item's type
    // known to be one that is deleted, greyed for a favorite.
    void appendEmbyDeleteMenu(PanelMenu& menu, std::size_t pane) const;
    // The confirming window (AppEmbyDeleteWindow.cpp): owned by the player,
    // a message box's size in the settings window's colours (DeleteDialog.hpp),
    // as tall as what it says up to a share of the screen. While it is up the player is disabled, as under a
    // Windows dialog; only Delete, pressed with the pointer, deletes, and it
    // takes no press until the window has been up for the system's
    // double-click time, 500 ms at least (EmbyDeleteWindow::shownAt,
    // embyDeleteConfirmArmed). With no renderer it is state alone, as the
    // settings window is.
    bool openEmbyDeleteWindow();
    void closeEmbyDeleteWindow();
    bool createEmbyDeleteWindow();
    static LRESULT CALLBACK embyDeleteWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handleEmbyDeleteWindowMessage(UINT message, WPARAM wParam, LPARAM lParam);
    void refreshEmbyDeleteWindowGeometry(const RECT& client);
    void placeEmbyDeleteWindow();
    void renderEmbyDeleteWindow();
    DeleteDialogHit embyDeleteWindowHitAt(POINT local) const;
    void embyDeleteWindowHover();
    void embyDeleteWindowPress(POINT local);
    void embyDeleteWindowMove(POINT local);
    void embyDeleteWindowRelease(POINT local);
    void embyDeleteWindowCancelPress();
    // Whether Delete takes a press yet: not until the system's double-click
    // time, 500 ms at least, after the window came up, so that a click begun
    // for the player, which the window came up under, confirms nothing.
    bool embyDeleteConfirmArmed(ULONGLONG now) const;
    void scrollEmbyDeleteWindow(int wheelDelta);
    bool pointerOverEmbyDeleteWindow(POINT screen) const;
    // Something says the server has news for the page shown -- the window
    // came back to the front, a video was reported started or stopped --
    // so it is asked for again, in place, `delayMs` from now at the
    // earliest; embyTick does the asking when emby::listRefreshDue agrees.
    void embyWantRefresh(unsigned delayMs = 0);
    emby::ListRefreshState embyRefreshState(unsigned long long now) const;
    void embyRefreshWhenDue(unsigned long long now);
    // The item a press is on -- a row or tile of the browser's list, or a
    // tile of an information page's lists -- empty for none, and the press
    // given up when the row it is on has come to name another item.
    std::string embyPressedItem() const;
    void embyKeepPressOn(const std::string& item);
    // What a list row's or tile's param names. From 0 up, the page's list.
    // Below 0, the home page's shelves, each kEmbyShelfSpan wide: -1 down
    // is Continue watching, then embyShelves_ in their order
    // (embyShelfParam). `page`, when asked for, is what a queue taken from
    // that list is called.
    static constexpr int kEmbyShelfSpan = 100000;
    static int embyShelfParam(std::size_t shelf, std::size_t index) {
        return -static_cast<int>(shelf * kEmbyShelfSpan + index) - 1;
    }
    const std::vector<emby::Item>* embyParamList(int param, std::size_t& index, std::string* page = nullptr) const;
    const emby::Item* embyParamItem(int param) const;
    // Every list of the home page's shelves, Continue watching first, with
    // its number among them (embyShelfParam's `shelf`).
    template <typename Visit>
    void embyForEachShelf(Visit&& visit) {
        visit(embyResume_, std::size_t{0});
        for (std::size_t shelf = 0; shelf < embyShelves_.size(); ++shelf) visit(embyShelves_[shelf].items, shelf + 1);
    }
    template <typename Visit>
    void embyForEachShelf(Visit&& visit) const {
        visit(embyResume_, std::size_t{0});
        for (std::size_t shelf = 0; shelf < embyShelves_.size(); ++shelf) visit(embyShelves_[shelf].items, shelf + 1);
    }
    // Every copy of the server's titles the browser holds, for a change
    // that must reach them all -- a favorite, a played mark, a deletion:
    // `list` takes the list shown with its total, the lists kept for Back
    // with theirs, then each of the home page's shelves, which count
    // nothing (a null total); `details` takes the information page shown,
    // then each one Back returns to -- the pages a similar title was
    // opened from, behind the page shown and behind every person's page.
    // A page held by two is taken twice: what is done to it must come to
    // the same done twice. The panes' queues and a waiting replacement are
    // the caller's own.
    template <typename List, typename Details>
    void embyForEachHeldCopy(List&& list, Details&& details) {
        list(embyItems_, &embyTotal_);
        // The lists Back returns to, each with its own total.
        for (auto& page : embyPages_) {
            if (page.kept) list(page.kept->items, &page.kept->total);
        }
        embyForEachShelf([&](std::vector<emby::Item>& items, std::size_t) { list(items, nullptr); });
        if (embyDetails_) details(*embyDetails_);
        const auto chain = [&](EmbyDetails* link) {
            for (; link; link = link->from.get()) details(*link);
        };
        if (embyDetails_) chain(embyDetails_->from.get());
        for (auto& page : embyPages_) chain(page.fromDetails.get());
        // Returning from a full-window visit is another way to go Back.
        if (fullEmby_ && fullEmbyReturn_.account == embyAccountSerial_) {
            chain(fullEmbyReturn_.details.get());
            for (auto& page : fullEmbyReturn_.pages) {
                if (page.kept) list(page.kept->items, &page.kept->total);
                chain(page.fromDetails.get());
            }
        }
    }
    // Asks for Next up and for what each library took in last, once the
    // home page's libraries have come; a reply fills its shelf by key. An
    // answer counts whatever page was opened meanwhile -- the home page
    // shows it when it is come back to -- and the requests go through one
    // queue in the order asked, so the last to come is the newest.
    void embyRequestShelves(bool askAgain = false);
    void embyShelfArrived(std::uint64_t account, const std::string& key,
                          const std::string& libraryId, const EmbyClient::Response& response,
                          bool askAgain = false);
    // Asks for the pictures of the tiles on screen that are not cached yet.
    void embyRequestVisibleImages();
    // The server's answer about one picture: into thumbnails_ and, when it
    // is a picture, onto disk.
    void embyImageArrived(std::uint64_t account, const std::string& key, const EmbyClient::Response& response);
    // Asks, once each, for the shape of the videos whose tiles lie between
    // `top` and `bottom` (emby::videoShapesPath), into thumbnails_.
    void embyAskVisibleShapes(float top, float bottom);
    void embyShapesArrived(std::uint64_t account, const std::vector<std::string>& asked,
                           const EmbyClient::Response& response);
    // What the server said of a video's shape, into thumbnails_ and, where a
    // picture is drawn differently for it, onto disk for the next run.
    void embyNoteVideoShape(const std::string& itemId, VideoShape shape);
    // Points the pictures' disk cache at the signed-in server's folder, or
    // closes it: signed out, or with no folder named (embyImageCacheRoot_).
    void embyOpenImageCache();
    // F5 > General's row for the pictures on disk: counting them, what the
    // row says of them, and its Clear button, which removes every server's
    // from disk and leaves those in memory shown.
    void embyMeasureImageCache();
    std::wstring embyImageCacheNote() const;
    void embyClearImageCache();
    void embyAccountAction(int part);
    void embyNavigate(int part);
    // The menu of the home page's account: Sign out.
    void embyShowAccountMenu();
    // PotPlayer's habit: while an Emby item plays, the pointer at the
    // window's right edge brings the browser up, docked, and it goes again
    // once the pointer has left it for a moment. Called every hover update.
    void embyEdgeHover(POINT local, const RECT& client, bool inside);
    bool pointerOnPlayer(POINT cursor, bool owned = true) const;
    bool playerForeground() const;
    void embyActivateItem(int param);
    std::string embyCurrentLibraryId() const;
    // The library of the page shown, by the pages alone: what a list asked
    // for that page is in. embyCurrentLibraryId adds an information page
    // shown over it.
    std::string embyPageLibraryId() const;
    std::string embyLibraryType(const std::string& libraryId) const;
    std::string embyItemLibraryId(const emby::Item& item) const;
    // Remembers that a film or a series was seen in a library; false for
    // anything else, which no information page is opened for by library.
    bool embyRememberLibrary(const emby::Item& item, const std::string& libraryId);
    void embyResolveResumeLibraries();
    // Which library each movie and series of a list from every library
    // (Continue watching, Favorites, a person's titles) is in, for its information page; at
    // most so many asked at once, the next asked as each answer comes for
    // the list shown (embyResolveShownLibraries).
    void embyResolveLibraries(const std::vector<emby::Item>& items);
    void embyResolveShownLibraries();
    void embyLibraryLookupArrived(std::uint64_t account, const emby::Item& item,
                                  const EmbyClient::Response& response);
    // The folders above each item being played, for the browser to mark on
    // the pages above it: asked once per item while the browser is up.
    void embyAskPlayingAncestors();
    void embyPlayingAncestorsArrived(std::uint64_t account, const std::string& itemId,
                                     const EmbyClient::Response& response);
    void embyToggleLibraryDetails(const std::string& libraryId = {});
    bool embyOpensDetails(const emby::Item& item, int param) const;
    bool embyTryOpenDetails(const emby::Item& item, int param);
    void embyCloseDetails();
    void embyRequestDetails();
    void embyDetailsArrived(std::uint64_t serial, const EmbyClient::Response& response);
    void embyRequestDetailChildren(int startIndex = 0);
    void embyDetailChildrenArrived(std::uint64_t serial, std::uint64_t childSerial,
                                  const std::string& seasonId, int startIndex,
                                  const EmbyClient::Response& response);
    void embyChooseDetailSeason(int index);
    void embyDetailAction(int action);
    // An episode of the season shown: 0 plays it where it was left, 1 from
    // its beginning, 2 adds it where it was left, 3 from its beginning.
    void embyDetailEpisodeAction(int index, int action);
    // The episode a series' page plays from its large button: of those listed
    // the first one started, else the first not watched. -1 for none.
    int embyDetailNextEpisode() const;
    // Its number on that page: "E3", or "S2E3" where nothing else there says
    // the season. And the name of the page the page's Back goes to.
    std::wstring embyDetailEpisodeNumber(const emby::Item& episode) const;
    std::wstring embyDetailBackName() const;
    // The lists under the title (AppEmbyDetails.cpp): asked beside it, and
    // again alone for a page returned to before they had come.
    void embyRequestDetailLists();
    void embyDetailListArrived(std::uint64_t serial, emby::DetailList list, const EmbyClient::Response& response);
    // A tile of one of them: a trailer or an extra plays where it was left
    // (`add` adds it), a similar title opens its own information page over
    // this one (its Add adds it without leaving).
    void embyDetailListAction(emby::DetailList list, int index, bool add);
    void embyOpenSimilar(int index);
    // Back on an information page: the page it was opened from by a
    // similar title, or the list.
    void embyLeaveDetails();
    // `details` shown again as it was left, asking again for what had not
    // come when it was.
    void embyRestoreDetails(const EmbyDetails& details);
    // Where the place of the Emby browser's face is kept while that face
    // is what the sheet shows, or what a chooser of a pane to replace
    // puts back: the sheet's scroll, or the chooser's note of it. None
    // behind another face or with the sheet closed: an information
    // page's own `scroll` is then where its place is kept.
    float* embyDetailsPlaceSlot();
    // The items a line of an information page's tiles names by index, by
    // the row's id; none for a row of anything else.
    const std::vector<emby::Item>* embyDetailRowItems(SettingId id) const;
    std::vector<PanelRow> buildEmbyDetailRows(float clientWidth) const;
    // People (AppEmbyDetails.cpp). The information page's cast and crew, in
    // emby::castAndCrew's order; a tile's param is its index there.
    std::vector<emby::Person> embyDetailPeople() const;
    // A tile pressed: the person's page, every title of every library that
    // credits them, with Back to this information page.
    void embyOpenPerson(int index);
    // Back from a Person page opened from an information page: that page
    // again as it was left, over the list it was opened from.
    void embyReturnToDetails(const std::shared_ptr<EmbyDetails>& details);
    // The person's own item for the Person page shown: their picture, birth
    // and biography. Every page of that person takes the reply.
    void embyRequestPerson();
    void embyPersonArrived(std::uint64_t account, const std::string& personId,
                           const EmbyClient::Response& response);
    // The person page's information row; `action` 2 is its More / Less.
    PanelRow embyPersonRow(const EmbyPage& page) const;
    void embyPersonAction(int action);
    void embyLoadMore();
    // Signed out, the Emby side of the sheet is the sign-in page: its boxes
    // filled from the session and the first empty one typed into.
    void embyOpenSignIn();
    // The browser is the sign-in page; and it is on the sheet.
    bool embySignInPage() const;
    bool embySignInShown() const;
    PanelRow embySignInRow(TextFieldId id) const;
    // The page's Sign in button, or Enter in one of its boxes.
    void embySubmitSignIn();
    // The sign-in stopped short: the page says why and `field` takes the
    // typing with what it holds selected, to be typed over.
    void embySignInFailed(std::wstring note, TextFieldId field);
    void embySignIn(const std::string& serverUrl, const std::string& userName, const std::string& password);
    void embyServerInfoArrived(std::uint64_t serial, const std::string& userName,
                               const std::string& password, const EmbyClient::Response& response);
    void embyAuthenticationArrived(std::uint64_t serial, const EmbyClient::Response& response);
    void embySignOut();
    void embySessionExpired();
    // What signing out and a refused token share: whatever plays from the
    // account stops, its token is forgotten here and on disk, and the
    // browser closes with nothing of it left. `logOut` tells the server too.
    // False where its token is forgotten here but not on disk.
    bool embyForgetAccount(bool logOut);
    // The video sets (AppVideoSets.cpp, VideoSets.hpp): QuadDeck's own list
    // of decks to play whole, kept beside the settings file and shown as
    // the sheet's face of its own. A set is the videos that played together
    // by their places, and their arrangement. Playing one opens its videos
    // from their start as a session used to open, keeping every setting;
    // while its panes hold what it opened, Previous and Next step to the set
    // before or after it, and its end -- every video ended -- gives way as
    // the list's order says.
    std::filesystem::path videoSetsPath() const;
    void loadVideoSets();
    void saveVideoSets();
    // What plays as a set: each pane's video by its place, the arrangement.
    std::optional<VideoSet> captureVideoSet() const;
    void addVideoSet();
    // The sheet on the video sets, or away from them when it is on them.
    void toggleVideoSets();
    void showVideoSets();
    // A set asked for -- Play, Previous / Next, the end of the one before:
    // `index` opened in place of the deck, or, when a video of it cannot
    // play, the next that can, `step`'s way (videoSetSkipTo), never back to
    // `from`. False, the deck unchanged, when none can.
    bool playVideoSet(int index, int step = 1, int from = -1);
    // `index`, or the first after it that can play; `skipped` says which
    // were passed over and why, for the notice.
    struct VideoSetSkip {
        int index{};
        std::wstring why;
    };
    bool openVideoSet(int index, std::vector<VideoSetSkip> skipped = {});
    // The set playing: -1 when none does or its panes hold anything else.
    int videoSetPlaying() const;
    // A pane holding what the set playing opened in it.
    bool videoSetPane(std::size_t pane) const;
    // Its place and title, for the video the set playing opened in `pane`.
    std::wstring videoSetPaneName(std::size_t pane) const;
    // Previous / Next while a set plays.
    void stepVideoSet(int step);
    // A video of the set opened as `run` could not play: the set is skipped
    // whole at the next frame (finishVideoSet), and the sheet says why.
    // videoSetPaneFailed is false, and does nothing, for a pane of no set.
    void videoSetFailed(std::uint64_t run, const std::wstring& path, const std::wstring& name,
                        const std::wstring& reason);
    bool videoSetPaneFailed(std::size_t pane, const std::wstring& reason);
    // A source of the set playing that has failed: videoSetPaneFailed. Not
    // while the device is lost, when every source may fail to be reopened.
    void checkVideoSetSources();
    void skipVideoSet();
    // Each frame: a set with a failed video is skipped; the set playing has
    // ended -- the shared timeline at its end, or each video of a deck of
    // its own timelines held at its end -- and the list's order says what
    // follows.
    void finishVideoSet(bool sourceOpening, bool hasRepeatingSource);
    bool videoSetPaneEnded(std::size_t pane) const;
    // A .qdeck file's sets added to the list, from a dialog, Explorer or a drop.
    void importVideoSets(const std::wstring& path);
    void importVideoSetsDialog();
    void exportVideoSetsDialog();
    // Looks at every video of the list: a file is there or not, an Emby
    // item is on the server signed in to or not, and one the server no
    // longer has under its id is searched for (videoSetRefind).
    void checkVideoSets();
    void videoSetItemsArrived(std::uint64_t serial, std::uint64_t account,
                              const std::vector<std::wstring>& paths, const EmbyClient::Response& response);
    // An Emby item of the list looked for by what the set remembers of it;
    // found, every set's video at `path` is the item found, and `done` is
    // given its locator; not, `done` is given why.
    void videoSetRefind(const std::wstring& path,
                        std::function<void(const std::wstring& found, const std::wstring& problem)> done = {});
    // An item the set playing opened that the server refused as unknown:
    // its pane closes and the item is looked for, to open where it was;
    // not found, the set is skipped.
    bool videoSetItemGone(std::size_t pane, int status);
    std::wstring videoSetProblem(const VideoSetVideo& video, bool* alert = nullptr,
                                 std::wstring* brief = nullptr) const;
    // The sheet shows the video sets, as buildSettingsRows chooses its face;
    // and how many sets the list holds, as the face's title says it.
    bool videoSetsFaceShown() const;
    std::wstring videoSetCountText() const;
    // Each set on a card of its own, its first row a compact Play and menu
    // (AppVideoSets.cpp).
    std::vector<PanelRow> buildVideoSetRows() const;
    void videoSetPanelAction(const PanelRow& row, int part);
    void videoSetToolbarAction(int part);
    // The list of what follows a set's end, from its row under the toolbar.
    void videoSetOrderMenu();
    void videoSetEntryMenu(int index);
    void moveVideoSet(int index, int step);
    void deleteVideoSet(int index);
    void beginVideoSetRename(int index);
    void commitVideoSetRename();
    void cancelVideoSetRename();
    void embyFailure(const EmbyClient::Response& response);
    void embyOpenBrowser();
    // Expanded from the Emby tab, or opened on Home by the transport bar.
    void openFullEmby(bool expand);
    void returnFromFullEmby();
    void embyGoHome();
    // Every item the account marked as a favorite, from every library, as
    // one list that plays and pages like a library's.
    void embyOpenFavorites();
    // All of Continue watching, as the server orders it.
    void embyOpenContinueWatching();
    void embyPushPage(EmbyPage page);
    // `inPlace` asks again for the page shown without emptying it first:
    // the list and its place stay until the reply replaces them. `returnTo`
    // is where the reply puts the list (Back); a request without one
    // leaves no place waiting.
    void embyRequestPage(int startIndex = 0, bool inPlace = false,
                         std::optional<EmbyReturnTo> returnTo = std::nullopt);
    // The place the request out is to return to, for one that asks for
    // the same page again in its stead (Retry, the sheet reopened, the
    // half-minute refresh after a failure); none otherwise.
    std::optional<EmbyReturnTo> embyCurrentReturnTo() const;
    // Everything that decides which list a page's request brings and in
    // what order -- its sort, the switches and filter it takes, a search's
    // words and where it looks -- as one string to compare.
    std::string embyPageArrangement(const EmbyPage& page) const;
    // What the list shown has out now, or else what an information page
    // dropped.
    EmbyListOut embyListOut() const;
    // Asks again for what an information page dropped, once the list is
    // the face shown again: the next page of a list still filling, the
    // first page that had not come (with the place it was to land at), a
    // refresh by the usual schedule. Called where an information page
    // closes without another page being asked for, and where the list
    // comes back into view; nothing calls it every frame.
    void embyResumeList();
    // The list of the page on top, taken out of the browser to be kept
    // with that page while another is opened from it; none while its
    // first page has not come.
    std::shared_ptr<EmbyKeptList> embyKeepList();
    // Lets go of the kept lists of the deepest pages once the pages hold
    // more than kEmbyKeptItems between them.
    void embyCapKeptLists();
    // Shows the kept list of the page now on top as it was left, at the
    // place it was left at, asking nothing; false where there is none or
    // it no longer answers the page -- another account, another
    // arrangement -- and the page is to be asked for.
    bool embyRestoreKeptList();
    // A favorite or a played mark changed on `itemId`: the kept lists that
    // show only the marked, and hold it, are let go.
    void embyDropNarrowedKeptLists(const std::string& itemId, bool EmbyKeptList::* narrows);
    // This client has just changed something on the server that lists may
    // show: the list shown and every list kept for Back are out of date
    // until the server's answer to a question asked after it has come.
    void embyListsChanged();
    bool embyListOutOfDate(std::uint64_t upTo) const { return upTo < embyServerChanges_; }
    // The titles of the list shown, asked again by id, a batch at a time,
    // where asking the list again would not keep its order: one in the
    // server's random order or a search that Back showed, and a search
    // after a title was marked played. Their marks, how far, how often and
    // when last they were watched and a series' count take what the server
    // holds now, the list staying in its order. Asked again for another
    // page, it stops.
    void embyAskHeldTitles();
    void embyAskNextHeldTitles();
    void embyHeldTitlesArrived(std::uint64_t serial, const EmbyClient::Response& response);
    // Where the Emby list's place is kept now: the sheet's scroll while the
    // sheet shows the list, else what puts it back -- an information page
    // over it, a chooser of a pane to replace, its own slot.
    float& embyListPlace();
    // The Search page and its box (AppEmbySearch.cpp). Search opens the
    // page, or on it selects what was typed, and puts the typing there.
    void embyOpenSearch();
    // The box is on the sheet, and is being typed into.
    bool embySearchShown() const;
    bool embySearchTyping() const;
    void embyClearSearch();
    PanelRow embySearchRow() const;
    // Under the box of a Search page opened in a folder: that folder or
    // every library, part 0 or 1, searched again at once.
    PanelRow embySearchScopeRow() const;
    void embyChooseSearchScope(int part);
    void embySearchEdited();
    // What the box holds becomes the page's term and is searched for,
    // unless it already is; empty, the results go.
    void embySearchCommit();
    // The typing has paused long enough.
    void embySearchWhenDue(unsigned long long now);
    // The text boxes (AppTextFields.cpp). One at most has the typing
    // (typingField_), and keeps it while it is on the sheet: the keys but
    // F5 and F6, the characters and an input method's composition are its,
    // none of them a player shortcut.
    TextFieldState* fieldState(TextFieldId id);
    const TextFieldState* fieldState(TextFieldId id) const;
    bool fieldShown(TextFieldId id) const;
    // The box typed into while it is on the sheet, None otherwise.
    TextFieldId fieldTyping() const;
    static TextFieldId fieldOfRow(const PanelRow& row);
    // The box a hit falls on, its clear button included.
    TextFieldId fieldAt(const PanelHit& hit) const;
    void focusField(TextFieldId id, bool selectAll);
    // A press on the box at `x` (client pixels): the caret goes there.
    void focusFieldAt(TextFieldId id, float x);
    // Typing leaves the box: a search typed and not yet run runs.
    void blurField();
    // The typing's look on a box's row: its focus, composition and caret.
    void fieldDecorate(PanelRow& row, TextFieldId id) const;
    void fieldKey(WPARAM key, bool ctrl, bool shift);
    // What the keys and a box's right-click menu both do to a box
    // (textFieldApplyEdit): cut, copy and delete act on its selection --
    // never a password's to copy, nothing of it leaves the box -- and paste
    // goes in place of it, when there is text to paste. True when the text
    // changed.
    bool fieldApply(TextFieldId id, TextFieldEdit edit);
    // A right-click on a box: its menu of those, as Windows' edit box has.
    // The box takes or keeps the typing, its selection as it was.
    void showFieldMenu(TextFieldId id, POINT local);
    // Windows' clipboard: its text and text put on it, opened for `owner`
    // (the player's window by default).
    std::wstring fieldClipboard(HWND owner = nullptr) const;
    void fieldSetClipboard(const std::wstring& text, HWND owner = nullptr);
    void fieldCharacter(wchar_t character);
    void fieldEdited(TextFieldId id);
    void fieldCancelComposition();
    // The input method asked to finish its composition into the box, as
    // Enter would: a right-click keeps what was typed (showFieldMenu).
    void fieldCompleteComposition();
    const PanelRowGeometry* fieldGeometry(TextFieldId id, const PanelRow** row = nullptr) const;
    // The drawn caret's line in client pixels, measured as it is drawn.
    std::optional<OverlayRect> fieldCaretBox();
    // Tells the input method where the caret is, for its candidate list.
    void fieldPlaceIme();
    // The input method on while the search box or the sign-in's server or
    // user box has the typing, off with none or the password.
    void fieldSyncIme();
    void fieldImeStart();
    void fieldImeComposition(LPARAM flags);
    void fieldImeEnd();
    void fieldLostKeyboard();
    // From embyTick: a box gone from the sheet loses the typing, and a
    // search typed and paused long enough runs.
    void fieldsWhenDue(unsigned long long now);
    void embyPlayItem(const emby::Item& item, std::size_t pane, bool fromBeginning = false, bool add = false,
                      bool selectTarget = true);
    // `listed` is the param of the list's row or tile it was chosen on.
    void embyRequestPlay(const emby::Item& item, const emby::PlaybackQueue& queue,
                         bool add = false, bool fromBeginning = false, std::optional<int> listed = std::nullopt,
                         bool destinationChosen = false);
    void embyChooseDestination(const emby::Item& item, const emby::PlaybackQueue& queue, bool fromBeginning);
    struct EmbyProgress {
        float fraction{};
        std::wstring left;
        bool live{};
        double duration{};
    };
    EmbyProgress embyProgress(const emby::Item& item, const ListRowMarks& marks) const;
    void embyAddItem(int param);
    std::size_t embyPlaybackTarget() const;
    void embySelectTarget(std::size_t pane);
    std::wstring embyTargetLabel() const;
    int embyPlayingPane(const std::string& itemId) const;
    bool embyPaneAccountMatches(std::size_t pane) const;
    void embyConfirmReplacement(std::size_t pane);
    void embyCancelReplacement();
    std::vector<PanelRow> buildEmbyReplacementRows(float clientWidth) const;
    void embyBeginResolve(std::size_t pane);
    // The item a pane is to play, as the server has it now.
    void embyItemArrived(std::uint64_t serial, const EmbyClient::Response& response);
    void embyResolveFailed(std::size_t pane, const std::wstring& reason);
    void embyStartResolved(std::size_t pane, const emby::Item& item, const emby::PlaybackInfo& info);
    void embyStartPhoto(std::size_t pane, const emby::Item& item);
    // Previous or Next on an Emby pane: through the list it plays from,
    // else the server's neighbour. `atEnd`: the video's end asks, not a
    // key.
    void embyOpenAdjacent(std::size_t pane, int step, bool selectTarget = true, bool atEnd = false);
    emby::TrackChoice embyTracksToReport(std::size_t pane) const;
    // The pane's choices numbered as `after`, a newer list of its video's
    // streams than `before`, has them; a subtitle it has no more is no
    // longer chosen.
    void embyRenumberChoices(std::size_t pane, const std::vector<emby::MediaStream>& before,
                             const std::vector<emby::MediaStream>& after);
    std::optional<emby::Report> embyReportForPane(std::size_t pane) const;
    void embyReport(std::size_t pane, const char* kind, const std::string& eventName = {});
    // At exit: drops what is queued on emby_ and not yet sent, then queues
    // every pane's Stopped report, so the drain that follows waits only for
    // the request already out and the reports.
    void embyReportStoppedAtExit();
    // Each pane's origin, from which deckTimeline and the repeat rule follow.
    PaneOrigins paneOrigins() const;
    // True while any F6 or Emby pane gives every pane its own timeline.
    bool perPaneTimelines() const;
    void detachPaneSeekBarrier(std::size_t pane);
    void finishEmbyPanes();
    void embyFinishPane(std::size_t pane);
    // Whether a pane whose end asked the server for its next item still
    // goes on to it now that the server answers (embyOpenAdjacent): still
    // held at that end, and still where embyFinishPane would advance it,
    // with the order and the sets as they are now.
    bool embyEndStillAdvances(std::size_t pane) const;
    void finishLocalPanes();
    void localFinishPane(std::size_t pane);
    // Linked, the F6 and Emby videos repeat together: each that repeats waits
    // at its end, and once none plays they start over, each at its offset.
    void finishLinkedBrowserSet();
    bool repeatsWithLinkedVideos(std::size_t pane) const;
    void embyTick();
    void embyClearPane(std::size_t pane);
    // A reply finds its pane by the serial it was queued with: a swap may
    // have moved the pane, a new session or a sign-out retired it.
    std::optional<std::size_t> embyPaneWithSerial(std::uint64_t serial) const;
    // Ends every pane's server session before the account changes.
    void embyDetachPlayback();
    // A source not yet ready, or an Emby item still being resolved.
    bool paneOpening(std::size_t pane) const;
    // Everything a pane holds about its media besides the decoder. The same
    // video opened again (sameMedia) keeps what the viewer chose for it: the
    // subtitle, the files loaded by hand, both timings and the audio track;
    // and its serial, so it is still the video a menu or a dialog was
    // opened on.
    void resetPaneMediaState(std::size_t pane, bool sameMedia = false);
    void releasePanelPress(POINT local);
    // What a pressed button says. A row of buttons can keep its id and its
    // item while the actions it offers change under the pointer after a
    // reply, so the caption is what a press on one names. Empty for every
    // other hit.
    static std::wstring panelPressCaption(const PanelRow& row, PanelHitKind kind, int part);
    // Subtitles (AppSubtitles.cpp). A pane's subtitles come from one of
    // three places: a text stream the Emby server hands over, a file -- one
    // found beside a local video or loaded by hand -- or a text stream
    // inside the container, read as the video is. An Emby item's streams
    // inside its file are read so too, from the file as the server sends
    // it; only those beside it, and one the video turns out not to carry,
    // are asked of the server.
    enum class SubtitleKind { None, EmbyStream, File, Embedded };
    struct SubtitleSelection {
        SubtitleKind kind{SubtitleKind::None};
        int stream{-1};              // the server's stream index, or the container's
        std::filesystem::path file;
        friend bool operator==(const SubtitleSelection&, const SubtitleSelection&) = default;
    };
    // One entry of the Subtitles menu.
    struct SubtitleOption {
        SubtitleSelection what;
        std::wstring label;
        SubtitleCandidate candidate;
        // A stream that cannot be shown is listed so the menu can say it is
        // there: one of pictures that is not inside the file, or that the
        // source has no decoder for.
        bool usable{true};
        // A stream of pictures: the player chooses one by itself only
        // where there is no text to show.
        bool pictures{};
        // A file that could not be read when it was last tried: still on
        // the menu, but neither the player nor Alt+L picks it.
        bool unreadable{};
    };
    struct SidecarScan {
        std::vector<std::filesystem::path> files;
        // The file among them that suits the wanted languages best, read
        // and parsed; -1 and nothing when there is none.
        int chosen{-1};
        std::shared_ptr<const SubtitleTrack> track;
        // The better ranked files read on the way, and why each was passed
        // over.
        std::vector<std::pair<std::filesystem::path, SubtitleRead>> failed;
    };
    static SidecarScan scanSidecars(const std::wstring& path, const std::vector<std::string>& wanted);
    void applySidecarScan(std::size_t pane, std::uint64_t serial, SidecarScan scan);
    // The files beside a local video, read off this thread. New media is
    // given a new serial for the scan to come back by; the same video
    // opened again (sameMedia) keeps its own.
    void loadSidecarSubtitles(std::size_t pane, const std::wstring& path, bool sameMedia = false);
    // A scan or a read that comes back finds its pane by the serial it left
    // with: a swap may have moved the pane, new media retired the serial.
    std::optional<std::size_t> subtitlePaneWithSerial(std::uint64_t serial) const;
    // The video a pane has, to find it again by: its serial, 0 for none, the
    // pane, and the path it plays from.
    struct PaneVideo {
        std::uint64_t serial{};
        std::size_t pane{};
        std::wstring path;
    };
    PaneVideo paneVideo(std::size_t pane) const;
    // The pane that has it now; none once it closed or another took its
    // place. Opened again where it was -- a list of one that loops, a set
    // that repeats -- it is the same video under a new serial; and it is
    // still there while its server is asked for it again and the pane has no
    // source.
    std::optional<std::size_t> paneOfVideo(const PaneVideo& video) const;
    // What reading a file of the pane's video found when it could not be
    // shown (Lines when it was not tried or could be), and the record of a
    // read: a file that reads now forgets its failure.
    SubtitleRead subtitleFileState(std::size_t pane, const std::filesystem::path& file) const;
    void noteSubtitleRead(std::size_t pane, const std::filesystem::path& file, SubtitleRead read);
    // Fetches an Emby stream's lines: in its own format when that is ASS,
    // otherwise -- and again with `converted` when that fails -- as SRT.
    void embyLoadSubtitle(std::size_t pane, int streamIndex, bool converted = false);
    // The pane still showing that stream of the item the serial names, or
    // nothing when the item, the stream or the choice changed meanwhile.
    std::optional<std::size_t> embySubtitleWanted(std::uint64_t serial, int streamIndex) const;
    // A stream's reply: a 401 and a failure are answered here, a body is
    // read off the window thread and comes back to embySubtitleRead.
    void embySubtitleArrived(std::uint64_t serial, int streamIndex, bool ass, EmbyClient::Response& response);
    // What a reply came to, on the window thread: the track, a notice, or
    // for an ASS request that gave nothing the same stream as SRT.
    // `answered` is false where the server was not reached.
    void embySubtitleRead(std::size_t pane, int streamIndex, bool ass, SubtitleReadResult read,
                          const std::string& error, bool answered = true);
    std::vector<SubtitleOption> subtitleOptions(std::size_t pane) const;
    // An Emby item's text stream inside its file, which the source reads:
    // as the server lists it until the source is open, then as the source
    // found it.
    bool embyStreamReadWithVideo(std::size_t pane, const emby::MediaStream& stream) const;
    // Shows the option chosen, or none. `byViewer` marks a choice made at
    // the menu or the keyboard, which nothing found later may replace; a
    // subtitle the viewer chooses also turns hidden lines back on.
    void selectSubtitle(std::size_t pane, const SubtitleSelection& selection, bool byViewer);
    // What the player picks when the viewer has not: on an Emby item the
    // stream the server names (`serverDefault`), or the one that suits the
    // wanted languages best; on a local video a file before a stream.
    void autoChooseSubtitle(std::size_t pane, int serverDefault = -1);
    // That pick's place in `options`, whatever the viewer has chosen; -1
    // when nothing on offer can be shown.
    int preferredSubtitle(std::size_t pane, const std::vector<SubtitleOption>& options, int serverDefault) const;
    // A local video's embedded stream, chosen as it opened, becomes what is
    // shown once the source is ready -- unless a file beside it already is.
    // An Emby item's stream taken to be inside the file and not found there
    // is asked of the server instead.
    void adoptEmbeddedSubtitles();
    // Reads and parses a subtitle file off the window thread, then shows
    // it if the pane still asks for it.
    void loadSubtitleFile(std::size_t pane, const std::filesystem::path& file);
    // Adds a file to the pane's subtitles and shows it: the dialog, a drop.
    void addSubtitleFile(std::size_t pane, const std::filesystem::path& file);
    void loadSubtitleDialog(std::size_t pane);
    static bool isSubtitleFile(const std::wstring& path);
    // The pane a subtitle key acts on: the one keyboard commands go to,
    // else the only video, else the first with subtitles on offer; -1.
    // While the subtitle browser is up it is the one that lists: the
    // pointer crosses other videos on its way to the sheet, and lies over
    // whichever is beneath it.
    int subtitlePane() const;
    std::wstring subtitleLabel(std::size_t pane) const;
    // What an entry stands for, for the settings window's list, which may be
    // open while a file is found; and the one a line of it named chosen, as
    // from the Subtitles menu, if it is still listed.
    static std::wstring subtitleOptionKey(const SubtitleSelection& what);
    void chooseSubtitleOption(std::size_t pane, const std::wstring& key);
    // One pane's lines shown or hidden, its choice kept.
    void toggleSubtitlesShown(std::size_t pane);
    std::wstring subtitleNoticeName(std::size_t pane) const;
    // A video's subtitle switch: the button on its strip, the bar's with one
    // video, its row in the sheet, and Alt+H for `subtitlePane()`. On, it
    // hides that video's lines and keeps its choice; off, it shows them,
    // choosing for it when it has nothing chosen. Other videos keep theirs.
    void toggleSubtitles(int pane);
    // Whether a video's switch is on: its lines shown and one chosen.
    bool subtitlesSwitchedOn(int pane) const;
    // F5 > Subtitles > Show after skipping back: `from` is where each video
    // stood before the step. Nothing is switched, chosen, saved or reported.
    void skipBack(double seconds);
    PaneArray<double> currentSourceTimes() const;
    void showSubtitlesSkippedBack(const PaneArray<double>& from);
    // The one it draws for a video with none chosen; none where it has none.
    SubtitleSelection subtitleToBorrow(std::size_t pane);
    void endSkipBackSubtitles();
    // The subtitle chosen, or while none is, the one a step back borrowed;
    // and whether a video's lines are drawn, switched on or not.
    const SubtitleSelection& drawnSubtitle(std::size_t pane) const;
    bool subtitlesDrawn(std::size_t pane) const;
    void loadSubtitle(std::size_t pane, const SubtitleSelection& selection);
    void cycleSubtitle(std::size_t pane);
    // Positive shows the lines later. PotPlayer's `,` `.` and `/`.
    void nudgeSubtitleDelay(std::size_t pane, double seconds);
    void resetSubtitleDelay(std::size_t pane);
    // Shows the lines so much later, or earlier, that the one its subtitle
    // starts at `start` has just started at `now` of the video. Whether it
    // could: no further than the keys go.
    bool lineUpSubtitle(std::size_t pane, double start, double now);
    // The subtitle browser (AppSubtitleBrowser.cpp, SubtitleList.hpp), as
    // PotPlayer's Alt+E: a face of the sheet with every line of the subtitle
    // the selected video shows, the ones on screen marked and the list
    // following them. A click on a line plays from it; its right-click menu
    // lines the subtitle up with it. No file is ever written.
    void toggleSubtitleBrowser();
    // On the pane's subtitle, which it selects; -1 for `subtitlePane()`.
    void showSubtitleBrowser(int pane = -1);
    // The face is the sheet's, open or on its way out; and open.
    bool subtitleBrowserFace() const;
    bool subtitleBrowserShown() const;
    // The video it lists: the selected one, which a click on another
    // changes; -1 without any.
    int subtitleBrowserPane() const;
    // Every frame before the rows are built: the list as the subtitle is
    // now, and the time in it.
    void refreshSubtitleBrowser();
    // A list the viewer has scrolled keeps the line it stands at.
    void noteSubtitlePlace();
    bool returnToSubtitlePlace();
    bool subtitleLinesInTwo(float sheetWidth) const;
    std::vector<PanelRow> buildSubtitleBrowserRows(float sheetWidth, std::vector<PanelListRun>* runs) const;
    void fillSubtitleLineRow(PanelRow& row) const;
    // Run with the sheet laid out: the list to the line being said, until
    // the viewer scrolls it by hand.
    void applySubtitleFollow();
    void endSubtitleFollow();
    // The viewer sent `pane` somewhere, or every video (-1): the list of one
    // that went follows again.
    void resumeSubtitleFollow(int pane = -1);
    void activateSubtitleLine(int line);
    void alignSubtitleLine(int line);
    void subtitleListAction(int part);
    void showSubtitleLineMenu(POINT local);
    void setSubtitleSize(float size);
    void setSubtitlePosition(float position);
    void setSubtitleLanguage(int language);
    // The languages wanted, most wanted first, and Windows' own list.
    std::vector<std::string> subtitleWanted() const;
    std::vector<std::string> systemLanguages() const;
    // The most wanted language as DirectWrite names it, for the font that
    // draws Chinese, Japanese or Korean lines; empty for any other.
    std::wstring subtitleLocale() const;
    // How a local file is opened: its text subtitle streams read alongside
    // the video, the one that suits the wanted languages shown.
    SourceOptions localSourceOptions() const;
    // How a subtitle with no look of its own is drawn: the face of the most
    // wanted language, and the box when the viewer asked for one.
    PlainSubtitleStyle plainSubtitleStyle() const;
    // Brings what the pane shows into its libass: the script of a file or a
    // server's stream, or the header and the events read so far of a stream
    // inside the file, and the fonts the video brought. False when libass
    // cannot draw them -- not set up, no event it could read, a stream not
    // yet open -- and the plain lines are drawn instead.
    bool syncAssSubtitles(std::size_t pane);
    // The pane's subtitles at `seconds` of its video as libass draws them
    // against its picture, and the window position of libass's frame. Sets
    // `drawn` when libass is what shows them; the picture is null when
    // nothing is on screen.
    std::shared_ptr<const SubtitleBitmap> renderAssSubtitles(std::size_t pane, double seconds, bool& drawn,
                                                             POINT& origin);
    // The pane's subtitle at `seconds` of its video when the stream shown is
    // one of pictures: its canvas laid over the pane's picture, in window
    // positions and cut to the pane. Null when none is up. None of the
    // subtitle settings' font, size or position applies to it.
    std::shared_ptr<const SubtitleBitmap> renderPictureSubtitles(std::size_t pane, double seconds);
    // The Subtitles submenu, shared by the pane menu and the bar's button.
    void appendSubtitleMenu(PanelMenu& menu, std::size_t pane) const;
    void showSubtitleMenu(int pane, WindowMenuAnchor anchor);
    // The pane menu's audio tracks; returns how many it lists.
    std::size_t appendAudioTrackMenu(PanelMenu& menu, std::size_t pane);
    // The pane a menu's command acts on: the one playing the video the menu
    // was built for (`menuSerial`), wherever a swap moved it, or nothing --
    // said -- when that video has gone. A command for a pane no menu
    // recorded acts on the pane as it is.
    std::optional<std::size_t> menuCommandPane(int menuPane, std::uint64_t menuSerial, int pane);
    // The arrangement and seek-bar states, changed from the sheet, the
    // popup menu and the bar's arrangement button alike.
    void appendLayoutMenu(PanelMenu& menu) const;
    void appendSeekModeMenu(PanelMenu& menu) const;
    // The pane menu's Emby favorite line, for a pane playing an Emby item.
    void appendEmbyFavoriteMenu(PanelMenu& menu, std::size_t pane) const;
    // The bar's arrangement button: the Arrangement submenu on its own.
    void showLayoutMenu();
    void chooseLayout(LayoutMode mode);
    void chooseSeekMode(SeekMode mode);
    // `byViewer`: picked for this video, not found by the sound's language;
    // an Emby video's reports name it.
    void selectAudioTrack(std::size_t pane, int streamIndex, bool byViewer = true);
    void retireSource(std::size_t pane);
    // No source hands its sound to the output any more.
    void silenceAllSources();
    // The deck between one set of sources and the next: every source
    // silenced, the sound the output still held dropped, each source
    // retired, and nothing left of a new source's place still to settle.
    void retireAllSources();
    void startSourceStream(std::size_t pane, const std::wstring& url, const SourceOptions& options,
                          int audioStream, double position, bool playing);
    LRESULT handleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handleVideoMessage(UINT message, WPARAM wParam, LPARAM lParam);
    bool initializeWindow(HINSTANCE instance, int showCommand);
    void loadFiles(const std::vector<std::wstring>& files);
    void addFiles(const std::vector<std::wstring>& files, int targetPane = -1);
    void openSource(std::size_t pane, const std::wstring& path, bool resetAdjustment = true);
    void openFilesDialog();
    void openFileForPane(std::size_t pane);
    int commandPane() const;
    void openAdjacentFile(int step, int pane = -1);
    // The media files beside `path` in the order the list is sorted by, and
    // where `path` is among them (-1 when it is not). False when that folder
    // has not been read yet: it is never read here, on the window thread.
    bool siblingFiles(const std::wstring& path, std::vector<std::wstring>& files, int& position) const;
    // The list a pane's video plays from, as the steps walk it, and where
    // the video is in it (-1 when it is not): its Emby page, its F6 queue,
    // the F6 list where that covers it, else its folder once read. False
    // where it has none, or its folder is not read yet.
    bool playlistPlace(std::size_t pane, int& position, std::size_t& count) const;
    // Reads the folder of a video opened by hand off this thread, unless the
    // F6 list is that folder's or a read of it is already on its way.
    void requestSiblingFolder(const std::wstring& path);
    void applySiblingFolder(std::uint64_t serial, const std::wstring& directory, std::vector<LocalEntry> entries);
    // A step or an end that found its folder unread waits for it, and is
    // done when it arrives if the pane still holds the same video.
    void waitForSiblingFolder(std::size_t pane, int step, bool atEnd);
    void runPendingFolderStep();
    void stepToSiblingFile(std::size_t pane, const std::vector<std::wstring>& files, int position, int step);
    void advanceToSiblingFile(std::size_t pane, const std::vector<std::wstring>& files, int position);
    // The one loaded pane, or -1 when there are none or several.
    int singleLoadedPane() const;
    bool severalPanesLoaded() const;
    // The seek mode in force. One video has nothing to be independent of:
    // it is the timeline, so it follows the master clock whatever the saved
    // choice, which is kept for when there are several again. Without this
    // a repeating video wrapped under a clock that ran on, and the only bar
    // a single video has stayed at its end.
    SeekMode activeSeekMode() const;
    // Browser panes keep independent timelines and end rules. This separate
    // choice links only user-initiated seek bars and arrow-key seeks.
    bool linkedBrowserSeekBars() const;
    // Several browser-managed panes have no meaningful aggregate clock until
    // the viewer opts into linked seek bars.
    bool bottomTimelineVisible() const;
    int linkedBrowserReferencePane() const;
    bool anyPaneLoaded() const;
    // At the end of the only video: what the playback order says. False
    // when several videos are loaded and the set's own rule applies.
    bool finishSingleVideo();
    // The master clock at the deck's end: finishSingleVideo, the deck's
    // repeat, or a pause; nothing for per-pane decks or a held only video.
    void finishMasterTimeline(bool sourceOpening, bool hasRepeatingSource);
    // The only video of a shared deck when it is paused on its own (its
    // pane's pause, the clock running on), else -1. Its bar is its own
    // rail and the arrow keys move its held picture.
    int heldOnlyPane() const;
    void advanceAtEnd(std::size_t pane);
    // A file that has just replaced the only video starts from its own
    // beginning, playing or paused as the deck was, rather than at the time
    // the replaced one had reached.
    void restartReplacedOnlyVideo(bool resume);
    void pausePlaybackAtEnd();
    void setPlayOrder(PlayOrder order);
    // "Loop the list": a list's last video leads to its first and its first
    // back to its last, at a video's end and for Previous / Next.
    void setLoopList(bool loop);
    void toggleMasterLoop();
    // `pointerPane` is the pane under the drop whatever is loaded in it: a
    // subtitle file goes to that video rather than to an empty slot.
    void onDrop(HDROP drop, int targetPane = -1, int pointerPane = -1);
    void togglePlayback();
    void stopPlayback();
    void seekRelative(double delta);
    void seekAbsolute(double position, SeekStyle style = SeekStyle::Synchronized,
                      bool keepEmbyPhotos = false);
    // Whether it sought: refused, it says why and moves nothing.
    bool alignBrowserPanesToTime(double target, bool announce = true);
    void toggleAudioPane(std::size_t pane);
    void setAudioMask(unsigned mask);
    void refreshAudioControls();
    bool audioPaneEnabled(std::size_t pane) const;
    bool shouldOutputAudio(std::size_t pane, double timeline, bool playing) const;
    bool playbackIntended() const;
    // Each tick: tells Windows what the deck now needs kept awake, when
    // that has changed. `release` gives it up whatever plays, at exit.
    void updateKeepAwake(bool release = false);
    void adjustVolumeFromWheel(short wheelDelta);
    // The master volume by 5 percent a step, up for positive steps.
    void stepVolume(int steps);
    void selectNextUnfinishedAudio(double timelinePosition);
    // The sound's own settings (AppAudio.cpp): the output it plays on and
    // what happens as outputs come and go, how loud it may go, its timing,
    // speed, language and effects; the menus, keys and Audio tab rows that
    // change them.
    void startAudioOutput();
    // Each tick: outputs that came, went or became the default, and an
    // engine that stopped, are answered by opening the output again.
    void serviceAudioOutput();
    void refreshAudioOutputs();
    bool audioOutputListed(const std::wstring& id) const;
    std::wstring audioOutputName(const std::wstring& id) const;
    // The chosen output while it is connected, otherwise Windows' default.
    std::wstring wantedAudioOutput() const;
    void logAudioOutput(const char* what);
    bool reopenAudioOutput(const char* reason);
    // The pane's sound sought again where its picture is, as after a change
    // of track, output or delay; every pane's, or the barrier rebuilt.
    void reaimPaneAudio(std::size_t pane);
    void reaimAllAudio();
    // Empty for Windows' default.
    void chooseAudioOutput(const std::wstring& id);
    void cycleAudioOutput();
    void setAudioDeviceChannels(bool deviceChannels);
    // The master volume, up to what the Audio tab lets it reach.
    float maxMasterVolume() const;
    void setMasterVolume(float volume);
    void setMaxMasterVolume(int percent);
    // The seconds a pane's sound is late, every video's delay and its own.
    double paneAudioDelay(std::size_t pane) const;
    // A source about to open takes the voices' layout, its delay and tempo.
    void prepareSourceAudio(VideoSource& source, std::size_t pane) const;
    // The decoder stretches a pane's sound to its speed while pitch is kept.
    void syncPaneAudioTempo(std::size_t pane);
    void applyPaneAudioDelay(std::size_t pane);
    void nudgePaneAudioDelay(std::size_t pane, double seconds);
    void resetPaneAudioDelay(std::size_t pane);
    // 0 puts every video's delay back to none.
    void nudgeAllAudioDelay(int milliseconds);
    void setPitchCorrection(bool on);
    // F5 > Audio's "Sound follows Solo". Turned on beside a video already
    // alone, that video takes the sound at once; turned off, the sound
    // stays where it is and nothing is put back later.
    void setSoloAudio(bool on);
    // The pane the audio keys act on, -1 for none.
    int audioKeyPane() const;
    int paneAudioTrack(std::size_t pane) const;
    void cycleAudioTrack(std::size_t pane);
    void setAudioLanguage(AudioLanguage language);
    void applyAudioEffects();
    void changeAudioEffects(const AudioEffectSettings& effects, const std::wstring& notice);
    void toggleEqualizer();
    void chooseEqualizerPreset(std::size_t preset);
    // A band by its index, or the preamp at -1, in dB.
    void setEqualizerGain(int band, float db);
    void toggleNormalizer();
    void setNightMode(int strength);
    void setStereoMode(AudioStereoMode mode);
    void toggleStereoMode(AudioStereoMode mode);
    void toggleVoiceEmphasis();
    void toggleCrossfeed();
    void setStereoWidening(int strength);
    void appendAudioMenu(PanelMenu& menu) const;
    void appendPaneAudioSyncMenu(PanelMenu& menu, std::size_t pane) const;
    // False for a command or a key that is not the sound's.
    bool handleAudioCommand(unsigned command, int pane);
    bool handleAudioKey(KeyAction action);
    // The Audio tab's rows: the volume, the card of `video` (by its place on
    // the screen, as settingsVideo_) under Videos, Output, Sound and
    // Equalizer.
    void appendAudioSettingsRows(std::vector<PanelRow>& rows, int video) const;
    // The picture's way to the screen (AppVideo.cpp): PotPlayer's video
    // output settings -- the renderer and the graphics card it runs on, the
    // display fullscreen goes to, the output's depth, deinterlacing, the
    // scaler, the colour controls and the levels -- and the Video tab and
    // keys that change them.
    // Before the window exists: the renderer is then built as the settings
    // say, not built and at once built again.
    void primeVideoOutput();
    // Hands the settings to the renderer, and builds it again as for a lost
    // device when they want another renderer or card.
    void applyVideoOutput();
    void refreshVideoDevices();
    // After a display change: a chosen card that was not connected when the
    // device was built is used once it is back.
    void reclaimVideoAdapter();
    // Whether the Decoder's choice is what a video opens with: not with WARP
    // chosen or the device built on it, which has no hardware decoder; the
    // Decoder row is greyed while it is not. The decoder a video opens with:
    // decodeMode_ where the choice applies, else software.
    bool decoderChoiceApplies() const;
    DecodeMode sourceDecodeMode() const;
    // After a build: a notice when it ended on WARP though WARP was not
    // chosen, as no card made a device.
    void noticeWarpFallback();
    // After WM_CREATE's build or a rebuild: that notice once the start has
    // opened what it was given and no other notice is up (expireNotice), so
    // that the launch's or the rebuild's notices and it do not hide one
    // another.
    void noticeWarpFallbackWhenClear();
    void chooseVideoRenderer(VideoRenderer renderer);
    // -1 for the card D3D11 picks, else a place in videoAdapters_.
    void chooseVideoAdapter(int index);
    // -1 for the window's own display, else a place in videoDisplays_.
    void chooseFullscreenDisplay(int index);
    void setVideoTenBit(bool tenBit);
    void setVideoDeinterlace(VideoDeinterlace mode);
    void setVideoScaling(VideoScaling scaling);
    void setVideoLimitedRange(bool limited);
    // A control set to a value, held to its range; a notice only when asked.
    void setVideoColor(VideoColorControl control, int value, bool notice = false);
    void stepVideoColor(VideoColorControl control, int steps);
    void resetVideoColor();
    bool handleVideoKey(KeyAction action);
    // NVIDIA's files for frame generation and AI denoise (VfxRuntime). Looks
    // where they are and hands the folder to the renderer: beside
    // QuadDeck.exe first, where 2.0.0 had them put by hand, then where the
    // download leaves them.
    void useNvidiaRuntime();
    // F5 > Picture's button: starts the download, or stops the one running.
    void downloadNvidiaRuntime();
    void nvidiaRuntimeArrived(const vfxruntime::Result& result);
    // Its row while the files are missing or on their way, a line once the
    // download has put them there, nothing without an NVIDIA card.
    void appendNvidiaRuntimeRow(std::vector<PanelRow>& rows) const;
    // The picture menu's Video line, and its commands.
    void appendVideoMenu(PanelMenu& menu) const;
    bool handleVideoCommand(unsigned command);
    void videoPanelAction(const PanelRow& row, int part);
    // The monitor fullscreen covers: the chosen display while it is
    // connected, otherwise the one the window is on.
    HMONITOR fullscreenMonitor() const;
    // A fullscreen window put over that monitor again: another was chosen,
    // or its DPI or the desktop changed.
    void placeFullscreen();
    void appendVideoSettingsRows(std::vector<PanelRow>& rows) const;
    void createControls();
    void layoutControls(unsigned width, unsigned height);
    void updateDockAnimation();
    void updateControls();
    void loadShaderDialog();
    bool applyShaderPreset(ShaderPreset preset);
    void restoreShader();
    void changeDecodeMode(DecodeMode mode);
    void setPaneOffset(std::size_t pane, double seconds);
    void applyPaneOffset(std::size_t pane, double seconds);
    void moveBrowserPaneOffset(std::size_t pane, double seconds);
    void placeBrowserPane(std::size_t pane, double alignedTime);
    double paneOffsetSeconds(std::size_t pane) const;
    bool anyPaneOffset() const;
    void resetPaneOffset(std::size_t pane);
    void resetAllOffsets();
    void setPaneVolume(std::size_t pane, float volume);
    void nudgePaneVolume(std::size_t pane, float delta);
    void togglePaneMute(std::size_t pane);
    void setSourceAutoRepeat(std::size_t pane, bool enabled);
    void realignPaneAfterMappingChange(
        std::size_t pane, double timeline, double previousMappedTime);
    void seekFromSourceBar(std::size_t pane, double target, SeekStyle style = SeekStyle::Fast);
    bool paneSeekAffectsAll(std::size_t pane, double target) const;
    // The chapters of the video a pane plays, where its server names some
    // worth showing; none for any other pane.
    const std::vector<emby::Chapter>& paneChapters(std::size_t pane) const;
    // Where they begin along a rail of that video's own time, as shares of
    // its length; the first, at the rail's start, is not marked.
    std::vector<float> paneChapterMarks(std::size_t pane, double duration) const;
    // What a rail's block adds for a time of that video: the chapter
    // there, after a dot; empty for none.
    std::wstring paneChapterNote(std::size_t pane, double seconds) const;
    // The pane menu's Chapters: each with its time, the one playing marked.
    // False, and nothing appended, for a pane without chapters.
    bool appendChapterMenu(PanelMenu& menu, std::size_t pane);
    // What a pane's video offers to skip where it plays now -- its opening,
    // its credits or a commercial break, as its server marks them. Nothing
    // for a video not from Emby, one still opening, waiting, or held at its
    // end.
    emby::SkipRange paneSkipRange(std::size_t pane) const;
    emby::SkipOffer paneSkipOffer(std::size_t pane) const { return paneSkipRange(pane).kind; }
    // The Skip button: to where that ends, as a drag of the video's rail;
    // with nothing after it, as the video ending, whatever comes next.
    void activatePaneSkip(std::size_t pane);
    // What the transport bar and title show: the master clock and deck length,
    // the only browser pane's own time, or the linked browser target time and
    // longest source length (zero until a source is ready).
    struct BarTime {
        double position{};
        double duration{};
        int pane{-1};
    };
    BarTime barTime() const;
    // The A-B loop a rail shows while it runs, in the rail's own seconds:
    // the bar's rail the shared time's loop or the one video's own, a
    // video's own rail that video's. `owner` is the pane whose loop it is,
    // -1 for the shared time's. `timeline`: the rail counts the deck's time
    // and the loop is a video's own, in its own (the one video opened as
    // the deck, looped from its menu).
    struct RailLoopTimes {
        bool shown{};
        int owner{-1};
        double a{};
        double end{};
        double duration{};
        bool timeline{};
    };
    RailLoopTimes barLoop(const BarTime& shown) const;
    RailLoopTimes paneRailLoop(std::size_t pane) const;
    // The loop of the rail a point is dragged on, and that point where the
    // drag has it, in the rail's seconds (draggedLoopPoint).
    RailLoopTimes loopDragRail() const;
    double loopDragSeconds(const RailLoopTimes& loop) const;
    // The loop's own seconds for a time on its rail.
    double loopSecondsOnRail(const RailLoopTimes& loop, double railSeconds) const;
    // Which point of a rail's loop is at `x`: 0 for A, 1 for B, -1 for none.
    int barLoopPointAt(float x) const;
    int paneLoopPointAt(std::size_t pane, float x) const;
    // `pane` -1 for the bar's rail. The point keeps its place under the
    // pointer that took it, and a press let go where it was moves nothing.
    void beginLoopPointDrag(int pane, int point, POINT local);
    // A point of the loop `owner` has (-1 the shared time's) put at
    // `seconds` of that loop's own time, and said in a notice.
    void moveLoopPoint(int owner, bool pointB, double seconds);
    // A video's own A or B moved. The video stays on the frame it shows
    // while that is still before the loop's end, and starts over from A
    // once B is behind it; however many times it has gone round.
    void movePaneLoopPoint(std::size_t pane, bool pointB, double seconds);
    void seekBarTimelinePane(std::size_t pane, double target, SeekStyle style = SeekStyle::Fast);
    void seekPaneTo(std::size_t pane, double target, bool forceIndependent = false);
    void toggleControls();
    // A click on a time, the bar's or a strip's: every one shows the time
    // left instead of the length, or the length again.
    void toggleRemainingTime();
    // The time a seek's drag is at, for the block over the rail: in tenths
    // once it has been pulled up and a pixel of the rail is worth less than
    // a second as it is dragged now.
    std::wstring draggedTimeText(double target, double duration, const OverlayRect& rail, float inset) const;
    // The step it is in, for the block, in the place of a chapter's name:
    // "  ·  Fine 1/4", or without the word where it is short of room. Empty
    // at the rail.
    std::wstring fineSeekNote(bool shortened = false) const;
    // The width of what the block over a rail says.
    float railTextWidth(const std::wstring& text);
    // A pane less what the docked sheet covers of it.
    OverlayRect uncoveredCell(std::size_t pane) const;
    // Where the block saying `text` over the picture there, `pictureAspect`
    // its shape and none without one, stands on a pane's strip at `x` of
    // its rail this frame.
    RailBlockLayout layOutRailBlock(std::size_t pane, float x, const std::wstring& text,
                                    std::optional<float> pictureAspect);
    // The picture over a rail for a pane's video at `seconds` of its own,
    // asked of its thumbnailer, made for the video the pane plays now: the
    // newest it has decoded, which may be of where the pointer was a moment
    // ago, or null while none has come. `shown` is false where none will
    // come: previews switched off, no video ready, or one that cannot be
    // decoded.
    std::shared_ptr<const SeekThumbnail> requestSeekPreview(std::size_t pane, double seconds, bool& shown);
    void toggleSourcePause(std::size_t pane);
    void moveClockUnderTimelineVideo(std::size_t pane, double timeline, double rate);
    // The loop over the deck's shared time, with its points. It is the
    // timeline's: gone when the last video is, and when the only one is
    // replaced. Among F6 and Emby videos no time is shared, and there it
    // neither wraps nor is set; the keys set the selected video's own loop.
    void clearMasterLoop();
    bool masterLoopRuns() const;
    void closePane(std::size_t pane);
    void swapPanes(std::size_t first, std::size_t second);
    // Each PaneArray member of App is the video's or the cell's. The video's
    // -- what it is, where it stands, what the viewer chose for it -- goes
    // with it when two panes are swapped, and this visits every one of them.
    // The cell's -- its layout, its fades, its counters, what is made again
    // from the video in it -- stays. A new member is put in one or the other;
    // one in neither is how an offset and a set's path once stayed behind.
    template <typename Visit> void forEachVideoArray(Visit&& visit);
    double mappedSourceTime(std::size_t pane, double timeline) const;
    double currentSourceTime(std::size_t pane) const;
    PaneTiming paneTiming(std::size_t pane) const;
    bool paneRepeatSavedButIdle(std::size_t pane) const;
    PaneTimings paneTimings() const;
    PaneArray<SeekBarrier::PaneStatus> paneStatuses() const;
    long long seekBarrierElapsedMs() const;
    bool paneLogicallyLoaded(std::size_t pane) const;
    PaneArray<bool> activePanes() const;
    // The pane alone in the window (paneShownAlone), and the view a pane is
    // drawn with: aloneView_ for that one, else its own in paneViews_. The
    // menu and the settings window edit the view in use.
    int shownAlonePane() const;
    PaneView& shownView(std::size_t pane);
    const PaneView& shownView(std::size_t pane) const;
    PaneArray<PaneView> shownViews() const;
    PaneArray<float> paneAspectRatios() const;
    void refreshAutoLayoutFocus(const PaneArray<float>& aspects);
    PaneArray<RectF> currentLayoutCells(
        float width, float height, const PaneArray<float>& aspects) const;
    PaneArray<int> panesByPosition() const;
    std::size_t paneForPosition(std::size_t position) const;
    std::size_t positionForPane(std::size_t pane) const;
    void updateHoverControls();
    void updateHoverControls(POINT screenPoint);
    void layoutHoverControls();
    void layoutEmptyHint(unsigned width, unsigned height);
    void updateEmptyHint();
    void layoutPaneTimelineControls(unsigned width, unsigned height);
    void updateAutoHideControls();
    void updateAutoHideControls(POINT cursor);
    void setControlsVisible(bool visible);
    // Show the picture menu for a pane, or pass -1 when no pane is selected.
    void showContextMenu(int pane, WindowMenuAnchor anchor);
    void handleContextCommand(unsigned command, int pane);
    void saveStyleDialog();
    void loadStyleDialog();
    bool saveStyle(const std::wstring& path);
    bool loadStyle(const std::wstring& path);
    SessionState captureSession() const;
    void applySession(const SessionState& state);
    StyleState captureStyle() const;
    bool applyStyle(const StyleState& state);
    std::filesystem::path settingsPath() const;
    AppSettings captureAppSettings() const;
    bool loadAppSettings();
    // The settings file's path and text as saving it would write them;
    // false when they cannot be made. An empty path is nothing to write:
    // the file not read yet, or read-only.
    bool settingsDocument(std::filesystem::path& path, std::wstring& text) const;
    // Writes the settings file before returning, on the calling thread:
    // closing.
    bool saveAppSettings() const;
    void scheduleAppSettingsSave();
    // The timer's save: the text is made here and written on
    // settingsWriter_'s thread, so the window thread, which draws the
    // video, never waits on the disk.
    void flushScheduledAppSettingsSave();
    void tick();
    void renderFrame();
    void recoverLostDevice();
    void reportPerformance();
    void updateAudioDriftCorrection(double timelinePosition);
    void reportAudioStart(std::size_t pane, double audioSeconds, double expected,
                          std::chrono::steady_clock::time_point now);
    void reaimDriftedAudio(std::size_t pane, double audioSeconds, double expected,
                           std::chrono::steady_clock::time_point now);
    void publishPreferredSizes(const PaneArray<float>& aspects);
    void updateTitle();
    // The Alt key of fullscreen, for whichever window it came to, before any
    // sees it (run); not while a key box waits for it or the window asking
    // to delete holds the player.
    bool takeFullscreenAltKey(const MSG& message);
    void toggleFullscreen();
    void beginSynchronizedSeek(double position, bool showKeyframePreview, bool resume);
    // The start of a barrier, the seek's or the resume's: the one before it
    // given up, the clock parked at `position` with its slew reset, the
    // output paused.
    void parkClockForBarrier(double position);
    // Play after Pause from the pictures that are up, when canResumeInPlace
    // says they are the ones for `position`: no video is sought, and the
    // barrier waits only for the sound, started again there. False, with
    // nothing done, when the deck has to be sought into place instead.
    bool resumeInPlace(double position);
    void cancelSeekBarrier();
    bool seekBarrierReady() const;
    void completeSeekBarrier();
    HWND window_{};
    HWND videoWindow_{};
    HINSTANCE instance_{};
    D3DRenderer renderer_;
    AudioOutput audio_;
    // The sound's settings as settings.qconfig keeps them; Windows' outputs
    // as last listed, and the one it plays media on. A change of outputs is
    // answered once they have settled; an output is opened again when the
    // engine stops, and when the wanted one changes.
    AudioSettings audioSettings_;
    AudioDevices audioDevices_;
    std::vector<AudioDeviceInfo> audioOutputs_;
    std::wstring defaultAudioOutput_;
    bool audioStarted_{};
    bool audioDevicesChanged_{};
    std::chrono::steady_clock::time_point audioDevicesChangedAt_{};
    bool audioReopenPending_{};
    std::chrono::steady_clock::time_point audioReopenAt_{};
    // The last reopen failed: said once, not again until one opens.
    bool audioReopenFailed_{};
    // Each pane's own delay, on top of every video's, for the media it
    // plays now: seconds its sound is late, negative early.
    PaneArray<double> audioDelays_{};
    // The audio track the viewer picked for the media it plays now, -1 for
    // none: a source opened again for the same video starts on it.
    PaneArray<int> audioTrackChoices_{-1, -1, -1, -1, -1};
    PlaybackClock clock_;
    PaneArray<std::unique_ptr<VideoSource>> sources_{};
    // Each pane's seek previews (requestSeekPreview), made the first time
    // its rail or the bar's is pointed at while it plays; gone with its
    // video, or every one of them with the switch.
    PaneArray<std::unique_ptr<SeekThumbnailer>> seekThumbnailers_{};
    PaneArray<std::wstring> paths_{};
    PaneArray<double> startDelays_{};
    PaneArray<double> syncAdjustments_{};
    PaneArray<double> playbackRates_{1.0, 1.0, 1.0, 1.0, 1.0};
    PaneArray<bool> sourcePaused_{};
    PaneArray<double> sourcePausedTimes_{};
    PaneArray<bool> sourceAutoRepeat_{};
    PaneArray<bool> sourceLoopEnabled_{};
    PaneArray<double> sourceLoopA_{};
    PaneArray<double> sourceLoopB_{};
    // Last local time for which the video decoder was actually advanced or
    // sought. Audio-only operations must never consume this discontinuity
    // detector or a repeat wrap can leave video parked at EOF.
    PaneArray<double> lastVideoMappedTimes_{-1.0, -1.0, -1.0, -1.0, -1.0};
    // Each pane's frame was past its middle when its source last handed it
    // out (secondFieldDue): of an interlaced one the renderer then shows
    // the second field.
    PaneArray<bool> shownSecondField_{};
    // The view mode and the zoom: each pane's while it shares the window,
    // and one for whichever video is alone in it (shownView).
    PaneArray<PaneView> paneViews_{};
    PaneView aloneView_{};
    bool masterLoopEnabled_{};
    double masterLoopA_{};
    double masterLoopB_{};
    unsigned audioMask_{1};
    // Whether a video shown alone among several becomes the one heard
    // (AppSettings::soloAudio), and what was heard before it did. Not
    // saved: a new deck or session forgets it.
    bool soloAudio_{};
    SoloAudioMemory soloAudioMemory_;
    int soloPane_{-1};
    LayoutMode layoutMode_{LayoutMode::Grid2x2};
    DecodeMode decodeMode_{DecodeMode::Automatic};
    bool nasCacheEnabled_{true};
    VideoEnhancementSettings rtxVideo_;
    // The Video tab's settings as settings.qconfig keeps them, and the
    // graphics cards and displays as last listed.
    VideoOutputSettings videoOutput_;
    std::vector<VideoAdapterInfo> videoAdapters_;
    std::vector<VideoDisplayInfo> videoDisplays_;
    // Emby: the client, the browser's page stack and its current list, and
    // per-pane playback state. Subtitles and audio-track choices belong to
    // any pane, Emby or local.
    EmbyClient emby_;
    // Pictures go through their own client so a page of thumbnails never
    // queues ahead of a click.
    EmbyClient embyImages_;
    // So do subtitle streams: the first time one inside a file is asked
    // for, the server takes up to half a minute to pull it out.
    EmbyClient embySubtitles_;
    // The video sets (AppVideoSets.cpp). The face is the sheet's while this
    // is set and the browser is not; opening the sheet afresh clears it.
    VideoSetList videoSets_;
    // The file was there and could not be read: nothing is written over it.
    bool videoSetsReadOnly_{};
    bool videoSetsOpen_{};
    std::vector<bool> videoSetFolded_;
    float videoSetsScroll_{};
    // The subtitle browser. Its face is the sheet's while this is set and
    // none of those above is; opening the sheet afresh clears it.
    bool subtitleBrowserOpen_{};
    float subtitleBrowserScroll_{};
    struct SubtitleBrowser {
        // The video and its subtitle the list is of.
        std::uint64_t serial{};
        SubtitleSelection selection;
        // What it was made from: a file's or the server's track, or how far
        // a stream inside the video had been read, asked again at `readAt`.
        std::shared_ptr<const SubtitleTrack> track;
        SubtitleCuesMark mark;
        ULONGLONG readAt{};
        SubtitleList list;
        // The time now in the subtitle's own; none while the video shows
        // no picture.
        std::optional<double> at;
        bool follow{true};
        // Not following: the line the list stands at and where in the view,
        // as of `scroll`; `atTop`, at the sheet's very top, over the list.
        struct Held {
            SubtitleListEntry entry;
            PanelListPlace place;
            float scroll{};
            bool atTop{};
        };
        std::optional<Held> held;
        // The subtitle the same video had before it was left with none, as
        // when it is opened again and its subtitle found anew, and where
        // its list stood.
        struct Left {
            SubtitleSelection selection;
            std::optional<Held> held;
            bool follow{true};
        };
        std::optional<Left> left;
        // Where the pointer last moved the list's scrollbar.
        LONG thumbPointer{};
    };
    SubtitleBrowser subtitleBrowser_;
    // The set last played, and what it opened in each pane (empty where it
    // has fewer videos); videoSetPlaying says whether it still plays.
    int videoSetIndex_{-1};
    PaneArray<std::wstring> videoSetPanePaths_{};
    // Each set opened is a run of its own. The run that failed, and why
    // when its skip is still to come; the sets tried since one was asked
    // for, and the way the list goes past those that cannot play.
    std::uint64_t videoSetRun_{};
    std::uint64_t videoSetFailedRun_{};
    std::wstring videoSetFailure_;
    std::vector<bool> videoSetTried_;
    int videoSetDirection_{1};
    // Why a video could not play the last time a set opened it, by its path.
    std::unordered_map<std::wstring, std::wstring> videoSetFailures_;
    // The set whose name is being typed, and the box.
    int videoSetRenaming_{-1};
    TextFieldState videoSetNameField_;
    // What checkVideoSets and playing found of each video, by its path.
    enum class VideoSetState { Checking, Fine, Found, FileMissing, Searching, NotFound, Unreachable };
    struct VideoSetCheck {
        VideoSetState state{VideoSetState::Checking};
        std::wstring detail;
    };
    std::unordered_map<std::wstring, VideoSetCheck> videoSetChecks_;
    std::uint64_t videoSetCheckSerial_{};
    // The videos the last check asked about, the Emby account it asked as
    // and when: the same asked again soon after is not (checkVideoSets).
    std::vector<std::wstring> videoSetCheckAsked_;
    std::uint64_t videoSetCheckAccount_{};
    std::chrono::steady_clock::time_point videoSetCheckedAt_{};
    ThumbnailCache thumbnails_;
    std::set<std::string> embyImagesInFlight_;
    // The server's pictures kept on disk between runs (ImageDiskCache), a
    // folder a server under this one. Empty, nothing is read or kept; run()
    // names the real folder, beside settings.qconfig.
    std::filesystem::path embyImageCacheRoot_;
    ImageDiskCache embyImageCache_;
    // NVIDIA's files (useNvidiaRuntime): the folder they are downloaded to,
    // beside settings.qconfig, and the one beside QuadDeck.exe. Both empty,
    // nothing is looked for or offered.
    std::filesystem::path nvidiaRuntimeRoot_;
    std::filesystem::path nvidiaRuntimeBeside_;
    vfxruntime::Package nvidiaRuntimePackage_{vfxruntime::nvidiaPackage()};
    // Where they were found; empty while they are missing.
    std::filesystem::path nvidiaRuntimeFolder_;
    // Why the last download ended without them, as the row says it.
    std::wstring nvidiaRuntimeError_;
    // The download running, if any: its thread stops when the player is gone.
    struct NvidiaRuntimeJob {
        std::shared_ptr<vfxruntime::Progress> progress;
        ~NvidiaRuntimeJob() { if (progress) progress->cancel = true; }
    };
    NvidiaRuntimeJob nvidiaRuntimeJob_;
    // A picture is looked for on disk before the server is asked: the keys
    // being looked for, and those found not to be there, which go to the
    // server. The disk answers in a frame or two, so its queue is deeper
    // than the server's and apart from it.
    static constexpr std::size_t kEmbyDiskReadQueue = 48;
    std::set<std::string> embyDiskReads_;
    std::unordered_set<std::string> embyNotOnDisk_;
    // What the pictures on disk take, as last counted for F5 > General's
    // row (when the tab may come into view, and after a clear); none before
    // the first count. A count or a clear still out is not asked for again.
    std::optional<ImageDiskCache::Usage> embyImageCacheUsage_;
    bool embyImageCacheMeasuring_{};
    bool embyImageCacheClearing_{};
    // A local file's picture is made by the one shell worker
    // (LocalThumbnailer), so its keys have a queue of their own, apart from
    // the server's pictures: one job running and one waiting. A deeper
    // queue makes nothing sooner, only work gone stale after a scroll, a
    // folder or view change; each free place goes to what shows then.
    static constexpr std::size_t kLocalThumbnailQueue = 2;
    std::set<std::string> localThumbnailsInFlight_;
    EmbyBrowserPrefs embyBrowser_;
    EmbyLibraryPrefs embyLibraries_;
    // "Each folder keeps its own sort and All videos", and the folders'
    // sorts and the folders shown as All videos, kept while it is off too.
    bool ownFolderSorts_{};
    FolderSorts folderSorts_;
    FolderFlats folderFlats_;
    std::set<std::string> embyFavoriteFilters_;
    // F5 > General: whether the toolbars offer "External subs".
    bool externalSubtitleFilter_{};
    std::optional<EmbyDetails> embyDetails_;
    std::uint64_t embyDetailsSerial_{}, embyDetailChildrenSerial_{}, embyAccountSerial_{};
    // The libraries each film and series was seen in, and how many titles
    // that is kept for (as many as are set aside as unknown). The order
    // is the one titles were first remembered in: the first goes when the
    // map is full.
    static constexpr std::size_t kEmbyRememberedLibraries = 20000;
    std::unordered_map<std::string, std::set<std::string>> embyItemLibraries_;
    std::deque<std::string> embyItemLibraryOrder_;
    std::set<std::string> embyLibraryLookups_;
    // Titles whose library a lookup could not prove: not asked again until
    // the account changes or the page is refreshed by hand.
    std::set<std::string> embyLibraryUnknown_;
    // Each item being played and the folders above it as the server named
    // them (its season, series, folders and library); none for an answer
    // that failed, not asked again while a pane plays the item.
    std::unordered_map<std::string, std::vector<std::string>> embyPlayingAncestors_;
    std::set<std::string> embyPlayingAncestorsAsking_;
    bool embyBrowserOpen_{};
    bool fullEmby_{};
    struct FullEmbyReturn {
        bool sheet{}, controls{}, expanded{}, edge{};
        SheetFace face{};
        float scroll{};
        std::uint64_t account{};
        std::vector<EmbyPage> pages;
        std::shared_ptr<EmbyDetails> details;
    };
    FullEmbyReturn fullEmbyReturn_;
    std::vector<EmbyPage> embyPages_;
    // Explicit picture clicks choose a playback destination, never hover or
    // audio selection. Queues live with each EmbyPane and follow its media.
    int embyTargetPane_{0};
    std::optional<EmbyPendingPlay> embyPendingPlay_;
    std::optional<LocalPendingPlay> localPendingPlay_;
    struct ExternalOpenBatch {
        SingleInstance::RequestId id{};
        std::vector<std::wstring> files;
        std::size_t next{};
        bool startup{};
        ULONGLONG arrived{};   // GetTickCount64 when it was queued
        // Beside `files` once a subtitle was moved in to wait for a video:
        // true for each entry moved; entries added later count as false.
        std::vector<bool> deferred;
    };
    // Transport reservations remain held until a whole batch completes or
    // is canceled, bounding both this deque and the pipe's receive queue.
    std::deque<ExternalOpenBatch> externalOpenBatches_;
    SingleInstance* singleInstance_{};
    bool externalOpenReady_{true};
    bool externalFilesProcessing_{};
    // The folder of a subtitle file opened into an empty deck is being read
    // for its video; later launches wait behind it. 0 when none is.
    std::uint64_t externalSubtitleLookup_{};
    // When that folder read began. A launch queued behind it waits at most
    // kExternalSubtitleLookupHoldMs; then the subtitle steps aside for it.
    ULONGLONG externalSubtitleLookupSince_{};
    static constexpr ULONGLONG kExternalSubtitleLookupHoldMs = 10'000;
    std::uint64_t externalSubtitleSerial_{};
    PaneArray<std::optional<LocalPanePlayback>> localPanes_{};
    std::uint64_t localQueueLoadSerial_{};
    BrowserSource browserSource_{BrowserSource::Emby};
    // The explicitly targeted local video's folder: as read and as ordered
    // for the list, the folder they are of, and the scan in flight.
    std::vector<LocalEntry> localEntries_;
    std::vector<LocalEntry> localList_;
    std::wstring localDirectory_;
    std::uint64_t localListSerial_{};
    bool localListLoading_{};
    std::wstring localListError_;
    // The folders in it, in Explorer's order; none for every video under it.
    std::vector<std::wstring> localFolders_;
    // The list shown is of every video under the folder; the one asked for
    // last is (it is the list shown once it arrives); it stopped at
    // kLocalFlatLimit.
    bool localListFlat_{};
    bool localListRequestFlat_{};
    bool localListCapped_{};
    // The video the list last followed to its folder; the viewer may have
    // taken the list elsewhere since.
    std::wstring localFollowedPath_;
    // The folders of videos opened by hand (they have no F6 queue: giving
    // them one would put a linked deck on per-pane timelines) when F6 shows
    // another: read off the window thread when the video opens, kept as
    // read, and ordered as the list is when a step key or the end walks
    // them. Only the folders panes are in are kept.
    struct SiblingFolder {
        std::wstring directory;
        std::vector<LocalEntry> entries;
        std::uint64_t serial{};
        bool listed{};
        bool listing{};
    };
    std::vector<SiblingFolder> siblingFolders_;
    std::uint64_t siblingFolderSerial_{};
    // A step key or the only video's end that found its folder unread. The
    // video is known by its media serial, which follows it through a swap;
    // presses made meanwhile add up, and lapse when the folder takes longer
    // than kFolderStepWaitMs, as a jump much later would surprise.
    struct PendingFolderStep {
        std::size_t pane{};
        std::wstring path;
        std::uint64_t mediaSerial{};
        int step{};
        bool atEnd{};
        ULONGLONG asked{};
    };
    std::optional<PendingFolderStep> pendingFolderStep_;
    // The files read so far, their lengths and subtitle streams, by path, so
    // a refresh does not read them again.
    std::unordered_map<std::wstring, LocalProbe> localProbes_;
    // The scan that counts: a thread reading lengths stops when this is no
    // longer its serial, and when the player is gone.
    struct ScanToken {
        std::shared_ptr<std::atomic<std::uint64_t>> value{std::make_shared<std::atomic<std::uint64_t>>(0)};
        ~ScanToken() { value->store(~std::uint64_t{0}); }
    };
    ScanToken localScanToken_;
    // The settings window's tab, and each tab's own scroll.
    SettingsTab settingsTab_{SettingsTab::General};
    std::array<float, kSettingsTabCount> settingsTabScroll_{};
    // The video whose card the Audio and Subtitles tabs show, by its place
    // on the screen, chosen on their Selected video header; while it names none they
    // list, the first they list (panelShownVideo). Not saved.
    int settingsVideo_{-1};
    float embyListScroll_{};
    float localListScroll_{};
    // The entry each browser's list is held at, shown or not: one changes
    // the view the other's list is drawn in too.
    std::optional<HeldEntry> embyHeldEntry_;
    std::optional<HeldEntry> localHeldEntry_;
    // The place to return to once the page asked for by Back has arrived,
    // with that request's serial: no other reply takes it.
    std::optional<EmbyReturnPlace> embyReturnPlace_;
    LocalThumbnailer localThumbnails_;
    AssociationStatus fileTypes_{};
    std::vector<emby::Item> embyItems_;
    std::vector<emby::Item> embyResume_;
    // How many titles Continue watching has, for the button under the shelf;
    // 0 where the shelf shows them all.
    int embyResumeTotal_{};
    // The home page's other shelves: Next up under Continue watching, and
    // under the libraries what each of them took in last. One with nothing
    // on it is not shown. `key` is what a pane's queue taken from it is
    // called ("home:nextup", "home:latest:<library>"), `libraryId` the
    // library a latest shelf is of.
    struct EmbyShelf {
        std::string key;
        std::wstring title;
        std::string libraryId;
        std::vector<emby::Item> items;
    };
    std::vector<EmbyShelf> embyShelves_;
    // What each library's titles can be narrowed by, by the library's id:
    // the values of each kind as its server listed them, and whether that
    // kind's list has come. Kept for the session's account.
    struct EmbyFilterOptions {
        std::array<std::vector<emby::FilterValue>, emby::kFilterKindCount> values;
        std::array<bool, emby::kFilterKindCount> loaded{};
    };
    std::unordered_map<std::string, EmbyFilterOptions> embyFilterOptions_;
    // When the libraries' latest were last asked for, 0 to ask with the
    // next reading of the home page.
    unsigned long long embyLatestAskedTick_{};
    std::vector<emby::Item> embyViews_;
    int embyTotal_{};
    // How many the latest list request asked for, and how many the request
    // the list shown starts with asked for: a further page of the server's
    // random order asks that many again (emby::furtherPageLimit).
    int embyListAskedWith_{};
    int embyListDrawnWith_{};
    bool embyLoading_{};
    // The next page of the list shown is on its way; said at the list's
    // end, not above it, so the rows being looked at do not move.
    bool embyLoadingMore_{};
    // A next page failed or came back empty: no more are asked for by
    // scrolling until the page is asked for again or Show more is pressed.
    bool embyAutoMoreBlocked_{};
    // The next page of the list shown failed or could not be read, and
    // nothing has been asked for since: what went wrong, said under the
    // list on the row that asks for that page again (buildEmbyRows).
    // Empty for none.
    std::wstring embyMoreError_;
    // What an information page dropped of the list beneath it
    // (embyResumeList), and the arrangement the list shown was asked in.
    EmbyDroppedList embyListDropped_;
    std::string embyListArrangement_;
    // The request out for the page shown asks for it again in place, and
    // does so unasked: a failure is logged, not written over the list.
    bool embyRefreshing_{};
    bool embyRefreshQuiet_{};
    // When the page shown was last asked for, 0 for never, and from when
    // on it is to be asked for again, 0 for no such wish (GetTickCount64).
    unsigned long long embyListAskedTick_{};
    unsigned long long embyRefreshWantedTick_{};
    // The page whose unasked refreshes the log already speaks of.
    std::string embyRefreshLoggedPage_;
    // The reply the list shown came from, while it is all the list holds.
    std::optional<EmbyListReplyPrint> embyListReply_;
    // Whether a video has a text subtitle stream, by item id, as the server
    // answered for this account; the ids whose question is out; and that
    // the in-place request out was asked for by hand (Refresh): its list,
    // and the home page's resume row and shelves, ask again. A page asked
    // for anew asks again anyway and clears it.
    std::unordered_map<std::string, bool> embySubtitled_;
    std::unordered_set<std::string> embySubtitleAsking_;
    bool embySubtitlesAgain_{};
    // The batches of those questions not yet sent, and how many are out: a
    // few at a time, the next sent when one is answered, so a click or a
    // report never waits on the one queue behind a long list's worth.
    std::deque<std::vector<std::string>> embySubtitleQuestions_;
    std::size_t embySubtitleQuestionsOut_{};
    // Whether a video's text subtitles are in files of their own, by item
    // id; the ids asked about since the last Refresh by hand, answered or
    // not; those whose question is out; and how many questions failed since
    // they were last retried: after a few no more are sent.
    std::unordered_map<std::string, bool> embyExternal_;
    std::unordered_set<std::string> embyExternalAsked_;
    std::unordered_set<std::string> embyExternalOut_;
    int embyExternalFailures_{};
    // embyExternalList's, made again once reset.
    mutable std::optional<EmbyExternalList> embyExternalList_;
    // Whether a question for the shape of the videos in view is out: one
    // at a time, the next screenful asked once it is answered.
    bool embyShapeQuestionOut_{};
    // The items whose favorite change is on its way to the server.
    std::unordered_set<std::string> embyFavoriteAsking_;
    // And those whose played mark is.
    std::unordered_set<std::string> embyPlayedAsking_;
    std::unordered_set<std::string> embyHideAsking_;
    // The playlists with a change out; the playlists as last listed, whether
    // they have been and all of them were, a question out for them and when
    // it was asked; the list of a menu opened before the first answer, which
    // fills it.
    std::unordered_set<std::string> embyPlaylistAsking_;
    std::vector<EmbyPlaylistChoice> embyPlaylists_;
    bool embyPlaylistsLoaded_{};
    bool embyPlaylistsWhole_{};
    bool embyPlaylistsAsking_{};
    unsigned long long embyPlaylistsAskedTick_{};
    std::weak_ptr<std::vector<EmbyPlaylistChoice>> embyPlaylistMenuWaiting_;
    // A new playlist being named, or sent: the video it is made with.
    struct EmbyNewPlaylist {
        std::string itemId;
        std::wstring title;
        TextFieldState name;
        bool sending{};
        // The page it was sent from: a refusal gives the box the typing back
        // only there.
        std::string page;
        // The playlists that had its name when it was sent; nothing where
        // not all of them were known.
        std::optional<std::vector<std::string>> before;
    };
    std::optional<EmbyNewPlaylist> embyNewPlaylist_;
    // One sent without a clear answer: the server may have made it. Kept,
    // whatever becomes of its box, until the playlists have been listed
    // again, and no other is sent before that.
    struct EmbyUnansweredPlaylist {
        std::wstring name;
        std::string itemId;
        std::optional<std::vector<std::string>> before;
    };
    std::optional<EmbyUnansweredPlaylist> embyPlaylistUnanswered_;
    // The name of one the list could not tell of, its box gone, renamed or
    // without the typing by then: said again before another of that name is
    // made.
    std::optional<std::wstring> embyPlaylistDoubted_;
    // F5 > General: whether the item and pane menus offer to delete from the
    // server.
    bool embyDeleteEnabled_{};
    // The one deletion under way: checked before the window asks (Checking),
    // asked (Asking, the window up), or confirmed and checked again before
    // and while it is sent (Deleting). Replies carry the serial and are
    // dropped once it has moved on: cancelled, or another account.
    struct EmbyPendingDelete {
        enum class Stage { Checking, Asking, Deleting };
        Stage stage{Stage::Checking};
        std::uint64_t serial{};
        std::uint64_t accountSerial{};
        emby::Item item;
        // The server's copy of the item, and the files it says go with it.
        emby::Item fresh;
        std::vector<std::string> paths;
    };
    std::optional<EmbyPendingDelete> embyPendingDelete_;
    std::uint64_t embyDeleteSerial_{};
    // The delete entry a pane's menu offered, kept for its command as the
    // favorite entry's is.
    struct EmbyDeleteOffer {
        std::uint64_t account{};
        int pane{-1};
        emby::Item item;
    };
    mutable std::optional<EmbyDeleteOffer> embyDeleteMenuOffer_;
    // The confirming window's state: what it says, where, and the pointer's.
    struct EmbyDeleteWindow {
        HWND window{};
        bool open{};
        // When it came up (GetTickCount64): its Delete takes no press until
        // the system's double-click time, 500 ms at least, after that
        // (embyDeleteConfirmArmed).
        ULONGLONG shownAt{};
        // Its own DPI over 96.
        float scale{1.0F};
        DeleteDialogContent content;
        DeleteDialogMeasures measures;
        DeleteDialogLayout layout{};
        // How far its list of files is scrolled.
        float scroll{};
        DeleteDialogHit hot{DeleteDialogHit::None};
        DeleteDialogHit pressed{DeleteDialogHit::None};
        // The list's thumb held, and how far below its top.
        bool thumbDrag{};
        float thumbGrab{};
        POINT pointer{-1, -1};
        bool pointerInside{};
        bool trackingLeave{};
        bool painting{};
        Overlay overlay;
        OverlayDeleteDialogScene scene;
        WindowSurface surface;
    };
    EmbyDeleteWindow embyDeleteWindow_;
    // The favorite entry a pane's menu offered, kept for the command it
    // returns as the subtitle entries are: the pane can go on to its next
    // video under an open menu.
    struct EmbyFavoriteOffer {
        std::uint64_t account{};
        int pane{-1};
        std::string itemId;
        std::wstring title;
        bool wanted{};
    };
    mutable std::optional<EmbyFavoriteOffer> embyFavoriteMenuOffer_;
    // The box with the typing, the input method's unfinished text there
    // and its caret, when the caret last moved -- it shows solid then, and
    // blinks after -- the hidden system caret kept under the drawn one for
    // input methods that follow that instead, and whether the input method
    // is off: with no box typing, or the password. The main window having
    // the keyboard at all.
    // When the search box was last edited and not yet searched for (0 for
    // not).
    TextFieldId typingField_{TextFieldId::None};
    std::wstring fieldComposition_;
    std::size_t fieldCompositionCaret_{};
    unsigned long long fieldCaretTick_{};
    // The first half of a surrogate pair typed, waiting for its second
    // (fieldCharacter); none: 0.
    wchar_t fieldHighSurrogate_{};
    bool fieldSystemCaret_{};
    bool fieldImeOff_{};
    bool keyboardFocus_{};
    unsigned long long embySearchEditedTick_{};
    // What the sign-in page's boxes hold; the password until a sign-in
    // with it succeeds.
    struct EmbySignInForm {
        TextFieldState server, user, password;
    };
    EmbySignInForm embySignInForm_;
    // Set once the search it was handed to has been overtaken: the
    // libraries not yet asked are then not asked (EmbyClient::request).
    std::shared_ptr<std::atomic<bool>> embySearchDropped_;
    std::wstring embyNote_;
    bool embyNoteError_{};
    std::uint64_t embyRequestSerial_{};
    // How many changes this client has made on the server that lists may
    // show (embyListsChanged); how many of them the list shown is known to
    // show, taken when an answer to a question asked after them has come
    // whole; and how many had been made when its list was last asked for
    // from its start. Kept for Back, the list keeps its count
    // (EmbyKeptList::upTo).
    std::uint64_t embyServerChanges_{};
    std::uint64_t embyListUpTo_{};
    std::uint64_t embyListAskingUpTo_{};
    // The titles of the list shown being asked again by id
    // (embyAskHeldTitles): for which page and account, the batches, the
    // next to send.
    struct EmbyHeldTitles {
        std::uint64_t serial{};
        std::uint64_t account{};
        std::string page;
        std::vector<std::vector<std::string>> batches;
        std::size_t next{};
        // The changes made when it was asked, which the list shows once
        // the last batch has come; none for a narrowed one, whose titles
        // the marks do not say.
        std::uint64_t upTo{};
    };
    std::optional<EmbyHeldTitles> embyHeldTitles_;
    std::uint64_t embyHeldTitlesSerial_{};
    std::uint64_t embyPaneSerial_{};
    PaneArray<std::optional<EmbyPane>> embyPanes_{};
    // The parsed track of an Emby stream or of a file; an embedded stream's
    // cues stay with its VideoSource, which is still reading them.
    PaneArray<std::shared_ptr<const SubtitleTrack>> subtitles_{};
    PaneArray<SubtitleSelection> subtitleSelection_{};
    // The files a pane offers: those found beside a local video, then any
    // loaded by hand.
    PaneArray<std::vector<std::filesystem::path>> subtitleFiles_{};
    // Those of them that were read and could not be shown, and why: one
    // with no line or too large is listed, not offered; one that could not
    // be read is offered at the menu only.
    PaneArray<std::vector<std::pair<std::filesystem::path, SubtitleRead>>> subtitleFilesFailed_{};
    // What Alt+L last chose, so the next step goes on from it even when it
    // showed nothing; cleared by any other choice.
    PaneArray<SubtitleSelection> subtitleCycleAnchor_{};
    // After a step back: the source time lines that are off are drawn until,
    // 0 for not, where the video was last seen meanwhile, and the one drawn
    // while none is chosen, kept so that the next step need not read it again.
    struct SkipBackSubtitles {
        double until{};
        double seen{};
        SubtitleSelection borrowed;
    };
    PaneArray<SkipBackSubtitles> skipBackSubtitles_{};
    // The entries of the Subtitles menu that is open, the pane they are of
    // and that pane's video then (its subtitleSerial_): a command names an
    // entry by its place, and what a pane offers -- or the video it plays --
    // can change under an open menu.
    mutable std::vector<SubtitleOption> subtitleMenuOptions_;
    mutable int subtitleMenuPane_{-1};
    mutable std::uint64_t subtitleMenuSerial_{};
    // The same for the pane menu's audio tracks: the streams listed, by
    // place.
    std::vector<int> audioMenuTracks_;
    int audioMenuPane_{-1};
    std::uint64_t audioMenuSerial_{};
    // And for its chapters: where each listed one starts, in seconds.
    std::vector<double> chapterMenuStarts_;
    int chapterMenuPane_{-1};
    std::uint64_t chapterMenuSerial_{};
    // And for the outputs under Audio > Output, by place: the list is read
    // again, in name order, when an output comes or goes under the open
    // menu, so a line's place may by then be another output's.
    mutable std::vector<AudioDeviceInfo> audioMenuOutputs_;
    // What a menu over the picture listed of a pane -- its subtitles, audio
    // tracks and Emby mark -- and of the outputs, kept with the menu for the
    // command it returns.
    // Its building fills the members above; on opening, the menu takes
    // them, leaving them empty while it is open, and hands them back for its
    // command alone: a command from no menu acts on the pane as it is, and
    // an output's command from no menu chooses nothing.
    // The video itself (paneVideo) goes with them, none in an empty pane: a file
    // can end under the open menu and the next take its pane, and what is
    // about one video is not done to another.
    struct PaneMenuSnapshot {
        PaneVideo video;
        std::vector<SubtitleOption> subtitleOptions;
        int subtitlePane{-1};
        std::uint64_t subtitleSerial{};
        std::vector<int> audioTracks;
        int audioPane{-1};
        std::uint64_t audioSerial{};
        std::optional<EmbyFavoriteOffer> favorite;
        std::optional<EmbyDeleteOffer> deletion;
        std::vector<double> chapterStarts;
        int chapterPane{-1};
        std::uint64_t chapterSerial{};
        std::vector<AudioDeviceInfo> audioOutputs;
    };
    PaneMenuSnapshot takePaneMenuSnapshot();
    void clearPaneMenuSnapshot();
    void runPaneMenuCommand(const PaneMenuSnapshot& snapshot, unsigned command, int pane);
    // An Alt key was taken as a shortcut or a key box's new key: its
    // character message, which would only make the default handler beep,
    // is dropped.
    bool altCharTaken_{};
    // Every action's keys, and the key box waiting for a key press.
    KeyBindings keyBindings_{defaultKeyBindings()};
    std::optional<KeyCapture> keyCapture_;
    // The last left press was a drop-down's: the second of two quick clicks,
    // which the window class makes a double-click, is a press too, not the
    // picture's double-click once the first has closed the menu.
    bool menuTookPress_{};
    // Space chose in a drop-down: the character TranslateMessage queued for
    // it is dropped, not typed into a box the choice focused. Cleared at the
    // next key.
    bool menuSpaceTaken_{};
    // A right press on the frame closed a drop-down: its release, which
    // would open the system menu, is dropped.
    bool ncRightUpTaken_{};
    // Retired whenever the pane's media changes, so a scan or a read that
    // finishes late finds the pane has moved on. The same video opened again
    // for a decoder, renderer or card change, or a device recovery, keeps
    // it: a menu left open, the Load dialog, a step key waiting for its
    // folder and the pane picked for a replacement still find their video.
    PaneArray<std::uint64_t> subtitleSerial_{};
    std::uint64_t subtitleSerialCounter_{};
    // The viewer chose this pane's subtitles, or turned them off: nothing
    // found later chooses for them.
    PaneArray<bool> subtitleChosenByViewer_{};
    // A video whose embedded streams are still to be looked at once it is
    // open: a local one's choice to take up, an Emby one's to confirm.
    PaneArray<bool> subtitleEmbeddedPending_{};
    // Seconds the lines are shown later than their file says; negative, earlier.
    PaneArray<double> subtitleDelay_{};
    SubtitleSettings subtitleSettings_;
    // Each pane's libass, made for one video's media (the serial it was made
    // under) and kept while that media stays: the fonts it brought, the
    // script shown and what that was made from.
    struct AssPane {
        std::unique_ptr<AssSubtitles> subtitles;
        std::uint64_t serial{};
        bool fontsTaken{};
        // A file's or a server's stream's parsed track; or, for a stream
        // inside the file, its index and how many of its events libass has.
        std::shared_ptr<const SubtitleTrack> track;
        int stream{-1};
        std::size_t events{};
        // A plain script is made again when its look changes.
        bool plain{};
        PlainSubtitleStyle plainStyle;
        // libass took nothing from it: the plain lines are drawn instead.
        bool failed{};
    };
    PaneArray<AssPane> assPanes_{};
    // Each pane's picture subtitle as it was last laid out: scaled once for
    // the picture, its place and the pane it was cut to, then drawn as it is
    // until one of them changes.
    struct PicturePane {
        std::shared_ptr<const SubtitlePicture> picture;
        RectF canvas;
        RectF cell;
        std::shared_ptr<const SubtitleBitmap> bitmap;
    };
    PaneArray<PicturePane> picturePanes_{};
    mutable std::optional<std::vector<std::string>> systemLanguagesRead_;
    std::shared_ptr<MainThreadQueue> mainQueue_{std::make_shared<MainThreadQueue>()};
    // Set when settings.qconfig names a newer version than this build reads,
    // or could not be kept aside after a failed read: this session runs on
    // defaults and saves nothing, so the file another build wrote survives.
    bool settingsReadOnly_{};
    // Set once loadAppSettings has looked for settings.qconfig, found or
    // not. Before then the App holds only defaults, and nothing is saved:
    // a window whose WM_CREATE failed is destroyed before run() reads it.
    bool settingsRead_{};
    ShaderPreset shaderPreset_{ShaderPreset::Normal};
    SeekMode seekMode_{SeekMode::Linked};
    SeekMode browserSeekMode_{SeekMode::Independent};
    bool browserSeekAligned_{};
    // On a deck of browser videos, each one's offset: the seconds it stands
    // ahead of the time the Linked rail aligns the videos to. The master
    // clock predates each video there, so the adjustments cannot carry it.
    PaneArray<double> browserOffsets_{};
    bool fullscreen_{};
    // Set while toggleFullscreen or placeFullscreen moves the window itself:
    // a WM_DPICHANGED from inside that move keeps the rectangle asked for.
    bool placingWindow_{};
    bool controlsVisible_{true};
    bool controlsPinned_{};
    // The seek bar's switches (AppSettings::progressLine and the two after).
    bool progressLine_{};
    bool remainingTime_{};
    bool seekThumbnails_{true};
    // Until when a keyboard seek's flash of the progress line lasts, and
    // whose line it is: a pane's among Independent videos, -1 the bar's.
    ULONGLONG seekFlashUntil_{};
    int seekFlashPane_{-1};
    float dockProgress_{1.0F};
    ULONGLONG dockAnimationTick_{};
    ULONGLONG controlsLastInteraction_{};
    ULONGLONG lastRenderTick_{};
    // Writes every thread's stack to QuadDeck.log when renderFrame stops
    // being called: the window thread is waiting on something.
    HangWatchdog hangWatchdog_;
    ULONGLONG pointerLastMoved_{};
    POINT lastPointerScreen_{std::numeric_limits<LONG>::min(), std::numeric_limits<LONG>::min()};
    bool cursorHidden_{};
    KeepAwake keptAwake_{KeepAwake::None};
    int wheelDeltaRemainder_{};
    bool repeatAll_{true};
    PlayOrder playOrder_{PlayOrder::InOrder};
    bool loopList_{};
    // One video seeks to keyframes (instant, up to a keyframe interval
    // off) unless switched off; several seek exactly, for their sync.
    bool keyframeSeek_{true};
    // The direction of the relative seek being issued, for the keyframe
    // to land on; 0 for an absolute one.
    int pendingSeekDirection_{};
    std::mt19937 shuffleRandom_{std::random_device{}()};
    // A folder's random order holds for the session, so Page Up/Down walk
    // one shuffle rather than reshuffling at each step.
    const std::uint64_t sessionSeed_{std::random_device{}()};
    int expandedPane_{-1};
    AutoLayoutFocus autoLayoutFocus_{AutoLayoutFocus::Dynamic};
    int autoLayoutFocusPane_{-1};
    PaneArray<bool> autoLayoutActivePanes_{};
    int hoverPane_{-1};
    int lastPointerPane_{-1};
    int dragSourcePane_{-1};
    bool draggingPane_{};
    POINT dragStart_{};
    PaneArray<bool> sourceInitialAlignmentPending_{};
    PaneArray<double> sourceProvisionalTargets_{};
    bool settingsSavePending_{};
    // Made with the first save the timer flushes; it tries a failed write
    // again itself (kMaximumSettingsSaveRetries).
    std::unique_ptr<BackgroundDocumentWriter> settingsWriter_;
    PaneArray<float> lastLayoutAspects_{};
    unsigned contentHeight_{};
    // The drawn interface: the painter, the scene it paints and the geometry
    // the pointer is tested against. All rebuilt every frame from state.
    Overlay overlay_;
    OverlayScene scene_;
    TransportBarLayout barLayout_{};
    CaptionLayout captionLayout_{};
    int hotCaptionItem_{-1};
    int pressedCaptionItem_{-1};
    EmptyHintLayout emptyHint_{};
    int pressedEmptyTab_{-1};
    int hotEmptyTab_{-1};
    bool hotEmptyOpen_{};
    bool pressedEmptyOpen_{};
    bool hotEmptyEmby_{};
    bool pressedEmptyEmby_{};
    // What updateTitle last gave the window, also drawn on the caption.
    std::wstring windowTitle_{L"QuadDeck"};
    PaneArray<PaneChromeLayout> paneChrome_{};
    PaneArray<RectF> chromeCells_{};
    // Where each video stands in the list it plays from, in brackets, as the
    // title last found it (updateTitle: a long list is not walked every
    // frame), and the video that was.
    struct PanePlace {
        std::wstring path;
        std::wstring text;
    };
    PaneArray<PanePlace> panePlaces_{};
    // The widths of each pane's longest time, of the length after it and of
    // the time left, as the scene last measured them: the room they take on
    // its label and its strip (measurePaneTime).
    PaneArray<float> timeTextWidths_{};
    PaneArray<float> lengthTextWidths_{};
    PaneArray<float> timeShortTextWidths_{};
    // A pane's label fades with paneChromeAlpha_, its strip with
    // paneTimelineAlpha_ (paneBlockLook).
    PaneArray<float> paneChromeAlpha_{};
    PaneArray<bool> paneChromeWanted_{};
    PaneArray<float> paneTimelineAlpha_{};
    PaneArray<bool> paneTimelineWanted_{};
    bool volumeOpen_{};
    // The pane whose volume is asked for, and stands on its speaker where it
    // is not beside it; -1 none.
    int paneVolumeOpen_{-1};
    int hotBarItem_{-1};
    int pressedBarItem_{-1};
    int hotChipPane_{-1};
    int hotChip_{-1};
    int pressedChipPane_{-1};
    int pressedChip_{-1};
    int hotPillPane_{-1};
    int pressedPillPane_{-1};
    // Each pane's Skip button as last drawn, none where there is nothing
    // to skip; the pane whose is under the pointer, and pressed.
    PaneArray<OverlayRect> paneSkipRects_{};
    int hotSkipPane_{-1};
    int pressedSkipPane_{-1};
    int hotRailPane_{-1};
    // The pane whose rail had its block shown last frame, -1 for none, and
    // how far that had come up over the floating bar (railBlockLayout).
    int railBlockPane_{-1};
    float railBlockReached_{};
    int hotVolumePane_{-1};
    int hotTimePane_{-1};
    bool seekHot_{};
    ULONGLONG hotSince_{};
    std::wstring tooltipText_;
    OverlayRect tooltipAnchor_{};
    POINT lastLocalPointer_{-1, -1};
    bool pointerInsidePlayer_{};
    ControlDrag controlDrag_{ControlDrag::None};
    int dragPane_{-1};
    float dragFraction_{};
    // How far up from its rail a seek's drag has been pulled (MasterSeek and
    // PaneSeek); at the rail, never pulled up, before and after each.
    FineSeek fineSeek_{};
    // Where on the screen the window's left edge was last, during that drag
    // and a loop point's (followDraggedWindow).
    LONG dragWindowX_{};
    // The bar's rail counts the deck's time, the one F6 or Emby videos share,
    // or that of the one video that has it for its own.
    enum class BarRail { Deck, Shared, Own };
    // What that drag was begun on (followSeekDrag): the videos of its rail,
    // the length its share is of, on the bar what the rail counts and how
    // each of the videos stands to that, and where the rail was.
    struct SeekDragSubject {
        PaneArray<PaneVideo> videos{};
        double length{};
        BarRail counts{BarRail::Deck};
        PaneArray<std::optional<RailClock>> clocks{};
        OverlayRect rail;
        // The time last kept through a change of those, and the share that
        // stands for it: a rail that does not reach it stands at its end,
        // and the next one that does has it again.
        double kept{};
        float shown{-1.0F};
    };
    SeekDragSubject seekDrag_{};
    // The deck's time against a video opened on it.
    RailClock deckClock(std::size_t pane) const;
    // A loop point's drag: which point (0 A, 1 B), whose loop it took (-1
    // the shared time's), how far from the point the pointer took it and at
    // which x -- anew where the rail moved from under it -- whether it has
    // moved since then, and whether at all. The point under the pointer on
    // the bar's rail and on a pane's (`hotRailPane_`), -1 for none.
    int loopDragPoint_{-1};
    int loopDragOwner_{-1};
    float loopDragGrab_{};
    int loopDragTakenX_{};
    bool loopDragOff_{};
    bool loopDragMoved_{};
    // What its share is of and, where that is the deck's time and the loop a
    // video's own, how they stand to each other; the rail and the share it
    // was last grabbed at, and where the pointer was (followLoopDrag).
    struct LoopDragSubject {
        double length{};
        RailClock clock;
        OverlayRect rail;
        float share{};
        float x{};
        // As a seek's: the time last kept, and the share that stands for it.
        double kept{};
        float shown{-1.0F};
    };
    LoopDragSubject loopDrag_{};
    int hotBarLoopPoint_{-1};
    int hotPaneLoopPoint_{-1};
    int dropTargetPane_{-1};
    // The sheet: the browser or the F6 list. The names
    // are the settings' from when they were its first face.
    bool settingsOpen_{};
    float settingsAlpha_{};
    // Explorer's chooser stood over a shut sheet and is gone: until the sheet
    // has faded out, or is opened again, it is painted as the chooser stood
    // and no rows are built for it.
    bool chooserFading_{};
    bool chooserFades() const { return chooserFading_ && !settingsOpen_; }
    float settingsScroll_{};
    // The sheet's rows, laid out in panelLayout_. A browser list's rows
    // (panelRuns_) stay from frame to frame while the list keeps its shape;
    // only those near the screen are filled (panelFilledRows_), the others
    // are bare.
    std::vector<PanelRow> panelRows_;
    std::vector<PanelListRun> panelRuns_;
    std::vector<std::size_t> panelFilledRows_;
    PanelLayout panelLayout_{};
    // The videos being played, marked on the scrollbar where the list shows
    // them; laid out with it.
    std::vector<PanelScrollMark> panelScrollMarks_;
    // A step the list follows (followStepInList): the video's pane, what it
    // played when the step was asked for -- the change can wait for a folder
    // or the server -- and when the follow is given up. A press on the sheet,
    // the wheel over it or closing it drops it at once.
    struct ListFollow {
        std::size_t pane{};
        std::wstring from;
        ULONGLONG until{};
    };
    std::optional<ListFollow> listFollow_;
    PanelHitKind hotPanelKind_{PanelHitKind::None};
    int hotPanelRow_{-1};
    int hotPanelPart_{-1};
    PanelHitKind pressedPanelKind_{PanelHitKind::None};
    int pressedPanelRow_{-1};
    int pressedPanelPart_{-1};
    // A press on the sheet that may become a drag of its content: where it
    // started and the scroll then. The thumb drag keeps where it was grabbed.
    bool panelPressArmed_{};
    POINT panelPressPoint_{};
    float panelPressScroll_{};
    float panelThumbGrab_{};
    // The docked sheet's edge under the pointer (sheetEdgeAt), and while it
    // is dragged how far right of the edge it was grabbed, the width then
    // (the settings' value, for a drag that is called off), where it was
    // pressed and whether it has moved from there.
    bool sheetEdgeHot_{};
    float sheetEdgeGrab_{};
    float sheetEdgeFrom_{};
    int sheetEdgePressX_{};
    bool sheetEdgeMoved_{};
    // The browser the right edge opened closes itself; one F6 opened stays.
    bool embyBrowserByEdge_{};
    enum class EdgeBlock { None, UntilOutsideZone, UntilOffSide };
    EdgeBlock embyEdgeBlock_{EdgeBlock::None};
    ULONGLONG embyEdgeEnteredAt_{};
    ULONGLONG embyEdgeLeftSince_{};
    // What the pressed row was, so a release on a row that was rebuilt
    // underneath the pointer does not act on a different item -- or, on a
    // row of buttons, on a different button: its caption.
    SettingId pressedPanelId_{SettingId::None};
    int pressedPanelParam_{-1};
    std::wstring pressedPanelCaption_;
    std::uint64_t pressedEmbyCloseSerial_{};
    // The menu that is open, the sheet's drop-down or one over the picture:
    // its items, what it hangs from -- the row and box of the sheet
    // (SettingId::None at a point), or a bar button, a pane's number or a
    // point of the window -- what a choice does, where it stands, and the
    // item under the pointer or the keyboard and pressed.
    struct OpenPanelMenu {
        PanelMenu menu;
        // Drawn in the sheet and kept to it, closed with it; otherwise over
        // the picture, in the window under the caption's strip.
        bool inSheet{true};
        SettingId id{SettingId::None};
        int part{-1};
        int param{-1};
        int anchorRow{-1};
        int barItem{-1};
        int pillPane{-1};
        int chipPane{-1};
        int chip{-1};
        // The pane whose video it is about, -1 for none.
        int pane{-1};
        PanelMenuPlacement placement{PanelMenuPlacement::Below};
        PanelMenuMetrics metrics{};
        OverlayRect anchor{};
        std::function<void(unsigned)> choose;
        PanelMenuLayout layout{};
        int highlighted{-1};
        int pressed{-1};
        // The card `pressed` is a line of: 0 the menu, k its k-th submenu.
        std::size_t pressedDepth{};
        bool pressing{};
        // Where it was pressed: a submenu's line scrolled into view under
        // the press has moved from under a pointer let go there unmoved.
        POINT pressedAt{};
        // The pointer's place when last looked at: only a moved pointer
        // takes the highlight from the keyboard.
        POINT pointer{};
        ULONGLONG openedAt{};
        // When an answer last moved the lines of a card under the pointer: a
        // press then on its way was aimed at what stood there before.
        ULONGLONG movedAt{};
        // Its submenus that are open, outermost first: the line of the card
        // before each that opened it, where it stands, its lit line.
        struct Submenu {
            int from{-1};
            PanelMenuLayout layout{};
            int highlighted{-1};
            ULONGLONG openedAt{};
        };
        std::vector<Submenu> submenus;
        // The card the keys walk: 0 the menu, k its k-th submenu.
        std::size_t keyDepth{};
        // A line the pointer rests on: once it has rested the menu delay
        // (SPI_GETMENUSHOWDELAY), as a Windows menu waits, the submenu of
        // `restLine` opens or, with no line, those past card `restDepth`
        // close. restSince is 0 with nothing waiting.
        std::size_t restDepth{};
        int restLine{-1};
        ULONGLONG restSince{};
        ULONGLONG delay{400};

        const std::vector<PanelMenuItem>& itemsAt(std::size_t depth) const {
            const std::vector<PanelMenuItem>* items = &menu.items;
            for (std::size_t d = 0; d < depth && d < submenus.size(); ++d) {
                items = &(*items)[static_cast<std::size_t>(submenus[d].from)].children;
            }
            return *items;
        }
        PanelMenuLayout& layoutAt(std::size_t depth) { return depth == 0 ? layout : submenus[depth - 1].layout; }
        const PanelMenuLayout& layoutAt(std::size_t depth) const {
            return depth == 0 ? layout : submenus[depth - 1].layout;
        }
        int& highlightedAt(std::size_t depth) { return depth == 0 ? highlighted : submenus[depth - 1].highlighted; }
    };
    std::optional<OpenPanelMenu> panelMenu_;
    // While a choice made in a menu is carried out, the menu closed: how far
    // the menu and the card it was made in were scrolled, whether that was a
    // submenu's, and the pointer where it was on the line.
    struct ChosenMenuLine {
        float menuScroll{};
        float scroll{};
        bool submenu{};
        std::optional<POINT> pointer;
    };
    std::optional<ChosenMenuLine> chosenMenuLine_;
    // The sync panel that is open: where it stands, the pane of each of its
    // rows, and what is under the pointer and pressed.
    struct OpenSyncPanel {
        SyncPanelLayout layout{};
        std::array<std::size_t, kMaxPanes> panes{};
        SyncPanelHit hot{};
        SyncPanelHit pressed{};
        bool pressing{};
        PaneVideo pressedVideo;
        ULONGLONG openedAt{};
    };
    std::optional<OpenSyncPanel> syncPanel_;
    // Where the last click let go, for the double-click that follows it.
    std::optional<RepeatControl> releasedControl_;
    // The pane whose picture the last left press fell on, -1 when it fell on
    // anything else: the double-click that follows is that video's, whatever
    // the first click brought up or took away under the pointer. Not cleared
    // with the capture, which goes at every release.
    int pressPicturePane_{-1};
    // The settings window. Its scroll is the shown tab's own
    // (settingsTabScroll_), and it has no text boxes.
    struct SettingsWindow {
        HWND window{};
        bool open{};
        // Its own DPI over 96: it may stand on another monitor than the player.
        float scale{1.0F};
        std::vector<PanelRow> rows;
        PanelLayout layout{};
        PanelHitKind hotKind{PanelHitKind::None};
        int hotRow{-1};
        int hotPart{-1};
        PanelHitKind pressedKind{PanelHitKind::None};
        int pressedRow{-1};
        int pressedPart{-1};
        // What the pressed row was, so a release on a row rebuilt beneath the
        // pointer does not act on another.
        // The caption too: the Keys page's one button becomes another as a
        // key box's wait ends (panelPressCaption).
        SettingId pressedId{SettingId::None};
        int pressedParam{-1};
        std::wstring pressedCaption;
        // And the video the row, or the header's tag, was about: with one
        // closed, the next one's row stands in its place and reads the same.
        std::optional<PaneVideo> pressedVideo;
        // A press that may become a drag of the content: where it started
        // and the scroll then. The thumb drag keeps where it was grabbed.
        bool pressArmed{};
        POINT pressPoint{};
        float pressScroll{};
        float thumbGrab{};
        // A spin box's arrow pressed and held: it stepped at the press, and
        // steps at each tick of the window's timer while the pointer is on it.
        bool spinning{};
        // A spin box whose number is being typed: its row, by id and param,
        // the digits with their caret and selection, and when the caret last
        // moved, for its blink. Enter, Tab, a press elsewhere and the keyboard
        // leaving the window set what was typed; Esc leaves the number as it
        // was.
        struct SpinEdit {
            SettingId id{SettingId::None};
            int param{-1};
            TextFieldState field;
            ULONGLONG caretTick{};
        };
        std::optional<SpinEdit> spinEdit;
        // The search box over the tabs: what it holds with its caret and
        // selection; whether it has the typing, when its caret last moved,
        // for its blink, and the first half of a surrogate pair typed; the
        // results' own scroll; and whether a hidden system caret stands at
        // its caret for the input method.
        TextFieldState search;
        bool searchFocused{};
        ULONGLONG searchCaretTick{};
        wchar_t searchHighSurrogate{};
        float searchScroll{};
        bool searchSystemCaret{};
        // Where each result row's setting is, by the row's `param`: its tab,
        // its row there by id, param and label, and the video whose card it
        // is on (-1 for none).
        struct SearchResult {
            SettingsTab tab{SettingsTab::Playback};
            SettingId id{SettingId::None};
            int param{-1};
            std::wstring label;
            int video{-1};
        };
        std::vector<SearchResult> results;
        // A result chosen: its row on its tab, brought into view once and
        // lit until `until`; `row` where it stands among the rows now.
        struct Reveal {
            SearchResult target;
            bool scrolled{};
            int row{-1};
            ULONGLONG until{};
        };
        std::optional<Reveal> reveal;
        enum class Drag { None, Slider, Scroll, Scrollbar };
        Drag drag{Drag::None};
        int dragRow{-1};
        // The band of an Equalizer row being dragged.
        int dragPart{-1};
        // What the dragged slider's row is, by which it is found again among
        // the rows built each frame (followSettingsSliderDrag): its id and
        // param, or for a row about one video (PanelRow::video) its id and
        // the pane that video is in -- its place on the screen, which the
        // param is, is another video's once one closes.
        SettingId dragId{SettingId::None};
        int dragParam{-1};
        int dragPane{-1};
        float dragFraction{};
        // The drop-down open: the row it hangs from, by its place, id and
        // param, and for a row about one video the pane that video is in,
        // the param being its place on the screen, which is another video's
        // once one closes; its lines and their card, in the list window's own
        // coordinates, the card that window's whole client; the line lit and
        // the one pressed; and where the list window stands, in screen
        // pixels (in this window's client with no window).
        // `editMenu`: not a list but the right-click menu of the spin box
        // being typed (spinEdit), its lines fixed when it opened, hung from
        // the pointer at `at` in this window's client.
        struct DropDown {
            int row{-1};
            SettingId id{SettingId::None};
            int param{-1};
            int pane{-1};
            bool editMenu{};
            POINT at{};
            std::vector<PanelMenuItem> items;
            PanelMenuLayout layout{};
            int highlighted{-1};
            int pressed{-1};
            OverlayRect frame{};
        };
        std::optional<DropDown> dropDown;
        // The list's window, owned by this one; painted with this window's
        // Overlay into a chain of its own. `listFramed`: Windows rounds its
        // corners and draws its frame, as Windows 11 does; else the painter
        // draws a hairline round it.
        HWND listWindow{};
        bool listFramed{};
        OverlayScene listScene;
        WindowSurface listSurface;
        // The ring the keys move (AppSettingsKeys.cpp), from Tab until Esc, a
        // press of the mouse or the window put away; none leaves the keys to
        // the player. On the page names, or on one control of the rows. The
        // rows are built again every frame, so its row is found again by what
        // it is (followSettingsRing): its id, label and param, or for a row
        // about one video its id, label and the pane that video is in, as a
        // drag's is (dragPane); the subtitle row by its id and pane alone,
        // as its label is the subtitle's name. `stop` is its place among the
        // rows now, its row -1 for a setting of a page not built yet.
        struct Ring {
            bool onPages{true};
            SettingId id{SettingId::None};
            int param{-1};
            std::wstring label;
            // The pane, and the place that video had when the row was found;
            // for the Selected video header the segment's video.
            int pane{-1};
            int video{-1};
            PanelRingStop stop;
            // The equalizer's band it is on is held: Up and Down change that
            // instead of going on to the next control.
            bool held{};
        };
        std::optional<Ring> ring;
        // Enter or Space down on the ring's control, which acts when the key
        // comes up, and only on what it went down on: the key and all that
        // says what the control is, a button's or a segment's caption too.
        struct RingPress {
            WPARAM key{};
            PanelHitKind kind{PanelHitKind::None};
            SettingId id{SettingId::None};
            int param{-1};
            int pane{-1};
            int part{-1};
            std::wstring label;
            std::wstring caption;
            bool operator==(const RingPress&) const = default;
        };
        std::optional<RingPress> ringPress;
        // The key the ring took last, until it comes up, and whether it goes
        // on acting as it repeats: not once the ring has gone, or has moved
        // off what the key was pressed on. It stays the ring's all the same,
        // so the player never gets the rest of it.
        WPARAM ringKey{};
        bool ringKeyActs{};
        // Where the last click let go, for the double-click that follows it.
        std::optional<RepeatControl> released;
        // The slider the last press took, by its row's id, its part and its
        // param: the only one a double-click sets back to its middle. Kept
        // past the release; every press and putting the window away end it.
        std::optional<RepeatControl> pressedSlider;
        // The last press, in the window or on its header or frame, closed the
        // open list or menu: the second of two quick clicks, which the class
        // makes a double-click, is a press, as after a press one of the
        // player's menus took (menuTookPress_). Only a left double-click
        // reads it; every left press in the window writes it again.
        bool pressClosedList{};
        // The pointer in its client while it is over it; hotSince is when
        // what it lights last changed, for the tooltip's delay.
        POINT pointer{-1, -1};
        bool pointerInside{};
        bool trackingLeave{};
        ULONGLONG hotSince{};
        std::wstring tooltip;
        OverlayRect tooltipAnchor{};
        // A frame being painted: WM_SIZE and WM_PAINT do not paint another
        // inside it.
        bool painting{};
        Overlay overlay;
        OverlayScene scene;
        WindowSurface surface;
    };
    SettingsWindow settingsWindow_;
    // What the settings search finds for `query` (panelSearchQuery) in every
    // tab, each video's card of the Audio and Subtitles tabs among them: a
    // line a setting, its path from its tab, and where it is, in `results`.
    std::vector<PanelRow> buildSettingsSearchRows(const std::wstring& query,
                                                  std::vector<SettingsWindow::SearchResult>& results) const;
    // The ring sent to a setting a search found, once its page is built; the
    // ring round a control of the rows as they stand; and what Enter or
    // Space would press where the ring is, none for nothing.
    void ringOnSettingsResult(const SettingsWindow::SearchResult& target);
    SettingsWindow::Ring settingsRingAt(const PanelRingStop& stop) const;
    std::optional<SettingsWindow::RingPress> settingsRingPressNow(WPARAM key) const;
    int panelDragRow_{-1};
    std::wstring noticeText_;
    ULONGLONG noticeUntil_{};
    // The level the notice shows after its text, 0 to 1; below 0 for none.
    float noticeLevel_{-1.0F};
    // A build is yet to be said, should it be on WARP not chosen
    // (noticeWarpFallbackWhenClear).
    bool warpFallbackNoticeDue_{};
    float uiScale_{1.0F};
    SmartVibranceSettings smartVibrance_;
    std::wstring customShaderPath_;
    // The custom shader file is still the choice but could not be read at the
    // last start or device rebuild; the preset runs until it can be.
    bool customShaderUnloaded_{};
    WINDOWPLACEMENT previousPlacement_{sizeof(WINDOWPLACEMENT)};
    double duration_{};
    SeekBarrier seekBarrier_;
    std::chrono::steady_clock::time_point seekBarrierStarted_{};
    PaneArray<std::chrono::steady_clock::time_point> lastDriftReports_{};
    // The first error of each audio generation is logged once, half a
    // second after it can first be measured.
    struct AudioStartReport {
        std::uint64_t generation{};
        std::chrono::steady_clock::time_point measuredSince{};
        bool reported{};
    };
    PaneArray<AudioStartReport> audioStartReports_{};
    // A pane's audio re-aimed for drift beyond correction, at most every
    // few seconds: a stream whose timestamps never agree with its picture
    // must not be sought again on every frame.
    PaneArray<std::chrono::steady_clock::time_point> lastAudioReaim_{};
    // When the next rebuild may run; a display change brings it forward.
    std::chrono::steady_clock::time_point nextDeviceRecovery_{};
    int deviceRecoveryAttempts_{};
    bool deviceRecoveryPending_{};
    bool deviceRecoveryResume_{};
    double deviceRecoveryPosition_{};
    double deviceRecoveryBrowserPosition_{};
    PaneArray<double> deviceRecoverySourceDurations_{};
    std::chrono::steady_clock::time_point lastPerfReport_{};
    bool perfPlaying_{};
    double frameWaitMs_{};
    PaneArray<std::uint64_t> presentedFrames_{};
    PaneArray<std::uint64_t> lastShownSerial_{};
    PaneArray<std::uint64_t> lastDecodedFrames_{};
    PaneArray<std::uint64_t> lastCapacityWaits_{};
    // Last, so it is destroyed first: it waits for every source it is
    // closing while the audio output and the renderer they use still exist.
    SourceReaper sourceReaper_;
};

}  // namespace quaddeck
