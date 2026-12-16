#pragma once

/* The car's Play after a call or a voice session (no ESP-IDF; host-tested).
 *
 * The CR-V presses Play about 2.5 s after every call or tag session ends, then again at about
 * +7.5 s and +13 s while the phone does not play (car 2026-12-15, 156 sessions). It does so even
 * when the music was paused before, so the phone's music started by itself. A car Play in that
 * window is dropped when the music was not playing as the call or session began; a Play the
 * driver presses after the window, or one after music that was playing, goes to the phone. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAR_PLAY_GUARD_MS 15000U

/* One word, so a reader on another task never sees a half-written end: bit 0 = an end is
 * recorded, bit 1 = the music played as it began, the rest = the end time (ms, low 2 bits
 * dropped). */
static inline uint32_t car_play_guard_pack(uint32_t end_ms, bool music_before)
{
    return (end_ms & ~3U) | 1U | (music_before ? 2U : 0U);
}

/* True: drop this key. *age_ms (optional) gets the time since the end when one is recorded. */
static inline bool car_play_guard_drop(uint32_t packed, bool is_play, uint32_t now_ms,
                                       uint32_t *age_ms)
{
    if ((packed & 1U) == 0U) {
        return false;
    }
    uint32_t age = now_ms - (packed & ~3U);
    if (age_ms != NULL) {
        *age_ms = age;
    }
    return is_play && (packed & 2U) == 0U && age < CAR_PLAY_GUARD_MS;
}
