#pragma once

// The subtitle browser's list (AppSubtitleBrowser.cpp): a subtitle's lines
// as the viewer reads them, one entry a line spoken. A script draws one line
// many times over -- layered for an outline or a glow, or once a frame for a
// sign that moves with the picture -- and here it is one entry. Pure, free of
// Win32 and FFmpeg; tested by the core tests.

#include "Subtitles.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace quaddeck {

struct SubtitleListEntry {
    double start{};
    double end{};
    // The line's first row of text, and the others after each other.
    std::wstring text;
    std::wstring rest;
    friend bool operator==(const SubtitleListEntry&, const SubtitleListEntry&) = default;
};

// A piece no longer than this is one frame, or a few, of a line cut up for a
// sign that moves.
inline constexpr double kSubtitlePieceSeconds = 0.25;
// How far apart two pieces of one line may stand: the times of a script are
// rounded to hundredths, those of a frame are not.
inline constexpr double kSubtitlePieceGap = 0.05;
// Times read from a container and worked out from a clock differ by less.
inline constexpr double kSubtitleTimeSlack = 0.0005;

namespace subtitle_detail {

// A cue's text as an entry's two rows: its lines without the spaces at
// their ends, the empty ones left out.
inline void subtitleEntryText(std::wstring_view text, std::wstring& first, std::wstring& rest) {
    first.clear();
    rest.clear();
    while (!text.empty()) {
        const auto end = text.find(L'\n');
        const std::wstring_view line = trim(text.substr(0, end));
        text = end == std::wstring_view::npos ? std::wstring_view() : text.substr(end + 1);
        if (line.empty()) continue;
        if (first.empty()) {
            first = line;
        } else {
            if (!rest.empty()) rest += L"  ";
            rest += line;
        }
    }
}

}  // namespace subtitle_detail

// The list, made of a track's cues added in start order: all at once for a
// file, and for a stream still being read the new ones as they come.
class SubtitleList {
public:
    // Sorted by start.
    const std::vector<SubtitleListEntry>& entries() const { return entries_; }
    // Whether enough of them have two rows of text, as a subtitle in two
    // languages, for the list to give every entry room for both: from one in
    // ten on, until fewer than one in twenty do, so that a stream still being
    // read does not change the height of its rows back and forth.
    bool twoLine() const { return twoLine_; }

    // `cue` starts no earlier than any added before it.
    void add(const SubtitleCue& cue) {
        if (!std::isfinite(cue.start) || !std::isfinite(cue.end)) return;
        subtitle_detail::subtitleEntryText(cue.text, first_, rest_);
        if (first_.empty()) return;
        const bool piece = cue.end - cue.start <= kSubtitlePieceSeconds;
        std::wstring key = first_;
        key += L'\n';
        key += rest_;
        const auto [known, added] = last_.try_emplace(std::move(key), Last{entries_.size(), piece});
        if (!added) {
            auto& entry = entries_[known->second.entry];
            // Over the one before, it is a layer of it; right behind it, a
            // piece of it. Two whole lines that follow each other are said
            // twice.
            const bool layer = cue.start < entry.end - kSubtitleTimeSlack ||
                               std::abs(cue.start - entry.start) <= kSubtitleTimeSlack;
            const bool next = cue.start <= entry.end + kSubtitlePieceGap && (piece || known->second.piece);
            if (layer || next) {
                entry.end = std::max(entry.end, cue.end);
                known->second.piece = piece;
                return;
            }
            known->second = {entries_.size(), piece};
        }
        if (!rest_.empty()) ++withRest_;
        entries_.push_back({cue.start, cue.end, first_, rest_});
        if (withRest_ * 10 >= entries_.size()) twoLine_ = true;
        else if (withRest_ * 20 < entries_.size()) twoLine_ = false;
    }

private:
    // The last entry of a text, and whether its last piece was short.
    struct Last {
        std::size_t entry{};
        bool piece{};
    };

    std::vector<SubtitleListEntry> entries_;
    std::unordered_map<std::wstring, Last> last_;
    std::size_t withRest_{};
    bool twoLine_{};
    // Kept for their room from one cue to the next.
    std::wstring first_;
    std::wstring rest_;
};

// The list of a track read whole, whose cues are sorted by start.
inline SubtitleList subtitleListOf(const std::vector<SubtitleCue>& cues) {
    SubtitleList list;
    for (const auto& cue : cues) list.add(cue);
    return list;
}

// Where the list is at `seconds` of the subtitle's own time: the last entry
// begun, on screen still or not, so that a sign standing for minutes does not
// call the list back to it between two lines. None before the first.
inline std::optional<std::size_t> subtitleListPlace(const std::vector<SubtitleListEntry>& entries, double seconds) {
    const auto after = std::upper_bound(entries.begin(), entries.end(), seconds + kSubtitleTimeSlack,
                                        [](double value, const SubtitleListEntry& entry) { return value < entry.start; });
    if (after == entries.begin()) return std::nullopt;
    return static_cast<std::size_t>(after - entries.begin()) - 1;
}

// Whether the entry is on screen then.
inline bool subtitleEntryShown(const SubtitleListEntry& entry, double seconds) {
    return seconds + kSubtitleTimeSlack >= entry.start && seconds + kSubtitleTimeSlack < entry.end;
}

// The entry's place in a list read anew, `entries`: the one that starts when
// it did with its words, else the first that starts no earlier -- the last
// where all start before it.
inline std::size_t subtitleEntryAgain(const std::vector<SubtitleListEntry>& entries, const SubtitleListEntry& entry) {
    const auto from = std::lower_bound(entries.begin(), entries.end(), entry.start - kSubtitleTimeSlack,
                                       [](const SubtitleListEntry& held, double value) { return held.start < value; });
    for (auto it = from; it != entries.end() && it->start <= entry.start + kSubtitleTimeSlack; ++it) {
        if (it->text == entry.text && it->rest == entry.rest) return static_cast<std::size_t>(it - entries.begin());
    }
    const auto place = static_cast<std::size_t>(from - entries.begin());
    return entries.empty() ? 0 : std::min(place, entries.size() - 1);
}

// The entry as one row of text.
inline std::wstring subtitleEntryLine(const SubtitleListEntry& entry) {
    return entry.rest.empty() ? entry.text : entry.text + L"  " + entry.rest;
}

// How much later than its file says a subtitle has to be shown for a line
// that starts at `start` there to have started at `now` of the video: to the
// hundredth, as a script counts, and never so much later that the line would
// not be on yet. None past `limit` either way.
inline std::optional<double> subtitleDelayLiningUp(double start, double now, double limit) {
    if (!std::isfinite(start) || !std::isfinite(now)) return std::nullopt;
    const double delay = std::floor((now - start) * 100.0 + 0.001) / 100.0;
    if (std::abs(delay) > limit) return std::nullopt;
    return delay == 0.0 ? 0.0 : delay;
}

}  // namespace quaddeck
