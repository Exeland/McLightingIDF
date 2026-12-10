/*
 * led_animator.cpp
 * Created on: Jun 28, 2022
 * Author: exeland
 */
#include <stdint.h>
#include <new>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "ws2812.h"
#include "ws2812_config.h"
#include "../user_components/settings/settings.h"
#include "FX.h"
#include "led_animator.h"
#include "animator_math.h"
#include "animator_spatial.h"
#include "memory_diagnostics.h"
#include "frame_timing.h"
#include "palettes.h"

#define ANIM_TASK_STACK 4096U
#define ANIM_SAVE_DELAY_MS 3000U
#define ANIM_SAVE_RETRY_MS 3000U
#define ANIM_RESTART_STOP_MS 4000U
#define ANIM_RESTART_LOCK_MS 4000U

static_assert(MODE_COUNT > 0, "No animation modes");

typedef enum {
    ANIM_STOPPED,
    ANIM_STARTING,
    ANIM_RUNNING,
    /* The running task must flush its state and exit so the buffers can be
     * replaced for a new LED count or colour order. */
    ANIM_RESTART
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
static bool power_off;
static animator_state_t state = ANIM_STOPPED;
/* Only requested settings and state are shared. FX and output buffers are
 * exclusively owned by the animator task after startup publication. */
static t_settings_ledanim requested;
static t_settings_ledanim animator_initial_applied;
static t_settings_ledanim published_applied;

struct identify_request_t {
    uint32_t id;
    uint32_t generation;
    uint32_t controls;
    led_identify_command_t command;
    uint16_t index;
    uint8_t brightness;
};

/* The HTTP handler owns no memory used by the task. This mailbox, the
 * completion semaphore and the published snapshot live until reboot. */
static led_identify_info_t identify_info;
static identify_request_t identify_request;
static uint32_t identify_sequence;
static uint32_t identify_generation;
static uint32_t controls_revision;
static TickType_t identify_since;
static TickType_t identify_finished_at;
static SemaphoreHandle_t identify_done;
/* Serializes restart attempts from the HTTP and shell tasks; the animator
 * task never takes it, so waiting for it cannot deadlock the animator. */
static SemaphoreHandle_t reconfigure_mutex;
static bool identify_waiter;
static bool output_suspended;
static bool output_resume_pending;
static bool output_in_flight;
static bool output_faulted;
static esp_err_t frame_result;
static uint32_t frame_sequence;


static TickType_t ms_ticks(uint32_t ms)
{
    const TickType_t ticks = pdMS_TO_TICKS(ms);
    return ticks ? ticks : 1;
}

static bool equal_anim(const t_settings_ledanim &a, const t_settings_ledanim &b)
{
    return a.mode == b.mode && a.color == b.color &&
           a.speed == b.speed && a.brght == b.brght && a.power_off == b.power_off;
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
    if (state == ANIM_RUNNING) {
        requested.*member = value;
        ++controls_revision;
    }
    taskEXIT_CRITICAL();
}

/* FX HAL: do not call from other tasks. User brightness is independent of
 * any temporary brightness changes requested by an effect. */
void hal_setBrightness(uint8_t scale)
{
    output_brightness = scale;
}

static bool begin_output(void)
{
    taskENTER_CRITICAL();
    const bool allowed = !output_suspended;
    if (allowed) output_in_flight = true;
    taskEXIT_CRITICAL();
    return allowed;
}

static void end_output(esp_err_t err)
{
    taskENTER_CRITICAL();
    output_faulted = err != ESP_OK;
    output_in_flight = false;
    taskEXIT_CRITICAL();
}

static esp_err_t transmit_frame(void)
{
    if (!begin_output()) return ESP_ERR_INVALID_STATE;
    const esp_err_t err = ws2812_update(ws2812_pixel, state == ANIM_RUNNING);
    end_output(err);
#ifdef LED_UART_FIRST_FAULT_DIAGNOSTICS
    ws2812_report_first_fault(ws2812fx.getMode());
#endif
    return err;
}

void hal_show(void)
{
    if (!leds || !ws2812_pixel || !led_count) {
        frame_timing_cancel();
        return;
    }
    frame_timing_begin();
    FRAME_TIMING_STAMP(rgb_start);
    const uint8_t brightness = power_off || user_brightness == 0 ? 0 : output_brightness;
    for (uint16_t i = 0; i < led_count; ++i) {
        ws2812_pixel[i].color[color_index[0]] = animator_scale_channel(leds[i].r, brightness);
        ws2812_pixel[i].color[color_index[1]] = animator_scale_channel(leds[i].g, brightness);
        ws2812_pixel[i].color[color_index[2]] = animator_scale_channel(leds[i].b, brightness);
    }
    frame_timing_rgb(rgb_start);
    frame_result = transmit_frame();
    frame_timing_finish(frame_result == ESP_OK);
    ++frame_sequence;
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
bool led_animator_getpower(void) { return request_snapshot().power_off == 0; }

bool led_animator_apply_control(const led_control_t *c, const uint32_t *generation,
                                uint32_t expected)
{
    if (!c || !c->fields || (c->fields & ~31u) ||
        ((c->fields & LED_CONTROL_MODE) && !valid_mode(c->mode)) ||
        ((c->fields & LED_CONTROL_SPEED) && !valid_speed(c->speed)) ||
        ((c->fields & LED_CONTROL_BRIGHTNESS) && !valid_brightness(c->brightness)) ||
        ((c->fields & LED_CONTROL_COLOR) && (c->color < 0 || c->color > 0xffffff)))
        return false;
    taskENTER_CRITICAL();
    const bool ready = state == ANIM_RUNNING && (!generation || *generation == expected);
    if (ready) {
        t_settings_ledanim next = requested;
        if (c->fields & LED_CONTROL_MODE) next.mode = c->mode;
        if (c->fields & LED_CONTROL_SPEED) next.speed = c->speed;
        if (c->fields & LED_CONTROL_BRIGHTNESS) next.brght = c->brightness;
        if (c->fields & LED_CONTROL_COLOR) next.color = c->color;
        if (c->fields & LED_CONTROL_POWER) next.power_off = !c->on;
        if (!equal_anim(next, requested)) {
            requested = next;
            ++controls_revision;
        }
    }
    taskEXIT_CRITICAL();
    return ready;
}

void led_animator_setpower(bool on)
{
    led_control_t control{};
    control.fields = LED_CONTROL_POWER;
    control.on = on;
    (void)led_animator_apply_control(&control, nullptr, 0);
}

bool led_animator_applied_control(led_control_t *control)
{
    if (!control) return false;
    taskENTER_CRITICAL();
    const bool ready = state == ANIM_RUNNING;
    const t_settings_ledanim value = published_applied;
    taskEXIT_CRITICAL();
    if (ready) *control = {31u, value.mode, value.color, value.speed, value.brght, !value.power_off};
    return ready;
}
void led_animator_getcolor(int *r, int *g, int *b)
{
    const uint32_t color = (uint32_t)request_snapshot().color;
    if (r) *r = (color >> 16) & 0xFF;
    if (g) *g = (color >> 8) & 0xFF;
    if (b) *b = color & 0xFF;
}

static void apply_anim(const t_settings_ledanim &next, const t_settings_ledanim &old,
                       bool show_static_frame)
{
    if (next.mode != old.mode) ws2812fx.setMode(0, next.mode);
    if (next.color != old.color) ws2812fx.setColor(0, next.color);
    if (next.speed != old.speed) ws2812fx.setSpeed(0, next.speed);
    power_off = next.power_off != 0;
    if (next.brght != old.brght || next.power_off != old.power_off) {
        user_brightness = (uint8_t)next.brght;
        output_brightness = user_brightness;
        ws2812fx.setBrightness(next.brght);
        /* Apply brightness to even a static frame. */
        if (show_static_frame) ws2812fx.show();
    }
}


static void animator_release_resources(void)
{
    /* The animator task has exited; no other task touches these buffers. */
    delete[] leds;
    leds = NULL;
    delete[] ws2812_pixel;
    ws2812_pixel = NULL;
    if (identify_done) {
        vSemaphoreDelete(identify_done);
        identify_done = NULL;
    }
    led_count = 0;
}

static bool animator_stop_task(void)
{
    taskENTER_CRITICAL();
    if (state == ANIM_RUNNING) {
        state = ANIM_RESTART;
        ++controls_revision;        /* invalidates in-flight identify requests */
    }
    taskEXIT_CRITICAL();
    const TickType_t start = xTaskGetTickCount();
    const TickType_t limit = ms_ticks(ANIM_RESTART_STOP_MS);
    for (;;) {
        bool stopped, waiter;
        taskENTER_CRITICAL();
        stopped = state == ANIM_STOPPED;
        waiter = identify_waiter;
        taskEXIT_CRITICAL();
        /* Waiters hold no animator memory and finish within their own two
         * second timeout, but the completion semaphore must outlive them. */
        if (stopped && !waiter) return true;
        if ((TickType_t)(xTaskGetTickCount() - start) >= limit) return false;
        vTaskDelay(1);
    }
}

static bool animator_restart(void)
{
    if (!reconfigure_mutex ||
        xSemaphoreTake(reconfigure_mutex, ms_ticks(ANIM_RESTART_LOCK_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Animator restart lock unavailable");
        return false;
    }
    const bool stopped = animator_stop_task();
    if (stopped) animator_release_resources();
    const bool ok = stopped && led_animator_init_checked();
    xSemaphoreGive(reconfigure_mutex);
    return ok;
}

bool led_animator_configuration_changed(void)
{
    /* Any committed LED count/colour order change invalidates an editor's
     * identify session even when the animator need not be rebuilt. */
    taskENTER_CRITICAL();
    ++controls_revision;
    taskEXIT_CRITICAL();

    t_settings sett;
    uint8_t next_index[3];
    if (!settings_snapshot(&sett) ||
        !animator_color_order(settings_leds_order_val_get(sett.leds.order), next_index))
        return false;
    if (sett.leds.cnt <= 0 || sett.leds.cnt > WS2812_MAX_LEDS) return false;
    const bool rebuilt = (uint16_t)sett.leds.cnt != led_count ||
                         next_index[0] != color_index[0] ||
                         next_index[1] != color_index[1] ||
                         next_index[2] != color_index[2];
    if (!rebuilt) return true;
    return animator_restart();
}

void led_animator_suspend_output(bool suspend)
{
    taskENTER_CRITICAL();
    if (output_suspended != suspend) {
        output_suspended = suspend;
        output_resume_pending = !suspend;
        ++controls_revision;
    }
    taskEXIT_CRITICAL();
}

void led_animator_quiesce_output(void)
{
    led_animator_suspend_output(true);
    for (;;) {
        taskENTER_CRITICAL();
        const bool busy = output_in_flight;
        taskEXIT_CRITICAL();
        if (!busy) return;
        vTaskDelay(1);
    }
}

bool led_animator_identify_info(led_identify_info_t *info)
{
    if (!info) return false;
    taskENTER_CRITICAL();
    const bool ready = state == ANIM_RUNNING;
    if (ready) {
        *info = identify_info;
        const TickType_t elapsed = xTaskGetTickCount() - identify_since;
        const TickType_t limit = ms_ticks(LED_IDENTIFY_TIMEOUT_MS);
        if (info->mode != LED_IDENTIFY_NORMAL && elapsed < limit)
            info->remaining_ms = (limit - elapsed) * portTICK_PERIOD_MS;
    }
    taskEXIT_CRITICAL();
    return ready;
}

led_identify_result_t led_animator_identify(led_identify_command_t command,
                                            uint16_t index, uint8_t brightness,
                                            uint32_t *id)
{
    if (!id) return LED_IDENTIFY_INVALID_ARGUMENT;
    *id = 0;
    taskENTER_CRITICAL();
    if (state != ANIM_RUNNING || output_suspended || output_resume_pending || output_faulted ||
        identify_info.pending_id || identify_waiter) {
        taskEXIT_CRITICAL();
        return LED_IDENTIFY_BUSY;
    }
    if (++identify_sequence == 0) ++identify_sequence;
    *id = identify_sequence;
    identify_request = {*id, identify_generation, controls_revision, command, index, brightness};
    identify_info.pending_id = *id;
    identify_waiter = true;
    const TickType_t start = xTaskGetTickCount();
    taskEXIT_CRITICAL();

    const TickType_t limit = ms_ticks(LED_IDENTIFY_WAIT_MS);
    for (;;) {
        taskENTER_CRITICAL();
        const TickType_t elapsed = xTaskGetTickCount() - start;
        if (identify_info.last_id == *id || elapsed >= limit) {
            const led_identify_result_t result = identify_info.last_id == *id &&
                (TickType_t)(identify_finished_at - start) < limit
                ? identify_info.last_result : LED_IDENTIFY_PENDING;
            identify_waiter = false;
            taskEXIT_CRITICAL();
            return result;
        }
        taskEXIT_CRITICAL();
        xSemaphoreTake(identify_done, limit - elapsed);
    }
}

static void leave_identify_locked(bool valid)
{
    identify_info.mode = LED_IDENTIFY_NORMAL;
    identify_info.index = -1;
    identify_info.brightness = 0;
    identify_info.output_valid = valid;
    ++identify_generation;
}

static void leave_identify(void)
{
    taskENTER_CRITICAL();
    leave_identify_locked(false);
    taskEXIT_CRITICAL();
}

static bool suspended(void)
{
    taskENTER_CRITICAL();
    const bool value = output_suspended;
    taskEXIT_CRITICAL();
    return value;
}

static void confirm_normal_frame(bool ok)
{
    taskENTER_CRITICAL();
    identify_info.output_valid = ok;
    taskEXIT_CRITICAL();
}

static esp_err_t identify_frame(int index, uint8_t brightness);

static bool restore_normal_frame(bool *snapshot_failed = nullptr)
{
    if (suspended()) return false;
    const uint32_t previous = frame_sequence;
    if (!user_brightness) {
        hal_show();
    } else {
        /* trigger bypasses the effect interval; service still enforces the
         * existing minimum inter-frame interval. */
        ws2812fx.trigger();
        const TickType_t started = xTaskGetTickCount();
        do {
            if (suspended()) return false;
            if (!ws2812fx.service()) {
                if (snapshot_failed) *snapshot_failed = true;
                identify_frame(-1, 0);
                return false;
            }
            if (frame_sequence != previous) break;
            vTaskDelay(1);
        } while ((TickType_t)(xTaskGetTickCount() - started) < ms_ticks(100));
    }
    return frame_sequence != previous && frame_result == ESP_OK;
}

static bool recover_normal_frame(void)
{
    if (!begin_output()) return false;
    const esp_err_t err = ws2812_init(led_count);
    end_output(err);
    return err == ESP_OK && restore_normal_frame();
}

static uint8_t identify_brightness(uint8_t requested_brightness)
{
    const uint32_t limit = ws2812fx.ablMilliampsMax;
    const uint32_t led_ma = ws2812fx.milliampsPerLed;
    if (!limit || !led_ma) return requested_brightness;
    /* Same current model as FX::show for one full-scale white LED. */
    const uint32_t idle = WS2812FX_CONTROLLER_MA + (uint32_t)led_count;
    const uint32_t available = limit > idle ? limit - idle : 0;
    const uint32_t units_per_ma = 195075U / (led_ma == 255 ? 12U : led_ma);
    const uint32_t allowed = available * units_per_ma / (3U * 255U);
    return allowed < requested_brightness ? (uint8_t)allowed : requested_brightness;
}

static esp_err_t identify_frame(int index, uint8_t brightness)
{
    for (uint16_t i = 0; i < led_count; ++i) {
        const uint8_t channel = i == index ? brightness : 0;
        leds[i] = CRGB(channel, channel, channel);
        ws2812_pixel[i].color[0] = channel;
        ws2812_pixel[i].color[1] = channel;
        ws2812_pixel[i].color[2] = channel;
    }
    return transmit_frame();
}

static bool still_current(const identify_request_t &request)
{
    taskENTER_CRITICAL();
    const bool mode_command = request.command == LED_IDENTIFY_SELECT ||
                              request.command == LED_IDENTIFY_BLACKOUT;
    const bool current = !output_suspended && request.controls == controls_revision &&
                          (!mode_command || request.generation == identify_generation);
    taskEXIT_CRITICAL();
    return current;
}

static bool identify_expired(void)
{
    return identify_info.mode != LED_IDENTIFY_NORMAL &&
           (TickType_t)(xTaskGetTickCount() - identify_since) >= ms_ticks(LED_IDENTIFY_TIMEOUT_MS);
}

static void complete_identify_locked(uint32_t id, led_identify_result_t result)
{
    identify_info.pending_id = 0;
    identify_info.last_id = id;
    identify_info.last_result = result;
    identify_finished_at = xTaskGetTickCount();
}

static void complete_identify(uint32_t id, led_identify_result_t result)
{
    taskENTER_CRITICAL();
    const bool pending = identify_info.pending_id == id;
    if (pending) complete_identify_locked(id, result);
    taskEXIT_CRITICAL();
    if (pending) xSemaphoreGive(identify_done);
}

static led_identify_result_t execute_identify(const identify_request_t &request, bool &restore)
{
    if (!still_current(request)) return LED_IDENTIFY_CANCELLED;
    const bool active = identify_info.mode != LED_IDENTIFY_NORMAL;
    if (active && identify_expired()) {
        leave_identify();
        restore = true;
        return LED_IDENTIFY_CANCELLED;
    }
    if (request.command == LED_IDENTIFY_STOP) {
        if (!active) return LED_IDENTIFY_OK;
        /* Keep the last confirmed state visible while the normal frame is pending. */
        bool snapshot_failed = false;
        const bool ok = restore_normal_frame(&snapshot_failed);
        const bool current = still_current(request);
        const bool valid = current && (ok || (!snapshot_failed && recover_normal_frame()));
        const led_identify_result_t result = !current ? LED_IDENTIFY_CANCELLED :
                                             ok ? LED_IDENTIFY_OK : LED_IDENTIFY_FAILED;
        if (!current) restore = true;
        taskENTER_CRITICAL();
        leave_identify_locked(valid);
        complete_identify_locked(request.id, result);
        taskEXIT_CRITICAL();
        xSemaphoreGive(identify_done);
        return result;
    }
    if (request.command != LED_IDENTIFY_START && request.command != LED_IDENTIFY_SELECT &&
        request.command != LED_IDENTIFY_BLACKOUT) return LED_IDENTIFY_INVALID_ARGUMENT;
    if ((request.command == LED_IDENTIFY_START) == active) return LED_IDENTIFY_INVALID_STATE;
    const bool selected = request.command == LED_IDENTIFY_SELECT;
    if (selected && (request.index >= led_count || !request.brightness))
        return LED_IDENTIFY_INVALID_ARGUMENT;

    const int index = selected ? request.index : -1;
    const uint8_t brightness = selected ? identify_brightness(request.brightness) : 0;
    if (!still_current(request)) return LED_IDENTIFY_CANCELLED;
    if (identify_expired()) {
        leave_identify();
        restore = true;
        return LED_IDENTIFY_CANCELLED;
    }
    if (identify_frame(index, brightness) != ESP_OK) {
        leave_identify();
        if (suspended()) {
            restore = true;
            return LED_IDENTIFY_CANCELLED;
        }
        confirm_normal_frame(recover_normal_frame());
        return LED_IDENTIFY_FAILED;
    }
    taskENTER_CRITICAL();
    const bool current = !output_suspended && controls_revision == request.controls;
    if (current) {
        if (request.command == LED_IDENTIFY_START) ++identify_generation;
        identify_info.mode = selected ? LED_IDENTIFY_SELECTED : LED_IDENTIFY_DARK;
        identify_info.index = index;
        identify_info.brightness = brightness;
        identify_since = xTaskGetTickCount();
        identify_info.output_valid = true;
        complete_identify_locked(request.id, LED_IDENTIFY_OK);
    }
    taskEXIT_CRITICAL();
    if (!current) {
        leave_identify();
        restore = true;
        return LED_IDENTIFY_CANCELLED;
    }
    xSemaphoreGive(identify_done);
    return LED_IDENTIFY_OK;
}

static void led_anim_task(void *arg)
{
    (void)arg;
    /* Task can be scheduled before init has published FX/buffers. A fresh task
     * can never observe ANIM_RESTART (a restart requires a published RUNNING
     * animator), but accepting it makes a re-entered task model exit through
     * the flush path instead of spinning past its own stop request. */
    for (;;) {
        bool ready;
        taskENTER_CRITICAL();
        ready = state == ANIM_RUNNING || state == ANIM_RESTART;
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

    uint32_t handled_controls = 0;
    bool restore = false;
#ifdef MEMORY_RESOURCE_DIAGNOSTICS
    TickType_t last_sample = xTaskGetTickCount();
    memory_sample("animator-start");
#endif
    for (;;) {
        frame_timing_report(led_count, applied.mode);
#ifdef MEMORY_RESOURCE_DIAGNOSTICS
        const TickType_t sample_tick = xTaskGetTickCount();
        if ((TickType_t)(sample_tick - last_sample) >= pdMS_TO_TICKS(1000)) {
            last_sample = sample_tick;
            memory_sample("animator");
        }
#endif
        taskENTER_CRITICAL();
        const animator_state_t current = state;
        const t_settings_ledanim next = requested;
        const uint32_t controls = controls_revision;
        const bool blocked = output_suspended;
        const bool resuming = output_resume_pending;
        const identify_request_t command = identify_info.pending_id ? identify_request : identify_request_t{};
        taskEXIT_CRITICAL();
        if (current == ANIM_RESTART) break;

        if (controls != handled_controls) {
            handled_controls = controls;
            if (identify_info.mode != LED_IDENTIFY_NORMAL) {
                leave_identify();
                restore = true;
            }
        }
        if (blocked) {
            if (command.id) complete_identify(command.id, LED_IDENTIFY_CANCELLED);
            vTaskDelay(1);
            continue;
        }
        if (!equal_anim(next, applied)) {
            apply_anim(next, applied, !restore);
            applied = next;
            taskENTER_CRITICAL();
            published_applied = applied;
            taskEXIT_CRITICAL();
            last_change = xTaskGetTickCount();
            dirty = true;
            retry = false;
        }
        if (identify_expired()) {
            leave_identify();
            restore = true;
        }
        if (restore || resuming) {
            confirm_normal_frame(restore_normal_frame());
            restore = suspended();
            if (resuming) {
                taskENTER_CRITICAL();
                if (!output_suspended && controls_revision == controls) output_resume_pending = false;
                taskEXIT_CRITICAL();
            }
        }
        if (command.id) {
            complete_identify(command.id, execute_identify(command, restore));
            // Give HTTP a chance to observe the result before ordinary work.
            vTaskDelay(1);
            continue;
        }
        if (identify_info.mode != LED_IDENTIFY_NORMAL || suspended()) {
            vTaskDelay(1);
            continue;
        }
        const uint32_t previous = frame_sequence;
        ws2812fx.service();
        if (frame_sequence != previous) confirm_normal_frame(frame_result == ESP_OK);
        TickType_t now;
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

    /* Reconfiguration: persist the latest applied animation state, cancel any
     * pending identify request and exit so the caller can replace the buffers
     * for the new LED count or colour order. */
    if (!suspended()) {
        taskENTER_CRITICAL();
        const t_settings_ledanim pending = requested;
        taskEXIT_CRITICAL();
        if (!equal_anim(pending, applied)) {
            apply_anim(pending, applied, false);
            applied = pending;
            dirty = true;
        }
    }
    if (dirty && equal_anim(applied, request_snapshot())) {
        if (!(settings_update_ledsanim(&applied) && settings_save()))
            ESP_LOGE(TAG, "Animation settings save failed on restart");
    }
    bool completed = false;
    taskENTER_CRITICAL();
    if (identify_info.pending_id) {
        complete_identify_locked(identify_info.pending_id, LED_IDENTIFY_CANCELLED);
        completed = true;
    }
    leave_identify_locked(false);
    state = ANIM_STOPPED;
    taskEXIT_CRITICAL();
    if (completed) xSemaphoreGive(identify_done);
    ESP_LOGI(TAG, "Animator stopped for reconfiguration");
    vTaskDelete(NULL);
}


bool led_animator_init_checked(void)
{
    if (!reconfigure_mutex) reconfigure_mutex = xSemaphoreCreateMutex();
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
        sett.leds.cnt > WS2812_MAX_LEDS || !valid_anim(sett.leds_anim) ||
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
    identify_done = xSemaphoreCreateBinary();
    const esp_err_t driver_status = leds && ws2812_pixel && identify_done
        ? ws2812_init(led_count) : ESP_ERR_NO_MEM;
    if (driver_status != ESP_OK ||
        xTaskCreate(led_anim_task, "led_anim_task", ANIM_TASK_STACK, NULL,
                    tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        if (identify_done) vSemaphoreDelete(identify_done);
        identify_done = NULL;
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
    power_off = sett.leds_anim.power_off != 0;
    output_brightness = user_brightness;
    ws2812fx.init(led_count, leds, false);
    ws2812fx.setSpatialSource(animator_spatial_frame);
    ws2812fx.setBrightness(sett.leds_anim.brght);
    ws2812fx.setMode(0, sett.leds_anim.mode);
    ws2812fx.setColor(0, sett.leds_anim.color);
    ws2812fx.setSpeed(0, sett.leds_anim.speed);
    ws2812fx.show();

    taskENTER_CRITICAL();
    requested = sett.leds_anim;
    animator_initial_applied = sett.leds_anim;
    published_applied = sett.leds_anim;
    /* Reset whatever a previous animator run left in the mailbox: a rebuild
     * must start as clean as the boot-time zero initialization. output_suspended,
     * controls_revision and the identify counters stay monotonic on purpose. */
    identify_info = {};
    identify_request = {};
    identify_waiter = false;
    identify_since = 0;
    identify_finished_at = 0;
    frame_result = ESP_OK;
    frame_sequence = 0;
    output_in_flight = false;
    output_resume_pending = false;
    output_faulted = false;
    identify_info.device_count = led_count;
    identify_info.index = -1;
    identify_info.output_valid = frame_result == ESP_OK;
    state = ANIM_RUNNING;
    taskEXIT_CRITICAL();
    return true;
}

void led_animator_init(void)
{
    (void)led_animator_init_checked();
}
