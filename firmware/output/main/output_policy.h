#ifndef OUTPUT_POLICY_H
#define OUTPUT_POLICY_H

#include "bridge_link.h"
#include "bridge_session.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool hello_valid;
    bool heartbeat_seen;
    bridge_route_t route;
    bridge_route_t advertised_route;
    uint8_t remote_ready_flags;
    uint32_t last_heartbeat_ms;
    uint32_t heartbeat_timeout_ms;
} output_policy_t;

typedef struct {
    uint32_t absent_since_ms;
    bool timing;
    bool released;
} output_car_release_t;

void output_car_release_step(output_car_release_t *state, uint32_t now_ms,
                             bool phone_absent, bool car_connected);

/* A2DP source heap guard. Bluedroid allocates a full 4112-byte buffer per media
 * packet and keeps it until the car accepts it; IDF lets up to 27 wait in the
 * source queue plus more in AVDTP/L2CAP. When the car link congests that is
 * about twice this chip's free heap (release soak 2026-12-05: free fell to 248 B).
 * While paused the data callback feeds nothing, so the stack frees each new
 * buffer instead of queueing it; queued audio still drains. */
#define OUTPUT_A2DP_HEAP_PAUSE_BYTES 16384U
#define OUTPUT_A2DP_HEAP_RESUME_BYTES 24576U

typedef struct {
    bool paused;
    uint32_t pauses; /* times the guard engaged since boot */
} output_heap_guard_t;

/* Returns true while the source must feed no audio. */
bool output_heap_guard_step(output_heap_guard_t *guard, uint32_t free_bytes);

void output_policy_init(output_policy_t *policy, uint32_t heartbeat_timeout_ms);
bool output_policy_accept_hello(output_policy_t *policy, uint8_t role, uint16_t capabilities);
bool output_policy_accept_heartbeat(
    output_policy_t *policy, uint32_t now_ms, uint8_t route, uint8_t ready_flags);
bool output_policy_accept_route(output_policy_t *policy, uint8_t route);
bool output_policy_tick(output_policy_t *policy, uint32_t now_ms);
bool output_policy_audio_allowed(const output_policy_t *policy, uint32_t now_ms);

#endif
