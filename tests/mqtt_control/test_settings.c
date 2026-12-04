#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "nvs.h"
#include "mqtt_settings.h"

static unsigned char saved[928], staged[928];
static size_t saved_len, staged_len;
static bool locked, fail_commit, no_space;

bool app_storage_lock(void) { assert(!locked); locked = true; return true; }
void app_storage_unlock(void) { assert(locked); locked = false; }

esp_err_t nvs_open(const char *ns, nvs_open_mode mode, nvs_handle *handle)
{
    assert(locked && strcmp(ns, "MQTT_CFG") == 0);
    *handle = 1;
    staged_len = saved_len;
    memcpy(staged, saved, saved_len);
    return mode == NVS_READONLY && !saved_len ? ESP_ERR_NVS_NOT_FOUND : ESP_OK;
}
void nvs_close(nvs_handle handle) { assert(handle == 1 && locked); }
esp_err_t nvs_get_blob(nvs_handle handle, const char *key, void *out, size_t *len)
{
    assert(handle == 1 && locked && strcmp(key, "v1") == 0 && *len >= saved_len);
    memcpy(out, saved, saved_len);
    *len = saved_len;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle handle, const char *key, const void *value, size_t length)
{
    assert(handle == 1 && locked && strcmp(key, "v1") == 0 && length <= sizeof(staged));
    if (no_space) return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    staged_len = length;
    memcpy(staged, value, length);
    return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle handle, const char *key)
{
    assert(handle == 1 && locked && strcmp(key, "v1") == 0);
    staged_len = 0;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle handle)
{
    assert(handle == 1 && locked);
    if (fail_commit) return ESP_FAIL;
    saved_len = staged_len;
    memcpy(saved, staged, staged_len);
    return ESP_OK;
}

int main(void)
{
    mqtt_settings_t before, after;
    assert(mqtt_settings_read(&before) == ESP_OK && !before.enabled && before.port == 1883);
    before.enabled = true;
    memset(before.host, 'a', sizeof(before.host) - 1);
    memset(before.base_topic, 'b', sizeof(before.base_topic) - 1);
    memset(before.custom.username, 'c', sizeof(before.custom.username) - 1);
    memset(before.custom.password, 'd', sizeof(before.custom.password) - 1);
    memset(before.rocket.username, 'e', sizeof(before.rocket.username) - 1);
    memset(before.rocket.password, 'f', sizeof(before.rocket.password) - 1);
    assert(mqtt_settings_write(&before) == ESP_OK);
    const size_t encoded = saved_len;
    assert(mqtt_settings_read(&after) == ESP_OK && after.enabled && !strcmp(after.rocket.password, before.rocket.password));
    before.profile = MQTT_PROFILE_ROCKET;
    fail_commit = true;
    assert(mqtt_settings_write(&before) == ESP_FAIL);
    fail_commit = false;
    no_space = true;
    assert(mqtt_settings_write(&before) == ESP_ERR_NVS_NOT_ENOUGH_SPACE);
    no_space = false;
    assert(mqtt_settings_read(&after) == ESP_OK && after.profile == MQTT_PROFILE_CUSTOM);
    assert(mqtt_settings_write(&before) == ESP_OK);
    assert(mqtt_settings_read(&after) == ESP_OK && after.profile == MQTT_PROFILE_ROCKET &&
           !strcmp(after.custom.password, before.custom.password));
    before.base_topic[0] = '+';
    assert(mqtt_settings_write(&before) == ESP_ERR_INVALID_ARG);
    assert(mqtt_settings_reset() == ESP_OK);
    assert(mqtt_settings_read(&after) == ESP_OK && !after.enabled && !locked);
    printf("PASS MQTT settings, maximum record (%zu bytes), commit error, no space and reset\n", encoded);
}
