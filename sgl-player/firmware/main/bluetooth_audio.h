#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "cover_format.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { BT_AUDIO_OFF, BT_AUDIO_RECEIVE, BT_AUDIO_SEND };
enum { BT_AUDIO_IDLE, BT_AUDIO_STARTING, BT_AUDIO_WAITING, BT_AUDIO_CONNECTING,
       BT_AUDIO_CONNECTED, BT_AUDIO_STREAMING, BT_AUDIO_ERROR };
enum { BT_AUDIO_PLAY_PAUSE, BT_AUDIO_PREVIOUS, BT_AUDIO_NEXT };
enum { BT_CODEC_UNKNOWN, BT_CODEC_SBC, BT_CODEC_LDAC, BT_CODEC_APTX, BT_CODEC_APTX_HD, BT_CODEC_APTX_LL, BT_CODEC_AAC };
enum { BT_AUDIO_MAX_PEERS = 8 };

typedef struct {
    uint32_t revision;
    uint8_t mode;
    uint8_t state;
    bool remote_playing;
    bool remote_controls;
    uint8_t peer_count;
    uint8_t codec;
    uint32_t sample_rate;
    uint32_t position_ms;
    uint32_t duration_ms;
    char title[96];
    char artist[72];
    char device[52];
    char peers[BT_AUDIO_MAX_PEERS][52];
} bt_audio_info_t;

bool bt_audio_select(int mode);
void bt_audio_info(bt_audio_info_t *info);
void bt_audio_connect(int index);
void bt_audio_scan(void);
void bt_audio_remote(int command);
void bt_audio_volume(int percent);
bool bt_audio_blocks_local(void);
const uint8_t *bt_audio_cover(uint16_t *width, uint16_t *height, cover_pixel_format_t *format);

#ifdef __cplusplus
}
#endif
