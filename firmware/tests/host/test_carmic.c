#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge_carmic.h"

static int failures;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);   \
            ++failures;                                                                \
        }                                                                              \
    } while (0)

static bridge_carmic_t mic;

static void push(uint16_t seq, uint32_t rate, int16_t value, size_t n, uint32_t now)
{
    int16_t pcm[BRIDGE_CARMIC_FRAME_SAMPLES];
    uint8_t payload[1U + 2U * BRIDGE_CARMIC_FRAME_SAMPLES];
    for (size_t i = 0U; i < n; i++) {
        pcm[i] = value;
    }
    size_t len = bridge_carmic_encode(rate, pcm, n, payload, sizeof(payload));
    CHECK(len == 1U + 2U * n);
    CHECK(bridge_carmic_push(&mic, seq, payload, len, now));
}

static void test_encode(void)
{
    int16_t pcm[2] = {0x1234, -2};
    uint8_t out[8];
    CHECK(bridge_carmic_encode(16000U, pcm, 2U, out, sizeof(out)) == 5U);
    CHECK(out[0] == 16U && out[1] == 0x34U && out[2] == 0x12U && out[3] == 0xFEU && out[4] == 0xFFU);
    CHECK(bridge_carmic_encode(44100U, pcm, 2U, out, sizeof(out)) == 0U);
    CHECK(bridge_carmic_encode(8000U, pcm, 2U, out, 4U) == 0U);
    CHECK(bridge_carmic_encode(8000U, pcm, BRIDGE_CARMIC_FRAME_SAMPLES + 1U, out, 1000U) == 0U);
    /* The payload fits one link packet. */
    CHECK(1U + 2U * BRIDGE_CARMIC_FRAME_SAMPLES <= 128U);
}

static void test_bad_payloads(void)
{
    bridge_carmic_init(&mic);
    uint8_t odd[4] = {8U, 1U, 2U, 3U};
    uint8_t rate[3] = {44U, 1U, 2U};
    CHECK(!bridge_carmic_push(&mic, 0U, odd, sizeof(odd), 0U));
    CHECK(!bridge_carmic_push(&mic, 0U, rate, sizeof(rate), 0U));
    CHECK(!bridge_carmic_push(&mic, 0U, odd, 1U, 0U));
    CHECK(mic.bad == 3U && mic.packets == 0U && !bridge_carmic_active(&mic, 0U));
}

static void test_prime_and_interpolate(void)
{
    bridge_carmic_init(&mic);
    int16_t out[BRIDGE_CARMIC_START_SAMPLES];
    /* 8 kHz: 60 samples become 120 at 16 kHz. */
    push(0U, 8000U, 1000, 60U, 0U);
    CHECK(mic.count == 120U);
    CHECK(mic.ring[0] == 500 && mic.ring[1] == 1000 && mic.ring[2] == 1000);
    CHECK(!bridge_carmic_read(&mic, out, 40U) && out[0] == 0); /* not primed */
    for (uint16_t s = 1U; s < 6U; s++) {
        push(s, 8000U, 1000, 60U, s);
    }
    CHECK(mic.count == 720U && mic.underruns == 0U && mic.lost == 0U);
    CHECK(bridge_carmic_read(&mic, out, 40U) && out[0] == 500 && out[1] == 1000);
    CHECK(bridge_carmic_active(&mic, 5U + BRIDGE_CARMIC_ACTIVE_MS - 1U));
    CHECK(!bridge_carmic_active(&mic, 5U + BRIDGE_CARMIC_ACTIVE_MS));
    /* Drain to an underrun: counted once, then silence until primed again. */
    while (bridge_carmic_read(&mic, out, 40U)) {
    }
    CHECK(mic.underruns == 1U && !mic.primed);
    CHECK(!bridge_carmic_read(&mic, out, 40U) && mic.underruns == 1U);
}

static void test_loss_and_slip(void)
{
    bridge_carmic_init(&mic);
    push(10U, 16000U, 7, 60U, 0U);
    push(13U, 16000U, 7, 60U, 0U); /* 11 and 12 lost */
    CHECK(mic.lost == 2U);
    push(5000U, 16000U, 7, 60U, 0U); /* sender restarted */
    CHECK(mic.lost == 3U);
    /* Fill past the max: drops back to the start margin, one slip each time. */
    for (uint16_t s = 5001U; mic.slips == 0U; s++) {
        push(s, 16000U, 7, 60U, 0U);
        CHECK(mic.count <= BRIDGE_CARMIC_MAX_SAMPLES);
    }
    CHECK(mic.count == BRIDGE_CARMIC_START_SAMPLES);
    /* After a pause the leftovers are dropped: only the new packet is queued. */
    push(9000U, 16000U, 7, 60U, BRIDGE_CARMIC_ACTIVE_MS);
    CHECK(mic.count == 60U && !mic.primed);
    bridge_carmic_flush(&mic);
    CHECK(mic.count == 0U && mic.slips == 1U && mic.packets > 0U);
}

static void test_level(void)
{
    bridge_carmic_init(&mic);
    int16_t out[60];
    for (uint16_t s = 0U; s < 300U; s++) {
        push(s, 16000U, (s & 1U) ? 300 : -300, 60U, 0U);
        (void)bridge_carmic_read(&mic, out, 60U);
    }
    CHECK(mic.level == 300U);
}

static void test_fade(void)
{
    enum { N = 400 };
    static int16_t usb[N], car[N], out[N];
    for (size_t i = 0U; i < N; i++) {
        usb[i] = 1000;
        car[i] = -1000;
    }
    const int16_t *const sources[BRIDGE_MIC_SOURCES] = {usb, car};
    bridge_mic_fade_t fade;
    bridge_mic_fade_init(&fade, BRIDGE_MIC_USB);
    bridge_mic_fade_run(&fade, BRIDGE_MIC_USB, sources, out, 10U);
    CHECK(out[0] == 1000 && out[9] == 1000 && fade.switches == 0U);
    bridge_mic_fade_run(&fade, BRIDGE_MIC_CAR, sources, out, N);
    CHECK(fade.switches == 1U && fade.current == BRIDGE_MIC_CAR);
    /* Down from the USB mic, through zero, up on the car mic; no step bigger than one gain step. */
    int max_step = 0;
    int16_t prev = 1000;
    for (size_t i = 0U; i < N; i++) {
        int step = abs(out[i] - prev);
        if (step > max_step) {
            max_step = step;
        }
        prev = out[i];
    }
    CHECK(max_step <= 1000 / (int)BRIDGE_MIC_FADE_SAMPLES + 1);
    CHECK(out[BRIDGE_MIC_FADE_SAMPLES - 1U] == 0 || out[BRIDGE_MIC_FADE_SAMPLES] == 0);
    CHECK(out[N - 1] == -1000);
    /* Switching back half-way through a fade-in turns around without a jump. */
    bridge_mic_fade_run(&fade, BRIDGE_MIC_USB, sources, out, 50U);
    CHECK(fade.gain == BRIDGE_MIC_FADE_SAMPLES - 50U && fade.current == BRIDGE_MIC_CAR);
    bridge_mic_fade_run(&fade, BRIDGE_MIC_CAR, sources, out, 20U);
    CHECK(fade.gain == BRIDGE_MIC_FADE_SAMPLES - 30U);
    bridge_mic_fade_run(&fade, (bridge_mic_source_t)7, sources, out, 1U); /* bad target: stay */
    CHECK(fade.current == BRIDGE_MIC_CAR);
}

static void test_depth(void)
{
    int16_t out[BRIDGE_CARMIC_START_SAMPLES];
    uint32_t lo = 1U, hi = 1U;
    bridge_carmic_init(&mic);
    bridge_carmic_take_depth(&mic, &lo, &hi);
    CHECK(lo == 0U && hi == 0U); /* nothing read yet */
    for (uint16_t seq = 0U; seq < 12U; seq++) {
        push(seq, 16000U, 100, BRIDGE_CARMIC_FRAME_SAMPLES, 0U); /* 720 queued */
    }
    CHECK(bridge_carmic_read(&mic, out, 600U));                   /* 120 left */
    push(12U, 16000U, 100, BRIDGE_CARMIC_FRAME_SAMPLES, 1U);      /* 180 */
    CHECK(bridge_carmic_read(&mic, out, 100U));                   /* 80 left */
    bridge_carmic_take_depth(&mic, &lo, &hi);
    CHECK(lo == 80U && hi == 720U);
    bridge_carmic_take_depth(&mic, &lo, &hi);
    CHECK(lo == 0U && hi == 0U); /* a new range starts after each take */
}

int main(void)
{
    test_encode();
    test_bad_payloads();
    test_prime_and_interpolate();
    test_loss_and_slip();
    test_level();
    test_fade();
    test_depth();
    if (failures != 0) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    puts("bridge_carmic_tests: ok");
    return 0;
}
