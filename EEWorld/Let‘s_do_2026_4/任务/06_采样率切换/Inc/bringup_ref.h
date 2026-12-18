/* Reference only. Call the GPIO/UART HAL in the board adapter. */
#ifndef BRINGUP_REF_H
#define BRINGUP_REF_H
#include <stdbool.h>
#include <stdint.h>

/* UTF-8, full-width exclamation mark, followed by CR/LF. */
static const char greeting[] =
    "Hello EEPW & DigiKey " "\xE5\xBE\x97\xE6\x8D\xB7\xEF\xBC\x81" "\r\n";

static inline bool led_due(uint32_t now_ms, uint32_t *last_ms)
{
    if ((uint32_t)(now_ms - *last_ms) < 500u) return false;
    *last_ms = now_ms;
    return true;
}
#endif
