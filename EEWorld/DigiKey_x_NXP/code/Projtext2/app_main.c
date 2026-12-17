/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * FRDM-MCXA366 第二篇测评示例：基于板载资源的温度监测小应用
 *   - P3T1755 板载温度传感器（I3C0：P1_8 = SDA, P1_9 = SCL）
 *   - OD-6010 段码 LCD：显示当前 / 最高 / 最低温度与上限阈值
 *   - RGB LED：绿=正常，红=超上限，蓝=低于下限
 *   - SW2：切换显示页；SW3：上限阈值 25.0~35.0 摄氏度，步进 1 摄氏度
 *   - LPUART2：115200-8-N-1，同步打印采样数据
 */

#include <stdio.h>
#include <string.h>
#include <assert.h>

#include "board.h"
#include "app.h"
#include "fsl_debug_console.h"
#include "fsl_i3c.h"
#include "fsl_p3t1755.h"
#include "fsl_slcd.h"

/* -------------------------------------------------------------------------- */
/* 应用参数                                                                     */
/* -------------------------------------------------------------------------- */
#define LOOP_MS            10U    /* 主循环节拍                    */
#define SAMPLE_TICKS       50U    /* 50 x 10 ms = 500 ms 采样一次  */
#define KEY_DEBOUNCE_CNT   3U     /* 连续 3 次一致（30 ms）才认账  */

#define TEMP_LOW_TENTHS    180L   /* 下限 18.0 摄氏度：低于则亮蓝灯 */
#define TEMP_LIMIT_MIN     250L   /* 上限可调下限 25.0 摄氏度       */
#define TEMP_LIMIT_MAX     350L   /* 上限可调上限 35.0 摄氏度       */
#define TEMP_LIMIT_STEP    10L    /* 每次 +1.0 摄氏度               */
#define TEMP_LIMIT_DEFAULT 280L   /* 默认上限 28.0 摄氏度：室温略高时直接触发红灯 */

/* I3C 传感器参数，与 SDK master_read_sensor_p3t1755 例程保持一致 */
#define I3C_TIME_OUT_INDEX      100000000U
#define I3C_BROADCAST_ADDR      0x7EU
#define SENSOR_ADDR             0x08U
#define CCC_RSTDAA              0x06U
#define CCC_SETDASA             0x87U

#define EXAMPLE_I2C_BAUDRATE    400000U
#define EXAMPLE_I3C_OD_BAUDRATE 1500000U
#define EXAMPLE_I3C_PP_BAUDRATE 4000000U

/* -------------------------------------------------------------------------- */
/* 全局状态                                                                     */
/* -------------------------------------------------------------------------- */
typedef enum _page
{
    PAGE_CUR = 0, /* 当前温度 */
    PAGE_MAX,     /* 最高温度 */
    PAGE_MIN,     /* 最低温度 */
    PAGE_LIMIT,   /* 上限阈值 */
    PAGE_COUNT
} page_t;

typedef struct _key
{
    GPIO_Type *gpio;
    uint32_t pin;
    uint8_t stable; /* 1 = 当前处于按下状态 */
    uint8_t cnt;
} key_t;

static volatile status_t g_completionStatus;
static volatile bool g_masterCompletionFlag;
static i3c_master_handle_t g_i3cHandle;
static p3t1755_handle_t g_p3t1755Handle;

static int32_t s_curTenths       = 0;
static int32_t s_maxTenths       = 0;
static int32_t s_minTenths       = 0;
static int32_t s_highLimitTenths = TEMP_LIMIT_DEFAULT;
static bool s_haveSample         = false;
static page_t s_page             = PAGE_CUR;

/* 段码 LCD 不做整屏重刷，只在“要显示的值真的变了”时更新，避免肉眼可见的闪烁 */
static int32_t s_shownValue = 0x7FFFFFFFL;
static page_t s_shownPage   = PAGE_COUNT;
static bool s_shownValid    = false;

static const char *const kPageName[PAGE_COUNT] = {"CUR", "MAX", "MIN", "LIMIT"};

/* 连续运行统计：开机秒数与有效采样次数，串口每行都带上，方便直接抄成数据表 */
static uint32_t s_uptimeSecs  = 0U;
static uint32_t s_sampleCount = 0U;
static uint32_t s_readErrors  = 0U;

/* 记录最高/最低温度出现的时刻（开机第几秒），连续运行报告里直接引用 */
static uint32_t s_maxUptimeSecs = 0U;
static uint32_t s_minUptimeSecs = 0U;

/* LED 当前状态，只在状态切换时打印一行，避免串口被刷屏 */
typedef enum _led_state
{
    LED_STATE_OFF = 0,
    LED_STATE_GREEN,
    LED_STATE_RED,
    LED_STATE_BLUE,
    LED_STATE_COUNT
} led_state_t;

static led_state_t s_ledState = LED_STATE_OFF;

static const char *const kLedStateName[LED_STATE_COUNT] = {"OFF", "GREEN", "RED", "BLUE"};


/* -------------------------------------------------------------------------- */
/* 按键                                                                         */
/* -------------------------------------------------------------------------- */
static void Key_Init(key_t *key, GPIO_Type *gpio, uint32_t pin)
{
    key->gpio   = gpio;
    key->pin    = pin;
    key->stable = 0U;
    key->cnt    = 0U;
}

/* 返回 1 表示检测到一次“按下”，返回 0 表示无事件 */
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

/* -------------------------------------------------------------------------- */
/* 段码 LCD                                                                     */
/* -------------------------------------------------------------------------- */
/*
 * OD-6010 是纯段码屏：没有帧缓存，也没有“坐标”，每个笔段都固定挂在
 * “某根段引脚 + 某个背板相位”上。所以“把整屏显示转 180°”没法靠配置寄存器
 * 完成，只能由软件自己做映射。这里分三步：
 *
 *   1) 逻辑层：第 1 位在最左，每位的 A..G 按“正立 7 段”定义，先画进 s_fb；
 *   2) 映射层：按 s_lcdSegFlip180 / s_lcdSegMirrorX / s_lcdPosMirror 把逻辑的
 *              “位 + 笔段”换算成面板上真实的“位 + 笔段”（本板笔段整体转了 180°）；
 *   3) 刷屏层：把物理笔段折算成 12 根段引脚各自的相位掩码，一次性写 WF8B。
 *
 * 这样拆开之后，画内容的代码（Slcd_ShowValue 等）完全不用关心旋转；
 * 每根段引脚只写一次，也不会出现“先灭后亮”的中间态。
 */

#define LCD_POS_COUNT 6  /* OD-6010：6 位数字 */
#define LCD_PIN_COUNT 12 /* 每位 2 根段引脚：A/B/C/D 一根，DP/F/G/E 一根 */

/* 逻辑位置，0 基，第 1 位在最左 */
#define POS_SIGN  0 /* 页标 H / L / S，或温度的负号 */
#define POS_TENS  1 /* 十位              */
#define POS_ONES  2 /* 个位，右侧带小数点 */
#define POS_TENTH 3 /* 十分位            */
#define POS_UNIT  4 /* 摄氏度符号 C      */

/* 逻辑笔段：bit0 = A（上）, bit1 = B（右上）, bit2 = C（右下）,
 *           bit3 = D（下）, bit4 = E（左下）, bit5 = F（左上）, bit6 = G（中） */
#define SEG_A 0x01U
#define SEG_B 0x02U
#define SEG_C 0x04U
#define SEG_D 0x08U
#define SEG_E 0x10U
#define SEG_F 0x20U
#define SEG_G 0x40U

/* 面板物理接线（对应 SDK components/slcd_engine/OD-6010/OD-6010.c）：
 *   第 m 位（0 基）占段引脚 2m+1 与 2m+2；
 *   奇数引脚：A/B/C/D 依次落在相位 A/B/C/D；
 *   偶数引脚：DP/F/G/E 依次落在相位 A/B/C/D。
 */
#define LCD_PIN_ODD(m)  ((uint32_t)((m) * 2U + 1U))
#define LCD_PIN_EVEN(m) ((uint32_t)((m) * 2U + 2U))

#define LCD_PHASE_A_BIT 0x01U
#define LCD_PHASE_B_BIT 0x02U
#define LCD_PHASE_C_BIT 0x04U
#define LCD_PHASE_D_BIT 0x08U

/* 逻辑帧缓存：每位的 7 段掩码 + 该位“右侧”的小数点 */
typedef struct _lcd_fb
{
    uint8_t seg[LCD_POS_COUNT];
    uint8_t dp[LCD_POS_COUNT];
} lcd_fb_t;

/*
 * 本板 LCD 的实际朝向（用 6 位固定图案“123456”逐段标定出来的）：
 *   - 位序正常：第 1 位就在最左，不需要镜像位序；
 *   - 但每位的 7 个笔段整体转了 180°：A 在最下、D 在最上，B 在左下、E 在右上，
 *     C 在左上、F 在右下。直接按标准字形点，屏幕上每个字都是倒的
 *     （“3”看着像 E、“4”看着像 h、“6”看着像 9）；
 *   - 小数点电极没有跟着转，仍在每格右下角。
 *
 * 所以补偿只需要“笔段 180°”一项：A<->D、B<->E、C<->F，中间那段 G 落在自己身上。
 * 另外两个开关留着，换屏或换装法时能表达其余三种朝向，不用改算法：
 *   SegFlip180  SegMirrorX  PosMirror
 *      0            0          0     -> 标准正装（SDK 假设的理想接法）
 *      1            0          0     -> 本板：笔段转了 180°，位序正常
 *      1            1          1     -> 整体转 180°
 *      0            1          0     -> 左右镜像
 */
static bool s_lcdSegFlip180 = true;  /* 笔段 180°：A<->D、B<->E、C<->F */
static bool s_lcdSegMirrorX = false; /* 笔段左右镜像：B<->F、C<->E */
static bool s_lcdPosMirror   = false;/* 位序镜像：第 1 位 <-> 第 6 位 */

static lcd_fb_t s_fb;

/* 0~9 的 7 段字形 */
static const uint8_t kGlyphDigit[10] = {
    (uint8_t)(SEG_A | SEG_B | SEG_C | SEG_D | SEG_E | SEG_F),         /* 0 */
    (uint8_t)(SEG_B | SEG_C),                                         /* 1 */
    (uint8_t)(SEG_A | SEG_B | SEG_D | SEG_E | SEG_G),                 /* 2 */
    (uint8_t)(SEG_A | SEG_B | SEG_C | SEG_D | SEG_G),                 /* 3 */
    (uint8_t)(SEG_B | SEG_C | SEG_F | SEG_G),                         /* 4 */
    (uint8_t)(SEG_A | SEG_C | SEG_D | SEG_F | SEG_G),                 /* 5 */
    (uint8_t)(SEG_A | SEG_C | SEG_D | SEG_E | SEG_F | SEG_G),         /* 6 */
    (uint8_t)(SEG_A | SEG_B | SEG_C),                                 /* 7 */
    (uint8_t)(SEG_A | SEG_B | SEG_C | SEG_D | SEG_E | SEG_F | SEG_G), /* 8 */
    (uint8_t)(SEG_A | SEG_B | SEG_C | SEG_D | SEG_F | SEG_G),         /* 9 */
};

/* 7 段拼得出来的大写字母；拼不出来的（D/M/K/R/T/V/W/X/Y/Z…）不列，遇到就留空 */
typedef struct _lcd_letter
{
    int8_t letter;
    uint8_t segs;
} lcd_letter_t;

static const lcd_letter_t kGlyphLetter[] = {
    {'C', (uint8_t)(SEG_A | SEG_D | SEG_E | SEG_F)},
    {'H', (uint8_t)(SEG_B | SEG_C | SEG_E | SEG_F | SEG_G)},
    {'L', (uint8_t)(SEG_D | SEG_E | SEG_F)},
    {'S', (uint8_t)(SEG_A | SEG_C | SEG_D | SEG_F | SEG_G)},
};

/* ---- 映射层：逻辑 -> 物理 ------------------------------------------------ */

/* 位序镜像：on 时第 0 位与第 5 位互换（本板不需要） */
static int32_t Lcd_MapPos(int32_t pos)
{
    if (s_lcdPosMirror)
    {
        return ((int32_t)LCD_POS_COUNT - 1 - pos);
    }

    return pos;
}

/* 笔段 180°：A<->D（上下）、B<->E（左下与右上）、C<->F（左上与右下），G 落到自己身上 */
static uint8_t Lcd_FlipSeg(uint8_t segs)
{
    uint8_t out = (uint8_t)(segs & SEG_G);

    if ((segs & SEG_A) != 0U)
    {
        out |= SEG_D;
    }
    if ((segs & SEG_B) != 0U)
    {
        out |= SEG_E;
    }
    if ((segs & SEG_C) != 0U)
    {
        out |= SEG_F;
    }
    if ((segs & SEG_D) != 0U)
    {
        out |= SEG_A;
    }
    if ((segs & SEG_E) != 0U)
    {
        out |= SEG_B;
    }
    if ((segs & SEG_F) != 0U)
    {
        out |= SEG_C;
    }

    return out;
}

/* 笔段左右镜像：B<->F、C<->E，A/D/G 落到自己身上（左右对称） */
static uint8_t Lcd_MirrorX(uint8_t segs)
{
    uint8_t out = (uint8_t)(segs & (uint8_t)(SEG_A | SEG_D | SEG_G));

    if ((segs & SEG_B) != 0U)
    {
        out |= SEG_F;
    }
    if ((segs & SEG_C) != 0U)
    {
        out |= SEG_E;
    }
    if ((segs & SEG_E) != 0U)
    {
        out |= SEG_C;
    }
    if ((segs & SEG_F) != 0U)
    {
        out |= SEG_B;
    }

    return out;
}

/* 两次镜像互不干扰、可交换，先后顺序无所谓 */
static uint8_t Lcd_MapSeg(uint8_t segs)
{
    uint8_t out = segs;

    if (s_lcdSegMirrorX)
    {
        out = Lcd_MirrorX(out);
    }

    if (s_lcdSegFlip180)
    {
        out = Lcd_FlipSeg(out);
    }

    return out;
}

/*
 * 小数点：圆点电极没有跟着笔段一起转，仍然长在每格的右下角，
 * 所以正常情况下“逻辑第 pos 位右边”就点第 pos 格的圆点；
 * 只有当位序被镜像时，才需要跟着镜像位走（6 位面板即 4 - pos），
 * 否则 "25.3" 会读成 "2.53"。
 */
static int32_t Lcd_MapDp(int32_t pos)
{
    if (s_lcdPosMirror)
    {
        return ((int32_t)LCD_POS_COUNT - 2 - pos);
    }

    return pos;
}

/* ---- 绘制层：只写逻辑帧缓存，不碰硬件 ------------------------------------ */

static void Lcd_Clear(void)
{
    (void)memset(&s_fb, 0, sizeof(s_fb));
}

static void Lcd_ShowSegs(int32_t pos, uint8_t segs)
{
    if ((pos < 0) || (pos >= (int32_t)LCD_POS_COUNT))
    {
        return;
    }

    s_fb.seg[pos] = segs;
}

static void Lcd_ShowDigit(int32_t pos, int32_t num)
{
    if ((num < 0) || (num > 9))
    {
        return;
    }

    Lcd_ShowSegs(pos, kGlyphDigit[num]);
}

static void Lcd_ShowLetter(int32_t pos, int8_t letter)
{
    uint32_t i;

    Lcd_ShowSegs(pos, 0U);

    for (i = 0U; i < (sizeof(kGlyphLetter) / sizeof(kGlyphLetter[0])); ++i)
    {
        if (kGlyphLetter[i].letter == letter)
        {
            Lcd_ShowSegs(pos, kGlyphLetter[i].segs);
            break;
        }
    }
}

/* 点亮第 pos 位“右侧”的小数点 */
static void Lcd_ShowDp(int32_t pos)
{
    if ((pos < 0) || (pos >= (int32_t)LCD_POS_COUNT))
    {
        return;
    }

    s_fb.dp[pos] = 1U;
}

/* ---- 刷屏层：逻辑帧缓存 -> 12 根段引脚的相位掩码 ------------------------- */

static void Lcd_Flush(void)
{
    uint8_t phase[LCD_PIN_COUNT + 1U]; /* 下标 1..12 = 段引脚号，bit0..3 = 相位 A..D */
    int32_t pos;
    int32_t dp;
    uint32_t pin;

    (void)memset(phase, 0, sizeof(phase));

    for (pos = 0; pos < (int32_t)LCD_POS_COUNT; ++pos)
    {
        uint8_t segs = Lcd_MapSeg(s_fb.seg[pos]);
        int32_t m    = Lcd_MapPos(pos);
        uint32_t pinOdd;
        uint32_t pinEven;

        if ((m < 0) || (m >= (int32_t)LCD_POS_COUNT))
        {
            continue;
        }

        pinOdd  = LCD_PIN_ODD(m);
        pinEven = LCD_PIN_EVEN(m);

        if ((segs & SEG_A) != 0U)
        {
            phase[pinOdd] |= LCD_PHASE_A_BIT;
        }
        if ((segs & SEG_B) != 0U)
        {
            phase[pinOdd] |= LCD_PHASE_B_BIT;
        }
        if ((segs & SEG_C) != 0U)
        {
            phase[pinOdd] |= LCD_PHASE_C_BIT;
        }
        if ((segs & SEG_D) != 0U)
        {
            phase[pinOdd] |= LCD_PHASE_D_BIT;
        }
        if ((segs & SEG_E) != 0U)
        {
            phase[pinEven] |= LCD_PHASE_D_BIT;
        }
        if ((segs & SEG_F) != 0U)
        {
            phase[pinEven] |= LCD_PHASE_B_BIT;
        }
        if ((segs & SEG_G) != 0U)
        {
            phase[pinEven] |= LCD_PHASE_C_BIT;
        }

        if (s_fb.dp[pos] != 0U)
        {
            dp = Lcd_MapDp(pos);
            if ((dp >= 0) && (dp < (int32_t)LCD_POS_COUNT))
            {
                phase[LCD_PIN_EVEN(dp)] |= LCD_PHASE_A_BIT; /* 圆点借偶数引脚的相位 A */
            }
        }
    }

    /* 每根引脚整字节写一次：不会出现半屏旧、半屏新的闪烁 */
    for (pin = 1U; pin <= (uint32_t)LCD_PIN_COUNT; ++pin)
    {
        SLCD_SetFrontPlaneSegments(LCD, slcd_lcd_gpio_seg_pin[pin - 1U], phase[pin]);
    }
}

static void Slcd_AppInit(void)
{
    slcd_config_t config;

    SLCD_GetDefaultConfig(&config);
    config.dutyCycle          = APP_SLCD_DUTY_CYCLE;
    config.slcdLowPinEnabled  = APP_SLCD_LOW_PIN_ENABLED;
    config.slcdHighPinEnabled = APP_SLCD_HIGH_PIN_ENABLED;
    config.backPlaneLowPin    = APP_SLCD_BACK_PANEL_LOW_PIN;
    config.backPlaneHighPin   = APP_SLCD_BACK_PANEL_HIGH_PIN;
    config.faultConfig        = NULL;

    SLCD_Init(LCD, &config);
    BOARD_SetSlcdBackPlanePhase();

    Lcd_Clear();
    SLCD_StartDisplay(LCD);
}

/* 在 POS_TENS~POS_TENTH 显示 "dd.d"（单位 0.1 摄氏度），POS_UNIT 显示大写 C */
static void Slcd_ShowValue(int32_t tenths)
{
    int32_t tens;
    int32_t ones;
    int32_t tenth;

    if (tenths < 0)
    {
        /* POS_SIGN 在其他页面上被 H/L/S 占用，只有当前温度页才画负号（中间那段 G） */
        if (s_page == PAGE_CUR)
        {
            Lcd_ShowSegs(POS_SIGN, SEG_G);
        }
        tenths = -tenths;
    }

    if (tenths > 999L)
    {
        tenths = 999L;
    }

    tens  = (tenths / 100L) % 10L;
    ones  = (tenths / 10L) % 10L;
    tenth = tenths % 10L;

    if (tens != 0)
    {
        Lcd_ShowDigit(POS_TENS, tens);
    }

    Lcd_ShowDigit(POS_ONES, ones);
    Lcd_ShowDigit(POS_TENTH, tenth);

    /* 小数点画在“个位右侧”，映射层会处理旋转后的落位 */
    Lcd_ShowDp(POS_ONES);

    Lcd_ShowLetter(POS_UNIT, 'C');
}

static void Slcd_Render(void)
{
    int32_t value;

    Lcd_Clear();

    /* 还没采到第一个样本时当前温度页留空，别先亮一个假的 0.0 */
    if (!((s_page == PAGE_CUR) && (!s_haveSample)))
    {
        switch (s_page)
        {
            case PAGE_MAX:
                Lcd_ShowLetter(POS_SIGN, 'H');
                value = s_maxTenths;
                break;

            case PAGE_MIN:
                Lcd_ShowLetter(POS_SIGN, 'L');
                value = s_minTenths;
                break;

            case PAGE_LIMIT:
                Lcd_ShowLetter(POS_SIGN, 'S');
                value = s_highLimitTenths;
                break;

            case PAGE_CUR:
            default:
                value = s_curTenths;
                break;
        }

        Slcd_ShowValue(value);
    }

    Lcd_Flush();
}

/* 仅当显示内容发生变化时才真正刷屏 */
static void Slcd_Refresh(void)
{
    int32_t value;

    switch (s_page)
    {
        case PAGE_MAX:
            value = s_maxTenths;
            break;
        case PAGE_MIN:
            value = s_minTenths;
            break;
        case PAGE_LIMIT:
            value = s_highLimitTenths;
            break;
        case PAGE_CUR:
        default:
            value = s_curTenths;
            break;
    }

    if (s_shownValid && (s_shownPage == s_page) && (s_shownValue == value))
    {
        return;
    }

    s_shownPage  = s_page;
    s_shownValue = value;
    s_shownValid = true;
    Slcd_Render();
}

/* -------------------------------------------------------------------------- */
/* I3C + P3T1755                                                                */
/* -------------------------------------------------------------------------- */
static void I3C_MasterCallback(I3C_Type *base, i3c_master_handle_t *handle, status_t status, void *userData)
{
    (void)base;
    (void)handle;
    (void)userData;

    if (status == kStatus_Success)
    {
        g_masterCompletionFlag = true;
    }

    g_completionStatus = status;
}

/* 等待非阻塞传输结束，返回最终状态 */
static status_t I3C_WaitTransferDone(void)
{
    uint32_t timeout = 0U;

    while (!g_masterCompletionFlag)
    {
        timeout++;
        if ((g_completionStatus != kStatus_Success) || (timeout > I3C_TIME_OUT_INDEX))
        {
            break;
        }
    }

    if (timeout > I3C_TIME_OUT_INDEX)
    {
        return kStatus_Timeout;
    }

    return g_completionStatus;
}

static status_t I3C_WriteSensor(uint8_t deviceAddress, uint32_t regAddress, uint8_t *regData, size_t dataSize)
{
    i3c_master_transfer_t masterXfer;

    (void)memset(&masterXfer, 0, sizeof(masterXfer));
    masterXfer.slaveAddress   = deviceAddress;
    masterXfer.direction      = kI3C_Write;
    masterXfer.busType        = kI3C_TypeI3CSdr;
    masterXfer.subaddress     = regAddress;
    masterXfer.subaddressSize = 1U;
    masterXfer.data           = regData;
    masterXfer.dataSize       = dataSize;
    masterXfer.flags          = kI3C_TransferDefaultFlag;

    g_masterCompletionFlag = false;
    g_completionStatus     = kStatus_Success;

    if (I3C_MasterTransferNonBlocking(EXAMPLE_MASTER, &g_i3cHandle, &masterXfer) != kStatus_Success)
    {
        return kStatus_Fail;
    }

    return I3C_WaitTransferDone();
}

static status_t I3C_ReadSensor(uint8_t deviceAddress, uint32_t regAddress, uint8_t *regData, size_t dataSize)
{
    i3c_master_transfer_t masterXfer;

    (void)memset(&masterXfer, 0, sizeof(masterXfer));
    masterXfer.slaveAddress   = deviceAddress;
    masterXfer.direction      = kI3C_Read;
    masterXfer.busType        = kI3C_TypeI3CSdr;
    masterXfer.subaddress     = regAddress;
    masterXfer.subaddressSize = 1U;
    masterXfer.data           = regData;
    masterXfer.dataSize       = dataSize;
    masterXfer.flags          = kI3C_TransferDefaultFlag;

    g_masterCompletionFlag = false;
    g_completionStatus     = kStatus_Success;

    if (I3C_MasterTransferNonBlocking(EXAMPLE_MASTER, &g_i3cHandle, &masterXfer) != kStatus_Success)
    {
        return kStatus_Fail;
    }

    return I3C_WaitTransferDone();
}

/* 给 P3T1755 分配动态地址：RSTDAA -> SETDASA -> 写回地址 */
static status_t P3T1755_SetDynamicAddress(void)
{
    i3c_master_transfer_t masterXfer;
    uint8_t txBuff[1];
    status_t result;

    /* 1. 广播 RSTDAA，复位所有设备的动态地址 */
    (void)memset(&masterXfer, 0, sizeof(masterXfer));
    masterXfer.slaveAddress = I3C_BROADCAST_ADDR;
    masterXfer.data         = txBuff;
    masterXfer.dataSize     = 1U;
    masterXfer.direction    = kI3C_Write;
    masterXfer.busType      = kI3C_TypeI3CSdr;
    masterXfer.flags        = kI3C_TransferDefaultFlag;
    txBuff[0]               = CCC_RSTDAA;
    result                  = I3C_MasterTransferBlocking(EXAMPLE_MASTER, &masterXfer);
    if (result != kStatus_Success)
    {
        return result;
    }

    /* 2. 广播 SETDASA，把静态地址 0x48 指给设备 */
    (void)memset(&masterXfer, 0, sizeof(masterXfer));
    masterXfer.slaveAddress = I3C_BROADCAST_ADDR;
    masterXfer.data         = txBuff;
    masterXfer.dataSize     = 1U;
    masterXfer.direction    = kI3C_Write;
    masterXfer.busType      = kI3C_TypeI3CSdr;
    masterXfer.flags        = kI3C_TransferNoStopFlag;
    txBuff[0]               = CCC_SETDASA;
    result                  = I3C_MasterTransferBlocking(EXAMPLE_MASTER, &masterXfer);
    if (result != kStatus_Success)
    {
        return result;
    }

    /* 3. 写入设备的动态地址（左移一位） */
    (void)memset(&masterXfer, 0, sizeof(masterXfer));
    masterXfer.slaveAddress = SENSOR_SLAVE_ADDR;
    masterXfer.data         = txBuff;
    masterXfer.dataSize     = 1U;
    masterXfer.direction    = kI3C_Write;
    masterXfer.busType      = kI3C_TypeI3CSdr;
    masterXfer.flags        = kI3C_TransferDefaultFlag;
    txBuff[0]               = (uint8_t)(SENSOR_ADDR << 1U);
    result                  = I3C_MasterTransferBlocking(EXAMPLE_MASTER, &masterXfer);

    return result;
}

static status_t Sensor_Init(void)
{
    i3c_master_config_t masterConfig;
    i3c_master_transfer_callback_t masterCallback;
    p3t1755_config_t p3t1755Config;
    status_t result;

    I3C_MasterGetDefaultConfig(&masterConfig);
    masterConfig.baudRate_Hz.i2cBaud          = EXAMPLE_I2C_BAUDRATE;
    masterConfig.baudRate_Hz.i3cPushPullBaud  = EXAMPLE_I3C_PP_BAUDRATE;
    masterConfig.baudRate_Hz.i3cOpenDrainBaud = EXAMPLE_I3C_OD_BAUDRATE;
    masterConfig.enableOpenDrainStop          = false;
    masterConfig.disableTimeout               = true;

    (void)I3C_MasterInit(EXAMPLE_MASTER, &masterConfig, I3C_MASTER_CLOCK_FREQUENCY);

    masterCallback.slave2Master     = NULL;
    masterCallback.ibiCallback      = NULL;
    masterCallback.transferComplete = I3C_MasterCallback;
    (void)I3C_MasterTransferCreateHandle(EXAMPLE_MASTER, &g_i3cHandle, &masterCallback, NULL);

    result = P3T1755_SetDynamicAddress();
    if (result != kStatus_Success)
    {
        return result;
    }

    (void)memset(&p3t1755Config, 0, sizeof(p3t1755Config));
    p3t1755Config.writeTransfer = I3C_WriteSensor;
    p3t1755Config.readTransfer  = I3C_ReadSensor;
    p3t1755Config.sensorAddress = SENSOR_ADDR;
    p3t1755Config.oneshotMode   = false;

    return P3T1755_Init(&g_p3t1755Handle, &p3t1755Config);
}

/* -------------------------------------------------------------------------- */
/* LED 状态指示                                                                 */
/* -------------------------------------------------------------------------- */
static void Led_AllOff(void)
{
    LED_RED_OFF();
    LED_GREEN_OFF();
    LED_BLUE_OFF();
}

/* 绿=正常，红=超上限，蓝=低于下限；状态变化时才打一行，串口就是一份状态时间线 */
static void Led_Update(void)
{
    led_state_t next;

    Led_AllOff();

    if (!s_haveSample)
    {
        next = LED_STATE_OFF;
    }
    else if (s_curTenths > s_highLimitTenths)
    {
        LED_RED_ON();
        next = LED_STATE_RED;
    }
    else if (s_curTenths < TEMP_LOW_TENTHS)
    {
        LED_BLUE_ON();
        next = LED_STATE_BLUE;
    }
    else
    {
        LED_GREEN_ON();
        next = LED_STATE_GREEN;
    }

    if (next != s_ledState)
    {
        s_ledState = next;
        PRINTF("[LED ] -> %s\r\n", kLedStateName[s_ledState]);
    }
}

/* -------------------------------------------------------------------------- */
/* 采样与打印                                                                   */
/* -------------------------------------------------------------------------- */
/* 以 "整数.一位小数" 的形式打印 0.1 摄氏度为单位的值，负数也能正确带符号 */
static void Print_Tenths(int32_t tenths)
{
    if (tenths < 0)
    {
        PRINTF("-");
        tenths = -tenths;
    }

    PRINTF("%d.%d", (int)(tenths / 10), (int)(tenths % 10));
}

static void Sensor_Sample(void)
{
    double temperature = 0.0;
    int32_t tenths;

    if (P3T1755_ReadTemperature(&g_p3t1755Handle, &temperature) != kStatus_Success)
    {
        /* 连续运行时偶发读失败不该把串口刷满，只在第 1 次和每第 10 次报一下 */
        s_readErrors++;
        if ((s_readErrors == 1U) || ((s_readErrors % 10U) == 0U))
        {
            PRINTF("[ERR] read temperature failed, total = %u\r\n", (unsigned int)s_readErrors);
        }
        return;
    }

    /* 四舍五入到 0.1 摄氏度 */
    tenths = (int32_t)(temperature * 10.0 + ((temperature >= 0.0) ? 0.5 : -0.5));

    s_curTenths = tenths;

    if (!s_haveSample)
    {
        s_maxTenths     = tenths;
        s_minTenths     = tenths;
        s_maxUptimeSecs = s_uptimeSecs;
        s_minUptimeSecs = s_uptimeSecs;
        s_haveSample    = true;
    }
    else
    {
        if (tenths > s_maxTenths)
        {
            s_maxTenths     = tenths;
            s_maxUptimeSecs = s_uptimeSecs;
        }
        if (tenths < s_minTenths)
        {
            s_minTenths     = tenths;
            s_minUptimeSecs = s_uptimeSecs;
        }
    }

    s_sampleCount++;

    /* 先更新 LCD 与灯态，再打印，保证这一行的 led= 就是这一拍的真实状态 */
    Slcd_Refresh();
    Led_Update();

    /* 一串定长输出，Excel 直接按位切列：时间、当前、最高、最低、上限、灯色、页 */
    PRINTF("[%u s] #%u  cur=", (unsigned int)s_uptimeSecs, (unsigned int)s_sampleCount);
    Print_Tenths(s_curTenths);
    PRINTF(" C  max=");
    Print_Tenths(s_maxTenths);
    PRINTF(" C  min=");
    Print_Tenths(s_minTenths);
    PRINTF(" C  limit=");
    Print_Tenths(s_highLimitTenths);
    PRINTF(" C  led=%s  page=%s\r\n", kLedStateName[s_ledState], kPageName[s_page]);

    /* 每 5 分钟（600 个采样点）打一条汇总，8 小时连续运行看这几行就够 */
    if ((s_sampleCount % 600U) == 0U)
    {
        PRINTF("[SUM ] uptime=%u s  samples=%u  max=", (unsigned int)s_uptimeSecs, (unsigned int)s_sampleCount);
        Print_Tenths(s_maxTenths);
        PRINTF(" C @%u s  min=", (unsigned int)s_maxUptimeSecs);
        Print_Tenths(s_minTenths);
        PRINTF(" C @%u s  err=%u\r\n", (unsigned int)s_minUptimeSecs, (unsigned int)s_readErrors);
    }
}

/* -------------------------------------------------------------------------- */
/* main                                                                        */
/* -------------------------------------------------------------------------- */
int main(void)
{
    key_t sw2;
    key_t sw3;
    uint32_t tick = 0U;
    uint32_t secTick = 0U;
    status_t result;

    BOARD_InitHardware();

    Key_Init(&sw2, BOARD_SW2_GPIO, BOARD_SW2_GPIO_PIN);
    Key_Init(&sw3, BOARD_SW3_GPIO, BOARD_SW3_GPIO_PIN);

    Slcd_AppInit();
    Lcd_Clear();
    Slcd_Refresh();
    Led_AllOff();

    PRINTF("\r\n");
    PRINTF("================================================\r\n");
    PRINTF(" FRDM-MCXA366 | Projtext2 temperature monitor\r\n");
    PRINTF("================================================\r\n");
    PRINTF(" Core clock : %u Hz\r\n", (uint32_t)SystemCoreClock);
    PRINTF(" Sensor     : P3T1755 on I3C0 (P1_8 SDA / P1_9 SCL)\r\n");
    PRINTF(" Display    : OD-6010 6-digit SLCD, 1/4 duty 1/3 bias, seg-rotated 180\r\n");
    PRINTF(" SW2        : switch page (CUR/MAX/MIN/LIMIT)\r\n");
    /* 注意：本工程的 PRINTF 走 SDK 精简版实现，PRINTF_FLOAT_ENABLE 为 0，%f 不会输出，
       所以温度一律用整数（0.1 摄氏度）打印，不碰浮点格式符。 */
    PRINTF(" SW3        : raise limit by 1.0 C (");
    Print_Tenths(TEMP_LIMIT_MIN);
    PRINTF(" ~ ");
    Print_Tenths(TEMP_LIMIT_MAX);
    PRINTF(" C)\r\n");
    PRINTF("------------------------------------------------\r\n");

    result = Sensor_Init();
    if (result != kStatus_Success)
    {
        PRINTF("[ERR] P3T1755 init failed, code = %d\r\n", (int)result);
        PRINTF("[ERR] check I3C wiring and pull-up on P1_8/P1_9\r\n");
    }
    else
    {
        /* 精简版 PRINTF 不支持 0 填充，%02X 会补空格，这里直接用 %X */
        PRINTF("[OK ] P3T1755 ready at dynamic address 0x%X\r\n", (unsigned int)SENSOR_ADDR);
    }

    while (1)
    {
        if (Key_Scan(&sw2) != 0U)
        {
            s_page = (page_t)(((uint32_t)s_page + 1U) % (uint32_t)PAGE_COUNT);
            Slcd_Refresh();
            PRINTF("[SW2] page -> %s\r\n", kPageName[s_page]);
        }

        if (Key_Scan(&sw3) != 0U)
        {
            s_highLimitTenths += TEMP_LIMIT_STEP;
            if (s_highLimitTenths > TEMP_LIMIT_MAX)
            {
                s_highLimitTenths = TEMP_LIMIT_MIN;
            }
            if (s_page == PAGE_LIMIT)
            {
                Slcd_Refresh();
            }
            Led_Update();
            PRINTF("[SW3] limit -> ");
            Print_Tenths(s_highLimitTenths);
            PRINTF(" C\r\n");
        }

        /* 运行计时：100 个 10 ms 节拍记 1 秒，给连续运行日志做时间轴 */
        if (++secTick >= 100U)
        {
            secTick = 0U;
            s_uptimeSecs++;
        }

        tick++;
        if (tick >= SAMPLE_TICKS)
        {
            tick = 0U;
            if (result == kStatus_Success)
            {
                Sensor_Sample();
            }
        }

        SDK_DelayAtLeastUs(LOOP_MS * 1000U, SystemCoreClock);
    }
}
