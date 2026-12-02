/*
 * @FilePath: settings.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_system.h"
#include "nvs.h"
#include "nvs_sync.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "settings.h"

/* Configuration and persistent schema. Do not change existing NVS keys/types
 * or the version without an explicit migration. Version is written last. */
#define DEF_SETT_VERS 4
#define DEF_AUTH_PASS "12345678"
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define MAX_SIZE(a, b) ((a) > (b) ? (a) : (b))
#define SETTINGS_STRING_CAP MAX_SIZE(SETTINGS_AUTH_PW_SZ, MAX_SIZE(SETTINGS_SSID_MAX_SZ, SETTINGS_PW_MAX_SZ))
#define SETTINGS_LED_ORDER_COUNT 6
#define SETTINGS_LANG_COUNT 2
#define SETTINGS_PROTOCOL_COUNT 3

/* X(kind, member, NVS key, default, min, max) */
#define SETTINGS_FIELDS(X)                                                      \
    X(STR, auth.pswd, "s3", DEF_AUTH_PASS, 0, 0)                                \
    X(STR, ap.ssid, "s4", CONFIG_DEFAULT_AP_SSID, 0, 0)                         \
    X(STR, ap.pswd, "s5", CONFIG_DEFAULT_AP_PASSWORD, 0, 0)                     \
    X(STR, nw.ssid, "s6", CONFIG_DEFAULT_AP_SSID, 0, 0)                         \
    X(STR, nw.pswd, "s7", CONFIG_DEFAULT_AP_PASSWORD, 0, 0)                     \
    X(BOOL, nw_enable, "s2", false, 0, 1)                                       \
    X(INT, protocol, "s8", SETTINGS_PROTO_NONE, 0, SETTINGS_PROTOCOL_COUNT - 1) \
    X(INT, lang, "s16", SETTINGS_LANG_RU, 0, SETTINGS_LANG_COUNT - 1)           \
    X(INT, leds.cnt, "s17", 8, 1, SETTINGS_LED_COUNT_MAX)                       \
    X(INT, leds.order, "s18", 0, 0, SETTINGS_LED_ORDER_COUNT - 1)               \
    X(INT, leds_anim.mode, "s19", 0, 0, SETTINGS_ANIM_MODE_MAX)                 \
    X(INT, leds_anim.color, "s20", 0xFFAA00, 0, 0xFFFFFF)                       \
    X(INT, leds_anim.speed, "s21", 128, 0, SETTINGS_ANIM_SPEED_MAX)             \
    X(INT, leds_anim.brght, "s22", 127, 0, SETTINGS_ANIM_BRIGHTNESS_MAX)        \
    X(INT, vers, "s1", DEF_SETT_VERS, DEF_SETT_VERS, DEF_SETT_VERS)

typedef enum
{
    FIELD_STR,
    FIELD_BOOL,
    FIELD_INT
} settings_field_kind_t;

typedef struct
{
    const char *key;
    size_t offset;
    size_t size;
    settings_field_kind_t kind;
    int min;
    int max;
} settings_field_t;

/* Constants and tables */
static const char SETTINGS_TAG[] = "SETT";
const char *settings_nvs_namespace = "SETT";
const char *sett_str_lang[] = {"ru", "en"};
const char *sett_str_protocol[] = {"none", "mqtt", "mdb"};
const char *sett_str_leds_order[] = {"RGB", "GBR", "BRG", "RBG", "GRB", "BGR"};

#define FIELD_DEFAULT(kind, member, key, value, min, max) .member = value,
const t_settings default_set = {SETTINGS_FIELDS(FIELD_DEFAULT)};
#undef FIELD_DEFAULT

#define FIELD_DESCRIPTOR(kind, member, key, value, min, max) \
    {key, offsetof(t_settings, member), sizeof(((t_settings *)0)->member), FIELD_##kind, min, max},
static const settings_field_t settings_fields[] = {SETTINGS_FIELDS(FIELD_DESCRIPTOR)};
#undef FIELD_DESCRIPTOR

/* Module state: fixed address, no allocation for settings or NVS scratch. */
static t_settings settings_storage;
static bool settings_ready;
static bool settings_initializing;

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

static bool settings_valid(const t_settings *set)
{
    size_t i;
    if (set == NULL)
    {
        return false;
    }
    for (i = 0; i < ARRAY_SIZE(settings_fields); ++i)
    {
        const settings_field_t *field = &settings_fields[i];
        const unsigned char *ptr = (const unsigned char *)set + field->offset;
        if (field->kind == FIELD_STR)
        {
            if (memchr(ptr, '\0', field->size) == NULL)
            {
                return false;
            }
        }
        else if (field->kind == FIELD_INT)
        {
            int value;
            memcpy(&value, ptr, sizeof(value));
            if (value < field->min || value > field->max)
            {
                return false;
            }
        }
    }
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
    return settings_valid(out);
}

static esp_err_t read_field(nvs_handle handle, const settings_field_t *field, t_settings *set)
{
    unsigned char *dst = (unsigned char *)set + field->offset;
    esp_err_t err;
    uint32_t value;

    if (field->kind == FIELD_STR)
    {
        char buffer[SETTINGS_STRING_CAP];
        size_t len = field->size;
        const char *end;
        err = nvs_get_blob(handle, field->key, buffer, &len);
        if (err != ESP_OK)
        {
            return err;
        }
        if (len == 0 || len > field->size)
        {
            return ESP_ERR_INVALID_SIZE;
        }
        end = memchr(buffer, '\0', len);
        if (end == NULL)
        {
            return ESP_ERR_INVALID_SIZE;
        }
        memset(dst, 0, field->size);
        memcpy(dst, buffer, (size_t)(end - buffer));
        return ESP_OK;
    }

    err = nvs_get_u32(handle, field->key, &value);
    if (err != ESP_OK)
    {
        return err;
    }
    if (field->kind == FIELD_BOOL)
    {
        /* Legacy encoding was 0 / 0xFFFF; accept canonical 0 / 1 too. */
        bool flag;
        if (value != 0 && value != 1 && value != UINT32_C(0xFFFF))
        {
            return ESP_ERR_INVALID_ARG;
        }
        flag = value != 0;
        memcpy(dst, &flag, sizeof(flag));
    }
    else
    {
        int number;
        if (value > (uint32_t)INT_MAX || value < (uint32_t)field->min || value > (uint32_t)field->max)
        {
            return ESP_ERR_INVALID_ARG;
        }
        number = (int)value;
        memcpy(dst, &number, sizeof(number));
    }
    return ESP_OK;
}

static esp_err_t write_field(nvs_handle handle, const settings_field_t *field,
                             const t_settings *set, bool *changed)
{
    const unsigned char *src = (const unsigned char *)set + field->offset;
    esp_err_t err;

    if (field->kind == FIELD_STR)
    {
        char buffer[SETTINGS_STRING_CAP];
        size_t len = field->size;
        size_t text_len = bounded_strlen((const char *)src, field->size);
        err = nvs_get_blob(handle, field->key, buffer, &len);
        if (err == ESP_OK && len <= field->size && len > text_len &&
            memcmp(buffer, src, text_len) == 0 && buffer[text_len] == '\0')
        {
            return ESP_OK;
        }
        if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND)
        {
            return err;
        }
        /* Use the schema size, never the length returned by nvs_get_blob(). */
        memset(buffer, 0, field->size);
        memcpy(buffer, src, text_len);
        err = nvs_set_blob(handle, field->key, buffer, field->size);
    }
    else
    {
        uint32_t old_value;
        uint32_t new_value;
        if (field->kind == FIELD_BOOL)
        {
            bool flag;
            memcpy(&flag, src, sizeof(flag));
            new_value = flag ? UINT32_C(0xFFFF) : 0;
        }
        else
        {
            int number;
            memcpy(&number, src, sizeof(number));
            new_value = (uint32_t)number;
        }
        err = nvs_get_u32(handle, field->key, &old_value);
        if (err == ESP_OK && old_value == new_value)
        {
            return ESP_OK;
        }
        if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND)
        {
            return err;
        }
        err = nvs_set_u32(handle, field->key, new_value);
    }
    if (err == ESP_OK)
    {
        *changed = true;
    }
    return err;
}

/* Caller holds nvs_sync_lock. Only a missing namespace is a fresh store. */
static esp_err_t read_locked(t_settings *out, bool *fresh)
{
    nvs_handle handle;
    esp_err_t err;
    uint32_t version;
    size_t i;
    t_settings candidate = {0};
    const settings_field_t *version_field = &settings_fields[ARRAY_SIZE(settings_fields) - 1];

    *fresh = false;
    err = nvs_open(settings_nvs_namespace, NVS_READONLY, &handle);
    if (err != ESP_OK)
    {
        *fresh = (err == ESP_ERR_NVS_NOT_FOUND);
        return err;
    }
    err = nvs_get_u32(handle, version_field->key, &version);
    if (err == ESP_OK && version != DEF_SETT_VERS)
    {
        ESP_LOGE(SETTINGS_TAG, "Unsupported NVS settings version: %lu", (unsigned long)version);
        err = ESP_ERR_INVALID_VERSION;
    }
    if (err == ESP_OK)
    {
        candidate.vers = (int)version;
        for (i = 0; i + 1 < ARRAY_SIZE(settings_fields); ++i)
        {
            const settings_field_t *field = &settings_fields[i];
            err = read_field(handle, field, &candidate);
            if (err != ESP_OK)
            {
                ESP_LOGE(SETTINGS_TAG, "NVS read failed for key %s: %d", field->key, (int)err);
                break;
            }
        }
    }
    nvs_close(handle);
    if (err == ESP_OK && !settings_valid(&candidate))
    {
        err = ESP_ERR_INVALID_ARG;
    }
    if (err == ESP_OK)
    {
        *out = candidate;
    }
    return err;
}

static esp_err_t write_locked(const t_settings *set)
{
    nvs_handle handle;
    bool changed = false;
    size_t i;
    esp_err_t err;
    uint32_t version;
    const settings_field_t *version_field = &settings_fields[ARRAY_SIZE(settings_fields) - 1];

    if (!settings_valid(set))
    {
        return ESP_ERR_INVALID_ARG;
    }
    err = nvs_open(settings_nvs_namespace, NVS_READWRITE, &handle);
    if (err != ESP_OK)
    {
        return err;
    }
    /* Do not overwrite another schema version even on explicit save. */
    err = nvs_get_u32(handle, version_field->key, &version);
    if (err == ESP_OK && version != DEF_SETT_VERS)
    {
        err = ESP_ERR_INVALID_VERSION;
    }
    else if (err == ESP_ERR_NVS_NOT_FOUND)
    {
        err = ESP_OK;
    }
    if (err == ESP_OK)
    {
        for (i = 0; i < ARRAY_SIZE(settings_fields); ++i)
        {
            err = write_field(handle, &settings_fields[i], set, &changed);
            if (err != ESP_OK)
            {
                ESP_LOGE(SETTINGS_TAG, "NVS write failed for key %s: %d", settings_fields[i].key, (int)err);
                break;
            }
        }
    }
    if (err == ESP_OK)
    {
        /* Commit even after a no-change save: a previous commit may have failed. */
        err = nvs_commit(handle);
        if (changed && err == ESP_OK)
        {
            ESP_LOGD(SETTINGS_TAG, "Settings saved");
        }
    }
    nvs_close(handle);
    return err;
}

/* Caller holds nvs_sync_lock. Only erase the application settings namespace. */
static esp_err_t reset_locked(t_settings *candidate)
{
    if (!settings_make_defaults(candidate))
    {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle handle;
    esp_err_t err = nvs_open(settings_nvs_namespace, NVS_READWRITE, &handle);
    if (err == ESP_OK)
    {
        err = nvs_erase_all(handle);
        if (err == ESP_OK)
            err = nvs_commit(handle);
        nvs_close(handle);
    }
    return err == ESP_OK ? write_locked(candidate) : err;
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
DEFINE_INT_SETTER(settings_update_leds_cnt, leds.cnt, 1, SETTINGS_LED_COUNT_MAX)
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
            value.brght <= SETTINGS_ANIM_BRIGHTNESS_MAX;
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
    if (set == NULL || !nvs_sync_lock(portMAX_DELAY))
    {
        return false;
    }
    err = read_locked(&candidate, &fresh);
    if (err == ESP_OK)
    {
        taskENTER_CRITICAL();
        *set = candidate;
        taskEXIT_CRITICAL();
    }
    nvs_sync_unlock();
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
    if (set == NULL || !nvs_sync_lock(portMAX_DELAY))
    {
        return false;
    }
    /* Acquire NVS lock first so concurrent saves cannot reorder snapshots. */
    taskENTER_CRITICAL();
    snapshot = *set;
    taskEXIT_CRITICAL();
    err = write_locked(&snapshot);
    nvs_sync_unlock();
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

    err = nvs_sync_create();
    if (err == ESP_OK)
    {
        if (!nvs_sync_lock(portMAX_DELAY))
        {
            err = ESP_ERR_INVALID_STATE;
        }
        else
        {
            err = read_locked(&candidate, &fresh);
            if (fresh)
            {
                err = settings_make_defaults(&candidate) ? write_locked(&candidate) : ESP_ERR_INVALID_ARG;
            }
            else if (err != ESP_OK)
            {
                ESP_LOGW(SETTINGS_TAG, "Settings read failed (%d); resetting SETT", (int)err);
                err = reset_locked(&candidate);
            }
            nvs_sync_unlock();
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

    err = nvs_sync_create();
    if (err == ESP_OK)
    {
        if (!nvs_sync_lock(portMAX_DELAY))
        {
            err = ESP_ERR_INVALID_STATE;
        }
        else
        {
            err = reset_locked(&candidate);
            nvs_sync_unlock();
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
