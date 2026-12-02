/*
 * nvs_sync.c
 *
 *  Created on: Dec 16, 2021
 *      Author: exeland
 */

#include <stddef.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include "nvs_sync.h"

/* Single-core ESP8266: critical sections protect handle publication and pins.
 * A pin is held from before xSemaphoreTake until after xSemaphoreGive. */
static SemaphoreHandle_t nvs_sync_mutex = NULL;
static TaskHandle_t nvs_sync_owner = NULL;
static size_t nvs_sync_users = 0;

esp_err_t nvs_sync_create(void)
{
    SemaphoreHandle_t candidate;
    bool exists;

    taskENTER_CRITICAL();
    exists = (nvs_sync_mutex != NULL);
    taskEXIT_CRITICAL();
    if (exists) {
        return ESP_OK;
    }

    candidate = xSemaphoreCreateMutex();
    taskENTER_CRITICAL();
    if (nvs_sync_mutex == NULL && candidate != NULL) {
        nvs_sync_mutex = candidate;
        candidate = NULL;
    }
    exists = (nvs_sync_mutex != NULL);
    taskEXIT_CRITICAL();

    if (candidate != NULL) {
        vSemaphoreDelete(candidate);
    }
    return exists ? ESP_OK : ESP_ERR_NO_MEM;
}

bool nvs_sync_try_free(void)
{
    SemaphoreHandle_t mutex = NULL;
    bool idle;

    taskENTER_CRITICAL();
    idle = (nvs_sync_users == 0);
    if (idle) {
        mutex = nvs_sync_mutex;
        nvs_sync_mutex = NULL;
        nvs_sync_owner = NULL;
    }
    taskEXIT_CRITICAL();

    if (mutex != NULL) {
        vSemaphoreDelete(mutex);
    }
    return idle;
}

void nvs_sync_free(void)
{
    /* Preserve legacy void API. Never delete an in-use mutex. */
    (void)nvs_sync_try_free();
}

bool nvs_sync_lock(TickType_t ticks_to_wait)
{
    SemaphoreHandle_t mutex;
    TaskHandle_t current = xTaskGetCurrentTaskHandle();

    if (current == NULL) {
        return false;
    }
    taskENTER_CRITICAL();
    mutex = nvs_sync_mutex;
    if (mutex == NULL || nvs_sync_owner == current) {
        taskEXIT_CRITICAL();
        return false;
    }
    ++nvs_sync_users;
    taskEXIT_CRITICAL();

    if (xSemaphoreTake(mutex, ticks_to_wait) != pdTRUE) {
        taskENTER_CRITICAL();
        --nvs_sync_users;
        taskEXIT_CRITICAL();
        return false;
    }

    taskENTER_CRITICAL();
    nvs_sync_owner = current;
    taskEXIT_CRITICAL();
    return true;
}

void nvs_sync_unlock(void)
{
    SemaphoreHandle_t mutex;
    TaskHandle_t current = xTaskGetCurrentTaskHandle();

    taskENTER_CRITICAL();
    mutex = nvs_sync_mutex;
    if (mutex == NULL || current == NULL || nvs_sync_owner != current) {
        taskEXIT_CRITICAL();
        return;
    }
    nvs_sync_owner = NULL;
    taskEXIT_CRITICAL();

    /* Keep the pin until give completes, including a possible task switch. */
    if (xSemaphoreGive(mutex) == pdTRUE) {
        taskENTER_CRITICAL();
        --nvs_sync_users;
        taskEXIT_CRITICAL();
    } else {
        /* Unexpected RTOS failure: keep the mutex pinned, not deletable. */
        taskENTER_CRITICAL();
        nvs_sync_owner = current;
        taskEXIT_CRITICAL();
    }
}
