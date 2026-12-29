/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Status screen for a round 240x240 display. LVGL only, no ESP-IDF calls, so
 * it can also be built and rendered on a PC (see test/ui).
 */
#ifndef STATUS_UI_H
#define STATUS_UI_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    STATUS_UI_PROTO_NONE = 0,
    STATUS_UI_PROTO_SWD,
    STATUS_UI_PROTO_JTAG,
} status_ui_proto_t;

typedef enum {
    STATUS_UI_NOTICE_NONE = 0,
    STATUS_UI_NOTICE_RELEASE_FOR_AP,    // Button held: release to switch.
    STATUS_UI_NOTICE_RELEASE_FOR_STA,
    STATUS_UI_NOTICE_NO_STA_CONFIG,     // Cannot switch: no credentials.
    STATUS_UI_NOTICE_RESTARTING,
} status_ui_notice_t;

typedef enum {
    STATUS_UI_FPGA_NONE = 0,
    STATUS_UI_FPGA_BUSY,
    STATUS_UI_FPGA_OK,
    STATUS_UI_FPGA_FAILED,
} status_ui_fpga_t;

typedef struct {
    bool ap_mode;
    bool network_up;        // Has an IP address.
    char ssid[33];
    char ap_password[64];
    char ip[16];
    int rssi;
    int ap_clients;
    bool service_up;        // CMSIS-DAP server is listening.
    bool client_connected;
    char client_ip[48];
    int port;
    status_ui_proto_t proto;
    uint32_t bytes_per_sec;
    status_ui_notice_t notice;
    status_ui_fpga_t fpga;
    int fpga_percent;
    bool fpga_writing;          // Power must stay on.
    const char *fpga_target;    // "FPGA" or "STM32"
    const char *fpga_title;     // One or two short words.
    const char *fpga_text;
} status_ui_state_t;

// Create the widgets on the active screen.
void status_ui_create(void);
// Redraws only what changed. Call from the LVGL task.
void status_ui_update(const status_ui_state_t *state);

#endif // STATUS_UI_H
