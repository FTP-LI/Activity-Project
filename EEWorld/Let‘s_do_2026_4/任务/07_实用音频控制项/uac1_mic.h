/* Single-function full-speed UAC1 microphone. Configuration only.
 * Caller supplies bmAttributes and bMaxPower in units of 2 mA.
 * Define neither VID/PID nor strings here. AC=0, AS=1, EP=0x81. */
#ifndef UAC1_MIC_H
#define UAC1_MIC_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>

enum { UAC_MAX_CONFIG = 112, MIC_FIFO_CAP = 1024 };

static inline size_t uac_config(uint8_t *out, size_t cap, bool dual, bool controls,
                                uint8_t attrs, uint8_t power_2ma)
{
    const uint8_t total = (uint8_t)(100u + (dual ? 3u : 0u) + (controls ? 9u : 0u));
    if (!out || cap < total || (attrs != 0x80 && attrs != 0xc0) || power_2ma > 250)
        return 0;
    const uint8_t ac[] = {
        9, 2, total, 0, 2, 1, 0, attrs, power_2ma,
        9, 4, 0, 0, 0, 1, 1, 0, 0,
        9, 0x24, 1, 0, 1, controls ? 39 : 30, 0, 1, 1,
        12, 0x24, 2, 1, 1, 2, 0, 1, 0, 0, 0, 0
    };
    /* Mute|volume on channel 1, master left empty. Windows UAC1 does not
     * send Feature Unit requests when only the master channel has controls. */
    const uint8_t fu[] = {9, 0x24, 6, 2, 1, 1, 0, 3, 0};
    const uint8_t as[] = {
        9, 0x24, 3, 3, 1, 1, 0, controls ? 2 : 1, 0,
        9, 4, 1, 0, 0, 1, 2, 0, 0,
        9, 4, 1, 1, 1, 1, 2, 0, 0,
        7, 0x24, 1, 3, 1, 1, 0,
        dual ? 14 : 11, 0x24, 2, 1, 1, 2, 16, dual ? 2 : 1, 0x80, 0x3e, 0
    };
    const uint8_t more[] = {0x80, 0xbb, 0};
    const uint8_t ep[] = {
        9, 5, 0x81, 5, dual ? 98 : 34, 0, 1, 0, 0,
        7, 0x25, 1, dual ? 1 : 0, 0, 0, 0
    };
    size_t n = 0;
    memcpy(out+n, ac, sizeof ac); n += sizeof ac;
    if (controls) { memcpy(out+n, fu, sizeof fu); n += sizeof fu; }
    memcpy(out+n, as, sizeof as); n += sizeof as;
    if (dual) { memcpy(out+n, more, sizeof more); n += sizeof more; }
    memcpy(out+n, ep, sizeof ep); n += sizeof ep;
    return n;
}

/* Serialize all operations in ONE worker. This is not an ISR-safe queue.
 * Elements are signed 24-bit values inside int32_t so gain can precede PCM16. */
typedef struct {
    int32_t samples[MIC_FIFO_CAP];
    size_t head, used;
} MicFifo;

static inline void mic_clear(MicFifo *f) { f->head = f->used = 0; }
static inline size_t mic_push(MicFifo *f, const int32_t *src, size_t n)
{
    size_t free_count = MIC_FIFO_CAP - f->used;
    if (n > free_count) n = free_count;
    for (size_t i=0; i<n; ++i)
        f->samples[(f->head + f->used + i) % MIC_FIFO_CAP] = src[i];
    f->used += n;
    return n;
}
static inline size_t mic_pop(MicFifo *f, int32_t *dst, size_t n)
{
    if (n > f->used) n = f->used;
    for (size_t i=0; i<n; ++i) dst[i] = f->samples[(f->head+i) % MIC_FIFO_CAP];
    f->head = (f->head + n) % MIC_FIFO_CAP;
    f->used -= n;
    return n;
}
#endif
