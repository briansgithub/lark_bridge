#pragma once

/* The car's Play after a call or a voice session (no ESP-IDF; host-tested).
 *
 * The CR-V presses Play 2.58-2.69 s after every call or tag session ends, even when the music was
 * paused before, so the phone's music started by itself. While the phone does not play it presses
 * again every 5.00 s (+-0.05 s), 3 presses in all (car 2026-12-15: 23 ends, 1st press +2.58..+2.69 s
 * after the 32UE's end, then +7.59..+7.67 and +12.60..+12.68 s).
 *
 * When the music was not playing as the call or session began, the guard drops only those presses:
 * any Play in the first CAR_PLAY_GUARD_FIRST_MS after the end, then only a Play in the slot
 * 5.0 +- 0.5 s after the previous dropped one, up to 3. Any other Play is the driver's and goes to
 * the phone (and ends the guard). So a driver's Play waits at most 4 s after the end when the car
 * does not press, and is only blocked in two 1 s slots while it does. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAR_PLAY_GUARD_FIRST_MS 4000U  /* the car's 1st Play: +2.6 s, the S31's end can differ by ~0.5 s */
#define CAR_PLAY_GUARD_PERIOD_MS 5000U /* the car's retry period */
#define CAR_PLAY_GUARD_SLOT_MS 500U    /* +- around each retry */
#define CAR_PLAY_GUARD_PRESSES 3U      /* the car presses at most this many times */

/* One word, so a reader on another task never sees a half-written state: bit 0 = armed, bit 1 =
 * the music played as the call or session began, bits 2-3 = the car's presses dropped so far, the
 * rest = the anchor (the end, then the last dropped press; ms, low 4 bits dropped). */
#define CAR_PLAY_GUARD_ARMED 1U
#define CAR_PLAY_GUARD_MUSIC 2U
#define CAR_PLAY_GUARD_DROPS_SHIFT 2U
#define CAR_PLAY_GUARD_DROPS_MASK (3U << CAR_PLAY_GUARD_DROPS_SHIFT)
#define CAR_PLAY_GUARD_TIME_MASK (~15U)

static inline uint32_t car_play_guard_pack(uint32_t end_ms, bool music_before)
{
    return (end_ms & CAR_PLAY_GUARD_TIME_MASK) | CAR_PLAY_GUARD_ARMED |
           (music_before ? CAR_PLAY_GUARD_MUSIC : 0U);
}

static inline uint32_t car_play_guard_drops(uint32_t packed)
{
    return (packed & CAR_PLAY_GUARD_DROPS_MASK) >> CAR_PLAY_GUARD_DROPS_SHIFT;
}

typedef struct {
    bool drop;       /* drop this key */
    uint32_t next;   /* the guard's new state (0 = over) */
    uint32_t age_ms; /* time since the anchor (the end, or the last dropped press); 0 if not armed */
} car_play_guard_result_t;

/* A key from the car at now_ms. Keys other than Play never change anything. */
static inline car_play_guard_result_t car_play_guard_key(uint32_t packed, bool is_play,
                                                         uint32_t now_ms)
{
    car_play_guard_result_t result = {false, packed, 0U};
    if ((packed & CAR_PLAY_GUARD_ARMED) == 0U) {
        result.next = 0U;
        return result;
    }
    uint32_t drops = car_play_guard_drops(packed);
    uint32_t age = now_ms - (packed & CAR_PLAY_GUARD_TIME_MASK);
    result.age_ms = age;
    bool in_slot;
    bool past;
    if (drops == 0U) {
        in_slot = age < CAR_PLAY_GUARD_FIRST_MS;
        past = !in_slot;
    } else {
        in_slot = age >= CAR_PLAY_GUARD_PERIOD_MS - CAR_PLAY_GUARD_SLOT_MS &&
                  age < CAR_PLAY_GUARD_PERIOD_MS + CAR_PLAY_GUARD_SLOT_MS;
        past = age >= CAR_PLAY_GUARD_PERIOD_MS + CAR_PLAY_GUARD_SLOT_MS;
    }
    if (past) {
        result.next = 0U; /* the car stopped pressing: the guard is over */
        return result;
    }
    if (!is_play) {
        return result;
    }
    if ((packed & CAR_PLAY_GUARD_MUSIC) != 0U || !in_slot) {
        result.next = 0U; /* music was on, or the driver's own press between the car's: send it */
        return result;
    }
    result.drop = true;
    drops++;
    result.next = drops >= CAR_PLAY_GUARD_PRESSES
                      ? 0U
                      : (now_ms & CAR_PLAY_GUARD_TIME_MASK) | CAR_PLAY_GUARD_ARMED |
                            (drops << CAR_PLAY_GUARD_DROPS_SHIFT);
    return result;
}
