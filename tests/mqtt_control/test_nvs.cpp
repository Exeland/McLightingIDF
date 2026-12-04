#include <cassert>
#include <cstdio>
#include <cstring>

#include "esp_partition.h"
#include "mqtt_settings.h"
#include "nvs.h"
#include "nvs_test_api.h"
#include "spi_flash_emulation.h"

extern "C" bool app_storage_lock(void) { return true; }
extern "C" void app_storage_unlock(void) {}
extern "C" const esp_partition_t *esp_partition_find_first(esp_partition_type_t, esp_partition_subtype_t, const char *)
{
    return nullptr;
}
extern "C" esp_err_t esp_partition_erase_range(const esp_partition_t *, uint32_t, uint32_t)
{
    return ESP_ERR_NOT_SUPPORTED;
}

int main()
{
    SpiFlashEmulator flash(4);
    assert(nvs_flash_init_custom("nvs", 0, 4) == ESP_OK);
    nvs_handle settings, map;
    assert(nvs_open("SETT", NVS_READWRITE, &settings) == ESP_OK);
    char blob[824] = {};
    for (unsigned i = 1; i <= 23; ++i) {
        if (i > 8 && i < 16) continue;
        char key[5];
        snprintf(key, sizeof(key), "s%u", i);
        if (i >= 3 && i <= 7) assert(nvs_set_blob(settings, key, blob, i < 6 ? 32 : 64) == ESP_OK);
        else assert(nvs_set_u32(settings, key, i) == ESP_OK);
    }
    assert(nvs_commit(settings) == ESP_OK);
    nvs_close(settings);
    assert(nvs_open("LED_MAP", NVS_READWRITE, &map) == ESP_OK);
    assert(nvs_set_blob(map, "map", blob, sizeof(blob)) == ESP_OK && nvs_commit(map) == ESP_OK);
    mqtt_settings_t config;
    assert(mqtt_settings_read(&config) == ESP_OK && !config.enabled);
    memset(config.host, 'x', sizeof(config.host) - 1);
    memset(config.base_topic, 't', sizeof(config.base_topic) - 1);
    memset(config.custom.username, 'a', sizeof(config.custom.username) - 1);
    memset(config.custom.password, 'b', sizeof(config.custom.password) - 1);
    memset(config.rocket.username, 'c', sizeof(config.rocket.username) - 1);
    memset(config.rocket.password, 'd', sizeof(config.rocket.password) - 1);
    config.enabled = true;
    for (unsigned i = 0; i < 16; ++i) {
        config.profile = i % 2;
        config.port = 1883 + i;
        assert(mqtt_settings_write(&config) == ESP_OK);
        blob[0] = (char)i;
        assert(nvs_set_blob(map, "map", blob, sizeof(blob)) == ESP_OK && nvs_commit(map) == ESP_OK);
    }
    mqtt_settings_t readback;
    assert(mqtt_settings_read(&readback) == ESP_OK && readback.enabled && readback.port == config.port);
    assert(strcmp(readback.custom.password, config.custom.password) == 0);
    assert(strcmp(readback.rocket.password, config.rocket.password) == 0);

    nvs_handle filler;
    assert(nvs_open("FILL", NVS_READWRITE, &filler) == ESP_OK);
    esp_err_t fill_result = ESP_OK;
    for (unsigned i = 0; i < 512 && fill_result == ESP_OK; ++i) {
        char key[8];
        snprintf(key, sizeof(key), "f%u", i);
        fill_result = nvs_set_u32(filler, key, i);
    }
    assert(fill_result == ESP_ERR_NVS_NOT_ENOUGH_SPACE && nvs_commit(filler) == ESP_OK);
    ++config.port;
    assert(mqtt_settings_write(&config) == ESP_ERR_NVS_NOT_ENOUGH_SPACE);
    assert(mqtt_settings_read(&readback) == ESP_OK && readback.port == config.port - 1);
    nvs_close(filler);

    assert(mqtt_settings_reset() == ESP_OK && mqtt_settings_read(&readback) == ESP_OK && !readback.enabled);
    size_t length = sizeof(blob);
    assert(nvs_get_blob(map, "map", blob, &length) == ESP_OK && length == sizeof(blob) && blob[0] == 15);
    nvs_close(map);
    puts("PASS SDK NVS emulation: maximum profiles, replacement, full partition and reset");
}
