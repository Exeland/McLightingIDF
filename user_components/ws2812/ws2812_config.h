/*
 * @FilePath: ws2812_config.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#ifndef WS2812_CONFIG_H_INCLUDED
#define WS2812_CONFIG_H_INCLUDED

#ifndef WS2812_MAX_LEDS
#define WS2812_MAX_LEDS 128
#endif
#ifndef WS2812_RESET_US
#define WS2812_RESET_US 300U
#endif
#ifndef WS2812_UART_TX_THRESHOLD
#define WS2812_UART_TX_THRESHOLD 96U
#endif
#ifndef WS2812_UART_TIMEOUT_US
#define WS2812_UART_TIMEOUT_US 200000U
#endif

#if WS2812_MAX_LEDS < 1 || WS2812_MAX_LEDS > 65535U
#error Invalid WS2812_MAX_LEDS
#endif
#if WS2812_RESET_US < 300U
#error RESET must be at least 300 us for this configuration
#endif
#if WS2812_UART_TX_THRESHOLD < 1 || WS2812_UART_TX_THRESHOLD >= 128
#error Invalid UART FIFO threshold
#endif
#if WS2812_UART_TIMEOUT_US <= (30U * WS2812_MAX_LEDS + 400U)
#error UART timeout too short for configured maximum frame
#endif
#endif
