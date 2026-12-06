/*
 * @FilePath: mqtt_settings.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-04
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#include "mqtt_settings.h"

#include <stddef.h>
#include <string.h>
#include "nvs.h"

/* Domain validation of the MQTT profile block inside t_settings. The unified
 * storage belongs to the settings component; the only NVS access here is the
 * transitional read of the pre-unification MQTT_CFG record. */

static bool text_valid(const char *text, size_t capacity, const char *excluded)
{
    for (size_t i = 0; i < capacity; ++i)
    {
        unsigned char ch = text[i];
        if (!ch)
            return true;
        if (ch < 32 || ch == 127 || (excluded && strchr(excluded, ch)))
            return false;
        if (ch >= 128)
        {
            unsigned n = ch >= 0xf0 ? 3 : ch >= 0xe0 ? 2
                                                     : 1;
            if (ch < 0xc2 || ch > 0xf4 || i + n >= capacity)
                return false;
            unsigned char first = text[i + 1];
            if ((ch == 0xe0 && first < 0xa0) || (ch == 0xed && first >= 0xa0) ||
                (ch == 0xf0 && first < 0x90) || (ch == 0xf4 && first >= 0x90))
                return false;
            while (n--)
                if (((unsigned char)text[++i] & 0xc0) != 0x80)
                    return false;
        }
    }
    return false;
}

static bool valid(const mqtt_settings_t *s)
{
    if (!s || s->profile > MQTT_PROFILE_CUSTOM || !s->port ||
        !text_valid(s->client_id, sizeof(s->client_id), NULL) ||
        s->client_id[strspn(s->client_id, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")] ||
        !text_valid(s->host, sizeof(s->host), "/: \\?#@") ||
        !text_valid(s->base_topic, sizeof(s->base_topic), "+#") ||
        !text_valid(s->credentials.username, sizeof(s->credentials.username), NULL) ||
        !text_valid(s->credentials.password, sizeof(s->credentials.password), NULL))
        return false;
    for (const char *p = s->host; *p; ++p)
    {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '.' || *p == '-'))
            return false;
    }
    if (s->enabled && s->profile == MQTT_PROFILE_ROCKET)
        return s->credentials.username[0] && s->credentials.password[0];
    if (s->enabled)
        return s->host[0] && (!s->credentials.password[0] || s->credentials.username[0]);
    return true;
}

esp_err_t mqtt_settings_read(mqtt_settings_t *out)
{
    if (!out)
        return ESP_ERR_INVALID_ARG;
    t_settings snapshot;
    if (!settings_snapshot(&snapshot))
    {
        /* Not initialized yet: behave like an absent record. */
        memset(out, 0, sizeof(*out));
        out->profile = MQTT_PROFILE_CUSTOM;
        out->port = 1883;
        return ESP_OK;
    }
    memset(out, 0, sizeof(*out));
    *out = snapshot.mqtt;
    if (valid(out))
        return ESP_OK;
    memset(out, 0, sizeof(*out));
    return ESP_ERR_INVALID_ARG;
}

esp_err_t mqtt_settings_write(const mqtt_settings_t *settings)
{
    if (!valid(settings))
        return ESP_ERR_INVALID_ARG;
    if (!settings_update_mqtt(settings))
        return ESP_ERR_INVALID_STATE;
    return settings_save() ? ESP_OK : ESP_FAIL;
}

esp_err_t mqtt_settings_reset(void)
{
    t_settings_mqtt defaults;
    memset(&defaults, 0, sizeof(defaults));
    defaults.profile = MQTT_PROFILE_CUSTOM;
    defaults.port = 1883;
    if (!settings_update_mqtt(&defaults))
        return ESP_ERR_INVALID_STATE;
    return settings_save() ? ESP_OK : ESP_FAIL;
}

/* Legacy pre-unification record (namespace MQTT_CFG): the old
 * mqtt_settings blob with a rocket/custom credential pair. */
typedef struct
{
    uint8_t enabled, profile, port_lo, port_hi;
    char host[SETTINGS_MQTT_HOST_SZ], base_topic[SETTINGS_MQTT_TOPIC_SZ];
    t_settings_mqtt_credentials rocket, custom;
    char client_id[SETTINGS_MQTT_CLIENT_ID_SZ];
} mqtt_legacy_record_t;

/* Caller holds the storage lock. */
esp_err_t mqtt_settings_import_legacy(t_settings_mqtt *out, bool *found)
{
    static mqtt_legacy_record_t record; /* storage lock serializes access */
    memset(&record, 0, sizeof(record));
    *found = false;

    nvs_handle handle;
    esp_err_t err = nvs_open("MQTT_CFG", NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND)
        return ESP_OK;
    if (err != ESP_OK)
        return err;
    size_t length = sizeof(record);
    err = nvs_get_blob(handle, "v1", &record, &length);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND)
        return ESP_OK;
    if (err != ESP_OK)
        return err;
    /* Records written before the client id existed keep their size. */
    const size_t legacy = offsetof(mqtt_legacy_record_t, client_id);
    if (length != sizeof(record) && length != legacy)
        return ESP_ERR_INVALID_ARG;
    if (record.enabled > 1)
        return ESP_ERR_INVALID_ARG;

    memset(out, 0, sizeof(*out));
    out->enabled = record.enabled != 0;
    out->profile = record.profile;
    out->port = (int)((uint16_t)(record.port_lo | (record.port_hi << 8)));
    memcpy(out->host, record.host, sizeof(out->host));
    memcpy(out->base_topic, record.base_topic, sizeof(out->base_topic));
    /* The legacy record kept two credential sets; carry over the pair the
     * recorded profile actually used. */
    out->credentials = record.profile == MQTT_PROFILE_ROCKET ? record.rocket
                                                             : record.custom;
    memcpy(out->client_id, record.client_id, sizeof(out->client_id));
    *found = true;
    return ESP_OK;
}
