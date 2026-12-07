#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge_sco.h"

static int failures;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);   \
            ++failures;                                                                \
        }                                                                              \
    } while (0)

/* What the S31 sends: each phone sample repeated 48000/rate times, both channels. */
static size_t expand(const int16_t *mono, size_t n, uint32_t rate, int16_t *stereo)
{
    size_t factor = 48000U / rate, frames = 0U;
    for (size_t i = 0U; i < n; i++) {
        for (size_t r = 0U; r < factor; r++, frames++) {
            stereo[2U * frames] = mono[i];
            stereo[2U * frames + 1U] = mono[i];
        }
    }
    return frames;
}

static void test_rates(void)
{
    bridge_sco_down_t d;
    CHECK(!bridge_sco_down_init(&d, 44100U) && d.factor == 0U);
    CHECK(bridge_sco_down_init(&d, 8000U) && d.factor == 6U);
    CHECK(bridge_sco_down_init(&d, 16000U) && d.factor == 3U);
    int16_t in[4] = {1, 2, 3, 4}, out[4];
    CHECK(!bridge_sco_down_init(&d, 0U));
    CHECK(bridge_sco_down_run(&d, in, 2U, out, 4U) == 0U); /* uninitialised rate */
}

/* Same phone and car rate: the phone's samples come back exactly, across any
 * split of the I2S blocks. */
static void test_same_rate_is_exact(void)
{
    static const uint32_t rates[] = {8000U, 16000U};
    for (size_t r = 0U; r < 2U; r++) {
        int16_t mono[160], back[160];
        static int16_t stereo[160U * 6U * 2U];
        for (size_t i = 0U; i < 160U; i++) {
            mono[i] = (int16_t)((int)(i * 409U % 65536U) - 32768);
        }
        mono[0] = 32767;
        mono[1] = -32768;
        size_t frames = expand(mono, 160U, rates[r], stereo);
        bridge_sco_down_t d;
        CHECK(bridge_sco_down_init(&d, rates[r]));
        size_t got = 0U, at = 0U;
        size_t chunks[] = {1U, 7U, 480U, 5U, 2000U};
        for (size_t c = 0U; at < frames; c = (c + 1U) % 5U) {
            size_t n = chunks[c] < frames - at ? chunks[c] : frames - at;
            got += bridge_sco_down_run(&d, stereo + 2U * at, n, back + got, 160U - got);
            at += n;
        }
        CHECK(got == 160U);
        CHECK(memcmp(mono, back, sizeof(mono)) == 0);
    }
}

/* 16 kHz phone into an 8 kHz car: pairs are averaged; stereo channels are mixed. */
static void test_16k_to_8k_and_downmix(void)
{
    int16_t mono[4] = {1000, 3000, -2000, -4000};
    int16_t stereo[4U * 3U * 2U], out[4];
    size_t frames = expand(mono, 4U, 16000U, stereo);
    bridge_sco_down_t d;
    CHECK(bridge_sco_down_init(&d, 8000U));
    CHECK(bridge_sco_down_run(&d, stereo, frames, out, 4U) == 2U);
    CHECK(out[0] == 2000 && out[1] == -3000);

    int16_t lr[6U * 2U];
    for (size_t i = 0U; i < 6U; i++) {
        lr[2U * i] = 600;
        lr[2U * i + 1U] = -200;
    }
    CHECK(bridge_sco_down_init(&d, 8000U));
    CHECK(bridge_sco_down_run(&d, lr, 6U, out, 4U) == 1U && out[0] == 200);
    /* Output capacity limits the samples written. */
    int16_t big[12U * 2U] = {0};
    CHECK(bridge_sco_down_init(&d, 8000U));
    CHECK(bridge_sco_down_run(&d, big, 12U, out, 1U) == 1U);
}

static void test_fill_policy(void)
{
    bridge_sco_fill_t f;
    bridge_sco_fill_init(&f, 480U, 1920U);
    /* Not primed: nothing is read until `start` bytes wait. */
    CHECK(!bridge_sco_fill_read_ok(&f, 60U, 60U));
    CHECK(!bridge_sco_fill_read_ok(&f, 479U, 60U));
    CHECK(bridge_sco_fill_read_ok(&f, 480U, 60U) && f.primed);
    /* Primed: every full packet goes, a short queue waits without re-priming. */
    CHECK(bridge_sco_fill_read_ok(&f, 60U, 60U));
    CHECK(!bridge_sco_fill_read_ok(&f, 59U, 60U) && f.primed);
    CHECK(bridge_sco_fill_read_ok(&f, 120U, 60U));
    CHECK(!bridge_sco_fill_read_ok(&f, 120U, 0U));
    /* Within max: no drop. Above: drop down to start (after the new bytes). */
    CHECK(bridge_sco_fill_drop(&f, 1000U, 160U) == 0U && f.slips == 0U);
    CHECK(bridge_sco_fill_drop(&f, 1800U, 160U) == 1800U - 320U && f.slips == 1U);
    CHECK(bridge_sco_fill_drop(&f, 1919U, 160U) % 2U == 0U && f.slips == 2U);
    /* An incoming block larger than start empties the queue. */
    CHECK(bridge_sco_fill_drop(&f, 1900U, 600U) == 1900U);
    /* max below start is raised to start. */
    bridge_sco_fill_init(&f, 480U, 100U);
    CHECK(f.max == 480U);
}

static void test_level(void)
{
    int16_t s[4] = {100, -100, 300, -32768};
    CHECK(bridge_sco_level(s, 4U) == (100U + 100U + 300U + 32768U) / 4U);
    CHECK(bridge_sco_level(s, 0U) == 0U && bridge_sco_level(NULL, 4U) == 0U);
}

int main(void)
{
    test_rates();
    test_same_rate_is_exact();
    test_16k_to_8k_and_downmix();
    test_fill_policy();
    test_level();
    if (failures != 0) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return EXIT_FAILURE;
    }
    puts("bridge_sco tests passed");
    return EXIT_SUCCESS;
}
