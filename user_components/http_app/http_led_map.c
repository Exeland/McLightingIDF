/*
 * @FilePath: http_led_map.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#include "http_led_map.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "led_map.h"
#include "../../main/led_animator.h"
#include "../../main/memory_diagnostics.h"
#include "../settings/settings.h"

#define MAP_READ_MS 5000U
#define BINARY_TYPE "application/octet-stream"

typedef enum
{
    MAP_INFO,
    MAP_GET,
    MAP_SAVE,
    MAP_CLEAR,
    IDENTIFY_INFO,
    IDENTIFY_START,
    IDENTIFY_SELECT,
    IDENTIFY_BLACKOUT,
    IDENTIFY_STOP
} operation_t;

static esp_err_t json(httpd_req_t *req, const char *status, const char *body)
{
    esp_err_t err = httpd_resp_set_status(req, status);
    if (err == ESP_OK)
        err = httpd_resp_set_type(req, "application/json");
    return err == ESP_OK ? httpd_resp_send(req, body, strlen(body)) : err;
}

static esp_err_t reject(httpd_req_t *req, const char *status, bool unread)
{
    esp_err_t err = json(req, status, "{\"ok\":false}");
    /* A failing handler makes HTTPD close the session before parsing again. */
    return unread ? ESP_FAIL : err;
}

static esp_err_t storage_reply(httpd_req_t *req, esp_err_t err)
{
    if (err == ESP_ERR_INVALID_STATE)
        return reject(req, "503 Service Unavailable", false);
    if (err != ESP_OK)
        return reject(req, "500 Internal Server Error", false);
    return json(req, "200 OK", "{\"ok\":true}");
}

static const char *boolean(bool value)
{
    return value ? "true" : "false";
}

static esp_err_t map_info(httpd_req_t *req)
{
    led_map_info_t info;
    t_settings settings;
    esp_err_t err = led_map_get_info(&info);
    if (err != ESP_OK)
        return storage_reply(req, err);
    if (!settings_snapshot(&settings))
        return reject(req, "503 Service Unavailable", false);
    const bool compatible = info.active && info.count == settings.leds.cnt;
    const char *stored = info.key_state == LED_MAP_KEY_PRESENT ? "present" : info.key_state == LED_MAP_KEY_ABSENT ? "absent"
                                                                                                                  : "unknown";
    char body[256];
    int n = snprintf(body, sizeof(body),
                     "{\"version\":%u,\"stored\":\"%s\",\"loaded\":%s,\"compatible\":%s,"
                     "\"ready\":%s,\"complete\":%s,\"device_count\":%d,\"count\":%u,"
                     "\"width\":%u,\"height\":%u,\"assigned\":%u}",
                     (unsigned)info.version, stored, boolean(info.active), boolean(compatible),
                     boolean(compatible && info.assigned > 0),
                     boolean(info.active && info.assigned == info.count), settings.leds.cnt,
                     (unsigned)info.count, (unsigned)info.width, (unsigned)info.height,
                     (unsigned)info.assigned);
    if (n < 0 || (size_t)n >= sizeof(body))
        return reject(req, "500 Internal Server Error", false);
    return json(req, "200 OK", body);
}

static esp_err_t map_get(httpd_req_t *req)
{
    led_map_info_t info;
    esp_err_t err = led_map_get_info(&info);
    if (err != ESP_OK)
        return storage_reply(req, err);
    if (!info.active)
        return reject(req, "404 Not Found", false);
    led_map_t *map = malloc(sizeof(*map));
    if (!map)
        return reject(req, "500 Internal Server Error", false);
    err = led_map_snapshot(map);
    uint8_t *blob = NULL;
    size_t length = 0;
    if (err == ESP_OK)
    {
        blob = malloc(LED_MAP_MAX_BLOB_SIZE);
        memory_sample("map-get-buffers");
        err = blob ? led_map_encode(map, blob, LED_MAP_MAX_BLOB_SIZE, &length) : ESP_ERR_NO_MEM;
    }
    free(map);
    if (err == ESP_OK)
    {
        err = httpd_resp_set_status(req, "200 OK");
        if (err == ESP_OK)
            err = httpd_resp_set_type(req, BINARY_TYPE);
        if (err == ESP_OK)
            err = httpd_resp_send(req, (const char *)blob, length);
    }
    else if (err == ESP_ERR_NOT_FOUND)
    {
        err = reject(req, "404 Not Found", false);
    }
    else
    {
        err = storage_reply(req, err);
    }
    free(blob);
    return err;
}

static esp_err_t read_blob(httpd_req_t *req, uint8_t *blob, size_t length)
{
    const int fd = httpd_req_to_sockfd(req);
    struct timeval original;
    socklen_t optlen = sizeof(original);
    if (fd < 0 || getsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &original, &optlen) != 0)
        return ESP_FAIL;

    const TickType_t total = pdMS_TO_TICKS(MAP_READ_MS);
    const TickType_t start = xTaskGetTickCount();
    esp_err_t err = ESP_OK;
    size_t used = 0;
    while (used < length)
    {
        const TickType_t elapsed = xTaskGetTickCount() - start;
        if (elapsed >= total)
        {
            err = ESP_ERR_TIMEOUT;
            break;
        }
        const unsigned ms = (total - elapsed) * portTICK_PERIOD_MS;
        const struct timeval remaining = {ms / 1000U, (ms % 1000U) * 1000U};
        if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &remaining, sizeof(remaining)) != 0)
        {
            err = ESP_FAIL;
            break;
        }
        int n = httpd_req_recv(req, (char *)blob + used, length - used);
        if (n == HTTPD_SOCK_ERR_TIMEOUT || (TickType_t)(xTaskGetTickCount() - start) >= total)
        {
            err = ESP_ERR_TIMEOUT;
            break;
        }
        if (n <= 0 || (size_t)n > length - used)
        {
            err = ESP_ERR_INVALID_SIZE;
            break;
        }
        used += (size_t)n;
    }
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &original, sizeof(original)) != 0)
        return ESP_FAIL;
    return err;
}

static esp_err_t map_save(httpd_req_t *req)
{
    char type[sizeof(BINARY_TYPE)];
    char length_header[sizeof("18446744073709551615")];
    const size_t length = req->content_len;
    if (length > LED_MAP_MAX_BLOB_SIZE)
        return reject(req, "413 Payload Too Large", true);
    if (httpd_req_get_hdr_value_str(req, "Content-Length", length_header,
                                    sizeof(length_header)) != ESP_OK)
        return reject(req, "400 Bad Request", true);
    size_t advertised = 0;
    if (!length_header[0])
        return reject(req, "400 Bad Request", true);
    for (const char *p = length_header; *p; ++p)
    {
        if (*p < '0' || *p > '9')
            return reject(req, "400 Bad Request", true);
        advertised = advertised * 10U + (unsigned)(*p - '0');
        if (advertised > LED_MAP_MAX_BLOB_SIZE)
            return reject(req, "413 Payload Too Large", true);
    }
    if (advertised != length)
        return reject(req, "400 Bad Request", true);
    if (length < LED_MAP_MIN_BLOB_SIZE)
        return reject(req, "400 Bad Request", length != 0);
    if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK ||
        strcasecmp(type, BINARY_TYPE) != 0)
        return reject(req, "415 Unsupported Media Type", true);
    led_map_info_t info;
    if (led_map_get_info(&info) != ESP_OK)
        return reject(req, "503 Service Unavailable", true);
    uint8_t *blob = malloc(length);
    if (!blob)
        return reject(req, "500 Internal Server Error", true);
    esp_err_t err = read_blob(req, blob, length);
    if (err != ESP_OK)
    {
        free(blob);
        const char *status = err == ESP_ERR_TIMEOUT ? "408 Request Timeout" : err == ESP_ERR_INVALID_SIZE ? "400 Bad Request"
                                                                                                          : "500 Internal Server Error";
        return reject(req, status, true);
    }
    led_map_t *map = malloc(sizeof(*map));
    if (!map)
    {
        free(blob);
        return reject(req, "500 Internal Server Error", false);
    }
    memory_sample("map-post-buffers");
    err = led_map_decode(blob, length, map);
    free(blob);
    if (err != ESP_OK)
    {
        free(map);
        return reject(req, "400 Bad Request", false);
    }
    err = led_map_save(map);
    memory_sample("map-post-stored");
    free(map);
    return storage_reply(req, err);
}

static const char *result_name(led_identify_result_t r)
{
    switch (r)
    {
    case LED_IDENTIFY_OK:
        return "ok";
    case LED_IDENTIFY_INVALID_ARGUMENT:
        return "invalid_argument";
    case LED_IDENTIFY_INVALID_STATE:
        return "invalid_state";
    case LED_IDENTIFY_CANCELLED:
        return "cancelled";
    case LED_IDENTIFY_FAILED:
        return "failed";
    case LED_IDENTIFY_PENDING:
        return "pending";
    default:
        return "none";
    }
}

static esp_err_t identify_info(httpd_req_t *req)
{
    led_identify_info_t info;
    if (!led_animator_identify_info(&info))
        return reject(req, "503 Service Unavailable", false);
    const char *mode = info.mode == LED_IDENTIFY_SELECTED ? "selected" : info.mode == LED_IDENTIFY_DARK ? "blackout"
                                                                                                        : "normal";
    char body[256];
    int n = snprintf(body, sizeof(body),
                     "{\"state\":\"%s\",\"device_count\":%u,\"index\":%d,\"brightness\":%u,\"color\":\"%06" PRIx32 "\","
                     "\"timeout_ms\":%u,\"remaining_ms\":%" PRIu32 ",\"pending\":%s,"
                     "\"pending_id\":%" PRIu32 ",\"last_id\":%" PRIu32 ","
                     "\"last_result\":\"%s\",\"output_valid\":%s}",
                     mode, (unsigned)info.device_count, info.index, (unsigned)info.brightness, info.color,
                     LED_IDENTIFY_TIMEOUT_MS, info.remaining_ms, boolean(info.pending_id != 0),
                     info.pending_id, info.last_id, result_name(info.last_result),
                     boolean(info.output_valid));
    if (n < 0 || (size_t)n >= sizeof(body))
        return reject(req, "500 Internal Server Error", false);
    return json(req, "200 OK", body);
}

static bool decimal(const char *text, unsigned limit, unsigned *out)
{
    if (!*text)
        return false;
    unsigned value = 0;
    while (*text)
    {
        if (*text < '0' || *text > '9')
            return false;
        const unsigned digit = (unsigned)(*text++ - '0');
        if (digit > limit || value > (limit - digit) / 10U)
            return false;
        value = value * 10U + digit;
    }
    *out = value;
    return true;
}

static bool rgb_hex(const char *text, uint32_t *color)
{
    if (strlen(text) != 6)
        return false;
    uint32_t value = 0;
    for (size_t i = 0; i < 6; i++)
    {
        const char c = text[i];
        unsigned digit;
        if (c >= '0' && c <= '9')
            digit = c - '0';
        else if (c >= 'a' && c <= 'f')
            digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')
            digit = c - 'A' + 10;
        else
            return false;
        value = (value << 4) | digit;
    }
    *color = value;
    return value != 0;
}

static bool select_query(httpd_req_t *req, unsigned *index, unsigned *brightness, uint32_t *color)
{
    char query[64];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK)
        return false;
    unsigned fields = 0;
    for (char *field = query; field;)
    {
        char *next = strchr(field, '&');
        if (next)
            *next++ = '\0';
        if (!(fields & 1U) && strncmp(field, "index=", 6) == 0 &&
            decimal(field + 6, UINT16_MAX, index))
            fields |= 1U;
        else if (!(fields & 2U) && strncmp(field, "brightness=", 11) == 0 &&
                 decimal(field + 11, UINT8_MAX, brightness) && *brightness > 0)
            fields |= 2U;
        else if (!(fields & 4U) && strncmp(field, "color=", 6) == 0 &&
                 rgb_hex(field + 6, color))
            fields |= 4U;
        else
            return false;
        field = next;
    }
    return (fields & 3U) == 3U;
}

static esp_err_t identify_command(httpd_req_t *req, led_identify_command_t command)
{
    if (req->content_len)
        return reject(req, "400 Bad Request", true);
    unsigned index = 0, brightness = 0;
    uint32_t color = 0xffffffU;
    if (command == LED_IDENTIFY_SELECT)
    {
        if (!select_query(req, &index, &brightness, &color))
            return reject(req, "400 Bad Request", false);
        led_identify_info_t info;
        if (!led_animator_identify_info(&info))
            return reject(req, "503 Service Unavailable", false);
        if (index >= info.device_count)
            return reject(req, "400 Bad Request", false);
    }
    else if (strchr(req->uri, '?'))
    {
        return reject(req, "400 Bad Request", false);
    }
    uint32_t id;
    const led_identify_result_t r = led_animator_identify_color(command, (uint16_t)index,
                                                                (uint8_t)brightness, color, &id);
    const char *status;
    switch (r)
    {
    case LED_IDENTIFY_OK:
        status = "200 OK";
        break;
    case LED_IDENTIFY_PENDING:
        status = "504 Gateway Timeout";
        break;
    case LED_IDENTIFY_INVALID_ARGUMENT:
        status = "400 Bad Request";
        break;
    case LED_IDENTIFY_INVALID_STATE:
    case LED_IDENTIFY_CANCELLED:
        status = "409 Conflict";
        break;
    case LED_IDENTIFY_BUSY:
        return reject(req, "503 Service Unavailable", false);
    default:
        status = "500 Internal Server Error";
        break;
    }
    char body[76];
    int n = snprintf(body, sizeof(body), "{\"command_id\":%" PRIu32 ",\"result\":\"%s\"}",
                     id, result_name(r));
    if (n < 0 || (size_t)n >= sizeof(body))
        return reject(req, "500 Internal Server Error", false);
    return json(req, status, body);
}

static esp_err_t dispatch_operation(httpd_req_t *req)
{
    const operation_t op = *(const operation_t *)req->user_ctx;
    const bool transfer_encoded = httpd_req_get_hdr_value_len(req, "Transfer-Encoding") != 0;
    if (req->method == HTTP_GET)
    {
        const esp_err_t err = httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        if (err != ESP_OK)
            return err;
    }
    if (!http_led_map_authorized(req))
        return reject(req, "403 Forbidden", req->content_len != 0 || transfer_encoded);
    if (transfer_encoded)
        return reject(req, "400 Bad Request", true);
    if (op != MAP_SAVE && req->content_len)
        return reject(req, "400 Bad Request", true);
    switch (op)
    {
    case MAP_INFO:
        return map_info(req);
    case MAP_GET:
        return map_get(req);
    case MAP_SAVE:
        return map_save(req);
    case MAP_CLEAR:
        return storage_reply(req, led_map_clear());
    case IDENTIFY_INFO:
        return identify_info(req);
    case IDENTIFY_START:
        return identify_command(req, LED_IDENTIFY_START);
    case IDENTIFY_SELECT:
        return identify_command(req, LED_IDENTIFY_SELECT);
    case IDENTIFY_BLACKOUT:
        return identify_command(req, LED_IDENTIFY_BLACKOUT);
    case IDENTIFY_STOP:
        return identify_command(req, LED_IDENTIFY_STOP);
    }
    return reject(req, "500 Internal Server Error", false);
}

#ifdef MEMORY_RESOURCE_DIAGNOSTICS
static esp_err_t dispatch(httpd_req_t *req)
{
    memory_sample("map-http-before");
    const esp_err_t err = dispatch_operation(req);
    memory_sample("map-http-after");
    return err;
}
#else
#define dispatch dispatch_operation
#endif

#define ROUTE(path, verb, op)                                     \
    {                                                             \
        path, verb, dispatch, (void *)&(const operation_t) { op } \
    }
const httpd_uri_t http_led_map_routes[HTTP_LED_MAP_ROUTE_COUNT] = {
    ROUTE("/ledmap.json", HTTP_GET, MAP_INFO),
    ROUTE("/ledmap.bin", HTTP_GET, MAP_GET),
    ROUTE("/ledmap.bin", HTTP_POST, MAP_SAVE),
    ROUTE("/ledmap.bin", HTTP_DELETE, MAP_CLEAR),
    ROUTE("/ledidentify.json", HTTP_GET, IDENTIFY_INFO),
    ROUTE("/ledidentify/start", HTTP_POST, IDENTIFY_START),
    ROUTE("/ledidentify/select", HTTP_POST, IDENTIFY_SELECT),
    ROUTE("/ledidentify/blackout", HTTP_POST, IDENTIFY_BLACKOUT),
    ROUTE("/ledidentify/stop", HTTP_POST, IDENTIFY_STOP),
};
#undef ROUTE
