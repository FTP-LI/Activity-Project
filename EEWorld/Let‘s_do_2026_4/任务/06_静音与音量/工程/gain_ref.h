/* Integer dB settings from -48 to 0. Compute gain on a control change only. */
#ifndef GAIN_REF_H
#define GAIN_REF_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <math.h>
#include "mic_pcm.h"

typedef struct { int16_t db256; bool mute; float gain; } MicLevel;
static inline MicLevel level_default(void)
{
    MicLevel level = {0, false, 1.0f};
    return level;
}
static inline bool level_set(MicLevel *s, uint8_t selector, const uint8_t *p, size_t len)
{
    if (!s || !p) return false;
    if (selector==1 && len==1 && p[0]<=1) {
        s->mute = (p[0]!=0);
        return true;
    }
    if (selector!=2 || len!=2) return false;
    int32_t raw = (int32_t)p[0] + (int32_t)p[1]*256;
    if (raw >= 32768) raw -= 65536;
    if (raw < -48*256 || raw > 0 || raw%256 != 0) return false;
    s->db256 = (int16_t)raw;
    s->gain = powf(10.0f, (float)raw/(20.0f*256.0f));
    return true;
}
/* Caller checks wLength against the returned length. */
static inline size_t level_get(const MicLevel *s, uint8_t selector, uint8_t request,
                               uint8_t out[2])
{
    if (selector==1 && request==0x81) { out[0]=(uint8_t)s->mute; return 1; }
    if (selector!=2) return 0;
    int16_t db;
    switch (request) {
    case 0x81: db=s->db256; break;
    case 0x82: db=-48*256; break;
    case 0x83: db=0; break;
    case 0x84: db=256; break;
    default: return 0;
    }
    out[0]=(uint8_t)db; out[1]=(uint8_t)((uint16_t)db>>8);
    return 2;
}
static inline int16_t level_apply(const MicLevel *s, int32_t sample24)
{
    return s->mute ? 0 : mic_s16((int32_t)((float)sample24*s->gain));
}
#endif
