#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../user_components/http_app/http_led_map.h"
#include "../../user_components/settings/settings.h"
#include "../../main/led_animator.h"
#include "app_storage.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "led_map.h"
#include "lwip/sockets.h"

static const char *binary = "application/octet-stream";
static const uint8_t minimum[] = {1, 0, 1, 0, 1, 0, 1, 0, 0, 0, 1};
static int allocations, fail_allocation, allocation_calls, status, rx_error, submissions;
static unsigned writes, clears;
static bool authenticated, no_store, send_failure, fail_store, settings_ready = true;
static int device_count = 8;
static size_t input_size, consumed, fragment, sent;
static const uint8_t *input;
static const char *content_type, *response_type;
static const char *wire_length, *transfer_encoding;
static uint8_t response[LED_MAP_MAX_BLOB_SIZE + 1U];
static TickType_t now, rx_step;
static unsigned socket_timeout_ms = 5000;
static uint8_t stored_blob[LED_MAP_MAX_BLOB_SIZE + 2U];
static size_t stored_size;
static led_identify_info_t animator_info = {.device_count = 8, .index = -1};
static led_identify_result_t animator_result = LED_IDENTIFY_OK;
static unsigned last_index, last_brightness;
static uint32_t last_color;
static int mock_mutex;

void *transport_malloc(size_t size)
{
    assert(authenticated);
    if (++allocation_calls == fail_allocation) return NULL;
    void *ptr = malloc(size);
    assert(ptr);
    ++allocations;
    return ptr;
}

void transport_free(void *ptr)
{
    if (ptr) --allocations;
    free(ptr);
}

void taskENTER_CRITICAL(void) {}
void taskEXIT_CRITICAL(void) {}
TickType_t xTaskGetTickCount(void) { return now; }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &mock_mutex; }
int xSemaphoreTake(SemaphoreHandle_t mutex, TickType_t ticks)
{
    assert(mutex == &mock_mutex && ticks == portMAX_DELAY);
    assert(mock_mutex++ == 0);
    return pdTRUE;
}
int xSemaphoreGive(SemaphoreHandle_t mutex)
{
    assert(mutex == &mock_mutex && mock_mutex-- == 1);
    return pdTRUE;
}

bool app_storage_lock(void) { return true; }
void app_storage_unlock(void) {}
esp_err_t app_storage_read_led_map(size_t low, size_t high, uint8_t **blob,
                                  size_t *length, app_storage_key_state_t *key)
{
    assert(low == sizeof(minimum) && high == 824);
    *blob = NULL;
    *length = 0;
    *key = APP_STORAGE_KEY_ABSENT;
    return ESP_OK;
}
esp_err_t app_storage_write_led_map(const uint8_t *blob, size_t length)
{
    ++writes;
    if (fail_store) return ESP_FAIL;
    memcpy(stored_blob, blob, length);
    stored_size = length;
    return ESP_OK;
}
esp_err_t app_storage_clear_led_map(void)
{
    ++clears;
    if (fail_store) return ESP_FAIL;
    stored_size = 0;
    return ESP_OK;
}

bool settings_snapshot(t_settings *out)
{
    if (!settings_ready) return false;
    *out = (t_settings){.leds.cnt = device_count};
    return true;
}

bool led_animator_identify_info(led_identify_info_t *info)
{
    *info = animator_info;
    return animator_info.device_count != 0;
}

led_identify_result_t led_animator_identify_color(led_identify_command_t cmd, uint16_t index,
                                                 uint8_t brightness, uint32_t color, uint32_t *id)
{
    ++submissions;
    if (cmd == LED_IDENTIFY_SELECT) {
        last_index = index;
        last_brightness = brightness;
        last_color = color;
    }
    *id = animator_result == LED_IDENTIFY_BUSY ? 0 : 17;
    return animator_result;
}

bool http_led_map_authorized(httpd_req_t *req) { (void)req; return authenticated; }
esp_err_t httpd_resp_set_status(httpd_req_t *req, const char *text)
{
    (void)req;
    status = atoi(text);
    return ESP_OK;
}
esp_err_t httpd_resp_set_hdr(httpd_req_t *req, const char *key, const char *value)
{
    assert(req->method == HTTP_GET && strcmp(key, "Cache-Control") == 0);
    no_store = strcmp(value, "no-store") == 0;
    return ESP_OK;
}
esp_err_t httpd_resp_set_type(httpd_req_t *req, const char *type)
{
    (void)req;
    response_type = type;
    return ESP_OK;
}
esp_err_t httpd_resp_send(httpd_req_t *req, const char *data, size_t size)
{
    (void)req;
    assert(mock_mutex == 0 && size < sizeof(response));
    memcpy(response, data, size);
    response[size] = 0;
    sent = size;
    return send_failure ? ESP_FAIL : ESP_OK;
}
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *req, const char *name,
                                      char *out, size_t cap)
{
    if (strcmp(name, "Content-Length") == 0) {
        const int n = wire_length ? snprintf(out, cap, "%s", wire_length)
                                  : snprintf(out, cap, "%zu", req->content_len);
        return n >= 0 && (size_t)n < cap ? ESP_OK : ESP_FAIL;
    }
    assert(strcmp(name, "Content-Type") == 0);
    if (!content_type || strlen(content_type) >= cap) return ESP_FAIL;
    strcpy(out, content_type);
    return ESP_OK;
}
size_t httpd_req_get_hdr_value_len(httpd_req_t *req, const char *name)
{
    (void)req;
    assert(strcmp(name, "Transfer-Encoding") == 0);
    return transfer_encoding ? strlen(transfer_encoding) : 0;
}
esp_err_t httpd_req_get_url_query_str(httpd_req_t *req, char *out, size_t cap)
{
    const char *mark = strchr(req->uri, '?');
    if (!mark || strlen(++mark) >= cap) return ESP_FAIL;
    strcpy(out, mark);
    return ESP_OK;
}
int httpd_req_to_sockfd(httpd_req_t *req) { (void)req; return 1; }
int httpd_req_recv(httpd_req_t *req, char *buffer, size_t length)
{
    (void)req;
    assert(authenticated && mock_mutex == 0);
    if (rx_error) return rx_error;
    size_t count = input_size - consumed;
    if (count > length) count = length;
    if (count > fragment) count = fragment;
    if (count) memcpy(buffer, input + consumed, count);
    consumed += count;
    now += rx_step;
    return (int)count;
}
int getsockopt(int fd, int level, int name, void *val, socklen_t *length)
{
    assert(fd == 1 && level == SOL_SOCKET && name == SO_RCVTIMEO && *length == sizeof(struct timeval));
    *(struct timeval *)val = (struct timeval){5, 0};
    return 0;
}
int setsockopt(int fd, int level, int name, const void *val, socklen_t length)
{
    assert(fd == 1 && level == SOL_SOCKET && name == SO_RCVTIMEO && length == sizeof(struct timeval));
    const struct timeval *tv = val;
    socket_timeout_ms = (unsigned)(tv->tv_sec * 1000 + tv->tv_usec / 1000);
    assert(socket_timeout_ms > 0 && socket_timeout_ms <= 5000);
    return 0;
}

static esp_err_t request(int method, const char *uri, size_t length, int expected)
{
    const size_t path_len = strcspn(uri, "?");
    const httpd_uri_t *route = NULL;
    for (size_t i = 0; i < HTTP_LED_MAP_ROUTE_COUNT; ++i) {
        const httpd_uri_t *entry = &http_led_map_routes[i];
        if (entry->method == method && strlen(entry->uri) == path_len &&
            memcmp(entry->uri, uri, path_len) == 0) {
            assert(!route);
            route = entry;
        }
    }
    assert(route);
    status = 0;
    no_store = false;
    response_type = NULL;
    consumed = allocation_calls = 0;
    httpd_req_t req = {method, uri, length, route->user_ctx};
    const esp_err_t err = route->handler(&req);
    if (status != expected)
        fprintf(stderr, "%s length=%zu: HTTP %d, expected %d\n", uri, length, status, expected);
    assert(status == expected && allocations == 0 && mock_mutex == 0);
    assert(no_store == (method == HTTP_GET));
    return err;
}

static bool has(const char *text) { return strstr((const char *)response, text) != NULL; }

int main(void)
{
    for (size_t i = 0; i < HTTP_LED_MAP_ROUTE_COUNT; ++i) {
        const httpd_uri_t *entry = &http_led_map_routes[i];
        const size_t body = entry->method == HTTP_POST ? sizeof(minimum) : 0;
        assert(request(entry->method, entry->uri, body, 403) == (body ? ESP_FAIL : ESP_OK));
    }
    assert(writes == 0 && clears == 0 && submissions == 0);
    authenticated = true;
    request(HTTP_GET, "/ledmap.json", 0, 503);
    assert(led_map_init(8) == ESP_OK);
    request(HTTP_GET, "/ledmap.json", 0, 200);
    assert(has("\"stored\":\"present\"") && has("\"ready\":true"));
    request(HTTP_GET, "/ledmap.bin", 0, 200);
    assert(sent == 25 && response[0] == 1 && response[1] == 0);
    request(HTTP_DELETE, "/ledmap.bin", 0, 200);
    writes = 0;
    request(HTTP_GET, "/ledmap.bin", 0, 404);
    request(HTTP_GET, "/ledmap.json", 0, 200);
    assert(has("\"stored\":\"absent\"") && has("\"version\":0") && has("\"device_count\":8"));
    settings_ready = false;
    request(HTTP_GET, "/ledmap.json", 0, 503);
    settings_ready = true;

    content_type = "text/plain";
    assert(request(HTTP_POST, "/ledmap.bin", 11, 415) == ESP_FAIL);
    assert(request(HTTP_POST, "/ledmap.bin", 10, 400) == ESP_FAIL);
    assert(request(HTTP_POST, "/ledmap.bin", LED_MAP_MAX_BLOB_SIZE + 1, 413) == ESP_FAIL);
    content_type = binary;
    wire_length = "9999999999";
    assert(request(HTTP_POST, "/ledmap.bin", 11, 413) == ESP_FAIL);
    wire_length = "12";
    assert(request(HTTP_POST, "/ledmap.bin", 11, 400) == ESP_FAIL);
    wire_length = NULL;
    transfer_encoding = "chunked";
    assert(request(HTTP_POST, "/ledidentify/start", 0, 400) == ESP_FAIL);
    transfer_encoding = NULL;
    input = minimum;
    input_size = sizeof(minimum);
    fragment = 2;
    assert(request(HTTP_POST, "/ledmap.bin", input_size + 1, 400) == ESP_FAIL);
    rx_error = -1;
    assert(request(HTTP_POST, "/ledmap.bin", input_size, 400) == ESP_FAIL);
    rx_error = HTTPD_SOCK_ERR_TIMEOUT;
    assert(request(HTTP_POST, "/ledmap.bin", input_size, 408) == ESP_FAIL);
    rx_error = 0;
    rx_step = 200;
    assert(request(HTTP_POST, "/ledmap.bin", input_size, 408) == ESP_FAIL);
    assert(consumed == 6 && socket_timeout_ms == 5000);
    rx_step = 0;
    fail_allocation = 1;
    assert(request(HTTP_POST, "/ledmap.bin", input_size, 500) == ESP_FAIL);
    fail_allocation = 2;
    assert(request(HTTP_POST, "/ledmap.bin", input_size, 500) == ESP_OK);
    fail_allocation = 0;
    uint8_t bad[sizeof(minimum)];
    memcpy(bad, minimum, sizeof(bad));
    bad[0] = 2;
    input = bad;
    request(HTTP_POST, "/ledmap.bin", input_size, 400);
    assert(writes == 0);
    input = minimum;
    assert(request(HTTP_POST, "/ledmap.bin", input_size, 200) == ESP_OK && writes == 1);
    request(HTTP_POST, "/ledmap.bin", input_size, 200);
    assert(writes == 1 && stored_size == sizeof(minimum));
    request(HTTP_GET, "/ledmap.json", 0, 200);
    assert(has("\"compatible\":false") && has("\"complete\":true"));
    request(HTTP_GET, "/ledmap.bin", 0, 200);
    assert(sent == input_size && strcmp(response_type, binary) == 0 && memcmp(response, input, sent) == 0);

    led_map_t candidate;
    uint8_t largest[LED_MAP_MAX_BLOB_SIZE];
    assert(led_map_create(&candidate, LED_MAP_MAX_LEDS, 256, 256) == ESP_OK);
    assert(led_map_encode(&candidate, largest, sizeof(largest), &input_size) == ESP_OK);
    assert(input_size == sizeof(largest));
    input = largest;
    fail_store = true;
    request(HTTP_POST, "/ledmap.bin", input_size, 500);
    request(HTTP_GET, "/ledmap.json", 0, 200);
    assert(has("\"stored\":\"unknown\"") && has("\"width\":1"));
    fail_store = false;
    send_failure = true;
    assert(request(HTTP_POST, "/ledmap.bin", input_size, 200) == ESP_FAIL);
    send_failure = false;
    device_count = LED_MAP_MAX_LEDS;
    request(HTTP_GET, "/ledmap.json", 0, 200);
    assert(has("\"compatible\":true") && has("\"ready\":false") && has("\"complete\":false"));
    fail_store = true;
    request(HTTP_DELETE, "/ledmap.bin", 0, 500);
    request(HTTP_GET, "/ledmap.bin", 0, 200);
    assert(sent == sizeof(largest));
    fail_store = false;
    request(HTTP_DELETE, "/ledmap.bin", 0, 200);
    request(HTTP_DELETE, "/ledmap.bin", 0, 200);
    request(HTTP_GET, "/ledmap.bin", 0, 404);

    const char *invalid_select[] = {
        "", "?index=0", "?index=0&brightness=0", "?index=8&brightness=64",
        "?index=-1&brightness=64", "?index=1.5&brightness=64", "?index=0&brightness=256",
        "?index=999999999999999999&brightness=64", "?index=0&index=1&brightness=64",
        "?index=0&brightness=64&", "?index=0&brightness=64x", "?index=%30&brightness=1",
        "?index=0&brightness=64&color=000000", "?index=0&brightness=64&color=green",
        "?index=0&brightness=64&color=00ff00&color=ffffff", "?index=0&brightness=64&color=00FF000",
    };
    for (size_t i = 0; i < sizeof(invalid_select) / sizeof(*invalid_select); ++i) {
        char uri[128];
        snprintf(uri, sizeof(uri), "/ledidentify/select%s", invalid_select[i]);
        request(HTTP_POST, uri, 0, 400);
    }
    assert(request(HTTP_POST, "/ledidentify/blackout", 1, 400) == ESP_FAIL);
    request(HTTP_POST, "/ledidentify/start?x=1", 0, 400);
    assert(submissions == 0);
    request(HTTP_POST, "/ledidentify/select?brightness=64&index=7", 0, 200);
    assert(has("\"command_id\":17") && last_index == 7 && last_brightness == 64 && last_color == 0xffffff);
    request(HTTP_POST, "/ledidentify/select?color=00FF00&index=7&brightness=64", 0, 200);
    assert(last_color == 0x00ff00 && last_index == 7 && last_brightness == 64);
    animator_result = LED_IDENTIFY_PENDING;
    request(HTTP_POST, "/ledidentify/start", 0, 504);
    assert(has("\"command_id\":17"));
    animator_result = LED_IDENTIFY_BUSY;
    request(HTTP_POST, "/ledidentify/stop", 0, 503);
    animator_result = LED_IDENTIFY_CANCELLED;
    request(HTTP_POST, "/ledidentify/blackout", 0, 409);
    animator_result = LED_IDENTIFY_FAILED;
    request(HTTP_POST, "/ledidentify/stop", 0, 500);
    animator_info.mode = LED_IDENTIFY_SELECTED;
    animator_info.pending_id = 17;
    animator_info.index = 7;
    animator_info.brightness = 64;
    animator_info.color = 0x004000;
    animator_info.output_valid = true;
    request(HTTP_GET, "/ledidentify.json", 0, 200);
    assert(has("\"pending\":true") && has("\"pending_id\":17") && has("\"output_valid\":true"));
    assert(has("\"color\":\"004000\""));
    puts("PASS HTTP routes, authorization, binary storage, receive deadline and identify transport");
    return 0;
}
