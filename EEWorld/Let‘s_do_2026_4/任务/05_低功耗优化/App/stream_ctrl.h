/* A1: apply stream_ref.h outside USB callbacks.
 * Callbacks only enqueue. The main loop drains the queue, stops or
 * starts I2S, and sleeps with WFI while the microphone clock is off. */
#ifndef STREAM_CTRL_H
#define STREAM_CTRL_H
#include <stdint.h>

void stream_init(void);
void stream_post_alt(int alt1);
void stream_post_bus(int suspended);
void stream_service(void);

uint32_t stream_running(void);
uint32_t stream_suspended(void);
uint32_t stream_wfi_count(void);
uint32_t stream_dma_starts(void);
#endif
