#pragma once

#include <algorithm>
#include <cmath>

// The interface's colours, apart from what draws them: each video's family
// by its place on the screen, and the one of whatever is about every video
// or none. Pure, so the tests hold the same values the overlay paints with.
//
// One rule for all of them: a full colour is what is on, live or acts now,
// with the family's ink on it; the deep one is ground; a key at rest stands a
// step above its ground and one under the pointer a step more.

namespace quaddeck {

struct PaletteColor {
    int r{};
    int g{};
    int b{};
    bool operator==(const PaletteColor&) const = default;
};

struct ColorFamily {
    PaletteColor full;
    // Grounds: the family's own, a key's on it, and that key under the pointer.
    PaletteColor deep;
    PaletteColor raised;
    PaletteColor mid;
    // Words on its grounds, and the quieter ones.
    PaletteColor pale;
    PaletteColor quiet;
    // Words and signs on the full colour.
    PaletteColor ink;
    // The full colour asleep -- a loop's stretch of a rail -- and what of a
    // rail has not been played.
    PaletteColor asleep;
    PaletteColor unplayed;
    // The quietest words, hints and chevrons; and what is selected of a text
    // being typed.
    PaletteColor muted;
    PaletteColor selection;
};

inline constexpr int kColorFamilies = 5;

// By the video's place, 0 for V1: coral, saffron, jade, iris and sky. Any
// other is every video's or none's: bone on umber, with no hue of its own,
// so that a hue always means one video.
constexpr ColorFamily colorFamily(int position) {
    switch (position) {
    case 0:
        return {{255, 153, 127}, {58, 20, 30}, {77, 28, 39}, {112, 48, 58}, {255, 227, 216}, {217, 162, 151},
                {44, 11, 17}, {176, 103, 90}, {140, 70, 68}, {195, 142, 134}, {161, 80, 78}};
    case 1:
        return {{246, 198, 95}, {51, 32, 12}, {70, 48, 15}, {106, 71, 24}, {251, 234, 200}, {201, 173, 120},
                {38, 26, 4}, {169, 132, 64}, {133, 90, 34}, {180, 153, 105}, {142, 96, 36}};
    case 2:
        return {{100, 223, 187}, {10, 45, 41}, {16, 63, 56}, {31, 98, 86}, {214, 243, 232}, {143, 195, 178},
                {4, 35, 29}, {69, 143, 123}, {43, 120, 104}, {124, 174, 159}, {40, 118, 102}};
    case 3:
        return {{194, 175, 255}, {36, 28, 66}, {50, 40, 88}, {76, 64, 128}, {233, 228, 253}, {177, 165, 218},
                {25, 16, 55}, {129, 116, 184}, {95, 82, 156}, {157, 146, 197}, {106, 91, 174}};
    case 4:
        return {{131, 201, 255}, {15, 40, 59}, {23, 56, 80}, {39, 87, 120}, {217, 236, 249}, {146, 182, 208},
                {6, 29, 46}, {92, 137, 171}, {53, 105, 140}, {128, 162, 187}, {55, 109, 146}};
    default:
        return {{240, 242, 246}, {23, 25, 30}, {35, 38, 45}, {68, 75, 88}, {240, 242, 246}, {184, 190, 201},
                {20, 23, 27}, {150, 158, 170}, {64, 67, 75}, {157, 166, 180}, {98, 107, 124}};
    }
}

// The bar's own, all of the shared family: a key at rest, and the seams
// between its parts.
inline constexpr PaletteColor kDeckTile{38, 42, 49};
inline constexpr PaletteColor kDeckSeam{10, 12, 15};

// An Emby favorite's heart, as the server's own clients colour it, and on a
// line lit under the pointer, where that would be lost.
inline constexpr PaletteColor kFavoriteHeart{236, 72, 96};
inline constexpr PaletteColor kFavoriteHeartLit{255, 150, 164};
// Words saying something went wrong: redder than any video's colour.
inline constexpr PaletteColor kAlertWords{255, 122, 128};

// How much of a family's pale is laid over a ground: on a line or a segment
// under the pointer and pressed, and on a box being typed in. And of its full
// colour, on the line of what is played or said now.
inline constexpr float kLineHot = 0.14F;
inline constexpr float kLinePressed = 0.22F;
inline constexpr float kFieldLit = 0.14F;
inline constexpr float kCurrentLine = 0.14F;

// `ground` with `over` laid on it that thinly.
constexpr PaletteColor paletteLaid(PaletteColor ground, PaletteColor over, float amount) {
    const auto channel = [amount](int under, int laid) {
        return static_cast<int>(static_cast<float>(under) + static_cast<float>(laid - under) * amount + 0.5F);
    };
    return {channel(ground.r, over.r), channel(ground.g, over.g), channel(ground.b, over.b)};
}

// How far apart two colours are in brightness, 1 to 21 (WCAG 2).
inline double paletteContrast(PaletteColor a, PaletteColor b) {
    const auto luminance = [](PaletteColor color) {
        const auto linear = [](int channel) {
            const double value = channel / 255.0;
            return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(color.r) + 0.7152 * linear(color.g) + 0.0722 * linear(color.b);
    };
    const double first = luminance(a);
    const double second = luminance(b);
    return (std::max(first, second) + 0.05) / (std::min(first, second) + 0.05);
}

// The block of what plays now, past its playhead: its full colour taken
// towards its ground until the ink on it is just still read (4.7 to 1), by
// the hundredth. Before the playhead it is the full colour itself.
inline PaletteColor paletteAhead(const ColorFamily& family) {
    PaletteColor shade = family.full;
    for (int step = 1; step <= 100 && paletteContrast(shade, family.ink) > 4.7; ++step) {
        shade = paletteLaid(family.full, family.deep, static_cast<float>(step) * 0.01F);
    }
    return shade;
}

}  // namespace quaddeck
