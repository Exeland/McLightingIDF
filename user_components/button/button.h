/*
 * @FilePath: button.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */

#ifndef _BUTTON_H_
#define _BUTTON_H_

#ifdef __cplusplus
extern "C"
{
#endif

#define KEY_NONE (0x00)
#define KEY_CLICK (0x01)
#define KEY_DCLICK (0x02)
#define KEY_LONG (0xFF)

#define KEY_NUM_CNV(_num) ((t_hmi_button)(_num) << 8)
#define KEY_SET_VAL(_num, _state) ((t_hmi_button){.parts = {.num = _num, .state = _state}})

#define KEY_UP_NUM (1)
#define KEY_DWN_NUM (2)
#define KEY_RIGHT_NUM (3)
#define KEY_LEFT_NUM (4)
#define KEY_SEL_NUM (5)
#define KEY_MENU_NUM (6)

#define KEY1 (KEY_SET_VAL(1, KEY_NONE))
#define KEY1_LONG (KEY_SET_VAL(1, KEY_LONG))
#define KEY1_CLICK (KEY_SET_VAL(1, KEY_CLICK))
#define KEY1_DCLICK (KEY_SET_VAL(1, KEY_DCLICK))

#define KEY2 (KEY_SET_VAL(2, KEY_NONE))
#define KEY2_LONG (KEY_SET_VAL(2, KEY_LONG))
#define KEY2_CLICK (KEY_SET_VAL(2, KEY_CLICK))
#define KEY2_DCLICK (KEY_SET_VAL(2, KEY_DCLICK))

#define KEY3 (KEY_SET_VAL(3, KEY_NONE))
#define KEY3_LONG (KEY_SET_VAL(3, KEY_LONG))
#define KEY3_CLICK (KEY_SET_VAL(3, KEY_CLICK))
#define KEY3_DCLICK (KEY_SET_VAL(3, KEY_DCLICK))

#define KEY4 (KEY_SET_VAL(4, KEY_NONE))
#define KEY4_LONG (KEY_SET_VAL(4, KEY_LONG))
#define KEY4_CLICK (KEY_SET_VAL(4, KEY_CLICK))
#define KEY4_DCLICK (KEY_SET_VAL(4, KEY_DCLICK))

#define KEY_UP (KEY_SET_VAL(KEY_UP_NUM, KEY_NONE))
#define KEY_UP_LONG (KEY_SET_VAL(KEY_UP_NUM, KEY_LONG))
#define KEY_UP_CLICK (KEY_SET_VAL(KEY_UP_NUM, KEY_CLICK))
#define KEY_UP_DCLICK (KEY_SET_VAL(KEY_UP_NUM, KEY_DCLICK))

#define KEY_DWN (KEY_SET_VAL(KEY_DWN_NUM, KEY_NONE))
#define KEY_DWN_LONG (KEY_SET_VAL(KEY_DWN_NUM, KEY_LONG))
#define KEY_DWN_CLICK (KEY_SET_VAL(KEY_DWN_NUM, KEY_CLICK))
#define KEY_DWN_DCLICK (KEY_SET_VAL(KEY_DWN_NUM, KEY_DCLICK))

#define KEY_RIGHT (KEY_SET_VAL(KEY_RIGHT_NUM, KEY_NONE))
#define KEY_RIGHT_LONG (KEY_SET_VAL(KEY_RIGHT_NUM, KEY_LONG))
#define KEY_RIGHT_CLICK (KEY_SET_VAL(KEY_RIGHT_NUM, KEY_CLICK))
#define KEY_RIGHT_DCLICK (KEY_SET_VAL(KEY_RIGHT_NUM, KEY_DCLICK))

#define KEY_LEFT (KEY_SET_VAL(KEY_LEFT_NUM, KEY_NONE))
#define KEY_LEFT_LONG (KEY_SET_VAL(KEY_LEFT_NUM, KEY_LONG))
#define KEY_LEFT_CLICK (KEY_SET_VAL(KEY_LEFT_NUM, KEY_CLICK))
#define KEY_LEFT_DCLICK (KEY_SET_VAL(KEY_LEFT_NUM, KEY_DCLICK))

#define KEY_SEL (KEY_SET_VAL(KEY_SEL_NUM, KEY_NONE))
#define KEY_SEL_LONG (KEY_SET_VAL(KEY_SEL_NUM, KEY_LONG))
#define KEY_SEL_CLICK (KEY_SET_VAL(KEY_SEL_NUM, KEY_CLICK))
#define KEY_SEL_DCLICK (KEY_SET_VAL(KEY_SEL_NUM, KEY_DCLICK))

#define KEY_MENU (KEY_SET_VAL(KEY_MENU_NUM, KEY_NONE))
#define KEY_MENU_LONG (KEY_SET_VAL(KEY_MENU_NUM, KEY_LONG))
#define KEY_MENU_CLICK (KEY_SET_VAL(KEY_MENU_NUM, KEY_CLICK))
#define KEY_MENU_DCLICK (KEY_SET_VAL(KEY_MENU_NUM, KEY_DCLICK))

  typedef struct
  {
    uint8_t click_max;
    uint32_t push_tout;
    uint32_t hold_tout;
    uint32_t repeat_tout;
  } t_butn_conf;

  typedef union u_hmi_button
  {
    struct
    {
      uint8_t num;
      uint8_t state;
    } parts;
    uint16_t whole;
  } t_hmi_button;

#include "../../main/button_conf.h"

  void button_set_click_max(uint8_t n, uint8_t val);
  uint8_t button_get_click_max(uint8_t n);
  void button_set_push_tout(uint8_t n, uint32_t val);
  uint32_t button_get_push_tout(uint8_t n);
  void button_set_hold_tout(uint8_t n, uint32_t val);
  uint32_t button_get_hold_tout(uint8_t n);
  void button_set_repeat_tout(uint8_t n, uint32_t val);
  uint32_t button_get_repeat_tout(uint8_t n);

  void buttons_Reset(uint8_t btn);
  void buttons_Scan(void);
  void buttons_Init(void);

#ifdef __cplusplus
}
#endif

#endif /* BUTTON_BUTTON_H_ */
