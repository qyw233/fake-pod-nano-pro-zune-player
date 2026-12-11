#include "lyrics_parser.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

namespace {

static constexpr size_t kMaxLines = 2048U;
static constexpr size_t kMaxTimestampsPerLine = 16U;
static constexpr uint32_t kBilingualMergeWindowMs = 20U;

void *parser_alloc(size_t bytes)
{
    if (bytes == 0U) return nullptr;
#ifdef ESP_PLATFORM
    void *mem = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (mem != nullptr) return mem;
#endif
    return malloc(bytes);
}

void parser_free(void *ptr)
{
#ifdef ESP_PLATFORM
    heap_caps_free(ptr);
#else
    free(ptr);
#endif
}

struct RawLyricRow {
    uint32_t ms = 0;
    uint32_t order = 0;
    uint32_t text_off = 0;
    uint32_t trans_off = 0;
};

static int compare_raw_rows(const void *lhs, const void *rhs)
{
    const RawLyricRow *a = static_cast<const RawLyricRow *>(lhs);
    const RawLyricRow *b = static_cast<const RawLyricRow *>(rhs);
    if (a->ms < b->ms) return -1;
    if (a->ms > b->ms) return 1;
    if (a->order < b->order) return -1;
    if (a->order > b->order) return 1;
    return 0;
}

static uint32_t read_be32(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 24U) |
           (static_cast<uint32_t>(p[1]) << 16U) |
           (static_cast<uint32_t>(p[2]) << 8U) |
           static_cast<uint32_t>(p[3]);
}

static bool parse_uint_range(const char *&p, const char *end, uint32_t *out)
{
    if (p >= end || *p < '0' || *p > '9') return false;
    uint32_t v = 0U;
    while (p < end && *p >= '0' && *p <= '9') {
        if (v > (UINT32_MAX - 9U) / 10U) return false;
        v = v * 10U + static_cast<uint32_t>(*p - '0');
        ++p;
    }
    *out = v;
    return true;
}

static bool parse_timestamp_tag(const char *begin, const char *end, uint32_t *out_ms)
{
    while (begin < end && (*begin == ' ' || *begin == '\t')) ++begin;
    while (end > begin && (end[-1] == ' ' || end[-1] == '\t')) --end;
    if (begin >= end) return false;

    const char *p = begin;
    uint32_t minutes = 0U;
    uint32_t seconds = 0U;
    if (!parse_uint_range(p, end, &minutes) || p >= end || *p != ':') return false;
    ++p;
    if (!parse_uint_range(p, end, &seconds) || seconds >= 60U) return false;

    uint32_t fraction_ms = 0U;
    if (p < end && (*p == '.' || *p == ':')) {
        ++p;
        uint32_t frac = 0U;
        uint32_t digits = 0U;
        while (p < end && *p >= '0' && *p <= '9' && digits < 3U) {
            frac = frac * 10U + static_cast<uint32_t>(*p - '0');
            ++p;
            ++digits;
        }
        while (p < end && *p >= '0' && *p <= '9') ++p;
        if (digits == 1U) fraction_ms = frac * 100U;
        else if (digits == 2U) fraction_ms = frac * 10U;
        else if (digits == 3U) fraction_ms = frac;
    }
    if (p != end) return false;

    const uint64_t total = static_cast<uint64_t>(minutes) * 60000ULL +
                           static_cast<uint64_t>(seconds) * 1000ULL + fraction_ms;
    if (total > UINT32_MAX) return false;
    *out_ms = static_cast<uint32_t>(total);
    return true;
}

static bool parse_offset_tag(const char *begin, const char *end, int32_t *out_offset_ms)
{
    while (begin < end && (*begin == ' ' || *begin == '\t')) ++begin;
    while (end > begin && (end[-1] == ' ' || end[-1] == '\t')) --end;
    static constexpr char kPrefix[] = "offset:";
    const size_t prefix_len = sizeof(kPrefix) - 1U;
    if (static_cast<size_t>(end - begin) <= prefix_len || strncmp(begin, kPrefix, prefix_len) != 0) {
        return false;
    }
    const char *p = begin + prefix_len;
    while (p < end && (*p == ' ' || *p == '\t')) ++p;
    int32_t sign = 1;
    if (p < end && (*p == '+' || *p == '-')) {
        sign = *p == '-' ? -1 : 1;
        ++p;
    }
    if (p >= end) return false;
    int64_t val = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        val = val * 10 + (*p - '0');
        if (val > INT32_MAX) return false;
        ++p;
    }
    if (p != end) return false;
    *out_offset_ms = static_cast<int32_t>(val) * sign;
    return true;
}

static bool match_inline_word_timestamp(const char *begin, const char *end, size_t *out_bytes)
{
    if (begin >= end || *begin != '<') return false;
    const char *close = static_cast<const char *>(memchr(begin + 1, '>', static_cast<size_t>(end - begin - 1)));
    if (close == nullptr) return false;
    uint32_t dummy = 0U;
    if (!parse_timestamp_tag(begin + 1, close, &dummy)) return false;
    *out_bytes = static_cast<size_t>(close - begin + 1);
    return true;
}

static bool decode_html_entity(
    const char *begin, const char *end, uint32_t *out_cp, size_t *out_bytes)
{
    if (begin >= end || *begin != '&') return false;
    const size_t avail = static_cast<size_t>(end - begin);
    struct Named { const char *text; size_t len; uint32_t cp; };
    static constexpr Named kNamed[] = {
        {"&amp;", 5U, '&'}, {"&lt;", 4U, '<'}, {"&gt;", 4U, '>'},
        {"&quot;", 6U, '"'}, {"&apos;", 6U, '\''}, {"&nbsp;", 6U, ' '},
    };
    for (const Named &e : kNamed) {
        if (avail >= e.len && memcmp(begin, e.text, e.len) == 0) {
            *out_cp = e.cp;
            *out_bytes = e.len;
            return true;
        }
    }
    if (avail < 4U || begin[1] != '#') return false;
    size_t idx = 2U;
    uint32_t base = 10U;
    if (idx < avail && (begin[idx] == 'x' || begin[idx] == 'X')) {
        base = 16U;
        ++idx;
    }
    const size_t start = idx;
    uint32_t cp = 0U;
    for (; idx < avail && idx < 12U; ++idx) {
        const unsigned char c = static_cast<unsigned char>(begin[idx]);
        if (c == ';') {
            if (idx == start || cp == 0U || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
                return false;
            }
            *out_cp = cp;
            *out_bytes = idx + 1U;
            return true;
        }
        uint32_t d = UINT32_MAX;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (base == 16U && c >= 'a' && c <= 'f') d = c - 'a' + 10U;
        else if (base == 16U && c >= 'A' && c <= 'F') d = c - 'A' + 10U;
        if (d == UINT32_MAX || cp > (0x10FFFFU - d) / base) return false;
        cp = cp * base + d;
    }
    return false;
}

static size_t decode_utf8_char(const char *p, const char *end, uint32_t *out_cp)
{
    const uint8_t b0 = static_cast<uint8_t>(p[0]);
    if (b0 < 0x80U) { *out_cp = b0; return 1U; }
    size_t cont = 0U;
    uint32_t cp = 0U;
    if ((b0 & 0xE0U) == 0xC0U) { cont = 1U; cp = b0 & 0x1FU; }
    else if ((b0 & 0xF0U) == 0xE0U) { cont = 2U; cp = b0 & 0x0FU; }
    else if ((b0 & 0xF8U) == 0xF0U) { cont = 3U; cp = b0 & 0x07U; }
    else { *out_cp = '?'; return 1U; }
    if (p + cont >= end) { *out_cp = '?'; return 1U; }
    for (size_t i = 1U; i <= cont; ++i) {
        const uint8_t bi = static_cast<uint8_t>(p[i]);
        if ((bi & 0xC0U) != 0x80U) { *out_cp = '?'; return 1U; }
        cp = (cp << 6U) | (bi & 0x3FU);
    }
    *out_cp = cp;
    return cont + 1U;
}

static size_t encode_utf8_char(uint32_t cp, char out[4])
{
    if (cp <= 0x7FU) { out[0] = static_cast<char>(cp); return 1U; }
    if (cp <= 0x7FFU) {
        out[0] = static_cast<char>(0xC0U | (cp >> 6U));
        out[1] = static_cast<char>(0x80U | (cp & 0x3FU));
        return 2U;
    }
    if (cp <= 0xFFFFU) {
        out[0] = static_cast<char>(0xE0U | (cp >> 12U));
        out[1] = static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU));
        out[2] = static_cast<char>(0x80U | (cp & 0x3FU));
        return 3U;
    }
    out[0] = static_cast<char>(0xF0U | (cp >> 18U));
    out[1] = static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU));
    out[2] = static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU));
    out[3] = static_cast<char>(0x80U | (cp & 0x3FU));
    return 4U;
}

// Normalize text into pool; returns offset (0 if empty or placeholder "//").
static uint32_t append_clean_text(
    const char *begin,
    const char *end,
    char *pool,
    size_t pool_cap,
    uint32_t *io_used)
{
    if (begin == nullptr || end == nullptr || begin >= end || *io_used >= pool_cap) return 0U;

    const uint32_t start_off = *io_used;
    size_t write = start_off;
    const char *cursor = begin;
    bool has_non_space = false;

    while (cursor < end) {
        size_t tag_bytes = 0U;
        if (match_inline_word_timestamp(cursor, end, &tag_bytes)) {
            cursor += tag_bytes;
            continue;
        }
        uint32_t cp = 0U;
        size_t consumed = 0U;
        if (!decode_html_entity(cursor, end, &cp, &consumed)) {
            consumed = decode_utf8_char(cursor, end, &cp);
        }
        cursor += consumed;

        if (cp == 0x00A0U || cp == 0x3000U || cp == '\t') cp = ' ';
        else if (cp == 0x200BU || cp == 0xFEFFU || cp == '\r' || cp == '\n') continue;
        else if (cp == 0xFFFD) cp = '?';

        if (!has_non_space && cp == ' ') continue;

        char utf8[4];
        const size_t n = encode_utf8_char(cp, utf8);
        if (write + n + 1U > pool_cap) break;
        memcpy(pool + write, utf8, n);
        write += n;
        if (cp != ' ') has_non_space = true;
    }

    while (write > start_off && pool[write - 1U] == ' ') --write;
    pool[write] = '\0';

    const size_t len = write - start_off;
    if (len == 0U || (len == 2U && pool[start_off] == '/' && pool[start_off + 1U] == '/')) {
        return 0U;
    }

    *io_used = static_cast<uint32_t>(write + 1U);
    return start_off;
}

static bool utf8_has_han(const char *s)
{
    if (s == nullptr) return false;
    const size_t n = strlen(s);
    const char *p = s;
    const char *end = s + n;
    while (p < end) {
        uint32_t cp = 0U;
        p += decode_utf8_char(p, end, &cp);
        if ((cp >= 0x4E00U && cp <= 0x9FFFU) || (cp >= 0x3400U && cp <= 0x4DBFU)) {
            return true;
        }
    }
    return false;
}

static bool detect_end_shifted_bilingual(
    const RawLyricRow *rows, size_t count, const char *pool)
{
    size_t empty_before_text = 0U;
    size_t text_before_empty = 0U;
    size_t cjk_first = 0U;
    size_t noncjk_first = 0U;
    size_t prev_grp_len = 0U;
    bool last_grp_solo_cjk = false;

    size_t i = 0U;
    while (i < count) {
        size_t j = i + 1U;
        while (j < count && rows[j].ms == rows[i].ms) ++j;
        const size_t glen = j - i;
        const char *s0 = (rows[i].text_off != 0U) ? (pool + rows[i].text_off) : "";
        const bool e0 = (s0[0] == '\0');
        if (glen >= 2U) {
            const char *s1 = (rows[i + 1U].text_off != 0U) ? (pool + rows[i + 1U].text_off) : "";
            const bool e1 = (s1[0] == '\0');
            if (e0 && !e1) ++empty_before_text;
            else if (!e0 && e1) ++text_before_empty;
            else if (!e0 && !e1 && rows[i].trans_off == 0U && rows[i + 1U].trans_off == 0U) {
                const bool h0 = utf8_has_han(s0);
                const bool h1 = utf8_has_han(s1);
                if (h0 && !h1) ++cjk_first;
                else if (!h0 && h1) ++noncjk_first;
            }
        }
        last_grp_solo_cjk = (glen == 1U && !e0 && utf8_has_han(s0) && prev_grp_len >= 2U);
        prev_grp_len = glen;
        i = j;
    }
    if (empty_before_text > 0U) return true;
    return cjk_first > noncjk_first && (text_before_empty > 0U || last_grp_solo_cjk);
}

static bool finalize_bilingual_lyrics(
    RawLyricRow *raw_rows,
    size_t raw_count,
    char *pool,
    uint32_t pool_used,
    ParsedLyrics *out_lyrics)
{
    if (raw_rows == nullptr || raw_count == 0U || pool == nullptr) {
        parser_free(raw_rows);
        parser_free(pool);
        return false;
    }

    qsort(raw_rows, raw_count, sizeof(RawLyricRow), compare_raw_rows);

    ParsedLyricLine *merged = static_cast<ParsedLyricLine *>(
        parser_alloc(raw_count * sizeof(ParsedLyricLine)));
    if (merged == nullptr) {
        parser_free(raw_rows);
        parser_free(pool);
        return false;
    }

    int count = 0;
    if (detect_end_shifted_bilingual(raw_rows, raw_count, pool)) {
        size_t i = 0U;
        while (i < raw_count) {
            size_t j = i + 1U;
            while (j < raw_count && raw_rows[j].ms == raw_rows[i].ms) ++j;
            const size_t glen = j - i;
            const RawLyricRow &r0 = raw_rows[i];
            const bool e0 = (r0.text_off == 0U || pool[r0.text_off] == '\0');
            if (glen >= 2U) {
                if (!e0 && count > 0) {
                    ParsedLyricLine &prev = merged[count - 1];
                    const bool prev_empty = (prev.text_off == 0U || pool[prev.text_off] == '\0');
                    if (!prev_empty && prev.trans_off == 0U &&
                        strcmp(pool + prev.text_off, pool + r0.text_off) != 0) {
                        prev.trans_off = r0.text_off;
                    }
                }
                const RawLyricRow &r1 = raw_rows[i + 1U];
                const bool e1 = (r1.text_off == 0U || pool[r1.text_off] == '\0');
                if (!e1) {
                    uint32_t tr = r1.trans_off;
                    if (glen >= 3U && tr == 0U) {
                        const RawLyricRow &r2 = raw_rows[i + 2U];
                        if (r2.text_off != 0U && pool[r2.text_off] != '\0' &&
                            strcmp(pool + r1.text_off, pool + r2.text_off) != 0) {
                            tr = r2.text_off;
                        }
                    }
                    merged[count++] = {r1.ms, r1.text_off, tr};
                }
            } else {
                const bool is_last_group = (j == raw_count);
                const bool next_starts_empty =
                    (j + 1U < raw_count && raw_rows[j + 1U].ms == raw_rows[j].ms &&
                     (raw_rows[j].text_off == 0U || pool[raw_rows[j].text_off] == '\0'));
                if (!e0) {
                    bool attached = false;
                    if ((is_last_group || next_starts_empty) && count > 0) {
                        ParsedLyricLine &prev = merged[count - 1];
                        const bool prev_empty = (prev.text_off == 0U || pool[prev.text_off] == '\0');
                        if (!prev_empty && prev.trans_off == 0U &&
                            utf8_has_han(pool + r0.text_off) && !utf8_has_han(pool + prev.text_off)) {
                            prev.trans_off = r0.text_off;
                            attached = true;
                        }
                    }
                    if (!attached) {
                        merged[count++] = {r0.ms, r0.text_off, r0.trans_off};
                    }
                } else if (!is_last_group && count > 0) {
                    ParsedLyricLine &prev = merged[count - 1];
                    const bool prev_empty = (prev.text_off == 0U || pool[prev.text_off] == '\0');
                    if (!prev_empty && r0.ms > prev.ms) {
                        merged[count++] = {r0.ms, 0U, 0U};
                    }
                }
            }
            i = j;
        }
    } else {
        for (size_t i = 0U; i < raw_count; ++i) {
            const RawLyricRow &cur = raw_rows[i];
            const bool cur_empty = (cur.text_off == 0U || pool[cur.text_off] == '\0');

            if (count == 0) {
                if (cur_empty) continue; // skip leading blank lines before first sung lyric
                merged[count++] = {cur.ms, cur.text_off, cur.trans_off};
                continue;
            }

            ParsedLyricLine &prev = merged[count - 1];
            const bool prev_empty = (prev.text_off == 0U || pool[prev.text_off] == '\0');

            if (cur_empty) {
                // Keep at most one blank marker for instrumental breaks if previous had text.
                if (!prev_empty && cur.ms > prev.ms) {
                    merged[count++] = {cur.ms, 0U, 0U};
                }
                continue;
            }

            // Same timestamp (or within 20ms bilingual pair tolerance) -> attach as translation.
            if (prev_empty && cur.ms == prev.ms) {
                prev.text_off = cur.text_off;
                prev.trans_off = cur.trans_off;
                continue;
            }
            if (!prev_empty && prev.trans_off == 0U && cur.trans_off == 0U &&
                cur.ms >= prev.ms && (cur.ms - prev.ms) <= kBilingualMergeWindowMs) {
                // Avoid merging identical duplicate lines as bilingual translation.
                if (strcmp(pool + prev.text_off, pool + cur.text_off) != 0) {
                    prev.trans_off = cur.text_off;
                }
                continue;
            }

            merged[count++] = {cur.ms, cur.text_off, cur.trans_off};
        }
    }

    parser_free(raw_rows);
    if (count == 0) {
        parser_free(merged);
        parser_free(pool);
        return false;
    }

    out_lyrics->track = UINT32_MAX;
    out_lyrics->count = count;
    out_lyrics->lines = merged;
    out_lyrics->text_pool = pool;
    out_lyrics->text_pool_size = pool_used;
    return true;
}

static bool parse_utf8_lrc_document(const char *utf8, size_t size, ParsedLyrics *out_lyrics)
{
    if (utf8 == nullptr || size == 0U || out_lyrics == nullptr) return false;

    int32_t offset_ms = 0;
    size_t max_entries = 0U;
    const char *p = utf8;
    const char *end = utf8 + size;
    while (p < end) {
        const char *line_end = p;
        while (line_end < end && *line_end != '\r' && *line_end != '\n') ++line_end;
        const char *c = p;
        while (c < line_end && (*c == ' ' || *c == '\t')) ++c;
        while (c < line_end && *c == '[') {
            const char *close = static_cast<const char *>(memchr(c + 1, ']', static_cast<size_t>(line_end - c - 1)));
            if (close == nullptr) break;
            uint32_t ts = 0U;
            if (parse_timestamp_tag(c + 1, close, &ts)) {
                ++max_entries;
            } else {
                int32_t parsed_off = 0;
                if (parse_offset_tag(c + 1, close, &parsed_off)) offset_ms = parsed_off;
            }
            c = close + 1;
        }
        p = line_end;
        while (p < end && (*p == '\r' || *p == '\n')) ++p;
    }

    if (max_entries == 0U) return false;
    if (max_entries > kMaxLines) max_entries = kMaxLines;

    RawLyricRow *rows = static_cast<RawLyricRow *>(parser_alloc(max_entries * sizeof(RawLyricRow)));
    const size_t pool_cap = size + 16U;
    char *pool = static_cast<char *>(parser_alloc(pool_cap));
    if (rows == nullptr || pool == nullptr) {
        parser_free(rows);
        parser_free(pool);
        return false;
    }
    pool[0] = '\0';
    uint32_t pool_used = 1U;
    size_t row_used = 0U;
    uint32_t order = 0U;

    p = utf8;
    while (p < end && row_used < max_entries) {
        const char *line_end = p;
        while (line_end < end && *line_end != '\r' && *line_end != '\n') ++line_end;

        const char *c = p;
        while (c < line_end && (*c == ' ' || *c == '\t')) ++c;
        uint32_t timestamps[kMaxTimestampsPerLine] = {};
        size_t ts_count = 0U;
        while (c < line_end && *c == '[') {
            const char *close = static_cast<const char *>(memchr(c + 1, ']', static_cast<size_t>(line_end - c - 1)));
            if (close == nullptr) break;
            uint32_t ts = 0U;
            if (parse_timestamp_tag(c + 1, close, &ts)) {
                if (ts_count < kMaxTimestampsPerLine) timestamps[ts_count++] = ts;
            }
            c = close + 1;
        }

        if (ts_count > 0U) {
            const uint32_t text_off = append_clean_text(c, line_end, pool, pool_cap, &pool_used);
            for (size_t i = 0U; i < ts_count && row_used < max_entries; ++i) {
                int64_t adj = static_cast<int64_t>(timestamps[i]) + offset_ms;
                if (adj < 0) adj = 0;
                if (adj > UINT32_MAX) adj = UINT32_MAX;
                rows[row_used++] = {static_cast<uint32_t>(adj), order++, text_off, 0U};
            }
        }

        p = line_end;
        while (p < end && (*p == '\r' || *p == '\n')) ++p;
    }

    return finalize_bilingual_lyrics(rows, row_used, pool, pool_used, out_lyrics);
}

static uint8_t *deunsync_copy(const uint8_t *data, size_t size, size_t *out_size)
{
    uint8_t *buf = static_cast<uint8_t *>(parser_alloc(size == 0U ? 1U : size));
    if (buf == nullptr) return nullptr;
    size_t w = 0U;
    for (size_t r = 0U; r < size; ++r) {
        buf[w++] = data[r];
        if (data[r] == 0xFFU && r + 1U < size && data[r + 1U] == 0x00U) ++r;
    }
    *out_size = w;
    return buf;
}

static LyricsEncodingHint id3_encoding_hint(uint8_t enc)
{
    switch (enc) {
        case 0: return LyricsEncodingHint::Latin1;
        case 1: return LyricsEncodingHint::Utf16Bom;
        case 2: return LyricsEncodingHint::Utf16Be;
        case 3: return LyricsEncodingHint::Utf8;
        default: return LyricsEncodingHint::Auto;
    }
}

static size_t id3_find_nul_end(const uint8_t *data, size_t size, uint8_t enc, size_t *out_term_bytes)
{
    if (enc == 1U || enc == 2U) {
        *out_term_bytes = 2U;
        size_t i = 0U;
        while (i + 1U < size) {
            if (data[i] == 0U && data[i + 1U] == 0U) return i;
            i += 2U;
        }
        return size;
    }
    *out_term_bytes = 1U;
    size_t i = 0U;
    while (i < size && data[i] != 0U) ++i;
    return i;
}

static bool has_utf16_bom(const uint8_t *data, size_t size, bool *out_le)
{
    if (size < 2U) return false;
    if (data[0] == 0xFFU && data[1] == 0xFEU) { *out_le = true; return true; }
    if (data[0] == 0xFEU && data[1] == 0xFFU) { *out_le = false; return true; }
    return false;
}

static bool decode_id3_segment_with_bom(
    const uint8_t *data, size_t size, uint8_t enc, bool default_utf16_le, char **out_utf8, size_t *out_size)
{
    if (size == 0U) return false;
    LyricsEncodingHint hint = id3_encoding_hint(enc);
    if (enc == 1U && size >= 2U) {
        bool dummy = false;
        if (!has_utf16_bom(data, size, &dummy)) {
            // Descriptor carried the BOM; synthesize one for the body segment.
            uint8_t *with_bom = static_cast<uint8_t *>(parser_alloc(size + 2U));
            if (with_bom == nullptr) return false;
            with_bom[0] = default_utf16_le ? 0xFFU : 0xFEU;
            with_bom[1] = default_utf16_le ? 0xFEU : 0xFFU;
            memcpy(with_bom + 2U, data, size);
            const bool ok = lyrics_encoding_to_utf8(with_bom, size + 2U, hint, out_utf8, out_size);
            parser_free(with_bom);
            return ok;
        }
    }
    return lyrics_encoding_to_utf8(data, size, hint, out_utf8, out_size);
}

static void split_newline_bilingual(
    const char *utf8, size_t size, char *pool, size_t pool_cap, uint32_t *io_used,
    uint32_t *out_text_off, uint32_t *out_trans_off)
{
    *out_text_off = 0U;
    *out_trans_off = 0U;
    const char *p = utf8;
    const char *end = utf8 + size;
    while (p < end) {
        const char *line_end = p;
        while (line_end < end && *line_end != '\r' && *line_end != '\n') ++line_end;
        const uint32_t off = append_clean_text(p, line_end, pool, pool_cap, io_used);
        if (off != 0U) {
            if (*out_text_off == 0U) *out_text_off = off;
            else if (*out_trans_off == 0U && strcmp(pool + *out_text_off, pool + off) != 0) {
                *out_trans_off = off;
                break;
            }
        }
        p = line_end;
        while (p < end && (*p == '\r' || *p == '\n')) ++p;
    }
}

} // namespace

void lyrics_parsed_free(ParsedLyrics *lyrics)
{
    if (lyrics == nullptr) return;
    parser_free(lyrics->lines);
    parser_free(lyrics->text_pool);
    *lyrics = {};
}

bool lyrics_parse_lrc_bytes(
    const uint8_t *data,
    size_t size,
    LyricsEncodingHint hint,
    ParsedLyrics *out_lyrics)
{
    if (data == nullptr || size == 0U || out_lyrics == nullptr) return false;
    *out_lyrics = {};

    char *utf8 = nullptr;
    size_t utf8_size = 0U;
    if (!lyrics_encoding_to_utf8(data, size, hint, &utf8, &utf8_size)) return false;
    const bool ok = parse_utf8_lrc_document(utf8, utf8_size, out_lyrics);
    lyrics_encoding_free(utf8);
    return ok;
}

bool lyrics_parse_id3_uslt(
    const uint8_t *payload,
    size_t size,
    bool needs_unsync,
    ParsedLyrics *out_lyrics)
{
    if (payload == nullptr || size < 5U || out_lyrics == nullptr) return false;
    *out_lyrics = {};

    const uint8_t *buf = payload;
    size_t buf_size = size;
    uint8_t *deunsynced = nullptr;
    if (needs_unsync) {
        deunsynced = deunsync_copy(payload, size, &buf_size);
        if (deunsynced == nullptr || buf_size < 5U) {
            parser_free(deunsynced);
            return false;
        }
        buf = deunsynced;
    }

    const uint8_t enc = buf[0];
    if (enc > 3U) {
        parser_free(deunsynced);
        return false;
    }

    size_t cursor = 4U; // encoding(1) + language(3)
    size_t term_bytes = 1U;
    const size_t desc_len = id3_find_nul_end(buf + cursor, buf_size - cursor, enc, &term_bytes);
    bool utf16_le = true;
    (void)has_utf16_bom(buf + cursor, desc_len, &utf16_le);
    cursor += desc_len;
    if (cursor + term_bytes > buf_size) {
        parser_free(deunsynced);
        return false;
    }
    cursor += term_bytes;

    char *utf8 = nullptr;
    size_t utf8_size = 0U;
    const bool decoded = decode_id3_segment_with_bom(
        buf + cursor, buf_size - cursor, enc, utf16_le, &utf8, &utf8_size);
    parser_free(deunsynced);
    if (!decoded || utf8 == nullptr || utf8_size == 0U) {
        lyrics_encoding_free(utf8);
        return false;
    }

    const bool ok = parse_utf8_lrc_document(utf8, utf8_size, out_lyrics);
    lyrics_encoding_free(utf8);
    return ok;
}

bool lyrics_parse_id3_sylt(
    const uint8_t *payload,
    size_t size,
    bool needs_unsync,
    ParsedLyrics *out_lyrics)
{
    if (payload == nullptr || size < 7U || out_lyrics == nullptr) return false;
    *out_lyrics = {};

    const uint8_t *buf = payload;
    size_t buf_size = size;
    uint8_t *deunsynced = nullptr;
    if (needs_unsync) {
        deunsynced = deunsync_copy(payload, size, &buf_size);
        if (deunsynced == nullptr || buf_size < 7U) {
            parser_free(deunsynced);
            return false;
        }
        buf = deunsynced;
    }

    const uint8_t enc = buf[0];
    const uint8_t ts_fmt = buf[4];
    if (enc > 3U || ts_fmt != 2U) {
        parser_free(deunsynced);
        return false;
    }

    size_t cursor = 6U; // encoding(1) + language(3) + ts_fmt(1) + content_type(1)
    size_t term_bytes = 1U;
    const size_t desc_len = id3_find_nul_end(buf + cursor, buf_size - cursor, enc, &term_bytes);
    bool utf16_le = true;
    (void)has_utf16_bom(buf + cursor, desc_len, &utf16_le);
    cursor += desc_len;
    if (cursor + term_bytes > buf_size) {
        parser_free(deunsynced);
        return false;
    }
    cursor += term_bytes;

    struct SyltSegment {
        uint32_t ms = 0;
        char *text = nullptr;
        size_t text_len = 0;
        bool starts_line = false;
    };

    size_t seg_cap = 64U;
    size_t seg_count = 0U;
    SyltSegment *segs = static_cast<SyltSegment *>(parser_alloc(seg_cap * sizeof(SyltSegment)));
    if (segs == nullptr) {
        parser_free(deunsynced);
        return false;
    }

    size_t total_text_bytes = 0U;
    bool any_newline = false;
    while (cursor < buf_size) {
        const size_t seg_len = id3_find_nul_end(buf + cursor, buf_size - cursor, enc, &term_bytes);
        if (cursor + seg_len + term_bytes + 4U > buf_size) break;

        const uint8_t *seg_ptr = buf + cursor;
        cursor += seg_len + term_bytes;
        const uint32_t ts_ms = read_be32(buf + cursor);
        cursor += 4U;

        char *utf8 = nullptr;
        size_t utf8_len = 0U;
        if (seg_len > 0U) {
            (void)decode_id3_segment_with_bom(seg_ptr, seg_len, enc, utf16_le, &utf8, &utf8_len);
        }

        if (seg_count == seg_cap) {
            if (seg_cap >= kMaxLines * 4U) {
                lyrics_encoding_free(utf8);
                break;
            }
            const size_t next_cap = seg_cap * 2U;
            SyltSegment *grown = static_cast<SyltSegment *>(parser_alloc(next_cap * sizeof(SyltSegment)));
            if (grown == nullptr) {
                lyrics_encoding_free(utf8);
                break;
            }
            memcpy(grown, segs, seg_count * sizeof(SyltSegment));
            parser_free(segs);
            segs = grown;
            seg_cap = next_cap;
        }

        const bool has_nl = utf8 != nullptr && (memchr(utf8, '\n', utf8_len) != nullptr ||
                                                memchr(utf8, '\r', utf8_len) != nullptr);
        if (has_nl) any_newline = true;
        const bool leading_nl = utf8 != nullptr && utf8_len > 0U && (utf8[0] == '\n' || utf8[0] == '\r');

        segs[seg_count++] = {ts_ms, utf8, utf8_len, leading_nl};
        total_text_bytes += utf8_len + 2U;
    }
    parser_free(deunsynced);

    if (seg_count == 0U) {
        parser_free(segs);
        return false;
    }

    const size_t pool_cap = total_text_bytes + 32U;
    char *pool = static_cast<char *>(parser_alloc(pool_cap));
    RawLyricRow *rows = static_cast<RawLyricRow *>(parser_alloc(seg_count * sizeof(RawLyricRow)));
    if (pool == nullptr || rows == nullptr) {
        for (size_t i = 0U; i < seg_count; ++i) lyrics_encoding_free(segs[i].text);
        parser_free(segs);
        parser_free(pool);
        parser_free(rows);
        return false;
    }
    pool[0] = '\0';
    uint32_t pool_used = 1U;
    size_t row_used = 0U;

    if (!any_newline) {
        // Line-level SYLT without newline delimiters: each entry is one lyric line.
        for (size_t i = 0U; i < seg_count && row_used < kMaxLines; ++i) {
            uint32_t t_off = 0U, tr_off = 0U;
            if (segs[i].text != nullptr) {
                t_off = append_clean_text(segs[i].text, segs[i].text + segs[i].text_len, pool, pool_cap, &pool_used);
            }
            rows[row_used++] = {segs[i].ms, static_cast<uint32_t>(i), t_off, tr_off};
        }
    } else {
        // Syllable/newline-delimited SYLT: accumulate tokens belonging to the same line.
        char *line_buf = static_cast<char *>(parser_alloc(pool_cap));
        if (line_buf == nullptr) {
            for (size_t i = 0U; i < seg_count; ++i) lyrics_encoding_free(segs[i].text);
            parser_free(segs);
            parser_free(pool);
            parser_free(rows);
            return false;
        }
        size_t line_len = 0U;
        uint32_t line_ms = segs[0].ms;
        bool have_line = false;

        auto flush_line = [&]() {
            if (!have_line) return;
            uint32_t t_off = 0U, tr_off = 0U;
            split_newline_bilingual(line_buf, line_len, pool, pool_cap, &pool_used, &t_off, &tr_off);
            if (t_off != 0U && row_used < kMaxLines) {
                rows[row_used++] = {line_ms, static_cast<uint32_t>(row_used), t_off, tr_off};
            }
            line_len = 0U;
            have_line = false;
        };

        for (size_t i = 0U; i < seg_count; ++i) {
            const SyltSegment &seg = segs[i];
            if (seg.starts_line && have_line) {
                flush_line();
            }
            if (!have_line) {
                line_ms = seg.ms;
                have_line = true;
            }
            if (seg.text != nullptr && seg.text_len > 0U && line_len + seg.text_len < pool_cap) {
                memcpy(line_buf + line_len, seg.text, seg.text_len);
                line_len += seg.text_len;
            }
            if (seg.text != nullptr && seg.text_len > 0U &&
                (seg.text[seg.text_len - 1U] == '\n' || seg.text[seg.text_len - 1U] == '\r')) {
                flush_line();
            }
        }
        flush_line();
        parser_free(line_buf);
    }

    for (size_t i = 0U; i < seg_count; ++i) lyrics_encoding_free(segs[i].text);
    parser_free(segs);

    return finalize_bilingual_lyrics(rows, row_used, pool, pool_used, out_lyrics);
}
