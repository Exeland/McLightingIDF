#include <cassert>
#include <cstdio>

#include "../../main/led_animator.cpp"

const CRGB CRGB::Black(0, 0, 0);
static TickType_t ticks;
static int critical_depth, semaphore_value, frames, saves, driver_inits;
static bool transmitting, fail_transfer, fail_driver_init, triggered, yield_owner;
static void (*on_idle)();
static ws2812_pixel_t received[WS2812_MAX_LEDS];
static void (*on_wait)();
static void (*on_frame)();
static t_settings config;
static bool expected_pending;
static bool hold_owner;
static led_map_t stored_map;
static bool stored_auto, spatial_mode, swap_map, fail_snapshot;
static int spatial_reads;
static SpatialSource spatial_source;
static unsigned rendered_phase;
struct yielded {};

extern "C" void taskENTER_CRITICAL(void) { ++critical_depth; }
extern "C" void taskEXIT_CRITICAL(void) { assert(critical_depth-- > 0); }
extern "C" TickType_t xTaskGetTickCount(void) { return ticks; }
extern "C" void vTaskDelay(TickType_t delay)
{
    ticks += delay;
    if (yield_owner) throw yielded{};
    /* Caller-side waits (animator restart polling) drive the task fixture. */
    if (on_idle) on_idle();
}
extern "C" void vTaskDelete(void *) {}
extern "C" int xTaskCreate(void (*)(void *), const char *, unsigned, void *, unsigned, void *)
{
    return pdPASS;
}
extern "C" SemaphoreHandle_t xSemaphoreCreateBinary(void) { return &semaphore_value; }
static int mutex_value;
extern "C" SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &mutex_value; }
extern "C" int xSemaphoreGive(SemaphoreHandle_t sem) { *sem = 1; return pdPASS; }
extern "C" int xSemaphoreTake(SemaphoreHandle_t sem, TickType_t delay)
{
    assert(critical_depth == 0);
    if (!*sem && on_wait) on_wait();
    if (*sem) {
        *sem = 0;
        return pdPASS;
    }
    ticks += delay;
    return 0;
}
extern "C" void vSemaphoreDelete(SemaphoreHandle_t) {}

extern "C" esp_err_t ws2812_init(uint16_t count)
{
    assert(count > 0 && !transmitting && critical_depth == 0);
    ++driver_inits;
    return fail_driver_init ? ESP_FAIL : ESP_OK;
}
extern "C" esp_err_t ws2812_update(const ws2812_pixel_t *pixels, bool allow_recovery)
{
    assert(allow_recovery == (state == ANIM_RUNNING));
    assert(output_in_flight && !transmitting && critical_depth == 0);
    transmitting = true;
    if (on_frame) on_frame();
    for (uint16_t i = 0; i < led_count; ++i) received[i] = pixels[i];
    ++frames;
    transmitting = false;
    const bool fail = fail_transfer;
    fail_transfer = false;
    return fail ? ESP_ERR_TIMEOUT : ESP_OK;
}

bool settings_snapshot(t_settings *out) { *out = config; return true; }
char *settings_leds_order_val_get(int) { static char order[] = "GRB"; return order; }
bool settings_update_ledsanim(t_settings_ledanim *anim)
{
    if (!anim) return false;
    config.leds_anim = *anim;
    return true;
}
bool settings_save(void) { ++saves; return true; }
const char *ws2812fx_get_modes_json(bool, size_t *) { return ""; }
extern "C" esp_err_t led_map_render_snapshot(uint16_t count, led_map_t *out, bool *automatic)
{
    assert(!critical_depth && !transmitting);
    ++spatial_reads;
    if (fail_snapshot) return ESP_FAIL;
    if (stored_map.count != count || !stored_map.valid[0]) return ESP_ERR_NOT_FOUND;
    *out = stored_map;
    *automatic = stored_auto;
    return ESP_OK;
}

static CRGB spatial_color(const SpatialFrame &frame, uint8_t x, uint8_t y, const void *)
{
    assert(!critical_depth && !transmitting);
    spatial_source = frame.source;
    if (swap_map) {
        swap_map = false;
        stored_map.position[0] = stored_map.position[1] = {128, 0};
        stored_map.width = 129;
        stored_auto = false;
    }
    return CRGB(static_cast<uint8_t>(SpatialFrame::normalize(x, frame.width) >> 8), y, 100);
}

void WS2812FX::trigger() { triggered = true; }
void WS2812FX::show()
{
    hal_setBrightness(user_brightness);
    hal_show();
}
bool WS2812FX::service()
{
    if (!triggered) return true;
    triggered = false;
    if (spatial_mode) {
        const int before = spatial_reads;
        spatial.beginFrame();
        assert(spatial.render(leds, led_count, spatial_color, nullptr) == !fail_snapshot);
        assert(spatial.render(leds, led_count, spatial_color, nullptr) == !fail_snapshot);
        assert(spatial_reads == before + 1);
        spatial.endFrame();
        if (fail_snapshot) return false;
        ++rendered_phase;
    } else {
        for (uint16_t i = 0; i < led_count; ++i) leds[i] = CRGB(32, 16, 8);
    }
    show();
    return true;
}

static void run_owner_once();

static void check_spatial_output()
{
    assert(spatial_reads == 0);
    for (uint16_t count = 1; count <= WS2812_MAX_LEDS; ++count) {
        SpatialFrame frame{};
        assert(animator_spatial_frame(count, frame) && frame.source == SpatialSource::Virtual);
        for (uint16_t i = 0; i < count; ++i) {
            uint8_t x, y;
            const auto row = i / frame.width;
            const auto col = i % frame.width;
            assert(frame.position(i, x, y) && y == row && x == (row % 2 ? frame.width - 1 - col : col));
            assert(x < frame.width && y < frame.height);
        }
        uint8_t x = 7, y = 9;
        assert(!frame.position(count, x, y) && x == 7 && y == 9);
    }
    assert(SpatialFrame::normalize(0, 1) == 0 && SpatialFrame::normalize(255, 256) == 65535);
    stored_map.count = led_count;
    stored_map.width = 256;
    stored_map.height = 1;
    stored_map.position[0] = stored_map.position[1] = {127,0};
    stored_map.valid[0] = 3;
    stored_auto = spatial_mode = swap_map = true;
    const int before = spatial_reads;
    ws2812fx.trigger(); run_owner_once();
    assert(spatial_source == SpatialSource::Auto && spatial_reads == before + 1);
    assert(leds[0].r == 127 && leds[1].r == 127 && leds[2].b == 0);
    ws2812fx.trigger(); run_owner_once();
    assert(spatial_source == SpatialSource::User && spatial_reads == before + 2);
    assert(leds[0].r == 255 && leds[1].r == 255 && received[0].color[1] == received[1].color[1]);
    fail_snapshot = true;
    stored_map.position[0].x = 0;
    ws2812fx.trigger(); run_owner_once();
    assert(leds[0].r == 255 && spatial_reads == before + 3);
    fail_snapshot = false;
    stored_map.valid[0] = 0;
    ws2812fx.trigger(); run_owner_once();
    assert(spatial_source == SpatialSource::Virtual && spatial_reads == before + 4);
    const auto normal = published_applied;
    led_animator_setpower(false);
    ws2812fx.trigger(); run_owner_once();
    assert(received[0].color[0] == 0 && received[0].color[1] == 0 && received[0].color[2] == 0);
    animator_initial_applied = published_applied;
    led_animator_setpower(!normal.power_off);
    run_owner_once();
    animator_initial_applied = published_applied;
    spatial_mode = false;
}

static led_identify_info_t snapshot()
{
    led_identify_info_t current;
    assert(led_animator_identify_info(&current));
    return current;
}

static void run_owner_once()
{
    assert(!yield_owner);
    yield_owner = true;
    try {
        led_anim_task(nullptr);
    } catch (const yielded &) {
        yield_owner = false;
    }
}

static void run_pending()
{
    const auto pending = snapshot();
    assert(pending.pending_id);
    uint32_t rejected = 99;
    assert(led_animator_identify(LED_IDENTIFY_STOP, 0, 0, &rejected) == LED_IDENTIFY_BUSY);
    assert(rejected == 0 && snapshot().pending_id == pending.pending_id);
    bool restore = false;
    if (hold_owner) {
        run_owner_once();
    } else {
        const auto request = identify_request;
        const auto result = execute_identify(request, restore);
        complete_identify(request.id, result);
        if (restore && !suspended()) confirm_normal_frame(restore_normal_frame());
    }
}

static uint32_t run(led_identify_command_t cmd, led_identify_result_t result,
                    uint16_t index = 0, uint8_t brightness = 0)
{
    uint32_t id = 0;
    on_wait = run_pending;
    const auto actual = led_animator_identify(cmd, index, brightness, &id);
    if (actual != result)
        std::fprintf(stderr, "command=%d id=%lu result=%d expected=%d mode=%d tick=%lu\n",
                     (int)cmd, (unsigned long)id, (int)actual, (int)result,
                     (int)snapshot().mode, (unsigned long)ticks);
    assert(actual == result);
    on_wait = nullptr;
    const auto info = snapshot();
    assert(id && info.pending_id == 0 && info.last_id == id && info.last_result == result);
    return id;
}

static uint32_t wait_without_owner(led_identify_command_t cmd, uint16_t index = 0)
{
    uint32_t id;
    const TickType_t started = ticks;
    assert(led_animator_identify(cmd, index, 64, &id) == LED_IDENTIFY_PENDING);
    assert(ticks - started == pdMS_TO_TICKS(LED_IDENTIFY_WAIT_MS));
    assert(id && snapshot().pending_id == id);
    return id;
}

static void white_frame(int index, uint8_t level)
{
    for (uint16_t i = 0; i < led_count; ++i) {
        for (unsigned c = 0; c < 3; ++c) {
            assert(received[i].color[c] == (i == index ? level : 0));
        }
    }
}

static void previous_state_during_send()
{
    const auto running = snapshot();
    assert(running.pending_id && running.mode == LED_IDENTIFY_DARK);
    expected_pending = true;
}

int main()
{
    config.leds.cnt = WS2812_MAX_LEDS;
    config.leds_anim.brght = 20;
    assert(led_animator_init_checked());
    assert(snapshot().device_count == WS2812_MAX_LEDS && snapshot().output_valid);
    assert(snapshot().mode == LED_IDENTIFY_NORMAL && snapshot().last_result == LED_IDENTIFY_NONE);
    for (int id = 113; id <= 128; ++id) {
        led_animator_setmode(id);
        assert(led_animator_getmode() == id);
    }
    led_animator_setmode(129);
    assert(led_animator_getmode() == 128);
    led_animator_setmode(0);
    check_spatial_output();
    led_control_t control{};
    control.fields = LED_CONTROL_POWER | LED_CONTROL_BRIGHTNESS;
    control.on = false;
    control.brightness = 25;
    uint32_t generation = 2;
    assert(!led_animator_apply_control(&control, &generation, 1));
    assert(led_animator_getpower() && led_animator_getbrightness() == 20);
    assert(led_animator_apply_control(&control, &generation, 2));
    run_owner_once();
    white_frame(-1, 0);
    led_control_t applied{};
    assert(led_animator_applied_control(&applied) && !applied.on && applied.brightness == 25);
    // The host fixture restarts the task entry point on each simulated yield.
    animator_initial_applied = published_applied;
    led_animator_setbrightness(20);
    assert(!led_animator_getpower());
    led_animator_setpower(true);
    run_owner_once();
    assert(led_animator_applied_control(&applied) && applied.on && applied.brightness == 20);
    animator_initial_applied = published_applied;
    controls_revision = 0;
    spatial_mode = true;
    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    run(LED_IDENTIFY_SELECT, LED_IDENTIFY_OK, 1, 64);
    white_frame(1, 64);
    const auto phase_before = rendered_phase;
    const auto settings_before = published_applied;
    const auto driver_before = driver_inits;
    fail_snapshot = true;
    run(LED_IDENTIFY_STOP, LED_IDENTIFY_FAILED);
    white_frame(-1, 0);
    assert(!snapshot().output_valid && rendered_phase == phase_before && driver_inits == driver_before);
    assert(equal_anim(published_applied, settings_before) && equal_anim(request_snapshot(), settings_before));
    fail_snapshot = false;
    ws2812fx.trigger();
    run_owner_once();
    assert(rendered_phase == phase_before + 1 && snapshot().output_valid && received[0].color[2] > 0);
    spatial_mode = false;
    int old_frames = frames;
    run(LED_IDENTIFY_SELECT, LED_IDENTIFY_INVALID_STATE, 0, 64);
    run(LED_IDENTIFY_BLACKOUT, LED_IDENTIFY_INVALID_STATE);
    run(LED_IDENTIFY_STOP, LED_IDENTIFY_OK);
    assert(frames == old_frames);
    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    white_frame(-1, 0);
    assert(snapshot().mode == LED_IDENTIFY_DARK && snapshot().remaining_ms == LED_IDENTIFY_TIMEOUT_MS);
    const int reads_during_identify = spatial_reads;
    spatial_mode = true;
    ws2812fx.trigger(); run_owner_once();
    assert(spatial_reads == reads_during_identify);
    spatial_mode = false;
    const TickType_t started = identify_since;
    ++ticks;
    run(LED_IDENTIFY_START, LED_IDENTIFY_INVALID_STATE);
    assert(identify_since == started);
    on_frame = previous_state_during_send;
    old_frames = frames;
    run(LED_IDENTIFY_SELECT, LED_IDENTIFY_OK, 0, 64);
    on_frame = nullptr;
    assert(expected_pending && frames == old_frames + 1);
    white_frame(0, 64);
    run(LED_IDENTIFY_SELECT, LED_IDENTIFY_OK, WS2812_MAX_LEDS - 1, 255);
    assert(frames == old_frames + 2 && snapshot().index == WS2812_MAX_LEDS - 1);
    white_frame(WS2812_MAX_LEDS - 1, 255);
    run(LED_IDENTIFY_SELECT, LED_IDENTIFY_INVALID_ARGUMENT, WS2812_MAX_LEDS, 64);
    run(LED_IDENTIFY_SELECT, LED_IDENTIFY_INVALID_ARGUMENT, 0, 0);
    old_frames = frames;
    run_owner_once();
    assert(frames == old_frames && saves == 0);

    ws2812fx.ablMilliampsMax = WS2812FX_CONTROLLER_MA + WS2812_MAX_LEDS + 1;
    run(LED_IDENTIFY_SELECT, LED_IDENTIFY_OK, 0, 64);
    assert(snapshot().brightness == 4);
    white_frame(0, 4);
    ws2812fx.ablMilliampsMax = 2000;
    run(LED_IDENTIFY_BLACKOUT, LED_IDENTIFY_OK);
    run(LED_IDENTIFY_BLACKOUT, LED_IDENTIFY_OK);
    white_frame(-1, 0);
    run(LED_IDENTIFY_STOP, LED_IDENTIFY_OK);
    assert(snapshot().mode == LED_IDENTIFY_NORMAL && received[0].color[1] > 0);
    user_brightness = 0;
    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    run(LED_IDENTIFY_SELECT, LED_IDENTIFY_OK, 0, 64);
    white_frame(0, 64);
    run(LED_IDENTIFY_STOP, LED_IDENTIFY_OK);
    white_frame(-1, 0);
    user_brightness = 20;

    const auto start_id = wait_without_owner(LED_IDENTIFY_START);
    run_pending();
    assert(snapshot().last_id == start_id && snapshot().last_result == LED_IDENTIFY_OK);
    run(LED_IDENTIFY_STOP, LED_IDENTIFY_OK);
    ticks = UINT32_MAX - 100U;
    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    run(LED_IDENTIFY_SELECT, LED_IDENTIFY_OK, 1, 10);
    ticks += pdMS_TO_TICKS(LED_IDENTIFY_TIMEOUT_MS) - 2;
    assert(snapshot().remaining_ms == 2 * portTICK_PERIOD_MS);
    const auto stale_id = wait_without_owner(LED_IDENTIFY_SELECT, 2);
    run_pending();
    assert(snapshot().last_id == stale_id && snapshot().last_result == LED_IDENTIFY_CANCELLED);
    assert(snapshot().mode == LED_IDENTIFY_NORMAL && snapshot().output_valid);

    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    ticks += pdMS_TO_TICKS(LED_IDENTIFY_TIMEOUT_MS);
    run_owner_once();
    assert(snapshot().mode == LED_IDENTIFY_NORMAL);

    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    const auto control_id = wait_without_owner(LED_IDENTIFY_SELECT);
    led_animator_setspeed(-1);
    assert(snapshot().mode == LED_IDENTIFY_DARK);
    led_animator_setspeed(42);
    hold_owner = true;
    run_pending();
    assert(snapshot().last_id == control_id && snapshot().last_result == LED_IDENTIFY_CANCELLED);
    assert(snapshot().mode == LED_IDENTIFY_NORMAL);
    hold_owner = false;

    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    assert(led_animator_configuration_changed());
    run_owner_once();
    assert(snapshot().mode == LED_IDENTIFY_NORMAL);
    const auto ota_id = wait_without_owner(LED_IDENTIFY_START);
    led_animator_suspend_output(true);
    const int reads_during_ota = spatial_reads;
    spatial_mode = true;
    old_frames = frames;
    hold_owner = true;
    run_pending();
    hold_owner = false;
    assert(frames == old_frames && snapshot().last_id == ota_id &&
           snapshot().last_result == LED_IDENTIFY_CANCELLED);
    assert(spatial_reads == reads_during_ota);
    spatial_mode = false;
    uint32_t rejected;
    assert(led_animator_identify(LED_IDENTIFY_START, 0, 0, &rejected) == LED_IDENTIFY_BUSY);
    led_animator_suspend_output(false);
    assert(led_animator_identify(LED_IDENTIFY_START, 0, 0, &rejected) == LED_IDENTIFY_BUSY);
    run_owner_once();
    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    fail_transfer = true;
    run(LED_IDENTIFY_SELECT, LED_IDENTIFY_FAILED, 1, 64);
    assert(driver_inits == 2 && snapshot().mode == LED_IDENTIFY_NORMAL && snapshot().output_valid);
    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    fail_transfer = fail_driver_init = true;
    run(LED_IDENTIFY_STOP, LED_IDENTIFY_FAILED);
    assert(snapshot().mode == LED_IDENTIFY_NORMAL && !snapshot().output_valid);
    assert(!transmitting && critical_depth == 0 && saves == 0);

    /* Reconfiguration: a changed LED count stops the task, flushes the pending
     * animation state, rebuilds the buffers and republishes the mailbox. */
    ws2812fx.trigger();
    run_owner_once();                       /* clear the latched output fault */
    fail_driver_init = false;               /* the UART stub keeps latch flags */
    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    animator_initial_applied = published_applied;
    led_animator_setmode(7);
    config.leds.cnt = 64;
    const int drivers_before = driver_inits;
    xSemaphoreGive((SemaphoreHandle_t)&mutex_value);
    on_idle = run_owner_once;
    assert(led_animator_configuration_changed());
    on_idle = nullptr;
    assert(snapshot().device_count == 64 && snapshot().mode == LED_IDENTIFY_NORMAL);
    assert(led_count == 64 && saves == 1 && driver_inits == drivers_before + 1);
    assert(led_animator_getmode() == 7);
    /* Same settings again: only the identify cancellation, no rebuild. */
    assert(led_animator_configuration_changed());
    assert(driver_inits == drivers_before + 1 && led_count == 64);
    ws2812fx.ablMilliampsMax = 0;
    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    run(LED_IDENTIFY_SELECT, LED_IDENTIFY_OK, 63, 64);
    white_frame(63, 64);
    run(LED_IDENTIFY_STOP, LED_IDENTIFY_OK);
    assert(snapshot().device_count == 64);

    delete[] leds;
    delete[] ws2812_pixel;
    puts("PASS Animator mailbox, frames, late completion, expiry, priority, OTA, output errors and restart");
    return 0;
}
