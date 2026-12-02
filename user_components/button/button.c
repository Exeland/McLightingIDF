/*
 * @FilePath: button.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include "button.h"

#define BTN_SET_CNT_SHORT(_cnt_) (_cnt_)

#define BTN_FLG_CNT (1 << 0)
#define BTN_FLG_LSTAT (1 << 1)
#define BTN_FLG_HLD (1 << 2)
#define BTN_FLG_RPT (1 << 3)

#define BTN_FLG_LSTAT_UP (0 << 1)
#define BTN_FLG_LSTAT_DWN (1 << 1)

#define LOC_STATE(_btn_) ((_btn_)->flgs & BTN_FLG_LSTAT)
#define IS_BTN_CNT(_btn_) ((_btn_)->flgs & BTN_FLG_CNT)
#define IS_BTN_HOLD(_btn_) ((_btn_)->flgs & BTN_FLG_HLD)
#define IS_BTN_RPT(_btn_) ((_btn_)->flgs & BTN_FLG_RPT)
#define SET_LSTATE_UP(_btn_)         \
  {                                  \
    (_btn_)->flgs &= ~BTN_FLG_LSTAT; \
  }
#define SET_LSTATE_DWN(_btn_)       \
  {                                 \
    (_btn_)->flgs |= BTN_FLG_LSTAT; \
  }
#define SET_FLG_CNT(_btn_)        \
  {                               \
    (_btn_)->flgs |= BTN_FLG_CNT; \
  }
#define SET_FLG_HOLD(_btn_)       \
  {                               \
    (_btn_)->flgs |= BTN_FLG_HLD; \
  }
#define SET_FLG_RPT(_btn_)        \
  {                               \
    (_btn_)->flgs |= BTN_FLG_RPT; \
  }
#define RESET_BTN_FLG(_btn_) \
  {                          \
    (_btn_)->flgs = 0;       \
  }

typedef struct
{
  t_butn_conf conf;
  uint16_t flgs;
  uint32_t lst_time;
  uint8_t cnt_s;
} butn_str;

static butn_str button_var[BOARD_BTNS_CNT];

void buttons_Reset(uint8_t btn)
{
  if ((btn > 0) && (btn <= BOARD_BTNS_CNT))
  {
    btn--;
    button_var[btn].cnt_s = 0;
    RESET_BTN_FLG(&button_var[btn]);
    if (button_pressed(btn + 1))
    {
      SET_LSTATE_DWN(&button_var[btn]);
    }
    else
    {
      SET_LSTATE_UP(&button_var[btn]);
    }
    button_var[btn].lst_time = buttons_get_time();
  }
}

void buttons_Scan(void)
{
  t_hmi_button hb;
  butn_str *btn;
  uint8_t i = 0;
  uint32_t time_delay;
  uint32_t time;

  for (i = 0; i < BOARD_BTNS_CNT; i++)
  {
    btn = &button_var[i];
    time = buttons_get_time();
    //
    if (btn->lst_time > time)
    {
      time_delay = btn->lst_time - time;
    }
    else
    {
      time_delay = time - btn->lst_time;
    }

    if (button_pressed(i + 1))
    { // Esli zazhata knopka
      //
      if (!IS_BTN_RPT(btn))
      {
        //
        switch (LOC_STATE(btn))
        {
        //
        case BTN_FLG_LSTAT_UP:
        {
          btn->lst_time = time; // Sohranim vremya
          SET_FLG_CNT(btn);     // Ustanovim flag podscheta nazhatij
          break;
        }

          //
        case BTN_FLG_LSTAT_DWN:
        {
          //
          if (time_delay > btn->conf.hold_tout)
          { // Dlinnoe nazhatie
            if (IS_BTN_HOLD(btn))
            {
              SET_FLG_RPT(btn);
            }
            else
            {
              SET_FLG_HOLD(btn);
            }

            btn->cnt_s = 0; //
            hb.parts.num = i + 1;
            hb.parts.state = KEY_LONG;
            button_send_Message(hb);
            btn->lst_time = time; // Sohranim vremya
          }
          break;
        }
        }
      }
      else
      {
        if (time_delay > btn->conf.repeat_tout)
        {
          btn->lst_time = time; // Sohranim vremya
          //
          hb.parts.num = i + 1;
          hb.parts.state = KEY_LONG;
          button_send_Message(hb);
        }
      }
      SET_LSTATE_DWN(btn); // Sohranim nyneshnee sostoyaniya
    }
    else
    {
      //
      if (IS_BTN_HOLD(btn))
      {
        //
        RESET_BTN_FLG(btn);
        btn->cnt_s = 0;
      }
      else
      {
        //
        switch (LOC_STATE(btn))
        {

        //   1
        case BTN_FLG_LSTAT_UP:
        {
          //
          if (IS_BTN_CNT(btn))
          {
            //
            if (time_delay > btn->conf.push_tout)
            {
              //
              if (btn->cnt_s > 0)
              {
                hb.parts.num = i + 1;
                hb.parts.state = btn->cnt_s;
                button_send_Message(hb);
                btn->cnt_s = 0;
                RESET_BTN_FLG(btn);
              }
              btn->lst_time = time;
              RESET_BTN_FLG(btn);
            }
          }
          else
          {
            btn->lst_time = time;
          }
          break;
        }
          //
        case BTN_FLG_LSTAT_DWN:
        {
          btn->lst_time = time;
          btn->cnt_s++;
          //
          if (btn->cnt_s >= btn->conf.click_max)
          {
            hb.parts.num = i + 1;
            hb.parts.state = btn->cnt_s;
            button_send_Message(hb);
            btn->cnt_s = 0;
            RESET_BTN_FLG(btn);
          }
          break;
        }
        }
      }
      SET_LSTATE_UP(btn);
    }
  }
}

void button_set_click_max(uint8_t n, uint8_t val)
{
  if (n)
  {
    button_var[n].conf.click_max = val;
  }
}

uint8_t button_get_click_max(uint8_t n)
{
  return (n != 0) ? button_var[n].conf.click_max : 0;
}

void button_set_push_tout(uint8_t n, uint32_t val)
{
  if (n)
  {
    button_var[n - 1].conf.push_tout = val;
  }
}

uint32_t button_get_push_tout(uint8_t n)
{
  return (n != 0) ? button_var[n - 1].conf.push_tout : 0;
}

void button_set_hold_tout(uint8_t n, uint32_t val)
{
  if (n)
  {
    button_var[n - 1].conf.hold_tout = val;
  }
}

uint32_t button_get_hold_tout(uint8_t n)
{
  return (n != 0) ? button_var[n - 1].conf.hold_tout : 0;
};

void button_set_repeat_tout(uint8_t n, uint32_t val)
{
  if (n)
  {
    button_var[n - 1].conf.repeat_tout = val;
  }
}

uint32_t button_get_repeat_tout(uint8_t n)
{
  return (n != 0) ? button_var[n - 1].conf.repeat_tout : 0;
}

void buttons_Init(void)
{
  uint8_t i;
  for (i = 0; i < BOARD_BTNS_CNT; i++)
  {
    button_var[i].conf.click_max = BTN_CLIK_CNT_MAX;
    button_var[i].conf.push_tout = BTN_PUSHE_DELAY;
    button_var[i].conf.hold_tout = BTN_HLD_DELAY;
    button_var[i].conf.repeat_tout = BTN_HLD_REPEAT;

    buttons_Reset(i);
  }
}
