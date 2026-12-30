/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "directc.h"
#include "fpga_programmer.h"
#include "jtag_bus.h"
#include "player.h"
#include "stm32.h"
#include "xflash.h"

#define TASK_STACK      6144
#define TASK_PRIORITY   4
#define TASK_CORE       0       // WiFi runs on core 1.
#define ERASE_CHUNK     0x10000 // Much faster than 4 KB sectors.
#define LOG_SIZE        16384
#define STREAM_SIZE     49152
#define STREAM_TIMEOUT_MS 30000 // Without data. The network may be gone.

static const char *TAG = "fpga";
static const esp_partition_t *partition;
static const uint8_t *image;    // The whole partition, or NULL while uploading.
static esp_partition_mmap_handle_t image_handle;
static SemaphoreHandle_t lock;  // Guards status and the log.
static fpga_status_t status;
static char *log_buf;
static size_t log_len;

static size_t upload_size, upload_pos, upload_erased;

static StreamBufferHandle_t stream;     // Exists while FPGA_STREAM runs.
static uint32_t stream_pieces;          // Received so far.
static atomic_bool cancel;
static uint32_t action_entry;
static jtag_speed_t action_speed;

void fpga_programmer_get_status(fpga_status_t *out)
{
    if (lock == NULL) {
        memset(out, 0, sizeof(*out));
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    *out = status;
    if (stream != NULL)
        out->stream_room = xStreamBufferSpacesAvailable(stream);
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
    fpga_file_t file = FPGA_FILE_NONE;

    if (image != NULL && player_check(image, partition->size, &size)) {
        const uint8_t kind = ((const player_header_t *)image)->kind;
        file = kind == PLAYER_STAPL ? FPGA_FILE_STAPL :
                kind == PLAYER_SVF ? FPGA_FILE_SVF :
                kind == PLAYER_XFLASH ? FPGA_FILE_XFLASH : FPGA_FILE_FIRMWARE;
    } else if (image != NULL && directc_check_image(image, partition->size, &size)) {
        file = FPGA_FILE_DAT;
        directc_image_idcode(image, &idcode, &mask);
    }

    xSemaphoreTake(lock, portMAX_DELAY);
    status.file = file;
    status.file_size = size;
    status.file_idcode = idcode;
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
    status.file_max = partition->size;
    lock = mutex;
    check_image();
    printf("Bitstream storage: %u KB, %s.\n", (unsigned)(partition->size / 1024),
            status.file != FPGA_FILE_NONE ? "file present" : "no valid file");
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
    status.file = FPGA_FILE_NONE;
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
    if (status.file_size != upload_size)
        status.file = FPGA_FILE_NONE;
    const bool valid = status.file != FPGA_FILE_NONE;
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

static bool on_cancelled(void *ctx)
{
    return atomic_load(&cancel);
}

static bool on_read(void *ctx, void *buf, size_t len)
{
    size_t done = 0;
    int64_t last = esp_timer_get_time();
    while (done < len) {
        const size_t n = xStreamBufferReceive(stream, (uint8_t *)buf + done,
                len - done, pdMS_TO_TICKS(100));
        if (n > 0)
            last = esp_timer_get_time();
        else if (atomic_load(&cancel) ||
                esp_timer_get_time() - last > STREAM_TIMEOUT_MS * 1000LL)
            return false;
        done += n;
    }
    return true;
}

static void on_speed(void *ctx, jtag_speed_t speed)
{
    char text[96];
    snprintf(text, sizeof(text), "JTAG: %s, en fazla %lu kHz%s\n",
            speed.spi ? "SPI" : "GPIO", (unsigned long)speed.khz,
            speed.spi != action_speed.spi || speed.khz < action_speed.khz ?
            " (istenen hızda hata var, düşürüldü)" : "");
    on_log(NULL, text);
    xSemaphoreTake(lock, portMAX_DELAY);
    status.speed = speed;
    xSemaphoreGive(lock);
}

// By the lower 12 bits of an IDCODE (JEP106).
static const char *manufacturer(uint32_t idcode)
{
    switch (idcode & 0xFFF) {
        case 0x041: return "STMicroelectronics";
        case 0x043: return "Lattice";
        case 0x093: return "Xilinx";
        case 0x0DD: return "Intel/Altera";
        case 0x1CF: return "Microchip";
        case 0x477: return "ARM";
        case 0x81B: return "Gowin";
        case 0x000: return "IDCODE yok";
        default: return "bilinmeyen üretici";
    }
}

// Lists the chain. False if DirectC should have a look: a PolarFire FPGA, or
// nothing at all, which it explains better.
static bool identify_chain(fpga_result_t *result)
{
    uint32_t ids[8];
    const unsigned count = jtag_chain(ids, 8);
    size_t len = 0;

    for (unsigned i = 0; i < count; i++) {
        char text[80];
        snprintf(text, sizeof(text), "%u. aygıt: IDCODE %08" PRIX32 ", %s\n",
                i + 1, ids[i], manufacturer(ids[i]));
        on_log(NULL, text);
        if (len < sizeof(result->chip))
            len += snprintf(result->chip + len, sizeof(result->chip) - len,
                    "%s%s", i > 0 ? " + " : "", manufacturer(ids[i]));
    }
    if (count == 0 || (count == 1 && (ids[0] & 0xFFF) == 0x1CF))
        return false;
    result->idcode = ids[0];
    result->text = "Başarılı";
    return true;
}

static fpga_result_t run_action(fpga_action_t action, uint32_t entry)
{
    static const directc_callbacks_t directc_callbacks = {
        .log = on_log,
        .progress = on_progress,
    };
    static const player_callbacks_t player_callbacks = {
        .log = on_log,
        .progress = on_progress,
        .read = on_read,
        .cancelled = on_cancelled,
    };
    static const directc_action_t directc_actions[] = {
        [FPGA_IDENTIFY] = DIRECTC_IDENTIFY,
        [FPGA_DEVICE_INFO] = DIRECTC_DEVICE_INFO,
        [FPGA_PROGRAM] = DIRECTC_PROGRAM,
        [FPGA_VERIFY] = DIRECTC_VERIFY,
        [FPGA_ERASE] = DIRECTC_ERASE,
    };

    if (action == FPGA_PLAY || action == FPGA_STREAM) {
        const player_result_t r = action == FPGA_PLAY ?
                player_run(image, entry, &player_callbacks) :
                player_run_stream(&player_callbacks);
        return (fpga_result_t){ .error = r.error, .detail = r.detail,
                .text = player_error_text(&r) };
    }
    if (action == FPGA_XFLASH_PROGRAM || action == FPGA_XFLASH_VERIFY) {
        const xflash_result_t r = xflash_run(action == FPGA_XFLASH_PROGRAM ?
                XFLASH_PROGRAM : XFLASH_VERIFY, image, &player_callbacks);
        return (fpga_result_t){ .error = r.error, .detail = (int32_t)r.detail,
                .text = xflash_error_text(&r) };
    }
    fpga_result_t result = { 0 };
    if (action == FPGA_IDENTIFY && identify_chain(&result))
        return result;
    const directc_result_t r = directc_run(directc_actions[action], image,
            status.file_size, &directc_callbacks);
    return (fpga_result_t){ .error = r.error, .detail = r.detail,
            .idcode = r.idcode, .text = directc_error_text(&r) };
}

static bool is_stm32(fpga_action_t action)
{
    return action >= FPGA_STM32_IDENTIFY && action <= FPGA_STM32_ERASE;
}

static fpga_result_t run_stm32(fpga_action_t action)
{
    static const stm32_callbacks_t callbacks = {
        .log = on_log,
        .progress = on_progress,
        .speed = on_speed,
    };
    static const stm32_action_t actions[] = {
        [FPGA_STM32_IDENTIFY] = STM32_IDENTIFY,
        [FPGA_STM32_PROGRAM] = STM32_PROGRAM,
        [FPGA_STM32_VERIFY] = STM32_VERIFY,
        [FPGA_STM32_ERASE] = STM32_ERASE,
    };
    stm32_image_t file = { 0 };
    if (action == FPGA_STM32_PROGRAM || action == FPGA_STM32_VERIFY) {
        const player_header_t *h = (const player_header_t *)image;
        file.segments = (const stm32_segment_t *)(image + h->code);
        file.count = h->code_len / sizeof(stm32_segment_t);
        file.data = image + h->data;
        file.data_length = h->data_len;
    }
    const stm32_result_t r = stm32_run(actions[action], &file, action_speed,
            &callbacks);
    fpga_result_t result = { .error = r.error, .detail = (int32_t)r.detail,
            .idcode = r.idcode, .text = stm32_error_text(&r) };
    strlcpy(result.chip, r.chip, sizeof(result.chip));
    return result;
}

static void action_task(void *arg)
{
    const fpga_action_t action = (fpga_action_t)(intptr_t)arg;
    jtag_speed_t speed = action_speed;
    char text[64];

    if (!is_stm32(action)) {    // The STM32 programmer opens the port itself.
        jtag_open(&speed);
        on_speed(NULL, speed);
    }

    const int64_t start = esp_timer_get_time();
    const fpga_result_t result = is_stm32(action) ?
            run_stm32(action) : run_action(action, action_entry);
    const int64_t end = esp_timer_get_time();
    if (!is_stm32(action))
        jtag_close();

    snprintf(text, sizeof(text), "\nSüre: %lld.%lld s\n",
            (end - start) / 1000000, (end - start) / 100000 % 10);
    on_log(NULL, text);
    printf("FPGA action %d: error %d, detail %ld, IDCODE %08lX, %lld ms, "
            "%s %lu kHz, stack left %u, lowest free heap %lu.\n", action, result.error,
            (long)result.detail, (unsigned long)result.idcode,
            (end - start) / 1000, status.speed.spi ? "SPI" : "GPIO",
            (unsigned long)status.speed.khz,
            (unsigned)uxTaskGetStackHighWaterMark(NULL),
            (unsigned long)esp_get_minimum_free_heap_size());

    xSemaphoreTake(lock, portMAX_DELAY);
    StreamBufferHandle_t old = stream;
    stream = NULL;
    status.result = result;
    status.result_time = end;
    status.has_result = true;
    if (result.error == 0)
        status.percent = 100;
    status.state = FPGA_IDLE;
    xSemaphoreGive(lock);
    if (old != NULL)
        vStreamBufferDelete(old);
    jtag_bus_release();
    vTaskDelete(NULL);
}

static bool file_fits(fpga_action_t action)
{
    switch (action) {
        case FPGA_IDENTIFY:
        case FPGA_STREAM:
        case FPGA_STM32_IDENTIFY:
        case FPGA_STM32_ERASE:
            return true;
        case FPGA_STM32_PROGRAM:
        case FPGA_STM32_VERIFY:
            return image != NULL && status.file == FPGA_FILE_FIRMWARE;
        case FPGA_XFLASH_PROGRAM:
        case FPGA_XFLASH_VERIFY:
            return image != NULL && status.file == FPGA_FILE_XFLASH;
        case FPGA_PLAY:
            return image != NULL && (status.file == FPGA_FILE_STAPL ||
                    status.file == FPGA_FILE_SVF);
        default:
            return image != NULL && status.file == FPGA_FILE_DAT;
    }
}

esp_err_t fpga_start(fpga_action_t action, uint32_t entry, jtag_speed_t speed)
{
    if (!enter_state(FPGA_RUNNING))
        return ESP_ERR_INVALID_STATE;

    esp_err_t err = ESP_OK;
    if (!file_fits(action)) {
        err = ESP_ERR_NOT_FOUND;
    } else if (!jtag_bus_acquire()) {
        err = ESP_ERR_NOT_ALLOWED;
    } else {
        StreamBufferHandle_t buffer = action == FPGA_STREAM ?
                xStreamBufferCreate(STREAM_SIZE, 1) : NULL;
        xSemaphoreTake(lock, portMAX_DELAY);
        status.action = action;
        status.run++;
        status.has_result = false;
        log_len = 0;
        stream = buffer;
        stream_pieces = 0;
        xSemaphoreGive(lock);
        atomic_store(&cancel, false);
        action_entry = entry;
        action_speed = speed;
        jtag_bus_set_critical(true);
        if ((action == FPGA_STREAM && buffer == NULL) ||
            xTaskCreatePinnedToCore(action_task, "fpga", TASK_STACK,
                    (void *)(intptr_t)action, TASK_PRIORITY, NULL,
                    TASK_CORE) != pdPASS) {
            stream = NULL;
            if (buffer != NULL)
                vStreamBufferDelete(buffer);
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

esp_err_t fpga_stream_write(uint32_t number, const void *data, size_t len)
{
    esp_err_t err = ESP_OK;
    // The lock keeps the task from deleting the buffer meanwhile.
    xSemaphoreTake(lock, portMAX_DELAY);
    if (stream == NULL)
        err = ESP_ERR_INVALID_STATE;
    else if (number > stream_pieces)
        err = ESP_ERR_INVALID_ARG;
    else if (number == stream_pieces) {
        if (xStreamBufferSpacesAvailable(stream) < len) {
            err = ESP_ERR_INVALID_SIZE;
        } else {
            xStreamBufferSend(stream, data, len, 0);
            stream_pieces++;
        }
    }
    xSemaphoreGive(lock);
    return err;
}

void fpga_cancel(void)
{
    atomic_store(&cancel, true);
}

size_t fpga_file_info(char *buf, size_t size)
{
    size_t len = 0;
    if (lock == NULL)
        return 0;
    // An upload needs the lock before it unmaps the file.
    xSemaphoreTake(lock, portMAX_DELAY);
    if (status.state != FPGA_UPLOADING && image != NULL &&
        status.file != FPGA_FILE_NONE && status.file != FPGA_FILE_DAT) {
        const player_header_t *h = (const player_header_t *)image;
        if (h->info_len <= size) {
            len = h->info_len;
            memcpy(buf, image + h->info, len);
        }
    }
    xSemaphoreGive(lock);
    return len;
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
