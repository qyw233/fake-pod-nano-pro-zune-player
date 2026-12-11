#pragma once

#include <stdint.h>
#include <stddef.h>
#include "cover_format.h"

constexpr int LOCAL_DIRECTORY_PAGE_SIZE = 16;
constexpr int LOCAL_PATH_LENGTH = 512;
constexpr int LOCAL_FILE_TRACK_UNRESOLVED = -2;

struct LocalFileRow {
    char name[256];
    int track;
    bool directory;
};

struct LocalDirectoryPage {
    LocalDirectoryPage *next;
    LocalDirectoryPage *previous;
    int first;
    int count;
    LocalFileRow rows[LOCAL_DIRECTORY_PAGE_SIZE];
};

struct LocalDirectoryResult {
    uint32_t request;
    LocalDirectoryPage *page;
    bool more;
    bool error;
};

// The media worker owns card reads and cover decoding. All getters below
// are called by the SGL task, and their results last until the next update.
void local_media_start();
void local_media_request(uint32_t track, bool show_cover, bool show_lyrics);
bool local_media_poll();
const uint8_t *local_media_cover(uint32_t track, uint16_t *width, uint16_t *height,
                                  cover_pixel_format_t *format);
int local_media_lyric_count(uint32_t track);
int local_media_lyric_index(uint32_t track, int position_ms);
const char *local_media_lyric_line(uint32_t track, int index);
const char *local_media_lyric_trans(uint32_t track, int index);
bool local_media_lyric_timing(uint32_t track, int index, int *start_ms, int *end_ms, int duration_ms);
bool local_media_request_directory(const char *path, uint32_t request);
bool local_media_take_directory(LocalDirectoryResult *result);
bool local_media_remote_cover(uint32_t id, uint8_t *jpeg, size_t length);
enum class RemoteCoverResult { Pending, Ready, Failed };
RemoteCoverResult local_media_remote_cover_result(uint32_t id);
void local_media_suspend_local_artwork(bool suspend);
