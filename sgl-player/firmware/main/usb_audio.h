#pragma once

#include "esp_err.h"
#include "usb_mode.h"

struct tinyusb_audio_config {
    const uint8_t *full_speed;
    const uint8_t *high_speed;
};

tinyusb_audio_config usb_audio_descriptors();
esp_err_t usb_audio_start();
void usb_audio_connected(bool connected);
void usb_audio_detached();
void usb_audio_stop();
void usb_audio_info(usb_mode_info_t *info);
void usb_audio_host_volume(bool enabled);
void usb_audio_device_volume(uint8_t volume);
