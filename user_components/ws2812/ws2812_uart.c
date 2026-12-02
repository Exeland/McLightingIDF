/* ws2812_uart.c — Exeland, 2025.
 * WS2812 UART1 / GPIO2, ESP8266 RTOS SDK v3.4.
 * 3.2 Mbaud, inverted 6N1: 0 -> HLLL, 1 -> HHLL.
 * Use SDK's per-port interrupt dispatcher, not its TX ring buffer.
 * No SDK UART1 driver may be installed concurrently. UART0 must use the
 * SDK dispatcher (or polling); do not change UART interrupt ownership
 * while WS2812 is running. */
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "rom/ets_sys.h"
#include "driver/uart.h"
#include "esp8266/uart_struct.h"
#include "esp8266/uart_register.h"
#include "ws2812.h"
#include "ws2812_config.h"
#include "ws2812_encode.h"

#define WS_UART_BAUD 3200000U
#define SYMBOLS_PER_LED 12U
#define UART_LAST_SYMBOL_US 4U

/* Single-core ESP8266: API calls are serialized by busy, IRQ state is
 * published with interrupts masked. ISR accesses DRAM data only. */
static bool busy;
static bool configured;
static bool faulted;
static bool isr_registered;
static uint16_t led_count;
static uint8_t *frame;
static size_t frame_len;
static int64_t next_frame_us;
static volatile size_t queued;
static volatile bool underrun;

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

/* Called with task interrupts masked or from the UART ISR. */
static void IRAM_ATTR fill_fifo(unsigned used)
{
    size_t pos = queued;
    unsigned room = used < UART_FIFO_LEN ? UART_FIFO_LEN - used : 0U;
    while (room && pos < frame_len) {
        uart1.fifo.rw_byte = frame[pos++];
        --room;
    }
    queued = pos;
}

static void IRAM_ATTR tx_isr(void *arg)
{
    (void)arg;
    /* UART1 only: do not touch UART0 or the shared interrupt mask. */
    uart1.int_clr.val = UART_INTR_MASK;
    if (queued >= frame_len) {
        uart1.int_ena.val = 0;
        return;
    }
    const unsigned used = uart1.status.txfifo_cnt;
    /* FIFO empty before all symbols were queued: conservatively reject
     * even if the last symbol might still be in the shifter. */
    if (used == 0U || used > UART_FIFO_LEN) {
        underrun = true;
        uart1.int_ena.val = 0;
        return;
    }
    fill_fifo(used);
    if (queued >= frame_len) uart1.int_ena.val = 0;
}

static void reset_tx(void)
{
    taskENTER_CRITICAL();
    uart1.int_ena.val = 0;
    uart1.int_clr.val = UART_INTR_MASK;
    uart1.conf0.txfifo_rst = 1;
    uart1.conf0.txfifo_rst = 0;
    uart1.int_clr.val = UART_INTR_MASK;
    queued = 0;
    underrun = false;
    taskEXIT_CRITICAL();
    /* FIFO reset may leave a symbol in the shifter. */
    ets_delay_us(UART_LAST_SYMBOL_US);
    next_frame_us = esp_timer_get_time() + WS2812_RESET_US;
}

static esp_err_t configure_uart(bool need_isr)
{
    const uart_config_t cfg = {
        .baud_rate = WS_UART_BAUD,
        .data_bits = UART_DATA_6_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .rx_flow_ctrl_thresh = 0,
    };
    uart_config_t config = cfg;
    esp_err_t err;
    uart1.int_ena.val = 0;
    if ((err = uart_param_config(UART_NUM_1, &config)) != ESP_OK ||
        (err = uart_set_hw_flow_ctrl(UART_NUM_1, UART_HW_FLOWCTRL_DISABLE, 0)) != ESP_OK ||
        (err = uart_set_line_inverse(UART_NUM_1, UART_INVERSE_TXD)) != ESP_OK) {
        return err;
    }
    if (need_isr && !isr_registered) {
        err = uart_isr_register(UART_NUM_1, tx_isr, NULL);
        if (err != ESP_OK) return err;
        isr_registered = true;
    }
    reset_tx();
    uart1.conf1.txfifo_empty_thrhd = WS2812_UART_TX_THRESHOLD;
    return ESP_OK;
}

esp_err_t ws2812_init(uint16_t count)
{
    if (!count || count > WS2812_MAX_LEDS) return ESP_ERR_INVALID_ARG;
    if (!acquire()) return ESP_ERR_INVALID_STATE;
    if (configured && !faulted && led_count == count) {
        release();
        return ESP_OK;
    }
    const size_t len = (size_t)count * SYMBOLS_PER_LED;
    uint8_t *new_frame = frame;
    if (!frame || len != frame_len) {
        new_frame = malloc(len);
        if (!new_frame) {
            release();
            return ESP_ERR_NO_MEM;
        }
    }
    esp_err_t err = configure_uart(len > UART_FIFO_LEN);
    if (err != ESP_OK) {
        if (new_frame != frame) free(new_frame);
        faulted = true;
        release();
        return err;
    }
    if (new_frame != frame) free(frame);
    frame = new_frame;
    frame_len = len;
    led_count = count;
    configured = true;
    faulted = false;
    release();
    return ESP_OK;
}

esp_err_t ws2812_update(const ws2812_pixel_t *pixels)
{
    if (!pixels) return ESP_ERR_INVALID_ARG;
    if (!acquire()) return ESP_ERR_INVALID_STATE;
    if (!configured || faulted) {
        release();
        return ESP_ERR_INVALID_STATE;
    }
    const int64_t now = esp_timer_get_time();
    if (now < next_frame_us) ets_delay_us((uint32_t)(next_frame_us - now));
    for (size_t i = 0; i < led_count; ++i) {
        for (size_t c = 0; c < 3U; ++c) {
            ws2812_encode_byte(pixels[i].color[c], frame + i * 12U + c * 4U);
        }
    }
    const int64_t deadline = esp_timer_get_time() + WS2812_UART_TIMEOUT_US;
    esp_err_t err = ESP_OK;
    taskENTER_CRITICAL();
    uart1.int_ena.val = 0;
    uart1.int_clr.val = UART_INTR_MASK;
    queued = 0;
    underrun = false;
    if (uart1.status.txfifo_cnt != 0U) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        /* <=10 LEDs fit entirely. The bounded critical section prevents
         * preemption during initial FIFO fill, not during the whole frame. */
        fill_fifo(0);
        if (queued < frame_len) {
            uart1.int_clr.val = UART_INTR_MASK;
            uart1.int_ena.val = UART_TXFIFO_EMPTY_INT_ENA_M;
        }
    }
    taskEXIT_CRITICAL();

    /* Wait for ISR to enqueue the last symbols. No SDK blocking TX API. */
    while (err == ESP_OK && queued < frame_len) {
        if (underrun) err = ESP_FAIL;
        else if (esp_timer_get_time() >= deadline) err = ESP_ERR_TIMEOUT;
        else vTaskDelay(1);
    }
    if (underrun) err = ESP_FAIL;
    /* FIFO empty is not shifter empty. Bounded short polling for tail. */
    const int64_t tail_start = esp_timer_get_time();
    while (err == ESP_OK && uart1.status.txfifo_cnt != 0U) {
        const int64_t t = esp_timer_get_time();
        if (t >= deadline) err = ESP_ERR_TIMEOUT;
        else if (t - tail_start >= 400) vTaskDelay(1);
        else ets_delay_us(1);
    }
    if (err == ESP_OK && esp_timer_get_time() >= deadline) err = ESP_ERR_TIMEOUT;
    if (err == ESP_OK) {
        ets_delay_us(UART_LAST_SYMBOL_US);
        next_frame_us = esp_timer_get_time() + WS2812_RESET_US;
    } else {
        reset_tx();
        faulted = true; /* Explicit init is required before another frame. */
    }
    release();
    return err;
}
