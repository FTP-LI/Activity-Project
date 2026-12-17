/*
 * Projtext5 —— 三个跑分，看硬件加速值不值
 *
 *   1) EDMA 搬内存 vs 软件 memcpy：跑 MB/s；
 *   2) MAU 算 sqrt/sin vs 软件 sqrtf/sinf：跑每千次周期数；
 *   3) 硬件 CRC32 vs 软件逐位 CRC32：跑周期数，并对比校验值是否一致。
 *
 * 计时全靠 DWT 的周期计数器，240 MHz 下 1 个周期 4.17 ns，比用 SysTick 掐秒准得多。
 */

#include <stdio.h>
#include <string.h>
#include <math.h>

#include "board.h"
#include "app.h"
#include "fsl_debug_console.h"
#include "fsl_edma.h"
#include "fsl_mau.h"
#include "fsl_crc.h"
#include "fsl_reset.h"

#define BUF_BYTES (16U * 1024U)
#define DMA_TIMES 100U
#define MAU_TIMES 1000U

static uint8_t s_src[BUF_BYTES];
static uint8_t s_dst[BUF_BYTES];

/* ---- 周期计数 ---- */

static void CycInit(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0U;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

static uint32_t Cyc(void)
{
    return DWT->CYCCNT;
}

static uint32_t Us(uint32_t cyc)
{
    return cyc / (SystemCoreClock / 1000000U);
}

/* ---- EDMA 搬内存 ---- */

static volatile bool s_dmaDone;
static edma_handle_t s_dma;

static void DmaCb(edma_handle_t *h, void *p, bool done, uint32_t tcds)
{
    (void)h;
    (void)p;
    (void)tcds;
    if (done)
    {
        s_dmaDone = true;
    }
}

static void DmaInit(void)
{
    edma_config_t cfg;

    RESET_ReleasePeripheralReset(kDMA0_RST_SHIFT_RSTn);
    EDMA_GetDefaultConfig(&cfg);
    EDMA_Init(DMA0, &cfg);
    EDMA_CreateHandle(&s_dma, DMA0, 0U);
    EDMA_SetCallback(&s_dma, DmaCb, NULL);
}

static void DmaCopy(uint32_t n)
{
    edma_transfer_config_t t;

    s_dmaDone = false;
    EDMA_PrepareTransfer(&t, s_src, 4U, s_dst, 4U, n, n, kEDMA_MemoryToMemory);
    EDMA_SubmitTransfer(&s_dma, &t);
    EDMA_TriggerChannelStart(DMA0, 0U);

    while (!s_dmaDone)
    {
    }
}

/* ---- CRC32（多项式 0x04C11DB7，反射，进出一致） ---- */

static uint32_t SwCrc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFU;
    uint32_t i, k;

    for (i = 0; i < n; i++)
    {
        c ^= p[i];
        for (k = 0U; k < 8U; k++)
        {
            c = (c >> 1) ^ (0xEDB88320U & (uint32_t)(-(int32_t)(c & 1U)));
        }
    }

    return ~c;
}

static uint32_t HwCrc32(const uint8_t *p, uint32_t n)
{
    crc_config_t cfg;

    CRC_GetDefaultConfig(&cfg);
    cfg.polynomial         = 0x04C11DB7U;
    cfg.seed               = 0xFFFFFFFFU;
    cfg.reflectIn          = true;
    cfg.reflectOut         = true;
    cfg.complementChecksum = true;
    cfg.crcBits            = kCrcBits32;
    cfg.crcResult          = kCrcFinalChecksum;
    CRC_Init(CRC0, &cfg);
    CRC_WriteData(CRC0, p, n);

    return CRC_Get32bitResult(CRC0);
}

/* ---- 打印 ---- */

static void PrintMbps(const char *tag, uint32_t bytes, uint32_t us)
{
    uint32_t mbps = (us == 0U) ? 0U : (bytes / us);

    PRINTF("%s bytes=%u us=%u  %u MB/s\r\n", tag, (unsigned int)bytes, (unsigned int)us, (unsigned int)mbps);
}

int main(void)
{
    uint32_t i;
    uint32_t t0;
    uint32_t cycDma, cycMem;
    uint32_t cycMauSqrt, cycSwSqrt;
    uint32_t cycMauSin, cycSwSin;
    uint32_t cycHwCrc, cycSwCrc;
    uint32_t hwCrc, swCrc;
    volatile float acc = 0.0f;

    BOARD_InitHardware();
    CycInit();

    for (i = 0U; i < BUF_BYTES; i++)
    {
        s_src[i] = (uint8_t)(i * 7U + 3U);
    }

    PRINTF("\r\n");
    PRINTF("=== Projtext5  DMA / MAU / CRC benchmark ===\r\n");
    PRINTF("core %u Hz, DWT cycle counter\r\n", (unsigned int)SystemCoreClock);
    PRINTF("buffer %u B, DMA rounds %u, MAU rounds %u\r\n",
           (unsigned int)BUF_BYTES, (unsigned int)DMA_TIMES, (unsigned int)MAU_TIMES);
    PRINTF("--------------------------------------------\r\n");

    /* 1) EDMA vs 软件 memcpy */
    DmaInit();
    t0 = Cyc();
    for (i = 0U; i < DMA_TIMES; i++)
    {
        DmaCopy(BUF_BYTES);
    }
    cycDma = Cyc() - t0;

    t0 = Cyc();
    for (i = 0U; i < DMA_TIMES; i++)
    {
        (void)memcpy(s_dst, s_src, BUF_BYTES);
    }
    cycMem = Cyc() - t0;

    PrintMbps("[DMA ]", BUF_BYTES * DMA_TIMES, Us(cycDma));
    PrintMbps("[MEM ]", BUF_BYTES * DMA_TIMES, Us(cycMem));
    PRINTF("       dma %u cyc/round, memcpy %u cyc/round\r\n",
           (unsigned int)(cycDma / DMA_TIMES), (unsigned int)(cycMem / DMA_TIMES));

    /* 2) MAU vs 软件 */
    {
        mau_config_t mc;

        MAU_GetDefaultConfig(&mc);
        MAU_Init(MAU0, &mc);

        t0 = Cyc();
        for (i = 0U; i < MAU_TIMES; i++)
        {
            acc = MAU_SqrtFloat(MAU0, (float)(i + 1U), kMAU_RES0);
        }
        cycMauSqrt = Cyc() - t0;

        t0 = Cyc();
        for (i = 0U; i < MAU_TIMES; i++)
        {
            acc = sqrtf((float)(i + 1U));
        }
        cycSwSqrt = Cyc() - t0;

        t0 = Cyc();
        for (i = 0U; i < MAU_TIMES; i++)
        {
            acc = MAU_SinPIXFloat(MAU0, (float)i / 100.0f, kMAU_RES0);
        }
        cycMauSin = Cyc() - t0;

        t0 = Cyc();
        for (i = 0U; i < MAU_TIMES; i++)
        {
            acc = sinf((float)i / 100.0f);
        }
        cycSwSin = Cyc() - t0;
    }

    PRINTF("[MAU ] sqrt: %u cyc/1000   sqrtf: %u cyc/1000\r\n",
           (unsigned int)cycMauSqrt, (unsigned int)cycSwSqrt);
    PRINTF("[MAU ] sin : %u cyc/1000   sinf : %u cyc/1000\r\n",
           (unsigned int)cycMauSin, (unsigned int)cycSwSin);

    /* 3) 硬件 CRC vs 软件 */
    t0 = Cyc();
    hwCrc = HwCrc32(s_src, BUF_BYTES);
    cycHwCrc = Cyc() - t0;

    t0 = Cyc();
    swCrc = SwCrc32(s_src, BUF_BYTES);
    cycSwCrc = Cyc() - t0;

    PRINTF("[CRC ] hw 0x%X in %u cyc\r\n", (unsigned int)hwCrc, (unsigned int)cycHwCrc);
    PRINTF("[CRC ] sw 0x%X in %u cyc\r\n", (unsigned int)swCrc, (unsigned int)cycSwCrc);
    PRINTF("[CRC ] %s\r\n", (hwCrc == swCrc) ? "hw == sw, config ok" : "hw != sw, check config");
    PRINTF("[CRC ] %u B per run, hw is %u x faster\r\n",
           (unsigned int)BUF_BYTES, (unsigned int)(cycSwCrc / ((cycHwCrc == 0U) ? 1U : cycHwCrc)));

    PRINTF("--------------------------------------------\r\n");
    PRINTF("done, |acc| x100 = %u\r\n", (unsigned int)((acc < 0.0f) ? (-acc * 100.0f) : (acc * 100.0f)));

    while (1)
    {
        SDK_DelayAtLeastUs(1000000U, SystemCoreClock);
    }
}
