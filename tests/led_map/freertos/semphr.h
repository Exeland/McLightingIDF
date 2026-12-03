#ifndef LED_MAP_TEST_SEMPHR_H
#define LED_MAP_TEST_SEMPHR_H

#include <pthread.h>
#include "FreeRTOS.h"

typedef pthread_mutex_t *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
int xSemaphoreTake(SemaphoreHandle_t mutex, TickType_t ticks);
int xSemaphoreGive(SemaphoreHandle_t mutex);

#endif
