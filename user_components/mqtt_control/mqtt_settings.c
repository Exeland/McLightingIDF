#include "mqtt_settings.h"

#include <string.h>
#include <stdlib.h>
#include "nvs.h"
#include "../app_storage/app_storage.h"

#define MQTT_NVS "MQTT_CFG"
#define MQTT_KEY "v1"

typedef struct {
    uint8_t enabled, profile, port_lo, port_hi;
    char host[254], base_topic[129];
    mqtt_credentials_t rocket, custom;
} mqtt_record_t;

_Static_assert(sizeof(mqtt_record_t) <= 928, "MQTT NVS record exceeds the budget");

static bool text_valid(const char *text, size_t capacity, const char *excluded)
{
    for (size_t i = 0; i < capacity; ++i) {
        unsigned char ch = text[i];
        if (!ch) return true;
        if (ch < 32 || ch == 127 || (excluded && strchr(excluded, ch))) return false;
        if (ch >= 128) {
            unsigned n = ch >= 0xf0 ? 3 : ch >= 0xe0 ? 2 : 1;
            if (ch < 0xc2 || ch > 0xf4 || i + n >= capacity) return false;
            unsigned char first = text[i + 1];
            if ((ch == 0xe0 && first < 0xa0) || (ch == 0xed && first >= 0xa0) ||
                (ch == 0xf0 && first < 0x90) || (ch == 0xf4 && first >= 0x90)) return false;
            while (n--) if (((unsigned char)text[++i] & 0xc0) != 0x80) return false;
        }
    }
    return false;
}

static bool valid(const mqtt_settings_t *s)
{
    if (!s || s->profile > MQTT_PROFILE_CUSTOM || !s->port ||
        !text_valid(s->host, sizeof(s->host), "/: \\?#@") ||
        !text_valid(s->base_topic, sizeof(s->base_topic), "+#") ||
        !text_valid(s->rocket.username, sizeof(s->rocket.username), NULL) ||
        !text_valid(s->rocket.password, sizeof(s->rocket.password), NULL) ||
        !text_valid(s->custom.username, sizeof(s->custom.username), NULL) ||
        !text_valid(s->custom.password, sizeof(s->custom.password), NULL)) return false;
    for (const char *p = s->host; *p; ++p) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '.' || *p == '-')) return false;
    }
    if (s->enabled && s->profile == MQTT_PROFILE_ROCKET)
        return s->rocket.username[0] && s->rocket.password[0];
    if (s->enabled)
        return s->host[0] && (!s->custom.password[0] || s->custom.username[0]);
    return true;
}

esp_err_t mqtt_settings_read(mqtt_settings_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    if (!app_storage_lock()) return ESP_ERR_INVALID_STATE;
    mqtt_record_t *record = malloc(sizeof(*record));
    if (!record) { app_storage_unlock(); return ESP_ERR_NO_MEM; }
    nvs_handle handle;
    esp_err_t err = nvs_open(MQTT_NVS, NVS_READONLY, &handle);
    if (err == ESP_OK) {
        size_t length = sizeof(*record);
        err = nvs_get_blob(handle, MQTT_KEY, record, &length);
        nvs_close(handle);
        if (err == ESP_OK && (length != sizeof(*record) || record->enabled > 1))
            err = ESP_ERR_INVALID_ARG;
    }
    app_storage_unlock();
    memset(out, 0, sizeof(*out));
    out->profile = MQTT_PROFILE_CUSTOM;
    out->port = 1883;
    if (err != ESP_OK) { free(record); return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err; }
    out->enabled = record->enabled;
    out->profile = record->profile;
    out->port = (uint16_t)(record->port_lo | (record->port_hi << 8));
    memcpy(out->host, record->host, sizeof(out->host));
    memcpy(out->base_topic, record->base_topic, sizeof(out->base_topic));
    out->rocket = record->rocket;
    out->custom = record->custom;
    free(record);
    if (valid(out)) return ESP_OK;
    memset(out, 0, sizeof(*out));
    return ESP_ERR_INVALID_ARG;
}

esp_err_t mqtt_settings_write(const mqtt_settings_t *s)
{
    if (!valid(s)) return ESP_ERR_INVALID_ARG;
    if (!app_storage_lock()) return ESP_ERR_INVALID_STATE;
    mqtt_record_t record = {0};
    record.enabled = s->enabled;
    record.profile = s->profile;
    record.port_lo = (uint8_t)s->port;
    record.port_hi = (uint8_t)(s->port >> 8);
    strcpy(record.host, s->host);
    strcpy(record.base_topic, s->base_topic);
    strcpy(record.rocket.username, s->rocket.username);
    strcpy(record.rocket.password, s->rocket.password);
    strcpy(record.custom.username, s->custom.username);
    strcpy(record.custom.password, s->custom.password);
    nvs_handle handle;
    esp_err_t err = nvs_open(MQTT_NVS, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, MQTT_KEY, &record, sizeof(record));
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    app_storage_unlock();
    return err;
}

esp_err_t mqtt_settings_reset(void)
{
    if (!app_storage_lock()) return ESP_ERR_INVALID_STATE;
    nvs_handle handle;
    esp_err_t err = nvs_open(MQTT_NVS, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_erase_key(handle, MQTT_KEY);
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    app_storage_unlock();
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}
