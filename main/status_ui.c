/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <string.h>

#include "sdkconfig.h"
#include "lvgl.h"
#include "status_ui.h"

LV_FONT_DECLARE(font_tr_14);
LV_FONT_DECLARE(font_tr_18);
LV_FONT_DECLARE(font_tr_30);

#define COLOR_BG        0x000000
#define COLOR_TEXT      0xF2F4F7
#define COLOR_MUTED     0x9AA4B2
#define COLOR_WAIT      0xF5A524    // No network yet.
#define COLOR_READY     0x3B9EFF    // Waiting for OpenOCD.
#define COLOR_ACTIVE    0x2ECC71    // OpenOCD connected, or FPGA done.
#define COLOR_ERROR     0xFF6B5E
#define COLOR_TRACK     0x2A313A

static lv_obj_t *ring;
static lv_obj_t *net_label;
static lv_obj_t *state_label;
static lv_obj_t *main_label;
static lv_obj_t *port_label;
static lv_obj_t *info1_label;
static lv_obj_t *info2_label;

static lv_obj_t *make_label(const lv_font_t *font, uint32_t color, int y,
        int width)
{
    lv_obj_t *label = lv_label_create(lv_screen_active());
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(label, width, lv_font_get_line_height(font));
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    lv_label_set_text(label, "");
    return label;
}

// Setting an unchanged text would still invalidate the area.
static void set_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0)
        lv_label_set_text(label, text);
}

static void set_accent(uint32_t color)
{
    static uint32_t current = UINT32_MAX;
    if (color == current)
        return;
    current = color;
    lv_obj_set_style_arc_color(ring, lv_color_hex(color), LV_PART_INDICATOR);
    lv_obj_set_style_text_color(state_label, lv_color_hex(color), 0);
}

static void set_ring(int percent)
{
    if (lv_arc_get_value(ring) != percent)
        lv_arc_set_value(ring, percent);
}

void status_ui_create(void)
{
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(COLOR_BG), 0);

    // Full circle normally; shows the progress while the FPGA is written.
    ring = lv_arc_create(screen);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, 236, 236);
    lv_obj_center(ring);
    lv_arc_set_rotation(ring, 270);
    lv_arc_set_bg_angles(ring, 0, 360);
    lv_arc_set_range(ring, 0, 100);
    lv_arc_set_value(ring, 100);
    lv_obj_set_style_arc_width(ring, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_width(ring, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ring, lv_color_hex(COLOR_TRACK), LV_PART_MAIN);

    // Widths follow the chord of the circle at each height.
    net_label   = make_label(&font_tr_14, COLOR_MUTED, 34, 150);
    state_label = make_label(&font_tr_30, COLOR_TEXT, 60, 206);
    main_label  = make_label(&font_tr_18, COLOR_TEXT, 103, 220);
    port_label  = make_label(&font_tr_14, COLOR_MUTED, 126, 210);
    info1_label = make_label(&font_tr_14, COLOR_TEXT, 154, 190);
    info2_label = make_label(&font_tr_14, COLOR_TEXT, 175, 166);
}

static const char *proto_name(status_ui_proto_t proto)
{
    switch (proto) {
        case STATUS_UI_PROTO_SWD:  return "SWD";
        case STATUS_UI_PROTO_JTAG: return "JTAG";
        default:                   return "Boşta";
    }
}

static bool show_notice(status_ui_notice_t notice)
{
    const char *title, *line1, *line2 = "";
    switch (notice) {
        case STATUS_UI_NOTICE_RELEASE_FOR_AP:
            title = "Bırak";
            line1 = "Kendi ağını kuracak";
            break;
        case STATUS_UI_NOTICE_RELEASE_FOR_STA:
            title = "Bırak";
            line1 = "Kayıtlı ağa bağlanacak";
            break;
        case STATUS_UI_NOTICE_NO_STA_CONFIG:
            title = "Ağ kayıtlı değil";
            line1 = "Konsola yaz:";
            line2 = "wifi \"ad\" \"parola\"";
            break;
        case STATUS_UI_NOTICE_RESTARTING:
            title = "Yeniden";
            line1 = "başlatılıyor";
            break;
        default:
            return false;
    }
    set_accent(COLOR_WAIT);
    set_ring(100);
    lv_obj_set_style_text_font(state_label,
            notice == STATUS_UI_NOTICE_NO_STA_CONFIG ? &font_tr_18 :
            &font_tr_30, 0);
    set_text(net_label, "");
    set_text(state_label, title);
    set_text(main_label, line1);
    set_text(port_label, line2);
    set_text(info1_label, "");
    set_text(info2_label, "");
    return true;
}

static void show_fpga(const status_ui_state_t *s)
{
    char buf[16];

    set_text(net_label, s->fpga_target);
    set_text(info2_label, "");
    if (s->fpga == STATUS_UI_FPGA_BUSY) {
        set_accent(COLOR_READY);
        set_ring(s->fpga_percent);
        snprintf(buf, sizeof(buf), "%%%d", s->fpga_percent);
        set_text(state_label, buf);
        set_text(main_label, s->fpga_title);
        set_text(port_label, "");
        set_text(info1_label, s->fpga_writing ? "Beslemeyi kesme" : "");
        return;
    }
    set_accent(s->fpga == STATUS_UI_FPGA_OK ? COLOR_ACTIVE : COLOR_ERROR);
    set_ring(100);
    set_text(state_label, s->fpga == STATUS_UI_FPGA_OK ? "Tamam" : "Hata");
    set_text(main_label, s->fpga_title);
    set_text(port_label, "");
    set_text(info1_label, s->fpga_text);
}

void status_ui_update(const status_ui_state_t *s)
{
    static status_ui_notice_t shown_notice = STATUS_UI_NOTICE_NONE;
    char buf[96];

    if (s->notice != STATUS_UI_NOTICE_NONE) {
        if (s->notice != shown_notice)
            show_notice(s->notice);
        shown_notice = s->notice;
        return;
    }
    if (shown_notice != STATUS_UI_NOTICE_NONE) {
        lv_obj_set_style_text_font(state_label, &font_tr_30, 0);
        shown_notice = STATUS_UI_NOTICE_NONE;
    }

    if (s->fpga != STATUS_UI_FPGA_NONE) {
        show_fpga(s);
        return;
    }
    set_ring(100);

    if (s->ap_mode)
        set_text(net_label, LV_SYMBOL_WIFI " Kendi ağı");
    else if (s->network_up) {
        snprintf(buf, sizeof(buf), LV_SYMBOL_WIFI " %d dBm", s->rssi);
        set_text(net_label, buf);
    }
    else
        set_text(net_label, LV_SYMBOL_WIFI);

    if (!s->network_up || !s->service_up) {
        set_accent(COLOR_WAIT);
        set_text(state_label, s->ap_mode ? "Açılıyor" : "Bağlanıyor");
        set_text(main_label, s->ssid);
        set_text(port_label, "");
        set_text(info1_label, "");
        set_text(info2_label, "");
        return;
    }

    set_text(main_label, s->ip);
#ifdef CONFIG_ESP_FPGA_PROGRAMMER_ENABLED
    set_text(port_label, "wjtag.local");
#else
    snprintf(buf, sizeof(buf), "port %d", s->port);
    set_text(port_label, buf);
#endif

    if (s->client_connected) {
        set_accent(COLOR_ACTIVE);
        set_text(state_label, "Bağlı");
        if (s->bytes_per_sec >= 1024)
            snprintf(buf, sizeof(buf), "%s · %lu KB/s", proto_name(s->proto),
                    (unsigned long)(s->bytes_per_sec / 1024));
        else
            snprintf(buf, sizeof(buf), "%s", proto_name(s->proto));
        set_text(info1_label, buf);
        // Dual-stack sockets report IPv4 clients as ::ffff:a.b.c.d.
        const char *ip = strrchr(s->client_ip, ':');
        set_text(info2_label, (ip && strchr(ip, '.')) ? ip + 1 : s->client_ip);
        return;
    }

    set_accent(COLOR_READY);
    set_text(state_label, "Hazır");
    if (s->ap_mode && s->ap_clients == 0) {
        // The password is hidden again once a computer has joined.
        snprintf(buf, sizeof(buf), "Ağ: %s", s->ssid);
        set_text(info1_label, buf);
        snprintf(buf, sizeof(buf), "Şifre: %s", s->ap_password);
        set_text(info2_label, buf);
    } else if (s->ap_mode) {
        snprintf(buf, sizeof(buf), "%d cihaz ağda", s->ap_clients);
        set_text(info1_label, buf);
        set_text(info2_label, "PC bekleniyor");
    } else {
        set_text(info1_label, s->ssid);
        set_text(info2_label, "PC bekleniyor");
    }
}
