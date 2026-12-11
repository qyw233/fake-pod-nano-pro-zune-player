#pragma once

#include <stddef.h>
#include <stdint.h>

enum class LyricsEncodingHint : uint8_t
{
    Auto = 0,
    Utf8,
    Utf16Bom,
    Utf16Be,
    Latin1,
};

enum class LyricsDetectedEncoding : uint8_t
{
    Unknown = 0,
    Utf8,
    Utf8Lossy,
    Utf16Le,
    Utf16Be,
    Gbk,
    Gb18030,
    Cp949,
    ShiftJis,
    EucJp,
    Latin1,
};

// Free buffers allocated by lyrics_encoding_* helpers.
void lyrics_encoding_free(void *ptr);

// Convert raw lyric bytes to normalized NUL-terminated UTF-8 (PSRAM on ESP32).
// Handles UTF-8 (with/without BOM and lossy recovery), UTF-16LE/BE (with/without BOM),
// GBK/GB18030 (2-byte + 4-byte Hangul/Ext CJK), CP949/EUC-KR, Shift_JIS (CP932),
// EUC-JP, and CP1252/Latin1.
bool lyrics_encoding_to_utf8(
    const uint8_t *data,
    size_t size,
    LyricsEncodingHint hint,
    char **out_utf8,
    size_t *out_size,
    LyricsDetectedEncoding *out_detected = nullptr);

const char *lyrics_encoding_name(LyricsDetectedEncoding encoding);
