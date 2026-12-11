#ifndef BRIDGE_DOUBLE_PLAY_H
#define BRIDGE_DOUBLE_PLAY_H

/* Car Play double press -> Pause.
 *
 * The 2015 CR-V LX has no Pause key: its Play/Pause control (radio preset 1) sends AVRCP Play on
 * every press. A quick second Play is turned into Pause, so a double press pauses the music.
 *
 * Measured in the car (2026-12-10 button walk): double presses 240-330 ms apart. The car itself
 * repeats Play every 5 s after it connects until the music starts, and once sent two Plays 545 ms
 * apart 11 s after its AVRCP connected. Hence a 450 ms window and no Pause for 15 s after the
 * car's AVRCP connects. Any other key ends a pending double press. */

#include <stdbool.h>
#include <stdint.h>

#define BRIDGE_AVRCP_KEY_PLAY 0x44U
#define BRIDGE_AVRCP_KEY_PAUSE 0x46U
#define BRIDGE_DOUBLE_PLAY_WINDOW_MS 450U
#define BRIDGE_DOUBLE_PLAY_CONNECT_GUARD_MS 15000U

typedef struct {
    uint32_t last_play_ms; /* 0: no Play pending (times are stored | 1) */
    uint32_t connected_ms; /* 0: never connected */
} bridge_double_play_t;

static inline void bridge_double_play_connected(bridge_double_play_t *state, uint32_t now_ms)
{
    state->connected_ms = now_ms | 1U;
    state->last_play_ms = 0U;
}

/* The key to forward for a car key press: Pause for the second Play of a quick double press,
 * else the key itself. */
static inline uint8_t bridge_double_play_key(bridge_double_play_t *state, uint8_t key,
                                             uint32_t now_ms)
{
    if (key != BRIDGE_AVRCP_KEY_PLAY) {
        state->last_play_ms = 0U;
        return key;
    }
    bool guarded = state->connected_ms != 0U &&
                   (uint32_t)(now_ms - state->connected_ms) < BRIDGE_DOUBLE_PLAY_CONNECT_GUARD_MS;
    if (!guarded && state->last_play_ms != 0U &&
        (uint32_t)(now_ms - state->last_play_ms) <= BRIDGE_DOUBLE_PLAY_WINDOW_MS) {
        state->last_play_ms = 0U;
        return BRIDGE_AVRCP_KEY_PAUSE;
    }
    state->last_play_ms = now_ms | 1U;
    return key;
}

#endif
