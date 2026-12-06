#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "nvs.h"
#include "mqtt_settings.h"

/* mqtt_settings must work strictly through the settings component API:
 * snapshot reads, settings_update_mqtt writes, settings_save persistence. */
static t_settings settings_state;
static bool snapshot_available = true;
static bool settings_ready_state = true;
static bool save_fails;
static unsigned save_calls;
static t_settings_mqtt last_written;
static unsigned update_calls;

/* No legacy namespace in this fixture: the migration path sees it absent. */
esp_err_t nvs_open(const char *name, nvs_open_mode mode, nvs_handle *handle)
{
    assert(strcmp(name, "MQTT_CFG") == 0 && mode == NVS_READONLY);
    (void)handle;
    return ESP_ERR_NVS_NOT_FOUND;
}
void nvs_close(nvs_handle handle) { (void)handle; }
esp_err_t nvs_get_blob(nvs_handle handle, const char *key, void *out, size_t *length)
{
    (void)handle; (void)key; (void)out; (void)length;
    assert(false); /* unreachable: the fixture has no legacy namespace */
    return ESP_ERR_NVS_NOT_FOUND;
}

bool settings_snapshot(t_settings *out)
{
    if (!snapshot_available || !out)
        return false;
    *out = settings_state;
    return true;
}

bool settings_update_mqtt(const t_settings_mqtt *mqtt)
{
    assert(mqtt);
    if (!settings_ready_state)
        return false;
    ++update_calls;
    last_written = *mqtt;
    settings_state.mqtt = *mqtt;
    return true;
}

bool settings_save(void)
{
    ++save_calls;
    return !save_fails;
}

int main(void)
{
    mqtt_settings_t value, before;
    /* Absent settings (before initialization) return disabled defaults. */
    snapshot_available = false;
    assert(mqtt_settings_read(&value) == ESP_OK && !value.enabled &&
           value.profile == MQTT_PROFILE_CUSTOM && value.port == 1883);
    snapshot_available = true;

    /* A stored profile round-trips; the snapshot is validated on read. */
    memset(&before, 0, sizeof(before));
    before.enabled = true;
    before.profile = MQTT_PROFILE_ROCKET;
    before.port = 8883;
    strcpy(before.host, "mq.example.ru");
    strcpy(before.base_topic, "mclighting/test");
    strcpy(before.credentials.username, "user");
    strcpy(before.credentials.password, "secret");
    settings_state.mqtt = before;
    assert(mqtt_settings_read(&value) == ESP_OK && value.enabled &&
           value.profile == MQTT_PROFILE_ROCKET && value.port == 8883 &&
           !strcmp(value.credentials.password, "secret"));

    /* Invalid stored profile degrades to an error with a zeroed record. */
    settings_state.mqtt.port = 0;
    assert(mqtt_settings_read(&value) == ESP_ERR_INVALID_ARG && !value.enabled);
    settings_state.mqtt = before;

    /* Write validates, updates the settings state and persists. */
    before.profile = MQTT_PROFILE_CUSTOM;
    before.port = 1883;
    assert(mqtt_settings_write(&before) == ESP_OK);
    assert(update_calls == 1 && save_calls == 1);
    assert(!memcmp(&last_written, &before, sizeof(before)));
    before.host[0] = '/';
    assert(mqtt_settings_write(&before) == ESP_ERR_INVALID_ARG);
    assert(update_calls == 1 && save_calls == 1); /* no side effects */
    strcpy(before.host, "broker.local");
    assert(mqtt_settings_write(&before) == ESP_OK);
    assert(update_calls == 2 && save_calls == 2);

    /* Persistence failure surfaces as ESP_FAIL without losing the update. */
    save_fails = true;
    assert(mqtt_settings_write(&before) == ESP_FAIL);
    assert(update_calls == 3 && save_calls == 3);
    save_fails = false;

    /* Reset restores the disabled defaults and persists them. */
    assert(mqtt_settings_reset() == ESP_OK);
    assert(!last_written.enabled && last_written.profile == MQTT_PROFILE_CUSTOM &&
           last_written.port == 1883);
    assert(save_calls == 4);

    /* Not-ready settings reject writes without side effects. */
    settings_ready_state = false;
    assert(mqtt_settings_write(&before) == ESP_ERR_INVALID_STATE);
    assert(mqtt_settings_reset() == ESP_ERR_INVALID_STATE);
    assert(update_calls == 4 && save_calls == 4);
    printf("PASS MQTT settings via settings component: defaults, validation, "
           "update and persistence failures, reset\n");
}
