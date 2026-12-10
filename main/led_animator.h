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
void led_animator_setpower(bool on);
bool led_animator_getpower(void);

enum {
    LED_CONTROL_POWER = 1u << 0, LED_CONTROL_BRIGHTNESS = 1u << 1,
    LED_CONTROL_COLOR = 1u << 2, LED_CONTROL_MODE = 1u << 3,
    LED_CONTROL_SPEED = 1u << 4
};
typedef struct {
    unsigned fields;
    int mode, color, speed, brightness;
    bool on;
} led_control_t;
/* A generation pointer, when supplied, is read under the same critical
 * section as the mutation. Its writers must use that critical section. */
bool led_animator_apply_control(const led_control_t *control,
                                const uint32_t *generation, uint32_t expected);
bool led_animator_applied_control(led_control_t *control);

int led_animator_getmode(void);
void led_animator_getcolor(int *r, int *g, int *b);
int led_animator_getbrightness(void);
int led_animator_getspeed(void);

int led_animator_mode_count(void);

#define LED_IDENTIFY_TIMEOUT_MS 30000U
#define LED_IDENTIFY_WAIT_MS 2000U

typedef enum {
    LED_IDENTIFY_NORMAL, LED_IDENTIFY_DARK, LED_IDENTIFY_SELECTED
} led_identify_mode_t;

typedef enum {
    LED_IDENTIFY_START, LED_IDENTIFY_SELECT, LED_IDENTIFY_BLACKOUT, LED_IDENTIFY_STOP
} led_identify_command_t;

typedef enum {
    LED_IDENTIFY_NONE, LED_IDENTIFY_OK, LED_IDENTIFY_INVALID_ARGUMENT,
    LED_IDENTIFY_INVALID_STATE, LED_IDENTIFY_CANCELLED, LED_IDENTIFY_FAILED,
    LED_IDENTIFY_BUSY, LED_IDENTIFY_PENDING
} led_identify_result_t;

typedef struct {
    led_identify_mode_t mode;
    uint16_t device_count;
    int index;
    uint8_t brightness;
    uint32_t remaining_ms;
    uint32_t pending_id;
    uint32_t last_id;
    led_identify_result_t last_result;
    bool output_valid;
} led_identify_info_t;

bool led_animator_identify_info(led_identify_info_t *info);
led_identify_result_t led_animator_identify(led_identify_command_t command,
                                            uint16_t index, uint8_t brightness,
                                            uint32_t *id);
/* Applied a committed LED count or colour order change: cancels an identify
 * session and rebuilds the animator (buffers, driver, FX) without a reboot.
 * False means the settings could not be applied to the running output. */
bool led_animator_configuration_changed(void);
void led_animator_suspend_output(bool suspend);
void led_animator_quiesce_output(void);

/* Task-context API; getters return the latest requested values. */
void led_animator_init(void);
bool led_animator_init_checked(void);

#ifdef __cplusplus
}
#endif

#endif /* MAIN_LED_ANIMATOR_H_ */
