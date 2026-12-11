#include "lyrics_encoding.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

namespace {

#include "text_encoding_gbk_table.inc"
#include "gb18030_table.inc"
#include "cp949_table.inc"
#include "sjis_table.inc"

void *enc_alloc(size_t bytes)
{
    if (bytes == 0U) return nullptr;
#ifdef ESP_PLATFORM
    void *mem = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (mem != nullptr) return mem;
#endif
    return malloc(bytes);
}

static size_t encode_utf8_cp(uint32_t cp, char out[4])
{
    if (cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) return 0U;
    if (cp <= 0x7FU) {
        out[0] = static_cast<char>(cp);
        return 1U;
    }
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

static uint16_t cp1252_to_unicode(uint8_t b)
{
    static constexpr uint16_t kCp1252[32] = {
        0x20ACU, 0x0081U, 0x201AU, 0x0192U, 0x201EU, 0x2026U, 0x2020U, 0x2021U,
        0x02C6U, 0x2030U, 0x0160U, 0x2039U, 0x0152U, 0x008DU, 0x017DU, 0x008FU,
        0x0090U, 0x2018U, 0x2019U, 0x201CU, 0x201DU, 0x2022U, 0x2013U, 0x2014U,
        0x02DCU, 0x2122U, 0x0161U, 0x203AU, 0x0153U, 0x009DU, 0x017EU, 0x0178U,
    };
    if (b >= 0x80U && b <= 0x9FU) return kCp1252[b - 0x80U];
    return b;
}

static uint16_t lookup_gbk(uint8_t b1, uint8_t b2)
{
    if (b1 < 0x81U || b1 > 0xFEU) return 0U;
    if (!((b2 >= 0x40U && b2 <= 0x7EU) || (b2 >= 0x80U && b2 <= 0xFEU))) return 0U;
    const size_t col = b2 <= 0x7EU ? static_cast<size_t>(b2 - 0x40U)
                                   : static_cast<size_t>(b2 - 0x41U);
    return kGbkToUnicode[b1 - 0x81U][col];
}

static uint32_t lookup_gb18030_4byte(uint8_t b1, uint8_t b2, uint8_t b3, uint8_t b4)
{
    if (b1 < 0x81U || b1 > 0xFEU || b2 < 0x30U || b2 > 0x39U ||
        b3 < 0x81U || b3 > 0xFEU || b4 < 0x30U || b4 > 0x39U) {
        return 0U;
    }
    const uint32_t lin =
        (((static_cast<uint32_t>(b1 - 0x81U) * 10U + static_cast<uint32_t>(b2 - 0x30U)) * 126U +
          static_cast<uint32_t>(b3 - 0x81U)) *
             10U +
         static_cast<uint32_t>(b4 - 0x30U));
    if (lin < 39420U) {
        size_t lo = 0U;
        size_t hi = (sizeof(kGb18030BmpRanges) / sizeof(kGb18030BmpRanges[0])) - 1U;
        while (lo + 1U < hi) {
            const size_t mid = lo + (hi - lo) / 2U;
            if (kGb18030BmpRanges[mid].lin <= lin) lo = mid;
            else hi = mid;
        }
        return static_cast<uint32_t>(kGb18030BmpRanges[lo].uni) + (lin - kGb18030BmpRanges[lo].lin);
    }
    if (lin >= 189000U && lin < 189000U + 0x100000U) {
        return 0x10000U + (lin - 189000U);
    }
    return 0U;
}

static uint16_t lookup_cp949(uint8_t b1, uint8_t b2)
{
    if (b1 < 0x81U || b1 > 0xFEU) return 0U;
    size_t col = SIZE_MAX;
    if (b2 >= 0x41U && b2 <= 0x5AU) col = static_cast<size_t>(b2 - 0x41U);
    else if (b2 >= 0x61U && b2 <= 0x7AU) col = static_cast<size_t>(26U + (b2 - 0x61U));
    else if (b2 >= 0x81U && b2 <= 0xFEU) col = static_cast<size_t>(52U + (b2 - 0x81U));
    else return 0U;
    return kCp949ToUnicode[b1 - 0x81U][col];
}

static bool is_common_hangul(uint16_t cp)
{
    size_t lo = 0U;
    size_t hi = sizeof(kCommonHangul) / sizeof(kCommonHangul[0]);
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2U;
        if (kCommonHangul[mid] == cp) return true;
        if (kCommonHangul[mid] < cp) lo = mid + 1U;
        else hi = mid;
    }
    return false;
}

static uint16_t lookup_sjis(uint8_t b1, uint8_t b2)
{
    size_t row = SIZE_MAX;
    if (b1 >= 0x81U && b1 <= 0x9FU) row = static_cast<size_t>(b1 - 0x81U);
    else if (b1 >= 0xE0U && b1 <= 0xFCU) row = static_cast<size_t>(31U + (b1 - 0xE0U));
    else return 0U;

    if (!((b2 >= 0x40U && b2 <= 0x7EU) || (b2 >= 0x80U && b2 <= 0xFCU))) return 0U;
    const size_t col = b2 <= 0x7EU ? static_cast<size_t>(b2 - 0x40U)
                                   : static_cast<size_t>(b2 - 0x41U);
    return kSjisToUnicode[row][col];
}

static uint16_t lookup_eucjp(uint8_t e1, uint8_t e2)
{
    if (e1 < 0xA1U || e1 > 0xFEU || e2 < 0xA1U || e2 > 0xFEU) return 0U;
    const uint8_t j1 = static_cast<uint8_t>(e1 - 0x80U);
    const uint8_t j2 = static_cast<uint8_t>(e2 - 0x80U);
    uint8_t s1 = static_cast<uint8_t>(((j1 - 0x21U) >> 1U) + 0x81U);
    if (s1 > 0x9FU) s1 = static_cast<uint8_t>(s1 + 0x40U);
    const uint8_t s2 = (j1 & 1U)
        ? static_cast<uint8_t>(j2 + 0x1FU + (j2 >= 0x60U ? 1U : 0U))
        : static_cast<uint8_t>(j2 + 0x7EU);
    return lookup_sjis(s1, s2);
}

static bool decode_utf8_one(
    const uint8_t *data, size_t size, size_t offset, uint32_t *cp_out, size_t *bytes_out)
{
    const uint8_t first = data[offset];
    if (first < 0x80U) {
        *cp_out = first;
        *bytes_out = 1U;
        return true;
    }
    size_t cont = 0U;
    uint32_t cp = 0U;
    uint32_t min_cp = 0U;
    if ((first & 0xE0U) == 0xC0U) {
        cont = 1U; cp = first & 0x1FU; min_cp = 0x80U;
    } else if ((first & 0xF0U) == 0xE0U) {
        cont = 2U; cp = first & 0x0FU; min_cp = 0x800U;
    } else if ((first & 0xF8U) == 0xF0U) {
        cont = 3U; cp = first & 0x07U; min_cp = 0x10000U;
    } else {
        return false;
    }
    if (offset + cont >= size) return false;
    for (size_t i = 1U; i <= cont; ++i) {
        const uint8_t b = data[offset + i];
        if ((b & 0xC0U) != 0x80U) return false;
        cp = (cp << 6U) | (b & 0x3FU);
    }
    if (cp < min_cp || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) return false;
    *cp_out = cp;
    *bytes_out = cont + 1U;
    return true;
}

static bool decode_utf16_one(
    const uint8_t *data, size_t size, size_t offset, bool le, uint32_t *cp_out, size_t *bytes_out)
{
    if (offset + 1U >= size) return false;
    auto read16 = [le](const uint8_t *p) -> uint16_t {
        return le ? static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8U))
                  : static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8U) | p[1]);
    };
    const uint16_t u1 = read16(data + offset);
    if (u1 >= 0xD800U && u1 <= 0xDBFFU) {
        if (offset + 3U >= size) return false;
        const uint16_t u2 = read16(data + offset + 2U);
        if (u2 < 0xDC00U || u2 > 0xDFFFU) return false;
        *cp_out = 0x10000U + ((static_cast<uint32_t>(u1 - 0xD800U) << 10U) | (u2 - 0xDC00U));
        *bytes_out = 4U;
        return true;
    }
    if (u1 >= 0xDC00U && u1 <= 0xDFFFU) return false;
    *cp_out = u1;
    *bytes_out = 2U;
    return true;
}

struct Utf8Stats {
    size_t ascii_count = 0;
    size_t multibyte_count = 0;
    size_t invalid_count = 0;
};

static Utf8Stats analyze_utf8(const uint8_t *data, size_t size)
{
    Utf8Stats st = {};
    size_t i = 0U;
    while (i < size) {
        uint32_t cp = 0U;
        size_t used = 0U;
        if (decode_utf8_one(data, size, i, &cp, &used)) {
            if (used == 1U) ++st.ascii_count;
            else ++st.multibyte_count;
            i += used;
        } else {
            ++st.invalid_count;
            ++i;
        }
    }
    return st;
}

static bool detect_utf16_no_bom(const uint8_t *data, size_t size, bool *out_le)
{
    if (size < 4U || (size & 1U) != 0U) return false;
    size_t zero_even = 0U;
    size_t zero_odd = 0U;
    size_t ascii_le = 0U;
    size_t ascii_be = 0U;
    const size_t pairs = size / 2U;
    for (size_t i = 0U; i < pairs; ++i) {
        const uint8_t b0 = data[i * 2U];
        const uint8_t b1 = data[i * 2U + 1U];
        if (b0 == 0U) ++zero_even;
        if (b1 == 0U) ++zero_odd;
        if (b1 == 0U && ((b0 >= 0x20U && b0 <= 0x7EU) || b0 == '\r' || b0 == '\n' || b0 == '\t')) {
            ++ascii_le;
        }
        if (b0 == 0U && ((b1 >= 0x20U && b1 <= 0x7EU) || b1 == '\r' || b1 == '\n' || b1 == '\t')) {
            ++ascii_be;
        }
    }
    // Strong alternating null pattern (e.g. LRC timestamps "[00:12.34]" in UTF-16)
    if (ascii_le >= 4U && zero_even * 4U < ascii_le) {
        *out_le = true;
        return true;
    }
    if (ascii_be >= 4U && zero_odd * 4U < ascii_be) {
        *out_le = false;
        return true;
    }
    return false;
}

static int32_t score_japanese_kana(uint16_t cp)
{
    if ((cp >= 0x3041U && cp <= 0x3096U) || cp == 0x309DU || cp == 0x309EU ||
        (cp >= 0x30A1U && cp <= 0x30FAU) || cp == 0x30FCU || cp == 0x30FBU) {
        return 8;
    }
    if (cp == 0x3001U || cp == 0x3002U || cp == 0x300CU || cp == 0x300DU ||
        cp == 0x300EU || cp == 0x300FU || cp == 0x3000U || cp == 0x3005U) {
        return 4;
    }
    return 0;
}

static int64_t score_gbk(
    const uint8_t *data, size_t size, size_t *out_invalid, size_t *out_chars, bool *out_has_4byte)
{
    int64_t score = 0;
    size_t invalid = 0U;
    size_t chars = 0U;
    bool has_4byte = false;
    size_t i = 0U;
    while (i < size) {
        const uint8_t b1 = data[i];
        if (b1 < 0x80U) {
            ++i;
            continue;
        }
        if (i + 3U < size) {
            const uint32_t cp4 = lookup_gb18030_4byte(b1, data[i + 1U], data[i + 2U], data[i + 3U]);
            if (cp4 != 0U) {
                has_4byte = true;
                ++chars;
                score += 10;
                i += 4U;
                continue;
            }
        }
        if (i + 1U >= size) {
            ++invalid;
            score -= 20;
            break;
        }
        const uint8_t b2 = data[i + 1U];
        const uint16_t cp = lookup_gbk(b1, b2);
        if (cp == 0U) {
            ++invalid;
            score -= 20;
            ++i;
            continue;
        }
        ++chars;
        // Common GB2312 Hanzi/punctuation zone vs extended GBK
        if (b1 >= 0xB0U && b1 <= 0xF7U && b2 >= 0xA1U && b2 <= 0xFEU &&
            cp >= 0x4E00U && cp <= 0x9FFFU) {
            score += 5;
        } else if (b1 >= 0xA1U && b1 <= 0xA9U && b2 >= 0xA1U && b2 <= 0xFEU) {
            // GB2312 symbols/punctuation (note: A4/A5 are Hiragana/Katakana in GBK too!)
            score += (b1 == 0xA4U || b1 == 0xA5U) ? 1 : 4;
        } else if (cp >= 0x4E00U && cp <= 0x9FFFU) {
            score += 2;
        } else if (cp >= 0xE000U && cp <= 0xF8FFU) {
            score -= 5;
        } else {
            score += 1;
        }
        i += 2U;
    }
    *out_invalid = invalid;
    *out_chars = chars;
    if (out_has_4byte != nullptr) *out_has_4byte = has_4byte;
    return score;
}

static int64_t score_cp949(const uint8_t *data, size_t size, size_t *out_invalid, size_t *out_chars)
{
    int64_t score = 0;
    size_t invalid = 0U;
    size_t chars = 0U;
    size_t i = 0U;
    while (i < size) {
        const uint8_t b1 = data[i];
        if (b1 < 0x80U) {
            ++i;
            continue;
        }
        if (i + 1U >= size) {
            ++invalid;
            score -= 20;
            break;
        }
        const uint8_t b2 = data[i + 1U];
        const uint16_t cp = lookup_cp949(b1, b2);
        if (cp == 0U) {
            ++invalid;
            score -= 20;
            ++i;
            continue;
        }
        ++chars;
        if (cp >= 0xAC00U && cp <= 0xD7AFU) {
            // Prioritize frequent modern Hangul syllables; keep rare/UHC syllables low (+1)
            // so Shift_JIS kana (0x82/0x83) and GB2312 Hanzi overlaps do not misclassify.
            score += is_common_hangul(cp) ? 7 : 1;
        } else if (cp >= 0x4E00U && cp <= 0x9FFFU) {
            score += 0;
        } else {
            score += 2;
        }
        i += 2U;
    }
    *out_invalid = invalid;
    *out_chars = chars;
    return score;
}

static int64_t score_sjis(const uint8_t *data, size_t size, size_t *out_invalid, size_t *out_chars)
{
    int64_t score = 0;
    size_t invalid = 0U;
    size_t chars = 0U;
    size_t i = 0U;
    while (i < size) {
        const uint8_t b1 = data[i];
        if (b1 < 0x80U) {
            ++i;
            continue;
        }
        if (b1 >= 0xA1U && b1 <= 0xDFU) {
            // Halfwidth katakana: valid in SJIS, but keep weight small (+1) so GBK Hanzi (+5) isn't beaten.
            ++chars;
            score += 1;
            ++i;
            continue;
        }
        if (i + 1U >= size) {
            ++invalid;
            score -= 20;
            break;
        }
        const uint8_t b2 = data[i + 1U];
        const uint16_t cp = lookup_sjis(b1, b2);
        if (cp == 0U) {
            ++invalid;
            score -= 20;
            ++i;
            continue;
        }
        ++chars;
        const int32_t kana = score_japanese_kana(cp);
        if (kana > 0) {
            score += kana;
        } else if (cp >= 0x4E00U && cp <= 0x9FFFU) {
            // JIS level 1 (0x889F..0x9872) is slightly more common than level 2
            score += (b1 >= 0x88U && b1 <= 0x98U) ? 4 : 3;
        } else {
            score += 1;
        }
        i += 2U;
    }
    *out_invalid = invalid;
    *out_chars = chars;
    return score;
}

static int64_t score_eucjp(const uint8_t *data, size_t size, size_t *out_invalid, size_t *out_chars)
{
    int64_t score = 0;
    size_t invalid = 0U;
    size_t chars = 0U;
    size_t i = 0U;
    while (i < size) {
        const uint8_t b1 = data[i];
        if (b1 < 0x80U) {
            ++i;
            continue;
        }
        if (i + 1U >= size) {
            ++invalid;
            score -= 20;
            break;
        }
        const uint8_t b2 = data[i + 1U];
        if (b1 == 0x8EU && b2 >= 0xA1U && b2 <= 0xDFU) {
            ++chars;
            score += 2;
            i += 2U;
            continue;
        }
        const uint16_t cp = lookup_eucjp(b1, b2);
        if (cp == 0U) {
            ++invalid;
            score -= 20;
            ++i;
            continue;
        }
        ++chars;
        const int32_t kana = score_japanese_kana(cp);
        if (kana > 0) {
            score += kana;
        } else if (cp >= 0x4E00U && cp <= 0x9FFFU) {
            // Slightly below GBK (+5) when there is no kana, so pure Chinese GBK wins on tie.
            score += 3;
        } else {
            score += 1;
        }
        i += 2U;
    }
    *out_invalid = invalid;
    *out_chars = chars;
    return score;
}

static LyricsDetectedEncoding detect_encoding(
    const uint8_t *data, size_t size, LyricsEncodingHint hint, size_t *out_bom_bytes)
{
    *out_bom_bytes = 0U;
    if (size >= 3U && data[0] == 0xEFU && data[1] == 0xBBU && data[2] == 0xBFU) {
        *out_bom_bytes = 3U;
        const Utf8Stats st = analyze_utf8(data + 3U, size - 3U);
        return st.invalid_count == 0U ? LyricsDetectedEncoding::Utf8 : LyricsDetectedEncoding::Utf8Lossy;
    }
    if (size >= 2U && data[0] == 0xFFU && data[1] == 0xFEU) {
        *out_bom_bytes = 2U;
        return LyricsDetectedEncoding::Utf16Le;
    }
    if (size >= 2U && data[0] == 0xFEU && data[1] == 0xFFU) {
        *out_bom_bytes = 2U;
        return LyricsDetectedEncoding::Utf16Be;
    }

    if (hint == LyricsEncodingHint::Utf16Be && (size & 1U) == 0U) {
        return LyricsDetectedEncoding::Utf16Be;
    }
    if (hint == LyricsEncodingHint::Utf16Bom) {
        bool le = true;
        if (detect_utf16_no_bom(data, size, &le)) {
            return le ? LyricsDetectedEncoding::Utf16Le : LyricsDetectedEncoding::Utf16Be;
        }
    }

    bool no_bom_le = true;
    if (detect_utf16_no_bom(data, size, &no_bom_le)) {
        return no_bom_le ? LyricsDetectedEncoding::Utf16Le : LyricsDetectedEncoding::Utf16Be;
    }

    const Utf8Stats utf8 = analyze_utf8(data, size);
    if (utf8.invalid_count == 0U) {
        return LyricsDetectedEncoding::Utf8;
    }
    // If file is overwhelmingly valid multi-byte UTF-8 with isolated bad bytes, recover lossily
    // instead of scrambling the whole text as GBK/Shift_JIS.
    if (utf8.multibyte_count > 0U && utf8.multibyte_count >= utf8.invalid_count * 6U) {
        return LyricsDetectedEncoding::Utf8Lossy;
    }

    size_t inv_gbk = 0U, ch_gbk = 0U;
    bool has_gb18030_4byte = false;
    size_t inv_cp949 = 0U, ch_cp949 = 0U;
    size_t inv_sjis = 0U, ch_sjis = 0U;
    size_t inv_euc = 0U, ch_euc = 0U;
    const int64_t s_gbk = score_gbk(data, size, &inv_gbk, &ch_gbk, &has_gb18030_4byte);
    const int64_t s_cp949 = score_cp949(data, size, &inv_cp949, &ch_cp949);
    const int64_t s_sjis = score_sjis(data, size, &inv_sjis, &ch_sjis);
    const int64_t s_euc = score_eucjp(data, size, &inv_euc, &ch_euc);

    LyricsDetectedEncoding best = LyricsDetectedEncoding::Latin1;
    int64_t best_score = 0;

    auto consider = [&](LyricsDetectedEncoding enc, int64_t sc, size_t inv, size_t ch) {
        if (ch == 0U) return;
        // Require mostly valid pairs (if Latin1 accented words exist, CJK scores stay <= 0)
        if (inv * 4U > ch) return;
        if (sc > best_score) {
            best_score = sc;
            best = enc;
        }
    };

    consider(LyricsDetectedEncoding::ShiftJis, s_sjis, inv_sjis, ch_sjis);
    consider(has_gb18030_4byte ? LyricsDetectedEncoding::Gb18030 : LyricsDetectedEncoding::Gbk,
             s_gbk, inv_gbk, ch_gbk);
    consider(LyricsDetectedEncoding::Cp949, s_cp949, inv_cp949, ch_cp949);
    consider(LyricsDetectedEncoding::EucJp, s_euc, inv_euc, ch_euc);

    if (hint == LyricsEncodingHint::Utf8 && best == LyricsDetectedEncoding::Latin1 && utf8.multibyte_count > 0U) {
        return LyricsDetectedEncoding::Utf8Lossy;
    }
    return best;
}

static size_t decode_next_codepoint(
    LyricsDetectedEncoding enc, const uint8_t *data, size_t size, size_t offset, uint32_t *cp_out)
{
    switch (enc) {
        case LyricsDetectedEncoding::Utf8:
        case LyricsDetectedEncoding::Utf8Lossy: {
            size_t used = 0U;
            if (decode_utf8_one(data, size, offset, cp_out, &used)) return used;
            *cp_out = 0xFFFD;
            return 1U;
        }
        case LyricsDetectedEncoding::Utf16Le:
        case LyricsDetectedEncoding::Utf16Be: {
            size_t used = 0U;
            if (decode_utf16_one(data, size, offset, enc == LyricsDetectedEncoding::Utf16Le, cp_out, &used)) {
                return used;
            }
            *cp_out = 0xFFFD;
            return (offset + 1U < size) ? 2U : 1U;
        }
        case LyricsDetectedEncoding::Gbk:
        case LyricsDetectedEncoding::Gb18030: {
            const uint8_t b1 = data[offset];
            if (b1 < 0x80U) { *cp_out = b1; return 1U; }
            if (offset + 3U < size) {
                const uint32_t mapped4 = lookup_gb18030_4byte(
                    b1, data[offset + 1U], data[offset + 2U], data[offset + 3U]);
                if (mapped4 != 0U) { *cp_out = mapped4; return 4U; }
            }
            if (offset + 1U < size) {
                const uint16_t mapped = lookup_gbk(b1, data[offset + 1U]);
                if (mapped != 0U) { *cp_out = mapped; return 2U; }
            }
            *cp_out = 0xFFFD;
            return 1U;
        }
        case LyricsDetectedEncoding::Cp949: {
            const uint8_t b1 = data[offset];
            if (b1 < 0x80U) { *cp_out = b1; return 1U; }
            if (offset + 1U < size) {
                const uint16_t mapped = lookup_cp949(b1, data[offset + 1U]);
                if (mapped != 0U) { *cp_out = mapped; return 2U; }
            }
            *cp_out = 0xFFFD;
            return 1U;
        }
        case LyricsDetectedEncoding::ShiftJis: {
            const uint8_t b1 = data[offset];
            if (b1 < 0x80U) { *cp_out = b1; return 1U; }
            if (b1 >= 0xA1U && b1 <= 0xDFU) { *cp_out = 0xFF61U + (b1 - 0xA1U); return 1U; }
            if (offset + 1U < size) {
                const uint16_t mapped = lookup_sjis(b1, data[offset + 1U]);
                if (mapped != 0U) { *cp_out = mapped; return 2U; }
            }
            *cp_out = 0xFFFD;
            return 1U;
        }
        case LyricsDetectedEncoding::EucJp: {
            const uint8_t b1 = data[offset];
            if (b1 < 0x80U) { *cp_out = b1; return 1U; }
            if (offset + 1U < size) {
                const uint8_t b2 = data[offset + 1U];
                if (b1 == 0x8EU && b2 >= 0xA1U && b2 <= 0xDFU) {
                    *cp_out = 0xFF61U + (b2 - 0xA1U);
                    return 2U;
                }
                const uint16_t mapped = lookup_eucjp(b1, b2);
                if (mapped != 0U) { *cp_out = mapped; return 2U; }
            }
            *cp_out = 0xFFFD;
            return 1U;
        }
        case LyricsDetectedEncoding::Latin1:
        default:
            *cp_out = cp1252_to_unicode(data[offset]);
            return 1U;
    }
}

} // namespace

void lyrics_encoding_free(void *ptr)
{
#ifdef ESP_PLATFORM
    heap_caps_free(ptr);
#else
    free(ptr);
#endif
}

bool lyrics_encoding_to_utf8(
    const uint8_t *data,
    size_t size,
    LyricsEncodingHint hint,
    char **out_utf8,
    size_t *out_size,
    LyricsDetectedEncoding *out_detected)
{
    if (out_utf8 == nullptr || out_size == nullptr) return false;
    *out_utf8 = nullptr;
    *out_size = 0U;
    if (data == nullptr || size == 0U) return false;

    size_t bom_bytes = 0U;
    const LyricsDetectedEncoding enc = detect_encoding(data, size, hint, &bom_bytes);
    if (out_detected != nullptr) *out_detected = enc;

    if (enc == LyricsDetectedEncoding::Utf8) {
        const size_t payload = size - bom_bytes;
        char *copy = static_cast<char *>(enc_alloc(payload + 1U));
        if (copy == nullptr) return false;
        if (payload > 0U) memcpy(copy, data + bom_bytes, payload);
        copy[payload] = '\0';
        *out_utf8 = copy;
        *out_size = payload;
        return true;
    }

    // Pass 1: exact UTF-8 byte count
    size_t utf8_len = 0U;
    size_t cursor = bom_bytes;
    while (cursor < size) {
        uint32_t cp = 0U;
        const size_t step = decode_next_codepoint(enc, data, size, cursor, &cp);
        char tmp[4];
        const size_t n = encode_utf8_cp(cp, tmp);
        if (utf8_len > SIZE_MAX - n - 1U) return false;
        utf8_len += n;
        cursor += step;
    }

    char *out = static_cast<char *>(enc_alloc(utf8_len + 1U));
    if (out == nullptr) return false;

    size_t write = 0U;
    cursor = bom_bytes;
    while (cursor < size) {
        uint32_t cp = 0U;
        const size_t step = decode_next_codepoint(enc, data, size, cursor, &cp);
        char tmp[4];
        const size_t n = encode_utf8_cp(cp, tmp);
        if (n > 0U && write + n <= utf8_len) {
            memcpy(out + write, tmp, n);
            write += n;
        }
        cursor += step;
    }
    out[write] = '\0';
    *out_utf8 = out;
    *out_size = write;
    return true;
}

const char *lyrics_encoding_name(LyricsDetectedEncoding encoding)
{
    switch (encoding) {
        case LyricsDetectedEncoding::Utf8: return "UTF-8";
        case LyricsDetectedEncoding::Utf8Lossy: return "UTF-8(lossy)";
        case LyricsDetectedEncoding::Utf16Le: return "UTF-16LE";
        case LyricsDetectedEncoding::Utf16Be: return "UTF-16BE";
        case LyricsDetectedEncoding::Gbk: return "GBK";
        case LyricsDetectedEncoding::Gb18030: return "GB18030";
        case LyricsDetectedEncoding::Cp949: return "CP949/EUC-KR";
        case LyricsDetectedEncoding::ShiftJis: return "Shift_JIS";
        case LyricsDetectedEncoding::EucJp: return "EUC-JP";
        case LyricsDetectedEncoding::Latin1: return "Latin1/CP1252";
        default: return "Unknown";
    }
}
