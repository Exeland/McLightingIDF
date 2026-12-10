#pragma once
#include <stdint.h>
#include "esp_err.h"

#define IRAM_ATTR
#define UART_NUM_1 1
#define UART_DATA_6_BITS 6
#define UART_PARITY_DISABLE 0
#define UART_STOP_BITS_1 1
#define UART_HW_FLOWCTRL_DISABLE 0
#define UART_INVERSE_TXD 1
#define UART_FIFO_LEN 128U
#define UART_INTR_MASK 0xffffffffU
#define UART_TXFIFO_EMPTY_INT_ENA_M 2U
#define MALLOC_CAP_8BIT 1

typedef struct {
    unsigned baud_rate, data_bits, parity, stop_bits, flow_ctrl, rx_flow_ctrl_thresh;
} uart_config_t;

typedef struct {
    struct { unsigned val; } int_st, int_raw, int_clr, int_ena;
    struct { unsigned txfifo_cnt; } status;
    struct { unsigned rw_byte; } fifo;
    struct { unsigned txfifo_rst; } conf0;
    struct { unsigned txfifo_empty_thrhd; } conf1;
} uart_dev_t;

extern uart_dev_t uart1;
void enter_critical(void);
void exit_critical(void);
#define taskENTER_CRITICAL() enter_critical()
#define taskEXIT_CRITICAL() exit_critical()
void vTaskDelay(unsigned ticks);
void ets_delay_us(uint32_t us);
int64_t esp_timer_get_time(void);
esp_err_t uart_param_config(unsigned port, uart_config_t *config);
esp_err_t uart_set_hw_flow_ctrl(unsigned port, unsigned flow, unsigned threshold);
esp_err_t uart_set_line_inverse(unsigned port, unsigned mask);
esp_err_t uart_isr_register(unsigned port, void (*fn)(void *), void *arg);
unsigned heap_caps_get_free_size(unsigned caps);
void mock_log(const char *tag, const char *format, ...);
#define ESP_LOGE(...) mock_log(__VA_ARGS__)
#define ESP_LOGI(...) mock_log(__VA_ARGS__)
