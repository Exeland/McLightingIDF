#include <cassert>
#include <cstdio>

#include "../../main/led_animator.cpp"

const CRGB CRGB::Black(0, 0, 0);
static TickType_t ticks;
static uint64_t modulation_ms;
static bool cancel_after_snapshot;
static bool sampled_clock;
static int critical_depth, semaphore_value, frames, saves, driver_inits;
static bool transmitting, fail_transfer, fail_driver_init, triggered, yield_owner;
static void (*on_idle)();
static void (*on_owner_yield)();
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
void taskEXIT_CRITICAL(void)
{
    assert(critical_depth-- > 0);
    if (!critical_depth && cancel_after_snapshot && sampled_clock) {
        cancel_after_snapshot = false;
        led_animator_setbrightness(109);
    }
}
extern "C" TickType_t xTaskGetTickCount(void) { return ticks; }
int64_t esp_timer_get_time(void)
{
    sampled_clock = true;
    return modulation_ms * 1000;
}
extern "C" void vTaskDelay(TickType_t delay)
{
    ticks += delay;
    modulation_ms += delay * portTICK_PERIOD_MS;
    if (yield_owner) {
        if (on_owner_yield) on_owner_yield();
        else throw yielded{};
        return;
    }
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
    } catch (const yielded &) {}
    yield_owner = false;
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
                    uint16_t index = 0, uint8_t brightness = 0, uint32_t color = 0xffffff)
{
    uint32_t id = 0;
    on_wait = run_pending;
    const auto actual = led_animator_identify_color(cmd, index, brightness, color, &id);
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

static void check_direct_group()
{
    const char token[] = "0123456789abcdef0123456789abcdef";
    const char wrong[] = "1123456789abcdef0123456789abcdef";
    const uint32_t ip = 3, stream = 42;
    led_control_t snapshot{};
    snapshot.fields = LED_REALTIME_FIELDS;
    snapshot.speed = 120;
    snapshot.brightness = 160;
    snapshot.color = 0xff8000;
    const auto base = requested;
    const auto original_stats = udp_stats;
    const auto original_realtime_stats = realtime_stats;
    const auto timeout = ms_ticks(LED_REALTIME_TIMEOUT_MS);

    struct Controller {
        decltype(realtime) session{};
        led_udp_stats_t stats{};
        t_settings_ledanim settings{};
        void select() const
        {
            realtime = session;
            udp_stats = stats;
            requested = settings;
        }
        void save()
        {
            session = realtime;
            stats = udp_stats;
            settings = requested;
        }
    } first, second, outside;
    first.settings = second.settings = outside.settings = base;
    first.settings.brght = 40;
    first.settings.color = 0x112233;
    second.settings.brght = 210;
    second.settings.color = 0x445566;
    const auto first_base = first.settings;
    const auto second_base = second.settings;
    const auto check_speed_only_rejected = [&](const t_settings_ledanim &permanent) {
        led_control_t speed_only{};
        speed_only.fields = LED_CONTROL_SPEED;
        speed_only.speed = 120;
        const auto opened_at = realtime.last_update;
        led_animator_udp_receive(ip, token, stream, 1, nullptr, &speed_only);
        assert(!realtime.udp_started && realtime.sequence == 0 && !realtime.control.fields);
        assert(realtime.last_update == opened_at && equal_anim(requested, permanent));
    };
    auto receive = [&](uint32_t sequence) {
        led_animator_udp_receive(ip, token, stream, sequence, nullptr, &snapshot);
    };

    outside.select();
    receive(1);
    assert(!realtime.session && udp_stats.auth == 1);

    const uint32_t individual = led_animator_direct_begin(ip, 0, token, DIRECT_ALL);
    assert(individual);
    led_animator_udp_receive(ip, token, individual, 1, nullptr, &snapshot);
    assert(realtime.control.fields == LED_REALTIME_FIELDS && realtime.control.color == snapshot.color);
    assert(led_animator_udp_end(ip, individual));

    first.select();
    const uint32_t first_id = led_animator_direct_begin(ip, stream, token, DIRECT_ALL);
    assert(first_id);
    ticks += timeout * 2; // The first participant can wait for HTTP preparation of the others.
    led_animator_udp_receive(ip, wrong, stream, 1, nullptr, &snapshot);
    led_animator_udp_receive(ip + 1, token, stream, 1, nullptr, &snapshot);
    assert(udp_stats.auth == 2 && !realtime.control.fields);
    check_speed_only_rejected(first_base);
    receive(1);
    assert(realtime.control.speed == 120 && realtime.control.brightness == 160 &&
           realtime.control.color == 0xff8000);
    run_owner_once();
    assert(udp_stats.applied == 1 && equal_anim(requested, first_base));
    first.save();

    second.select();
    const uint32_t second_id = led_animator_direct_begin(ip, stream, token, DIRECT_ALL);
    assert(second_id && second_id != first_id);
    check_speed_only_rejected(second_base);
    receive(1);
    assert(realtime.control.brightness == 160 && realtime.control.color == 0xff8000);
    assert(equal_anim(requested, second_base));
    snapshot.speed = 134;
    snapshot.color = 0x123456;
    receive(3); // Sequence 2 lost at this controller.
    snapshot.speed = 190;
    receive(3);
    receive(2);
    assert(realtime.control.speed == 134 && realtime.control.color == 0x123456);
    assert(udp_stats.valid == 2 && udp_stats.duplicate == 1 && udp_stats.stale == 1);
    second.save();

    first.select();
    ticks = realtime.last_update + timeout;
    receive(4);
    assert(!realtime.session && udp_stats.timeouts == 1 && equal_anim(requested, first_base));
    first.save();

    second.select();
    ticks = realtime.last_update + timeout - 1;
    receive(4);
    assert(realtime.sequence == 4 && realtime.control.speed == 190);
    second.save();

    first.select();
    assert(led_animator_direct_begin(ip, stream + 1, wrong, DIRECT_ALL));
    receive(5);
    assert(!realtime.control.fields);
    led_animator_udp_receive(ip, wrong, stream + 1, 1, nullptr, &snapshot);
    assert(realtime.sequence == 1);
    first.save();

    second.select();
    receive(5);
    assert(realtime.sequence == 5 && realtime.session == second_id);
    assert(led_animator_udp_end(ip, second_id));
    const auto new_second = led_animator_direct_begin(ip, stream + 1, wrong, DIRECT_ALL);
    assert(new_second);
    led_animator_udp_receive(ip, wrong, stream + 1, 1, nullptr, &snapshot);
    second.save();

    first.select();
    led_animator_setspeed(90);
    led_animator_udp_receive(ip, wrong, stream + 1, 2, nullptr, &snapshot);
    assert(!realtime.session);

    second.select();
    led_animator_udp_receive(ip, wrong, stream + 1, 2, nullptr, &snapshot);
    assert(realtime.session == new_second && realtime.sequence == 2);
    assert(led_animator_udp_end(ip, new_second));
    led_animator_udp_receive(ip, wrong, stream + 1, 3, nullptr, &snapshot);
    assert(!realtime.session && !realtime.udp_token[0]);
    // Broadcast the same sparse snapshot to two controllers with independent bases.
    for (unsigned mask = 1; mask <= DIRECT_ALL; ++mask) {
        const unsigned fields = ((mask & DIRECT_SPEED) ? LED_CONTROL_SPEED : 0) |
            ((mask & DIRECT_BRIGHTNESS) ? LED_CONTROL_BRIGHTNESS : 0) |
            ((mask & DIRECT_RGB) ? LED_CONTROL_COLOR : 0);
        first.settings = first_base;
        second.settings = second_base;
        first.settings.speed = 55;
        second.settings.speed = 175;
        const led_control_t keepalive{};
        const led_control_t active = {fields, 0, 0xabcdef, 90, 130, false};
        led_control_t wrong_fields = active;
        wrong_fields.fields = fields == LED_REALTIME_FIELDS ? LED_CONTROL_SPEED : LED_REALTIME_FIELDS;

        Controller *members[] = {&first, &second};
        for (auto *member : members) {
            realtime = {};
            requested = member->settings;
            const auto joined = led_animator_direct_begin(ip, stream, token, mask);
            assert(joined);
            const auto prepared = realtime.last_update;
            led_animator_udp_receive(ip, token, 0, 1, nullptr, &keepalive);
            led_animator_udp_receive(ip, token, 0, 1, nullptr, &wrong_fields);
            assert(!realtime.udp_started && !realtime.sequence && realtime.last_update == prepared);
            led_animator_udp_receive(ip, token, 0, 1, nullptr, &active);
            assert(realtime.udp_started && realtime.sequence == 1 && realtime.control.fields == fields);
            const auto activated = realtime.last_update;
            ++ticks;
            led_animator_udp_receive(ip, token, 0, 2, nullptr, &wrong_fields);
            assert(realtime.sequence == 1 && realtime.last_update == activated);
            led_animator_udp_receive(ip, token, 0, 2, nullptr, &keepalive);
            assert(realtime.sequence == 2 && realtime.last_update == ticks);
            auto effective = requested;
            merge_control(effective, realtime.control);
            assert(effective.speed == (mask & DIRECT_SPEED ? active.speed : member->settings.speed));
            assert(effective.brght == (mask & DIRECT_BRIGHTNESS ? active.brightness : member->settings.brght));
            assert(effective.color == (mask & DIRECT_RGB ? active.color : member->settings.color));
            member->save();
        }

        first.select();
        assert(led_animator_udp_end(ip, realtime.session));
        auto effective = requested;
        merge_control(effective, realtime.control);
        assert(equal_anim(effective, first.settings));

        second.select();
        assert(realtime.udp_started && realtime.control.fields == fields);
        ticks = realtime.last_update + timeout;
        led_animator_udp_receive(ip, token, 0, 3, nullptr, &keepalive);
        assert(!realtime.session);
        effective = requested;
        merge_control(effective, realtime.control);
        assert(equal_anim(effective, second.settings));
    }
    assert(!led_animator_direct_begin(ip, stream, token, 0));
    assert(!led_animator_direct_begin(ip, stream, token, 8));
    requested = base;
    udp_stats = original_stats;
    realtime_stats = original_realtime_stats;
    puts("Direct UDP individual and independent group participants PASS");
}

using TimerHandle_t = void *;
static TimerHandle_t http_server_logout_timer;
static uint32_t login_ip_u32;
static TickType_t login_last_activity;
static int xTimerReset(TimerHandle_t, TickType_t) { return pdPASS; }
struct httpd_req_t { uint32_t ip; };
static esp_err_t http_get_client_ip(httpd_req_t *req, uint32_t *ip)
{
    *ip = req->ip;
    return ESP_OK;
}
static esp_err_t httpd_resp_send_404(httpd_req_t *) { return 404; }
static esp_err_t httpd_resp_send_503(httpd_req_t *) { return 503; }
static void httpd_resp_set_type(httpd_req_t *, const char *) {}
static void httpd_resp_set_hdr(httpd_req_t *, const char *, const char *) {}
static esp_err_t httpd_resp_send(httpd_req_t *, const char *, size_t) { return ESP_OK; }
#include "http_session.inc"

static void check_http_session_timeout()
{
    const char token[] = "0123456789abcdef0123456789abcdef";
    httpd_req_t req{3};
    http_session_refresh(req.ip);
    ticks += pdMS_TO_TICKS(HTTP_SESSION_MS) - 1;
    httpd_req_t outsider{req.ip + 1};
    assert(http_control_get(&outsider) == 404 && login_last_activity != ticks);
    assert(http_control_get(&req) == ESP_OK && login_last_activity == ticks);

    const uint32_t session = led_animator_direct_begin(req.ip, 0, token, DIRECT_BRIGHTNESS);
    assert(session);
    const auto previous_end = udp_stats.last_end.session_id;
    const auto started = ticks;
    const auto step = ms_ticks(100);
    led_control_t overlay{};
    overlay.fields = LED_CONTROL_BRIGHTNESS;
    overlay.brightness = requested.brght == 120 ? 121 : 120;
    uint32_t sequence = 1;
    for (; ticks - started < pdMS_TO_TICKS(HTTP_SESSION_MS); ticks += step)
        led_animator_udp_receive(req.ip, token, 0, sequence++, nullptr, &overlay);

    assert(login_last_activity == started);
    logout_timer_ap_cb(nullptr);
    assert(!http_session_owner() && http_control_get(&req) == 404);
    assert(realtime.session == session && udp_stats.last_end.session_id == previous_end);
    led_animator_udp_receive(req.ip, token, 0, sequence, nullptr, &overlay);
    assert(realtime.sequence == sequence && !login_ip_u32);
    on_owner_yield = [] {
        if (!realtime.session) {
            assert(user_brightness == requested.brght);
            throw yielded{};
        }
        assert(user_brightness == realtime.control.brightness);
        const auto deadline = realtime.last_update + ms_ticks(LED_REALTIME_TIMEOUT_MS);
        ticks = ticks < deadline - 1 ? deadline - 1 : deadline;
    };
    run_owner_once();
    on_owner_yield = nullptr;
    assert(!realtime.session && user_brightness == requested.brght);
    assert(udp_stats.last_end.session_id == session &&
           strcmp(udp_stats.last_end.end_reason, "watchdog") == 0 &&
           udp_stats.last_end.last_packet_age_ms == LED_REALTIME_TIMEOUT_MS);
    http_session_refresh(req.ip);
    assert(led_animator_realtime_begin());
    ticks += pdMS_TO_TICKS(HTTP_SESSION_MS);
    logout_timer_ap_cb(nullptr);
    assert(!http_session_owner() && !realtime.session);
    puts("HTTP authorization expires independently of Direct UDP PASS");
}

static void check_udp()
{
    const char token[] = "0123456789abcdef0123456789abcdef";
    const char wrong[] = "0123456789abcdef0123456789abcdee";
    const uint32_t ip = 3, other = 4;
    uint32_t session = led_animator_udp_begin(ip, token);
    assert(session && !led_animator_udp_begin(other, wrong));
    led_control_t speed{};
    speed.fields = LED_CONTROL_SPEED;
    speed.speed = 120;
    assert(!led_animator_http_submit(other, session, 1, &speed, nullptr));
    assert(led_animator_http_submit(ip, session, 1, &speed, nullptr));

    modulation_command_t pulse{};
    pulse.op = MOD_UPSERT;
    pulse.spec.type = MOD_PULSE;
    pulse.spec.target = MOD_SPEED;
    pulse.spec.mix = MOD_ADD;
    pulse.spec.to[0] = 60;
    pulse.spec.duration = pulse.spec.release = 60;
    pulse.restart = true;
    led_animator_udp_receive(ip, nullptr, 0, 0, nullptr, nullptr);
    led_animator_udp_receive(ip, wrong, session, 2, &pulse, nullptr);
    led_animator_udp_receive(other, token, session, 2, &pulse, nullptr);
    led_animator_udp_receive(ip, token, session + 1, 2, &pulse, nullptr);
    assert(!modulation.slots[0].occupied);
    led_animator_udp_receive(ip, token, session, 3, &pulse, nullptr); // sequence 2 lost
    const auto started = modulation.slots[0].started;
    assert(modulation.slots[0].occupied);
    modulation_ms += 20;
    led_animator_udp_receive(ip, token, session, 3, &pulse, nullptr);
    led_animator_udp_receive(ip, token, session, 2, &pulse, nullptr);
    assert(modulation.slots[0].started == started);
    assert(!led_animator_http_submit(ip, session, 4, &speed, nullptr));
    led_udp_stats_t stats{};
    led_animator_udp_stats(&stats);
    assert(stats.active && stats.received == 7 && stats.valid == 1 &&
           stats.duplicate == 1 && stats.stale == 1 && stats.auth == 3 && stats.format == 1 &&
           stats.sequence == 3);
    run_owner_once();
    led_animator_udp_stats(&stats);
    assert(stats.applied == 1);
    ticks = realtime.last_update + ms_ticks(LED_REALTIME_TIMEOUT_MS);
    led_animator_udp_receive(ip, token, session, 4, nullptr, nullptr);
    led_animator_udp_stats(&stats);
    assert(!stats.active && stats.timeouts == 1 && stats.sequence == 3);
    assert(strcmp(stats.last_end.end_reason, "watchdog") == 0);
    assert(stats.last_end.session_id == session && stats.last_end.last_sequence == 3);
    assert(stats.last_end.rx_valid == 1 && stats.last_end.rx_invalid == 6);
    assert(stats.last_end.rx_sequence_errors == 2 && stats.last_end.rx_token_errors == 1 &&
           stats.last_end.rx_ip_errors == 1);
    assert(stats.last_end.last_packet_age_ms == LED_REALTIME_TIMEOUT_MS);
    assert(!modulation.slots[0].occupied && !realtime.udp_token[0]);

    session = led_animator_udp_begin(ip, token);
    assert(session && !led_animator_udp_end(other, session));
    led_animator_udp_receive(ip, token, session, 1, nullptr, nullptr);
    assert(led_animator_udp_end(ip, session));
    led_animator_udp_receive(ip, token, session, 2, &pulse, nullptr);
    assert(!realtime.session && !modulation.slots[0].occupied);

    session = led_animator_udp_begin(ip, token);
    assert(session);
    led_animator_setspeed(90); // WEB path
    led_animator_udp_receive(ip, token, session, 1, &pulse, nullptr);
    assert(!realtime.session);
    session = led_animator_udp_begin(ip, token);
    assert(session);
    uint32_t generation = 1;
    assert(led_animator_apply_control(&speed, &generation, 1)); // MQTT path
    led_animator_udp_receive(ip, token, session, 1, &pulse, nullptr);
    assert(!realtime.session);
    session = led_animator_udp_begin(ip, token);
    assert(session);
    led_animator_setpower(false);
    led_animator_udp_receive(ip, token, session, 1, &pulse, nullptr);
    assert(!realtime.session && !led_animator_udp_begin(ip, token));
    assert(strcmp(udp_stats.last_end.end_reason, "manual_control") == 0);
    led_animator_setpower(true);
    ticks = UINT32_MAX - 2;
    session = led_animator_direct_begin(ip, 0, token, DIRECT_SPEED);
    assert(session && !led_animator_realtime_begin());
    led_animator_udp_receive(ip, token, 0, 1, nullptr, &speed);
    ticks += 4;
    led_animator_udp_receive(ip, token, 0, 2, nullptr, &speed);
    ticks += ms_ticks(LED_REALTIME_TIMEOUT_MS) - 1;
    led_animator_udp_receive(ip, wrong, 0, 3, nullptr, &speed);
    led_animator_udp_stats(&stats);
    assert(stats.active && stats.sequence == 2 && stats.last_end.session_id != session);
    ++ticks;
    led_animator_udp_receive(ip, nullptr, 0, 0, nullptr, nullptr);
    assert(realtime.session == session && realtime.sequence == 2);
    led_animator_udp_stats(&stats);
    assert(!stats.active && !realtime.session && !realtime.control.fields);
    assert(stats.last_end.session_id == session && stats.last_end.rx_valid == 2 &&
           stats.last_end.rx_invalid == 2 && stats.last_end.last_packet_age_ms == 500 &&
           stats.last_end.max_packet_gap_ms == 4 * portTICK_PERIOD_MS &&
           stats.last_end.duration_ms == 500 + 4 * portTICK_PERIOD_MS);
    assert(led_animator_direct_begin(ip, 0, token, DIRECT_SPEED));
    led_animator_udp_cancel();
    assert(!realtime.session && strcmp(udp_stats.last_end.end_reason, "udp_shutdown") == 0 &&
           udp_stats.last_end.last_packet_age_ms == UINT32_MAX);
    assert(led_animator_direct_begin(ip, 0, token, DIRECT_SPEED));
    end_output(ESP_FAIL);
    assert(!realtime.session && strcmp(udp_stats.last_end.end_reason, "output_fault") == 0);
    end_output(ESP_OK);
    assert(led_animator_direct_begin(ip, 0, token, DIRECT_SPEED));
    led_animator_suspend_output(true);
    assert(!realtime.session && strcmp(udp_stats.last_end.end_reason, "output_suspend") == 0);
    led_animator_suspend_output(false);
    output_resume_pending = false;
    puts("UDP sequence, token, watchdog, close and takeover PASS");
}

static void check_modulation()
{
    static uint32_t session;
    static unsigned iteration, saved;
    const led_control_t empty{};
    modulation_command_t ramp{};
    ramp.op = MOD_UPSERT;
    ramp.spec.target = MOD_BRIGHTNESS;
    ramp.spec.type = MOD_RAMP;
    ramp.spec.to[0] = 100;
    ramp.spec.duration = 100;
    session = led_animator_realtime_begin();
    assert(session && led_animator_realtime_submit(session, 1, &empty, &ramp));
    iteration = 0;
    saved = saves;
    const unsigned dynamic_before = ws2812fx.dynamic_brightness_writes;
    const unsigned manual_before = ws2812fx.manual_brightness_writes;
    on_owner_yield = [] {
        const led_control_t keepalive{};
        ++iteration;
        if (iteration == 1) assert(user_brightness == 0);
        if (iteration == 3) assert(user_brightness == 0);
        if (iteration == 4) assert(user_brightness == 30);
        if (iteration == 11) {
            assert(user_brightness == 90);
            assert(led_animator_realtime_submit(session, 2, &keepalive, nullptr));
            const auto deadline = realtime.last_update;
            assert(!led_animator_realtime_submit(session, 2, &keepalive, nullptr));
            assert(realtime.last_update == deadline);
            ticks += pdMS_TO_TICKS(LED_REALTIME_TIMEOUT_MS - 20);
            modulation_ms += LED_REALTIME_TIMEOUT_MS;
        }
        if (iteration == 12) assert(user_brightness == 100 && realtime.session == session);
        if (iteration == 14) {
            assert(!realtime.session && user_brightness == request_snapshot().brght && saves == int(saved));
            throw yielded{};
        }
    };
    run_owner_once();
    on_owner_yield = nullptr;
    assert(ws2812fx.dynamic_brightness_writes > dynamic_before);
    assert(ws2812fx.manual_brightness_writes == manual_before);

    session = led_animator_realtime_begin();
    assert(session && led_animator_realtime_submit(session, 1, &empty, &ramp));
    sampled_clock = false;
    cancel_after_snapshot = true;
    const auto prior = user_brightness;
    run_owner_once();
    assert(!realtime.session && !modulation.slots[0].occupied && user_brightness == prior);
    run_owner_once();
    assert(user_brightness == 109 && !led_animator_realtime_submit(session, 2, &empty, &ramp));
    assert(ws2812fx.manual_brightness_writes == manual_before + 1);
}

static void check_realtime()
{
    const auto base = request_snapshot();
    const int before = saves;
    ticks = UINT32_MAX - 25;
    const uint32_t session = led_animator_realtime_begin();
    assert(session && !led_animator_realtime_begin());
    led_control_t all{LED_REALTIME_FIELDS, 0, 0x0080ff, 255, 0, false};
    assert(led_animator_realtime_update(session, 1, &all));
    assert(realtime.control.fields == LED_REALTIME_FIELDS && realtime.control.color == all.color);
    led_control_t brightness{LED_CONTROL_BRIGHTNESS, 0, 0, 0, 200, false};
    assert(led_animator_realtime_update(session, 2, &brightness));
    assert(realtime.control.speed == 255 && realtime.control.brightness == 200);
    assert(!led_animator_realtime_update(session, 2, &all));
    assert(!led_animator_realtime_update(session + 1, 3, &all));
    all.speed = 256;
    assert(!led_animator_realtime_update(session, 3, &all));
    const unsigned dynamic_before = ws2812fx.dynamic_brightness_writes;
    run_owner_once();
    assert(user_brightness == 200 && equal_anim(base, request_snapshot()));
    assert(ws2812fx.dynamic_brightness_writes == dynamic_before + 1);
    assert(realtime_stats.applied == 1 && realtime_stats.superseded == 1 && saves == before);
    ticks += pdMS_TO_TICKS(LED_REALTIME_TIMEOUT_MS);
    assert(!led_animator_realtime_update(session, 3, &brightness));
    assert(!realtime.session && realtime_stats.timeouts == 1);
    const uint32_t next = led_animator_realtime_begin();
    assert(next && next != session && led_animator_realtime_end(next));
    assert(!led_animator_realtime_update(next, 1, &brightness));

    /* Keep a real task loop alive across the debounce and restart. */
    const uint32_t live = led_animator_realtime_begin();
    config.leds_anim.brght = base.brght;
    led_animator_setbrightness(111);
    assert(!led_animator_realtime_update(live, 1, &brightness));
    static uint32_t streaming;
    static unsigned iteration;
    streaming = led_animator_realtime_begin();
    iteration = 0;
    assert(streaming && led_animator_realtime_update(streaming, 1, &brightness));
    on_owner_yield = [] {
        const led_control_t update{LED_CONTROL_BRIGHTNESS, 0, 0, 0, 200, false};
        ++iteration;
        if (iteration <= 16) {
            assert(user_brightness == 200);
            ticks += pdMS_TO_TICKS(200);
            assert(led_animator_realtime_update(streaming, iteration + 1, &update));
            return;
        }
        assert(config.leds_anim.brght == 111);
        ticks += pdMS_TO_TICKS(LED_REALTIME_TIMEOUT_MS);
        on_owner_yield = [] {
            assert(user_brightness == 111 && !realtime.session);
            throw yielded{};
        };
    };
    run_owner_once();
    on_owner_yield = nullptr;
    assert(saves == before + 1);

    uint32_t current = led_animator_realtime_begin();
    assert(current);
    led_control_t mqtt{LED_CONTROL_SPEED, 0, 0, 127, 0, false};
    const uint32_t generation = 2;
    assert(!led_animator_apply_control(&mqtt, &generation, 1) && realtime.session == current);
    assert(led_animator_apply_control(&mqtt, &generation, 2) && !realtime.session);
    current = led_animator_realtime_begin();
    assert(current);
    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    assert(!led_animator_realtime_begin() && !led_animator_realtime_update(current, 1, &brightness));
    run(LED_IDENTIFY_STOP, LED_IDENTIFY_OK);
    current = led_animator_realtime_begin();
    led_animator_setpower(false);
    assert(current && !led_animator_realtime_begin());
    assert(!led_animator_realtime_update(current, 1, &brightness));
    led_animator_setpower(true);
    current = led_animator_realtime_begin();
    assert(current && led_animator_realtime_update(current, 1, &brightness));
    config.leds.cnt = 63;
    on_idle = run_owner_once;
    assert(led_animator_configuration_changed());
    on_idle = nullptr;
    assert(config.leds_anim.brght == 111 && !led_animator_realtime_update(current, 2, &brightness));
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
    run(LED_IDENTIFY_SELECT, LED_IDENTIFY_OK, 7, 64, 0x00ff00);
    assert(snapshot().brightness == 4 && snapshot().color == 0x000400);
    for (uint16_t i = 0; i < WS2812_MAX_LEDS; i++) {
        assert(received[i].color[color_index[0]] == 0);
        assert(received[i].color[color_index[1]] == (i == 7 ? 4 : 0));
        assert(received[i].color[color_index[2]] == 0);
    }
    ws2812fx.ablMilliampsMax = 2000;
    run(LED_IDENTIFY_BLACKOUT, LED_IDENTIFY_OK);
    run(LED_IDENTIFY_BLACKOUT, LED_IDENTIFY_OK);
    white_frame(-1, 0);
    run(LED_IDENTIFY_STOP, LED_IDENTIFY_OK);
    assert(snapshot().mode == LED_IDENTIFY_NORMAL && snapshot().color == 0 && received[0].color[1] > 0);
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

    check_realtime();
    check_modulation();
    check_direct_group();
    check_udp();
    check_http_session_timeout();
    const char token[] = "0123456789abcdef0123456789abcdef";
    assert(led_animator_direct_begin(3, 0, token, DIRECT_SPEED));
    run(LED_IDENTIFY_START, LED_IDENTIFY_OK);
    assert(!realtime.session && strcmp(udp_stats.last_end.end_reason, "identify") == 0);
    run(LED_IDENTIFY_STOP, LED_IDENTIFY_OK);
    assert(led_animator_direct_begin(3, 0, token, DIRECT_SPEED));
    config.leds.cnt = led_count == 63 ? 64 : 63;
    on_idle = run_owner_once;
    assert(led_animator_configuration_changed());
    on_idle = nullptr;
    assert(!realtime.session && strcmp(udp_stats.last_end.end_reason, "animator_restart") == 0);
    delete[] leds;
    delete[] ws2812_pixel;
    puts("PASS Animator mailbox, frames, late completion, expiry, priority, OTA, output errors and restart");
    return 0;
}
