#include "app_storage.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "nvs_sync.h"
#include "../settings/settings.h"

#define MAP_NAMESPACE "LED_MAP"
#define MAP_KEY "map"

/* Configuration and persistent schema. Do not change existing NVS keys/types
 * or the version without an explicit migration. Version is written last. */
#define DEF_SETT_VERS 4
#define DEF_AUTH_PASS "12345678"
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define MAX_SIZE(a, b) ((a) > (b) ? (a) : (b))
#define SETTINGS_STRING_CAP MAX_SIZE(SETTINGS_AUTH_PW_SZ, MAX_SIZE(SETTINGS_SSID_MAX_SZ, SETTINGS_PW_MAX_SZ))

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
    X(INT, leds_anim.power_off, "s23", 0, 0, 1)                                 \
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

#define FIELD_DEFAULT(kind, member, key, value, min, max) .member = value,
const t_settings default_set = {SETTINGS_FIELDS(FIELD_DEFAULT)};
#undef FIELD_DEFAULT

#define FIELD_DESCRIPTOR(kind, member, key, value, min, max) \
    {key, offsetof(t_settings, member), sizeof(((t_settings *)0)->member), FIELD_##kind, min, max},
static const settings_field_t settings_fields[] = {SETTINGS_FIELDS(FIELD_DESCRIPTOR)};
#undef FIELD_DESCRIPTOR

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

bool app_storage_settings_valid(const t_settings *set)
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
        size_t text_len = strlen((const char *)src);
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

/* Caller holds the storage lock. Only a missing namespace is a fresh store. */
esp_err_t app_storage_read_settings(t_settings *out, bool *fresh)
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
            if (err == ESP_ERR_NVS_NOT_FOUND && strcmp(field->key, "s23") == 0)
                err = ESP_OK;
            if (err != ESP_OK)
            {
                ESP_LOGE(SETTINGS_TAG, "NVS read failed for key %s: %d", field->key, (int)err);
                break;
            }
        }
    }
    nvs_close(handle);
    if (err == ESP_OK && !app_storage_settings_valid(&candidate))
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

    if (!app_storage_settings_valid(set))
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

/* Caller holds the storage lock. Only erase the application settings namespace. */
esp_err_t app_storage_reset_settings(const t_settings *candidate)
{
    if (!app_storage_settings_valid(candidate))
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

esp_err_t app_storage_read_led_map(size_t min_length, size_t max_length,
                                   uint8_t **blob, size_t *length,
                                   app_storage_key_state_t *key_state)
{
    *blob = NULL;
    *length = 0;
    *key_state = APP_STORAGE_KEY_UNKNOWN;

    nvs_handle handle;
    esp_err_t err = nvs_open(MAP_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        *key_state = APP_STORAGE_KEY_ABSENT;
        return ESP_OK;
    }
    if (err != ESP_OK) return err;

    size_t size = 0;
    err = nvs_get_blob(handle, MAP_KEY, NULL, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        *key_state = APP_STORAGE_KEY_ABSENT;
        err = ESP_OK;
    } else if (err == ESP_ERR_NVS_TYPE_MISMATCH) {
        *key_state = APP_STORAGE_KEY_PRESENT;
    } else if (err == ESP_OK) {
        *key_state = APP_STORAGE_KEY_PRESENT;
        if (size < min_length || size > max_length) {
            err = ESP_ERR_INVALID_SIZE;
        } else {
            uint8_t *buffer = malloc(size);
            if (!buffer) {
                err = ESP_ERR_NO_MEM;
            } else {
                err = nvs_get_blob(handle, MAP_KEY, buffer, &size);
                if (err == ESP_OK) {
                    *blob = buffer;
                    *length = size;
                } else {
                    if (err == ESP_ERR_NVS_NOT_FOUND) *key_state = APP_STORAGE_KEY_ABSENT;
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
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, MAP_KEY, blob, length);
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    return err;
}

esp_err_t app_storage_clear_led_map(void)
{
    /* A read-only probe avoids creating the namespace on a fresh device. */
    nvs_handle handle;
    esp_err_t err = nvs_open(MAP_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    nvs_close(handle);

    err = nvs_open(MAP_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_erase_key(handle, MAP_KEY);
        if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) err = nvs_commit(handle);
        nvs_close(handle);
    }
    return err;
}
