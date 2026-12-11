#pragma once

typedef struct {
    int lcd_cs;
    int lcd_clk;
    int lcd_data[4];
    int lcd_reset;
    int lcd_te;
    int lcd_vci_enable;
    int touch_sda;
    int touch_scl;
    int touch_reset;
} player_board_t;

extern const player_board_t player_board;
