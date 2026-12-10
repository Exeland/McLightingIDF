#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/semphr.h"
#include "freertos/task.h"
#include "app_storage.h"
#include "led_map.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "nvs_sync.h"
#include "settings.h"

/* Fixed v1 vector with width 256, one unassigned LED and two assignments. */
static const uint8_t golden[] = {
    1, 0, 3, 0, 0, 1, 2, 0, 255, 1, 0, 0, 0, 0, 0x05
};

static pthread_mutex_t nvs_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t map_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t critical_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static _Thread_local bool holding_nvs, holding_map, in_critical;
static unsigned lock_attempts, mutex_creates, handles, reads, writes, erases, commits;
static unsigned temp_buffers, state_buffers;
static void *state_pointer;
static bool namespace_exists, fail_malloc, fail_calloc, fail_mutex, fail_sync;
static bool map_wrong_type;
static bool fail_map_lock;
static esp_err_t open_error, size_error, read_error, set_error, erase_error, commit_error;
static uint8_t saved[824]; /* Includes the largest legacy v1 map, with 384 LEDs. */
static size_t saved_size;

static struct {
    bool present;
    size_t size;
    uint32_t scalar;
    char blob[SETTINGS_MQTT_HOST_SZ]; /* largest settings blob */
} settings_keys[32];
static bool settings_namespace;
static unsigned settings_writes, settings_erases, last_setting_key;

enum pause_at { RUN, OPEN, WRITE, ERASE };
static enum pause_at pause_at, waiting_at;
static bool proceed;

static void wait_at(enum pause_at point)
{
    assert(pthread_mutex_lock(&gate) == 0);
    if (pause_at == point) {
        waiting_at = point;
        assert(pthread_cond_broadcast(&changed) == 0);
        while (!proceed) assert(pthread_cond_wait(&changed, &gate) == 0);
        pause_at = point == WRITE ? ERASE : RUN;
        proceed = false;
    }
    assert(pthread_mutex_unlock(&gate) == 0);
}

static void wait_paused(enum pause_at point)
{
    assert(pthread_mutex_lock(&gate) == 0);
    while (waiting_at != point) assert(pthread_cond_wait(&changed, &gate) == 0);
    assert(pthread_mutex_unlock(&gate) == 0);
}

static void release_after_lock_attempt(unsigned target)
{
    assert(pthread_mutex_lock(&gate) == 0);
    while (lock_attempts < target) assert(pthread_cond_wait(&changed, &gate) == 0);
    proceed = true;
    assert(pthread_cond_broadcast(&changed) == 0);
    assert(pthread_mutex_unlock(&gate) == 0);
}

bool nvs_sync_lock(TickType_t ticks)
{
    assert(ticks == portMAX_DELAY && !holding_nvs && !holding_map && !in_critical);
    if (fail_sync) return false;
    assert(pthread_mutex_lock(&gate) == 0);
    ++lock_attempts;
    assert(pthread_cond_broadcast(&changed) == 0);
    assert(pthread_mutex_unlock(&gate) == 0);
    assert(pthread_mutex_lock(&nvs_mutex) == 0);
    holding_nvs = true;
    return true;
}

void nvs_sync_unlock(void)
{
    assert(holding_nvs && !holding_map && !in_critical);
    holding_nvs = false;
    assert(pthread_mutex_unlock(&nvs_mutex) == 0);
}

void taskENTER_CRITICAL(void)
{
    assert(!in_critical && !holding_map);
    assert(pthread_mutex_lock(&critical_mutex) == 0);
    in_critical = true;
}

void taskEXIT_CRITICAL(void)
{
    assert(in_critical);
    in_critical = false;
    assert(pthread_mutex_unlock(&critical_mutex) == 0);
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    assert(holding_nvs && !holding_map && !in_critical);
    ++mutex_creates;
    return fail_mutex ? NULL : &map_mutex;
}

int xSemaphoreTake(SemaphoreHandle_t mutex, TickType_t ticks)
{
    assert(mutex == &map_mutex && ticks == portMAX_DELAY && !holding_map && !in_critical);
    if (fail_map_lock) return 0;
    assert(pthread_mutex_lock(mutex) == 0);
    holding_map = true;
    return 1;
}

int xSemaphoreGive(SemaphoreHandle_t mutex)
{
    assert(mutex == &map_mutex && holding_map && !in_critical);
    holding_map = false;
    assert(pthread_mutex_unlock(mutex) == 0);
    return 1;
}

void *map_test_malloc(size_t size)
{
    assert(holding_nvs && !holding_map && !in_critical);
    assert(size >= 11 && size <= sizeof(saved));
    if (fail_malloc) return NULL;
    void *ptr = malloc(size);
    assert(ptr);
    ++temp_buffers;
    return ptr;
}

void *map_test_calloc(size_t count, size_t size)
{
    assert(holding_nvs && !holding_map && !in_critical && state_buffers == 0);
    if (fail_calloc) return NULL;
    state_pointer = calloc(count, size);
    assert(state_pointer);
    ++state_buffers;
    return state_pointer;
}

void map_test_free(void *ptr)
{
    assert(ptr && holding_nvs && !holding_map && !in_critical);
    if (ptr == state_pointer) {
        assert(state_buffers == 1);
        state_pointer = NULL;
        --state_buffers;
    } else {
        assert(temp_buffers == 1);
        --temp_buffers;
    }
    free(ptr);
}

static void check_nvs(void)
{
    assert(holding_nvs && !holding_map && !in_critical);
}

esp_err_t nvs_flash_init(void)
{
    return ESP_OK;
}

esp_err_t esp_read_mac(uint8_t *mac, int kind)
{
    (void)kind;
    memset(mac, 0x11, 6);
    return ESP_OK;
}

/* No pre-unification MQTT record in this fixture. */
esp_err_t mqtt_settings_import_legacy(t_settings_mqtt *out, bool *found)
{
    (void)out;
    *found = false;
    return ESP_OK;
}

esp_err_t nvs_sync_create(void)
{
    return ESP_OK;
}

static unsigned setting_key(const char *key)
{
    check_nvs();
    assert(handles == 1 && key[0] == 's');
    char *end;
    unsigned long index = strtoul(key + 1, &end, 10);
    assert(*end == '\0' && index > 0 && index < sizeof(settings_keys) / sizeof(*settings_keys));
    return (unsigned)index;
}

esp_err_t nvs_open(const char *name, nvs_open_mode mode, nvs_handle *handle)
{
    check_nvs();
    assert(handles == 0);
    if (strcmp(name, "SETT") == 0) {
        if (mode == NVS_READONLY && !settings_namespace) return ESP_ERR_NVS_NOT_FOUND;
        settings_namespace = true;
        *handle = mode == NVS_READONLY ? 3 : 4;
        ++handles;
        return ESP_OK;
    }
    assert(strcmp(name, "LED_MAP") == 0);
    wait_at(OPEN);
    if (open_error) return open_error;
    if (mode == NVS_READONLY && !namespace_exists) return ESP_ERR_NVS_NOT_FOUND;
    namespace_exists = true;
    *handle = mode == NVS_READONLY ? 1 : 2;
    ++handles;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle handle, const char *key, void *out, size_t *length)
{
    check_nvs();
    if (handle == 3 || handle == 4) {
        unsigned index = setting_key(key);
        assert(((index >= 3 && index <= 7) || (index >= 24 && index <= 28)) && out);
        if (!settings_keys[index].present) return ESP_ERR_NVS_NOT_FOUND;
        assert(*length >= settings_keys[index].size);
        *length = settings_keys[index].size;
        memcpy(out, settings_keys[index].blob, *length);
        return ESP_OK;
    }
    assert(handles == 1 && handle == 1 && strcmp(key, "map") == 0);
    ++reads;
    if (!out && size_error) return size_error;
    if (out && read_error) {
        if (read_error == ESP_ERR_NVS_NOT_FOUND) saved_size = 0;
        return read_error;
    }
    if (!saved_size) return ESP_ERR_NVS_NOT_FOUND;
    if (out) {
        assert(*length >= saved_size);
        memcpy(out, saved, saved_size);
    }
    *length = saved_size;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle handle, const char *key, const void *value, size_t length)
{
    check_nvs();
    if (handle == 4) {
        unsigned index = setting_key(key);
        assert(((index >= 3 && index <= 7) || (index >= 24 && index <= 28)) &&
               length <= sizeof(settings_keys[index].blob));
        memcpy(settings_keys[index].blob, value, length);
        settings_keys[index].size = length;
        settings_keys[index].present = true;
        last_setting_key = index;
        ++settings_writes;
        return ESP_OK;
    }
    assert(handles == 1 && handle == 2 && strcmp(key, "map") == 0);
    ++writes;
    wait_at(WRITE);
    if (set_error) return set_error;
    assert(length <= sizeof(saved));
    memcpy(saved, value, length);
    saved_size = length;
    return ESP_OK;
}

esp_err_t nvs_get_u32(nvs_handle handle, const char *key, uint32_t *value)
{
    if (handle == 1) {
        assert(strcmp(key, "map") == 0);
        return ESP_ERR_NVS_NOT_FOUND;
    }
    unsigned index = setting_key(key);
    assert((handle == 3 || handle == 4) && (index < 3 || index > 7));
    if (!settings_keys[index].present) return ESP_ERR_NVS_NOT_FOUND;
    *value = settings_keys[index].scalar;
    return ESP_OK;
}

esp_err_t nvs_get_str(nvs_handle handle, const char *key, char *out, size_t *length)
{
    assert(handle == 1 && strcmp(key, "map") == 0 && !out);
    *length = 1;
    return map_wrong_type ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}

#define MOCK_MAP_GET(type, c_type) \
esp_err_t nvs_get_##type(nvs_handle handle, const char *key, c_type *value) \
{ \
    assert(handle == 1 && strcmp(key, "map") == 0 && value); \
    return ESP_ERR_NVS_NOT_FOUND; \
}
MOCK_MAP_GET(i8, int8_t)
MOCK_MAP_GET(u8, uint8_t)
MOCK_MAP_GET(i16, int16_t)
MOCK_MAP_GET(u16, uint16_t)
MOCK_MAP_GET(i32, int32_t)
MOCK_MAP_GET(i64, int64_t)
MOCK_MAP_GET(u64, uint64_t)
#undef MOCK_MAP_GET

esp_err_t nvs_set_u32(nvs_handle handle, const char *key, uint32_t value)
{
    unsigned index = setting_key(key);
    assert(handle == 4 && (index < 3 || index > 7));
    settings_keys[index].scalar = value;
    settings_keys[index].present = true;
    last_setting_key = index;
    ++settings_writes;
    return ESP_OK;
}

esp_err_t nvs_erase_all(nvs_handle handle)
{
    check_nvs();
    assert(handles == 1 && handle == 4);
    memset(settings_keys, 0, sizeof(settings_keys));
    ++settings_erases;
    return ESP_OK;
}

esp_err_t nvs_erase_key(nvs_handle handle, const char *key)
{
    check_nvs();
    assert(handles == 1 && handle == 2 && strcmp(key, "map") == 0);
    ++erases;
    wait_at(ERASE);
    if (erase_error) return erase_error;
    if (!saved_size) return ESP_ERR_NVS_NOT_FOUND;
    saved_size = 0;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle handle)
{
    check_nvs();
    assert(handles == 1 && (handle == 2 || handle == 4));
    ++commits;
    return commit_error;
}

void nvs_close(nvs_handle handle)
{
    check_nvs();
    assert(handles == 1 && handle >= 1 && handle <= 4);
    --handles;
}

static void seed(void)
{
    namespace_exists = true;
    memcpy(saved, golden, sizeof(golden));
    saved_size = sizeof(golden);
}

static void make_golden(led_map_t *map)
{
    assert(led_map_create(map, 3, 256, 2) == ESP_OK);
    assert(led_map_set_position(map, 0, 255, 1) == ESP_OK);
    assert(led_map_set_position(map, 2, 0, 0) == ESP_OK);
}

static void check_info(led_map_key_state_t key, bool active, unsigned count, unsigned assigned)
{
    led_map_info_t info;
    assert(led_map_get_info(&info) == ESP_OK);
    assert(info.key_state == key && info.active == active);
    assert(info.count == count && info.assigned == assigned);
    assert(led_map_exists() == (key == LED_MAP_KEY_PRESENT));
}

static void test_geometry(unsigned width, unsigned height, uint16_t count)
{
    led_map_t map, decoded;
    uint8_t blob[LED_MAP_MAX_BLOB_SIZE];
    size_t written;
    assert(led_map_create(&map, count, width, height) == ESP_OK);
    for (uint16_t i = 0; i < count; ++i) {
        unsigned x = i % width;
        unsigned y = (i / width) % height;
        if (y & 1U) x = width - 1U - x;
        assert(led_map_set_position(&map, i, x, y) == ESP_OK);
    }
    assert(led_map_encode(&map, blob, sizeof(blob), &written) == ESP_OK);
    assert(written == 8U + 2U * count + (count + 7U) / 8U);
    assert(led_map_decode(blob, written, &decoded) == ESP_OK);
    for (uint16_t i = 0; i < count; ++i) {
        assert(decoded.position[i].x == map.position[i].x);
        assert(decoded.position[i].y == map.position[i].y);
    }
    assert(memcmp(decoded.valid, map.valid, sizeof(map.valid)) == 0);
}

static void test_codec(void)
{
    test_geometry(1, 1, 1);
    test_geometry(2, 2, 4);
    test_geometry(8, 8, 64);
    test_geometry(16, 8, 127);
    test_geometry(32, 12, LED_MAP_MAX_LEDS);
    test_geometry(256, 256, 56);

    led_map_t map, output;
    uint8_t blob[LED_MAP_MAX_BLOB_SIZE + 2];
    size_t written = 17;
    make_golden(&map);
    map.position[1] = (led_position_t){123, 123};
    memset(blob, 0xAA, sizeof(blob));
    assert(led_map_encode(&map, blob + 1, sizeof(golden) - 1, &written) == ESP_ERR_INVALID_SIZE);
    assert(written == 17);
    for (size_t i = 0; i < sizeof(blob); ++i) assert(blob[i] == 0xAA);
    assert(led_map_encode(&map, blob + 1, sizeof(golden), &written) == ESP_OK);
    assert(written == sizeof(golden) && memcmp(blob + 1, golden, written) == 0);
    assert(blob[0] == 0xAA && blob[written + 1] == 0xAA);
    assert(led_map_decode(golden, sizeof(golden), &output) == ESP_OK);
    assert(output.position[1].x == 0 && output.position[1].y == 0);
    assert(led_map_set_position(&map, 1, 255, 1) == ESP_OK);
    assert(led_map_validate(&map) == ESP_OK);
    assert(led_map_unset_position(&map, 1) == ESP_OK);
    assert(map.valid[0] == 5 && map.position[1].x == 0);
    assert(led_map_create(&map, 2, 256, 256) == ESP_OK);
    assert(led_map_validate(&map) == ESP_OK);
    assert(led_map_set_position(&map, 1, 255, 255) == ESP_OK);
    assert(led_map_encode(&map, blob, sizeof(blob), &written) == ESP_OK);
    assert(led_map_decode(blob, written, &output) == ESP_OK);
    assert(output.position[1].x == 255 && output.position[1].y == 255);

    assert(led_map_create(NULL, 1, 1, 1) == ESP_ERR_INVALID_ARG);
    assert(led_map_create(&map, 0, 1, 1) == ESP_ERR_INVALID_ARG);
    assert(led_map_create(&map, LED_MAP_MAX_LEDS + 1, 1, 1) == ESP_ERR_INVALID_ARG);
    assert(led_map_create(&map, 1, 0, 1) == ESP_ERR_INVALID_ARG);
    assert(led_map_create(&map, 1, 1, 0) == ESP_ERR_INVALID_ARG);
    assert(led_map_create(&map, 1, 257, 1) == ESP_ERR_INVALID_ARG);
    assert(led_map_create(&map, 1, 1, 257) == ESP_ERR_INVALID_ARG);
    assert(map.width == 256 && map.height == 256 && map.count == 2);
    make_golden(&map);
    assert(led_map_set_position(NULL, 0, 0, 0) == ESP_ERR_INVALID_ARG);
    assert(led_map_unset_position(NULL, 0) == ESP_ERR_INVALID_ARG);
    assert(led_map_set_position(&map, 3, 0, 0) == ESP_ERR_INVALID_ARG);
    assert(led_map_unset_position(&map, 4) == ESP_ERR_INVALID_ARG);
    assert(led_map_set_position(&map, 0, 0, 2) == ESP_ERR_INVALID_ARG);
    map.width = 255;
    assert(led_map_set_position(&map, 0, 255, 0) == ESP_ERR_INVALID_ARG);
    assert(led_map_validate(&map) == ESP_ERR_INVALID_RESPONSE);
    make_golden(&map);
    map.valid[0] |= 8;
    assert(led_map_validate(&map) == ESP_ERR_INVALID_RESPONSE);
    map.valid[0] = 5;
    map.valid[1] = 1;
    assert(led_map_validate(&map) == ESP_OK);
    map.version = 2;
    assert(led_map_validate(&map) == ESP_ERR_INVALID_VERSION);
    assert(led_map_validate(NULL) == ESP_ERR_INVALID_ARG);
    assert(led_map_encode(NULL, blob, sizeof(blob), &written) == ESP_ERR_INVALID_ARG);
    assert(led_map_encode(&map, NULL, sizeof(blob), &written) == ESP_ERR_INVALID_ARG);
    assert(led_map_encode(&map, blob, sizeof(blob), NULL) == ESP_ERR_INVALID_ARG);

    memset(&output, 0xAA, sizeof(output));
    assert(led_map_decode(NULL, sizeof(golden), &output) == ESP_ERR_INVALID_ARG);
    assert(led_map_decode(golden, sizeof(golden), NULL) == ESP_ERR_INVALID_ARG);
    assert(led_map_decode(golden, 10, &output) == ESP_ERR_INVALID_SIZE);
    assert(led_map_decode(golden, sizeof(golden) - 1, &output) == ESP_ERR_INVALID_SIZE);
    memcpy(blob, golden, sizeof(golden));
    assert(led_map_decode(blob, sizeof(golden) + 1, &output) == ESP_ERR_INVALID_SIZE);
    blob[2] = 2;
    assert(led_map_decode(blob, sizeof(golden), &output) == ESP_ERR_INVALID_SIZE);
    blob[2] = 3;
    blob[6] = 0;
    assert(led_map_decode(blob, sizeof(golden), &output) == ESP_ERR_INVALID_RESPONSE);
    blob[6] = 2;
    blob[9] = 2;
    assert(led_map_decode(blob, sizeof(golden), &output) == ESP_ERR_INVALID_RESPONSE);
    blob[9] = 1;
    blob[14] = 0x85;
    assert(led_map_decode(blob, sizeof(golden), &output) == ESP_ERR_INVALID_RESPONSE);
    blob[0] = 2;
    assert(led_map_decode(blob, sizeof(golden), &output) == ESP_ERR_INVALID_VERSION);
    const unsigned char *bytes = (const unsigned char *)&output;
    for (size_t i = 0; i < sizeof(output); ++i) assert(bytes[i] == 0xAA);
}

static void test_pre_init(void)
{
    led_map_t map;
    led_map_info_t info = {.count = 9};
    led_position_t pos = {123, 45};
    uint16_t width = 8, height = 9;
    make_golden(&map);
    assert(led_map_save(&map) == ESP_ERR_INVALID_STATE);
    assert(led_map_clear() == ESP_ERR_INVALID_STATE);
    assert(led_map_snapshot(&map) == ESP_ERR_INVALID_STATE && map.count == 3);
    assert(led_map_get_info(&info) == ESP_ERR_INVALID_STATE && info.count == 9);
    assert(!led_map_get_position(0, &pos) && pos.x == 123 && pos.y == 45);
    assert(!led_map_get_size(&width, &height) && width == 8 && height == 9);
    assert(!led_map_exists() && !led_map_is_compatible(3));
}

static void test_load(const char *scenario)
{
    esp_err_t expected = ESP_OK;
    led_map_key_state_t key = LED_MAP_KEY_ABSENT;
    if (strcmp(scenario, "fresh") != 0) seed();
    if (strcmp(scenario, "fresh") == 0) {
        assert(!namespace_exists);
    } else if (strcmp(scenario, "missing-key") == 0) saved_size = 0;
    else if (strcmp(scenario, "open-error") == 0) {
        expected = open_error = ESP_ERR_NVS_INVALID_STATE;
        key = LED_MAP_KEY_UNKNOWN;
    } else if (strcmp(scenario, "size-error") == 0) {
        expected = size_error = ESP_ERR_NVS_INVALID_HANDLE;
        key = LED_MAP_KEY_UNKNOWN;
    } else if (strcmp(scenario, "read-error") == 0) {
        expected = read_error = ESP_ERR_NVS_INVALID_LENGTH;
        key = LED_MAP_KEY_PRESENT;
    } else if (strcmp(scenario, "read-disappeared") == 0) {
        expected = read_error = ESP_ERR_NVS_NOT_FOUND;
        key = LED_MAP_KEY_UNKNOWN;
    } else if (strcmp(scenario, "type-error") == 0) {
        expected = size_error = ESP_ERR_NVS_TYPE_MISMATCH;
        key = LED_MAP_KEY_PRESENT;
    } else if (strcmp(scenario, "wrong-type-hidden") == 0) {
        size_error = ESP_ERR_NVS_NOT_FOUND;
        map_wrong_type = true;
        expected = ESP_ERR_NVS_TYPE_MISMATCH;
        key = LED_MAP_KEY_PRESENT;
    } else if (strcmp(scenario, "bad-size") == 0) {
        saved_size = LED_MAP_MAX_BLOB_SIZE + 1U;
        expected = ESP_ERR_INVALID_SIZE;
        key = LED_MAP_KEY_PRESENT;
    } else if (strncmp(scenario, "legacy-", 7) == 0) {
        const uint8_t header[] = {1, 0, 128, 1, 24, 0, 16, 0};
        memcpy(saved, header, sizeof(header));
        memset(saved + sizeof(header), 0, sizeof(saved) - sizeof(header));
        saved_size = sizeof(saved);
        if (strcmp(scenario, "legacy-corrupt") == 0) {
            saved_size--;
            expected = ESP_ERR_INVALID_SIZE;
        }
        key = LED_MAP_KEY_PRESENT;
    } else if (strcmp(scenario, "bad-header") == 0) {
        saved[6] = 0;
        expected = ESP_ERR_INVALID_RESPONSE;
        key = LED_MAP_KEY_PRESENT;
    } else if (strcmp(scenario, "version-error") == 0) {
        saved[0] = 2;
        expected = ESP_ERR_INVALID_VERSION;
        key = LED_MAP_KEY_PRESENT;
    } else {
        assert(strcmp(scenario, "load-oom") == 0);
        fail_malloc = true;
        expected = ESP_ERR_NO_MEM;
        key = LED_MAP_KEY_PRESENT;
    }
    test_pre_init();
    assert(led_map_init(8) == expected);
    bool created = expected == ESP_OK && key == LED_MAP_KEY_ABSENT;
    assert(handles == 0 && writes == (unsigned)created && erases == 0 && temp_buffers == 0);
    unsigned old_reads = reads;
    assert(led_map_init(8) == ESP_OK);
    assert(mutex_creates == 1 && reads == old_reads && state_buffers == 1);
    if (created) {
        check_info(LED_MAP_KEY_PRESENT, true, 8, 8);
        assert(led_map_clear() == ESP_OK);
    } else {
        check_info(key, false, 0, 0);
    }
    led_map_t map;
    make_golden(&map);
    bool automatic = true;
    const esp_err_t render_error = expected == ESP_OK ? ESP_ERR_NOT_FOUND :
                                   expected == ESP_ERR_NOT_FOUND ? ESP_FAIL : expected;
    assert(led_map_render_snapshot(8, &map, &automatic) == render_error && automatic && map.count == 3);
    assert(led_map_snapshot(&map) == ESP_ERR_NOT_FOUND && map.count == 3);
    assert(led_map_snapshot(NULL) == ESP_ERR_INVALID_ARG);
    assert(led_map_get_info(NULL) == ESP_ERR_INVALID_ARG);
    open_error = size_error = read_error = ESP_OK;
    fail_malloc = false;
    if (strcmp(scenario, "fresh") == 0) {
        fail_malloc = true;
        assert(led_map_save(&map) == ESP_ERR_NO_MEM);
        fail_malloc = false;
        assert(led_map_clear() == ESP_OK);
    } else if (strcmp(scenario, "legacy-map") == 0 ||
               (expected == ESP_ERR_INVALID_SIZE || expected == ESP_ERR_INVALID_RESPONSE ||
                expected == ESP_ERR_INVALID_VERSION || expected == ESP_ERR_NVS_TYPE_MISMATCH)) {
        assert(led_map_clear() == ESP_OK);
    }
    assert(led_map_save(&map) == ESP_OK);
    check_info(LED_MAP_KEY_PRESENT, true, 3, 2);
    assert(led_map_clear() == ESP_OK);
    assert(led_map_clear() == ESP_OK);
    check_info(LED_MAP_KEY_ABSENT, false, 0, 0);
}

static void check_auto(uint16_t count)
{
    led_map_info_t info;
    led_map_t map;
    assert(led_map_get_info(&info) == ESP_OK && info.automatic);
    bool automatic = false;
    assert(led_map_is_compatible(count) && led_map_render_snapshot(count, &map, &automatic) == ESP_OK && automatic);
    assert(info.assigned == count && info.width == (count < 16 ? count : 16));
    assert(info.height == (count + info.width - 1) / info.width);
    for (uint16_t i = 0; i < count; ++i) {
        led_position_t pos;
        const unsigned row = i / info.width, col = i % info.width;
        assert(led_map_get_position(i, &pos));
        assert(pos.y == row && pos.x == (row % 2 ? info.width - col - 1 : col));
    }
    assert(led_map_validate(&map) == ESP_OK);
}

static void test_auto(const char *scenario, const char *path)
{
    unsigned count = 128;
    if (strcmp(scenario, "auto-create") != 0) {
        FILE *file = fopen(path, "rb");
        assert(file);
        saved_size = fread(saved, 1, sizeof(saved), file);
        assert(fclose(file) == 0);
        namespace_exists = true;
    }
    if (strcmp(scenario, "auto-resize") == 0 || strcmp(scenario, "auto-user") == 0) count = 17;
    if (strcmp(scenario, "auto-user-reboot") == 0 || strcmp(scenario, "auto-reload-small") == 0) count = 1;
    if (strcmp(scenario, "auto-corrupt") == 0) {
        saved[2] ^= 0x80;
        assert(led_map_init(1) == ESP_ERR_INVALID_VERSION && writes == 0);
        check_info(LED_MAP_KEY_PRESENT, false, 0, 0);
        return;
    }
    const bool fail_before = strcmp(scenario, "auto-write-error") == 0;
    const bool fail_after = strcmp(scenario, "auto-commit-error") == 0;
    if (fail_before) set_error = ESP_ERR_NVS_INVALID_STATE;
    if (fail_after) commit_error = ESP_ERR_NVS_INVALID_HANDLE;
    if (fail_before || fail_after) {
        assert(led_map_init(1) == (fail_before ? set_error : commit_error));
        check_info(LED_MAP_KEY_UNKNOWN, false, 0, 0);
    } else {
        assert(led_map_init(count) == ESP_OK);
        if (strcmp(scenario, "auto-user-reboot") == 0) {
            led_map_info_t info;
            assert(led_map_get_info(&info) == ESP_OK && !info.automatic && info.count == 17);
            assert(!led_map_is_compatible(count) && writes == 0);
            return;
        }
        check_auto(count);
        if (strncmp(scenario, "auto-reload", 11) == 0) assert(writes == 0);
        if (strcmp(scenario, "auto-resize") == 0 || strcmp(scenario, "auto-create") == 0)
            assert(writes == 1);
        if (strcmp(scenario, "auto-user") == 0) {
            led_map_t map;
            led_map_info_t info;
            assert(led_map_snapshot(&map) == ESP_OK && led_map_save(&map) == ESP_OK);
            assert(led_map_get_info(&info) == ESP_OK && !info.automatic && writes == 1);
            assert(saved[0] == 1 && saved[1] == 0);
        }
    }
    FILE *file = fopen(path, "wb");
    assert(file && fwrite(saved, 1, saved_size, file) == saved_size);
    assert(fclose(file) == 0);
}

static void check_loaded(void)
{
    check_info(LED_MAP_KEY_PRESENT, true, 3, 2);
    led_map_info_t info;
    assert(led_map_get_info(&info) == ESP_OK);
    assert(info.version == LED_MAP_VERSION && info.width == 256 && info.height == 2);
    assert(!info.automatic);
    led_map_t snapshot;
    bool automatic = true;
    fail_malloc = true;
    assert(led_map_render_snapshot(3, &snapshot, &automatic) == ESP_OK && !automatic);
    assert(led_map_render_snapshot(8, &snapshot, &automatic) == ESP_ERR_NOT_FOUND && snapshot.count == 3);
    fail_map_lock = true;
    assert(led_map_render_snapshot(3, &snapshot, &automatic) == ESP_ERR_INVALID_STATE && snapshot.count == 3);
    fail_map_lock = fail_malloc = false;
    led_position_t pos = {0, 0};
    assert(led_map_get_position(0, &pos) && pos.x == 255 && pos.y == 1);
    assert(!led_map_get_position(1, &pos) && pos.x == 255 && pos.y == 1);
    assert(!led_map_get_position(3, &pos));
    assert(!led_map_get_position(0, NULL));
    assert(led_map_get_position(2, &pos) && pos.x == 0 && pos.y == 0);
    uint16_t width, height;
    assert(led_map_get_size(&width, &height) && width == 256 && height == 2);
    assert(!led_map_get_size(NULL, &height) && height == 2);
    assert(!led_map_get_size(&width, NULL) && width == 256);
    assert(!led_map_get_size(&width, &width) && width == 256);
    assert(led_map_is_compatible(3) && !led_map_is_compatible(2) && led_map_is_compatible(3));
}

static void test_storage(void)
{
    seed();
    assert(led_map_init(8) == ESP_OK);
    check_loaded();
    led_map_t map, replacement, snapshot;
    make_golden(&map);
    map.position[1] = (led_position_t){100, 100};
    map.position[99] = (led_position_t){50, 50};
    map.valid[1] = 0xff;
    assert(led_map_save(&map) == ESP_OK && writes == 0 && commits == 0);
    assert(led_map_save(NULL) == ESP_ERR_INVALID_ARG);
    assert(led_map_create(&replacement, 4, 2, 2) == ESP_OK);
    assert(led_map_decode(golden, sizeof(golden) - 1, &replacement) == ESP_ERR_INVALID_SIZE);
    check_loaded();
    fail_malloc = true;
    assert(led_map_save(&replacement) == ESP_ERR_NO_MEM);
    fail_malloc = false;
    check_loaded();
    assert(writes == 0 && handles == 0 && temp_buffers == 0);

    open_error = ESP_ERR_NVS_INVALID_STATE;
    assert(led_map_save(&replacement) == open_error);
    open_error = ESP_OK;
    check_info(LED_MAP_KEY_UNKNOWN, true, 3, 2);
    assert(led_map_save(&map) == ESP_OK && writes == 1);
    const esp_err_t failures[] = {ESP_ERR_NVS_REMOVE_FAILED, ESP_ERR_NVS_NOT_ENOUGH_SPACE};
    for (size_t i = 0; i < sizeof(failures) / sizeof(*failures); ++i) {
        set_error = failures[i];
        assert(led_map_save(&replacement) == failures[i]);
        check_info(LED_MAP_KEY_UNKNOWN, true, 3, 2);
        assert(led_map_snapshot(&snapshot) == ESP_OK && snapshot.position[0].x == 255);
        assert(handles == 0 && temp_buffers == 0);
    }
    set_error = ESP_OK;
    commit_error = ESP_ERR_NVS_INVALID_HANDLE;
    assert(led_map_save(&replacement) == commit_error);
    check_info(LED_MAP_KEY_UNKNOWN, true, 3, 2);
    assert(saved[2] == 4); /* SDK may already have written the replacement. */
    commit_error = ESP_OK;
    assert(led_map_save(&map) == ESP_OK);
    assert(saved_size == sizeof(golden) && memcmp(saved, golden, sizeof(golden)) == 0);
    check_loaded();
    assert(led_map_save(&replacement) == ESP_OK);
    check_info(LED_MAP_KEY_PRESENT, true, 4, 0);
    erase_error = ESP_ERR_NVS_INVALID_STATE;
    assert(led_map_clear() == erase_error);
    check_info(LED_MAP_KEY_UNKNOWN, true, 4, 0);
    erase_error = ESP_OK;
    commit_error = ESP_ERR_NVS_INVALID_HANDLE;
    assert(led_map_clear() == commit_error);
    check_info(LED_MAP_KEY_UNKNOWN, true, 4, 0);
    commit_error = ESP_OK;
    assert(led_map_clear() == ESP_OK);
    assert(led_map_clear() == ESP_OK);
    check_info(LED_MAP_KEY_ABSENT, false, 0, 0);
    assert(saved_size == 0);
}

static void test_settings_storage(void)
{
    seed();
    assert(app_storage_init() == ESP_OK && app_storage_prepare() == ESP_OK);
    assert(app_storage_lock());
    t_settings result = default_set;
    bool fresh = false;
    assert(app_storage_read_settings(&result, &fresh) == ESP_ERR_NVS_NOT_FOUND && fresh);

    t_settings custom = default_set;
    custom.nw_enable = true;
    custom.leds.cnt = 17;
    custom.leds_anim.power_off = 1;
    memcpy(custom.ap.ssid, "custom", sizeof("custom"));
    assert(app_storage_write_settings(&custom) == ESP_OK);
    assert(settings_writes == 24 && last_setting_key == 1);
    assert(settings_keys[1].scalar == 4 && settings_keys[2].scalar == 0xffff);
    assert(settings_keys[4].size == SETTINGS_SSID_MAX_SZ);
    assert(settings_keys[5].size == SETTINGS_PW_MAX_SZ);
    assert(settings_keys[17].scalar == 17);
    assert(app_storage_write_settings(&custom) == ESP_OK && settings_writes == 24);
    assert(app_storage_read_settings(&result, &fresh) == ESP_OK && !fresh);
    assert(result.nw_enable && result.leds.cnt == 17 && strcmp(result.ap.ssid, "custom") == 0);
    assert(result.leds_anim.power_off == 1);
    const unsigned counts[] = {127, 128, 129, 384};
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i) {
        custom.leds.cnt = counts[i];
        assert(settings_validate(&custom) == (counts[i] <= WS2812_MAX_LEDS));
        if (counts[i] > WS2812_MAX_LEDS)
            assert(app_storage_write_settings(&custom) == ESP_ERR_INVALID_ARG);
        settings_keys[17].scalar = counts[i];
        assert(app_storage_read_settings(&result, &fresh) == ESP_OK && !fresh);
        assert(result.leds.cnt == (int)(counts[i] <= WS2812_MAX_LEDS ? counts[i] : WS2812_MAX_LEDS));
        assert(settings_keys[17].scalar == counts[i] && settings_writes == 24);
    }
    custom.leds.cnt = 17;
    settings_keys[17].scalar = 17;
    settings_keys[23].present = false;
    assert(app_storage_read_settings(&result, &fresh) == ESP_OK && !fresh);
    assert(result.leds_anim.power_off == 0);
    settings_keys[2].scalar = 1;
    assert(app_storage_read_settings(&result, &fresh) == ESP_OK && result.nw_enable);

    settings_keys[1].scalar = 5;
    assert(app_storage_read_settings(&result, &fresh) == ESP_ERR_INVALID_VERSION && !fresh);
    assert(result.leds.cnt == 17);
    assert(app_storage_write_settings(&custom) == ESP_ERR_INVALID_VERSION && settings_writes == 24);
    assert(app_storage_reset_settings(&default_set) == ESP_OK);
    assert(settings_erases == 1 && settings_writes == 48 && last_setting_key == 1);
    assert(app_storage_read_settings(&result, &fresh) == ESP_OK && !fresh);
    assert(result.leds.cnt == default_set.leds.cnt && !result.nw_enable);
    app_storage_unlock();

    assert(led_map_init(8) == ESP_OK);
    check_loaded();
    assert(led_map_clear() == ESP_OK);
    assert(app_storage_lock());
    assert(app_storage_read_settings(&result, &fresh) == ESP_OK && !fresh);
    app_storage_unlock();
}

static void *writer(void *arg)
{
    assert(led_map_save(arg) == ESP_OK);
    return NULL;
}

static void *eraser(void *arg)
{
    (void)arg;
    assert(led_map_clear() == ESP_OK);
    return NULL;
}

static void *initializer(void *arg)
{
    (void)arg;
    assert(led_map_init(8) == ESP_OK);
    return NULL;
}

static void test_concurrent(void)
{
    seed();
    assert(led_map_init(8) == ESP_OK);
    led_map_t replacement, snapshot;
    assert(led_map_create(&replacement, LED_MAP_MAX_LEDS, 256, 256) == ESP_OK);
    for (uint16_t i = 0; i < replacement.count; ++i) {
        assert(led_map_set_position(&replacement, i, 255, 255) == ESP_OK);
    }
    pthread_t save_task, clear_task;
    pause_at = WRITE;
    unsigned initial_attempts = lock_attempts;
    assert(pthread_create(&save_task, NULL, writer, &replacement) == 0);
    wait_paused(WRITE);
    assert(pthread_create(&clear_task, NULL, eraser, NULL) == 0);
    for (unsigned i = 0; i < 32; ++i) {
        check_loaded();
        assert(led_map_snapshot(&snapshot) == ESP_OK);
        assert(snapshot.count == 3 && snapshot.position[0].x == 255 && snapshot.valid[0] == 5);
    }
    assert(erases == 0);
    release_after_lock_attempt(initial_attempts + 2);
    wait_paused(ERASE);
    assert(led_map_snapshot(&snapshot) == ESP_OK);
    assert(snapshot.count == replacement.count);
    for (uint16_t i = 0; i < snapshot.count; ++i) {
        assert(snapshot.position[i].x == 255 && snapshot.position[i].y == 255);
    }
    assert(memcmp(snapshot.valid, replacement.valid, sizeof(snapshot.valid)) == 0);
    release_after_lock_attempt(initial_attempts + 2);
    assert(pthread_join(save_task, NULL) == 0);
    assert(pthread_join(clear_task, NULL) == 0);
    check_info(LED_MAP_KEY_ABSENT, false, 0, 0);
    assert(writes == 1 && erases == 1 && commits == 2 && saved_size == 0);
}

static void test_concurrent_init(void)
{
    seed();
    pthread_t first, second;
    pause_at = OPEN;
    assert(pthread_create(&first, NULL, initializer, NULL) == 0);
    wait_paused(OPEN);
    test_pre_init();
    assert(pthread_create(&second, NULL, initializer, NULL) == 0);
    release_after_lock_attempt(2);
    assert(pthread_join(first, NULL) == 0);
    assert(pthread_join(second, NULL) == 0);
    assert(mutex_creates == 1 && reads == 2 && state_buffers == 1);
    check_loaded();
}

static void test_init_retry(const char *scenario)
{
    fail_sync = strcmp(scenario, "sync-fail") == 0;
    fail_mutex = strcmp(scenario, "mutex-oom") == 0;
    fail_calloc = strcmp(scenario, "state-oom") == 0;
    test_pre_init();
    assert(led_map_init(8) == (fail_sync ? ESP_ERR_INVALID_STATE : ESP_ERR_NO_MEM));
    assert(state_buffers == 0 && temp_buffers == 0 && handles == 0);
    assert(mutex_creates == (fail_mutex ? 1U : 0U));
    fail_sync = fail_mutex = fail_calloc = false;
    test_pre_init();
    assert(led_map_init(8) == ESP_OK);
    assert(led_map_init(8) == ESP_OK);
    assert(state_buffers == 1);
    check_info(LED_MAP_KEY_PRESENT, true, 8, 8);
}

int main(int argc, char **argv)
{
    assert(argc >= 2);
    const char *scenario = argv[1];
    if (strncmp(scenario, "auto-", 5) == 0) {
        assert(argc == 3);
        test_auto(scenario, argv[2]);
    } else if (strcmp(scenario, "codec") == 0) test_codec();
    else if (strcmp(scenario, "storage") == 0) test_storage();
    else if (strcmp(scenario, "settings-storage") == 0) test_settings_storage();
    else if (strcmp(scenario, "concurrent") == 0) test_concurrent();
    else if (strcmp(scenario, "concurrent-init") == 0) test_concurrent_init();
    else if (strcmp(scenario, "sync-fail") == 0 || strcmp(scenario, "mutex-oom") == 0 ||
             strcmp(scenario, "state-oom") == 0) test_init_retry(scenario);
    else if (strcmp(scenario, "persist-write") == 0) {
        assert(argc == 3 && led_map_init(8) == ESP_OK);
        led_map_t map;
        make_golden(&map);
        assert(led_map_save(&map) == ESP_OK);
        FILE *file = fopen(argv[2], "wb");
        assert(file && fwrite(saved, 1, saved_size, file) == saved_size);
        assert(fclose(file) == 0);
    } else if (strcmp(scenario, "persist-read") == 0) {
        assert(argc == 3);
        FILE *file = fopen(argv[2], "rb");
        assert(file);
        saved_size = fread(saved, 1, sizeof(saved), file);
        assert(fclose(file) == 0);
        namespace_exists = true;
        assert(led_map_init(8) == ESP_OK);
        check_loaded();
    } else test_load(scenario);
    assert(handles == 0 && temp_buffers == 0);
    assert(state_buffers == (strcmp(scenario, "codec") == 0 ? 0U : 1U));
    printf("PASS %s\n", scenario);
    return 0;
}
