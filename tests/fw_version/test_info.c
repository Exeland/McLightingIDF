#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "esp_ota_ops.h"
#include "json_maker.h"
#include "settings.h"
#include "led_animator.h"

static esp_app_desc_t app;
const esp_app_desc_t *esp_ota_get_app_description(void) { return &app; }
bool settings_snapshot(t_settings *settings) { (void)settings; return false; }
char *settings_protocol_val_get(int value) { (void)value; return NULL; }
char *settings_lang_val_get(int value) { (void)value; return NULL; }
char *settings_leds_order_val_get(int value) { (void)value; return NULL; }
void led_animator_getcolor(int *r, int *g, int *b) { *r = *g = *b = 0; }
int led_animator_getmode(void) { return 0; }
int led_animator_getspeed(void) { return 0; }
int led_animator_getbrightness(void) { return 0; }
bool led_animator_getpower(void) { return true; }

typedef int esp_err_t;
typedef struct { int status; } httpd_req_t;
typedef struct { const char *url; int type; void *data; } t_http_page_url;
typedef char *(t_fun_get_json_data)(void);
#define CONFIG_WEBAPP_LOCATION "/"
#define DEFF_HTTP_PAGE_TYPE_JSON 5
#define DEFF_PAGE_URL(path, kind, getter) {path, kind, (void *)(getter)}

static esp_err_t httpd_resp_send_503(httpd_req_t *req) { req->status = 503; return 0; }

static esp_err_t httpd_resp_send_template(httpd_req_t *req, int type,
                                         const char *body, size_t length, const char *location)
{
    assert(type == DEFF_HTTP_PAGE_TYPE_JSON && location == NULL);
    assert(length == strlen(body) && length < 640);
    puts(body);
    req->status = 200;
    return 0;
}

#include "http_info.inc"

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file && fread(&app, 1, sizeof(app), file) == sizeof(app));
    assert(fclose(file) == 0 && app.magic_word == ESP_APP_DESC_MAGIC_WORD);
    assert(strcmp(route.url, "/info.json") == 0 && route.type == DEFF_HTTP_PAGE_TYPE_JSON);
    httpd_req_t req = {0};
    assert(http_get_json(&req, &route) == 0 && req.status == 503);
    assert(json_maker_init());
    assert(http_get_json(&req, &route) == 0 && req.status == 200);
    memset(app.version, 1, sizeof(app.version) - 1);
    memset(app.idf_ver, 1, sizeof(app.idf_ver) - 1);
    app.version[sizeof(app.version) - 1] = '\0';
    app.idf_ver[sizeof(app.idf_ver) - 1] = '\0';
    assert(http_get_json(&req, &route) == 0 && req.status == 200);
    app.idf_ver[sizeof(app.idf_ver) - 1] = 'x';
    assert(http_get_json(&req, &route) == 0 && req.status == 503);
}
