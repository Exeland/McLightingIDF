/*
 * @FilePath: settings.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */

#ifndef USER_COMPONENTS_SETTINGS_SETTINGS_H_
#define USER_COMPONENTS_SETTINGS_SETTINGS_H_

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SETTINGS_AUTH_PW_SZ (32)
#define SETTINGS_SSID_MAX_SZ (32)
#define SETTINGS_PW_MAX_SZ (64)

#define SETTINGS_LANG_RU (0)
#define SETTINGS_LANG_EN (1)

#define SETTINGS_PROTO_NONE (0)
#define SETTINGS_LED_ORDER_COUNT 6
#define SETTINGS_LANG_COUNT 2
#define SETTINGS_PROTOCOL_COUNT 3

/* MQTT connection profile (Rocket profile uses its own fixed broker). */
#define SETTINGS_MQTT_HOST_SZ 254
#define SETTINGS_MQTT_TOPIC_SZ 129
#define SETTINGS_MQTT_CRED_SZ 129
#define SETTINGS_MQTT_CLIENT_ID_SZ 24

enum
{
    MQTT_PROFILE_ROCKET,
    MQTT_PROFILE_CUSTOM
};

/* Application limits: override with project configuration if needed. */
#include "../WS2812FX-idf/ws2812fx_modes.h"
#include "../ws2812/ws2812_config.h"

#ifndef SETTINGS_ANIM_MODE_MAX
#define SETTINGS_ANIM_MODE_MAX (MODE_COUNT - 1)
#endif
#ifndef SETTINGS_ANIM_SPEED_MAX
#define SETTINGS_ANIM_SPEED_MAX 255
#endif
#ifndef SETTINGS_ANIM_BRIGHTNESS_MAX
#define SETTINGS_ANIM_BRIGHTNESS_MAX 255
#endif

typedef struct
{
    char ssid[SETTINGS_SSID_MAX_SZ];
    char pswd[SETTINGS_PW_MAX_SZ];
} t_settings_AP;

typedef struct
{
    char ssid[SETTINGS_SSID_MAX_SZ];
    char pswd[SETTINGS_PW_MAX_SZ];
} t_settings_NW;

typedef struct
{
    int cnt;
    int order;
} t_settings_leds;

typedef struct
{
    int mode;
    int color;
    int speed;
    int brght;
    int power_off;
} t_settings_ledanim;

typedef struct
{
    char pswd[SETTINGS_AUTH_PW_SZ];
} t_settings_auth;

typedef struct
{
    char username[SETTINGS_MQTT_CRED_SZ];
    char password[SETTINGS_MQTT_CRED_SZ];
} t_settings_mqtt_credentials;

typedef struct
{
    bool enabled;
    int profile;
    int port;
    char host[SETTINGS_MQTT_HOST_SZ];
    char base_topic[SETTINGS_MQTT_TOPIC_SZ];
    /* One credential pair for both profiles: the profile selects the broker,
     * not the account. */
    t_settings_mqtt_credentials credentials;
    char client_id[SETTINGS_MQTT_CLIENT_ID_SZ];
} t_settings_mqtt;

typedef struct settings
{
    int vers;
    bool nw_enable;
    int protocol;
    int lang;
    t_settings_auth auth;
    t_settings_AP ap;
    t_settings_NW nw;
    t_settings_leds leds;
    t_settings_ledanim leds_anim;
    t_settings_mqtt mqtt;
    bool direct_enabled, direct_filtered;
    char direct_ip[16];
} t_settings;

/* Schema version targeted by the defaults; the NVS layout keeps its own
 * storage constants in app_storage. */
#define SETTINGS_DEF_VERS 4

extern const t_settings default_set;
/* Table-driven value validation: INT/BOOL ranges and NUL-terminated strings. */
bool settings_direct_policy_snapshot(bool *enabled, bool *filtered, uint32_t *ip);
bool settings_direct_ip_parse(const char *text, uint32_t *ip);
bool settings_validate(const t_settings *settings);

bool settings_auth_password_matches(const char *password);
bool settings_update_auth_pswd(char *pswd);
bool settings_update_ap_ssid(char *ssid);
bool settings_update_ap_pswd(char *pswd);
bool settings_update_nw_ssid(char *ssid);
bool settings_update_nw_pswd(char *pswd);
bool settings_update_lang(int lang_no);
bool settings_update_str_lang(char *lang);
bool settings_update_protocol(int protocol_no);
bool settings_update_leds_order(int order);
bool settings_update_str_sys_leds_order(char *order);
bool settings_update_leds_cnt(int cnt);
bool settings_update_ledsanim_mode(int mode);
bool settings_update_ledsanim_color(int color);
bool settings_update_ledsanim_brght(int brght);
bool settings_update_ledsanim_speed(int speed);
bool settings_update_ledsanim(t_settings_ledanim *anim);
bool settings_update_nw_enable(bool nw_enable);
/* Replaces the whole MQTT profile block; caller validates the contents. */
bool settings_update_mqtt(const t_settings_mqtt *mqtt);
bool settings_save(void);
typedef struct {
    size_t offset;
    size_t size;
} settings_field_span_t;
/* Internal caller supplies the spans of validated, writable settings fields. */
esp_err_t settings_commit_fields(t_settings *patch, const settings_field_span_t *fields, size_t count);

bool settings_read_nvs(t_settings *set);
bool settings_write_nvs(t_settings *set);
/* Legacy mutable pointer: only use with externally serialized access.
 * Returns NULL before successful initialization. Prefer settings_snapshot(). */
t_settings *settings_get(void);
t_settings *get_settings(void);
bool settings_snapshot(t_settings *out);

/* Returned strings are read-only; invalid index returns NULL. */
char *settings_protocol_val_get(int indx);
char *settings_leds_order_val_get(int indx);
char *settings_lang_val_get(int indx);

/* Requires initialized NVS flash. Resets SETT to defaults on startup read failure. */
bool settings_init(void);
/* Startup only. Reset SETT and initialize defaults. */
bool settings_factory_reset(void);
bool get_default_settings(void);
/* Build defaults without modifying live settings or NVS (explicit recovery). */
bool settings_make_defaults(t_settings *out);

#ifdef __cplusplus
}
#endif

#endif /* USER_COMPONENTS_SETTINGS_SETTINGS_H_ */
