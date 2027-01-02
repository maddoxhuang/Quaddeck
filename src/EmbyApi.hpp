#pragma once

// Emby's REST protocol, pure: request paths, the JSON shapes the server
// answers with, playback-report bodies, the emby:// locator that sessions
// store in place of a file path, and the signed-in state file. Nothing here
// touches the network, the window or the clock. EmbyClient does the HTTP;
// App decides what to ask for and when.

#include "BuildInfo.hpp"
#include "TextEncoding.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <iomanip>
#include <istream>
#include <limits>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace quaddeck::emby {

// Emby measures positions and durations in 100 ns ticks.
inline constexpr std::int64_t kTicksPerSecond = 10'000'000;
inline constexpr const char* kClientName = "QuadDeck";
inline constexpr const char* kDeviceName = "Windows";
// Extra DTO fields shared by browser, hierarchy and resume requests.
// ProductionYear and episode numbers are returned as part of BaseItemDto.
inline constexpr const char* kBrowserItemFields = "ParentId,DateCreated,PrimaryImageAspectRatio,Size,ChildCount";
inline constexpr std::size_t kMaximumItemReplyBytes = 8u * 1024u * 1024u;
// A list asked for again in place comes whole: 20000 playlist entries run
// to 10-14 MB, past what one item's reply may be.
inline constexpr std::size_t kMaximumListReplyBytes = 32u * 1024u * 1024u;
inline constexpr std::size_t kMaximumOverviewBytes = 64u * 1024u;
inline constexpr std::size_t kMaximumMetadataEntries = 128;
inline constexpr std::size_t kMaximumBackdropImages = 32;
inline constexpr std::size_t kMaximumChapters = 512;

inline std::int64_t ticksFromSeconds(double seconds) {
    if (!(seconds > 0.0)) return 0;
    return static_cast<std::int64_t>(std::llround(seconds * static_cast<double>(kTicksPerSecond)));
}

inline double secondsFromTicks(std::int64_t ticks) {
    return ticks > 0 ? static_cast<double>(ticks) / static_cast<double>(kTicksPerSecond) : 0.0;
}

// Who we are to the server. Everything a request needs besides its path.
struct Session {
    std::string serverUrl;  // scheme://host[:port][/prefix], no trailing slash
    std::string serverId;
    std::string serverName;
    std::string userId;
    std::string userName;
    std::string token;
    std::string deviceId;
    bool signedIn() const { return !token.empty() && !userId.empty() && !serverUrl.empty(); }
};

struct ServerInfo {
    std::string name, version, id;
};

struct Authentication {
    std::string token, userId, userName, serverId;
};

// One of an item's People: an actor (with the part played as `role`), a
// guest star, a director, a writer, ... The id is the person's own item.
struct Person {
    std::string id, name, type, role, primaryImageTag;
};

// A point in a video the server names (ChapterInfo): a chapter, or, by its
// MarkerType, where the opening, the credits or a commercial break begins or
// ends -- "Chapter", "IntroStart", "IntroEnd", "CreditsStart", "CreditsEnd",
// "CommercialsStart", "CommercialsEnd", and others a later server may add,
// which are kept as they came.
struct Chapter {
    std::int64_t startTicks{};
    std::string name, marker;
    bool isMarker() const { return !marker.empty() && marker != "Chapter"; }
};

// Where a list by name has a title, from the server's SortName: 'A' to 'Z',
// '#' for a digit or a sign, and for the scripts the server keeps together
// 'h' (Chinese characters, kanji among them), 'k' (kana), 'g' (Hangul) and
// 'o' (any other). 0 for none, and for a marked Latin letter, which stands
// among the plain ones and must not start a group of its own.
inline char titleLetter(std::string_view sortName) {
    if (sortName.empty()) return 0;
    const auto byte = [&](std::size_t i) -> std::uint32_t {
        return i < sortName.size() ? static_cast<unsigned char>(sortName[i]) : 0U;
    };
    const auto tail = [&](std::size_t i) { return byte(i) & 0x3FU; };
    std::uint32_t code = byte(0);
    if (code >= 0xF0) code = (code & 0x07U) << 18 | tail(1) << 12 | tail(2) << 6 | tail(3);
    else if (code >= 0xE0) code = (code & 0x0FU) << 12 | tail(1) << 6 | tail(2);
    else if (code >= 0x80) code = (code & 0x1FU) << 6 | tail(1);
    const auto within = [&](std::uint32_t first, std::uint32_t last) { return code >= first && code <= last; };
    // A full-width form stands with what it is a form of.
    if (within(0xFF01, 0xFF5E)) code -= 0xFEE0;
    if (within('a', 'z')) return static_cast<char>(code - 'a' + 'A');
    if (within('A', 'Z')) return static_cast<char>(code);
    // Signs: also general and CJK punctuation, symbols and emoji.
    if (code < 0xC0 || within(0x2000, 0x2E7F) || within(0x3000, 0x303F) || code == 0x30FB ||
        within(0x1F000, 0x1FFFF)) return '#';
    if (code < 0x250 || within(0x1E00, 0x1EFF)) return 0;
    if (within(0x3040, 0x30FF) || within(0x31F0, 0x31FF) || within(0xFF61, 0xFF9F)) return 'k';
    if (within(0x2E80, 0x2FFF) || within(0x3400, 0x9FFF) || within(0xF900, 0xFAFF) || within(0x20000, 0x3FFFF)) return 'h';
    if (within(0x1100, 0x11FF) || within(0x3130, 0x318F) || within(0xAC00, 0xD7FF)) return 'g';
    return 'o';
}

// One library entry: a view, folder, series, season, episode, movie, home
// video or photo. Emby sends the same BaseItemDto for all of them.
struct Item {
    std::string id, name, type, collectionType, container, mediaType;
    std::string seriesId, seriesName, seasonId, parentId;
    int indexNumber{-1};
    int parentIndexNumber{-1};
    int indexNumberEnd{-1};
    int productionYear{};
    bool isFolder{};
    char letter{};  // its place in a list by name (titleLetter), with Fields=SortName
    std::int64_t runTimeTicks{};
    std::int64_t positionTicks{};
    bool played{};
    // The account's own mark (UserData.IsFavorite), which QuadDeck can set.
    bool favorite{};
    int unplayedCount{-1};
    int width{};
    int height{};
    // What the orders by them go by where this client puts a list in order
    // itself (sortItems); 0 unless the request named the field (sortFields).
    int playCount{};
    std::int64_t bitrate{};  // the whole file's, in bits a second
    double frameRate{};
    std::string dateCreated, premiereDate, primaryImageTag;
    std::string lastPlayedDate;  // the account's, with Fields=UserDataLastPlayedDate
    std::int64_t size{};  // bytes, with Fields=Size; 0 for a folder
    // The file's path on the server, with Fields=Path: what finds a video
    // set's item again once a rescan has given it another id.
    std::string path;
    // An entry of a playlist: its place in it, which tells two entries of
    // the same video apart. Empty anywhere else.
    std::string playlistItemId;
    // How many items a playlist or folder holds, with Fields=ChildCount.
    int childCount{-1};
    // A folder without a picture of its own borrows a child's.
    std::string primaryImageItemId;
    double primaryImageAspect{};
    // An episode's series' poster, which an upright tile shows for it.
    std::string seriesPrimaryImageTag;
    // The first video stream's shape, width over height: its frame as
    // stored (Width/Height) and as shown (AspectRatio), 0 where not said;
    // `streamsRead` once a reply carried MediaStreams at all.
    bool streamsRead{};
    // One of them is a text subtitle in a file of its own.
    bool externalSubtitle{};
    float storedAspect{};
    float displayAspect{};
    // Optional information for a detail page; list replies often omit it.
    std::string overview, officialRating, originalTitle, videoInfo, audioInfo;
    std::optional<double> communityRating, criticRating;
    std::vector<std::string> genres, taglines, studios;
    std::vector<Person> people;
    // A person's item: PremiereDate is the birth, EndDate the death and the
    // first production location the birthplace, as the server's clients read them.
    std::string endDate;
    std::vector<std::string> productionLocations;
    // Backdrop slots retain their server index, including an invalid/empty
    // slot. A parent supplies artwork only when there is no own artwork.
    std::vector<std::string> backdropImageTags, parentBackdropImageTags;
    std::string parentBackdropItemId;
    // A video's chapters and markers in the order they come in it, from a
    // single item's reply (a list's names none unless asked).
    std::vector<Chapter> chapters;
};

// The orders the browser offers, as the server names them. Updated is
// what the server took in or changed last: a server told to keep a file's
// own date as its DateCreated lists a video it has only
// just found among the files of that date, years back, so Added does not
// bring what is new to the front. New keys go at the end; the index is
// what settings.qconfig holds.
enum class SortKey {
    Name, DateAdded, Release, Runtime, Random, LastPlayed, Size, Updated,
    PlayCount, Resolution, Bitrate, FrameRate
};
inline constexpr int kSortKeyCount = 12;

inline SortKey sortKeyFromIndex(int index) {
    return static_cast<SortKey>(std::clamp(index, 0, kSortKeyCount - 1));
}

inline const wchar_t* sortKeyName(SortKey key) {
    switch (key) {
    case SortKey::DateAdded: return L"Added";
    case SortKey::Release: return L"Released";
    case SortKey::Runtime: return L"Length";
    case SortKey::Random: return L"Random";
    case SortKey::LastPlayed: return L"Played";
    case SortKey::Size: return L"Size";
    case SortKey::Updated: return L"Updated";
    case SortKey::PlayCount: return L"Play count";
    case SortKey::Resolution: return L"Resolution";
    case SortKey::Bitrate: return L"Bitrate";
    case SortKey::FrameRate: return L"Frame rate";
    default: return L"Name";
    }
}

// The server's names (an Emby 4.11 answered 200 to each; "FileSize",
// "DateAdded" and "VideoBitRate" are a 500). DateLastSaved orders by when
// the server last wrote the item, alone and behind IsFolder; the date
// itself is not in its replies.
inline const char* sortByValue(SortKey key) {
    switch (key) {
    case SortKey::PlayCount: return "PlayCount";
    case SortKey::Resolution: return "Resolution";
    case SortKey::Bitrate: return "TotalBitrate";
    case SortKey::FrameRate: return "Framerate";
    case SortKey::Updated: return "DateLastSaved";
    case SortKey::DateAdded: return "DateCreated";
    case SortKey::Release: return "PremiereDate";
    case SortKey::Runtime: return "Runtime";
    case SortKey::Random: return "Random";
    case SortKey::LastPlayed: return "DatePlayed";
    case SortKey::Size: return "Size";
    default: return "SortName";
    }
}

// The orders in which many items are equal -- never played, or all of one
// resolution: the name decides among those, A to Z both ways round.
inline bool sortTiesByName(SortKey key) {
    return key == SortKey::PlayCount || key == SortKey::Resolution || key == SortKey::Bitrate ||
           key == SortKey::FrameRate;
}

// Newest, longest, latest, largest and most first read naturally; names A
// to Z.
inline bool sortDescendsByDefault(SortKey key) {
    return key == SortKey::DateAdded || key == SortKey::Release || key == SortKey::Runtime ||
           key == SortKey::LastPlayed || key == SortKey::Size || key == SortKey::Updated || sortTiesByName(key);
}

// What a list has to be asked for, beyond the browser's own fields, to say
// what this order goes by and for sortItems to put it in it.
inline const char* sortFields(SortKey key) {
    switch (key) {
    case SortKey::Release: return ",PremiereDate";
    case SortKey::LastPlayed: return ",UserDataLastPlayedDate";
    case SortKey::PlayCount: return ",UserDataPlayCount";
    case SortKey::Resolution: return ",Width,Height";
    case SortKey::Bitrate: return ",Bitrate";
    case SortKey::FrameRate: return ",AverageFrameRate,RealFrameRate";
    default: return "";
    }
}

// Whether an entry in this order has something to say that it does not say
// anyway: not its name or its length, nor an order no reply has a value for.
inline bool sortShowsValue(SortKey key) {
    return key != SortKey::Name && key != SortKey::Runtime && key != SortKey::Random && key != SortKey::Updated;
}

// The number the server gave an item, -1 for an id that is not one. The
// server counts up, so among two items the higher was taken in later.
inline long long itemNumber(const std::string& id) {
    if (id.empty() || id.size() > 18) return -1;
    long long value = 0;
    for (const char c : id) {
        if (c < '0' || c > '9') return -1;
        value = value * 10 + (c - '0');
    }
    return value;
}

struct MediaStream {
    int index{-1};
    std::string type, codec, language, displayTitle;
    // An external subtitle's server-side filename, when Emby provides it.
    std::string path;
    // The stream's own title; for a subtitle file beside the video, what
    // its name adds to the video's ("chs", "unibig5"), which is often all
    // that says its language.
    std::string title;
    bool isExternal{}, isDefault{}, isForced{}, isTextSubtitle{};
    int channels{};
};

struct MediaSource {
    std::string id, container, protocol, transcodingUrl;
    bool supportsDirectPlay{}, supportsDirectStream{};
    std::int64_t runTimeTicks{};
    int defaultAudioStreamIndex{-1};
    int defaultSubtitleStreamIndex{-1};
    // The subtitle named is -1, none at all, where a reply that names
    // nothing leaves the key out.
    bool subtitlesOff{};
    std::vector<MediaStream> streams;
    // This version's own chapters, where the server names them here.
    std::vector<Chapter> chapters;
};

struct PlaybackInfo {
    std::string playSessionId, errorCode;
    std::vector<MediaSource> sources;
};

struct ItemList {
    std::vector<Item> items;
    int total{};
};

// --- chapters --------------------------------------------------------------

// Whether these are only the server's own even division of a video whose
// file names no chapters (one every five minutes unless the server is told
// otherwise): from the start, each the same whole number of minutes after
// the one before, to the end of the video where its length is known.
// Nothing a viewer would look for begins at them.
inline bool chaptersAreEvenDivision(const std::vector<Chapter>& chapters, std::int64_t runTimeTicks = 0) {
    if (chapters.size() < 2 || chapters.front().startTicks != 0) return false;
    const std::int64_t step = chapters[1].startTicks;
    if (step <= 0 || step % (60 * kTicksPerSecond) != 0) return false;
    for (std::size_t i = 1; i < chapters.size(); ++i) {
        if (chapters[i].startTicks - chapters[i - 1].startTicks != step) return false;
    }
    // The division goes on to the end: a last part longer than the others
    // is a file's own.
    if (runTimeTicks > 0 && runTimeTicks - chapters.back().startTicks > step) return false;
    return true;
}

// The chapters a video is shown with: those of `all` that are chapters and
// not markers, inside its length where that is known, one for each start.
// None where fewer than two are left, or only the server's even division.
inline std::vector<Chapter> shownChapters(const std::vector<Chapter>& all, std::int64_t runTimeTicks = 0) {
    std::vector<Chapter> chapters;
    for (const auto& chapter : all) {
        if (chapter.isMarker() || chapter.startTicks < 0) continue;
        if (runTimeTicks > 0 && chapter.startTicks >= runTimeTicks) continue;
        if (!chapters.empty() && chapters.back().startTicks == chapter.startTicks) continue;
        chapters.push_back(chapter);
    }
    if (chapters.size() < 2 || chaptersAreEvenDivision(chapters, runTimeTicks)) chapters.clear();
    return chapters;
}

// The chapter a time is in: the last that starts at or before it, -1 before
// the first.
inline int chapterAt(const std::vector<Chapter>& chapters, std::int64_t ticks) {
    int found = -1;
    for (std::size_t i = 0; i < chapters.size() && chapters[i].startTicks <= ticks; ++i) found = static_cast<int>(i);
    return found;
}

// What a chapter is called: its name, or its number where it has none.
inline std::string chapterTitle(const Chapter& chapter, std::size_t index) {
    return chapter.name.empty() ? "Chapter " + std::to_string(index + 1) : chapter.name;
}

// What a stretch of a video that can be skipped is.
enum class SkipOffer { None, Intro, Credits, Commercials };

// A stretch its server marks among a video's chapters: its opening, its
// credits, which may come in parts with a scene between them, or a
// commercial break, of which there may be several. One with no end of its
// own (-1) runs to the end of the video.
struct SkipRange {
    SkipOffer kind{SkipOffer::None};
    std::int64_t startTicks{}, endTicks{-1};
    bool operator==(const SkipRange&) const = default;
};

// From a video's chapters in the order of their starts: each marker that
// begins a stretch inside the video, to the first after it that ends its
// kind. Where its kind begins again before that no end is marked for it: an
// opening then runs to whatever comes next, the credits from where they last
// begin to the end of the video, and a break is left out -- a skip may not
// pass over the programme.
inline std::vector<SkipRange> skipMarks(const std::vector<Chapter>& all, std::int64_t runTimeTicks = 0) {
    struct Pair {
        std::string_view start, end;
        SkipOffer kind;
    };
    static constexpr std::array kPairs{Pair{"IntroStart", "IntroEnd", SkipOffer::Intro},
                                       Pair{"CreditsStart", "CreditsEnd", SkipOffer::Credits},
                                       Pair{"CommercialsStart", "CommercialsEnd", SkipOffer::Commercials}};
    const auto inside = [&](std::int64_t ticks) { return ticks >= 0 && (runTimeTicks <= 0 || ticks < runTimeTicks); };
    std::vector<SkipRange> ranges;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& entry = all[i];
        const auto pair = std::find_if(kPairs.begin(), kPairs.end(),
                                       [&](const Pair& each) { return each.start == entry.marker; });
        if (pair == kPairs.end() || !inside(entry.startTicks)) continue;
        std::int64_t end = -1, again = -1;
        for (std::size_t later = i + 1; later < all.size(); ++later) {
            const std::int64_t at = all[later].startTicks;
            if (at <= entry.startTicks) continue;
            if (end < 0 && all[later].marker == pair->end) end = at;
            if (again < 0 && all[later].marker == pair->start && inside(at)) again = at;
        }
        if (again >= 0 && again < end) end = -1;
        if (end < 0) {
            if (pair->kind == SkipOffer::Commercials) continue;
            if (pair->kind == SkipOffer::Credits && (again >= 0 || entry.startTicks == 0)) continue;
            if (pair->kind == SkipOffer::Intro) {
                if (i + 1 >= all.size() || all[i + 1].startTicks <= entry.startTicks) continue;
                end = all[i + 1].startTicks;
            }
        }
        ranges.push_back({pair->kind, entry.startTicks, end});
    }
    return ranges;
}

// What there is to skip at a time of the video, until two seconds before it
// ends -- by then the skip would save nothing; of two that overlap the one
// begun last, as a break among the credits. Kind None for nothing. One with no more than that left of the
// video after it ends with the video: its end is then -1.
inline SkipRange skipRangeAt(const std::vector<SkipRange>& ranges, std::int64_t ticks,
                             std::int64_t runTimeTicks = 0) {
    const std::int64_t margin = 2 * kTicksPerSecond;
    for (auto each = ranges.rbegin(); each != ranges.rend(); ++each) {
        SkipRange range = *each;
        if (runTimeTicks > 0 && range.endTicks >= runTimeTicks - margin) range.endTicks = -1;
        const std::int64_t end = range.endTicks >= 0 ? range.endTicks : runTimeTicks;
        if (ticks >= range.startTicks && (end <= 0 || ticks < end - margin)) return range;
    }
    return {};
}

// --- classification --------------------------------------------------------

inline bool isPlayableVideo(const Item& item) {
    if (item.isFolder) return false;
    return item.type == "Movie" || item.type == "Episode" || item.type == "Video" ||
           item.type == "MusicVideo" || item.type == "Trailer" || item.mediaType == "Video";
}

inline bool isPhoto(const Item& item) {
    return !item.isFolder && (item.type == "Photo" || item.mediaType == "Photo");
}

inline bool isPlaylist(const Item& item) { return item.type == "Playlist"; }

// Whether a narrow list gives `item` two lines (PanelRow::twoLine): what
// says something at its right end -- a length, how many a playlist holds.
// The others only open and keep to their name.
inline bool listedInTwoLines(const Item& item) {
    return isPlayableVideo(item) || isPhoto(item) || isPlaylist(item);
}

inline bool isBrowsable(const Item& item) {
    if (item.isFolder) return true;
    return item.type == "CollectionFolder" || item.type == "UserView" || item.type == "Series" ||
           item.type == "Season" || item.type == "Folder" || item.type == "PhotoAlbum" ||
           item.type == "BoxSet" || item.type == "Playlist" || item.type == "Channel";
}

// The subtitle codecs the server can hand over as text, as it names them.
// Bitmap subtitles (PGS, VobSub) are not: the server would have to burn
// them in. One inside the file is shown from the file instead.
inline constexpr std::array<const char*, 12> kTextSubtitleCodecs{
    "subrip", "srt", "ass", "ssa", "webvtt", "vtt", "mov_text", "text", "tx3g", "ttml", "microdvd", "sami"};

// The picture subtitle codecs, as the server names them. The server hands
// none over as text; they are named to it so that a file is handed over
// whole whatever subtitle it holds (playbackInfoBody), and one inside the
// file is then shown from the file (2026-11-24; before, none was drawn).
inline constexpr std::array<const char*, 11> kPictureSubtitleCodecs{
    "pgssub", "pgs", "sup", "hdmv_pgs_subtitle", "dvdsub", "dvd_subtitle", "vobsub", "idx",
    "dvbsub", "dvb_subtitle", "xsub"};

// The bit rate the server may assume the link carries: above any file's, so
// that none is transcoded down. It fits the 32-bit field of older servers.
inline constexpr int kDirectPlayBitrate = 2'000'000'000;

inline bool isTextSubtitleCodec(std::string codec) {
    std::transform(codec.begin(), codec.end(), codec.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::any_of(kTextSubtitleCodecs.begin(), kTextSubtitleCodecs.end(),
                       [&](const char* text) { return codec == text; });
}

// A stream of pictures: not one the server hands over as text, but one the
// player shows from the file itself when it is inside it.
inline bool isPictureSubtitleCodec(std::string codec) {
    std::transform(codec.begin(), codec.end(), codec.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::any_of(kPictureSubtitleCodecs.begin(), kPictureSubtitleCodecs.end(),
                       [&](const char* picture) { return codec == picture; });
}

// A subtitle stream whose own format is ASS or its predecessor; the server
// hands such a stream over unconverted at Stream.ass (a 4.11 did for one
// beside the video and for one inside the container alike).
inline bool isAssSubtitleCodec(std::string codec) {
    std::transform(codec.begin(), codec.end(), codec.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return codec == "ass" || codec == "ssa";
}

// --- strings ---------------------------------------------------------------

inline std::string urlEncode(std::string_view value) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size() * 3);
    for (const char c : value) {
        const auto byte = static_cast<unsigned char>(c);
        const bool unreserved = (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') ||
                                (byte >= '0' && byte <= '9') || byte == '-' || byte == '_' ||
                                byte == '.' || byte == '~';
        if (unreserved) {
            out.push_back(c);
        } else {
            out.push_back('%');
            out.push_back(hex[byte >> 4]);
            out.push_back(hex[byte & 0x0F]);
        }
    }
    return out;
}

// "192.168.1.2:8096" -> "http://192.168.1.2:8096"; trailing slashes go.
inline std::string normalizeServerUrl(std::string url) {
    const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
    url.erase(url.begin(), std::find_if(url.begin(), url.end(), notSpace));
    url.erase(std::find_if(url.rbegin(), url.rend(), notSpace).base(), url.end());
    if (url.empty()) return url;
    std::string lower = url;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower.rfind("http://", 0) != 0 && lower.rfind("https://", 0) != 0) url = "http://" + url;
    // Credentials pasted into the address would be logged and stored; the
    // sign-in dialog is where they go.
    const auto authority = url.find("://") + 3;
    const auto authorityEnd = url.find('/', authority);
    const auto at = url.find('@', authority);
    if (at != std::string::npos && (authorityEnd == std::string::npos || at < authorityEnd)) {
        url.erase(authority, at + 1 - authority);
    }
    while (url.size() > 8 && url.back() == '/') url.pop_back();
    return url;
}

// The X-Emby-Authorization value every request carries.
inline std::string authorizationHeader(const std::string& deviceId) {
    return std::string("MediaBrowser Client=\"") + kClientName + "\", Device=\"" + kDeviceName +
           "\", DeviceId=\"" + deviceId + "\", Version=\"" + kBuildVersion + "\"";
}

// --- request paths (relative to the server URL) ----------------------------

inline std::string publicInfoPath() { return "/System/Info/Public"; }
inline std::string authenticatePath() { return "/Users/AuthenticateByName"; }
inline std::string logoutPath() { return "/Sessions/Logout"; }

inline std::string authenticateBody(const std::string& userName, const std::string& password) {
    nlohmann::json body;
    body["Username"] = userName;
    body["Pw"] = password;
    return body.dump();
}

inline std::string viewsPath(const std::string& userId) {
    return "/Users/" + urlEncode(userId) + "/Views";
}

struct ItemsQuery {
    std::string parentId;
    std::string includeTypes;  // "Series", "Movie,Video", ...
    std::string sortBy{"SortName"};
    std::string sortOrder{"Ascending"};
    std::string nameStartsWith;
    std::string searchTerm;
    std::string fields;
    std::string filters;       // "IsUnplayed", "IsFavorite,IsUnplayed"
    std::string personIds;     // what a person is credited in
    // Only what has this genre or tag, by name; this studio, by its id or,
    // without one, its name; this year.
    std::string genres, tags, studioIds, studios, years;
    bool recursive{};
    int startIndex{};
    int limit{300};
};

// Folders first, then the chosen order, and the name among those equal in
// it (sortTiesByName); the server takes one order per sort field as a comma
// list. Random cannot be combined and never has folders first. An unknown SortBy is a 500 from the server, so only the
// names sortByValue knows are ever sent.
inline void applySort(ItemsQuery& query, SortKey key, bool descending, bool foldersFirst) {
    const char* order = descending ? "Descending" : "Ascending";
    if (key == SortKey::Random) {
        query.sortBy = "Random";
        query.sortOrder.clear();
        return;
    }
    if (foldersFirst) {
        query.sortBy = std::string("IsFolder,") + sortByValue(key);
        query.sortOrder = std::string("Ascending,") + order;
    } else {
        query.sortBy = sortByValue(key);
        query.sortOrder = order;
    }
    if (sortTiesByName(key)) {
        query.sortBy += ",SortName";
        query.sortOrder += ",Ascending";
    }
}

inline std::string itemsPath(const std::string& userId, const ItemsQuery& query) {
    std::string path = "/Users/" + urlEncode(userId) + "/Items?";
    std::vector<std::string> params;
    if (!query.parentId.empty()) params.push_back("ParentId=" + urlEncode(query.parentId));
    if (!query.includeTypes.empty()) params.push_back("IncludeItemTypes=" + urlEncode(query.includeTypes));
    if (query.recursive) params.push_back("Recursive=true");
    if (!query.sortBy.empty()) params.push_back("SortBy=" + urlEncode(query.sortBy));
    if (!query.sortOrder.empty()) params.push_back("SortOrder=" + urlEncode(query.sortOrder));
    if (!query.nameStartsWith.empty()) params.push_back("NameStartsWith=" + urlEncode(query.nameStartsWith));
    if (!query.searchTerm.empty()) params.push_back("SearchTerm=" + urlEncode(query.searchTerm));
    if (!query.filters.empty()) params.push_back("Filters=" + urlEncode(query.filters));
    if (!query.personIds.empty()) params.push_back("PersonIds=" + urlEncode(query.personIds));
    if (!query.genres.empty()) params.push_back("Genres=" + urlEncode(query.genres));
    if (!query.tags.empty()) params.push_back("Tags=" + urlEncode(query.tags));
    if (!query.studioIds.empty()) params.push_back("StudioIds=" + urlEncode(query.studioIds));
    if (!query.studios.empty()) params.push_back("Studios=" + urlEncode(query.studios));
    if (!query.years.empty()) params.push_back("Years=" + urlEncode(query.years));
    if (!query.fields.empty()) params.push_back("Fields=" + urlEncode(query.fields));
    params.push_back("StartIndex=" + std::to_string(std::max(0, query.startIndex)));
    params.push_back("Limit=" + std::to_string(std::max(1, query.limit)));
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (i > 0) path += '&';
        path += params[i];
    }
    return path;
}

// --- what a browser page asks for --------------------------------------------

// The pages listed with /Users/{id}/Items: a library from the home page, a
// folder inside one, and a playlist. A 4.11 server lists a playlist's
// entries under ParentId like a folder's children, in the playlist's own
// order when no SortBy is sent, and honours SortBy and Filters there --
// /Playlists/{id}/Items gives the same order but ignores Filters.
// Favorites is every item the account marked, whichever library holds it.
// Person is every title a person is credited in, whichever library holds it.
enum class ListKind { Library, Folder, Playlist, Favorites, Person };

// What a person's page lists: the films, series, episodes (a guest part)
// and other videos that name them, as the server's own person page does.
// A series' regular cast is on the series, not on each of its episodes.
inline constexpr const char* kPersonItemTypes = "Movie,Series,Episode,Video";

// What a favorites page lists: what the browser can open or play. Music,
// people and the libraries themselves are left out.
inline constexpr const char* kFavoriteItemTypes =
    "Movie,Series,Season,Episode,Video,MusicVideo,Trailer,Photo,PhotoAlbum,Folder,BoxSet,Playlist";

// Whether the favorites page would list the item, and so whether the
// browser shows and offers its mark: a library marked elsewhere could be
// neither seen there nor unmarked from it.
inline bool listedAmongFavorites(const Item& item) {
    const std::string_view types = kFavoriteItemTypes;
    for (std::size_t start = 0; !item.type.empty() && start < types.size();) {
        const std::size_t end = std::min(types.find(',', start), types.size());
        if (types.substr(start, end - start) == item.type) return true;
        start = end + 1;
    }
    return false;
}

struct ListPage {
    ListKind kind{ListKind::Folder};
    std::string id;              // the ParentId; none for Favorites; the person's for Person
    std::string collectionType;  // a library's: tvshows, movies, homevideos, boxsets, playlists, ...
    std::string itemType;        // what was opened: Folder, BoxSet, PhotoAlbum, ...
    // A playlist in the order it was put together rather than the browser's.
    bool ownOrder{true};
};

// What a library's titles can be narrowed by, in the order the browser
// offers them. One value of each at most.
enum class FilterKind { Genre, Year, Tag, Studio };
inline constexpr std::size_t kFilterKindCount = 4;
inline constexpr std::size_t kMaximumFilterValues = 500;

inline const wchar_t* filterKindName(FilterKind kind) {
    switch (kind) {
    case FilterKind::Year: return L"Year";
    case FilterKind::Tag: return L"Tag";
    case FilterKind::Studio: return L"Studio";
    default: return L"Genre";
    }
}

// A genre, tag, studio or year as the server lists it: its name, and its
// id where it has one.
struct FilterValue {
    std::string name, id;
    bool operator==(const FilterValue&) const = default;
};

// What a library's page is narrowed to: a value for each kind, empty for
// a kind that is not narrowed.
struct ListFilter {
    std::array<FilterValue, kFilterKindCount> values{};
    const FilterValue& of(FilterKind kind) const { return values[static_cast<std::size_t>(kind)]; }
    FilterValue& of(FilterKind kind) { return values[static_cast<std::size_t>(kind)]; }
    std::size_t count() const {
        return static_cast<std::size_t>(std::count_if(values.begin(), values.end(),
                                                      [](const FilterValue& value) { return !value.name.empty(); }));
    }
    bool any() const { return count() > 0; }
    bool operator==(const ListFilter&) const = default;
};

struct ListArrangement {
    SortKey sort{SortKey::Name};
    bool descending{};
    bool unplayed{};
    bool flat{};       // every video under the page, not its folders
    bool favorites{};  // only what the account marked, anywhere under the page
    ListFilter filter; // a library's titles of one genre, year, tag, studio
    bool inProgress{}; // only the videos watched part way, anywhere under the page
};

// The Filters a list or a search is asked with; the server takes them as
// one comma list, every one of them holding.
inline std::string arrangementFilters(bool unplayed, bool favorites, bool inProgress = false) {
    std::string filters;
    for (const auto& [on, name] : {std::pair{favorites, "IsFavorite"}, std::pair{unplayed, "IsUnplayed"},
                                   std::pair{inProgress, "IsResumable"}}) {
        if (on) filters += (filters.empty() ? "" : ",") + std::string(name);
    }
    return filters;
}

// What has a place to go on from: a video. The server's IsResumable lets a
// series, a season or a box set with such a video through as well, but no
// folder on the way to one.
inline constexpr const char* kInProgressItemTypes = "Movie,Episode,Video,MusicVideo,Trailer";

// The one type a library lists recursively whatever its folders are, or
// nothing for a library that is walked.
inline const char* libraryItemType(const ListPage& page) {
    if (page.kind != ListKind::Library) return "";
    if (page.collectionType == "tvshows") return "Series";
    if (page.collectionType == "movies") return "Movie";
    return "";
}

// Whether a library's page offers to narrow its titles by genre, year, tag
// and studio: a library of videos, as the home page's latest are of. Its
// folders' pages do not -- a folder is walked, and what it holds is seen.
// Nor does a TV library while only what is in progress is listed: that
// lists episodes, which the server does not match by their series' genre,
// tag or studio.
inline bool listTakesFilter(const ListPage& page, bool inProgress = false) {
    if (page.kind != ListKind::Library) return false;
    const std::string& type = page.collectionType;
    if (inProgress && type == "tvshows") return false;
    return type.empty() || type == "movies" || type == "tvshows" || type == "homevideos" || type == "musicvideos";
}

// The titles a narrowed library lists where it is otherwise walked by
// folder, and the titles whose genres, years, tags and studios are offered:
// films, series and single videos, not every episode of a series.
inline constexpr const char* kFilteredItemTypes = "Movie,Series,Video,MusicVideo";

inline std::string filterItemTypes(const ListPage& page) {
    const std::string type = libraryItemType(page);
    return type.empty() ? kFilteredItemTypes : type;
}

// The request for the values of one kind found among a library's titles:
// /Genres, /Years, /Tags or /Studios, each answering {Items:[{Name, Id}]}.
inline std::string filterValuesPath(FilterKind kind, const std::string& userId, const ListPage& page) {
    const char* root = kind == FilterKind::Year ? "/Years" : kind == FilterKind::Tag ? "/Tags"
                     : kind == FilterKind::Studio ? "/Studios" : "/Genres";
    return std::string(root) + "?UserId=" + urlEncode(userId) + "&ParentId=" + urlEncode(page.id) +
           "&IncludeItemTypes=" + urlEncode(filterItemTypes(page)) +
           "&Recursive=true&SortBy=SortName&SortOrder=Ascending&EnableImages=false&EnableUserData=false";
}

// Whether a library's items have posters. Nothing is looked up for home
// videos and photos: their pictures are frames and the photos themselves,
// which a portrait tile only letterboxes.
inline bool libraryHasPosters(std::string_view collectionType) {
    return collectionType != "homevideos" && collectionType != "photos";
}

// Whether the page can be shown without its folders. A library of series
// or movies already is; a library of box sets or of playlists lists those,
// and a box set or a playlist its own entries. Series and seasons keep
// their hierarchy instead of recursively flattening it.
inline bool listTakesFlat(const ListPage& page) {
    if (page.kind == ListKind::Playlist || page.kind == ListKind::Favorites || page.kind == ListKind::Person) {
        return false;
    }
    if (page.kind == ListKind::Library) {
        return std::string_view(libraryItemType(page)).empty() && page.collectionType != "boxsets" &&
               page.collectionType != "playlists";
    }
    return page.itemType != "BoxSet" && page.itemType != "Playlist" &&
           page.itemType != "Series" && page.itemType != "Season";
}

inline bool listInOwnOrder(const ListPage& page) {
    return page.kind == ListKind::Playlist && page.ownOrder;
}

inline ItemsQuery listQuery(const ListPage& page, const ListArrangement& arrangement, int startIndex,
                            int limit, const std::string& fields) {
    ItemsQuery query;
    query.parentId = page.id;
    query.startIndex = startIndex;
    query.limit = limit;
    query.fields = fields;
    query.filters = arrangementFilters(arrangement.unplayed, arrangement.favorites, arrangement.inProgress);
    const std::string type = libraryItemType(page);
    const bool flat = arrangement.flat && listTakesFlat(page);
    // Narrowed, a library walked by folder lists its matching titles from
    // every folder beneath it, as its favorites are.
    const bool narrowed = listTakesFilter(page, arrangement.inProgress) && arrangement.filter.any();
    if (narrowed) {
        query.genres = arrangement.filter.of(FilterKind::Genre).name;
        query.tags = arrangement.filter.of(FilterKind::Tag).name;
        query.years = arrangement.filter.of(FilterKind::Year).name;
        const auto& studio = arrangement.filter.of(FilterKind::Studio);
        if (!studio.id.empty()) query.studioIds = studio.id;
        else query.studios = studio.name;
    }
    // Only the marked, under a page walked by folder or listing one type:
    // from every folder beneath it, since a mark is on a video or folder
    // anywhere below, which the unmarked folders between would hide. A box
    // set or a playlist, and their libraries, list what they hold, so the
    // filter keeps the marked among those.
    const bool marked = arrangement.favorites && !flat && (!type.empty() || listTakesFlat(page));
    // Only what is watched part way, under the same pages: the videos alone,
    // from every folder beneath, with whatever else narrows the page.
    const bool started = arrangement.inProgress && (!type.empty() || listTakesFlat(page));
    if (page.kind == ListKind::Favorites) {
        // Every library at once, as one list: the series, folders and box
        // sets first, as a folder's page shows them, then the videos.
        query.parentId.clear();
        query.includeTypes = arrangement.inProgress ? kInProgressItemTypes : kFavoriteItemTypes;
        query.recursive = true;
        query.filters = arrangementFilters(arrangement.unplayed, true, arrangement.inProgress);
        applySort(query, arrangement.sort, arrangement.descending, true);
    } else if (page.kind == ListKind::Person) {
        // Every library at once too; the page puts the films, series and
        // episodes under their own headings, so folders need not lead.
        query.parentId.clear();
        query.personIds = page.id;
        // Under the headings that page has, its series' aside.
        query.includeTypes = arrangement.inProgress ? "Movie,Episode,Video" : kPersonItemTypes;
        query.recursive = true;
        applySort(query, arrangement.sort, arrangement.descending, false);
    } else if (page.kind == ListKind::Playlist) {
        if (page.ownOrder) {
            // No SortBy at all: the server's answer is the playlist's order.
            query.sortBy.clear();
            query.sortOrder.clear();
        } else {
            applySort(query, arrangement.sort, arrangement.descending, false);
        }
    } else if (started) {
        query.includeTypes = kInProgressItemTypes;
        query.recursive = true;
        applySort(query, arrangement.sort, arrangement.descending, false);
    } else if (marked) {
        // The favorites page's list, of this page alone: the series,
        // seasons, folders and box sets first, then the videos.
        query.includeTypes = kFavoriteItemTypes;
        query.recursive = true;
        applySort(query, arrangement.sort, arrangement.descending, true);
    } else if (!type.empty()) {
        query.includeTypes = type;
        query.recursive = true;
        applySort(query, arrangement.sort, arrangement.descending, false);
    } else if (flat) {
        query.includeTypes = "Video,Photo,Movie,Episode";
        query.recursive = true;
        applySort(query, arrangement.sort, arrangement.descending, false);
    } else if (narrowed) {
        query.includeTypes = kFilteredItemTypes;
        query.recursive = true;
        applySort(query, arrangement.sort, arrangement.descending, false);
    } else {
        // Folders first, then the chosen order, as the server's own client
        // shows a home-video or photo library.
        applySort(query, arrangement.sort, arrangement.descending, true);
    }
    return query;
}

// How many a further page of a list asks for: `pageLimit`, or in the
// server's random order as many as the list was drawn with (`drawnWith`, the
// length its first page or its refresh asked for). A 4.x server draws a new
// random order for each request from the start and remembers it by the
// query's length, not its start: a further page of the same length goes on
// through that draw, one of another length through another, repeating
// titles shown and passing over others.
inline int furtherPageLimit(int pageLimit, int drawnWith, bool serverRandom) {
    return serverRandom && drawnWith > 0 ? drawnWith : pageLimit;
}

// Leaves in `fresh` only the entries `shown` does not hold, in the order
// they came. An entry is the item and its place in a playlist, which may
// hold a video twice.
inline void keepUnlisted(std::vector<Item>& fresh, const std::vector<Item>& shown) {
    std::unordered_set<std::string> listed;
    listed.reserve(shown.size());
    const auto key = [](const Item& item) { return item.id + '\n' + item.playlistItemId; };
    for (const auto& item : shown) listed.insert(key(item));
    std::erase_if(fresh, [&](const Item& item) { return listed.contains(key(item)); });
}

// What a search finds: the titles a word of which starts with `term`, at
// any depth under `parentId` -- a library, or the library, folder, show or
// season the search was opened in. The browser orders them itself.
inline constexpr const char* kSearchItemTypes = "Series,Movie,Episode,Video,Photo";

// Whether a search can be kept to what is under the page: a library, a
// folder, a show or a season holds what it lists. A box set and a playlist
// only point at theirs -- a 4.x server answers a search under a box set
// with a 500 and under the box-set library with nothing -- and the
// favorites and a person's titles are in every library.
inline bool searchableUnder(const ListPage& page) {
    if (page.id.empty()) return false;
    if (page.kind == ListKind::Library) return page.collectionType != "boxsets" && page.collectionType != "playlists";
    return page.kind == ListKind::Folder && page.itemType != "BoxSet" && page.itemType != "Playlist";
}

inline ItemsQuery searchQuery(const std::string& parentId, const std::string& term, const std::string& filters,
                              int limit, const std::string& fields, const char* types = kSearchItemTypes) {
    ItemsQuery query;
    query.parentId = parentId;
    query.recursive = true;
    query.includeTypes = types;
    query.searchTerm = term;
    query.filters = filters;
    query.limit = limit;
    query.fields = fields;
    return query;
}

// Both hierarchy endpoints support Fields and page bounds. Omit bounds by
// default so the neighbour walk can still ask for the whole series.
inline std::string seasonsPath(const std::string& seriesId, const std::string& userId,
                               const std::string& fields = kBrowserItemFields, int startIndex = 0,
                               int limit = 0) {
    std::string path = "/Shows/" + urlEncode(seriesId) + "/Seasons?UserId=" + urlEncode(userId);
    if (!fields.empty()) path += "&Fields=" + urlEncode(fields);
    if (limit > 0) {
        path += "&StartIndex=" + std::to_string(std::max(0, startIndex));
        path += "&Limit=" + std::to_string(limit);
    }
    return path;
}

inline std::string episodesPath(const std::string& seriesId, const std::string& userId,
                                const std::string& seasonId = {}, const std::string& fields = kBrowserItemFields,
                                int startIndex = 0, int limit = 0) {
    std::string path = "/Shows/" + urlEncode(seriesId) + "/Episodes?UserId=" + urlEncode(userId);
    if (!seasonId.empty()) path += "&SeasonId=" + urlEncode(seasonId);
    if (!fields.empty()) path += "&Fields=" + urlEncode(fields);
    if (limit > 0) {
        path += "&StartIndex=" + std::to_string(std::max(0, startIndex));
        path += "&Limit=" + std::to_string(limit);
    }
    return path;
}

// The account's Continue watching, in the server's own order.
inline std::string resumePath(const std::string& userId, int limit,
                              const std::string& fields = kBrowserItemFields, int startIndex = 0) {
    std::string path = "/Users/" + urlEncode(userId) + "/Items/Resume?MediaTypes=Video";
    if (startIndex > 0) path += "&StartIndex=" + std::to_string(startIndex);
    path += "&Limit=" + std::to_string(std::max(1, limit));
    if (!fields.empty()) path += "&Fields=" + urlEncode(fields);
    return path;
}

// The episode each series the account is part-way through goes on with.
inline std::string nextUpPath(const std::string& userId, int limit,
                              const std::string& fields = kBrowserItemFields) {
    std::string path = "/Shows/NextUp?UserId=" + urlEncode(userId) + "&Limit=" + std::to_string(std::max(1, limit));
    if (!fields.empty()) path += "&Fields=" + urlEncode(fields);
    return path;
}

// What a library took in last, newest first: a bare array, a series
// standing for several of its episodes taken in together.
inline std::string latestPath(const std::string& userId, const std::string& parentId, int limit,
                              const std::string& fields = kBrowserItemFields) {
    std::string path = "/Users/" + urlEncode(userId) + "/Items/Latest?ParentId=" + urlEncode(parentId) +
                       "&Limit=" + std::to_string(std::max(1, limit));
    if (!fields.empty()) path += "&Fields=" + urlEncode(fields);
    return path;
}

// Whether the home page shows what a library took in last: one of videos.
// A library of box sets or playlists lists what other libraries hold, and
// music, books and live television are not played here. A library of mixed
// content names no type.
inline bool libraryHasLatest(const Item& library) {
    if (library.id.empty() || (library.type != "CollectionFolder" && library.type != "UserView")) return false;
    const std::string& type = library.collectionType;
    return type.empty() || type == "movies" || type == "tvshows" || type == "homevideos" || type == "musicvideos";
}

// Whether a library holds the titles it lists. One of box sets or of
// playlists lists titles other libraries hold, and so does the folders
// view, every library's folders under one view.
inline bool libraryHoldsItsTitles(std::string_view collectionType) {
    return collectionType != "boxsets" && collectionType != "playlists" && collectionType != "folders";
}

// Whether what a page lists is in the library the page is under: a box set
// and a playlist only point at their entries, the favorites and a person's
// titles are in every library.
inline bool listHoldsItsTitles(const ListPage& page) {
    if (page.kind == ListKind::Playlist || page.kind == ListKind::Favorites || page.kind == ListKind::Person) {
        return false;
    }
    if (page.kind == ListKind::Library) return libraryHoldsItsTitles(page.collectionType);
    return page.itemType != "BoxSet" && page.itemType != "Playlist";
}

// ParentId, which the neighbour walk needs, only comes when asked for; so
// does Path, which a video set keeps of the item it plays.
inline std::string itemPath(const std::string& userId, const std::string& itemId) {
    return "/Users/" + urlEncode(userId) + "/Items/" + urlEncode(itemId) +
           "?Fields=" + urlEncode(std::string(kBrowserItemFields) + ",Path,Chapters");
}

// --- a video set's items ---------------------------------------------------------

// Which of these items the server still has: those it lists back. An id it
// does not list is gone, or another account's.
inline std::string itemsByIdPath(const std::string& userId, const std::vector<std::string>& ids) {
    std::string list;
    for (const auto& id : ids) list += (list.empty() ? "" : ",") + id;
    return "/Users/" + urlEncode(userId) + "/Items?Ids=" + urlEncode(list) +
           "&Fields=Path&EnableImages=false&EnableUserData=false&Limit=" +
           std::to_string(std::max<std::size_t>(1, ids.size()));
}

// Those items with the account's marks, and what the orders by plays and by
// the last play go by, nothing else: a list shown as it was left takes what
// this client changed meanwhile without being asked for again
// (takeUserData).
inline std::string userDataByIdPath(const std::string& userId, const std::vector<std::string>& ids) {
    std::string list;
    for (const auto& id : ids) list += (list.empty() ? "" : ",") + id;
    return "/Users/" + urlEncode(userId) + "/Items?Ids=" + urlEncode(list) + "&Fields=" +
           urlEncode("UserDataPlayCount,UserDataLastPlayedDate") + "&EnableImages=false&Limit=" +
           std::to_string(std::max<std::size_t>(1, ids.size()));
}

// What the account's marks say of an item -- played, favorite, how far
// it was watched, how often and when last, a series' or a season's unplayed
// count -- taken from `fresh` into every entry of `items` with its id;
// nothing else of an entry changes, nor the order. True if any entry changed.
inline bool takeUserData(std::vector<Item>& items, const std::vector<Item>& fresh) {
    std::unordered_map<std::string_view, const Item*> byId;
    for (const auto& now : fresh) byId.emplace(now.id, &now);
    bool changed = false;
    for (auto& entry : items) {
        const auto found = byId.find(entry.id);
        if (found == byId.end()) continue;
        const Item& now = *found->second;
        if (entry.played != now.played || entry.favorite != now.favorite ||
            entry.positionTicks != now.positionTicks || entry.unplayedCount != now.unplayedCount ||
            entry.playCount != now.playCount || entry.lastPlayedDate != now.lastPlayedDate) {
            changed = true;
        }
        entry.played = now.played;
        entry.favorite = now.favorite;
        entry.positionTicks = now.positionTicks;
        entry.unplayedCount = now.unplayedCount;
        entry.playCount = now.playCount;
        entry.lastPlayedDate = now.lastPlayedDate;
    }
    return changed;
}

// What a video set remembers of an Emby item, to find it again when the
// server has given it another id.
struct RefindKey {
    std::string name, seriesName, type, path;
    int season{-1};
    int episode{-1};
    int year{};
};

namespace detail {

inline std::string lowerAscii(std::string text) {
    for (auto& character : text) {
        if (character >= 'A' && character <= 'Z') character = static_cast<char>(character - 'A' + 'a');
    }
    return text;
}

// A server path as compared: either slash, any case.
inline std::string comparablePath(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    return lowerAscii(std::move(path));
}

// The file's name without its folders or its extension.
inline std::string pathStem(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const auto dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) name.resize(dot);
    return name;
}

}  // namespace detail

// The search that may list it again: by its name (by its file's name when
// it had none), of its type, anywhere in the libraries. Empty when there is
// nothing to search by.
inline std::string refindPath(const std::string& userId, const RefindKey& key) {
    ItemsQuery query;
    query.searchTerm = !key.name.empty() ? key.name : detail::pathStem(key.path);
    if (query.searchTerm.empty()) return {};
    query.includeTypes = key.type;
    query.recursive = true;
    query.fields = "Path";
    query.sortBy = "SortName";
    query.limit = 100;
    return itemsPath(userId, query);
}

// The one of `candidates` that is the item it remembers: the one at the
// same path on the server; else the only one of its type and name -- for an
// episode of the same series, season and number, for anything else of the
// same year when both say -- and none when that is several.
inline std::optional<Item> refindMatch(const std::vector<Item>& candidates, const RefindKey& key) {
    if (!key.path.empty()) {
        const auto wanted = detail::comparablePath(key.path);
        for (const auto& item : candidates) {
            if (!item.path.empty() && detail::comparablePath(item.path) == wanted) return item;
        }
    }
    if (key.name.empty()) return std::nullopt;
    const auto name = detail::lowerAscii(key.name);
    const auto series = detail::lowerAscii(key.seriesName);
    std::optional<Item> found;
    for (const auto& item : candidates) {
        if (item.isFolder || (!key.type.empty() && item.type != key.type) ||
            detail::lowerAscii(item.name) != name) continue;
        if (key.type == "Episode") {
            if (detail::lowerAscii(item.seriesName) != series || item.parentIndexNumber != key.season ||
                item.indexNumber != key.episode) continue;
        } else if (key.year > 0 && item.productionYear > 0 && item.productionYear != key.year) {
            continue;
        }
        if (found) return std::nullopt;
        found = item;
    }
    return found;
}

// --- which videos of a list have subtitles -------------------------------------

// A list's items do not say whether they have subtitles: a 4.11 server
// sends no HasSubtitles in them, and MediaStreams runs to megabytes for a
// video with a hundred subtitle files beside it. Asked for by id, the
// server answers with those that have a stream of a text codec
// (SubtitleCodecs filters by each stream's codec; HasSubtitles=true would
// count a video with only PGS, which the player could not show when this
// was written; it shows one inside the file now, and the mark still counts
// text only).
inline std::string subtitledItemsPath(const std::string& userId, const std::vector<std::string>& ids) {
    std::string list;
    for (const auto& id : ids) list += (list.empty() ? "" : ",") + id;
    std::string codecs;
    for (const char* codec : kTextSubtitleCodecs) codecs += (codecs.empty() ? "" : ",") + std::string(codec);
    return "/Users/" + urlEncode(userId) + "/Items?Ids=" + urlEncode(list) + "&SubtitleCodecs=" +
           urlEncode(codecs) + "&EnableImages=false&EnableUserData=false&Limit=" +
           std::to_string(std::max<std::size_t>(1, ids.size()));
}

// The videos of a list whose subtitles are to be asked for: each playable
// video once, none whose question is still out, and none already answered
// unless the list is being looked at anew.
inline std::vector<std::string> subtitleQuestions(const std::vector<Item>& items,
                                                  const std::unordered_map<std::string, bool>& known,
                                                  const std::unordered_set<std::string>& asking, bool again) {
    std::vector<std::string> ids;
    std::unordered_set<std::string> listed;
    for (const auto& item : items) {
        if (!isPlayableVideo(item) || item.id.empty() || asking.contains(item.id)) continue;
        if (!again && known.contains(item.id)) continue;
        if (listed.insert(item.id).second) ids.push_back(item.id);
    }
    return ids;
}

// Ids in batches of at most `count`, and of at most `characters` once
// joined, so a request stays short whatever a server's ids look like.
inline std::vector<std::vector<std::string>> subtitleBatches(const std::vector<std::string>& ids,
                                                             std::size_t count = 100,
                                                             std::size_t characters = 1500) {
    std::vector<std::vector<std::string>> batches;
    std::size_t length = 0;
    for (const auto& id : ids) {
        if (batches.empty() || batches.back().size() >= count ||
            (!batches.back().empty() && length + 1 + id.size() > characters)) {
            batches.emplace_back();
            length = 0;
        }
        length += (batches.back().empty() ? 0 : 1) + id.size();
        batches.back().push_back(id);
    }
    return batches;
}

// The streams of the videos named.
inline std::string mediaStreamsPath(const std::string& userId, const std::vector<std::string>& ids) {
    std::string list;
    for (const auto& id : ids) list += (list.empty() ? "" : ",") + id;
    return "/Users/" + urlEncode(userId) + "/Items?Ids=" + urlEncode(list) +
           "&Fields=MediaStreams&EnableImages=false&EnableUserData=false&Limit=" +
           std::to_string(std::max<std::size_t>(1, ids.size()));
}

// Of the videos with text subtitles, those that have them in files: no query
// the server takes tells them from streams inside, so the streams
// themselves are asked for (Item::externalSubtitle), and only of videos
// known to have text subtitles.
inline std::string externalSubtitlesPath(const std::string& userId, const std::vector<std::string>& ids) {
    return mediaStreamsPath(userId, ids);
}

// --- the shape of a video ------------------------------------------------------

// The server takes a video's picture from its frame as stored, so a video
// whose pixels are not square -- a 9:16 phone clip stored as 1280x720 --
// has a picture of the wrong shape, and only the video's streams say what
// it should be. A list's items do not carry them, and MediaStreams for a
// whole list runs to megabytes (above), so the videos whose pictures are
// on the screen are asked about by id, a screenful at a time.
inline std::string videoShapesPath(const std::string& userId, const std::vector<std::string>& ids) {
    return mediaStreamsPath(userId, ids);
}

// A stream's AspectRatio as the server words it -- "9:16", "16:9",
// "2.40:1", or a bare "1.78" -- as width over height; 0 for anything else.
inline float parseAspectRatio(std::string_view text) {
    const auto number = [](std::string_view part, double& value) {
        while (!part.empty() && part.front() == ' ') part.remove_prefix(1);
        while (!part.empty() && part.back() == ' ') part.remove_suffix(1);
        if (part.empty()) return false;
        const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), value);
        return error == std::errc() && end == part.data() + part.size() && std::isfinite(value) && value > 0.0;
    };
    double width = 0.0, height = 1.0;
    const auto colon = text.find(':');
    if (colon == std::string_view::npos ? !number(text, width)
                                        : !number(text.substr(0, colon), width) || !number(text.substr(colon + 1), height)) {
        return 0.0F;
    }
    const double aspect = width / height;
    return aspect >= 0.05 && aspect <= 20.0 ? static_cast<float>(aspect) : 0.0F;
}

inline std::string itemDetailsPath(const std::string& userId, const std::string& itemId) {
    // The documented single-item endpoint returns BaseItemDto. Its contract
    // does not declare a Fields query; consume whichever details it returns.
    return "/Users/" + urlEncode(userId) + "/Items/" + urlEncode(itemId);
}

// What an information page lists under its title, each a request of its
// own beside the title's: the titles the server finds like it, the trailer
// files stored with it, and its extras. A trailer the server only knows an
// address of is not one of these.
enum class DetailList { Similar, Trailers, Extras };
inline constexpr int kDetailListCount = 3;
inline constexpr int kSimilarTitles = 12;
inline constexpr std::size_t kMaximumDetailListItems = 60;

inline const char* detailListName(DetailList list) {
    switch (list) {
    case DetailList::Similar: return "More like this";
    case DetailList::Trailers: return "Trailers";
    case DetailList::Extras: return "Special features";
    }
    return "";
}

// The first answers as a list page does, the other two with a bare array of
// whole items; parseItems reads both.
inline std::string detailListPath(DetailList list, const std::string& userId, const std::string& itemId) {
    if (list == DetailList::Similar) {
        return "/Items/" + urlEncode(itemId) + "/Similar?UserId=" + urlEncode(userId) +
               "&Limit=" + std::to_string(kSimilarTitles) + "&Fields=" + urlEncode(kBrowserItemFields);
    }
    return "/Users/" + urlEncode(userId) + "/Items/" + urlEncode(itemId) +
           (list == DetailList::Trailers ? "/LocalTrailers" : "/SpecialFeatures");
}

// What of a reply the page shows: for the titles like it, those with an
// information page of their own and never the title itself; for the rest,
// what plays. Each once, in the server's order.
inline std::vector<Item> detailListItems(DetailList list, const std::vector<Item>& reply, const std::string& ownId) {
    std::vector<Item> kept;
    for (const auto& item : reply) {
        if (kept.size() >= kMaximumDetailListItems) break;
        if (item.id.empty() || item.id == ownId) continue;
        const bool wanted = list == DetailList::Similar ? item.type == "Movie" || item.type == "Series"
                                                        : isPlayableVideo(item);
        if (!wanted) continue;
        if (std::any_of(kept.begin(), kept.end(), [&](const Item& held) { return held.id == item.id; })) continue;
        kept.push_back(item);
    }
    return kept;
}

// The play order's name for a list of the page of `itemId`.
inline std::string detailListPage(DetailList list, const std::string& itemId) {
    const char* kind = list == DetailList::Similar ? "detail-similar:"
                     : list == DetailList::Trailers ? "detail-trailers:" : "detail-extras:";
    return kind + itemId;
}

// Marks an item a favorite of the account (POST, no body) or unmarks it
// (POST to .../Delete, which Emby Web 4.8 sends rather than DELETE on the
// bare path: a proxy may refuse that verb). Either reply is the item's
// UserItemDataDto as the server now holds it.
// https://dev.emby.media/reference/RestAPI/UserLibraryService/postUsersByUseridFavoriteitemsById.html
// https://dev.emby.media/reference/RestAPI/UserLibraryService/postUsersByUseridFavoriteitemsByIdDelete.html
inline std::string favoritePath(const std::string& userId, const std::string& itemId, bool favorite) {
    std::string path = "/Users/" + urlEncode(userId) + "/FavoriteItems/" + urlEncode(itemId);
    if (!favorite) path += "/Delete";
    return path;
}

// Marks an item played by the account (POST, no body) or unplayed (POST to
// .../Delete, as a favorite is unmarked). A series or a season takes every
// episode under it with it. Either reply is the item's UserItemDataDto as
// the server now holds it.
// https://dev.emby.media/reference/RestAPI/PlaystateService/postUsersByUseridPlayeditemsById.html
// https://dev.emby.media/reference/RestAPI/PlaystateService/postUsersByUseridPlayeditemsByIdDelete.html
inline std::string playedPath(const std::string& userId, const std::string& itemId, bool played) {
    std::string path = "/Users/" + urlEncode(userId) + "/PlayedItems/" + urlEncode(itemId);
    if (!played) path += "/Delete";
    return path;
}

// Takes an item off the account's Continue watching (POST, no body). Its
// resume position stays, and the server lists it again once it is played.
// The reply is a UserItemDataDto, which does not say whether it is hidden.
// https://dev.emby.media/reference/RestAPI/UserLibraryService/postUsersByUseridItemsByIdHidefromresume.html
inline std::string hideFromResumePath(const std::string& userId, const std::string& itemId) {
    return "/Users/" + urlEncode(userId) + "/Items/" + urlEncode(itemId) + "/HideFromResume?Hide=true";
}

// What the browser offers the played mark for: a video, and a series or a
// season, whose episodes take it. A folder's, a box set's or a playlist's
// would mark everything under it at one click.
inline bool takesPlayedMark(const Item& item) {
    return isPlayableVideo(item) || item.type == "Series" || item.type == "Season";
}

// --- deleting from the server ------------------------------------------------

// What may be deleted from the server: the file a movie, an episode or a
// plain video stands for. Never a folder, a series, a season, a box set, a
// playlist or a library, whose deletion takes everything under it.
inline bool deletableType(const Item& item) {
    return !item.isFolder && (item.type == "Movie" || item.type == "Episode" || item.type == "Video");
}

// An id the server's delete takes as one item: letters, digits and dashes
// (a 4.x id is a number, a 3.x one a hex GUID). The request names its items
// as a comma-separated list, so anything else could name more than one.
inline bool singleItemId(std::string_view id) {
    return !id.empty() && id.size() <= 64 && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-';
    });
}

// --- playlists ---------------------------------------------------------------

// What the browser adds to a playlist: one video. A series, a season or a
// folder would go in as every video under it.
inline bool takesPlaylist(const Item& item) { return isPlayableVideo(item) && singleItemId(item.id); }

// How many playlists a menu lists; more than these are left to Emby's own
// clients.
inline constexpr int kMaximumPlaylistChoices = 200;
// How many are asked for: whether one of a name is there is looked up among
// all of them.
inline constexpr int kMaximumPlaylistsListed = 2000;

// The playlists the account sees, by name.
inline std::string playlistsPath(const std::string& userId) {
    ItemsQuery query;
    query.includeTypes = "Playlist";
    query.recursive = true;
    query.limit = kMaximumPlaylistsListed;
    return itemsPath(userId, query);
}

// Makes a playlist of videos holding one item (POST, no body); the reply
// names it.
// https://dev.emby.media/reference/RestAPI/PlaylistService/postPlaylists.html
inline std::string createPlaylistPath(const std::string& userId, const std::string& name, const std::string& itemId) {
    return "/Playlists?UserId=" + urlEncode(userId) + "&Name=" + urlEncode(name) + "&Ids=" + urlEncode(itemId) +
           "&MediaType=Video";
}

// What adding an item would do (GET): whether the playlist holds it.
// https://dev.emby.media/reference/RestAPI/PlaylistService/getPlaylistsByIdAddtoplaylistinfo.html
inline std::string addToPlaylistInfoPath(const std::string& playlistId, const std::string& userId,
                                         const std::string& itemId) {
    return "/Playlists/" + urlEncode(playlistId) + "/AddToPlaylistInfo?UserId=" + urlEncode(userId) +
           "&Ids=" + urlEncode(itemId);
}

// Adds an item at a playlist's end (POST, no body).
// https://dev.emby.media/reference/RestAPI/PlaylistService/postPlaylistsByIdItems.html
inline std::string addToPlaylistPath(const std::string& playlistId, const std::string& userId,
                                     const std::string& itemId) {
    return "/Playlists/" + urlEncode(playlistId) + "/Items?UserId=" + urlEncode(userId) + "&Ids=" + urlEncode(itemId);
}

// Takes one entry, named by its PlaylistItemId, out of a playlist (POST, no
// body). The request takes a comma-separated list, so an entry id that could
// name more than one makes no request: an empty path.
// https://dev.emby.media/reference/RestAPI/PlaylistService/postPlaylistsByIdItemsDelete.html
inline std::string removeFromPlaylistPath(const std::string& playlistId, const std::string& entryId) {
    if (!singleItemId(playlistId) || !singleItemId(entryId)) return {};
    return "/Playlists/" + urlEncode(playlistId) + "/Items/Delete?EntryIds=" + urlEncode(entryId);
}

// The items whose favorite mark keeps an item from being deleted besides
// its own: an episode's series and its season.
inline std::vector<std::string> deleteGuardIds(const Item& item) {
    std::vector<std::string> ids;
    if (item.type != "Episode") return ids;
    for (const std::string* id : {&item.seriesId, &item.seasonId}) {
        if (!id->empty() && std::find(ids.begin(), ids.end(), *id) == ids.end()) ids.push_back(*id);
    }
    return ids;
}

// Those items as the account sees them, its marks with them.
inline std::string deleteGuardsPath(const std::string& userId, const std::vector<std::string>& ids) {
    std::string list;
    for (const auto& id : ids) list += (list.empty() ? "" : ",") + id;
    return "/Users/" + urlEncode(userId) + "/Items?Ids=" + urlEncode(list) +
           "&EnableImages=false&Limit=" + std::to_string(std::max<std::size_t>(1, ids.size()));
}

enum class DeleteRefusal { None, Type, Favorite, SeriesFavorite, SeasonFavorite, Unconfirmed };

// Why `item`, as the server has it now, may not be deleted. `guards` are
// the items deleteGuardIds names, as the server has them; one it did not
// send leaves the marks unconfirmed, which refuses too.
inline DeleteRefusal deleteRefusal(const Item& item, const std::vector<Item>& guards) {
    if (!deletableType(item) || !singleItemId(item.id)) return DeleteRefusal::Type;
    if (item.favorite) return DeleteRefusal::Favorite;
    for (const auto& id : deleteGuardIds(item)) {
        const auto guard = std::find_if(guards.begin(), guards.end(), [&](const Item& entry) { return entry.id == id; });
        if (guard == guards.end()) return DeleteRefusal::Unconfirmed;
        if (!guard->favorite) continue;
        return id == item.seriesId ? DeleteRefusal::SeriesFavorite : DeleteRefusal::SeasonFavorite;
    }
    return DeleteRefusal::None;
}

// The files the server deletes with an item, which its web client lists
// before it asks: {"Paths":[...]}.
inline std::string deleteInfoPath(const std::string& itemId) {
    return "/Items/" + urlEncode(itemId) + "/DeleteInfo";
}

// Deletes one item and its files, by the POST Emby Web 4.11 sends; empty
// for an id that could name more than one item.
inline std::string deleteItemPath(const std::string& itemId) {
    if (!singleItemId(itemId)) return {};
    return "/Items/Delete?Ids=" + itemId;
}

inline std::string ancestorsPath(const std::string& itemId, const std::string& userId) {
    return "/Items/" + urlEncode(itemId) + "/Ancestors?UserId=" + urlEncode(userId);
}

inline std::string playbackInfoPath(const std::string& itemId, const std::string& userId) {
    return "/Items/" + urlEncode(itemId) + "/PlaybackInfo?UserId=" + urlEncode(userId);
}

// What the player is, which the server takes for granted every client
// says: an Emby 4.11 answers a PlaybackInfo without a DeviceProfile with 500,
// reading the subtitle profiles of the profile that is not there. QuadDeck
// takes any file as it lies on the disk, so every container and codec is
// played directly and nothing is transcoded. Every subtitle format is named
// as read from the file or fetched beside it: with none named, the server
// would burn its default subtitle in, which leaves that source without
// SupportsDirectPlay and without a DefaultSubtitleStreamIndex. Which of them
// are drawn is QuadDeck's own matter.
inline std::string playbackInfoBody(const std::string& userId) {
    nlohmann::json profile;
    profile["MaxStreamingBitrate"] = kDirectPlayBitrate;
    profile["MaxStaticBitrate"] = kDirectPlayBitrate;
    profile["DirectPlayProfiles"] = nlohmann::json::array({{{"Type", "Video"}}, {{"Type", "Audio"}}});
    profile["TranscodingProfiles"] = nlohmann::json::array();
    profile["ContainerProfiles"] = nlohmann::json::array();
    profile["CodecProfiles"] = nlohmann::json::array();
    auto subtitles = nlohmann::json::array();
    const auto name = [&](const char* format) {
        subtitles.push_back({{"Format", format}, {"Method", "Embed"}});
        subtitles.push_back({{"Format", format}, {"Method", "External"}});
    };
    for (const char* format : kTextSubtitleCodecs) name(format);
    for (const char* format : kPictureSubtitleCodecs) name(format);
    profile["SubtitleProfiles"] = std::move(subtitles);
    nlohmann::json body;
    body["UserId"] = userId;
    body["DeviceProfile"] = std::move(profile);
    return body.dump();
}

// The file itself, byte for byte, which FFmpeg demuxes like a local file.
inline std::string streamPath(const std::string& itemId, const std::string& mediaSourceId,
                              const std::string& playSessionId) {
    std::string path = "/Videos/" + urlEncode(itemId) + "/stream?MediaSourceId=" +
                       urlEncode(mediaSourceId) + "&Static=true";
    if (!playSessionId.empty()) path += "&PlaySessionId=" + urlEncode(playSessionId);
    return path;
}

// A photo is served as its own primary image; maxWidth bounds the JPEG the
// server renders so a 50-megapixel original does not cross the network, and
// AutoOrient has the server apply the camera's orientation tag. Only ask
// for an item that has a Primary image: the server answers 500, not 404,
// for one that does not.
inline std::string imagePath(const std::string& itemId, int maxWidth, const std::string& tag = {}) {
    std::string path = "/Items/" + urlEncode(itemId) + "/Images/Primary?quality=90&AutoOrient=true";
    if (maxWidth > 0) path += "&maxWidth=" + std::to_string(maxWidth);
    if (!tag.empty()) path += "&tag=" + urlEncode(tag);
    return path;
}

enum class ImageType { Primary, Backdrop };

inline const char* imageTypeName(ImageType type) {
    switch (type) {
    case ImageType::Backdrop: return "Backdrop";
    default: return "Primary";
    }
}

inline std::string imagePath(const std::string& itemId, int maxWidth, const std::string& tag,
                             ImageType type, int index = 0) {
    if (type == ImageType::Primary) return imagePath(itemId, maxWidth, tag);
    std::string path = "/Items/" + urlEncode(itemId) + "/Images/" + imageTypeName(type) + "/" +
                       std::to_string(std::max(0, index)) + "?quality=90&AutoOrient=true";
    if (maxWidth > 0) path += "&maxWidth=" + std::to_string(maxWidth);
    if (!tag.empty()) path += "&tag=" + urlEncode(tag);
    return path;
}

// The original file, gated by the user's download permission.
inline std::string downloadPath(const std::string& itemId) {
    return "/Items/" + urlEncode(itemId) + "/Download";
}

// The picture a browser tile shows for an item, and the key it is cached
// under: item (or the child a folder borrows from), the tag that changes
// when the picture does, and the width asked for. Empty when the item has
// no picture -- the server answers 500, not 404, when asked anyway.
inline std::string imageKey(const Item& item, int width) {
    if (item.primaryImageTag.empty()) return {};
    const std::string& source = item.primaryImageItemId.empty() ? item.id : item.primaryImageItemId;
    return source + "|" + item.primaryImageTag + "|" + std::to_string(std::max(1, width));
}

struct ImageKey {
    std::string itemId, tag;
    int width{};
    ImageType type{ImageType::Primary};
    int index{};
};

inline std::string typedImageKey(const std::string& itemId, const std::string& tag, int width,
                                 ImageType type, int index = 0) {
    if (itemId.empty() || tag.empty() || itemId.find('|') != std::string::npos ||
        tag.find('|') != std::string::npos || itemId.size() > 1024 || tag.size() > 1024 || index < 0 ||
        (type != ImageType::Backdrop && index != 0) ||
        (type == ImageType::Backdrop && index >= static_cast<int>(kMaximumBackdropImages))) return {};
    return std::string("emby-image|") + imageTypeName(type) + "|" + std::to_string(index) + "|" +
           itemId + "|" + tag + "|" + std::to_string(std::max(1, width));
}

inline std::string backdropImageKey(const Item& item, int width, int index = 0) {
    if (index < 0 || index >= static_cast<int>(kMaximumBackdropImages)) return {};
    const auto hasOwn = std::any_of(item.backdropImageTags.begin(), item.backdropImageTags.end(),
                                    [](const std::string& tag) { return !tag.empty(); });
    const auto& tags = hasOwn ? item.backdropImageTags : item.parentBackdropImageTags;
    const auto& source = hasOwn ? item.id : item.parentBackdropItemId;
    if (static_cast<std::size_t>(index) >= tags.size()) return {};
    return typedImageKey(source, tags[static_cast<std::size_t>(index)], width, ImageType::Backdrop, index);
}

// --- the home page's shelves ---------------------------------------------------

// Whether an item's own picture stands upright: by the shape the server
// gives for it, or by its kind where it gives none -- a film, a series, a
// season and a collection have posters.
inline bool pictureIsUpright(const Item& item) {
    if (item.primaryImageAspect > 0.0) return item.primaryImageAspect < 1.0;
    return item.type == "Movie" || item.type == "Series" || item.type == "Season" || item.type == "BoxSet";
}

// Whether the shelf of what a library took in last is one of upright
// tiles, as the server's own clients show it: films and series are
// posters, home videos and photos frames, and a library of anything else
// is whichever most of the shelf's pictures are.
inline bool latestShelfIsUpright(std::string_view collectionType, const std::vector<Item>& items) {
    if (collectionType == "movies" || collectionType == "tvshows") return true;
    if (!libraryHasPosters(collectionType)) return false;
    const auto upright = static_cast<std::size_t>(std::count_if(items.begin(), items.end(), pictureIsUpright));
    return upright * 2 > items.size();
}

// The picture a home page tile shows for an item, in the shape of its
// shelf where the item has one of that shape: on a shelf lying flat a
// title with a poster shows its backdrop, or the one it has from its
// series, and on one standing upright an episode shows its series'
// poster. Its own picture otherwise, which the tile letterboxes.
inline std::string shelfImageKey(const Item& item, int width, bool upright) {
    const bool own = !item.primaryImageTag.empty();
    if (upright) {
        if (item.type == "Episode" && !(own && pictureIsUpright(item))) {
            const std::string poster = typedImageKey(item.seriesId, item.seriesPrimaryImageTag, width,
                                                     ImageType::Primary);
            if (!poster.empty()) return poster;
        }
        return imageKey(item, width);
    }
    if (own && !pictureIsUpright(item)) return imageKey(item, width);
    const std::string backdrop = backdropImageKey(item, width);
    return backdrop.empty() ? imageKey(item, width) : backdrop;
}

// --- people ------------------------------------------------------------------

// A person's picture, named by the People entry of an item they are credited
// in: their own item's Primary image. Empty without one.
inline std::string personImageKey(const Person& person, int width) {
    return typedImageKey(person.id, person.primaryImageTag, width, ImageType::Primary);
}

inline bool isCast(const Person& person) { return person.type == "Actor" || person.type == "GuestStar"; }

// An information page's people in the order the server's own clients show
// them: the actors and guest stars as the server listed them, then the
// directors, writers and the rest of the crew, also as listed.
inline std::vector<Person> castAndCrew(std::vector<Person> people) {
    std::stable_partition(people.begin(), people.end(), isCast);
    return people;
}

// The day of a time the server sends ("1964-09-02T00:00:00.0000000Z"), or
// nothing for a value that does not start with one.
inline std::string calendarDate(const std::string& time) {
    if (time.size() < 10 || time[4] != '-' || time[7] != '-') return {};
    for (const std::size_t i : {0u, 1u, 2u, 3u, 5u, 6u, 8u, 9u}) {
        if (time[i] < '0' || time[i] > '9') return {};
    }
    // 0001-01-01 is the server's way of saying it does not know.
    if (time.compare(0, 4, "0001") == 0) return {};
    return time.substr(0, 10);
}

// "12.3 Mbps", "850 kbps"; nothing where it is not known.
inline std::wstring bitrateLabel(std::int64_t bits) {
    if (bits <= 0) return {};
    const double mega = static_cast<double>(bits) / 1e6;
    wchar_t text[48];
    const int length = mega >= 99.95 ? std::swprintf(text, std::size(text), L"%.0f Mbps", mega)
                     : mega >= 0.9995 ? std::swprintf(text, std::size(text), L"%.1f Mbps", mega)
                                      : std::swprintf(text, std::size(text), L"%.0f kbps", mega * 1000.0);
    return length > 0 ? std::wstring(text, static_cast<std::size_t>(length)) : std::wstring();
}

// "23.976 fps", "60 fps": no more decimals than it has.
inline std::wstring frameRateLabel(double rate) {
    if (!(rate >= 0.001) || rate > 100000.0) return {};
    wchar_t text[48];
    const int length = std::swprintf(text, std::size(text), L"%.3f", rate);
    if (length <= 0) return {};
    std::wstring said(text, static_cast<std::size_t>(length));
    while (said.back() == L'0') said.pop_back();
    if (said.back() == L'.') said.pop_back();
    return said + L" fps";
}

inline std::optional<ImageKey> parseImageKey(const std::string& key) {
    if (key.size() > 4096) return std::nullopt;
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    for (;;) {
        const auto end = key.find('|', start);
        parts.emplace_back(key.data() + start, (end == std::string::npos ? key.size() : end) - start);
        if (parts.size() > 6) return std::nullopt;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    const auto number = [](std::string_view text, int& value) {
        if (text.empty()) return false;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        return result.ec == std::errc{} && result.ptr == text.data() + text.size() && value >= 0;
    };
    ImageKey parsed;
    if (parts.size() == 3) {
        parsed.itemId = parts[0];
        parsed.tag = parts[1];
        if (!number(parts[2], parsed.width)) return std::nullopt;
    } else if (parts.size() == 6 && parts[0] == "emby-image") {
        if (parts[1] == "Backdrop") parsed.type = ImageType::Backdrop;
        else if (parts[1] != "Primary") return std::nullopt;
        if (!number(parts[2], parsed.index) || !number(parts[5], parsed.width)) return std::nullopt;
        if ((parsed.type != ImageType::Backdrop && parsed.index != 0) ||
            (parsed.type == ImageType::Backdrop && parsed.index >= static_cast<int>(kMaximumBackdropImages))) {
            return std::nullopt;
        }
        parsed.itemId = parts[3];
        parsed.tag = parts[4];
    } else {
        return std::nullopt;
    }
    if (parsed.itemId.empty() || parsed.tag.empty() || parsed.width <= 0) return std::nullopt;
    return parsed;
}

inline std::string imagePath(const ImageKey& key) {
    return imagePath(key.itemId, key.width, key.tag, key.type, key.index);
}

inline std::string subtitlePath(const std::string& itemId, const std::string& mediaSourceId,
                                int streamIndex, const std::string& format = "srt") {
    return "/Videos/" + urlEncode(itemId) + "/" + urlEncode(mediaSourceId) + "/Subtitles/" +
           std::to_string(streamIndex) + "/Stream." + format;
}

inline std::string playingPath() { return "/Sessions/Playing"; }
inline std::string progressPath() { return "/Sessions/Playing/Progress"; }
inline std::string stoppedPath() { return "/Sessions/Playing/Stopped"; }

// The streams of a video a report names, as the server numbers them: -1 for
// subtitles turned off, nothing where there is nothing to say.
struct TrackChoice {
    std::optional<int> audio, subtitle;
    friend bool operator==(const TrackChoice&, const TrackChoice&) = default;
};

// What the server itself named for the version played.
inline TrackChoice namedTracks(const MediaSource& source) {
    TrackChoice named;
    if (source.defaultAudioStreamIndex >= 0) named.audio = source.defaultAudioStreamIndex;
    if (source.defaultSubtitleStreamIndex >= 0) named.subtitle = source.defaultSubtitleStreamIndex;
    else if (source.subtitlesOff) named.subtitle = -1;
    return named;
}

// What a report says: what the server named, until the viewer picks one of
// the streams it lists. An account that remembers its tracks keeps what it
// is told for the item, and forgets it when told nothing; a track QuadDeck
// chose by itself is therefore never told as the viewer's.
inline TrackChoice reportedTracks(const TrackChoice& named, const TrackChoice& viewer,
                                  const std::vector<MediaStream>& streams) {
    const auto listed = [&](const char* type, int index) {
        return std::any_of(streams.begin(), streams.end(), [&](const MediaStream& stream) {
            // Sound is read from the file alone, by the file's own numbers.
            return stream.index == index && stream.type == type && (stream.type != "Audio" || !stream.isExternal);
        });
    };
    TrackChoice told = named;
    if (viewer.audio && listed("Audio", *viewer.audio)) told.audio = viewer.audio;
    if (viewer.subtitle && (*viewer.subtitle == -1 || listed("Subtitle", *viewer.subtitle))) {
        told.subtitle = viewer.subtitle;
    }
    return told;
}

// What the report that tells of them is about, where the tracks it names
// are not those told last.
inline const char* trackChangeEvent(const TrackChoice& told, const TrackChoice& now) {
    return now.audio != told.audio ? "AudioTrackChange" : "SubtitleTrackChange";
}

// The same streams in a newer list of the video's: a file put beside it
// moves the numbers of the others there, which are known by their paths. One
// the newer list has not is no longer named; one the server gives no path
// for keeps its number.
inline TrackChoice renumberedTracks(TrackChoice tracks, const std::vector<MediaStream>& before,
                                    const std::vector<MediaStream>& after) {
    const auto renumber = [&](std::optional<int>& index, const char* type) {
        if (!index) return;
        const auto was = std::find_if(before.begin(), before.end(), [&](const MediaStream& stream) {
            return stream.index == *index && stream.type == type;
        });
        if (was == before.end() || !was->isExternal || was->path.empty()) return;
        const auto now = std::find_if(after.begin(), after.end(), [&](const MediaStream& stream) {
            return stream.isExternal && stream.type == type && stream.path == was->path;
        });
        if (now == after.end()) index.reset();
        else index = now->index;
    };
    renumber(tracks.audio, "Audio");
    renumber(tracks.subtitle, "Subtitle");
    return tracks;
}

struct Report {
    std::string itemId, mediaSourceId, playSessionId, eventName;
    std::int64_t positionTicks{};
    bool paused{};
    TrackChoice tracks;
};

inline std::string reportBody(const Report& report) {
    nlohmann::json body;
    body["ItemId"] = report.itemId;
    body["MediaSourceId"] = report.mediaSourceId;
    if (!report.playSessionId.empty()) body["PlaySessionId"] = report.playSessionId;
    body["PositionTicks"] = report.positionTicks;
    body["IsPaused"] = report.paused;
    body["PlayMethod"] = "DirectPlay";
    body["CanSeek"] = true;
    if (report.tracks.audio) body["AudioStreamIndex"] = *report.tracks.audio;
    if (report.tracks.subtitle) body["SubtitleStreamIndex"] = *report.tracks.subtitle;
    if (!report.eventName.empty()) body["EventName"] = report.eventName;
    return body.dump();
}

// --- replies ---------------------------------------------------------------

namespace detail {

using json = nlohmann::json;

inline std::optional<json> parseJson(const std::string& text) {
    json value = json::parse(text, nullptr, false);
    if (value.is_discarded()) return std::nullopt;
    return value;
}

inline std::string str(const json& object, const char* key) {
    if (!object.is_object()) return {};
    const auto it = object.find(key);
    if (it == object.end()) return {};
    if (it->is_string()) return it->get<std::string>();
    if (it->is_number_integer()) return std::to_string(it->get<std::int64_t>());
    return {};
}

inline std::int64_t integer(const json& object, const char* key, std::int64_t fallback = 0) {
    if (!object.is_object()) return fallback;
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) return fallback;
    return it->is_number_float() ? static_cast<std::int64_t>(std::llround(it->get<double>()))
                                 : it->get<std::int64_t>();
}

inline bool flag(const json& object, const char* key) {
    if (!object.is_object()) return false;
    const auto it = object.find(key);
    return it != object.end() && it->is_boolean() && it->get<bool>();
}

// Optional numbering metadata has to be a nonnegative int, not a rounded
// float, a numeric string or an integer that wraps when narrowed to int.
inline int nonnegativeInt(const json& object, const char* key, int fallback = -1) {
    if (!object.is_object()) return fallback;
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number_integer()) return fallback;
    if (it->is_number_unsigned()) {
        const auto value = it->get<std::uint64_t>();
        return value <= static_cast<std::uint64_t>(std::numeric_limits<int>::max())
                   ? static_cast<int>(value) : fallback;
    }
    const auto value = it->get<std::int64_t>();
    return value >= 0 && value <= std::numeric_limits<int>::max() ? static_cast<int>(value) : fallback;
}

inline std::string metadataText(const json& value, std::size_t maximum = 1024) {
    if (!value.is_string()) return {};
    const auto& text = value.get_ref<const std::string&>();
    return text.size() <= maximum ? text : std::string{};
}

inline std::string metadataString(const json& object, const char* key, std::size_t maximum = 1024) {
    if (!object.is_object()) return {};
    const auto value = object.find(key);
    return value == object.end() ? std::string{} : metadataText(*value, maximum);
}

inline std::string metadataId(const json& object, const char* key) {
    if (!object.is_object()) return {};
    const auto value = object.find(key);
    if (value == object.end()) return {};
    if (value->is_string()) return metadataText(*value);
    if (value->is_number_unsigned()) return std::to_string(value->get<std::uint64_t>());
    if (value->is_number_integer()) {
        const auto id = value->get<std::int64_t>();
        if (id >= 0) return std::to_string(id);
    }
    return {};
}

inline std::vector<std::string> metadataStrings(const json& object, const char* key,
                                               std::size_t maximum = kMaximumMetadataEntries,
                                               bool keepSlots = false) {
    std::vector<std::string> result;
    if (!object.is_object()) return result;
    const auto values = object.find(key);
    if (values == object.end() || !values->is_array()) return result;
    const auto count = std::min(maximum, values->size());
    result.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto text = metadataText((*values)[i]);
        if (keepSlots || !text.empty()) result.push_back(std::move(text));
    }
    return result;
}

// These are display validation ranges, not a claim that Played or other
// server state follows from a score. Null/invalid scores stay absent.
inline std::optional<double> metadataRating(const json& object, const char* key, double maximum) {
    const auto value = object.find(key);
    if (value == object.end() || !value->is_number()) return std::nullopt;
    const double rating = value->get<double>();
    return std::isfinite(rating) && rating >= 0.0 && rating <= maximum
               ? std::optional<double>{rating} : std::nullopt;
}

// The shape of the first video stream of `streams`, into the item; an item
// whose streams hold no video (a series, an audio file) keeps 0s.
inline void videoShapeFromStreams(Item& item, const json& streams) {
    if (!streams.is_array()) return;
    item.streamsRead = true;
    const auto count = std::min(kMaximumMetadataEntries, streams.size());
    for (std::size_t i = 0; i < count; ++i) {
        const auto& stream = streams[i];
        if (!stream.is_object() || str(stream, "Type") != "Video") continue;
        const int width = nonnegativeInt(stream, "Width", 0);
        const int height = nonnegativeInt(stream, "Height", 0);
        if (width > 0 && width <= 32768 && height > 0 && height <= 32768) {
            item.storedAspect = static_cast<float>(width) / static_cast<float>(height);
        }
        item.displayAspect = parseAspectRatio(metadataString(stream, "AspectRatio", 32));
        return;
    }
}

// Whether one of `streams` is a subtitle file the player would show: text,
// and outside the video. A picture subtitle's file is not shown.
inline bool hasExternalTextSubtitle(const json& streams) {
    return streams.is_array() && std::any_of(streams.begin(), streams.end(), [](const json& stream) {
        return stream.is_object() && str(stream, "Type") == "Subtitle" && flag(stream, "IsExternal") &&
               (flag(stream, "IsTextSubtitleStream") || isTextSubtitleCodec(str(stream, "Codec")));
    });
}

// The picture's range by its usual name. ExtendedVideoType is the field meant
// for it; without it, VideoRange as the server words it.
inline std::string videoRangeName(const json& stream) {
    const auto type = metadataString(stream, "ExtendedVideoType", 64);
    if (type == "DolbyVision") {
        auto profile = metadataString(stream, "ExtendedVideoSubTypeDescription", 64);
        if (!profile.starts_with("Profile ")) return "Dolby Vision";
        profile.front() = 'p';
        return "Dolby Vision " + profile;
    }
    if (type == "Hdr10Plus") return "HDR10+";
    if (type == "Hdr10") return "HDR10";
    if (type == "HyperLogGamma") return "HLG";
    const auto range = metadataString(stream, "VideoRange", 64);
    return range == "SDR" ? std::string{} : range;
}

// What a track carries over its channels, which its codec does not say. In
// its Profile from server 4.11.0.22; before, only its title may name it.
inline std::string objectSoundName(const json& stream) {
    const auto lowered = [&](const char* key) {
        std::string text = metadataString(stream, key);
        std::transform(text.begin(), text.end(), text.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    };
    const auto codec = lowered("Codec");
    for (const char* key : {"Profile", "Title"}) {
        const auto words = lowered(key);
        const auto has = [&](const char* word) { return words.find(word) != std::string::npos; };
        if ((codec == "truehd" || codec == "eac3") && has("atmos")) return "Dolby Atmos";
        // Not "DTS-XLL", the lossless part of DTS-HD MA.
        if ((codec == "dts" || codec == "dca") && (has("dts:x") || (has("dts-x") && !has("dts-xll")))) return "DTS:X";
    }
    return {};
}

inline void metadataTechnicalInfo(Item& item, const json& streams) {
    if (!streams.is_array()) return;
    const auto append = [](std::string& text, const std::string& part) {
        if (part.empty()) return;
        if (!text.empty()) text += " \xC2\xB7 ";
        text += part;
    };
    bool audioDefault = false;
    const auto count = std::min(kMaximumMetadataEntries, streams.size());
    for (std::size_t i = 0; i < count; ++i) {
        const auto& stream = streams[i];
        if (!stream.is_object()) continue;
        const auto type = metadataString(stream, "Type", 32);
        if (type != "Video" && type != "Audio") continue;
        std::string codec = metadataString(stream, "Codec", 64);
        std::transform(codec.begin(), codec.end(), codec.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        std::string info;
        const auto sound = type == "Audio" ? objectSoundName(stream) : std::string{};
        // DTS:X names its codec too; Atmos rides on TrueHD or E-AC-3.
        if (sound != "DTS:X") append(info, codec);
        append(info, sound);
        if (type == "Video") {
            if (!item.videoInfo.empty()) continue;
            const int width = nonnegativeInt(stream, "Width", 0);
            const int height = nonnegativeInt(stream, "Height", 0);
            if (width > 0 && width <= 32768 && height > 0 && height <= 32768) {
                append(info, std::to_string(width) + "\xC3\x97" + std::to_string(height));
            }
            append(info, videoRangeName(stream));
            if (info.empty()) info = metadataString(stream, "DisplayTitle");
            item.videoInfo = std::move(info);
        } else {
            const bool isDefault = flag(stream, "IsDefault");
            if (!item.audioInfo.empty() && (audioDefault || !isDefault)) continue;
            const int channels = nonnegativeInt(stream, "Channels", 0);
            if (channels > 0 && channels <= 64) append(info, std::to_string(channels) + "ch");
            const int rate = nonnegativeInt(stream, "SampleRate", 0);
            if (rate > 0 && rate <= 768000) append(info, std::to_string(rate) + " Hz");
            append(info, metadataString(stream, "Language", 64));
            if (info.empty()) info = metadataString(stream, "DisplayTitle");
            if (!info.empty()) {
                item.audioInfo = std::move(info);
                audioDefault = isDefault;
            }
        }
    }
}

// The Chapters array of an item or of one of its versions, in the order of
// their starts; nothing for a reply without one.
inline std::vector<Chapter> chaptersFromJson(const json& owner) {
    std::vector<Chapter> chapters;
    const auto list = owner.find("Chapters");
    if (list == owner.end() || !list->is_array()) return chapters;
    const auto count = std::min<std::size_t>(kMaximumChapters, list->size());
    for (std::size_t i = 0; i < count; ++i) {
        const auto& value = (*list)[i];
        if (!value.is_object()) continue;
        Chapter chapter;
        chapter.startTicks = integer(value, "StartPositionTicks", -1);
        if (chapter.startTicks < 0) continue;
        chapter.name = metadataString(value, "Name");
        chapter.marker = metadataString(value, "MarkerType", 64);
        chapters.push_back(std::move(chapter));
    }
    std::stable_sort(chapters.begin(), chapters.end(),
                     [](const Chapter& a, const Chapter& b) { return a.startTicks < b.startTicks; });
    return chapters;
}

inline void itemDetailsFromJson(Item& item, const json& j) {
    item.overview = metadataString(j, "Overview", kMaximumOverviewBytes);
    item.officialRating = metadataString(j, "OfficialRating");
    item.originalTitle = metadataString(j, "OriginalTitle");
    item.communityRating = metadataRating(j, "CommunityRating", 10.0);
    item.criticRating = metadataRating(j, "CriticRating", 100.0);
    item.genres = metadataStrings(j, "Genres");
    item.taglines = metadataStrings(j, "Taglines");
    item.endDate = metadataString(j, "EndDate", 64);
    item.productionLocations = metadataStrings(j, "ProductionLocations", 8);
    item.backdropImageTags = metadataStrings(j, "BackdropImageTags", kMaximumBackdropImages, true);
    item.parentBackdropImageTags = metadataStrings(j, "ParentBackdropImageTags", kMaximumBackdropImages, true);
    item.parentBackdropItemId = metadataId(j, "ParentBackdropItemId");
    if (const auto studios = j.find("Studios"); studios != j.end() && studios->is_array()) {
        const auto count = std::min(kMaximumMetadataEntries, studios->size());
        for (std::size_t i = 0; i < count; ++i) {
            auto name = metadataString((*studios)[i], "Name");
            if (!name.empty()) item.studios.push_back(std::move(name));
        }
    }
    if (const auto people = j.find("People"); people != j.end() && people->is_array()) {
        const auto count = std::min(kMaximumMetadataEntries, people->size());
        for (std::size_t i = 0; i < count; ++i) {
            const auto& value = (*people)[i];
            Person person;
            person.name = metadataString(value, "Name");
            if (person.name.empty()) continue;
            person.id = metadataId(value, "Id");
            person.type = metadataString(value, "Type", 64);
            person.role = metadataString(value, "Role");
            person.primaryImageTag = metadataString(value, "PrimaryImageTag");
            item.people.push_back(std::move(person));
        }
    }
    if (const auto streams = j.find("MediaStreams"); streams != j.end()) {
        metadataTechnicalInfo(item, *streams);
        videoShapeFromStreams(item, *streams);
        item.externalSubtitle = hasExternalTextSubtitle(*streams);
    }
    item.chapters = chaptersFromJson(j);
    if (item.chapters.empty()) {
        if (const auto sources = j.find("MediaSources"); sources != j.end() && sources->is_array() &&
            !sources->empty() && (*sources)[0].is_object()) {
            item.chapters = chaptersFromJson((*sources)[0]);
        }
    }
    if (!item.streamsRead) {
        // A single item's reply names its streams under its first version.
        if (const auto sources = j.find("MediaSources"); sources != j.end() && sources->is_array() &&
            !sources->empty() && (*sources)[0].is_object()) {
            if (const auto streams = (*sources)[0].find("MediaStreams"); streams != (*sources)[0].end()) {
                videoShapeFromStreams(item, *streams);
            }
        }
    }
    if (item.videoInfo.empty() || item.audioInfo.empty()) {
        if (const auto sources = j.find("MediaSources"); sources != j.end() && sources->is_array()) {
            const auto count = std::min(kMaximumMetadataEntries, sources->size());
            for (std::size_t i = 0; i < count; ++i) {
                const auto& source = (*sources)[i];
                if (!source.is_object()) continue;
                const auto streams = source.find("MediaStreams");
                Item technical;
                if (streams != source.end()) metadataTechnicalInfo(technical, *streams);
                if (technical.videoInfo.empty() && technical.audioInfo.empty()) continue;
                if (item.videoInfo.empty()) item.videoInfo = std::move(technical.videoInfo);
                if (item.audioInfo.empty()) item.audioInfo = std::move(technical.audioInfo);
                break;  // Never combine technical data from different versions.
            }
        }
    }
}

inline Item itemFromJson(const json& j) {
    Item item;
    item.id = str(j, "Id");
    item.name = str(j, "Name");
    item.type = str(j, "Type");
    item.collectionType = str(j, "CollectionType");
    item.container = str(j, "Container");
    item.mediaType = str(j, "MediaType");
    item.seriesId = str(j, "SeriesId");
    item.seriesName = str(j, "SeriesName");
    item.seasonId = str(j, "SeasonId");
    item.parentId = str(j, "ParentId");
    item.indexNumber = nonnegativeInt(j, "IndexNumber");
    item.parentIndexNumber = nonnegativeInt(j, "ParentIndexNumber");
    item.indexNumberEnd = nonnegativeInt(j, "IndexNumberEnd");
    const int year = nonnegativeInt(j, "ProductionYear", 0);
    item.productionYear = year > 0 && year <= 9999 ? year : 0;
    item.isFolder = flag(j, "IsFolder");
    item.letter = titleLetter(metadataString(j, "SortName"));
    item.runTimeTicks = integer(j, "RunTimeTicks");
    item.width = static_cast<int>(integer(j, "Width"));
    item.height = static_cast<int>(integer(j, "Height"));
    item.bitrate = std::max<std::int64_t>(0, integer(j, "Bitrate"));
    for (const char* rate : {"AverageFrameRate", "RealFrameRate"}) {
        const auto value = j.find(rate);
        if (value == j.end() || !value->is_number()) continue;
        if (const double frames = value->get<double>(); std::isfinite(frames) && frames > 0.0) {
            item.frameRate = frames;
            break;
        }
    }
    item.dateCreated = str(j, "DateCreated");
    item.premiereDate = str(j, "PremiereDate");
    if (const auto size = j.find("Size"); size != j.end() && size->is_number()) {
        item.size = size->get<std::int64_t>();
    }
    item.playlistItemId = str(j, "PlaylistItemId");
    item.path = str(j, "Path");
    item.childCount = static_cast<int>(integer(j, "ChildCount", -1));
    if (const auto tags = j.find("ImageTags"); tags != j.end() && tags->is_object()) {
        item.primaryImageTag = str(*tags, "Primary");
    }
    if (item.primaryImageTag.empty()) {
        // A folder in a home-video library carries the picture of one of
        // its files instead of one of its own.
        item.primaryImageItemId = str(j, "PrimaryImageItemId");
        if (!item.primaryImageItemId.empty()) item.primaryImageTag = str(j, "PrimaryImageTag");
    }
    if (const auto aspect = j.find("PrimaryImageAspectRatio"); aspect != j.end() && aspect->is_number()) {
        item.primaryImageAspect = aspect->get<double>();
    }
    item.seriesPrimaryImageTag = str(j, "SeriesPrimaryImageTag");
    if (const auto user = j.find("UserData"); user != j.end() && user->is_object()) {
        item.positionTicks = integer(*user, "PlaybackPositionTicks");
        item.played = flag(*user, "Played");
        item.favorite = flag(*user, "IsFavorite");
        item.unplayedCount = static_cast<int>(integer(*user, "UnplayedItemCount", -1));
        item.playCount = nonnegativeInt(*user, "PlayCount", 0);
        item.lastPlayedDate = str(*user, "LastPlayedDate");
    }
    itemDetailsFromJson(item, j);
    return item;
}

inline MediaStream streamFromJson(const json& j) {
    MediaStream stream;
    stream.index = static_cast<int>(integer(j, "Index", -1));
    stream.type = str(j, "Type");
    stream.codec = str(j, "Codec");
    stream.language = str(j, "Language");
    stream.displayTitle = str(j, "DisplayTitle");
    stream.title = str(j, "Title");
    stream.path = str(j, "Path");
    stream.isExternal = flag(j, "IsExternal");
    stream.isDefault = flag(j, "IsDefault");
    stream.isForced = flag(j, "IsForced");
    stream.channels = static_cast<int>(integer(j, "Channels"));
    stream.isTextSubtitle = stream.type == "Subtitle" &&
                            (flag(j, "IsTextSubtitleStream") || isTextSubtitleCodec(stream.codec));
    return stream;
}

}  // namespace detail

inline std::optional<ServerInfo> parseServerInfo(const std::string& text) {
    const auto j = detail::parseJson(text);
    if (!j || !j->is_object()) return std::nullopt;
    ServerInfo info;
    info.name = detail::str(*j, "ServerName");
    info.version = detail::str(*j, "Version");
    info.id = detail::str(*j, "Id");
    if (info.id.empty()) return std::nullopt;
    return info;
}

inline std::optional<Authentication> parseAuthentication(const std::string& text) {
    const auto j = detail::parseJson(text);
    if (!j || !j->is_object()) return std::nullopt;
    Authentication auth;
    auth.token = detail::str(*j, "AccessToken");
    auth.serverId = detail::str(*j, "ServerId");
    if (const auto user = j->find("User"); user != j->end() && user->is_object()) {
        auth.userId = detail::str(*user, "Id");
        auth.userName = detail::str(*user, "Name");
        if (auth.serverId.empty()) auth.serverId = detail::str(*user, "ServerId");
    }
    if (auth.token.empty() || auth.userId.empty()) return std::nullopt;
    return auth;
}

// {"Items":[...],"TotalRecordCount":n} or, for /Items/Latest, a bare array.
inline std::optional<ItemList> parseItems(const std::string& text) {
    if (text.size() > kMaximumListReplyBytes) return std::nullopt;
    const auto j = detail::parseJson(text);
    if (!j) return std::nullopt;
    ItemList list;
    list.total = -1;
    const nlohmann::json* array = nullptr;
    if (j->is_array()) {
        array = &*j;
    } else if (j->is_object()) {
        const auto items = j->find("Items");
        if (items == j->end() || !items->is_array()) return std::nullopt;
        array = &*items;
        list.total = static_cast<int>(detail::integer(*j, "TotalRecordCount", -1));
    } else {
        return std::nullopt;
    }
    for (const auto& entry : *array) {
        if (entry.is_object()) list.items.push_back(detail::itemFromJson(entry));
    }
    if (list.total < 0) list.total = static_cast<int>(list.items.size());
    return list;
}

// The values a /Genres, /Years, /Tags or /Studios reply lists, each name
// once in the order they came; the years as numbers, the latest first.
// Nothing for a reply that cannot be read.
inline std::optional<std::vector<FilterValue>> parseFilterValues(const std::string& text, FilterKind kind) {
    const auto list = parseItems(text);
    if (!list) return std::nullopt;
    std::vector<FilterValue> values;
    for (const auto& item : list->items) {
        if (item.name.empty() || item.name.size() > 200 || values.size() >= kMaximumFilterValues) continue;
        if (kind == FilterKind::Year) {
            const long long year = itemNumber(item.name);
            if (year < 1000 || year > 9999) continue;
        }
        if (std::any_of(values.begin(), values.end(),
                        [&](const FilterValue& value) { return value.name == item.name; })) continue;
        values.push_back({item.name, item.id});
    }
    if (kind == FilterKind::Year) {
        std::sort(values.begin(), values.end(),
                  [](const FilterValue& a, const FilterValue& b) { return a.name > b.name; });
    }
    return values;
}

inline std::optional<Item> parseItem(const std::string& text) {
    if (text.size() > kMaximumItemReplyBytes) return std::nullopt;
    const auto j = detail::parseJson(text);
    if (!j || !j->is_object()) return std::nullopt;
    Item item = detail::itemFromJson(*j);
    if (item.id.empty()) return std::nullopt;
    return item;
}

// The mark a FavoriteItems reply says the server now holds; nothing for a
// reply that does not say.
inline std::optional<bool> parseFavoriteReply(const std::string& text) {
    if (text.size() > kMaximumItemReplyBytes) return std::nullopt;
    const auto j = detail::parseJson(text);
    if (!j || !j->is_object()) return std::nullopt;
    const auto favorite = j->find("IsFavorite");
    if (favorite == j->end() || !favorite->is_boolean()) return std::nullopt;
    return favorite->get<bool>();
}

// The mark a PlayedItems reply says the server now holds; nothing for a
// reply that does not say.
inline std::optional<bool> parsePlayedReply(const std::string& text) {
    if (text.size() > kMaximumItemReplyBytes) return std::nullopt;
    const auto j = detail::parseJson(text);
    if (!j || !j->is_object()) return std::nullopt;
    const auto played = j->find("Played");
    if (played == j->end() || !played->is_boolean()) return std::nullopt;
    return played->get<bool>();
}

// Whether an AddToPlaylistInfo reply says the playlist holds the item.
inline bool parsePlaylistHolds(const std::string& text) {
    if (text.size() > kMaximumItemReplyBytes) return false;
    const auto j = detail::parseJson(text);
    if (!j || !j->is_object()) return false;
    const auto held = j->find("ContainsDuplicates");
    return held != j->end() && held->is_boolean() && held->get<bool>();
}

// What a server says of a playlist it made or added to: its id, where it
// gives one, and how many items went in, where it says.
struct PlaylistReply {
    std::string id;
    std::optional<int> added;
};

inline PlaylistReply parsePlaylistReply(const std::string& text) {
    PlaylistReply reply;
    if (text.size() > kMaximumItemReplyBytes) return reply;
    const auto j = detail::parseJson(text);
    if (!j || !j->is_object()) return reply;
    reply.id = detail::str(*j, "Id");
    const auto added = j->find("ItemAddedCount");
    if (added != j->end() && added->is_number_integer()) {
        reply.added = static_cast<int>(std::clamp<std::int64_t>(added->get<std::int64_t>(), 0, 1'000'000));
    }
    return reply;
}

// The mark on every copy of an item in `items`, and on what it takes with
// it: a series' or a season's episodes and seasons listed there. A video
// marked either way is no longer part-watched; a series or a season marked
// played has nothing left unplayed, and unmarked says no count until the
// server is asked again (-1).
inline void applyPlayedMark(std::vector<Item>& items, const std::string& itemId, bool played) {
    if (itemId.empty()) return;
    for (auto& item : items) {
        const bool under = item.id != itemId && (item.seriesId == itemId || item.seasonId == itemId);
        if (item.id != itemId && !under) continue;
        item.played = played;
        item.positionTicks = 0;
        if (item.type == "Series" || item.type == "Season") item.unplayedCount = played ? 0 : -1;
    }
}

// The paths a DeleteInfo reply names; nothing for a reply without them, or
// with one that is no path: the viewer is asked about every file that goes
// or about none.
inline std::optional<std::vector<std::string>> parseDeleteInfo(const std::string& text) {
    if (text.size() > kMaximumItemReplyBytes) return std::nullopt;
    const auto j = detail::parseJson(text);
    if (!j || !j->is_object()) return std::nullopt;
    const auto paths = j->find("Paths");
    if (paths == j->end() || !paths->is_array()) return std::nullopt;
    std::vector<std::string> list;
    for (const auto& path : *paths) {
        if (!path.is_string()) return std::nullopt;
        list.push_back(path.get<std::string>());
        if (list.back().empty()) return std::nullopt;
    }
    return list;
}

namespace detail {

// Whether `path` lies in the folder `folder` names, by either separator and
// in any letter case: the server's own system may be Windows or not.
inline bool pathIsUnder(std::string_view path, std::string_view folder) {
    const auto separator = [](char c) { return c == '\\' || c == '/'; };
    while (!folder.empty() && separator(folder.back())) folder.remove_suffix(1);
    if (folder.empty() || path.size() <= folder.size() + 1 || !separator(path[folder.size()])) return false;
    return std::equal(folder.begin(), folder.end(), path.begin(), [&](char a, char b) {
        return (separator(a) && separator(b)) ||
               std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    });
}

// How a name ends, of the ways the files of a video library do: a video, its
// sound, or what else lies beside one -- subtitles, pictures, notes.
enum class PathEnding { None, Video, Sound, Beside };

inline PathEnding pathEnding(std::string_view path) {
    const auto dot = path.find_last_of(".\\/");
    if (dot == std::string_view::npos || path[dot] != '.') return PathEnding::None;
    std::string ending(path.substr(dot + 1));
    for (char& c : ending) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static constexpr auto kVideo = std::to_array<std::string_view>({
        "mkv", "mk3d", "mp4",  "m4v", "avi", "mov", "qt",  "wmv", "asf",  "flv",  "f4v", "webm",    "ts",  "m2ts", "m2t",
        "mts", "tp",   "trp",  "mpg", "mpe", "m1v", "m2v", "vob", "mpeg", "ogv",  "ogm", "3gp",     "3g2", "rm",   "rmvb",
        "divx", "nsv", "nuv",  "mxf", "wtv", "iso", "img", "nrg", "strm", "dvr-ms"});
    static constexpr auto kSound = std::to_array<std::string_view>({
        "mka", "mp2", "mp3", "m4a", "aac", "flac", "ac3", "eac3", "dts", "wav", "wma", "ogg", "opus"});
    static constexpr auto kBeside = std::to_array<std::string_view>({
        "srt",  "ass",  "ssa",  "sub", "idx",  "sup",  "mks", "vtt", "smi", "sami", "ttml", "dfxp", "lrc", "txt",
        "jpg",  "jpeg", "png",  "webp", "gif", "bmp",  "tif", "tiff", "avif", "tbn", "svg",
        "nfo",  "xml",  "json", "bif", "edl",  "ifo",  "bup", "log", "md5", "sfv",  "url",  "lnk",  "db"});
    const auto among = [&](const auto& endings) {
        return std::find(endings.begin(), endings.end(), ending) != endings.end();
    };
    return among(kVideo) ? PathEnding::Video
         : among(kSound) ? PathEnding::Sound
         : among(kBeside) ? PathEnding::Beside : PathEnding::None;
}

}  // namespace detail

// Which of the paths a DeleteInfo reply names are folders, whose deletion
// takes all they hold. The reply does not say, so: one the item's own file
// or another path named lies in, and one that does not end as a file does.
// A release's folder often ends by its sound, "Film.2010.BluRay.DTS": what
// goes is a video, so such a path is the folder where it is the item's own
// or no video is named. An ending not known is a folder's too: better told
// that more goes than less. That leaves a folder that ends as a video or a
// note does, with nothing named in it: it passes for a file.
inline std::vector<bool> deletedFolders(const std::vector<std::string>& paths, const std::string& itemPath) {
    std::vector<bool> folders;
    folders.reserve(paths.size());
    const bool video = std::any_of(paths.begin(), paths.end(), [](const std::string& path) {
        return detail::pathEnding(path) == detail::PathEnding::Video;
    });
    for (const auto& path : paths) {
        const auto ending = detail::pathEnding(path);
        folders.push_back(ending == detail::PathEnding::None ||
                          (ending == detail::PathEnding::Sound && (!video || path == itemPath)) ||
                          detail::pathIsUnder(itemPath, path) ||
                          std::any_of(paths.begin(), paths.end(),
                                      [&](const std::string& other) { return detail::pathIsUnder(other, path); }));
    }
    return folders;
}

inline std::optional<std::vector<Item>> parseAncestorsArray(const std::string& text) {
    if (text.size() > kMaximumItemReplyBytes) return std::nullopt;
    const auto j = detail::parseJson(text);
    if (!j || !j->is_array() || j->size() > kMaximumMetadataEntries) return std::nullopt;
    std::vector<Item> ancestors;
    for (const auto& value : *j) {
        if (!value.is_object()) continue;
        auto item = detail::itemFromJson(value);
        if (!item.id.empty()) ancestors.push_back(std::move(item));
    }
    return ancestors;
}

// Virtual user views need not appear among physical ancestors. Only a
// unique exact id match to a known library establishes the source library;
// a library that only points at other libraries' titles is none.
inline std::string uniqueAncestorLibraryId(const std::vector<Item>& ancestors,
                                           const std::vector<Item>& knownLibraries) {
    std::string match;
    for (const auto& ancestor : ancestors) {
        if (ancestor.id.empty()) continue;
        const bool known = std::any_of(knownLibraries.begin(), knownLibraries.end(), [&](const Item& library) {
            return library.id == ancestor.id && (library.type == "CollectionFolder" || library.type == "UserView") &&
                   libraryHoldsItsTitles(library.collectionType);
        });
        if (!known) continue;
        if (!match.empty() && match != ancestor.id) return {};
        match = ancestor.id;
    }
    return match;
}

inline std::optional<PlaybackInfo> parsePlaybackInfo(const std::string& text) {
    const auto j = detail::parseJson(text);
    if (!j || !j->is_object()) return std::nullopt;
    PlaybackInfo info;
    info.playSessionId = detail::str(*j, "PlaySessionId");
    info.errorCode = detail::str(*j, "ErrorCode");
    if (const auto sources = j->find("MediaSources"); sources != j->end() && sources->is_array()) {
        for (const auto& entry : *sources) {
            if (!entry.is_object()) continue;
            MediaSource source;
            source.id = detail::str(entry, "Id");
            source.container = detail::str(entry, "Container");
            source.protocol = detail::str(entry, "Protocol");
            source.transcodingUrl = detail::str(entry, "TranscodingUrl");
            source.supportsDirectPlay = detail::flag(entry, "SupportsDirectPlay");
            source.supportsDirectStream = detail::flag(entry, "SupportsDirectStream");
            source.runTimeTicks = detail::integer(entry, "RunTimeTicks");
            source.defaultAudioStreamIndex =
                static_cast<int>(detail::integer(entry, "DefaultAudioStreamIndex", -1));
            source.defaultSubtitleStreamIndex =
                static_cast<int>(detail::integer(entry, "DefaultSubtitleStreamIndex", -1));
            source.subtitlesOff = detail::integer(entry, "DefaultSubtitleStreamIndex", 0) == -1;
            if (const auto streams = entry.find("MediaStreams"); streams != entry.end() && streams->is_array()) {
                for (const auto& stream : *streams) {
                    if (stream.is_object()) source.streams.push_back(detail::streamFromJson(stream));
                }
            }
            source.chapters = detail::chaptersFromJson(entry);
            info.sources.push_back(std::move(source));
        }
    }
    return info;
}

// The source to play: the first one the server will hand over as a file.
inline const MediaSource* directPlaySource(const PlaybackInfo& info) {
    for (const auto& source : info.sources) {
        if (source.supportsDirectPlay || source.supportsDirectStream) return &source;
    }
    return info.sources.empty() ? nullptr : &info.sources.front();
}

// --- locators --------------------------------------------------------------

// What a pane holds instead of a file path: emby://<serverId>/<itemId>. The
// stream URL is resolved when the pane opens, so a session file never carries
// a token or a server address that may change.
struct Locator {
    std::string serverId, itemId;
};

inline constexpr std::wstring_view kLocatorPrefix = L"emby://";

inline bool isLocator(std::wstring_view path) {
    return path.size() > kLocatorPrefix.size() && path.substr(0, kLocatorPrefix.size()) == kLocatorPrefix;
}

inline std::wstring formatLocator(const std::string& serverId, const std::string& itemId) {
    return std::wstring(kLocatorPrefix) + utf8ToWideText(serverId) + L"/" + utf8ToWideText(itemId);
}

inline std::optional<Locator> parseLocator(std::wstring_view path) {
    if (!isLocator(path)) return std::nullopt;
    path.remove_prefix(kLocatorPrefix.size());
    const auto slash = path.find(L'/');
    if (slash == std::wstring_view::npos || slash == 0 || slash + 1 >= path.size()) return std::nullopt;
    Locator locator;
    locator.serverId = wideToUtf8Text(path.substr(0, slash));
    locator.itemId = wideToUtf8Text(path.substr(slash + 1));
    if (locator.itemId.find(L'/') != std::string::npos) return std::nullopt;
    return locator;
}

// --- display ---------------------------------------------------------------

inline std::string episodeCode(const Item& item) {
    if (item.indexNumber < 0) return {};
    std::string code;
    if (item.parentIndexNumber >= 0) code += "S" + std::to_string(item.parentIndexNumber);
    code += "E" + std::to_string(item.indexNumber);
    if (item.indexNumberEnd > item.indexNumber) code += "\xE2\x80\x93" "E" + std::to_string(item.indexNumberEnd);
    return code;
}

// Film/series years distinguish remakes; seasons and episodes keep readable
// titles when optional names or numbering metadata are missing.
inline std::string displayTitle(const Item& item) {
    if (item.type == "Movie" || item.type == "Series") {
        std::string title = item.name.empty() ? item.type : item.name;
        if (item.productionYear > 0 && item.productionYear <= 9999) {
            title += " (" + std::to_string(item.productionYear) + ")";
        }
        return title;
    }
    if (item.type == "Season" && item.name.empty()) {
        if (item.indexNumber == 0) return "Specials";
        return item.indexNumber > 0 ? "Season " + std::to_string(item.indexNumber) : "Season";
    }
    if (item.type != "Episode") return item.name;
    std::string title;
    const auto add = [&](const std::string& part) {
        if (part.empty()) return;
        if (!title.empty()) title += " \xC2\xB7 ";
        title += part;
    };
    add(item.seriesName);
    add(episodeCode(item));
    add(item.name);
    return title.empty() ? "Episode" : title;
}

// A label for an audio or subtitle stream in a menu.
inline std::string streamLabel(const MediaStream& stream) {
    if (!stream.displayTitle.empty()) return stream.displayTitle;
    std::string label = stream.language.empty() ? "Track" : stream.language;
    if (!stream.codec.empty()) label += " " + stream.codec;
    if (stream.channels > 0) label += " " + std::to_string(stream.channels) + "ch";
    return label;
}

// Orders a list the browser merged itself (search results) the way the
// server would have: folders first, then the key. Random keeps the order it
// came in. Updated has no field and goes by the item's number, which says
// what the server took in later, though not what it changed since.
inline void sortItems(std::vector<Item>& items, SortKey key, bool descending) {
    if (key == SortKey::Random) return;
    const auto lower = [](const std::string& text) {
        std::wstring wide = utf8ToWideText(text);
        for (auto& c : wide) c = static_cast<wchar_t>(std::towlower(c));
        return wide;
    };
    const auto compared = [](auto left, auto right) { return left < right ? -1 : left > right ? 1 : 0; };
    const auto pixels = [](const Item& item) { return static_cast<long long>(item.width) * item.height; };
    std::stable_sort(items.begin(), items.end(), [&](const Item& a, const Item& b) {
        if (a.isFolder != b.isFolder) return a.isFolder;
        int order = 0;
        switch (key) {
        case SortKey::PlayCount: order = compared(a.playCount, b.playCount); break;
        case SortKey::Resolution: order = compared(pixels(a), pixels(b)); break;
        case SortKey::Bitrate: order = compared(a.bitrate, b.bitrate); break;
        case SortKey::FrameRate: order = compared(a.frameRate, b.frameRate); break;
        case SortKey::DateAdded: order = a.dateCreated.compare(b.dateCreated); break;
        case SortKey::Release: order = a.premiereDate.compare(b.premiereDate); break;
        case SortKey::LastPlayed: order = a.lastPlayedDate.compare(b.lastPlayedDate); break;
        case SortKey::Runtime: order = a.runTimeTicks < b.runTimeTicks ? -1 : a.runTimeTicks > b.runTimeTicks ? 1 : 0; break;
        case SortKey::Size: order = a.size < b.size ? -1 : a.size > b.size ? 1 : 0; break;
        case SortKey::Updated: {
            const long long left = itemNumber(a.id), right = itemNumber(b.id);
            order = left < right ? -1 : left > right ? 1 : 0;
            break;
        }
        default: order = lower(a.name).compare(lower(b.name)); break;
        }
        if (order == 0) {
            order = lower(a.name).compare(lower(b.name));
            if (sortTiesByName(key)) return order < 0;
        }
        return descending ? order > 0 : order < 0;
    });
}

// The sections a search's results, and a person's titles, are shown in, in
// this order, as the server's own clients show them.
enum class SearchGroup { Movies, Series, Episodes, Videos, Photos, Other };

inline SearchGroup searchGroup(const Item& item) {
    if (item.type == "Movie") return SearchGroup::Movies;
    if (item.type == "Series") return SearchGroup::Series;
    if (item.type == "Episode") return SearchGroup::Episodes;
    if (isPhoto(item)) return SearchGroup::Photos;
    if (isPlayableVideo(item)) return SearchGroup::Videos;
    return SearchGroup::Other;
}

// Each section's results together and the sections in order; within one
// they stay in the order they were in.
inline void groupSearchResults(std::vector<Item>& items) {
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        return static_cast<int>(searchGroup(a)) < static_cast<int>(searchGroup(b));
    });
}

// Where the entry being played is in a list: the one with its place in the
// playlist when that is known -- a playlist may hold a video twice -- and
// the first with its id otherwise. -1 when the list does not hold it.
inline int entryIndex(const std::vector<Item>& items, const std::string& itemId,
                      const std::string& playlistItemId = {}) {
    int first = -1;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].id != itemId) continue;
        if (!playlistItemId.empty() && items[i].playlistItemId == playlistItemId) return static_cast<int>(i);
        if (first < 0) first = static_cast<int>(i);
    }
    return first;
}

// Whether a page asked for again says anything the list shown does not:
// another item, another order, a title, a picture, how far something was
// watched, whether it is a favorite.
inline bool sameListing(const std::vector<Item>& shown, const std::vector<Item>& fresh) {
    if (shown.size() != fresh.size()) return false;
    for (std::size_t i = 0; i < shown.size(); ++i) {
        const Item& a = shown[i];
        const Item& b = fresh[i];
        if (a.id != b.id || a.playlistItemId != b.playlistItemId || a.name != b.name ||
            a.seriesName != b.seriesName || a.indexNumber != b.indexNumber ||
            a.parentIndexNumber != b.parentIndexNumber || a.indexNumberEnd != b.indexNumberEnd ||
            a.productionYear != b.productionYear ||
            a.positionTicks != b.positionTicks || a.played != b.played || a.favorite != b.favorite ||
            a.unplayedCount != b.unplayedCount || a.childCount != b.childCount ||
            a.runTimeTicks != b.runTimeTicks || a.primaryImageTag != b.primaryImageTag ||
            a.primaryImageItemId != b.primaryImageItemId) {
            return false;
        }
    }
    return true;
}

// --- keeping a list fresh ------------------------------------------------------

// What was watched, added or renamed on the server since a page was asked
// for shows up only when the page is asked for again. The browser asks
// again, in place: when it is opened; when something says the server has
// news (`wanted`: the window came back to the front, a video the player
// reported has started or stopped); and every half minute it stays up.
// Never while a press or a drag is under way or a request for the page is
// out, not more often than every two seconds, and only where asking again
// gives the same order -- a random order would shuffle the list being
// looked at, and a search is several requests merged.
inline constexpr unsigned long long kListRefreshIntervalMs = 30'000;
inline constexpr unsigned long long kListRefreshSpacingMs = 2'000;
// A list grown beyond this by scrolling is asked for again when there is
// news, not every half minute.
inline constexpr int kListRefreshLargest = 2000;

struct ListRefreshState {
    bool shown{};       // the browser is up and signed in, on a page the server was asked for
    bool busy{};        // a press or a drag is under way, or a request for the page is out
    bool keepsOrder{};  // asking again gives the same order
    int held{};         // items of the list shown
    // Ticks in milliseconds: now, when the page was last asked for (0 for
    // never), and from when on a refresh is wanted (0 for none).
    unsigned long long now{}, asked{}, wanted{};
};

inline bool listRefreshDue(const ListRefreshState& state) {
    if (!state.shown || state.busy || !state.keepsOrder || state.asked == 0) return false;
    if (state.now < state.asked + kListRefreshSpacingMs) return false;
    if (state.wanted != 0 && state.now >= state.wanted) return true;
    return state.held <= kListRefreshLargest && state.now >= state.asked + kListRefreshIntervalMs;
}

// The neighbour of `currentId` in a list, or -1 for none: a season has a
// first and a last episode, which meet only when the list loops. Several
// steps at once -- presses added up -- stop at the end they run into, as
// stepFileIndex's do. The only item in a list is no neighbour of its own.
inline int adjacentIndex(const std::vector<Item>& items, const std::string& currentId, int step, bool loop) {
    const long long count = static_cast<long long>(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].id != currentId) continue;
        const long long here = static_cast<long long>(i);
        long long next = here + step;
        next = loop ? ((next % count) + count) % count : std::clamp(next, 0LL, count - 1);
        return next == here ? -1 : static_cast<int>(next);
    }
    return -1;
}

// --- the signed-in state file ---------------------------------------------

// %LOCALAPPDATA%\QuadDeck\emby.qauth. The token is stored as App protected
// it (DPAPI, base64); this layer only carries the string.
struct StoredAuth {
    std::string serverUrl, serverId, serverName, userId, userName, deviceId, protectedToken;
};

inline bool writeStoredAuth(std::wostream& output, const StoredAuth& auth) {
    const auto w = [](const std::string& value) { return utf8ToWideText(value); };
    output << L"QEMBY 1\n";
    output << L"server " << std::quoted(w(auth.serverUrl)) << L' ' << std::quoted(w(auth.serverId))
           << L' ' << std::quoted(w(auth.serverName)) << L'\n';
    output << L"user " << std::quoted(w(auth.userId)) << L' ' << std::quoted(w(auth.userName)) << L'\n';
    output << L"device " << std::quoted(w(auth.deviceId)) << L'\n';
    output << L"token " << std::quoted(w(auth.protectedToken)) << L'\n';
    return output.good();
}

inline bool readStoredAuth(std::wistream& input, StoredAuth& auth) {
    std::wstring key;
    int version{};
    if (!(input >> key >> version) || key != L"QEMBY" || version != 1) return false;
    std::wstring url, serverId, serverName, userId, userName, deviceId, token;
    if (!(input >> key) || key != L"server" ||
        !(input >> std::quoted(url) >> std::quoted(serverId) >> std::quoted(serverName))) return false;
    if (!(input >> key) || key != L"user" ||
        !(input >> std::quoted(userId) >> std::quoted(userName))) return false;
    if (!(input >> key) || key != L"device" || !(input >> std::quoted(deviceId))) return false;
    if (!(input >> key) || key != L"token" || !(input >> std::quoted(token))) return false;
    auth.serverUrl = wideToUtf8Text(url);
    auth.serverId = wideToUtf8Text(serverId);
    auth.serverName = wideToUtf8Text(serverName);
    auth.userId = wideToUtf8Text(userId);
    auth.userName = wideToUtf8Text(userName);
    auth.deviceId = wideToUtf8Text(deviceId);
    auth.protectedToken = wideToUtf8Text(token);
    return !auth.serverUrl.empty();
}

}  // namespace quaddeck::emby
