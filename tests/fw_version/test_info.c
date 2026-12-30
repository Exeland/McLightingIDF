#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "esp_ota_ops.h"
#include "esp_err.h"
#include "json_maker.h"
#include "settings.h"
#include "led_animator.h"
#include "../../user_components/http_app/direct_atag.h"
#include "../../user_components/mqtt_control/mqtt_control.h"
#include "freertos/task.h"

static esp_app_desc_t app;
const esp_app_desc_t *esp_ota_get_app_description(void) { return &app; }
static bool settings_ready;
static bool mac_ready;
static const char *device_name = "esp_\"\\\x01\xc3\xa9";
bool settings_snapshot(t_settings *settings)
{
    if (!settings_ready) return false;
    memset(settings, 0, sizeof(*settings));
    strcpy(settings->ap.ssid, device_name);
    strcpy(settings->ap.pswd, "secret");
    return true;
}
#define ESP_MAC_WIFI_STA 0
static esp_err_t esp_read_mac(uint8_t *out, int kind)
{
    static const uint8_t mac[] = {0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    assert(kind == ESP_MAC_WIFI_STA);
    if (!mac_ready) return ESP_FAIL;
    memcpy(out, mac, sizeof(mac));
    return ESP_OK;
}
#include "device_id.inc"
char *settings_protocol_val_get(int value) { (void)value; return NULL; }
char *settings_lang_val_get(int value) { (void)value; return NULL; }
char *settings_leds_order_val_get(int value) { (void)value; return NULL; }
void led_animator_getcolor(int *r, int *g, int *b) { *r = *g = *b = 0; }
int led_animator_getmode(void) { return 0; }
int led_animator_getspeed(void) { return 0; }
int led_animator_getbrightness(void) { return 0; }
bool led_animator_getpower(void) { return true; }

typedef struct {
    int status;
    const void *user_ctx;
    const char *uri;
    uint32_t ip;
    unsigned status_headers;
    size_t content_len;
    const char *body;
    char response[1024];
} httpd_req_t;
typedef struct { const char *url; int type; void *data; } t_http_page_url;
typedef char *(t_fun_get_json_data)(void);
typedef struct {
    esp_err_t (*handler)(httpd_req_t *, const t_http_page_url *);
} t_http_response_template;
#define CONFIG_WEBAPP_LOCATION "/"
#define CONFIG_DEFAULT_AP_IP "192.168.4.1"
#define HTTP_HOST_SIZE 64
#define HTTP_RESPONSE_REDIRECT 0
#define DEFF_HTTP_PAGE_TYPE_CMND 8
#define DEFF_HTTP_PAGE_TYPE_JSON 5
#define HTTP_RESPONSE_DISCOVERY 11
#define WEB_NATIVE_STATUS_VERSION "1"
#define DEFF_PAGE_URL(path, kind, getter) {path, kind, (void *)(getter)}

static esp_err_t httpd_resp_send_503(httpd_req_t *req) { req->status = 503; return 0; }
static esp_err_t httpd_resp_set_hdr(httpd_req_t *req, const char *name, const char *value)
{
    if (strcmp(name, "Cache-Control") == 0) {
        assert(strcmp(value, "no-store") == 0);
        return ESP_OK;
    }
    assert(strcmp(name, "McLighting-Web-Status") == 0 && strcmp(value, "1") == 0);
    ++req->status_headers;
    return ESP_OK;
}
static esp_err_t httpd_resp_send_404(httpd_req_t *req) { req->status = 404; return 0; }
static esp_err_t http_get_json(httpd_req_t *req, const t_http_page_url *pg);

static uint32_t login_ip_u32;
static TickType_t login_last_activity, now;
static void *http_server_logout_timer;
static TickType_t xTaskGetTickCount(void) { return now; }
#define pdMS_TO_TICKS(ms) (ms)
#define pdPASS 1
#define TAG "http"
#define ESP_LOGW(...) ((void)0)
#define HTTP_COMMAND_SIZE 96
static int xTimerReset(void *timer, int ticks) { (void)timer; (void)ticks; return pdPASS; }
static const char *http_redirect_url = "/login.html";
static esp_err_t http_get_client_ip(httpd_req_t *req, uint32_t *ip) { *ip = req->ip; return ESP_OK; }
static bool http_page_is_public(const t_http_page_url *pg) { return strcmp(pg->url, "/site.js") == 0; }
static bool http_decode_command(const char *uri, char *out, size_t size)
{ return snprintf(out, size, "%s", uri) < (int)size; }
bool settings_auth_password_matches(const char *value) { return strcmp(value, "secret") == 0; }
static const char http_pragma_ok[] = "OK";
static esp_err_t httpd_resp_send_message(httpd_req_t *req, const char *body, size_t len)
{ assert(len == 2 && strcmp(body, "OK") == 0); req->status = 200; return ESP_OK; }
static esp_err_t http_post_reject(httpd_req_t *req, bool busy)
{ return busy ? httpd_resp_send_503(req) : httpd_resp_send_404(req); }
static esp_err_t http_server_fw_download(httpd_req_t *req) { (void)req; return ESP_FAIL; }
static esp_err_t http_get_command(httpd_req_t *req) { (void)req; return ESP_FAIL; }
static const t_http_response_template *http_get_response_template(int type)
{
    static const t_http_response_template json = {http_get_json};
    return type == DEFF_HTTP_PAGE_TYPE_JSON ? &json : NULL;
}

static size_t httpd_req_get_hdr_value_len(httpd_req_t *req, const char *key)
{ (void)req; (void)key; return 0; }
static esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *req, const char *key, char *out, size_t size)
{ (void)req; (void)key; (void)out; (void)size; return ESP_FAIL; }
static bool http_host_matches(const char *host, const char *ip) { return strcmp(host, ip) == 0; }
static bool wifi_manager_lock_sta_ip_string(TickType_t ticks) { (void)ticks; return false; }
static const char *wifi_manager_get_sta_ip_string(void) { return ""; }
static void wifi_manager_unlock_sta_ip_string(void) {}

static esp_err_t httpd_resp_send_template(httpd_req_t *req, int type,
                                         const char *body, size_t length, const char *location)
{
    assert((type == DEFF_HTTP_PAGE_TYPE_JSON || type == HTTP_RESPONSE_DISCOVERY) &&
           location == NULL);
    assert(length == strlen(body) && length < 640);
    puts(body);
    req->status = 200;
    return 0;
}

static unsigned active_session, last_sequence, power_calls, rejected;
static led_control_t http_control;
static modulation_command_t http_mod;
void led_animator_realtime_cancel(void) { active_session = 0; }
void led_animator_http_realtime_cancel(void) { active_session = 0; }
void led_animator_udp_stats(led_udp_stats_t *stats) { *stats = (led_udp_stats_t){0}; }
uint32_t led_animator_realtime_begin(void) { return active_session ? 0 : (active_session = 23); }
bool led_animator_realtime_submit(uint32_t session, uint32_t sequence,
                                  const led_control_t *control, const modulation_command_t *mod)
{
    if (session != active_session || sequence <= last_sequence) return false;
    last_sequence = sequence;
    http_control = *control;
    http_mod = *mod;
    return true;
}
bool led_animator_realtime_end(uint32_t session)
{
    if (session != active_session) return false;
    led_animator_realtime_cancel();
    return true;
}
void led_animator_realtime_rejected(void) { ++rejected; }
void led_animator_realtime_stats(led_realtime_stats_t *stats)
{ *stats = (led_realtime_stats_t){.rejected = rejected}; }
bool led_animator_apply_control(const led_control_t *control, const uint32_t *generation, uint32_t expected)
{
    assert(!generation && !expected && control->fields == LED_CONTROL_POWER);
    ++power_calls;
    http_control = *control;
    return true;
}
#include "http_session.inc"
#include "http_info.inc"

#define configTICK_RATE_HZ 100
static int httpd_req_recv(httpd_req_t *req, char *out, size_t size)
{
    memcpy(out, req->body, size);
    return (int)size;
}
static void httpd_resp_set_type(httpd_req_t *req, const char *type)
{ (void)req; assert(strcmp(type, "application/json") == 0); }
static void httpd_resp_set_status(httpd_req_t *req, const char *status)
{ req->status = status[0] == '4' && status[2] == '9' ? 409 : 400; }
static esp_err_t httpd_resp_send(httpd_req_t *req, const char *body, size_t size)
{
    assert(size < sizeof(req->response));
    if (body) memcpy(req->response, body, size);
    req->response[size] = '\0';
    if (!req->status) req->status = 200;
    return ESP_OK;
}
#include "http_control.inc"

static void control_post(unsigned ip, const char *body, int status)
{
    httpd_req_t req = {.ip = ip, .body = body, .content_len = strlen(body)};
    const esp_err_t result = http_control_post(&req);
    if (result != ESP_OK || req.status != status)
        fprintf(stderr, "control POST returned %d (expected %d), result %d, body: %s\n",
                req.status, status, result, body);
    assert(result == ESP_OK && req.status == status);
    if (active_session && strcmp(body, "{\"realtime\":true}") == 0 && status == 200)
        assert(strcmp(req.response, "{\"session\":23}") == 0);
}

static void check_control_http(void)
{
    const char *begin = "{\"realtime\":true}";
    control_post(3, begin, 404);
    assert(!active_session);
    http_session_refresh(2);
    control_post(3, begin, 404);
    control_post(2, "{\"state\":\"OFF\"}", 200);
    assert(power_calls == 1 && !http_control.on);
    control_post(2, "{\"state\":\"ON\"}", 200);
    assert(power_calls == 2 && http_control.on);
    control_post(2, begin, 200);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":1,\"speed\":255,"
                    "\"brightness\":200,\"color\":{\"r\":255,\"g\":0,\"b\":128}}", 200);
    assert(http_control.fields == LED_REALTIME_FIELDS && http_control.speed == 255 &&
           http_control.brightness == 200 && http_control.color == 0xff0080);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":2,\"speed\":0}", 200);
    assert(http_control.fields == LED_CONTROL_SPEED && http_control.speed == 0);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":3,\"brightness\":255}", 200);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":4,\"color\":{\"r\":0,\"g\":255,\"b\":0}}", 200);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":5,\"brightness\":256,\"speed\":12}", 400);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":5,\"speed\":12,\"state\":\"ON\"}", 400);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":5,\"effect_id\":0}", 400);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":2147483648,\"speed\":0}", 400);
    control_post(2, "{\"realtime\":false,\"realtime\":true,\"session\":23}", 400);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":4,\"speed\":0}", 409);
    assert(last_sequence == 4 && http_control.fields == LED_CONTROL_COLOR);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":5,\"keepalive\":true,\"speed\":1}", 400);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":5,\"mod\":"
                    "{\"slot\":1,\"op\":\"upsert\",\"type\":\"pulse\",\"target\":\"speed\",\"mix\":\"add\","
                    "\"from\":0,\"peak\":-80,\"attack_ms\":60,\"hold_ms\":30,\"release_ms\":180},\"speed\":20}", 200);
    assert(http_mod.op == MOD_UPSERT && http_mod.spec.to[0] == -80 && http_control.speed == 20);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":6,\"mod\":"
                    "{\"slot\":2,\"op\":\"upsert\",\"type\":\"ramp\",\"target\":\"color\",\"mix\":\"replace\","
                    "\"from\":{\"g\":20,\"b\":8,\"r\":0},\"to\":{\"r\":255,\"g\":40,\"b\":0},\"duration_ms\":90}}", 200);
    assert(http_mod.spec.from[1] == 20 && http_mod.spec.to[0] == 255);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":7,\"mod\":"
                    "{\"slot\":3,\"op\":\"upsert\",\"type\":\"square\",\"target\":\"speed\",\"mix\":\"replace\","
                    "\"low\":0,\"high\":80,\"period_ms\":120,\"duty_permille\":1}}", 400);
    assert(last_sequence == 6);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":7,\"keepalive\":true}", 200);
    assert(http_mod.op == MOD_NONE && http_control.fields == 0);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":8,\"mod\":{\"op\":\"remove\",\"slot\":1}}", 200);
    assert(http_mod.op == MOD_REMOVE && http_mod.slot == 1);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":9,\"mod\":"
                    "{\"slot\":0,\"op\":\"upsert\",\"type\":\"set\",\"target\":\"speed\",\"mix\":\"replace\","
                    "\"value\":0}}", 200);
    assert(http_mod.spec.type == MOD_SET && http_mod.spec.to[0] == 0);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":10,\"mod\":"
                    "{\"slot\":7,\"op\":\"upsert\",\"type\":\"sine\",\"target\":\"brightness\",\"mix\":\"replace\","
                    "\"low\":70,\"high\":180,\"period_ms\":800,\"phase_permille\":500,\"restart\":true}}", 200);
    assert(http_mod.restart && http_mod.spec.phase == 500);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":11,\"mod\":"
                    "{\"slot\":3,\"op\":\"upsert\",\"type\":\"square\",\"target\":\"speed\",\"mix\":\"add\","
                    "\"low\":0,\"high\":25,\"period_ms\":120}}", 200);
    assert(http_mod.spec.duty == 500);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":12,\"mod\":"
                    "{\"slot\":0,\"op\":\"upsert\",\"type\":\"set\",\"target\":\"speed\",\"mix\":\"replace\","
                    "\"value\":-1,\"value\":1}}", 400);
    assert(last_sequence == 11);
    char boundary[MQTT_CONTROL_MAX + 2];
    memset(boundary, ' ', sizeof(boundary));
    const char *keepalive = "{\"realtime\":true,\"session\":23,\"sequence\":12,\"keepalive\":true}";
    memcpy(boundary, keepalive, strlen(keepalive));
    boundary[MQTT_CONTROL_MAX + 1] = '\0';
    control_post(2, boundary, 400);
    boundary[MQTT_CONTROL_MAX] = '\0';
    control_post(2, boundary, 200);
    control_post(2, "{\"realtime\":false,\"session\":23}", 200);
    control_post(2, "{\"realtime\":true,\"session\":23,\"sequence\":5,\"speed\":0}", 409);
    control_post(2, begin, 200);
    httpd_req_t req = {.ip = 2};
    assert(http_control_get(&req) == ESP_OK && req.status == 200);
    assert(strstr(req.response, "\"tick_hz\":100"));
    assert(strstr(req.response, "\"modulation_version\":1"));
    assert(strstr(req.response, "\"udp\":{\"version\":3,"));
    req.uri = "logout";
    assert(http_server_post_handler(&req) == ESP_OK && !active_session);
    assert(http_control_get(&req) == ESP_OK && req.status == 404);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file && fread(&app, 1, sizeof(app), file) == sizeof(app));
    assert(fclose(file) == 0 && app.magic_word == ESP_APP_DESC_MAGIC_WORD);
    assert(strcmp(route.url, "/info.json") == 0 && route.type == DEFF_HTTP_PAGE_TYPE_JSON);
    check_control_http();
    httpd_req_t req = {.uri = route.url, .user_ctx = &route, .ip = 2};
    assert(http_get_json(&req, &route) == 0 && req.status == 503);
    assert(http_get_discovery(&req) == 0 && req.status == 503);
    assert(json_maker_init());
    assert(http_server_get_handler(&req) == 0 && req.status == 404);
    assert(req.status_headers == 0);
    httpd_req_t post = {.uri = "pswd secret", .ip = req.ip};
    assert(http_server_post_handler(&post) == ESP_OK && post.status == 200);
    now = HTTP_SESSION_MS - 1;
    assert(http_server_get_handler(&req) == 0 && req.status == 200);
    assert(req.status_headers == 1);
    assert(login_last_activity == now);
    now += HTTP_SESSION_MS - 1;
    assert(http_session_owner() == req.ip); /* Absolute age exceeds five minutes. */
    assert(!http_session_touch(3) && login_last_activity == HTTP_SESSION_MS - 1);
    ++now;
    assert(http_server_get_handler(&req) == 0 && req.status == 404);
    assert(http_session_owner() == 0);
    assert(http_server_post_handler(&post) == ESP_OK && post.status == 200);
    post.uri = "logout";
    assert(http_server_post_handler(&post) == ESP_OK && post.status == 200);
    assert(http_server_get_handler(&req) == 0 && req.status == 404);
    assert(http_session_owner() == 0);
    req.uri = "/discovery.json";
    req.user_ctx = NULL;
    assert(http_get_discovery(&req) == 0 && req.status == 503);
    settings_ready = true;
    assert(http_get_discovery(&req) == 0 && req.status == 503);
    mac_ready = true;
    assert(http_get_discovery(&req) == 0 && req.status == 200);
    assert(http_session_owner() == 0);
    req.ip = 3;
    http_session_refresh(req.ip);
    ++now;
    assert(http_get_discovery(&req) == 0 && req.status == 200);
    assert(http_session_owner() == 3 && login_last_activity == now - 1);
    const t_http_page_url public_page = {"/site.js", -1, NULL};
    httpd_req_t public_req = {.uri = public_page.url, .user_ctx = &public_page, .ip = req.ip};
    assert(http_server_get_handler(&public_req) == ESP_OK && login_last_activity == now - 1);
    device_name = "esp_1964";
    assert(http_get_discovery(&req) == 0 && req.status == 200);
    device_name = "\xff";
    assert(http_get_discovery(&req) == 0 && req.status == 503);
    assert(req.status_headers == 1);
    memset(app.version, 1, sizeof(app.version) - 1);
    memset(app.idf_ver, 1, sizeof(app.idf_ver) - 1);
    app.version[sizeof(app.version) - 1] = '\0';
    app.idf_ver[sizeof(app.idf_ver) - 1] = '\0';
    assert(http_get_json(&req, &route) == 0 && req.status == 200);
    app.idf_ver[sizeof(app.idf_ver) - 1] = 'x';
    assert(http_get_json(&req, &route) == 0 && req.status == 503);
    assert(req.status_headers == 2);
}
