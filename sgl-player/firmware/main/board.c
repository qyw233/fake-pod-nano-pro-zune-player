#include "board.h"
#include "sdkconfig.h"

const player_board_t player_board = {
    .lcd_cs = CONFIG_PLAYER_LCD_CS,
    .lcd_clk = CONFIG_PLAYER_LCD_CLK,
    .lcd_data = {
        CONFIG_PLAYER_LCD_D0, CONFIG_PLAYER_LCD_D1,
        CONFIG_PLAYER_LCD_D2, CONFIG_PLAYER_LCD_D3,
    },
    .lcd_reset = CONFIG_PLAYER_LCD_RST,
    .lcd_te = CONFIG_PLAYER_LCD_TE,
    .lcd_vci_enable = CONFIG_PLAYER_LCD_VCI_EN,
    .touch_sda = CONFIG_PLAYER_TOUCH_SDA,
    .touch_scl = CONFIG_PLAYER_TOUCH_SCL,
    .touch_reset = CONFIG_PLAYER_TOUCH_RST,
};
