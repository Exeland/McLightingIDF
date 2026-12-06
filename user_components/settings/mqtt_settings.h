/*
 * @FilePath: mqtt_settings.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-04
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "settings.h"

#ifdef __cplusplus
extern "C"
{
#endif

    /* The MQTT profile lives inside t_settings (member `mqtt`) alongside the
     * other persistent settings; these names are public aliases. */
    typedef t_settings_mqtt mqtt_settings_t;
    typedef t_settings_mqtt_credentials mqtt_credentials_t;

    /* Missing settings return disabled defaults. These calls route through
     * the settings component and follow its storage lock discipline. */
    esp_err_t mqtt_settings_read(mqtt_settings_t *out);
    esp_err_t mqtt_settings_write(const mqtt_settings_t *settings);
    esp_err_t mqtt_settings_reset(void);

    /* Transitional migration: reads the pre-unification MQTT_CFG record and
     * fills `out` when present. Called by app_storage during the unified
     * settings read while the storage lock is held. Remove together with the
     * migration window. */
    esp_err_t mqtt_settings_import_legacy(t_settings_mqtt *out, bool *found);
#ifdef __cplusplus
}
#endif
