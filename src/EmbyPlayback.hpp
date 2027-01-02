#pragma once

// Each pane owns its sequence. Browser replies may extend that sequence,
// while opening or sorting another page leaves it alone.

#include "EmbyApi.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace quaddeck::emby {

struct PlaybackQueue {
    std::vector<Item> items;
    int cursor{-1};
    std::string page;
    // The sort a key put the list in here, by QuadDeck's own reckoning,
    // which is not always the server's (its random draw, its sort names):
    // its page's first answer in that sort that still holds every entry,
    // when it comes, is the exact order (sortedHereAs); one short of an
    // entry is refused and leaves the mark. None for a list taken from a
    // page or adopted.
    std::optional<SortKey> sortedHere;
    bool sortedHereDescending{};
    // The entry under the cursor was taken out of the playlist: it goes
    // once the cursor leaves it (moveQueueCursor).
    bool cursorTakenOut{};
};

// A list a sort key put in an order here takes its page's answer in that
// order as its own, which adoptQueue's allowReorder lets it.
inline bool sortedHereAs(const PlaybackQueue& queue, SortKey sort, bool descending) {
    return queue.sortedHere == sort && (sort == SortKey::Random || queue.sortedHereDescending == descending);
}

// The page of a series' whole run of episodes, which Next and Previous take
// from the server for an episode played from no list: one restored with
// the session, or opened from an emby:// locator.
inline std::string wholeSeriesPage(const std::string& seriesId) {
    return "series-episodes:" + seriesId;
}

// A list in an order of the server's own, which no sort changes: a series'
// (its seasons, or its whole run of episodes) or a season's, an
// information page's (its season, extras, trailers and similar titles), or
// the home page's (its list, its shelves and the resume row). A sort key
// leaves a list taken from one in that order: re-sorted, Next would step
// through an order its page never shows.
inline bool queueHasFixedOrder(const std::string& page) {
    return page == "home" || page == "resume" || page.starts_with("home:") || page.starts_with("series:") ||
           page.starts_with("series-episodes:") || page.starts_with("season:") || page.starts_with("detail-");
}

// A search's results and a person's titles play in the sections they are
// shown in (groupSearchResults), each section in the order chosen.
inline bool queueShownInSections(const std::string& page) {
    return page.starts_with("search:") || page.starts_with("person:");
}

inline PlaybackQueue takeQueue(const std::vector<Item>& list, int chosen, const std::string& page) {
    PlaybackQueue queue;
    queue.page = page;
    queue.items.reserve(list.size());
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (!isPlayableVideo(list[i]) && !isPhoto(list[i])) continue;
        if (chosen >= 0 && i == static_cast<std::size_t>(chosen)) queue.cursor = static_cast<int>(queue.items.size());
        queue.items.push_back(list[i]);
    }
    return queue;
}

inline int queueIndex(const PlaybackQueue& queue, const std::string& itemId) {
    if (itemId.empty()) return -1;
    if (queue.cursor >= 0 && static_cast<std::size_t>(queue.cursor) < queue.items.size() &&
        queue.items[queue.cursor].id == itemId) {
        return queue.cursor;
    }
    return entryIndex(queue.items, itemId);
}

// An item deleted from the server leaves the queue, every entry of it. The
// cursor stays on the entry it named; on a deleted one it goes to the entry
// before, so Next is the one that followed.
inline void removeFromQueue(PlaybackQueue& queue, const std::string& itemId) {
    std::vector<Item> kept;
    kept.reserve(queue.items.size());
    int cursor = -1;
    for (std::size_t i = 0; i < queue.items.size(); ++i) {
        const bool current = queue.cursor >= 0 && i == static_cast<std::size_t>(queue.cursor);
        if (queue.items[i].id == itemId) {
            if (current) {
                cursor = static_cast<int>(kept.size()) - 1;
                queue.cursorTakenOut = false;
            }
            continue;
        }
        if (current) cursor = static_cast<int>(kept.size());
        kept.push_back(std::move(queue.items[i]));
    }
    queue.items = std::move(kept);
    queue.cursor = cursor;
}

// An entry taken out of the playlist a queue came from leaves the queue
// too: that entry alone, not another of the same video. The one the cursor
// names stays until the cursor leaves it, so that Next is still the one
// that follows it.
inline void removeEntryFromQueue(PlaybackQueue& queue, const std::string& itemId, const std::string& entryId) {
    if (entryId.empty()) return;
    for (std::size_t i = 0; i < queue.items.size(); ++i) {
        if (queue.items[i].id != itemId || queue.items[i].playlistItemId != entryId) continue;
        const int at = static_cast<int>(i);
        if (at == queue.cursor) {
            queue.cursorTakenOut = true;
            return;
        }
        queue.items.erase(queue.items.begin() + at);
        if (at < queue.cursor) --queue.cursor;
        return;
    }
}

// The cursor goes to another entry, and the one it leaves goes from the
// queue where it was taken out of the playlist while it played.
inline void moveQueueCursor(PlaybackQueue& queue, int index) {
    const int left = queue.cursor;
    queue.cursor = index;
    if (!queue.cursorTakenOut || left == index) return;
    queue.cursorTakenOut = false;
    if (left < 0 || static_cast<std::size_t>(left) >= queue.items.size()) return;
    queue.items.erase(queue.items.begin() + left);
    if (left < queue.cursor) --queue.cursor;
}

namespace playback_detail {

inline bool sameEntry(const Item& a, const Item& b) {
    return a.id == b.id && a.playlistItemId == b.playlistItemId;
}

inline int occurrenceAt(const std::vector<Item>& items, int index) {
    int occurrence = 0;
    for (int i = 0; i < index; ++i) {
        if (sameEntry(items[i], items[index])) ++occurrence;
    }
    return occurrence;
}

inline int findEntry(const std::vector<Item>& items, const Item& entry, int occurrence) {
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (sameEntry(items[i], entry) && occurrence-- == 0) return static_cast<int>(i);
    }
    return -1;
}

}  // namespace playback_detail

template<class Order>
inline void reorderQueue(PlaybackQueue& queue, Order&& order) {
    const bool playing = queue.cursor >= 0 && static_cast<std::size_t>(queue.cursor) < queue.items.size();
    const Item entry = playing ? queue.items[queue.cursor] : Item{};
    const int occurrence = playing ? playback_detail::occurrenceAt(queue.items, queue.cursor) : 0;
    std::forward<Order>(order)(queue.items);
    queue.cursor = playing ? playback_detail::findEntry(queue.items, entry, occurrence) : -1;
}

namespace playback_detail {

// Whether `fresh` has every entry of `held`, in the order held or, where it
// may be another, in any.
inline bool holdsEntries(const std::vector<Item>& fresh, const std::vector<Item>& held, bool anyOrder) {
    if (!anyOrder) {
        std::size_t kept = 0;
        for (const auto& item : fresh) {
            if (kept < held.size() && sameEntry(held[kept], item)) ++kept;
        }
        return kept == held.size();
    }
    using Key = std::pair<std::string, std::string>;
    std::vector<Key> heldKeys, freshKeys;
    heldKeys.reserve(held.size());
    freshKeys.reserve(fresh.size());
    for (const auto& item : held) heldKeys.emplace_back(item.id, item.playlistItemId);
    for (const auto& item : fresh) freshKeys.emplace_back(item.id, item.playlistItemId);
    std::sort(heldKeys.begin(), heldKeys.end());
    std::sort(freshKeys.begin(), freshKeys.end());
    return std::includes(freshKeys.begin(), freshKeys.end(), heldKeys.begin(), heldKeys.end());
}

}  // namespace playback_detail

// A shorter or differently ordered reply must not change what Next means.
// Explicit sorting can opt into reordering, still on the same page and
// retaining every old entry (including repeated playlist entries), but for
// the one playing that was taken out of the playlist: no reply has it, and
// it stays behind the entry it came after.
inline bool adoptQueue(PlaybackQueue& queue, const std::vector<Item>& list, const std::string& itemId,
                       const std::string& page, bool allowReorder = false) {
    if (itemId.empty() || (!queue.items.empty() && queue.page != page)) return false;
    PlaybackQueue fresh = takeQueue(list, -1, page);
    if (queue.cursorTakenOut && queue.cursor >= 0 && queueIndex(queue, itemId) == queue.cursor) {
        auto others = queue.items;
        const Item playing = others[static_cast<std::size_t>(queue.cursor)];
        others.erase(others.begin() + queue.cursor);
        if (!playback_detail::holdsEntries(fresh.items, others, allowReorder)) return false;
        const int before = queue.cursor - 1;
        fresh.cursor = before < 0 ? 0
            : playback_detail::findEntry(fresh.items, others[static_cast<std::size_t>(before)],
                                         playback_detail::occurrenceAt(others, before)) + 1;
        fresh.items.insert(fresh.items.begin() + fresh.cursor, playing);
        fresh.cursorTakenOut = true;
        queue = std::move(fresh);
        return true;
    }
    if (fresh.items.size() < queue.items.size()) return false;

    const int playing = queueIndex(queue, itemId);
    if (playing >= 0) {
        fresh.cursor = playback_detail::findEntry(fresh.items, queue.items[playing],
                                                  playback_detail::occurrenceAt(queue.items, playing));
    } else {
        fresh.cursor = entryIndex(fresh.items, itemId);
    }
    if (fresh.cursor < 0) return false;

    if (!playback_detail::holdsEntries(fresh.items, queue.items, allowReorder)) return false;
    queue = std::move(fresh);
    return true;
}

}  // namespace quaddeck::emby
