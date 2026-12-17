/*
 * Copyright 2025 NXP
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * FRDM-MCXA366 第一篇：板级初始化
 *   调试串口 LPUART2（115200-8-N-1）+ RGB LED + SW2/SW3 按键 + PLL 240 MHz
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
void BOARD_InitHardware(void)
{
    BOARD_InitBootPins();      /* 调试串口引脚 P2_2 / P2_3 */
    BOARD_InitLEDsPins();      /* P3_18 / P3_19 / P3_21 */
    BOARD_InitBUTTONsPins();   /* SW2 = P1_7, SW3 = P0_6 */

    BOARD_InitBootClocks();    /* BOARD_BootClockPLL240M(): 240 MHz */
    BOARD_InitDebugConsole();  /* LPUART2, 115200-8-N-1 */

    LED_RED_INIT(LOGIC_LED_OFF);
    LED_GREEN_INIT(LOGIC_LED_OFF);
    LED_BLUE_INIT(LOGIC_LED_OFF);
}
/*${function:end}*/
