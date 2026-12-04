#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { MQTT_PROFILE_ROCKET, MQTT_PROFILE_CUSTOM };

typedef struct {
    char username[129];
    char password[129];
} mqtt_credentials_t;

typedef struct {
    bool enabled;
    uint8_t profile;
    uint16_t port;
    char host[254];
    char base_topic[129];
    mqtt_credentials_t rocket;
    mqtt_credentials_t custom;
} mqtt_settings_t;

/* Missing settings return disabled defaults. These calls own the storage lock. */
esp_err_t mqtt_settings_read(mqtt_settings_t *out);
esp_err_t mqtt_settings_write(const mqtt_settings_t *settings);
esp_err_t mqtt_settings_reset(void);
#ifdef __cplusplus
}
#endif
