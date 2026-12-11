#include "music_index.h"

#include <algorithm>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "local_player.h"
#include "media_catalog_v2.h"
#include "model.h"

namespace {
constexpr int kTabs = 3;
constexpr int kIndexBatch = 256;
constexpr unsigned kQueryLength = 20;
constexpr int64_t kSearchBudgetUs = 900;
constexpr int kSearchBlockRows = 256;
constexpr int kSearchBlockWords = kSearchBlockRows / 32;
constexpr uint8_t kMandarinInitials[] = {
#include "music_initials.inc"
};
static_assert(sizeof(kMandarinInitials) == 0x5200 * 5 / 8);

struct Index {
    music_index_groups_t groups;
    void *items;
    uint16_t *artist_albums;
    int count;
    bool wide;
};

struct IndexBuild {
    Index list[kTabs];
    uint32_t generation;
    uint32_t next[MUSIC_INDEX_GROUPS];
    int tab;
    int cursor;
    bool filling;
    bool ready;
};

IndexBuild *index_build;
uint32_t failed_generation;

struct Search {
    char query[kQueryLength + 1];
    uint32_t *bits;
    uint32_t generation;
    int blocks;
    int rows;
    int count;
    int next_row;
    bool pending;
    bool indexed;
};

Search search;

// Consume one UTF-8 value without reading past the string terminator.
uint32_t next_codepoint(const char *&text)
{
    const auto first = static_cast<uint8_t>(*text++);
    if (first < 0x80) return first;
    int remaining;
    uint32_t cp;
    if (first >= 0xc2 && first <= 0xdf) {
        remaining = 1;
        cp = first & 0x1f;
    } else if (first >= 0xe0 && first <= 0xef) {
        remaining = 2;
        cp = first & 0x0f;
    } else if (first >= 0xf0 && first <= 0xf4) {
        remaining = 3;
        cp = first & 0x07;
    } else {
        return 0xfffd;
    }
    while (remaining--) {
        const auto byte = static_cast<uint8_t>(*text);
        if ((byte & 0xc0) != 0x80) return 0xfffd;
        cp = (cp << 6) | (byte & 0x3f);
        ++text;
    }
    return cp;
}

int han_letter(uint32_t cp)
{
    if (cp < 0x4e00 || cp > 0x9fff) return 0;
    const unsigned bit = (cp - 0x4e00) * 5;
    const unsigned shift = bit % 8;
    uint16_t bits = kMandarinInitials[bit / 8];
    if (shift > 3) bits |= static_cast<uint16_t>(kMandarinInitials[bit / 8 + 1]) << 8;
    return (bits >> shift) & 31;
}

uint32_t folded_latin(uint32_t cp)
{
    if (cp >= 0xff10 && cp <= 0xff5a) cp -= 0xfee0;
    if (cp >= 'a' && cp <= 'z') return cp - ('a' - 'A');
    if (cp >= 0xe0 && cp <= 0xfe) cp -= 0x20;
    if (cp >= 0xc0 && cp <= 0xc5) return 'A';
    if (cp == 0xc7) return 'C';
    if (cp >= 0xc8 && cp <= 0xcb) return 'E';
    if (cp >= 0xcc && cp <= 0xcf) return 'I';
    if (cp == 0xd1) return 'N';
    if ((cp >= 0xd2 && cp <= 0xd6) || cp == 0xd8) return 'O';
    if (cp >= 0xd9 && cp <= 0xdc) return 'U';
    if (cp == 0xdd || cp == 0xff || cp == 0x178) return 'Y';
    return cp;
}

int letter_group(const char *text)
{
    if (text) {
        while (*text) {
            const uint32_t cp = next_codepoint(text);
            if (cp <= ' ' || cp == 0x3000 || cp == 0xfeff) continue;
            const uint32_t latin = folded_latin(cp);
            if (latin >= 'A' && latin <= 'Z') return latin - 'A';
            const int han = han_letter(cp);
            if (han) return han - 1;
            break;
        }
    }
    return MUSIC_INDEX_GROUPS - 1;
}

const char *item_name(int tab, int item)
{
    if (tab == PL_TRACKS_ALL) return trk(local_track_at(item))->title;
    if (tab == PL_TRACKS_ARTIST) return artist_at(item);
    const album_t *album = album_at(item);
    return album ? album->name : nullptr;
}

void finish_counts(IndexBuild &build, Index &index, int tab)
{
    for (int group = 0; group < MUSIC_INDEX_GROUPS; ++group) {
        const uint32_t count = index.groups.first[group + 1];
        build.next[group] = index.groups.first[group];
        index.groups.first[group + 1] += index.groups.first[group];
        int height = 0;
        if (count) {
            index.groups.mask |= uint32_t{1} << group;
            height = MUSIC_INDEX_HEADER_H + (tab == PL_TRACKS_ALBUM
                ? ((count + 1) / 2) * ALBUM_GRID_ROW_H : count * MUSIC_INDEX_LIST_ROW_H);
        }
        index.groups.y[group + 1] = index.groups.y[group] + height;
    }
    build.cursor = 0;
    build.filling = true;
}

uint32_t *search_ranks()
{
    return search.bits + search.blocks * kSearchBlockWords;
}

int search_row_track(int row)
{
    return local_track_at(search.indexed ? music_index_item(PL_TRACKS_ALL, row) : row);
}

void start_search()
{
    if (!search.query[0]) {
        music_search_clear();
        return;
    }
    search.rows = track_count();
    search.count = 0;
    search.next_row = 0;
    search.indexed = music_index_groups(PL_TRACKS_ALL) != nullptr;
    search.generation = media_catalog_v2_generation();
    const int blocks = (search.rows + kSearchBlockRows - 1) / kSearchBlockRows;
    const size_t words = blocks * (kSearchBlockWords + 1) + 1;
    if (!search.bits || blocks != search.blocks) {
        heap_caps_free(search.bits);
        search.bits = static_cast<uint32_t *>(heap_caps_calloc(words, sizeof(uint32_t),
                                                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        search.blocks = blocks;
    } else {
        std::memset(search.bits, 0, words * sizeof(uint32_t));
    }
    search.pending = search.bits && search.rows > 0;
}

bool matches_keypad(const char *text)
{
    static constexpr char digits[] = "22233344455566677778889999";
    unsigned full = 0, initials = 0;
    bool full_possible = true, initials_possible = true, in_word = false;
    while (text && *text && (full_possible || initials_possible)) {
        const uint32_t cp = next_codepoint(text);
        const uint32_t latin = folded_latin(cp);
        const int han = han_letter(cp);
        const bool is_latin = latin >= 'A' && latin <= 'Z';
        const bool is_digit = latin >= '0' && latin <= '9';
        if (!han && !is_latin && !is_digit) {
            in_word = false;
            continue;
        }
        const char digit = han ? digits[han - 1] : is_latin ? digits[latin - 'A'] : static_cast<char>(latin);
        if (full_possible) {
            full_possible = search.query[full] == digit;
            if (full_possible && !search.query[++full]) return true;
        }
        if (initials_possible && (han || !in_word)) {
            initials_possible = search.query[initials] == digit;
            if (initials_possible && !search.query[++initials]) return true;
        }
        in_word = !han;
    }
    return false;
}
}

void music_index_release(void)
{
    if (index_build) {
        for (const Index &index : index_build->list) heap_caps_free(index.items);
        heap_caps_free(index_build);
        index_build = nullptr;
    }
    failed_generation = 0;
}

bool music_index_step(void)
{
    if (local_library_scanning()) return false;
    const uint32_t generation = media_catalog_v2_generation();
    if (!generation || generation == failed_generation) return false;
    const bool invalidated = index_build && index_build->ready && generation != index_build->generation;
    if (!index_build || generation != index_build->generation) {
        music_index_release();
        index_build = static_cast<IndexBuild *>(heap_caps_calloc(1, sizeof(IndexBuild),
                                                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!index_build) {
            failed_generation = generation;
            return invalidated;
        }
        index_build->generation = generation;
    }
    IndexBuild &build = *index_build;
    if (build.ready) return false;

    Index &index = build.list[build.tab];
    if (!index.items && !build.filling) {
        index.count = build.tab == PL_TRACKS_ALL ? track_count()
            : build.tab == PL_TRACKS_ALBUM ? album_count() : artist_count();
        if (index.count > 0) {
            index.wide = static_cast<uint32_t>(index.count - 1) > UINT16_MAX;
            const size_t item_bytes = static_cast<size_t>(index.count) *
                (index.wide ? sizeof(uint32_t) : sizeof(uint16_t));
            const size_t album_bytes = build.tab == PL_TRACKS_ARTIST ? index.count * sizeof(uint16_t) : 0;
            index.items = heap_caps_malloc(item_bytes + album_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!index.items) {
                music_index_release();
                failed_generation = generation;
                return invalidated;
            }
            if (album_bytes)
                index.artist_albums = reinterpret_cast<uint16_t *>(static_cast<uint8_t *>(index.items) + item_bytes);
        }
    }
    const int stop = std::min(index.count, build.cursor + kIndexBatch);
    while (build.cursor < stop) {
        const int group = letter_group(item_name(build.tab, build.cursor));
        if (!build.filling) {
            ++index.groups.first[group + 1];
            if (index.artist_albums) index.artist_albums[build.cursor] = artist_album_count(build.cursor);
        } else {
            const uint32_t target = build.next[group]++;
            if (index.wide) static_cast<uint32_t *>(index.items)[target] = build.cursor;
            else static_cast<uint16_t *>(index.items)[target] = build.cursor;
        }
        ++build.cursor;
    }
    if (build.cursor < index.count) return invalidated;
    if (!build.filling) {
        finish_counts(build, index, build.tab);
        return invalidated;
    }
    build.cursor = 0;
    build.filling = false;
    build.ready = ++build.tab == kTabs;
    return build.ready || invalidated;
}

const music_index_groups_t *music_index_groups(int tab)
{
    if (!index_build || !index_build->ready || tab < 0 || tab >= kTabs) return nullptr;
    const music_index_groups_t &groups = index_build->list[tab].groups;
    return groups.mask ? &groups : nullptr;
}

int music_index_item(int tab, uint32_t position)
{
    const Index &index = index_build->list[tab];
    return index.wide ? static_cast<const uint32_t *>(index.items)[position]
                      : static_cast<const uint16_t *>(index.items)[position];
}

int music_index_artist_albums(int artist)
{
    return index_build->list[PL_TRACKS_ARTIST].artist_albums[artist];
}

int music_index_item_y(int tab, int item)
{
    const music_index_groups_t *groups = music_index_groups(tab);
    if (!groups || item < 0 || item >= index_build->list[tab].count) return -1;
    const int group = letter_group(item_name(tab, item));
    const int columns = tab == PL_TRACKS_ALBUM ? 2 : 1;
    const int row_height = columns == 2 ? int(ALBUM_GRID_ROW_H) : int(MUSIC_INDEX_LIST_ROW_H);
    const uint32_t first = groups->first[group];
    for (uint32_t i = first; i < groups->first[group + 1]; ++i) {
        if (music_index_item(tab, i) == item)
            return groups->y[group] + MUSIC_INDEX_HEADER_H + (i - first) / columns * row_height;
    }
    return -1;
}

void music_search_clear(void)
{
    heap_caps_free(search.bits);
    search = {};
}

void music_search_input(int input)
{
    if (input == MUSIC_SEARCH_CLEAR) {
        music_search_clear();
    } else {
        const size_t len = std::strlen(search.query);
        if (input == MUSIC_SEARCH_BACKSPACE && len) search.query[len - 1] = '\0';
        if (input >= 0 && input <= 9 && len < kQueryLength) {
            search.query[len] = static_cast<char>('0' + input);
            search.query[len + 1] = '\0';
        }
        start_search();
    }
}

bool music_search_step(void)
{
    if (search.query[0] && search.generation != media_catalog_v2_generation()) {
        start_search();
        return true;
    }
    if (!search.pending) return false;
    const int64_t deadline = esp_timer_get_time() + kSearchBudgetUs;
    uint32_t *ranks = search_ranks();
    while (search.next_row < search.rows) {
        const int row = search.next_row++;
        if (row % kSearchBlockRows == 0) ranks[row / kSearchBlockRows] = search.count;
        const trk_t *track = trk(search_row_track(row));
        if (matches_keypad(track->title) || matches_keypad(track->artist)) {
            search.bits[row / 32] |= uint32_t{1} << (row % 32);
            ++search.count;
        }
        if (esp_timer_get_time() >= deadline) return false;
    }
    ranks[search.blocks] = search.count;
    search.pending = false;
    return true;
}

const char *music_search_query(void) { return search.query; }
bool music_search_pending(void) { return search.pending; }
int music_search_count(void)
{
    return search.pending || (search.count > 0 && search.generation != media_catalog_v2_generation())
        ? 0 : search.count;
}

int music_search_track(int position)
{
    if (position < 0 || position >= music_search_count()) return -1;
    const uint32_t *ranks = search_ranks();
    const int block = std::upper_bound(ranks, ranks + search.blocks + 1, position) - ranks - 1;
    int left = position - ranks[block];
    const int first_word = block * kSearchBlockWords;
    for (int word = first_word; word < first_word + kSearchBlockWords; ++word) {
        uint32_t bits = search.bits[word];
        const int count = __builtin_popcount(bits);
        if (left < count) {
            while (left-- > 0) bits &= bits - 1;
            return search_row_track(word * 32 + __builtin_ctz(bits));
        }
        left -= count;
    }
    return -1;
}
