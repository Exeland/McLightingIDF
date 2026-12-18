/*
 * @FilePath: settings.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_system.h"
#include "app_storage.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "settings.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

/* Schema defaults and value validation ranges. The NVS key mapping lives in
 * app_storage: this is the only source of default values. */
#define SETTINGS_DEF_AUTH_PASS "12345678"

enum
{
    SETTINGS_TYPE_STR,
    SETTINGS_TYPE_BOOL,
    SETTINGS_TYPE_INT
};

/* X(kind, member, default, min, max) */
#define SETTINGS_DEFAULTS(X)                                                    \
    X(SETTINGS_TYPE_STR, auth.pswd, SETTINGS_DEF_AUTH_PASS, 0, 0)                             \
    X(SETTINGS_TYPE_STR, ap.ssid, CONFIG_DEFAULT_AP_SSID, 0, 0)                               \
    X(SETTINGS_TYPE_STR, ap.pswd, CONFIG_DEFAULT_AP_PASSWORD, 0, 0)                           \
    X(SETTINGS_TYPE_STR, nw.ssid, CONFIG_DEFAULT_AP_SSID, 0, 0)                               \
    X(SETTINGS_TYPE_STR, nw.pswd, CONFIG_DEFAULT_AP_PASSWORD, 0, 0)                           \
    X(SETTINGS_TYPE_BOOL, nw_enable, false, 0, 1)                                             \
    X(SETTINGS_TYPE_INT, protocol, SETTINGS_PROTO_NONE, 0, SETTINGS_PROTOCOL_COUNT - 1)       \
    X(SETTINGS_TYPE_INT, lang, SETTINGS_LANG_RU, 0, SETTINGS_LANG_COUNT - 1)                  \
    X(SETTINGS_TYPE_INT, leds.cnt, 8, 1, WS2812_MAX_LEDS)                                    \
    X(SETTINGS_TYPE_INT, leds.order, 0, 0, SETTINGS_LED_ORDER_COUNT - 1)                      \
    X(SETTINGS_TYPE_INT, leds_anim.mode, 0, 0, SETTINGS_ANIM_MODE_MAX)                        \
    X(SETTINGS_TYPE_INT, leds_anim.color, 0xFFAA00, 0, 0xFFFFFF)                              \
    X(SETTINGS_TYPE_INT, leds_anim.speed, 128, 0, SETTINGS_ANIM_SPEED_MAX)                    \
    X(SETTINGS_TYPE_INT, leds_anim.brght, 127, 0, SETTINGS_ANIM_BRIGHTNESS_MAX)               \
    X(SETTINGS_TYPE_INT, leds_anim.power_off, 0, 0, 1)                                        \
    X(SETTINGS_TYPE_BOOL, direct_enabled, false, 0, 1) \
    X(SETTINGS_TYPE_BOOL, direct_filtered, false, 0, 1) \
    X(SETTINGS_TYPE_STR, direct_ip, "", 0, 0) \
    X(SETTINGS_TYPE_STR, mqtt.host, "", 0, 0)                                                 \
    X(SETTINGS_TYPE_STR, mqtt.base_topic, "", 0, 0)                                           \
    X(SETTINGS_TYPE_STR, mqtt.credentials.username, "", 0, 0)                                 \
    X(SETTINGS_TYPE_STR, mqtt.credentials.password, "", 0, 0)                                 \
    X(SETTINGS_TYPE_STR, mqtt.client_id, "", 0, 0)                                            \
    X(SETTINGS_TYPE_INT, mqtt.profile, MQTT_PROFILE_CUSTOM, 0, 1)                             \
    X(SETTINGS_TYPE_INT, mqtt.port, 1883, 1, 65535)                                           \
    X(SETTINGS_TYPE_BOOL, mqtt.enabled, false, 0, 1)                                          \
    X(SETTINGS_TYPE_INT, vers, SETTINGS_DEF_VERS, SETTINGS_DEF_VERS, SETTINGS_DEF_VERS)

#define FIELD_DEFAULT(kind, member, value, min, max) .member = value,
const t_settings default_set = {SETTINGS_DEFAULTS(FIELD_DEFAULT)};
#undef FIELD_DEFAULT

typedef struct
{
    size_t offset, size;
    bool str;
    int min, max;
} settings_range_t;

#define FIELD_RANGE(kind, member, value, min, max)                               \
    {offsetof(t_settings, member), sizeof(((t_settings *)0)->member), kind == SETTINGS_TYPE_STR, min, max},
static const settings_range_t settings_ranges[] = {SETTINGS_DEFAULTS(FIELD_RANGE)};
#undef FIELD_RANGE

static const char SETTINGS_TAG[] = "SETT";
const char *sett_str_lang[] = {"ru", "en"};
const char *sett_str_protocol[] = {"none", "mqtt", "mdb"};
const char *sett_str_leds_order[] = {"RGB", "GBR", "BRG", "RBG", "GRB", "BGR"};

/* Module state: fixed address, no allocation for settings or NVS scratch. */
static t_settings settings_storage;
static bool settings_ready;
static bool settings_initializing;

/* Caller holds the storage lock. */
static esp_err_t reset_locked(t_settings *candidate)
{
    return settings_make_defaults(candidate) ? app_storage_reset_settings(candidate)
                                             : ESP_ERR_INVALID_ARG;
}

/* Private helpers (task context, single-core ESP8266). */
static size_t bounded_strlen(const char *str, size_t cap)
{
    size_t len = 0;
    while (len < cap && str[len] != '\0')
    {
        ++len;
    }
    return len;
}

/* Reject truncation and support overlapping input/output. */
bool settings_update_string(char *dst, char *src, size_t cap)
{
    size_t len;
    if (dst == NULL || src == NULL || cap == 0)
    {
        return false;
    }
    len = bounded_strlen(src, cap);
    if (len == cap)
    {
        return false;
    }
    memmove(dst, src, len);
    memset(dst + len, 0, cap - len);
    return true;
}

bool settings_make_defaults(t_settings *out)
{
    uint8_t mac[6];
    size_t cap = sizeof(out->ap.ssid);
    size_t base_len = bounded_strlen(default_set.ap.ssid, cap);

    if (out == NULL)
    {
        return false;
    }

    *out = default_set;
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK && cap >= 6)
    {
        unsigned int a = mac[0] ^ mac[2] ^ mac[4];
        unsigned int b = mac[1] ^ mac[3] ^ mac[5];
        size_t prefix = base_len < cap - 6 ? base_len : cap - 6;
        memset(out->ap.ssid, 0, cap);
        (void)snprintf(out->ap.ssid, cap, "%.*s_%02X%02X", (int)prefix, default_set.ap.ssid, a, b);
    }
    else
    {
        out->ap.ssid[cap - 1] = '\0';
        ESP_LOGW(SETTINGS_TAG, "Default AP SSID: MAC unavailable or SSID buffer too small");
    }
    return settings_validate(out);
}

bool settings_direct_ip_parse(const char *text, uint32_t *ip)
{
    uint8_t bytes[4];
    for (unsigned i = 0; i < 4; ++i) {
        unsigned value = 0, digits = 0;
        while (*text >= '0' && *text <= '9') {
            value = value * 10 + (*text++ - '0');
            if (++digits > 3 || value > 255) return false;
        }
        if (!digits || *text != (i == 3 ? '\0' : '.')) return false;
        bytes[i] = value;
        if (i != 3) ++text;
    }
    uint32_t address;
    memcpy(&address, bytes, sizeof(address));
    if (!address || address == UINT32_MAX || (bytes[0] >= 224 && bytes[0] <= 239)) return false;
    *ip = address;
    return true;
}

bool settings_direct_policy_snapshot(bool *enabled, bool *filtered, uint32_t *ip)
{
    char address[sizeof(settings_storage.direct_ip)];
    taskENTER_CRITICAL();
    const bool ready = settings_ready;
    *enabled = settings_storage.direct_enabled;
    *filtered = settings_storage.direct_filtered;
    memcpy(address, settings_storage.direct_ip, sizeof(address));
    taskEXIT_CRITICAL();
    *ip = 0;
    return ready && (!*filtered || settings_direct_ip_parse(address, ip));
}

bool settings_validate(const t_settings *settings)
{
    if (!settings)
        return false;
    for (size_t i = 0; i < ARRAY_SIZE(settings_ranges); ++i)
    {
        const settings_range_t *range = &settings_ranges[i];
        const unsigned char *ptr = (const unsigned char *)settings + range->offset;
        if (range->str)
        {
            if (memchr(ptr, '\0', range->size) == NULL)
                return false;
        }
        else
        {
            int value;
            if (range->size == sizeof(bool)) value = *ptr;
            else memcpy(&value, ptr, sizeof(value));
            if (value < range->min || value > range->max)
                return false;
        }
    }
    uint32_t direct_ip;
    if ((settings->direct_filtered || settings->direct_ip[0]) &&
        !settings_direct_ip_parse(settings->direct_ip, &direct_ip)) return false;
    return true;
}

/* Public API */
t_settings *settings_get(void)
{
    t_settings *result;
    taskENTER_CRITICAL();
    result = settings_ready ? &settings_storage : NULL;
    taskEXIT_CRITICAL();
    return result;
}

t_settings *get_settings(void)
{
    return settings_get();
}

bool settings_snapshot(t_settings *out)
{
    bool ready;
    if (out == NULL)
    {
        return false;
    }
    taskENTER_CRITICAL();
    ready = settings_ready;
    if (ready)
    {
        *out = settings_storage;
    }
    taskEXIT_CRITICAL();
    return ready;
}

bool settings_auth_password_matches(const char *password)
{
    if (password == NULL || password[0] == '\0')
    {
        return false;
    }

    taskENTER_CRITICAL();
    const bool matches = settings_ready && strcmp(settings_storage.auth.pswd, password) == 0;
    taskEXIT_CRITICAL();
    return matches;
}

/* Setters use short critical sections; do not hold them across NVS calls. */
#define DEFINE_STRING_SETTER(name, member)                                                                              \
    bool name(char *value)                                                                                              \
    {                                                                                                                   \
        bool ok;                                                                                                        \
        taskENTER_CRITICAL();                                                                                           \
        ok = settings_ready && settings_update_string(settings_storage.member, value, sizeof(settings_storage.member)); \
        taskEXIT_CRITICAL();                                                                                            \
        return ok;                                                                                                      \
    }
DEFINE_STRING_SETTER(settings_update_auth_pswd, auth.pswd)
DEFINE_STRING_SETTER(settings_update_ap_ssid, ap.ssid)
DEFINE_STRING_SETTER(settings_update_ap_pswd, ap.pswd)
DEFINE_STRING_SETTER(settings_update_nw_ssid, nw.ssid)
DEFINE_STRING_SETTER(settings_update_nw_pswd, nw.pswd)
#undef DEFINE_STRING_SETTER

#define DEFINE_INT_SETTER(name, member, lower, upper) \
    bool name(int value)                              \
    {                                                 \
        bool ready;                                   \
        if (value < (lower) || value > (upper))       \
        {                                             \
            return false;                             \
        }                                             \
        taskENTER_CRITICAL();                         \
        ready = settings_ready;                       \
        if (ready)                                    \
        {                                             \
            settings_storage.member = value;          \
        }                                             \
        taskEXIT_CRITICAL();                          \
        return ready;                                 \
    }
DEFINE_INT_SETTER(settings_update_protocol, protocol, 0, SETTINGS_PROTOCOL_COUNT - 1)
DEFINE_INT_SETTER(settings_update_lang, lang, 0, SETTINGS_LANG_COUNT - 1)
DEFINE_INT_SETTER(settings_update_leds_order, leds.order, 0, SETTINGS_LED_ORDER_COUNT - 1)
DEFINE_INT_SETTER(settings_update_leds_cnt, leds.cnt, 1, WS2812_MAX_LEDS)
DEFINE_INT_SETTER(settings_update_ledsanim_mode, leds_anim.mode, 0, SETTINGS_ANIM_MODE_MAX)
DEFINE_INT_SETTER(settings_update_ledsanim_color, leds_anim.color, 0, 0xFFFFFF)
DEFINE_INT_SETTER(settings_update_ledsanim_speed, leds_anim.speed, 0, SETTINGS_ANIM_SPEED_MAX)
DEFINE_INT_SETTER(settings_update_ledsanim_brght, leds_anim.brght, 0, SETTINGS_ANIM_BRIGHTNESS_MAX)
#undef DEFINE_INT_SETTER

bool settings_update_str_lang(char *lang)
{
    size_t i;
    if (lang == NULL)
    {
        return false;
    }
    for (i = 0; i < ARRAY_SIZE(sett_str_lang); ++i)
    {
        if (strcmp(lang, sett_str_lang[i]) == 0)
        {
            return settings_update_lang((int)i);
        }
    }
    return false;
}

bool settings_update_str_sys_leds_order(char *order)
{
    size_t i;
    if (order == NULL)
    {
        return false;
    }
    for (i = 0; i < ARRAY_SIZE(sett_str_leds_order); ++i)
    {
        if (strcmp(order, sett_str_leds_order[i]) == 0)
        {
            return settings_update_leds_order((int)i);
        }
    }
    return false;
}

bool settings_update_ledsanim(t_settings_ledanim *anim)
{
    t_settings_ledanim value;
    bool ready;
    if (anim == NULL)
    {
        return false;
    }
    taskENTER_CRITICAL();
    value = *anim;
    ready = settings_ready && value.mode >= 0 && value.mode <= SETTINGS_ANIM_MODE_MAX &&
            value.color >= 0 && value.color <= 0xFFFFFF && value.speed >= 0 &&
            value.speed <= SETTINGS_ANIM_SPEED_MAX && value.brght >= 0 &&
            value.brght <= SETTINGS_ANIM_BRIGHTNESS_MAX &&
            value.power_off >= 0 && value.power_off <= 1;
    if (ready)
    {
        settings_storage.leds_anim = value;
    }
    taskEXIT_CRITICAL();
    return ready;
}

bool settings_update_nw_enable(bool enabled)
{
    bool ready;
    taskENTER_CRITICAL();
    ready = settings_ready;
    if (ready)
    {
        settings_storage.nw_enable = enabled;
    }
    taskEXIT_CRITICAL();
    return ready;
}

bool settings_update_mqtt(const t_settings_mqtt *mqtt)
{
    bool ready;
    if (!mqtt)
    {
        return false;
    }
    taskENTER_CRITICAL();
    ready = settings_ready;
    if (ready)
    {
        settings_storage.mqtt = *mqtt;
    }
    taskEXIT_CRITICAL();
    return ready;
}

bool get_default_settings(void)
{
    t_settings candidate;
    bool ready;
    if (!settings_make_defaults(&candidate))
    {
        return false;
    }
    taskENTER_CRITICAL();
    ready = settings_ready;
    if (ready)
    {
        settings_storage = candidate;
    }
    taskEXIT_CRITICAL();
    return ready;
}

bool settings_read_nvs(t_settings *set)
{
    t_settings candidate;
    bool fresh;
    esp_err_t err;
    if (set == NULL || !app_storage_lock())
    {
        return false;
    }
    err = app_storage_read_settings(&candidate, &fresh);
    if (err == ESP_OK)
    {
        taskENTER_CRITICAL();
        *set = candidate;
        taskEXIT_CRITICAL();
    }
    app_storage_unlock();
    if (err != ESP_OK)
    {
        ESP_LOGE(SETTINGS_TAG, "Settings read failed: %d", (int)err);
    }
    return err == ESP_OK;
}

bool settings_write_nvs(t_settings *set)
{
    t_settings snapshot;
    esp_err_t err;
    if (set == NULL || !app_storage_lock())
    {
        return false;
    }
    /* Acquire NVS lock first so concurrent saves cannot reorder snapshots. */
    taskENTER_CRITICAL();
    snapshot = *set;
    taskEXIT_CRITICAL();
    err = app_storage_write_settings(&snapshot);
    app_storage_unlock();
    if (err != ESP_OK)
    {
        ESP_LOGE(SETTINGS_TAG, "Settings write failed: %d", (int)err);
    }
    return err == ESP_OK;
}

char *settings_protocol_val_get(int index)
{
    return index >= 0 && (size_t)index < ARRAY_SIZE(sett_str_protocol) ? (char *)sett_str_protocol[index] : NULL;
}

char *settings_leds_order_val_get(int index)
{
    return index >= 0 && (size_t)index < ARRAY_SIZE(sett_str_leds_order) ? (char *)sett_str_leds_order[index] : NULL;
}

char *settings_lang_val_get(int index)
{
    return index >= 0 && (size_t)index < ARRAY_SIZE(sett_str_lang) ? (char *)sett_str_lang[index] : NULL;
}

bool settings_save(void)
{
    return settings_write_nvs(settings_get());
}

esp_err_t settings_commit_fields(t_settings *patch, const settings_field_span_t *fields, size_t count)
{
    if (!patch || !fields || !count) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < count; ++i)
        if (fields[i].offset >= sizeof(t_settings) || fields[i].size > sizeof(t_settings) - fields[i].offset)
            return ESP_ERR_INVALID_ARG;
    if (!app_storage_lock()) return ESP_ERR_INVALID_STATE;
    t_settings *next = malloc(sizeof(*next));
    if (!next) {
        app_storage_unlock();
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (settings_snapshot(next)) {
        for (size_t i = 0; i < count; ++i)
            memcpy((char *)next + fields[i].offset, (const char *)patch + fields[i].offset, fields[i].size);
        err = settings_validate(next) ? app_storage_write_settings(next) : ESP_ERR_INVALID_ARG;
        if (err == ESP_OK) {
            taskENTER_CRITICAL();
            for (size_t i = 0; i < count; ++i)
                memcpy((char *)&settings_storage + fields[i].offset, (const char *)next + fields[i].offset, fields[i].size);
            taskEXIT_CRITICAL();
        }
    }
    free(next);
    app_storage_unlock();
    return err;
}

bool settings_init(void)
{
    t_settings candidate;
    esp_err_t err;
    bool fresh = false;

    taskENTER_CRITICAL();
    if (settings_ready || settings_initializing)
    {
        bool ready = settings_ready;
        taskEXIT_CRITICAL();
        return ready;
    }
    settings_initializing = true;
    taskEXIT_CRITICAL();

    err = app_storage_prepare();
    if (err == ESP_OK)
    {
        if (!app_storage_lock())
        {
            err = ESP_ERR_INVALID_STATE;
        }
        else
        {
            err = app_storage_read_settings(&candidate, &fresh);
            if (fresh)
            {
                err = settings_make_defaults(&candidate) ? app_storage_write_settings(&candidate) : ESP_ERR_INVALID_ARG;
            }
            else if (err != ESP_OK)
            {
                ESP_LOGW(SETTINGS_TAG, "Settings read failed (%d); resetting SETT", (int)err);
                err = reset_locked(&candidate);
            }
            app_storage_unlock();
        }
    }

    taskENTER_CRITICAL();
    if (err == ESP_OK)
    {
        settings_storage = candidate;
        settings_ready = true;
    }
    settings_initializing = false;
    taskEXIT_CRITICAL();
    if (err != ESP_OK)
    {
        ESP_LOGE(SETTINGS_TAG, "Settings initialization failed: %d", (int)err);
    }
    return err == ESP_OK;
}

/* Physical recovery at startup. */
bool settings_factory_reset(void)
{
    t_settings candidate;
    esp_err_t err;

    taskENTER_CRITICAL();
    if (settings_ready || settings_initializing)
    {
        taskEXIT_CRITICAL();
        return false;
    }
    settings_initializing = true;
    taskEXIT_CRITICAL();

    err = app_storage_prepare();
    if (err == ESP_OK)
    {
        if (!app_storage_lock())
        {
            err = ESP_ERR_INVALID_STATE;
        }
        else
        {
            err = reset_locked(&candidate);
            app_storage_unlock();
        }
    }
    taskENTER_CRITICAL();
    if (err == ESP_OK)
    {
        settings_storage = candidate;
        settings_ready = true;
    }
    settings_initializing = false;
    taskEXIT_CRITICAL();
    if (err != ESP_OK)
        ESP_LOGE(SETTINGS_TAG, "Factory reset failed: %d", (int)err);
    return err == ESP_OK;
}
