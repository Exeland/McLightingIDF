/*
 * @FilePath: memory_diagnostics.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#pragma once

#ifdef MEMORY_RESOURCE_DIAGNOSTICS
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static inline void memory_sample(const char *phase)
{
    const unsigned long free_bytes = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    const unsigned long min_bytes = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
    const unsigned hwm = uxTaskGetStackHighWaterMark(NULL);
    ESP_LOGI("memory_resources", "%s heap8=%lu boot_min8=%lu hwm=%u",
             phase, free_bytes, min_bytes, hwm);
}
#else
#define memory_sample(phase) ((void)0)
#endif
