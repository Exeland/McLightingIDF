#include <assert.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "mock_uart.h"

uart_dev_t uart1;
static unsigned allocations, frees, config_calls, registrations, tx_starts;
static unsigned irq_calls, critical_depth;
static int64_t now_us;
static bool config_fail;
static void (*irq_handler)(void *);
static void *irq_arg;

typedef enum { COMPLETE, STARVE, NO_INTERRUPT } injection_t;
static injection_t plan[2], outcome;
static size_t plan_length, plan_pos;
static bool transmitting;

static void *counted_malloc(size_t size)
{
    ++allocations;
    return malloc(size);
}

static void counted_free(void *ptr)
{
    if (ptr) ++frees;
    free(ptr);
}

#define malloc counted_malloc
#define free counted_free
#include "../../user_components/ws2812/ws2812_uart.c"
#undef malloc
#undef free

void enter_critical(void) { ++critical_depth; }

void exit_critical(void)
{
    assert(critical_depth);
    if (--critical_depth || !uart1.int_ena.val || transmitting) return;
    assert(queued == UART_FIFO_LEN);
    assert(now_us >= next_frame_us);
    assert(plan_pos < plan_length);
    outcome = plan[plan_pos++];
    transmitting = true;
    ++tx_starts;
}

void vTaskDelay(unsigned ticks)
{
    now_us += 100 * ticks;
    assert(transmitting);
    if (outcome == NO_INTERRUPT) return;
    uart1.status.txfifo_cnt = outcome == STARVE ? 0 : WS2812_UART_TX_THRESHOLD - 1;
    irq_handler(irq_arg);
    ++irq_calls;
    if (queued == frame_len || outcome == STARVE) {
        uart1.status.txfifo_cnt = 0;
        transmitting = false;
    }
}

void ets_delay_us(uint32_t us) { now_us += us; }
int64_t esp_timer_get_time(void) { return now_us; }

esp_err_t uart_param_config(unsigned port, uart_config_t *cfg)
{
    assert(port == UART_NUM_1 && cfg->baud_rate == WS_UART_BAUD);
    ++config_calls;
    transmitting = false;
    uart1.status.txfifo_cnt = 0;
    return config_fail ? ESP_FAIL : ESP_OK;
}

esp_err_t uart_set_hw_flow_ctrl(unsigned port, unsigned flow, unsigned threshold)
{
    assert(port == UART_NUM_1 && !flow && !threshold);
    return ESP_OK;
}

esp_err_t uart_set_line_inverse(unsigned port, unsigned mask)
{
    assert(port == UART_NUM_1 && mask == UART_INVERSE_TXD);
    return ESP_OK;
}

esp_err_t uart_isr_register(unsigned port, void (*fn)(void *), void *arg)
{
    assert(port == UART_NUM_1 && !registrations);
    ++registrations;
    irq_handler = fn;
    irq_arg = arg;
    return ESP_OK;
}

unsigned heap_caps_get_free_size(unsigned caps)
{
    assert(caps == MALLOC_CAP_8BIT);
    return 12345;
}

void mock_log(const char *tag, const char *format, ...)
{
    assert(tag && format);
}

static esp_err_t update(const ws2812_pixel_t *pixels, injection_t first, injection_t second,
                        size_t length)
{
    plan[0] = first;
    plan[1] = second;
    plan_length = length;
    plan_pos = 0;
    const esp_err_t err = ws2812_update(pixels, true);
    assert(plan_pos == plan_length);
    return err;
}

int main(void)
{
    ws2812_pixel_t pixels[WS2812_MAX_LEDS] = {{{1,2,3}}};
    const ws2812_pixel_t original = pixels[0];
    assert(ws2812_init(0) == ESP_ERR_INVALID_ARG);
    assert(ws2812_init(129) == ESP_ERR_INVALID_ARG);
    assert(ws2812_init(384) == ESP_ERR_INVALID_ARG);

    assert(ws2812_init(8) == ESP_OK && !registrations);
    assert(update(pixels, COMPLETE, COMPLETE, 0) == ESP_OK);
    assert(ws2812_init(WS2812_MAX_LEDS) == ESP_OK && allocations == 2 && frees == 1);
    assert(uart1.conf1.txfifo_empty_thrhd == WS2812_UART_TX_THRESHOLD);

    unsigned configs = config_calls;
    assert(update(pixels, COMPLETE, COMPLETE, 1) == ESP_OK && config_calls == configs);
    assert(update(pixels, STARVE, COMPLETE, 2) == ESP_OK);
    assert(config_calls == configs + 1 && allocations == 2 && registrations == 1);
    assert(!faulted && diagnostics.recovered == 1 && diagnostics.attempts == 1);
    assert(first_fault.error == ESP_FAIL && first_fault.underrun);
    assert(first_fault.queued == 128 && first_fault.length == WS2812_MAX_LEDS * SYMBOLS_PER_LED);
    assert(first_fault.has_isr_snapshot && first_fault.isr.fifo == 0);
    assert(!memcmp(&original, &pixels[0], sizeof original));

    assert(ws2812_update(NULL, true) == ESP_ERR_INVALID_ARG);
    assert(acquire());
    assert(ws2812_update(pixels, true) == ESP_ERR_INVALID_STATE);
    release();
    assert(diagnostics.attempts == 1 && config_calls == configs + 1);
    for (unsigned i = 0; i < RECOVERY_REARM_FRAMES - 1; ++i)
        assert(update(pixels, COMPLETE, COMPLETE, 1) == ESP_OK);
    assert(update(pixels, STARVE, COMPLETE, 1) == ESP_FAIL && faulted);
    assert(diagnostics.attempts == 1 && diagnostics.latched == 1);
    assert(ws2812_update(pixels, true) == ESP_ERR_INVALID_STATE && diagnostics.primary_underruns == 2);

    assert(ws2812_init(WS2812_MAX_LEDS) == ESP_OK && allocations == 2);
    assert(update(pixels, STARVE, COMPLETE, 2) == ESP_OK);
    for (unsigned i = 0; i < RECOVERY_REARM_FRAMES; ++i)
        assert(update(pixels, COMPLETE, COMPLETE, 1) == ESP_OK);
    assert(update(pixels, STARVE, STARVE, 2) == ESP_FAIL && faulted);
    assert(diagnostics.attempts == 3 && diagnostics.recovery_failed == 1);
    assert(ws2812_update(pixels, true) == ESP_ERR_INVALID_STATE && diagnostics.attempts == 3);

    assert(ws2812_init(WS2812_MAX_LEDS) == ESP_OK && allocations == 2);
    config_fail = true;
    assert(update(pixels, STARVE, COMPLETE, 1) == ESP_FAIL && faulted);
    assert(diagnostics.recovery_failed == 2 && diagnostics.attempts == 4);
    config_fail = false;
    assert(ws2812_init(WS2812_MAX_LEDS) == ESP_OK && allocations == 2);
    assert(update(pixels, NO_INTERRUPT, COMPLETE, 1) == ESP_ERR_TIMEOUT && faulted);
    assert(diagnostics.attempts == 4);
    assert(ws2812_init(WS2812_MAX_LEDS) == ESP_OK);
    plan[0] = STARVE;
    plan_length = 1;
    plan_pos = 0;
    assert(ws2812_update(pixels, false) == ESP_FAIL && faulted);
    assert(plan_pos == 1 && diagnostics.attempts == 4);
    assert(ws2812_init(8) == ESP_OK && allocations == 3 && frees == 2);
    assert(update(pixels, COMPLETE, COMPLETE, 0) == ESP_OK && !faulted);
    assert(ws2812_init(127) == ESP_OK);
    assert(update(pixels, COMPLETE, COMPLETE, 1) == ESP_OK);
    assert(registrations == 1 && irq_calls > tx_starts);
    printf("PASS UART recovery, reset gap, rate limit, error propagation, buffer reuse (threshold %u)\n",
           WS2812_UART_TX_THRESHOLD);
}
