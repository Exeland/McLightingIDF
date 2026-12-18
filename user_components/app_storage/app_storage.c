/*
 * @FilePath: app_storage.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-03
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#include "app_storage.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "nvs_sync.h"
#include "../settings/settings.h"
#include "../settings/mqtt_settings.h"

#define MAP_NAMESPACE "LED_MAP"
#define MAP_KEY "map"

/* Persistent NVS schema. Defaults and value ranges live in the settings
 * component; here only the key mapping and the storage encoding. Do not
 * change existing NVS keys/types or the version without an explicit
 * migration. Version is written last. Add-only key growth (the mqtt block)
 * stays on this version: readers tolerate the absent keys and keep their
 * defaults. */
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define MAX_SIZE(a, b) ((a) > (b) ? (a) : (b))
#define SETTINGS_STRING_CAP MAX_SIZE(SETTINGS_AUTH_PW_SZ, MAX_SIZE(SETTINGS_SSID_MAX_SZ, MAX_SIZE(SETTINGS_PW_MAX_SZ, SETTINGS_MQTT_HOST_SZ)))

/* X(kind, member, NVS key) */
#define SETTINGS_FIELDS(X)                   \
    X(STR, auth.pswd, "s3")                  \
    X(STR, ap.ssid, "s4")                    \
    X(STR, ap.pswd, "s5")                    \
    X(STR, nw.ssid, "s6")                    \
    X(STR, nw.pswd, "s7")                    \
    X(BOOL, nw_enable, "s2")                 \
    X(INT, protocol, "s8")                   \
    X(INT, lang, "s16")                      \
    X(INT, leds.cnt, "s17")                  \
    X(INT, leds.order, "s18")                \
    X(INT, leds_anim.mode, "s19")            \
    X(INT, leds_anim.color, "s20")           \
    X(INT, leds_anim.speed, "s21")           \
    X(INT, leds_anim.brght, "s22")           \
    X(INT, leds_anim.power_off, "s23")       \
    X(STR, mqtt.host, "s24")                 \
    X(STR, mqtt.base_topic, "s25")           \
    X(STR, mqtt.credentials.username, "s26") \
    X(STR, mqtt.credentials.password, "s27") \
    X(STR, mqtt.client_id, "s28")            \
    X(INT, mqtt.profile, "s29")              \
    X(INT, mqtt.port, "s30")                 \
    X(BOOL, direct_enabled, "s32")           \
    X(BOOL, direct_filtered, "s33")          \
    X(STR, direct_ip, "s34")                 \
    X(BOOL, mqtt.enabled, "s31")             \
    X(INT, vers, "s1")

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
} settings_field_t;

/* Constants and tables */
static const char SETTINGS_TAG[] = "SETT";
const char *settings_nvs_namespace = "SETT";

#define FIELD_DESCRIPTOR(kind, member, key) \
    {key, offsetof(t_settings, member), sizeof(((t_settings *)0)->member), FIELD_##kind},
static const settings_field_t settings_fields[] = {SETTINGS_FIELDS(FIELD_DESCRIPTOR)};
#undef FIELD_DESCRIPTOR

/* Scratch for string field transfers. read_field/write_field run in the
 * context of the calling task (HTTP workers have tight stacks), so the
 * largest-blob buffer is static: every entry point already holds the
 * storage lock, and statics stay word-aligned for spi_flash_read. */
static char settings_blob_scratch[SETTINGS_STRING_CAP];

esp_err_t app_storage_init(void)
{
    return nvs_flash_init();
}

esp_err_t app_storage_prepare(void)
{
    return nvs_sync_create();
}

bool app_storage_lock(void)
{
    return nvs_sync_lock(portMAX_DELAY);
}

void app_storage_unlock(void)
{
    nvs_sync_unlock();
}

static esp_err_t read_field(nvs_handle handle, const settings_field_t *field,
                            t_settings *set, bool *found)
{
    unsigned char *dst = (unsigned char *)set + field->offset;
    esp_err_t err;
    uint32_t value;

    *found = true;
    if (field->kind == FIELD_STR)
    {
        size_t len = field->size;
        const char *end;
        err = nvs_get_blob(handle, field->key, settings_blob_scratch, &len);
        if (err != ESP_OK)
        {
            *found = err != ESP_ERR_NVS_NOT_FOUND;
            return err;
        }
        if (len == 0 || len > field->size)
        {
            return ESP_ERR_INVALID_SIZE;
        }
        end = memchr(settings_blob_scratch, '\0', len);
        if (end == NULL)
        {
            return ESP_ERR_INVALID_SIZE;
        }
        memset(dst, 0, field->size);
        memcpy(dst, settings_blob_scratch, (size_t)(end - settings_blob_scratch));
        return ESP_OK;
    }

    err = nvs_get_u32(handle, field->key, &value);
    if (err != ESP_OK)
    {
        *found = err != ESP_ERR_NVS_NOT_FOUND;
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
        /* Range validation happens once in settings_validate(); here only
         * the representation must fit. */
        if (value > (uint32_t)INT_MAX)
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
        size_t len = field->size;
        size_t text_len = strlen((const char *)src);
        err = nvs_get_blob(handle, field->key, settings_blob_scratch, &len);
        if (err == ESP_OK && len <= field->size && len > text_len &&
            memcmp(settings_blob_scratch, src, text_len) == 0 &&
            settings_blob_scratch[text_len] == '\0')
        {
            return ESP_OK;
        }
        if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND)
        {
            return err;
        }
        /* Use the schema size, never the length returned by nvs_get_blob(). */
        memset(settings_blob_scratch, 0, field->size);
        memcpy(settings_blob_scratch, src, text_len);
        err = nvs_set_blob(handle, field->key, settings_blob_scratch, field->size);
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

/* Caller holds the storage lock. Only a missing namespace is a fresh store. */
esp_err_t app_storage_read_settings(t_settings *out, bool *fresh)
{
    nvs_handle handle;
    esp_err_t err;
    uint32_t version;
    size_t i;
    bool mqtt_found = false;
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
    if (err == ESP_OK && version != SETTINGS_DEF_VERS)
    {
        ESP_LOGE(SETTINGS_TAG, "Unsupported NVS settings version: %lu", (unsigned long)version);
        err = ESP_ERR_INVALID_VERSION;
    }
    if (err == ESP_OK)
    {
        /* Absent add-only keys keep their schema defaults. */
        candidate.mqtt = default_set.mqtt;
        candidate.vers = (int)version;
        for (i = 0; i + 1 < ARRAY_SIZE(settings_fields); ++i)
        {
            const settings_field_t *field = &settings_fields[i];
            bool found = false;
            err = read_field(handle, field, &candidate, &found);
            const bool direct_key = field->offset >= offsetof(t_settings, direct_enabled);
            const bool mqtt_key = !direct_key && field->offset >= offsetof(t_settings, mqtt);
            if (err == ESP_OK && found && mqtt_key)
                mqtt_found = true;
            if (err == ESP_ERR_NVS_NOT_FOUND && !found &&
                (strcmp(field->key, "s23") == 0 || mqtt_key || direct_key))
                err = ESP_OK;
            if (err != ESP_OK)
            {
                ESP_LOGE(SETTINGS_TAG, "NVS read failed for key %s: %d", field->key, (int)err);
                break;
            }
        }
    }
    if (err == ESP_OK && !mqtt_found)
    {
        /* First boot after unification: carry over the legacy profile.
         * Static: read_settings holds the storage lock, and the caller's
         * stack (HTTP worker) is too tight for a ~1 KB member block. */
        static t_settings_mqtt imported;
        bool found = false;
        err = mqtt_settings_import_legacy(&imported, &found);
        if (err == ESP_OK && found)
            candidate.mqtt = imported;
    }
    nvs_close(handle);
    /* Accept legacy counts on load without rewriting the NVS record here. */
    if (err == ESP_OK && candidate.leds.cnt > WS2812_MAX_LEDS)
        candidate.leds.cnt = WS2812_MAX_LEDS;
    if (err == ESP_OK && !settings_validate(&candidate))
    {
        err = ESP_ERR_INVALID_ARG;
    }
    if (err == ESP_OK)
    {
        *out = candidate;
    }
    return err;
}

esp_err_t app_storage_write_settings(const t_settings *set)
{
    nvs_handle handle;
    bool changed = false;
    size_t i;
    esp_err_t err;
    uint32_t version;
    const settings_field_t *version_field = &settings_fields[ARRAY_SIZE(settings_fields) - 1];

    if (!settings_validate(set))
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
    if (err == ESP_OK && version != SETTINGS_DEF_VERS)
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

/* Caller holds the storage lock. Only erase the application settings namespace. */
esp_err_t app_storage_reset_settings(const t_settings *candidate)
{
    if (!settings_validate(candidate))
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
    return err == ESP_OK ? app_storage_write_settings(candidate) : err;
}

/* This SDK's typed lookup can report NOT_FOUND for an existing value of a
 * different type. Confirm absence before the map lifecycle can write AUTO. */
static esp_err_t probe_map_key(nvs_handle handle)
{
    size_t length;
    esp_err_t err = nvs_get_str(handle, MAP_KEY, NULL, &length);
    if (err != ESP_ERR_NVS_NOT_FOUND)
        return err == ESP_OK ? ESP_ERR_NVS_TYPE_MISMATCH : err;
#define PROBE_MAP_TYPE(type, c_type)                                \
    do                                                              \
    {                                                               \
        c_type value;                                               \
        err = nvs_get_##type(handle, MAP_KEY, &value);              \
        if (err != ESP_ERR_NVS_NOT_FOUND)                           \
            return err == ESP_OK ? ESP_ERR_NVS_TYPE_MISMATCH : err; \
    } while (0)
    PROBE_MAP_TYPE(i8, int8_t);
    PROBE_MAP_TYPE(u8, uint8_t);
    PROBE_MAP_TYPE(i16, int16_t);
    PROBE_MAP_TYPE(u16, uint16_t);
    PROBE_MAP_TYPE(i32, int32_t);
    PROBE_MAP_TYPE(u32, uint32_t);
    PROBE_MAP_TYPE(i64, int64_t);
    PROBE_MAP_TYPE(u64, uint64_t);
#undef PROBE_MAP_TYPE
    return ESP_ERR_NVS_NOT_FOUND;
}

esp_err_t app_storage_read_led_map(size_t min_length, size_t max_length,
                                   uint8_t **blob, size_t *length,
                                   app_storage_key_state_t *key_state)
{
    *blob = NULL;
    *length = 0;
    *key_state = APP_STORAGE_KEY_UNKNOWN;

    nvs_handle handle;
    esp_err_t err = nvs_open(MAP_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND)
    {
        *key_state = APP_STORAGE_KEY_ABSENT;
        return ESP_OK;
    }
    if (err != ESP_OK)
        return err;

    size_t size = 0;
    err = nvs_get_blob(handle, MAP_KEY, NULL, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND)
        err = probe_map_key(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND)
    {
        *key_state = APP_STORAGE_KEY_ABSENT;
        err = ESP_OK;
    }
    else if (err == ESP_ERR_NVS_TYPE_MISMATCH)
    {
        *key_state = APP_STORAGE_KEY_PRESENT;
    }
    else if (err == ESP_OK)
    {
        *key_state = APP_STORAGE_KEY_PRESENT;
        if (size < min_length || size > max_length)
        {
            err = ESP_ERR_INVALID_SIZE;
        }
        else
        {
            uint8_t *buffer = malloc(size);
            if (!buffer)
            {
                err = ESP_ERR_NO_MEM;
            }
            else
            {
                err = nvs_get_blob(handle, MAP_KEY, buffer, &size);
                if (err == ESP_OK)
                {
                    *blob = buffer;
                    *length = size;
                }
                else
                {
                    if (err == ESP_ERR_NVS_NOT_FOUND)
                        *key_state = APP_STORAGE_KEY_UNKNOWN;
                    free(buffer);
                }
            }
        }
    }
    nvs_close(handle);
    return err;
}

esp_err_t app_storage_write_led_map(const uint8_t *blob, size_t length)
{
    nvs_handle handle;
    esp_err_t err = nvs_open(MAP_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK)
    {
        err = nvs_set_blob(handle, MAP_KEY, blob, length);
        if (err == ESP_OK)
            err = nvs_commit(handle);
        nvs_close(handle);
    }
    return err;
}

esp_err_t app_storage_clear_led_map(void)
{
    /* A read-only probe avoids creating the namespace on a fresh device. */
    nvs_handle handle;
    esp_err_t err = nvs_open(MAP_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND)
        return ESP_OK;
    if (err != ESP_OK)
        return err;
    nvs_close(handle);

    err = nvs_open(MAP_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK)
    {
        err = nvs_erase_key(handle, MAP_KEY);
        if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND)
            err = nvs_commit(handle);
        nvs_close(handle);
    }
    return err;
}
