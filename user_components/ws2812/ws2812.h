#ifndef WS2812_H_INCLUDED
#define WS2812_H_INCLUDED

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    uint8_t color[3];
} ws2812_pixel_t;

/* Task context only. A concurrent call returns ESP_ERR_INVALID_STATE.
 * UART1 (GPIO2), GPIO2 or I2S (GPIO3) is exclusively owned by this component.
 * count must be nonzero. A successful reinit replaces the configured count.
 * Backend-specific limits may be lower than WS2812_MAX_LEDS. */
esp_err_t ws2812_init(uint16_t count);

/* pixels contains at least count elements and remains valid until return.
 * UART/GPIO: ESP_OK means the last symbol has left the transmitter;
 * the next call enforces the reset interval. I2S is experimental. */
esp_err_t ws2812_update(const ws2812_pixel_t *pixels);

#ifdef __cplusplus
}
#endif
#endif /* WS2812_H_INCLUDED */
