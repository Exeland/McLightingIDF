/*
 * @FilePath: led_map.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-03
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#ifndef LED_MAP_H
#define LED_MAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "ws2812_config.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define LED_MAP_VERSION 1U
#define LED_MAP_MAX_WIDTH 256U
#define LED_MAP_MAX_HEIGHT 256U
#define LED_MAP_MAX_LEDS WS2812_MAX_LEDS
#define LED_MAP_MASK_SIZE ((LED_MAP_MAX_LEDS + 7U) / 8U)
#define LED_MAP_MIN_BLOB_SIZE (8U + 2U + 1U)
#define LED_MAP_MAX_BLOB_SIZE (8U + 2U * LED_MAP_MAX_LEDS + LED_MAP_MASK_SIZE)

    typedef struct
    {
        uint8_t x;
        uint8_t y;
    } led_position_t;

    typedef struct
    {
        uint16_t version;
        uint16_t count;
        uint16_t width;
        uint16_t height;
        led_position_t position[LED_MAP_MAX_LEDS];
        uint8_t valid[LED_MAP_MASK_SIZE];
    } led_map_t;

    typedef enum
    {
        LED_MAP_KEY_UNKNOWN,
        LED_MAP_KEY_ABSENT,
        LED_MAP_KEY_PRESENT,
    } led_map_key_state_t;

    typedef struct
    {
        led_map_key_state_t key_state;
        bool active;
        bool automatic; /* True only for a loaded AUTO map. */
        uint16_t count;
        uint16_t assigned;
        uint16_t version;
        uint16_t width;
        uint16_t height;
    } led_map_info_t;

    /* Candidate and codec operations are independent of init. Callers own their
     * buffers, which must not overlap. Outputs are unchanged on error.
     * INVALID_ARG indicates NULL or out-of-range edit arguments, INVALID_VERSION
     * an unsupported version, INVALID_SIZE a blob length or output capacity error,
     * and INVALID_RESPONSE invalid map contents. */
    esp_err_t led_map_create(led_map_t *map, uint16_t count, uint16_t width, uint16_t height);
    esp_err_t led_map_validate(const led_map_t *map);
    esp_err_t led_map_set_position(led_map_t *map, uint16_t index, uint8_t x, uint8_t y);
    esp_err_t led_map_unset_position(led_map_t *map, uint16_t index);
    esp_err_t led_map_encode(const led_map_t *map, uint8_t *blob, size_t capacity, size_t *written);
    esp_err_t led_map_decode(const uint8_t *blob, size_t length, led_map_t *map);

    /* Active-map operations are for task context only. Storage operations must
     * be called without holding the storage lock. Init follows storage setup.
     * The active state and its mutex are allocated once and live until reboot.
     * The supplied count is the effective boot-time physical LED count. On
     * confirmed absence, or when a valid AUTO map has a different count, init
     * persists a new AUTO map. A load error is returned once, but save and clear remain available if
     * synchronization was initialized. Subsequent init calls return ESP_OK.
     * Storage operations propagate SDK errors and may return ESP_ERR_NO_MEM. */
    esp_err_t led_map_init(uint16_t led_count);
    /* Keep the candidate unchanged until save returns. */
    esp_err_t led_map_save(const led_map_t *map);
    esp_err_t led_map_clear(void);

    /* Before initialization, return false or ESP_ERR_INVALID_STATE.
     * exists reports a confirmed key, including a rejected blob.
     * Compatibility checks physical count only. A map is ready for spatial
     * rendering when compatible and assigned > 0, and complete when assigned
     * equals count. Position/size getters leave outputs unchanged on false. */
    bool led_map_exists(void);
    bool led_map_is_compatible(uint16_t led_count);
    bool led_map_get_position(uint16_t index, led_position_t *pos);
    bool led_map_get_size(uint16_t *width, uint16_t *height);
    esp_err_t led_map_get_info(led_map_info_t *info);
    /* Returns ESP_ERR_NOT_FOUND when no active map exists. Use one caller-owned
     * snapshot for the whole frame. The output is unchanged on error. */
    esp_err_t led_map_snapshot(led_map_t *map);

    /* Copies coordinates and provenance under one lock. NOT_FOUND indicates no
     * usable map (absent, different count, or no assignments). Errors preserve
     * both output arguments and must not be treated as absence. */
    esp_err_t led_map_render_snapshot(uint16_t count, led_map_t *map, bool *automatic);

#ifdef __cplusplus
}
#endif

#endif
