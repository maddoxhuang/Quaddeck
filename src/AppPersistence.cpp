// App: sessions, visual styles and the per-user settings file -- capturing
// App state into the Session.hpp formats and applying it back.

#include "App.hpp"
#include "AppInternal.hpp"
#include "Diagnostics.hpp"
#include "FilePersistence.hpp"
#include "resource.h"

#include <commdlg.h>
#include <commctrl.h>
#include <dwmapi.h>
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

constexpr const wchar_t* kStyleFilter = L"QuadDeck visual preset (*.qstyle)\0*.qstyle\0All files\0*.*\0";

}  // namespace

SessionState App::captureSession() const {
    SessionState state;
    state.timeline = deviceRecoveryPending_
        ? deviceRecoveryPosition_ : clock_.position();
    state.playing = playbackIntended();
    state.layout = layoutMode_;
    state.audioMask = audioMask_;
    state.decode = decodeMode_;
    state.shader = shaderPreset_;
    state.seek = seekMode_;
    state.controlsVisible = controlsPinned_;
    state.repeatAll = repeatAll_;
    state.expandedPane = expandedPane_;
    state.masterLoopEnabled = masterLoopEnabled_;
    state.masterLoopA = masterLoopA_;
    state.masterLoopB = masterLoopB_;
    state.customShaderPath = customShaderPath_;
    state.smartVibrance = smartVibrance_;
    for (std::size_t pane = 0; pane < state.panes.size(); ++pane) {
        auto& target = state.panes[pane];
        target.path = paths_[pane];
        target.delay = startDelays_[pane];
        target.adjustment = syncAdjustments_[pane];
        target.rate = playbackRates_[pane];
        target.paused = sourcePaused_[pane];
        target.pausedTime = sourcePausedTimes_[pane];
        target.loopEnabled = sourceLoopEnabled_[pane];
        target.loopA = sourceLoopA_[pane];
        target.loopB = sourceLoopB_[pane];
        target.repeat = sourceAutoRepeat_[pane];
        target.view = paneViews_[pane];
        target.volume = audio_.paneVolume(pane);
        target.muted = audio_.paneMuted(pane);
    }
    return state;
}

StyleState App::captureStyle() const {
    StyleState state;
    state.layout = layoutMode_;
    state.expandedPane = expandedPane_;
    state.shader = shaderPreset_;
    state.controlsPinned = controlsPinned_;
    state.customShaderPath = customShaderPath_;
    state.smartVibrance = smartVibrance_;
    state.paneViews = paneViews_;
    state.aloneView = aloneView_;
    return state;
}

bool App::saveStyle(const std::wstring& path) {
    const StyleState state = captureStyle();
    return writeUtf8FileAtomically(
        std::filesystem::path(path),
        [&](std::wostream& output) { return writeStyle(output, state); });
}

bool App::applyStyle(const StyleState& state) {
    // Compile first. On failure, leave the current working shader and visual
    // state untouched rather than applying a half-loaded preset. During a
    // device retry there is deliberately no usable device; preserve the
    // selection and let the successful recovery compile it once.
    const bool deferShader = deviceRecoveryPending_ || renderer_.deviceLost();
    const bool shaderReady = deferShader || (state.customShaderPath.empty()
        ? renderer_.setShaderPreset(state.shader)
        : renderer_.loadPixelShader(state.customShaderPath));
    if (!shaderReady) return false;
    smartVibrance_ = clampSmartVibranceSettings(state.smartVibrance);
    renderer_.setSmartVibranceSettings(smartVibrance_);
    layoutMode_ = state.layout;
    expandedPane_ = state.expandedPane;
    soloPane_ = -1;
    shaderPreset_ = state.shader;
    customShaderPath_ = state.customShaderPath;
    customShaderUnloaded_ = false;
    controlsPinned_ = state.controlsPinned;
    controlsLastInteraction_ = GetTickCount64();
    paneViews_ = state.paneViews;
    aloneView_ = state.aloneView;
    // Solo is left above: what was heard before it is heard again.
    soloAudioFollow();
    setControlsVisible(true);
    layoutHoverControls();
    updateHoverControls();
    updateTitle();
    return true;
}

bool App::loadStyle(const std::wstring& path) {
    std::wstring text;
    if (!readUtf8File(std::filesystem::path(path), text)) return false;
    std::wistringstream input(text);
    input.imbue(std::locale::classic());
    StyleState state;
    return readStyle(input, state) && applyStyle(state);
}

std::filesystem::path App::settingsPath() const {
    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE,
                                    nullptr, &localAppData)) || !localAppData) {
        return {};
    }
    std::filesystem::path path(localAppData);
    CoTaskMemFree(localAppData);
    return path / L"QuadDeck" / L"settings.qconfig";
}

AppSettings App::captureAppSettings() const {
    AppSettings state;
    state.nasCache = nasCacheEnabled_;
    state.rtxVideo = rtxVideo_;
    state.embyBrowser = embyBrowser_;
    state.embyLibraries = embyLibraries_;
    state.ownFolderSorts = ownFolderSorts_;
    state.folderSorts = folderSorts_;
    state.folderFlats = folderFlats_;
    state.embyFavoriteFilters = embyFavoriteFilters_;
    state.externalSubtitleFilter = externalSubtitleFilter_;
    state.embyDelete = embyDeleteEnabled_;
    state.playOrder = playOrder_;
    state.loopList = loopList_;
    state.keyframeSeek = keyframeSeek_;
    state.progressLine = progressLine_;
    state.remainingTime = remainingTime_;
    state.seekThumbnails = seekThumbnails_;
    state.soloAudio = soloAudio_;
    state.subtitles = subtitleSettings_;
    state.keys = keyBindings_;
    state.style = captureStyle();
    state.decode = decodeMode_;
    state.seek = seekMode_;
    state.repeatAll = repeatAll_;
    state.audioMask = audioMask_;
    state.paneRepeat = sourceAutoRepeat_;
    state.volume = audio_.volume();
    state.muted = audio_.muted();
    for (std::size_t pane = 0; pane < state.paneVolume.size(); ++pane) {
        state.paneVolume[pane] = audio_.paneVolume(pane);
        state.paneMuted[pane] = audio_.paneMuted(pane);
    }
    state.audio = audioSettings_;
    state.video = videoOutput_;
    WINDOWPLACEMENT placement{sizeof(placement)};
    if (fullscreen_) {
        placement = previousPlacement_;
    } else {
        GetWindowPlacement(window_, &placement);
    }
    state.windowX = placement.rcNormalPosition.left;
    state.windowY = placement.rcNormalPosition.top;
    state.windowWidth = placement.rcNormalPosition.right - placement.rcNormalPosition.left;
    state.windowHeight = placement.rcNormalPosition.bottom - placement.rcNormalPosition.top;
    state.maximized = placement.showCmd == SW_SHOWMAXIMIZED ||
                      (placement.flags & WPF_RESTORETOMAXIMIZED) != 0;
    return state;
}

bool App::settingsDocument(std::filesystem::path& path, std::wstring& text) const {
    path.clear();
    text.clear();
    // Before the file is read the App holds only its defaults, which would
    // replace the user's file whole.
    if (!settingsRead_) return true;
    // The refusal was logged once at startup; there is nothing to retry.
    if (settingsReadOnly_) return true;
    const auto file = settingsPath();
    if (file.empty()) return false;
    std::wostringstream output;
    output.imbue(std::locale::classic());
    if (!writeAppSettings(output, captureAppSettings()) || !output.good()) return false;
    path = file;
    text = output.str();
    return true;
}

bool App::saveAppSettings() const {
    std::filesystem::path path;
    std::wstring text;
    if (!settingsDocument(path, text)) return false;
    if (path.empty()) return true;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return false;
    return writeUtf8FileAtomically(path, [&](std::wostream& output) {
        output << text;
        return output.good();
    });
}

void App::scheduleAppSettingsSave() {
    settingsSavePending_ = true;
    if (window_ && SetTimer(window_, kSettingsSaveTimer, kSettingsSaveDelayMs, nullptr)) {
        return;
    }
    settingsSavePending_ = false;
    if (!saveAppSettings()) appendDiagnostic("Could not save application settings");
}

void App::flushScheduledAppSettingsSave() {
    if (window_) KillTimer(window_, kSettingsSaveTimer);
    if (!settingsSavePending_) return;
    settingsSavePending_ = false;
    std::filesystem::path path;
    std::wstring text;
    if (!settingsDocument(path, text)) {
        appendDiagnostic("Could not save application settings");
        return;
    }
    if (path.empty()) return;
    // Until 2026-11-26 the file was written here: a write Windows held back
    // for 6.4 s held the window thread, and the video, as long.
    if (!settingsWriter_) {
        settingsWriter_ = std::make_unique<BackgroundDocumentWriter>(
            kMaximumSettingsSaveRetries, std::chrono::milliseconds(kSettingsSaveRetryDelayMs),
            [](bool written, bool retrying) {
                if (!written) {
                    appendDiagnostic(retrying ? "Could not save application settings; retry scheduled"
                                              : "Could not save application settings");
                }
            });
    }
    settingsWriter_->write(std::move(path), std::move(text));
}

bool App::loadAppSettings() {
    settingsRead_ = true;
    settingsReadOnly_ = false;
    const auto path = settingsPath();
    std::error_code missing;
    if (path.empty() || !std::filesystem::exists(path, missing)) return false;
    std::wstring text;
    const bool readable = readUtf8File(path, text);
    int version = 0;
    if (readable) {
        std::wistringstream header(text);
        header.imbue(std::locale::classic());
        version = appSettingsVersion(header);
    }
    AppSettings state;
    bool parsed = false;
    if (readable && version >= 1 && version <= kAppSettingsVersion) {
        std::wistringstream input(text);
        input.imbue(std::locale::classic());
        parsed = readAppSettings(input, state);
    }
    if (!parsed) {
        // Saving now would put this build's defaults over the file for good:
        // the next save, and the one on closing, replace it whole. A newer
        // build's file stays as it is and this session saves nothing; any
        // other refused file is copied aside once, then saving goes on.
        if (readable && version > kAppSettingsVersion) {
            settingsReadOnly_ = true;
            appendDiagnostic("settings.qconfig is QCONFIG " + std::to_string(version) +
                             ", newer than this build reads (" + std::to_string(kAppSettingsVersion) +
                             "); running on defaults and saving nothing");
            showNotice(L"Settings are from a newer QuadDeck; changes here are not saved");
            return false;
        }
        const std::string reason = !readable ? "could not be read as UTF-8 text"
                                   : version == 0 ? "has no QCONFIG header"
                                   : "QCONFIG " + std::to_string(version) + " could not be parsed";
        auto aside = path;
        aside += L".unreadable";
        if (CopyFileW(path.c_str(), aside.c_str(), FALSE)) {
            appendDiagnostic("settings.qconfig " + reason +
                             "; kept as settings.qconfig.unreadable, running on defaults");
            showNotice(L"Settings could not be read; a copy was kept and defaults are in use");
        } else {
            settingsReadOnly_ = true;
            appendDiagnostic("settings.qconfig " + reason + " and could not be copied aside (error " +
                             std::to_string(GetLastError()) + "); running on defaults and saving nothing");
            showNotice(L"Settings could not be read; changes here are not saved");
        }
        return false;
    }

    nasCacheEnabled_ = state.nasCache;
    rtxVideo_ = state.rtxVideo;
    renderer_.setVideoEnhancements(rtxVideo_);
    // primeVideoOutput built the renderer as these say already; a file that
    // changed since, or failed then, has it built again.
    videoOutput_ = clampVideoOutputSettings(state.video);
    applyVideoOutput();
    embyBrowser_ = clampEmbyBrowserPrefs(state.embyBrowser);
    embyBrowser_.favorites = false;
    embyFavoriteFilters_ = std::move(state.embyFavoriteFilters);
    embyLibraries_ = state.embyLibraries;
    ownFolderSorts_ = state.ownFolderSorts;
    folderSorts_ = state.folderSorts;
    folderFlats_ = state.folderFlats;
    externalSubtitleFilter_ = state.externalSubtitleFilter;
    embyDeleteEnabled_ = state.embyDelete;
    playOrder_ = state.playOrder;
    loopList_ = state.loopList;
    keyframeSeek_ = state.keyframeSeek;
    progressLine_ = state.progressLine;
    remainingTime_ = state.remainingTime;
    seekThumbnails_ = state.seekThumbnails;
    soloAudio_ = state.soloAudio;
    subtitleSettings_ = clampSubtitleSettings(state.subtitles);
    keyBindings_ = state.keys;
    decodeMode_ = state.decode;
    seekMode_ = state.seek;
    repeatAll_ = state.repeatAll;
    audioMask_ = state.audioMask & kAllPaneMask;
    sourceAutoRepeat_ = state.paneRepeat;
    StyleState visual = state.style;
    if (!applyStyle(visual)) {
        // A custom shader that cannot be read now must not stop every other
        // setting from loading, nor be forgotten: a moved file or a share not
        // yet back stays the choice, the preset runs meanwhile, and the next
        // start or device rebuild tries it again.
        const std::wstring remembered = visual.customShaderPath;
        const std::string shaderError = renderer_.error();
        visual.customShaderPath.clear();
        if (!applyStyle(visual)) {
            visual.shader = ShaderPreset::Normal;
            applyStyle(visual);
        }
        if (!remembered.empty()) {
            customShaderPath_ = remembered;
            customShaderUnloaded_ = true;
            appendDiagnostic("Custom pixel shader not loaded: " + shaderError + "; running the preset");
            showNotice(L"Shader file not loaded; the preset runs until it can be read");
        }
    }
    {
        // The output opened at startup on Windows' default and in stereo:
        // opened again only when the settings want another or more speakers.
        const AudioSettings previous = audioSettings_;
        audioSettings_ = clampAudioSettings(state.audio);
        if (audioStarted_ && (audioSettings_.deviceId != previous.deviceId ||
                              audioSettings_.deviceChannels != previous.deviceChannels)) {
            reopenAudioOutput("Audio output from the settings");
        }
        applyAudioEffects();
    }
    audio_.setVolume(std::min(state.volume, maxMasterVolume()));
    audio_.setMuted(state.muted);
    for (std::size_t pane = 0; pane < state.paneVolume.size(); ++pane) {
        audio_.setPaneVolume(pane, state.paneVolume[pane]);
        audio_.setPaneMuted(pane, state.paneMuted[pane]);
    }
    refreshAudioControls();

    RECT desired{state.windowX, state.windowY,
                 state.windowX + state.windowWidth, state.windowY + state.windowHeight};
    if (MonitorFromRect(&desired, MONITOR_DEFAULTTONULL)) {
        WINDOWPLACEMENT placement{sizeof(placement)};
        GetWindowPlacement(window_, &placement);
        placement.rcNormalPosition = desired;
        placement.showCmd = state.maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        SetWindowPlacement(window_, &placement);
    }
    updateControls();
    updateTitle();
    return true;
}

void App::saveStyleDialog() {
    const auto path = saveFileDialog(window_, {.filter = kStyleFilter, .extension = L"qstyle"});
    if (path && !saveStyle(*path)) {
        MessageBoxW(window_, L"Could not save this visual preset.", L"Preset error", MB_ICONERROR);
    }
}

void App::loadStyleDialog() {
    const auto path = openFileDialog(window_, {.filter = kStyleFilter});
    if (path && !loadStyle(*path)) {
        std::string detail = renderer_.error();
        if (detail.empty()) detail = "The preset file is invalid.";
        MessageBoxA(window_, detail.c_str(), "Preset error", MB_ICONERROR);
    }
}

void App::applySession(const SessionState& state) {
    browserSeekAligned_ = false;
    browserOffsets_.fill(0.0);
    deviceRecoverySourceDurations_.fill(0.0);
    cancelSeekBarrier();
    clock_.pause();
    // The old deck's server items stop at their last position before any
    // of the timing that maps it is replaced.
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) embyReport(pane, "stopped");
    // These are transient choices from the old deck, not part of QDECK.
    // In particular, an old Solo must not hide the newly restored layout,
    // nor put back the sound heard before it over the session's own.
    soloPane_ = -1;
    soloAudioMemory_ = {};
    hoverPane_ = -1;
    lastPointerPane_ = -1;
    retireAllSources();
    paths_.fill({});
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) resetPaneMediaState(pane);
    ShaderPreset loadedPreset = state.shader;
    std::wstring loadedShaderPath = state.customShaderPath;
    const bool deferShader = deviceRecoveryPending_ || renderer_.deviceLost();
    // A video set brings the look it found with it (playVideoSet): the
    // shader running is not compiled or read again, nor a file that could
    // not be read retried at every set.
    const bool shaderKept = loadedPreset == shaderPreset_ && loadedShaderPath == customShaderPath_;
    const bool shaderReady = deferShader || shaderKept || (loadedShaderPath.empty()
        ? renderer_.setShaderPreset(loadedPreset)
        : renderer_.loadPixelShader(loadedShaderPath));
    if (!shaderReady) {
        const std::string shaderError = renderer_.error();
        loadedPreset = ShaderPreset::Normal;
        loadedShaderPath.clear();
        renderer_.setShaderPreset(loadedPreset);
        MessageBoxA(window_, shaderError.c_str(),
                    "Session pixel shader could not be loaded; using Normal", MB_ICONWARNING);
    }
    smartVibrance_ = clampSmartVibranceSettings(state.smartVibrance);
    renderer_.setSmartVibranceSettings(smartVibrance_);
    layoutMode_ = state.layout;
    audioMask_ = state.audioMask & kAllPaneMask;
    decodeMode_ = state.decode;
    shaderPreset_ = loadedPreset;
    seekMode_ = state.seek;
    controlsPinned_ = state.controlsVisible;
    controlsVisible_ = true;
    controlsLastInteraction_ = GetTickCount64();
    repeatAll_ = state.repeatAll;
    expandedPane_ = state.expandedPane;
    masterLoopEnabled_ = state.masterLoopEnabled;
    masterLoopA_ = state.masterLoopA;
    masterLoopB_ = state.masterLoopB;
    customShaderPath_ = std::move(loadedShaderPath);
    if (!shaderKept) customShaderUnloaded_ = false;
    for (std::size_t pane = 0; pane < state.panes.size(); ++pane) {
        const auto& source = state.panes[pane];
        paths_[pane] = source.path;
        startDelays_[pane] = source.delay;
        syncAdjustments_[pane] = source.adjustment;
        playbackRates_[pane] = source.rate;
        sourcePaused_[pane] = source.paused;
        sourcePausedTimes_[pane] = source.pausedTime;
        sourceLoopEnabled_[pane] = source.loopEnabled;
        sourceLoopA_[pane] = source.loopA;
        sourceLoopB_[pane] = source.loopB;
        sourceAutoRepeat_[pane] = source.repeat;
        paneViews_[pane] = source.view;
        audio_.setPaneVolume(pane, source.volume);
        audio_.setPaneMuted(pane, source.muted);
        lastVideoMappedTimes_[pane] = -1.0;
    }
    refreshAudioControls();
    if (deviceRecoveryPending_) {
        deviceRecoveryPosition_ = state.timeline;
        deviceRecoveryResume_ = state.playing;
    }
    clock_.seek(state.timeline);
    for (std::size_t pane = 0; pane < paths_.size(); ++pane) {
        if (!paths_[pane].empty()) openSource(pane, paths_[pane], false);
    }
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        audio_.setRate(pane, static_cast<float>(playbackRates_[pane]));
    }
    RECT client{};
    GetClientRect(window_, &client);
    layoutControls(static_cast<unsigned>(client.right), static_cast<unsigned>(client.bottom));
    if (state.playing && !deviceRecoveryPending_) togglePlayback();
    else { updateControls(); updateTitle(); }
}

}  // namespace quaddeck
