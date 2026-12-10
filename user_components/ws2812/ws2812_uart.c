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
#ifdef LED_UART_FIRST_FAULT_DIAGNOSTICS
#include "esp_heap_caps.h"
#include "esp_log.h"
#endif
#include "../../main/frame_timing.h"

#define WS_UART_BAUD 3200000U
#define SYMBOLS_PER_LED 12U
#define UART_LAST_SYMBOL_US 4U
#define RECOVERY_REARM_FRAMES 128U

/* Single-core ESP8266: API calls are serialized by busy, IRQ state is
 * published with interrupts masked. ISR accesses DRAM data only. */
static bool busy;
static bool configured;
static bool faulted;
static bool isr_registered;
static uint8_t frames_until_rearm;
static uint16_t led_count;
static uint8_t *frame;
static size_t frame_len;
static int64_t next_frame_us;
static volatile size_t queued;
static volatile bool underrun;

#ifdef LED_UART_FIRST_FAULT_DIAGNOSTICS
static struct {
    uint32_t frames, primary_underruns, attempts, recovered, recovery_failed, latched;
} diagnostics;

#define COUNT(event) (++diagnostics.event)

static void report_recovery(esp_err_t result)
{
    ESP_LOGI("led_uart_recovery",
             "result=0x%x frames=%u primary_underruns=%u attempts=%u recovered=%u recovery_failed=%u latched=%u",
             (unsigned)result, (unsigned)diagnostics.frames, (unsigned)diagnostics.primary_underruns,
             (unsigned)diagnostics.attempts, (unsigned)diagnostics.recovered,
             (unsigned)diagnostics.recovery_failed, (unsigned)diagnostics.latched);
}

typedef struct {
    uint32_t status, raw, enable;
    unsigned fifo;
} uart_regs_t;

static struct {
    bool valid;
    uart_regs_t regs;
} isr_fault;

static struct {
    const char *stage;
    esp_err_t error;
    int64_t elapsed_us;
    size_t queued, length, heap8;
    unsigned leds;
    bool busy, configured, faulted, underrun, isr_registered, has_isr_snapshot;
    uart_regs_t task, isr;
} first_fault;

static void capture_fault(esp_err_t error, const char *stage, int64_t start)
{
    taskENTER_CRITICAL();
    if (!first_fault.stage) {
        first_fault.elapsed_us = start < 0 ? -1 : esp_timer_get_time() - start;
        first_fault.task = (uart_regs_t){uart1.int_st.val, uart1.int_raw.val,
                                        uart1.int_ena.val, uart1.status.txfifo_cnt};
        first_fault.queued = queued;
        first_fault.length = frame_len;
        first_fault.leds = led_count;
        first_fault.busy = busy;
        first_fault.configured = configured;
        first_fault.faulted = faulted;
        first_fault.underrun = underrun;
        first_fault.isr_registered = isr_registered;
        first_fault.has_isr_snapshot = underrun && isr_fault.valid;
        if (first_fault.has_isr_snapshot) first_fault.isr = isr_fault.regs;
        first_fault.heap8 = heap_caps_get_free_size(MALLOC_CAP_8BIT);
        first_fault.error = error;
        first_fault.stage = stage;
    }
    taskEXIT_CRITICAL();
}

void ws2812_report_first_fault(unsigned mode)
{
    static bool reported;
    if (!first_fault.stage || reported) return;
    reported = true;
    const size_t remaining = first_fault.length - first_fault.queued;
    ESP_LOGE("led_uart_fault",
             "code=0x%x stage=%s elapsed_us=%ld leds=%u mode=%u queued=%u unqueued=%u heap8=%u busy=%u configured=%u faulted=%u isr_registered=%u underrun=%u completion=poll",
             (unsigned)first_fault.error, first_fault.stage, (long)first_fault.elapsed_us,
             first_fault.leds, mode, (unsigned)first_fault.queued, (unsigned)remaining,
             (unsigned)first_fault.heap8, first_fault.busy, first_fault.configured,
             first_fault.faulted, first_fault.isr_registered, first_fault.underrun);
    ESP_LOGE("led_uart_fault", "task fifo=%u int_st=0x%x int_raw=0x%x int_ena=0x%x",
             first_fault.task.fifo, (unsigned)first_fault.task.status,
             (unsigned)first_fault.task.raw, (unsigned)first_fault.task.enable);
    if (first_fault.has_isr_snapshot)
        ESP_LOGE("led_uart_fault", "isr fifo=%u int_st=0x%x int_raw=0x%x int_ena=0x%x",
                 first_fault.isr.fifo, (unsigned)first_fault.isr.status,
                 (unsigned)first_fault.isr.raw, (unsigned)first_fault.isr.enable);
}

#define FAULT_STAGE(value) fault_stage = (value)
#else
#define capture_fault(error, stage, start) ((void)0)
#define COUNT(event) ((void)0)
#define report_recovery(result) ((void)0)
#define FAULT_STAGE(value) ((void)0)
#endif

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
#ifdef LED_UART_FIRST_FAULT_DIAGNOSTICS
    const uint32_t irq_status = uart1.int_st.val;
    const uint32_t irq_raw = uart1.int_raw.val;
#endif
    /* UART1 only: do not touch UART0 or the shared interrupt mask. */
    if (queued >= frame_len) {
        uart1.int_ena.val = 0;
        uart1.int_clr.val = UART_INTR_MASK;
        return;
    }
    const unsigned used = uart1.status.txfifo_cnt;
    /* FIFO empty before all symbols were queued: conservatively reject
     * even if the last symbol might still be in the shifter. */
    if (used == 0U || used > UART_FIFO_LEN) {
#ifdef LED_UART_FIRST_FAULT_DIAGNOSTICS
        isr_fault.regs.status = irq_status;
        isr_fault.regs.raw = irq_raw;
        isr_fault.regs.enable = uart1.int_ena.val;
        isr_fault.regs.fifo = used;
        isr_fault.valid = true;
#endif
        underrun = true;
        uart1.int_ena.val = 0;
        uart1.int_clr.val = UART_INTR_MASK;
        return;
    }
    /* Refill above the threshold before acknowledging a continuing stream. */
    fill_fifo(used);
    if (queued >= frame_len) uart1.int_ena.val = 0;
    uart1.int_clr.val = UART_INTR_MASK;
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

static void latch_fault(void)
{
    if (!faulted) COUNT(latched);
    faulted = true;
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
        latch_fault();
        release();
        return err;
    }
    if (new_frame != frame) free(frame);
    frame = new_frame;
    frame_len = len;
    led_count = count;
    configured = true;
    frames_until_rearm = 0;
    faulted = false;
    release();
    return ESP_OK;
}

static void wait_reset_gap(void)
{
    const int64_t now = esp_timer_get_time();
    if (now < next_frame_us) ets_delay_us((uint32_t)(next_frame_us - now));
}

/* Caller holds busy; each attempt starts at symbol zero. */
static esp_err_t send_encoded(int64_t started_at, bool *fifo_underrun)
{
    const int64_t deadline = started_at + WS2812_UART_TIMEOUT_US;
    esp_err_t err = ESP_OK;
#ifdef LED_UART_FIRST_FAULT_DIAGNOSTICS
    const char *fault_stage = NULL;
    const int64_t fault_start = esp_timer_get_time();
#endif
    FRAME_TIMING_STAMP(tx_start);
    frame_timing_tx_start(tx_start);
    taskENTER_CRITICAL();
    uart1.int_ena.val = 0;
    uart1.int_clr.val = UART_INTR_MASK;
    queued = 0;
    underrun = false;
    if (uart1.status.txfifo_cnt != 0U) {
        FAULT_STAGE("fifo_at_start");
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

    FRAME_TIMING_STAMP(wait_start);
    /* Wait for ISR to enqueue the last symbols. No SDK blocking TX API. */
    while (err == ESP_OK && queued < frame_len) {
        if (underrun) err = ESP_FAIL;
        else if (esp_timer_get_time() >= deadline) {
            err = ESP_ERR_TIMEOUT;
            FAULT_STAGE("queue_timeout");
        }
        else vTaskDelay(1);
    }
    if (underrun) {
        err = ESP_FAIL;
        *fifo_underrun = true;
        FAULT_STAGE("isr_underrun");
    }
    /* FIFO empty is not shifter empty. Bounded short polling for tail. */
    const int64_t tail_start = esp_timer_get_time();
    while (err == ESP_OK && uart1.status.txfifo_cnt != 0U) {
        const int64_t t = esp_timer_get_time();
        if (t >= deadline) {
            err = ESP_ERR_TIMEOUT;
            FAULT_STAGE("drain_timeout");
        }
        else if (t - tail_start >= 400) vTaskDelay(1);
        else ets_delay_us(1);
    }
    if (err == ESP_OK && esp_timer_get_time() >= deadline) {
        err = ESP_ERR_TIMEOUT;
        FAULT_STAGE("final_deadline");
    }
    if (err == ESP_OK) {
        ets_delay_us(UART_LAST_SYMBOL_US);
        frame_timing_wait(wait_start);
        next_frame_us = esp_timer_get_time() + WS2812_RESET_US;
    } else {
        capture_fault(err, fault_stage, fault_start);
        reset_tx();
    }
    return err;
}

esp_err_t ws2812_update(const ws2812_pixel_t *pixels, bool allow_recovery)
{
    if (!pixels) {
        capture_fault(ESP_ERR_INVALID_ARG, "null_pixels", -1);
        return ESP_ERR_INVALID_ARG;
    }
    if (!acquire()) {
        capture_fault(ESP_ERR_INVALID_STATE, "busy", -1);
        return ESP_ERR_INVALID_STATE;
    }
    if (!configured || faulted) {
        capture_fault(ESP_ERR_INVALID_STATE, configured ? "latched" : "not_configured", -1);
        release();
        return ESP_ERR_INVALID_STATE;
    }
    wait_reset_gap();
    FRAME_TIMING_STAMP(encode_start);
    for (size_t i = 0; i < led_count; ++i) {
        for (size_t c = 0; c < 3U; ++c) {
            ws2812_encode_byte(pixels[i].color[c], frame + i * 12U + c * 4U);
        }
    }
    const int64_t encoded_at = esp_timer_get_time();
    frame_timing_encoded(encode_start, encoded_at);
    bool fifo_underrun = false;
    esp_err_t err = send_encoded(encoded_at, &fifo_underrun);
    if (err == ESP_OK) {
        COUNT(frames);
        if (frames_until_rearm) --frames_until_rearm;
    } else {
        if (fifo_underrun) COUNT(primary_underruns);
        if (fifo_underrun && allow_recovery && !frames_until_rearm) {
            frames_until_rearm = RECOVERY_REARM_FRAMES;
            COUNT(attempts);
            /* Reuse frame and the registered UART1 callback. */
            err = configure_uart(frame_len > UART_FIFO_LEN);
            if (err == ESP_OK) {
                wait_reset_gap();
                err = send_encoded(esp_timer_get_time(), &fifo_underrun);
            }
            if (err == ESP_OK) {
                COUNT(frames);
                COUNT(recovered);
            } else {
                COUNT(recovery_failed);
                latch_fault();
            }
            report_recovery(err);
        } else {
            latch_fault();
            report_recovery(err);
        }
    }
    release();
    return err;
}