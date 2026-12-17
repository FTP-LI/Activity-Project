/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * FRDM-MCXA366 第一篇测评示例：开发板上手与板载资源体验
 *   - LPUART2 调试串口，115200-8-N-1
 *   - RGB LED：RED=P3_18 / GREEN=P3_19 / BLUE=P3_21，低电平点亮
 *   - SW2=P1_7 切换 LED 模式，SW3=P0_6 按键计数
 */

#include <stdio.h>

#include "board.h"
#include "app.h"
#include "fsl_debug_console.h"

/* -------------------------------------------------------------------------- */
/* 应用参数                                                                     */
/* -------------------------------------------------------------------------- */
#define LOOP_MS            10U    /* 主循环节拍                    */
#define LED_STEP_MS        500U   /* 轮转模式下每 500 ms 换一种色  */
#define KEY_DEBOUNCE_CNT   3U     /* 连续 3 次一致（30 ms）才认账  */

typedef enum _led_mode
{
    LED_MODE_CYCLE = 0, /* 红 -> 绿 -> 蓝 轮转 */
    LED_MODE_RED,       /* 红常亮 */
    LED_MODE_GREEN,     /* 绿常亮 */
    LED_MODE_BLUE,      /* 蓝常亮 */
    LED_MODE_OFF,       /* 全灭 */
    LED_MODE_COUNT
} led_mode_t;

static const char *const kLedModeName[LED_MODE_COUNT] = {
    "cycle(R-G-B)", "red steady", "green steady", "blue steady", "all off",
};

typedef struct _key
{
    GPIO_Type *gpio;
    uint32_t pin;
    uint8_t stable; /* 1 = 当前处于按下状态 */
    uint8_t cnt;
} key_t;

static void Key_Init(key_t *key, GPIO_Type *gpio, uint32_t pin)
{
    key->gpio   = gpio;
    key->pin    = pin;
    key->stable = 0U;
    key->cnt    = 0U;
}

/* 返回 1 表示检测到一次“按下”；返回 0 表示无事件 */
static uint8_t Key_Scan(key_t *key)
{
    uint8_t raw = (GPIO_PinRead(key->gpio, key->pin) == 0U) ? 1U : 0U;

    if (raw == key->stable)
    {
        key->cnt = 0U;
        return 0U;
    }

    if (++key->cnt < KEY_DEBOUNCE_CNT)
    {
        return 0U;
    }

    key->cnt    = 0U;
    key->stable = raw;
    return raw;
}

static void Led_AllOff(void)
{
    LED_RED_OFF();
    LED_GREEN_OFF();
    LED_BLUE_OFF();
}

static void Led_Apply(led_mode_t mode, uint8_t phase)
{
    Led_AllOff();

    switch (mode)
    {
        case LED_MODE_CYCLE:
            if (phase == 0U)
            {
                LED_RED_ON();
            }
            else if (phase == 1U)
            {
                LED_GREEN_ON();
            }
            else
            {
                LED_BLUE_ON();
            }
            break;

        case LED_MODE_RED:
            LED_RED_ON();
            break;

        case LED_MODE_GREEN:
            LED_GREEN_ON();
            break;

        case LED_MODE_BLUE:
            LED_BLUE_ON();
            break;

        case LED_MODE_OFF:
        default:
            break;
    }
}

int main(void)
{
    key_t sw2;
    key_t sw3;
    led_mode_t mode = LED_MODE_CYCLE;
    uint8_t phase   = 0U;
    uint32_t tick   = 0U;
    uint32_t sw3Cnt = 0U;

    BOARD_InitHardware();

    Key_Init(&sw2, BOARD_SW2_GPIO, BOARD_SW2_GPIO_PIN);
    Key_Init(&sw3, BOARD_SW3_GPIO, BOARD_SW3_GPIO_PIN);
    Led_AllOff();

    PRINTF("\r\n");
    PRINTF("================================================\r\n");
    PRINTF(" FRDM-MCXA366 | Projtext1 board bring-up demo\r\n");
    PRINTF("================================================\r\n");
    PRINTF(" Core clock : %u Hz\r\n", (uint32_t)SystemCoreClock);
    PRINTF(" Debug UART : LPUART2, 115200-8-N-1\r\n");
    PRINTF(" RGB LED    : RED=P3_18 GREEN=P3_19 BLUE=P3_21 (active low)\r\n");
    PRINTF(" Keys       : SW2=P1_7 (change mode) SW3=P0_6 (counter)\r\n");
    PRINTF(" LED mode   : %s\r\n", kLedModeName[mode]);
    PRINTF("------------------------------------------------\r\n");

    Led_Apply(mode, phase);

    while (1)
    {
        if (Key_Scan(&sw2) != 0U)
        {
            mode  = (led_mode_t)(((uint32_t)mode + 1U) % (uint32_t)LED_MODE_COUNT);
            phase = 0U;
            tick  = 0U;
            Led_Apply(mode, phase);
            PRINTF("[SW2] LED mode -> %s\r\n", kLedModeName[mode]);
        }

        if (Key_Scan(&sw3) != 0U)
        {
            sw3Cnt++;
            PRINTF("[SW3] pressed, count = %u\r\n", (unsigned int)sw3Cnt);
        }

        tick += LOOP_MS;
        if (tick >= LED_STEP_MS)
        {
            tick = 0U;
            if (mode == LED_MODE_CYCLE)
            {
                phase = (uint8_t)((phase + 1U) % 3U);
                Led_Apply(mode, phase);
            }
        }

        SDK_DelayAtLeastUs(LOOP_MS * 1000U, SystemCoreClock);
    }
}
