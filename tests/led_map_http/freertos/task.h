#ifndef LED_MAP_HTTP_TASK_H
#define LED_MAP_HTTP_TASK_H
#include "FreeRTOS.h"
#ifdef __cplusplus
extern "C" {
#endif
void taskENTER_CRITICAL(void);
void taskEXIT_CRITICAL(void);
TickType_t xTaskGetTickCount(void);
void vTaskDelay(TickType_t ticks);
void vTaskDelete(void *task);
int xTaskCreate(void (*entry)(void *), const char *name, unsigned stack,
                void *arg, unsigned priority, void *handle);
#ifdef __cplusplus
}
#endif
#endif
