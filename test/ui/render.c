// Renders every state of the status screen to PPM files.
#include <stdio.h>
#include <string.h>
#include "lvgl.h"
#include "status_ui.h"

#define N 240
static uint16_t fb[N * N];
static uint8_t draw_buf[N * 24 * 2];

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    // Same byte order as on the panel (RGB565_SWAPPED).
    for (int y = a->y1; y <= a->y2; y++)
        for (int x = a->x1; x <= a->x2; x++, px += 2)
            fb[y * N + x] = (uint16_t)(px[0] << 8 | px[1]);
    lv_display_flush_ready(d);
}

static uint32_t tick(void) { static uint32_t t; return t += 40; }

static void shot(const char *dir, const char *name, const status_ui_state_t *s)
{
    char path[512];
    status_ui_update(s);
    lv_refr_now(NULL);
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return; }
    fprintf(f, "P6\n%d %d\n255\n", N, N);
    for (int i = 0; i < N * N; i++) {
        int x = i % N * 2 - N + 1, y = i / N * 2 - N + 1;
        uint16_t c = x * x + y * y <= N * N ? fb[i] : 0x4208;  // Outside the glass.
        fputc((c >> 11) * 255 / 31, f);
        fputc((c >> 5 & 63) * 255 / 63, f);
        fputc((c & 31) * 255 / 31, f);
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(N, N);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565_SWAPPED);
    lv_display_set_buffers(d, draw_buf, NULL, sizeof(draw_buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush);
    status_ui_create();

    status_ui_state_t s = { .ssid = "Şirket Ağı Işık 5. Kat", .port = 4441 };
    shot(dir, "1_sta_connecting", &s);
    s.network_up = s.service_up = true; s.rssi = -61; strcpy(s.ip, "192.168.100.198");
    shot(dir, "2_sta_ready", &s);
    status_ui_state_t a = { .ap_mode = true, .network_up = true, .service_up = true,
        .ssid = "JTAG-9F3C", .ap_password = "kq8xhz4gdp", .ip = "192.168.4.1", .port = 4441 };
    shot(dir, "3_ap_ready", &a);
    a.ap_clients = 1;
    shot(dir, "4_ap_joined", &a);
    a.client_connected = true; strcpy(a.client_ip, "::FFFF:192.168.4.2"); a.proto = STATUS_UI_PROTO_JTAG;
    shot(dir, "5_client_idle", &a);
    a.proto = STATUS_UI_PROTO_SWD; a.bytes_per_sec = 215 * 1024;
    shot(dir, "6_client_transfer", &a);
    a.notice = STATUS_UI_NOTICE_NO_STA_CONFIG;
    shot(dir, "7_notice_no_config", &a);
    a.notice = STATUS_UI_NOTICE_RELEASE_FOR_STA;
    shot(dir, "8_notice_release", &a);
    a.notice = STATUS_UI_NOTICE_NONE;
    shot(dir, "9_after_notice", &a);
    status_ui_state_t f = a;
    f.client_connected = false; f.fpga = STATUS_UI_FPGA_BUSY; f.fpga_percent = 37;
    f.fpga_target = "FPGA"; f.fpga_writing = true; f.fpga_title = "Programlanıyor";
    shot(dir, "a_fpga_busy", &f);
    f.fpga = STATUS_UI_FPGA_OK; f.fpga_title = "Programlandı"; f.fpga_text = "ID 5F8131CF";
    shot(dir, "b_fpga_ok", &f);
    f.fpga = STATUS_UI_FPGA_FAILED; f.fpga_title = "Yanlış FPGA dosyası"; f.fpga_text = "kod 6 / 32772";
    shot(dir, "c_fpga_failed", &f);
    f.fpga = STATUS_UI_FPGA_OK; f.fpga_target = "STM32"; f.fpga_title = "Programlandı"; f.fpga_text = "STM32F405/407/415/417";
    shot(dir, "d_stm32_ok", &f);
    return 0;
}
