/* B3: USBX device application header (UAC1 microphone, standalone mode). */
#ifndef __APP_USBX_DEVICE_H__
#define __APP_USBX_DEVICE_H__

#include "ux_api.h"

UINT MX_USBX_Device_Init(VOID);
UINT MX_USBX_Device_Stack_Init(VOID);
UINT MX_USBX_Device_Stack_DeInit(VOID);
VOID USBX_Device_Process(VOID *arg);

#endif /* __APP_USBX_DEVICE_H__ */
