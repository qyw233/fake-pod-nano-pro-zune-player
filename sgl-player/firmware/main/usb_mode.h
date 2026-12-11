#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { USB_LOCAL, USB_STORAGE, USB_DAC } usb_mode_t;
typedef enum { USB_PLUG_MANUAL, USB_PLUG_STORAGE, USB_PLUG_DAC, USB_PLUG_LAST } usb_plug_mode_t;

typedef struct {
    usb_mode_t mode;
    bool connected;
    bool high_speed;
    bool read_only;
    bool ejected;
    bool can_leave;
    bool busy;
    bool writing;
    bool switching;
    bool switch_failed;
    bool host_volume;
    bool rescan;
    bool returning;
    bool library_done;
    bool library_ok;
    bool charging;
    usb_plug_mode_t plug_mode;
    usb_mode_t target;
    int16_t volume_half_db;
    uint32_t sample_rate;
    uint8_t peak_left, peak_right;
    uint64_t capacity;
    uint64_t free_bytes;
    uint64_t volume_bytes;
    uint64_t transfer_bytes;
    uint32_t transfer_rate;
    uint32_t songs_added, songs_removed, songs_total;
    const char *error;
} usb_mode_info_t;

void usb_mode_init(void);
usb_mode_t usb_mode_current(void);
void usb_mode_start(void);
void usb_mode_info(usb_mode_info_t *info);
void usb_mode_poll(void);
bool usb_mode_request(usb_mode_t mode);
bool usb_mode_take_request(usb_mode_t *mode);
void usb_mode_switch_failed(void);
void usb_mode_restart(usb_mode_t mode);
bool usb_mode_set_read_only(bool enabled);
bool usb_mode_set_host_volume(bool enabled);
bool usb_mode_set_rescan(bool enabled);
bool usb_mode_cycle_plug_mode(void);
bool usb_mode_returning(void);
bool usb_mode_rescan(void);
void usb_mode_library_done(bool ok, uint32_t added, uint32_t removed, uint32_t total);
void usb_mode_store_space(uint64_t free_bytes, uint64_t volume_bytes);
void usb_mode_device_volume(uint8_t volume);

#ifdef __cplusplus
}
#endif
