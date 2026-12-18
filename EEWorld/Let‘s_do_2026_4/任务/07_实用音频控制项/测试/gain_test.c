/* Host check of gain_ref.h and the A3 feature-unit descriptor bytes.
 * -6 dB is 0xFA00 (bytes 00 FA). Fixed-sample RMS ratio is about 0.501. */
#include <stdio.h>
#include <stdint.h>
#include <math.h>
#include "../gain_ref.h"
#include "../uac1_mic.h"

static int fails;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL %s\n", msg);
        fails++;
    } else {
        printf("ok %s\n", msg);
    }
}

static int16_t apply_makeup(const MicLevel *s, int32_t s24)
{
    return level_apply(s, s24 * 8);
}

int main(void)
{
    MicLevel level = level_default();
    uint8_t m6[2] = {0x00, 0xFA};
    uint8_t back[2] = {0x00, 0x00};
    uint8_t plus[2] = {0x00, 0x01};
    uint8_t odd[2] = {0x80, 0xFA};
    uint8_t too_low[2] = {0x00, 0xCF}; /* -49 dB = -12544 = 0xCF00 */
    uint8_t mute_on[1] = {1};
    uint8_t mute_off[1] = {0};
    uint8_t got[2];
    uint8_t desc[UAC_MAX_CONFIG];
    size_t n;
    int i;
    int fu = -1;
    /* After the firmware's +18 dB (x8) this is 2,560,000, which mic_s16
     * turns into PCM16 10000. Loud enough to see -6 dB, quiet enough not to clip. */
    const int32_t sample = 320000;
    int16_t full;
    int16_t half;
    double ratio;

    expect(level.db256 == 0 && !level.mute && level.gain == 1.0f, "default 0 dB unmuted");
    expect(!level_set(&level, 2, plus, 2), "reject +1 dB");
    expect(!level_set(&level, 2, odd, 2), "reject non-integer dB");
    expect(!level_set(&level, 2, too_low, 2), "reject -49 dB");
    expect(level.db256 == 0 && level.gain == 1.0f, "rejected sets leave 0 dB");

    expect(level_set(&level, 2, m6, 2), "accept -6 dB");
    expect(level.db256 == -6 * 256, "db256 is -1536");
    expect(fabsf(level.gain - powf(10.0f, -6.0f / 20.0f)) < 1e-6f, "gain is 10^(-6/20)");
    expect(level_get(&level, 2, 0x81, got) == 2 && got[0] == 0x00 && got[1] == 0xFA, "GET_CUR -6 dB");
    expect(level_get(&level, 2, 0x82, got) == 2 && got[0] == 0x00 && got[1] == 0xD0, "GET_MIN -48 dB");
    expect(level_get(&level, 2, 0x83, got) == 2 && got[0] == 0x00 && got[1] == 0x00, "GET_MAX 0 dB");
    expect(level_get(&level, 2, 0x84, got) == 2 && got[0] == 0x00 && got[1] == 0x01, "GET_RES 1 dB");

    full = apply_makeup(&level, sample); /* still -6 dB */
    expect(level_set(&level, 2, back, 2), "back to 0 dB");
    half = full;
    full = apply_makeup(&level, sample);
    ratio = (double)half / (double)full;
    printf("fixed sample 0 dB -> %d, -6 dB -> %d, ratio %.4f\n", full, half, ratio);
    expect(full == 10000, "0 dB makeup is PCM16 10000");
    expect(ratio > 0.490 && ratio < 0.512, "fixed-sample ratio about 0.501");

    expect(level_set(&level, 1, mute_on, 1) && level.mute, "mute");
    expect(apply_makeup(&level, sample) == 0, "muted sample is zero");
    expect(level.db256 == 0, "mute keeps the volume");
    expect(level_get(&level, 1, 0x81, got) == 1 && got[0] == 1, "GET_CUR mute");
    expect(level_set(&level, 1, mute_off, 1) && !level.mute, "unmute");
    expect(apply_makeup(&level, sample) == full, "unmute restores 0 dB");

    n = uac_config(desc, sizeof desc, true, false, 0x80, 100);
    expect(n == 103, "dual without controls is 103 bytes");
    n = uac_config(desc, sizeof desc, true, true, 0x80, 100);
    expect(n == 112, "dual with controls is 112 bytes");
    for (i = 0; i + 8 < (int)n; i++) {
        if (desc[i] == 9 && desc[i + 1] == 0x24 && desc[i + 2] == 6) {
            fu = i;
            break;
        }
    }
    expect(fu >= 0, "feature unit present");
    if (fu >= 0) {
        printf("feature unit:");
        for (i = 0; i < 9; i++) {
            printf(" %02X", desc[fu + i]);
        }
        printf("\n");
        expect(desc[fu + 3] == 2 && desc[fu + 4] == 1, "unit 2 source input 1");
        expect(desc[fu + 6] == 0 && desc[fu + 7] == 0x03, "mute|volume on channel 1");
    }
    return fails ? 1 : 0;
}
