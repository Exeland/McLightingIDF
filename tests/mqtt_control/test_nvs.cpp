#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <initializer_list>

#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "settings.h"
#include "app_storage.h"
#include "nvs.h"
#include "nvs_test_api.h"
#include "spi_flash_emulation.h"

extern "C" const esp_partition_t *esp_partition_find_first(esp_partition_type_t, esp_partition_subtype_t, const char *)
{
    return nullptr;
}
extern "C" esp_err_t esp_partition_erase_range(const esp_partition_t *, uint32_t, uint32_t)
{
    return ESP_ERR_NOT_SUPPORTED;
}
/* Storage lifecycle is not exercised here; the NVS record functions are. */
extern "C" esp_err_t nvs_flash_init(void) { return ESP_OK; }
extern "C" esp_err_t nvs_flash_erase(void) { return ESP_OK; }
extern "C" esp_err_t nvs_sync_create(void) { return ESP_ERR_INVALID_STATE; }
extern "C" bool nvs_sync_lock(TickType_t ticks) { (void)ticks; return false; }
extern "C" void nvs_sync_unlock(void) {}
extern "C" bool nvs_sync_try_free(void) { return false; }
extern "C" void nvs_sync_free(void) {}
extern "C" void taskENTER_CRITICAL(void) {}
extern "C" void taskEXIT_CRITICAL(void) {}
extern "C" esp_err_t esp_read_mac(uint8_t *mac, int kind)
{
    (void)kind;
    memset(mac, 0x11, 6);
    return ESP_OK;
}

/* Seeds a v4 SETT store without the mqtt keys, like a device upgraded from
 * the pre-unification firmware. */
static void seed_legacy_store()
{
    nvs_handle settings;
    assert(nvs_open("SETT", NVS_READWRITE, &settings) == ESP_OK);
    char blob[64] = {};
    for (unsigned i = 1; i <= 23; ++i) {
        if (i > 8 && i < 16) continue;
        char key[5];
        snprintf(key, sizeof(key), "s%u", i);
        if (i >= 3 && i <= 7) {
            /* Match the field sizes: auth 32, ap.ssid 32, ap.pswd 64,
             * nw.ssid 32, nw.pswd 64. */
            const size_t size = i == 5 || i == 7 ? 64 : 32;
            assert(nvs_set_blob(settings, key, blob, size) == ESP_OK);
        } else {
            /* Values must pass the schema validation on read. */
            uint32_t value;
            switch (i) {
                case 1: value = 4; break;            /* vers */
                case 2: value = 1; break;            /* nw_enable */
                case 8: value = 0; break;            /* protocol */
                case 16: value = 0; break;           /* lang */
                case 17: value = 8; break;           /* leds.cnt */
                case 18: value = 0; break;           /* leds.order */
                case 19: value = 0; break;           /* anim.mode */
                case 20: value = 0xFFAA00; break;    /* anim.color */
                case 21: value = 128; break;         /* anim.speed */
                case 22: value = 127; break;         /* anim.brght */
                case 23: value = 0; break;           /* anim.power_off */
                default: assert(false); value = 0;
            }
            assert(nvs_set_u32(settings, key, value) == ESP_OK);
        }
    }
    assert(nvs_commit(settings) == ESP_OK);
    nvs_close(settings);
}

namespace legacy_record
{
    struct
    {
        uint8_t enabled, profile, port_lo, port_hi;
        char host[254], base_topic[129];
        struct { char username[129]; char password[129]; } rocket, custom;
        char client_id[24];
    } value = {};

    void seed(bool with_client_id)
    {
        memset(&value, 0, sizeof(value));
        value.enabled = 1;
        value.profile = 0; /* rocket */
        value.port_lo = 0x63; value.port_hi = 0x07; /* 1891 */
        strcpy(value.host, "mq.rocket-home.ru");
        strcpy(value.base_topic, "generic/legacy");
        strcpy(value.rocket.username, "legacy-user");
        strcpy(value.rocket.password, "legacy-pass");
        nvs_handle handle;
        assert(nvs_open("MQTT_CFG", NVS_READWRITE, &handle) == ESP_OK);
        const size_t length = with_client_id ? sizeof(value)
                                             : offsetof(decltype(value), client_id);
        assert(nvs_set_blob(handle, "v1", &value, length) == ESP_OK);
        assert(nvs_commit(handle) == ESP_OK);
        nvs_close(handle);
    }
}

static void check_interrupted_map_replacement(SpiFlashEmulator &flash)
{
    const uint8_t automatic[] = {0xa1, 0x4d, 1, 0, 1, 0, 1, 0, 1, 0, 0, 0, 1};
    const uint8_t user[] = {1, 0, 1, 0, 2, 0, 1, 0, 1, 0, 1};
    unsigned failed = 0;
    for (unsigned cut = 0; cut < 24; ++cut) {
        assert(app_storage_clear_led_map() == ESP_OK);
        assert(app_storage_write_led_map(automatic, sizeof(automatic)) == ESP_OK);
        flash.failAfter(cut);
        const auto result = app_storage_write_led_map(user, sizeof(user));
        if (result != ESP_OK) ++failed;
        flash.failAfter(UINT32_MAX);
        /* Reinitialize the host SDK index from the current Flash contents. */
        assert(nvs_flash_init_custom("nvs", 0, 4) == ESP_OK);
        uint8_t *blob;
        size_t length;
        app_storage_key_state_t key;
        assert(app_storage_read_led_map(11, 282, &blob, &length, &key) == ESP_OK);
        assert(key == APP_STORAGE_KEY_PRESENT && blob);
        const bool old_record = length == sizeof(automatic) && !memcmp(blob, automatic, length);
        const bool new_record = length == sizeof(user) && !memcmp(blob, user, length);
        assert(old_record || new_record);
        if (result == ESP_OK) assert(new_record);
        free(blob);
    }
    assert(failed > 0);
    puts("PASS SDK NVS flash interruption: AUTO to USER stays one complete record");
}

int main()
{
    SpiFlashEmulator flash(4);
    assert(nvs_flash_init_custom("nvs", 0, 4) == ESP_OK);
    check_interrupted_map_replacement(flash);

    /* A pre-unification store: the legacy MQTT profile is carried over. */
    seed_legacy_store();
    legacy_record::seed(true);
    t_settings migrated;
    bool fresh = true;
    const esp_err_t read_err = app_storage_read_settings(&migrated, &fresh);
    assert(read_err == ESP_OK && !fresh);
    assert(migrated.mqtt.enabled && migrated.mqtt.profile == MQTT_PROFILE_ROCKET &&
           migrated.mqtt.port == 1891 && !strcmp(migrated.mqtt.host, "mq.rocket-home.ru") &&
           !strcmp(migrated.mqtt.base_topic, "generic/legacy") &&
           !strcmp(migrated.mqtt.credentials.username, "legacy-user") &&
           !migrated.mqtt.client_id[0]);

    /* The carried-over profile survives persistence in the unified keys. */
    assert(app_storage_write_settings(&migrated) == ESP_OK);
    t_settings readback;
    assert(app_storage_read_settings(&readback, &fresh) == ESP_OK && !fresh);
    assert(!memcmp(&readback.mqtt, &migrated.mqtt, sizeof(readback.mqtt)));
    t_settings spatial;
    for (int id : {127, 128}) {
        readback.leds_anim.mode = id;
        assert(app_storage_write_settings(&readback) == ESP_OK);
        assert(app_storage_read_settings(&spatial, &fresh) == ESP_OK && !fresh &&
               spatial.leds_anim.mode == id);
    }
    spatial.leds_anim.mode = 129;
    assert(app_storage_write_settings(&spatial) == ESP_ERR_INVALID_ARG);
    assert(app_storage_read_settings(&spatial, &fresh) == ESP_OK &&
           spatial.leds_anim.mode == 128);

    /* A truncated legacy record (written before the client id existed)
     * imports with an empty client id. */
    seed_legacy_store();
    legacy_record::seed(false);
    assert(app_storage_read_settings(&readback, &fresh) == ESP_OK &&
           !readback.mqtt.client_id[0] && readback.mqtt.port == 1891);

    /* A device without legacy and unified MQTT records keeps the defaults. */
    nvs_handle erase;
    assert(nvs_open("MQTT_CFG", NVS_READWRITE, &erase) == ESP_OK);
    assert(nvs_erase_key(erase, "v1") == ESP_OK && nvs_commit(erase) == ESP_OK);
    nvs_close(erase);
    static const char *const mqtt_keys[] = {"s24", "s25", "s26", "s27", "s28",
                                            "s29", "s30", "s31"};
    assert(nvs_open("SETT", NVS_READWRITE, &erase) == ESP_OK);
    for (const char *key : mqtt_keys)
        assert(nvs_erase_key(erase, key) == ESP_OK || true);
    assert(nvs_commit(erase) == ESP_OK);
    nvs_close(erase);
    assert(app_storage_read_settings(&readback, &fresh) == ESP_OK &&
           !readback.mqtt.enabled && readback.mqtt.profile == MQTT_PROFILE_CUSTOM &&
           readback.mqtt.port == 1883);

    assert(!readback.direct_enabled && !readback.direct_filtered && !readback.direct_ip[0]);
    readback.direct_enabled = true;
    readback.direct_filtered = true;
    strcpy(readback.direct_ip, "192.168.0.16");
    assert(app_storage_write_settings(&readback) == ESP_OK);
    assert(app_storage_read_settings(&spatial, &fresh) == ESP_OK &&
           spatial.direct_enabled && spatial.direct_filtered &&
           !strcmp(spatial.direct_ip, "192.168.0.16"));
    uint32_t ipv4;
    assert(settings_direct_ip_parse(spatial.direct_ip, &ipv4));
    const auto *network = reinterpret_cast<const uint8_t *>(&ipv4);
    assert(network[0] == 192 && network[1] == 168 && network[2] == 0 && network[3] == 16);
    for (const char *invalid : {"", "0.0.0.0", "224.1.1.1", "255.255.255.255", "256.0.0.1",
                                "1.2.3", "1.2.3.4.5", "1.2.3.-4", "1.2.3.4 "}) {
        assert(!settings_direct_ip_parse(invalid, &ipv4));
    }
    strcpy(spatial.direct_ip, "256.1.2.3");
    assert(app_storage_write_settings(&spatial) == ESP_ERR_INVALID_ARG);
    assert(app_storage_read_settings(&spatial, &fresh) == ESP_OK &&
           !strcmp(spatial.direct_ip, "192.168.0.16"));
    puts("PASS Direct v3 NVS migration, IPv4 validation and persistence");

    puts("PASS unified settings storage: legacy MQTT migration, truncated record, defaults");
}
