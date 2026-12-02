/*
 * nvs_sync.h
 *
 *  Created on: Dec 16, 2021
 *      Author: exeland
 */

#ifndef WIFI_MANAGER_NVS_SYNC_H_INCLUDED
#define WIFI_MANAGER_NVS_SYNC_H_INCLUDED

#include <stdbool.h>
#include <freertos/FreeRTOS.h>
#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Task context only. Create/free must be coordinated with module lifecycle.
 * Do not externally delete tasks that own or are waiting on this mutex. */
esp_err_t nvs_sync_create(void);
/* Non-recursive mutex; false on timeout, not created, or recursive lock. */
bool nvs_sync_lock(TickType_t ticks_to_wait);
/* Only the owning task may unlock; invalid calls are ignored. */
void nvs_sync_unlock(void);
/* False when owned or when a task is attempting to acquire the mutex. */
bool nvs_sync_try_free(void);
/* Legacy API: no-op if the mutex is in use. */
void nvs_sync_free(void);

#ifdef __cplusplus
}
#endif
#endif /* WIFI_MANAGER_NVS_SYNC_H_INCLUDED */
