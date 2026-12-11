#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "album_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MUSIC_INDEX_GROUPS = 27,
    MUSIC_INDEX_TOP = 104,
    MUSIC_INDEX_HEADER_H = 36,
    MUSIC_INDEX_LIST_ROW_H = 88,
    MUSIC_INDEX_CONTENT_W = 436,
    MUSIC_INDEX_RAIL_X = 424,
    MUSIC_INDEX_RAIL_TOP = 134,
    MUSIC_INDEX_RAIL_H = 326,
    MUSIC_SEARCH_BUTTON_X = 328,
    MUSIC_SEARCH_BUTTON_Y = 396,
    MUSIC_SEARCH_BUTTON_W = 112,
    MUSIC_SEARCH_BUTTON_H = 44,
};

typedef struct {
    uint32_t first[MUSIC_INDEX_GROUPS + 1];
    int y[MUSIC_INDEX_GROUPS + 1];
    uint32_t mask;
} music_index_groups_t;

bool local_letter_index_enabled(void);
void local_toggle_letter_index(void);
void music_index_release(void);
bool music_index_step(void);
const music_index_groups_t *music_index_groups(int tab);
int music_index_item(int tab, uint32_t position);
int music_index_item_y(int tab, int item);
int music_index_artist_albums(int artist);

enum {
    MUSIC_SEARCH_BACKSPACE = 10,
    MUSIC_SEARCH_CLEAR,
};

void music_search_clear(void);
void music_search_input(int input);
bool music_search_step(void);
const char *music_search_query(void);
bool music_search_pending(void);
int music_search_count(void);
int music_search_track(int position);

#ifdef __cplusplus
}
#endif
