/* A3: UAC1 microphone device framework.
 * Device descriptor: VID 0x0483, PID 0x5741, bcdDevice 1.01, one configuration.
 * Configuration descriptor: uac_config(dual=true, controls=true) -> 112 bytes.
 * Discrete rates 16000 and 48000, plus Feature Unit mute and volume.
 * Strings use ST/USBX "string framework" layout: [langid lo][langid hi][idx][ascii len][ascii...] */
#include "ux_device_descriptors.h"
#include <string.h>

#define DEV_DESC_LEN     18u
#define CFG_DESC_LEN     112u
#define FRAMEWORK_LEN    (DEV_DESC_LEN + CFG_DESC_LEN)
#define STR_MANUFACTURER "EEWorld"
#define STR_PRODUCT      "NUCLEO-H533RE UAC1 Mic"
#define STR_SERIAL       "0001"

static UCHAR framework[FRAMEWORK_LEN];
static UCHAR config_copy[CFG_DESC_LEN];
static int built;

UCHAR USBD_string_framework[128];
UCHAR USBD_language_id_framework[2];
ULONG USBD_string_framework_len;
ULONG USBD_language_id_framework_len;

static void append_string(ULONG *pos, UCHAR idx, const char *s)
{
    UCHAR n = (UCHAR)strlen(s);
    USBD_string_framework[(*pos)++] = (UCHAR)(USBD_LANGID_STRING & 0xFFu);
    USBD_string_framework[(*pos)++] = (UCHAR)(USBD_LANGID_STRING >> 8);
    USBD_string_framework[(*pos)++] = idx;
    USBD_string_framework[(*pos)++] = n;
    memcpy(&USBD_string_framework[*pos], s, n);
    *pos += n;
}

static void build_framework(void)
{
    static const UCHAR dev[DEV_DESC_LEN] = {
        18, 0x01,             /* bLength, DEVICE */
        0x00, 0x02,           /* bcdUSB 2.00 */
        0x00, 0x00, 0x00,     /* class/subclass/protocol: per interface */
        64,                   /* bMaxPacketSize0 */
        0x83, 0x04,           /* idVendor 0x0483 */
        0x41, 0x57,           /* idProduct 0x5741 (0x5740 is taken by ST VCP/usbser) */
        0x01, 0x01,           /* bcdDevice 1.01: Windows reloads after the feature unit */
        USBD_IDX_MFC_STR, USBD_IDX_PRODUCT_STR, USBD_IDX_SERIAL_STR,
        0x01                  /* bNumConfigurations */
    };
    ULONG pos = 0;

    memcpy(framework, dev, DEV_DESC_LEN);
    memset(config_copy, 0, sizeof config_copy);
    if (uac_config(config_copy, sizeof config_copy, true, true, 0x80u, 100u) != CFG_DESC_LEN) {
        /* keep zeros; should never happen */
        return;
    }
    memcpy(framework + DEV_DESC_LEN, config_copy, CFG_DESC_LEN);

    append_string(&pos, USBD_IDX_MFC_STR, STR_MANUFACTURER);
    append_string(&pos, USBD_IDX_PRODUCT_STR, STR_PRODUCT);
    append_string(&pos, USBD_IDX_SERIAL_STR, STR_SERIAL);
    USBD_string_framework_len = pos;

    USBD_language_id_framework[0] = (UCHAR)(USBD_LANGID_STRING & 0xFFu);
    USBD_language_id_framework[1] = (UCHAR)(USBD_LANGID_STRING >> 8);
    USBD_language_id_framework_len = 2u;
    built = 1;
}

UCHAR *USBD_Get_Device_Framework_Speed(UCHAR Speed, ULONG *Length)
{
    (void)Speed;
    if (!built) build_framework();
    *Length = FRAMEWORK_LEN;
    return framework;
}

UCHAR *USBD_Get_String_Framework(ULONG *Length)
{
    if (!built) build_framework();
    *Length = USBD_string_framework_len;
    return USBD_string_framework;
}

UCHAR *USBD_Get_Language_Id_Framework(ULONG *Length)
{
    if (!built) build_framework();
    *Length = USBD_language_id_framework_len;
    return USBD_language_id_framework;
}

const UCHAR *USBD_Get_Config_Descriptor(ULONG *Length)
{
    if (!built) build_framework();
    *Length = CFG_DESC_LEN;
    return config_copy;
}
