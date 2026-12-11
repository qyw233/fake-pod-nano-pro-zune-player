#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#if CONFIG_PM_ENABLE
#include "esp_pm.h"
#endif
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "app.h"
#include "board.h"
#include "bluetooth_audio.h"
#include "corner_gesture.h"
#include "frame_probe.h"
#include "local_player.h"
#include "model.h"
#include "panel.h"
#include "touch.h"
#include "usb_mode.h"
#ifdef SGL_PLAYER_TF_FONTS
#include "tf_font.h"
#endif

enum {
    FRAME_INTERVAL_MS = 16,
    TOUCH_INTERVAL_MS = 5,
    INTERACTIVE_FRAME_MS = 12,
};

static const char *TAG = "player";

static bool check_board_pins(bool touch_enabled)
{
    const int outputs[] = {
        player_board.lcd_cs, player_board.lcd_clk,
        player_board.lcd_data[0], player_board.lcd_data[1],
        player_board.lcd_data[2], player_board.lcd_data[3],
        player_board.lcd_reset,
        player_board.lcd_vci_enable,
        touch_enabled ? player_board.touch_sda : -1,
        touch_enabled ? player_board.touch_scl : -1,
        touch_enabled ? player_board.touch_reset : -1,
    };
    const int te = player_board.lcd_te;
    for (size_t i = 0; i < 6; i++) {
        ESP_RETURN_ON_FALSE(outputs[i] >= 0, false, TAG,
                            "Set CO5300 wiring under 'SGL Player board' in menuconfig");
    }
    uint64_t used = 0;
    if (te >= 0) {
        ESP_RETURN_ON_FALSE(GPIO_IS_VALID_GPIO(te), false, TAG, "Invalid TE GPIO %d", te);
        used = UINT64_C(1) << (unsigned)te;
    }
    for (size_t i = 0; i < SGL_ARRAY_SIZE(outputs); i++) {
        const int pin = outputs[i];
        if (pin < 0) {
            continue;
        }
        ESP_RETURN_ON_FALSE(GPIO_IS_VALID_OUTPUT_GPIO(pin), false, TAG, "Invalid output GPIO %d", pin);
        uint64_t bit = UINT64_C(1) << (unsigned)pin;
        ESP_RETURN_ON_FALSE((used & bit) == 0, false, TAG, "GPIO %d assigned twice", pin);
        used |= bit;
    }
    return true;
}

static uint32_t uptime_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static uint32_t uptime_us(void)
{
    return (uint32_t)esp_timer_get_time();
}

void app_main(void)
{
    const uint32_t boot_start = uptime_ms();
    const bool touch_enabled = player_board.touch_sda >= 0 && player_board.touch_scl >= 0;
    if (!check_board_pins(touch_enabled)) {
        return;
    }
    const esp_err_t board_ret = local_board_init();
    if (board_ret != ESP_OK) ESP_LOGW(TAG, "Control bus unavailable: %s", esp_err_to_name(board_ret));
    ESP_ERROR_CHECK(panel_init());
    if (sgl_init() != 0 || app_init() == NULL) {
        ESP_LOGE(TAG, "Cannot initialize the SGL canvas");
        return;
    }
    app_set_boot_screen(true);
    panel_set_interactive(true);
    panel_draw();
    panel_finish_frame();
    app_frame_committed();
    int brightness = app_brightness();
    ESP_ERROR_CHECK(panel_set_brightness(brightness));
    ESP_LOGI(TAG, "Boot title shown %lu ms after app entry", (unsigned long)(uptime_ms() - boot_start));

    local_configure_power_key();
    bool touch_ready = false;
    if (touch_enabled) {
        esp_err_t err = touch_init();
        touch_ready = err == ESP_OK;
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "CST820 unavailable: %s", esp_err_to_name(err));
        }
    } else {
        ESP_LOGI(TAG, "Touch disabled until both I2C pins are configured");
    }

    const esp_err_t player_ret = local_player_start();
    if (player_ret != ESP_OK) ESP_LOGW(TAG, "Local services: %s", esp_err_to_name(player_ret));
    if (player_ret != ESP_OK && usb_mode_returning() && !local_library_scanning()) {
        usb_mode_info_t usb;
        usb_mode_info(&usb);
        if (!usb.library_done) usb_mode_library_done(false, 0, 0, 0);
    }
    model_init();
    if (usb_mode_current() != USB_LOCAL || usb_mode_returning()) app_set_usb_root();
    usb_mode_start();

    app_set_boot_screen(false);
    panel_draw();
    panel_finish_frame();
    app_frame_committed();
    if (brightness != app_brightness()) {
        brightness = app_brightness();
        ESP_ERROR_CHECK(panel_set_brightness(brightness));
    }
    ESP_LOGI(TAG, "Home frame shown %lu ms after app entry. Internal heap free: %u bytes, largest block: %u",
             (unsigned long)(uptime_ms() - boot_start),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    corner_gesture_init(touch_ready);

#if CONFIG_PM_ENABLE
    esp_pm_lock_handle_t pm_cpu_lock = NULL;
    bool pm_cpu_held = false;
    const esp_pm_config_t pm_cfg = {
        .max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
        .min_freq_mhz = 40,
#if CONFIG_FREERTOS_USE_TICKLESS_IDLE
        .light_sleep_enable = true,
#else
        .light_sleep_enable = false,
#endif
    };
    const esp_err_t pm_err = esp_pm_configure(&pm_cfg);
    if (pm_err == ESP_OK) {
        if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "sgl_active", &pm_cpu_lock) == ESP_OK) {
            esp_pm_lock_acquire(pm_cpu_lock);
            pm_cpu_held = true;
        }
        ESP_LOGI(TAG, "PM enabled: %d->%d MHz, auto light-sleep=%d",
                 pm_cfg.max_freq_mhz, pm_cfg.min_freq_mhz, (int)pm_cfg.light_sleep_enable);
    } else {
        ESP_LOGW(TAG, "PM configure skipped: %s", esp_err_to_name(pm_err));
    }
#endif

    uint32_t last_tick = uptime_ms();
    uint32_t last_frame = last_tick;
    uint32_t last_touch = last_tick;
    bool screen_on = true;
    local_set_screen_on(true);
    uint32_t corner_revision = corner_gesture_revision();
    for (;;) {
        uint32_t now = uptime_ms();
        uint32_t dt = now - last_tick;
        last_tick = now;
        sgl_tick_inc(dt);
        app_tick(dt);
        if (usb_mode_current() == USB_LOCAL)
            local_update_media(screen_on && app_view_kind() == V_NP, screen_on && M.ly);

        for (local_key_t key = local_take_key(); key != LOCAL_KEY_NONE; key = local_take_key()) {
            if (key == LOCAL_KEY_SCREEN) {
                screen_on = !screen_on;
                touch_cancel();
                local_set_screen_on(screen_on);
#if CONFIG_PM_ENABLE
                if (screen_on && pm_cpu_lock != NULL && !pm_cpu_held) {
                    esp_pm_lock_acquire(pm_cpu_lock);
                    pm_cpu_held = true;
                }
#endif
                panel_set_on(screen_on);
                if (screen_on) {
                    app_force_full();
                    panel_draw();
                    panel_finish_frame();
                    app_frame_committed();
                    brightness = app_brightness();
                    ESP_ERROR_CHECK(panel_set_brightness(brightness));
                    last_frame = uptime_ms();
                    last_touch = last_frame;
                }
            } else if (key == LOCAL_KEY_UP || key == LOCAL_KEY_DOWN) {
                const bool up = key == LOCAL_KEY_UP;
                if (screen_on) touch_cancel();
                if (local_key_mode() && usb_mode_current() == USB_LOCAL) {
                    bt_audio_info_t bt;
                    bt_audio_info(&bt);
                    if (bt.mode == BT_AUDIO_RECEIVE) {
                        bt_audio_remote(up ? BT_AUDIO_PREVIOUS : BT_AUDIO_NEXT);
                    } else if (up) pl_prev_or_restart();
                    else pl_next(1);
                    app_force_full();
                } else if (usb_mode_current() != USB_STORAGE) {
                    pl_set_volume(M.volume + (up ? 1 : -1));
                    if (screen_on) app_show_volume();
                }
            }
        }

        const bool corner_page = screen_on && app_view_kind() == V_CORNER_LEARN;
        corner_gesture_tick(now, !screen_on, corner_page && app_corner_learning() && !app_corner_resizing());
        const bool capture = corner_gesture_waiting_for_touch();
        if (touch_ready && (screen_on || capture) && now - last_touch >= TOUCH_INTERVAL_MS) {
            last_touch = now;
            touch_sample_t sample;
            const bool valid = touch_read(&sample);
            if (capture && valid) {
                const corner_id_t corner = corner_gesture_touch(now, &sample);
                if (!screen_on && corner != CORNER_NONE) app_screen_off_corner(corner);
            }
            if (screen_on) touch_dispatch(now, valid ? &sample : NULL);
        }
        if (corner_revision != corner_gesture_revision()) {
            corner_revision = corner_gesture_revision();
            if (corner_page) app_force_full();
        }
        const bool fast_frame = app_render_interactive() || app_lyric_animating();
        const unsigned frame_interval = fast_frame ? INTERACTIVE_FRAME_MS : FRAME_INTERVAL_MS;
        if (screen_on && now - last_frame >= frame_interval) {
            const uint32_t frame_period_us = (now - last_frame) * 1000U;
            last_frame = now;
            const int requested = app_brightness();
            if (requested != brightness) {
                ESP_ERROR_CHECK(panel_set_brightness(requested));
                brightness = requested;
            }
            panel_set_interactive(fast_frame);
            const uint32_t frame_t0 = uptime_us();
#ifdef SGL_PLAYER_TF_FONTS
            if (tf_font_redraw_due()) app_force_full();
#endif
            const int frame_mode = app_refresh();
            const uint32_t frame_t1 = uptime_us();
            if (frame_mode != APP_FRAME_SHIFTED) {
                /* 平移路径已经自己把整屏搬完了，这里再跑一遍只会白画一次。 */
                panel_draw();
            }
            const uint32_t frame_t2 = uptime_us();
            panel_finish_frame();
            app_frame_committed();
            const uint32_t frame_t3 = uptime_us();
            frame_probe_sample(frame_t1 - frame_t0, frame_t2 - frame_t1,
                               frame_t3 - frame_t2, frame_period_us);
        }
        frame_probe_tick();
#if CONFIG_PM_ENABLE
        if (pm_cpu_lock != NULL) {
            bt_audio_info_t bt_pm;
            bt_audio_info(&bt_pm);
            const bool need_active = screen_on || usb_mode_current() != USB_LOCAL || local_audio_hardware_active() ||
                                     local_library_scanning() || bt_pm.mode != BT_AUDIO_OFF;
            if (need_active && !pm_cpu_held) {
                esp_pm_lock_acquire(pm_cpu_lock);
                pm_cpu_held = true;
            } else if (!need_active && pm_cpu_held) {
                esp_pm_lock_release(pm_cpu_lock);
                pm_cpu_held = false;
            }
        }
#endif
        if (screen_on) {
            vTaskDelay(pdMS_TO_TICKS(1));
        } else {
            const bool corner_off_poll = corner_gesture_available() &&
                                         corner_gesture_enabled() &&
                                         corner_gesture_trained();
            vTaskDelay(pdMS_TO_TICKS(corner_off_poll ? 5 : 50));
        }
    }
}
