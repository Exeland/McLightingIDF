/*
 * @FilePath: led_map.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-03
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#include "led_map.h"
#include "led_map_geometry.h"
#include "../../main/memory_diagnostics.h"

#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "app_storage.h"

#define HEADER_SIZE 8U
#define LEGACY_MAP_MAX_LEDS 384U

/* NVS-only envelope. USER and legacy records are plain v1 blobs. Keeping
 * the marker and map in a single NVS value prevents provenance skew. */
static const uint8_t auto_prefix[] = {0xa1, 0x4d};

typedef struct
{
    led_map_t map;
    led_map_info_t info;
    SemaphoreHandle_t mutex;
    esp_err_t load_status;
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
                                 uint16_t height, uint16_t limit)
{
    if (version != LED_MAP_VERSION)
        return ESP_ERR_INVALID_VERSION;
    return count > 0 && count <= limit && width > 0 && width <= LED_MAP_MAX_WIDTH &&
                   height > 0 && height <= LED_MAP_MAX_HEIGHT
               ? ESP_OK
               : ESP_ERR_INVALID_RESPONSE;
}

static bool mask_padding_valid(const uint8_t *mask, uint16_t count)
{
    unsigned used = count & 7U;
    return used == 0 || (mask[count >> 3U] >> used) == 0;
}

esp_err_t led_map_create(led_map_t *map, uint16_t count, uint16_t width, uint16_t height)
{
    if (!map || !dimensions_valid(count, width, height))
        return ESP_ERR_INVALID_ARG;
    memset(map, 0, sizeof(*map));
    map->version = LED_MAP_VERSION;
    map->count = count;
    map->width = width;
    map->height = height;
    return ESP_OK;
}

esp_err_t led_map_validate(const led_map_t *map)
{
    if (!map)
        return ESP_ERR_INVALID_ARG;
    esp_err_t err = validate_header(map->version, map->count, map->width, map->height, LED_MAP_MAX_LEDS);
    if (err != ESP_OK)
        return err;
    if (!mask_padding_valid(map->valid, map->count))
        return ESP_ERR_INVALID_RESPONSE;
    for (uint16_t i = 0; i < map->count; ++i)
    {
        if (assigned(map->valid, i) &&
            (map->position[i].x >= map->width || map->position[i].y >= map->height))
        {
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
    return ESP_OK;
}

esp_err_t led_map_set_position(led_map_t *map, uint16_t index, uint8_t x, uint8_t y)
{
    if (!map)
        return ESP_ERR_INVALID_ARG;
    esp_err_t err = validate_header(map->version, map->count, map->width, map->height, LED_MAP_MAX_LEDS);
    if (err != ESP_OK)
        return err;
    if (index >= map->count || x >= map->width || y >= map->height)
    {
        return ESP_ERR_INVALID_ARG;
    }
    map->position[index] = (led_position_t){x, y};
    map->valid[index >> 3U] |= index_bit(index);
    return ESP_OK;
}

esp_err_t led_map_unset_position(led_map_t *map, uint16_t index)
{
    if (!map)
        return ESP_ERR_INVALID_ARG;
    esp_err_t err = validate_header(map->version, map->count, map->width, map->height, LED_MAP_MAX_LEDS);
    if (err != ESP_OK)
        return err;
    if (index >= map->count)
        return ESP_ERR_INVALID_ARG;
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
    for (uint16_t i = 0; i < map->count; ++i, xy += 2)
    {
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
    if (!blob || !written)
        return ESP_ERR_INVALID_ARG;
    esp_err_t err = led_map_validate(map);
    if (err != ESP_OK)
        return err;
    size_t length = blob_size(map->count);
    if (capacity < length)
        return ESP_ERR_INVALID_SIZE;
    pack_map(map, blob);
    *written = length;
    return ESP_OK;
}

static esp_err_t validate_blob(const uint8_t *blob, size_t length, uint16_t limit, uint16_t *total)
{
    if (length < LED_MAP_MIN_BLOB_SIZE || length > blob_size(limit))
    {
        return ESP_ERR_INVALID_SIZE;
    }
    uint16_t count = get_le16(blob + 2);
    uint16_t width = get_le16(blob + 4);
    uint16_t height = get_le16(blob + 6);
    esp_err_t err = validate_header(get_le16(blob), count, width, height, limit);
    if (err != ESP_OK)
        return err;
    if (length != blob_size(count))
        return ESP_ERR_INVALID_SIZE;
    const uint8_t *xy = blob + HEADER_SIZE;
    const uint8_t *mask = xy + (size_t)count * 2U;
    if (!mask_padding_valid(mask, count))
        return ESP_ERR_INVALID_RESPONSE;
    uint16_t found = 0;
    for (uint16_t i = 0; i < count; ++i, xy += 2)
    {
        if (assigned(mask, i))
        {
            if (xy[0] >= width || xy[1] >= height)
                return ESP_ERR_INVALID_RESPONSE;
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
    for (uint16_t i = 0; i < map->count; ++i, xy += 2)
    {
        if (assigned(mask, i))
            map->position[i] = (led_position_t){xy[0], xy[1]};
    }
}

esp_err_t led_map_decode(const uint8_t *blob, size_t length, led_map_t *map)
{
    if (!blob || !map)
        return ESP_ERR_INVALID_ARG;
    uint16_t total;
    esp_err_t err = validate_blob(blob, length, LED_MAP_MAX_LEDS, &total);
    if (err == ESP_OK)
        unpack_map(blob, map);
    return err;
}

/* The state is published once and remains valid for the life of the firmware.
 * Storage writers take the storage lock before taking the state mutex. */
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
    if (state && !xSemaphoreTake(state->mutex, portMAX_DELAY))
        return NULL;
    return state;
}

static void publish_blob(led_map_state_t *state, const uint8_t *blob, uint16_t total,
                         bool automatic)
{
    unpack_map(blob, &state->map);
    state->info = (led_map_info_t){
        .key_state = LED_MAP_KEY_PRESENT,
        .active = true,
        .automatic = automatic,
        .count = state->map.count,
        .assigned = total,
        .version = state->map.version,
        .width = state->map.width,
        .height = state->map.height,
    };
}

/* Called during init under the storage lock. Build the v1 payload directly
 * in the storage record to avoid a second map or a full XY workspace. */
static esp_err_t create_auto(led_map_state_t *state, uint16_t count)
{
    const uint16_t width = led_map_snake_width(count);
    const uint16_t height = led_map_snake_height(count, width);
    const size_t length = sizeof(auto_prefix) + blob_size(count);
    uint8_t *record = malloc(length);
    if (!record)
        return ESP_ERR_NO_MEM;
    memcpy(record, auto_prefix, sizeof(auto_prefix));
    uint8_t *blob = record + sizeof(auto_prefix);
    put_le16(blob, LED_MAP_VERSION);
    put_le16(blob + 2, count);
    put_le16(blob + 4, width);
    put_le16(blob + 6, height);
    uint8_t *xy = blob + HEADER_SIZE;
    uint8_t *mask = xy + 2U * count;
    memset(mask, 0, mask_size(count));
    for (uint16_t i = 0; i < count; ++i)
    {
        led_map_snake_xy(i, width, xy, xy + 1);
        xy += 2;
        mask[i >> 3U] |= index_bit(i);
    }
    esp_err_t err = app_storage_write_led_map(record, length);
    if (err == ESP_OK)
        publish_blob(state, blob, count, true);
    else
        state->info.key_state = LED_MAP_KEY_UNKNOWN;
    free(record);
    return err;
}

/* Called with the storage lock held, before the state is published. */
static esp_err_t load_map(led_map_state_t *state, uint16_t led_count)
{
    uint8_t *blob;
    size_t length;
    app_storage_key_state_t key_state;
    esp_err_t err = app_storage_read_led_map(LED_MAP_MIN_BLOB_SIZE,
                                             blob_size(LEGACY_MAP_MAX_LEDS),
                                             &blob, &length, &key_state);
    if (key_state == APP_STORAGE_KEY_PRESENT)
        state->info.key_state = LED_MAP_KEY_PRESENT;
    if (key_state == APP_STORAGE_KEY_ABSENT)
        state->info.key_state = LED_MAP_KEY_ABSENT;
    if (err != ESP_OK)
        return err;
    if (!blob)
        return key_state == APP_STORAGE_KEY_ABSENT ? create_auto(state, led_count) : ESP_FAIL;

    const bool automatic = memcmp(blob, auto_prefix, sizeof(auto_prefix)) == 0;
    const size_t offset = automatic ? sizeof(auto_prefix) : 0;
    const uint8_t *payload = blob + offset;
    uint16_t total;
    /* A valid legacy USER blob may be too large for the active snapshot.
     * Inspect it only during boot, without decoding or modifying the key. */
    if (!automatic && length > LED_MAP_MAX_BLOB_SIZE)
    {
        err = validate_blob(payload, length, LEGACY_MAP_MAX_LEDS, &total);
        free(blob);
        return err;
    }
    err = validate_blob(payload, length - offset, LED_MAP_MAX_LEDS, &total);
    const bool regenerate = err == ESP_OK && automatic && get_le16(payload + 2) != led_count;
    if (err == ESP_OK && !regenerate)
        publish_blob(state, payload, total, automatic);
    free(blob);
    if (regenerate)
        return create_auto(state, led_count);
    return err;
}

esp_err_t led_map_init(uint16_t led_count)
{
    if (!led_count || led_count > LED_MAP_MAX_LEDS)
        return ESP_ERR_INVALID_ARG;
    if (get_state())
        return ESP_OK;
    if (!app_storage_lock())
        return ESP_ERR_INVALID_STATE;
    esp_err_t err = ESP_OK;
    if (!get_state())
    {
        led_map_state_t *state = calloc(1, sizeof(*state));
        if (state)
        {
            state->mutex = xSemaphoreCreateMutex();
            if (!state->mutex)
            {
                free(state);
                state = NULL;
            }
        }
        if (!state)
        {
            err = ESP_ERR_NO_MEM;
        }
        else
        {
            err = load_map(state, led_count);
            state->load_status = err;
            taskENTER_CRITICAL();
            active_state = state;
            taskEXIT_CRITICAL();
        }
    }
    app_storage_unlock();
    return err;
}

/* The caller holds the map mutex. The candidate has been validated. */
static bool matches_saved_map(const led_map_state_t *state, const led_map_t *map)
{
    const led_map_t *saved = &state->map;
    if (state->info.key_state != LED_MAP_KEY_PRESENT || !state->info.active || state->info.automatic ||
        map->version != saved->version || map->count != saved->count ||
        map->width != saved->width || map->height != saved->height ||
        memcmp(map->valid, saved->valid, mask_size(map->count)) != 0)
    {
        return false;
    }
    for (uint16_t i = 0; i < map->count; ++i)
    {
        if (assigned(map->valid, i) &&
            (map->position[i].x != saved->position[i].x ||
             map->position[i].y != saved->position[i].y))
        {
            return false;
        }
    }
    return true;
}

esp_err_t led_map_save(const led_map_t *map)
{
    led_map_state_t *state = get_state();
    if (!state)
        return ESP_ERR_INVALID_STATE;
    esp_err_t err = led_map_validate(map);
    if (err != ESP_OK)
        return err;
    if (!app_storage_lock())
        return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(state->mutex, portMAX_DELAY);
    bool identical = matches_saved_map(state, map);
    xSemaphoreGive(state->mutex);
    if (identical)
    {
        app_storage_unlock();
        return ESP_OK;
    }

    size_t length = blob_size(map->count);
    uint8_t *blob = malloc(length);
    if (!blob)
    {
        app_storage_unlock();
        return ESP_ERR_NO_MEM;
    }
    uint16_t total = pack_map(map, blob);
    memory_sample("map-save-buffer");
    err = app_storage_write_led_map(blob, length);
    xSemaphoreTake(state->mutex, portMAX_DELAY);
    state->load_status = err;
    if (err == ESP_OK)
        publish_blob(state, blob, total, false);
    else
        state->info.key_state = LED_MAP_KEY_UNKNOWN;
    xSemaphoreGive(state->mutex);
    free(blob);
    app_storage_unlock();
    return err;
}

esp_err_t led_map_clear(void)
{
    led_map_state_t *state = get_state();
    if (!state || !app_storage_lock())
        return ESP_ERR_INVALID_STATE;

    esp_err_t err = app_storage_clear_led_map();
    xSemaphoreTake(state->mutex, portMAX_DELAY);
    state->load_status = err;
    if (err == ESP_OK)
    {
        state->info = (led_map_info_t){.key_state = LED_MAP_KEY_ABSENT};
    }
    else
    {
        state->info.key_state = LED_MAP_KEY_UNKNOWN;
    }
    xSemaphoreGive(state->mutex);
    app_storage_unlock();
    return err;
}

esp_err_t led_map_get_info(led_map_info_t *info)
{
    if (!info)
        return ESP_ERR_INVALID_ARG;
    led_map_state_t *state = lock_map();
    if (!state)
        return ESP_ERR_INVALID_STATE;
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
    if (!pos)
        return false;
    led_map_state_t *state = lock_map();
    if (!state)
        return false;
    bool found = state->info.active && index < state->map.count && assigned(state->map.valid, index);
    if (found)
        *pos = state->map.position[index];
    xSemaphoreGive(state->mutex);
    return found;
}

bool led_map_get_size(uint16_t *width, uint16_t *height)
{
    if (!width || !height || width == height)
        return false;
    led_map_state_t *state = lock_map();
    if (!state)
        return false;
    bool found = state->info.active;
    if (found)
    {
        *width = state->map.width;
        *height = state->map.height;
    }
    xSemaphoreGive(state->mutex);
    return found;
}

esp_err_t led_map_snapshot(led_map_t *map)
{
    if (!map)
        return ESP_ERR_INVALID_ARG;
    led_map_state_t *state = lock_map();
    if (!state)
        return ESP_ERR_INVALID_STATE;
    bool found = state->info.active;
    if (found)
        *map = state->map;
    xSemaphoreGive(state->mutex);
    return found ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t led_map_render_snapshot(uint16_t count, led_map_t *map, bool *automatic)
{
    if (!map || !automatic || !count || count > LED_MAP_MAX_LEDS)
        return ESP_ERR_INVALID_ARG;
    led_map_state_t *state = lock_map();
    if (!state)
        return ESP_ERR_INVALID_STATE;
    esp_err_t err = state->load_status;
    if (err == ESP_ERR_NOT_FOUND)
        err = ESP_FAIL;
    if (err == ESP_OK)
    {
        if (!state->info.active || state->info.count != count || !state->info.assigned)
        {
            err = ESP_ERR_NOT_FOUND;
        }
        else
        {
            *map = state->map;
            *automatic = state->info.automatic;
        }
    }
    xSemaphoreGive(state->mutex);
    return err;
}
