/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_partition.h"
#include "esp_timer.h"

#include "fpga_programmer.h"
#include "jtag_bus.h"

#define TASK_STACK      6144
#define TASK_PRIORITY   4
#define TASK_CORE       0       // WiFi runs on core 1.
#define ERASE_CHUNK     0x10000 // Much faster than 4 KB sectors.
#define LOG_SIZE        12288

static const char *TAG = "fpga";
static const esp_partition_t *partition;
static const uint8_t *image;    // The whole partition, or NULL while uploading.
static esp_partition_mmap_handle_t image_handle;
static SemaphoreHandle_t lock;  // Guards status and the log.
static fpga_status_t status;
static char *log_buf;
static size_t log_len;

static size_t upload_size, upload_pos, upload_erased;

void fpga_programmer_get_status(fpga_status_t *out)
{
    if (lock == NULL) {
        memset(out, 0, sizeof(*out));
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    *out = status;
    xSemaphoreGive(lock);
}

// Only one of upload and action can leave the idle state.
static bool enter_state(fpga_state_t state)
{
    if (lock == NULL)
        return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool ok = status.state == FPGA_IDLE;
    if (ok) {
        status.state = state;
        status.percent = 0;
    }
    xSemaphoreGive(lock);
    return ok;
}

// A new mapping after each upload, so that no cached data of the previous file
// can be read.
static void unmap_image(void)
{
    if (image != NULL)
        esp_partition_munmap(image_handle);
    image = NULL;
}

static esp_err_t map_image(void)
{
    const void *mapped;
    ESP_RETURN_ON_ERROR(esp_partition_mmap(partition, 0, partition->size,
                ESP_PARTITION_MMAP_DATA, &mapped, &image_handle), TAG, "mmap");
    image = mapped;
    return ESP_OK;
}

// Reads the whole file: takes about a second.
static void check_image(void)
{
    size_t size = 0;
    uint32_t idcode = 0, mask;
    const bool valid = image != NULL &&
            directc_check_image(image, partition->size, &size);
    if (valid)
        directc_image_idcode(image, &idcode, &mask);

    xSemaphoreTake(lock, portMAX_DELAY);
    status.image_valid = valid;
    status.image_size = size;
    status.image_idcode = idcode;
    xSemaphoreGive(lock);
}

esp_err_t fpga_programmer_init(void)
{
    partition = esp_partition_find_first(0x40, 0x00, "bitstream");
    if (partition == NULL)
        return ESP_ERR_NOT_FOUND;

    ESP_RETURN_ON_ERROR(map_image(), TAG, "mmap");
    log_buf = malloc(LOG_SIZE);
    SemaphoreHandle_t mutex = xSemaphoreCreateMutex();
    if (log_buf == NULL || mutex == NULL)
        return ESP_ERR_NO_MEM;
    status.image_max = partition->size;
    lock = mutex;
    check_image();
    printf("Bitstream storage: %u KB, %s.\n", (unsigned)(partition->size / 1024),
            status.image_valid ? "file present" : "no valid file");
    return ESP_OK;
}

// --- Upload ---------------------------------------------------------------

esp_err_t fpga_upload_begin(size_t size)
{
    if (partition == NULL)
        return ESP_ERR_INVALID_STATE;
    if (size == 0 || size > partition->size)
        return ESP_ERR_INVALID_SIZE;
    if (!enter_state(FPGA_UPLOADING))
        return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(lock, portMAX_DELAY);
    status.image_valid = false;
    status.has_result = false;
    xSemaphoreGive(lock);
    unmap_image();
    upload_size = size;
    upload_pos = upload_erased = 0;
    return ESP_OK;
}

esp_err_t fpga_upload_write(const void *data, size_t len)
{
    if (len > upload_size - upload_pos)
        return ESP_ERR_INVALID_SIZE;
    while (upload_erased < upload_pos + len) {
        ESP_RETURN_ON_ERROR(esp_partition_erase_range(partition, upload_erased,
                    ERASE_CHUNK), TAG, "erase");
        upload_erased += ERASE_CHUNK;
    }
    ESP_RETURN_ON_ERROR(esp_partition_write(partition, upload_pos, data, len),
            TAG, "write");
    upload_pos += len;

    xSemaphoreTake(lock, portMAX_DELAY);
    status.percent = (int)((uint64_t)upload_pos * 100 / upload_size);
    xSemaphoreGive(lock);
    return ESP_OK;
}

esp_err_t fpga_upload_end(void)
{
    // An interrupted upload fails the CRC check like any damaged file, and
    // so does a file with extra bytes.
    if (map_image() == ESP_OK && upload_pos == upload_size)
        check_image();

    xSemaphoreTake(lock, portMAX_DELAY);
    if (status.image_size != upload_size)
        status.image_valid = false;
    const bool valid = status.image_valid;
    status.state = FPGA_IDLE;
    xSemaphoreGive(lock);
    return valid ? ESP_OK : ESP_ERR_INVALID_CRC;
}

// --- Actions --------------------------------------------------------------

static void on_log(void *ctx, const char *text)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    for (; *text != '\0' && log_len < LOG_SIZE; text++)
        if (*text != '\r')
            log_buf[log_len++] = *text;
    xSemaphoreGive(lock);
}

static void on_progress(void *ctx, int percent)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    status.percent = percent;
    xSemaphoreGive(lock);
}

static void action_task(void *arg)
{
    static const directc_callbacks_t callbacks = {
        .log = on_log,
        .progress = on_progress,
    };
    const directc_action_t action = (directc_action_t)(intptr_t)arg;
    const int64_t start = esp_timer_get_time();
    const directc_result_t result = directc_run(action, image,
            status.image_size, &callbacks);
    const int64_t end = esp_timer_get_time();

    printf("FPGA action %d: error %d, detail %u, IDCODE %08lX, %lld ms.\n",
            action, result.error, result.detail, (unsigned long)result.idcode,
            (end - start) / 1000);
    xSemaphoreTake(lock, portMAX_DELAY);
    status.result = result;
    status.result_time = end;
    status.has_result = true;
    if (result.error == 0)
        status.percent = 100;
    status.state = FPGA_IDLE;
    xSemaphoreGive(lock);
    jtag_bus_release();
    vTaskDelete(NULL);
}

esp_err_t fpga_start(directc_action_t action)
{
    if (!enter_state(FPGA_RUNNING))
        return ESP_ERR_INVALID_STATE;

    esp_err_t err = ESP_OK;
    if (action != DIRECTC_IDENTIFY && (!status.image_valid || image == NULL))
        err = ESP_ERR_NOT_FOUND;
    else if (!jtag_bus_acquire())
        err = ESP_ERR_NOT_ALLOWED;
    else {
        xSemaphoreTake(lock, portMAX_DELAY);
        status.action = action;
        status.has_result = false;
        log_len = 0;
        xSemaphoreGive(lock);
        jtag_bus_set_critical(true);
        if (xTaskCreatePinnedToCore(action_task, "fpga", TASK_STACK,
                    (void *)(intptr_t)action, TASK_PRIORITY, NULL,
                    TASK_CORE) != pdPASS) {
            jtag_bus_release();
            err = ESP_ERR_NO_MEM;
        }
    }
    if (err != ESP_OK) {
        xSemaphoreTake(lock, portMAX_DELAY);
        status.state = FPGA_IDLE;
        xSemaphoreGive(lock);
    }
    return err;
}

size_t fpga_log_read(size_t offset, char *buf, size_t size)
{
    if (lock == NULL)
        return 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    size_t len = offset < log_len ? log_len - offset : 0;
    if (len > size)
        len = size;
    memcpy(buf, log_buf + offset, len);
    xSemaphoreGive(lock);
    return len;
}
