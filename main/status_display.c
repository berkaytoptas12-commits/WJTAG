/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * GC9A01 status display and WiFi mode button.
 */

#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_gc9a01.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_netif_ip_addr.h"
#include "esp_timer.h"
#include "lvgl.h"

#include "DAP.h"
#include "cmsis_dap_tcp.h"
#include "jtag_bus.h"
#ifdef CONFIG_ESP_FPGA_PROGRAMMER_ENABLED
#include "fpga_programmer.h"
#endif
#include "reboot.h"
#include "status_display.h"
#include "status_ui.h"
#include "wifi.h"

#define LCD_HOST            SPI2_HOST
#define LCD_SIZE            240
#define LCD_BUF_LINES       24
#define LCD_BUF_BYTES       (LCD_SIZE * LCD_BUF_LINES * 2)

// Below the CMSIS-DAP task, so drawing never delays JTAG/SWD transfers.
#define UI_TASK_PRIORITY    1
#define UI_TASK_STACK       8192
#define UI_POLL_MS          20
#define UI_REFRESH_MS       250

#define BUTTON_HOLD_MS      1500
#define NOTICE_MS           4000
#define FPGA_RESULT_MS      60000

static const char *TAG = "display";
static esp_lcd_panel_handle_t panel;

static bool on_flush_done(esp_lcd_panel_io_handle_t io,
        esp_lcd_panel_io_event_data_t *event, void *ctx)
{
    lv_display_flush_ready(ctx);
    return false;
}

static void flush_cb(lv_display_t *display, const lv_area_t *area,
        uint8_t *pixels)
{
    // Buffers are already in panel byte order (RGB565_SWAPPED).
    if (esp_lcd_panel_draw_bitmap(panel, area->x1, area->y1, area->x2 + 1,
                area->y2 + 1, pixels) != ESP_OK)
        lv_display_flush_ready(display);    // Do not hang on a lost frame.
}

static uint32_t tick_cb(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

#ifdef CONFIG_ESP_FPGA_PROGRAMMER_ENABLED
static void collect_fpga_state(status_ui_state_t *ui)
{
    static const char *const busy_titles[] = {
        [FPGA_IDENTIFY] = "Aranıyor",
        [FPGA_DEVICE_INFO] = "Okunuyor",
        [FPGA_PROGRAM] = "Programlanıyor",
        [FPGA_VERIFY] = "Doğrulanıyor",
        [FPGA_ERASE] = "Siliniyor",
        [FPGA_PLAY] = "Çalışıyor",
        [FPGA_STREAM] = "Çalışıyor",
        [FPGA_STM32_IDENTIFY] = "Aranıyor",
        [FPGA_STM32_PROGRAM] = "Programlanıyor",
        [FPGA_STM32_VERIFY] = "Doğrulanıyor",
        [FPGA_STM32_ERASE] = "Siliniyor",
        [FPGA_XFLASH_PROGRAM] = "Flash'a yazılıyor",
        [FPGA_XFLASH_VERIFY] = "Doğrulanıyor",
    };
    static const char *const done_titles[] = {
        [FPGA_IDENTIFY] = "Aygıt bulundu",
        [FPGA_DEVICE_INFO] = "Bilgi okundu",
        [FPGA_PROGRAM] = "Programlandı",
        [FPGA_VERIFY] = "Doğrulandı",
        [FPGA_ERASE] = "Silindi",
        [FPGA_PLAY] = "Tamamlandı",
        [FPGA_STREAM] = "Tamamlandı",
        [FPGA_STM32_IDENTIFY] = "STM32 bulundu",
        [FPGA_STM32_PROGRAM] = "Programlandı",
        [FPGA_STM32_VERIFY] = "Doğrulandı",
        [FPGA_STM32_ERASE] = "Silindi",
        [FPGA_XFLASH_PROGRAM] = "Flash'a yazıldı",
        [FPGA_XFLASH_VERIFY] = "Doğrulandı",
    };
    static char code[64];
    fpga_status_t fpga;

    fpga_programmer_get_status(&fpga);
    ui->fpga_percent = fpga.percent;
    const bool stm32 = fpga.action >= FPGA_STM32_IDENTIFY &&
            fpga.action <= FPGA_STM32_ERASE;
    ui->fpga_target = fpga.state == FPGA_UPLOADING ? "Dosya" :
            stm32 ? "STM32" : "FPGA";
    if (fpga.state == FPGA_UPLOADING) {
        ui->fpga = STATUS_UI_FPGA_BUSY;
        ui->fpga_title = "Dosya alınıyor";
    } else if (fpga.state == FPGA_RUNNING) {
        ui->fpga = STATUS_UI_FPGA_BUSY;
        ui->fpga_title = busy_titles[fpga.action];
        ui->fpga_writing = fpga.action != FPGA_IDENTIFY &&
                fpga.action != FPGA_DEVICE_INFO && fpga.action != FPGA_VERIFY &&
                fpga.action != FPGA_STM32_IDENTIFY &&
                fpga.action != FPGA_STM32_VERIFY &&
                fpga.action != FPGA_XFLASH_VERIFY;
    } else if (fpga.has_result && esp_timer_get_time() - fpga.result_time <
            FPGA_RESULT_MS * 1000LL) {
        if (fpga.result.error == 0) {
            ui->fpga = STATUS_UI_FPGA_OK;
            ui->fpga_title = done_titles[fpga.action];
            if (stm32)     // The name only; the size does not fit.
                snprintf(code, sizeof(code), "%.*s",
                        (int)strcspn(fpga.result.chip, ","), fpga.result.chip);
            else if (fpga.result.idcode != 0)    // The first one of a chain.
                snprintf(code, sizeof(code), "ID %08lX",
                        (unsigned long)fpga.result.idcode);
            else
                code[0] = '\0';
        } else {
            ui->fpga = STATUS_UI_FPGA_FAILED;
            ui->fpga_title = fpga.result.text;
            snprintf(code, sizeof(code), stm32 ? "kod %d / %lX" : "kod %d / %ld",
                    fpga.result.error, (long)fpga.result.detail);
        }
        ui->fpga_text = code;
    }
}
#endif

static void collect_state(status_ui_state_t *ui)
{
    static uint32_t last_bytes;
    static int64_t last_time;
    struct wifi_ui_info wifi;
    struct cmsis_dap_tcp_status dap;

    memset(ui, 0, sizeof(*ui));
    wifi_get_ui_info(&wifi);
    ui->ap_mode = wifi.mode == WIFI_OPERATING_MODE_AP;
    ui->network_up = wifi.ip != 0 && (ui->ap_mode || wifi.connected);
    strlcpy(ui->ssid, wifi.ssid, sizeof(ui->ssid));
    strlcpy(ui->ap_password, wifi.ap_password, sizeof(ui->ap_password));
    esp_ip4_addr_t ip = { .addr = wifi.ip };
    snprintf(ui->ip, sizeof(ui->ip), IPSTR, IP2STR(&ip));
    ui->rssi = wifi.rssi;
    ui->ap_clients = wifi.ap_clients;

#ifdef CONFIG_ESP_FPGA_PROGRAMMER_ENABLED
    collect_fpga_state(ui);
#endif

    ui->service_up = cmsis_dap_get_status(1, &dap);
    ui->client_connected = dap.client_connected;
    strlcpy(ui->client_ip, dap.client_ip, sizeof(ui->client_ip));
    ui->port = dap.port;
    ui->proto = dap.debug_port == DAP_PORT_JTAG ? STATUS_UI_PROTO_JTAG :
            dap.debug_port == DAP_PORT_SWD ? STATUS_UI_PROTO_SWD :
            STATUS_UI_PROTO_NONE;

    int64_t now = esp_timer_get_time();
    if (last_time != 0 && now > last_time)
        ui->bytes_per_sec = (uint32_t)((uint64_t)(dap.total_bytes -
                last_bytes) * 1000000 / (uint64_t)(now - last_time));
    last_bytes = dap.total_bytes;
    last_time = now;
}

#if CONFIG_ESP_STATUS_DISPLAY_GPIO_BUTTON >= 0
// Acts on release: GPIO0 is the boot strapping pin, and restarting while it
// is held low could end up in the serial bootloader.
static status_ui_notice_t poll_button(bool *restart)
{
    static int64_t pressed_at;
    static int64_t notice_until;
    const bool to_ap = wifi_get_operating_mode() == WIFI_OPERATING_MODE_STA;
    const int64_t now = esp_timer_get_time();
    // No restart, and nothing in front of the progress, while an FPGA is
    // being written.
    const bool down = !jtag_bus_critical() &&
            gpio_get_level(CONFIG_ESP_STATUS_DISPLAY_GPIO_BUTTON) == 0;

    if (down) {
        if (pressed_at == 0)
            pressed_at = now;
        if (now - pressed_at >= BUTTON_HOLD_MS * 1000LL)
            return to_ap ? STATUS_UI_NOTICE_RELEASE_FOR_AP :
                    STATUS_UI_NOTICE_RELEASE_FOR_STA;
    } else if (pressed_at != 0) {
        const bool held = now - pressed_at >= BUTTON_HOLD_MS * 1000LL;
        pressed_at = 0;
        if (held) {
            if (!to_ap && !wifi_sta_is_configured()) {
                notice_until = now + NOTICE_MS * 1000LL;
            } else {
                esp_err_t err = wifi_save_operating_mode(to_ap ?
                        WIFI_OPERATING_MODE_AP : WIFI_OPERATING_MODE_STA);
                if (err == ESP_OK)
                    *restart = true;
                else
                    fprintf(stderr, "Failed to save WiFi mode: %s\n",
                            esp_err_to_name(err));
            }
        }
    }

    if (*restart)
        return STATUS_UI_NOTICE_RESTARTING;
    return now < notice_until ? STATUS_UI_NOTICE_NO_STA_CONFIG :
            STATUS_UI_NOTICE_NONE;
}
#endif

static void ui_task(void *arg)
{
    status_ui_state_t state = {0};
    int64_t next_refresh = 0;
    bool backlight_on = false;

    while (1) {
        status_ui_notice_t notice = STATUS_UI_NOTICE_NONE;
        bool restart = false;
#if CONFIG_ESP_STATUS_DISPLAY_GPIO_BUTTON >= 0
        notice = poll_button(&restart);
#endif
        int64_t now = esp_timer_get_time();
        if (now >= next_refresh || notice != state.notice) {
            if (now >= next_refresh) {
                collect_state(&state);
                next_refresh = now + UI_REFRESH_MS * 1000LL;
            }
            state.notice = notice;
            status_ui_update(&state);
        }
        lv_timer_handler();

        if (!backlight_on) {
            // The first frame is drawn: no flash of random panel memory.
            lv_refr_now(NULL);
            gpio_set_level(CONFIG_ESP_STATUS_DISPLAY_GPIO_BL, 1);
            backlight_on = true;
        }
        if (restart) {
            lv_refr_now(NULL);
            reboot();       // Does not return.
        }
        vTaskDelay(pdMS_TO_TICKS(UI_POLL_MS));
    }
}

esp_err_t status_display_start(void)
{
    const gpio_config_t backlight = {
        .pin_bit_mask = BIT64(CONFIG_ESP_STATUS_DISPLAY_GPIO_BL),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&backlight), TAG, "backlight");
    gpio_set_level(CONFIG_ESP_STATUS_DISPLAY_GPIO_BL, 0);

#if CONFIG_ESP_STATUS_DISPLAY_GPIO_BUTTON >= 0
    const gpio_config_t button = {
        .pin_bit_mask = BIT64(CONFIG_ESP_STATUS_DISPLAY_GPIO_BUTTON),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&button), TAG, "button");
#endif

    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *display = lv_display_create(LCD_SIZE, LCD_SIZE);
    void *buf1 = heap_caps_malloc(LCD_BUF_BYTES, MALLOC_CAP_DMA);
    void *buf2 = heap_caps_malloc(LCD_BUF_BYTES, MALLOC_CAP_DMA);
    if (display == NULL || buf1 == NULL || buf2 == NULL)
        return ESP_ERR_NO_MEM;

    const spi_bus_config_t bus = GC9A01_PANEL_BUS_SPI_CONFIG(
            CONFIG_ESP_STATUS_DISPLAY_GPIO_SCLK,
            CONFIG_ESP_STATUS_DISPLAY_GPIO_MOSI, LCD_BUF_BYTES);
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO),
            TAG, "SPI bus");

    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_spi_config_t io_config = GC9A01_PANEL_IO_SPI_CONFIG(
            CONFIG_ESP_STATUS_DISPLAY_GPIO_CS,
            CONFIG_ESP_STATUS_DISPLAY_GPIO_DC, on_flush_done, display);
    io_config.pclk_hz = CONFIG_ESP_STATUS_DISPLAY_SPI_MHZ * 1000 * 1000;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi(LCD_HOST, &io_config, &io),
            TAG, "panel IO");

    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = CONFIG_ESP_STATUS_DISPLAY_GPIO_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_gc9a01(io, &panel_config, &panel),
            TAG, "panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel), TAG, "panel reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel), TAG, "panel init");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(panel, true), TAG,
            "panel invert");
    // MADCTL MX|BGR (0x48), the usual GC9A01 orientation.
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(panel, true, false), TAG,
            "panel mirror");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(panel, true), TAG,
            "panel on");

    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565_SWAPPED);
    lv_display_set_buffers(display, buf1, buf2, LCD_BUF_BYTES,
            LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);
    status_ui_create();

    if (xTaskCreate(ui_task, "status_ui", UI_TASK_STACK, NULL,
                UI_TASK_PRIORITY, NULL) != pdPASS)
        return ESP_ERR_NO_MEM;
    return ESP_OK;
}
