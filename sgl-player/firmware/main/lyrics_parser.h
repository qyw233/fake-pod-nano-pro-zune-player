#pragma once

#include <stddef.h>
#include <stdint.h>

#include "lyrics_encoding.h"

struct ParsedLyricLine
{
    uint32_t ms = 0;
    uint32_t text_off = 0;
    uint32_t trans_off = 0; // 0 means empty (pool[0] == '\0')
};

struct ParsedLyrics
{
    uint32_t track = UINT32_MAX;
    int count = 0;
    ParsedLyricLine *lines = nullptr;
    char *text_pool = nullptr;
    uint32_t text_pool_size = 0;
};

void lyrics_parsed_free(ParsedLyrics *lyrics);

// Parse raw LRC bytes (auto-detects encoding or uses hint).
// Returns true if >= 1 synced lyric line was extracted.
bool lyrics_parse_lrc_bytes(
    const uint8_t *data,
    size_t size,
    LyricsEncodingHint hint,
    ParsedLyrics *out_lyrics);

// Parse ID3v2 USLT / ULT frame payload (starting at encoding byte).
// Extracts synced LRC lines if the embedded text contains [mm:ss...] timestamps.
bool lyrics_parse_id3_uslt(
    const uint8_t *payload,
    size_t size,
    bool needs_unsync,
    ParsedLyrics *out_lyrics);

// Parse ID3v2 SYLT / SLT frame payload (starting at encoding byte).
bool lyrics_parse_id3_sylt(
    const uint8_t *payload,
    size_t size,
    bool needs_unsync,
    ParsedLyrics *out_lyrics);
