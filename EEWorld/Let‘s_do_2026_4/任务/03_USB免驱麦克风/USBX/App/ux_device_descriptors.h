/* B3: Minimal UAC1 microphone device framework (FS only) for USBX.
 * Device descriptor + one configuration descriptor (100 bytes from uac1_mic.h)
 * and ST-format string/language frameworks. */
#ifndef UX_DEVICE_DESCRIPTORS_H
#define UX_DEVICE_DESCRIPTORS_H

#include "ux_api.h"
#include "uac1_mic.h"

#define USBD_HIGH_SPEED           1u
#define USBD_FULL_SPEED           0u
#define USBD_LANGID_STRING        0x0409u
#define USBD_IDX_MFC_STR          1u
#define USBD_IDX_PRODUCT_STR      2u
#define USBD_IDX_SERIAL_STR       3u

extern UCHAR USBD_string_framework[];
extern UCHAR USBD_language_id_framework[];
extern ULONG USBD_string_framework_len;
extern ULONG USBD_language_id_framework_len;

UCHAR *USBD_Get_Device_Framework_Speed(UCHAR Speed, ULONG *Length);
UCHAR *USBD_Get_String_Framework(ULONG *Length);
UCHAR *USBD_Get_Language_Id_Framework(ULONG *Length);

/* Expose the generated configuration bytes (used for B3_descriptor.txt). */
const UCHAR *USBD_Get_Config_Descriptor(ULONG *Length);

#endif /* UX_DEVICE_DESCRIPTORS_H */
