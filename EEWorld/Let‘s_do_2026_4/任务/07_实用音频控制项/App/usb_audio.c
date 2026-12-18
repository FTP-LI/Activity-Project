/* B3: UAC1 microphone streaming task.
 * The B2 mic driver (App/mic.c) pushes 24-bit signed samples into MicFifo
 * (uac1_mic.h). When the host selects Alternate Setting 1 on the audio
 * streaming interface, this task pops samples at 1 ms cadence and submits
 * 16 kHz mono PCM16 little-endian frames to the USBX Audio class.
 *
 * ICS-43434 full scale is about 120 dB SPL, so a straight 24-to-16 shift
 * leaves normal speech near -45 dBFS and Voice Recorder playback is
 * unintelligible. 0 dB on the host is +18 dB: the sample is multiplied by 8
 * and level_apply then divides by 256. Mute and -48..0 dB sit on top. */
#include "usb_audio.h"
#include "stream_ctrl.h"

#include "uac1_mic.h"
#include "mic_pcm.h"
#include "gain_ref.h"
#include "rate_ref.h"
#include "ux_device_class_audio.h"
#include "ux_device_stack.h"
#include <stdio.h>
#include <string.h>

extern UART_HandleTypeDef huart2;

extern MicFifo mic_fifo;

static MicLevel mic_level;
static uint8_t level_ready;
static uint32_t out_n;
static uint64_t out_sum_sq;
static int16_t prev_min, prev_max;
static uint32_t prev_n;

static void level_ensure(void)
{
    if (!level_ready) {
        mic_level = level_default();
        level_ready = 1u;
    }
}

static uint32_t isqrt_u64(uint64_t v)
{
    uint64_t res = 0;
    uint64_t bit = 1ULL << 62;
    while (bit > v) {
        bit >>= 2;
    }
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

void usb_audio_preview_take(int16_t *mn, int16_t *mx)
{
    if (prev_n == 0u) {
        *mn = 0;
        *mx = 0;
    } else {
        *mn = prev_min;
        *mx = prev_max;
    }
    prev_n = 0u;
}

void usb_audio_level_read(int *db, int *mute, uint32_t *out_rms)
{
    level_ensure();
    uint32_t n = out_n;
    uint64_t ss = out_sum_sq;
    out_n = 0;
    out_sum_sq = 0;
    if (db) {
        *db = (int)(mic_level.db256 / 256);
    }
    if (mute) {
        *mute = mic_level.mute ? 1 : 0;
    }
    if (out_rms) {
        *out_rms = n ? isqrt_u64((uint64_t)(ss / n)) : 0u;
    }
}

static void uart_now(const char *line)
{
    if (huart2.gState == HAL_UART_STATE_READY) {
        HAL_UART_Transmit(&huart2, (uint8_t *)line, (uint16_t)strlen(line), 30u);
    }
}

volatile ULONG usb_audio_packets;
volatile ULONG usb_audio_bytes;
volatile ULONG usb_audio_overflows;
volatile ULONG usb_audio_underruns;
volatile ULONG usb_audio_alt1_count;
volatile ULONG usb_audio_alt0_count;
volatile ULONG usb_audio_tx_starts;
volatile ULONG usb_dbg_frames_done;
volatile ULONG usb_dbg_ctrl_count, usb_dbg_activate, usb_dbg_last_type, usb_dbg_last_req, usb_dbg_last_val, usb_dbg_last_idx, usb_dbg_last_len;

static UX_DEVICE_CLASS_AUDIO_STREAM *s_stream;
static volatile ULONG s_alt;
static ULONG s_tx_started;
static ULONG s_prefill;
static uint32_t s_last_ms;

void usb_audio_activate(VOID *instance)
{
    (void)instance;
    usb_dbg_activate++;
}

void usb_audio_frame_done(UX_DEVICE_CLASS_AUDIO_STREAM *stream, ULONG actual_length)
{
    (void)stream; (void)actual_length;
    usb_dbg_frames_done++;
}

void usb_audio_deactivate(VOID *instance)
{
    (void)instance;
    s_alt = 0;
    s_stream = NULL;
    s_tx_started = 0;
    s_prefill = 0;
    stream_post_alt(0);
}

void usb_audio_stream_change(UX_DEVICE_CLASS_AUDIO_STREAM *stream, ULONG alt_setting)
{
    if (alt_setting != 0u) {
        s_stream = stream;
        s_alt = alt_setting;
        s_tx_started = 0;
        s_prefill = 0;
        s_last_ms = HAL_GetTick();
        usb_audio_alt1_count++;
        stream_post_alt(1);
    } else {
        s_alt = 0;
        s_stream = NULL;
        s_tx_started = 0;
        s_prefill = 0;
        usb_audio_alt0_count++;
        stream_post_alt(0);
    }
}

static int32_t up_prev;
static int up_have;

void usb_audio_hold(void)
{
    s_tx_started = 0;
    s_prefill = 0;
    s_last_ms = HAL_GetTick();
    up_have = 0;
}


static UINT reply_hz(UX_SLAVE_TRANSFER *transfer, uint32_t hz, ULONG wlen)
{
    uint8_t raw[3];
    rate_encode(hz, raw);
    transfer->ux_slave_transfer_request_data_pointer[0] = raw[0];
    transfer->ux_slave_transfer_request_data_pointer[1] = raw[1];
    transfer->ux_slave_transfer_request_data_pointer[2] = raw[2];
    return _ux_device_stack_transfer_request(transfer, 3u, wlen);
}

static UINT handle_level(UX_SLAVE_TRANSFER *transfer, UCHAR req, UCHAR channel,
                         UCHAR selector, UCHAR iface, UCHAR entity, ULONG wlen)
{
    /* Feature unit ID 2 on AudioControl interface 0. Channel 1 is the
     * advertised control; channel 0 is accepted for hosts that use master. */
    if (iface != 0u || entity != 2u || (channel != 0u && channel != 1u)) {
        static uint8_t skips;
        if (skips < 8u) {
            char line[40];
            int kn = snprintf(line, sizeof line, "LVL,skip,%u,%u,%u,%02x\r\n",
                              (unsigned)channel, (unsigned)selector,
                              (unsigned)iface, (unsigned)entity);
            skips++;
            if (kn > 0) {
                uart_now(line);
            }
        }
        return UX_ERROR;
    }
    level_ensure();
    if (req == 0x01u) {
        ULONG n = transfer->ux_slave_transfer_request_actual_length;
        if (n != 1u && n != 2u) {
            n = wlen;
        }
        const uint8_t *p = transfer->ux_slave_transfer_request_data_pointer;
        if (!level_set(&mic_level, selector, p, n)) {
            char line[40];
            int kn = snprintf(line, sizeof line, "LVL,reject,%u,%lu\r\n",
                              (unsigned)selector, (unsigned long)n);
            if (kn > 0) {
                uart_now(line);
            }
            return UX_ERROR;
        }
        char line[32];
        int kn;
        if (selector == 1u) {
            kn = snprintf(line, sizeof line, "LVL,mute,%u\r\n", mic_level.mute ? 1u : 0u);
        } else {
            kn = snprintf(line, sizeof line, "LVL,db,%d\r\n", (int)(mic_level.db256 / 256));
        }
        if (kn > 0) {
            uart_now(line);
        }
        return UX_SUCCESS;
    }
    uint8_t out[2];
    size_t got = level_get(&mic_level, selector, req, out);
    if (got == 0u || wlen < got) {
        return UX_ERROR;
    }
    memcpy(transfer->ux_slave_transfer_request_data_pointer, out, got);
    return _ux_device_stack_transfer_request(transfer, (ULONG)got, wlen);
}

UINT usb_audio_control(UX_DEVICE_CLASS_AUDIO *audio, UX_SLAVE_TRANSFER *transfer)
{
    (void)audio;
    UCHAR *s = transfer->ux_slave_transfer_request_setup;
    usb_dbg_ctrl_count++;
    usb_dbg_last_type = s[0];
    usb_dbg_last_req  = s[1];
    usb_dbg_last_val  = (ULONG)s[2] | ((ULONG)s[3] << 8);
    usb_dbg_last_idx  = (ULONG)s[4] | ((ULONG)s[5] << 8);
    usb_dbg_last_len  = (ULONG)s[6] | ((ULONG)s[7] << 8);

    UCHAR bm = s[0];
    UCHAR req = s[1];
    UCHAR channel = s[2];
    UCHAR selector = s[3];
    UCHAR index_lo = s[4];
    UCHAR index_hi = s[5];
    ULONG wlen = usb_dbg_last_len;
    if ((bm & 0x7Fu) == 0x21u) {
        return handle_level(transfer, req, channel, selector, index_lo, index_hi, wlen);
    }
    /* Endpoint class request, sampling-frequency control, EP 0x81. */
    if ((bm & 0x7Fu) != 0x22u || selector != 0x01u || index_lo != 0x81u) {
        char line[48];
        int kn = snprintf(line, sizeof line, "CTRL,%02lx,%02lx,%04lx,%04lx,%lu\r\n",
                          (unsigned long)(usb_dbg_last_type & 0xFFu),
                          (unsigned long)(usb_dbg_last_req & 0xFFu),
                          (unsigned long)(usb_dbg_last_val & 0xFFFFu),
                          (unsigned long)(usb_dbg_last_idx & 0xFFFFu),
                          (unsigned long)wlen);
        if (kn > 0) {
            uart_now(line);
        }
        return UX_ERROR;
    }
    if (req == 0x01u) {
        uint32_t hz = 0;
        ULONG n = transfer->ux_slave_transfer_request_actual_length;
        if (!rate_decode(transfer->ux_slave_transfer_request_data_pointer, n, &hz)) {
            uint32_t raw = 0;
            if (n >= 3u) {
                UCHAR *p = transfer->ux_slave_transfer_request_data_pointer;
                raw = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
            }
            char line[40];
            int kn = snprintf(line, sizeof line, "RATE,reject,%lu\r\n", (unsigned long)raw);
            if (kn > 0) {
                uart_now(line);
            }
            return UX_ERROR;
        }
        stream_set_hz(hz);
        {
            char line[32];
            int kn = snprintf(line, sizeof line, "RATE,set,%lu\r\n", (unsigned long)hz);
            if (kn > 0) {
                uart_now(line);
            }
        }
        return UX_SUCCESS;
    }
    if (wlen < 3u) {
        return UX_ERROR;
    }
    if (req == 0x81u) {
        return reply_hz(transfer, stream_wanted_hz(), wlen);
    }
    if (req == 0x82u) {
        return reply_hz(transfer, 16000u, wlen);
    }
    if (req == 0x83u) {
        return reply_hz(transfer, 48000u, wlen);
    }
    return UX_ERROR;
}

/* +18 dB makeup, then host mute/volume. A 24-bit sample times 8 still fits
 * in int32; mic_s16 inside level_apply saturates the PCM16 result. */
static int16_t mic_usb_pcm(int32_t s24)
{
    level_ensure();
    int32_t boosted = s24 * 8;
    int16_t p = level_apply(&mic_level, boosted);
    out_sum_sq += (int64_t)p * (int64_t)p;
    out_n++;
    if (prev_n == 0u) {
        prev_min = p;
        prev_max = p;
    } else {
        if (p < prev_min) {
            prev_min = p;
        }
        if (p > prev_max) {
            prev_max = p;
        }
    }
    prev_n++;
    return p;
}

static int usb_queue_full(void)
{
    UX_DEVICE_CLASS_AUDIO_FRAME *pos = s_stream->ux_device_class_audio_stream_access_pos;
    return (pos->ux_device_class_audio_frame_length != 0u) &&
           (pos == s_stream->ux_device_class_audio_stream_transfer_pos);
}

static void usb_send_one_packet(void)
{
    /* Capture is always 16 kHz. A 48 kHz host gets each sample expanded
     * to three by linear interpolation, so the voice matches 16 kHz mode. */
    uint32_t hz = stream_actual_hz();
    int upsample = (hz == 48000u);
    uint32_t level = (uint32_t)mic_fifo.used;
    uint32_t pull = 16u;
    uint32_t count = upsample ? 48u : 16u;
    if (!upsample) {
        if (level > 640u) {
            pull = 17u;
        } else if ((level < 160u) && (level >= 15u)) {
            pull = 15u;
        }
        count = pull;
    }

    if (usb_queue_full()) {
        usb_audio_overflows++;
        return;
    }
    if (upsample && level > 480u) {
        /* I2S runs about 32 samples/s fast. Drop one input sample
         * every 30 ms while the FIFO is high. */
        static uint8_t shed;
        if (++shed >= 30u) {
            int32_t junk;
            shed = 0;
            (void)mic_pop(&mic_fifo, &junk, 1);
        }
    }

    static int32_t tmp[48];
    static UCHAR pkt[96];
    if (upsample) {
        int32_t in[16];
        size_t got = mic_pop(&mic_fifo, in, 16);
        if (got < 16u) {
            usb_audio_underruns += (ULONG)(16u - got);
            for (size_t i = got; i < 16u; i++) {
                in[i] = 0;
            }
        }
        int32_t s0 = up_have ? up_prev : (got ? in[0] : 0);
        for (uint32_t i = 0; i < 16u; i++) {
            int32_t s1 = (i < got) ? in[i] : 0;
            tmp[3u * i] = s0;
            tmp[3u * i + 1u] = s0 + (s1 - s0) / 3;
            tmp[3u * i + 2u] = s0 + (s1 - s0) * 2 / 3;
            s0 = s1;
        }
        up_prev = s0;
        up_have = 1;
    } else {
        size_t got = mic_pop(&mic_fifo, tmp, pull);
        if (got < pull) {
            usb_audio_underruns += (ULONG)(pull - got);
            for (size_t i = got; i < pull; i++) {
                tmp[i] = 0;
            }
        }
    }
    for (uint32_t i = 0; i < count; i++) {
        int16_t p = mic_usb_pcm(tmp[i]);
        pkt[2u * i] = (UCHAR)((uint16_t)p & 0xFFu);
        pkt[2u * i + 1u] = (UCHAR)((uint16_t)p >> 8);
    }

    UINT ret = ux_device_class_audio_frame_write(s_stream, pkt, (ULONG)(count * 2u));
    if (ret == UX_SUCCESS) {
        usb_audio_packets++;
        usb_audio_bytes += (ULONG)(count * 2u);
        if (!s_tx_started) {
            /* Prefill a couple of frames so the first isochronous packets are not late. */
            if (++s_prefill >= 3u) {
                if (ux_device_class_audio_transmission_start(s_stream) == UX_SUCCESS) {
                    s_tx_started = 1u;
                    usb_audio_tx_starts++;
                }
                s_prefill = 0;
            }
        }
    } else if (ret == UX_BUFFER_OVERFLOW) {
        usb_audio_overflows++;
    }
}

void usb_audio_task(void)
{
    uint32_t now = HAL_GetTick();

    if ((s_alt == 0u) || (s_stream == NULL)) {
        s_last_ms = now;
        return;
    }
    uint32_t elapsed = now - s_last_ms;
    if (elapsed == 0u) {
        return;
    }
    /* One USB full-speed frame is 1 ms. Catch up a short stall instead of
     * dropping those milliseconds on the floor. */
    if (elapsed > 4u) {
        elapsed = 4u;
    }
    s_last_ms += elapsed;
    while (elapsed-- > 0u) {
        usb_send_one_packet();
    }
}
