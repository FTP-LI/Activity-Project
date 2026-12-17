/*
 * Projtext4 —— 看门狗与复位来源
 *
 * 程序卡死以后，能把它救回来的只有看门狗。但救回来之后怎么知道
 * “刚才是它救的”？答案是 CMC->SRS 这组标志位。
 *
 * 三件事：
 *   1) 上电先读 SRS，把这次复位是谁引起的打印出来；
 *   2) 正常跑的时候定时喂狗，SW2 可以停/开自动喂狗；
 *   3) SW3 故意进死循环，等看门狗把它咬回来（约 2 秒），复位后再看 SRS。
 */

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "app.h"
#include "fsl_debug_console.h"
#include "fsl_wwdt.h"

#define FEED_MS 500U /* 每 500 ms 喂一次，超时设 2 s */

/* 自测用：置 1 时开机 5 秒自动进死循环，验证完改回 0 */
#define AUTOTEST 0

static volatile uint32_t s_uptimeMs;
static volatile bool s_autoFeed = true;

/* 超时前先进警告中断，可以趁这个空隙存现场 */
void WWDT0_IRQHandler(void)
{
    uint32_t st = WWDT_GetStatusFlags(WWDT0);

    if (st & kWWDT_WarningFlag)
    {
        WWDT_ClearStatusFlags(WWDT0, kWWDT_WarningFlag);
    }
    if (st & kWWDT_TimeoutFlag)
    {
        WWDT_ClearStatusFlags(WWDT0, kWWDT_TimeoutFlag);
    }

    SDK_ISR_EXIT_BARRIER;
}

static void PrintResetSource(void)
{
    uint32_t srs = CMC->SRS;

    PRINTF("[SRS] 0x%X :", (unsigned int)srs);

    if (srs & CMC_SRS_POR_MASK)    PRINTF(" POR");
    if (srs & CMC_SRS_VD_MASK)     PRINTF(" VD");
    if (srs & CMC_SRS_WARM_MASK)   PRINTF(" WARM");
    if (srs & CMC_SRS_FATAL_MASK)  PRINTF(" FATAL");
    if (srs & CMC_SRS_PIN_MASK)    PRINTF(" PIN");
    if (srs & CMC_SRS_DAP_MASK)    PRINTF(" DAP");
    if (srs & CMC_SRS_LOCKUP_MASK) PRINTF(" LOCKUP");
    if (srs & CMC_SRS_SW_MASK)     PRINTF(" SW");
    if (srs & CMC_SRS_SCG_MASK)    PRINTF(" SCG");
    if (srs & CMC_SRS_WWDT0_MASK)  PRINTF(" WWDT0");
    if (srs & CMC_SRS_CDOG0_MASK)  PRINTF(" CDOG0");
    if (srs & CMC_SRS_LPACK_MASK)  PRINTF(" LPACK");
    if (srs & CMC_SRS_RSTACK_MASK) PRINTF(" RSTACK");
    if (srs & CMC_SRS_TAMPER_MASK) PRINTF(" TAMPER");

    PRINTF("\r\n");

    if (srs & CMC_SRS_WWDT0_MASK)
    {
        PRINTF("[SRS] last reset was WWDT timeout\r\n");
    }
    else if (srs & CMC_SRS_POR_MASK)
    {
        PRINTF("[SRS] cold boot after power-up\r\n");
    }
    else
    {
        PRINTF("[SRS] other reset source\r\n");
    }
}

static void WwdtFeed(void)
{
    WWDT0->FEED = 0xAAU; /* 两次写，顺序不能错 */
    WWDT0->FEED = 0x55U;
}

static void WwdtInit(uint32_t timeoutS)
{
    uint32_t f = CLOCK_GetWwdtClkFreq() / 4U;

    CLOCK_EnableClock(kCLOCK_GateWWDT0); /* 不先开时钟，读一下寄存器就总线异常 */
    (void)CLOCK_SetupFRO12MClocking();   /* CLK1M 的源头是 FRO12M，不打开计数器就不走 */

    WWDT0->TC      = f * timeoutS;
    WWDT0->MOD     = WWDT_MOD_WDEN_MASK | WWDT_MOD_WDRESET_MASK;
    WWDT0->WINDOW  = 0U;
    WWDT0->WARNINT = (f * timeoutS) / 4U;
    WwdtFeed();

    PRINTF("[WWDT] MOD=0x%X TC=0x%X TV=0x%X\r\n", (unsigned int)WWDT0->MOD,
           (unsigned int)WWDT0->TC, (unsigned int)WWDT0->TV);

    NVIC_EnableIRQ(WWDT0_IRQn);
}

int main(void)
{
    uint32_t tick = 0U;
    uint32_t feedTick = 0U;
    uint8_t sw2 = 0U, sw3 = 0U, n2 = 0U, n3 = 0U;

    BOARD_InitHardware();

    PRINTF("\r\n");
    PRINTF("=== Projtext4  watchdog & reset source ===\r\n");
    PRINTF("WWDT0 timeout 2 s, feed every %u ms\r\n", (unsigned int)FEED_MS);
    PRINTF("------------------------------------------\r\n");

    PrintResetSource();

    WwdtInit(2U);
    PRINTF("[OK ] WWDT armed\r\n");
    PRINTF("SW2: auto feed on/off   SW3: hang 2 s, watchdog resets\r\n");

    LED_GREEN_ON();

    while (1)
    {
        uint8_t r2 = (GPIO_PinRead(BOARD_SW2_GPIO, BOARD_SW2_GPIO_PIN) == 0U) ? 1U : 0U;
        uint8_t r3 = (GPIO_PinRead(BOARD_SW3_GPIO, BOARD_SW3_GPIO_PIN) == 0U) ? 1U : 0U;

        if (r2 != sw2)
        {
            if (++n2 >= 3U)
            {
                n2 = 0U;
                sw2 = r2;
                if (r2)
                {
                    s_autoFeed = s_autoFeed ? false : true;
                    PRINTF("[SW2] auto feed = %s\r\n", s_autoFeed ? "on" : "off");
                }
            }
        }
        else
        {
            n2 = 0U;
        }

        if (r3 != sw3)
        {
            if (++n3 >= 3U)
            {
                n3 = 0U;
                sw3 = r3;
                if (r3)
                {
                    /* 停在这里不喂狗 */
                    PRINTF("[SW3] hang at %u ms, wait ...\r\n", (unsigned int)s_uptimeMs);
                    LED_RED_ON();
                    while (1)
                    {
                    }
                }
            }
        }
        else
        {
            n3 = 0U;
        }

        if (s_autoFeed && (++feedTick >= (FEED_MS / 10U)))
        {
            feedTick = 0U;
            WwdtFeed(); /* 喂狗，计数器重新装满 */
        }

        s_uptimeMs += 10U;

#if AUTOTEST
        if (s_uptimeMs >= 5000U)
        {
            PRINTF("[AUTO] hang at %u ms\r\n", (unsigned int)s_uptimeMs);
            while (1)
            {
            }
        }
#endif

        if (++tick >= 100U)
        {
            tick = 0U;
            PRINTF("[%u s] alive, TV=%u, feed=%s\r\n", (unsigned int)(s_uptimeMs / 1000U),
                   (unsigned int)WWDT0->TV, s_autoFeed ? "on" : "off");
        }

        SDK_DelayAtLeastUs(10000U, SystemCoreClock);
    }
}
