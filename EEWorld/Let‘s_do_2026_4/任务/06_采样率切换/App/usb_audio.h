/* B3: UAC1 audio stream glue between the B2 microphone capture and USBX Audio class. */
#ifndef USB_AUDIO_H
#define USB_AUDIO_H

#include "main.h"
#include "ux_api.h"
#include "ux_device_class_audio.h"

void usb_audio_activate(VOID *instance);
void usb_audio_deactivate(VOID *instance);
void usb_audio_stream_change(UX_DEVICE_CLASS_AUDIO_STREAM *stream, ULONG alt_setting);
UINT usb_audio_control(UX_DEVICE_CLASS_AUDIO *audio, UX_SLAVE_TRANSFER *transfer);
void usb_audio_frame_done(UX_DEVICE_CLASS_AUDIO_STREAM *stream, ULONG actual_length);

/* Called from the main loop: packs 16 kHz left-slot samples into 1 ms USB frames. */
void usb_audio_task(void);

/* Drop the queued USB transmit so the next open prefills again. */
void usb_audio_hold(void);

/* Debug counters (readable in debugger / used in B3 logs). */
extern volatile ULONG usb_audio_packets;
extern volatile ULONG usb_audio_bytes;
extern volatile ULONG usb_audio_overflows;
extern volatile ULONG usb_audio_underruns;
extern volatile ULONG usb_audio_alt1_count;
extern volatile ULONG usb_audio_alt0_count;
extern volatile ULONG usb_audio_tx_starts;
extern volatile ULONG usb_dbg_frames_done;
extern volatile ULONG usb_dbg_ctrl_count, usb_dbg_activate, usb_dbg_last_type, usb_dbg_last_req, usb_dbg_last_val, usb_dbg_last_idx, usb_dbg_last_len;

#endif /* USB_AUDIO_H */
