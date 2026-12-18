/*
 * json_maker.c
 *
 *  Created on: Dec 22, 2021
 *      Author: exeland
 */

#include "json_maker.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "firmware_git.h"
#include "../../main/led_animator.h"
#include "../settings/settings.h"
#include "../mqtt_control/mqtt_service.h"

#define JSON_MAKER_BUFF_LEN 640U
/* Current Settings enum labels are none/mqtt/mdb, ru/en and RGB permutations. */
#define JSON_ENUM_TEXT_MAX 16U
#define HTTP_API_VERSION 1
#define DISCOVERY_API_VERSION 1

/* One shared buffer; caller owns it from lock through HTTP send. */
static char json_print_buff[JSON_MAKER_BUFF_LEN];
static SemaphoreHandle_t json_mutex;
static TaskHandle_t json_owner;

typedef struct
{
    size_t length;
    bool error;
} json_writer_t;

static bool json_owned(void)
{
    bool owned;
    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    taskENTER_CRITICAL();
    owned = self != NULL && json_owner == self;
    taskEXIT_CRITICAL();
    return owned;
}

static void json_append_bytes(json_writer_t *wr, const char *data, size_t size)
{
    if (wr->error)
        return;
    if (size >= sizeof(json_print_buff) - wr->length) {
        wr->error = true;
        return;
    }
    memcpy(json_print_buff + wr->length, data, size);
    wr->length += size;
    json_print_buff[wr->length] = '\0';
}

static void json_append(json_writer_t *wr, const char *text)
{
    json_append_bytes(wr, text, strlen(text));
}

/* Return the length of one valid UTF-8 scalar, or zero. Reject overlong
 * sequences, surrogate code points, truncated sequences and > U+10FFFF. */
static size_t json_utf8_length(const unsigned char *p, size_t available)
{
    unsigned char lead = p[0];
    size_t n;
    if (lead >= 0xc2 && lead <= 0xdf)
        n = 2;
    else if (lead >= 0xe0 && lead <= 0xef)
        n = 3;
    else if (lead >= 0xf0 && lead <= 0xf4)
        n = 4;
    else
        return 0;
    if (available < n)
        return 0;
    for (size_t i = 1; i < n; ++i)
        if ((p[i] & 0xc0U) != 0x80U)
            return 0;
    if ((lead == 0xe0 && p[1] < 0xa0) ||
        (lead == 0xed && p[1] >= 0xa0) ||
        (lead == 0xf0 && p[1] < 0x90) ||
        (lead == 0xf4 && p[1] >= 0x90))
        return 0;
    return n;
}

/* capacity includes the required NUL. Never read beyond a Settings field.
 * Invalid UTF-8 fails closed rather than silently changing credentials. */
static void json_append_string(json_writer_t *wr, const char *text, size_t capacity)
{
    static const char hex[] = "0123456789abcdef";
    size_t len = 0;
    if (wr->error)
        return;
    if (text == NULL) {
        wr->error = true;
        return;
    }
    while (len < capacity && text[len] != '\0')
        ++len;
    if (len == capacity) {
        wr->error = true;
        return;
    }
    json_append(wr, "\"");
    for (size_t i = 0; i < len && !wr->error;) {
        unsigned char c = (unsigned char)text[i];
        if (c == '"' || c == '\\') {
            char escaped[] = {'\\', (char)c};
            json_append_bytes(wr, escaped, sizeof(escaped));
            ++i;
        } else if (c < 0x20U) {
            char escaped[] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 0x0fU]};
            json_append_bytes(wr, escaped, sizeof(escaped));
            ++i;
        } else if (c < 0x80U) {
            json_append_bytes(wr, text + i, 1);
            ++i;
        } else {
            size_t n = json_utf8_length((const unsigned char *)text + i, len - i);
            if (n == 0) {
                wr->error = true;
                break;
            }
            json_append_bytes(wr, text + i, n);
            i += n;
        }
    }
    json_append(wr, "\"");
}

static void json_append_int(json_writer_t *wr, int value)
{
    char text[sizeof("-2147483648")];
    int n = snprintf(text, sizeof(text), "%d", value);
    if (n < 0 || (size_t)n >= sizeof(text)) {
        wr->error = true;
        return;
    }
    json_append_bytes(wr, text, (size_t)n);
}

static char *json_finish(const json_writer_t *wr)
{
    if (wr->error) {
        memset(json_print_buff, 0, sizeof(json_print_buff));
        return NULL;
    }
    return json_print_buff;
}

bool json_maker_init(void)
{
    taskENTER_CRITICAL();
    bool ready = json_mutex != NULL;
    taskEXIT_CRITICAL();
    if (ready)
        return true;

    SemaphoreHandle_t candidate = xSemaphoreCreateMutex();
    if (candidate == NULL) {
        ESP_LOGE("JSONMAKER", "Cannot create JSON mutex");
        return false;
    }
    taskENTER_CRITICAL();
    if (json_mutex == NULL) {
        json_mutex = candidate;
        candidate = NULL;
    }
    taskEXIT_CRITICAL();
    if (candidate != NULL)
        vSemaphoreDelete(candidate);
    return true;
}

bool lock_json_buffer(TickType_t ticks)
{
    SemaphoreHandle_t mutex;
    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    taskENTER_CRITICAL();
    mutex = json_mutex;
    bool recursive = json_owner == self;
    taskEXIT_CRITICAL();
    if (self == NULL || mutex == NULL || recursive ||
        xSemaphoreTake(mutex, ticks) != pdTRUE)
        return false;
    taskENTER_CRITICAL();
    json_owner = self;
    taskEXIT_CRITICAL();
    return true;
}

void unlock_json_buffer(void)
{
    if (!json_owned())
        return;
    /* The existing WEB API returns credentials. Do not retain them here. */
    memset(json_print_buff, 0, sizeof(json_print_buff));
    taskENTER_CRITICAL();
    json_owner = NULL;
    taskEXIT_CRITICAL();
    xSemaphoreGive(json_mutex);
}

char *get_state_json_data(void)
{
    if (!json_owned())
        return NULL;
    int color[3];
    led_animator_getcolor(&color[0], &color[1], &color[2]);
    int n = snprintf(json_print_buff, sizeof(json_print_buff),
                     "{\"mode\":%d,\"speed\":%d,\"brghtns\":%d,\"color\":[%d,%d,%d],\"state\":\"%s\"}",
                     led_animator_getmode(), led_animator_getspeed(),
                     led_animator_getbrightness(), color[0], color[1], color[2],
                     led_animator_getpower() ? "ON" : "OFF");
    json_writer_t wr = {0, n < 0 || (size_t)n >= sizeof(json_print_buff)};
    return json_finish(&wr);
}

char *get_info_json_data(void)
{
    if (!json_owned())
        return NULL;

    const esp_app_desc_t *app = esp_ota_get_app_description();
    json_writer_t wr = {0};
    json_append(&wr, "{\"firmware\":\"McLightingIDF\",\"version\":");
    json_append_string(&wr, app->version, sizeof(app->version));
    json_append(&wr, ",\"api_version\":");
    json_append_int(&wr, HTTP_API_VERSION);
    json_append(&wr, ",\"git_revision\":");
    json_append_string(&wr, FIRMWARE_GIT_REVISION, sizeof(FIRMWARE_GIT_REVISION));
    json_append(&wr, ",\"sdk_version\":");
    json_append_string(&wr, app->idf_ver, sizeof(app->idf_ver));
    json_append(&wr, "}");
    return json_finish(&wr);
}

char *get_discovery_json_data(void)
{
    t_settings sett;
    char id[24];
    if (!json_owned() || !settings_snapshot(&sett) || !mqtt_service_device_id(id))
        return NULL;

    const esp_app_desc_t *app = esp_ota_get_app_description();
    json_writer_t wr = {0};
    json_append(&wr, "{\"type\":\"McLighting\",\"name\":");
    json_append_string(&wr, sett.ap.ssid, sizeof(sett.ap.ssid));
    json_append(&wr, ",\"id\":");
    json_append_string(&wr, id, sizeof(id));
    json_append(&wr, ",\"firmware\":\"McLightingIDF\",\"version\":");
    json_append_string(&wr, app->version, sizeof(app->version));
    json_append(&wr, ",\"api_version\":");
    json_append_int(&wr, DISCOVERY_API_VERSION);
    json_append(&wr, "}");
    return json_finish(&wr);
}

char *get_sett_auth_json_data(void)
{
    t_settings sett;
    if (!json_owned() || !settings_snapshot(&sett))
        return NULL;
    json_writer_t wr = {0};
    json_append(&wr, "{\"pswd\":");
    json_append_string(&wr, sett.auth.pswd, sizeof(sett.auth.pswd));
    json_append(&wr, "}");
    return json_finish(&wr);
}

char *get_sett_ap_json_data(void)
{
    t_settings sett;
    if (!json_owned() || !settings_snapshot(&sett))
        return NULL;
    json_writer_t wr = {0};
    json_append(&wr, "{\"ssid\":");
    json_append_string(&wr, sett.ap.ssid, sizeof(sett.ap.ssid));
    json_append(&wr, ",\"pswd\":");
    json_append_string(&wr, sett.ap.pswd, sizeof(sett.ap.pswd));
    json_append(&wr, "}");
    return json_finish(&wr);
}

char *get_sett_nw_json_data(void)
{
    t_settings sett;
    if (!json_owned() || !settings_snapshot(&sett))
        return NULL;
    json_writer_t wr = {0};
    json_append(&wr, sett.nw_enable ? "{\"enbl\":true,\"ssid\":" : "{\"enbl\":false,\"ssid\":");
    json_append_string(&wr, sett.nw.ssid, sizeof(sett.nw.ssid));
    json_append(&wr, ",\"pswd\":");
    json_append_string(&wr, sett.nw.pswd, sizeof(sett.nw.pswd));
    json_append(&wr, ",\"proto\":");
    json_append_string(&wr, settings_protocol_val_get(sett.protocol), JSON_ENUM_TEXT_MAX);
    json_append(&wr, "}");
    return json_finish(&wr);
}

char *get_sett_sys_json_data(void)
{
    t_settings sett;
    if (!json_owned() || !settings_snapshot(&sett))
        return NULL;
    json_writer_t wr = {0};
    json_append(&wr, "{\"lang\":");
    json_append_string(&wr, settings_lang_val_get(sett.lang), JSON_ENUM_TEXT_MAX);
    json_append(&wr, ",\"led_cnt\":");
    json_append_int(&wr, sett.leds.cnt);
    json_append(&wr, ",\"led_order\":");
    json_append_string(&wr, settings_leds_order_val_get(sett.leds.order), JSON_ENUM_TEXT_MAX);
    json_append(&wr, sett.direct_enabled ? ",\"direct_enabled\":true" : ",\"direct_enabled\":false");
    json_append(&wr, sett.direct_filtered ? ",\"direct_filtered\":true" : ",\"direct_filtered\":false");
    json_append(&wr, ",\"direct_ip\":");
    json_append_string(&wr, sett.direct_ip, sizeof(sett.direct_ip));
    json_append(&wr, "}");
    return json_finish(&wr);
}
