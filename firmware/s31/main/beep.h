#pragma once

/* A short alert tone mixed on top of whatever is playing (call or music) on the
 * I2S output to the 32UE, so it reaches the car speakers on any route. Pure
 * logic, host-tested. Mixing saturates; 5 ms fades avoid clicks. */

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#define S31_BEEP_FADE_FRAMES 240U /* 5 ms at 48 kHz */
/* Own constant: strict C11 (the host-test CI build) has no pi macro in math.h. */
#define S31_BEEP_TWO_PI 6.28318530717958647692f

typedef struct {
    uint32_t total_frames; /* 0 = idle */
    uint32_t done_frames;
    float step;            /* radians per frame */
    float amplitude;
    float phase;
} s31_beep_t;

static inline void s31_beep_start(s31_beep_t *beep, uint32_t hz, uint32_t ms, int32_t dbfs,
                                  uint32_t rate_hz)
{
    beep->total_frames = (uint32_t)((uint64_t)rate_hz * ms / 1000U);
    beep->done_frames = 0U;
    beep->step = S31_BEEP_TWO_PI * (float)hz / (float)rate_hz;
    beep->amplitude = 32767.0f * powf(10.0f, (float)dbfs / 20.0f);
    beep->phase = 0.0f;
}

static inline int16_t s31_beep_sat(int32_t value)
{
    return (int16_t)(value > INT16_MAX ? INT16_MAX : value < INT16_MIN ? INT16_MIN : value);
}

/* Adds the beep to interleaved stereo frames. Returns frames mixed. */
static inline size_t s31_beep_mix(s31_beep_t *beep, int16_t *stereo, size_t frames)
{
    size_t mixed = 0U;
    while (mixed < frames && beep->done_frames < beep->total_frames) {
        uint32_t left = beep->total_frames - beep->done_frames;
        float gain = 1.0f;
        if (beep->done_frames < S31_BEEP_FADE_FRAMES) {
            gain = (float)beep->done_frames / (float)S31_BEEP_FADE_FRAMES;
        } else if (left < S31_BEEP_FADE_FRAMES) {
            gain = (float)left / (float)S31_BEEP_FADE_FRAMES;
        }
        int32_t tone = (int32_t)lrintf(beep->amplitude * gain * sinf(beep->phase));
        stereo[mixed * 2U] = s31_beep_sat((int32_t)stereo[mixed * 2U] + tone);
        stereo[mixed * 2U + 1U] = s31_beep_sat((int32_t)stereo[mixed * 2U + 1U] + tone);
        beep->phase += beep->step;
        if (beep->phase >= S31_BEEP_TWO_PI) {
            beep->phase -= S31_BEEP_TWO_PI;
        }
        ++beep->done_frames;
        ++mixed;
    }
    if (beep->done_frames >= beep->total_frames) {
        beep->total_frames = 0U;
    }
    return mixed;
}
