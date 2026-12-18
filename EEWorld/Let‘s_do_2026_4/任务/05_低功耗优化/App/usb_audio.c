/* B3: UAC1 microphone streaming task.
 * The B2 mic driver (App/mic.c) pushes 24-bit signed samples into MicFifo
 * (uac1_mic.h). When the host selects Alternate Setting 1 on the audio
 * streaming interface, this task pops samples at 1 ms cadence and submits
 * 16 kHz mono PCM16 little-endian frames to the USBX Audio class.
 *
 * ICS-43434 full scale is about 120 dB SPL, so a straight 24-to-16 shift
 * leaves normal speech near -45 dBFS and Voice Recorder playback is
 * unintelligible. MIC_USB_SHIFT 4 is +24 dB (divide by 16 instead of 256)
 * and still fits the loudest B2 speech peak (~426k raw) inside int16. */
#include "usb_audio.h"
#include "stream_ctrl.h"

#include "uac1_mic.h"
#include "mic_pcm.h"
#include "ux_device_class_audio.h"
#include <string.h>

#define MIC_USB_SHIFT 4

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

void usb_audio_hold(void)
{
    s_tx_started = 0;
    s_prefill = 0;
    s_last_ms = HAL_GetTick();
}


UINT usb_audio_control(UX_DEVICE_CLASS_AUDIO *audio, UX_SLAVE_TRANSFER *transfer)
{
    (void)audio;
    UCHAR *s = transfer -> ux_slave_transfer_request_setup;
    usb_dbg_ctrl_count++;
    usb_dbg_last_type = s[0];
    usb_dbg_last_req  = s[1];
    usb_dbg_last_val  = (ULONG)s[2] | ((ULONG)s[3] << 8);
    usb_dbg_last_idx  = (ULONG)s[4] | ((ULONG)s[5] << 8);
    usb_dbg_last_len  = (ULONG)s[6] | ((ULONG)s[7] << 8);
    return UX_ERROR;
}

/* +24 dB into PCM16. Input is a signed 24-bit sample in an int32. */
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
    /* Nominal 16 samples/ms. Nudge by one sample only when the FIFO is
     * clearly high or low, so a 16.000 kHz host and a 16.032 kHz I2S
     * do not walk the 1024-deep FIFO into an overflow. */
    uint32_t level = (uint32_t)mic_fifo.used;
    uint32_t count = 16u;
    if (level > 640u) {
        count = 17u;
    } else if ((level < 160u) && (level >= 15u)) {
        count = 15u;
    }

    /* Do not pull samples out of the FIFO until the USBX ring can take them.
     * A failed frame_write used to discard the packet and punch holes in speech. */
    if (usb_queue_full()) {
        usb_audio_overflows++;
        return;
    }

    int32_t tmp[17];
    size_t got = mic_pop(&mic_fifo, tmp, count);
    if (got < count) {
        usb_audio_underruns += (ULONG)(count - got);
    }
    UCHAR pkt[34];
    for (uint32_t i = 0; i < count; i++) {
        int16_t p = (i < got) ? mic_usb_pcm(tmp[i]) : (int16_t)0;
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
