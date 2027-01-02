// App: subtitles. What a pane offers -- the text streams an Emby server
// hands over, the files beside a local video or loaded by hand, the text
// streams inside the container -- which of them is shown when the viewer
// has not said, and the viewer's own choices: the menu, PotPlayer's keys,
// the timing, the size and the place.
//
// Nothing here reads a file on the window thread: a share that has gone away
// must not freeze the player. A scan or a read runs on a detached thread and
// comes back through the main-thread queue, where it finds its pane by the
// serial it left with and is dropped when the pane has moved on.

#include "App.hpp"
#include "AppInternal.hpp"
#include "Diagnostics.hpp"
#include "TextEncoding.hpp"

#include <commdlg.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>

namespace quaddeck {

using namespace app_internal;

namespace {

// As many entries as the menu has command numbers for.
constexpr std::size_t kSubtitleMenuLimit = CmdSubtitleLast - CmdSubtitleFirst + 1;
// A folder of near-identical files is not read from end to end to find
// one with lines in it.
constexpr std::size_t kSidecarReadAttempts = 4;
constexpr double kSubtitleDelayLimit = 600.0;

std::wstring lowercase(std::wstring text) {
    for (auto& character : text) character = static_cast<wchar_t>(std::towlower(character));
    return text;
}

// A file's bytes when it is no larger than `limit`; otherwise why not:
// TooLarge, or Unreadable for one that cannot be opened or read through.
std::optional<SubtitleRead> readBoundedFile(const std::filesystem::path& path, std::size_t limit,
                                            std::string& bytes) {
    bytes.clear();
    std::ifstream input(path, std::ios::binary);
    if (!input) return SubtitleRead::Unreadable;
    bytes.resize(limit + 1);
    input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    const bool failed = input.bad();
    const auto count = static_cast<std::size_t>(input.gcount());
    if (failed || count > limit) {
        bytes.clear();
        return failed ? SubtitleRead::Unreadable : SubtitleRead::TooLarge;
    }
    bytes.resize(count);
    return std::nullopt;
}

// The code page a subtitle file that is not Unicode is most likely in: what
// the last part of its name says -- "movie.cht.ass", "movie.big5.srt" --
// before the system's own. A Traditional Chinese file on a system set to
// Simplified is otherwise read as the wrong characters, and the reverse.
UINT hintedCodePage(const std::filesystem::path& file) {
    const std::wstring stem = file.stem().wstring();
    const auto dot = stem.find_last_of(L'.');
    if (dot == std::wstring::npos) return CP_ACP;
    const std::string language = subtitle_detail::languageFromHint(stem.substr(dot + 1));
    if (const unsigned page = subtitleLegacyCodePage(language)) return page;
    return CP_ACP;
}

// Subtitle bytes as UTF-8: a UTF-16 byte-order mark is honoured, UTF-8 --
// valid, or marked as UTF-8 with a stray bad byte -- passes, anything else
// is taken as the first of the code pages named that reads it without an
// invalid character, and as the system's otherwise.
std::string subtitleBytesToUtf8(std::string bytes, const std::vector<unsigned>& codePages) {
    bytes = decodeSubtitleBytes(std::move(bytes));
    if (bytes.empty() || isUtf8Text(bytes)) return bytes;
    const auto decode = [&](UINT page, DWORD flags) -> std::optional<std::string> {
        const int size = MultiByteToWideChar(page, flags, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
        if (size <= 0) return std::nullopt;
        std::wstring converted(static_cast<std::size_t>(size), L'\0');
        MultiByteToWideChar(page, flags, bytes.data(), static_cast<int>(bytes.size()), converted.data(), size);
        return wideToUtf8Text(converted);
    };
    for (const unsigned page : codePages) {
        if (auto text = decode(page, MB_ERR_INVALID_CHARS)) return *text;
    }
    if (auto text = decode(CP_ACP, 0)) return *text;
    return bytes;
}

// A file's cues, or why there are none: it holds no line, is too large or
// could not be read. A script of signs drawn as shapes has no cue but is
// libass's to draw. `wanted` is the languages looked for: a file that is
// not Unicode and whose name says nothing is tried as theirs.
SubtitleReadResult readSubtitleFile(const std::filesystem::path& file, const std::vector<std::string>& wanted) {
    std::string bytes;
    if (const auto failure = readBoundedFile(file, kSubtitleByteLimit, bytes)) return {*failure, nullptr};
    const UINT hinted = hintedCodePage(file);
    auto track = parseSubtitles(subtitleBytesToUtf8(
        std::move(bytes), subtitleCodePages(hinted == CP_ACP ? 0U : hinted, GetACP(), wanted)));
    if (!track || !track->hasLines()) return {SubtitleRead::NoLines, nullptr};
    return {SubtitleRead::Lines, std::make_shared<const SubtitleTrack>(std::move(*track))};
}

// What the viewer is told when a file cannot be shown.
std::wstring subtitleReadNotice(SubtitleRead read, const std::filesystem::path& file) {
    const std::wstring name = file.filename().wstring();
    switch (read) {
    case SubtitleRead::TooLarge: return name + L" is too large for subtitles (over 16 MiB)";
    case SubtitleRead::Unreadable: return L"Could not read " + name;
    default: return L"No subtitle lines in " + name;
    }
}

// What a subtitle file's name adds to the video's: "movie.chs.ass" beside
// "movie.mkv" says "chs", which is where a language is usually named. A
// file named otherwise says its whole name.
std::wstring sidecarSuffix(const std::filesystem::path& video, const std::filesystem::path& file) {
    const std::wstring stem = lowercase(video.stem().wstring());
    const std::wstring name = file.stem().wstring();
    if (!stem.empty() && name.size() >= stem.size() && lowercase(name.substr(0, stem.size())) == stem) {
        std::wstring rest = name.substr(stem.size());
        while (!rest.empty() && (rest.front() == L'.' || rest.front() == L' ' || rest.front() == L'_' ||
                                 rest.front() == L'-')) {
            rest.erase(rest.begin());
        }
        return rest;
    }
    return name;
}

// What the Subtitles menu shows for a stream inside the container.
std::wstring subtitleTrackLabel(const SubtitleTrackInfo& track) {
    std::wstring label;
    if (!track.title.empty()) label = utf8ToWideText(track.title);
    if (!track.language.empty()) {
        if (!label.empty()) label += L"  ";
        label += utf8ToWideText(track.language);
    }
    if (label.empty()) label = L"Track " + std::to_wstring(track.streamIndex);
    if (!track.codec.empty()) label += L"  (" + utf8ToWideText(track.codec) + L")";
    if (track.forced) label += L"  forced";
    return label;
}

// A menu's line is one line: a tab in a file name, which DirectWrite would
// stretch to its next stop, is a space. An `&` is drawn as it is.
std::wstring menuText(std::wstring text) {
    std::replace(text.begin(), text.end(), L'\t', L' ');
    return text;
}

std::wstring signedSeconds(double value) {
    std::wostringstream text;
    text << std::showpos << std::fixed << std::setprecision(2) << value << L" s";
    return text.str();
}

std::wstring percentText(float value) {
    return std::to_wstring(static_cast<int>(std::lround(value * 100.0F))) + L"%";
}

}  // namespace

bool App::isSubtitleFile(const std::wstring& path) {
    return isSubtitleExtension(std::filesystem::path(path).extension().wstring());
}

// ---------------------------------------------------------------------------
// The languages wanted

std::vector<std::string> App::systemLanguages() const {
    if (!systemLanguagesRead_) {
        // The list Windows' language settings show -- the display language
        // and every other the viewer added -- which is more than the one
        // language the interface is in.
        std::vector<std::string> languages;
        DWORD size = 0;
        const wchar_t* key = L"Control Panel\\International\\User Profile";
        if (RegGetValueW(HKEY_CURRENT_USER, key, L"Languages", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) ==
                ERROR_SUCCESS && size > sizeof(wchar_t)) {
            std::wstring buffer(size / sizeof(wchar_t) + 1, L'\0');
            if (RegGetValueW(HKEY_CURRENT_USER, key, L"Languages", RRF_RT_REG_MULTI_SZ, nullptr, buffer.data(),
                             &size) == ERROR_SUCCESS) {
                for (const wchar_t* entry = buffer.c_str(); *entry; entry += std::wcslen(entry) + 1) {
                    languages.push_back(wideToUtf8Text(entry));
                }
            }
        }
        if (languages.empty()) {
            wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
            if (GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH) > 0) languages.push_back(wideToUtf8Text(name));
        }
        systemLanguagesRead_ = std::move(languages);
    }
    return *systemLanguagesRead_;
}

std::vector<std::string> App::subtitleWanted() const {
    return subtitleLanguagePreference(clampSubtitleLanguage(subtitleSettings_.language), systemLanguages());
}

std::wstring App::subtitleLocale() const {
    const auto wanted = subtitleWanted();
    if (wanted.empty()) return {};
    const std::string& first = wanted.front();
    if (first == "zh-Hant") return L"zh-Hant";
    if (first == "zh-Hans" || first == "zh") return L"zh-Hans";
    if (first == "ja") return L"ja-JP";
    if (first == "ko") return L"ko-KR";
    return {};
}

SourceOptions App::localSourceOptions() const {
    SourceOptions options;
    options.readSubtitles = true;
    options.chooseSubtitle = [wanted = subtitleWanted()](const std::vector<SubtitleTrackInfo>& tracks) {
        // The text streams first, as before pictures were shown; a stream
        // of pictures only where the file has no text to show.
        for (const bool pictures : {false, true}) {
            std::vector<SubtitleCandidate> candidates;
            std::vector<int> streams;
            for (const auto& track : tracks) {
                if (!(pictures ? track.pictures : track.text)) continue;
                candidates.push_back(
                    {track.language, utf8ToWideText(track.title), track.isDefault, track.forced, false});
                streams.push_back(track.streamIndex);
            }
            const int best = chooseSubtitle(candidates, wanted);
            if (best >= 0) return streams[static_cast<std::size_t>(best)];
        }
        return -1;
    };
    return options;
}

// ---------------------------------------------------------------------------
// What a pane offers, and what it shows

std::vector<App::SubtitleOption> App::subtitleOptions(std::size_t pane) const {
    std::vector<SubtitleOption> options;
    if (pane >= sources_.size()) return options;
    const bool emby = embyPanes_[pane].has_value();
    if (emby) {
        for (const auto& stream : embyPanes_[pane]->streams) {
            if (stream.type != "Subtitle") continue;
            SubtitleOption option;
            // A stream inside the file is read from the file as it comes,
            // which the server sends unchanged: the server itself takes as
            // long to pull one out of a large file as to read the file.
            const bool inVideo = embyStreamReadWithVideo(pane, stream);
            option.what = {inVideo ? SubtitleKind::Embedded : SubtitleKind::EmbyStream, stream.index, {}};
            option.label = utf8ToWideText(emby::streamLabel(stream));
            const std::wstring title = utf8ToWideText(stream.title);
            if (!title.empty() && option.label.find(title) == std::wstring::npos) option.label += L"  \x00B7  " + title;
            // A stream of pictures is shown only from the file: the server
            // has no text of it to hand over.
            option.pictures = !stream.isTextSubtitle;
            option.usable = stream.isTextSubtitle || inVideo;
            if (!option.usable) option.label += L"  (pictures, not shown)";
            // The title is the file name's own part for a file beside the
            // video; the display title spells the language out.
            option.candidate = {stream.language, title + L" " + utf8ToWideText(stream.displayTitle),
                                stream.isDefault, stream.isForced, stream.isExternal};
            options.push_back(std::move(option));
        }
    }
    const std::filesystem::path video = emby ? std::filesystem::path() : std::filesystem::path(paths_[pane]);
    for (const auto& file : subtitleFiles_[pane]) {
        SubtitleOption option;
        option.what = {SubtitleKind::File, -1, file};
        option.label = file.filename().wstring();
        option.candidate = {std::string(), sidecarSuffix(video, file), false, false, true};
        // A file already found to hold no line, or too large to be read, is
        // not offered again: the step key would stop at it each time round.
        // One that could not be read stays on the menu to be tried by hand,
        // but the player and the step key pass it over, or a share that has
        // gone away would be read round and round.
        switch (subtitleFileState(pane, file)) {
        case SubtitleRead::NoLines:
            option.usable = false;
            option.label += L"  (no lines)";
            break;
        case SubtitleRead::TooLarge:
            option.usable = false;
            option.label += L"  (too large)";
            break;
        case SubtitleRead::Unreadable:
            option.unreadable = true;
            option.label += L"  (could not be read)";
            break;
        default:
            break;
        }
        options.push_back(std::move(option));
    }
    if (!emby && sources_[pane]) {
        for (const auto& track : sources_[pane]->subtitleTracks()) {
            SubtitleOption option;
            option.what = {SubtitleKind::Embedded, track.streamIndex, {}};
            option.label = subtitleTrackLabel(track);
            option.pictures = track.pictures;
            option.usable = track.text || track.pictures;
            if (!option.usable) option.label += L"  (pictures, not shown)";
            option.candidate = {track.language, utf8ToWideText(track.title), track.isDefault, track.forced, false};
            options.push_back(std::move(option));
        }
    }
    return options;
}

bool App::embyStreamReadWithVideo(std::size_t pane, const emby::MediaStream& stream) const {
    if (stream.isExternal || (!stream.isTextSubtitle && !emby::isPictureSubtitleCodec(stream.codec))) return false;
    // The server numbers the streams inside a file as FFmpeg does.
    const auto& source = sources_[pane];
    if (!source || !source->ready()) return true;
    return source->hasSubtitleReader(stream.index);
}

std::wstring App::subtitleLabel(std::size_t pane) const {
    if (pane >= sources_.size() || subtitleSelection_[pane].kind == SubtitleKind::None) return L"Off";
    for (const auto& option : subtitleOptions(pane)) {
        if (option.what == subtitleSelection_[pane]) return option.label;
    }
    return subtitleSelection_[pane].kind == SubtitleKind::File
        ? subtitleSelection_[pane].file.filename().wstring() : L"Subtitles";
}

std::wstring App::subtitleOptionKey(const SubtitleSelection& what) {
    return std::to_wstring(static_cast<int>(what.kind)) + L"|" + std::to_wstring(what.stream) + L"|" + what.file.wstring();
}

void App::chooseSubtitleOption(std::size_t pane, const std::wstring& key) {
    for (const auto& option : subtitleOptions(pane)) {
        if (!option.usable || subtitleOptionKey(option.what) != key) continue;
        selectSubtitle(pane, option.what, true);
        showNotice(L"Subtitles: " + option.label);
        return;
    }
}

void App::selectSubtitle(std::size_t pane, const SubtitleSelection& selection, bool byViewer) {
    if (pane >= sources_.size()) return;
    if (byViewer) subtitleChosenByViewer_[pane] = true;
    if (byViewer && embyPanes_[pane]) {
        // For the reports: the server's stream, or none at all. A file of
        // this computer's is nothing the server has a number for.
        auto& told = embyPanes_[pane]->viewerTracks.subtitle;
        if (selection.kind == SubtitleKind::None) told = -1;
        else if (selection.kind == SubtitleKind::File) told.reset();
        else told = selection.stream;
    }
    // The Subtitles menu has no switch of its own: a subtitle picked from it
    // or stepped to is one the viewer wants to see.
    if (byViewer && selection.kind != SubtitleKind::None && !subtitlesShownFor(subtitleSettings_, pane)) {
        setSubtitlesShownFor(subtitleSettings_, pane, true);
        scheduleAppSettingsSave();
    }
    subtitleSelection_[pane] = selection;
    subtitleCycleAnchor_[pane] = {};
    skipBackSubtitles_[pane] = {};
    loadSubtitle(pane, selection);
}

// Has the lines of a subtitle read, for a choice or for a step back.
void App::loadSubtitle(std::size_t pane, const SubtitleSelection& selection) {
    subtitles_[pane].reset();
    if (embyPanes_[pane]) embyPanes_[pane]->subtitleStream = -1;
    switch (selection.kind) {
    case SubtitleKind::EmbyStream:
        embyLoadSubtitle(pane, selection.stream);
        break;
    case SubtitleKind::File:
        loadSubtitleFile(pane, selection.file);
        break;
    case SubtitleKind::Embedded:
        // The source has been reading every text stream alongside the
        // video, so the lines of this one are there as far as it has read.
        if (sources_[pane]) sources_[pane]->setSubtitleTrack(selection.stream);
        if (embyPanes_[pane]) {
            appendDiagnostic("Emby: subtitle stream " + std::to_string(selection.stream) +
                             " is read from the video, pane=" + std::to_string(pane + 1));
        }
        break;
    default:
        break;
    }
}

void App::autoChooseSubtitle(std::size_t pane, int serverDefault) {
    if (pane >= sources_.size() || subtitleChosenByViewer_[pane]) return;
    const auto options = subtitleOptions(pane);
    const int best = preferredSubtitle(pane, options, serverDefault);
    if (best < 0) return;
    const SubtitleOption& option = options[static_cast<std::size_t>(best)];
    if (!(subtitleSelection_[pane] == option.what)) selectSubtitle(pane, option.what, false);
}

int App::preferredSubtitle(std::size_t pane, const std::vector<SubtitleOption>& options, int serverDefault) const {
    if (pane >= sources_.size()) return -1;
    // An Emby item's streams are one list, whether the server hands a
    // stream over or the video carries it.
    const bool emby = embyPanes_[pane].has_value();
    const auto group = [&](SubtitleKind kind) {
        return emby && kind == SubtitleKind::Embedded ? SubtitleKind::EmbyStream : kind;
    };
    // The account's own preference, where the server had one to apply.
    if (serverDefault >= 0) {
        for (std::size_t i = 0; i < options.size(); ++i) {
            if (options[i].usable && group(options[i].what.kind) == SubtitleKind::EmbyStream &&
                options[i].what.stream == serverDefault) {
                return static_cast<int>(i);
            }
        }
    }
    // Otherwise the language wanted; a file put beside the video before a
    // stream inside it.
    // Text before pictures: a stream of pictures is chosen only where
    // nothing with text is, so what was chosen before they were shown is
    // chosen still.
    const auto wanted = subtitleWanted();
    for (const bool pictures : {false, true}) {
        for (const SubtitleKind kind : {SubtitleKind::EmbyStream, SubtitleKind::File, SubtitleKind::Embedded}) {
            std::vector<SubtitleCandidate> candidates;
            std::vector<std::size_t> indexes;
            for (std::size_t i = 0; i < options.size(); ++i) {
                if (!options[i].usable || options[i].unreadable || options[i].pictures != pictures ||
                    group(options[i].what.kind) != kind) {
                    continue;
                }
                candidates.push_back(options[i].candidate);
                indexes.push_back(i);
            }
            const int best = chooseSubtitle(candidates, wanted);
            if (best >= 0) return static_cast<int>(indexes[static_cast<std::size_t>(best)]);
        }
    }
    return -1;
}

void App::adoptEmbeddedSubtitles() {
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        if (!subtitleEmbeddedPending_[pane]) continue;
        const auto& source = sources_[pane];
        if (!source || !source->error().empty()) {
            subtitleEmbeddedPending_[pane] = false;
            continue;
        }
        if (!source->ready()) continue;
        subtitleEmbeddedPending_[pane] = false;
        if (embyPanes_[pane]) {
            // The stream shown was taken to be inside the file before the
            // file was open; one the source does not read after all (more
            // text streams than it reads, a codec it cannot) is asked of the
            // server. The viewer's choice stays theirs: it is the same stream.
            const SubtitleSelection selection = subtitleSelection_[pane];
            if (selection.kind != SubtitleKind::Embedded) continue;
            if (source->hasSubtitleReader(selection.stream)) continue;
            // A stream of pictures the source does not read is not shown at
            // all: the server has no text of it to hand over.
            const auto& streams = embyPanes_[pane]->streams;
            const auto listed = std::find_if(streams.begin(), streams.end(), [&](const emby::MediaStream& stream) {
                return stream.type == "Subtitle" && stream.index == selection.stream;
            });
            if (listed != streams.end() && !listed->isTextSubtitle) {
                appendDiagnostic("Emby: picture subtitle stream " + std::to_string(selection.stream) +
                                 " is not read from the video and is not shown, pane=" + std::to_string(pane + 1));
                selectSubtitle(pane, {}, false);
                continue;
            }
            appendDiagnostic("Emby: subtitle stream " + std::to_string(selection.stream) +
                             " is not read from the video; asking the server, pane=" + std::to_string(pane + 1));
            selectSubtitle(pane, {SubtitleKind::EmbyStream, selection.stream, {}}, false);
            continue;
        }
        if (subtitleChosenByViewer_[pane] || subtitleSelection_[pane].kind != SubtitleKind::None) continue;
        const int stream = source->subtitleTrack();
        if (stream < 0) continue;
        subtitleSelection_[pane] = {SubtitleKind::Embedded, stream, {}};
        appendDiagnostic("Subtitles: stream " + std::to_string(stream) + " inside the file is shown, pane=" +
                         std::to_string(pane + 1));
    }
}

// ---------------------------------------------------------------------------
// Files

App::SidecarScan App::scanSidecars(const std::wstring& path, const std::vector<std::string>& wanted) {
    SidecarScan scan;
    std::error_code code;
    const std::filesystem::path video(path);
    const std::wstring stem = video.stem().wstring();
    if (stem.empty()) return scan;
    for (std::filesystem::directory_iterator entry(video.parent_path(), code), end;
         !code && entry != end; entry.increment(code)) {
        if (!entry->is_regular_file(code)) continue;
        const auto& candidate = entry->path();
        if (!isSubtitleExtension(candidate.extension().wstring())) continue;
        // "movie.srt" and "movie.en.srt" both belong to "movie.mkv".
        if (subtitleNameFitsVideo(candidate.stem().wstring(), stem)) scan.files.push_back(candidate);
    }
    std::sort(scan.files.begin(), scan.files.end());
    if (scan.files.empty()) return scan;
    // The file whose name says the wanted language; failing that the first,
    // as before. One that holds no line gives way to the next best.
    std::vector<SubtitleCandidate> candidates;
    for (const auto& file : scan.files) {
        candidates.push_back({std::string(), sidecarSuffix(video, file), false, false, true});
    }
    std::size_t attempts = 0;
    for (const std::size_t index : rankSubtitles(candidates, wanted)) {
        if (attempts++ >= kSidecarReadAttempts) break;
        auto read = readSubtitleFile(scan.files[index], wanted);
        if (read.track) {
            scan.chosen = static_cast<int>(index);
            scan.track = std::move(read.track);
            break;
        }
        // Why the file was passed over goes back with the scan.
        scan.failed.emplace_back(scan.files[index], read.result);
    }
    return scan;
}

void App::loadSidecarSubtitles(std::size_t pane, const std::wstring& path, bool sameMedia) {
    if (pane >= sources_.size()) return;
    subtitleFiles_[pane].clear();
    subtitles_[pane].reset();
    subtitleSelection_[pane] = {};
    // A scan from before the same video was opened again comes back to it
    // too: the same folder, applied as the one made now is.
    if (!sameMedia || subtitleSerial_[pane] == 0) subtitleSerial_[pane] = ++subtitleSerialCounter_;
    const std::uint64_t serial = subtitleSerial_[pane];
    if (emby::isLocator(path) || path.find(L"://") != std::wstring::npos) return;
    // The listing and the read happen off the window thread: a share that
    // has gone away must not freeze the player. The result comes back
    // through the main-thread queue and is dropped if the pane moved on.
    std::thread([queue = mainQueue_, this, serial, path, wanted = subtitleWanted()] {
        SidecarScan scan = scanSidecars(path, wanted);
        queue->post([this, serial, scan = std::move(scan)]() mutable {
            if (const auto pane = subtitlePaneWithSerial(serial)) applySidecarScan(*pane, serial, std::move(scan));
        });
    }).detach();
}

void App::applySidecarScan(std::size_t pane, std::uint64_t serial, SidecarScan scan) {
    if (pane >= sources_.size() || subtitleSerial_[pane] != serial) return;
    // A file loaded by hand meanwhile stays, after the ones found.
    auto files = std::move(scan.files);
    for (const auto& held : subtitleFiles_[pane]) {
        if (std::find(files.begin(), files.end(), held) == files.end()) files.push_back(held);
    }
    subtitleFiles_[pane] = std::move(files);
    // What the scan found the files it read to be holds whoever chooses.
    for (const auto& [file, read] : scan.failed) noteSubtitleRead(pane, file, read);
    if (scan.chosen >= 0 && scan.track) {
        noteSubtitleRead(pane, subtitleFiles_[pane][static_cast<std::size_t>(scan.chosen)], SubtitleRead::Lines);
    }
    if (scan.chosen < 0 || !scan.track || subtitleChosenByViewer_[pane]) return;
    // A file beside the video is shown rather than a stream inside it, as
    // most players do; the menu turns it off.
    subtitleSelection_[pane] = {SubtitleKind::File, -1, subtitleFiles_[pane][static_cast<std::size_t>(scan.chosen)]};
    subtitles_[pane] = std::move(scan.track);
}

std::optional<std::size_t> App::subtitlePaneWithSerial(std::uint64_t serial) const {
    if (serial == 0) return std::nullopt;
    for (std::size_t pane = 0; pane < subtitleSerial_.size(); ++pane) {
        if (subtitleSerial_[pane] == serial) return pane;
    }
    return std::nullopt;
}

App::PaneVideo App::paneVideo(std::size_t pane) const {
    if (!paneLogicallyLoaded(pane)) return {};
    return {subtitleSerial_[pane], pane, paths_[pane]};
}

std::optional<std::size_t> App::paneOfVideo(const PaneVideo& video) const {
    if (video.serial == 0) return std::nullopt;
    if (const auto pane = subtitlePaneWithSerial(video.serial)) {
        return sources_[*pane] || !paths_[*pane].empty() ? pane : std::nullopt;
    }
    if (video.path.empty() || paths_[video.pane] != video.path) return std::nullopt;
    return video.pane;
}

void App::loadSubtitleFile(std::size_t pane, const std::filesystem::path& file) {
    if (pane >= sources_.size()) return;
    if (subtitleSerial_[pane] == 0) subtitleSerial_[pane] = ++subtitleSerialCounter_;
    const std::uint64_t serial = subtitleSerial_[pane];
    std::thread([queue = mainQueue_, this, serial, file, wanted = subtitleWanted()] {
        auto read = readSubtitleFile(file, wanted);
        queue->post([this, serial, file, read = std::move(read)]() mutable {
            const auto found = subtitlePaneWithSerial(serial);
            if (!found) return;
            // What the file turned out to be holds for this video whatever
            // was chosen meanwhile; one that reads now is offered again.
            noteSubtitleRead(*found, file, read.result);
            // Another choice made while the file was being read stands.
            const SubtitleSelection asked{SubtitleKind::File, -1, file};
            if (!(drawnSubtitle(*found) == asked)) return;
            if (!read.track) {
                if (subtitleSelection_[*found].kind == SubtitleKind::None) {
                    // Borrowed by a step back: nobody chose it, so nothing is
                    // said. The next step passes this file over.
                    skipBackSubtitles_[*found] = {};
                    return;
                }
                subtitleSelection_[*found] = {};
                showNotice(subtitleReadNotice(read.result, file));
                // Chosen by the player, not the viewer: the next best takes
                // its place, never this file again. The viewer's own choice
                // is left at nothing.
                if (!subtitleChosenByViewer_[*found]) autoChooseSubtitle(*found);
                return;
            }
            appendDiagnostic("Subtitles: file loaded, " + std::to_string(read.track->cues.size()) + " cues, pane=" +
                             std::to_string(*found + 1));
            subtitles_[*found] = std::move(read.track);
        });
    }).detach();
}

SubtitleRead App::subtitleFileState(std::size_t pane, const std::filesystem::path& file) const {
    if (pane >= subtitleFilesFailed_.size()) return SubtitleRead::Lines;
    for (const auto& [failed, read] : subtitleFilesFailed_[pane]) {
        if (failed == file) return read;
    }
    return SubtitleRead::Lines;
}

void App::noteSubtitleRead(std::size_t pane, const std::filesystem::path& file, SubtitleRead read) {
    if (pane >= subtitleFilesFailed_.size()) return;
    auto& failures = subtitleFilesFailed_[pane];
    const auto known = std::find_if(failures.begin(), failures.end(),
                                    [&](const auto& entry) { return entry.first == file; });
    if (read == SubtitleRead::Lines) {
        if (known != failures.end()) failures.erase(known);
    } else if (known != failures.end()) {
        known->second = read;
    } else {
        failures.emplace_back(file, read);
    }
}

void App::addSubtitleFile(std::size_t pane, const std::filesystem::path& file) {
    if (pane >= sources_.size()) return;
    if (!paneLogicallyLoaded(pane)) {
        // An Emby item still being resolved, also when asked of the server
        // again for a decoder or renderer change, has nothing to show them
        // on; the Load dialog answered meanwhile says so.
        if (paneOpening(pane)) showNotice(L"The video is still opening; open its subtitles again once it plays");
        return;
    }
    auto& files = subtitleFiles_[pane];
    if (std::find(files.begin(), files.end(), file) == files.end()) files.push_back(file);
    selectSubtitle(pane, {SubtitleKind::File, -1, file}, true);
    showNotice(L"Subtitles: " + file.filename().wstring());
}

void App::loadSubtitleDialog(std::size_t pane) {
    if (pane >= sources_.size()) return;
    if (!paneLogicallyLoaded(pane)) {
        // As for the file the dialog returns: a menu left open over an Emby
        // item asked of the server again is told why nothing opens.
        if (paneOpening(pane)) showNotice(L"The video is still opening; open its subtitles again once it plays");
        return;
    }
    FileDialogRequest request{
        .filter = L"Subtitles (*.srt;*.ass;*.ssa;*.vtt)\0*.srt;*.ass;*.ssa;*.vtt\0All files\0*.*\0"};
    // Beside the video is where its subtitles usually are.
    if (!paths_[pane].empty() && !emby::isLocator(paths_[pane]) && paths_[pane].find(L"://") == std::wstring::npos) {
        request.folder = std::filesystem::path(paths_[pane]).parent_path().wstring();
    }
    // The player goes on playing under the dialog and may have moved the
    // pane on to its next video, or swapped it, by the time a file is
    // picked: the file is for the video the dialog was opened on.
    const std::uint64_t serial = subtitleSerial_[pane];
    const auto path = openFileDialog(window_, request);
    if (!path) return;
    if (serial != 0) {
        const auto found = subtitlePaneWithSerial(serial);
        if (!found) {
            showNotice(L"That video is no longer playing; its subtitles were not loaded");
            return;
        }
        pane = *found;
    }
    addSubtitleFile(pane, *path);
}

// ---------------------------------------------------------------------------
// The viewer's choices

int App::subtitlePane() const {
    if (subtitleBrowserShown()) return subtitleBrowserPane();
    if (const int pane = commandPane(); pane >= 0) return pane;
    if (const int single = singleLoadedPane(); single >= 0) return single;
    int first = -1;
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        if (!paneLogicallyLoaded(pane)) continue;
        if (subtitleSelection_[pane].kind != SubtitleKind::None) return static_cast<int>(pane);
        if (first < 0) first = static_cast<int>(pane);
    }
    return first;
}

// "V2 subtitles" beside other videos, "Subtitles" for the only one.
std::wstring App::subtitleNoticeName(std::size_t pane) const {
    return severalPanesLoaded() ? paneLabel(pane) + L" subtitles" : std::wstring(L"Subtitles");
}

void App::toggleSubtitlesShown(std::size_t pane) {
    if (pane >= kMaxPanes) return;
    const bool shown = !subtitlesShownFor(subtitleSettings_, pane);
    setSubtitlesShownFor(subtitleSettings_, pane, shown);
    skipBackSubtitles_[pane].until = 0.0;  // the switch has the last word
    showNotice(subtitleNoticeName(pane) + (shown ? L" shown" : L" hidden"));
    scheduleAppSettingsSave();
}

bool App::subtitlesSwitchedOn(int pane) const {
    if (pane < 0 || pane >= static_cast<int>(kMaxPanes)) return false;
    const auto index = static_cast<std::size_t>(pane);
    return subtitlesShownFor(subtitleSettings_, index) && subtitleSelection_[index].kind != SubtitleKind::None;
}

const App::SubtitleSelection& App::drawnSubtitle(std::size_t pane) const {
    const auto& chosen = subtitleSelection_[pane];
    return chosen.kind != SubtitleKind::None ? chosen : skipBackSubtitles_[pane].borrowed;
}

bool App::subtitlesDrawn(std::size_t pane) const {
    return subtitlesSwitchedOn(static_cast<int>(pane)) || skipBackSubtitles_[pane].until > 0.0;
}

PaneArray<double> App::currentSourceTimes() const {
    PaneArray<double> times{};
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) times[pane] = currentSourceTime(pane);
    return times;
}

void App::skipBack(double seconds) {
    const auto from = currentSourceTimes();
    seekRelative(-seconds);
    showSubtitlesSkippedBack(from);
}

// Each video by its own time, so whichever the step moved -- all of them, one
// with its own timeline, one paused alone -- and no other.
void App::showSubtitlesSkippedBack(const PaneArray<double>& from) {
    if (!subtitleSettings_.afterSkipBack) return;
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        const auto& source = sources_[pane];
        if (!source || !source->ready() || !(source->duration() > 0.0) ||
            subtitlesSwitchedOn(static_cast<int>(pane))) {
            continue;
        }
        auto& back = skipBackSubtitles_[pane];
        back.seen = currentSourceTime(pane);
        back.until = std::min(skipBackSubtitlesUntil(back.until, from[pane], back.seen), source->duration());
        if (!(back.until > 0.0) || subtitleSelection_[pane].kind != SubtitleKind::None) continue;
        // None chosen: the one the switch would choose, without choosing it.
        // Looked for at each step: the language wanted, the files and the
        // server's list may be others by now.
        const auto wanted = subtitleToBorrow(pane);
        if (wanted.kind == SubtitleKind::None) {
            back.until = 0.0;
        } else if (!(back.borrowed == wanted)) {
            back.borrowed = wanted;
            loadSubtitle(pane, wanted);
        }
    }
}

App::SubtitleSelection App::subtitleToBorrow(std::size_t pane) {
    auto options = subtitleOptions(pane);
    auto* refused = embyPanes_[pane] ? &embyPanes_[pane]->subtitlesRefused : nullptr;
    for (;;) {
        for (auto& option : options) {
            option.unreadable = option.unreadable || (refused && option.what.kind == SubtitleKind::EmbyStream &&
                                                      refused->contains(option.what.stream));
        }
        const int best = preferredSubtitle(pane, options, -1);
        if (best >= 0) return options[static_cast<std::size_t>(best)].what;
        // With nothing else to show, one the server would not hand over is
        // asked for again; one without lines is not.
        if (!refused || std::erase_if(*refused, [](const auto& each) { return each.second == SubtitleRead::Unreadable; }) == 0) {
            return {};
        }
        options = subtitleOptions(pane);
    }
}

void App::endSkipBackSubtitles() {
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        auto& back = skipBackSubtitles_[pane];
        if (!(back.until > 0.0) || !sources_[pane]) continue;
        const double at = currentSourceTime(pane);
        // Back by its own loop, however short, as tick() tells it: every
        // seek moves lastVideoMappedTimes_ along.
        const bool wrapped = lastVideoMappedTimes_[pane] >= 0.0 && at + 0.020 < lastVideoMappedTimes_[pane];
        if (wrapped || skipBackSubtitlesOver(back.until, back.seen, at)) back.until = 0.0;
        back.seen = at;
    }
}

void App::toggleSubtitles(int target) {
    if (target < 0 || target >= static_cast<int>(sources_.size())) return;
    const auto pane = static_cast<std::size_t>(target);
    if (subtitleSelection_[pane].kind != SubtitleKind::None) {
        toggleSubtitlesShown(pane);
        return;
    }
    // Nothing chosen for this video: what the player would have chosen, the
    // viewer's earlier choice of Off notwithstanding. As for the step: an
    // Emby item still being resolved lists no streams until the reply, and a
    // file loaded by hand would be chosen in place of them, so the choice is
    // left alone.
    if (!sources_[pane] && paneOpening(pane)) {
        showNotice(L"The video is still opening; open its subtitles again once it plays");
        return;
    }
    const auto options = subtitleOptions(pane);
    const int best = preferredSubtitle(pane, options, -1);
    if (best < 0) {
        // A file loaded for it later is shown.
        if (!subtitlesShownFor(subtitleSettings_, pane)) {
            setSubtitlesShownFor(subtitleSettings_, pane, true);
            scheduleAppSettingsSave();
        }
        showNotice(L"This video has no subtitles  (Alt+O loads a file)");
        return;
    }
    const SubtitleOption& option = options[static_cast<std::size_t>(best)];
    selectSubtitle(pane, option.what, true);
    showNotice(L"Subtitles: " + option.label);
}

void App::cycleSubtitle(std::size_t pane) {
    if (pane >= sources_.size()) return;
    // An Emby item still being resolved, also when asked of the server again
    // for a decoder or renderer change, has no streams listed until the
    // reply: a step would go round the files loaded by hand alone and could
    // put one in place of the viewer's stream. The choice is left alone --
    // also while the device is rebuilt, when every pane with a path reads as
    // loaded. With no source, only such an item reads as opening.
    if (!sources_[pane] && paneOpening(pane)) {
        showNotice(L"The video is still opening; open its subtitles again once it plays");
        return;
    }
    const auto options = subtitleOptions(pane);
    // A file that could not be read is left to the menu.
    const auto stepped = [](const SubtitleOption& option) { return option.usable && !option.unreadable; };
    const auto usable = static_cast<std::size_t>(std::count_if(options.begin(), options.end(), stepped));
    if (usable == 0) {
        showNotice(L"This video has no subtitles  (Alt+O loads a file)");
        return;
    }
    // Off, then each in turn, then off again. The step goes on from what is
    // shown -- or from what the last step chose, when that was a file that
    // turned out to hold no line and nothing is shown for it.
    const SubtitleSelection from = subtitleSelection_[pane].kind != SubtitleKind::None
        ? subtitleSelection_[pane] : subtitleCycleAnchor_[pane];
    std::size_t start = 0;
    if (from.kind != SubtitleKind::None) {
        for (std::size_t i = 0; i < options.size(); ++i) {
            if (options[i].what == from) start = i + 1;
        }
    }
    std::size_t next = start;
    while (next < options.size() && !stepped(options[next])) ++next;
    if (next >= options.size()) {
        selectSubtitle(pane, {}, true);
        showNotice(L"Subtitles off");
        return;
    }
    const SubtitleOption& option = options[next];
    selectSubtitle(pane, option.what, true);
    subtitleCycleAnchor_[pane] = option.what;
    const auto number = std::count_if(options.begin(), options.begin() + static_cast<std::ptrdiff_t>(next) + 1, stepped);
    showNotice(L"Subtitles " + std::to_wstring(number) + L"/" + std::to_wstring(usable) + L":  " + option.label);
}

void App::nudgeSubtitleDelay(std::size_t pane, double seconds) {
    if (pane >= sources_.size()) return;
    subtitleDelay_[pane] = std::clamp(subtitleDelay_[pane] + seconds, -kSubtitleDelayLimit, kSubtitleDelayLimit);
    if (std::abs(subtitleDelay_[pane]) < 0.0005) subtitleDelay_[pane] = 0.0;
    showNotice(std::wstring(L"Subtitles ") + (seconds < 0.0 ? L"earlier" : L"later") + L"  (" +
               signedSeconds(subtitleDelay_[pane]) + L")");
}

void App::resetSubtitleDelay(std::size_t pane) {
    if (pane >= sources_.size()) return;
    subtitleDelay_[pane] = 0.0;
    showNotice(L"Subtitles timed as their file says");
}

bool App::lineUpSubtitle(std::size_t pane, double start, double now) {
    if (pane >= sources_.size()) return false;
    const auto delay = subtitleDelayLiningUp(start, now, kSubtitleDelayLimit);
    if (!delay) {
        showNotice(L"Too far apart: subtitles move by 10 minutes at most");
        return false;
    }
    subtitleDelay_[pane] = *delay;
    showNotice(subtitleNoticeName(pane) + L" lined up  (" + signedSeconds(*delay) + L")");
    return true;
}

void App::setSubtitleSize(float size) {
    subtitleSettings_.size = size;
    subtitleSettings_ = clampSubtitleSettings(subtitleSettings_);
    showNotice(L"Subtitle size " + percentText(subtitleSettings_.size));
    scheduleAppSettingsSave();
}

void App::setSubtitlePosition(float position) {
    subtitleSettings_.position = position;
    subtitleSettings_ = clampSubtitleSettings(subtitleSettings_);
    showNotice(subtitleSettings_.position > 0.0F
                   ? L"Subtitles raised " + percentText(subtitleSettings_.position)
                   : std::wstring(L"Subtitles where their style puts them"));
    scheduleAppSettingsSave();
}

void App::setSubtitleLanguage(int language) {
    subtitleSettings_.language = language;
    subtitleSettings_ = clampSubtitleSettings(subtitleSettings_);
    showNotice(std::wstring(L"Subtitle language: ") +
               subtitleLanguageName(clampSubtitleLanguage(subtitleSettings_.language)));
    // What is playing follows, where the viewer has not chosen for it.
    for (std::size_t pane = 0; pane < sources_.size(); ++pane) {
        if (paneLogicallyLoaded(pane)) autoChooseSubtitle(pane);
    }
    scheduleAppSettingsSave();
}

// ---------------------------------------------------------------------------
// libass

PlainSubtitleStyle App::plainSubtitleStyle() const {
    return {plainSubtitleFont(subtitleWanted()), subtitleSettings_.background};
}

bool App::syncAssSubtitles(std::size_t pane) {
    if (pane >= sources_.size() || !sources_[pane]) return false;
    const SubtitleSelection& selection = drawnSubtitle(pane);
    if (selection.kind == SubtitleKind::None) return false;
    AssPane& state = assPanes_[pane];
    // One libass per video: the fonts a video brought are not another's.
    // One that could not be set up is not tried again for the same video.
    if (state.serial != subtitleSerial_[pane] || (!state.subtitles && !state.failed)) {
        state = AssPane{};
        state.serial = subtitleSerial_[pane];
        state.subtitles = AssSubtitles::create();
        if (!state.subtitles) {
            state.failed = true;
            appendDiagnostic("Subtitles: libass could not be set up; plain lines are drawn, pane=" +
                             std::to_string(pane + 1));
        }
    }
    if (!state.subtitles) return false;
    AssSubtitles& ass = *state.subtitles;
    const PlainSubtitleStyle plain = plainSubtitleStyle();
    ass.setFallbackFont(plain.font);
    if (!state.fontsTaken && sources_[pane]->ready()) {
        state.fontsTaken = true;
        if (const auto fonts = sources_[pane]->fonts(); fonts && !fonts->empty()) ass.addFonts(*fonts);
    }

    if (selection.kind == SubtitleKind::Embedded) {
        // A stream inside the file: its header once, then its events as the
        // video worker reads them, each handed over once.
        const bool current = !state.track && state.stream == selection.stream &&
                             (!state.plain || state.plainStyle == plain);
        if (!current) {
            std::string header;
            bool streamPlain = false;
            // Not open yet, or not one that is read: the plain lines, if any.
            if (!sources_[pane]->subtitleStreamHeader(selection.stream, header, streamPlain)) return false;
            // An ASS stream without its header (a Matroska track missing its
            // CodecPrivate) names no format for its events, and libass would
            // take none of them: it is drawn under the plain header instead.
            if (header.empty()) streamPlain = true;
            state.track.reset();
            state.stream = selection.stream;
            state.events = 0;
            state.plain = streamPlain;
            state.plainStyle = plain;
            // FFmpeg gives a plain stream a stand-in header of its own; it is
            // drawn like a plain file instead.
            state.failed = !ass.startStream(streamPlain ? plainSubtitleHeader(plain) : header, streamPlain);
        }
        if (state.failed) return false;
        std::vector<SubtitleEvent> events;
        state.events = sources_[pane]->subtitleEventsSince(selection.stream, state.events, events);
        for (const auto& event : events) ass.addEvent(event);
        return true;
    }

    // A file, or a server's stream: read and parsed whole off this thread.
    const auto& track = subtitles_[pane];
    if (!track || track->text.empty()) return false;
    const bool current = state.track == track && (!state.plain || state.plainStyle == plain);
    if (!current) {
        state.track = track;
        state.stream = -1;
        state.events = 0;
        state.plain = !track->ass;
        state.plainStyle = plain;
        std::string script = track->ass ? track->text : plainSubtitleScript(track->text, plain);
        state.failed = !ass.loadScript(std::move(script), state.plain);
        if (state.failed) {
            appendDiagnostic("Subtitles: libass read no event from the script; plain lines are drawn, pane=" +
                             std::to_string(pane + 1));
        }
    }
    return !state.failed;
}

std::shared_ptr<const SubtitleBitmap> App::renderAssSubtitles(std::size_t pane, double seconds, bool& drawn,
                                                              POINT& origin) {
    drawn = false;
    if (!syncAssSubtitles(pane)) return nullptr;
    drawn = true;
    const RectF& cell = chromeCells_[pane];
    int videoWidth = sources_[pane]->videoWidth();
    int videoHeight = sources_[pane]->videoHeight();
    // A picture stored on its side is drawn upright, and a script is placed
    // against the upright frame: its stored height is the frame's width.
    if (turnedSideways(sources_[pane]->videoQuarterTurns())) std::swap(videoWidth, videoHeight);
    // The picture as the renderer shapes it: the shown frame's own shape.
    // libass is still given the size read at open as its storage size and
    // works out the pixels' shape from it and the frame, so the rectangles
    // take the pixel aspect against that same size -- a DVD's 64:45, so a
    // script's lines stretch with its pixels, and square for a broadcast
    // that opened at 1920x1080 and now shows 1440x1080 at 4:3, 16:9 alike.
    const float pixelAspect =
        storedPixelAspect(videoWidth, videoHeight, sources_[pane]->videoDisplayAspect());
    const PaneView& view = shownView(pane);
    const ViewMode mode = view.mode;
    const AssPane& state = assPanes_[pane];
    const SubtitlePlacement placement = subtitlePlacement(
        cell, visiblePictureRect(cell, videoWidth, videoHeight, mode, pixelAspect),
        pictureRect(cell, videoWidth, videoHeight, mode, view.zoom, pixelAspect), videoWidth,
        videoHeight, state.plain);
    const SubtitleFrame& frame = placement.frame;
    if (frame.width <= 0 || frame.height <= 0) return nullptr;
    origin = {placement.originX, placement.originY};

    SubtitleLook look;
    look.fontScale = subtitleSettings_.size;
    look.videoMatrix = sources_[pane]->colourMatrix();
    // libass raises the bottom lines by a share of the height between their
    // place and the top of the frame.
    double raise = static_cast<double>(subtitleSettings_.position) * 100.0;
    // Clear of the transport bar and of the pane's label or strip while up,
    // as far as they reach into the frame -- at once when each is half in,
    // not with every frame of its slide or fade, for each change of the line
    // position empties libass's caches.
    if (const float clearance = paneSubtitleClearance(pane, true); clearance > 0.0F) {
        const double cover = static_cast<double>(clearance) -
                             (static_cast<double>(cell.y + cell.height) - (placement.originY + frame.height));
        if (cover > 0.0) raise += 100.0 * cover / frame.height;
    }
    look.raise = std::min(std::round(raise * 10.0) / 10.0, 100.0);
    return state.subtitles->render(frame, look, std::llround(seconds * 1000.0));
}

std::shared_ptr<const SubtitleBitmap> App::renderPictureSubtitles(std::size_t pane, double seconds) {
    if (pane >= sources_.size() || !sources_[pane]) return nullptr;
    PicturePane& state = picturePanes_[pane];
    const auto picture = sources_[pane]->subtitlePictureAt(seconds);
    if (!picture) {
        state = {};
        return nullptr;
    }
    const RectF& cell = chromeCells_[pane];
    int videoWidth = sources_[pane]->videoWidth();
    int videoHeight = sources_[pane]->videoHeight();
    // Against the upright frame, as a script is (renderAssSubtitles).
    if (turnedSideways(sources_[pane]->videoQuarterTurns())) std::swap(videoWidth, videoHeight);
    const float pixelAspect =
        storedPixelAspect(videoWidth, videoHeight, sources_[pane]->videoDisplayAspect());
    const PaneView& view = shownView(pane);
    const RectF canvas = subtitleCanvasRect(
        pictureRect(cell, videoWidth, videoHeight, view.mode, view.zoom, pixelAspect), videoWidth, videoHeight,
        picture->canvasWidth, picture->canvasHeight);
    const auto same = [](const RectF& a, const RectF& b) {
        return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
    };
    if (state.bitmap && state.picture == picture && same(state.canvas, canvas) && same(state.cell, cell)) {
        return state.bitmap;
    }
    state = {picture, canvas, cell, placeSubtitlePicture(*picture, canvas, cell)};
    return state.bitmap;
}

// ---------------------------------------------------------------------------
// The menu

// What to show; showing and hiding them is the video's switch -- on its
// strip, or the bar's with one video -- and Alt+H.
void App::appendSubtitleMenu(PanelMenu& menu, std::size_t pane) const {
    const bool loaded = pane < sources_.size() && paneLogicallyLoaded(pane);
    const auto options = loaded ? subtitleOptions(pane) : std::vector<SubtitleOption>{};
    const SubtitleSelection selection = loaded ? subtitleSelection_[pane] : SubtitleSelection{};
    // Kept for the command the menu returns: the player goes on running
    // under an open menu, and a file found meanwhile would shift the places;
    // the video's end may open the next one, whose entries these are not.
    subtitleMenuOptions_ = options;
    subtitleMenuPane_ = loaded ? static_cast<int>(pane) : -1;
    subtitleMenuSerial_ = loaded ? subtitleSerial_[pane] : 0;
    menu.option(CmdSubtitleOff, L"Off", selection.kind == SubtitleKind::None, {}, loaded);
    for (std::size_t choice = 0; choice < options.size() && choice < kSubtitleMenuLimit; ++choice) {
        menu.option(CmdSubtitleFirst + static_cast<unsigned>(choice), menuText(options[choice].label),
                    options[choice].what == selection, {}, options[choice].usable);
    }
    if (options.size() > kSubtitleMenuLimit) {
        const std::wstring next = shortcut(KeyAction::SubtitleNext);
        menu.option(0, std::to_wstring(options.size() - kSubtitleMenuLimit) + L" more" +
                           (next.empty() ? L"" : L"  (" + next + L" steps through them all)"),
                    false, {}, false);
    }
    menu.separator();
    menu.option(CmdSubtitleCycle, L"Next subtitle", false, shortcut(KeyAction::SubtitleNext), !options.empty());
    menu.option(CmdSubtitleLoad, L"Load subtitle file...", false, shortcut(KeyAction::SubtitleLoad), loaded);
    menu.option(CmdSubtitleBrowser, L"Subtitle browser",
                loaded && subtitleBrowserShown() && subtitleBrowserPane() == static_cast<int>(pane),
                shortcut(KeyAction::SubtitleBrowser), loaded);
    menu.separator();
    const bool timed = loaded && selection.kind != SubtitleKind::None;
    menu.option(CmdSubtitleEarlier, L"Earlier by 0.5 s", false, shortcut(KeyAction::SubtitleEarlier), timed);
    menu.option(CmdSubtitleLater, L"Later by 0.5 s", false, shortcut(KeyAction::SubtitleLater), timed);
    menu.option(CmdSubtitleSyncReset,
                L"Timing as in the file  (now " + signedSeconds(loaded ? subtitleDelay_[pane] : 0.0) + L")", false,
                shortcut(KeyAction::SubtitleTimingReset), timed && subtitleDelay_[pane] != 0.0);
}

void App::showSubtitleMenu(int pane, WindowMenuAnchor anchor) {
    PanelMenu menu;
    appendSubtitleMenu(menu, pane >= 0 ? static_cast<std::size_t>(pane) : kMaxPanes);
    openWindowMenu(std::move(menu), anchor,
                   [this, snapshot = takePaneMenuSnapshot(), pane](unsigned command) {
                       runPaneMenuCommand(snapshot, command, pane);
                   },
                   pane);
}

}  // namespace quaddeck
