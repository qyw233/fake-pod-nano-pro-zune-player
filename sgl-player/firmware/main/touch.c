#include "touch.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "app.h"
#include "board.h"
#include "local_player.h"
#include "ui.h"

enum {
    CST820_FINGER = 0x02,
    CST820_ID = 0xA7,
    I2C_TIMEOUT_MS = 5,
    CANCEL_AFTER_MS = 60,
};

static const char *TAG = "touch";
static i2c_master_dev_handle_t device;
static bool pressed;
static bool ignore_until_release;
static int last_x, last_y;
static uint32_t last_sample_ms;

esp_err_t touch_init(void)
{
    const int reset = player_board.touch_reset;
    if (reset >= 0) {
        const gpio_config_t config = {
            .pin_bit_mask = UINT64_C(1) << (unsigned)reset,
            .mode = GPIO_MODE_OUTPUT,
        };
        ESP_RETURN_ON_ERROR(gpio_config(&config), TAG, "configure CST820 reset");
        ESP_RETURN_ON_ERROR(gpio_set_level(reset, 0), TAG, "assert CST820 reset");
        vTaskDelay(pdMS_TO_TICKS(10));
        ESP_RETURN_ON_ERROR(gpio_set_level(reset, 1), TAG, "release CST820 reset");
        vTaskDelay(pdMS_TO_TICKS(80));
    }

    i2c_master_dev_handle_t candidate = NULL;
    esp_err_t err = local_touch_attach(&candidate);
    uint8_t reg = CST820_ID, id = 0;
    if (err == ESP_OK) {
        err = i2c_master_transmit_receive(candidate, &reg, 1, &id, 1, I2C_TIMEOUT_MS);
    }
    if (err != ESP_OK) {
        if (candidate != NULL) {
            local_touch_detach(&candidate);
        }
        return err;
    }
    if (id != 0xB7) {
        ESP_LOGW(TAG, "Unexpected CST820 chip ID 0x%02x", (unsigned)id);
    }
    device = candidate;
    ESP_LOGI(TAG, "CST820 ready, chip ID 0x%02x", (unsigned)id);
    return ESP_OK;
}

bool touch_read(touch_sample_t *sample)
{
    if (device == NULL) return false;
    uint8_t reg = CST820_FINGER, data[5];
    if (i2c_master_transmit_receive(device, &reg, 1, data, sizeof(data), I2C_TIMEOUT_MS) != ESP_OK) return false;
    *sample = (touch_sample_t){ .down = (data[0] & 0x0F) != 0 };
    if (!sample->down) return true;

    int x = ((data[1] & 0x0F) << 8) | data[2];
    int y = ((data[3] & 0x0F) << 8) | data[4];
#ifdef CONFIG_PLAYER_TOUCH_SWAP_XY
    int swap = x;
    x = y;
    y = swap;
#endif
    x = sgl_min(x, SCR_W - 1);
    y = sgl_min(y, SCR_H - 1);
#ifdef CONFIG_PLAYER_TOUCH_MIRROR_X
    x = SCR_W - 1 - x;
#endif
#ifdef CONFIG_PLAYER_TOUCH_MIRROR_Y
    y = SCR_H - 1 - y;
#endif
    sample->x = x;
    sample->y = y;
    return true;
}

void touch_dispatch(uint32_t now_ms, const touch_sample_t *sample)
{
    if (sample == NULL) {
        if (pressed && now_ms - last_sample_ms >= CANCEL_AFTER_MS) {
            pressed = false;
            app_input_cancel();
        }
        return;
    }
    last_sample_ms = now_ms;
    if (!sample->down) {
        ignore_until_release = false;
        if (pressed) {
            pressed = false;
            app_input_up(last_x, last_y);
        }
        return;
    }
    if (ignore_until_release) return;
    const int x = sample->x, y = sample->y;
    if (!pressed) {
        pressed = true;
        app_input_down(x, y);
    } else if (x != last_x || y != last_y) {
        app_input_move(x, y);
    }
    last_x = x;
    last_y = y;
}

void touch_cancel(void)
{
    pressed = false;
    ignore_until_release = true;
    app_input_cancel();
}
