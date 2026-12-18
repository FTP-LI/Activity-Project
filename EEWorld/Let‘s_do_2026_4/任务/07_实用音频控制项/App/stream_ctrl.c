#include "stream_ctrl.h"
#include "stream_ref.h"
#include "mic.h"
#include "usb_audio.h"
#include "ux_api.h"
#include "ux_dcd_stm32.h"
#include "main.h"
#include <stdio.h>
#include <string.h>

extern UART_HandleTypeDef huart2;

enum { EV_ALT0 = 1, EV_ALT1 = 2, EV_SUSPEND = 3, EV_RESUME = 4, QCAP = 16 };

static StreamState st;
static uint8_t queue[QCAP];
static volatile uint8_t q_head, q_tail;
static uint32_t wfi_count, dma_starts;
static int sleep_announced, fault_announced;

static void post_event(uint8_t ev)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    uint8_t next = (uint8_t)((q_head + 1u) % QCAP);
    if (next != q_tail) {
        queue[q_head] = ev;
        q_head = next;
    }
    if (primask == 0u) {
        __enable_irq();
    }
}

static int pop_event(uint8_t *ev)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    int got = 0;
    if (q_tail != q_head) {
        *ev = queue[q_tail];
        q_tail = (uint8_t)((q_tail + 1u) % QCAP);
        got = 1;
    }
    if (primask == 0u) {
        __enable_irq();
    }
    return got;
}

static void pwr_log(const char *msg)
{
    char line[96];
    int n = snprintf(line, sizeof line, "PWR,%lu,%s\r\n", (unsigned long)HAL_GetTick(), msg);
    if (n <= 0) {
        return;
    }
    uint32_t t0 = HAL_GetTick();
    while (huart2.gState != HAL_UART_STATE_READY) {
        if ((uint32_t)(HAL_GetTick() - t0) > 40u) {
            return;
        }
    }
    HAL_UART_Transmit(&huart2, (uint8_t *)line, (uint16_t)n, 50u);
}

static UINT usb_change(ULONG code)
{
    if (code == UX_DCD_STM32_DEVICE_SUSPENDED) {
        post_event(EV_SUSPEND);
    } else if (code == UX_DCD_STM32_DEVICE_RESUMED) {
        post_event(EV_RESUME);
    }
    return UX_SUCCESS;
}

void stream_post_alt(int alt1)
{
    post_event(alt1 ? EV_ALT1 : EV_ALT0);
}

void stream_post_bus(int suspended)
{
    post_event(suspended ? EV_SUSPEND : EV_RESUME);
}

void stream_init(void)
{
    memset(&st, 0, sizeof st);
    st.wanted_hz = 16000u;
    _ux_system_slave->ux_system_slave_change_function = usb_change;
    pwr_log("boot,clock_off,wait_alt1");
}

static void do_stop(void)
{
    mic_stop();
    usb_audio_hold();
    st.running = false;
    st.actual_hz = 0u;
    sleep_announced = 0;
    char msg[48];
    snprintf(msg, sizeof msg, "STOP,samples=%lu", (unsigned long)mic_total_samples());
    pwr_log(msg);
}

static void do_start(void)
{
    uint32_t hz = st.wanted_hz;
    /* The ICS-43434 on these jumpers sounds clean at 16 kHz and harsh at
     * a 3 MHz bit clock. Always capture at 16 kHz. usb_audio upsamples
     * when the host asked for 48 kHz. */
    if (mic_set_rate(16000u) != HAL_OK || mic_start() != HAL_OK) {
        st.fault = true;
        st.running = false;
        st.actual_hz = 0u;
        fault_announced = 1;
        pwr_log("FAULT,i2s_start");
        return;
    }
    dma_starts++;
    st.fault = false;
    st.actual_hz = hz;
    st.running = true;
    sleep_announced = 0;
    fault_announced = 0;
    char msg[40];
    snprintf(msg, sizeof msg, "START,n=%lu,hz=%lu", (unsigned long)dma_starts, (unsigned long)hz);
    pwr_log(msg);
}

void stream_set_hz(uint32_t hz)
{
    if (hz == 16000u || hz == 48000u) {
        st.wanted_hz = hz;
    }
}

uint32_t stream_wanted_hz(void) { return st.wanted_hz; }
uint32_t stream_actual_hz(void) { return st.actual_hz; }

static void apply_event(uint8_t ev)
{
    switch (ev) {
    case EV_ALT0:
        st.alt1 = false;
        st.fault = false;
        pwr_log("ALT,0");
        break;
    case EV_ALT1:
        st.alt1 = true;
        pwr_log("ALT,1");
        break;
    case EV_SUSPEND:
        st.suspended = true;
        pwr_log("SUSPEND");
        break;
    case EV_RESUME:
        st.suspended = false;
        pwr_log("RESUME");
        break;
    default:
        break;
    }
}

static void sleep_if_idle(void)
{
    if (!sleep_announced) {
        pwr_log("SLEEP");
        sleep_announced = 1;
    }
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    if (q_tail == q_head) {
        wfi_count++;
        __WFI();
    }
    if (primask == 0u) {
        __enable_irq();
    }
}

void stream_service(void)
{
    st.configured = (_ux_system_slave->ux_system_slave_device.ux_slave_device_state == UX_DEVICE_CONFIGURED);
    if (!st.configured) {
        st.alt1 = false;
    }

    StreamAction action = STREAM_IDLE;
    for (int step = 0; step < 8; step++) {
        uint8_t ev = 0;
        int got = pop_event(&ev);
        if (got) {
            apply_event(ev);
        }
        if (!st.configured) {
            st.alt1 = false;
        }
        action = stream_next(&st);
        if (action == STREAM_STOP && st.running) {
            do_stop();
            continue;
        }
        if (action == STREAM_START && !st.running) {
            do_start();
            continue;
        }
        if (action == STREAM_FAULT) {
            if (!fault_announced) {
                pwr_log("FAULT");
                fault_announced = 1;
            }
            break;
        }
        if (!got) {
            break;
        }
    }

    if (st.running && action == STREAM_KEEP) {
        mic_service();
        usb_audio_task();
        return;
    }
    if (!st.running) {
        mic_idle();
        sleep_if_idle();
    }
}

uint32_t stream_running(void) { return st.running ? 1u : 0u; }
uint32_t stream_suspended(void) { return st.suspended ? 1u : 0u; }
uint32_t stream_wfi_count(void) { return wfi_count; }
uint32_t stream_dma_starts(void) { return dma_starts; }
