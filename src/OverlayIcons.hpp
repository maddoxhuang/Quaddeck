#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <charconv>
#include <cstring>
#include <system_error>
#include <vector>

// The signs of the bar, of the videos' blocks and of the sheet: solid shapes with square
// ends on a grid of 24, drawn as geometry so that they are as heavy as the
// keys they stand on, which no weight of the icon font is. A sign is up to two paths in SVG's notation
// (M L H V C A Z, absolute or relative), filled, or stroked where `stroke` says
// how wide. Pure: Overlay turns the parsed steps into Direct2D geometry.

namespace quaddeck {

enum class DeckIcon {
    Play, Pause, Stop, Previous, Next, Sound, Muted, Subtitles, Link, Unlink, Timing, Arrange, Sets, Library,
    Fullscreen, Windowed, Repeat, Close, Folder, Hide,
    // The browser's: its keys, the marks of its entries, and the way it lists.
    Back, Up, Down, Search, Heart, Home, Refresh, Check, Plus, Rows, Grid, Thumbs, Picture,
    // Not a sign: what fills the corner between two blocks that meet, square
    // at its bottom left and hollowed by a quarter of a circle.
    Fillet,
};
inline constexpr std::size_t kDeckIconCount = 35;
// The square the paths are drawn on.
inline constexpr float kDeckIconGrid = 24.0F;

struct DeckIconPart {
    const char* path{};
    // 0 fills the path.
    float stroke{};
};

using DeckIconParts = std::array<DeckIconPart, 2>;

inline DeckIconParts deckIconParts(DeckIcon icon) {
    constexpr const char* speaker = "M2 8.2h4.8L12.6 3v18l-5.8-5.2H2z";
    switch (icon) {
    case DeckIcon::Play: return {{{"M5.5 2.5L22 12L5.5 21.5z", 0.0F}, {}}};
    case DeckIcon::Pause: return {{{"M4.5 3h5.5v18H4.5zM14 3h5.5v18H14z", 0.0F}, {}}};
    case DeckIcon::Stop: return {{{"M4 4h16v16H4z", 0.0F}, {}}};
    case DeckIcon::Previous: return {{{"M3 4h4.4v16H3zM21 4v16L8.4 12z", 0.0F}, {}}};
    case DeckIcon::Next: return {{{"M21 4h-4.4v16H21zM3 4v16l12.6-8z", 0.0F}, {}}};
    case DeckIcon::Sound:
        return {{{speaker, 0.0F}, {"M15.6 8.2a5.6 5.6 0 0 1 0 7.6M18.4 4.6a10.6 10.6 0 0 1 0 14.8", 2.8F}}};
    case DeckIcon::Muted: return {{{speaker, 0.0F}, {"M15.6 8.8l6.4 6.4M22 8.8l-6.4 6.4", 2.8F}}};
    case DeckIcon::Subtitles:
        return {{{"M1.5 4h21v16h-21zM5 9h8.2v2.6H5zM15.4 9H19v2.6h-3.6zM5 13.8h3.6v2.6H5zM10.8 13.8H19v2.6h-8.2z",
                  0.0F}, {}}};
    case DeckIcon::Link:
        return {{{"M10.4 7H7a5 5 0 0 0 0 10h3.4M13.6 7H17a5 5 0 0 1 0 10h-3.4M7.6 12h8.8", 3.2F}, {}}};
    case DeckIcon::Unlink:
        return {{{"M8 7H6.4a5 5 0 0 0 0 10H8M16 7h1.6a5 5 0 0 1 0 10H16", 3.2F}, {"M12 3v18", 2.4F}}};
    case DeckIcon::Timing: return {{{"M2 3.5h12v4.6H2zM7 9.7h15v4.6H7zM4 15.9h11v4.6H4z", 0.0F}, {}}};
    case DeckIcon::Arrange: return {{{"M2.5 3h11v18h-11zM15.5 3h6v8h-6zM15.5 13h6v8h-6z", 0.0F}, {}}};
    case DeckIcon::Sets: return {{{"M6.5 2h11v2.6h-11zM4.5 6.2h15v2.6h-15zM2.5 10.4h19V21h-19z", 0.0F}, {}}};
    case DeckIcon::Library:
        return {{{"M2 3.5h5.2v17H2zM8.6 3.5h5.2v17H8.6zM15.1 5l4.6-1.4l4.2 15.6l-4.6 1.4z", 0.0F}, {}}};
    case DeckIcon::Fullscreen:
        return {{{"M3 3h8.4L3 11.4zM21 3v8.4L12.6 3zM21 21h-8.4l8.4-8.4zM3 21v-8.4l8.4 8.4z", 0.0F}, {}}};
    // The same four corners turned inward.
    case DeckIcon::Windowed:
        return {{{"M11 11H2.6L11 2.6zM13 11V2.6L21.4 11zM13 13h8.4L13 21.4zM11 13v8.4L2.6 13z", 0.0F}, {}}};
    case DeckIcon::Repeat:
        return {{{"M3.6 12V8h12.8M20.4 12v4H7.6", 3.2F}, {"M15 2.6L22.4 8L15 13.4zM9 10.6L1.6 16L9 21.4z", 0.0F}}};
    case DeckIcon::Close: return {{{"M4.6 4.6l14.8 14.8M19.4 4.6L4.6 19.4", 3.6F}, {}}};
    case DeckIcon::Folder: return {{{"M2 4.5h7.6l2.4 2.8h10v13H2z", 0.0F}, {}}};
    // A subtitle to be made: a plus cut from a line of speech.
    // The sheet put away: to the window's edge.
    case DeckIcon::Hide: return {{{"M4 5l7 7-7 7M11 5l7 7-7 7", 3.2F}, {"M20 4h2.8v16H20z", 0.0F}}};
    case DeckIcon::Back: return {{{"M11.6 3.4L3 12l8.6 8.6v-6H21V9.4h-9.4z", 0.0F}, {}}};
    // The same arrow turned up; and what opens a list under a key.
    case DeckIcon::Up: return {{{"M3.4 11.6L12 3l8.6 8.6h-6V21H9.4v-9.4z", 0.0F}, {}}};
    case DeckIcon::Down: return {{{"M4.5 7.5h15L12 17z", 0.0F}, {}}};
    case DeckIcon::Search:
        return {{{"M3.8 10a6.2 6.2 0 1 1 12.4 0a6.2 6.2 0 1 1-12.4 0", 3.4F}, {"M14.6 14.6L21 21", 4.2F}}};
    case DeckIcon::Heart:
        return {{{"M12 21.4L3 12.4C.7 9.8 1 6 3.7 4.2C6.6 2.4 10 3.3 12 6.4c2-3.1 5.4-4 8.3-2.2C23 6 23.3 9.8 21 12.4z",
                  0.0F}, {}}};
    case DeckIcon::Home: return {{{"M12 2.4L1.4 12H4.6v9.2h5.2v-6h4.4v6h5.2V12h3.2z", 0.0F}, {}}};
    case DeckIcon::Refresh:
        return {{{"M19.4 12.4A7.6 7.6 0 1 1 16.6 6.4", 3.2F}, {"M20.8 1.8v9h-9z", 0.0F}}};
    case DeckIcon::Check: return {{{"M3.4 12.4L9.6 18.6L20.8 6", 3.8F}, {}}};
    case DeckIcon::Plus: return {{{"M10 3.6h4V10h6.4v4H14v6.4h-4V14H3.6v-4H10z", 0.0F}, {}}};
    case DeckIcon::Rows: return {{{"M2.5 4h19v4h-19zM2.5 10h19v4h-19zM2.5 16h19v4h-19z", 0.0F}, {}}};
    case DeckIcon::Grid:
        return {{{"M2.5 3h8.6v8H2.5zM12.9 3h8.6v8h-8.6zM2.5 13h8.6v8H2.5zM12.9 13h8.6v8h-8.6z", 0.0F}, {}}};
    case DeckIcon::Thumbs:
        return {{{"M2 3.5h9v6.4H2zM13 3.5h9v6.4h-9zM2 14.1h9v6.4H2zM13 14.1h9v6.4h-9z", 0.0F}, {}}};
    case DeckIcon::Picture: return {{{"M2 3.5h20v17H2zM5 6.5v9l4.4-4.6l3.8 3.8l2.6-2.4l3.2 3.2v-9z", 0.0F}, {}}};
    case DeckIcon::Fillet: return {{{"M0 0A24 24 0 0 0 24 24H0z", 0.0F}, {}}};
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
