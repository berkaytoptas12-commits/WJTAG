/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Keeps one programming file in flash and runs it: a Libero .dat file with
 * DirectC, or a program compiled from SVF or STAPL with the player. SVF
 * programs that do not fit can be streamed. Firmware for an STM32 goes into
 * its flash. Everything goes over JTAG.
 */
#ifndef FPGA_PROGRAMMER_H
#define FPGA_PROGRAMMER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "jtag.h"

typedef enum {
    FPGA_IDLE,
    FPGA_UPLOADING,
    FPGA_RUNNING,
} fpga_state_t;

typedef enum {
    FPGA_FILE_NONE,
    FPGA_FILE_DAT,
    FPGA_FILE_STAPL,
    FPGA_FILE_SVF,
    FPGA_FILE_FIRMWARE,
    FPGA_FILE_XFLASH,   // For the flash beside a Xilinx FPGA.
} fpga_file_t;

typedef enum {
    FPGA_IDENTIFY,      // Any JTAG chain. Needs no file.
    FPGA_DEVICE_INFO,   // These four need a .dat file.
    FPGA_PROGRAM,
    FPGA_VERIFY,
    FPGA_ERASE,
    FPGA_PLAY,          // Needs an SVF or STAPL file.
    FPGA_STREAM,
    FPGA_STM32_IDENTIFY, // Needs no file.
    FPGA_STM32_PROGRAM,  // These two need firmware.
    FPGA_STM32_VERIFY,
    FPGA_STM32_ERASE,
    FPGA_XFLASH_PROGRAM, // These two need a file for the flash.
    FPGA_XFLASH_VERIFY,
    FPGA_ACTION_COUNT,
} fpga_action_t;

typedef struct {
    int error;          // 0: success, else a DirectC or player code.
    int32_t detail;
    uint32_t idcode;    // 0 if unknown.
    const char *text;   // In Turkish.
    char chip[64];      // Name if known, else empty.
} fpga_result_t;

typedef struct {
    fpga_state_t state;
    fpga_action_t action;       // Running or last action.
    uint32_t run;               // Counts the actions since boot.
    int percent;                // Upload or action.
    fpga_file_t file;
    size_t file_size;
    size_t file_max;
    uint32_t file_idcode;       // .dat only
    jtag_speed_t speed;         // Really used by the last action.
    bool has_result;            // Of the last action since boot.
    fpga_result_t result;
    int64_t result_time;        // esp_timer time.
    size_t stream_room;         // Bytes that fpga_stream_write() accepts now.
} fpga_status_t;

esp_err_t fpga_programmer_init(void);
void fpga_programmer_get_status(fpga_status_t *status);

// Upload: begin, write in order, end. Only one at a time, and not while an
// action runs (ESP_ERR_INVALID_STATE). end() returns ESP_ERR_INVALID_CRC if
// the file is damaged or unknown; it must always follow begin().
esp_err_t fpga_upload_begin(size_t size);
esp_err_t fpga_upload_write(const void *data, size_t len);
esp_err_t fpga_upload_end(void);

// JSON about the stored SVF/STAPL file, written by the web page.
size_t fpga_file_info(char *buf, size_t size);

// Starts a task. entry: number of the STAPL action. ESP_ERR_INVALID_STATE:
// busy; ESP_ERR_NOT_FOUND: no suitable file; ESP_ERR_NOT_ALLOWED: OpenOCD is
// connected. FPGA_STREAM then waits for data.
esp_err_t fpga_start(fpga_action_t action, uint32_t entry, jtag_speed_t speed);

// Never waits. Pieces are numbered from 0. A repeated piece is ignored, so the
// sender can try again when it got no answer. ESP_ERR_INVALID_SIZE: no room,
// ESP_ERR_INVALID_STATE: the action has ended, ESP_ERR_INVALID_ARG: a piece
// is missing.
esp_err_t fpga_stream_write(uint32_t number, const void *data, size_t len);

// Stops FPGA_PLAY, FPGA_STREAM and FPGA_XFLASH_*. The others cannot be stopped.
void fpga_cancel(void);

// Copies the output from the given offset. Returns the bytes copied.
size_t fpga_log_read(size_t offset, char *buf, size_t size);

#endif // FPGA_PROGRAMMER_H
