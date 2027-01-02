#include "App.hpp"
#include "AppInternal.hpp"
#include "DarkMode.hpp"
#include "Diagnostics.hpp"
#include "FilePersistence.hpp"
#include "resource.h"

#include <commdlg.h>
#include <commctrl.h>
#include <imm.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <uxtheme.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <locale>
#include <mutex>
#include <sstream>
#include <utility>

namespace quaddeck {

using namespace app_internal;

namespace {
void leaveAutoHideTaskbarEdges(HWND window, RECT& client);
}  // namespace

int App::run(HINSTANCE instance, int showCommand, const std::vector<std::wstring>& initialFiles,
             SingleInstance* singleInstance) {
    // First, so every record after it, a HANG: stack included, is known to
    // come from this binary.
    appendDiagnostic(describeBuild(GetModuleHandleW(nullptr)));
    instance_ = instance;
    singleInstance_ = singleInstance;
    externalOpenReady_ = false;
    // WM_CREATE builds the renderer; the Video tab's choice of renderer and
    // card is read first, so it is built once, as chosen.
    primeVideoOutput();
    if (!initializeWindow(instance, showCommand)) {
        if (singleInstance_) singleInstance_->stopAccepting();
        singleInstance_ = nullptr;
        return 1;
    }
    // From here every frame beats; renderFrame also runs inside menus,
    // dialogs and window drags, so only a window thread that is waiting on
    // something goes silent.
    hangWatchdog_.start(GetCurrentThreadId(), [](const std::string& report) { appendDiagnostic(report); });
    loadAppSettings();
    // Before the sign-in is read: signing in opens the server's folder.
    if (const auto settings = settingsPath(); !settings.empty()) {
        embyImageCacheRoot_ = settings.parent_path() / L"cache" / L"emby-images";
        nvidiaRuntimeRoot_ = settings.parent_path() / L"nvvfx";
    }
    nvidiaRuntimeBeside_ = vfxruntime::besideExecutable();
    useNvidiaRuntime();
    embyLoadAuth();
    loadVideoSets();
    if (!initialFiles.empty()) {
        if (initialFiles.size() == 1 &&
            _wcsicmp(std::filesystem::path(initialFiles[0]).extension().c_str(), L".qdeck") == 0) {
            importVideoSets(initialFiles[0]);
        } else {
            enqueueExternalFiles(initialFiles, {}, true);
        }
    }
    if (singleInstance_) singleInstance_->setWindow(window_);
    externalOpenReady_ = true;
    // Frames are paced by the swap chain rather than by WM_TIMER. A timer
    // message is low priority, coalesces, and cannot resolve finer than the
    // ~15.6ms system tick, so it can never line up with a 60Hz refresh; the
    // frame-latency object signals exactly when the swap chain wants another
    // frame. Waiting on it here, outside the device lock, is what lets the
    // renderer present with vsync without stalling the decoders.
    MSG message{};
    bool running = true;
    while (running) {
        const HANDLE waitable = renderer_.frameLatencyWaitableObject();
        const DWORD handleCount = waitable ? 1u : 0u;
        const auto waitStarted = std::chrono::steady_clock::now();
        const DWORD waitResult = MsgWaitForMultipleObjectsEx(
            handleCount, &waitable, kFrameWaitTimeoutMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        // Idle time is headroom: when it collapses, the frame loop has stopped
        // keeping up with the display rather than waiting on it.
        frameWaitMs_ += std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - waitStarted).count();
        // WAIT_TIMEOUT also renders: without a waitable swap chain it is the
        // only pacing available, and with one it keeps the clock, the seek
        // barrier and the audio handoff advancing if presentation ever stalls.
        if ((handleCount > 0 && waitResult == WAIT_OBJECT_0) || waitResult == WAIT_TIMEOUT) {
            renderFrame();
        }
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                running = false;
                break;
            }
            // Route these application-wide gestures here so they work
            // whichever HWND has focus.
            if (takeFullscreenAltKey(message)) continue;
            if (message.message == WM_MOUSEWHEEL) {
                // The window asking to delete holds the player: the wheel
                // scrolls it while the pointer is on it, and is nothing
                // anywhere else -- not the volume of a player it holds.
                if (embyDeleteWindow_.open) {
                    if (pointerOverEmbyDeleteWindow(message.pt)) {
                        scrollEmbyDeleteWindow(GET_WHEEL_DELTA_WPARAM(message.wParam));
                    }
                    continue;
                }
                // An open drop-down holds the sheet still under it, and
                // scrolls itself where a short window cut it.
                if (panelMenu_) {
                    scrollPanelMenu(GET_WHEEL_DELTA_WPARAM(message.wParam));
                    continue;
                }
                // A settings drop-down's list, open in a window of its own,
                // takes the wheel wherever the pointer is, as a Windows combo
                // box's does.
                if (settingsWindow_.dropDown) {
                    scrollSettingsWindow(GET_WHEEL_DELTA_WPARAM(message.wParam));
                    continue;
                }
                // Over the sync panel it steps the offset of the video whose
                // row it is on.
                if (syncPanel_) {
                    POINT local = message.pt;
                    ScreenToClient(videoWindow_, &local);
                    if (syncPanelWheel(local, GET_WHEEL_DELTA_WPARAM(message.wParam))) continue;
                }
                // Over the settings window the wheel scrolls its tab, whichever
                // of the two windows has the keys.
                if (pointerOverSettingsWindow(message.pt)) {
                    scrollSettingsWindow(GET_WHEEL_DELTA_WPARAM(message.wParam));
                    continue;
                }
                // The wheel scrolls the sheet while the pointer is on it and
                // is the volume control everywhere else on the player.
                POINT local = message.pt;
                ScreenToClient(videoWindow_, &local);
                const PanelHit hit = panelHitAt(local);
                if (hit.kind != PanelHitKind::None && hit.kind != PanelHitKind::Outside) {
                    scrollSettingsPanel(GET_WHEEL_DELTA_WPARAM(message.wParam));
                } else {
                    adjustVolumeFromWheel(GET_WHEEL_DELTA_WPARAM(message.wParam));
                }
                continue;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    hangWatchdog_.stop();
    externalOpenReady_ = false;
    if (singleInstance_) {
        singleInstance_->setWindow(nullptr);
        singleInstance_->stopAccepting();
        singleInstance_ = nullptr;
    }
    return static_cast<int>(message.wParam);
}

void App::renderFrame() {
    lastRenderTick_ = GetTickCount64();
    hangWatchdog_.beat();
    tick();
    updateAutoHideControls();
    updateDockAnimation();
}

bool App::initializeWindow(HINSTANCE instance, int showCommand) {
    // Before any window or menu exists: the mode is read when a menu is created.
    enableDarkPopupMenus();
    HICON appIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_QUADDECK));
    if (!appIcon) appIcon = LoadIconW(nullptr, IDI_APPLICATION);
    const auto black = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    if (!registerWindowClass(instance, kWindowClass, &App::windowProc, CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS, black,
                             appIcon) ||
        !registerWindowClass(instance, kVideoWindowClass, &App::videoWindowProc,
                             CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS, black)) {
        return false;
    }
    // Created hidden on purpose: WS_VISIBLE paints the frame before the dark
    // attribute can be applied, and the light title bar it draws then survives
    // the change -- which is why the window wore a light frame over a black
    // client area.
    // WM_CREATE builds the controls, so the scale has to be known before
    // the window exists; the system DPI is the primary monitor's.
    uiScale_ = static_cast<float>(windowDpi(nullptr)) / 96.0F;
    window_ = CreateWindowExW(
        0, kWindowClass, L"QuadDeck",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, dp(1440), dp(900),
        nullptr, nullptr, instance, this);
    if (!window_) {
        return false;
    }
    darkCaptionlessFrame(window_);
    // A secondary monitor with its own DPI: re-derive before the first paint.
    if (windowDpi(window_) != static_cast<unsigned>(std::lround(uiScale_ * 96.0F))) {
        applyDpi(windowDpi(window_));
    }
    ShowWindow(window_, showCommand);
    UpdateWindow(window_);
    return true;
}

LRESULT CALLBACK App::windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    App* app = windowApp(window, message, lParam);
    if (!app) return DefWindowProcW(window, message, wParam, lParam);
    if (message == WM_NCCREATE) app->window_ = window;
    return app->handleMessage(message, wParam, lParam);
}

LRESULT CALLBACK App::videoWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    App* app = windowApp(window, message, lParam);
    if (!app) return DefWindowProcW(window, message, wParam, lParam);
    if (message == WM_NCCREATE) app->videoWindow_ = window;
    return app->handleVideoMessage(message, wParam, lParam);
}

LRESULT App::handleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_NCCALCSIZE: {
        // No title bar: the caption is drawn over the video instead.
        if (const LRESULT result = captionlessClientArea(window_, wParam, lParam); result != 0) return result;
        const auto style = GetWindowLongPtrW(window_, GWL_STYLE);
        if ((style & WS_CAPTION) == WS_CAPTION && IsZoomed(window_)) {
            // A maximized window hangs its frame off the monitor on every
            // side; the default pulled the other three in, not the top.
            RECT* client = ncCalcSizeClient(wParam, lParam);
            client->top += resizeFrameThickness(windowDpi(window_));
            leaveAutoHideTaskbarEdges(window_, *client);
        }
        return 0;
    }
    case WM_NCHITTEST: {
        // The sides and the bottom are Windows' own frame; the top is ours.
        const LRESULT standard = DefWindowProcW(window_, message, wParam, lParam);
        if (standard != HTCLIENT) return standard;
        return frameHitTest({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
    }
    case WM_CREATE:
        DragAcceptFiles(window_, TRUE);
        videoWindow_ = CreateWindowExW(
            0, kVideoWindowClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
            0, 0, 16, 16, window_, nullptr, instance_, this);
        if (!videoWindow_) return -1;
        DragAcceptFiles(videoWindow_, TRUE);
        if (!renderer_.initialize(videoWindow_)) {
            MessageBoxA(window_, renderer_.error().c_str(), "D3D11 initialization failed", MB_ICONERROR);
            return -1;
        }
        noticeWarpFallbackWhenClear();
        startAudioOutput();
        createControls();
        controlsLastInteraction_ = GetTickCount64();
        pointerLastMoved_ = controlsLastInteraction_;
        GetCursorPos(&lastPointerScreen_);
        SetTimer(window_, kRenderTimer, 15, nullptr);
        return 0;
    case WM_DPICHANGED: {
        applyDpi(HIWORD(wParam));
        // Going into or out of fullscreen on a display of another DPI sends
        // this from inside the move, before fullscreen_ says which way it
        // went; the rectangle that move asked for is the one wanted.
        if (placingWindow_) return 0;
        // Fullscreen covers its monitor whatever the DPI; Windows' rectangle
        // is the window scaled, which would leave it short or overhanging.
        if (fullscreen_) {
            placeFullscreen();
        } else if (const auto* suggested = reinterpret_cast<const RECT*>(lParam)) {
            SetWindowPos(window_, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }
    case WM_SIZE:
        // A minimized client is empty. Laid out at that size, the panes would
        // tell their software decoders they are a pixel across, and frames
        // scaled down to an eighth would show blurred on restore; the layout
        // the window had stays until it comes back.
        if (wParam != SIZE_MINIMIZED) layoutControls(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_DISPLAYCHANGE:
        // A lost GPU tends to come back with a display change -- a driver
        // finishing its install, a dock or a GPU plugged back in -- so a
        // pending rebuild does not wait out its backoff. The renderer looks
        // at the display on the next frame: it may have gone in or out of HDR.
        nextDeviceRecovery_ = {};
        renderer_.noteDisplayChange();
        // Cards and displays may have come or gone: the Video tab lists them
        // again, a chosen card back now is used, and fullscreen covers its
        // monitor as it now is, or the window's own if that one has gone.
        refreshVideoDevices();
        reclaimVideoAdapter();
        if (fullscreen_) placeFullscreen();
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_TIMER:
        if (wParam == kSettingsSaveTimer) {
            flushScheduledAppSettingsSave();
            return 0;
        }
        // Popup menus, common dialogs and window drag/resize run their own
        // modal message loop, so the main loop stops pacing frames and video
        // would freeze for as long as a menu is open. This timer covers those
        // stretches and stands down as soon as the main loop is pumping again.
        if (wParam == kRenderTimer &&
            GetTickCount64() - lastRenderTick_ >= kModalRenderFallbackMs) {
            renderFrame();
        }
        return 0;
    case WM_DROPFILES:
        onDrop(reinterpret_cast<HDROP>(wParam), -1);
        return 0;
    case WM_KEYDOWN: {
        // A Space a drop-down took has had its character by now.
        menuSpaceTaken_ = false;
        // A keyboard's media, volume and browser keys are application
        // commands; what the player does with one is under WM_APPCOMMAND.
        // The key down goes on to the default handler, which is where
        // Windows can make the command of it: kept here, Next track might
        // never arrive and the volume keys might not reach the system. A
        // held media step or toggle is dropped, as a held Page Down is.
        if (wParam >= VK_BROWSER_BACK && wParam <= VK_LAUNCH_APP2) {
            if ((lParam & (1LL << 30)) && wParam >= VK_MEDIA_NEXT_TRACK && wParam <= VK_MEDIA_PLAY_PAUSE) return 0;
            return DefWindowProcW(window_, message, wParam, lParam);
        }
        // Alt is down with a key here only beside Ctrl; alone it makes
        // WM_SYSKEYDOWN.
        const bool alt = keyHeld(VK_MENU);
        // A key box of the Keys tab waiting for a key takes the next one,
        // whatever it does now.
        if (capturingKey()) {
            captureKey(wParam, lParam, alt);
            return 0;
        }
        // An open drop-down has the keyboard, as a Windows menu does: the
        // arrows, Enter and Escape are its own, every other key nothing.
        if (panelMenu_) {
            panelMenuKey(wParam);
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            if (syncPanel_ && settingsOpen_ && fieldTyping() == TextFieldId::None) {
                closeSettingsPanel();
                return 0;
            }
            if (syncPanel_ && !settingsOpen_) {
                closeSyncPanel();
                return 0;
            }
        }
        // A text box, while it is typed into, has every key before the
        // shortcuts but a function key of the settings or the list: a
        // letter, a space or an arrow is text there, and a held one repeats.
        if (fieldTyping() != TextFieldId::None && !keyChordLeavesTextBox(keyBindings_, keyChordOf(wParam, alt))) {
            fieldKey(wParam, keyHeld(VK_CONTROL), keyHeld(VK_SHIFT));
            return 0;
        }
        runShortcut(wParam, lParam, alt);
        return 0;
    }
    case WM_CHAR:
        // The space of a Space that chose in a drop-down comes after the menu
        // has closed; it is not typed into a box the choice may have focused.
        if (menuSpaceTaken_ && wParam == L' ') {
            menuSpaceTaken_ = false;
            return 0;
        }
        if (!panelMenu_) fieldCharacter(static_cast<wchar_t>(wParam));
        return 0;
    // An input method's composition, drawn by the text box itself while
    // it is typed into. Anywhere else the input method is off
    // (fieldSyncIme); what still comes is Windows' to show.
    case WM_IME_SETCONTEXT:
        if (fieldTyping() != TextFieldId::None) lParam &= ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW);
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_IME_STARTCOMPOSITION:
        if (fieldTyping() == TextFieldId::None) return DefWindowProcW(window_, message, wParam, lParam);
        fieldImeStart();
        return 0;
    case WM_IME_COMPOSITION:
        if (fieldTyping() == TextFieldId::None) return DefWindowProcW(window_, message, wParam, lParam);
        fieldImeComposition(lParam);
        return 0;
    case WM_IME_ENDCOMPOSITION:
        if (fieldTyping() == TextFieldId::None) return DefWindowProcW(window_, message, wParam, lParam);
        fieldImeEnd();
        return 0;
    case WM_SETFOCUS:
        keyboardFocus_ = true;
        fieldSyncIme();
        fieldPlaceIme();
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_KILLFOCUS:
        fieldLostKeyboard();
        // A key box stops waiting when the keyboard goes elsewhere.
        keyCapture_.reset();
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_SYSKEYDOWN: {
        // Alt closes an open drop-down, as it does a Windows menu, and the
        // sync panel.
        closePanelMenu();
        closeSyncPanel();
        // Bit 29 says Alt is down with the key; F10 comes here without it.
        // A key taken here -- by a waiting key box or as a shortcut, held
        // or not -- has its character message follow, which is dropped:
        // whatever the keyboard layout makes of the key, it is this key's.
        // Windows' own chords, Alt+F4 and Alt+Space, still reach Windows.
        const bool alt = (lParam & (1LL << 29)) != 0;
        if (capturingKey() ? captureKey(wParam, lParam, alt) : runShortcut(wParam, lParam, alt)) {
            altCharTaken_ = true;
            return 0;
        }
        altCharTaken_ = false;
        return DefWindowProcW(window_, message, wParam, lParam);
    }
    case WM_SYSCHAR:
        // The character of an Alt key taken above: there is no menu bar to
        // look it up in, and the default would only beep.
        if (altCharTaken_) {
            altCharTaken_ = false;
            return 0;
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_SYSCOMMAND:
        // Alt let go on its own asks for the menu bar, and the window has
        // none: the next key would go to an invisible system menu instead
        // of the player. The default handler cannot tell an Alt that was
        // part of a subtitle key -- those never reach it -- from one
        // pressed alone. Alt+Space still opens the system menu: that
        // request carries the space.
        if ((wParam & 0xFFF0) == SC_KEYMENU && lParam == 0) return 0;
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_MOUSEWHEEL: {
        POINT local{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (videoWindow_) ScreenToClient(videoWindow_, &local);
        if (panelMenu_) scrollPanelMenu(GET_WHEEL_DELTA_WPARAM(wParam));
        else if (!syncPanelWheel(local, GET_WHEEL_DELTA_WPARAM(wParam))) {
            adjustVolumeFromWheel(GET_WHEEL_DELTA_WPARAM(wParam));
        }
        return 0;
    }
    // A press on the frame or the caption's strip, which Windows handles,
    // only closes an open drop-down, as one off a Windows menu does: it
    // does not move, size or maximise the window under it.
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
    case WM_NCRBUTTONDOWN:
    case WM_NCMBUTTONDOWN:
        if (panelMenu_ || syncPanel_) {
            closePanelMenu();
            closeSyncPanel();
            ncRightUpTaken_ = message == WM_NCRBUTTONDOWN;
            return 0;
        }
        ncRightUpTaken_ = false;
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_NCRBUTTONUP:
        if (std::exchange(ncRightUpTaken_, false)) return 0;
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_APPCOMMAND:
        switch (GET_APPCOMMAND_LPARAM(lParam)) {
        case APPCOMMAND_MEDIA_PLAY_PAUSE:
            togglePlayback();
            return TRUE;
        case APPCOMMAND_MEDIA_PLAY:
            if (!playbackIntended()) togglePlayback();
            return TRUE;
        case APPCOMMAND_MEDIA_PAUSE:
            if (playbackIntended()) togglePlayback();
            return TRUE;
        case APPCOMMAND_MEDIA_STOP:
            stopPlayback();
            return TRUE;
        // Next and previous track are Page Down and Page Up. An open
        // drop-down closes first: a pane's menu lists the subtitles and
        // tracks of the video being replaced.
        case APPCOMMAND_MEDIA_NEXTTRACK:
            closePanelMenu();
            openAdjacentFile(1);
            return TRUE;
        case APPCOMMAND_MEDIA_PREVIOUSTRACK:
            closePanelMenu();
            openAdjacentFile(-1);
            return TRUE;
        default:
            break;
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_ACTIVATE:
        // Back from another program -- the server's own client, where
        // something may just have been watched or changed; back from the
        // settings window is not. Going to either closes an open drop-down,
        // as it does a Windows menu.
        if (LOWORD(wParam) != WA_INACTIVE) {
            if (!settingsWindow_.window || reinterpret_cast<HWND>(lParam) != settingsWindow_.window) {
                embyWantRefresh();
            }
        } else {
            closePanelMenu();
            closeSyncPanel();
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_ENABLE:
        // A modal dialog over the player holds the settings window too.
        if (settingsWindow_.window) EnableWindow(settingsWindow_.window, wParam ? TRUE : FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_DESTROY:
        externalOpenReady_ = false;
        if (singleInstance_) {
            singleInstance_->setWindow(nullptr);
            singleInstance_->stopAccepting();
        }
        externalOpenBatches_.clear();
        KillTimer(window_, kRenderTimer);
        KillTimer(window_, kSettingsSaveTimer);
        updateKeepAwake(true);
        settingsSavePending_ = false;
        // A write on the writer's thread finishes first; the state saved
        // here is newer than any it holds.
        if (settingsWriter_) settingsWriter_->finish();
        if (!saveAppSettings()) appendDiagnostic("Could not save application settings");
        embyReportStoppedAtExit();
        emby_.drain(1500);
        retireAllSources();
        // As before, the window waits here for every source to close.
        sourceReaper_.drain();
        audioDevices_.stop();
        if (cursorHidden_) { ShowCursor(TRUE); cursorHidden_ = false; }
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window_, message, wParam, lParam);
    }
}

namespace {

// An auto-hide taskbar comes up when the pointer reaches its edge of the
// monitor. A maximized window reaching that edge too would keep it hidden
// for good, so the client stops two pixels short of it.
void leaveAutoHideTaskbarEdges(HWND window, RECT& client) {
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    constexpr LONG kReveal = 2;
    for (const UINT edge : {ABE_TOP, ABE_LEFT, ABE_BOTTOM, ABE_RIGHT}) {
        APPBARDATA bar{sizeof(bar)};
        bar.uEdge = edge;
        bar.rc = monitor.rcMonitor;
        if (!SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &bar)) continue;
        switch (edge) {
        case ABE_TOP: if (client.top <= monitor.rcMonitor.top) client.top += kReveal; break;
        case ABE_LEFT: if (client.left <= monitor.rcMonitor.left) client.left += kReveal; break;
        case ABE_BOTTOM: if (client.bottom >= monitor.rcMonitor.bottom) client.bottom -= kReveal; break;
        case ABE_RIGHT: if (client.right >= monitor.rcMonitor.right) client.right -= kReveal; break;
        default: break;
        }
    }
}

}  // namespace

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif


void App::onDrop(HDROP drop, int targetPane, int pointerPane) {
    const UINT count = std::min<UINT>(
        static_cast<UINT>(kMaxPanes), DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0));
    std::vector<std::wstring> files;
    // A subtitle file is not another video: dropped on a video it becomes
    // that video's subtitles.
    std::wstring subtitle;
    // Nor is a list of video sets: it is added to the sets, as one given to
    // a launch is. Until 2026-12-05 it was opened as a video, which failed
    // in a new cell or, the five full, in place of the one under the pointer.
    std::vector<std::wstring> setLists;
    for (UINT index = 0; index < count; ++index) {
        const UINT length = DragQueryFileW(drop, index, nullptr, 0);
        std::wstring path(length + 1, L'\0');
        DragQueryFileW(drop, index, path.data(), length + 1);
        path.resize(length);
        if (isSessionFile(path)) {
            setLists.push_back(std::move(path));
        } else if (isSubtitleFile(path)) {
            if (subtitle.empty()) subtitle = std::move(path);
        } else {
            files.push_back(std::move(path));
        }
    }
    DragFinish(drop);
    for (const auto& list : setLists) importVideoSets(list);
    if (!files.empty() && !anyPaneLoaded()) {
        // Nothing is open, so these are the deck and its time starts with
        // them, as with Open: the clock may have run on since the last video
        // was closed, and they opened where it was, past their own ends.
        // And as with Open they start playing (the human, 2026-12-05):
        // loadFiles leaves the deck paused at zero; this is Space's start.
        loadFiles(files);
        togglePlayback();
    } else if (!files.empty()) {
        // Dropped with its video, a subtitle of the same name is found
        // beside it as any other would be.
        addFiles(files, targetPane);
    } else if (!subtitle.empty()) {
        const int pane = pointerPane >= 0 && paneLogicallyLoaded(static_cast<std::size_t>(pointerPane))
            ? pointerPane : subtitlePane();
        if (pane >= 0) addSubtitleFile(static_cast<std::size_t>(pane), subtitle);
        else showNotice(L"Open a video first, then drop its subtitles on it");
    }
}

// Periodic performance report.
//
// The question this exists to answer is which of three things limits playback:
// the decoders, the per-frame format conversion, or the single mutex the
// decoders and the renderer share. Each is measured separately so their
// contributions to playback latency can be distinguished.
//
// Reading the numbers: presented/s well below decoded/s means frames are being
// produced and thrown away, so the renderer is the limit. decoded/s below the
// source frame rate with the queue sitting empty means the decoder is the
// limit. A queue sitting at capacity means the decoder has headroom and is
// being throttled on purpose. Large lockwait means the renderer spends its
// time queued behind decoders rather than working, which points at the shared
// context rather than at either party.
//
// A window covers playback only. Paused time averaged into the rates made
// windows of tens of minutes read as a slow player, so each start of
// playback begins a new window and drops what the pause gathered. A
// synchronized seek parks the clock but means to play on, and its preroll is
// what the lock figures are for, so it counts as playing.
void App::reportPerformance() {
    const auto now = std::chrono::steady_clock::now();
    const bool playing = clock_.isPlaying() || (seekBarrier_.active() && seekBarrier_.resume());
    const bool started = playing && !perfPlaying_;
    perfPlaying_ = playing;
    if (!playing) return;
    if (started) {
        // Once per start: takeStats takes the device mutex the decoders use.
        lastPerfReport_ = now;
        renderer_.takeStats();
        frameWaitMs_ = 0.0;
        presentedFrames_.fill(0);
        for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
            const bool ready = sources_[pane] && sources_[pane]->ready();
            lastDecodedFrames_[pane] = ready ? sources_[pane]->videoFramesDecoded() : 0;
            lastCapacityWaits_[pane] = ready ? sources_[pane]->videoCapacityWaits() : 0;
        }
        return;
    }
    const double elapsed = std::chrono::duration<double>(now - lastPerfReport_).count();
    if (elapsed < kPerformanceReportSeconds) return;
    lastPerfReport_ = now;

    const auto stats = renderer_.takeStats();
    const auto frames = static_cast<double>(std::max<std::uint64_t>(1, stats.frames));
    const double waited = frameWaitMs_;
    frameWaitMs_ = 0.0;

    std::ostringstream summary;
    summary << std::fixed << std::setprecision(2)
            << "Perf window=" << elapsed << "s presented=" << stats.frames / elapsed
            << "/s idle=" << waited / frames
            << "ms lockwait=" << stats.lockWaitMs / frames
            << "ms convert=" << stats.convertMs / frames
            << "ms draw=" << stats.drawMs / frames
            << "ms present=" << stats.presentMs / frames
            << "ms gpuwait=" << stats.gpuWaitMs / frames
            << "ms held=" << stats.lockHeldMs / frames << "ms";
    if (rtxVideo_.frameGeneration || rtxVideo_.aiDenoise) {
        summary << " vfg=" << stats.vfgFrames << " denoised=" << stats.denoisedFrames
                << " vfxMisses=" << stats.vfxMisses;
    }
    appendDiagnostic(summary.str());

    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        if (!sources_[pane] || !sources_[pane]->ready()) {
            // Frames a pane showed while it had no ready source belong to no
            // line: kept, the next line divided several windows' worth by one.
            // Its next source's counts start from zero (see retireSource).
            presentedFrames_[pane] = 0;
            lastDecodedFrames_[pane] = 0;
            lastCapacityWaits_[pane] = 0;
            continue;
        }
        const std::uint64_t decoded = sources_[pane]->videoFramesDecoded();
        const std::uint64_t waits = sources_[pane]->videoCapacityWaits();
        // retireSource zeroes the snapshot, so a source replaced inside the
        // window is counted from its start; this guards the counts anyway.
        const std::uint64_t decodedDelta = decoded >= lastDecodedFrames_[pane] ? decoded - lastDecodedFrames_[pane] : decoded;
        const std::uint64_t waitsDelta = waits >= lastCapacityWaits_[pane] ? waits - lastCapacityWaits_[pane] : waits;
        std::ostringstream line;
        line << std::fixed << std::setprecision(2)
             << "Perf pane=" << (pane + 1)
             << " decoded=" << static_cast<double>(decodedDelta) / elapsed
             << "/s shown=" << (presentedFrames_[pane]) / elapsed
             << "/s queue=" << sources_[pane]->queuedVideoFrames()
             << "/" << sources_[pane]->videoQueueCapacity()
             << " throttled=" << static_cast<double>(waitsDelta) / elapsed << "/s";
        const auto cache = sources_[pane]->cacheStats();
        if (cache.enabled) {
            line << " cache_mb=" << cache.residentBytes / (1024.0 * 1024)
                 << " ahead_s=" << cache.aheadSeconds << " hits=" << cache.hits
                 << " misses=" << cache.misses << " retries=" << cache.retries;
        }
        appendDiagnostic(line.str());
        lastDecodedFrames_[pane] = decoded;
        lastCapacityWaits_[pane] = waits;
        presentedFrames_[pane] = 0;
    }
}

// A driver reset, a GPU hang or a TDR invalidates the device and everything
// built on it. Rebuilding the renderer alone is not enough: FFmpeg's D3D11VA
// contexts and every decoded surface belong to the dead device too, so the
// sources have to be released before it and reopened after.
void App::recoverLostDevice() {
    const auto now = std::chrono::steady_clock::now();
    if (now < nextDeviceRecovery_) return;
    ++deviceRecoveryAttempts_;
    const auto delay = deviceRecoveryDelay(deviceRecoveryAttempts_);
    nextDeviceRecovery_ = now + delay;
    appendDiagnostic("Device lost; rebuilding renderer and sources, attempt " +
                     std::to_string(deviceRecoveryAttempts_));

    if (!deviceRecoveryPending_) {
        // A failed first rebuild leaves the renderer latched as lost and will
        // re-enter here. Preserve the state from before that first attempt;
        // sampling the already parked clock on a retry would lose the user's
        // playing intent and make a successful recovery look like a pause.
        if (const int reference = linkedBrowserReferencePane(); reference >= 0) {
            deviceRecoveryBrowserPosition_ = currentSourceTime(static_cast<std::size_t>(reference));
        } else {
            deviceRecoveryBrowserPosition_ = clock_.position();
        }
        for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
            deviceRecoverySourceDurations_[pane] = sources_[pane] ? sources_[pane]->duration() : 0.0;
        }
        deviceRecoveryPending_ = true;
        deviceRecoveryPosition_ = clock_.position();
        deviceRecoveryResume_ =
            clock_.isPlaying() || (seekBarrier_.active() && seekBarrier_.resume());
        cancelSeekBarrier();
        clock_.pause();
        clock_.setSlew(1.0);
        audio_.pause();
        retireAllSources();
    }

    // The overlay's Direct2D device holds the D3D device it was made on, and
    // with it the old swap chain; it is made again below once there is a
    // new device.
    // Sources still closing hold the device through their decoders: the old
    // device is let go, and a new swap chain allowed, only once they are gone.
    sourceReaper_.drain();
    overlay_.releaseDeviceResources();
    // The settings window's chains and painter too; it paints again on the
    // new device when there is one (renderSettingsWindow).
    settingsWindow_.surface.release();
    settingsWindow_.listSurface.release();
    settingsWindow_.overlay.releaseDeviceResources();
    // And the window asking to delete, which stays up and answers meanwhile.
    embyDeleteWindow_.surface.release();
    embyDeleteWindow_.overlay.releaseDeviceResources();
    if (!renderer_.recover(videoWindow_)) {
        appendDiagnostic("Device recovery failed: " + renderer_.error() + "; next attempt in " +
                         std::to_string(delay.count()) + " s");
        updateTitle();
        return;
    }
    const double position = deviceRecoveryPosition_;
    const bool wasPlaying = deviceRecoveryResume_;
    deviceRecoveryPending_ = false;
    deviceRecoveryResume_ = false;
    deviceRecoveryPosition_ = 0.0;
    deviceRecoveryAttempts_ = 0;
    nextDeviceRecovery_ = {};

    // The compiled shader and its constant buffers went with the old device.
    restoreShader();
    renderer_.setSmartVibranceSettings(smartVibrance_);
    if (!overlay_.initialize(renderer_.device())) {
        appendDiagnostic("Direct2D overlay unavailable after device recovery");
    }

    for (std::size_t pane = 0; pane < paths_.size(); ++pane) {
        if (!paths_[pane].empty()) openSource(pane, paths_[pane], false);
    }
    seekAbsolute(position);
    if (wasPlaying) togglePlayback();
    updateTitle();
    updateControls();
    // Once no notice is up -- a shader file not loaded, "Playing" -- so that
    // it and they do not hide one another.
    noticeWarpFallbackWhenClear();
    appendDiagnostic("Device recovery complete");
}

// Trim the master clock so it follows the audio hardware rather than
// steady_clock. The first usable selected pane is the reference, but every
// selected voice is measured and logged. Each has its playback timeline advanced here,
// or the non-reference voices in a multi-audio mix would retain one
// bookkeeping span per submitted buffer for the entire playback session; and
// a voice that has come apart from its picture by more than the slew may
// correct is sought again on its own, whichever pane it is.
void App::updateAudioDriftCorrection(double timelinePosition) {
    if (seekBarrier_.active() || !clock_.isPlaying()) {
        clock_.setSlew(1.0);
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    bool haveReference = false;
    std::size_t referencePane = 0;
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        if (!audioPaneEnabled(pane)) continue;
        const double audioSeconds = audio_.playbackPosition(pane);
        const bool queuedAudio = audio_.hasQueuedAudio(pane);
        if (!sources_[pane] || !sources_[pane]->ready() ||
            sourcePaused_[pane] || !sources_[pane]->hasAudioStream() ||
            !queuedAudio || audioSeconds < 0.0 ||
            !shouldOutputAudio(pane, timelinePosition, true)) continue;
        const double expected = mappedSourceTime(pane, timelinePosition);
        const auto error = audioDriftError(audioSeconds, expected, playbackRates_[pane]);
        reportAudioStart(pane, audioSeconds, expected, now);
        if (audioNeedsReaim(error)) {
            // A repeat or loop that has just wrapped is sought again below,
            // with its picture.
            const bool wrapping = lastVideoMappedTimes_[pane] >= 0.0 &&
                                  expected + 0.020 < lastVideoMappedTimes_[pane];
            if (!wrapping) reaimDriftedAudio(pane, audioSeconds, expected, now);
            continue;
        }
        const bool reference = !haveReference;
        ClockSlew correction;
        if (reference) {
            correction = audioDriftSlew(audioSeconds, expected, playbackRates_[pane]);
            clock_.setSlew(correction.factor);
            haveReference = true;
            referencePane = pane;
        }

        // Drift is only observable over long playback, so leave a trail that
        // makes it checkable after the fact instead of by eye. Every heard
        // pane gets one, each on its own throttle: the slew follows the
        // reference alone, so another pane's line is the only sign of how
        // far its sound is from its picture.
        if (error && now - lastDriftReports_[pane] >= std::chrono::seconds(30)) {
            lastDriftReports_[pane] = now;
            std::ostringstream message;
            message << "Audio drift pane=" << (pane + 1) << std::fixed
                    << std::setprecision(4)
                    << " audio=" << audioSeconds << " clock=" << expected
                    << " error_ms=" << (audioSeconds - expected) * 1000.0;
            if (reference) message << " slew=" << correction.factor;
            else message << " uncorrected; slew follows pane=" << (referencePane + 1);
            appendDiagnostic(message.str());
        }
    }
    if (!haveReference) clock_.setSlew(1.0);
}

// What a seek, an item swap or an audio switch left a pane's sound at against
// its picture: once per audio generation, half a second into its playing,
// when the start alignment has had its say and the slew not yet much of one.
void App::reportAudioStart(std::size_t pane, double audioSeconds, double expected,
                           std::chrono::steady_clock::time_point now) {
    auto& report = audioStartReports_[pane];
    const std::uint64_t generation = sources_[pane]->audioDecodeStatus().generation;
    if (report.generation != generation) {
        report = {generation, now, false};
        return;
    }
    if (report.reported || now - report.measuredSince < std::chrono::milliseconds(500)) return;
    report.reported = true;
    std::ostringstream message;
    message << "Audio start pane=" << (pane + 1) << std::fixed << std::setprecision(4)
            << " audio=" << audioSeconds << " clock=" << expected
            << " error_ms=" << (audioSeconds - expected) * 1000.0;
    appendDiagnostic(message.str());
}

// The pane's audio is sought again to where its picture is, with the clock
// left running: the source starts the new generation where the clock has got
// to by the time it is decoded, so the re-aim lands in step.
void App::reaimDriftedAudio(std::size_t pane, double audioSeconds, double expected,
                            std::chrono::steady_clock::time_point now) {
    if (now - lastAudioReaim_[pane] < std::chrono::seconds(10)) return;
    lastAudioReaim_[pane] = now;
    sources_[pane]->setAudioEnabled(false);
    const auto generation = sources_[pane]->requestAudioSeek(expected);
    audio_.flush(pane, generation);
    sources_[pane]->setAudioEnabled(true);
    audio_.setRate(pane, static_cast<float>(playbackRates_[pane]));
    audio_.play(pane);
    std::ostringstream message;
    message << "Audio drift pane=" << (pane + 1) << std::fixed << std::setprecision(4)
            << " audio=" << audioSeconds << " clock=" << expected
            << " error_ms=" << (audioSeconds - expected) * 1000.0
            << " beyond correction; audio sought again, generation=" << generation;
    appendDiagnostic(message.str());
}

// Software decoding scales frames on the CPU before upload, so each decoder
// needs to know how large its pane currently is. The hardware path derives the
// same figure inside the renderer, where the cell geometry already lives.
void App::publishPreferredSizes(const PaneArray<float>& aspects) {
    RECT client{};
    if (!videoWindow_ || !GetClientRect(videoWindow_, &client)) return;
    const float width = static_cast<float>(std::max(1L, client.right));
    const float height = static_cast<float>(std::min<LONG>(
        std::max(1L, client.bottom), std::max(1U, contentHeight_)));
    const auto cells = currentLayoutCells(width, height, aspects);
    const auto views = shownViews();
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        if (!sources_[pane] || cells[pane].width <= 0 || cells[pane].height <= 0) continue;
        const float zoom = std::clamp(views[pane].zoom, 1.0F, 4.0F);
        sources_[pane]->setPreferredSize(
            static_cast<int>(std::lround(cells[pane].width * zoom)),
            static_cast<int>(std::lround(cells[pane].height * zoom)));
    }
}

// Windows counts the keyboard and the pointer, not a video: left alone it
// turns the screen off, starts the screen saver or sleeps in the middle of
// one. The request belongs to the thread that made it and lasts until that
// thread changes it, so it is made here, on the window's thread, and only
// when what the deck needs has changed.
void App::updateKeepAwake(bool release) {
    const KeepAwake wanted = release ? KeepAwake::None
        : keepAwakeFor(playbackIntended(), duration_, window_ && IsIconic(window_));
    if (wanted == keptAwake_) return;
    keptAwake_ = wanted;
    EXECUTION_STATE state = ES_CONTINUOUS;
    if (wanted != KeepAwake::None) state |= ES_SYSTEM_REQUIRED;
    if (wanted == KeepAwake::Display) state |= ES_DISPLAY_REQUIRED;
    SetThreadExecutionState(state);
}

void App::tick() {
    expireNotice(GetTickCount64());
    embyTick();
    mainQueue_->drain();
    if (externalOpenReady_) {
        drainExternalRequests();
        processExternalFiles();
    }
    adoptEmbeddedSubtitles();
    serviceAudioOutput();
    double readyDuration = 0.0;
    bool sourceOpening = false;
    for (std::size_t index = 0; index < sources_.size(); ++index) {
        const auto& source = sources_[index];
        if (source && source->ready()) {
            readyDuration = std::max(readyDuration, timelineDuration(
                source->duration(), startDelays_[index], syncAdjustments_[index], playbackRates_[index]));
        } else if (paneOpening(index)) {
            sourceOpening = true;
        }
    }
    duration_ = stableTimelineDuration(duration_, readyDuration, sourceOpening);
    updateKeepAwake();

    // openSource must issue a provisional seek before FFmpeg has discovered
    // the duration. Once that duration arrives, Independent auto-repeat may
    // map the same master position to a different local cycle. Correct it
    // exactly once, including while globally paused. A synchronized barrier
    // owns its recorded generations, so never replace just one of them:
    // rebuild the whole barrier as each duration-dependent mapping settles.
    // This can restart it a few times during a multi-file open, but prevents an
    // older raw-target generation from releasing the clock in between.
    //
    // The two targets are taken at different instants: the provisional one
    // when the open began, the settled one at the clock now. So while the
    // clock plays, every source opened, an Emby swap included, differs by the
    // open's duration (0.2 s on average in the logs) and is sought a second
    // time here, though no mapping changed. That second seek is kept on
    // purpose: it is what puts the picture and the audio where the clock now
    // is. Comparing at one instant instead would start the video behind the
    // clock, to drain forward on screen, and the audio as late as the open
    // took. Dropping it needs the open's own seek to carry its timeline
    // instant and be re-mapped when the worker actually seeks.
    const double alignmentTimeline = clock_.position();
    bool refreshOpeningBarrier = false;
    // A Dolby Vision video this player cannot decode says so once, as it
    // opens: its picture comes up green and purple, and nothing else would
    // say why.
    const auto announceOpened = [&](std::size_t pane) {
        if (const int profile = sources_[pane]->undecodedDolbyVision(); profile != 0) {
            showNotice(L"Dolby Vision profile " + std::to_wstring(profile) +
                       L" is not supported: the colours will be wrong", 6000);
        }
    };
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        if (!sourceInitialAlignmentPending_[pane]) continue;
        const bool exists = sources_[pane] != nullptr;
        const bool ready = exists && sources_[pane]->ready();
        const bool failed = exists && !sources_[pane]->error().empty();
        const double provisional = sourceProvisionalTargets_[pane];
        const double mapped = ready && !failed
            ? mappedSourceTime(pane, alignmentTimeline) : provisional;
        const auto action = readyAlignmentAction(
            true, exists, ready, failed,
            seekBarrier_.active() && (!perPaneTimelines() || seekBarrier_.waiting(pane)),
            provisional, mapped);
        if (action == ReadyAlignmentAction::Wait) continue;
        if (action == ReadyAlignmentAction::Clear) {
            sourceInitialAlignmentPending_[pane] = false;
            if (ready && !failed) {
                sourceProvisionalTargets_[pane] = mapped;
                lastVideoMappedTimes_[pane] = mapped;
                announceOpened(pane);
            }
            continue;
        }
        if (action == ReadyAlignmentAction::RefreshBarrier) {
            refreshOpeningBarrier = true;
            std::ostringstream message;
            message << "Source ready requires barrier refresh pane=" << (pane + 1)
                    << " provisional=" << std::fixed << std::setprecision(3)
                    << provisional << " final=" << mapped;
            appendDiagnostic(message.str());
            continue;
        }

        sourceInitialAlignmentPending_[pane] = false;
        sourceProvisionalTargets_[pane] = mapped;
        lastVideoMappedTimes_[pane] = mapped;
        announceOpened(pane);
        sources_[pane]->setAudioEnabled(false);
        sources_[pane]->requestSeek(mapped);
        const auto audioStatus = sources_[pane]->audioDecodeStatus();
        audio_.flush(pane, audioStatus.generation);
        const bool useAudio = shouldOutputAudio(
            pane, alignmentTimeline, clock_.isPlaying());
        sources_[pane]->setAudioEnabled(useAudio);
        audio_.setRate(pane, static_cast<float>(playbackRates_[pane]));
        if (useAudio) audio_.play(pane);
        std::ostringstream message;
        message << "Source ready alignment pane=" << (pane + 1)
                << " provisional=" << std::fixed << std::setprecision(3)
                << provisional << " final=" << mapped;
        appendDiagnostic(message.str());
    }
    if (refreshOpeningBarrier && seekBarrier_.active()) {
        const double target = seekBarrier_.target();
        const bool resume = seekBarrier_.resume();
        for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
            if (sourceInitialAlignmentPending_[pane] && sources_[pane] &&
                (sources_[pane]->ready() || !sources_[pane]->error().empty())) {
                sourceInitialAlignmentPending_[pane] = false;
                if (sources_[pane]->error().empty()) announceOpened(pane);
            }
        }
        appendDiagnostic("Refreshing seek barrier after source metadata settled");
        beginSynchronizedSeek(target, false, resume);
    }

    bool hasRepeatingSource = false;
    for (std::size_t index = 0; index < sources_.size(); ++index) {
        hasRepeatingSource = hasRepeatingSource ||
            (sources_[index] && sources_[index]->ready() &&
             sources_[index]->error().empty() &&
            (sourceLoopEnabled_[index] ||
             (activeSeekMode() == SeekMode::Independent && paneTiming(index).autoRepeat)));
    }
    // Before what follows an end, which may start a video over.
    endSkipBackSubtitles();
    // Emby sources own their EOF and queue independently. A shortest source
    // may finish or resolve its successor while every other pane keeps moving.
    finishEmbyPanes();
    finishLocalPanes();
    finishLinkedBrowserSet();
    // A video set at its end goes on to the one its order names, whatever
    // timelines the deck runs on; finishMasterTimeline leaves it alone.
    finishVideoSet(sourceOpening, hasRepeatingSource);
    finishMasterTimeline(sourceOpening, hasRepeatingSource);
    // A keyframe seek landed near its target, not on it: the timeline
    // follows the picture, and the audio, re-aimed by the source, starts
    // over from there under its new generation.
    for (std::size_t index = 0; index < sources_.size(); ++index) {
        if (!sources_[index]) continue;
        const auto landing = sources_[index]->takeSeekLanding();
        if (!landing) continue;
        if (perPaneTimelines()) {
            // A keyframe request made before an Emby pane was added may land
            // afterwards. Its decoder's result cannot move the new deck.
            syncAdjustments_[index] = landing->seconds -
                (clock_.position() - startDelays_[index]) * playbackRates_[index];
            if (sourcePaused_[index]) sourcePausedTimes_[index] = landing->seconds;
            if (embyPanes_[index]) embyPanes_[index]->endHandled = false;
            if (localPanes_[index]) localPanes_[index]->endHandled = false;
        } else if (sourcePaused_[index]) {
            // A keyframe asked for before the pane was paused: the held
            // picture is there now, and the clock running on is not its.
            sourcePausedTimes_[index] = landing->seconds;
        } else {
            const double timeline = timelineForSourceTime(
                landing->seconds, startDelays_[index], syncAdjustments_[index], playbackRates_[index]);
            clock_.seek(timeline);
        }
        lastVideoMappedTimes_[index] = landing->seconds;
        // Still the step that asked for it, if one did.
        skipBackSubtitles_[index].seen = landing->seconds;
        audio_.flush(index, landing->audioGeneration);
        std::ostringstream message;
        message << "Seek landed on keyframe pane=" << (index + 1) << " at=" << std::fixed
                << std::setprecision(3) << landing->seconds;
        appendDiagnostic(message.str());
    }
    double position = clock_.position();
    auto positionSampled = std::chrono::steady_clock::now();
    bool playing = clock_.isPlaying();
    const double masterLoopEnd = loopEnd(masterLoopA_, masterLoopB_, duration_);
    if (playing && masterLoopRuns() && position >= masterLoopEnd) {
        seekAbsolute(loopedTime(position, masterLoopA_, masterLoopEnd, true));
        for (auto& back : skipBackSubtitles_) back.until = 0.0;
        position = clock_.position();
        positionSampled = std::chrono::steady_clock::now();
        playing = clock_.isPlaying();
    }
    if (playing) selectNextUnfinishedAudio(position);
    updateAudioDriftCorrection(position);
    PaneArray<std::shared_ptr<const HardwareVideoFrame>> frames{};
    // Whether a pane's frame is the one its source handed out for this time,
    // as against the picture left up through a seek: only the former is a
    // frame to the barrier and to its first-frame record.
    PaneArray<bool> ownFrame{};
    VfxPlayback vfx;
    const bool draggingSeek = controlDrag_ == ControlDrag::MasterSeek || controlDrag_ == ControlDrag::PaneSeek;
    const int effectPane = (rtxVideo_.frameGeneration || rtxVideo_.aiDenoise) &&
        (!window_ || !IsIconic(window_)) ? shownAlonePane() : -1;
    vfx.seeking = effectPane >= 0 && (draggingSeek || seekBarrier_.active());
    const double outputLatency = audio_.outputLatency();
    for (std::size_t index = 0; index < sources_.size(); ++index) {
        if (sources_[index]) {
            const bool started = sourceIsActive(position, startDelays_[index],
                                                syncAdjustments_[index], playbackRates_[index]);
            if (started) {
                const double mapped = mappedSourceTime(index, position);
                if (playing && !sourcePaused_[index] && lastVideoMappedTimes_[index] >= 0.0 &&
                    mapped + 0.020 < lastVideoMappedTimes_[index]) {
                    sources_[index]->setAudioEnabled(false);
                    sources_[index]->requestSeek(mapped);
                    const auto audioStatus = sources_[index]->audioDecodeStatus();
                    audio_.flush(index, audioStatus.generation);
                    if (audioPaneEnabled(index)) {
                        audio_.setRate(index, static_cast<float>(playbackRates_[index]));
                    }
                }
                lastVideoMappedTimes_[index] = mapped;
                frames[index] = sources_[index]->frameForTime(
                    mapped, playing && !sourcePaused_[index]);
                ownFrame[index] = frames[index] != nullptr;
                // Which half of its time the frame is in, for an interlaced
                // one's two fields. A picture held through a seek stays the
                // field it was.
                if (ownFrame[index]) {
                    shownSecondField_[index] =
                        secondFieldDue(mapped, frames[index]->pts, frames[index]->duration);
                }
                // A seek leaves the source without a frame until the first
                // one of the new place is decoded: tens of milliseconds for
                // a keyframe landing, a GOP's preroll for an exact frame.
                // Keep the last picture up meanwhile rather than a blank
                // pane; the renderer already holds its texture.
                if (!frames[index]) frames[index] = sources_[index]->heldFrame();
            }
            if (effectPane == static_cast<int>(index) && (!embyPanes_[index] || !embyPanes_[index]->photo)) {
                if (frames[index] && (!ownFrame[index] || frames[index]->seekPreview)) vfx.seeking = true;
                if (!vfx.seeking && ownFrame[index]) {
                    vfx.pane = effectPane;
                    vfx.video = subtitleSerial_[index];
                    vfx.seconds = lastVideoMappedTimes_[index];
                    vfx.rate = playbackRates_[index];
                    vfx.playing = playing && !sourcePaused_[index];
                }
            }
            const bool ahead = vfx.pane == static_cast<int>(index) && vfx.playing &&
                (rtxVideo_.aiDenoise || frames[index]->nominalFps < 60.0) && renderer_.vfxCanPrefetch();
            sources_[index]->setVfxLookahead(ahead);
            if (ahead) vfx.upcoming = sources_[index]->vfxUpcoming(*frames[index]);
            const bool primeSeekAudio = seekBarrier_.active() &&
                                        seekBarrier_.audioWaiting(index);
            const bool liveAudio = shouldOutputAudio(index, position, playing);
            sources_[index]->setAudioEnabled(primeSeekAudio || liveAudio);
            if (liveAudio) {
                audio_.setRate(index, static_cast<float>(playbackRates_[index]));
                audio_.play(index);
            }
            // Where this pane's sound is due, for the first audio after a
            // seek that did not stop the clock. After every request above,
            // so it describes the place they asked for.
            sources_[index]->publishClock(
                liveAudio ? mappedSourceTime(index, position) : 0.0, playbackRates_[index],
                liveAudio, outputLatency, positionSampled);
        }
    }
    bool completeBarrierAfterRender = false;
    if (seekBarrier_.active()) {
        const auto elapsed = seekBarrierElapsedMs();
        for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
            if (!sources_[pane]) continue;
            const auto event = seekBarrier_.observeFrame(
                pane, ownFrame[pane],
                ownFrame[pane] ? frames[pane]->seekGeneration : 0,
                ownFrame[pane] && frames[pane]->exactSeekFrame);
            if (event.firstFrame) {
                std::ostringstream message;
                message << "Seek pane=" << (pane + 1) << " target=" << std::fixed
                        << std::setprecision(3) << seekBarrier_.paneTarget(pane)
                        << " first_frame_ms=" << elapsed;
                appendDiagnostic(message.str());
            }
            if (event.exactFrame) {
                std::ostringstream message;
                message << "Seek pane=" << (pane + 1) << " target=" << std::fixed
                        << std::setprecision(3) << seekBarrier_.paneTarget(pane)
                        << " exact_frame_ms=" << elapsed;
                appendDiagnostic(message.str());
            }
        }
        seekBarrier_.noteElapsed(elapsed);
        completeBarrierAfterRender = seekBarrier_.ready(elapsed, paneStatuses());
    }
    for (std::size_t index = 0; index < frames.size(); ++index) {
        // Only a change of serial is a frame the viewer actually saw; anything
        // else is the same picture presented again.
        if (!frames[index] || frames[index]->serial == lastShownSerial_[index]) continue;
        lastShownSerial_[index] = frames[index]->serial;
        ++presentedFrames_[index];
    }
    const auto aspects = paneAspectRatios();
    refreshAutoLayoutFocus(aspects);
    if (aspects != lastLayoutAspects_) {
        lastLayoutAspects_ = aspects;
        layoutHoverControls();
    }
    // Minimized, nothing is seen. The frames above were still taken, so the
    // decoders, the seek barrier, the audio handoff and the end actions go
    // on, but nothing is drawn or presented; the swap chain's waitable then
    // stops signalling and the loop runs on its timeout until a restore.
    if (!window_ || !IsIconic(window_)) {
        publishPreferredSizes(aspects);
        buildOverlayScene();
        renderer_.render(frames, shownViews(), activePanes(), layoutMode_,
                         expandedPane_, soloPane_, contentHeight_, aspects,
                         autoLayoutFocus_, autoLayoutFocusPane_, shownSecondField_, vfx);
        vfx.upcoming.clear();
        if (renderer_.deviceLost()) {
            // The frames just drawn hold textures of the lost device.
            frames = {};
            recoverLostDevice();
            return;
        }
        renderSettingsWindow();
        renderEmbyDeleteWindow();
    }
    if (completeBarrierAfterRender) completeSeekBarrier();
    reportPerformance();
    updateHoverControls();
    static unsigned controlsCounter = 0;
    if (++controlsCounter % 6 == 0) updateControls();
    static unsigned titleCounter = 0;
    if (++titleCounter % 20 == 0) {
        updateTitle();
    }
}

void App::updateTitle() {
    // The title used to carry per-source frame counters, offsets, rates and a
    // list of keyboard shortcuts. Diagnostics belong in QuadDeck.log, which now
    // records all of it, and the shortcuts are in the popup menu and the README;
    // what a title bar is for is saying which files these are.
    std::wostringstream title;
    title << L"QuadDeck";

    std::wstring names;
    int loaded = 0;
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        panePlaces_[pane] = {};
        if (paths_[pane].empty()) continue;
        ++loaded;
        if (!names.empty()) names += L"  ·  ";
        names += embyPanes_[pane] && !embyPanes_[pane]->title.empty()
            ? embyPanes_[pane]->title
            : std::filesystem::path(paths_[pane]).stem().wstring();
        // Where it stands in the list it plays from, and how long that is.
        int position = -1;
        std::size_t count = 0;
        if (playlistPlace(pane, position, count)) {
            if (const auto place = listPlaceText(position, count); !place.empty()) {
                panePlaces_[pane] = {paths_[pane], L"(" + place + L")"};
                names += L"  " + panePlaces_[pane].text;
            }
        }
    }

    if (loaded > 0) {
        bool buffering = false;
        for (const auto& source : sources_) {
            if (source && source->cacheStats().priming) buffering = true;
        }
        const wchar_t* state = deviceRecoveryPending_ ? L"Recovering"
                             : buffering ? L"Buffering NAS"
                             : seekBarrier_.active() ? L"Seeking"
                             : playbackIntended() ? L"Playing" : L"Paused";
        title << L" — " << state;
        if (bottomTimelineVisible()) {
            // The same time as the bar: the only F6 or Emby video's own.
            const auto shown = barTime();
            title << L"  " << formatTime(shown.position);
            if (shown.duration > 0.0) title << L" / " << formatTime(shown.duration);
        }
        title << L" — " << names;
    }

    // Failures still have to reach the user, and this is the only surface that
    // is always visible.
    std::wstring problems;
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        if (!sources_[pane]) continue;
        const std::string error = sources_[pane]->error();
        if (error.empty()) continue;
        if (!problems.empty()) problems += L"; ";
        problems += L"V" + std::to_wstring(positionForPane(pane) + 1) + L": " +
                    utf8ToWideText(error);
    }
    const std::string rendererError = renderer_.error();
    if (!rendererError.empty()) {
        if (!problems.empty()) problems += L"; ";
        problems += L"GPU: " + utf8ToWideText(rendererError);
    }
    if (!problems.empty()) title << L"  ⚠ " << problems;

    windowTitle_ = title.str();
    SetWindowTextW(window_, windowTitle_.c_str());
}

LRESULT App::frameHitTest(POINT screen) const {
    // A fullscreen window is neither moved nor sized: its caption's strip
    // is the client's, whose press handler keeps it from the picture.
    if (!window_ || fullscreen_) return HTCLIENT;
    POINT local = screen;
    ScreenToClient(window_, &local);
    RECT client{};
    GetClientRect(window_, &client);
    const bool resizable = !IsZoomed(window_) &&
                           (GetWindowLongPtrW(window_, GWL_STYLE) & WS_THICKFRAME) != 0;
    const float band = resizable
        ? static_cast<float>(resizeFrameThickness(windowDpi(window_))) : 0.0F;
    switch (windowFrameHitTest(static_cast<float>(local.x), static_cast<float>(local.y),
                               static_cast<float>(client.right), band, 16.0F * uiScale_,
                               captionLayout_, captionAlpha() > 0.05F)) {
    // The sheet's tabs and the key that hides it stand in the strip.
    case WindowFrameHit::Caption: return sheetKeyAt(local) ? HTCLIENT : HTCAPTION;
    case WindowFrameHit::Top: return HTTOP;
    case WindowFrameHit::TopLeft: return HTTOPLEFT;
    case WindowFrameHit::TopRight: return HTTOPRIGHT;
    default: return HTCLIENT;
    }
}

bool App::takeFullscreenAltKey(const MSG& message) {
    if (message.message != WM_SYSKEYDOWN || !(message.lParam & (1LL << 29)) || (message.lParam & (1LL << 30)) ||
        capturingKey() || embyDeleteWindow_.open ||
        keyActionFor(keyBindings_, keyChordOf(message.wParam, true)) != KeyAction::Fullscreen) {
        return false;
    }
    toggleFullscreen();
    // Pressed in the settings window with its ring there, not in the player
    // while the ring waits: that window goes on having the keys.
    if (settingsWindow_.ring && message.hwnd == settingsWindow_.window) keepSettingsKeyboard();
    return true;
}

void App::toggleFullscreen() {
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window_, GWL_STYLE));
    placingWindow_ = true;
    if (!fullscreen_) {
        MONITORINFO monitor{sizeof(monitor)};
        if (GetWindowPlacement(window_, &previousPlacement_) &&
            GetMonitorInfoW(fullscreenMonitor(), &monitor)) {
            SetWindowLongPtrW(window_, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(window_, HWND_TOP,
                monitor.rcMonitor.left, monitor.rcMonitor.top,
                monitor.rcMonitor.right - monitor.rcMonitor.left,
                monitor.rcMonitor.bottom - monitor.rcMonitor.top,
                SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            fullscreen_ = true;
            RECT client{}; GetClientRect(window_, &client); layoutControls(client.right, client.bottom);
        }
    } else {
        SetWindowLongPtrW(window_, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(window_, &previousPlacement_);
        SetWindowPos(window_, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        fullscreen_ = false;
        RECT client{}; GetClientRect(window_, &client); layoutControls(client.right, client.bottom);
    }
    placingWindow_ = false;
}

void App::placeFullscreen() {
    MONITORINFO monitor{sizeof(monitor)};
    if (!fullscreen_ || !GetMonitorInfoW(fullscreenMonitor(), &monitor)) return;
    RECT current{};
    GetWindowRect(window_, &current);
    if (EqualRect(&current, &monitor.rcMonitor)) return;
    placingWindow_ = true;
    SetWindowPos(window_, HWND_TOP,
        monitor.rcMonitor.left, monitor.rcMonitor.top,
        monitor.rcMonitor.right - monitor.rcMonitor.left,
        monitor.rcMonitor.bottom - monitor.rcMonitor.top,
        SWP_NOOWNERZORDER | SWP_NOACTIVATE);
    placingWindow_ = false;
    RECT client{}; GetClientRect(window_, &client); layoutControls(client.right, client.bottom);
}

}  // namespace quaddeck
