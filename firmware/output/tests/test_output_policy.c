#include "output_policy.h"

#include <stdio.h>

#define CHECK(condition)                                                                  \
    do {                                                                                  \
        if (!(condition)) {                                                               \
            (void)fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            return 1;                                                                     \
        }                                                                                 \
    } while (0)

int main(void) {
    output_policy_t policy;
    uint16_t caps = (uint16_t)(BRIDGE_CAP_I2S_TX | BRIDGE_CAP_FAIL_CLOSED |
                               BRIDGE_CAP_AVRCP_CONTROLLER);

    output_policy_init(&policy, 1500U);
    CHECK(!output_policy_audio_allowed(&policy, 0U));
    CHECK(!output_policy_accept_hello(&policy, BRIDGE_ROLE_OUTPUT, caps));
    CHECK(output_policy_accept_hello(&policy, BRIDGE_ROLE_S31_GATEWAY, caps));
    CHECK(!output_policy_accept_heartbeat(&policy, 100U, 99U, 0U));
    CHECK(output_policy_accept_heartbeat(
        &policy, 100U, BRIDGE_ROUTE_A2DP, BRIDGE_READY_I2S | BRIDGE_READY_UART));
    CHECK(!output_policy_audio_allowed(&policy, 100U));
    CHECK(policy.route == BRIDGE_ROUTE_SILENCE);
    CHECK(output_policy_accept_route(&policy, BRIDGE_ROUTE_A2DP));
    CHECK(output_policy_audio_allowed(&policy, 1599U));
    CHECK(!output_policy_tick(&policy, 1599U));
    CHECK(output_policy_tick(&policy, 1600U));
    CHECK(!output_policy_audio_allowed(&policy, 1600U));
    CHECK(policy.route == BRIDGE_ROUTE_A2DP);

    /* A transient timeout must not erase the last reliable route. A fresh,
     * matching heartbeat from the same S31 boot reopens the gate without a
     * route transaction that the already-active S31 fence will not resend. */
    CHECK(output_policy_accept_heartbeat(
        &policy, 1700U, BRIDGE_ROUTE_A2DP, BRIDGE_READY_I2S | BRIDGE_READY_UART));
    CHECK(output_policy_audio_allowed(&policy, 1700U));

    /* uint32_t subtraction makes the heartbeat check wrap-safe. */
    output_policy_init(&policy, 20U);
    CHECK(output_policy_accept_hello(&policy, BRIDGE_ROLE_S31_GATEWAY, caps));
    CHECK(output_policy_accept_heartbeat(
        &policy, UINT32_MAX - 5U, BRIDGE_ROUTE_HFP, BRIDGE_READY_I2S | BRIDGE_READY_UART));
    CHECK(output_policy_accept_route(&policy, BRIDGE_ROUTE_HFP));
    CHECK(output_policy_audio_allowed(&policy, 3U));
    CHECK(output_policy_tick(&policy, 20U));

    output_car_release_t car = {0};
    output_car_release_step(&car, 0U, true, false);
    CHECK(!car.released && !car.timing);
    output_car_release_step(&car, 100U, true, true);
    output_car_release_step(&car, 30099U, true, true);
    CHECK(!car.released);
    output_car_release_step(&car, 30100U, false, true);
    CHECK(!car.released && !car.timing);
    output_car_release_step(&car, UINT32_MAX - 99U, true, true);
    output_car_release_step(&car, 29899U, true, true);
    CHECK(!car.released);
    output_car_release_step(&car, 29900U, true, true);
    CHECK(car.released);
    output_car_release_step(&car, 31000U, true, false);
    CHECK(car.released);
    output_car_release_step(&car, 32000U, false, false);
    CHECK(!car.released);

    /* A2DP heap guard: pause below 16 KiB, resume at 24 KiB (hysteresis). */
    output_heap_guard_t guard = {0};
    CHECK(!output_heap_guard_step(&guard, 55000U));
    CHECK(!output_heap_guard_step(&guard, OUTPUT_A2DP_HEAP_PAUSE_BYTES));
    CHECK(output_heap_guard_step(&guard, OUTPUT_A2DP_HEAP_PAUSE_BYTES - 1U));
    CHECK(guard.pauses == 1U);
    CHECK(output_heap_guard_step(&guard, 2568U)); /* the soak's failure point */
    CHECK(output_heap_guard_step(&guard, OUTPUT_A2DP_HEAP_RESUME_BYTES - 1U));
    CHECK(!output_heap_guard_step(&guard, OUTPUT_A2DP_HEAP_RESUME_BYTES));
    CHECK(guard.pauses == 1U);
    CHECK(output_heap_guard_step(&guard, 1000U));
    CHECK(guard.pauses == 2U);

    (void)puts("output policy tests passed");
    return 0;
}
