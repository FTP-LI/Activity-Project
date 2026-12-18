/* UAC1 endpoint SET_CUR data stage. Validate setup tuple in the USB adapter. */
#ifndef RATE_REF_H
#define RATE_REF_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

static inline bool rate_decode(const uint8_t *p, size_t n, uint32_t *hz)
{
    if (!p || !hz || n != 3) return false;
    uint32_t value = p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16);
    if (value != 16000 && value != 48000) return false;
    *hz = value;
    return true;
}
static inline void rate_encode(uint32_t hz, uint8_t out[3])
{
    out[0]=(uint8_t)hz; out[1]=(uint8_t)(hz>>8); out[2]=(uint8_t)(hz>>16);
}
#endif
