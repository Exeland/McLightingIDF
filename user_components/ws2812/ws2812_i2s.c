/** MIT licence

 Copyright (C) 2019 by Vu Nam https://github.com/vunam https://studiokoda.com

 Permission is hereby granted, free of charge, to any person obtaining a copy
 of this software and associated documentation files (the "Software"), to deal
 in the Software without restriction, including without limitation the rights to
 use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 of the Software, and to permit persons to whom the Software is furnished to do
 so, subject to the following conditions: The above copyright notice and this
 permission notice shall be included in all copies or substantial portions of
 the Software.

 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO
 EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES
 OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 DEALINGS IN THE SOFTWARE.

 */

/* Experimental GPIO3 backend: SDK cyclic DMA does not expose a frame token.
 * Do not enable in production until scope and DMA underrun tests pass. */
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2s.h"
#include "ws2812.h"
#include "ws2812_config.h"

#define WS_I2S_PORT 0
#define WS_I2S_RATE 100000U
#define WS_I2S_SYMBOLS_PER_LED 12U
#define WS_I2S_RESET_BYTES (((WS2812_RESET_US * 4U + 9U) / 10U + 7U) & ~3U)
#define WS_I2S_MAX_BLOCK 4092U
#define WS_I2S_WAIT_MS 200U

static const uint8_t patterns[4] = {0x88, 0x8c, 0xc8, 0xcc};
static const i2s_pin_config_t pin_config = {
    .bck_o_en = 0, .ws_o_en = 0, .data_out_en = 1, .data_in_en = 0,
};
static bool busy;
static bool installed;
static bool faulted;
static uint8_t *frame;
static size_t block_len;
static uint16_t led_count;

static bool acquire(void)
{
    bool ok;
    taskENTER_CRITICAL();
    ok = !busy;
    if (ok) busy = true;
    taskEXIT_CRITICAL();
    return ok;
}
static void release(void)
{
    taskENTER_CRITICAL();
    busy = false;
    taskEXIT_CRITICAL();
}

esp_err_t ws2812_init(uint16_t count)
{
    const size_t len = (size_t)count * WS_I2S_SYMBOLS_PER_LED + WS_I2S_RESET_BYTES;
    if (!count || count > WS2812_MAX_LEDS || len > WS_I2S_MAX_BLOCK)
        return ESP_ERR_INVALID_ARG;
    if (!acquire()) return ESP_ERR_INVALID_STATE;
    if (installed && !faulted && led_count == count) {
        release();
        return ESP_OK;
    }
    uint8_t *new_frame = calloc(1, len);
    if (!new_frame) {
        release();
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err;
    if (installed) {
        err = i2s_driver_uninstall(WS_I2S_PORT);
        if (err != ESP_OK) {
            free(new_frame);
            faulted = true;
            release();
            return err;
        }
        installed = false;
    }
    /* Stereo, 16-bit: a DMA sample frame is 4 bytes, not 1 byte. */
    const i2s_config_t config = {
        .mode = I2S_MODE_MASTER | I2S_MODE_TX,
        .sample_rate = WS_I2S_RATE,
        .bits_per_sample = 16,
        .communication_format = I2S_COMM_FORMAT_I2S | I2S_COMM_FORMAT_I2S_MSB,
        .channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT,
        .dma_buf_len = len / 4U,
        .dma_buf_count = 2,
    };
    err = i2s_driver_install(WS_I2S_PORT, &config, 0, NULL);
    if (err == ESP_OK) {
        installed = true;
        err = i2s_set_pin(WS_I2S_PORT, &pin_config);
    }
    if (err != ESP_OK) {
        if (installed) {
            if (i2s_driver_uninstall(WS_I2S_PORT) == ESP_OK) installed = false;
        }
        free(new_frame);
        faulted = true;
        release();
        return err;
    }
    free(frame);
    frame = new_frame;
    block_len = len;
    led_count = count;
    faulted = false;
    /* SDK starts cyclic DMA during install; keep it running on zero blocks. */
    release();
    return ESP_OK;
}

static esp_err_t write_block(void)
{
    size_t written = 0;
    TickType_t wait = pdMS_TO_TICKS(WS_I2S_WAIT_MS);
    if (!wait) wait = 1;
    const esp_err_t err = i2s_write(WS_I2S_PORT, frame, block_len, &written, wait);
    if (err != ESP_OK) return err;
    return written == block_len ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t ws2812_update(const ws2812_pixel_t *pixels, bool allow_recovery)
{
    (void)allow_recovery;
    if (!pixels) return ESP_ERR_INVALID_ARG;
    if (!acquire()) return ESP_ERR_INVALID_STATE;
    if (!installed || faulted) {
        release();
        return ESP_ERR_INVALID_STATE;
    }
    memset(frame, 0, block_len);
    size_t pos = 0;
    for (size_t i = 0; i < led_count; ++i) {
        for (size_t c = 0; c < 3U; ++c) {
            const uint8_t b = pixels[i].color[c];
            frame[pos++] = patterns[b >> 6];
            frame[pos++] = patterns[(b >> 4) & 3U];
            frame[pos++] = patterns[(b >> 2) & 3U];
            frame[pos++] = patterns[b & 3U];
        }
    }
    esp_err_t err = write_block();
    /* Flush two complete zero blocks. Unlike zero_dma_buffer(), this does
     * not blindly overwrite buffers currently assigned to DMA. Completion
     * and no-repeat semantics still depend on SDK cyclic DMA scheduling. */
    memset(frame, 0, block_len);
    if (err == ESP_OK) err = write_block();
    if (err == ESP_OK) err = write_block();
    if (err != ESP_OK) {
        (void)i2s_stop(WS_I2S_PORT);
        faulted = true;
    }
    release();
    return err;
}
