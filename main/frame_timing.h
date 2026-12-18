/*
 * @FilePath: frame_timing.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#pragma once

#ifdef FRAME_TIMING_DIAGNOSTICS
#include <stdbool.h>
#include <stdint.h>
#include "esp_timer.h"

#ifdef __cplusplus
extern "C"
{
#endif

    void frame_timing_begin(void);
    void frame_timing_cancel(void);
    void frame_timing_effect(int64_t start);
    void frame_timing_rgb(int64_t start);
    void frame_timing_encoded(int64_t start, int64_t end);
    void frame_timing_tx_start(int64_t start);
    void frame_timing_wait(int64_t start);
    void frame_timing_finish(bool success);
    void frame_timing_report(unsigned led_count, unsigned mode);

#ifdef __cplusplus
}
#endif

#define FRAME_TIMING_STAMP(name) const int64_t name = esp_timer_get_time()
#else
#define FRAME_TIMING_STAMP(name)
#define frame_timing_begin() ((void)0)
#define frame_timing_cancel() ((void)0)
#define frame_timing_effect(start) ((void)0)
#define frame_timing_rgb(start) ((void)0)
#define frame_timing_encoded(start, end) ((void)0)
#define frame_timing_tx_start(start) ((void)0)
#define frame_timing_wait(start) ((void)0)
#define frame_timing_finish(success) ((void)0)
#define frame_timing_report(led_count, mode) ((void)0)
#endif
