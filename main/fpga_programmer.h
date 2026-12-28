/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Keeps one Libero .dat file in flash and runs DirectC on it.
 */
#ifndef FPGA_PROGRAMMER_H
#define FPGA_PROGRAMMER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "directc.h"

typedef enum {
    FPGA_IDLE,
    FPGA_UPLOADING,
    FPGA_RUNNING,
} fpga_state_t;

typedef struct {
    fpga_state_t state;
    directc_action_t action;    // Running or last action.
    int percent;                // Upload or action.
    bool image_valid;
    size_t image_size;
    size_t image_max;
    uint32_t image_idcode;
    bool has_result;            // Of the last action since boot.
    directc_result_t result;
    int64_t result_time;        // esp_timer time.
} fpga_status_t;

esp_err_t fpga_programmer_init(void);
void fpga_programmer_get_status(fpga_status_t *status);

// Upload: begin, write in order, end. Only one at a time, and not while an
// action runs (ESP_ERR_INVALID_STATE). end() returns ESP_ERR_INVALID_CRC if
// the file is damaged or not for PolarFire; it must always follow begin().
esp_err_t fpga_upload_begin(size_t size);
esp_err_t fpga_upload_write(const void *data, size_t len);
esp_err_t fpga_upload_end(void);

// Starts a task. ESP_ERR_INVALID_STATE: busy; ESP_ERR_NOT_FOUND: no valid
// image; ESP_ERR_NOT_ALLOWED: OpenOCD is connected.
esp_err_t fpga_start(directc_action_t action);

// Copies the DirectC output from the given offset. Returns the bytes copied.
size_t fpga_log_read(size_t offset, char *buf, size_t size);

#endif // FPGA_PROGRAMMER_H
