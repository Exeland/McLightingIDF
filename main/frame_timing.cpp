/*
 * @FilePath: frame_timing.cpp
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#include "frame_timing.h"

#ifdef FRAME_TIMING_DIAGNOSTICS
#include <inttypes.h>
#include "esp_log.h"

struct TimingStats
{
    uint64_t sum;
    uint64_t max;
    uint32_t count;

    void add(uint64_t us)
    {
        sum += us;
        if (us > max)
            max = us;
        ++count;
    }

    uint64_t average() const { return count ? sum / count : 0; }
};

static struct
{
    int64_t start;
    int64_t tx_start;
    uint64_t effect;
    uint64_t rgb;
    uint64_t encode;
    uint64_t wait;
    bool active;
    bool has_effect;
} frame;

static struct
{
    TimingStats effect, rgb, encode, wait, total, interval;
    unsigned failed;
} window;

static int64_t last_tx_start;
static int64_t last_report;

void frame_timing_begin(void)
{
    if (!frame.active)
    {
        frame = {};
        frame.start = esp_timer_get_time();
        frame.active = true;
    }
}

void frame_timing_cancel(void)
{
    frame.active = false;
}

void frame_timing_effect(int64_t start)
{
    frame.effect += esp_timer_get_time() - start;
    frame.has_effect = true;
}

void frame_timing_rgb(int64_t start)
{
    frame.rgb = esp_timer_get_time() - start;
}

void frame_timing_encoded(int64_t start, int64_t end)
{
    frame.encode = end - start;
}

void frame_timing_tx_start(int64_t start)
{
    frame.tx_start = start;
}

void frame_timing_wait(int64_t start)
{
    frame.wait = esp_timer_get_time() - start;
}

void frame_timing_finish(bool success)
{
    const int64_t end = esp_timer_get_time();
    frame_timing_cancel();
    if (!success)
    {
        ++window.failed;
        return;
    }
    if (frame.has_effect)
        window.effect.add(frame.effect);
    window.rgb.add(frame.rgb);
    window.encode.add(frame.encode);
    window.wait.add(frame.wait);
    window.total.add(end - frame.start);
    if (last_tx_start)
        window.interval.add(frame.tx_start - last_tx_start);
    last_tx_start = frame.tx_start;
}

// The SDK's nano printf supports 32-bit integers. Keep sums wide internally.
static uint32_t printable_us(uint64_t us)
{
    return us > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(us);
}

#define TIMING_FORMAT "%" PRIu32 "/%" PRIu32 "/%" PRIu32
#define TIMING_VALUES(metric) \
    window.metric.count, printable_us(window.metric.average()), printable_us(window.metric.max)

void frame_timing_report(unsigned led_count, unsigned mode)
{
    const int64_t now = esp_timer_get_time();
    if (!last_report)
    {
        last_report = now;
        return;
    }
    if (now - last_report < 5000000)
        return;
    last_report = now;
    if (!window.total.count && !window.failed)
        return;
    ESP_LOGI("frame_timing",
             "leds=%u mode_now=%u failed=%u n/avg/max_us effect=" TIMING_FORMAT
             " rgb=" TIMING_FORMAT " encode=" TIMING_FORMAT " wait=" TIMING_FORMAT
             " total=" TIMING_FORMAT " interval=" TIMING_FORMAT,
             led_count, mode, window.failed,
             TIMING_VALUES(effect), TIMING_VALUES(rgb), TIMING_VALUES(encode),
             TIMING_VALUES(wait), TIMING_VALUES(total), TIMING_VALUES(interval));
    window = {};
}
#endif
