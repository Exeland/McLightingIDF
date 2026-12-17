/*
 * json_maker.h
 *
 *  Created on: Dec 22, 2021
 *      Author: exeland
 */

#ifndef JSON_MAKER_H_INCLUDED
#define JSON_MAKER_H_INCLUDED

#include <stdbool.h>
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C"
{
#endif

  /* Task context only. Hold the lock until the response is sent. */
  bool lock_json_buffer(TickType_t xTicksToWait);
  void unlock_json_buffer(void);

  /* Getters require the current task to hold the lock. Return NULL on error.
   * The result is valid until the next getter or unlock_json_buffer(). */
  char *get_sett_auth_json_data(void);
  char *get_sett_ap_json_data(void);
  char *get_sett_nw_json_data(void);
  char *get_sett_sys_json_data(void);

  char *get_state_json_data(void);
  char *get_info_json_data(void);
  char *get_discovery_json_data(void);

  /* Idempotent initialization; false if mutex creation fails. */
  bool json_maker_init(void);

#ifdef __cplusplus
}
#endif

#endif /* USER_COMPONENTS_JSON_MAKERJSON_MAKER_H_INCLUDED */
