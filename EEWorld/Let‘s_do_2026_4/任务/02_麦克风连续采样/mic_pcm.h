/* Assumes a complete 32-bit slot, with valid bits 31..8.
 * Use only AFTER verifying the actual RXDR and DMA alignment. */
#ifndef MIC_PCM_H
#define MIC_PCM_H
#include <stdint.h>

static inline int32_t mic_unpack(uint32_t slot)
{
    uint32_t raw = slot >> 8;
    return (int32_t)(raw ^ 0x00800000u) - 0x00800000;
}

/* Round the sample to the nearest PCM16 value and saturate both ends.
 * Valid input range is -8388608 .. 8388607. */
static inline int16_t mic_s16(int32_t s24)
{
    int32_t value = (s24 >= 0 ? s24 + 128 : s24 - 128) / 256;
    if (value > 32767) return 32767;
    if (value < -32768) return -32768;
    return (int16_t)value;
}
#endif
