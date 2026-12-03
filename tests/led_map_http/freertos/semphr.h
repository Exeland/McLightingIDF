#ifndef LED_MAP_HTTP_SEMPHR_H
#define LED_MAP_HTTP_SEMPHR_H
#include "FreeRTOS.h"
typedef int *SemaphoreHandle_t;
#ifdef __cplusplus
extern "C" {
#endif
SemaphoreHandle_t xSemaphoreCreateBinary(void);
SemaphoreHandle_t xSemaphoreCreateMutex(void);
int xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks);
int xSemaphoreGive(SemaphoreHandle_t sem);
void vSemaphoreDelete(SemaphoreHandle_t sem);
#ifdef __cplusplus
}
#endif
#endif
