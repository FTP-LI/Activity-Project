/*
 * Copyright 2025 NXP
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * FRDM-MCXA366 第二篇：板级初始化
 *   调试串口 LPUART2 + RGB LED + SW2/SW3 + I3C0(P1_8/P1_9) + SLCD(P0_12..P0_27) + PLL 240 MHz
 */
/*${header:start}*/
#include "pin_mux.h"
#include "fsl_clock.h"
#include "fsl_reset.h"
#include "board.h"
#include "app.h"
#include <stdbool.h>
/*${header:end}*/

/*${function:start}*/
/* SLCD 段输出 P01..P12 对应 LCD_P16..LCD_P27 */
const uint8_t slcd_lcd_gpio_seg_pin[] = {16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27};

/* COM0..COM3 对应 LCD_P28..LCD_P31，1/4 duty 下依次接相位 A/B/C/D */
void BOARD_SetSlcdBackPlanePhase(void)
{
    SLCD_SetBackPlanePhase(LCD, 28, kSLCD_PhaseAActivate);
    SLCD_SetBackPlanePhase(LCD, 29, kSLCD_PhaseBActivate);
    SLCD_SetBackPlanePhase(LCD, 30, kSLCD_PhaseCActivate);
    SLCD_SetBackPlanePhase(LCD, 31, kSLCD_PhaseDActivate);
}

void BOARD_InitHardware(void)
{
    /* SLCD 的时钟源是 16 kHz FRO，必须在 SLCD_Init 之前打开 */
    CLOCK_SetupFRO16KClocking(kCLKE_16K_COREMAIN);

    /* I3C0 功能时钟：FRO_HF_DIV / 16 = 11.25 MHz（FRO_HF 180 MHz） */
    CLOCK_AttachClk(kFRO_HF_DIV_to_I3C0FCLK);
    CLOCK_SetClockDiv(kCLOCK_DivI3C0_FCLK, 15U);

    BOARD_InitBootPins();      /* 调试串口引脚 P2_2 / P2_3 */
    BOARD_InitLEDsPins();      /* P3_18 / P3_19 / P3_21 */
    BOARD_InitBUTTONsPins();   /* SW2 = P1_7, SW3 = P0_6 */
    BOARD_InitI3CPins();       /* I3C0: P1_8 SDA, P1_9 SCL, P0_2 PUR */
    BOARD_InitSLCDPins();      /* SLCD: P0_12..P0_27, ALT9 */

    BOARD_InitBootClocks();    /* BOARD_BootClockPLL240M(): 240 MHz */
    BOARD_InitDebugConsole();  /* LPUART2, 115200-8-N-1 */

    RESET_ReleasePeripheralReset(kSLCD0_RST_SHIFT_RSTn);
    RESET_ReleasePeripheralReset(kI3C0_RST_SHIFT_RSTn);

    LED_RED_INIT(LOGIC_LED_OFF);
    LED_GREEN_INIT(LOGIC_LED_OFF);
    LED_BLUE_INIT(LOGIC_LED_OFF);
}
/*${function:end}*/
