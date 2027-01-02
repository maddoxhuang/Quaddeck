#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <charconv>
#include <cstring>
#include <system_error>
#include <vector>

// The player and sheet share the design's 24-unit grid. Each sign is
// composed of up to two SVG paths
// (M L H V C A Z, absolute or relative), filled, or stroked where `stroke` says
// how wide. Pure: Overlay turns the parsed steps into Direct2D geometry.

namespace quaddeck {

enum class DeckIcon {
    Play, Pause, Stop, Previous, Next, Sound, Muted, Subtitles, Link, Unlink, Timing, Arrange, Sets, Library,
    Fullscreen, Windowed, Repeat, Close, Folder, Hide,
    // The browser's: its keys, the marks of its entries, and the way it lists.
    Back, Up, Down, Search, Heart, Home, Refresh, Check, Plus, Rows, Grid, Thumbs, Picture,
    Solo, Headphones, Sizing, More, InProgress, Minus,
};
inline constexpr std::size_t kDeckIconCount = static_cast<std::size_t>(DeckIcon::Minus) + 1;
// The square the paths are drawn on.
inline constexpr float kDeckIconGrid = 24.0F;

struct DeckIconPart {
    const char* path{};
    // 0 fills the path.
    float stroke{};
};

using DeckIconParts = std::array<DeckIconPart, 2>;

inline DeckIconParts deckIconParts(DeckIcon icon) {
    constexpr const char* speaker = "M2 9h4l5-4.4v14.8L6 15H2Z";
    switch (icon) {
    case DeckIcon::Play:
        return {{{"M6 4.5C6 3.7 6.3 3.53 7 4L19.5 11.3C20.17 11.77 20.17 12.23 19.5 12.7L7 20C6.3 20.47 6 20.3 6 19.5Z", 0}, {}}};
    case DeckIcon::Pause: return {{{"M6 4h4v16H6zM14 4h4v16h-4z", 0}, {}}};
    case DeckIcon::Stop: return {{{"M5 5h14v14H5z", 0}, {}}};
    case DeckIcon::Previous: return {{{"M4 5h2.2v14H4zM19 5v14L8 12Z", 0}, {}}};
    case DeckIcon::Next: return {{{"M17.8 5H20v14h-2.2zM5 5v14l11-7Z", 0}, {}}};
    case DeckIcon::Sound:
        return {{{speaker, 0}, {"M14.5 8.8C16.83 10.93 16.83 13.07 14.5 15.2M17.7 5.7C22.17 9.9 22.17 14.1 17.7 18.3", 1.9F}}};
    case DeckIcon::Muted: return {{{speaker, 0}, {"M15 9l6 6m0-6-6 6", 1.9F}}};
    case DeckIcon::Subtitles:
        return {{{"M4 4.7h16a2 2 0 0 1 2 2v10.6a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V6.7a2 2 0 0 1 2-2z"
                  "M6 11h3m3 0h6M6 14.7h7m3 0h2", 1.8F}, {}}};
    case DeckIcon::Link: return {{{"M10 6H8a6 6 0 0 0 0 12h2M14 6h2a6 6 0 0 1 0 12h-2M8 12h8", 1.9F}, {}}};
    case DeckIcon::Unlink: return {{{"M8 6a6 6 0 1 0 0 12M16 6a6 6 0 1 1 0 12M12 3v18", 1.9F}, {}}};
    case DeckIcon::Timing:
        return {{{"M3 6h3m4 0h11M3 12h11m4 0h3M3 18h5m4 0h9M10 6a2 2 0 1 1-4 0 2 2 0 1 1 4 0"
                  "M18 12a2 2 0 1 1-4 0 2 2 0 1 1 4 0M12 18a2 2 0 1 1-4 0 2 2 0 1 1 4 0", 1.8F}, {}}};
    case DeckIcon::Arrange: return {{{"M3 4h18v16H3zM12 4v16M3 12h18", 1.8F}, {}}};
    case DeckIcon::Sets: return {{{"M4 9h16v11H4zM6 6h12M8 3h8", 1.8F}, {}}};
    case DeckIcon::Library: return {{{"M3 4h18v16H3zM14 4v16", 1.8F}, {}}};
    case DeckIcon::Fullscreen: return {{{"M3 9V4h5m8 0h5v5m0 6v5h-5M8 20H3v-5", 1.9F}, {}}};
    case DeckIcon::Windowed: return {{{"M3 9h5V4M16 4v5h5M3 15h5v5M16 20v-5h5", 1.9F}, {}}};
    case DeckIcon::Repeat: return {{{"M3 11V9a3 3 0 0 1 3-3h14l-3-3m3 3-3 3M21 13v2a3 3 0 0 1-3 3H4l3 3m-3-3 3-3", 1.9F}, {}}};
    case DeckIcon::Close: return {{{"M6 6l12 12M6 18 18 6", 2.0F}, {}}};
    case DeckIcon::Folder:
        return {{{"M2 6a1 1 0 0 1 1-1h6l2.5 2.5H21a1 1 0 0 1 1 1v10a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1Z", 1.8F}, {}}};
    case DeckIcon::Solo: return {{{"M13 5h6v6m0-6-6.5 6.5M11 19H5v-6m0 6 6.5-6.5", 1.9F}, {}}};
    case DeckIcon::Headphones:
        return {{{"M3 15v-3a9 9 0 1 1 18 0v3M3 13h4v8H5a2 2 0 0 1-2-2zM21 13h-4v8h2a2 2 0 0 0 2-2z", 1.8F}, {}}};
    case DeckIcon::Sizing: return {{{"M3 4h18v16H3zM6 14l4-5 3 3 2-2 3 4M6 17h12", 1.8F}, {}}};
    case DeckIcon::More:
        return {{{"M3 12a1.9 1.9 0 1 0 3.8 0 1.9 1.9 0 1 0-3.8 0ZM10.1 12a1.9 1.9 0 1 0 3.8 0 1.9 1.9 0 1 0-3.8 0Z"
                  "M17.2 12a1.9 1.9 0 1 0 3.8 0 1.9 1.9 0 1 0-3.8 0Z", 0}, {}}};
    // A clock face half gone round.
    case DeckIcon::InProgress:
        return {{{"M12 7a5 5 0 0 1 0 10Z", 0}, {"M3 12a9 9 0 1 0 18 0 9 9 0 1 0-18 0Z", 1.9F}}};
    case DeckIcon::Minus: return {{{"M5 12h14", 2.0F}, {}}};
    case DeckIcon::Hide: return {{{"M5 5l7 7-7 7m8-14 7 7-7 7", 1.9F}, {}}};
    case DeckIcon::Back: return {{{"M14.5 5l-7 7 7 7", 1.9F}, {}}};
    case DeckIcon::Up: return {{{"M5 15l7-7 7 7", 1.9F}, {}}};
    case DeckIcon::Down: return {{{"M5 9l7 7 7-7", 1.9F}, {}}};
    case DeckIcon::Search: return {{{"M17 10.5a6.5 6.5 0 1 1-13 0 6.5 6.5 0 1 1 13 0M15.5 15.5 21 21", 1.9F}, {}}};
    case DeckIcon::Heart: return {{{"M12 21 3.8 13C-1 8 5.4 0 12 6.8 18.6 0 25 8 20.2 13Z", 1.9F}, {}}};
    case DeckIcon::Home: return {{{"M2.5 11.5 12 3l9.5 8.5M5 10v10h5v-6h4v6h5V10", 1.9F}, {}}};
    case DeckIcon::Refresh: return {{{"M20 6v5h-5M20 11a8 8 0 1 0-1.6 6", 1.9F}, {}}};
    case DeckIcon::Check: return {{{"M4 12l5 5L20 6", 2.1F}, {}}};
    case DeckIcon::Plus: return {{{"M5 12h14M12 5v14", 2.0F}, {}}};
    case DeckIcon::Rows: return {{{"M9 6h12M9 12h12M9 18h12M3 6h1M3 12h1M3 18h1", 1.9F}, {}}};
    case DeckIcon::Grid: return {{{"M3 4h4v16H3zM10 4h4v16h-4zM17 4h4v16h-4z", 1.8F}, {}}};
    case DeckIcon::Thumbs: return {{{"M3 4h7v6H3zM14 4h7v6h-7zM3 14h7v6H3zM14 14h7v6h-7z", 1.8F}, {}}};
    case DeckIcon::Picture: return {{{"M2 4h20v16H2zM2 16l6-6 5 5 3-3 6 6M16 8h2", 1.8F}, {}}};
    }
    return {};
}

// A parsed path: each step in absolute coordinates.
struct IconPathStep {
    enum class Kind { Move, Line, Curve, Arc, Close };
    Kind kind{Kind::Move};
    float x{};
    float y{};
    // A curve's two control points.
    float x1{};
    float y1{};
    float x2{};
    float y2{};
    // An arc's radius, the same both ways, and its flags.
    float radius{};
    bool large{};
    bool sweep{};
};

// Empty for a path that is not in the notation above.
inline std::vector<IconPathStep> parseIconPath(const char* path) {
    std::vector<IconPathStep> steps;
    if (!path) return steps;
    const char* at = path;
    const char* const last = path + std::strlen(path);
    const auto skip = [&] { while (*at == ' ' || *at == ',') ++at; };
    bool failed = false;
    // Not strtof, which reads by the locale.
    const auto number = [&] {
        skip();
        float value = 0.0F;
        const auto read = std::from_chars(at, last, value);
        if (read.ec != std::errc{}) failed = true;
        else at = read.ptr;
        return value;
    };
    float x = 0.0F, y = 0.0F, startX = 0.0F, startY = 0.0F;
    char command = 0;
    for (skip(); *at != 0 && !failed; skip()) {
        const bool letter = (*at >= 'A' && *at <= 'Z') || (*at >= 'a' && *at <= 'z');
        if (letter) command = *at++;
        else if (command == 0 || command == 'z' || command == 'Z') return {};
        const bool relative = command >= 'a';
        const float fromX = relative ? x : 0.0F;
        const float fromY = relative ? y : 0.0F;
        IconPathStep step;
        switch (command) {
        case 'M': case 'm': case 'L': case 'l':
            step.kind = command == 'M' || command == 'm' ? IconPathStep::Kind::Move : IconPathStep::Kind::Line;
            x = fromX + number();
            y = fromY + number();
            if (step.kind == IconPathStep::Kind::Move) {
                startX = x;
                startY = y;
                // More points after a move are lines.
                command = relative ? 'l' : 'L';
            }
            break;
        case 'H': case 'h': step.kind = IconPathStep::Kind::Line; x = fromX + number(); break;
        case 'V': case 'v': step.kind = IconPathStep::Kind::Line; y = fromY + number(); break;
        case 'C': case 'c':
            step.kind = IconPathStep::Kind::Curve;
            step.x1 = fromX + number();
            step.y1 = fromY + number();
            step.x2 = fromX + number();
            step.y2 = fromY + number();
            x = fromX + number();
            y = fromY + number();
            break;
        case 'A': case 'a': {
            step.kind = IconPathStep::Kind::Arc;
            step.radius = number();
            number();
            number();
            step.large = number() != 0.0F;
            step.sweep = number() != 0.0F;
            x = fromX + number();
            y = fromY + number();
            break;
        }
        case 'Z': case 'z':
            step.kind = IconPathStep::Kind::Close;
            x = startX;
            y = startY;
            break;
        default: return {};
        }
        step.x = x;
        step.y = y;
        steps.push_back(step);
    }
    return failed ? std::vector<IconPathStep>{} : steps;
}

}  // namespace quaddeck
