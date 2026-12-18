/*
 * @FilePath: app_storage.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-03
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#ifndef APP_STORAGE_H
#define APP_STORAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

    struct settings;

    typedef enum
    {
        APP_STORAGE_KEY_UNKNOWN,
        APP_STORAGE_KEY_ABSENT,
        APP_STORAGE_KEY_PRESENT,
    } app_storage_key_state_t;

    esp_err_t app_storage_init(void);
    esp_err_t app_storage_prepare(void);
    /* Task context only. Hold this lock across I/O and publication of its result. */
    bool app_storage_lock(void);
    void app_storage_unlock(void);

    /* The caller holds the storage lock for the following operations. */
    esp_err_t app_storage_read_settings(struct settings *settings, bool *fresh);
    esp_err_t app_storage_write_settings(const struct settings *settings);
    esp_err_t app_storage_reset_settings(const struct settings *defaults);

    /* On ESP_OK, the caller owns the returned buffer (NULL if the key is absent).
     * The key state is also reported on error. */
    esp_err_t app_storage_read_led_map(size_t min_length, size_t max_length,
                                       uint8_t **blob, size_t *length,
                                       app_storage_key_state_t *key_state);
    esp_err_t app_storage_write_led_map(const uint8_t *blob, size_t length);
    esp_err_t app_storage_clear_led_map(void);

#ifdef __cplusplus
}
#endif

#endif
