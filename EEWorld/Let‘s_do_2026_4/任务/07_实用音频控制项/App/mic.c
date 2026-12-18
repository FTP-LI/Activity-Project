/* B2: continuous microphone capture (I2S2 master RX, Philips, 16 kHz, 32-bit slots, 64 BCLK/frame).
 *
 * Buffer: 192 stereo frames = 384 x 32-bit words = 1536 bytes, one circular GPDMA list node.
 * Half-block = 96 frames (192 words). At 16 kHz a half-block completes every 6 ms.
 * ISR callbacks only bump sequence numbers; the main loop does all decoding and statistics.
 *
 * Slot layout assumed: 32-bit word, signed 24-bit sample in bits 31..8 (verify with SLOTS lines;
 * left slot is word 2*i because SEL/LR is tied low). */
#include "mic.h"
#include "mic_pcm.h"
#include "uac1_mic.h"
#include "stream_ctrl.h"
#include "usb_audio.h"
#include <stdio.h>
#include <string.h>

extern UART_HandleTypeDef huart2;
extern volatile unsigned long usb_audio_packets, usb_audio_alt1_count, usb_audio_overflows, usb_audio_underruns;
extern volatile unsigned long usb_audio_tx_starts;
extern volatile unsigned long usb_audio_alt0_count;
extern volatile uint32_t dbg_loops;
extern volatile unsigned long usb_dbg_frames_done;
extern volatile unsigned long usb_dbg_ctrl_count, usb_dbg_activate, usb_dbg_last_type, usb_dbg_last_req, usb_dbg_last_val, usb_dbg_last_idx, usb_dbg_last_len;

enum { RX_FRAMES = 192, RX_WORDS = 2 * RX_FRAMES, HALF_FRAMES = RX_FRAMES / 2, HALF_WORDS = 2 * HALF_FRAMES };

static uint32_t rx_buf[RX_WORDS] __attribute__((aligned(32)));
static I2S_HandleTypeDef *g_i2s;

/* Shared with App/usb_audio.c: receives all 16 kHz left-slot samples as int32 */
MicFifo mic_fifo;

static volatile uint32_t half_seq[2];   /* incremented in ISR: [0]=half complete, [1]=full complete */
static uint32_t seen_seq[2];
static volatile uint32_t dma_err_irq;

/* statistics window (reset every report) */
static uint32_t win_start_ms, win_samples;
static int32_t peak_pos, peak_neg;
static int64_t sum_sq;
/* totals since start */
static uint32_t total_samples, total_halves, total_fulls, overrun_cnt, report_skipped;
/* first 8 frames raw L/R words */
static uint32_t snap_l[8], snap_r[8];
static volatile int snap_taken;
static int snap_printed;

static char txbuf[512];
static volatile int need_resync;

/* Viewer preview: 384 samples = 24 ms at 16 kHz.
 * V,<ref min>,<ref max>,<usb min>,<usb max>
 * ref is the 0 dB makeup level; usb is after the host volume and mute. */
enum { V_WINDOW = 384 };
static int16_t v_min, v_max;
static uint32_t v_cnt;
static char vtxbuf[48];

static uint32_t isqrt_u64(uint64_t v)
{
    uint64_t res = 0;
    uint64_t bit = 1ULL << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)res;
}

static void send_blocking(const char *s)
{
    HAL_UART_Transmit(&huart2, (uint8_t *)s, (uint16_t)strlen(s), 100u);
}

void mic_init(I2S_HandleTypeDef *hi2s)
{
    g_i2s = hi2s;
    win_start_ms = HAL_GetTick();
    send_blocking("\r\n# A3: mute/volume, 16/48 kHz, I2S off until Alt 1\r\n");
    send_blocking("# columns: t_ms,samples,rate_hz,peak_pos,peak_neg,rms_raw,halves,fulls,overrun,dma_err,USB,...,FIFO,used,PWR,running,suspended,wfi,dma_starts,LVL,db,mute,out_rms\r\n");
}

HAL_StatusTypeDef mic_set_rate(uint32_t hz)
{
    if (hz != 16000u && hz != 48000u) {
        return HAL_ERROR;
    }
    if (g_i2s->State == HAL_I2S_STATE_BUSY_RX) {
        return HAL_BUSY;
    }
    /* PLL1Q is 250 MHz. Programming 48000 Hz here makes the divider 81,
     * and this board then counts about 52.3 k samples/s (8.5% fast).
     * The same offset shows up on the neighbouring divider. 44240 Hz
     * selects divider 88; 8.5% above that is about 48.1 kHz. */
    g_i2s->Init.AudioFreq = (hz == 48000u) ? 44240u : hz;
    return HAL_I2S_Init(g_i2s);
}

HAL_StatusTypeDef mic_start(void)
{
    HAL_StatusTypeDef st = HAL_I2S_Receive_DMA(g_i2s, (uint16_t *)rx_buf, RX_WORDS);
    char line[96];
    snprintf(line, sizeof line, "# I2S2 RX start rc=%d (0=OK)\r\n", (int)st);
    send_blocking(line);
    mic_clear(&mic_fifo);
    need_resync = 1;
    win_start_ms = HAL_GetTick();
    return st;
}

void mic_stop(void)
{
    (void)HAL_I2S_DMAStop(g_i2s);
    mic_clear(&mic_fifo);
    need_resync = 1;
}

uint32_t mic_total_samples(void)
{
    return total_samples;
}

/* ---- ISR context: only sequence counters ---- */
void HAL_I2S_RxHalfCpltCallback(I2S_HandleTypeDef *hi2s)
{
    if (hi2s == g_i2s) {
        half_seq[0]++;
    }
}

void HAL_I2S_RxCpltCallback(I2S_HandleTypeDef *hi2s)
{
    if (hi2s == g_i2s) {
        half_seq[1]++;
    }
}

void HAL_I2S_ErrorCallback(I2S_HandleTypeDef *hi2s)
{
    if (hi2s == g_i2s) {
        dma_err_irq++;
    }
}

/* ---- main-loop context ---- */
static void process_half(int h)
{
    const uint32_t *blk = &rx_buf[h * HALF_WORDS];

    /* snapshot 8 frames once the microphone is awake (first blocks after enable are silent) */
    if (!snap_taken && total_halves >= 20) {
        for (int i = 0; i < 8; i++) {
            snap_l[i] = blk[2 * i];
            snap_r[i] = blk[2 * i + 1];
        }
        snap_taken = 1;
    }

    int32_t mono[HALF_FRAMES];
    for (int i = 0; i < HALF_FRAMES; i++) {
        int32_t s = mic_unpack(blk[2 * i]);   /* left slot, 24-bit signed */
        int16_t pref = mic_s16(s * 8);        /* 0 dB reference for the viewer */
        if (v_cnt == 0u) {
            v_min = pref;
            v_max = pref;
        } else {
            if (pref < v_min) {
                v_min = pref;
            }
            if (pref > v_max) {
                v_max = pref;
            }
        }
        v_cnt++;
        mono[i] = s;
        win_samples++;
        total_samples++;
        if (s > peak_pos) peak_pos = s;
        if (s < peak_neg) peak_neg = s;
        sum_sq += (int64_t)s * (int64_t)s;
    }
    (void)mic_push(&mic_fifo, mono, HALF_FRAMES);
    total_halves++;
    if (h == 1) total_fulls++;
}

static void report_and_reset(uint32_t now)
{
    uint32_t dt = now - win_start_ms;
    if (dt == 0) dt = 1;
    uint32_t rate = (uint32_t)(((uint64_t)win_samples * 1000u + dt / 2u) / dt);
    uint64_t mean_sq = win_samples ? (uint64_t)(sum_sq / (int64_t)win_samples) : 0u;
    uint32_t rms = isqrt_u64(mean_sq);

    int lvl_db = 0;
    int lvl_mute = 0;
    uint32_t out_rms = 0;
    usb_audio_level_read(&lvl_db, &lvl_mute, &out_rms);
    int n = snprintf(txbuf, sizeof txbuf,
                     "STAT,%lu,%lu,%lu,%ld,%ld,%lu,%lu,%lu,%lu,%lu,USB,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lx,%lu,%lx,%lu,FIFO,%lu,PWR,%lu,%lu,%lu,%lu,LVL,%d,%d,%lu\r\n",
                     (unsigned long)now, (unsigned long)win_samples, (unsigned long)rate,
                     (long)peak_pos, (long)peak_neg, (unsigned long)rms,
                     (unsigned long)total_halves, (unsigned long)total_fulls,
                     (unsigned long)overrun_cnt, (unsigned long)dma_err_irq,
                     (unsigned long)usb_audio_packets, (unsigned long)usb_audio_alt1_count,
                     (unsigned long)usb_audio_overflows, (unsigned long)usb_audio_underruns,
                     (unsigned long)usb_audio_tx_starts, (unsigned long)usb_dbg_ctrl_count, (unsigned long)usb_dbg_activate, (unsigned long)usb_dbg_frames_done, (unsigned long)usb_dbg_last_type, (unsigned long)usb_dbg_last_req, (unsigned long)usb_dbg_last_val, (unsigned long)dbg_loops,
                     (unsigned long)mic_fifo.used,
                     (unsigned long)stream_running(), (unsigned long)stream_suspended(),
                     (unsigned long)stream_wfi_count(), (unsigned long)stream_dma_starts(),
                     lvl_db, lvl_mute, (unsigned long)out_rms);
    if (n < 0 || n >= (int)sizeof txbuf) {
        n = (int)sizeof txbuf - 1;
    }
    if (huart2.gState == HAL_UART_STATE_READY) {
        HAL_UART_Transmit_IT(&huart2, (uint8_t *)txbuf, (uint16_t)n);
    } else {
        report_skipped++;
    }

    win_start_ms = now;
    win_samples = 0;
    peak_pos = -8388609;
    peak_neg = 8388609;
    sum_sq = 0;
}

void mic_idle(void)
{
    uint32_t now = HAL_GetTick();
    if ((uint32_t)(now - win_start_ms) >= 1000u) {
        report_and_reset(now);
    }
}

void mic_service(void)
{
    if (need_resync) {
        seen_seq[0] = half_seq[0];
        seen_seq[1] = half_seq[1];
        need_resync = 0;
        return;
    }
    /* first block: dump 8 raw frame pairs once */
    if (snap_taken && !snap_printed && huart2.gState == HAL_UART_STATE_READY) {
        int n = 0;
        for (int i = 0; i < 8; i++) {
            n += snprintf(txbuf + n, sizeof txbuf - (size_t)n,
                          "SLOTS,%d,L=0x%08lX,R=0x%08lX\r\n", i,
                          (unsigned long)snap_l[i], (unsigned long)snap_r[i]);
        }
        HAL_UART_Transmit_IT(&huart2, (uint8_t *)txbuf, (uint16_t)n);
        snap_printed = 1;
        return;   /* txbuf in use; next loop handles data */
    }

    for (int h = 0; h < 2; h++) {
        uint32_t s = half_seq[h];
        if (s != seen_seq[h]) {
            uint32_t missed = s - seen_seq[h] - 1u;
            if (missed) overrun_cnt += missed;
            seen_seq[h] = s;
            process_half(h);
        }
    }

    uint32_t now = HAL_GetTick();
    if ((uint32_t)(now - win_start_ms) >= 1000u) {
        report_and_reset(now);
    }

    if (v_cnt >= V_WINDOW) {
        int16_t omin = 0;
        int16_t omax = 0;
        usb_audio_preview_take(&omin, &omax);
        int n = snprintf(vtxbuf, sizeof vtxbuf, "V,%d,%d,%d,%d\r\n",
                         (int)v_min, (int)v_max, (int)omin, (int)omax);
        if (n > 0 && huart2.gState == HAL_UART_STATE_READY) {
            HAL_UART_Transmit_IT(&huart2, (uint8_t *)vtxbuf, (uint16_t)n);
        }
        v_cnt = 0;
    }
}
