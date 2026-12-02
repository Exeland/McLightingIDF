/*
 * led_animator.h
 *
 *  Created on: Jun 28, 2022
 *      Author: exeland
 */

#ifndef MAIN_LED_ANIMATOR_H_
#define MAIN_LED_ANIMATOR_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct{
  uint8_t         order;
  uint16_t        cnt;
  uint8_t         mode;
  uint32_t        color;
  uint8_t         speed;
  uint8_t         brght;
} t_led_anim_sett;

const char* led_animator_get_JSON_modes_names(void);

void led_animator_setmode(int mode);
void led_animator_setcolor(int r, int g, int b);
void led_animator_setbrightness(int br);
void led_animator_setspeed(int sp);

int led_animator_getmode(void);
void led_animator_getcolor(int *r, int *g, int *b);
int led_animator_getbrightness(void);
int led_animator_getspeed(void);

int led_animator_mode_count(void);

/* Task-context API; getters return the latest requested values. */
void led_animator_init(void);
bool led_animator_init_checked(void);

#ifdef __cplusplus
}
#endif

#endif /* MAIN_LED_ANIMATOR_H_ */
