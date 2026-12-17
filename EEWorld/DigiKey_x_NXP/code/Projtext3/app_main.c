/*
 * Projtext3 —— 两个温度源对打
 *
 * 板上有两颗能测温的东西：
 *   1) P3T1755，独立小传感器，挂在 I3C0 上；
 *   2) MCXA366 片内的温度二极管，走 ADC0 的 26 号通道。
 * 同一块板上、同一个屋里，两个读数的差主要来自芯片自热，正好拿来比。
 */

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "app.h"
#include "fsl_debug_console.h"
#include "fsl_i3c.h"
#include "fsl_p3t1755.h"
#include "fsl_lpadc.h"
#include "fsl_clock.h"
#include "fsl_reset.h"

/* ---------------- 片内温度：ADC0 通道 26 ---------------- */

#define SENSOR_ADDR 0x08U

#define TEMP_CH  26U
#define TEMP_CMD 1U

static volatile bool s_adcDone;
static volatile float s_adcTemp;

void ADC0_IRQHandler(void)
{
    lpadc_conv_result_t r;
    uint16_t vbe1 = 0U;
    uint16_t vbe8 = 0U;
    float a  = (float)FSL_FEATURE_LPADC_TEMP_PARAMETER_A;
    float b  = (float)FSL_FEATURE_LPADC_TEMP_PARAMETER_B;
    float al = (float)FSL_FEATURE_LPADC_TEMP_PARAMETER_ALPHA;

    /* 一次触发给两个结果：Vbe1 和 Vbe8，相减就是温差电压 */
    if (LPADC_GetConvResult(ADC0, &r))
    {
        vbe1 = r.convValue;
        if (LPADC_GetConvResult(ADC0, &r))
        {
            vbe8 = r.convValue;
            s_adcTemp = a * (al * ((float)vbe8 - (float)vbe1) /
                             ((float)vbe8 + al * ((float)vbe8 - (float)vbe1))) - b;
        }
    }

    s_adcDone = true;
    SDK_ISR_EXIT_BARRIER;
}

static float AdcTemp_Read(void)
{
    s_adcDone = false;
    LPADC_DoSoftwareTrigger(ADC0, 1U);
    while (!s_adcDone)
    {
    }
    return s_adcTemp;
}

static void AdcTemp_Init(void)
{
    lpadc_config_t cfg;
    lpadc_conv_command_config_t cmd;
    lpadc_conv_trigger_config_t trg;

    RESET_ReleasePeripheralReset(kADC0_RST_SHIFT_RSTn);
    CLOCK_AttachClk(kFRO_HF_to_ADC);
    CLOCK_SetClockDiv(kCLOCK_DivADC, 3U);

    LPADC_GetDefaultConfig(&cfg);
    cfg.enableAnalogPreliminary = true;
    cfg.referenceVoltageSource  = kLPADC_ReferenceVoltageAlt3;
    cfg.FIFOWatermark           = FSL_FEATURE_LPADC_TEMP_SENS_BUFFER_SIZE - 1U;
    LPADC_Init(ADC0, &cfg);
    LPADC_DoResetFIFO(ADC0);

    LPADC_SetOffsetValue(ADC0, 0x10U);
    LPADC_DoAutoCalibration(ADC0);

    LPADC_GetDefaultConvCommandConfig(&cmd);
    cmd.channelNumber            = TEMP_CH;
    cmd.sampleChannelMode        = kLPADC_SampleChannelSingleEndSideA;
    cmd.sampleTimeMode           = kLPADC_SampleTimeADCK131;
    cmd.hardwareAverageMode      = kLPADC_HardwareAverageCount128;
    cmd.loopCount                = FSL_FEATURE_LPADC_TEMP_SENS_BUFFER_SIZE - 1U;
    cmd.conversionResolutionMode = kLPADC_ConversionResolutionHigh;
    LPADC_SetConvCommandConfig(ADC0, TEMP_CMD, &cmd);

    LPADC_GetDefaultConvTriggerConfig(&trg);
    trg.targetCommandId = TEMP_CMD;
    LPADC_SetConvTriggerConfig(ADC0, 0U, &trg);

    LPADC_EnableInterrupts(ADC0, kLPADC_FIFOWatermarkInterruptEnable);
    EnableIRQ(ADC0_IRQn);

    /* 头一次不计入 */
    (void)AdcTemp_Read();
}

/* ---------------- P3T1755：I3C0 ---------------- */

#define I3C_TIMEOUT 100000000U

static volatile status_t s_status;
static volatile bool s_done;
static i3c_master_handle_t s_i3c;
static p3t1755_handle_t s_p3t;

static void I3C_Cb(I3C_Type *base, i3c_master_handle_t *h, status_t st, void *ud)
{
    (void)base;
    (void)h;
    (void)ud;
    if (st == kStatus_Success)
    {
        s_done = true;
    }
    s_status = st;
}

static status_t I3C_Xfer(uint8_t addr, uint32_t reg, uint8_t *buf, size_t n, bool read)
{
    i3c_master_transfer_t t;
    uint32_t to = 0U;

    memset(&t, 0, sizeof(t));
    t.slaveAddress   = addr;
    t.direction      = read ? kI3C_Read : kI3C_Write;
    t.busType        = kI3C_TypeI3CSdr;
    t.subaddress     = reg;
    t.subaddressSize = 1U;
    t.data           = buf;
    t.dataSize       = n;

    s_done   = false;
    s_status = kStatus_Success;

    if (I3C_MasterTransferNonBlocking(I3C0, &s_i3c, &t) != kStatus_Success)
    {
        return kStatus_Fail;
    }

    while (!s_done)
    {
        if ((s_status != kStatus_Success) || (++to > I3C_TIMEOUT))
        {
            break;
        }
    }

    return (to > I3C_TIMEOUT) ? kStatus_Timeout : s_status;
}

static status_t I3C_Write(uint8_t a, uint32_t r, uint8_t *d, size_t n)
{
    return I3C_Xfer(a, r, d, n, false);
}

static status_t I3C_Read(uint8_t a, uint32_t r, uint8_t *d, size_t n)
{
    return I3C_Xfer(a, r, d, n, true);
}

/* RSTDAA 清动态地址 -> SETDASA 指到 0x08 -> 写回地址 */
static status_t Sensor_SetAddr(void)
{
    i3c_master_transfer_t t;
    uint8_t b[1];
    status_t r;

    memset(&t, 0, sizeof(t));
    t.slaveAddress = 0x7EU;
    t.direction    = kI3C_Write;
    t.busType      = kI3C_TypeI3CSdr;
    t.data         = b;
    t.dataSize     = 1U;
    b[0]           = 0x06U; /* RSTDAA */
    r = I3C_MasterTransferBlocking(I3C0, &t);
    if (r != kStatus_Success)
    {
        return r;
    }

    memset(&t, 0, sizeof(t));
    t.slaveAddress = 0x7EU;
    t.direction    = kI3C_Write;
    t.busType      = kI3C_TypeI3CSdr;
    t.flags        = kI3C_TransferNoStopFlag;
    t.data         = b;
    t.dataSize     = 1U;
    b[0]           = 0x87U; /* SETDASA */
    r = I3C_MasterTransferBlocking(I3C0, &t);
    if (r != kStatus_Success)
    {
        return r;
    }

    memset(&t, 0, sizeof(t));
    t.slaveAddress = SENSOR_SLAVE_ADDR;
    t.direction    = kI3C_Write;
    t.busType      = kI3C_TypeI3CSdr;
    t.data         = b;
    t.dataSize     = 1U;
    b[0]           = (uint8_t)(SENSOR_ADDR << 1U);

    return I3C_MasterTransferBlocking(I3C0, &t);
}

static status_t Sensor_Init(void)
{
    i3c_master_config_t mc;
    i3c_master_transfer_callback_t cb;
    p3t1755_config_t pc;
    status_t r;

    I3C_MasterGetDefaultConfig(&mc);
    mc.baudRate_Hz.i2cBaud          = 400000U;
    mc.baudRate_Hz.i3cPushPullBaud  = 4000000U;
    mc.baudRate_Hz.i3cOpenDrainBaud = 1500000U;
    mc.enableOpenDrainStop          = false;
    mc.disableTimeout               = true;
    (void)I3C_MasterInit(I3C0, &mc, CLOCK_GetI3CFClkFreq());

    cb.slave2Master     = NULL;
    cb.ibiCallback      = NULL;
    cb.transferComplete = I3C_Cb;
    (void)I3C_MasterTransferCreateHandle(I3C0, &s_i3c, &cb, NULL);

    r = Sensor_SetAddr();
    if (r != kStatus_Success)
    {
        return r;
    }

    memset(&pc, 0, sizeof(pc));
    pc.writeTransfer = I3C_Write;
    pc.readTransfer  = I3C_Read;
    pc.sensorAddress = SENSOR_ADDR;
    pc.oneshotMode   = false;

    return P3T1755_Init(&s_p3t, &pc);
}

/* ---------------- 打印（精简版 PRINTF 没有 %f） ---------------- */

static void PrintCent(const char *prefix, int32_t v)
{
    int32_t i = v / 100;
    int32_t f = v % 100;

    if (v < 0)
    {
        i = -i;
        f = -f;
        PRINTF("%s-", prefix);
    }
    else
    {
        PRINTF("%s", prefix);
    }

    PRINTF("%d.", (int)i);
    PRINTF((f < 10) ? "0%d" : "%d", (int)f);
}

static void PrintSigned(int32_t v)
{
    if (v < 0)
    {
        PRINTF("-");
        v = -v;
    }
    else
    {
        PRINTF("+");
    }

    PRINTF("%d.", (int)(v / 100));
    PRINTF(((v % 100) < 10) ? "0%d" : "%d", (int)(v % 100));
}

/* ---------------- 统计 ---------------- */

static int32_t s_sumChip;
static int32_t s_sumP3t;
static int32_t s_minChip = 0x7FFFFFFF;
static int32_t s_maxChip = -0x7FFFFFFF;
static int32_t s_minP3t  = 0x7FFFFFFF;
static int32_t s_maxP3t  = -0x7FFFFFFF;
static int32_t s_minDiff = 0x7FFFFFFF;
static int32_t s_maxDiff = -0x7FFFFFFF;
static uint32_t s_cnt;
static uint32_t s_err;

int main(void)
{
    uint32_t tick = 0U;
    status_t ret;

    BOARD_InitHardware();

    PRINTF("\r\n");
    PRINTF("=== Projtext3  on-chip sensor vs P3T1755 ===\r\n");
    PRINTF("on-chip : ADC0 ch26, Vref Alt3, 16 bit, avg 128\r\n");
    PRINTF("P3T1755 : I3C0 P1_8/P1_9, dynamic addr 0x08\r\n");
    PRINTF("--------------------------------------------\r\n");

    AdcTemp_Init();
    PRINTF("[OK ] ADC0 temperature channel ready\r\n");

    ret = Sensor_Init();
    if (ret != kStatus_Success)
    {
        PRINTF("[ERR] P3T1755 init failed, code = %d\r\n", (int)ret);
    }
    else
    {
        PRINTF("[OK ] P3T1755 ready at 0x%X\r\n", (unsigned int)SENSOR_ADDR);
    }

    while (1)
    {
        if (++tick >= 50U) /* 500 ms 一次 */
        {
            float t;
            int32_t chip;
            int32_t p3t = 0;
            int32_t diff;
            uint32_t n;

            tick = 0U;

            t    = AdcTemp_Read();
            chip = (int32_t)(t * 100.0f + ((t >= 0.0f) ? 0.5f : -0.5f));

            if (ret == kStatus_Success)
            {
                double c;

                if (P3T1755_ReadTemperature(&s_p3t, &c) == kStatus_Success)
                {
                    p3t = (int32_t)(c * 100.0 + ((c >= 0.0) ? 0.5 : -0.5));
                }
                else
                {
                    s_err++;
                    p3t = s_sumP3t / (int32_t)((s_cnt != 0U) ? s_cnt : 1U);
                }
            }

            diff = chip - p3t;

            if (chip < s_minChip) s_minChip = chip;
            if (chip > s_maxChip) s_maxChip = chip;
            if (p3t < s_minP3t)   s_minP3t  = p3t;
            if (p3t > s_maxP3t)   s_maxP3t  = p3t;
            if (diff < s_minDiff) s_minDiff = diff;
            if (diff > s_maxDiff) s_maxDiff = diff;

            s_sumChip += chip;
            s_sumP3t += p3t;
            s_cnt++;

            PRINTF("#%u  chip=", (unsigned int)s_cnt);
            PrintCent("", chip);
            PrintCent("  p3t=", p3t);
            PRINTF("  d=");
            PrintSigned(diff);
            PRINTF("\r\n");

            /* 每 60 点（30 秒）汇总一行 */
            n = s_cnt / 60U;
            if ((n != 0U) && ((s_cnt % 60U) == 0U))
            {
                int32_t k = (int32_t)s_cnt;

                PrintCent("[SUM] chip avg=", s_sumChip / k);
                PrintCent(" (", s_minChip);
                PrintCent("~", s_maxChip);
                PrintCent(")  p3t avg=", s_sumP3t / k);
                PrintCent(" (", s_minP3t);
                PrintCent("~", s_maxP3t);
                PRINTF(")  d ");
                PrintSigned(s_minDiff);
                PRINTF("~");
                PrintSigned(s_maxDiff);
                PRINTF("  err=%u\r\n", (unsigned int)s_err);
            }
        }

        SDK_DelayAtLeastUs(10000U, SystemCoreClock);
    }
}
