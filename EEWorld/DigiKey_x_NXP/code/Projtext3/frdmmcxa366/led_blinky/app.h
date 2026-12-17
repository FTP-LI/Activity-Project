/*
 * Copyright 2025 NXP
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef _APP_H_
#define _APP_H_

#include <stdint.h>
#include "fsl_gpio.h"
#include "fsl_i3c.h"
#include "fsl_slcd.h"
#include "board.h"

/*******************************************************************************
 * Definitions
 ******************************************************************************/
/*${macro:start}*/
#define BOARD_LED_GPIO     BOARD_LED_RED_GPIO
#define BOARD_LED_GPIO_PIN BOARD_LED_RED_GPIO_PIN

/* I3C + P3T1755 */
#define EXAMPLE_MASTER             I3C0
#define I3C_MASTER_CLOCK_FREQUENCY CLOCK_GetI3CFClkFreq()
#define SENSOR_SLAVE_ADDR          0x48U

/* OD-6010 段码 LCD：6 位数字，1/4 duty，1/3 bias */
#define APP_SLCD_DUTY_CYCLE          kSLCD_1Div4DutyCycle
#define APP_SLCD_LOW_PIN_ENABLED     0xFFFF0000U
#define APP_SLCD_HIGH_PIN_ENABLED    0U
#define APP_SLCD_BACK_PANEL_LOW_PIN  0xF0000000U
#define APP_SLCD_BACK_PANEL_HIGH_PIN 0U
#define LCD                          LCD0
/*${macro:end}*/

/*******************************************************************************
 * Prototypes
 ******************************************************************************/
/*${prototype:start}*/
void BOARD_InitHardware(void);
void BOARD_SetSlcdBackPlanePhase(void);
extern const uint8_t slcd_lcd_gpio_seg_pin[];
/*${prototype:end}*/

#endif /* _APP_H_ */
