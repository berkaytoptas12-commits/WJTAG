/*
 * SPDX-License-Identifier: Apache-2.0
 *
 *   GET  /              web page
 *   GET  /api/status    JSON
 *   GET  /api/log?from= DirectC output from this offset
 *   POST /api/image     .dat file as raw body
 *   POST /api/run?action=identify|device_info|program|verify|erase
 *
 * There is no login: whoever is on the network may program the FPGA, as with
 * the CMSIS-DAP port. Other web sites must not, see is_own_request().
 */

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"

#include "fpga_programmer.h"
#include "web_ui.h"

#define UPLOAD_BUF_SIZE     4096
#define UPLOAD_TIMEOUTS     6       // Of 5 seconds each.

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

static const char *const action_names[] = {
    [DIRECTC_IDENTIFY] = "identify",
    [DIRECTC_DEVICE_INFO] = "device_info",
    [DIRECTC_PROGRAM] = "program",
    [DIRECTC_VERIFY] = "verify",
    [DIRECTC_ERASE] = "erase",
};
#define ACTION_COUNT (sizeof(action_names) / sizeof(action_names[0]))

static esp_err_t send_text(httpd_req_t *req, const char *code, const char *text)
{
    httpd_resp_set_status(req, code);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, text);
}

// Keeps other web sites, open in a browser on this network, from sending
// commands. The custom header needs a CORS permission that is never given,
// and a host name instead of an IP address suggests DNS rebinding.
static bool is_own_request(httpd_req_t *req)
{
    char host[64];
    return httpd_req_get_hdr_value_len(req, "X-JTAG") > 0 &&
           httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) == ESP_OK &&
           (isdigit((unsigned char)host[0]) || host[0] == '[');
}

static esp_err_t index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    // Without the terminating NUL that EMBED_TXTFILES adds.
    return httpd_resp_send(req, index_html_start,
            index_html_end - index_html_start - 1);
}

static esp_err_t status_handler(httpd_req_t *req)
{
    static const char *const states[] = {
        [FPGA_IDLE] = "idle",
        [FPGA_UPLOADING] = "uploading",
        [FPGA_RUNNING] = "running",
    };
    fpga_status_t s;
    char json[512];

    fpga_programmer_get_status(&s);
    int len = snprintf(json, sizeof(json),
            "{\"state\":\"%s\",\"action\":\"%s\",\"percent\":%d,"
            "\"image\":{\"valid\":%s,\"size\":%u,\"max\":%u,\"idcode\":\"%08" PRIX32 "\"},"
            "\"result\":", states[s.state], action_names[s.action], s.percent,
            s.image_valid ? "true" : "false", (unsigned)s.image_size,
            (unsigned)s.image_max, s.image_idcode);
    if (s.has_result)
        snprintf(json + len, sizeof(json) - len,
                "{\"error\":%d,\"detail\":%u,\"idcode\":\"%08" PRIX32 "\",\"text\":\"%s\"}}",
                s.result.error, s.result.detail, s.result.idcode,
                directc_error_text(&s.result));
    else
        snprintf(json + len, sizeof(json) - len, "null}");

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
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
                "Bu geçerli bir PolarFire .dat dosyası değil");
    return send_text(req, "200 OK", "Dosya hazır");
}

static esp_err_t run_handler(httpd_req_t *req)
{
    char query[48], value[16];

    if (!is_own_request(req))
        return send_text(req, "403 Forbidden", "İzin yok");
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "action", value, sizeof(value)) == ESP_OK) {
        for (size_t i = 0; i < ACTION_COUNT; i++) {
            if (strcmp(value, action_names[i]) != 0)
                continue;
            switch (fpga_start((directc_action_t)i)) {
                case ESP_OK:
                    return send_text(req, "202 Accepted", "Başladı");
                case ESP_ERR_NOT_FOUND:
                    return send_text(req, "409 Conflict", "Önce bir .dat dosyası yükle");
                case ESP_ERR_NOT_ALLOWED:
                    return send_text(req, "409 Conflict", "OpenOCD bağlı: önce onu kapat");
                case ESP_ERR_INVALID_STATE:
                    return send_text(req, "409 Conflict", "Başka bir işlem sürüyor");
                default:
                    return send_text(req, "500 Internal Server Error", "Başlatılamadı");
            }
        }
    }
    return send_text(req, "400 Bad Request", "Bilinmeyen işlem");
}

esp_err_t web_ui_start(void)
{
    static const httpd_uri_t uris[] = {
        { .uri = "/", .method = HTTP_GET, .handler = index_handler },
        { .uri = "/api/status", .method = HTTP_GET, .handler = status_handler },
        { .uri = "/api/log", .method = HTTP_GET, .handler = log_handler },
        { .uri = "/api/image", .method = HTTP_POST, .handler = image_handler },
        { .uri = "/api/run", .method = HTTP_POST, .handler = run_handler },
    };
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 6144;
    config.lru_purge_enable = true;
    config.max_open_sockets = 4;    // Leaves sockets for the TCP servers.

    httpd_handle_t server;
    esp_err_t err = httpd_start(&server, &config);
    for (size_t i = 0; err == ESP_OK && i < sizeof(uris) / sizeof(uris[0]); i++)
        err = httpd_register_uri_handler(server, &uris[i]);
    if (err == ESP_OK)
        printf("Web page for FPGA programming on port %d.\n", config.server_port);
    return err;
}
