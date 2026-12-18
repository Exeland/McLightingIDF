/*
 * @FilePath: ws2812_gpio.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
/* ws2812_gpio.c — Exeland, 2022. Legacy ESP8266 bit-bang backend. */
#include <stdbool.h>
#include <stddef.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp8266/gpio_struct.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "rom/ets_sys.h"
#include "ws2812.h"
#include "ws2812_config.h"

#define WS_GPIO GPIO_NUM_2
#define GPIO_MASK (1U << WS_GPIO)
#define CPU_MHZ CONFIG_ESP8266_DEFAULT_CPU_FREQ_MHZ
#define T0H ((CPU_MHZ * 300U + 500U) / 1000U)
#define T1H ((CPU_MHZ * 600U + 500U) / 1000U)
#define TTOT ((CPU_MHZ * 1250U + 500U) / 1000U)

static const gpio_config_t gpio_conf = {
    .intr_type = GPIO_INTR_DISABLE,
    .mode = GPIO_MODE_OUTPUT,
    .pin_bit_mask = (1ULL << WS_GPIO),
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .pull_up_en = GPIO_PULLUP_DISABLE,
};
static bool busy;
static uint16_t led_count;
static int64_t next_frame_us;

static bool acquire(void)
{
    bool ok;
    taskENTER_CRITICAL();
    ok = !busy;
    if (ok)
        busy = true;
    taskEXIT_CRITICAL();
    return ok;
}
static void release(void)
{
    taskENTER_CRITICAL();
    busy = false;
    taskEXIT_CRITICAL();
}
static inline __attribute__((always_inline)) uint32_t cycles(void)
{
    uint32_t result;
    __asm__ __volatile__("rsr %0,ccount" : "=a"(result));
    return result;
}

esp_err_t ws2812_init(uint16_t count)
{
    if (!count || count > WS2812_MAX_LEDS)
        return ESP_ERR_INVALID_ARG;
    if (!acquire())
        return ESP_ERR_INVALID_STATE;
    esp_err_t err = gpio_config(&gpio_conf);
    if (err == ESP_OK)
        err = gpio_set_level(WS_GPIO, 0);
    led_count = err == ESP_OK ? count : 0;
    if (led_count > 10)
        ESP_LOGW("ws2812_gpio", "Interrupts masked for about %u us per frame", 30U * count);
    next_frame_us = esp_timer_get_time() + WS2812_RESET_US;
    release();
    return err;
}

/* Fixed CPU clock required. Entire frame masks interrupts; reserve only. */
static void IRAM_ATTR transmit(const ws2812_pixel_t *pixels)
{
    uint32_t start = cycles() - TTOT;
    taskENTER_CRITICAL();
    for (size_t i = 0; i < led_count; ++i)
    {
        for (size_t c = 0; c < 3U; ++c)
        {
            uint8_t b = pixels[i].color[c];
            for (unsigned mask = 0x80U; mask; mask >>= 1)
            {
                const uint32_t high = (b & mask) ? T1H : T0H;
                uint32_t now;
                do
                {
                    now = cycles();
                } while ((uint32_t)(now - start) < TTOT);
                GPIO.out_w1ts = GPIO_MASK;
                start = now;
                while ((uint32_t)(cycles() - start) < high)
                {
                }
                GPIO.out_w1tc = GPIO_MASK;
            }
        }
    }
    taskEXIT_CRITICAL();
}

esp_err_t ws2812_update(const ws2812_pixel_t *pixels, bool allow_recovery)
{
    (void)allow_recovery;
    if (!pixels)
        return ESP_ERR_INVALID_ARG;
    if (!acquire())
        return ESP_ERR_INVALID_STATE;
    if (!led_count)
    {
        release();
        return ESP_ERR_INVALID_STATE;
    }
    const int64_t now = esp_timer_get_time();
    if (now < next_frame_us)
        ets_delay_us((uint32_t)(next_frame_us - now));
    transmit(pixels);
    next_frame_us = esp_timer_get_time() + WS2812_RESET_US;
    release();
    return ESP_OK;
}
