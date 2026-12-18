/* Host-side check of rate_ref.h: 44100 is rejected, 16k and 48k round-trip. */
#include <stdio.h>
#include <stdint.h>
#include "../rate_ref.h"

static int expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL %s\n", msg);
        return 1;
    }
    printf("ok %s\n", msg);
    return 0;
}

int main(void)
{
    int rc = 0;
    uint32_t hz = 0;
    uint8_t bad[3] = {0x44, 0xAC, 0x00}; /* 44100 */
    uint8_t ok16[3] = {0x80, 0x3E, 0x00};
    uint8_t ok48[3] = {0x80, 0xBB, 0x00};
    uint8_t out[3];
    rc |= expect(!rate_decode(bad, 3, &hz) && hz == 0, "44100 rejected");
    rc |= expect(rate_decode(ok16, 3, &hz) && hz == 16000, "16000 accepted");
    rc |= expect(rate_decode(ok48, 3, &hz) && hz == 48000, "48000 accepted");
    rate_encode(16000, out);
    rc |= expect(out[0] == 0x80 && out[1] == 0x3E && out[2] == 0x00, "encode 16000");
    rate_encode(48000, out);
    rc |= expect(out[0] == 0x80 && out[1] == 0xBB && out[2] == 0x00, "encode 48000");
    rc |= expect(!rate_decode(ok16, 2, &hz), "short buffer rejected");
    return rc;
}
