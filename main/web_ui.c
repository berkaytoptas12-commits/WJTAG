/*
 * SPDX-License-Identifier: Apache-2.0
 *
 *   GET  /              web page
 *   GET  /loader.js     SVF/STAPL compiler, used by the page
 *   GET  /bridge?chip=xc7a35t   .bit file that connects the JTAG port of this
 *                       FPGA to its flash
 *   GET  /api/status    JSON
 *   GET  /api/info      JSON about the stored file, unless it is .dat
 *   GET  /api/log?from= output from this offset
 *   POST /api/image     file as raw body: .dat, or compiled by loader.js
 *   POST /api/run?action=identify|device_info|program|verify|erase|play|stream
 *                        |stm32_identify|stm32_program|stm32_verify|stm32_erase
 *                        |xflash_program|xflash_verify
 *                 &entry=<STAPL action> &spi=0|1 &khz=<TCK limit>
 *   POST /api/stream?n= piece number n of a streamed SVF program, if there is
 *                       room
 *   POST /api/cancel
 *
 * The page is also at http://wjtag.local, whatever the IP address is.
 *
 * There is no login: whoever is on the network may program the FPGA, as with
 * the CMSIS-DAP port. Other web sites must not, see is_own_request().
 */

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_http_server.h"
#include "mdns.h"

#include "fpga_programmer.h"
#include "web_ui.h"

#define HOSTNAME            "wjtag"
#define UPLOAD_BUF_SIZE     4096
#define UPLOAD_TIMEOUTS     6       // Of 5 seconds each.
#define INFO_SIZE           8192
#define STREAM_PIECE_MAX    16384

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");
extern const char loader_js_start[] asm("_binary_loader_js_start");
extern const char loader_js_end[] asm("_binary_loader_js_end");

// Bridge designs, see main/web/bridges. The same list as in loader.js.
#define BRIDGES(X) \
    X(xc7s25) X(xc7s50) X(xc7a12t) X(xc7a15t) X(xc7a25t) X(xc7a35t) X(xc7a50t) \
    X(xc7a75t) X(xc7a100t) X(xc7a200t) X(xc7k70t) X(xc7k160t) X(xc7k325t)
#define DECLARE(chip) \
    extern const char chip##_start[] asm("_binary_" #chip "_bit_gz_start"); \
    extern const char chip##_end[] asm("_binary_" #chip "_bit_gz_end");
BRIDGES(DECLARE)

static const char *const action_names[] = {
    [FPGA_IDENTIFY] = "identify",
    [FPGA_DEVICE_INFO] = "device_info",
    [FPGA_PROGRAM] = "program",
    [FPGA_VERIFY] = "verify",
    [FPGA_ERASE] = "erase",
    [FPGA_PLAY] = "play",
    [FPGA_STREAM] = "stream",
    [FPGA_STM32_IDENTIFY] = "stm32_identify",
    [FPGA_STM32_PROGRAM] = "stm32_program",
    [FPGA_STM32_VERIFY] = "stm32_verify",
    [FPGA_STM32_ERASE] = "stm32_erase",
    [FPGA_XFLASH_PROGRAM] = "xflash_program",
    [FPGA_XFLASH_VERIFY] = "xflash_verify",
};
_Static_assert(sizeof(action_names) / sizeof(action_names[0]) == FPGA_ACTION_COUNT,
        "action_names");

static esp_err_t send_text(httpd_req_t *req, const char *code, const char *text)
{
    httpd_resp_set_status(req, code);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, text);
}

// Keeps other web sites, open in a browser on this network, from sending
// commands. The custom header needs a CORS permission that is never given,
// and a host name other than our own suggests DNS rebinding.
static bool is_own_request(httpd_req_t *req)
{
    char host[MDNS_NAME_BUF_LEN + 16], name[MDNS_NAME_BUF_LEN];
    if (httpd_req_get_hdr_value_len(req, "X-JTAG") == 0 ||
        httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK)
        return false;
    if (isdigit((unsigned char)host[0]) || host[0] == '[')
        return true;
    // Not always HOSTNAME: a second board on the network becomes wjtag-2.
    if (mdns_hostname_get(name) != ESP_OK)
        return false;
    const size_t len = strlen(name);
    host[strcspn(host, ":")] = '\0';
    return strncasecmp(host, name, len) == 0 && strcasecmp(host + len, ".local") == 0;
}

static esp_err_t page_handler(httpd_req_t *req)
{
    const bool script = req->user_ctx != NULL;
    const char *start = script ? loader_js_start : index_html_start;
    const char *end = script ? loader_js_end : index_html_end;

    httpd_resp_set_type(req, script ? "text/javascript; charset=utf-8" :
            "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    // Without the terminating NUL that EMBED_TXTFILES adds.
    return httpd_resp_send(req, start, end - start - 1);
}

static esp_err_t bridge_handler(httpd_req_t *req)
{
#define ENTRY(chip) { #chip, chip##_start, chip##_end },
    static const struct {
        const char *chip, *start, *end;
    } bridges[] = { BRIDGES(ENTRY) };
    char query[32], chip[16];

    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "chip", chip, sizeof(chip)) == ESP_OK) {
        for (size_t i = 0; i < sizeof(bridges) / sizeof(bridges[0]); i++) {
            if (strcmp(chip, bridges[i].chip) != 0)
                continue;
            httpd_resp_set_type(req, "application/octet-stream");
            httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
            httpd_resp_set_hdr(req, "Cache-Control", "no-store");
            return httpd_resp_send(req, bridges[i].start,
                    bridges[i].end - bridges[i].start);
        }
    }
    return send_text(req, "404 Not Found", "Köprü yok");
}

static esp_err_t status_handler(httpd_req_t *req)
{
    static const char *const states[] = {
        [FPGA_IDLE] = "idle",
        [FPGA_UPLOADING] = "uploading",
        [FPGA_RUNNING] = "running",
    };
    static const char *const files[] = {
        [FPGA_FILE_NONE] = "none",
        [FPGA_FILE_DAT] = "dat",
        [FPGA_FILE_STAPL] = "stapl",
        [FPGA_FILE_SVF] = "svf",
        [FPGA_FILE_FIRMWARE] = "firmware",
        [FPGA_FILE_XFLASH] = "xflash",
    };
    fpga_status_t s;
    char json[704];

    fpga_programmer_get_status(&s);
    int len = snprintf(json, sizeof(json),
            "{\"state\":\"%s\",\"action\":\"%s\",\"run\":%" PRIu32 ",\"percent\":%d,\"room\":%u,"
            "\"file\":{\"kind\":\"%s\",\"size\":%u,\"max\":%u,\"idcode\":\"%08" PRIX32 "\"},"
            "\"speed\":{\"spi\":%s,\"khz\":%" PRIu32 "},\"result\":",
            states[s.state], action_names[s.action], s.run, s.percent,
            (unsigned)s.stream_room, files[s.file], (unsigned)s.file_size,
            (unsigned)s.file_max, s.file_idcode, s.speed.spi ? "true" : "false",
            s.speed.khz);
    if (s.has_result)
        snprintf(json + len, sizeof(json) - len,
                "{\"error\":%d,\"detail\":%" PRId32 ",\"idcode\":\"%08" PRIX32 "\",\"chip\":\"%s\",\"text\":\"%s\"}}",
                s.result.error, s.result.detail, s.result.idcode, s.result.chip,
                s.result.text);
    else
        snprintf(json + len, sizeof(json) - len, "null}");

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t info_handler(httpd_req_t *req)
{
    char *buf = malloc(INFO_SIZE);
    const size_t len = buf != NULL ? fpga_file_info(buf, INFO_SIZE) : 0;

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t err = len > 0 ? httpd_resp_send(req, buf, len) :
            httpd_resp_sendstr(req, "null");
    free(buf);
    return err;
}

static esp_err_t log_handler(httpd_req_t *req)
{
    char query[32], value[12], buf[512];
    size_t offset = 0, len;

    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "from", value, sizeof(value)) == ESP_OK)
        offset = strtoul(value, NULL, 10);

    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    while ((len = fpga_log_read(offset, buf, sizeof(buf))) > 0) {
        if (httpd_resp_send_chunk(req, buf, len) != ESP_OK)
            return ESP_FAIL;
        offset += len;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t image_handler(httpd_req_t *req)
{
    if (!is_own_request(req))
        return send_text(req, "403 Forbidden", "İzin yok");

    char *buf = malloc(UPLOAD_BUF_SIZE);
    if (buf == NULL)
        return send_text(req, "500 Internal Server Error", "Bellek yetersiz");
    esp_err_t err = fpga_upload_begin(req->content_len);
    if (err != ESP_OK) {
        free(buf);
        // The body is still unread: returning an error closes the connection.
        if (err == ESP_ERR_INVALID_SIZE)
            send_text(req, "413 Content Too Large", "Dosya boş veya çok büyük");
        else
            send_text(req, "409 Conflict", "Başka bir işlem sürüyor");
        return ESP_FAIL;
    }

    size_t left = req->content_len, filled = 0;
    int timeouts = 0;
    while (left > 0 && err == ESP_OK) {
        const size_t want = left < UPLOAD_BUF_SIZE - filled ? left :
                UPLOAD_BUF_SIZE - filled;
        const int n = httpd_req_recv(req, buf + filled, want);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < UPLOAD_TIMEOUTS)
            continue;
        if (n <= 0) {
            err = ESP_FAIL;
            break;
        }
        timeouts = 0;
        filled += n;
        left -= n;
        if (filled == UPLOAD_BUF_SIZE || left == 0) {
            err = fpga_upload_write(buf, filled);
            filled = 0;
        }
    }
    free(buf);
    const esp_err_t check = fpga_upload_end();
    if (err != ESP_OK) {
        send_text(req, "500 Internal Server Error", "Yükleme yarıda kaldı");
        return ESP_FAIL;
    }
    if (check != ESP_OK)
        return send_text(req, "422 Unprocessable Content",
                "Dosya bozuk veya tanınmıyor");
    return send_text(req, "200 OK", "Dosya hazır");
}

static uint32_t query_number(const char *query, const char *key, uint32_t otherwise)
{
    char value[12];
    if (httpd_query_key_value(query, key, value, sizeof(value)) != ESP_OK)
        return otherwise;
    return strtoul(value, NULL, 10);
}

static esp_err_t run_handler(httpd_req_t *req)
{
    char query[80], value[16];

    if (!is_own_request(req))
        return send_text(req, "403 Forbidden", "İzin yok");
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "action", value, sizeof(value)) != ESP_OK)
        return send_text(req, "400 Bad Request", "Bilinmeyen işlem");

    jtag_speed_t speed = { .spi = query_number(query, "spi", 0) == 1 };
    speed.khz = query_number(query, "khz", 2000);
    if (speed.khz < 50 || speed.khz > (speed.spi ? 20000 : 5000))
        return send_text(req, "400 Bad Request", "Geçersiz hız");

    for (int i = 0; i < FPGA_ACTION_COUNT; i++) {
        if (strcmp(value, action_names[i]) != 0)
            continue;
        switch (fpga_start(i, query_number(query, "entry", 0), speed)) {
            case ESP_OK:
                return send_text(req, "202 Accepted", "Başladı");
            case ESP_ERR_NOT_FOUND:
                return send_text(req, "409 Conflict", "Önce uygun bir dosya yükle");
            case ESP_ERR_NOT_ALLOWED:
                return send_text(req, "409 Conflict", "OpenOCD bağlı: önce onu kapat");
            case ESP_ERR_INVALID_STATE:
                return send_text(req, "409 Conflict", "Başka bir işlem sürüyor");
            default:
                return send_text(req, "500 Internal Server Error", "Başlatılamadı");
        }
    }
    return send_text(req, "400 Bad Request", "Bilinmeyen işlem");
}

// Does not wait for the FPGA, so that status and cancel keep working. The
// page only sends what fits, see "room" in /api/status and in the answer.
static esp_err_t stream_handler(httpd_req_t *req)
{
    char query[32];

    if (!is_own_request(req))
        return send_text(req, "403 Forbidden", "İzin yok");
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK)
        return send_text(req, "400 Bad Request", "Parça numarası yok");
    if (req->content_len == 0 || req->content_len > STREAM_PIECE_MAX) {
        send_text(req, "413 Content Too Large", "Parça boyutu hatalı");
        return ESP_FAIL;
    }
    char *buf = malloc(req->content_len);
    if (buf == NULL) {
        send_text(req, "500 Internal Server Error", "Bellek yetersiz");
        return ESP_FAIL;
    }
    // A piece is all or nothing: a part of it would leave the program broken.
    size_t len = 0;
    int timeouts = 0;
    while (len < req->content_len) {
        const int n = httpd_req_recv(req, buf + len, req->content_len - len);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < UPLOAD_TIMEOUTS)
            continue;
        if (n <= 0) {
            free(buf);
            return ESP_FAIL;
        }
        len += n;
    }
    const esp_err_t err = fpga_stream_write(query_number(query, "n", UINT32_MAX), buf, len);
    free(buf);
    if (err == ESP_ERR_INVALID_SIZE)
        return send_text(req, "503 Service Unavailable", "Yer yok");
    if (err != ESP_OK)
        return send_text(req, "409 Conflict", "İşlem durdu");
    fpga_status_t s;
    char room[12];
    fpga_programmer_get_status(&s);
    snprintf(room, sizeof(room), "%u", (unsigned)s.stream_room);
    return send_text(req, "200 OK", room);
}

static esp_err_t cancel_handler(httpd_req_t *req)
{
    if (!is_own_request(req))
        return send_text(req, "403 Forbidden", "İzin yok");
    fpga_cancel();
    return send_text(req, "202 Accepted", "Durduruluyor");
}

esp_err_t web_ui_start(void)
{
    static const httpd_uri_t uris[] = {
        { .uri = "/", .method = HTTP_GET, .handler = page_handler },
        { .uri = "/loader.js", .method = HTTP_GET, .handler = page_handler,
          .user_ctx = (void *)1 },
        { .uri = "/bridge", .method = HTTP_GET, .handler = bridge_handler },
        { .uri = "/api/status", .method = HTTP_GET, .handler = status_handler },
        { .uri = "/api/info", .method = HTTP_GET, .handler = info_handler },
        { .uri = "/api/log", .method = HTTP_GET, .handler = log_handler },
        { .uri = "/api/image", .method = HTTP_POST, .handler = image_handler },
        { .uri = "/api/run", .method = HTTP_POST, .handler = run_handler },
        { .uri = "/api/stream", .method = HTTP_POST, .handler = stream_handler },
        { .uri = "/api/cancel", .method = HTTP_POST, .handler = cancel_handler },
    };
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 6144;
    config.max_uri_handlers = sizeof(uris) / sizeof(uris[0]);
    config.lru_purge_enable = true;
    config.max_open_sockets = 4;    // Leaves sockets for the TCP servers.

    httpd_handle_t server;
    esp_err_t err = httpd_start(&server, &config);
    for (size_t i = 0; err == ESP_OK && i < sizeof(uris) / sizeof(uris[0]); i++)
        err = httpd_register_uri_handler(server, &uris[i]);
    if (err != ESP_OK)
        return err;

    // The page works without the name too.
    err = mdns_init();
    if (err == ESP_OK)
        err = mdns_hostname_set(HOSTNAME);
    if (err == ESP_OK)
        err = mdns_service_add("WJTAG", "_http", "_tcp", config.server_port, NULL, 0);
    printf("Web page for FPGA programming on port %d%s.\n", config.server_port,
            err == ESP_OK ? ", http://" HOSTNAME ".local" : "; no mDNS");
    return ESP_OK;
}
