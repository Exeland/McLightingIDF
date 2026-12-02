/*
 * @FilePath: ota_http_updater.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */

#ifndef OTA_HTTP_UPDATER_H_INCLUDED
#define OTA_HTTP_UPDATER_H_INCLUDED

#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Task context only. A successful start reserves the single OTA session
 * for the calling task until finish, abort or a write error. Do not delete
 * that task during the session. All application OTA writes must use this API. */
void CheckOTAUpdate(void); /* Read-only startup diagnostics; existing API. */
esp_err_t ota_http_updater_start(size_t image_size);
esp_err_t ota_http_updater_write(const void *data, size_t size);
esp_err_t ota_http_updater_finish(void);
esp_err_t ota_http_updater_abort(void);

#ifdef __cplusplus
}
#endif
#endif
