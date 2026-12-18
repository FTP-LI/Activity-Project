/* B3: USBX device stack bring-up for the UAC1 microphone.
 * FS only (CN3, PA11/PA12, HSI48). Uses the STM32 USBX device controller port
 * ux_dcd_stm32_* (see Middlewares/ST/usbx/common/usbx_stm32_device_controllers). */
#include "app_usbx_device.h"
#include "ux_device_class_audio.h"
#include "ux_device_descriptors.h"
#include "usb_audio.h"
#include <string.h>
#include "main.h"
#include "ux_dcd_stm32.h"

extern PCD_HandleTypeDef hpcd_USB_DRD_FS;
extern void MX_USB_PCD_Init(void);

static UX_DEVICE_CLASS_AUDIO_PARAMETER audio_parameter;
static UX_DEVICE_CLASS_AUDIO_STREAM_PARAMETER audio_stream_parameter;

UINT MX_USBX_Device_Init(VOID)
{
    MX_USB_PCD_Init();

    if (MX_USBX_Device_Stack_Init() != UX_SUCCESS) {
        return UX_ERROR;
    }

    HAL_PCD_Start(&hpcd_USB_DRD_FS);
    return UX_SUCCESS;
}

UINT MX_USBX_Device_Stack_Init(void)
{
    UCHAR *device_framework_high_speed;
    UCHAR *device_framework_full_speed;
    ULONG device_framework_hs_length;
    ULONG device_framework_fs_length;
    ULONG string_framework_length;
    ULONG language_id_framework_length;
    UCHAR *string_framework;
    UCHAR *language_id_framework;

    device_framework_high_speed = USBD_Get_Device_Framework_Speed(USBD_HIGH_SPEED, &device_framework_hs_length);
    device_framework_full_speed = USBD_Get_Device_Framework_Speed(USBD_FULL_SPEED, &device_framework_fs_length);
    string_framework = USBD_Get_String_Framework(&string_framework_length);
    language_id_framework = USBD_Get_Language_Id_Framework(&language_id_framework_length);

    if (ux_device_stack_initialize(device_framework_high_speed, device_framework_hs_length,
                                   device_framework_full_speed, device_framework_fs_length,
                                   string_framework, string_framework_length,
                                   language_id_framework, language_id_framework_length,
                                   UX_NULL) != UX_SUCCESS) {
        return UX_ERROR;
    }

    memset(&audio_parameter, 0, sizeof audio_parameter);
    memset(&audio_stream_parameter, 0, sizeof audio_stream_parameter);

    /* AudioControl interface is 0; AudioStreaming interface is 1, stream index 0. */
    audio_parameter.ux_device_class_audio_parameter_master_interface = 0u;
    audio_parameter.ux_device_class_audio_parameter_callbacks.ux_slave_class_audio_instance_activate = usb_audio_activate;
    audio_parameter.ux_device_class_audio_parameter_callbacks.ux_slave_class_audio_instance_deactivate = usb_audio_deactivate;
    audio_parameter.ux_device_class_audio_parameter_callbacks.ux_device_class_audio_control_process = usb_audio_control;
    audio_parameter.ux_device_class_audio_parameter_streams_nb = 1u;
    audio_parameter.ux_device_class_audio_parameter_streams = &audio_stream_parameter;

    /* One IN isochronous stream. 128-byte frames hold a 48 kHz packet
     * (49 samples, 98 bytes) plus the USBX length header. */
    audio_stream_parameter.ux_device_class_audio_stream_parameter_task_function = ux_device_class_audio_write_task_function;
    audio_stream_parameter.ux_device_class_audio_stream_parameter_callbacks.ux_device_class_audio_stream_change = usb_audio_stream_change;
    audio_stream_parameter.ux_device_class_audio_stream_parameter_callbacks.ux_device_class_audio_stream_frame_done = usb_audio_frame_done;
    audio_stream_parameter.ux_device_class_audio_stream_parameter_max_frame_buffer_size = 128u;
    audio_stream_parameter.ux_device_class_audio_stream_parameter_max_frame_buffer_nb = 8u;

    if (ux_device_stack_class_register(_ux_system_slave_class_audio_name,
                                       ux_device_class_audio_entry,
                                       1u,   /* configuration number */
                                       0u,   /* AudioControl interface */
                                       &audio_parameter) != UX_SUCCESS) {
        return UX_ERROR;
    }

    /* uac1_mic.h emits a plain UAC1 configuration without IAD (112 bytes with
     * both rates and the feature unit):
     * AudioControl is interface 0 and AudioStreaming is interface 1. USBX core
     * only auto-binds the first interface of a class unless an IAD groups them,
     * so bind interface 1 (streaming) to the same audio class explicitly.
     * This lets SET_INTERFACE(1, alt=1) reach _ux_device_class_audio_change(). */
    _ux_system_slave -> ux_system_slave_interface_class_array[1] =
        &_ux_system_slave -> ux_system_slave_class_array[0];

    /* Link the STM32 USB DRD FS controller driver to the PCD handle. */
    ux_dcd_stm32_initialize((ULONG)USB_DRD_FS, (ULONG)&hpcd_USB_DRD_FS);

    return UX_SUCCESS;
}

UINT MX_USBX_Device_Stack_DeInit(VOID)
{
    if (ux_dcd_stm32_uninitialize((ULONG)USB_DRD_FS, (ULONG)&hpcd_USB_DRD_FS) != UX_SUCCESS) {
        return UX_ERROR;
    }
    if (ux_device_stack_class_unregister(_ux_system_slave_class_audio_name, ux_device_class_audio_entry) != UX_SUCCESS) {
        return UX_ERROR;
    }
    if (ux_device_stack_uninitialize() != UX_SUCCESS) {
        return UX_ERROR;
    }
    return UX_SUCCESS;
}

VOID USBX_Device_Process(VOID *arg)
{
    (void)arg;
    ux_device_stack_tasks_run();
}
