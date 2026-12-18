/* B3: UAC1 microphone streaming task.
 * The B2 mic driver (App/mic.c) pushes 24-bit signed samples into MicFifo
 * (uac1_mic.h). When the host selects Alternate Setting 1 on the audio
 * streaming interface, this task pops samples at 1 ms cadence and submits
 * 16 kHz mono PCM16 little-endian frames to the USBX Audio class.
 *
 * ICS-43434 full scale is about 120 dB SPL, so a straight 24-to-16 shift
 * leaves normal speech near -45 dBFS and Voice Recorder playback is
 * unintelligible. MIC_USB_SHIFT 5 is +18 dB (divide by 32 instead of 256). */
#include "usb_audio.h"
#include "stream_ctrl.h"

#include "uac1_mic.h"
#include "mic_pcm.h"
#include "rate_ref.h"
#include "ux_device_class_audio.h"
#include "ux_device_stack.h"
#include <stdio.h>
#include <string.h>

extern UART_HandleTypeDef huart2;

/* +18 dB. +24 dB (shift 4) drove close speech into full-scale clipping,
 * which sounds hoarse. Shift 5 is 6 dB more headroom. */
#define MIC_USB_SHIFT 5

extern MicFifo mic_fifo;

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

    /* Endpoint class request, sampling-frequency control, EP 0x81. */
    UCHAR bm = s[0];
    UCHAR req = s[1];
    UCHAR selector = s[3];
    UCHAR ep = s[4];
    ULONG wlen = usb_dbg_last_len;
    if ((bm & 0x7Fu) != 0x22u || selector != 0x01u || ep != 0x81u) {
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
            if (kn > 0 && huart2.gState == HAL_UART_STATE_READY) {
                HAL_UART_Transmit(&huart2, (uint8_t *)line, (uint16_t)kn, 30u);
            }
            return UX_ERROR;
        }
        stream_set_hz(hz);
        {
            char line[32];
            int kn = snprintf(line, sizeof line, "RATE,set,%lu\r\n", (unsigned long)hz);
            if (kn > 0 && huart2.gState == HAL_UART_STATE_READY) {
                HAL_UART_Transmit(&huart2, (uint8_t *)line, (uint16_t)kn, 30u);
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

/* +18 dB into PCM16. Input is a signed 24-bit sample in an int32. */
static int16_t mic_usb_pcm(int32_t s24)
{
    const int32_t bias = 1 << (MIC_USB_SHIFT - 1);
    int32_t value = (s24 >= 0 ? s24 + bias : s24 - bias) / (1 << MIC_USB_SHIFT);
    if (value > 32767) {
        return 32767;
    }
    if (value < -32768) {
        return -32768;
    }
    return (int16_t)value;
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
