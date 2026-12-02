/*
 * led_animator.cpp
 * Created on: Jun 28, 2022
 * Author: exeland
 */
#include <stdint.h>
#include <new>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "ws2812.h"
#include "ws2812_config.h"
#include "../user_components/settings/settings.h"
#include "FX.h"
#include "led_animator.h"
#include "animator_math.h"
#include "palettes.h"

#define ANIM_TASK_STACK 4096U
#define ANIM_SAVE_DELAY_MS 3000U
#define ANIM_SAVE_RETRY_MS 3000U

static_assert(SETTINGS_LED_COUNT_MAX > 0 && SETTINGS_LED_COUNT_MAX <= WS2812_MAX_LEDS,
              "Invalid LED count limit");
static_assert(MODE_COUNT > 0, "No animation modes");

typedef enum {
    ANIM_STOPPED,
    ANIM_STARTING,
    ANIM_RUNNING
} animator_state_t;

static void led_anim_task(void *arg);
void hal_setBrightness(uint8_t scale);
void hal_show(void);

static const char TAG[] = "LED Animator";
CRGBPalette16 currentPalette;
static WS2812FX ws2812fx;
static CRGB *leds;
static ws2812_pixel_t *ws2812_pixel;
static uint16_t led_count;
static uint8_t color_index[3];
static uint8_t output_brightness;
static uint8_t user_brightness;
static animator_state_t state = ANIM_STOPPED;
/* Only requested settings and state are shared. FX and output buffers are
 * exclusively owned by the animator task after startup publication. */
static t_settings_ledanim requested;
static t_settings_ledanim animator_initial_applied;

static TickType_t ms_ticks(uint32_t ms)
{
    const TickType_t ticks = pdMS_TO_TICKS(ms);
    return ticks ? ticks : 1;
}

static bool equal_anim(const t_settings_ledanim &a, const t_settings_ledanim &b)
{
    return a.mode == b.mode && a.color == b.color &&
           a.speed == b.speed && a.brght == b.brght;
}

static bool valid_mode(int value)
{
    return value >= 0 && value <= SETTINGS_ANIM_MODE_MAX;
}

static bool valid_speed(int value)
{
    return value >= 0 && value <= 255 && value <= SETTINGS_ANIM_SPEED_MAX;
}

static bool valid_brightness(int value)
{
    return value >= 0 && value <= 255 && value <= SETTINGS_ANIM_BRIGHTNESS_MAX;
}

static bool valid_anim(const t_settings_ledanim &value)
{
    return valid_mode(value.mode) && valid_speed(value.speed) &&
           valid_brightness(value.brght) && value.color >= 0 && value.color <= 0xFFFFFF;
}

static t_settings_ledanim request_snapshot(void)
{
    t_settings_ledanim value;
    taskENTER_CRITICAL();
    value = requested;
    taskEXIT_CRITICAL();
    return value;
}

static void request_value(int t_settings_ledanim::*member, int value)
{
    taskENTER_CRITICAL();
    if (state == ANIM_RUNNING) requested.*member = value;
    taskEXIT_CRITICAL();
}

/* FX HAL: do not call from other tasks. User brightness is independent of
 * any temporary brightness changes requested by an effect. */
void hal_setBrightness(uint8_t scale)
{
    output_brightness = scale;
}

void hal_show(void)
{
    if (!leds || !ws2812_pixel || !led_count) return;
    const uint8_t brightness = user_brightness == 0 ? 0 : output_brightness;
    for (uint16_t i = 0; i < led_count; ++i) {
        ws2812_pixel[i].color[color_index[0]] = animator_scale_channel(leds[i].r, brightness);
        ws2812_pixel[i].color[color_index[1]] = animator_scale_channel(leds[i].g, brightness);
        ws2812_pixel[i].color[color_index[2]] = animator_scale_channel(leds[i].b, brightness);
    }
    ws2812_update(ws2812_pixel);
}

const char *led_animator_get_JSON_modes_names(void) { return ws2812fx_get_modes_json(true, nullptr); }
int led_animator_mode_count(void) { return MODE_COUNT; }

void led_animator_setmode(int mode)
{
    if (valid_mode(mode)) request_value(&t_settings_ledanim::mode, mode);
}
void led_animator_setcolor(int r, int g, int b)
{
    if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255) return;
    request_value(&t_settings_ledanim::color, (r << 16) | (g << 8) | b);
}
void led_animator_setbrightness(int br)
{
    if (valid_brightness(br)) request_value(&t_settings_ledanim::brght, br);
}
void led_animator_setspeed(int sp)
{
    if (valid_speed(sp)) request_value(&t_settings_ledanim::speed, sp);
}
int led_animator_getmode(void) { return request_snapshot().mode; }
int led_animator_getbrightness(void) { return request_snapshot().brght; }
int led_animator_getspeed(void) { return request_snapshot().speed; }
void led_animator_getcolor(int *r, int *g, int *b)
{
    const uint32_t color = (uint32_t)request_snapshot().color;
    if (r) *r = (color >> 16) & 0xFF;
    if (g) *g = (color >> 8) & 0xFF;
    if (b) *b = color & 0xFF;
}

static void apply_anim(const t_settings_ledanim &next, const t_settings_ledanim &old)
{
    if (next.mode != old.mode) ws2812fx.setMode(0, next.mode);
    if (next.color != old.color) ws2812fx.setColor(0, next.color);
    if (next.speed != old.speed) ws2812fx.setSpeed(0, next.speed);
    if (next.brght != old.brght) {
        user_brightness = (uint8_t)next.brght;
        output_brightness = user_brightness;
        ws2812fx.setBrightness(next.brght);
        /* Apply brightness to even a static frame. */
        ws2812fx.show();
    }
}

static void led_anim_task(void *arg)
{
    (void)arg;
    /* Task can be scheduled before init has published FX/buffers. */
    for (;;) {
        bool ready;
        taskENTER_CRITICAL();
        ready = state == ANIM_RUNNING;
        taskEXIT_CRITICAL();
        if (ready) break;
        vTaskDelay(1);
    }
    /* Applied state comes from startup, not requested: a setter may already
     * have arrived between publication and the first task iteration. */
    t_settings_ledanim applied = animator_initial_applied;
    bool dirty = false;
    TickType_t last_change = xTaskGetTickCount();
    TickType_t last_attempt = last_change;
    bool retry = false;

    for (;;) {
        const t_settings_ledanim next = request_snapshot();
        TickType_t now = xTaskGetTickCount();
        if (!equal_anim(next, applied)) {
            apply_anim(next, applied);
            applied = next;
            last_change = xTaskGetTickCount();
            dirty = true;
            retry = false;
        }
        ws2812fx.service();
        now = xTaskGetTickCount();
        if (dirty && (TickType_t)(now - last_change) >= ms_ticks(ANIM_SAVE_DELAY_MS) &&
            (!retry || (TickType_t)(now - last_attempt) >= ms_ticks(ANIM_SAVE_RETRY_MS))) {
            /* Avoid saving a stale pending state if a setter ran during service. */
            if (equal_anim(applied, request_snapshot())) {
                const bool ok = settings_update_ledsanim(&applied) && settings_save();
                last_attempt = xTaskGetTickCount();
                retry = !ok;
                if (ok) dirty = false;
                else ESP_LOGE(TAG, "Animation settings save failed; will retry");
            }
        }
        /* Always yield even when service() has no frame to render. */
        vTaskDelay(1);
    }
}


bool led_animator_init_checked(void)
{
    taskENTER_CRITICAL();
    if (state != ANIM_STOPPED) {
        const bool ready = state == ANIM_RUNNING;
        taskEXIT_CRITICAL();
        return ready;
    }
    state = ANIM_STARTING;
    taskEXIT_CRITICAL();

    t_settings sett;
    if (!settings_snapshot(&sett) || sett.leds.cnt <= 0 ||
        sett.leds.cnt > SETTINGS_LED_COUNT_MAX || !valid_anim(sett.leds_anim) ||
        !animator_color_order(settings_leds_order_val_get(sett.leds.order), color_index)) {
        ESP_LOGE(TAG, "Invalid animation settings");
        taskENTER_CRITICAL();
        state = ANIM_STOPPED;
        taskEXIT_CRITICAL();
        return false;
    }

    led_count = (uint16_t)sett.leds.cnt;
    leds = new (std::nothrow) CRGB[led_count];
    ws2812_pixel = new (std::nothrow) ws2812_pixel_t[led_count];
    const esp_err_t driver_status = leds && ws2812_pixel ? ws2812_init(led_count) : ESP_ERR_NO_MEM;
    if (driver_status != ESP_OK ||
        xTaskCreate(led_anim_task, "led_anim_task", ANIM_TASK_STACK, NULL,
                    tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        delete[] leds;
        delete[] ws2812_pixel;
        leds = NULL;
        ws2812_pixel = NULL;
        led_count = 0;
        taskENTER_CRITICAL();
        state = ANIM_STOPPED;
        taskEXIT_CRITICAL();
        if (driver_status != ESP_OK)
            ESP_LOGE(TAG, "WS2812 startup failed: %s", esp_err_to_name(driver_status));
        else
            ESP_LOGE(TAG, "Animator task creation failed");
        return false;
    }
    for (uint16_t i = 0; i < led_count; ++i) leds[i] = CRGB::Black;
    user_brightness = (uint8_t)sett.leds_anim.brght;
    output_brightness = user_brightness;
    ws2812fx.init(led_count, leds, false);
    ws2812fx.setBrightness(sett.leds_anim.brght);
    ws2812fx.setMode(0, sett.leds_anim.mode);
    ws2812fx.setColor(0, sett.leds_anim.color);
    ws2812fx.setSpeed(0, sett.leds_anim.speed);
    ws2812fx.show();

    taskENTER_CRITICAL();
    requested = sett.leds_anim;
    animator_initial_applied = sett.leds_anim;
    state = ANIM_RUNNING;
    taskEXIT_CRITICAL();
    return true;
}

void led_animator_init(void)
{
    (void)led_animator_init_checked();
}
