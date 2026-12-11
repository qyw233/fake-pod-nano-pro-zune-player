#include <stdio.h>

#include "app.h"
#include "local_player.h"
#include "model.h"
#include "music_ui_fonts.h"
#include "ui.h"
#include "usb_mode.h"
#include "usb_ui_fonts.inc"

#define USB_ORANGE sgl_rgb(250, 104, 0)
#define USB_BLACK sgl_rgb(0, 0, 0)

enum { USB_LIST_TOP = 92, USB_ROW_HEIGHT = 82 };

static const char *mode_label(usb_mode_t mode)
{
    static const char *const labels[] = { "local playback", "storage", "sound card" };
    return labels[mode];
}

static void stroke(sgl_surf_t *s, sgl_area_t *a, int x, int y, int x2, int y2, sgl_color_t color)
{
    ui_segment(s, a, x, y, x2, y2, 2, color);
}

static void usb_icon(sgl_surf_t *s, sgl_area_t *a, int x, int y)
{
    const sgl_color_t c = USB_ORANGE;
    stroke(s, a, x + 10, y + 2, x + 10, y + 15, c);
    stroke(s, a, x + 10, y + 9, x + 15, y + 6, c);
    stroke(s, a, x + 10, y + 12, x + 6, y + 9, c);
    ui_ring(s, a, x + 10, y + 17, 3, 2, c);
    ui_ring(s, a, x + 5, y + 7, 2, 1, c);
    ui_fill(s, a, x + 15, y + 4, 3, 3, c);
}

static void mic_icon(sgl_surf_t *s, sgl_area_t *a, int x, int y, sgl_color_t color)
{
    ui_frame(s, a, x + 8, y + 2, 8, 12, 2, color);
    stroke(s, a, x + 5, y + 12, x + 5, y + 15, color);
    stroke(s, a, x + 5, y + 15, x + 8, y + 18, color);
    stroke(s, a, x + 8, y + 18, x + 16, y + 18, color);
    stroke(s, a, x + 16, y + 18, x + 19, y + 15, color);
    stroke(s, a, x + 19, y + 15, x + 19, y + 12, color);
    stroke(s, a, x + 12, y + 18, x + 12, y + 23, color);
}

static void page(sgl_surf_t *s, sgl_area_t *a, const usb_mode_info_t *usb, const char *title)
{
    char clock[8] = "--:--", battery[5] = "--%";
    int hh, mm;
    const int percent = local_battery_percent();
    if (app_clock(&hh, &mm)) snprintf(clock, sizeof(clock), "%02d:%02d", hh, mm);
    if (percent >= 0 && percent <= 100) snprintf(battery, sizeof(battery), "%d%%", percent);
    ui_fill(s, a, 0, 0, 460, 460, USB_BLACK);
    ui_text(s, a, 20, 8, 22, &music_font16, C_STATUS, clock, 0);
    ui_text_right(s, a, usb->charging ? 423 : 440, 8, 22, &music_font16, C_STATUS, battery, 0);
    if (usb->charging) {
        stroke(s, a, 435, 9, 430, 17, USB_ORANGE);
        stroke(s, a, 430, 17, 437, 17, USB_ORANGE);
        stroke(s, a, 437, 17, 431, 25, USB_ORANGE);
    }
    if (usb->connected && !usb->ejected) {
        const char *label = "usb connected";
        const int x = (460 - 28 - ui_text_width(&music_font14, label, 0)) / 2;
        usb_icon(s, a, x, 10);
        ui_text(s, a, x + 28, 9, 22, &music_font14, USB_ORANGE, label, 0);
    }
    ui_icon_chevron(s, a, 22, 30 + 12, 14, 28, C_WHITE);
    ui_text(s, a, 56, 24, 64, &usb_font46, C_WHITE, title, -1.5f);
    const int right = 62 + ui_text_width(&usb_font46, title, -1.5f);
    hit_add(A_BACK, 0, 0, 0, 24, sgl_max(210, right), 64);
}

static void title(sgl_surf_t *s, sgl_area_t *a, usb_mode_t mode)
{
    const sgl_font_t *font = mode == USB_STORAGE ? &usb_font60 : &usb_font52;
    ui_text(s, a, 20, 88, mode == USB_STORAGE ? 60 : 52, font, C_WHITE, mode_label(mode), -2);
}

static void button(sgl_surf_t *s, sgl_area_t *a, const char *label, int action, int arg, bool hold)
{
    const int x = 20, w = 420, y = hold ? 368 : 390, h = hold ? 68 : 56;
    if (hold && action) {
        const int filled = (w - 4) * (int)app_usb_hold_progress() / 100;
        if (filled) ui_fill(s, a, x + 2, y + 2, filled, h - 4, USB_ORANGE);
    }
    ui_frame(s, a, x, y, w, h, 2, action ? C_WHITE : C_BOX);
    ui_text_center(s, a, 230, y, h, hold ? &usb_font22_bold : &usb_font20,
                   action ? C_WHITE : C_GRAY, label, 0);
    if (action) {
        hit_add(hold ? A_USB_HOLD_HINT : action, arg, 0, x, y, w, h);
        if (hold) hit_lp(action);
    }
}

static void toggle(sgl_surf_t *s, sgl_area_t *a, int y, bool enabled)
{
    if (enabled) ui_fill(s, a, 364, y + 22, 76, 34, USB_ORANGE);
    else ui_frame(s, a, 364, y + 22, 76, 34, 2, C_BOX);
    ui_fill(s, a, enabled ? 428 : 362, y + 16, 14, 44, C_WHITE);
}

static void row(sgl_surf_t *s, sgl_area_t *a, int y, const char *name, const char *detail,
                int action, int arg, int checked, sgl_color_t color)
{
    if (app_pressed_is(action, arg) && action) ui_fill_alpha(s, a, 0, y, 460, USB_ROW_HEIGHT, C_WHITE, 34);
    ui_text(s, a, 20, y + 14, 35, &usb_font26, color, name, 0);
    ui_text_clip(s, a, 20, y + 49, 20, &usb_font15, C_GRAY, detail, 0, checked >= 0 ? 330 : 398);
    if (checked >= 0) toggle(s, a, y, checked != 0);
    else if (action) ui_icon_chevron_right(s, a, 434, y + 30, 4, 10, C_GRAY);
    if (action) hit_add(action, arg, 0, 0, y, 460, USB_ROW_HEIGHT);
}

static int begin_list(int content)
{
    const int scroll = app_scroll_clamp(USB_LIST_TOP, 460, content);
    hit_clip_set(USB_LIST_TOP, 460);
    ui_clip(0, USB_LIST_TOP, 460, 460 - USB_LIST_TOP);
    return USB_LIST_TOP - scroll;
}

static void end_list(sgl_surf_t *s, sgl_area_t *a, int content, int first_y)
{
    ui_clip_off();
    hit_clip_set(0, 460);
    const int height = 460 - USB_LIST_TOP;
    if (content > height) {
        const int thumb = height * height / content;
        ui_fill(s, a, 455, USB_LIST_TOP + (USB_LIST_TOP - first_y) * height / content,
                3, thumb, USB_ORANGE);
    }
}

static void level(sgl_surf_t *s, sgl_area_t *a, int x, int y, int w, int h, unsigned value)
{
    ui_fill(s, a, x, y, w, h, C_ROW);
    if (value) ui_fill(s, a, x, y, w * (int)sgl_min(128U, value) / 128, h, USB_ORANGE);
    for (int tick = 8; tick < w; tick += 10) ui_fill(s, a, x + tick, y, 2, h, USB_BLACK);
}

static void activity(sgl_surf_t *s, sgl_area_t *a, int x, int bottom)
{
    for (int i = 0; i < 4; ++i) {
        const unsigned phase = (app_anim_ms() / 30 + i * 11) % 46;
        const int h = 5 + (int)sgl_min(phase, 46 - phase);
        ui_fill(s, a, x + i * 8, bottom - h, 5, h, USB_ORANGE);
    }
}

static void storage_status(sgl_surf_t *s, sgl_area_t *a, const usb_mode_info_t *usb)
{
    char metric[48];
    title(s, a, USB_STORAGE);
    char connection[64];
    if (!usb->connected) snprintf(connection, sizeof(connection), "waiting for computer");
    else snprintf(connection, sizeof(connection), "connected to computer · %s%s",
                  usb->high_speed ? "usb 2.0" : "usb full speed", usb->charging ? " · charging" : "");
    ui_text(s, a, 22, 158, 20, &usb_font15, C_GRAY, connection, 0);
    if (usb->error) {
        ui_text(s, a, 22, 200, 45, &usb_font26, C_GRAY, usb->error, 0);
    } else if (usb->busy) {
        const unsigned tenths = (usb->transfer_rate + 50000) / 100000;
        snprintf(metric, sizeof(metric), "%u.%u", tenths / 10, tenths % 10);
        ui_text(s, a, 22, 196, 76, &usb_font76, USB_ORANGE, metric, -3);
        const int x = 34 + ui_text_width(&usb_font76, metric, -3);
        ui_text(s, a, x, 239, 30, &music_font22, C_GRAY, "MB/s", 0);
        activity(s, a, 411, 262);
        snprintf(metric, sizeof(metric), "%s · %llu MB", usb->writing ? "writing" : "reading",
                 (unsigned long long)usb->transfer_bytes / 1000000);
        ui_text(s, a, 22, 277, 22, &music_font16, C_GRAY, metric, 0);
    } else {
        ui_text(s, a, 22, 196, 56, &usb_font56, C_GRAY, "ready", -2);
        ui_text(s, a, 22, 262, 22, &music_font16, C_GRAY,
                usb->connected ? "no transfer · waiting for the computer" : "flip the plug if only a serial port appears", 0);
    }
    if (usb->capacity) {
        ui_text(s, a, 20, 324, 20, &music_font14, C_GRAY, "TF card", 0);
        const uint64_t total = usb->volume_bytes ? usb->volume_bytes : usb->capacity;
        const unsigned tenths = (unsigned)(total / 100000000);
        if (usb->volume_bytes) {
            const unsigned free_tenths = (unsigned)(usb->free_bytes / 100000000);
            snprintf(metric, sizeof(metric), "%u.%u GB free of %u.%u GB", free_tenths / 10, free_tenths % 10,
                     tenths / 10, tenths % 10);
        } else snprintf(metric, sizeof(metric), "%u.%u GB", tenths / 10, tenths % 10);
        ui_text_right(s, a, 440, 324, 20, &music_font14, USB_ORANGE, metric, 0);
        ui_fill(s, a, 20, 352, 420, 10, C_ROW);
        if (usb->volume_bytes && usb->free_bytes < usb->volume_bytes)
            ui_fill(s, a, 20, 352, (int)(420 * (usb->volume_bytes - usb->free_bytes) / usb->volume_bytes), 10, USB_ORANGE);
    }
}

static void format_volume(char *out, size_t size, int half_db)
{
    const int abs_db = half_db < 0 ? -half_db : half_db;
    snprintf(out, size, "%s%d.%d dB", half_db < 0 ? "−" : "", abs_db / 2, (abs_db % 2) * 5);
}

static void dac_status(sgl_surf_t *s, sgl_area_t *a, const usb_mode_info_t *usb)
{
    char label[64], db[18];
    title(s, a, USB_DAC);
    if (usb->sample_rate) snprintf(label, sizeof(label), "24-bit / %lu kHz", (unsigned long)usb->sample_rate / 1000);
    else snprintf(label, sizeof(label), "waiting for audio");
    ui_text(s, a, 22, 156, 41, &usb_font30, usb->sample_rate ? C_WHITE : C_GRAY, label, -1);
    const char *detail = usb->sample_rate ? "high-res · class 2" : usb->connected ?
        "nothing is playing on the computer" : "flip the plug if only a serial port appears";
    ui_text(s, a, 22, 196, 20, &music_font14, C_GRAY, usb->error ? usb->error : detail, 0);
    ui_text(s, a, 22, 215, 22, &music_font14, C_GRAY, "L", 0);
    ui_text(s, a, 22, 243, 22, &music_font14, C_GRAY, "R", 0);
    level(s, a, 44, 220, 396, 12, usb->peak_left);
    level(s, a, 44, 248, 396, 12, usb->peak_right);
    mic_icon(s, a, 22, 285, C_GRAY);
    ui_text(s, a, 56, 284, 27, &usb_font20, C_GRAY, "microphone", 0);
    ui_text_right(s, a, 440, 284, 27, &usb_font20, C_GRAY, "off", 0);
    level(s, a, 22, 319, 418, 8, 0);
    format_volume(db, sizeof(db), usb->volume_half_db);
    snprintf(label, sizeof(label), "volume %s%s", db, usb->host_volume ? " · follows computer" : "");
    ui_text(s, a, 22, 354, 20, &usb_font15, C_GRAY, label, 0);
}

static void eject_status(sgl_surf_t *s, sgl_area_t *a, const usb_mode_info_t *usb)
{
    title(s, a, USB_STORAGE);
    if (usb->returning && !usb->library_done) {
        ui_text(s, a, 22, 160, 48, &usb_font44, C_WHITE, "ejecting…", -1);
        ui_text(s, a, 22, 222, 22, &music_font16, C_GRAY,
                usb->rescan ? "updating music library" : "loading music library", 0);
        ui_fill(s, a, 22, 262, 418, 6, C_TRACK);
        ui_fill(s, a, 22 + (int)((app_anim_ms() / 6) % 335), 262, 84, 6, USB_ORANGE);
        return;
    }
    ui_text(s, a, 22, 160, 55, &usb_font50, C_WHITE, "safe to", -1.5f);
    ui_text(s, a, 22, 215, 55, &usb_font50, C_WHITE, "unplug", -1.5f);
    if (usb->returning && usb->library_ok) {
        char summary[74];
        snprintf(summary, sizeof(summary), "%lu new songs · %lu removed · %lu total",
                 (unsigned long)usb->songs_added, (unsigned long)usb->songs_removed, (unsigned long)usb->songs_total);
        ui_text(s, a, 22, 290, 24, &music_font16, C_GRAY, usb->rescan ? "library updated" : "library loaded", 0);
        ui_text(s, a, 22, 317, 24, &music_font16, USB_ORANGE, summary, 0);
    } else {
        ui_text(s, a, 22, 290, 24, &music_font16, C_GRAY,
                usb->returning ? "library unavailable" : "storage ejected by the computer", 0);
    }
}

static void reconnect_status(sgl_surf_t *s, sgl_area_t *a, const usb_mode_info_t *usb)
{
    title(s, a, usb->target == USB_LOCAL ? USB_STORAGE : usb->target);
    ui_text(s, a, 22, 170, 51, &usb_font44, C_WHITE, "reconnecting…", -1);
    ui_text(s, a, 22, 230, 24, &music_font16, C_GRAY, "switching the player to", 0);
    ui_text(s, a, 22, 254, 24, &music_font16, C_GRAY, mode_label(usb->target), 0);
    activity(s, a, 22, 328);
}

void pg_usb(sgl_surf_t *s, sgl_area_t *a)
{
    usb_mode_info_t usb;
    usb_mode_info(&usb);
    page(s, a, &usb, "usb");
    if (usb.switching) {
        reconnect_status(s, a, &usb);
        return;
    }
    if (usb.returning || usb.ejected) eject_status(s, a, &usb);
    else if (usb.mode == USB_STORAGE) storage_status(s, a, &usb);
    else if (usb.mode == USB_DAC) dac_status(s, a, &usb);
    else {
        row(s, a, 105, "storage", "share the TF card with a computer", A_USB_MODE, USB_STORAGE, -1, C_WHITE);
        row(s, a, 187, "sound card", "play computer audio through headphones", A_USB_MODE, USB_DAC, -1, C_WHITE);
    }
    if (!usb.returning || usb.library_done) button(s, a, "options", A_USB_OPTIONS, 0, false);
}

void pg_usb_options(sgl_surf_t *s, sgl_area_t *a)
{
    static const char *const plug_labels[] = { "manual", "storage", "sound card", "last used" };
    usb_mode_info_t usb;
    usb_mode_info(&usb);
    page(s, a, &usb, "options");
    const int content = (usb.mode == USB_DAC ? 6 : 5) * USB_ROW_HEIGHT;
    const int first = begin_list(content);
    int y = first;
    if (usb.mode == USB_DAC) {
        char volume[26];
        format_volume(volume, sizeof(volume), usb.volume_half_db);
        row(s, a, y, "usb mode", "sound card · tap to change", A_USB_MODE, USB_STORAGE, -1, C_WHITE);
        y += USB_ROW_HEIGHT;
        row(s, a, y, "volume", usb.host_volume ? "follows computer" : volume, A_USB_VOLUME, 0, -1, C_WHITE);
        y += USB_ROW_HEIGHT;
        row(s, a, y, "microphone", "off", A_USB_MIC, 0, -1, C_WHITE);
        y += USB_ROW_HEIGHT;
        row(s, a, y, "driver mode", "high-res", A_USB_DRIVER, 0, -1, C_WHITE);
    } else {
        row(s, a, y, "usb mode", usb.mode == USB_STORAGE ? "storage · tap to change" : "local playback · tap to change",
            A_USB_MODE, usb.mode == USB_STORAGE ? USB_DAC : USB_STORAGE, -1, C_WHITE);
        y += USB_ROW_HEIGHT;
        row(s, a, y, "write protect", usb.read_only ? "computer can only read" : "computer can read and write",
            A_USB_READ_ONLY, !usb.read_only, usb.read_only, C_WHITE);
        y += USB_ROW_HEIGHT;
        row(s, a, y, "update library after eject", usb.rescan ? "on" : "off",
            A_USB_RESCAN, !usb.rescan, usb.rescan, C_WHITE);
    }
    y += USB_ROW_HEIGHT;
    row(s, a, y, "default mode on plug-in", plug_labels[usb.plug_mode], A_USB_PLUG_MODE, 0, -1, C_WHITE);
    if (usb.mode != USB_LOCAL) {
        y += USB_ROW_HEIGHT;
        row(s, a, y, usb.mode == USB_STORAGE ? "eject safely" : "local playback", "hold to confirm",
            A_USB_MODE, USB_LOCAL, -1, USB_ORANGE);
    } else {
        y += USB_ROW_HEIGHT;
        row(s, a, y, "sound card", "USB Audio Class 2", A_USB_MODE, USB_DAC, -1, C_WHITE);
    }
    end_list(s, a, content, first);
}

void pg_usb_confirm(sgl_surf_t *s, sgl_area_t *a, int target)
{
    usb_mode_info_t usb;
    usb_mode_info(&usb);
    const bool eject = target == USB_LOCAL && usb.mode == USB_STORAGE;
    page(s, a, &usb, usb.switching ? "usb" : eject ? "eject" : "usb mode");
    if (usb.switching) {
        reconnect_status(s, a, &usb);
        return;
    }
    if (!eject) {
        char current[45];
        snprintf(current, sizeof(current), "now: %s", mode_label(usb.mode));
        ui_text(s, a, 22, 100, 22, &music_font16, C_GRAY, current, 0);
    }
    const int y = eject ? 110 : 124;
    const char *what = eject ? "storage" : mode_label((usb_mode_t)target);
    char question[24];
    snprintf(question, sizeof(question), "%s?", what);
    ui_text(s, a, 22, y, 57, &usb_font52, C_WHITE, eject ? "eject" : "switch to", -1.5f);
    ui_text(s, a, 22, y + 57, 57, &usb_font52, C_WHITE, question, -1.5f);
    if (eject) {
        ui_text(s, a, 22, 250, 22, &usb_font15, C_GRAY, usb.rescan ?
                "the player will update its music library," : "the player will load the saved music library,", 0);
        ui_text(s, a, 22, 273, 22, &usb_font15, C_GRAY, "then it is safe to unplug.", 0);
    } else {
        const char *line = target == USB_DAC ? "the computer will use the player as a sound card." :
            target == USB_STORAGE ? "the computer will see the TF card as a USB drive." :
            "USB audio stops and the player restarts.";
        ui_text(s, a, 22, 262, 22, &usb_font15, C_GRAY, line, 0);
    }
    const char *hint = usb.switch_failed ? "could not switch · try again" : usb.busy ? "a transfer is running." :
        !usb.can_leave ? "safely eject the disk on the computer first." : eject ? "no transfer is running." :
        "the computer reconnects the player once.";
    ui_text(s, a, 22, eject ? 296 : 285, 22, &usb_font15, USB_ORANGE, hint, 0);
    button(s, a, eject ? "hold to eject" : "hold to switch", usb.can_leave ? A_USB_HOLD : A_NONE, target, true);
}

void pg_usb_volume(sgl_surf_t *s, sgl_area_t *a)
{
    usb_mode_info_t usb;
    usb_mode_info(&usb);
    page(s, a, &usb, "volume");
    row(s, a, 96, "computer controls volume", usb.host_volume ? "on · follows the computer volume" :
        "off · set it here", A_USB_HOST_VOLUME, !usb.host_volume, usb.host_volume, C_WHITE);
    char db[18];
    format_volume(db, sizeof(db), usb.volume_half_db);
    ui_text(s, a, 20, 190, 30, &music_font22, usb.host_volume ? C_GRAY : C_WHITE, "volume", 0);
    ui_text_right(s, a, 440, 190, 30, &usb_font22, USB_ORANGE, db, 0);
    const int pos = usb.host_volume ? 420 * sgl_max(0, 190 + usb.volume_half_db) / 190 : 420 * M.volume / VOL_MAX;
    ui_fill(s, a, 20, 254, 420, 4, usb.host_volume ? C_ROW : C_TRACK);
    if (pos) ui_fill(s, a, 20, 254, pos, 4, usb.host_volume ? sgl_rgb(89, 36, 0) : USB_ORANGE);
    ui_fill(s, a, 14 + pos, 240, 12, 32, usb.host_volume ? C_BORDER : C_WHITE);
    if (!usb.host_volume) slider_add(SL_USB_VOL, 20, 234, 420, 44, 0);
    ui_text(s, a, 20, 316, 20, &music_font14, C_GRAY, "the range is the one set on the dac page.", 0);
    ui_text(s, a, 20, 336, 20, &music_font14, C_GRAY, "with the computer in control, the slider is locked.", 0);
}

void pg_usb_mic(sgl_surf_t *s, sgl_area_t *a)
{
    usb_mode_info_t usb;
    usb_mode_info(&usb);
    page(s, a, &usb, "microphone");
    row(s, a, 92, "microphone", "off · USB microphone unavailable", A_NONE, 0, 0, C_GRAY);
    ui_text(s, a, 20, 184, 23, &music_font14, C_GRAY, "source", 0);
    ui_frame(s, a, 20, 215, 150, 44, 2, C_BORDER);
    ui_frame(s, a, 180, 215, 150, 44, 2, C_BORDER);
    ui_text_center(s, a, 95, 215, 44, &usb_font20, C_GRAY, "built-in", 0);
    ui_text_center(s, a, 255, 215, 44, &usb_font20, C_GRAY, "headset", 0);
    ui_text(s, a, 20, 288, 26, &usb_font20, C_GRAY, "input gain", 0);
    ui_fill(s, a, 20, 342, 420, 4, C_ROW);
    level(s, a, 20, 366, 420, 8, 0);
    row(s, a, 392, "hear myself", "off", A_NONE, 0, 0, C_GRAY);
}

void pg_usb_driver(sgl_surf_t *s, sgl_area_t *a)
{
    usb_mode_info_t usb;
    usb_mode_info(&usb);
    page(s, a, &usb, "driver mode");
    ui_text(s, a, 20, 104, 35, &usb_font26, C_GRAY, "plug and play", 0);
    ui_text(s, a, 20, 141, 22, &music_font14, C_GRAY, "usb audio class 1 · unavailable", 0);
    ui_fill(s, a, 0, 200, 460, 108, C_ROW);
    ui_fill(s, a, 0, 200, 4, 108, USB_ORANGE);
    ui_text(s, a, 20, 212, 35, &usb_font26, USB_ORANGE, "high-res", 0);
    ui_text(s, a, 20, 249, 22, &music_font14, C_GRAY, "usb audio class 2 · 24-bit / 48 or 96 kHz", 0);
}
