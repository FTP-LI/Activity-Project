/* Decision layer only. Keep one owner, apply transitions outside callbacks.
 * "running" means DMA is active. USB prefill, settling and power entry belong
 * to the board adapter. Update actual_hz only after hardware success. */
#ifndef STREAM_REF_H
#define STREAM_REF_H
#include <stdint.h>
#include <stdbool.h>
typedef struct {
    bool configured, alt1, suspended, running, fault;
    uint32_t wanted_hz, actual_hz;
} StreamState;
typedef enum { STREAM_IDLE, STREAM_START, STREAM_STOP, STREAM_KEEP, STREAM_FAULT } StreamAction;
static inline StreamAction stream_next(const StreamState *s)
{
    bool want = s->configured && s->alt1 && !s->suspended && !s->fault;
    if (s->running && (!want || s->wanted_hz != s->actual_hz))
        return STREAM_STOP;
    if (s->fault) return STREAM_FAULT;
    if (!want) return STREAM_IDLE;
    if (s->wanted_hz != 16000 && s->wanted_hz != 48000) return STREAM_FAULT;
    return s->running ? STREAM_KEEP : STREAM_START;
}
#endif
