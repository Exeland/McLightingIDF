/*
 * definitions.h
 *
 *  Created on: Oct 19, 2021
 *      Author: exeland
 */

#ifndef MAIN_DEFINITIONS_H_
#define MAIN_DEFINITIONS_H_

#include "driver/gpio.h"


#define GPIO_BUTTON_X GPIO_NUM_4

#define GPIO_LEDRGB_R GPIO_NUM_15
#define GPIO_LEDRGB_G GPIO_NUM_12
#define GPIO_LEDRGB_B GPIO_NUM_13

#if defined(GPIO_LEDRGB_R) && defined(GPIO_LEDRGB_G) && defined(GPIO_LEDRGB_B)
#define LEDRGB 1
#endif

#endif /* MAIN_DEFINITIONS_H_ */
