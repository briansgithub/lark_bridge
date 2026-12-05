#include "beep.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            return 1;                                                              \
        }                                                                          \
    } while (0)

int main(void)
{
    static int16_t block[2U * 4800U];
    s31_beep_t beep = {0};

    /* Idle mixes nothing. */
    CHECK(s31_beep_mix(&beep, block, 10U) == 0U);

    /* 50 ms at 48 kHz = 2400 frames, spread over two blocks. */
    s31_beep_start(&beep, 1000U, 50U, -6, 48000U);
    CHECK(beep.total_frames == 2400U);
    CHECK(s31_beep_mix(&beep, block, 2000U) == 2000U);
    CHECK(s31_beep_mix(&beep, block + 4000, 2000U) == 400U);
    CHECK(beep.total_frames == 0U);
    CHECK(block[0] == 0 && block[1] == 0); /* fade-in starts at zero */
    int peak = 0;
    for (size_t i = 0; i < 2U * 2400U; ++i) {
        if (abs(block[i]) > peak) peak = abs(block[i]);
    }
    CHECK(peak > 15000 && peak < 16500); /* -6 dBFS ~ 16422 */
    CHECK(abs(block[2U * 2399U]) < 200); /* fade-out ends near zero */
    CHECK(block[2U * 2400U] == 0);       /* nothing past the end */

    /* Mixing saturates instead of wrapping. */
    for (size_t i = 0; i < 2U * 4800U; ++i) block[i] = 30000;
    s31_beep_start(&beep, 1000U, 100U, 0, 48000U);
    s31_beep_mix(&beep, block, 4800U);
    for (size_t i = 0; i < 2U * 4800U; ++i) CHECK(block[i] >= -2768);
    puts("beep tests passed");
    return 0;
}
