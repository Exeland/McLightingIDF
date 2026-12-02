/*
 * button_conf.h
 *
 *  Created on: Dec 16, 2024
 *      Author: exeland
 */

#ifndef MAIN_BUTTON_CONF_H_
#define MAIN_BUTTON_CONF_H_

#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Keep original timing in scan ticks (including tick quantization). */
#define BOARD_BTNS_CNT   (1U)
#define BTN_CLIK_CNT_MAX (2U)
#define BTN_DELAY_SCAN   ((pdMS_TO_TICKS(30U) > 0) ? pdMS_TO_TICKS(30U) : 1)
#define BTN_PUSHE_DELAY  (5U * BTN_DELAY_SCAN)  /* nominal 150 ms */
#define BTN_HLD_DELAY    (33U * BTN_DELAY_SCAN) /* nominal 990 ms */
#define BTN_HLD_REPEAT   (5U * BTN_DELAY_SCAN)  /* nominal 150 ms */
#define buttons_get_time() ((uint32_t)xTaskGetTickCount())

/* t_hmi_button must be defined by button.h before including this config. */
extern bool button_pressed(uint8_t btn);
extern void button_send_Message(t_hmi_button state);

#endif /* MAIN_BUTTON_CONF_H_ */
