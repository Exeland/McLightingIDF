/*
 * @FilePath: shell_cmd.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */

#include <stdio.h>
#include <string.h>
#include "esp_system.h"
#include "shell_cmd.h"
#include "../../main/led_animator.h"
#include "../settings/settings.h"

#define DEVICE_NAME "McLighting"

/* One row per setting: full name, setter, legacy omitted-value permission.
 * Only Wi-Fi passwords may be omitted, for compatibility with open networks. */
#define SHELL_SETTINGS(X) \
    X("auth.pswd",     settings_update_auth_pswd,          false) \
    X("ap.ssid",       settings_update_ap_ssid,            false) \
    X("ap.pswd",       settings_update_ap_pswd,            true)  \
    X("nw.ssid",       settings_update_nw_ssid,            false) \
    X("nw.pswd",       settings_update_nw_pswd,            true)  \
    X("nw.enbl",       settings_update_str_nw_enable,      false) \
    X("sys.lang",      settings_update_str_lang,          false) \
    X("sys.led_order", settings_update_str_sys_leds_order, false) \
    X("sys.led_cnt",   settings_update_str_sys_leds_cnt,   false)

#define SHELL_COMMANDS(X) \
    X("getdevtype", cmnd_get_name) \
    X("getname",    cmnd_get_name) \
    X("setmode",    cmnd_set_mode) \
    X("setcolor",   cmnd_set_color) \
    X("setspeed",   cmnd_set_speed) \
    X("setbrghtns", cmnd_set_brightness) \
    X("setpower",   cmnd_set_power) \
    X("set",        cmnd_set) \
    X("save",       cmnd_save) \
    X("reset",      cmnd_reset)

typedef bool (*setting_handler_t)(char *value);
typedef struct
{
    const char *name;
    setting_handler_t setter;
    bool allow_omitted;
} setting_command_t;

static bool settings_update_str_nw_enable(char *value);
static bool settings_update_str_sys_leds_cnt(char *value);
static bool cmnd_get_name(int argc, char *argv[], char *out, size_t out_sz);
static bool cmnd_set_mode(int argc, char *argv[], char *out, size_t out_sz);
static bool cmnd_set_color(int argc, char *argv[], char *out, size_t out_sz);
static bool cmnd_set_speed(int argc, char *argv[], char *out, size_t out_sz);
static bool cmnd_set_brightness(int argc, char *argv[], char *out, size_t out_sz);
static bool cmnd_set_power(int argc, char *argv[], char *out, size_t out_sz);
static bool cmnd_set(int argc, char *argv[], char *out, size_t out_sz);
static bool cmnd_save(int argc, char *argv[], char *out, size_t out_sz);
static bool cmnd_reset(int argc, char *argv[], char *out, size_t out_sz);

#define SETTING_ENTRY(name, setter, omitted) {name, setter, omitted},
static const setting_command_t setting_commands[] = {
    SHELL_SETTINGS(SETTING_ENTRY)
};
#undef SETTING_ENTRY

#define COMMAND_ENTRY(name, handler) {name, handler},
const shell_Command shell_local_commands[] = {
    SHELL_COMMANDS(COMMAND_ENTRY)
    {TERMINATE_CMD, NULL}
};
#undef COMMAND_ENTRY

/* Strict unsigned decimal parser; rejects trailing junk, sign and overflow.
 * Limit before multiplying, so overflow is impossible. */
static bool parse_decimal(const char *text, int max, int *out)
{
    int value = 0;
    if (!text || !*text || max < 0 || !out) return false;
    for (; *text; ++text) {
        if (*text < '0' || *text > '9') return false;
        int digit = *text - '0';
        if (digit > max || value > (max - digit) / 10) return false;
        value = value * 10 + digit;
    }
    *out = value;
    return true;
}

static bool settings_update_str_nw_enable(char *value)
{
    if (strcmp(value, "true") == 0) return settings_update_nw_enable(true);
    if (strcmp(value, "false") == 0) return settings_update_nw_enable(false);
    return false;
}

static bool settings_update_str_sys_leds_cnt(char *value)
{
    int count;
    return parse_decimal(value, WS2812_MAX_LEDS, &count) && count > 0 &&
           settings_update_leds_cnt(count);
}

static bool cmnd_set(int argc, char *argv[], char *out, size_t out_sz)
{
    if (argc != 1 && argc != 2) return false;
    for (size_t i = 0; i < sizeof(setting_commands) / sizeof(setting_commands[0]); ++i) {
        const setting_command_t *entry = &setting_commands[i];
        if (strcmp(argv[0], entry->name) != 0) continue;
        char empty[] = "";
        if (argc == 1 && !entry->allow_omitted) return false;
        const bool ok = entry->setter(argc == 2 ? argv[1] : empty);
        if (ok && (strcmp(entry->name, "sys.led_order") == 0 ||
                   strcmp(entry->name, "sys.led_cnt") == 0) &&
            !led_animator_configuration_changed() && out && out_sz)
            snprintf(out, out_sz, "animator rebuild failed; reboot to apply");
        return ok;
    }
    return false;
}

static bool cmnd_save(int argc, char *argv[], char *out, size_t out_sz)
{
    (void)out;
    (void)out_sz;
    return argc == 1 && strcmp(argv[0], "settings") == 0 && settings_save();
}

static bool cmnd_reset(int argc, char *argv[], char *out, size_t out_sz)
{
    (void)argv;
    (void)out;
    (void)out_sz;
    if (argc != 0) return false;
    /* Preserve immediate reset semantics; HTTP delivery is not guaranteed. */
    led_animator_quiesce_output();
    esp_restart();
    return true;
}

static bool cmnd_get_name(int argc, char *argv[], char *out, size_t out_sz)
{
    (void)argv;
    if (argc != 0) return false;
    if (!out) return true; /* legacy HTTP caller may discard response */
    if (out_sz < sizeof(DEVICE_NAME)) return false;
    memcpy(out, DEVICE_NAME, sizeof(DEVICE_NAME));
    return true;
}

static bool cmnd_set_mode(int argc, char *argv[], char *out, size_t out_sz)
{
    (void)out;
    (void)out_sz;
    int mode;
    int count = led_animator_mode_count();
    if (argc != 1 || count <= 0 || !parse_decimal(argv[0], count - 1, &mode) ||
        mode > SETTINGS_ANIM_MODE_MAX) return false;
    led_animator_setmode(mode);
    return true; /* accepted by shell; animator applies asynchronously */
}

static bool cmnd_set_power(int argc, char *argv[], char *out, size_t out_sz)
{
    (void)out;
    (void)out_sz;
    if (argc != 1) return false;
    const bool on = strcmp(argv[0], "ON") == 0;
    if (!on && strcmp(argv[0], "OFF") != 0) return false;
    const led_control_t control = {.fields = LED_CONTROL_POWER, .on = on};
    return led_animator_apply_control(&control, NULL, 0);
}

static bool cmnd_set_color(int argc, char *argv[], char *out, size_t out_sz)
{
    (void)out;
    (void)out_sz;
    int r, g, b;
    if (argc != 3 || !parse_decimal(argv[0], 255, &r) ||
        !parse_decimal(argv[1], 255, &g) || !parse_decimal(argv[2], 255, &b)) return false;
    led_animator_setcolor(r, g, b);
    return true;
}

static bool cmnd_set_speed(int argc, char *argv[], char *out, size_t out_sz)
{
    (void)out;
    (void)out_sz;
    int speed;
    if (argc != 1 || !parse_decimal(argv[0], 255, &speed) || speed > SETTINGS_ANIM_SPEED_MAX) return false;
    led_animator_setspeed(speed);
    return true;
}

static bool cmnd_set_brightness(int argc, char *argv[], char *out, size_t out_sz)
{
    (void)out;
    (void)out_sz;
    int brightness;
    if (argc != 1 || !parse_decimal(argv[0], 255, &brightness) ||
        brightness > SETTINGS_ANIM_BRIGHTNESS_MAX) return false;
    led_animator_setbrightness(brightness);
    return true;
}
