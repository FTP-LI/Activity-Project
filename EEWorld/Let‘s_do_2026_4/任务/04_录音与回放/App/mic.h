/* B2: ICS-43434 continuous capture on I2S2 + GPDMA circular (Philips, 16 kHz, 32-bit slots). */
#ifndef MIC_H
#define MIC_H

#include <stdint.h>
#include "main.h"

/* Store handles and print the banner (call after MX_I2S2_Init). */
void mic_init(I2S_HandleTypeDef *hi2s);

/* Start circular DMA reception; returns HAL status (also printed on UART). */
HAL_StatusTypeDef mic_start(void);

/* Consume ready half-blocks, update 1 s statistics and send report lines. Call in main loop. */
void mic_service(void);

#endif
