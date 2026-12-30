#pragma once

// The audio choices: the device the sound goes to, how loud it may get, how
// late it plays against the picture, the language a video starts in, and
// the effects the mix goes through. Pure: the presets, the clamps and the
// choice of track need no device.

#include "Subtitles.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cwctype>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace quaddeck {

// VLC's ten bands, an octave apart.
inline constexpr std::size_t kEqualizerBands = 10;
inline constexpr std::array<double, kEqualizerBands> kEqualizerFrequencies{
    31.25, 62.5, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0};
// How far a band or the preamp may go either way, in dB.
inline constexpr float kEqualizerRange = 20.0F;

inline const wchar_t* equalizerBandLabel(std::size_t band) {
    static constexpr const wchar_t* labels[kEqualizerBands] = {
        L"31 Hz", L"62 Hz", L"125 Hz", L"250 Hz", L"500 Hz", L"1 kHz", L"2 kHz", L"4 kHz", L"8 kHz", L"16 kHz"};
    return band < kEqualizerBands ? labels[band] : L"";
}

// The same under a band of the graphic equalizer, where a column is narrow.
inline const wchar_t* equalizerBandCaption(std::size_t band) {
    static constexpr const wchar_t* captions[kEqualizerBands] = {
        L"31", L"62", L"125", L"250", L"500", L"1K", L"2K", L"4K", L"8K", L"16K"};
    return band < kEqualizerBands ? captions[band] : L"";
}

struct EqualizerPreset {
    const wchar_t* name;
    std::array<float, kEqualizerBands> bands;
};

// VLC's presets, band for band.
inline constexpr std::array<EqualizerPreset, 18> kEqualizerPresets{{
    {L"Flat", {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
    {L"Classical", {0, 0, 0, 0, 0, 0, -7.2F, -7.2F, -7.2F, -9.6F}},
    {L"Club", {0, 0, 8, 5.6F, 5.6F, 5.6F, 3.2F, 0, 0, 0}},
    {L"Dance", {9.6F, 7.2F, 2.4F, 0, 0, -5.6F, -7.2F, -7.2F, 0, 0}},
    {L"Full bass", {-8, 9.6F, 9.6F, 5.6F, 1.6F, -4, -8, -10.4F, -11.2F, -11.2F}},
    {L"Full bass and treble", {7.2F, 5.6F, 0, -7.2F, -4.8F, 1.6F, 8, 11.2F, 12, 12}},
    {L"Full treble", {-9.6F, -9.6F, -9.6F, -4, 2.4F, 11.2F, 16, 16, 16, 16.8F}},
    {L"Headphones", {4.8F, 11.2F, 5.6F, -3.2F, -2.4F, 1.6F, 4.8F, 9.6F, 12.8F, 14.4F}},
    {L"Large hall", {10.4F, 10.4F, 5.6F, 5.6F, 0, -4.8F, -4.8F, -4.8F, 0, 0}},
    {L"Live", {-4.8F, 0, 4, 5.6F, 5.6F, 5.6F, 4, 2.4F, 2.4F, 2.4F}},
    {L"Party", {7.2F, 7.2F, 0, 0, 0, 0, 0, 0, 7.2F, 7.2F}},
    {L"Pop", {-1.6F, 4.8F, 7.2F, 8, 5.6F, 0, -2.4F, -2.4F, -1.6F, -1.6F}},
    {L"Reggae", {0, 0, 0, -5.6F, 0, 6.4F, 6.4F, 0, 0, 0}},
    {L"Rock", {8, 4.8F, -5.6F, -8, -3.2F, 4, 8.8F, 11.2F, 11.2F, 11.2F}},
    {L"Ska", {-2.4F, -4.8F, -4, 0, 4, 5.6F, 8.8F, 9.6F, 11.2F, 9.6F}},
    {L"Soft", {4.8F, 1.6F, 0, -2.4F, 0, 4, 8, 9.6F, 11.2F, 12}},
    {L"Soft rock", {4, 4, 2.4F, 0, -4, -5.6F, -3.2F, 0, 2.4F, 8.8F}},
    {L"Techno", {8, 5.6F, 0, -5.6F, -4.8F, 0, 8, 9.6F, 9.6F, 8.8F}},
}};

// The preamp a preset comes with: half its largest boost taken off ahead of
// the bands, so a loud preset does not lean on the limiter all the time.
inline float equalizerPresetPreamp(const EqualizerPreset& preset) {
    const float boost = *std::max_element(preset.bands.begin(), preset.bands.end());
    return boost > 0.0F ? -boost * 0.5F : 0.0F;
}

// What happens to the left and right channels before anything else.
enum class AudioStereoMode : int {
    Stereo,
    Swapped,
    LeftOnly,   // the left channel on both sides
    RightOnly,
    Mono,
    // The difference of the two sides: what is panned to the middle, a
    // singer's or a speaker's voice above all, cancels out.
    VoiceRemoval,
};
inline constexpr int kAudioStereoModeCount = 6;

inline const wchar_t* audioStereoModeLabel(AudioStereoMode mode) {
    switch (mode) {
    case AudioStereoMode::Stereo: return L"Stereo";
    case AudioStereoMode::Swapped: return L"Swapped";
    case AudioStereoMode::LeftOnly: return L"Left only";
    case AudioStereoMode::RightOnly: return L"Right only";
    case AudioStereoMode::Mono: return L"Mono";
    case AudioStereoMode::VoiceRemoval: return L"Voice removal";
    }
    return L"";
}

// The language a video's sound starts in, when its file has several.
enum class AudioLanguage : int { Automatic, Chinese, English, Japanese, Korean };
inline constexpr int kAudioLanguageCount = 5;

inline std::string_view audioLanguageTag(AudioLanguage language) {
    switch (language) {
    case AudioLanguage::Chinese: return "zh";
    case AudioLanguage::English: return "en";
    case AudioLanguage::Japanese: return "ja";
    case AudioLanguage::Korean: return "ko";
    case AudioLanguage::Automatic: break;
    }
    return {};
}

inline const wchar_t* audioLanguageLabel(AudioLanguage language) {
    switch (language) {
    case AudioLanguage::Automatic: return L"Automatic";
    case AudioLanguage::Chinese: return L"\x4E2D\x6587";
    case AudioLanguage::English: return L"English";
    case AudioLanguage::Japanese: return L"\x65E5\x672C\x8A9E";
    case AudioLanguage::Korean: return L"\xD55C\xAD6D\xC5B4";
    }
    return L"";
}

// Night mode's compressor and the stereo widening come in two strengths.
inline constexpr int kAudioStrengthCount = 3;
inline const wchar_t* audioStrengthLabel(int strength) {
    return strength <= 0 ? L"Off" : strength == 1 ? L"Light" : L"Strong";
}

// How loud the master volume may go, a percent at a time: past 100% the mix
// is amplified, and a limiter keeps the peaks from clipping, up to twice the
// sound's own level (AudioOutput::setVolume).
inline constexpr int kAudioMaxVolumeLeast = 100;
inline constexpr int kAudioMaxVolumeMost = 200;
inline constexpr int kAudioDelayStepMs = 50;
// Either way, for the setting that applies to every video and for one
// pane's own; together they never exceed the ten seconds of silence the
// decoder puts ahead of a late start.
inline constexpr int kAudioDelayLimitMs = 5000;

struct AudioEffectSettings {
    bool equalizer{};
    float preamp{};
    std::array<float, kEqualizerBands> bands{};
    bool normalize{};
    int compression{};  // night mode: 0 off, 1 light, 2 strong
    AudioStereoMode stereo{AudioStereoMode::Stereo};
    bool crossfeed{};
    int widening{};  // 0 off, 1 light, 2 strong
    bool voiceEmphasis{};
    // The master volume above 100%, as a gain; not saved, it follows the
    // volume.
    float boost{1.0F};

    bool operator==(const AudioEffectSettings&) const = default;
};

struct AudioSettings {
    // The endpoint chosen, as Windows names it; empty follows Windows'
    // default output. Its name is kept for when it is not connected.
    std::wstring deviceId;
    std::wstring deviceName;
    // The decoder mixes to stereo, or to every speaker the device has.
    bool deviceChannels{};
    int maxVolume{100};
    // Every video's sound against its picture, later when positive.
    int delayMs{};
    // At another speed the sound is stretched rather than sped up, so it
    // keeps its pitch.
    bool pitchCorrection{true};
    AudioLanguage language{AudioLanguage::Automatic};
    // The preset the bands came from, -1 once they were moved by hand.
    int equalizerPreset{};
    AudioEffectSettings effects;

    bool operator==(const AudioSettings&) const = default;
};

inline int clampAudioMaxVolume(int percent) {
    return std::clamp(percent, kAudioMaxVolumeLeast, kAudioMaxVolumeMost);
}

inline AudioEffectSettings clampAudioEffects(AudioEffectSettings effects) {
    const auto db = [](float value) {
        return std::isfinite(value) ? std::clamp(value, -kEqualizerRange, kEqualizerRange) : 0.0F;
    };
    effects.preamp = db(effects.preamp);
    for (float& band : effects.bands) band = db(band);
    effects.compression = std::clamp(effects.compression, 0, kAudioStrengthCount - 1);
    effects.widening = std::clamp(effects.widening, 0, kAudioStrengthCount - 1);
    const int stereo = static_cast<int>(effects.stereo);
    if (stereo < 0 || stereo >= kAudioStereoModeCount) effects.stereo = AudioStereoMode::Stereo;
    effects.boost = std::isfinite(effects.boost) ? std::clamp(effects.boost, 1.0F, 2.0F) : 1.0F;
    return effects;
}

inline AudioSettings clampAudioSettings(AudioSettings settings) {
    settings.maxVolume = clampAudioMaxVolume(settings.maxVolume);
    settings.delayMs = std::clamp(settings.delayMs, -kAudioDelayLimitMs, kAudioDelayLimitMs);
    const int language = static_cast<int>(settings.language);
    if (language < 0 || language >= kAudioLanguageCount) settings.language = AudioLanguage::Automatic;
    if (settings.equalizerPreset < -1 ||
        settings.equalizerPreset >= static_cast<int>(kEqualizerPresets.size())) {
        settings.equalizerPreset = -1;
    }
    if (settings.deviceId.empty()) settings.deviceName.clear();
    settings.effects = clampAudioEffects(settings.effects);
    return settings;
}

// The bands and preamp of a preset, and its index remembered.
inline void applyEqualizerPreset(AudioSettings& settings, std::size_t preset) {
    if (preset >= kEqualizerPresets.size()) return;
    settings.equalizerPreset = static_cast<int>(preset);
    settings.effects.bands = kEqualizerPresets[preset].bands;
    settings.effects.preamp = equalizerPresetPreamp(kEqualizerPresets[preset]);
}

// One audio stream of a container, as the choice of language sees it.
struct AudioTrackCandidate {
    std::string language;
    std::string title;
    bool isDefault{};
    bool commentary{};
};

// The track in the wanted language, -1 when no track speaks it or nothing is
// wanted. Of several, the one that is not a commentary, then the one marked
// default, then the first. Chinese in either script counts as Chinese.
inline int chooseAudioTrack(const std::vector<AudioTrackCandidate>& tracks, std::string_view wanted) {
    if (wanted.empty()) return -1;
    int best = -1;
    int bestRank = 0;
    for (std::size_t index = 0; index < tracks.size(); ++index) {
        const auto& track = tracks[index];
        const std::string tag = subtitleLanguageTag(track.language, utf8ToWideText(track.title));
        if (tag.substr(0, tag.find('-')) != wanted) continue;
        std::string title = track.title;
        for (char& c : title) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const bool commentary = track.commentary || title.find("comment") != std::string::npos;
        const int rank = (commentary ? 0 : 2) + (track.isDefault ? 1 : 0);
        if (best < 0 || rank > bestRank) {
            best = static_cast<int>(index);
            bestRank = rank;
        }
    }
    return best;
}

// A language by the code a container names it with ("jpn", "ja", "pt-BR"), in
// English as the rest of the interface; the code itself where it is none of
// these, and nothing where it says no language ("und").
inline std::wstring audioLanguageName(std::string_view code) {
    std::string primary(code.substr(0, code.find_first_of("-_")));
    for (char& c : primary) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static constexpr std::string_view unsaid[] = {"", "und", "unk", "mis", "mul", "zxx"};
    if (std::find(std::begin(unsaid), std::end(unsaid), primary) != std::end(unsaid)) return {};
    struct Name {
        // The two-letter code and the three-letter ones, a space between.
        std::string_view codes;
        const wchar_t* name;
    };
    static constexpr Name names[] = {
        {"zh chi zho", L"Chinese"}, {"cmn", L"Mandarin"}, {"yue", L"Cantonese"}, {"en eng", L"English"},
        {"ja jpn", L"Japanese"}, {"ko kor", L"Korean"}, {"fr fre fra", L"French"}, {"de ger deu", L"German"},
        {"es spa", L"Spanish"}, {"it ita", L"Italian"}, {"ru rus", L"Russian"}, {"pt por", L"Portuguese"},
        {"th tha", L"Thai"}, {"vi vie", L"Vietnamese"}, {"ar ara", L"Arabic"}, {"id ind", L"Indonesian"},
        {"ms may msa", L"Malay"}, {"tl tgl fil", L"Filipino"}, {"nl dut nld", L"Dutch"}, {"pl pol", L"Polish"},
        {"tr tur", L"Turkish"}, {"sv swe", L"Swedish"}, {"da dan", L"Danish"}, {"no nor nb nob nn nno", L"Norwegian"},
        {"fi fin", L"Finnish"}, {"is ice isl", L"Icelandic"}, {"hi hin", L"Hindi"}, {"ta tam", L"Tamil"},
        {"te tel", L"Telugu"}, {"ml mal", L"Malayalam"}, {"kn kan", L"Kannada"}, {"bn ben", L"Bengali"},
        {"ur urd", L"Urdu"}, {"fa per fas", L"Persian"}, {"he heb", L"Hebrew"}, {"uk ukr", L"Ukrainian"},
        {"cs cze ces", L"Czech"}, {"sk slo slk", L"Slovak"}, {"hu hun", L"Hungarian"}, {"ro rum ron", L"Romanian"},
        {"bg bul", L"Bulgarian"}, {"sr srp", L"Serbian"}, {"hr hrv", L"Croatian"}, {"sl slv", L"Slovenian"},
        {"el gre ell", L"Greek"}, {"et est", L"Estonian"}, {"lv lav", L"Latvian"}, {"lt lit", L"Lithuanian"},
        {"ca cat", L"Catalan"}, {"eu baq eus", L"Basque"}, {"gl glg", L"Galician"}, {"mn mon", L"Mongolian"},
        {"bo tib bod", L"Tibetan"}, {"km khm", L"Khmer"}, {"lo lao", L"Lao"}, {"my bur mya", L"Burmese"},
        {"la lat", L"Latin"}};
    for (const auto& [codes, name] : names) {
        for (std::size_t at = 0; at < codes.size();) {
            const std::size_t end = std::min(codes.find(' ', at), codes.size());
            if (codes.substr(at, end - at) == primary) return name;
            at = end + 1;
        }
    }
    return utf8ToWideText(std::string(code));
}

// What a sound track is stored as, after FFmpeg's name for it: "AAC Stereo",
// "E-AC-3 5.1".
inline std::wstring audioFormatName(std::string_view codec, int channels) {
    static constexpr std::pair<std::string_view, const wchar_t*> codecs[] = {
        {"ac3", L"AC-3"}, {"eac3", L"E-AC-3"}, {"truehd", L"TrueHD"}, {"opus", L"Opus"}, {"vorbis", L"Vorbis"}};
    std::wstring name;
    for (const auto& [code, shown] : codecs) {
        if (codec == code) name = shown;
    }
    if (name.empty()) {
        // "pcm_s16le" and "wmav2" name their variant too.
        const bool variant = codec.starts_with("pcm_") || codec.starts_with("dsd_") || codec.starts_with("wma");
        name = utf8ToWideText(std::string(variant ? codec.substr(0, 3) : codec));
        for (wchar_t& c : name) {
            if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
        }
    }
    if (channels <= 0) return name;
    if (!name.empty()) name += L' ';
    switch (channels) {
    case 1: return name + L"Mono";
    case 2: return name + L"Stereo";
    case 6: return name + L"5.1";
    case 7: return name + L"6.1";
    case 8: return name + L"7.1";
    default: return name + std::to_wstring(channels) + L"ch";
    }
}

// A sound track in a list: its title and its language, the language alone
// where it has no title or the title says it, and its place among the
// video's tracks, from 1, where it has neither.
inline std::wstring audioTrackListName(std::string_view language, std::string_view title, std::size_t place) {
    const std::wstring spoken = audioLanguageName(language);
    std::wstring name = utf8ToWideText(std::string(title));
    std::replace(name.begin(), name.end(), L'\t', L' ');
    if (name.empty()) return spoken.empty() ? L"Track " + std::to_wstring(place) : spoken;
    const auto lowered = [](std::wstring text) {
        for (wchar_t& c : text) c = static_cast<wchar_t>(std::towlower(c));
        return text;
    };
    if (!spoken.empty() && lowered(name).find(lowered(spoken)) == std::wstring::npos) name += L"  \x00B7  " + spoken;
    return name;
}

// The same on the bar's key, where there is room for a word: the language
// before the title.
inline std::wstring audioTrackKeyName(std::string_view language, std::string_view title, std::size_t place) {
    const std::wstring spoken = audioLanguageName(language);
    return spoken.empty() ? audioTrackListName({}, title, place) : spoken;
}

// Where the master volume goes. Up to 100% it is the mastering voice's
// alone. Past it the rest is a gain in the effects, ahead of their limiter
// -- or, on an output the effects cannot run on, the voice's as well: louder
// with nothing of QuadDeck's to hold its peaks, rather than silently no
// louder than 100%.
struct MasterVolumeParts {
    float voice{1.0F};
    float boost{1.0F};
};

inline MasterVolumeParts masterVolumeParts(float volume, bool muted, bool effectsRun) {
    const float level = std::isfinite(volume) ? std::clamp(volume, 0.0F, 2.0F) : 1.0F;
    return {muted ? 0.0F : effectsRun ? std::min(level, 1.0F) : level, effectsRun ? std::max(level, 1.0F) : 1.0F};
}

// The ratio a voice plays at for a pane at `rate` whose queued sound its
// decoder already stretched to `tempo`: the voice makes up the difference,
// within what XAudio2 takes.
inline double audioVoiceRatio(double rate, double tempo) {
    return std::clamp(rate / std::max(tempo, 0.25), 0.25, 4.0);
}

// Seconds of a video that pass in `outputSeconds` of what the speakers
// emit: the output's latency, taken off a position in the video's own time,
// is this long there. A frame stretched to `tempo` is worth that much of
// the video's time, and the voice plays `voiceRatio` of them in one's time.
inline double outputSecondsInSourceTime(double outputSeconds, double voiceRatio, double tempo) {
    return outputSeconds * voiceRatio * (tempo > 0.0 ? tempo : 1.0);
}

}  // namespace quaddeck
