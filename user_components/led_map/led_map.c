#include "led_map.h"

#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "../settings/nvs_sync.h"

#define MAP_NAMESPACE "LED_MAP"
#define MAP_KEY "map"
#define HEADER_SIZE 8U
#define MIN_BLOB_SIZE 11U

typedef struct {
    led_map_t map;
    led_map_info_t info;
    SemaphoreHandle_t mutex;
} led_map_state_t;

static led_map_state_t *active_state;

static size_t mask_size(uint16_t count)
{
    return ((size_t)count + 7U) / 8U;
}

static size_t blob_size(uint16_t count)
{
    return HEADER_SIZE + (size_t)count * 2U + mask_size(count);
}

static uint8_t index_bit(uint16_t index)
{
    return (uint8_t)(1U << (index & 7U));
}

static bool assigned(const uint8_t *mask, uint16_t index)
{
    return (mask[index >> 3U] & index_bit(index)) != 0;
}

static bool dimensions_valid(uint16_t count, uint16_t width, uint16_t height)
{
    return count > 0 && count <= LED_MAP_MAX_LEDS &&
           width > 0 && width <= LED_MAP_MAX_WIDTH &&
           height > 0 && height <= LED_MAP_MAX_HEIGHT;
}

static esp_err_t validate_header(uint16_t version, uint16_t count, uint16_t width,
                                 uint16_t height)
{
    if (version != LED_MAP_VERSION) return ESP_ERR_INVALID_VERSION;
    return dimensions_valid(count, width, height) ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static bool mask_padding_valid(const uint8_t *mask, uint16_t count)
{
    unsigned used = count & 7U;
    return used == 0 || (mask[count >> 3U] >> used) == 0;
}

esp_err_t led_map_create(led_map_t *map, uint16_t count, uint16_t width, uint16_t height)
{
    if (!map || !dimensions_valid(count, width, height)) return ESP_ERR_INVALID_ARG;
    memset(map, 0, sizeof(*map));
    map->version = LED_MAP_VERSION;
    map->count = count;
    map->width = width;
    map->height = height;
    return ESP_OK;
}

esp_err_t led_map_validate(const led_map_t *map)
{
    if (!map) return ESP_ERR_INVALID_ARG;
    esp_err_t err = validate_header(map->version, map->count, map->width, map->height);
    if (err != ESP_OK) return err;
    if (!mask_padding_valid(map->valid, map->count)) return ESP_ERR_INVALID_RESPONSE;
    for (uint16_t i = 0; i < map->count; ++i) {
        if (assigned(map->valid, i) &&
            (map->position[i].x >= map->width || map->position[i].y >= map->height)) {
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
    return ESP_OK;
}

esp_err_t led_map_set_position(led_map_t *map, uint16_t index, uint8_t x, uint8_t y)
{
    if (!map) return ESP_ERR_INVALID_ARG;
    esp_err_t err = validate_header(map->version, map->count, map->width, map->height);
    if (err != ESP_OK) return err;
    if (index >= map->count || x >= map->width || y >= map->height) {
        return ESP_ERR_INVALID_ARG;
    }
    map->position[index] = (led_position_t){x, y};
    map->valid[index >> 3U] |= index_bit(index);
    return ESP_OK;
}

esp_err_t led_map_unset_position(led_map_t *map, uint16_t index)
{
    if (!map) return ESP_ERR_INVALID_ARG;
    esp_err_t err = validate_header(map->version, map->count, map->width, map->height);
    if (err != ESP_OK) return err;
    if (index >= map->count) return ESP_ERR_INVALID_ARG;
    map->valid[index >> 3U] &= (uint8_t)~index_bit(index);
    map->position[index] = (led_position_t){0, 0};
    return ESP_OK;
}

static uint16_t get_le16(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | ((uint16_t)bytes[1] << 8U));
}

static void put_le16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8U);
}

/* Internal callers have already validated the candidate and the capacity. */
static uint16_t pack_map(const led_map_t *map, uint8_t *blob)
{
    put_le16(blob, map->version);
    put_le16(blob + 2, map->count);
    put_le16(blob + 4, map->width);
    put_le16(blob + 6, map->height);
    uint8_t *xy = blob + HEADER_SIZE;
    uint16_t total = 0;
    for (uint16_t i = 0; i < map->count; ++i, xy += 2) {
        bool valid = assigned(map->valid, i);
        xy[0] = valid ? map->position[i].x : 0;
        xy[1] = valid ? map->position[i].y : 0;
        total += valid;
    }
    memcpy(xy, map->valid, mask_size(map->count));
    return total;
}

esp_err_t led_map_encode(const led_map_t *map, uint8_t *blob, size_t capacity, size_t *written)
{
    if (!blob || !written) return ESP_ERR_INVALID_ARG;
    esp_err_t err = led_map_validate(map);
    if (err != ESP_OK) return err;
    size_t length = blob_size(map->count);
    if (capacity < length) return ESP_ERR_INVALID_SIZE;
    pack_map(map, blob);
    *written = length;
    return ESP_OK;
}

static esp_err_t validate_blob(const uint8_t *blob, size_t length, uint16_t *total)
{
    if (length < MIN_BLOB_SIZE || length > LED_MAP_MAX_BLOB_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }
    uint16_t count = get_le16(blob + 2);
    uint16_t width = get_le16(blob + 4);
    uint16_t height = get_le16(blob + 6);
    esp_err_t err = validate_header(get_le16(blob), count, width, height);
    if (err != ESP_OK) return err;
    if (length != blob_size(count)) return ESP_ERR_INVALID_SIZE;
    const uint8_t *xy = blob + HEADER_SIZE;
    const uint8_t *mask = xy + (size_t)count * 2U;
    if (!mask_padding_valid(mask, count)) return ESP_ERR_INVALID_RESPONSE;
    uint16_t found = 0;
    for (uint16_t i = 0; i < count; ++i, xy += 2) {
        if (assigned(mask, i)) {
            if (xy[0] >= width || xy[1] >= height) return ESP_ERR_INVALID_RESPONSE;
            ++found;
        }
    }
    *total = found;
    return ESP_OK;
}

/* The input has passed validation or was packed from a validated candidate. */
static void unpack_map(const uint8_t *blob, led_map_t *map)
{
    memset(map, 0, sizeof(*map));
    map->version = get_le16(blob);
    map->count = get_le16(blob + 2);
    map->width = get_le16(blob + 4);
    map->height = get_le16(blob + 6);
    const uint8_t *xy = blob + HEADER_SIZE;
    const uint8_t *mask = xy + (size_t)map->count * 2U;
    memcpy(map->valid, mask, mask_size(map->count));
    for (uint16_t i = 0; i < map->count; ++i, xy += 2) {
        if (assigned(mask, i)) map->position[i] = (led_position_t){xy[0], xy[1]};
    }
}

esp_err_t led_map_decode(const uint8_t *blob, size_t length, led_map_t *map)
{
    if (!blob || !map) return ESP_ERR_INVALID_ARG;
    uint16_t total;
    esp_err_t err = validate_blob(blob, length, &total);
    if (err == ESP_OK) unpack_map(blob, map);
    return err;
}

/* The state is published once and remains valid for the life of the firmware.
 * Storage writers take nvs_sync before taking the state mutex. */
static led_map_state_t *get_state(void)
{
    taskENTER_CRITICAL();
    led_map_state_t *state = active_state;
    taskEXIT_CRITICAL();
    return state;
}

static led_map_state_t *lock_map(void)
{
    led_map_state_t *state = get_state();
    if (state) xSemaphoreTake(state->mutex, portMAX_DELAY);
    return state;
}

static void publish_blob(led_map_state_t *state, const uint8_t *blob, uint16_t total)
{
    unpack_map(blob, &state->map);
    state->info = (led_map_info_t){LED_MAP_KEY_PRESENT, true, state->map.count, total};
}

/* Called during init under nvs_sync, before the state is published. */
static esp_err_t load_map(led_map_state_t *state)
{
    nvs_handle handle;
    esp_err_t err = nvs_open(MAP_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        state->info.key_state = LED_MAP_KEY_ABSENT;
        return ESP_OK;
    }
    if (err != ESP_OK) return err;

    size_t length = 0;
    err = nvs_get_blob(handle, MAP_KEY, NULL, &length);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        state->info.key_state = LED_MAP_KEY_ABSENT;
        err = ESP_OK;
    } else if (err == ESP_ERR_NVS_TYPE_MISMATCH) {
        state->info.key_state = LED_MAP_KEY_PRESENT;
    } else if (err == ESP_OK) {
        state->info.key_state = LED_MAP_KEY_PRESENT;
        if (length < MIN_BLOB_SIZE || length > LED_MAP_MAX_BLOB_SIZE) {
            err = ESP_ERR_INVALID_SIZE;
        } else {
            uint8_t *blob = malloc(length);
            if (!blob) {
                err = ESP_ERR_NO_MEM;
            } else {
                err = nvs_get_blob(handle, MAP_KEY, blob, &length);
                if (err == ESP_ERR_NVS_NOT_FOUND) state->info.key_state = LED_MAP_KEY_ABSENT;
                uint16_t total;
                if (err == ESP_OK) err = validate_blob(blob, length, &total);
                if (err == ESP_OK) publish_blob(state, blob, total);
                free(blob);
            }
        }
    }
    nvs_close(handle);
    return err;
}

esp_err_t led_map_init(void)
{
    if (get_state()) return ESP_OK;
    if (!nvs_sync_lock(portMAX_DELAY)) return ESP_ERR_INVALID_STATE;
    esp_err_t err = ESP_OK;
    if (!get_state()) {
        led_map_state_t *state = calloc(1, sizeof(*state));
        if (state) {
            state->mutex = xSemaphoreCreateMutex();
            if (!state->mutex) {
                free(state);
                state = NULL;
            }
        }
        if (!state) {
            err = ESP_ERR_NO_MEM;
        } else {
            err = load_map(state);
            taskENTER_CRITICAL();
            active_state = state;
            taskEXIT_CRITICAL();
        }
    }
    nvs_sync_unlock();
    return err;
}

/* The caller holds the map mutex. The candidate has been validated. */
static bool matches_saved_map(const led_map_state_t *state, const led_map_t *map)
{
    const led_map_t *saved = &state->map;
    if (state->info.key_state != LED_MAP_KEY_PRESENT || !state->info.active ||
        map->version != saved->version || map->count != saved->count ||
        map->width != saved->width || map->height != saved->height ||
        memcmp(map->valid, saved->valid, mask_size(map->count)) != 0) {
        return false;
    }
    for (uint16_t i = 0; i < map->count; ++i) {
        if (assigned(map->valid, i) &&
            (map->position[i].x != saved->position[i].x ||
             map->position[i].y != saved->position[i].y)) {
            return false;
        }
    }
    return true;
}

esp_err_t led_map_save(const led_map_t *map)
{
    led_map_state_t *state = get_state();
    if (!state) return ESP_ERR_INVALID_STATE;
    esp_err_t err = led_map_validate(map);
    if (err != ESP_OK) return err;
    if (!nvs_sync_lock(portMAX_DELAY)) return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(state->mutex, portMAX_DELAY);
    bool identical = matches_saved_map(state, map);
    xSemaphoreGive(state->mutex);
    if (identical) {
        nvs_sync_unlock();
        return ESP_OK;
    }

    size_t length = blob_size(map->count);
    uint8_t *blob = malloc(length);
    if (!blob) {
        nvs_sync_unlock();
        return ESP_ERR_NO_MEM;
    }
    uint16_t total = pack_map(map, blob);
    nvs_handle handle;
    err = nvs_open(MAP_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, MAP_KEY, blob, length);
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    xSemaphoreTake(state->mutex, portMAX_DELAY);
    if (err == ESP_OK) publish_blob(state, blob, total);
    else state->info.key_state = LED_MAP_KEY_UNKNOWN;
    xSemaphoreGive(state->mutex);
    free(blob);
    nvs_sync_unlock();
    return err;
}

esp_err_t led_map_clear(void)
{
    led_map_state_t *state = get_state();
    if (!state || !nvs_sync_lock(portMAX_DELAY)) return ESP_ERR_INVALID_STATE;

    /* A read-only probe avoids creating the namespace on a fresh device. */
    nvs_handle handle;
    esp_err_t err = nvs_open(MAP_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    } else if (err == ESP_OK) {
        nvs_close(handle);
        err = nvs_open(MAP_NAMESPACE, NVS_READWRITE, &handle);
        if (err == ESP_OK) {
            err = nvs_erase_key(handle, MAP_KEY);
            if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) err = nvs_commit(handle);
            nvs_close(handle);
        }
    }
    xSemaphoreTake(state->mutex, portMAX_DELAY);
    if (err == ESP_OK) {
        state->info = (led_map_info_t){.key_state = LED_MAP_KEY_ABSENT};
    } else {
        state->info.key_state = LED_MAP_KEY_UNKNOWN;
    }
    xSemaphoreGive(state->mutex);
    nvs_sync_unlock();
    return err;
}

esp_err_t led_map_get_info(led_map_info_t *info)
{
    if (!info) return ESP_ERR_INVALID_ARG;
    led_map_state_t *state = lock_map();
    if (!state) return ESP_ERR_INVALID_STATE;
    *info = state->info;
    xSemaphoreGive(state->mutex);
    return ESP_OK;
}

bool led_map_exists(void)
{
    led_map_info_t info;
    return led_map_get_info(&info) == ESP_OK && info.key_state == LED_MAP_KEY_PRESENT;
}

bool led_map_is_compatible(uint16_t led_count)
{
    led_map_info_t info;
    return led_map_get_info(&info) == ESP_OK && info.active && info.count == led_count;
}

bool led_map_get_position(uint16_t index, led_position_t *pos)
{
    if (!pos) return false;
    led_map_state_t *state = lock_map();
    if (!state) return false;
    bool found = state->info.active && index < state->map.count && assigned(state->map.valid, index);
    if (found) *pos = state->map.position[index];
    xSemaphoreGive(state->mutex);
    return found;
}

bool led_map_get_size(uint16_t *width, uint16_t *height)
{
    if (!width || !height || width == height) return false;
    led_map_state_t *state = lock_map();
    if (!state) return false;
    bool found = state->info.active;
    if (found) {
        *width = state->map.width;
        *height = state->map.height;
    }
    xSemaphoreGive(state->mutex);
    return found;
}

esp_err_t led_map_snapshot(led_map_t *map)
{
    if (!map) return ESP_ERR_INVALID_ARG;
    led_map_state_t *state = lock_map();
    if (!state) return ESP_ERR_INVALID_STATE;
    bool found = state->info.active;
    if (found) *map = state->map;
    xSemaphoreGive(state->mutex);
    return found ? ESP_OK : ESP_ERR_NOT_FOUND;
}
