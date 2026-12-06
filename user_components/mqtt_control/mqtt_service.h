/*
 * @FilePath: mqtt_service.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-04
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C"
{
#endif
  void mqtt_service_init(void);
  /* Runs on the existing Wi-Fi manager task, with no network calls. */
  void mqtt_service_reconcile(void);
  void mqtt_service_sta_lost(void);
  void mqtt_service_sta_ready(void);
  void mqtt_service_pause(bool pause);
  void mqtt_service_configured(bool enabled);
  const char *mqtt_service_status(void);
  const char *mqtt_service_error(void);
  bool mqtt_service_device_id(char out[24]);
#ifdef __cplusplus
}
#endif
