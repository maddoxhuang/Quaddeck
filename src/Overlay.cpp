#include "Overlay.hpp"

#include "LocalPlaylist.hpp"
#include "OverlayPalette.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cwchar>
#include <functional>
#include <vector>

#pragma comment(lib, "d2d1")
#pragma comment(lib, "dwrite")

namespace quaddeck {
namespace {

// Segoe Fluent Icons / MDL2 Assets code points, identical in both faces.
constexpr wchar_t kGlyphVolume = L'\xE767';
constexpr wchar_t kGlyphMute = L'\xE74F';
constexpr wchar_t kGlyphRepeat = L'\xE8EE';
constexpr wchar_t kGlyphClose = L'\xE711';
constexpr wchar_t kGlyphSubtitles = L'\xED1E';
constexpr wchar_t kGlyphChromeMinimize = L'\xE921';
constexpr wchar_t kGlyphChromeMaximize = L'\xE922';
constexpr wchar_t kGlyphChromeRestore = L'\xE923';
constexpr wchar_t kGlyphChromeClose = L'\xE8BB';
constexpr wchar_t kGlyphHeartFill = L'\xEB52';
constexpr wchar_t kGlyphHeart = L'\xEB51';
constexpr wchar_t kGlyphChevronDown = L'\xE70D';
constexpr wchar_t kGlyphChevronUp = L'\xE70E';
constexpr wchar_t kGlyphSearch = L'\xE721';
constexpr wchar_t kGlyphCheckMark = L'\xE73E';
constexpr wchar_t kGlyphChevronRight = L'\xE76C';

D2D1_COLOR_F rgba(int r, int g, int b, float a) {
    return D2D1::ColorF(r / 255.0F, g / 255.0F, b / 255.0F, a);
}

D2D1_COLOR_F toColor(PaletteColor color, float alpha = 1.0F) {
    return rgba(color.r, color.g, color.b, alpha);
}

// The palette (OverlayPalette.hpp): every surface -- the bar, the strips,
// the menus and the sync panel, the sheet, the settings window, the notices
// -- takes its colours from here and its controls' faces from the few that
// draw them (quietButton and the rest), so they are one app's. A hue is a
// video's; what is about every video or none is of the shared family, umber
// grounds and bone signs.
constexpr ColorFamily kShared = colorFamily(-1);

// A family as what stands on its grounds takes it.
struct Tone {
    explicit Tone(int place)
        : position(place), family(colorFamily(place)), text(toColor(family.pale)), dim(toColor(family.quiet)),
          muted(toColor(family.muted)), accent(toColor(family.full)), selection(toColor(family.selection)),
          ground(toColor(family.deep)), card(toColor(family.raised)), rule(toColor(family.pale, 0.08F)),
          edge(toColor(family.pale, 0.13F)) {}
    int position;
    ColorFamily family;
    // Words: the main ones; the second -- labels over controls, values, notes,
    // keys in caps; the quietest -- chevrons, hints; and the accent's own for
    // a heading or what was changed from its default.
    D2D1_COLOR_F text;
    D2D1_COLOR_F dim;
    D2D1_COLOR_F muted;
    D2D1_COLOR_F accent;
    D2D1_COLOR_F selection;
    // Grounds: a sheet's, and a raised card's, a shade lighter: a menu, a
    // drop-down's list, and the cards the settings window's rows stand on.
    D2D1_COLOR_F ground;
    D2D1_COLOR_F card;
    // Hairlines: a rule between parts, and a card's edge.
    D2D1_COLOR_F rule;
    D2D1_COLOR_F edge;
};
const Tone kSharedTone{-1};

// What is no video's own takes its colours here: the shared family's, but on
// the sheet, which wears its video's, and on a drop-down's card over it.
const Tone* tone = &kSharedTone;
class ToneScope {
public:
    explicit ToneScope(int position) : own_(position), before_(std::exchange(tone, &own_)) {}
    ~ToneScope() { tone = before_; }
    ToneScope(const ToneScope&) = delete;
    ToneScope& operator=(const ToneScope&) = delete;

private:
    Tone own_;
    const Tone* before_;
};

// The family at a place on the screen; at none, the one worn here.
ColorFamily familyAt(int position) { return position >= 0 ? colorFamily(position) : tone->family; }

const D2D1_COLOR_F kText = kSharedTone.text;
const D2D1_COLOR_F kTextDim = kSharedTone.dim;
const D2D1_COLOR_F kTextMuted = kSharedTone.muted;
// The settings window and the window with no video are painted in it.
const D2D1_COLOR_F kSheetGround = kSharedTone.ground;
const D2D1_COLOR_F kCardGround = kSharedTone.card;
const D2D1_COLOR_F kRule = kSharedTone.rule;
const D2D1_COLOR_F kCardEdge = kSharedTone.edge;
// The darkest: between two parts that touch, and the edge of a mark that
// has to read over any colour.
const D2D1_COLOR_F kSeam = toColor(kDeckSeam);

// The words' colour laid thinly over a ground, for a control's face or a
// track: of the ground's own hue, where white would grey it.
D2D1_COLOR_F tint(float alpha) { return toColor(tone->family.pale, alpha); }

// How much of it: a button at rest, under the pointer and pressed; a track. A
// line's and a box's are the palette's (kLineHot).
constexpr float kFaceRest = 0.13F;
constexpr float kFaceHot = 0.30F;
constexpr float kFacePressed = 0.20F;
constexpr float kTrack = 0.08F;
// A quick menu's lines: the chosen one stands out from the pointer's.
constexpr float kPopupHot = 0.07F;
constexpr float kPopupChosen = 0.15F;
constexpr float kPopupChosenHot = 0.19F;
// A list's thumb at rest, and a track that is no video's own.
constexpr float kRailTrack = 0.26F;
// What is greyed, whatever it is; and the words, sign or knob on a face that
// is on and greyed (fullFaceInk).
constexpr float kDisabledAlpha = 0.4F;
constexpr float kDisabledInk = 0.7F;
// Windows' own red for a Close button under the pointer.
const D2D1_COLOR_F kCloseRed = rgba(196, 43, 28, 1.0F);
const D2D1_COLOR_F kPillFill = toColor(kShared.deep, 0.88F);
const D2D1_COLOR_F kPillEdge = tint(0.10F);
const D2D1_COLOR_F kFavorite = toColor(kFavoriteHeart);
const D2D1_COLOR_F kFavoriteLit = toColor(kFavoriteHeartLit);
// A note saying something went wrong, as a failed sign-in's.
const D2D1_COLOR_F kAlert = toColor(kAlertWords);

// Each video's own colour, by its place on the screen (colorFamily), all
// light enough for dark words on them. Whatever is about one video is lit in
// it: its block, pole and rails, its lit keys, its menu, its rows in the
// sheet and the browser's marks of what it plays. -1 is no video: bone, or
// on the sheet its own video's.
D2D1_COLOR_F paneColor(int position, float alpha = 1.0F) {
    return toColor(familyAt(position).full, alpha);
}

// The mark of an item in the browser by the video playing it: how far it was
// watched, its tag, its picture's edge under the pointer. Bone where none
// does, on the sheet too: in the sheet's own video's colour it would read as
// played there.
D2D1_COLOR_F itemColor(int playing) { return toColor(colorFamily(playing).full); }

// `color` taken `amount` of the way to `toward`, keeping its alpha.
D2D1_COLOR_F blend(D2D1_COLOR_F color, D2D1_COLOR_F toward, float amount) {
    const float keep = 1.0F - amount;
    return {color.r * keep + toward.r * amount, color.g * keep + toward.g * amount,
            color.b * keep + toward.b * amount, color.a};
}

// Words about one video on a dark ground -- the name of the item it plays,
// its offset -- in its colour; no video's in the words' own.
D2D1_COLOR_F paneTextColor(int position) {
    return position >= 0 ? paneColor(position) : tone->text;
}

// A glyph or words standing on a video's full colour, or on bone: dark.
D2D1_COLOR_F paneInkColor(int position) {
    return toColor(familyAt(position).ink);
}

// A list row's tag: on the row being played in its video's colour, else a
// quiet one.
D2D1_COLOR_F tagGround(int position) { return position >= 0 ? paneColor(position) : tint(0.22F); }

// A full colour under the pointer, and pressed.
D2D1_COLOR_F lighter(D2D1_COLOR_F color) { return blend(color, rgba(255, 255, 255, 1.0F), 0.18F); }
D2D1_COLOR_F darker(D2D1_COLOR_F color) { return blend(color, rgba(0, 0, 0, 1.0F), 0.25F); }

// A control's face in a family's full colour, as the pointer has it: a
// video's lighter under it; bone, too near white for that to be seen, a step
// darker. Both darker still when pressed.
D2D1_COLOR_F fullFace(int video, bool hot, bool pressed) {
    const D2D1_COLOR_F full = paneColor(video);
    if (pressed) return darker(full);
    if (!hot) return full;
    return video >= 0 || tone->position >= 0 ? lighter(full) : blend(full, rgba(0, 0, 0, 1.0F), 0.12F);
}

// What stands on such a face at `alpha`: its ink. On one greyed to
// `strength` the ink would be lost in it, so there it is the words' own
// colour, short of how a live control's reads.
D2D1_COLOR_F fullFaceInk(int video, float alpha, float strength) {
    D2D1_COLOR_F ink = strength < 1.0F ? tone->text : paneInkColor(video);
    ink.a *= std::clamp(alpha, 0.0F, 1.0F) * (strength < 1.0F ? kDisabledInk : 1.0F);
    return ink;
}

// The words of the bar and of the videos' blocks, in the order of their
// styles from OverlayTextStyle::DeckTime on: the time, the length after it, a
// video's number and the smaller one over its speaker, "All", the mode's
// name, the time over a rail and a video's name, the note after those, a loop
// point's letter; then on a video's block its time, the length after it, and
// its number, alone and over its speaker. The sheet's
// tabs are in the loop point's face and the length's. Then the browser's,
// whose words end in dots where their box cuts them: an entry's title, the
// same once watched, and its number; a tile's title, and watched; a toolbar
// key's word; a shelf's title at its left and a section's over it, and a
// season not chosen beside the one that is; the page's name over a list; and
// an information page's rating, original title and title by its size.
struct DeckFace {
    float size;
    DWRITE_FONT_WEIGHT weight;
};
constexpr std::array<DeckFace, kDeckStyleCount> kDeckFaces{{
    {13.0F, DWRITE_FONT_WEIGHT_NORMAL},
    {16.0F, DWRITE_FONT_WEIGHT_NORMAL},
    {31.0F, DWRITE_FONT_WEIGHT_BOLD},
    {27.0F, DWRITE_FONT_WEIGHT_BOLD},
    {21.0F, DWRITE_FONT_WEIGHT_BOLD},
    {15.0F, DWRITE_FONT_WEIGHT_SEMI_BOLD},
    {13.0F, DWRITE_FONT_WEIGHT_NORMAL},
    {14.0F, DWRITE_FONT_WEIGHT_BOLD},
    {25.0F, DWRITE_FONT_WEIGHT_BOLD},
    {14.0F, DWRITE_FONT_WEIGHT_NORMAL},
    {28.0F, DWRITE_FONT_WEIGHT_BOLD},
    {23.0F, DWRITE_FONT_WEIGHT_BOLD},
    {16.0F, DWRITE_FONT_WEIGHT_SEMI_BOLD},
    {16.0F, DWRITE_FONT_WEIGHT_NORMAL},
    {16.0F, DWRITE_FONT_WEIGHT_BOLD},
    {15.0F, DWRITE_FONT_WEIGHT_SEMI_BOLD},
    {15.0F, DWRITE_FONT_WEIGHT_NORMAL},
    {14.0F, DWRITE_FONT_WEIGHT_SEMI_BOLD},
    {24.0F, DWRITE_FONT_WEIGHT_BOLD},
    {20.0F, DWRITE_FONT_WEIGHT_BOLD},
    {20.0F, DWRITE_FONT_WEIGHT_NORMAL},
    {28.0F, DWRITE_FONT_WEIGHT_BOLD},
    {50.0F, DWRITE_FONT_WEIGHT_BOLD},
    {66.0F, DWRITE_FONT_WEIGHT_LIGHT},
    {32.0F, DWRITE_FONT_WEIGHT_BOLD},
    {40.0F, DWRITE_FONT_WEIGHT_BOLD},
    {56.0F, DWRITE_FONT_WEIGHT_BOLD},
    {72.0F, DWRITE_FONT_WEIGHT_BOLD},
    {96.0F, DWRITE_FONT_WEIGHT_BOLD},
    {120.0F, DWRITE_FONT_WEIGHT_BOLD},
}};
// A shelf's title at the left of its pictures: its room and its lines.
constexpr float kShelfTitle = 176.0F;
constexpr float kShelfTitleLine = 27.0F;
// The free corners of a block that stands on the picture.
constexpr float kBlockCorner = 14.0F;

// The words over the bar's rail: the time, and what is said after it -- a
// chapter's name, a fine step -- from the first dot between them.
std::pair<std::wstring, std::wstring> railWords(const std::wstring& words) {
    const auto cut = words.find(L"  \x00B7  ");
    if (cut == std::wstring::npos) return {words, {}};
    return {words.substr(0, cut), words.substr(cut)};
}

// A control's corners: eight DIPs, but no more than a quarter of its
// height, so a key's small cap has five.
float controlRadius(const OverlayRect& box, float scale) {
    return std::min(8.0F * scale, box.height * 0.25F);
}

// The text caches: a layout or width unused this many frames (about two
// seconds) goes -- a clock's string changes every second -- and beyond
// this many the least recently used go first.
constexpr std::uint64_t kTextCacheFrames = 120;
constexpr std::size_t kTextCacheKept = 512;

std::size_t mixHash(std::size_t seed, std::size_t value) {
    return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

// Equal floats hash alike: 0 and -0 alike.
std::size_t floatHash(float value) {
    return value == 0.0F ? 0 : static_cast<std::size_t>(std::bit_cast<std::uint32_t>(value));
}

template <typename Map>
void dropLeastRecentlyUsed(Map& map, std::size_t kept) {
    if (map.size() <= kept) return;
    std::vector<std::pair<std::uint64_t, typename Map::iterator>> byAge;
    byAge.reserve(map.size());
    for (auto entry = map.begin(); entry != map.end(); ++entry) byAge.emplace_back(entry->second.used, entry);
    std::sort(byAge.begin(), byAge.end(), [](const auto& left, const auto& right) { return left.first < right.first; });
    for (std::size_t i = 0; i < byAge.size() && map.size() > kept; ++i) map.erase(byAge[i].second);
}

D2D1_COLOR_F withAlpha(D2D1_COLOR_F color, float alpha) {
    color.a *= std::clamp(alpha, 0.0F, 1.0F);
    return color;
}

// The words of a list row's tag, on tagGround.
D2D1_COLOR_F tagInk(int position, float alpha, float strength) {
    return position >= 0 ? fullFaceInk(position, alpha, strength) : withAlpha(tone->text, alpha * strength);
}

D2D1_RECT_F toRect(const OverlayRect& box) {
    return D2D1::RectF(box.x, box.y, box.right(), box.bottom());
}

// A drop-down's chosen option stands out in the heavier face.
OverlayTextStyle panelMenuLabelStyle(const PanelMenuItem& item) {
    if (item.kind == PanelMenuItemKind::Heading) return OverlayTextStyle::BodyBold;
    return item.kind == PanelMenuItemKind::Option && item.checked ? OverlayTextStyle::BodyBold
                                                                  : OverlayTextStyle::Body;
}

}  // namespace

bool Overlay::initialize(ID3D11Device* device) {
    release();
    if (!device) return false;
    D2D1_FACTORY_OPTIONS options{};
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                   &options, reinterpret_cast<void**>(factory_.GetAddressOf()));
    if (FAILED(hr)) return false;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    hr = device->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
    if (FAILED(hr)) { release(); return false; }
    hr = factory_->CreateDevice(dxgiDevice.Get(), &device_);
    if (FAILED(hr)) { release(); return false; }
    hr = device_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context_);
    if (FAILED(hr)) { release(); return false; }
    // Pixels, not DIPs: every metric is already scaled by OverlayLayout.
    context_->SetDpi(96.0F, 96.0F);
    context_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    hr = context_->CreateSolidColorBrush(kText, &brush_);
    if (FAILED(hr)) { release(); return false; }
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()));
    if (FAILED(hr)) { release(); return false; }

    Microsoft::WRL::ComPtr<IDWriteFontCollection> fonts;
    if (SUCCEEDED(dwrite_->GetSystemFontCollection(&fonts))) {
        for (const wchar_t* face : {L"Segoe Fluent Icons", L"Segoe MDL2 Assets"}) {
            UINT32 index = 0;
            BOOL exists = FALSE;
            if (SUCCEEDED(fonts->FindFamilyName(face, &index, &exists)) && exists) {
                iconFamily_ = face;
                break;
            }
        }
        for (const wchar_t* face : {L"Segoe UI", L"Bahnschrift"}) {
            UINT32 index = 0;
            BOOL exists = FALSE;
            Microsoft::WRL::ComPtr<IDWriteFontFamily> family;
            Microsoft::WRL::ComPtr<IDWriteFont> font;
            if (FAILED(fonts->FindFamilyName(face, &index, &exists)) || !exists ||
                FAILED(fonts->GetFontFamily(index, &family)) ||
                FAILED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STRETCH_NORMAL,
                                                    DWRITE_FONT_STYLE_NORMAL, &font))) continue;
            DWRITE_FONT_METRICS metrics{};
            font->GetMetrics(&metrics);
            if (metrics.designUnitsPerEm > 0 && metrics.capHeight > 0) {
                deckCapitals_ = static_cast<float>(metrics.capHeight) / static_cast<float>(metrics.designUnitsPerEm);
            }
            deckFamily_ = face;
            break;
        }
    }
    // Bahnschrift's digits are of different widths unless asked otherwise,
    // and a clock in them shifts with every second.
    if (SUCCEEDED(dwrite_->CreateTypography(&deckDigits_)) &&
        FAILED(deckDigits_->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1}))) {
        deckDigits_.Reset();
    }
    formats_ = {};
    // Pictures are optional: without WIC the browser's tiles show titles.
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(wic_.ReleaseAndGetAddressOf())))) {
        wic_.Reset();
    }
    return true;
}

void Overlay::releaseDeviceResources() {
    subtitleSurfaces_ = {};
    seekPreviewSurfaces_ = {};
    bitmaps_.clear();
    scrim_.Reset();

    brush_.Reset();
    context_.Reset();
    device_.Reset();
}

void Overlay::release() {
    clearTextCaches();
    formats_ = {};
    subtitleFormats_.clear();
    subtitleLocale_.clear();
    subtitleSurfaces_ = {};
    seekPreviewSurfaces_ = {};
    bitmaps_.clear();
    wic_.Reset();
    scrim_.Reset();

    brush_.Reset();
    context_.Reset();
    device_.Reset();
    deckIcons_ = {};
    factory_.Reset();
    deckDigits_.Reset();
    dwrite_.Reset();
    iconFamily_.clear();
    deckFamily_.clear();
}

bool Overlay::ensureFormats(float scale) {
    if (!dwrite_) return false;
    if (formats_.body && std::abs(formats_.scale - scale) < 0.001F) return true;
    Formats formats;
    formats.scale = scale;
    const auto make = [&](const wchar_t* family, DWRITE_FONT_WEIGHT weight, float size,
                          Microsoft::WRL::ComPtr<IDWriteTextFormat>& target) {
        const HRESULT hr = dwrite_->CreateTextFormat(
            family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            std::max(1.0F, size * scale), L"", &target);
        if (SUCCEEDED(hr)) {
            target->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            target->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        return SUCCEEDED(hr);
    };
    if (!make(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 13.0F, formats.body)) return false;
    if (!make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.0F, formats.bodyBold)) return false;
    if (!make(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 12.0F, formats.smallText)) return false;
    if (!make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 22.0F, formats.title)) return false;
    if (!make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 32.0F, formats.mediaTitle)) return false;
    if (!make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 26.0F, formats.mediaTitleCompact)) return false;
    if (!iconFamily_.empty()) {
        if (!make(iconFamily_.c_str(), DWRITE_FONT_WEIGHT_NORMAL, 16.0F, formats.icon)) {
            formats.icon.Reset();
        }
        if (!make(iconFamily_.c_str(), DWRITE_FONT_WEIGHT_NORMAL, 10.0F, formats.captionIcon)) {
            formats.captionIcon.Reset();
        }
    }
    for (std::size_t style = 0; style < kDeckFaces.size(); ++style) {
        const wchar_t* family = deckFamily_.empty() ? L"Segoe UI" : deckFamily_.c_str();
        if (!make(family, kDeckFaces[style].weight, kDeckFaces[style].size, formats.deck[style])) return false;
    }
    // Every cached layout and width was made at the old size.
    clearTextCaches();
    formats_ = std::move(formats);
    return true;
}

IDWriteTextFormat* Overlay::format(OverlayTextStyle style) const {
    if (style >= OverlayTextStyle::DeckTime) {
        return formats_.deck[static_cast<std::size_t>(style) - static_cast<std::size_t>(OverlayTextStyle::DeckTime)].Get();
    }
    switch (style) {
    case OverlayTextStyle::ListName: return formats_.body.Get();
    case OverlayTextStyle::ListNameBold:
    case OverlayTextStyle::BodyBold: return formats_.bodyBold.Get();
    case OverlayTextStyle::TileName:
    case OverlayTextStyle::Small: return formats_.smallText.Get();
    case OverlayTextStyle::Title: return formats_.title.Get();
    case OverlayTextStyle::Icon: return formats_.icon ? formats_.icon.Get() : formats_.body.Get();
    case OverlayTextStyle::CaptionIcon:
        return formats_.captionIcon ? formats_.captionIcon.Get() : formats_.smallText.Get();
    case OverlayTextStyle::MediaTitle: return formats_.mediaTitle.Get();
    case OverlayTextStyle::MediaTitleCompact: return formats_.mediaTitleCompact.Get();
    default: return formats_.body.Get();
    }
}

std::size_t Overlay::TextLayoutKeyHash::operator()(const TextLayoutKey& key) const noexcept {
    std::size_t hash = std::hash<std::wstring>{}(key.text);
    hash = mixHash(hash, static_cast<std::size_t>(key.style));
    hash = mixHash(hash, floatHash(key.width));
    hash = mixHash(hash, floatHash(key.height));
    hash = mixHash(hash, static_cast<std::size_t>(key.align));
    hash = mixHash(hash, (key.wrap ? 1U : 0U) | (key.media ? 2U : 0U));
    return mixHash(hash, floatHash(key.lineHeight));
}

std::size_t Overlay::TextWidthKeyHash::operator()(const TextWidthKey& key) const noexcept {
    return mixHash(std::hash<std::wstring>{}(key.text), static_cast<std::size_t>(key.style));
}

void Overlay::clearTextCaches() {
    textLayouts_.clear();
    textWidths_.clear();
}

void Overlay::trimTextCaches() {
    const auto stale = [this](const auto& entry) { return frame_ - entry.second.used > kTextCacheFrames; };
    std::erase_if(textLayouts_, stale);
    std::erase_if(textWidths_, stale);
    dropLeastRecentlyUsed(textLayouts_, kTextCacheKept);
    dropLeastRecentlyUsed(textWidths_, kTextCacheKept);
}

// Measured and drawn alike: the bar's words with digits of one width, and
// Chinese and Japanese ones in their face's regular weight, whose bold is far
// blacker than the bold beside it.
void Overlay::deckRuns(IDWriteTextLayout* layout, OverlayTextStyle style, const std::wstring& value) const {
    if (style < OverlayTextStyle::DeckTime) return;
    // Light already; and as large as a title is, bold is what it is.
    if (style == OverlayTextStyle::DeckOriginal || style >= OverlayTextStyle::DeckTitle32) return;
    if (deckDigits_) layout->SetTypography(deckDigits_.Get(), {0, static_cast<UINT32>(value.size())});
    const auto wide = [&](std::size_t at) {
        const wchar_t c = value[at];
        return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFFEF);
    };
    for (std::size_t from = 0; from < value.size();) {
        std::size_t to = from;
        while (to < value.size() && wide(to)) ++to;
        if (to > from) {
            layout->SetFontWeight(DWRITE_FONT_WEIGHT_NORMAL,
                                  {static_cast<UINT32>(from), static_cast<UINT32>(to - from)});
        }
        from = to + 1;
    }
}

float Overlay::measureText(const std::wstring& value, OverlayTextStyle style, float scale) {
    const auto* measured = cachedTextWidth(value, style, scale);
    return measured ? measured->width : 0.0F;
}

Overlay::CachedTextWidth* Overlay::cachedTextWidth(const std::wstring& value, OverlayTextStyle style, float scale) {
    if (!ensureFormats(scale) || value.empty()) return nullptr;
    TextWidthKey key{value, style};
    if (const auto found = textWidths_.find(key); found != textWidths_.end()) {
        found->second.used = frame_;
        return &found->second;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(value.c_str(), static_cast<UINT32>(value.size()),
                                         format(style), 4096.0F, 256.0F, &layout))) {
        return nullptr;
    }
    deckRuns(layout.Get(), style, value);
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) return nullptr;
    const float width = std::ceil(metrics.widthIncludingTrailingWhitespace);
    return &textWidths_.emplace(std::move(key), CachedTextWidth{width, 0, frame_}).first->second;
}

float Overlay::measureRailWords(const std::wstring& words, float scale) {
    const auto [time, note] = railWords(words);
    return measureText(time, OverlayTextStyle::DeckWord, scale) + measureText(note, OverlayTextStyle::DeckNote, scale);
}

IDWriteTextLayout* Overlay::textLayout(const std::wstring& value, OverlayTextStyle style, float width, float height,
                                       DWRITE_TEXT_ALIGNMENT align, bool wrap, bool media, float lineHeight) {
    if (value.empty() || !dwrite_ || !format(style) || !(width > 0.0F) || !(height > 0.0F) ||
        !std::isfinite(width) || !std::isfinite(height) || !std::isfinite(lineHeight)) return nullptr;
    TextLayoutKey key{value, style, width, height, align, wrap, media, lineHeight};
    if (const auto found = textLayouts_.find(key); found != textLayouts_.end()) {
        found->second.used = frame_;
        return found->second.layout.Get();
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(value.c_str(), static_cast<UINT32>(value.size()),
                                         format(style), width, height, &layout))) return nullptr;
    deckRuns(layout.Get(), style, value);
    // Words too long for their box end in dots: on their one line, or on the
    // last of a tile's name's.
    const auto trimmed = [&] {
        Microsoft::WRL::ComPtr<IDWriteInlineObject> dots;
        const DWRITE_TRIMMING cut{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(layout.Get(), &dots))) layout->SetTrimming(&cut, dots.Get());
    };
    if (media) {
        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        // Match measurement and painting, including explicit paragraphs and
        // emergency wrapping of long unbroken titles at narrow dock widths.
        layout->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, lineHeight, lineHeight * 0.8F);
        if (style == OverlayTextStyle::DeckTile || style == OverlayTextStyle::DeckTileSeen ||
            style == OverlayTextStyle::DeckEntrySeen || style == OverlayTextStyle::DeckNote) trimmed();
    } else {
        layout->SetTextAlignment(align);
        layout->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR
                                           : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        layout->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!wrap && (style >= OverlayTextStyle::DeckEntry || style == OverlayTextStyle::ListName ||
                      style == OverlayTextStyle::ListNameBold || style == OverlayTextStyle::TileName)) trimmed();
    }
    IDWriteTextLayout* result = layout.Get();
    textLayouts_.emplace(std::move(key), CachedTextLayout{std::move(layout), frame_});
    return result;
}

IDWriteTextLayout* Overlay::mediaTextLayout(const std::wstring& value, OverlayTextStyle style, float width,
                                            float height, float lineHeight) {
    return textLayout(value, style, width, height, DWRITE_TEXT_ALIGNMENT_LEADING, true, true, lineHeight);
}

void Overlay::measureMediaDetail(PanelRow& row, float rowWidth, float scale) {
    if (row.kind != PanelRowKind::MediaDetail) return;
    auto& detail = row.mediaDetail;
    detail.measuredTextHeights = {};
    detail.measuredTextWidth = 0.0F;
    detail.measuredScale = 0.0F;
    if (!std::isfinite(rowWidth) || !std::isfinite(scale) || rowWidth <= 0.0F || scale <= 0.0F ||
        !ensureFormats(scale)) return;
    const auto geometry = panelMediaDetailLayout(row, {0.0F, 0.0F, rowWidth, 0.0F}, scale);
    // The page's words have the synopsis' width.
    const float textWidth = geometry.words;
    const std::array<const std::wstring*, 3> values{&detail.metadata, &detail.mediaInfo, &detail.overview};
    const std::array<OverlayTextStyle, 3> styles{OverlayTextStyle::DeckLength, OverlayTextStyle::DeckNote,
                                                 detail.compactActions ? OverlayTextStyle::Body : OverlayTextStyle::DeckLength};
    const std::array<float, 3> lineHeights{kPanelOverviewLine, 20.0F, detail.compactActions ? 19.0F : kPanelOverviewLine};
    for (std::size_t i = 0; i < values.size(); ++i) {
        IDWriteTextLayout* layout = mediaTextLayout(*values[i], styles[i], textWidth, 1000000.0F,
                                                    lineHeights[i] * scale);
        if (!layout) continue;
        DWRITE_TEXT_METRICS metrics{};
        if (SUCCEEDED(layout->GetMetrics(&metrics)) && std::isfinite(metrics.height)) {
            detail.measuredTextHeights[i] = std::ceil(metrics.height);
        }
    }
    detail.measuredTextWidth = textWidth;
    detail.measuredScale = scale;
}

void Overlay::measureWrappedNote(PanelRow& row, float rowWidth, float scale) {
    if (row.kind != PanelRowKind::Note || !row.wrapNote) return;
    row.measuredNoteHeight = row.measuredNoteWidth = row.measuredNoteScale = 0.0F;
    if (!std::isfinite(rowWidth) || !std::isfinite(scale) || rowWidth <= 0.0F || scale <= 0.0F ||
        !ensureFormats(scale)) return;
    // The text runs where the painter puts it: the row less its indent.
    const float textWidth = panelWrappedNoteTextBox({0.0F, 0.0F, rowWidth, 0.0F}, scale, row.noteIndent).width;
    if (textWidth <= 0.0F) return;
    IDWriteTextLayout* layout = mediaTextLayout(row.label, OverlayTextStyle::Small, textWidth, 1000000.0F,
                                                kPanelWrappedNoteLineHeight * scale);
    if (!layout) return;
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics)) || !std::isfinite(metrics.height) || metrics.height <= 0.0F) return;
    row.measuredNoteHeight = std::ceil(metrics.height);
    row.measuredNoteWidth = rowWidth;
    row.measuredNoteScale = scale;
}

void Overlay::measureDescription(PanelRow& row, float textWidth, float scale) {
    row.measuredDescriptionHeight = row.measuredDescriptionWidth = row.measuredDescriptionScale = 0.0F;
    if (row.description.empty() || !std::isfinite(textWidth) || !std::isfinite(scale) || textWidth <= 0.0F ||
        scale <= 0.0F || !ensureFormats(scale)) return;
    IDWriteTextLayout* layout = mediaTextLayout(row.description, OverlayTextStyle::Small, textWidth, 1000000.0F,
                                                kPanelDescriptionLineHeight * scale);
    if (!layout) return;
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics)) || !std::isfinite(metrics.height) || metrics.height <= 0.0F) return;
    row.measuredDescriptionHeight = std::ceil(metrics.height);
    row.measuredDescriptionWidth = textWidth;
    row.measuredDescriptionScale = scale;
}

void Overlay::measureCaptions(PanelRow& row, float scale) {
    // A header's switch has segments too (panelHeaderSwitch).
    // A slider has none, but its name decides its lines (panelSliderOnOneLine).
    const bool switched = row.kind == PanelRowKind::Header && !row.options.empty();
    if (row.kind != PanelRowKind::Choice && row.kind != PanelRowKind::Buttons && row.kind != PanelRowKind::Slider &&
        !switched) return;
    row.captionWidths.clear();
    row.labelWidth = row.valueWidth = row.trailingButtonWidth = -1.0F;
    if (!std::isfinite(scale) || scale <= 0.0F || !ensureFormats(scale)) return;
    const auto width = [&](const std::wstring& text, OverlayTextStyle style) {
        return measureText(text, style, scale) / scale;
    };
    // A drop-down's options as its list draws the chosen one, bold: its box
    // is then as wide as the list whichever is chosen (PanelMetrics).
    const OverlayTextStyle captions = row.dropDown ? OverlayTextStyle::BodyBold : OverlayTextStyle::Body;
    row.captionWidths.reserve(row.options.size());
    // What a toolbar's tile shows, sign and word; and the chosen one's face
    // for every one of a row of words, so that none moves as another is
    // chosen.
    if (row.kind == PanelRowKind::Buttons && row.toolbar) {
        for (const auto& caption : row.options) {
            const PanelToolbarFace face = panelToolbarFace(caption);
            row.captionWidths.push_back(
                panelToolbarFaceWidth(face, width(std::wstring(face.word), OverlayTextStyle::DeckKey)));
        }
        row.leadWidth = row.lead.empty() ? 0.0F : width(row.lead, OverlayTextStyle::DeckKey);
        return;
    }
    if (row.kind == PanelRowKind::Choice && row.words) {
        for (const auto& caption : row.options) {
            row.captionWidths.push_back(std::max(width(caption, OverlayTextStyle::BodyBold),
                                                 width(caption, OverlayTextStyle::Body)));
        }
        row.valueWidth = width(row.value, OverlayTextStyle::DeckPaneLength);
        return;
    }
    for (const auto& caption : row.options) row.captionWidths.push_back(width(caption, captions));
    row.labelWidth = width(row.label, OverlayTextStyle::Body);
    // Its keys' caps after it, as rowLabel draws them.
    if (!row.keys.empty()) {
        std::vector<float> keys;
        keys.reserve(row.keys.size());
        for (const auto& key : row.keys) keys.push_back(width(key, OverlayTextStyle::Small));
        row.labelWidth += panelKeyCapsWidth(row, keys);
    }
    row.valueWidth = width(row.value, OverlayTextStyle::Small);
    if (!row.trailingButton.empty()) row.trailingButtonWidth = width(row.trailingButton, OverlayTextStyle::Body);
}

void Overlay::measurePanelMenu(const std::vector<PanelMenuItem>& items, float scale,
                               std::vector<float>& labelWidths, std::vector<float>& shortcutWidths) {
    labelWidths.assign(items.size(), 0.0F);
    shortcutWidths.assign(items.size(), 0.0F);
    if (!std::isfinite(scale) || scale <= 0.0F || !ensureFormats(scale)) return;
    for (std::size_t i = 0; i < items.size(); ++i) {
        labelWidths[i] = measureText(items[i].label, panelMenuLabelStyle(items[i]), scale);
        shortcutWidths[i] = measureText(items[i].shortcut, OverlayTextStyle::Small, scale);
    }
}

void Overlay::mediaText(const std::wstring& value, OverlayTextStyle style, const OverlayRect& box,
                        float lineHeight, D2D1_COLOR_F color) {
    if (!box.visible()) return;
    IDWriteTextLayout* layout = mediaTextLayout(value, style, box.width, box.height, lineHeight);
    if (!layout) return;
    brush_->SetColor(color);
    context_->PushAxisAlignedClip(toRect(box), D2D1_ANTIALIAS_MODE_ALIASED);
    context_->DrawTextLayout(D2D1::Point2F(box.x, box.y), layout, brush_.Get());
    context_->PopAxisAlignedClip();
}

void Overlay::text(const std::wstring& value, OverlayTextStyle style, const OverlayRect& box,
                   D2D1_COLOR_F color, DWRITE_TEXT_ALIGNMENT align, bool clip, bool wrap) {
    if (value.empty() || !box.visible()) return;
    IDWriteTextLayout* layout = textLayout(value, style, box.width, box.height, align, wrap, false, 0.0F);
    if (!layout) return;
    brush_->SetColor(color);
    if (clip) context_->PushAxisAlignedClip(toRect(box), D2D1_ANTIALIAS_MODE_ALIASED);
    context_->DrawTextLayout(D2D1::Point2F(box.x, box.y), layout, brush_.Get(),
                             D2D1_DRAW_TEXT_OPTIONS_NONE);
    if (clip) context_->PopAxisAlignedClip();
}

void Overlay::glyph(wchar_t code, const wchar_t* fallback, const OverlayRect& box,
                    D2D1_COLOR_F color) {
    if (formats_.icon) {
        text(std::wstring(1, code), OverlayTextStyle::Icon, box, color);
    } else {
        text(fallback, OverlayTextStyle::Small, box, color, DWRITE_TEXT_ALIGNMENT_CENTER, true);
    }
}

void Overlay::fillRound(const OverlayRect& box, float radius, D2D1_COLOR_F color) {
    if (!box.visible() || color.a <= 0.0F) return;
    brush_->SetColor(color);
    context_->FillRoundedRectangle(D2D1::RoundedRect(toRect(box), radius, radius), brush_.Get());
}

void Overlay::strokeRound(const OverlayRect& box, float radius, D2D1_COLOR_F color, float width) {
    if (!box.visible() || color.a <= 0.0F) return;
    brush_->SetColor(color);
    const float inset = width * 0.5F;
    const D2D1_RECT_F rect = D2D1::RectF(box.x + inset, box.y + inset,
                                         box.right() - inset, box.bottom() - inset);
    context_->DrawRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brush_.Get(), width);
}

void Overlay::buttonGround(const OverlayRect& box, bool hot, bool pressed, bool toggled, float alpha, float scale,
                           int video) {
    // On, it is chosen, as a segment is; off, it has no face until the
    // pointer comes, and lights then as a button with one does.
    const float radius = controlRadius(box, scale);
    if (toggled) chosenFace(box, hot, alpha, scale, video, pressed);
    else if (pressed) fillRound(box, radius, withAlpha(tint(kFacePressed), alpha));
    else if (hot) fillRound(box, radius, withAlpha(tint(kFaceHot), alpha));
}

void Overlay::button(const OverlayRect& box, wchar_t code, const wchar_t* fallback,
                     bool hot, bool pressed, bool toggled, float alpha, float scale, bool dimmed, int video,
                     float strength) {
    if (!box.visible()) return;
    buttonGround(box, hot, pressed, toggled, alpha * strength, scale, video);
    glyph(code, fallback, box, toggled ? fullFaceInk(video, alpha, strength)
                                       : withAlpha(dimmed ? withAlpha(tone->text, kDisabledAlpha) : tone->text, alpha * strength));
}

void Overlay::quietButton(const OverlayRect& box, bool hot, bool pressed, float alpha, float scale, bool edged) {
    if (!box.visible()) return;
    const float radius = controlRadius(box, scale);
    fillRound(box, radius, withAlpha(tint(pressed ? kFacePressed : hot ? kFaceHot : kFaceRest), alpha));
    if (edged) {
        strokeRound(box, radius, withAlpha(tint(hot ? 0.22F : 0.14F), alpha), std::max(1.0F, scale));
    }
}

void Overlay::primaryButton(const OverlayRect& box, bool hot, bool pressed, float alpha, float scale, int video) {
    if (!box.visible()) return;
    fillRound(box, controlRadius(box, scale), withAlpha(fullFace(video, hot, pressed), alpha));
}

void Overlay::dangerButton(const OverlayRect& box, bool hot, bool pressed, float alpha, float scale) {
    if (!box.visible()) return;
    fillRound(box, controlRadius(box, scale),
              withAlpha(pressed ? blend(kCloseRed, rgba(0, 0, 0, 1.0F), 0.25F)
                        : hot   ? blend(kCloseRed, rgba(255, 255, 255, 1.0F), 0.14F) : kCloseRed, alpha));
}

void Overlay::chosenFace(const OverlayRect& box, bool hot, float alpha, float scale, int video, bool pressed) {
    primaryButton(box, hot, pressed, alpha, scale, video);
}

void Overlay::litFace(const OverlayRect& box, bool hot, bool pressed, float alpha, float scale) {
    if (!box.visible() || !(hot || pressed)) return;
    fillRound(box, controlRadius(box, scale),
              withAlpha(tint(pressed ? kLinePressed : kLineHot), alpha));
}

void Overlay::popupFace(const OverlayRect& box, bool chosen, bool hot, bool pressed, float alpha, float scale) {
    if (!box.visible() || !(chosen || hot || pressed)) return;
    fillRound(box, 4.0F * scale,
              withAlpha(tint(pressed ? kLinePressed : !chosen ? kPopupHot : hot ? kPopupChosenHot : kPopupChosen), alpha));
}

std::wstring Overlay::textCut(const std::wstring& value, OverlayTextStyle style, float room, float scale, bool keepEnd) {
    return paneNameCut(value, room, [&](const std::wstring& part) { return measureText(part, style, scale); }, keepEnd);
}

void Overlay::segmentTrack(const OverlayRect& box, float alpha, float scale) {
    fillRound(box, controlRadius(box, scale), withAlpha(tint(kTrack), alpha));
}

void Overlay::fieldBox(const OverlayRect& box, bool hot, bool active, float alpha, float scale, int video) {
    if (!box.visible()) return;
    const float radius = controlRadius(box, scale);
    const float hairline = std::max(1.0F, scale);
    fillRound(box, radius, withAlpha(tint(active || hot ? kFieldLit : 0.055F), alpha));
    strokeRound(box, radius,
                withAlpha(active ? paneColor(video, 0.95F) : tint(hot ? 0.26F : 0.14F), alpha),
                active ? 2.0F * hairline : hairline);
}

void Overlay::keyCap(const OverlayRect& box, const std::wstring& key, float alpha, float scale, bool lit) {
    if (!box.visible()) return;
    const float radius = controlRadius(box, scale);
    fillRound(box, radius, withAlpha(tint(0.08F), alpha));
    strokeRound(box, radius, withAlpha(tone->rule, alpha), std::max(1.0F, scale));
    text(key, OverlayTextStyle::Small, box, withAlpha(lit ? tone->text : tone->dim, alpha));
}

void Overlay::flatCard(const OverlayRect& box, float radius, float alpha, float scale) {
    if (!box.visible()) return;
    fillRound(box, radius, withAlpha(tone->card, alpha));
    strokeRound(box, radius, withAlpha(tone->edge, alpha), std::max(1.0F, scale));
}

// Its box is its outer edge; strokeRound's radius is its middle line's.
void Overlay::focusRing(const PanelRing& ring, float alpha, float scale) {
    const float width = kPanelRingWidth * scale;
    // Between it and what it is round, a dark line: a control that is on is
    // nearly its colour.
    const float gap = std::max(1.0F, std::round(scale));
    strokeRound({ring.box.x + width, ring.box.y + width, ring.box.width - 2.0F * width, ring.box.height - 2.0F * width},
                std::max(0.0F, ring.radius - width - gap * 0.5F), withAlpha(tone->ground, alpha), gap);
    strokeRound(ring.box, std::max(0.0F, ring.radius - width * 0.5F), withAlpha(tone->text, alpha), width);
}

void Overlay::currentMark(const OverlayRect& box, int video, float alpha, float scale, bool solid) {
    if (!box.visible()) return;
    const float inset = controlRadius(box, scale);
    fillRound(box, inset, withAlpha(solid ? toColor(tone->family.mid) : paneColor(video, kCurrentLine), alpha));
    fillRound({box.x, box.y + inset, 3.0F * scale, std::max(0.0F, box.height - 2.0F * inset)}, 1.5F * scale,
              withAlpha(paneColor(video, 0.95F), alpha));
}

void Overlay::videoTag(const OverlayRect& box, int video, float alpha, float strength) {
    if (!box.visible() || video < 0) return;
    fillRound(box, box.height * 0.22F, withAlpha(paneColor(video), alpha * strength));
    text(L"V" + std::to_wstring(video + 1), OverlayTextStyle::Small, box, fullFaceInk(video, alpha, strength),
         DWRITE_TEXT_ALIGNMENT_CENTER, true);
}

void Overlay::rowLabel(const PanelRow& row, const OverlayRect& box, D2D1_COLOR_F color, float alpha, float scale) {
    if (!box.visible()) return;
    const float strength = row.enabled ? 1.0F : kDisabledAlpha;
    if (panelLabelTagSpace(row) > 0.0F) videoTag(panelLabelTagBox(box, scale), row.video, alpha, strength);
    const OverlayRect words = panelLabelTextBox(row, box, scale);
    if (!row.keys.empty()) {
        // The words, then each key in a cap as a menu line's: the words are
        // cut first, a cap drawn only where it fits after them.
        text(row.label, OverlayTextStyle::Body, words, color, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        float x = words.x + measureText(row.label, OverlayTextStyle::Body, scale);
        const float height = std::min(kPanelKeyCapHeight * scale, words.height);
        for (std::size_t i = 0; i < row.keys.size(); ++i) {
            x += (i == 0 ? kPanelKeyCapLead : kPanelKeyCapGap) * scale;
            const float width = panelKeyCapWidth(measureText(row.keys[i], OverlayTextStyle::Small, scale) / scale) * scale;
            if (x + width > words.right() + 0.5F) break;
            keyCap({x, words.y + (words.height - height) * 0.5F, width, height}, row.keys[i], alpha * strength, scale);
            x += width;
        }
        return;
    }
    // A name cut short beside its buttons keeps its end, as in the menus.
    if (row.labelCuts) {
        text(textCut(row.label, OverlayTextStyle::Body, words.width, scale, false), OverlayTextStyle::ListName, words, color,
             DWRITE_TEXT_ALIGNMENT_LEADING, true);
        return;
    }
    // A bracket after two spaces is dim. The words are cut first; the
    // bracket shows only where they leave room.
    const std::size_t bracket = row.label.find(L"  (");
    if (bracket == std::wstring::npos || bracket == 0) {
        text(row.label, OverlayTextStyle::Body, words, color, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        return;
    }
    const std::wstring head = row.label.substr(0, bracket);
    const float headWidth = measureText(head, OverlayTextStyle::Body, scale);
    text(head, OverlayTextStyle::Body, words, color, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    if (headWidth >= words.width) return;
    text(row.label.substr(bracket), OverlayTextStyle::Body,
         {words.x + headWidth, words.y, words.width - headWidth, words.height}, withAlpha(tone->dim, alpha * strength * .94F),
         DWRITE_TEXT_ALIGNMENT_LEADING, true);
}

void Overlay::captionButton(const OverlayRect& box, wchar_t code, const wchar_t* fallback, bool close, bool hot,
                            bool pressed, float alpha) {
    if (!box.visible()) return;
    if (close && (hot || pressed)) {
        fillRound(box, 0.0F, withAlpha(kCloseRed, alpha * (pressed ? 0.82F : 1.0F)));
    } else if (pressed || hot) {
        fillRound(box, 0.0F, withAlpha(tint(pressed ? kFacePressed : kFaceHot), alpha));
    }
    if (formats_.captionIcon) {
        text(std::wstring(1, code), OverlayTextStyle::CaptionIcon, box, withAlpha(kText, alpha));
    } else {
        text(fallback, OverlayTextStyle::Small, box, withAlpha(kText, alpha), DWRITE_TEXT_ALIGNMENT_CENTER, true);
    }
}

void Overlay::scrollThumb(float right, float y, float height, bool active, float alpha, float scale) {
    const float width = (active ? 6.0F : 3.0F) * scale;
    fillRound({right - width, y, width, height}, width * 0.5F,
              withAlpha(tint(active ? 0.55F : kRailTrack), alpha));
}

void Overlay::rail(const OverlayRect& band, float inset, float thickness, float position01,
                   float buffered01, bool showThumb, float thumbRadius, float alpha, int video) {
    if (!band.visible()) return;
    const float left = band.x + inset;
    const float right = band.right() - inset;
    if (right <= left) return;
    const float centerY = band.y + band.height * 0.5F;
    const float half = thickness * 0.5F;
    const OverlayRect track{left, centerY - half, right - left, thickness};
    const ColorFamily family = familyAt(video);
    fillRound(track, half, withAlpha(toColor(family.unplayed), alpha));
    const float playhead = left + (right - left) * std::clamp(position01, 0.0F, 1.0F);
    if (buffered01 > position01) {
        const float bufferedX = left + (right - left) * std::clamp(buffered01, 0.0F, 1.0F);
        fillRound({playhead, centerY - half, bufferedX - playhead, thickness}, half,
                  withAlpha(toColor(family.asleep), alpha));
    }
    fillRound({left, centerY - half, playhead - left, thickness}, half, withAlpha(paneColor(video), alpha));
    if (showThumb && thumbRadius > 0.0F) {
        brush_->SetColor(withAlpha(tone->text, alpha));
        context_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(playhead, centerY), thumbRadius, thumbRadius),
                              brush_.Get());
    }
}

bool Overlay::beginFrame(IDXGISurface* surface, bool transparentLayer) {
    D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          transparentLayer ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE),
        96.0F, 96.0F);
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> target;
    if (FAILED(context_->CreateBitmapFromDxgiSurface(surface, &properties, &target))) return false;
    context_->SetTarget(target.Get());
    ++frame_;
    decodesThisFrame_ = 0;
    context_->BeginDraw();
    return true;
}

void Overlay::draw(IDXGISurface* surface, const OverlayScene& scene, bool transparentLayer) {
    if (!context_ || !surface || !ensureFormats(scene.scale) || !beginFrame(surface, transparentLayer)) return;
    // Text is already grayscale-antialiased (initialize), which is what a
    // transparent target needs; ClearType would leave alpha wrong.
    if (transparentLayer) context_->Clear(D2D1::ColorF(0.0F, 0.0F, 0.0F, 0.0F));
    // With no video the window is a page of the app's own, on the shared
    // ground, not a black picture.
    if (scene.showEmptyHint) fillRound({0.0F, 0.0F, scene.width, scene.height}, 0.0F, kSheetGround);
    drawPanes(scene);
    drawProgressLines(scene);
    if (scene.multiple && scene.barAlpha > 0 && scene.soloPosition < 0) {
        for (const auto& pane : scene.panes) {
            if (!pane.active || !pane.targeted) continue;
            const auto cell = overlayRect(pane.cell);
            const float edge = scene.scale;
            if (cell.width > 2*edge && cell.height > 2*edge)
                strokeRound({cell.x + edge, cell.y + edge, cell.width - edge*2, cell.height - edge*2},
                            0, paneColor(pane.position, scene.barAlpha), edge * 2);
        }
    }
    drawCaptionBand(scene);
    drawEmptyHint(scene);
    drawPanel(scene);
    drawSyncPanel(scene);
    drawBar(scene);
    drawCaption(scene);
    drawPanelMenu(scene);
    drawNotice(scene);
    drawTooltip(scene);
    endFrame();
}

void Overlay::drawSheetWindow(IDXGISurface* surface, const OverlayScene& scene) {
    if (!context_ || !surface || !ensureFormats(scene.scale) || !beginFrame(surface, false)) return;
    // The ground its panel is painted in, no video's.
    context_->Clear(kSheetGround);
    drawPanel(scene);
    drawTooltip(scene);
    endFrame();
}

void Overlay::drawMenuWindow(IDXGISurface* surface, const OverlayScene& scene, bool border) {
    if (!context_ || !surface || !ensureFormats(scene.scale) || !beginFrame(surface, false)) return;
    // The colour a raised card is filled with (raisedCard).
    context_->Clear(kCardGround);
    const auto& menu = scene.panelMenu;
    drawPanelMenuCard(menu.items, menu.layout, menu.highlighted, menu.pressed, -1, 1.0F, 0.0F, scene.scale,
                      menu.position, false);
    if (border) {
        strokeRound({0.0F, 0.0F, scene.width, scene.height}, 0.0F, kCardEdge, std::max(1.0F, scene.scale));
    }
    endFrame();
}

void Overlay::measureDeleteDialog(const DeleteDialogContent& content, float width, float scale,
                                  DeleteDialogMeasures& measures) {
    measures = {};
    if (!std::isfinite(width) || !std::isfinite(scale) || width <= 0.0F || scale <= 0.0F || !ensureFormats(scale)) {
        return;
    }
    const DeleteDialogMetrics metrics{};
    // How tall `value` wraps at `wrapWidth`, `line` a line, as mediaText
    // draws it; 0 where it cannot be laid out.
    const auto wrapped = [&](const std::wstring& value, OverlayTextStyle style, float wrapWidth, float line) {
        IDWriteTextLayout* layout = mediaTextLayout(value, style, wrapWidth, 1000000.0F, line * scale);
        DWRITE_TEXT_METRICS measured{};
        if (!layout || FAILED(layout->GetMetrics(&measured)) || !std::isfinite(measured.height)) return 0.0F;
        return std::ceil(measured.height);
    };
    const float inner = deleteDialogInnerWidth(width, scale, metrics);
    measures.titleWidth = measureText(content.title, OverlayTextStyle::BodyBold, scale);
    measures.titleHeight = wrapped(content.title, OverlayTextStyle::BodyBold, inner, metrics.titleLine);
    measures.typeWidth = measureText(content.type, OverlayTextStyle::Small, scale);
    const float fileWidth = deleteDialogFileWidth(width, scale, metrics);
    measures.fileHeights.reserve(content.files.size());
    for (const auto& file : content.files) {
        measures.fileHeights.push_back(wrapped(file, OverlayTextStyle::Small, fileWidth, metrics.smallLine));
    }
    measures.warningHeight = wrapped(content.warning, OverlayTextStyle::Small, inner, metrics.smallLine);
    measures.cancelWidth = measureText(content.cancel, OverlayTextStyle::Body, scale);
    measures.confirmWidth = measureText(content.confirm, OverlayTextStyle::Body, scale);
}

void Overlay::drawDeleteDialog(IDXGISurface* surface, const OverlayDeleteDialogScene& scene) {
    if (!context_ || !surface || !scene.content || !scene.layout || !ensureFormats(scene.scale) ||
        !beginFrame(surface, false)) {
        return;
    }
    const DeleteDialogContent& content = *scene.content;
    const DeleteDialogLayout& layout = *scene.layout;
    const DeleteDialogMetrics metrics{};
    const float s = scene.scale;
    // The settings window's ground and caption strip: its question small at
    // the left, the square close turning red.
    context_->Clear(kSheetGround);
    text(content.caption, OverlayTextStyle::Small, layout.captionTitle, kText, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    captionButton(layout.close, kGlyphChromeClose, L"X", true, scene.hot == DeleteDialogHit::Close,
                  scene.pressed == DeleteDialogHit::Close, 1.0F);
    // The title in a list's bold, its type dim after it; where it plays
    // under them.
    if (layout.titleWrapped) mediaText(content.title, OverlayTextStyle::BodyBold, layout.title, metrics.titleLine * s, kText);
    else text(content.title, OverlayTextStyle::BodyBold, layout.title, kText, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    text(content.type, OverlayTextStyle::Small, layout.type, kTextMuted, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    text(content.playing, OverlayTextStyle::Small, layout.playing, kTextDim, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    // The files on a raised card's ground, scrolled inside its padding.
    if (layout.list.visible()) {
        fillRound(layout.list, metrics.listRadius * s, kCardGround);
        if (layout.listView.visible()) {
            context_->PushAxisAlignedClip(toRect(layout.listView), D2D1_ANTIALIAS_MODE_ALIASED);
            for (std::size_t i = 0; i < layout.files.size() && i < content.files.size(); ++i) {
                const OverlayRect& box = layout.files[i];
                if (box.bottom() <= layout.listView.y || box.y >= layout.listView.bottom()) continue;
                mediaText(content.files[i], OverlayTextStyle::Small, box, metrics.smallLine * s, kTextDim);
            }
            context_->PopAxisAlignedClip();
        }
        if (const OverlayRect thumb = deleteDialogThumb(layout, s, metrics); thumb.visible()) {
            scrollThumb(layout.scrollbar.right(), thumb.y, thumb.height,
                        scene.thumbDragging || scene.hot == DeleteDialogHit::Scrollbar, 1.0F, s);
        }
    }
    mediaText(content.warning, OverlayTextStyle::Small, layout.warning, metrics.smallLine * s, kAlert);
    // Cancel a plain button; Delete in a close button's red.
    quietButton(layout.cancel, scene.hot == DeleteDialogHit::Cancel, scene.pressed == DeleteDialogHit::Cancel, 1.0F, s);
    text(content.cancel, OverlayTextStyle::Body, layout.cancel, kText);
    dangerButton(layout.confirm, scene.hot == DeleteDialogHit::Confirm, scene.pressed == DeleteDialogHit::Confirm,
                 1.0F, s);
    text(content.confirm, OverlayTextStyle::Body, layout.confirm, rgba(255, 255, 255, 1.0F));
    endFrame();
}

void Overlay::endFrame() {
    const HRESULT hr = context_->EndDraw();
    context_->SetTarget(nullptr);
    trimTextCaches();
    trimBitmaps();
    if (hr == D2DERR_RECREATE_TARGET) {
        // The device behind the context is gone; the renderer will report the
        // same loss and App re-initialises us after recovery.
        release();
    }
}

void Overlay::drawSubtitle(const OverlayRect& cell, const std::wstring& value, float scale, bool top,
                           float sizeFactor, float margin, bool background) {
    if (!dwrite_ || !context_ || !brush_ || value.empty() || !cell.visible()) return;
    // A share of the pane's height, so the lines keep their proportion to
    // the picture in a grid of five as on one full screen.
    const int size = static_cast<int>(std::clamp(
        cell.height * 0.048F * std::clamp(sizeFactor, 0.25F, 4.0F), 10.0F * scale, 200.0F));
    // A pane resized by dragging asks for a size per pixel of height.
    if (subtitleFormats_.size() > 64) subtitleFormats_.clear();
    auto& format = subtitleFormats_[size];
    if (!format) {
        if (FAILED(dwrite_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                             static_cast<float>(size), subtitleLocale_.c_str(), &format))) {
            subtitleFormats_.erase(size);
            return;
        }
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    }
    const float maxWidth = std::max(1.0F, cell.width * 0.9F);
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(value.c_str(), static_cast<UINT32>(value.size()), format.Get(),
                                         maxWidth, cell.height, &layout))) {
        return;
    }
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) return;
    const float pad = static_cast<float>(size) * 0.35F;
    const float x = cell.x + (cell.width - maxWidth) * 0.5F;
    // Lines too tall for the place asked for stay inside the pane: the
    // first of them is what must not be cut off.
    const float y = top
        ? cell.y + margin + pad * 0.5F
        : std::max(cell.y + pad * 0.5F, cell.bottom() - margin - metrics.height);
    const float boxWidth = metrics.width + pad * 2.0F;
    // Nothing of it may reach a neighbouring pane.
    context_->PushAxisAlignedClip(toRect(cell), D2D1_ANTIALIAS_MODE_ALIASED);
    if (background) {
        fillRound({cell.x + (cell.width - boxWidth) * 0.5F, y - pad * 0.5F, boxWidth, metrics.height + pad},
                  pad * 0.5F, rgba(0, 0, 0, 0.45F));
    }
    // The outline is the letters drawn again in black, a step off in eight
    // directions. Without the box it is all that parts white letters from
    // a white picture, so it is drawn solid and a little wider.
    const float edge = std::max(1.0F, static_cast<float>(size) * (background ? 0.06F : 0.075F));
    const float slant = edge * 0.7071F;
    brush_->SetColor(rgba(0, 0, 0, background ? 0.85F : 1.0F));
    for (const auto& [dx, dy] : std::array<std::pair<float, float>, 8>{{
             {edge, 0.0F}, {-edge, 0.0F}, {0.0F, edge}, {0.0F, -edge},
             {slant, slant}, {-slant, slant}, {slant, -slant}, {-slant, -slant}}}) {
        context_->DrawTextLayout(D2D1::Point2F(x + dx, y + dy), layout.Get(), brush_.Get(),
                                 D2D1_DRAW_TEXT_OPTIONS_NONE);
    }
    brush_->SetColor(rgba(255, 255, 255, 1.0F));
    context_->DrawTextLayout(D2D1::Point2F(x, y), layout.Get(), brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
    context_->PopAxisAlignedClip();
}

void Overlay::drawSubtitleImage(std::size_t pane, const OverlayPaneScene& scene, const OverlayRect& cell) {
    const auto& image = scene.subtitleImage;
    if (!context_ || pane >= subtitleSurfaces_.size() || !image) return;
    auto& surface = subtitleSurfaces_[pane];
    if (surface.source != image) {
        surface.source = image;
        surface.pieces.resize(image->pieces.size());
        const auto properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        for (std::size_t index = 0; index < image->pieces.size(); ++index) {
            const SubtitlePiece& piece = image->pieces[index];
            SubtitlePieceSurface& held = surface.pieces[index];
            if (piece.width <= 0 || piece.height <= 0 ||
                piece.pixels.size() < static_cast<std::size_t>(piece.width) * static_cast<std::size_t>(piece.height)) {
                held = {};
                continue;
            }
            const UINT32 pitch = static_cast<UINT32>(piece.width) * 4U;
            if (held.bitmap && held.width == piece.width && held.height == piece.height &&
                SUCCEEDED(held.bitmap->CopyFromMemory(nullptr, piece.pixels.data(), pitch))) {
                continue;
            }
            held = {};
            if (SUCCEEDED(context_->CreateBitmap(
                    D2D1::SizeU(static_cast<UINT32>(piece.width), static_cast<UINT32>(piece.height)),
                    piece.pixels.data(), pitch, properties, &held.bitmap))) {
                held.width = piece.width;
                held.height = piece.height;
            }
        }
    }
    context_->PushAxisAlignedClip(toRect(cell), D2D1_ANTIALIAS_MODE_ALIASED);
    for (std::size_t index = 0; index < image->pieces.size() && index < surface.pieces.size(); ++index) {
        const SubtitlePieceSurface& held = surface.pieces[index];
        if (!held.bitmap) continue;
        const SubtitlePiece& piece = image->pieces[index];
        const float left = static_cast<float>(scene.subtitleImageX + piece.x);
        const int lift = subtitlePieceIsLow(piece, cell) ? scene.subtitleImageLift : 0;
        const float top = static_cast<float>(scene.subtitleImageY + piece.y - lift);
        context_->DrawBitmap(held.bitmap.Get(),
                             D2D1::RectF(left, top, left + static_cast<float>(piece.width),
                                         top + static_cast<float>(piece.height)),
                             1.0F, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    }
    context_->PopAxisAlignedClip();
}

// What is on the panes' pictures but their blocks: a swap's marks, the
// subtitles, the Skip buttons.
void Overlay::drawPanes(const OverlayScene& scene) {
    const float s = scene.scale;
    if (scene.subtitleLocale != subtitleLocale_) {
        subtitleLocale_ = scene.subtitleLocale;
        subtitleFormats_.clear();
    }
    for (std::size_t index = 0; index < scene.panes.size(); ++index) {
        const auto& pane = scene.panes[index];
        if (!pane.active) continue;
        const OverlayRect cell = overlayRect(pane.cell);
        if (!cell.visible()) continue;

        if (pane.dragSource) {
            fillRound(cell, 0.0F, rgba(0, 0, 0, 0.35F));
        }
        if (pane.dropTarget) {
            strokeRound(cell, 0.0F, paneColor(pane.position, 0.95F), std::max(2.0F, 3.0F * s));
        }

        // Subtitles belong to the picture, not the chrome: they stay while
        // the strip has faded. libass's picture, when it drew them;
        // otherwise the plain lines, the bottom ones at their own height
        // plus what the viewer raised them by, or clear of the transport bar
        // and the pane's block while they are up, whichever is higher.
        if (pane.subtitleImage) drawSubtitleImage(index, pane, cell);
        if (!pane.subtitle.empty()) {
            constexpr float kPlainSubtitleHeight = 0.06F;
            const float margin = std::max({cell.height * (kPlainSubtitleHeight + scene.subtitlePosition), 4.0F * s,
                                           pane.subtitleLift});
            drawSubtitle(cell, pane.subtitle, s, false, scene.subtitleSize, margin, scene.subtitleBackground);
        }
        if (!pane.subtitleTop.empty()) {
            drawSubtitle(cell, pane.subtitleTop, s, true, scene.subtitleSize,
                         std::max(cell.height * 0.05F, 8.0F * s), scene.subtitleBackground);
        }

        if (pane.skip.visible() && pane.skipCount > 0) {
            const auto& box = pane.skip;
            const auto ground = rgba(20, 22, 27, .96F);
            fillRound(box, 5*s, pane.skipPressed ? darker(ground) : pane.skipHot ? lighter(ground) : ground);
            const bool many = pane.skipCount > 1;
            const float cy = box.y + box.height / 2;
            if (many) {
                const OverlayRect count{box.right() - 62*s, cy - 10*s, 22*s, 20*s};
                fillRound(count, 4*s, rgba(58, 62, 69, 1));
                text(std::to_wstring(pane.skipCount), OverlayTextStyle::Small, count, kText, DWRITE_TEXT_ALIGNMENT_CENTER, true);
            } else {
                videoTag({box.x + 10*s, cy - 9*s, 26*s, 18*s}, pane.position, 1);
            }
            const float left = box.x + (many ? 14 : 46)*s;
            text(pane.skipText, OverlayTextStyle::BodyBold, {left, box.y, box.right() - left - (many ? 65 : 30)*s, box.height},
                 kText, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            deckIcon(many ? DeckIcon::Down : DeckIcon::Next, {box.right()-32*s, box.y, 26*s, box.height}, 17*s, kText);
        }
    }
}

void Overlay::drawProgressLines(const OverlayScene& scene) {
    for (const auto& pane : scene.panes) {
        if (pane.active) progressLine(pane.progressLine, scene.scale);
    }
    progressLine(scene.progressLine, scene.scale);
}

void Overlay::progressLine(const OverlayProgressLine& line, float scale) {
    const float alpha = std::clamp(line.alpha, 0.0F, 1.0F);
    if (alpha <= 0.0F || !line.track.visible()) return;
    const OverlayRect& track = line.track;
    fillRound(track, 0.0F, withAlpha(toColor(colorFamily(line.position).unplayed, 0.8F), alpha));
    const float played = track.width * std::clamp(line.position01, 0.0F, 1.0F);
    if (played > 0.0F) {
        fillRound({track.x, track.y, played, track.height}, 0.0F, withAlpha(paneColor(line.position), alpha));
    }
    // Its loop's two points: a tick standing on the edge at each.
    if (line.loop.shown) {
        const float width = 2.0F * scale;
        const float height = std::min(track.height + 4.0F * scale, track.bottom());
        for (const float share : {line.loop.a01, line.loop.b01}) {
            const float x = std::clamp(track.x + track.width * share - width * 0.5F, track.x,
                                       std::max(track.x, track.right() - width));
            fillRound({x, track.bottom() - height, width, height}, 0.0F, withAlpha(kText, alpha));
        }
    }
}

ID2D1Bitmap* Overlay::seekPreviewBitmap(const OverlaySeekPreview& preview) {
    const auto& picture = preview.picture;
    if (!picture || picture->width <= 0 || picture->height <= 0 || preview.pane < 0 ||
        static_cast<std::size_t>(preview.pane) >= seekPreviewSurfaces_.size() ||
        picture->pixels.size() < static_cast<std::size_t>(picture->width) * static_cast<std::size_t>(picture->height) * 4U) {
        return nullptr;
    }
    auto& surface = seekPreviewSurfaces_[static_cast<std::size_t>(preview.pane)];
    if (surface.source != picture) {
        surface = {};
        surface.source = picture;
        context_->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(picture->width), static_cast<UINT32>(picture->height)),
            picture->pixels.data(), static_cast<UINT32>(picture->width) * 4U,
            D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
            &surface.bitmap);
    }
    return surface.bitmap.Get();
}

void Overlay::fillScrim(const OverlayRect& band, float clear, float dark, float alpha) {
    if (!band.visible() || alpha <= 0.0F) return;
    if (!scrim_) {
        const D2D1_GRADIENT_STOP stops[] = {
            {0.0F, rgba(0, 0, 0, 0.0F)}, {0.45F, rgba(0, 0, 0, 0.42F)}, {1.0F, rgba(0, 0, 0, 0.72F)}};
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> collection;
        if (SUCCEEDED(context_->CreateGradientStopCollection(stops, 3, &collection))) {
            context_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 1)),
                collection.Get(), &scrim_);
        }
    }
    if (!scrim_) return;
    scrim_->SetStartPoint(D2D1::Point2F(0.0F, clear));
    scrim_->SetEndPoint(D2D1::Point2F(0.0F, dark));
    scrim_->SetOpacity(alpha);
    context_->FillRectangle(toRect(band), scrim_.Get());
}

// The bar's paint. Every face is flat and square, set edge to edge on the
// shared ground: a tile for each key, a video's key on that video's ground,
// and the full colour -- bone, or the video's -- where something is on.
void Overlay::drawBar(const OverlayScene& scene) {
    const float alpha = std::clamp(scene.barAlpha, 0.0F, 1.0F);
    const auto& bar = scene.bar;
    if (alpha <= 0.0F || !bar.row.visible()) return;
    const float s = scene.scale;
    const float top = std::max(0.0F, std::min(bar.row.y - 8.0F * s,
        scene.seekBlock.block.visible() ? scene.seekBlock.block.y : bar.row.y));
    const bool fading = alpha < 1.0F;
    if (fading) pushBlock({bar.row.x, top, bar.row.width, bar.row.bottom() - top}, 0.0F, BlockCorners::All, alpha);
    drawBarKeys(scene);
    drawBarRail(scene);
    drawBarRailBlock(scene);
    if (fading) context_->PopLayer();
    drawBarVolume(scene, alpha);
}

void Overlay::pushBlock(const OverlayRect& bounds, float radius, BlockCorners corners, float alpha) {
    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> shape;
    if (radius > 0.0F && factory_) {
        // The lower corners are cut off by the bounds.
        OverlayRect whole = bounds;
        if (corners == BlockCorners::Upper) whole.height += radius;
        factory_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(toRect(whole), radius, radius), &shape);
    }
    context_->PushLayer(D2D1::LayerParameters1(toRect(bounds), shape.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                               D2D1::IdentityMatrix(), std::clamp(alpha, 0.0F, 1.0F)),
                        nullptr);
}

void Overlay::embyLogo(const OverlayRect& box, float alpha) {
    if (!box.visible()) return;
    const float d = std::min(box.width, box.height);
    const float cx = box.x + box.width * .5F, cy = box.y + box.height * .5F;
    const float side = d * .70F;
    context_->SetTransform(D2D1::Matrix3x2F::Rotation(45, D2D1::Point2F(cx, cy)));
    fillRound({cx - side/2, cy - side/2, side, side}, d*.065F, rgba(95,181,48,alpha));
    fillRound({cx - side/2, cy - side/2, side/2, side}, d*.065F, rgba(144,210,68,alpha));
    context_->SetTransform(D2D1::Matrix3x2F::Identity());
    deckIcon(DeckIcon::Play, box, d*.69F, rgba(255,255,255,alpha));
}

void Overlay::drawBarKeys(const OverlayScene& scene) {
    const auto& bar = scene.bar;
    const float s = scene.scale;
    const auto accent = paneColor(scene.targetPosition, 1);
    fillRound(bar.row, 0, rgba(23, 25, 30, 1));
    const auto divider = [&](const OverlayRect& a, const OverlayRect& b) {
        if (!a.visible() || !b.visible() || b.x - a.right() < 6*s) return;
        const float mid = std::round((a.right() + b.x) / 2);
        fillRound({mid, b.y + b.height/2 - 10*s, s, 20*s}, 0, rgba(57, 60, 67, 1));
    };
    const auto& master = bar[bar.volumeUpright ? BarItem::Audio : BarItem::Volume];
    const bool timeFirst = scene.multiple && scene.syncLinked && bar[BarItem::Time].x < bar[BarItem::Target].x;
    divider(master, bar[!scene.multiple || timeFirst ? BarItem::Time : BarItem::Target]);
    if (timeFirst) divider(bar[BarItem::Time], bar[BarItem::Target]);
    divider(bar[scene.multiple ? BarItem::Sync : BarItem::More],
            bar[bar[BarItem::Layout].visible() ? BarItem::Layout : BarItem::Emby]);
    for (std::size_t i = 0; i < kBarItemCount; ++i) {
        const auto item = static_cast<BarItem>(i);
        const auto& key = bar[item];
        if (!key.visible() || item == BarItem::Seek || (item == BarItem::Volume && bar.volumeUpright)) continue;
        const bool hot = scene.hotBarItem == static_cast<int>(i), down = scene.pressedBarItem == static_cast<int>(i);
        const bool on = (item == BarItem::Library && scene.libraryOpen) || (item == BarItem::Sets && scene.setsOpen)
                     || (item == BarItem::Sync && scene.controlsOpen) || (item == BarItem::Solo && scene.soloPosition >= 0);
        const float cy = key.y + key.height / 2;
        if (hot || down || on || item == BarItem::Sync) {
            fillRound({key.x + s, cy - 15*s, key.width - 2*s, 30*s}, 4*s, tint(down ? .24F : hot ? .18F : .11F));
        }
        if (on && item == BarItem::Sync) fillRound({key.x + 8*s, cy + 13*s, key.width - 16*s, 2*s}, s, accent);
        const bool words = key.width >= 68*s;
        const OverlayRect iconBox{key.x, key.y, words ? 32*s : key.width, key.height};
        const auto icon = [&](DeckIcon symbol, const std::wstring& label = L"", bool lit = false) {
            const auto color = lit ? accent : (item == BarItem::Subtitles && !scene.subtitlesOn) ? kTextDim
                : symbol == DeckIcon::Muted ? kTextMuted : kText;
            deckIcon(symbol, iconBox, (item == BarItem::Play ? 22 : 19)*s, color);
            if (words && !label.empty()) {
                const OverlayRect room{key.x + 31*s, key.y, key.width - 35*s, key.height};
                // A track's name can be any length; the keys' own words fit.
                const bool name = item == BarItem::Track || item == BarItem::Subtitles;
                text(name ? textCut(label, OverlayTextStyle::Body, room.width, s, false) : label,
                     OverlayTextStyle::Body, room, color, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            }
        };
        switch (item) {
        case BarItem::Play: icon(scene.playing ? DeckIcon::Pause : DeckIcon::Play,
            scene.playing ? (scene.multiple ? L"Pause all" : L"Pause") : (scene.multiple ? L"Play all" : L"Play")); break;
        case BarItem::Previous: icon(DeckIcon::Previous); break;
        case BarItem::Next: icon(DeckIcon::Next); break;
        case BarItem::Stop: icon(DeckIcon::Stop); break;
        case BarItem::Solo: icon(on ? DeckIcon::Arrange : DeckIcon::Solo, on ? L"Show all" : L"Solo"); break;
        case BarItem::Sync: icon(DeckIcon::Timing, L"Controls"); break;
        case BarItem::Mode: icon(scene.syncLinked ? DeckIcon::Link : DeckIcon::Unlink, scene.syncLinked ? L"Linked" : L"Independent"); break;
        case BarItem::Layout: icon(DeckIcon::Arrange); break;
        case BarItem::Sets: icon(DeckIcon::Sets, L"", on); break;
        case BarItem::Library: icon(DeckIcon::Library, L"", on); break;
        case BarItem::Emby:
            embyLogo({iconBox.x + iconBox.width/2 - 10*s, cy - 10*s, 20*s, 20*s}, 1);
            if (words) text(L"Emby", OverlayTextStyle::BodyBold, {key.x + 32*s, key.y, key.width - 34*s, key.height},
                            kText, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            break;
        case BarItem::Fullscreen: icon(scene.fullscreen ? DeckIcon::Windowed : DeckIcon::Fullscreen); break;
        case BarItem::Target: {
            const OverlayRect tag{key.x + 3*s, cy - 9*s, 27*s, 18*s};
            videoTag(tag, scene.targetPosition, 1);
            deckIcon(DeckIcon::Down, {tag.right(), key.y, 18*s, key.height}, 13*s, kTextDim);
            break;
        }
        case BarItem::Time: {
            float x = key.x + 3*s;
            if (scene.multiple && scene.syncLinked && !timeFirst && key.width >= 80*s) {
                deckIcon(DeckIcon::Link, {x, key.y, 16*s, key.height}, 15*s, kTextDim);
                x += 19*s;
            }
            const auto split = scene.timeText.find(L" / ");
            auto current = scene.timeText.substr(0, split);
            const auto length = split == std::wstring::npos ? std::wstring{} : scene.timeText.substr(split + 1);
            const float room = key.right() - x - 2*s;
            float width = measureText(current, OverlayTextStyle::DeckTime, s) + 5*s;
            const bool both = !length.empty() && width + measureText(length, OverlayTextStyle::DeckNote, s) <= room;
            if (!both && length.find(L"\x2212") != std::wstring::npos) current = length.substr(2);
            text(current, OverlayTextStyle::DeckTime, {x, key.y, both ? width : room, key.height},
                 kText, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            if (both) text(length, OverlayTextStyle::DeckNote, {x + width, key.y, room - width, key.height},
                           kTextDim, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            break;
        }
        case BarItem::Audio: icon(scene.muted ? DeckIcon::Muted : DeckIcon::Sound); break;
        case BarItem::Volume: {
            const float used = key.width * scene.volume01;
            const auto color = scene.muted ? kTextMuted : kText;
            fillRound({key.x,cy-1.5F*s,key.width,3*s},1.5F*s,tint(.23F));
            fillRound({key.x,cy-1.5F*s,used,3*s},1.5F*s,color);
            fillRound({key.x+used-4*s,cy-4*s,8*s,8*s},4*s,color);
            break;
        }
        case BarItem::Subtitles: icon(DeckIcon::Subtitles, scene.subtitleName, scene.subtitlesOn); break;
        case BarItem::View: icon(DeckIcon::Sizing, scene.view); break;
        case BarItem::Track: icon(DeckIcon::Headphones, scene.track); break;
        case BarItem::Rate: text(scene.speed, OverlayTextStyle::Body, key, kText, DWRITE_TEXT_ALIGNMENT_CENTER, true); break;
        case BarItem::More: icon(DeckIcon::More); break;
        default: break;
        }
    }
}

// One rail for every video on it, a lane each in its colour, one over the
// other: played up to the handle, brighter where a loop repeats, and only as
// far as that video lasts.
void Overlay::drawBarRail(const OverlayScene& scene) {
    const OverlayRect& rail = scene.bar[BarItem::Seek];
    if (!rail.visible()) return;
    const float s = scene.scale;
    const auto px = [s](float value) { return std::max(1.0F, std::round(value * s)); };
    const auto at = [&](float share) { return std::round(railPointX(rail, 0.0F, share)); };
    const float playhead = at(scene.seekable ? scene.seek01 : 0.0F);

    std::array<int, kMaxPanes> places{};
    std::size_t lanes = 0;
    for (std::size_t position = 0; position < kMaxPanes; ++position) {
        if (scene.barVideos[position].lane) places[lanes++] = static_cast<int>(position);
    }
    // No video said to have one: the rail is whoever's it is, whole.
    const bool nobody = lanes == 0;
    if (nobody) places[lanes++] = scene.seekPosition;
    const float step = std::min(3.25F * s, rail.height / static_cast<float>(lanes));
    const float height = lanes == 1 ? 4*s : std::min(step, px(2));
    for (std::size_t lane = 0; lane < lanes; ++lane) {
        const float top = std::round((rail.height - height) / 2 +
            (static_cast<float>(lane) - (static_cast<float>(lanes) - 1)/2) * step);
        const int place = places[lane];
        const ColorFamily family = colorFamily(place);
        const float end = nobody || place < 0 ? -1.0F : scene.seekEnds[static_cast<std::size_t>(place)];
        const bool early = end >= 0.0F && end < 1.0F;
        const OverlayRect box{rail.x, rail.y + top, (early ? at(end) : rail.right()) - rail.x, height};
        if (!box.visible()) continue;
        if (early) {
            // Its end rounded, so that it reads as the video's and not as
            // the rail's.
            Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> shape;
            const float radius = height * 0.5F;
            const OverlayRect whole{box.x - height, box.y, box.width + height, height};
            if (factory_) {
                factory_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(toRect(whole), radius, radius), &shape);
            }
            context_->PushLayer(D2D1::LayerParameters1(toRect(box), shape.Get()), nullptr);
        }
        const auto part = [&](float from, float to, D2D1_COLOR_F color) {
            from = std::max(from, box.x);
            to = std::min(to, box.right());
            if (to > from) fillRound({from, box.y, to - from, box.height}, 0.0F, color);
        };
        const float strength = scene.seekable ? 1.0F : 0.45F;
        part(box.x, box.right(), lanes == 1 ? rgba(64, 67, 75, strength) : toColor(family.full, .26F * strength));
        if (scene.seekable) {
            if (scene.seekLoop.shown) part(at(scene.seekLoop.a01), at(scene.seekLoop.b01), toColor(family.asleep));
            part(box.x, playhead, toColor(family.full));
        }
        if (early) context_->PopLayer();
    }
    if (!scene.seekable) return;

    const float seam = px(2.0F);
    for (const float mark : scene.seekMarks) {
        if (mark > 0.0F && mark < 1.0F) fillRound({at(mark), rail.y, seam, rail.height}, 0.0F, kSeam);
    }
    railTabs(rail, scene.seekLoop, scene.seekLoopHot, s);
    const bool seeking = scene.seekDragging && scene.seekLoopHot < 0;
    if (scene.seekHot && !seeking && scene.seekLoopHot < 0 && scene.seekHoverX >= 0.0F) {
        railPointer(rail, scene.seekHoverX, s);
    }
    if (lanes == 1) {
        const float radius = std::min((scene.seekHot || seeking ? 6.0F : 5.0F) * s, rail.width / 2);
        const float center = std::clamp(playhead, rail.x + radius, rail.right() - radius);
        fillRound({center-radius, rail.y + rail.height/2-radius, radius*2, radius*2},
                  radius, paneColor(places[0], 1.0F));
    } else {
        const float half = std::min(1.5F*s, rail.width/2);
        const float center = std::clamp(playhead, rail.x + half, rail.right() - half);
        fillRound({center - half, rail.y + s, 2*half, rail.height - 2*s}, s, kText);
    }
}

void Overlay::railTabs(const OverlayRect& rail, const RailLoop& loop, int hot, float scale) {
    const float seam = std::max(1.0F, std::round(2.0F * scale));
    const auto tabs = railLoopTabs(rail, loop, scale);
    const int onTop = railLoopTabOnTop(rail, tabs);
    for (const int point : {1 - onTop, onTop}) {
        const OverlayRect& tab = tabs[static_cast<std::size_t>(point)];
        if (!tab.visible()) continue;
        const bool lit = hot == point;
        fillRound(tab, 0.0F, toColor(lit ? kShared.full : kShared.deep));
        // Its edge is the point itself.
        const float x = std::round(railPointX(rail, 0.0F, point == 0 ? loop.a01 : loop.b01)) - (point == 0 ? seam : 0.0F);
        const float edge = std::clamp(x, tab.x, tab.right() - seam);
        fillRound({edge, tab.y, seam, tab.height}, 0.0F, toColor(kShared.full));
        const bool edgeLeft = edge < tab.x + tab.width * 0.5F;
        deckText(point == 0 ? L"A" : L"B", OverlayTextStyle::DeckTab,
                 {tab.x + (edgeLeft ? seam : 0.0F), tab.y, tab.width - seam, tab.height},
                 toColor(lit ? kShared.ink : kShared.full), scale);
    }
}

void Overlay::railPointer(const OverlayRect& rail, float x, float scale) {
    const float seam = std::max(1.0F, std::round(2.0F * scale));
    const float gap = std::max(1.0F, std::round(scale));
    x = std::clamp(std::round(x - seam * 0.5F), rail.x, rail.right() - seam);
    fillRound({x - gap, rail.y, seam + 2.0F * gap, rail.height}, 0.0F, kSeam);
    fillRound({x, rail.y, seam, rail.height}, 0.0F, toColor(kShared.full));
}

// The time under the pointer and, over it, the picture of each video there,
// as one block standing on the bar.
void Overlay::drawBarRailBlock(const OverlayScene& scene) {
    const BarRailBlock& placed = scene.seekBlock;
    railBlock(placed.block, placed.words, scene.seekPreviews.data(), scene.seekPreviews.size(), scene.seekHoverText,
              scene.seekPosition, false, 1.0F, scene.scale);
}

void Overlay::railBlock(const OverlayRect& block, const OverlayRect& words, const OverlaySeekPreview* previews,
                        std::size_t count, const std::wstring& says, int video, bool free, float alpha, float scale) {
    if (!block.visible() || says.empty() || alpha <= 0.0F) return;
    const float s = scale;
    const ColorFamily family = colorFamily(video);
    pushBlock(block, kBlockCorner * s, free ? BlockCorners::All : BlockCorners::Upper, alpha);
    fillRound(block, 0.0F, toColor(family.deep));
    int shown = 0;
    for (std::size_t index = 0; index < count; ++index) shown += previews[index].rect.visible() ? 1 : 0;
    for (std::size_t index = 0; index < count; ++index) {
        const OverlaySeekPreview& preview = previews[index];
        const OverlayRect& box = preview.rect;
        if (!box.visible()) continue;
        fillRound(box, 0.0F, toColor(colorFamily(preview.position).raised));
        if (ID2D1Bitmap* bitmap = seekPreviewBitmap(preview)) {
            context_->DrawBitmap(bitmap, toRect(box), 1.0F, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        // Whose it is, where there are several.
        const float line = std::max(1.0F, std::round(4.0F * s));
        if (shown > 1) fillRound({box.x, box.bottom() - line, box.width, line}, 0.0F, paneColor(preview.position));
    }
    const auto [time, note] = railWords(says);
    const float timeWidth = measureText(time, OverlayTextStyle::DeckWord, s);
    const float noteWidth = measureText(note, OverlayTextStyle::DeckNote, s);
    const float padding = BarRailBlockMetrics{}.padding * s;
    const float left = std::max(words.x + padding, words.x + (words.width - timeWidth - noteWidth) * 0.5F);
    const float line = deckBaseline(OverlayTextStyle::DeckWord, words, s);
    deckText(time, OverlayTextStyle::DeckWord, {left, words.y, timeWidth + 1.0F, words.height}, toColor(family.full), s,
             DWRITE_TEXT_ALIGNMENT_LEADING, line);
    deckText(note, OverlayTextStyle::DeckNote, {left + timeWidth, words.y, noteWidth + 1.0F, words.height},
             toColor(family.pale), s, DWRITE_TEXT_ALIGNMENT_LEADING, line);
    context_->PopLayer();
}

void Overlay::drawBarVolume(const OverlayScene& scene, float alpha) {
    if (!scene.bar.volumeUpright) return;
    standingVolume(scene.bar[BarItem::Volume], scene.volume01, toColor(kShared.deep), toColor(kDeckTile),
                   toColor(scene.muted ? kShared.unplayed : kShared.asleep),
                   toColor(scene.muted ? kShared.quiet : kShared.full), -1, alpha, scene.scale);
}

void Overlay::standingVolume(const OverlayRect& box, float level01, D2D1_COLOR_F around, D2D1_COLOR_F track,
                             D2D1_COLOR_F fill, D2D1_COLOR_F edge, int video, float alpha, float scale) {
    if (!box.visible() || alpha <= 0.0F) return;
    const float s = scale;
    const auto px = [s](float value) { return std::max(1.0F, std::round(value * s)); };
    const float seam = px(BarMetrics{}.seam);
    // Its ground a seam wider, to stand clear of the picture and the rail.
    const OverlayRect whole{box.x - seam, box.y - seam, box.width + 2.0F * seam, box.height + seam};
    pushBlock(whole, kBlockCorner * s, BlockCorners::Upper, alpha);
    fillRound(whole, 0.0F, around);
    context_->PopLayer();
    pushBlock(box, kBlockCorner * s, BlockCorners::Upper, alpha);
    fillRound(box, 0.0F, track);
    level01 = std::clamp(level01, 0.0F, 1.0F);
    const float level = std::round(box.height * level01);
    const float thick = px(5.0F);
    const OverlayRect filled{box.x, box.bottom() - level, box.width, level};
    fillRound(filled, 0.0F, fill);
    fillRound({box.x, std::min(filled.y, box.bottom() - thick), box.width, thick}, 0.0F, edge);
    if (video >= 0) {
        // Along its foot, dark on the fill and light on what is over it.
        const OverlayRect foot{box.x, box.bottom() - px(26.0F), box.width, px(22.0F)};
        const std::wstring number = std::to_wstring(static_cast<int>(std::lround(level01 * 100.0F)));
        const ColorFamily family = colorFamily(video);
        const bool covered = filled.y + thick <= foot.y;
        const OverlayRect over{foot.x, std::min(foot.y, filled.y - foot.height), foot.width, foot.height};
        deckText(number, OverlayTextStyle::DeckWord, covered ? foot : over, toColor(covered ? family.ink : family.pale),
                 s);
    }
    context_->PopLayer();
}

float Overlay::deckBaseline(OverlayTextStyle style, const OverlayRect& box, float scale) const {
    const auto index = static_cast<std::size_t>(style) - static_cast<std::size_t>(OverlayTextStyle::DeckTime);
    if (index >= kDeckFaces.size()) return box.bottom();
    return std::round(box.y + (box.height + deckCapitals_ * kDeckFaces[index].size * scale) * 0.5F);
}

void Overlay::deckText(const std::wstring& value, OverlayTextStyle style, const OverlayRect& box, D2D1_COLOR_F color,
                       float scale, DWRITE_TEXT_ALIGNMENT align, float baseline) {
    if (value.empty() || !box.visible()) return;
    IDWriteTextLayout* layout = textLayout(value, style, box.width, box.height, align, false, false, 0.0F);
    if (!layout) return;
    if (baseline < 0.0F) baseline = deckBaseline(style, box, scale);
    // The layout puts the line's box in the middle, which leaves capitals
    // and digits above it: moved to the baseline asked for.
    DWRITE_LINE_METRICS line{};
    UINT32 lines = 0;
    layout->GetLineMetrics(&line, 1, &lines);
    const float own = (box.height - line.height) * 0.5F + line.baseline;
    brush_->SetColor(color);
    context_->DrawTextLayout(D2D1::Point2F(box.x, baseline - own), layout, brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
}

ID2D1PathGeometry1* Overlay::deckIconGeometry(DeckIcon icon, std::size_t part) {
    const auto index = static_cast<std::size_t>(icon);
    if (index >= deckIcons_.size() || part >= deckIcons_[index].size() || !factory_) return nullptr;
    auto& kept = deckIcons_[index][part];
    if (kept) return kept.Get();
    const auto steps = parseIconPath(deckIconParts(icon)[part].path);
    Microsoft::WRL::ComPtr<ID2D1PathGeometry1> geometry;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (steps.empty() || FAILED(factory_->CreatePathGeometry(&geometry)) || FAILED(geometry->Open(&sink))) return nullptr;
    // A shape inside another is a hole in it.
    sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
    bool open = false;
    for (const IconPathStep& step : steps) {
        const auto point = D2D1::Point2F(step.x, step.y);
        switch (step.kind) {
        case IconPathStep::Kind::Move:
            if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->BeginFigure(point, D2D1_FIGURE_BEGIN_FILLED);
            open = true;
            break;
        case IconPathStep::Kind::Line:
            if (open) sink->AddLine(point);
            break;
        case IconPathStep::Kind::Curve:
            if (open) {
                sink->AddBezier({D2D1::Point2F(step.x1, step.y1), D2D1::Point2F(step.x2, step.y2), point});
            }
            break;
        case IconPathStep::Kind::Arc:
            if (open) {
                sink->AddArc(D2D1::ArcSegment(point, D2D1::SizeF(step.radius, step.radius), 0.0F,
                                              step.sweep ? D2D1_SWEEP_DIRECTION_CLOCKWISE
                                                         : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                              step.large ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            }
            break;
        case IconPathStep::Kind::Close:
            if (open) sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            open = false;
            break;
        }
    }
    if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) return nullptr;
    kept = std::move(geometry);
    return kept.Get();
}

void Overlay::deckIcon(DeckIcon icon, const OverlayRect& box, float size, D2D1_COLOR_F color) {
    if (!box.visible() || size <= 0.0F || color.a <= 0.0F) return;
    const auto parts = deckIconParts(icon);
    // On whole pixels, its edges as sharp as the keys'.
    const float x = std::round(box.x + (box.width - size) * 0.5F);
    const float y = std::round(box.y + (box.height - size) * 0.5F);
    brush_->SetColor(color);
    context_->SetTransform(D2D1::Matrix3x2F::Scale(size / kDeckIconGrid, size / kDeckIconGrid) *
                           D2D1::Matrix3x2F::Translation(x, y));
    for (std::size_t part = 0; part < parts.size(); ++part) {
        if (!parts[part].path) continue;
        ID2D1PathGeometry1* geometry = deckIconGeometry(icon, part);
        if (!geometry) continue;
        if (parts[part].stroke > 0.0F) context_->DrawGeometry(geometry, brush_.Get(), parts[part].stroke);
        else context_->FillGeometry(geometry, brush_.Get());
    }
    context_->SetTransform(D2D1::Matrix3x2F::Identity());
}

void Overlay::drawCaptionBand(const OverlayScene& scene) {
    if (scene.showEmptyHint) {
        const auto& head = scene.emptyHint.header;
        if (head.visible()) {
            fillRound(head, 0, rgba(28, 31, 37, 1));
            fillRound({0, head.bottom() - scene.scale, head.width, scene.scale}, 0, rgba(57, 60, 67, 1));
        }
        return;
    }
    const float alpha = std::clamp(scene.captionAlpha, 0.0F, 1.0F);
    const auto& band = scene.caption.band;
    fillRound({band.x, band.y, band.width, scene.caption.row.height}, 0, rgba(21, 23, 27, alpha));
}

void Overlay::drawCaption(const OverlayScene& scene) {
    const float alpha = std::clamp(scene.captionAlpha, 0.0F, 1.0F);
    if (alpha <= 0.0F || !scene.caption.row.visible()) return;
    const auto& caption = scene.caption;
    if (scene.panel.shownLayout().fullEmby && scene.anyLoaded) {
        const auto& layout = scene.panel.shownLayout();
        const float s = scene.scale;
        const float x = layout.close.right() + 106*s;
        const float end = layout.windowButtons.x - 10*s;
        if (end - x >= 190*s) {
            const auto& row = caption.row;
            videoTag({x, row.y + (row.height - 17*s)/2, 26*s, 17*s}, scene.targetPosition, alpha);
            text(scene.captionTitle, OverlayTextStyle::Small, {x + 34*s, row.y, end - x - 110*s, row.height},
                 withAlpha(kTextDim, alpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
            text(scene.timeText, OverlayTextStyle::Small, {end - 72*s, row.y, 72*s, row.height},
                 withAlpha(kText, alpha), DWRITE_TEXT_ALIGNMENT_TRAILING, true);
        }
    } else if (!scene.showEmptyHint && !scene.captionTitle.empty()) {
        auto box = caption.title;
        const float s = scene.scale;
        if (box.width > 240*s) {
            const auto accent = paneColor(scene.targetPosition, alpha);
            for (int q = 0; q < 4; ++q) {
                fillRound({box.x + (q%2)*8*s, box.y + box.height/2 + ((q/2)*8-7)*s, 6*s, 6*s}, s,
                          q == 0 ? accent : rgba(228, 230, 236, alpha));
            }
            text(L"QuadDeck", OverlayTextStyle::BodyBold, {box.x + 22*s,box.y,82*s,box.height},
                 withAlpha(kText,alpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
            fillRound({box.x + 99*s, box.y + box.height/2 - 8*s, s, 16*s}, 0, rgba(57, 60, 67, alpha));
            box.x += 113*s;
            box.width -= 113*s;
        }
        if (scene.multiple && box.width > 48*s) {
            videoTag({box.x, box.y + box.height/2 - 9*s, 26*s, 18*s}, scene.targetPosition, alpha);
            box.x += 34*s;
            box.width -= 34*s;
        }
        text(scene.captionTitle, OverlayTextStyle::Small, box, withAlpha(kText, alpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
    }
    struct Button { CaptionItem item; wchar_t code; const wchar_t* fallback; };
    // Fullscreen shows Restore: the middle button leaves it.
    const bool restore = scene.maximized || scene.fullscreen;
    const std::array<Button, kCaptionItemCount> buttons{{
        {CaptionItem::Minimize, kGlyphChromeMinimize, L"_"},
        {CaptionItem::Maximize, restore ? kGlyphChromeRestore : kGlyphChromeMaximize,
         restore ? L"[]" : L"[ ]"},
        {CaptionItem::Close, kGlyphChromeClose, L"X"},
    }};
    for (const auto& button : buttons) {
        const auto& box = caption[button.item];
        if (!box.visible()) continue;
        const int index = static_cast<int>(button.item);
        // Square, edge to edge, and Close turns red: the buttons every
        // Windows title bar has, and the settings window's.
        captionButton(box, button.code, button.fallback, button.item == CaptionItem::Close,
                      scene.hotCaptionItem == index, scene.pressedCaptionItem == index, alpha);
    }
}

void Overlay::drawNotice(const OverlayScene& scene) {
    const float alpha = std::clamp(scene.noticeAlpha, 0.0F, 1.0F);
    if (alpha <= 0.0F || scene.notice.empty()) return;
    const float s = scene.scale;
    const float height = 36.0F * s;
    // A level after the text, as a short rail: the volume a key or the
    // wheel has just set, against how far it can go.
    const bool level = scene.noticeLevel >= 0.0F;
    const float levelWidth = level ? 72.0F * s : 0.0F;
    const float gap = level ? 12.0F * s : 0.0F;
    const float textWidth = measureText(scene.notice, OverlayTextStyle::BodyBold, s);
    const float width = std::min(scene.width - 32.0F * s, textWidth + gap + levelWidth + 32.0F * s);
    if (width <= 0.0F) return;
    // Below the caption while it is up, so the two never overlap.
    const float top = std::max(20.0F * s, scene.caption.row.bottom() * scene.captionAlpha + 8.0F * s);
    const OverlayRect box{(scene.width - width) * 0.5F, top, width, height};
    fillRound(box, height * 0.5F, withAlpha(kPillFill, alpha));
    strokeRound(box, height * 0.5F, withAlpha(kPillEdge, alpha), std::max(1.0F, s));
    if (!level) {
        text(scene.notice, OverlayTextStyle::BodyBold, box, withAlpha(kText, alpha),
             DWRITE_TEXT_ALIGNMENT_CENTER, true);
        return;
    }
    const float inner = std::max(0.0F, width - 32.0F * s);
    const float shownText = std::max(0.0F, std::min(textWidth, inner - gap - levelWidth));
    const float left = box.x + 16.0F * s;
    text(scene.notice, OverlayTextStyle::BodyBold, {left, box.y, shownText, height}, withAlpha(kText, alpha),
         DWRITE_TEXT_ALIGNMENT_LEADING, true);
    rail({left + shownText + gap, box.y, std::max(0.0F, box.right() - 16.0F * s - (left + shownText + gap)),
          height}, 0.0F, 4.0F * s, std::clamp(scene.noticeLevel, 0.0F, 1.0F), 0.0F, false, 0.0F, alpha);
}

void Overlay::drawTooltip(const OverlayScene& scene) {
    if (scene.tooltip.empty() || !scene.tooltipAnchor.visible()) return;
    const float s = scene.scale;
    const float width = measureText(scene.tooltip, OverlayTextStyle::Small, s) + 16.0F * s;
    const OverlayRect box = tooltipBox(scene.tooltipAnchor, width, scene.width, s);
    fillRound(box, 6.0F * s, toColor(kShared.raised, 0.97F));
    strokeRound(box, 6.0F * s, kPillEdge, std::max(1.0F, s));
    text(scene.tooltip, OverlayTextStyle::Small, box, kText);
}

// Raised cards a shade lighter than the sheet, softly shadowed: options
// with the chosen one ticked in the accent, or in the colour of the video
// the menu is about, switches, segments cut from a track, a submenu's
// chevron, keys in dim caps at the lines' ends. A submenu's card lies over
// the edge of the one it opened from, whose line stays lit.
void Overlay::drawPanelMenu(const OverlayScene& scene) {
    const auto& menu = scene.panelMenu;
    if (menu.items.empty()) return;
    if (menu.placement == PanelMenuPlacement::EmbyDestination) {
        drawEmbyDestination(scene);
        return;
    }
    const ToneScope worn(menu.surface);
    drawPanelMenuCard(menu.items, menu.layout, menu.highlighted, menu.pressed,
                      menu.submenus.empty() ? -1 : menu.submenus.front().from, menu.alpha, menu.offset, scene.scale,
                      menu.position, true, menu.layout.quick);
    const std::vector<PanelMenuItem>* items = &menu.items;
    for (std::size_t depth = 0; depth < menu.submenus.size(); ++depth) {
        const auto& submenu = menu.submenus[depth];
        if (submenu.from < 0 || static_cast<std::size_t>(submenu.from) >= items->size()) break;
        items = &(*items)[static_cast<std::size_t>(submenu.from)].children;
        drawPanelMenuCard(*items, submenu.layout, submenu.highlighted, submenu.pressed,
                          depth + 1 < menu.submenus.size() ? menu.submenus[depth + 1].from : -1, submenu.alpha,
                          0.0F, scene.scale, menu.position, true, menu.layout.quick);
    }
}

void Overlay::drawEmbyDestination(const OverlayScene& scene) {
    const auto& menu = scene.panelMenu;
    const auto& layout = menu.layout;
    const auto& boxes = layout.items;
    const float alpha = menu.alpha;
    if (alpha <= 0 || !layout.card.visible() || boxes.size() != 4 || menu.items.size() != 4) return;
    const float s = scene.scale;
    fillRound({0, 0, scene.width, scene.height}, 0, rgba(0, 0, 0, .62F * alpha));
    raisedCard(layout.card, alpha, s);
    context_->PushAxisAlignedClip(toRect(layout.view), D2D1_ANTIALIAS_MODE_ALIASED);
    const auto ink = withAlpha(kText, alpha);
    const auto dim = withAlpha(kTextDim, alpha);
    const auto& media = boxes[0];
    const auto& close = boxes[3];
    const auto& heading = menu.items[0];
    embyLogo({media.x, close.y, 21*s, close.height}, alpha);
    text(L"Play from Emby", OverlayTextStyle::BodyBold,
         {media.x + 30*s, close.y, std::max(0.0F, close.x - media.x - 32*s), close.height},
         ink, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    if (menu.highlighted == 3) fillRound(close, 4*s, withAlpha(toColor(tone->family.mid), alpha));
    deckIcon(DeckIcon::Close, close, 14*s, menu.highlighted == 3 ? ink : dim);
    const auto lines = [&](const PanelMenuItem& item, const OverlayRect& box, float inset, float end) {
        const float w = std::max(0.0F, box.width - inset - end);
        const float cy = box.y + box.height / 2;
        text(item.label, OverlayTextStyle::BodyBold, {box.x + inset, cy - (item.shortcut.empty() ? 11 : 22)*s, w, 22*s},
             ink, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        text(item.shortcut, OverlayTextStyle::Small, {box.x + inset, cy, w, 21*s},
             dim, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    };
    const bool art = media.width >= 220*s && !menu.embyCover.empty() && scene.panel.thumbnails &&
        bitmapFor(menu.embyCover, *scene.panel.thumbnails);
    if (art) coverPicture(menu.embyCover, {media.x, media.y, 80*s, media.height}, .5F, alpha, scene.panel.thumbnails);
    lines(heading, media, art ? 92*s : 0, 0);
    for (int i = 1; i <= 2; ++i) {
        const auto& box = boxes[static_cast<std::size_t>(i)];
        const auto face = menu.pressed == i ? rgba(64, 70, 80, alpha)
                        : menu.highlighted == i ? rgba(53, 59, 69, alpha) : rgba(43, 48, 56, alpha);
        fillRound(box, 5*s, face);
        const OverlayRect sign{box.x + 12*s, box.y + (box.height - 18*s)/2, 26*s, 18*s};
        if (i == 1) videoTag(sign, heading.headingVideo, alpha);
        else if (menu.items[2].headingVideo >= 0) videoTag(sign, menu.items[2].headingVideo, alpha);
        else deckIcon(DeckIcon::Plus, sign, 15*s, dim);
        lines(menu.items[static_cast<std::size_t>(i)], box, 49*s, 29*s);
        glyph(kGlyphChevronRight, L"\x203A", {box.right() - 26*s, box.y, 20*s, box.height}, dim);
    }
    if (layout.maxScroll > 0) {
        const float height = layout.view.height * layout.view.height / (layout.view.height + layout.maxScroll);
        const float y = layout.view.y + (layout.view.height - height) * layout.scroll / layout.maxScroll;
        scrollThumb(layout.view.right() - 2*s, y, height, false, alpha, s);
    }
    context_->PopAxisAlignedClip();
}

void Overlay::drawPanelMenuCard(const std::vector<PanelMenuItem>& items, const PanelMenuLayout& layout,
                                int highlighted, int pressed, int opened, float cardAlpha, float offset, float s,
                                int video, bool raised, bool popup) {
    const float alpha = std::clamp(cardAlpha, 0.0F, 1.0F);
    if (alpha <= 0.0F || items.empty() || !layout.card.visible()) return;
    const float hairline = std::max(1.0F, s);
    const auto placed = [&](OverlayRect box) {
        box.y += offset;
        return box;
    };
    const OverlayRect card = placed(layout.card);
    if (raised) {
        if (layout.commands) {
            if (popup) cardShadow(card, 6*s, alpha, s);
            else fillRound({card.x - 3*s, card.y - 2*s, card.width + 6*s, card.height + 6*s}, 8*s, rgba(6,7,10,.26F*alpha));
            fillRound(card, 6*s, rgba(34,37,44,alpha));
            strokeRound(card, 6*s, rgba(75,81,92,alpha), s);
        } else raisedCard(card, alpha, s);
    }
    // Cut to a short window, its lines scroll inside the card, a thin thumb
    // at its right edge saying how far.
    const OverlayRect view = placed(layout.view);
    if (!view.visible()) return;
    context_->PushAxisAlignedClip(toRect(view), D2D1_ANTIALIAS_MODE_ALIASED);
    if (layout.maxScroll > 0.0F) {
        const float thumbHeight = std::max(24.0F * s, view.height * view.height / (view.height + layout.maxScroll));
        const float thumbY = view.y + (view.height - thumbHeight) * (layout.scroll / layout.maxScroll);
        scrollThumb(card.right() - 2.0F * s, thumbY, thumbHeight, false, alpha, s);
    }
    for (const auto& track : layout.tracks) segmentTrack(placed(track), alpha, s);
    const D2D1_COLOR_F tick = paneColor(video);
    const PanelMenuMetrics metrics{};
    for (std::size_t i = 0; i < items.size() && i < layout.items.size(); ++i) {
        const auto& item = items[i];
        const OverlayRect box = placed(layout.items[i]);
        if (!box.visible()) continue;
        const float strength = item.enabled ? 1.0F : kDisabledAlpha;
        const float itemAlpha = alpha * strength;
        // A submenu's line stays lit while its card is open, unless the
        // pointer lights another line of this card: one line lit at a time.
        const bool lit = item.enabled && (highlighted == static_cast<int>(i) ||
                                          (highlighted < 0 && opened == static_cast<int>(i)));
        const bool down = lit && pressed == static_cast<int>(i);
        switch (item.kind) {
        case PanelMenuItemKind::Heading: {
            // In a quick menu level with the words of the lines under it.
            float x = box.x + (layout.quick ? layout.optionLabelInset : 8.0F * s);
            if (item.headingVideo >= 0) {
                videoTag({x, box.y + box.height * 0.5F - 9.0F * s, 26.0F * s, 18.0F * s}, item.headingVideo, alpha);
                x += 34.0F * s;
            }
            const bool compactTitle = layout.quick && item.headingVideo < 0;
            text(item.label, compactTitle ? OverlayTextStyle::Small : OverlayTextStyle::BodyBold,
                 {x, box.y, std::max(0.0F, box.right() - x - 8.0F * s), box.height},
                 withAlpha(compactTitle ? kTextDim : tone->text, alpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
            break;
        }
        case PanelMenuItemKind::Separator:
            fillRound({box.x + 6.0F * s, std::round(box.y + box.height * 0.5F), box.width - 12.0F * s, hairline},
                      0.0F, withAlpha(tone->rule, alpha));
            break;
        case PanelMenuItemKind::Segment: {
            if (layout.quick) {
                const float side = std::min(26*s, box.height);
                const OverlayRect face{box.x, box.y + (box.height - side)/2, box.width, side};
                if (item.label == L"+" || item.label == L"\x2212") {
                    fillRound(face, 4*s, rgba(59, 65, 74, itemAlpha));
                    popupFace(face, false, lit, down, alpha, s);
                    deckIcon(item.label == L"+" ? DeckIcon::Plus : DeckIcon::Minus, box, 14*s,
                             withAlpha(kText, itemAlpha));
                } else if (item.command == 0) {
                    // What the row is for: no key of it.
                    text(item.label, OverlayTextStyle::Body, {box.x + layout.optionLabelInset, box.y,
                         std::max(0.0F, box.width - layout.optionLabelInset), box.height},
                         withAlpha(tone->text, alpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
                } else {
                    // Greyed, its value is the one it resets to: still read.
                    popupFace(face, false, lit, down, alpha, s);
                    text(item.label, OverlayTextStyle::Small, box, withAlpha(item.enabled ? kText : kTextDim, alpha),
                         DWRITE_TEXT_ALIGNMENT_CENTER, true);
                }
                break;
            }
            if (item.checked) chosenFace(box, lit, itemAlpha, s, video, down);
            else litFace(box, lit, down, itemAlpha, s);
            text(item.label, OverlayTextStyle::Body, box,
                 item.checked ? fullFaceInk(video, alpha, strength) : withAlpha(tone->text, itemAlpha),
                 DWRITE_TEXT_ALIGNMENT_CENTER, true);
            break;
        }
        case PanelMenuItemKind::Option:
        case PanelMenuItemKind::Check:
        case PanelMenuItemKind::Submenu: {
            const bool option = item.kind == PanelMenuItemKind::Option;
            // A little apart from the next line's; the pointer finds no gap.
            if (popup) popupFace({box.x, box.y + s, box.width, box.height - 2*s}, layout.quick && item.checked,
                                 lit, down, alpha, s);
            else litFace(box, lit, down, alpha, s);
            float labelX = box.x + (item.kind == PanelMenuItemKind::Check ? layout.checkLabelInset
                                                                          : layout.optionLabelInset);
            float labelRight = box.right() - (layout.quick && option ? layout.quickTrailing : 12.0F * s);
            if (layout.quick && option && item.headingVideo >= 0) {
                videoTag({box.x + 8*s, box.y + box.height/2 - 9*s, 26*s, 18*s}, item.headingVideo, itemAlpha);
                labelX = box.x + 44*s;
            }
            if (layout.quick && (item.checked || item.skipOffer)) {
                deckIcon(item.skipOffer ? DeckIcon::Next : DeckIcon::Check,
                         {box.right() - 28*s, box.y, 24*s, box.height}, 16*s,
                         item.skipOffer ? withAlpha(kTextDim,itemAlpha) :
                            paneColor(item.headingVideo >= 0 ? item.headingVideo : video, itemAlpha));
            } else if ((option || (layout.commands && item.kind == PanelMenuItemKind::Check)) && item.checked) {
                deckIcon(DeckIcon::Check, {box.x, box.y, layout.optionLabelInset, box.height}, 16*s, withAlpha(tick, itemAlpha));
            }
            if (item.kind == PanelMenuItemKind::Check && !layout.commands) {
                const OverlayRect knob{box.right() - (metrics.inset + metrics.switchWidth) * s,
                                       box.y + (box.height - metrics.switchHeight * s) * 0.5F,
                                       metrics.switchWidth * s, metrics.switchHeight * s};
                toggleSwitch(knob, item.checked, lit, alpha, s, video, strength);
                labelRight = knob.x - 8.0F * s;
            }
            if (item.kind == PanelMenuItemKind::Submenu) {
                const OverlayRect chevron{box.right() - 28.0F * s, box.y, 20.0F * s, box.height};
                const D2D1_COLOR_F color = withAlpha(lit ? tone->text : tone->muted, itemAlpha);
                if (formats_.captionIcon) {
                    text(std::wstring(1, kGlyphChevronRight), OverlayTextStyle::CaptionIcon, chevron, color);
                } else {
                    text(L"\x203A", OverlayTextStyle::Small, chevron, color, DWRITE_TEXT_ALIGNMENT_CENTER, true);
                }
                labelRight = chevron.x - 4.0F * s;
            }
            if ((layout.commands || item.kind == PanelMenuItemKind::Submenu) && !item.shortcut.empty()) {
                const float width = std::min(std::max(0.0F, (labelRight-labelX)*.56F),
                    measureText(item.shortcut, OverlayTextStyle::Small, s) + 4.0F * s);
                text(popup ? textCut(item.shortcut, OverlayTextStyle::Small, width, s, false) : item.shortcut,
                     OverlayTextStyle::Small, {labelRight - width, box.y, width, box.height},
                     withAlpha(tone->dim, itemAlpha), DWRITE_TEXT_ALIGNMENT_TRAILING, true);
                labelRight -= width + 8.0F * s;
            } else if (!item.shortcut.empty()) {
                // Its key ends the line, or stands before its switch; a
                // one-character key in a square cap, not a sliver.
                const float keyWidth = std::max(20.0F * s, measureText(item.shortcut, OverlayTextStyle::Small, s) +
                                                               12.0F * s);
                const float keyRight = item.kind == PanelMenuItemKind::Check ? labelRight : box.right() - 6.0F * s;
                const OverlayRect key{keyRight - keyWidth, box.y + (box.height - 20.0F * s) * 0.5F, keyWidth, 20.0F * s};
                keyCap(key, item.shortcut, itemAlpha, s, lit);
                labelRight = key.x - 8.0F * s;
            }
            const float room = std::max(0.0F, labelRight - labelX);
            text(popup ? textCut(item.label, panelMenuLabelStyle(item), room, s, true) : item.label,
                 panelMenuLabelStyle(item), {labelX, box.y, room, box.height},
                 withAlpha(option && item.checked && !layout.commands ? tick : tone->text, itemAlpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
            break;
        }
        }
    }
    context_->PopAxisAlignedClip();
}

void Overlay::cardShadow(const OverlayRect& card, float radius, float alpha, float s) {
    for (int ring = 3; ring >= 1; --ring) {
        const float spread = static_cast<float>(ring) * 3.0F * s;
        fillRound({card.x - spread, card.y - spread + 5.0F * s, card.width + 2.0F * spread,
                   card.height + 2.0F * spread}, radius + spread, rgba(0, 0, 0, 0.09F * alpha));
    }
}

void Overlay::raisedCard(const OverlayRect& card, float alpha, float s) {
    const float radius = 10.0F * s;
    cardShadow(card, radius, alpha, s);
    fillRound(card, radius, withAlpha(tone->card, alpha));
    strokeRound(card, radius, withAlpha(tone->edge, alpha), std::max(1.0F, s));
}

// The sync panel on a menu's card: the mode's segments as a drop-down's,
// each video's tag in its colour, its offset lit in it while it has one,
// its steps as small keys, its repeat as its strip's; the reset with its key
// in a cap.
void Overlay::drawSyncPanel(const OverlayScene& scene) {
    const auto& panel = scene.syncPanel;
    const auto& layout = panel.layout;
    const float alpha = std::clamp(panel.alpha, 0.0F, 1.0F);
    if (!layout.rowCount || !layout.card.visible() || alpha <= 0) return;
    const float s = scene.scale;
    const auto ink = withAlpha(kText, alpha);
    const auto dim = withAlpha(kTextDim, alpha);
    const auto placed = [&](OverlayRect box) {
        box.y += panel.offset;
        return box;
    };
    fillRound(placed(layout.card), 0, rgba(17, 20, 26, .91F * alpha));
    const auto& columns = layout.rows.front();
    const auto heading = [&](OverlayRect box, const wchar_t* name, bool left = false) {
        if (!box.visible()) return;
        box.y = layout.title.y;
        box.height = layout.title.height;
        text(name, OverlayTextStyle::Small, placed(box), dim,
             left ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_CENTER, true);
    };
    heading(layout.title, L"Video", true);
    const auto columnLabel = [&](OverlayRect box, const wchar_t* caption) {
        box.x += 8*s;
        box.width -= 8*s;
        heading(box, caption, true);
    };
    if (columns.time.visible()) text(L"Position", OverlayTextStyle::Small,
        placed({columns.time.x, layout.title.y, columns.time.width - 15*s, layout.title.height}),
        dim, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
    if (columns.volume.visible()) columnLabel({columns.sound.x, 0, columns.sound.width + columns.volume.width, 1}, L"Volume");
    columnLabel(columns.track, L"Audio track");
    columnLabel(columns.subtitles, L"Subtitles");
    columnLabel(columns.rate, L"Speed");
    columnLabel(columns.view, L"View");
    heading(columns.repeat, L"Loop");
    heading(columns.solo, L"Solo");
    if (layout.reset.visible()) {
        const float room = layout.reset.x - columns.steps[1].x;
        columnLabel({columns.steps[1].x, 0, room, 1}, room >= 70*s ? L"Time offset" : L"Offset");
        const bool hot = panel.resetEnabled && panel.hot.kind == SyncPanelHitKind::Reset;
        if (hot) fillRound(placed(layout.reset), 4*s, tint(.13F * alpha));
        text(L"Reset all", OverlayTextStyle::Small, placed(layout.reset),
             withAlpha(kText, panel.resetEnabled ? alpha : alpha * kDisabledAlpha), DWRITE_TEXT_ALIGNMENT_CENTER, true);
    }
    using Kind = SyncPanelHitKind;
    for (std::size_t i = 0; i < layout.rowCount; ++i) {
        const auto& r = layout.rows[i];
        const auto& v = panel.rows[i];
        const auto accent = paneColor(v.position, alpha);
        const float cy = r.row.y + r.row.height / 2;
        if (v.selected) {
            fillRound(placed(r.row), 0, paneColor(v.position, .08F * alpha));
            fillRound(placed({r.row.x, r.row.y, 3*s, r.row.height}), 0, accent);
        }
        if (!v.selected) fillRound(placed({r.tag.x, r.row.y, r.row.width - 2*(r.tag.x - r.row.x), 1}),
                                   0, tint(.065F * alpha));
        const auto face = [&](OverlayRect box, Kind kind, int part = -1, float base = 0) {
            if (!box.visible()) return;
            const SyncPanelHit hit{kind, static_cast<int>(i), part};
            const float opacity = panel.hot == hit ? (panel.pressed == hit ? .22F : .15F) : base;
            const float h = std::min(box.height, 25*s);
            const float width = kind == Kind::Step ? std::min(24*s, box.width) : box.width - 8*s;
            const float left = kind == Kind::Step ? box.x + (box.width - width)/2 : box.x + 2*s;
            if (opacity > 0) fillRound(placed({left, cy - h/2, width, h}), 4*s, tint(opacity * alpha));
        };
        face(r.name, Kind::Select);
        videoTag(placed(r.tag), v.position, alpha);
        const float x = r.tag.right() + 8*s;
        if (x < r.name.right() - 8*s) {
            text(v.name, v.selected ? OverlayTextStyle::BodyBold : OverlayTextStyle::Body,
                 placed({x, r.name.y, r.name.right() - x - 6*s, r.name.height}), v.selected ? ink : dim, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        }
        if (r.time.visible()) text(v.time, OverlayTextStyle::Small,
            placed({r.time.x, r.time.y, r.time.width - 15*s, r.time.height}), dim, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
        const auto icon = [&](OverlayRect box, Kind kind, DeckIcon sign, D2D1_COLOR_F color) {
            if (!box.visible()) return;
            if (kind != Kind::Repeat || v.repeatInForce) face(box, kind);
            deckIcon(sign, placed(box), 18*s, color);
        };
        icon(r.pause, Kind::Pause, v.paused ? DeckIcon::Play : DeckIcon::Pause, ink);
        icon(r.sound, Kind::Sound, v.heard ? DeckIcon::Sound : DeckIcon::Muted, v.heard ? accent : dim);
        if (r.volume.visible()) {
            face(r.volume, Kind::Volume);
            OverlayRect rail{r.volume.x + 4*s, cy - 1.5F*s, r.volume.width - 47*s, 3*s};
            const float right = rail.right();
            fillRound(placed(rail), 1.5F*s, tint(.22F * alpha));
            rail.width *= v.volume;
            const auto color = v.heard ? accent : dim;
            fillRound(placed(rail), 1.5F*s, color);
            fillRound(placed({rail.right() - 4*s, cy - 4*s, 8*s, 8*s}), 4*s, color);
            text(std::to_wstring(static_cast<int>(v.volume * 100 + .5F)) + L"%", OverlayTextStyle::Small,
                 placed({right + 3*s, r.row.y, 40*s, r.row.height}), dim, DWRITE_TEXT_ALIGNMENT_CENTER, true);
        }
        const auto drop = [&](OverlayRect box, Kind kind, const std::wstring& label) {
            if (!box.visible()) return;
            face(box, kind, -1, v.selected ? .10F : .065F);
            deckIcon(DeckIcon::Down, placed({box.right() - 26*s, box.y, 15*s, box.height}), 12*s, dim);
            text(label, OverlayTextStyle::Small, placed({box.x + 10*s, box.y, box.width - 36*s, box.height}), ink,
                 DWRITE_TEXT_ALIGNMENT_LEADING, true);
        };
        drop(r.track, Kind::Track, v.track);
        drop(r.subtitles, Kind::Subtitles, v.subtitles);
        drop(r.rate, Kind::Rate, v.rate);
        drop(r.view, Kind::View, v.view);
        if (r.value.visible()) text(v.offset, OverlayTextStyle::Small, placed(r.value), v.offsetSet ? ink : dim,
                                    DWRITE_TEXT_ALIGNMENT_CENTER, true);
        for (const auto j : {1, 2}) {
            if (!r.steps[j].visible()) continue;
            face(r.steps[j], Kind::Step, j, .08F);
            deckIcon(j == 1 ? DeckIcon::Minus : DeckIcon::Plus, placed(r.steps[j]), 15*s, ink);
        }
        if (r.repeat.visible() && v.repeatInForce && v.repeat) {
            const float h = std::min(r.repeat.height, 26*s);
            fillRound(placed({r.repeat.x + r.repeat.width/2 - 14*s, cy - h/2, 28*s, h}),
                      4*s, paneColor(v.position, .14F * alpha));
        }
        icon(r.repeat, Kind::Repeat, DeckIcon::Repeat,
             v.repeatInForce ? (v.repeat ? accent : dim) : withAlpha(kTextDim, alpha*kDisabledAlpha));
        icon(r.solo, Kind::Solo, v.solo ? DeckIcon::Arrange : DeckIcon::Solo, v.solo ? accent : dim);
        icon(r.close, Kind::Close, DeckIcon::Close, dim);
        icon(r.more, Kind::More, DeckIcon::More, ink);
    }
}

void Overlay::toggleSwitch(const OverlayRect& box, bool on, bool hot, float alpha, float scale, int video,
                           float strength) {
    if (!box.visible()) return;
    const float radius = box.height * 0.5F;
    const D2D1_COLOR_F off = toColor(tone->family.mid);
    fillRound(box, radius, withAlpha(on ? fullFace(video, hot, false) : hot ? lighter(off) : off, alpha * strength));
    const float knob = box.height - 6.0F * scale;
    const float x = on ? box.right() - 3.0F * scale - knob : box.x + 3.0F * scale;
    brush_->SetColor(on ? fullFaceInk(video, alpha, strength)
                        : withAlpha(hot ? tone->text : tone->dim, alpha * strength));
    context_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + knob * 0.5F, box.y + box.height * 0.5F),
                                        knob * 0.5F, knob * 0.5F), brush_.Get());
}

void Overlay::drawTextField(const PanelRow& row, const PanelRowGeometry& geometry, bool hot, bool clearHot,
                            bool clearPressed, float alpha, float s, bool onCard) {
    const auto& field = row.field;
    const OverlayRect& box = geometry.control;
    if (!box.visible()) return;
    if (!row.label.empty()) {
        // A sign-in box's name above it, as a Choice row's.
        text(row.label, OverlayTextStyle::Small, {geometry.row.x, geometry.row.y, geometry.row.width, 24.0F * s},
             withAlpha(field.focused ? tone->accent : tone->dim, alpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
    }
    // Typed into, it is ringed in the accent, as an open drop-down is, and
    // on a card has the sheet's ground under it: what is selected would be
    // lost on the card's lighter one.
    if (onCard && field.focused) fillRound(box, controlRadius(box, s), withAlpha(tone->ground, alpha));
    if (row.id == SettingId::EmbySearch) {
        fillRound(box, 4*s, rgba(20,22,27,alpha));
        strokeRound(box, 4*s, withAlpha(field.focused ? tone->accent : tone->dim, (field.focused || hot ? .9F : .36F)*alpha), s);
        deckIcon(DeckIcon::Search, {box.x, box.y, 28*s, box.height}, 15*s, withAlpha(tone->dim, alpha));
    } else fieldBox(box, hot, field.focused, alpha, s);
    if (field.magnifier && row.id != SettingId::EmbySearch) {
        glyph(kGlyphSearch, L"\x2315", {box.x + 12.0F * s, box.y, 22.0F * s, box.height},
              withAlpha(field.focused ? tone->accent : tone->dim, alpha));
    }

    const OverlayRect textBox = panelTextFieldTextBox(row, geometry, s);
    const std::wstring shown = panelTextFieldShown(field);
    if (textBox.visible()) {
        context_->PushAxisAlignedClip(toRect(textBox), D2D1_ANTIALIAS_MODE_ALIASED);
        if (shown.empty()) {
            text(field.placeholder, OverlayTextStyle::Body, textBox, withAlpha(tone->dim, alpha),
                 DWRITE_TEXT_ALIGNMENT_LEADING);
        }
        const float caretWidth = panelTextFieldCaretWidth(s);
        const std::size_t caret = textFieldShownCaret(field.edit, field.composition, field.compositionCaret);
        const auto widthOf = [&](std::size_t count) {
            return count == 0 ? 0.0F : measureText(shown.substr(0, std::min(count, shown.size())), OverlayTextStyle::Body, s);
        };
        const float textWidth = widthOf(shown.size());
        const float caretX = widthOf(caret);
        const float x = textBox.x - textFieldScroll(caretX, textWidth, textBox.width, caretWidth);
        const float middle = textBox.y + textBox.height * 0.5F;
        if (field.focused && field.composition.empty() && textFieldHasSelection(field.edit)) {
            const float from = widthOf(textFieldSelectionStart(field.edit));
            const float to = widthOf(textFieldSelectionEnd(field.edit));
            fillRound({x + from, middle - 11.0F * s, std::max(0.0F, to - from), 22.0F * s}, 3.0F * s,
                      withAlpha(tone->selection, alpha));
        }
        if (!shown.empty()) {
            text(shown, OverlayTextStyle::Body, {x, textBox.y, textWidth + caretWidth + 8.0F * s, textBox.height},
                 withAlpha(tone->text, alpha), DWRITE_TEXT_ALIGNMENT_LEADING);
        }
        if (!field.composition.empty()) {
            // The input method's unfinished text, underlined where it stands.
            const std::size_t start = std::min(field.edit.caret, field.edit.text.size());
            const float from = widthOf(start);
            const float to = widthOf(start + field.composition.size());
            fillRound({x + from, middle + 10.0F * s, std::max(0.0F, to - from), std::max(1.0F, s)}, 0.0F,
                      withAlpha(tone->text, alpha * 0.85F));
        }
        if (field.focused && field.caretShown) {
            fillRound({x + caretX, middle - 10.0F * s, caretWidth, 20.0F * s}, 0.0F, withAlpha(tone->text, alpha));
        }
        context_->PopAxisAlignedClip();
    }

    const OverlayRect& clear = geometry.trailing;
    if (clear.visible()) {
        if (clearPressed || clearHot) {
            fillRound(clear, clear.height * 0.5F,
                      withAlpha(tint(clearPressed ? kFacePressed : kFaceHot), alpha));
        }
        const D2D1_COLOR_F color = withAlpha(clearHot ? tone->text : tone->dim, alpha);
        // The window buttons' small cross where that face is installed.
        if (formats_.captionIcon) text(std::wstring(1, kGlyphClose), OverlayTextStyle::CaptionIcon, clear, color);
        else text(L"\x00D7", OverlayTextStyle::Body, clear, color);
    }
}

// One tile of a toolbar: its sign and its word, a mark where it opens a list,
// lit in the sheet's colour while what it switches is on.
void Overlay::toolbarTile(const OverlayRect& box, const std::wstring& caption, const std::wstring& lead, bool on, bool hot,
                          bool pressed, float alpha, float strength, float s) {
    if (!box.visible() || caption.empty()) return;
    PanelToolbarFace face = panelToolbarFace(caption);
    if (!lead.empty()) face.word = lead;
    const float inset = std::min(box.height * 0.15F, 5.0F * s);
    if (on || hot || pressed) {
        fillRound({box.x, box.y + inset, box.width, box.height - inset * 2.0F}, 4.0F * s,
                  withAlpha(tone->text, (pressed ? 0.24F : on ? 0.16F : 0.09F) * alpha));
    }
    const D2D1_COLOR_F ink = withAlpha(on || hot || strength < 1.0F ? tone->text : tone->dim, alpha);
    const std::wstring word(face.word);
    // A word too long for it keeps its sign and its mark, and is cut.
    const float around = panelToolbarFaceWidth(face, 0.0F) * s;
    const float room = std::min(measureText(word, OverlayTextStyle::DeckKey, s), std::max(0.0F, box.width - around));
    float x = box.x + std::max(0.0F, box.width - around - room) * 0.5F;
    if (face.sign) {
        deckIcon(*face.sign, {x, box.y, kPanelToolSign * s, box.height}, kPanelToolSign * s, ink);
        x += (kPanelToolSign + (word.empty() ? 0.0F : kPanelToolSignGap)) * s;
    }
    deckText(word, OverlayTextStyle::DeckKey, {x, box.y, room, box.height}, ink, s, DWRITE_TEXT_ALIGNMENT_LEADING);
    if (face.drop) {
        deckIcon(DeckIcon::Down, {x + room + kPanelToolDropGap * s, box.y, kPanelToolDrop * s, box.height},
                 kPanelToolDrop * s, withAlpha(ink, 0.8F));
    }
}

// A page's name over its list, the way there small above it and what it
// holds at the right; `keys` the toolbar under it, whose Back stands at
// `back`.
void Overlay::pageHeading(const PanelRow& row, const OverlayRect& box, const PanelRow* keys, const OverlayRect& back,
                          bool hot, bool pressed, float alpha, float s) {
    const bool key = keys && !keys->options.empty() && !keys->options[0].empty() && back.visible();
    if (key) {
        const float shade = alpha * (keys->enabled ? 1.0F : kDisabledAlpha);
        if (keys->enabled && (hot || pressed)) {
            fillRound(back, 0.0F, withAlpha(toColor(pressed ? tone->family.unplayed : tone->family.mid), alpha));
        }
        if (const auto sign = panelToolbarFace(keys->options[0]).sign) {
            deckIcon(*sign, back, 23.0F * s, withAlpha(tone->accent, shade));
        }
    }
    const std::wstring step = L" \x203A ";
    const std::size_t last = row.label.rfind(step);
    std::wstring way = last == std::wstring::npos ? std::wstring() : row.label.substr(0, last);
    const std::wstring title = last == std::wstring::npos ? row.label : row.label.substr(last + step.size());
    const auto headingStyle = box.width < kBrowserCompactBelow * s ? OverlayTextStyle::DeckTab
        : box.width < 480 * s ? OverlayTextStyle::DeckEntry : OverlayTextStyle::Title;
    const PanelHeading boxes = panelHeading(box, key, measureText(way, OverlayTextStyle::DeckNote, s),
                                            measureText(title, headingStyle, s),
                                            measureText(row.value, OverlayTextStyle::DeckPaneLength, s), s);
    // Too long, the way keeps its end, the page this one was opened from.
    while (measureText(way, OverlayTextStyle::DeckNote, s) > boxes.way.width) {
        const std::size_t from = way.starts_with(L"\x2026") ? step.size() + 1 : 0;
        const std::size_t next = way.find(step, from);
        if (next == std::wstring::npos) break;
        way = L"\x2026" + way.substr(next);
    }
    text(way, OverlayTextStyle::DeckNote, boxes.way, withAlpha(tone->dim, alpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
    text(title, headingStyle, boxes.title, withAlpha(tone->text, alpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
    text(row.value, OverlayTextStyle::DeckPaneLength, boxes.count, withAlpha(tone->dim, alpha),
         DWRITE_TEXT_ALIGNMENT_TRAILING, true);
}

// A row's progress is a separate rail. Hovering Add does not move the
// title, the rail or the playhead.
void Overlay::entryGround(const OverlayRect& box, int playing, float progress, bool hot, bool pressed, float alpha, float s) {
    if (!box.visible()) return;
    if (hot || pressed) fillRound(box, 0.0F, withAlpha(tone->text, (pressed ? 0.12F : 0.06F) * alpha));
    if (playing >= 0) {
        fillRound(box, 0.0F, withAlpha(itemColor(playing), 0.09F * alpha));
        fillRound({box.x, box.y, 2.0F * s, box.height}, 0.0F, withAlpha(itemColor(playing), alpha));
    }
    if (progress > 0.0F) {
        const float at = std::clamp(progress, 0.0F, 1.0F) * box.width;
        fillRound({box.x, box.y, at, 2.0F * s}, 0.0F, withAlpha(playing >= 0 ? itemColor(playing) : tone->text, alpha));
    }
}

void Overlay::addKey(const OverlayRect& box, int playing, bool hot, bool pressed, float alpha, float s, bool close) {
    if (!box.visible()) return;
    const float h = std::min(25.0F * s, box.height);
    const OverlayRect key{box.x, box.y + (box.height - h) * 0.5F, box.width, h};
    const auto color = withAlpha(playing >= 0 ? itemColor(playing) : tone->text, alpha);
    fillRound(key, 4.0F * s, withAlpha(toColor(hot && !pressed ? kShared.mid : kShared.raised), alpha));
    if (close || box.width < 49.0F * s) {
        deckIcon(close ? DeckIcon::Minus : DeckIcon::Plus, key, (close ? 18.0F : 14.0F) * s, color);
        return;
    }
    deckIcon(DeckIcon::Plus, {key.x, key.y, 21.0F * s, h}, 13.0F * s, color);
    deckText(L"Add", OverlayTextStyle::DeckTab, {key.x + 21.0F * s, key.y, key.width - 21.0F * s, h}, color, s,
             DWRITE_TEXT_ALIGNMENT_LEADING);
}

namespace {
// What a press on an entry does: plays it, or opens it.
DeckIcon entrySign(PanelEntryKind entry) {
    return entry == PanelEntryKind::Video ? DeckIcon::Play : entry == PanelEntryKind::Folder ? DeckIcon::Folder : DeckIcon::Picture;
}
}

// An entry of a browser's list (panelEntryLayout).
void Overlay::drawEntry(const PanelRow& row, const OverlayRect& box, bool hot, bool pressed, bool addHot, bool addPressed,
                        float fade, float strength, float s, std::uint32_t now) {
    const float alpha = fade * strength;
    const bool compact = compactVideoRow(box.width, s);
    const bool two = !compact && row.twoLine && !row.lineAlone;
    // Playing itself, not a folder that holds what plays.
    const int playing = row.entry == PanelEntryKind::Folder ? -1 : row.playingPosition;
    const bool started = playing < 0 && row.progress > 0.0F;
    const bool embyVideo = panelEmbyVideoEntry(row);
    const bool showAction = embyVideo ? (addHot || addPressed) : row.addAvailable && (hot || pressed || addHot || addPressed);
    const bool reserve = embyVideo ? showAction : row.addAvailable;
    std::wstring said = two ? panelEntrySecond(row) : row.value;
    if (compact) {
        const auto size = said.find(L"   ");
        if (size != std::wstring::npos) said.resize(size);
        // Room for one: what the list is sorted by.
        if (!row.order.empty()) said = row.order;
    }
    float width = measureText(said, OverlayTextStyle::DeckPaneLength, s);
    PanelEntryLayout boxes = panelEntryLayout(row, box, width, reserve, s);
    if (two && boxes.value.width < width - 0.5F && said != panelEntryValue(row)) {
        // No room for how much is left: the rest whole.
        said = panelEntryValue(row);
        width = measureText(said, OverlayTextStyle::DeckPaneLength, s);
        boxes = panelEntryLayout(row, box, width, reserve, s);
    }
    if (embyVideo && showAction && row.progress > 0.0F && !boxes.watched.visible()) {
        boxes.progress = panelEntryLayout(row, box, width, false, s).progress;
    }
    entryGround(boxes.face, playing, 0.0F, hot || addHot, pressed, alpha, s);
    fillRound({box.x, boxes.face.bottom(), box.width, kPanelEntrySeam * s}, 0.0F, withAlpha(tone->text, 0.04F * alpha));
    const bool lit = playing >= 0 || started || hot || pressed;
    const D2D1_COLOR_F words = withAlpha(playing >= 0 ? itemColor(playing) : tone->text, alpha);
    // Its small words and signs, which a row that waits would lose if they
    // were dimmed twice.
    const D2D1_COLOR_F soft = lit ? words : withAlpha(strength < 1.0F ? tone->text : tone->dim, alpha);
    const bool quiet = row.watched && !lit;

    // The number's column, or the sign of what it is; under the pointer, of
    // what a press does.
    const auto name = withAlpha(tone->dim, alpha);
    if (boxes.video.visible()) {
        fillRound(boxes.video, 4.0F * s, withAlpha(itemColor(row.playingPosition), alpha));
        deckText(L"V" + std::to_wstring(row.playingPosition + 1), OverlayTextStyle::DeckTab, boxes.video,
                 withAlpha(toColor(colorFamily(row.playingPosition).ink), alpha), s);
    } else if (hot && !addHot) {
        deckIcon(entrySign(row.entry), boxes.number, 14.0F * s, words);
    } else if (row.number.empty()) {
        deckIcon(entrySign(row.entry), boxes.number, (row.entry == PanelEntryKind::Video ? 13.0F : 18.0F) * s,
                 row.entry == PanelEntryKind::Folder ? name : soft);
    } else {
        const auto lines = panelEntryNumberLines(
            row.number, measureText(row.number, OverlayTextStyle::DeckPaneLength, s) <= boxes.number.width - 4.0F * s);
        if (lines[1].empty()) {
            deckText(lines[0], OverlayTextStyle::DeckPaneLength, boxes.number, name, s);
        } else {
            const float line = 16.0F * s, middle = boxes.number.y + boxes.number.height * 0.5F;
            deckText(lines[0], OverlayTextStyle::DeckTab, {boxes.number.x, middle - line, boxes.number.width, line}, name, s);
            deckText(lines[1], OverlayTextStyle::DeckTab, {boxes.number.x, middle, boxes.number.width, line}, name, s);
        }
    }
    const auto title = boxes.video.visible() && !row.number.empty() ? row.number + L"  " + row.label : row.label;
    const auto style = playing >= 0 ? OverlayTextStyle::ListNameBold : OverlayTextStyle::ListName;
    if (embyVideo && (hot || playing >= 0)) {
        drawTileTitle(title, style, boxes.title, quiet ? soft : words, s, now);
    } else {
        text(title, style, boxes.title, quiet ? soft : words, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    }
    text(said, OverlayTextStyle::DeckPaneLength, boxes.value, two || quiet ? soft : words,
         two ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_TRAILING, true);
    text(row.order, OverlayTextStyle::DeckPaneLength, boxes.order, quiet ? soft : words,
         DWRITE_TEXT_ALIGNMENT_TRAILING, true);
    deckIcon(DeckIcon::Heart, boxes.heart, 14.0F * s,
             playing >= 0 ? words : withAlpha(lit ? kFavoriteLit : kFavorite, alpha));
    deckIcon(DeckIcon::Subtitles, boxes.subtitles, 15.0F * s, soft);
    if (!compact || !showAction) deckIcon(DeckIcon::Check, boxes.check, 14.0F * s, soft);
    if (boxes.progress.visible()) {
        const float progress = std::clamp(row.progress, 0.0F, 1.0F);
        fillRound(boxes.progress, 0.0F, withAlpha(tone->text, 0.15F * alpha));
        boxes.progress.width *= progress;
        fillRound(boxes.progress, 0.0F, words);
        if (boxes.watched.visible()) {
            const auto percent = std::to_wstring(static_cast<int>(std::round(100.0F * progress))) + L"%";
            deckText(percent, OverlayTextStyle::DeckPaneLength, boxes.watched, words, s);
        }
    }
    if (showAction) addKey(boxes.add, playing, addHot, addPressed, alpha, s, panelEntryClosesVideo(row));
    else if (!embyVideo && row.addAvailable && !(compact && row.watched)) deckIcon(DeckIcon::Plus, boxes.add, 13.0F * s, soft);
}

void Overlay::drawSheetFrame(const OverlayPanelScene& panel, float alpha, float s) {
    const auto& layout = panel.shownLayout();
    if (layout.fullEmby) {
        const auto& back = layout.close;
        fillRound({layout.sheet.x, 0, layout.sheet.width, back.height}, 0, rgba(28, 31, 37, alpha));
        fillRound({layout.sheet.x, back.bottom() - s, layout.sheet.width, s}, 0, rgba(57, 60, 67, alpha));
        const float inset = std::max(0.0F, (back.height - 30*s) * .5F);
        fillRound({back.x, back.y + inset, back.width, back.height - 2.0F * inset}, 4.0F * s,
                  panel.hotKind == PanelHitKind::Close ? rgba(64, 70, 80, alpha) : rgba(52, 57, 67, alpha));
        const float icon = std::min(24.0F * s, back.width);
        deckIcon(DeckIcon::Back, {back.x, back.y, icon, back.height}, 15.0F * s, withAlpha(tone->text, alpha));
        text(layout.noPlayer ? L"Back" : L"Back to player", OverlayTextStyle::DeckTab, {back.x + icon, back.y, back.width - icon, back.height},
             withAlpha(tone->text, alpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
        if (back.right() + 94.0F * s <= layout.windowButtons.x) {
            embyLogo({back.right() + 14.0F * s, back.y, 20.0F * s, back.height}, alpha);
            text(L"Emby", OverlayTextStyle::DeckTab, {back.right() + 39.0F * s, back.y, 48.0F * s, back.height},
                 withAlpha(tone->text, alpha), DWRITE_TEXT_ALIGNMENT_LEADING);
        }
        return;
    }
    if (layout.docked) {
        const auto& edge = layout.pole;
        const float grip = panel.edgeHot ? 3.0F : 1.0F;
        fillRound({edge.x, edge.y, grip * s, edge.height}, 0.0F,
                  withAlpha(tone->dim, (panel.edgeHot ? 0.95F : 0.3F) * alpha));
        const float size = std::min(edge.height, 52.0F * s);
        fillRound({edge.x, edge.y + (edge.height - size) * 0.5F, 3.0F * s, size}, s, withAlpha(tone->dim, 0.7F * alpha));
        const auto ink = withAlpha(tone->text, alpha);
        const auto soft = withAlpha(tone->dim, alpha);
        fillRound({edge.x, layout.header.bottom() - s, layout.sheet.width, s}, 0.0F, withAlpha(tone->text, alpha * 0.12F));
        const auto key = [&](const OverlayRect& box, DeckIcon sign, bool hot) {
            if (!box.visible()) return;
            if (hot) fillRound(box, 3.0F * s, withAlpha(tone->text, 0.09F * alpha));
            deckIcon(sign, box, 15.0F * s, hot ? ink : soft);
        };
        key(layout.close, DeckIcon::Hide, panel.hotKind == PanelHitKind::Close);
        key(layout.expand, DeckIcon::Fullscreen, panel.hotKind == PanelHitKind::Switch && panel.hotPart == kSheetExpand);
        constexpr std::array<DeckIcon, kSheetFaces.size()> glyphs{DeckIcon::Library, DeckIcon::Folder, DeckIcon::Sets,
                                                                 DeckIcon::Subtitles};
        for (std::size_t i = 0; i < layout.faceTabs.size() && i < kSheetFaces.size(); ++i) {
            const auto& tab = layout.faceTabs[i];
            const bool selected = panel.face == static_cast<int>(i);
            const bool hot = panel.hotKind == PanelHitKind::Switch && panel.hotPart == static_cast<int>(i);
            if (selected) fillRound({tab.x + 3.0F * s, tab.bottom() - 2.0F * s, std::max(0.0F, tab.width - 6.0F * s),
                                     2.0F * s}, 0.0F, layout.faceSigns && i == 0 ? rgba(131, 203, 72, alpha) : ink);
            if (!layout.faceSigns) {
                text(sheetFaceName(kSheetFaces[i]), selected ? OverlayTextStyle::BodyBold : OverlayTextStyle::Small,
                     tab, selected || hot ? ink : soft, DWRITE_TEXT_ALIGNMENT_CENTER, true);
            } else if (i == 0) {
                const float icon = std::min(18.0F * s, tab.width);
                embyLogo({tab.x + (tab.width - icon) * 0.5F, tab.y, icon, tab.height}, alpha);
            } else {
                deckIcon(glyphs[i], tab, std::min(15.0F * s, tab.width), hot || selected ? ink : soft);
            }
        }
        return;
    }
    fillRound(layout.windowButtons, 0.0F, withAlpha(toColor(kShared.deep), alpha));
    if (layout.close.visible()) {
        const bool pressed = panel.pressedKind == PanelHitKind::Close;
        fillRound(layout.close, 0.0F, withAlpha(fullFace(-1, panel.hotKind == PanelHitKind::Close, pressed), alpha));
        deckIcon(DeckIcon::Hide, layout.close, 18.0F * s, withAlpha(paneInkColor(-1), alpha));
    }
    // Whole, or cut where enough of it is left to be read.
    if (layout.note.width >= std::min(120.0F * s, measureText(panel.titleNote, OverlayTextStyle::DeckPaneLength, s))) {
        text(panel.titleNote, OverlayTextStyle::DeckPaneLength, layout.note, withAlpha(tone->dim, alpha),
             DWRITE_TEXT_ALIGNMENT_LEADING, true);
    }
    constexpr std::array<DeckIcon, kSheetFaces.size()> signs{DeckIcon::Library, DeckIcon::Folder, DeckIcon::Sets,
                                                             DeckIcon::Subtitles};
    for (std::size_t i = 0; i < layout.faceTabs.size() && i < kSheetFaces.size(); ++i) {
        const auto& box = layout.faceTabs[i];
        const int index = static_cast<int>(i);
        const bool chosen = panel.face == index;
        const bool hot = panel.hotKind == PanelHitKind::Switch && panel.hotPart == index;
        const bool pressed = panel.pressedKind == PanelHitKind::Switch && panel.pressedPart == index;
        const D2D1_COLOR_F color = withAlpha(chosen ? tone->accent : hot && !pressed ? tone->text : tone->dim, alpha);
        if (layout.faceSigns && !(chosen && layout.faceWord)) {
            deckIcon(signs[i], box, std::min(20.0F * s, box.width), color);
        } else {
            text(sheetFaceName(kSheetFaces[i]), chosen ? OverlayTextStyle::DeckTab : OverlayTextStyle::DeckPaneLength,
                 box, color, DWRITE_TEXT_ALIGNMENT_CENTER, true);
        }
    }
}

void Overlay::drawSheetTool(const PanelRow& row, const PanelRowGeometry& geometry,
                            int hot, int pressed, float alpha, float s) {
    using Style = OverlayTextStyle;
    const auto& box = geometry.row;
    const auto& parts = geometry.parts;
    const auto ink = withAlpha(kText, alpha);
    const auto muted = withAlpha(kTextDim, alpha);
    const auto warning = withAlpha(kAlert, alpha);
    const bool narrow = box.width < 280 * s;
    const auto span = [&](float left, float right, float top = 0, float height = -1) -> OverlayRect {
        return {left, box.y + top * s, std::max(0.0F, right - left), height < 0 ? box.height : height * s};
    };
    const auto words = [&](const std::wstring& label, const OverlayRect& at, D2D1_COLOR_F color,
                           Style style = Style::Body, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
        text(label, style, at, color, align, true);
    };
    const auto key = [&](int index, const std::wstring& label, bool primary = false, bool transparent = false) {
        const auto& b = parts[static_cast<std::size_t>(index)];
        const bool over = hot == index, down = pressed == index;
        if (primary) fillRound(b, 4 * s, down ? muted : over ? rgba(255,255,255,alpha) : ink);
        else if (!transparent || over || down)
            fillRound(b, 4 * s, down ? rgba(41,45,52,alpha) : over ? rgba(65,71,81,alpha) : rgba(48,52,61,alpha));
        words(label, b, primary ? withAlpha(kSheetGround, alpha) : transparent && !over ? muted : ink,
              Style::Small, DWRITE_TEXT_ALIGNMENT_CENTER);
    };
    const auto tag = [&](float y) {
        videoTag({box.x, box.y + y * s, 26 * s, 18 * s}, row.video, alpha);
    };
    switch (row.tool) {
    case SheetTool::SetTools: {
        if (parts.size() < 4) break;
        key(0, L"");
        const auto& first = parts[0];
        const bool iconOnly = first.width < 61*s;
        deckIcon(DeckIcon::Plus, iconOnly ? first : span(first.x, first.x + 26*s), 14*s, ink);
        if (!iconOnly) words(first.width < 105*s ? L"Save" : row.options[0],
                             span(first.x + 25*s, first.right() - 5*s), ink, Style::Small);
        key(1, row.options[1], false, true);
        key(2, row.options[2], false, true);
        key(3, L"", false, true);
        const auto& order = parts[3];
        if (order.width >= 60*s)
            words(row.value, span(order.x, order.right() - 17*s), muted, Style::Small, DWRITE_TEXT_ALIGNMENT_TRAILING);
        deckIcon(DeckIcon::Down, span(order.right() - 17*s, order.right()), 13*s, ink);
        break;
    }
    case SheetTool::SetHeading: {
        if (parts.size() < 3) break;
        const auto& play = parts[0];
        words(row.label, span(box.x, (narrow ? parts[1] : play).x - 5*s, 0, 25), ink, Style::BodyBold);
        words(row.value, span(box.x, narrow ? play.x - 4*s : box.right(), narrow ? 28.0F : 24.0F, narrow ? 25.0F : 20.0F),
              muted, Style::Small);
        key(0, L"", row.current);
        const auto playInk = row.current ? withAlpha(kSheetGround, alpha) : ink;
        deckIcon(DeckIcon::Play, {play.x, play.y, 25*s, play.height}, 13*s, playInk);
        words(row.options[0], {play.x + 24*s, play.y, play.width - 25*s, play.height}, playInk, Style::Small);
        key(1, L"\x22EF", false, true);
        key(2, L"", false, true);
        if (row.on) glyph(kGlyphChevronRight, L"\x203A", parts[2], ink);
        else deckIcon(DeckIcon::Down, parts[2], 14*s, muted);
        break;
    }
    case SheetTool::SetVideo: {
        tag(2.5F);
        const bool stack = narrow && !row.value.empty();
        const float end = row.value.empty() || stack ? box.right() :
            box.right() - std::min(box.width * .42F, measureText(row.value, Style::Small, s) + 12*s);
        words(row.label, span(box.x + 32*s, end, 0, 23), row.alert ? muted : ink);
        if (!row.value.empty()) {
            words(row.value, span(stack ? box.x + 32*s : end + 6*s, box.right(), stack ? 21.0F : 0.0F, stack ? 19.0F : 23.0F),
                  row.alert ? warning : muted, Style::Small, stack ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        break;
    }
    case SheetTool::SubtitleSource: {
        if (parts.size() < 2) break;
        key(0, L"", false, true);
        tag(12);
        const float left = box.x + 34*s;
        const float end = parts[0].right() - (row.on ? 19.0F : 1.0F)*s;
        words(row.label, span(left, end, 0, 42), ink, Style::BodyBold);
        if (row.on) {
            const float x = std::min(end, left + measureText(row.label, Style::BodyBold, s) + 5*s);
            deckIcon(DeckIcon::Down, span(x, x + 18*s, 0, 42), 13*s, muted);
        }
        if (narrow || !row.current) {
            const float limit = narrow && !row.current ? box.right() : parts[1].x - 4*s;
            words(row.value, span(narrow ? left : parts[0].right(), limit, narrow ? 35.0F : 0.0F, narrow ? 23.0F : 42.0F),
                  muted, Style::Small, narrow ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        if (row.current) key(1, L"Reset sync");
        else {
            key(1, L"", false, true);
            deckIcon(DeckIcon::Subtitles, parts[1], 17*s, muted);
        }
        break;
    }
    case SheetTool::None: break;
    }
}

void Overlay::drawPanel(const OverlayScene& scene) {
    const auto& panel = scene.panel;
    const float alpha = std::clamp(panel.alpha, 0.0F, 1.0F);
    const auto& layout = panel.shownLayout();
    const auto& rows = panel.shownRows();
    if (alpha <= 0.0F || !layout.sheet.visible()) return;
    const float s = scene.scale;
    const ToneScope worn(-1);
    const bool framed = layout.framed;
    // Opaque: the bar's solid keys showed through anything less. In its frame
    // it is painted down to the window's edge, under the bar that comes and
    // goes over it.
    OverlayRect ground = layout.sheet;
    if (layout.docked) {
        ground.y = layout.pole.y;
        ground.height = std::max(0.0F, std::max(layout.sheet.bottom(), layout.shown.bottom()) - ground.y);
    } else if (framed) ground.height = std::max(ground.height, scene.height - ground.y);
    fillRound(ground, 0.0F, withAlpha(tone->ground, alpha));
    if (framed) drawSheetFrame(panel, alpha, s);
    const float pad = 20.0F * s;
    const bool tabColumn = layout.tabColumn.visible();
    if (tabColumn) {
        // The tabs, the rows and the caption stand on the window's one
        // ground, as in the delete window, with no line between them.
        for (std::size_t i = 0; i < layout.tabs.size() && i < panel.tabs.size(); ++i) {
            const auto& box = layout.tabs[i];
            const bool selected = panel.tab == static_cast<int>(i);
            const bool hot = panel.hotKind == PanelHitKind::Tab && panel.hotPart == static_cast<int>(i);
            const bool pressed = panel.pressedKind == PanelHitKind::Tab && panel.pressedPart == static_cast<int>(i);
            if (selected) {
                fillRound(box, 4*s, withAlpha(D2D1::ColorF(0x353a44), alpha));
                fillRound({box.x, box.y + 7*s, 3*s, box.height - 14*s}, 1.5F*s, withAlpha(tone->text, alpha));
            } else if (hot || pressed) {
                fillRound(box, 4*s, tint(alpha * (pressed ? .10F : .06F)));
            }
            const D2D1_COLOR_F ink = withAlpha(selected || hot ? tone->text : tone->dim, alpha);
            const float labelX = box.x + (box.width < 110*s ? 4 : 15)*s;
            text(panel.tabs[i], OverlayTextStyle::Body,
                 {labelX, box.y, std::max(0.0F, box.right() - 8.0F * s - labelX), box.height}, ink,
                 DWRITE_TEXT_ALIGNMENT_LEADING, true);
        }
        // The search box over them, drawn as a drop-down's box.
        if (layout.search.visible()) {
            PanelRow box;
            box.kind = PanelRowKind::TextField;
            box.field = panel.search;
            PanelRowGeometry geometry;
            geometry.row = geometry.control = layout.search;
            geometry.trailing = layout.searchClear;
            drawTextField(box, geometry,
                          panel.hotKind == PanelHitKind::Search || panel.hotKind == PanelHitKind::SearchClear,
                          panel.hotKind == PanelHitKind::SearchClear, panel.pressedKind == PanelHitKind::SearchClear,
                          alpha, s);
        }
    }
    if (!framed) {
        // The settings window's: the tab's name over its rows, or what the
        // search found; and its own caption, as the player's, its title small
        // at the left, its close square at the right end, red under the
        // pointer.
        const bool tabHeading = panel.tab >= 0 && static_cast<std::size_t>(panel.tab) < panel.tabs.size();
        text(tabHeading ? panel.tabs[static_cast<std::size_t>(panel.tab)] : panel.heading, OverlayTextStyle::Title,
             {layout.header.x + pad, layout.header.y,
              std::max(0.0F, layout.close.x - 8.0F * s - layout.header.x - pad), layout.header.height},
             withAlpha(tone->text, alpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
        if (layout.minimize.visible()) {
            for (int q = 0; q < 4; ++q)
                fillRound({layout.caption.x + (12 + 8*(q%2))*s, layout.caption.height/2 + (8*(q/2) - 7)*s, 6*s, 6*s},
                          s, q == 0 ? paneColor(scene.targetPosition, alpha) : withAlpha(D2D1::ColorF(0xe4e6ec), alpha));
            captionButton(layout.minimize, kGlyphChromeMinimize, L"_", false, panel.hotKind == PanelHitKind::Minimize,
                          panel.pressedKind == PanelHitKind::Minimize, alpha);
        }
        text(panel.title, OverlayTextStyle::BodyBold, layout.captionTitle, withAlpha(tone->text, alpha),
             DWRITE_TEXT_ALIGNMENT_LEADING, true);
        captionButton(layout.close, kGlyphChromeClose, L"X", true, panel.hotKind == PanelHitKind::Close,
                      panel.pressedKind == PanelHitKind::Close, alpha);

    }
    // The pinned rows are closed by a rule, but for a browser's: its toolbar's
    // tiles are an edge of their own.
    const bool toolbars = std::any_of(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(std::min(layout.pinnedRows, rows.size())),
                                      [](const PanelRow& row) { return row.toolbar; });
    if (layout.pinned.visible() && !toolbars) {
        fillRound({layout.pinned.x, layout.pinned.bottom() - std::max(1.0F, s), layout.pinned.width,
                   std::max(1.0F, s)}, 0.0F, withAlpha(tone->rule, alpha));
    }

    // The cards under the content's rows, as Windows' own settings: a
    // hairline between two rows on one, but above a note, which belongs to
    // the row over it.
    const bool onCards = !layout.cards.empty();
    OverlayRect shown = layout.shown;
    if (layout.framed && !rows.empty() && rows.front().tool != SheetTool::None) {
        // The resize grip is wider than the active stripe on these pages.
        const float left = std::min(shown.x, layout.sheet.x + s);
        shown.width += shown.x - left;
        shown.x = left;
    }
    if (onCards) {
        context_->PushAxisAlignedClip(toRect(shown), D2D1_ANTIALIAS_MODE_ALIASED);
        const float radius = PanelMetrics{}.cardRadius * s;
        // The subtitle browser's list is one card of thousands of rows: the
        // hairlines only of those on the screen.
        const std::size_t shownFrom = panelFirstRowReaching(layout, layout.content.y);
        for (const auto& card : layout.cards) {
            if (card.box.bottom() < shown.y || card.box.y > shown.bottom()) continue;
            if (panel.face == static_cast<int>(SheetFace::VideoSets) && layout.framed) {
                fillRound(card.box, 5*s, card.current ? rgba(41,46,53,alpha) : rgba(35,38,45,alpha));
                if (card.current) {
                    fillRound({card.box.x, card.box.y + 5*s, 3*s, card.box.height - 10*s}, s, withAlpha(kText, alpha));
                }
                continue;
            }
            if (tabColumn) fillRound(card.box, 6*s, withAlpha(tone->card, alpha));
            else flatCard(card.box, radius, alpha, s);
            if (card.current) {
                strokeRound(card.box, radius, withAlpha(paneColor(-1, 0.95F), alpha), 2.0F * std::max(1.0F, s));
            }
            for (std::size_t i = std::max(card.first + 1, shownFrom); i < card.end && i < rows.size() &&
                                                                       i < layout.rows.size(); ++i) {
                if (layout.rows[i].row.y > shown.bottom()) break;
                if (rows[i].kind == PanelRowKind::Note) continue;
                const auto& divider = tabColumn ? layout.rows[i].row : card.box;
                fillRound({divider.x, layout.rows[i].row.y, divider.width, std::max(1.0F, s)}, 0.0F,
                          withAlpha(tone->rule, alpha));
            }
        }
        context_->PopAxisAlignedClip();
    }

    // A toolbar's tiles; its first, Back, may stand in the page's heading.
    const auto toolbarTiles = [&](std::size_t index) {
        const auto& row = rows[index];
        const auto& parts = layout.rows[index].parts;
        const float shade = alpha * (row.enabled ? 1.0F : kDisabledAlpha);
        if (browserToolbar(row) || row.id == SettingId::EmbySearch) {
            const auto& geometry = layout.rows[index];
            const auto& box = geometry.row;
            const auto ink = withAlpha(tone->text, shade);
            const auto dim = withAlpha(tone->dim, shade);
            const bool nav = row.id == SettingId::LocalNav || row.id == SettingId::EmbyNav || row.id == SettingId::EmbySearch;
            const float bottom = box.bottom() - (row.columnNames ? 26*s : 0);
            const auto line = [&](float y) {
                fillRound({box.x, y - s, box.width, s}, 0, tint(.12F*shade));
            };
            if (!(nav && geometry.label.visible())) line(bottom);
            if (row.columnNames) {
                const float right = box.right() - (row.id == SettingId::EmbyToolbar ? 8.0F : 74.0F) * s;
                text(L"Title", OverlayTextStyle::Small, {box.x + 48*s, bottom, 110*s, 26*s}, dim, DWRITE_TEXT_ALIGNMENT_LEADING);
                const float order = row.orderName ? (kPanelEntryOrder + 8)*s : 0;
                text(L"Watched", OverlayTextStyle::Small, {right - 108*s - order, bottom, 70*s, 26*s}, dim, DWRITE_TEXT_ALIGNMENT_LEADING);
                if (row.orderName) text(row.orderName, OverlayTextStyle::Small, {right - (60 + kPanelEntryOrder)*s, bottom, kPanelEntryOrder*s, 26*s}, dim, DWRITE_TEXT_ALIGNMENT_TRAILING);
                text(L"Length", OverlayTextStyle::Small, {right - 54*s, bottom, 54*s, 26*s}, dim, DWRITE_TEXT_ALIGNMENT_TRAILING);
                line(box.bottom());
            }
            if (geometry.label.visible()) {
                auto label = geometry.label;
                if (row.id == SettingId::LocalNav && label.width > 75*s) {
                    deckIcon(DeckIcon::Folder, {label.x, label.y, 22*s, label.height}, 15*s, dim);
                    label.x += 22*s;
                    label.width -= 22*s;
                }
                std::wstring path = row.lead;
                while (measureText(path, OverlayTextStyle::BodyBold, s) > label.width) {
                    const auto split = path.find_first_of(L"\\/\x203A", 1);
                    if (split == path.npos || split == 0) break;
                    path.erase(0, path.find_first_not_of(L' ', split + 1));
                }
                text(path, OverlayTextStyle::ListNameBold, label, ink, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            }
            if (geometry.value.visible()) {
                const auto count = geometry.value.width < 51*s ? row.value.substr(0, row.value.find(L' ')) : row.value;
                text(count, OverlayTextStyle::Small, geometry.value, dim, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
            }
            for (std::size_t i = 0; i < parts.size() && i < row.options.size(); ++i) {
                const auto& key = parts[i];
                if (!key.visible()) continue;
                const bool at = panel.hotRow == static_cast<int>(index) && panel.hotPart == static_cast<int>(i);
                const bool lit = i < row.buttonsOn.size() && row.buttonsOn[i];
                const auto color = at || lit ? ink : dim;
                if (!nav && !i) {
                    fillRound(key, 4*s, rgba(36,39,47,shade));
                    const float half = key.width / 2;
                    for (int tab = 0; tab < 2; ++tab) {
                        const bool active = (row.selected > 0) == (tab == 1);
                        const OverlayRect part{key.x + half*tab, key.y, half, key.height};
                        if (active) fillRound(part, 4*s, rgba(57,63,72,shade));
                        deckIcon(tab == 0 ? DeckIcon::Rows : row.selected == 1 && row.id == SettingId::EmbyToolbar
                                 ? DeckIcon::Grid : DeckIcon::Thumbs, part, 16*s, active ? ink : dim);
                    }
                    continue;
                }
                if (row.id == SettingId::EmbyNav && i == 0 && parts.size() == 4) {
                    fillRound(key, 4*s, rgba(20,22,27,shade));
                    strokeRound(key, 4*s, withAlpha(tone->dim, (at ? .9F : .36F)*shade), s);
                    deckIcon(DeckIcon::Search, {key.x, key.y, 26*s, key.height}, 15*s, dim);
                    text(key.width < 147*s ? L"Search" : L"Search every library", OverlayTextStyle::Small,
                         {key.x + 26*s, key.y, std::max(0.0F, key.width - 29*s), key.height}, color, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                    continue;
                }
                if (at || lit) fillRound(key, 4*s, tint((lit ? .14F : .09F)*shade));
                const auto face = panelToolbarFace(row.options[i]);
                auto icon = face.sign;
                if (row.id == SettingId::EmbySearch) {
                    constexpr std::array signs{DeckIcon::Back, DeckIcon::Heart, DeckIcon::Home, DeckIcon::Refresh, DeckIcon::Arrange};
                    icon = signs.at(i);
                } else if (row.id == SettingId::LocalNav && i == 1) {
                    embyLogo({key.x + (key.width - 16*s)/2, key.y, 16*s, key.height}, shade);
                    continue;
                } else if (row.id == SettingId::EmbyNav && parts.size() == 4 && i == 2 && key.width < 42*s) {
                    icon = DeckIcon::Down;
                } else if (!nav && key.width < kBrowserSignBelow*s) {
                    if (i == 2) icon = DeckIcon::Play;
                    if (i == 4) icon = DeckIcon::Library;
                    if (i == kEmbyInProgressPart) icon = DeckIcon::InProgress;
                    if (i == 8 || (i == 3 && row.id == SettingId::LocalToolbar)) icon = DeckIcon::Subtitles;
                }
                if (icon) deckIcon(*icon, key, 15*s, color);
                else {
                    auto word = std::wstring(face.word);
                    if (word == L"Info pages" && key.width < 64*s) word = L"Info";
                    if (face.drop && (i != 1 || nav)) word += L" \x25BE";
                    text(word, OverlayTextStyle::Small, key, color, DWRITE_TEXT_ALIGNMENT_CENTER, true);
                }
            }
            return;
        }
        for (std::size_t part = row.leadAbove ? 1 : 0; part < parts.size() && part < row.options.size(); ++part) {
            const int name = static_cast<int>(part);
            const bool at = row.enabled && panel.hotRow == static_cast<int>(index) && panel.hotPart == name &&
                            panel.hotKind == PanelHitKind::Button;
            const bool down = row.enabled && panel.pressedRow == static_cast<int>(index) && panel.pressedPart == name &&
                              panel.pressedKind == PanelHitKind::Button;
            const bool lit = part < row.buttonsOn.size() && row.buttonsOn[part];
            if (const auto sign = compactEmbyTool(row, part, layout.rows[index].row.width, s)) {
                const auto& key = parts[part];
                if (at || lit || down) {
                    fillRound({key.x + s, key.y + 3*s, key.width - 2*s, key.height - 6*s}, 4*s,
                              tint(shade * (down ? .24F : .14F)));
                }
                deckIcon(*sign, key, 15*s, withAlpha(at || lit ? tone->text : tone->dim, shade));
                continue;
            }
            if (row.id == SettingId::EmbyNav && part == 0 && row.options[part] == L"Search" &&
                parts[part].width >= 74.0F * s) {
                const auto& field = parts[part];
                const float gap = std::min(4.0F * s, field.height * 0.2F);
                const OverlayRect box{field.x + gap, field.y + gap, field.width - 2.0F * gap, field.height - 2.0F * gap};
                fillRound(box, 4.0F * s, withAlpha(tone->ground, shade));
                strokeRound(box, 4.0F * s, withAlpha(tone->dim, (at ? 0.92F : 0.36F) * shade), s);
                deckIcon(DeckIcon::Search, {box.x, box.y, 22.0F * s, box.height}, 13.0F * s, withAlpha(tone->dim, shade));
                text(box.width >= 161.0F * s ? L"Search every library" : L"Search", OverlayTextStyle::DeckPaneLength,
                     {box.x + 23.0F * s, box.y, box.width - 25.0F * s, box.height},
                     withAlpha(at ? tone->text : tone->dim, shade), DWRITE_TEXT_ALIGNMENT_LEADING, true);
                continue;
            }
            toolbarTile(parts[part], row.options[part], part == 0 && static_cast<int>(index) == layout.stripRow ? row.lead
                                                                                                               : std::wstring(),
                        lit, at, down, shade, row.enabled ? 1.0F : kDisabledAlpha, s);
        }
    };
    if (layout.stripRow >= 0 && static_cast<std::size_t>(layout.stripRow) < std::min(rows.size(), layout.rows.size())) {
        toolbarTiles(static_cast<std::size_t>(layout.stripRow));
    }

    // The pinned rows are clipped to their band, the rest to the content.
    const std::size_t pinnedRows = layout.pinned.visible() ? layout.pinnedRows : 0;
    context_->PushAxisAlignedClip(toRect(pinnedRows > 0 ? layout.pinned : shown),
                                  D2D1_ANTIALIAS_MODE_ALIASED);
    const D2D1_COLOR_F dim = withAlpha(tone->dim, alpha);
    // The pinned rows, then the content's from the first reaching its top:
    // they follow each other down, so a long list's rows off the screen are
    // neither visited nor drawn.
    const std::size_t rowCount = std::min(rows.size(), layout.rows.size());
    const std::size_t leading = std::min(layout.pinnedRows, rowCount);
    const std::size_t firstShown = std::max(leading, panelFirstRowReaching(layout, layout.content.y));
    bool contentClip = pinnedRows == 0;
    for (std::size_t i = 0; i < rowCount; ++i) {
        if (i == leading && i < firstShown) {
            i = firstShown;
            if (i >= rowCount) break;
        }
        if (!contentClip && i >= pinnedRows) {
            context_->PopAxisAlignedClip();
            context_->PushAxisAlignedClip(toRect(shown), D2D1_ANTIALIAS_MODE_ALIASED);
            contentClip = true;
        }
        const auto& row = rows[i];
        const auto& geometry = layout.rows[i];
        const OverlayRect& clip = i < pinnedRows ? layout.pinned : shown;
        if (i >= leading && geometry.row.y > clip.bottom()) break;
        if (geometry.row.bottom() < clip.y || geometry.row.y > clip.bottom()) continue;
        // App fills every list row near the screen; one left bare would have
        // no text or pictures to index, so it is left blank.
        if (row.contentPending || static_cast<int>(i) == layout.stripRow) continue;
        const float strength = row.enabled ? 1.0F : kDisabledAlpha;
        const float rowAlpha = alpha * strength;
        const D2D1_COLOR_F textColor = withAlpha(tone->text, rowAlpha);
        // A row about one video names it in its colour; on cards in the
        // text's own, its tag or its card saying whose it is.
        const D2D1_COLOR_F videoLabel = onCards ? textColor : withAlpha(paneTextColor(row.video), rowAlpha);
        const bool hotRow = panel.hotRow == static_cast<int>(i);
        const bool pressedRow = panel.pressedRow == static_cast<int>(i);
        if (row.tool != SheetTool::None) {
            drawSheetTool(row, geometry, hotRow ? panel.hotPart : -1, pressedRow ? panel.pressedPart : -1,
                          rowAlpha, s);
            continue;
        }
        // A row's small words, on a line that is lit: at rest's own colour
        // they would be lost there.
        const bool litLine = (row.enabled && (hotRow || pressedRow)) || (row.current && row.playingPosition < 0);
        const D2D1_COLOR_F smallWords = withAlpha(litLine ? tone->text : tone->dim, rowAlpha);
        const OverlayRect labelLine{geometry.row.x, geometry.row.y, geometry.row.width, 24.0F * s};
        // The setting a search result led to, lit as it comes into view and
        // fading, across its card.
        if (panel.flashRow == static_cast<int>(i) && panel.flash > 0.0F) {
            const float inset = onCards ? 8.0F * s : 0.0F;
            fillRound({geometry.row.x - inset, geometry.row.y + 2.0F * s, geometry.row.width + 2.0F * inset,
                       std::max(0.0F, geometry.row.height - 4.0F * s)},
                      6.0F * s, withAlpha(paneColor(-1, 0.32F * std::min(1.0F, panel.flash)), alpha));
        }
        // What the row does, small and dim under its label, in the label's
        // column (panelDescribe).
        if (geometry.description.visible()) {
            mediaText(row.description, OverlayTextStyle::Small, geometry.description, kPanelDescriptionLineHeight * s,
                      withAlpha(tone->dim, rowAlpha));
        }
        switch (row.kind) {
        case PanelRowKind::TextField:
            drawTextField(row, geometry,
                hotRow && (panel.hotKind == PanelHitKind::Field || panel.hotKind == PanelHitKind::Trailing),
                hotRow && panel.hotKind == PanelHitKind::Trailing,
                pressedRow && panel.pressedKind == PanelHitKind::Trailing, rowAlpha, s,
                onCards && panelRowStandsOnCard(row));
            if (row.id == SettingId::EmbySearch) toolbarTiles(i);
            break;
        case PanelRowKind::MediaDetail:
            drawMediaDetail(row, geometry,
                row.enabled && hotRow && panel.hotKind == PanelHitKind::Button ? panel.hotPart : -1,
                row.enabled && pressedRow && panel.pressedKind == PanelHitKind::Button ? panel.pressedPart : -1,
                rowAlpha, s, panel.thumbnails);
            break;
        case PanelRowKind::Header: {
            if (row.crumb) {
                pageHeading(row, geometry.row, i + 1 < rowCount && rows[i + 1].leadAbove ? &rows[i + 1] : nullptr,
                            i + 1 < rowCount && !layout.rows[i + 1].parts.empty() ? layout.rows[i + 1].parts[0] : OverlayRect{},
                            panel.hotRow == static_cast<int>(i + 1) && panel.hotKind == PanelHitKind::Button && panel.hotPart == 0,
                            panel.pressedRow == static_cast<int>(i + 1) && panel.pressedKind == PanelHitKind::Button &&
                                panel.pressedPart == 0,
                            alpha, s);
                break;
            }
            // Beside its rows it is drawn with the first of them.
            if (row.beside > 0.0F) break;
            if (row.section) {
                auto label = geometry.row;
                if (!row.value.empty()) {
                    label.width -= std::min(label.width * .5F, measureText(row.value, OverlayTextStyle::Small, s) + 8*s);
                    text(row.value, OverlayTextStyle::Small, geometry.row, withAlpha(tone->dim, alpha),
                         DWRITE_TEXT_ALIGNMENT_TRAILING, true);
                }
                text(row.label, geometry.row.width < 700*s ? OverlayTextStyle::DeckTile : OverlayTextStyle::DeckEntry,
                     label, withAlpha(tone->text, alpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
                break;
            }
            // Over a card it is the card's title, which needs no rule.
            if (i > 0 && !onCards) {
                fillRound({geometry.row.x, geometry.row.y + 4.0F * s, geometry.row.width, std::max(1.0F, s)},
                          0.0F, withAlpha(tone->rule, alpha));
            }
            // A count at its right ("48 videos") keeps its room; the label
            // is cut before it.
            const float valueWidth = row.value.empty() ? 0.0F
                : std::min(geometry.row.width * 0.5F, measureText(row.value, OverlayTextStyle::Small, s) + 12.0F * s);
            const float top = (tabColumn ? 0.0F : onCards ? 8.0F : 12.0F) * s;
            const OverlayRect band{geometry.row.x, geometry.row.y + top, geometry.row.width,
                                   geometry.row.height - top};
            // A switch at its right keeps its room as the count does.
            const bool switched = geometry.control.visible() && !geometry.parts.empty();
            const float right = switched ? geometry.control.x - 12.0F * s : band.right();
            const float available = std::max(0.0F, right - band.x);
            const bool chips = tabColumn && switched && row.id == SettingId::SettingsVideo;
            const float nameWidth = chips ? 0.0F : switched && !row.value.empty()
                ? std::max(0.0F, available - measureText(row.label, OverlayTextStyle::BodyBold, s) - 14.0F * s)
                : valueWidth;
            const float wordsWidth = std::max(0.0F, available - nameWidth);
            const OverlayRect words{band.x, band.y, wordsWidth, band.height};
            if (switched && row.headerButton) {
                // For the rows of its card, greyed alone where it has
                // nothing to do: the title stays the card's.
                const auto& box = geometry.parts.front();
                const bool hot = row.enabled && hotRow && panel.hotPart == 0 && panel.hotKind == PanelHitKind::Button;
                const bool pressed = row.enabled && pressedRow && panel.pressedPart == 0 &&
                                     panel.pressedKind == PanelHitKind::Button;
                quietButton(box, hot, pressed, rowAlpha, s, true);
                text(row.options.front(), OverlayTextStyle::Body, box, textColor, DWRITE_TEXT_ALIGNMENT_CENTER, true);
            } else if (switched) {
                // The videos' tags in a track, as a compact Choice row's
                // segments, each in its own video's colour: the one shown
                // chosen, the others' tags only written in theirs.
                if (!chips) segmentTrack(geometry.control, alpha, s);
                if (chips && geometry.control.right() + 20*s < band.right()) {
                    const float start = geometry.control.right() + 12*s;
                    text(textCut(row.value, OverlayTextStyle::Small, band.right() - start, s, false),
                         OverlayTextStyle::TileName, {start, band.y, band.right() - start, band.height},
                         dim, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                }
                for (std::size_t part = 0; part < geometry.parts.size() && part < row.options.size(); ++part) {
                    const auto& box = geometry.parts[part];
                    const int video = part < row.tileParams.size() ? row.tileParams[part] : -1;
                    const bool selected = row.selected == static_cast<int>(part);
                    const bool hot = hotRow && panel.hotPart == static_cast<int>(part) &&
                                     panel.hotKind == PanelHitKind::Segment;
                    const bool pressed = pressedRow && panel.pressedPart == static_cast<int>(part) &&
                                         panel.pressedKind == PanelHitKind::Segment;
                    if (chips) {
                        fillRound(box, 4*s, selected ? paneColor(video, alpha) : withAlpha(D2D1::ColorF(0x30343d), alpha));
                        if (hot || pressed) litFace(box, hot, pressed, alpha, s);
                    } else if (selected) chosenFace(box, hot, alpha, s, video, pressed);
                    else litFace(box, hot, pressed, alpha, s);
                    text(row.options[part], selected ? OverlayTextStyle::BodyBold : OverlayTextStyle::Body, box,
                         withAlpha(selected ? paneInkColor(video) : paneTextColor(video), alpha),
                         DWRITE_TEXT_ALIGNMENT_CENTER, true);
                }
            }
            // In the text's own colour, bold, as Windows' settings title a
            // group: in the accent it read as a link.
            text(row.label, OverlayTextStyle::BodyBold, words, withAlpha(tone->text, alpha),
                 DWRITE_TEXT_ALIGNMENT_LEADING, true);
            if (nameWidth > 0.0F) {
                text(textCut(row.value, OverlayTextStyle::Small, nameWidth, s, false),
                     OverlayTextStyle::TileName, {right - nameWidth, band.y, nameWidth, band.height},
                     dim, switched ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_TRAILING, true);
            }
            break;
        }
        case PanelRowKind::Note: {
            const D2D1_COLOR_F color = row.alert ? withAlpha(kAlert, alpha) : dim;
            if (row.wrapNote) {
                // A note about one video starts with its tag, as the number
                // on its picture: the video's colour, its place in its ink.
                if (row.video >= 0 && row.noteIndent > 0.0F) videoTag(panelNoteTagBox(geometry.row, s), row.video, alpha);
                mediaText(row.label, OverlayTextStyle::Small, panelWrappedNoteTextBox(geometry.row, s, row.noteIndent),
                          kPanelWrappedNoteLineHeight * s, color);
            } else {
                text(row.label, OverlayTextStyle::Small,
                     {geometry.row.x, geometry.row.y + 2.0F * s, geometry.row.width, geometry.row.height - 2.0F * s},
                     color, DWRITE_TEXT_ALIGNMENT_LEADING, true, true);
            }
            break;
        }
        case PanelRowKind::Toggle:
            // A described switch's label has its line over the description.
            rowLabel(row,
                     geometry.label.visible() ? geometry.label
                         : OverlayRect{geometry.row.x, geometry.row.y,
                                       geometry.row.width - geometry.control.width - 12.0F * s, geometry.row.height},
                     row.video >= 0 ? videoLabel : textColor, alpha, s);
            toggleSwitch(geometry.control, row.on, hotRow && row.enabled, alpha, s, row.video, strength);
            break;
        case PanelRowKind::Slider: {
            if (geometry.compact) {
                rowLabel(row, geometry.label, textColor, alpha, s);
            } else {
                // The label short of the value at the line's right end.
                const float valueRoom = row.value.empty() ? 0.0F
                    : measureText(row.value, OverlayTextStyle::Small, s) + 12.0F * s;
                rowLabel(row, {labelLine.x, labelLine.y, std::max(0.0F, labelLine.width - valueRoom), labelLine.height},
                         row.video >= 0 ? videoLabel : textColor, alpha, s);
            }
            text(row.value, OverlayTextStyle::Small, geometry.compact ? geometry.value : labelLine,
                 withAlpha(geometry.compact ? tone->text : tone->dim, rowAlpha),
                 DWRITE_TEXT_ALIGNMENT_TRAILING, true);
            const bool emphasised = row.enabled && (hotRow || panel.dragRow == static_cast<int>(i));
            rail(geometry.control, 8.0F * s, (emphasised ? 6.0F : 4.0F) * s, row.slider01, 0.0F,
                 true, 7.0F * s, rowAlpha, row.video);
            if (geometry.trailing.visible()) {
                button(geometry.trailing, row.trailingOn ? kGlyphMute : kGlyphVolume,
                       row.trailingOn ? L"M" : L"S",
                       hotRow && panel.hotKind == PanelHitKind::Trailing,
                       pressedRow && panel.pressedKind == PanelHitKind::Trailing,
                       row.trailingOn, alpha, s, false, row.video, strength);
            }
            break;
        }
        case PanelRowKind::Equalizer:
            drawEqualizer(row, geometry, hotRow && panel.hotKind == PanelHitKind::Slider ? panel.hotPart : -1,
                          panel.dragRow == static_cast<int>(i) ? panel.dragPart : -1, rowAlpha, s);
            break;
        case PanelRowKind::Choice:
            if (row.words) {
                // Each at the left of its box, half the gap to the word
                // before it in.
                for (std::size_t part = 0; part < geometry.parts.size() && part < row.options.size(); ++part) {
                    const auto& box = geometry.parts[part];
                    const bool selected = row.selected == static_cast<int>(part);
                    const bool hot = row.enabled && hotRow && panel.hotPart == static_cast<int>(part) &&
                                     panel.hotKind == PanelHitKind::Segment;
                    const bool pressed = row.enabled && pressedRow && panel.pressedPart == static_cast<int>(part) &&
                                         panel.pressedKind == PanelHitKind::Segment;
                    const float gap = kPanelWordsGap * 0.5F * s;
                    if (selected) fillRound({box.x + gap, box.bottom() - 3*s, std::max(0.0F, box.width - 2*gap), 2*s},
                                            0, withAlpha(tone->accent, rowAlpha));
                    text(row.options[part], selected ? OverlayTextStyle::BodyBold : OverlayTextStyle::Body,
                         {box.x + gap, box.y, std::max(0.0F, box.width - gap), box.height},
                         withAlpha(selected ? tone->accent : hot && !pressed ? tone->text : tone->dim, rowAlpha),
                         DWRITE_TEXT_ALIGNMENT_LEADING, true);
                }
                text(row.value, OverlayTextStyle::DeckPaneLength, geometry.value, withAlpha(tone->dim, rowAlpha),
                     DWRITE_TEXT_ALIGNMENT_TRAILING, true);
                break;
            }
            if (row.dropDown) {
                // The label as a toggle's; the chosen option in a box with a
                // chevron, lit under the pointer and while its list is open.
                rowLabel(row, geometry.label, row.video >= 0 ? videoLabel : textColor, alpha, s);
                const OverlayRect& box = geometry.control;
                const bool open = pressedRow && panel.pressedKind == PanelHitKind::DropDown;
                const bool hot = row.enabled && hotRow && panel.hotKind == PanelHitKind::DropDown;
                fieldBox(box, hot, open, rowAlpha, s, row.video);
                const PanelMetrics metrics{};
                const float boxPad = metrics.dropDownPad * s;
                const float chevron = metrics.dropDownChevron * s;
                const bool chosen = row.selected >= 0 && static_cast<std::size_t>(row.selected) < row.options.size();
                const float textRoom = std::max(0.0F, box.width - boxPad - chevron);
                text(textCut(chosen ? row.options[static_cast<std::size_t>(row.selected)] : row.value,
                             OverlayTextStyle::Body, textRoom, s, false),
                     OverlayTextStyle::ListName, {box.x + boxPad, box.y, textRoom, box.height},
                     withAlpha(chosen ? tone->text : tone->dim, rowAlpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
                const OverlayRect mark{box.right() - chevron, box.y, chevron - 6.0F * s, box.height};
                const D2D1_COLOR_F ink = withAlpha(open || hot ? tone->text : tone->dim, rowAlpha);
                if (formats_.captionIcon) {
                    text(std::wstring(1, kGlyphChevronDown), OverlayTextStyle::CaptionIcon, mark, ink);
                } else {
                    text(L"\x25BE", OverlayTextStyle::Small, mark, ink, DWRITE_TEXT_ALIGNMENT_CENTER, true);
                }
                if (geometry.trailing.visible()) {
                    quietButton(geometry.trailing, row.enabled && hotRow && panel.hotKind == PanelHitKind::Trailing,
                                row.enabled && pressedRow && panel.pressedKind == PanelHitKind::Trailing, rowAlpha, s, true);
                    text(row.trailingButton, OverlayTextStyle::Body, geometry.trailing, textColor,
                         DWRITE_TEXT_ALIGNMENT_CENTER, true);
                }
                break;
            }
            if (geometry.compact) {
                // The label as a toggle's; the segments in one track, a line
                // of them or a grid, the chosen one as a menu's and the sync
                // panel's, in the colour of the video the row is about.
                rowLabel(row, geometry.label, row.video >= 0 ? videoLabel : textColor, alpha, s);
                if (!geometry.parts.empty()) {
                    const float inset = PanelMetrics{}.compactInset * s;
                    float left = geometry.parts.front().x, top = geometry.parts.front().y;
                    float right = geometry.parts.front().right(), bottom = geometry.parts.front().bottom();
                    for (const auto& box : geometry.parts) {
                        left = std::min(left, box.x);
                        top = std::min(top, box.y);
                        right = std::max(right, box.right());
                        bottom = std::max(bottom, box.bottom());
                    }
                    segmentTrack({left - inset, top - inset, right - left + 2.0F * inset, bottom - top + 2.0F * inset},
                                 rowAlpha, s);
                }
            } else {
                text(row.label, OverlayTextStyle::Small, labelLine, withAlpha(tone->dim, rowAlpha),
                     DWRITE_TEXT_ALIGNMENT_LEADING, true);
            }
            // Apart, the ones not chosen have a button's face; in a track,
            // the track's.
            for (std::size_t part = 0; part < geometry.parts.size() && part < row.options.size(); ++part) {
                const auto& box = geometry.parts[part];
                const bool selected = row.selected == static_cast<int>(part);
                const bool hot = row.enabled && hotRow && panel.hotPart == static_cast<int>(part) &&
                                 panel.hotKind == PanelHitKind::Segment;
                const bool pressed = row.enabled && pressedRow && panel.pressedPart == static_cast<int>(part) &&
                                     panel.pressedKind == PanelHitKind::Segment;
                if (selected) chosenFace(box, hot, rowAlpha, s, row.video, pressed);
                else if (geometry.compact) litFace(box, hot, pressed, rowAlpha, s);
                else quietButton(box, hot, pressed, rowAlpha, s);
                text(row.options[part], OverlayTextStyle::Body, box,
                     selected ? fullFaceInk(row.video, alpha, strength) : textColor, DWRITE_TEXT_ALIGNMENT_CENTER,
                     true);
            }
            break;
        case PanelRowKind::CompactItem: {
            if (row.id == SettingId::EmbyItem) {
                const auto& area = geometry.row;
                const auto& picture = geometry.control;
                const auto ink = withAlpha(tone->text, rowAlpha);
                const auto subdued = withAlpha(tone->dim, rowAlpha);
                if (row.current) fillRound(area, 3*s, paneColor(row.playingPosition, (hotRow ? .16F : .09F)*rowAlpha));
                else if (hotRow) fillRound(area, 3*s, tint(.09F*rowAlpha));
                fillRound(picture, 3*s, rgba(14,17,23,rowAlpha));
                if (!row.tiles.empty()) coverPicture(row.tiles.front().key, picture, .5F, rowAlpha, panel.thumbnails);
                if (row.progress > 0)
                    fillRound({picture.x, picture.bottom() - 3*s, picture.width * std::min(row.progress, 1.0F), 3*s}, 0,
                              paneColor(std::max(0, row.playingPosition), rowAlpha));
                if (row.current) {
                    const OverlayRect mark{picture.x + 3*s, picture.y + 3*s, 18*s, 18*s};
                    fillRound(mark, 9*s, rgba(18,20,25,rowAlpha));
                    deckIcon(DeckIcon::Play, mark, 12*s, paneColor(row.playingPosition,rowAlpha));
                }
                const bool wide = area.width >= 480*s;
                const float left = picture.right() + (wide ? 15 : 9)*s, mid = area.y + area.height/2;
                const float right = area.right() - (row.addAvailable ? 30*s : 3*s);
                const float room = std::max(0.0F, right - left - (wide ? 143*s : 0));
                text(row.label, wide ? OverlayTextStyle::DeckEntry : OverlayTextStyle::ListNameBold,
                     {left, mid - 20*s, room, 20*s}, row.current ? paneColor(row.playingPosition,rowAlpha) : ink,
                     DWRITE_TEXT_ALIGNMENT_LEADING, true);
                std::wstring info = row.number;
                auto duration = panelEntrySecond(row);
                // No room for how much is left beside what it is sorted by.
                if (wide && !row.order.empty() && measureText(duration, OverlayTextStyle::Small, s) > 138*s) duration = panelEntryValue(row);
                const auto& tail = wide ? row.lead : duration;
                if (!tail.empty() && !info.empty()) info += L" \x00B7 ";
                text(info + tail, OverlayTextStyle::TileName, {left, mid, room, 20*s}, subdued, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                if (wide) text(duration, OverlayTextStyle::Small, {right - 140*s, mid - 12*s, 138*s, 24*s},
                               subdued, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
                if (row.addAvailable && !geometry.addParts.empty()) deckIcon(DeckIcon::Plus, geometry.addParts[0], 15*s, hotRow ? ink : subdued);
                fillRound({area.x, area.bottom() - s, area.width, s}, 0, tint(.09F*rowAlpha));
                break;
            }
            fillRound(geometry.row, controlRadius(geometry.row, s), withAlpha(tint(0.03F), rowAlpha));
            litFace(geometry.row, row.enabled && hotRow && !pressedRow, row.enabled && pressedRow, rowAlpha, s);
            const auto& picture = geometry.control;
            fillRound(picture, 6.0F * s, withAlpha(toColor(colorFamily(row.video).deep, 0.94F), rowAlpha));
            ID2D1Bitmap* bitmap = panel.thumbnails && !row.tiles.empty()
                ? bitmapFor(row.tiles.front().key, *panel.thumbnails) : nullptr;
            bool drawn = false;
            if (bitmap && picture.visible()) {
                const auto size = bitmap->GetSize();
                if (size.width > 0.0F && size.height > 0.0F) {
                    const float aspect = panel.thumbnails->drawAspect(row.tiles.front().key, size.width, size.height);
                    const float width = std::min(picture.width, picture.height * aspect), height = width / aspect;
                    const OverlayRect destination{picture.x + (picture.width - width) * 0.5F,
                        picture.y + (picture.height - height) * 0.5F, width, height};
                    context_->DrawBitmap(bitmap, toRect(destination), rowAlpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    drawn = true;
                }
            }
            if (!drawn) {
                text(row.label.substr(0, row.label.find(L' ')), OverlayTextStyle::BodyBold, picture,
                     withAlpha(tone->dim, rowAlpha), DWRITE_TEXT_ALIGNMENT_CENTER, true);
            }
            // One of the videos on the screen, its picture framed in its colour.
            if (row.video >= 0) {
                strokeRound(picture, 6.0F * s, withAlpha(paneColor(row.video), rowAlpha), std::max(1.0F, 2.0F * s));
            }
            const float textX = picture.right() + 12.0F * s;
            const float textWidth = std::max(0.0F, geometry.row.right() - textX - 8.0F * s);
            mediaText(row.label, OverlayTextStyle::Body,
                      {textX, geometry.row.y + 10.0F * s, textWidth, 40.0F * s}, 20.0F * s,
                      row.video >= 0 ? videoLabel : textColor);
            text(row.value, OverlayTextStyle::Small,
                 {textX, geometry.row.y + 54.0F * s, textWidth, 20.0F * s},
                 row.on && !litLine ? withAlpha(tone->accent, rowAlpha) : smallWords, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            break;
        }
        case PanelRowKind::Item: {
            if (panelBrowserEntry(row)) {
                const auto action = panelEntryClosesVideo(row) ? PanelHitKind::Trailing : PanelHitKind::Add;
                const bool onAdd = row.enabled && hotRow && panel.hotKind == action;
                const bool addDown = row.enabled && pressedRow && panel.pressedKind == action;
                drawEntry(row, geometry.row, row.enabled && hotRow, row.enabled && pressedRow && !addDown, onAdd, addDown,
                          alpha, strength, s, panel.tileTimeMs);
                break;
            }
            if (row.id == SettingId::SubtitleLine) {
                const int video = std::max(0, row.video);
                const auto& line = geometry.row;
                const OverlayRect background{line.x - 5*s, line.y, line.width + 10*s, line.height};
                if (row.current) {
                    fillRound(background, 0, paneColor(video, .095F * alpha));
                    fillRound({background.x, background.y, 3*s, background.height}, 0, paneColor(video, alpha));
                } else if (hotRow || pressedRow) fillRound(background, 0, rgba(41,45,52,alpha));
                auto room = line;
                if ((hotRow || pressedRow) && !geometry.addParts.empty()) {
                    const auto& align = geometry.addParts.front();
                    const OverlayRect button{align.x, align.y + (align.height - 26*s)/2, align.width - 7*s, 26*s};
                    const bool over = hotRow && panel.hotKind == PanelHitKind::Add;
                    fillRound(button, 4*s, over ? rgba(82,89,103,alpha) : rgba(65,71,81,alpha));
                    text(L"Align", OverlayTextStyle::Small, button, withAlpha(kText, rowAlpha), DWRITE_TEXT_ALIGNMENT_CENTER, true);
                    room.width -= align.width;
                }
                const auto places = panelTimedLine(room, row.leadWidth, s);
                const auto accent = paneColor(video, rowAlpha);
                text(row.lead, OverlayTextStyle::Small, places.time, row.current ? accent : withAlpha(kTextDim, rowAlpha),
                     DWRITE_TEXT_ALIGNMENT_LEADING, true);
                const auto shade = row.current ? accent : textColor;
                const auto style = row.current ? OverlayTextStyle::BodyBold : OverlayTextStyle::Body;
                if (!row.value.empty()) {
                    text(row.label, style, places.first, shade, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                    text(row.value, style, places.second, shade, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                } else if (measureText(row.label, style, s) > places.text.width) {
                    const float step = 17*s;
                    mediaText(row.label, style, {places.text.x, places.text.y + (places.text.height - 2*step)/2,
                                                places.text.width, 2*step}, step, shade);
                } else text(row.label, style, places.text, shade, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                break;
            }
            litFace(geometry.row, row.enabled && hotRow && !pressedRow, row.enabled && pressedRow, alpha, s);
            // The item being played: the tag of the video playing it before
            // its name, as the video sets name theirs; one with no video's
            // place known is marked as being played at all, a bar at its left.
            // A search result about one video has its tag the same way.
            const bool playedTag = row.current && row.playingPosition >= 0;
            const bool tagged = playedTag || (row.videoTag && row.video >= 0);
            const bool timed = row.leadWidth > 0.0F;
            if (row.current && !playedTag) currentMark(geometry.row, timed ? row.video : row.playingPosition, alpha, s);
            if (timed) {
                // The subtitle browser's: the time in its column, then the
                // line; on a row of two lines its two rows of text, or one
                // too long for the width wrapped over both.
                const auto boxes = panelTimedLine(geometry.row, row.leadWidth, s);
                const bool split = row.twoLine &&
                    (!row.value.empty() || measureText(row.label, OverlayTextStyle::Body, s) > boxes.text.width);
                const D2D1_COLOR_F color = row.current ? withAlpha(paneTextColor(row.video), rowAlpha) : textColor;
                text(row.lead, OverlayTextStyle::Small,
                     split ? OverlayRect{boxes.time.x, boxes.first.y, boxes.time.width, boxes.first.height} : boxes.time,
                     smallWords, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
                if (!split) {
                    text(row.label, OverlayTextStyle::Body, boxes.text, color, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                } else if (row.value.empty()) {
                    // Lines of exactly the two boxes' height: at the font's
                    // own the tops of a third showed under the second.
                    mediaText(row.label, OverlayTextStyle::Body,
                              {boxes.first.x, boxes.first.y, boxes.first.width, boxes.second.bottom() - boxes.first.y},
                              kPanelTimedLineHeight * s, color);
                } else {
                    text(row.label, OverlayTextStyle::Body, boxes.first, color, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                    text(row.value, OverlayTextStyle::Body, boxes.second, color, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                }
                break;
            }
            const float labelLeft = geometry.row.x + (tagged ? 8.0F + kPanelLabelTagSpace : 8.0F) * s;
            if (tagged) {
                videoTag(panelLabelTagBox({geometry.row.x + 8.0F * s, geometry.row.y, kPanelNoteTagWidth * s,
                                           geometry.row.height}, s),
                         playedTag ? row.playingPosition : row.video, alpha, strength);
            }
            const float available = geometry.row.width;
            const float valueWidth = row.value.empty() ? 0.0F : std::min(
                available * 0.5F, measureText(row.value, OverlayTextStyle::Small, s) + 8.0F * s);
            const OverlayRect labelBox{labelLeft, geometry.row.y,
                                       std::max(0.0F, geometry.row.right() - valueWidth - 12.0F * s - labelLeft),
                                       geometry.row.height};
            const std::wstring step = L" \x203A ";
            const std::size_t last = row.crumb ? row.label.rfind(step) : std::wstring::npos;
            if (last != std::wstring::npos) {
                // A search result's path: the way to the setting dim, the
                // setting itself bright, as a crumb header's.
                const std::wstring way = row.label.substr(0, last + step.size());
                const float wayWidth = std::min(labelBox.width, measureText(way, OverlayTextStyle::Body, s));
                text(way, OverlayTextStyle::Body, labelBox, withAlpha(tone->dim, rowAlpha),
                     DWRITE_TEXT_ALIGNMENT_LEADING, true);
                text(row.label.substr(last + step.size()), OverlayTextStyle::Body,
                     {labelBox.x + wayWidth, labelBox.y, std::max(0.0F, labelBox.width - wayWidth), labelBox.height},
                     textColor, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            } else {
                text(row.label, OverlayTextStyle::Body, labelBox,
                     row.current && !playedTag ? withAlpha(paneTextColor(row.playingPosition), rowAlpha) : textColor,
                     DWRITE_TEXT_ALIGNMENT_LEADING, true);
            }
            text(row.value, OverlayTextStyle::Small,
                 {geometry.row.right() - valueWidth - 8.0F * s, geometry.row.y, valueWidth, geometry.row.height},
                 smallWords, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
            break;
        }
        case PanelRowKind::Tiles:
            // The shelf's title at their left, on the first of its lines.
            if (i > 0 && rows[i - 1].beside > 0.0F && framed) {
                mediaText(rows[i - 1].label, OverlayTextStyle::DeckShelf,
                          {layout.header.x + 16.0F * s, geometry.row.y, kShelfTitle * s, geometry.row.height},
                          kShelfTitleLine * s, withAlpha(tone->text, alpha));
            }
            for (std::size_t part = 0; part < geometry.parts.size() && part < row.options.size(); ++part) {
                const int name = static_cast<int>(part);
                const bool at = row.enabled && hotRow && panel.hotPart == name;
                const bool down = row.enabled && pressedRow && panel.pressedPart == name;
                drawTile(row, part, geometry.parts[part], part < geometry.addParts.size() ? geometry.addParts[part] : OverlayRect{},
                         at && (panel.hotKind == PanelHitKind::Tile || panel.hotKind == PanelHitKind::Add),
                         down && panel.pressedKind == PanelHitKind::Tile, at && panel.hotKind == PanelHitKind::Add,
                         down && panel.pressedKind == PanelHitKind::Add, alpha, strength, s, panel.thumbnails,
                         panel.tileTimeMs);
            }
            break;
        case PanelRowKind::Shortcut: {
            // The action's name, bold once its keys are not the defaults;
            // its keys in boxes at the right, a free one a dim "+", the one
            // waiting for a key press in the accent, asking for it.
            const float labelRight = geometry.parts.empty() ? geometry.row.right()
                                                            : geometry.parts.front().x - 12.0F * s;
            text(row.label, row.on ? OverlayTextStyle::BodyBold : OverlayTextStyle::Body,
                 {geometry.row.x, geometry.row.y, std::max(0.0F, labelRight - geometry.row.x), geometry.row.height},
                 row.on ? withAlpha(tone->accent, rowAlpha) : textColor, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            for (std::size_t part = 0; part < geometry.parts.size() && part < row.options.size(); ++part) {
                const auto& box = geometry.parts[part];
                const bool waiting = row.selected == static_cast<int>(part);
                const bool free = row.options[part].empty();
                const bool hot = row.enabled && hotRow && panel.hotPart == static_cast<int>(part) &&
                                 panel.hotKind == PanelHitKind::Button;
                const bool pressed = row.enabled && pressedRow && panel.pressedPart == static_cast<int>(part) &&
                                     panel.pressedKind == PanelHitKind::Button;
                // A key is a button; the one waiting is chosen; a free one
                // is an outline for a key to go in.
                if (waiting) {
                    chosenFace(box, hot, rowAlpha, s, -1, pressed);
                } else if (free) {
                    litFace(box, hot, pressed, rowAlpha, s);
                    strokeRound(box, controlRadius(box, s), withAlpha(tint(hot ? 0.30F : 0.14F), rowAlpha),
                                std::max(1.0F, s));
                } else {
                    quietButton(box, hot, pressed, rowAlpha, s);
                }
                text(waiting ? std::wstring(L"Press a key") : free ? std::wstring(L"+") : row.options[part],
                     OverlayTextStyle::Small, box,
                     waiting ? fullFaceInk(-1, alpha, strength) : free ? withAlpha(tone->dim, rowAlpha) : textColor,
                     DWRITE_TEXT_ALIGNMENT_CENTER, true);
            }
            break;
        }
        case PanelRowKind::Buttons:
            if (row.toolbar) {
                toolbarTiles(i);
                break;
            }
            if (row.spinBox) {
                // The label as a toggle's; the value in a box as a drop-down's,
                // its arrows in a column at the box's right end, each lit under
                // the pointer and while pressed, and dimmed at its end.
                OverlayRect label = geometry.label;
                if (!row.lead.empty()) {
                    const float width = measureText(row.lead, OverlayTextStyle::Small, s) + 4.0F * s;
                    if (label.width >= width + 110.0F * s) {
                        text(row.lead, OverlayTextStyle::Small, {label.right() - width, label.y, width, label.height},
                             withAlpha(tone->dim, rowAlpha), DWRITE_TEXT_ALIGNMENT_TRAILING, true);
                        label.width -= width + 8.0F * s;
                    }
                }
                rowLabel(row, label, row.video >= 0 ? videoLabel : textColor, alpha, s);
                const OverlayRect& box = geometry.control;
                const bool typing = row.field.focused;
                const bool hot = row.enabled && hotRow &&
                                 (panel.hotKind == PanelHitKind::Button || panel.hotKind == PanelHitKind::Field);
                const float line = std::max(1.0F, s);
                // Typed into, it is ringed in the accent, as a text box is.
                fieldBox(box, hot, typing, rowAlpha, s, row.video);
                const float boxPad = PanelMetrics{}.dropDownPad * s;
                const OverlayRect number{geometry.value.x + boxPad, geometry.value.y,
                                         std::max(0.0F, geometry.value.width - boxPad), geometry.value.height};
                if (typing) {
                    // The digits typed, what is chosen of them lit and the
                    // caret among them, then the value's unit, not typed.
                    const TextFieldState& edit = row.field.edit;
                    const auto widthOf = [&](std::size_t count) {
                        return count == 0 ? 0.0F
                            : measureText(edit.text.substr(0, std::min(count, edit.text.size())), OverlayTextStyle::Body, s);
                    };
                    const float middle = number.y + number.height * 0.5F;
                    const float digits = widthOf(edit.text.size());
                    context_->PushAxisAlignedClip(toRect(number), D2D1_ANTIALIAS_MODE_ALIASED);
                    if (textFieldHasSelection(edit)) {
                        const float from = widthOf(textFieldSelectionStart(edit));
                        const float to = widthOf(textFieldSelectionEnd(edit));
                        fillRound({number.x + from, middle - 10.0F * s, std::max(0.0F, to - from), 20.0F * s}, 3.0F * s,
                                  withAlpha(tone->selection, rowAlpha));
                    }
                    text(edit.text, OverlayTextStyle::Body, {number.x, number.y, digits + 8.0F * s, number.height},
                         textColor, DWRITE_TEXT_ALIGNMENT_LEADING);
                    const std::size_t unit = row.value.find_first_not_of(L"0123456789");
                    if (unit != std::wstring::npos) {
                        text(row.value.substr(unit), OverlayTextStyle::Body,
                             {number.x + digits, number.y, std::max(0.0F, number.width - digits), number.height},
                             withAlpha(tone->dim, rowAlpha), DWRITE_TEXT_ALIGNMENT_LEADING);
                    }
                    if (row.field.caretShown) {
                        fillRound({number.x + widthOf(edit.caret), middle - 9.0F * s, panelTextFieldCaretWidth(s),
                                   18.0F * s},
                                  0.0F, textColor);
                    }
                    context_->PopAxisAlignedClip();
                } else {
                    text(row.value, OverlayTextStyle::Body, number, textColor, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                }
                if (geometry.parts.size() >= 2) {
                    fillRound({geometry.parts[0].x, box.y + line, line, std::max(0.0F, box.height - 2.0F * line)}, 0.0F,
                              withAlpha(tint(0.14F), rowAlpha));
                    for (std::size_t part = 0; part < 2; ++part) {
                        const auto& arrow = geometry.parts[part];
                        const bool live = row.enabled && (part == 0 ? row.slider01 < 1.0F : row.slider01 > 0.0F);
                        const bool lit = live && hot && panel.hotPart == static_cast<int>(part);
                        const bool pressed = live && pressedRow && panel.pressedKind == PanelHitKind::Button &&
                                             panel.pressedPart == static_cast<int>(part);
                        if (lit || pressed) {
                            // Inside the box's frame and its rounded corners.
                            fillRound({arrow.x + line, arrow.y + (part == 0 ? line : 0.0F),
                                       std::max(0.0F, arrow.width - 2.0F * line), std::max(0.0F, arrow.height - line)},
                                      4.0F * s, withAlpha(tint(pressed ? kLinePressed : kLineHot), rowAlpha));
                        }
                        const D2D1_COLOR_F ink = !live ? withAlpha(tone->dim, rowAlpha * 0.35F)
                                                       : withAlpha(lit || pressed ? tone->text : tone->dim, rowAlpha);
                        if (formats_.captionIcon) {
                            text(std::wstring(1, part == 0 ? kGlyphChevronUp : kGlyphChevronDown),
                                 OverlayTextStyle::CaptionIcon, arrow, ink);
                        } else {
                            text(part == 0 ? L"\x25B4" : L"\x25BE", OverlayTextStyle::Small, arrow, ink,
                                 DWRITE_TEXT_ALIGNMENT_CENTER, true);
                        }
                    }
                }
                break;
            }
            if (geometry.compact) {
                // The label as a toggle's, the value beside the buttons or at
                // the label line's end, each button its caption's width.
                rowLabel(row, geometry.label, row.video >= 0 ? videoLabel : textColor, alpha, s);
                text(row.value, OverlayTextStyle::Small, geometry.value, withAlpha(tone->dim, rowAlpha),
                     DWRITE_TEXT_ALIGNMENT_TRAILING, true);
            } else if (!row.label.empty()) {
                text(row.label, OverlayTextStyle::Small, labelLine,
                     row.video >= 0 ? videoLabel : withAlpha(tone->dim, rowAlpha), DWRITE_TEXT_ALIGNMENT_LEADING, true);
                text(row.value, OverlayTextStyle::Small, labelLine, withAlpha(tone->dim, rowAlpha),
                     DWRITE_TEXT_ALIGNMENT_TRAILING, true);
            }
            // Compact or not, the same buttons: a form's own in the accent,
            // one that is on chosen, the rest with a button's face -- edged
            // on a compact row.
            for (std::size_t part = 0; part < geometry.parts.size() && part < row.options.size(); ++part) {
                const auto& box = geometry.parts[part];
                if (!box.visible()) continue;
                const bool hot = row.enabled && hotRow && panel.hotPart == static_cast<int>(part) &&
                                 panel.hotKind == PanelHitKind::Button;
                const bool pressed = row.enabled && pressedRow && panel.pressedPart == static_cast<int>(part) &&
                                     panel.pressedKind == PanelHitKind::Button;
                if (geometry.stepper) {
                    if (hot || pressed || part != 1)
                        fillRound(box, 4*s, tint((pressed ? .20F : hot ? .14F : .08F)*rowAlpha));
                    text(part == 1 ? row.value : part == 0 ? L"−" : L"+", OverlayTextStyle::Body, box, textColor,
                         DWRITE_TEXT_ALIGNMENT_CENTER, true);
                    continue;
                }
                const bool accent = row.primary || row.accentPart == static_cast<int>(part);
                const bool on = !accent && part < row.buttonsOn.size() && row.buttonsOn[part];
                if (accent) primaryButton(box, hot, pressed, rowAlpha, s);
                else if (on) chosenFace(box, hot, rowAlpha, s, -1, pressed);
                else quietButton(box, hot, pressed, rowAlpha, s, geometry.compact);
                text(row.options[part], OverlayTextStyle::Body, box,
                     accent || on ? fullFaceInk(-1, alpha, strength) : textColor,
                     DWRITE_TEXT_ALIGNMENT_CENTER, true);
            }
            break;
        }
    }
    context_->PopAxisAlignedClip();
    // The keyboard's ring, over whatever it is round: a control's scrolls
    // out of sight with the rows, a page name's does not.
    if (panel.ring.box.visible()) {
        if (panel.ring.withRows) {
            context_->PushAxisAlignedClip(toRect(shown), D2D1_ANTIALIAS_MODE_ALIASED);
        }
        focusRing(panel.ring, alpha, s);
        if (panel.ring.withRows) context_->PopAxisAlignedClip();
    }
    // The scrollbar: a thin thumb that widens under the pointer or a drag; the
    // sheet's on a track of its own.
    const OverlayRect thumb = panelScrollThumb(layout, s);
    if (thumb.visible()) {
        const bool held = panel.scrollbarHot || panel.scrollbarDragging;
        float markRight = layout.sheet.right() - 3.0F * s;
        if (framed) {
            markRight = layout.sheet.right() - 2.0F * s;
            const float width = (held ? 8.0F : 4.0F) * s;
            const float left = layout.sheet.right() - 7.0F * s - width * 0.5F;
            fillRound({left, layout.scrollbar.y, width, layout.scrollbar.height}, 0.0F,
                      withAlpha(toColor(tone->family.raised), alpha));
            fillRound({left, thumb.y, width, thumb.height}, width * 0.5F,
                      withAlpha(tone->dim, (held ? 0.95F : 0.62F) * alpha));
        } else {
            scrollThumb(markRight, thumb.y, thumb.height, held, alpha, s);
        }
        // The videos being played, where the list shows them: a tick wider
        // than the thumb, over it, in each one's colour; those of one row
        // share the tick side by side.
        const auto& marks = panel.scrollMarks;
        const float tickWidth = 10.0F * s, tickHeight = 4.0F * s;
        const float tickLeft = markRight - tickWidth;
        for (std::size_t first = 0; first < marks.size();) {
            std::size_t end = first + 1;
            while (end < marks.size() && marks[end].y == marks[first].y) ++end;
            const float share = tickWidth / static_cast<float>(end - first);
            for (std::size_t i = first; i < end; ++i) {
                fillRound({tickLeft + share * static_cast<float>(i - first), marks[i].y - tickHeight * 0.5F, share,
                           tickHeight}, framed ? 0.0F : std::min(share, tickHeight) * 0.5F,
                          withAlpha(paneColor(marks[i].position), alpha));
            }
            first = end;
        }
    }
}

void Overlay::drawEmptyHint(const OverlayScene& scene) {
    if (!scene.showEmptyHint) return;
    const float s = scene.scale;
    const auto& hint = scene.emptyHint;
    const float alpha = std::clamp(scene.emptyButtonsAlpha, 0.0F, 1.0F);
    if (alpha <= 0) return;
    const auto ink = withAlpha(kText, alpha), dim = withAlpha(kTextDim, alpha);
    const auto& caption = scene.caption;
    const float cy = caption.row.height / 2;
    if (caption.title.width >= 18*s) {
        for (int q = 0; q < 4; ++q)
            fillRound({(12 + q%2*8)*s, cy + (q/2*8-7)*s, 6*s, 6*s}, 1.3F*s,
                      q == 0 ? paneColor(0, alpha) : rgba(228,230,236,alpha));
        if (caption.title.width >= 90*s)
            text(L"QuadDeck", OverlayTextStyle::BodyBold, {35*s, 0, 76*s, caption.row.height},
                 ink, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    }
    if (hint.tabs.front().y == 0 && hint.tabs.front().visible())
        fillRound({115*s, cy-9*s, s, 18*s}, 0, rgba(57,60,67,alpha));
    constexpr std::array icons{DeckIcon::Library, DeckIcon::Folder, DeckIcon::Sets, DeckIcon::Subtitles};
    static_assert(icons.size() == kSheetFaces.size());
    for (std::size_t i = 0; i < kSheetFaces.size(); ++i) {
        const auto& tab = hint.tabs[i];
        if (!tab.visible()) continue;
        const bool hot = scene.hotEmptyTab == static_cast<int>(i);
        if (hot) fillRound({tab.x+2*s,tab.y+3*s,tab.width-4*s,tab.height-6*s},4*s,
                           tint(alpha*(scene.pressedEmptyTab == static_cast<int>(i) ? .18F : .08F)));
        if (!hint.compact) text(sheetFaceName(kSheetFaces[i]), OverlayTextStyle::Body, tab, hot ? ink : dim,
                                DWRITE_TEXT_ALIGNMENT_CENTER, true);
        else if (i) deckIcon(icons[i], tab, std::min(tab.width, 16*s), hot ? ink : dim);
        else embyLogo({tab.x+(tab.width-18*s)/2,tab.y+(tab.height-18*s)/2,18*s,18*s},alpha);
    }
    if (!scene.captionTitle.empty() && scene.height > hint.header.height + 96*s)
        text(scene.captionTitle, OverlayTextStyle::Small, {8*s, scene.height-28*s, scene.width-16*s, 26*s}, ink,
             DWRITE_TEXT_ALIGNMENT_CENTER, true);
    if (hint.folder.visible()) deckIcon(DeckIcon::Folder, hint.folder, 41*s, rgba(167,176,190,alpha));
    if (hint.title.visible()) text(L"Drop videos here", OverlayTextStyle::Title, hint.title, ink,
                                   DWRITE_TEXT_ALIGNMENT_CENTER, true);
    const auto button = [&](const OverlayRect& box, bool emby, bool hot, bool down, const std::wstring& key) {
        if (!box.visible()) return;
        fillRound(box, 5*s, down ? rgba(65,71,81,alpha) : hot ? rgba(58,63,73,alpha) : rgba(48,52,61,alpha));
        const float size = std::min({(emby ? 19 : 17)*s, box.width, box.height});
        const bool iconOnly = box.width < 94*s;
        const OverlayRect icon{box.x+(iconOnly ? box.width/2 : 17*s)-size/2, box.y+(box.height-size)/2, size, size};
        if (emby) embyLogo(icon,alpha);
        else deckIcon(DeckIcon::Folder,icon,size,ink);
        if (iconOnly) return;
        const auto label = emby ? L"Open Emby" : L"Open file";
        const float room = box.width - 39*s;
        const float keyWidth = measureText(key, OverlayTextStyle::Small, s);
        const float gap = 3*s;
        const auto style = measureText(label, OverlayTextStyle::Body, s) + gap + keyWidth <= room ?
            OverlayTextStyle::Body : OverlayTextStyle::Small;
        const bool hasKey = !key.empty() && measureText(label, style, s) + gap + keyWidth <= room;
        const float labelWidth = hasKey ? room - keyWidth - gap : room;
        text(label, style, {box.x+30*s,box.y,labelWidth,box.height}, ink, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        if (hasKey) text(key, OverlayTextStyle::Small, {box.x+30*s,box.y,room,box.height}, dim,
                         DWRITE_TEXT_ALIGNMENT_TRAILING, true);
    };
    button(hint.open,false,scene.emptyOpenHot,scene.emptyOpenPressed,scene.emptyFileKey);
    button(hint.emby,true,scene.emptyEmbyHot,scene.emptyEmbyPressed,scene.emptyEmbyKey);
}

// ---------------------------------------------------------------------------
// Browser tiles

namespace {

constexpr int kDecodesPerFrame = 6;
constexpr std::size_t kBitmapsKept = 160;
constexpr std::size_t kBitmapsLimit = 220;
// A picture past these is refused before a pixel of it is decoded: a
// server's original poster or 4K backdrop passes, a few kilobytes that
// say they are 16384 x 16384 do not.
constexpr UINT kPictureSideLimit = 8192;
constexpr std::uint64_t kPicturePixelLimit = 8192ULL * 4096ULL;

bool pictureSizeAllowed(UINT width, UINT height) {
    return width > 0 && height > 0 && width <= kPictureSideLimit && height <= kPictureSideLimit &&
           static_cast<std::uint64_t>(width) * height <= kPicturePixelLimit;
}

// The widest a picture is drawn, which its key names: what the browser
// asked the server for, or a local thumbnail's width. 0 for a key that
// names none.
UINT pictureWidthOf(const std::string& key) {
    if (const auto local = parseLocalThumbnailKey(key)) return static_cast<UINT>(local->width);
    if (const auto server = emby::parseImageKey(key)) return static_cast<UINT>(std::max(0, server->width));
    return 0;
}

}  // namespace

ID2D1Bitmap* Overlay::bitmapFor(const std::string& key, const ThumbnailCache& cache) {
    if (key.empty() || !context_) return nullptr;
    if (const auto found = bitmaps_.find(key); found != bitmaps_.end()) {
        found->second.used = frame_;
        return found->second.bitmap.Get();
    }
    if (!wic_ || decodesThisFrame_ >= kDecodesPerFrame) return nullptr;
    const auto bytes = cache.find(key);
    if (!bytes || bytes->empty()) return nullptr;  // not fetched yet, or nothing to show
    ++decodesThisFrame_;
    CachedBitmap entry;
    entry.used = frame_;
    Microsoft::WRL::ComPtr<IWICStream> stream;
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    UINT width = 0;
    UINT height = 0;
    // The bytes outlive the stream: the decode finishes inside this call and
    // CreateBitmapFromWicBitmap copies the pixels. The size is read from the
    // header, before anything is decoded.
    if (SUCCEEDED(wic_->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromMemory(
            const_cast<BYTE*>(reinterpret_cast<const BYTE*>(bytes->data())), static_cast<DWORD>(bytes->size()))) &&
        SUCCEEDED(wic_->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&width, &height)) &&
        pictureSizeAllowed(width, height)) {
        // No wider than its key asked for: a server that sends its original
        // rather than the size asked for costs the memory one that does as
        // asked would. Never made larger.
        const UINT target = pictureWidthOf(key);
        UINT drawnWidth = width;
        UINT drawnHeight = height;
        if (target > 0 && width > target) {
            drawnWidth = target;
            drawnHeight = std::max<UINT>(1, static_cast<UINT>(std::lround(static_cast<double>(height) * target / width)));
        }
        const UINT largest = context_->GetMaximumBitmapSize();
        if (drawnWidth <= largest && drawnHeight <= largest &&
            SUCCEEDED(wic_->CreateFormatConverter(&converter)) &&
            SUCCEEDED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                            nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) {
            // Scaled after the conversion, so edges blend premultiplied.
            Microsoft::WRL::ComPtr<IWICBitmapSource> source = converter;
            if (drawnWidth != width) {
                Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
                if (SUCCEEDED(wic_->CreateBitmapScaler(&scaler)) &&
                    SUCCEEDED(scaler->Initialize(converter.Get(), drawnWidth, drawnHeight,
                                                 WICBitmapInterpolationModeFant))) {
                    source = scaler;
                } else {
                    source.Reset();
                }
            }
            if (source && FAILED(context_->CreateBitmapFromWicBitmap(source.Get(), nullptr, &entry.bitmap))) {
                entry.bitmap.Reset();
            }
            if (entry.bitmap) {
                const D2D1_SIZE_U pixels = entry.bitmap->GetPixelSize();
                entry.bytes = static_cast<std::size_t>(pixels.width) * pixels.height * 4;
            }
        }
    }
    // A failure or a refusal is remembered too, so the same bytes are not
    // tried every frame.
    ID2D1Bitmap* result = entry.bitmap.Get();
    bitmaps_[key] = std::move(entry);
    return result;
}

void Overlay::trimBitmaps() {
    std::size_t bytes = 0;
    for (const auto& entry : bitmaps_) bytes += entry.second.bytes;
    const bool tooMany = bitmaps_.size() > kBitmapsLimit;
    if (!tooMany && bytes <= kBitmapBudget) return;
    std::vector<std::pair<std::uint64_t, decltype(bitmaps_)::iterator>> byAge;
    byAge.reserve(bitmaps_.size());
    for (auto entry = bitmaps_.begin(); entry != bitmaps_.end(); ++entry) byAge.emplace_back(entry->second.used, entry);
    std::sort(byAge.begin(), byAge.end(), [](const auto& left, const auto& right) { return left.first < right.first; });
    for (const auto& [used, entry] : byAge) {
        // What this frame drew stays, past the budget or not: it would only
        // be decoded again next frame.
        if (used == frame_) break;
        if (!(tooMany && bitmaps_.size() > kBitmapsKept) && bytes <= kBitmapBudget) break;
        bytes -= entry->second.bytes;
        bitmaps_.erase(entry);
    }
}

void Overlay::coverPicture(const std::string& key, const OverlayRect& box, float top, float alpha, const ThumbnailCache* cache) {
    if (!box.visible()) return;
    fillRound(box, 0.0F, withAlpha(toColor(tone->family.raised), alpha));
    ID2D1Bitmap* bitmap = cache ? bitmapFor(key, *cache) : nullptr;
    if (!bitmap) return;
    const D2D1_SIZE_F size = bitmap->GetSize();
    if (size.width <= 0.0F || size.height <= 0.0F) return;
    // A video's own picture in the video's shape (pictureDrawAspect).
    const float aspect = cache->drawAspect(key, size.width, size.height);
    const float shape = box.width / box.height;
    const float wide = shape < aspect ? size.width * shape / aspect : size.width;
    const float high = shape < aspect ? size.height : size.height * aspect / shape;
    const float x = (size.width - wide) * 0.5F, y = (size.height - high) * top;
    context_->DrawBitmap(bitmap, toRect(box), alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                         D2D1::RectF(x, y, x + wide, y + high));
}

void Overlay::drawMediaDetail(const PanelRow& row, const PanelRowGeometry& rowGeometry,
                              int hotPart, int pressedPart, float alpha, float s,
                              const ThumbnailCache* cache) {
    const auto& detail = row.mediaDetail;
    const auto& geometry = rowGeometry.mediaDetail;
    if (detail.compactActions) {
        drawTitlePage(row, geometry, hotPart, pressedPart, alpha, s, cache);
        return;
    }
    // A person's page.
    coverPicture(detail.posterKey, geometry.poster, 0.0F, alpha, cache);
    if (!(cache && bitmapFor(detail.posterKey, *cache)) && !detail.title.empty()) {
        std::wstring initial(1, detail.title.front());
        if (initial[0] >= 0xD800 && initial[0] <= 0xDBFF && detail.title.size() > 1) initial += detail.title[1];
        text(initial, OverlayTextStyle::DeckTitle56, geometry.poster, withAlpha(tone->muted, alpha));
    }
    mediaText(detail.metadata, OverlayTextStyle::DeckLength, geometry.metadata, kPanelOverviewLine * s, withAlpha(tone->dim, alpha));
    mediaText(detail.overview, OverlayTextStyle::DeckLength, geometry.overview, kPanelOverviewLine * s, withAlpha(tone->text, alpha));
    if (row.options.size() > 2) {
        toolbarTile(geometry.actions[2], row.options[2], std::wstring(), false, hotPart == 2, pressedPart == 2, alpha, 1.0F, s);
    }
}

// A film's or a series' page (panelTitlePageLayout).
void Overlay::drawTitlePage(const PanelRow& row, const PanelMediaDetailGeometry& geometry, int hotPart, int pressedPart,
                            float alpha, float s, const ThumbnailCache* cache) {
    const auto& detail = row.mediaDetail;
    const D2D1_COLOR_F words = withAlpha(tone->text, alpha), quiet = withAlpha(tone->dim, alpha);
    if (geometry.picture.visible()) {
        const auto& picture = geometry.picture;
        coverPicture(detail.backdropKey, picture, .5F, .84F*alpha, cache);
        const D2D1_GRADIENT_STOP stops[] = {
            {0, withAlpha(tone->ground, alpha)}, {.36F, withAlpha(tone->ground, .9F*alpha)}, {1, withAlpha(tone->ground, 0)}};
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> collection;
        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> fade;
        if (SUCCEEDED(context_->CreateGradientStopCollection(stops, 3, &collection)) &&
            SUCCEEDED(context_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(picture.x, 0), D2D1::Point2F(picture.right(), 0)),
                collection.Get(), &fade))) {
            context_->FillRectangle(toRect(picture), fade.Get());
            fade->SetStartPoint(D2D1::Point2F(0, picture.bottom()));
            fade->SetEndPoint(D2D1::Point2F(0, picture.y + picture.height*.62F));
            context_->FillRectangle(toRect(picture), fade.Get());
        }
    }
    if (geometry.poster.visible()) {
        fillRound(geometry.poster, 4*s, tint(.07F*alpha));
        coverPicture(detail.posterKey, geometry.poster, .5F, alpha, cache);
    }
    const auto style = !geometry.stacked ? OverlayTextStyle::DeckHeading :
                       geometry.title.height < 23*s ? OverlayTextStyle::BodyBold : OverlayTextStyle::DeckEntry;
    text(detail.title, style, geometry.title, words, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    auto facts = geometry.metadata;
    if (geometry.original.visible()) {
        const auto& original = geometry.original;
        const float rating = detail.rating.empty() ? 0.0F : measureText(detail.rating, OverlayTextStyle::BodyBold, s) + 20*s;
        const float room = std::max(0.0F, original.width*(geometry.stacked ? 1.0F : .62F) - rating);
        const float name = detail.original.empty() ? 0.0F : std::min(room, measureText(detail.original, OverlayTextStyle::Body, s) + 12*s);
        if (name > 0) text(detail.original, OverlayTextStyle::Body, {original.x, original.y, name, original.height},
                           quiet, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        if (rating > 0) text(L"\x2605 " + detail.rating, OverlayTextStyle::BodyBold,
                             {original.x + name, original.y, rating, original.height}, rgba(239,192,98,alpha),
                             DWRITE_TEXT_ALIGNMENT_LEADING, true);
        if (!geometry.stacked) {
            facts.x += name + rating + 10*s;
            facts.width = std::max(0.0F, geometry.metadata.right() - facts.x);
        }
    }
    if (geometry.stacked && facts.height >= 38*s) {
        text(detail.metadata, OverlayTextStyle::Small, {facts.x, facts.y, facts.width, 19*s}, quiet,
             DWRITE_TEXT_ALIGNMENT_LEADING, true);
        text(detail.genres, OverlayTextStyle::Small, {facts.x, facts.y + 19*s, facts.width, 19*s}, quiet,
             DWRITE_TEXT_ALIGNMENT_LEADING, true);
    } else {
        auto line = detail.metadata;
        if (!line.empty() && !detail.genres.empty()) line += L"   ";
        text(line + detail.genres, OverlayTextStyle::Small, facts, quiet, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    }
    mediaText(detail.overview, OverlayTextStyle::Body, geometry.overview, 19*s, words);
    mediaText(detail.mediaInfo, OverlayTextStyle::DeckNote, geometry.mediaInfo, 20*s, quiet);
    for (std::size_t part = 0; part < geometry.actions.size() && part < row.options.size(); ++part) {
        const auto& box = geometry.actions[part];
        if (!box.visible() || row.options[part].empty()) continue;
        const bool hot = hotPart == static_cast<int>(part), pressed = pressedPart == static_cast<int>(part);
        if (part == 0) {
            playBlock(detail, row.options[part], box, hot, pressed, alpha, s);
            continue;
        }
        const bool lit = (part == 5 && row.on) || (part == 6 && detail.watched);
        const auto ink = lit ? withAlpha(tone->accent, alpha) : words;
        fillRound(box, 4*s, pressed || lit ? rgba(65,71,84,alpha) : hot ? rgba(55,61,72,alpha) : rgba(43,47,55,alpha));
        if (part == 1 || part == 4) {
            deckIcon(DeckIcon::Down, box, std::min(12*s, box.width), ink);
            continue;
        }
        if (detail.series && part == 2) {
            deckIcon(detail.expanded ? DeckIcon::Down : DeckIcon::More, box, 15*s, ink);
            continue;
        }
        const bool add = part == 3 && !detail.series;
        const DeckIcon sign = add ? DeckIcon::Plus : part == 5 ? DeckIcon::Heart : part == 6 ? DeckIcon::Check : DeckIcon::Rows;
        std::wstring word = add ? L"Add" : part == 5 ? L"Favorite" : part == 6 ? L"Played" : row.options[part];
        if (word == L"More details") word = L"Details";
        const float need = measureText(word, OverlayTextStyle::Small, s);
        if (need + 29*s <= box.width) {
            deckIcon(sign, {box.x, box.y, 25*s, box.height}, 14*s, ink);
            text(word, OverlayTextStyle::Small, {box.x + 25*s, box.y, box.width - 25*s, box.height}, ink,
                 DWRITE_TEXT_ALIGNMENT_LEADING, true);
        } else if (need + 4*s <= box.width) text(word, OverlayTextStyle::Small, box, ink);
        else deckIcon(sign, box, std::min(14*s, box.width), ink);
    }
}

void Overlay::playBlock(const PanelMediaDetail& detail, const std::wstring& caption, const OverlayRect& box, bool hot,
                        bool pressed, float alpha, float s) {
    const auto face = pressed ? rgba(188,193,201,alpha) : hot ? rgba(255,255,255,alpha) : rgba(229,232,237,alpha);
    const auto ink = rgba(25,29,35,alpha);
    fillRound(box, 4*s, face);
    const bool slim = box.width < 155*s;
    const auto font = slim ? OverlayTextStyle::Small : OverlayTextStyle::BodyBold;
    const float inset = std::min((slim ? 17 : 25)*s, box.width);
    deckIcon(DeckIcon::Play, {box.x, box.y, inset, box.height}, std::min(14*s, inset), ink);
    const float room = std::max(0.0F, box.width - inset - 5*s);
    std::wstring label = caption.substr(0, caption.find(L" \x2192 "));
    const float title = measureText(label, font, s);
    const float duration = measureText(detail.progressText, OverlayTextStyle::Small, s);
    if (!detail.progressText.empty() && title + 3*s + duration <= room) {
        text(detail.progressText, OverlayTextStyle::Small, {box.x + inset + title + 3*s, box.y, room - title - 3*s, box.height},
             rgba(68,74,84,alpha), DWRITE_TEXT_ALIGNMENT_TRAILING, true);
    }
    text(label, font, {box.x + inset, box.y, room, box.height}, ink, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    if (detail.progress > 0) fillRound({box.x, box.bottom() - 3*s, box.width * std::min(detail.progress, 1.0F), 3*s}, 0,
                                       paneColor(std::max(0, detail.targetPosition), alpha));
}

// A graphic equalizer on a card of its own: each band an upright track
// filled from its middle -- no change -- to its knob, in the accent while
// the equalizer is on; its value over it and its caption under it. Faint
// lines cross each group of bands at its middle and its quarters, and a
// hairline stands in the gap that sets the leading bands apart.
void Overlay::drawEqualizer(const PanelRow& row, const PanelRowGeometry& geometry, int hotPart, int dragPart,
                            float alpha, float s) {
    const auto& parts = geometry.parts;
    if (parts.empty() || !geometry.control.visible()) return;
    fillRound(geometry.row, 10.0F * s, withAlpha(tint(0.035F), alpha));
    // As the sheet's sliders: the knob's travel stops this far from either
    // end of its band (kPanelRailInset).
    const float inset = 8.0F * s;
    const float hairline = std::max(1.0F, s);
    const auto levelY = [&](const OverlayRect& band, float level) {
        return band.bottom() - inset - (band.height - 2.0F * inset) * std::clamp(level, 0.0F, 1.0F);
    };
    const std::size_t apart = row.apartBands > 0 && static_cast<std::size_t>(row.apartBands) < parts.size()
        ? static_cast<std::size_t>(row.apartBands) : 0;
    const auto gridLines = [&](std::size_t first, std::size_t end) {
        if (first >= end) return;
        const float left = parts[first].x + 6.0F * s;
        const float right = parts[end - 1].right() - 6.0F * s;
        for (const float level : {0.0F, 0.25F, 0.5F, 0.75F, 1.0F}) {
            const float y = std::round(levelY(parts[first], level));
            fillRound({left, y, std::max(0.0F, right - left), hairline}, 0.0F,
                      withAlpha(tint(level == 0.5F ? 0.14F : 0.05F), alpha));
        }
    };
    gridLines(0, apart);
    gridLines(apart, parts.size());
    if (apart > 0) {
        const float x = std::round((parts[apart - 1].right() + parts[apart].x) * 0.5F);
        fillRound({x, geometry.control.y, hairline, geometry.control.height}, 0.0F,
                  withAlpha(tint(0.10F), alpha));
    }
    const PanelMetrics metrics{};
    const D2D1_COLOR_F fill = row.on ? tone->accent : toColor(tone->family.asleep);
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const OverlayRect& band = parts[i];
        const float level = i < row.levels.size() ? row.levels[i] : 0.5F;
        const float centerX = band.x + band.width * 0.5F;
        const float middle = levelY(band, 0.5F);
        const float knob = levelY(band, level);
        const bool hot = static_cast<int>(i) == hotPart || static_cast<int>(i) == dragPart;
        const float thickness = (hot ? 6.0F : 4.0F) * s;
        fillRound({centerX - thickness * 0.5F, band.y + inset, thickness, band.height - 2.0F * inset},
                  thickness * 0.5F, withAlpha(toColor(tone->family.unplayed), alpha));
        fillRound({centerX - thickness * 0.5F, std::min(middle, knob), thickness, std::abs(knob - middle)},
                  thickness * 0.5F, withAlpha(fill, alpha));
        const float radius = (hot ? 8.0F : 7.0F) * s;
        if (hot) {
            brush_->SetColor(withAlpha(paneColor(-1, 0.30F), alpha));
            context_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(centerX, knob), radius + 5.0F * s, radius + 5.0F * s),
                                  brush_.Get());
        }
        brush_->SetColor(withAlpha(tone->text, alpha));
        context_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(centerX, knob), radius, radius), brush_.Get());
        const bool changed = std::abs(level - 0.5F) > 0.001F;
        if (i < row.levelTexts.size()) {
            text(row.levelTexts[i], OverlayTextStyle::Small,
                 {band.x, geometry.row.y + 4.0F * s, band.width, metrics.equalizerValueLine * s - 4.0F * s},
                 withAlpha(changed && row.on ? tone->accent : tone->dim, alpha),
                 DWRITE_TEXT_ALIGNMENT_CENTER, true);
        }
        if (i < row.options.size()) {
            text(row.options[i], OverlayTextStyle::Small,
                 {band.x, band.bottom() + 2.0F * s, band.width, metrics.equalizerCaptionLine * s - 6.0F * s},
                 withAlpha(i < apart ? tone->text : tone->dim, alpha), DWRITE_TEXT_ALIGNMENT_CENTER, true);
        }
    }
}

void Overlay::drawTileTitle(const std::wstring& title, OverlayTextStyle style, const OverlayRect& box,
                            D2D1_COLOR_F color, float scale, std::uint32_t now) {
    if (title.empty() || !box.visible()) return;
    auto* measured = cachedTextWidth(title, style, scale);
    if (!measured || measured->width <= box.width) {
        text(title, style, box, color, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        return;
    }

    // Keep the full layout still in the cache and move its origin under the
    // clip. A title coming into view gets a pause at each end of the pass.
    if (!measured->scrollFrame || frame_ - measured->scrollFrame > 1) measured->scrollStartMs = now;
    measured->scrollFrame = frame_;
    const float width = measured->width;
    constexpr double pause = 1.2;
    const double speed = 26.0 * scale;
    const double travel = (width - box.width) / speed;
    const double elapsed = static_cast<double>(now - measured->scrollStartMs) / 1000.0;
    const double phase = std::fmod(elapsed, travel + 2 * pause);
    const float offset = static_cast<float>(std::clamp(phase - pause, 0.0, travel) * speed);
    context_->PushAxisAlignedClip(toRect(box), D2D1_ANTIALIAS_MODE_ALIASED);
    text(title, style, {box.x - offset, box.y, width, box.height}, color, DWRITE_TEXT_ALIGNMENT_LEADING);
    context_->PopAxisAlignedClip();
}

void Overlay::drawTile(const PanelRow& row, std::size_t part, const OverlayRect& box, const OverlayRect& add, bool hot,
                       bool pressed, bool addHot, bool addPressed, float fade, float strength, float s,
                       const ThumbnailCache* cache, std::uint32_t tileTimeMs) {
    const float alpha = fade * strength;
    // What the tile shows, once the row's content is filled.
    const PanelTile none;
    const PanelTile& tile = part < row.tiles.size() ? row.tiles[part] : none;
    const auto [picture, words] = panelTileParts(row, box, s);
    const bool card = row.tileSide > 0.0F;
    const int playing = tile.entry == PanelEntryKind::Folder ? -1 : tile.playing;
    const bool started = playing < 0 && tile.progress > 0.0F;

    // Until its picture comes, a key's face; then the whole picture in the
    // frame, letterboxed: a portrait phone clip keeps its head, a poster
    // keeps its title. A video's own picture is in the video's shape
    // (pictureDrawAspect): one whose pixels are not square came from the
    // server stretched. One of the cast fills its frame, a portrait.
    ID2D1Bitmap* bitmap = cache ? bitmapFor(tile.key, *cache) : nullptr;
    if (card && bitmap) {
        coverPicture(tile.key, picture, 0.0F, alpha, cache);
    } else {
        fillRound(picture, 0.0F, withAlpha(toColor(card || hot ? tone->family.mid : tone->family.raised), alpha));
    }
    if (bitmap && !card) {
        const D2D1_SIZE_F size = bitmap->GetSize();
        const float aspect = cache->drawAspect(tile.key, std::max(1.0F, size.width), std::max(1.0F, size.height));
        const float width = std::min(picture.width, picture.height * aspect);
        const float height = width / aspect;
        const OverlayRect dest{picture.x + (picture.width - width) * 0.5F,
                               picture.y + (picture.height - height) * 0.5F, width, height};
        context_->PushAxisAlignedClip(toRect(picture), D2D1_ANTIALIAS_MODE_ALIASED);
        context_->DrawBitmap(bitmap, toRect(dest), alpha * (pressed ? 0.75F : 1.0F),
                             D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        context_->PopAxisAlignedClip();
    } else if (!bitmap && !row.options[part].empty()) {
        // No picture (yet): the title's first character, large and quiet.
        std::wstring initial(1, row.options[part][0]);
        if (initial[0] >= 0xD800 && initial[0] <= 0xDBFF && row.options[part].size() > 1) {
            initial += row.options[part][1];
        }
        text(initial, picture.height >= 90.0F * s ? OverlayTextStyle::DeckTitle40 : OverlayTextStyle::DeckShelf, picture,
             withAlpha(tone->muted, alpha));
    }
    if (hot && !card) fillRound(picture, 0, rgba(7,9,13,.38F*alpha));
    if (tile.playing >= 0) {
        const float inset = std::min({5.0F * s, picture.width * 0.1F, picture.height * 0.1F});
        const OverlayRect number{picture.x + inset, picture.y + inset, std::min(26.0F * s, picture.width - inset),
                                 std::min(18.0F * s, picture.height - inset)};
        fillRound(number, 4.0F * s, withAlpha(itemColor(tile.playing), alpha));
        deckText(L"V" + std::to_wstring(tile.playing + 1), OverlayTextStyle::DeckTab, number,
                 withAlpha(toColor(colorFamily(tile.playing).ink), alpha), s);
    }
    // Under the pointer, what a press does and its Add, over the picture.
    if (hot && (tile.addAvailable || tile.opensDetails || playing >= 0)) {
        const float size = std::min(29.0F * s, picture.height * 0.36F);
        const OverlayRect play{picture.x + (picture.width - size) * 0.5F, picture.y + (picture.height - size) * 0.5F, size, size};
        fillRound(play, size * 0.5F, withAlpha(fullFace(-1, !addHot, pressed), alpha));
        if (tile.opensDetails) text(L"i", OverlayTextStyle::DeckEntry, play, withAlpha(paneInkColor(-1), alpha));
        else deckIcon(DeckIcon::Play, play, std::min(18.0F * s, play.height), withAlpha(paneInkColor(-1), alpha));
        if (tile.addAvailable) addKey(add, -1, addHot, addPressed, alpha, s);
        else if (playing >= 0 && picture.width > 96*s) {
            const OverlayRect added{picture.right() - 48*s, picture.y + 4*s, 44*s, 20*s};
            fillRound(added, 4*s, rgba(21,24,31,.91F*alpha));
            text(L"\x2713 In", OverlayTextStyle::Small, added, withAlpha(tone->text, alpha));
        }
    }

    const D2D1_COLOR_F pale = withAlpha(tone->text, alpha);
    if (card) {
        fillRound(words, 0.0F, withAlpha(toColor(pressed ? tone->family.unplayed : hot ? tone->family.mid : tone->family.raised), alpha));
        const D2D1_COLOR_F quiet = withAlpha(hot || pressed ? tone->text : tone->dim, alpha);
        const std::size_t cut = row.options[part].find(L'\n');
        const std::wstring name = row.options[part].substr(0, cut);
        const std::wstring under = cut == std::wstring::npos ? std::wstring() : row.options[part].substr(cut + 1);
        // One of the cast: the name, on two lines where it needs them, and
        // the part played on one under it, together in the card's middle.
        const float x = words.x + 10.0F * s, width = std::max(0.0F, words.right() - 6.0F * s - x);
        const float each = 18.0F * s, soft = 17.0F * s, gap = 2.0F * s;
        const float high = measureText(name, OverlayTextStyle::DeckTile, s) > width ? 2.0F * each : each;
        const float whole = high + (under.empty() ? 0.0F : gap + soft);
        const float y = words.y + std::max(0.0F, (words.height - whole) * 0.5F);
        mediaText(name, OverlayTextStyle::DeckTile, {x, y, width, high}, each, pale);
        mediaText(under, OverlayTextStyle::DeckNote, {x, y + high + gap, width, soft}, soft, quiet);
        return;
    }

    entryGround(words, playing, tile.progress, hot, pressed, alpha, s);
    const bool lit = playing >= 0 || started || hot || pressed;
    const D2D1_COLOR_F ink = playing >= 0 ? withAlpha(itemColor(playing), alpha) : pale;
    // As drawEntry's.
    const D2D1_COLOR_F soft = lit ? ink : withAlpha(strength < 1.0F ? tone->text : tone->dim, alpha);
    const bool seen = tile.watched && !lit;
    const std::wstring says = tile.badge.empty() || tile.order.empty() ? tile.badge + tile.order
                                                                      : tile.badge + L"   " + tile.order;
    const bool both = !says.empty() && !tile.left.empty();
    const std::wstring timing = both ? says + L" \x00B7 " + tile.left : says.empty() ? tile.left : says;
    const auto drawTiming = [&](OverlayTextStyle style, const OverlayRect& line, D2D1_COLOR_F color) {
        if (timing.empty() || !line.visible()) return 0.0F;
        // All three seldom fit: how much is left goes, which the bar shows too.
        const bool dropLeft = both && !tile.order.empty() && measureText(timing, style, s) > line.width;
        const std::wstring& said = dropLeft ? says : timing;
        const float width = measureText(said, style, s);
        const bool fit = (both || !tile.order.empty()) && width > line.width;
        if (fit) {
            context_->SetTransform(D2D1::Matrix3x2F::Scale(line.width / width, 1.0F, D2D1::Point2F(line.x, line.y)));
        }
        text(said, style, {line.x, line.y, fit ? width : line.width, line.height}, color,
             DWRITE_TEXT_ALIGNMENT_LEADING, true);
        if (fit) context_->SetTransform(D2D1::Matrix3x2F::Identity());
        return std::min(width, line.width);
    };
    // Keep the episode code with the title when both times need the second line.
    const bool episode = row.id == SettingId::EmbyDetailEpisode ||
        (row.id == SettingId::EmbyItem && !tile.number.empty() &&
         (tile.number.front() == L'E' || both || !tile.order.empty()));
    if (episode && row.tileLines == 2) {
        const float x = words.x + 2*s, room = std::max(0.0F, words.width - 4*s);
        const auto label = tile.number.empty() ? row.options[part] : tile.number + L" " + row.options[part];
        drawTileTitle(label, OverlayTextStyle::TileName, {x, words.y + 2*s, room, 18*s},
                      seen ? soft : ink, s, tileTimeMs);
        float at = x;
        const auto dim = withAlpha(tone->dim, alpha);
        const auto mark = [&](DeckIcon icon, D2D1_COLOR_F color) {
            if (at + 13*s > x + room) return;
            deckIcon(icon, {at, words.y + 20*s, 13*s, 17*s}, 13*s, color);
            at += 15*s;
        };
        if (tile.watched) mark(DeckIcon::Check, dim);
        at += drawTiming(OverlayTextStyle::Small, {at, words.y + 20*s, x + room - at, 17*s}, dim) + 5*s;
        if (tile.favorite) mark(DeckIcon::Heart, withAlpha(lit ? kFavoriteLit : kFavorite, alpha));
        if (!tile.tag.empty()) mark(DeckIcon::Subtitles, dim);
        return;
    }
    const D2D1_COLOR_F count = lit ? ink : seen ? soft : withAlpha(tone->accent, alpha);
    const OverlayTextStyle face = tile.watched ? OverlayTextStyle::DeckTileSeen : OverlayTextStyle::DeckTile;
    const float left = words.x + 2*s, right = words.right() - 2*s, sign = 13.0F * s;
    const std::array<std::pair<bool, DeckIcon>, 3> signs{{
        {tile.favorite, DeckIcon::Heart}, {!tile.tag.empty(), DeckIcon::Subtitles}, {tile.watched, DeckIcon::Check}}};
    const auto signColor = [&](DeckIcon icon) {
        return icon == DeckIcon::Heart && playing < 0 ? withAlpha(lit ? kFavoriteLit : kFavorite, alpha) : soft;
    };
    const float numberWidth = measureText(tile.number, OverlayTextStyle::DeckTab, s);
    const float room = std::max(0.0F, right - left);
    if (row.tileLines <= 1) {
        // A name alone, and how much there is where that leaves it room.
        const float saysWidth = measureText(timing, OverlayTextStyle::DeckNote, s);
        const float beside = timing.empty() || room - saysWidth - 9.0F * s < 56.0F * s ? 0.0F : saysWidth + 9.0F * s;
        if (beside > 0.0F) {
            text(timing, OverlayTextStyle::DeckNote, {right - saysWidth, words.y, saysWidth, words.height}, soft,
                 DWRITE_TEXT_ALIGNMENT_TRAILING, true);
        }
        text(row.options[part], face, {left, words.y, room - beside, words.height}, seen ? soft : ink,
             DWRITE_TEXT_ALIGNMENT_LEADING);
        return;
    }
    // The name over the whole width, on a second line where it has one and
    // needs it, and what else there is to say under it.
    const float each = 18.0F * s;
    const int lines = row.tileLines > 2 && measureText(row.options[part], face, s) > room ? 2 : 1;
    const OverlayRect upper{left, words.y + (row.tileLines > 2 ? 5.0F : 1.0F) * s, room, each * static_cast<float>(lines)};
    const OverlayRect under{left, upper.bottom() + (row.tileLines > 2 ? 0.0F : 2.0F) * s, room, each};
    if (lines > 1) mediaText(row.options[part], face, upper, each, seen ? soft : ink);
    else if (row.tileLines == 2 && tile.entry == PanelEntryKind::Video) {
        drawTileTitle(row.options[part], tile.watched ? OverlayTextStyle::ListName : OverlayTextStyle::ListNameBold,
                      upper, seen ? soft : ink, s, tileTimeMs);
    } else text(row.options[part], face, upper, seen ? soft : ink, DWRITE_TEXT_ALIGNMENT_LEADING);
    float at = left;
    if (!tile.number.empty() && numberWidth <= under.width) {
        deckText(tile.number, OverlayTextStyle::DeckTab, {at, under.y, numberWidth, under.height}, count, s,
                 DWRITE_TEXT_ALIGNMENT_LEADING);
        at += numberWidth + 8.0F * s;
    }
    if (!timing.empty() && at < right) {
        at += drawTiming(OverlayTextStyle::DeckNote, {at, under.y, right - at, under.height}, soft) + 8.0F * s;
    }
    for (const auto& [shown, icon] : signs) {
        if (!shown || at + sign > right) continue;
        deckIcon(icon, {at, under.y, sign, under.height}, sign, signColor(icon));
        at += sign + 7.0F * s;
    }
}

}  // namespace quaddeck
