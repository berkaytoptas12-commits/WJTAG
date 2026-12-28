/*
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STATUS_DISPLAY_H
#define STATUS_DISPLAY_H

#include "esp_err.h"

// Initialize the GC9A01 panel and start the low-priority UI task. NVS must be
// initialized; WiFi and the CMSIS-DAP server may still be down.
esp_err_t status_display_start(void);

#endif // STATUS_DISPLAY_H
