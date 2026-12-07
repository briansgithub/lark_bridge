#pragma once

/* Observes what is connected (car via the 32UE, live Lark mic, call) and works out
 * which profiles the phone should see (presence_policy.h). Phase 1: observe only. */

#include "esp_err.h"
#include "presence_policy.h"

typedef struct {
    bool car_present;
    bool mic_live;
    bool mic_signal;
    bool in_call;
    bool car_calls; /* the 32UE forwards car call buttons */
    bool rearm_pending;
    bool slow_return;
    s31_presence_profiles_t wanted;
    uint32_t grace_ms;
    uint32_t changes;
} s31_presence_stats_t;

esp_err_t s31_presence_start(void);
void s31_presence_get_stats(s31_presence_stats_t *stats);
s31_presence_profiles_t s31_presence_wanted(void);
#if CONFIG_LARKBRIDGE_TEST_IMAGE
/* -1 = real detector, 0 = force no signal, 1 = force signal. */
void s31_presence_test_force_mic(int forced);
#endif
