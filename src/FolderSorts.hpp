#pragma once

// Each folder's own sort, kept while "Each folder keeps its own sort and All
// videos" is on: an Emby library, folder, playlist, favorites or person
// page, or a local folder; and the folders shown as All videos then, an Emby
// library or folder page or a local folder. A folder is named by a hash,
// never by its path or the server's ids, so the settings file says which
// sorts were chosen and not where. Pure, without the Emby or Windows
// headers.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace quaddeck {

// The most folders kept; choosing one more forgets the least recently
// chosen.
inline constexpr std::size_t kMaxFolderSorts = 1000;
// emby::kSortKeyCount, the range of EmbyBrowserPrefs::sort.
inline constexpr int kFolderSortKeyCount = 12;
// The orders the first QCONFIG 34 builds know. They refuse a file whose
// `foldersort` line names a later one, so such an order has a line of its
// own after the style, which they do not read.
inline constexpr int kFolderSortKeysIn34 = 8;

struct FolderSort {
    int sort{};          // an emby::SortKey, as EmbyBrowserPrefs::sort
    bool descending{};
    // A playlist shown in its own order, which the sort does not say.
    bool ownOrder{};
    friend bool operator==(const FolderSort&, const FolderSort&) = default;
};

struct FolderSortEntry {
    std::string key;     // 'l' (local) or 'e' (Emby) and 16 hex digits
    FolderSort sort;
    friend bool operator==(const FolderSortEntry&, const FolderSortEntry&) = default;
};

// The most recently chosen first.
struct FolderSorts {
    std::vector<FolderSortEntry> entries;
    friend bool operator==(const FolderSorts&, const FolderSorts&) = default;
};

namespace foldersort {

inline constexpr std::uint64_t kOffset = 14695981039346656037ull;  // FNV-1a
inline constexpr std::uint64_t kPrime = 1099511628211ull;

inline std::uint64_t mix(std::uint64_t value, std::uint8_t byte) {
    return (value ^ byte) * kPrime;
}

inline std::string keyText(char kind, std::uint64_t value) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string text(17, '0');
    text[0] = kind;
    for (int i = 16; i >= 1; --i, value >>= 4) text[static_cast<std::size_t>(i)] = digits[value & 0xF];
    return text;
}

}  // namespace foldersort

// A local folder's key: its path with '/' read as '\', with no separator at
// the end ("D:\" is "D:"), and A-Z read as a-z -- only those, so that the
// key never depends on a locale -- hashed as UTF-16. Empty for a path with
// nothing left.
inline std::string localFolderSortKey(std::wstring_view folder) {
    std::wstring path(folder);
    for (auto& character : path) {
        if (character == L'/') character = L'\\';
        else if (character >= L'A' && character <= L'Z') character = static_cast<wchar_t>(character - L'A' + L'a');
    }
    while (!path.empty() && path.back() == L'\\') path.pop_back();
    if (path.empty()) return {};
    std::uint64_t value = foldersort::kOffset;
    for (const wchar_t character : path) {
        const auto unit = static_cast<std::uint32_t>(character);
        value = foldersort::mix(value, static_cast<std::uint8_t>(unit & 0xFF));
        value = foldersort::mix(value, static_cast<std::uint8_t>((unit >> 8) & 0xFF));
    }
    return foldersort::keyText('l', value);
}

// An Emby page's key: the server (its id, or its address where it gave
// none), the account and the page as App::embyPageKey names it. Empty
// without a server or a page.
inline std::string embyFolderSortKey(std::string_view server, std::string_view user, std::string_view page) {
    if (server.empty() || page.empty()) return {};
    std::uint64_t value = foldersort::kOffset;
    // Each part's length first, so no two lists of parts read alike.
    for (const std::string_view part : {server, user, page}) {
        const auto length = static_cast<std::uint32_t>(part.size());
        for (int shift = 0; shift < 32; shift += 8) {
            value = foldersort::mix(value, static_cast<std::uint8_t>((length >> shift) & 0xFF));
        }
        for (const char character : part) value = foldersort::mix(value, static_cast<std::uint8_t>(character));
    }
    return foldersort::keyText('e', value);
}

inline bool validFolderSortKey(std::string_view key) {
    if (key.size() != 17 || (key[0] != 'l' && key[0] != 'e')) return false;
    return std::all_of(key.begin() + 1, key.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

inline bool validFolderSort(const FolderSort& sort) {
    return sort.sort >= 0 && sort.sort < kFolderSortKeyCount;
}

inline bool validateFolderSorts(const FolderSorts& sorts) {
    if (sorts.entries.size() > kMaxFolderSorts) return false;
    for (std::size_t index = 0; index < sorts.entries.size(); ++index) {
        const auto& entry = sorts.entries[index];
        if (!validFolderSortKey(entry.key) || !validFolderSort(entry.sort)) return false;
        for (std::size_t before = 0; before < index; ++before) {
            if (sorts.entries[before].key == entry.key) return false;
        }
    }
    return true;
}

// The folder's own sort, or null where it has none.
inline const FolderSort* findFolderSort(const FolderSorts& sorts, std::string_view key) {
    if (key.empty()) return nullptr;
    for (const auto& entry : sorts.entries) {
        if (entry.key == key) return &entry.sort;
    }
    return nullptr;
}

// Keeps `sort` as the folder's own, first in the list; past kMaxFolderSorts
// the least recently chosen is forgotten. False, changing nothing, for a key
// or a sort that cannot be kept.
inline bool recordFolderSort(FolderSorts& sorts, std::string_view key, FolderSort sort) {
    if (!validFolderSortKey(key) || !validFolderSort(sort)) return false;
    auto& entries = sorts.entries;
    entries.erase(std::remove_if(entries.begin(), entries.end(),
                                 [key](const FolderSortEntry& entry) { return entry.key == key; }),
                  entries.end());
    entries.insert(entries.begin(), FolderSortEntry{std::string(key), sort});
    if (entries.size() > kMaxFolderSorts) entries.resize(kMaxFolderSorts);
    return true;
}

// The most folders kept as All videos; one more forgets the least recently
// chosen, which then shows its folders again.
inline constexpr std::size_t kMaxFolderFlats = 1000;

// The folders shown as All videos -- every video under them, their folders
// left out -- keyed as FolderSorts are, the most recently chosen first. A
// folder not among them, never switched to All videos or switched back,
// shows its folders.
struct FolderFlats {
    std::vector<std::string> keys;
    friend bool operator==(const FolderFlats&, const FolderFlats&) = default;
};

inline bool validateFolderFlats(const FolderFlats& flats) {
    if (flats.keys.size() > kMaxFolderFlats) return false;
    for (std::size_t index = 0; index < flats.keys.size(); ++index) {
        if (!validFolderSortKey(flats.keys[index])) return false;
        for (std::size_t before = 0; before < index; ++before) {
            if (flats.keys[before] == flats.keys[index]) return false;
        }
    }
    return true;
}

// Whether the folder is shown as All videos; never for an empty key.
inline bool folderShownFlat(const FolderFlats& flats, std::string_view key) {
    if (key.empty()) return false;
    return std::any_of(flats.keys.begin(), flats.keys.end(), [key](const std::string& kept) { return kept == key; });
}

// Keeps the folder as All videos, first in the list, past kMaxFolderFlats
// forgetting the least recently chosen; or, `flat` false, forgets it, so
// that it shows its folders. False, changing nothing, for a key that cannot
// be kept.
inline bool recordFolderFlat(FolderFlats& flats, std::string_view key, bool flat) {
    if (!validFolderSortKey(key)) return false;
    auto& keys = flats.keys;
    keys.erase(std::remove_if(keys.begin(), keys.end(), [key](const std::string& kept) { return kept == key; }),
               keys.end());
    if (flat) {
        keys.insert(keys.begin(), std::string(key));
        if (keys.size() > kMaxFolderFlats) keys.resize(kMaxFolderFlats);
    }
    return true;
}

// The sort a choice of `chosen` makes of `current`. The order already in
// force, chosen again, reverses where it is `reversible` (Random is not) --
// except as the first choice after a playlist's own order, which only sorts
// by it. Another order starts in its own first direction.
inline FolderSort chosenFolderSort(FolderSort current, int chosen, bool reversible, bool firstDescending) {
    FolderSort next{current.sort, current.descending, false};
    if (chosen != current.sort) {
        next.sort = chosen;
        next.descending = firstDescending;
    } else if (!current.ownOrder && reversible) {
        next.descending = !current.descending;
    }
    return next;
}

}  // namespace quaddeck
