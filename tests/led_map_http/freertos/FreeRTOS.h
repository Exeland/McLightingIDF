#ifndef LED_MAP_HTTP_FREERTOS_H
#define LED_MAP_HTTP_FREERTOS_H
#include <stdint.h>
typedef uint32_t TickType_t;
#define portTICK_PERIOD_MS 10U
#define configTICK_RATE_HZ (1000U / portTICK_PERIOD_MS)
#define pdMS_TO_TICKS(ms) ((TickType_t)((ms) / portTICK_PERIOD_MS))
#define portMAX_DELAY UINT32_MAX
#define pdPASS 1
#define tskIDLE_PRIORITY 0
#define pdTRUE 1
#endif
