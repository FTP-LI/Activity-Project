/* B2: ICS-43434 continuous capture on I2S2 + GPDMA circular (Philips, 16 kHz, 32-bit slots). */
#ifndef MIC_H
#define MIC_H

#include <stdint.h>
#include "main.h"

/* Store handles and print the banner (call after MX_I2S2_Init). */
void mic_init(I2S_HandleTypeDef *hi2s);

/* Program I2S for 16000 or 48000 Hz. Call only while DMA is stopped. */
HAL_StatusTypeDef mic_set_rate(uint32_t hz);

/* Start circular DMA reception; returns HAL status (also printed on UART). */
HAL_StatusTypeDef mic_start(void);

/* Stop I2S and DMA. Bit clock and WS stop. Sample count stays where it is. */
void mic_stop(void);

/* Samples accepted since boot. Frozen while mic_stop() is in effect. */
uint32_t mic_total_samples(void);

/* Consume ready half-blocks, update 1 s statistics and send report lines. */
void mic_service(void);

/* One-second report only, used while the microphone clock is stopped. */
void mic_idle(void);

#endif
