#include "presence_policy.h"

#include <stdio.h>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d (start %u): %s\n", __FILE__, __LINE__, (unsigned)g_start, \
                    #cond);                                                                        \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static uint32_t g_start;
static uint32_t g_now;
static uint32_t g_events; /* OR of events since the last check */

static void step(s31_presence_t *p, bool car, bool mic, bool call, uint32_t ms)
{
    /* 250 ms ticks, like a fast caller; events accumulate. */
    uint32_t end = g_now + ms;
    do {
        g_now += 250U;
        s31_presence_input_t in = {car, mic, call, g_now, false, false};
        g_events |= s31_presence_update(p, &in);
    } while ((int32_t)(end - g_now) > 0);
}

/* As step(), with the 32UE forwarding car calls. */
static void step_fwd(s31_presence_t *p, bool car, bool mic, bool call, uint32_t ms)
{
    uint32_t end = g_now + ms;
    do {
        g_now += 250U;
        s31_presence_input_t in = {car, mic, call, g_now, true, false};
        g_events |= s31_presence_update(p, &in);
    } while ((int32_t)(end - g_now) > 0);
}

/* As step(), with a car voice-tag action holding the phone's HFP. */
static void step_action(s31_presence_t *p, bool car, bool mic, uint32_t ms)
{
    uint32_t end = g_now + ms;
    do {
        g_now += 250U;
        s31_presence_input_t in = {car, mic, false, g_now, false, true};
        g_events |= s31_presence_update(p, &in);
    } while ((int32_t)(end - g_now) > 0);
}

/* Voice-tag actions borrow HFP with the Lark off and no forwarding, then give it back
 * without counting as a flaky-mic drop (which would slow the Lark's next return). */
static int action_tests(void)
{
    s31_presence_t p;
    g_start = g_now = 5000U;
    s31_presence_init(&p, g_now);
    step(&p, true, false, false, 3000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    for (int i = 0; i < 3; ++i) {
        step_action(&p, true, false, 6000U);
        CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);
        step(&p, true, false, false, 1000U);
        CHECK(p.wanted == S31_PRESENCE_A2DP);
        CHECK(!p.idle_dropped);
        CHECK(!p.slow_return);
    }
    /* Car not (yet) present: the action still brings HFP up. */
    s31_presence_init(&p, g_now);
    step_action(&p, false, false, 1000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);
    step(&p, false, false, false, 1000U);
    CHECK(p.wanted == S31_PRESENCE_NONE);
    /* A voice journal: the phone's self-managed call holds HFP and SCO with the Lark off
     * and no forwarding. The mic-loss rule must not move it to the phone (12-11 bench). */
    s31_presence_init(&p, g_now);
    step(&p, true, false, false, 3000U);
    for (uint32_t t = 0U; t < 60000U; t += 250U) {
        g_now += 250U;
        s31_presence_input_t in = {true, false, true, g_now, false, true};
        g_events |= s31_presence_update(&p, &in);
        CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);
        CHECK(!p.grace_active);
    }
    step(&p, true, false, false, 1000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    CHECK(!p.idle_dropped && !p.slow_return);
    /* A live mic keeps HFP after the action ends. */
    s31_presence_init(&p, g_now);
    step(&p, true, true, false, 3000U);
    step_action(&p, true, true, 2000U);
    step(&p, true, true, false, 1000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);
    return 0;
}

/* The post-session HFP hold yields to a real phone call (12-14). */
static int hold_yield_tests(void)
{
    /* A ring always wins: an incoming call is never the journal's own outgoing call. */
    CHECK(s31_presence_hold_yields(0U, 1U, true));
    CHECK(s31_presence_hold_yields(0U, 1U, false));
    CHECK(s31_presence_hold_yields(1U, 1U, true)); /* call waiting */
    /* Outgoing or active calls: the journal's own call while it masks, a real call after. */
    CHECK(!s31_presence_hold_yields(0U, 2U, true));
    CHECK(!s31_presence_hold_yields(0U, 3U, true));
    CHECK(!s31_presence_hold_yields(1U, 0U, true));
    CHECK(s31_presence_hold_yields(0U, 2U, false));
    CHECK(s31_presence_hold_yields(0U, 3U, false));
    CHECK(s31_presence_hold_yields(1U, 0U, false));
    /* No call: the hold stays. */
    CHECK(!s31_presence_hold_yields(0U, 0U, false));
    CHECK(!s31_presence_hold_yields(0U, 0U, true));

    /* Car present, Lark off, no forwarding: a session ends and the hold keeps HFP up; a call
     * rings in the hold. Once the hold yields (phone_action false), HFP drops within a tick,
     * so the call rings on the phone instead of on a headset with no mic. */
    s31_presence_t p;
    g_start = g_now = 7000U;
    s31_presence_init(&p, g_now);
    step(&p, true, false, false, 12000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    step_action(&p, true, false, 5000U); /* the hold */
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);
    g_now += 250U;
    s31_presence_input_t ring_held = {true, false, true, g_now, false, true};
    (void)s31_presence_update(&p, &ring_held);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP); /* held: the mic-loss rule waits */
    g_now += 250U;
    s31_presence_input_t ring_free = {true, false, true, g_now, false, false};
    uint32_t events = s31_presence_update(&p, &ring_free);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    CHECK((events & S31_PRESENCE_EV_GRACE_EXPIRED) != 0U);
    return 0;
}

static uint32_t take_events(void)
{
    uint32_t e = g_events;
    g_events = 0U;
    return e;
}

/* Car + live mic, settled into headset mode. */
static int settle_headset(s31_presence_t *p)
{
    s31_presence_init(p, g_now);
    step(p, true, true, false, 2000U);
    CHECK(p->wanted == S31_PRESENCE_A2DP_HFP);
    take_events();
    return 0;
}

static int run(uint32_t start)
{
    s31_presence_t p;
    g_start = g_now = start;
    g_events = 0U;

    /* Nothing connected -> nothing; mic alone -> still nothing. */
    s31_presence_init(&p, g_now);
    step(&p, false, false, false, 1000U);
    CHECK(p.wanted == S31_PRESENCE_NONE);
    step(&p, false, true, false, 5000U);
    CHECK(p.mic_live);
    CHECK(p.wanted == S31_PRESENCE_NONE);

    /* Car only -> A2DP, immediately. */
    s31_presence_init(&p, g_now);
    step(&p, true, false, false, 250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    CHECK(take_events() & S31_PRESENCE_EV_WANTED_CHANGED);

    /* Mic needs 1 s of signal (measured from its first window) before HFP. */
    step(&p, true, true, false, 1000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    step(&p, true, true, false, 250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);

    /* A one-window mic blip (no call) never touches HFP. */
    step(&p, true, false, false, 1000U);
    step(&p, true, true, false, 1000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);

    /* Mic off, no call: HFP goes after 10 s, A2DP stays; no grace events. */
    take_events();
    step(&p, true, false, false, 10000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);
    step(&p, true, false, false, 250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    CHECK((take_events() & (S31_PRESENCE_EV_GRACE_START | S31_PRESENCE_EV_GRACE_EXPIRED)) == 0U);

    /* Car blip shorter than 10 s keeps the phone; a long drop releases it. */
    step(&p, false, false, false, 9000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    step(&p, true, false, false, 250U);
    step(&p, false, false, false, 10000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    step(&p, false, false, false, 250U);
    CHECK(p.wanted == S31_PRESENCE_NONE);

    /* Mic lost mid-call: beep after 2 s, call moves at 15 s, music stays. */
    if (settle_headset(&p)) return 1;
    step(&p, true, true, true, 1000U);
    step(&p, true, false, true, 2000U);
    CHECK(!p.grace_active);
    step(&p, true, false, true, 250U);
    CHECK(p.grace_active);
    CHECK(take_events() == S31_PRESENCE_EV_GRACE_START);
    CHECK(s31_presence_grace_remaining_ms(&p, g_now) == 13000U);
    step(&p, true, false, true, 12750U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP); /* past the 10 s idle rule, still held */
    step(&p, true, false, true, 250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    CHECK(!p.grace_active);
    CHECK(take_events() == (S31_PRESENCE_EV_GRACE_EXPIRED | S31_PRESENCE_EV_WANTED_CHANGED));

    /* No return mid-call (call state is invisible once HFP is gone). */
    step(&p, true, true, false, 59250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    step(&p, true, true, false, 1000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);

    /* Mic back within the grace cancels it; HFP never drops. */
    if (settle_headset(&p)) return 1;
    step(&p, true, false, true, 5000U);
    CHECK(p.grace_active);
    step(&p, true, true, true, 250U);
    CHECK(!p.grace_active);
    CHECK(take_events() == (S31_PRESENCE_EV_GRACE_START | S31_PRESENCE_EV_GRACE_CANCEL));
    step(&p, true, true, true, 30000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);

    /* Call ends during the grace: cancel, then the normal idle rule decides. */
    if (settle_headset(&p)) return 1;
    step(&p, true, false, true, 4000U);
    CHECK(p.grace_active);
    step(&p, true, false, false, 250U);
    CHECK(!p.grace_active);
    CHECK(take_events() & S31_PRESENCE_EV_GRACE_CANCEL);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);
    step(&p, true, false, false, 6000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    CHECK(!p.rearm_pending);

    /* Car lost mid-call: frozen until the call ends. */
    if (settle_headset(&p)) return 1;
    step(&p, false, true, true, 20000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);
    step(&p, false, true, false, 250U);
    CHECK(p.wanted == S31_PRESENCE_NONE);

    /* Car only during a call: mic turning on does not add HFP until it ends. */
    s31_presence_init(&p, g_now);
    step(&p, true, false, true, 1000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    step(&p, true, true, true, 5000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    step(&p, true, true, false, 250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);

    /* Sparse updates: a call where the caller misses ticks still beeps then expires. */
    if (settle_headset(&p)) return 1;
    {
        s31_presence_input_t in = {true, false, true, g_now += 250U, false, false};
        g_events |= s31_presence_update(&p, &in);
        in.now_ms = (g_now += 20000U);
        g_events |= s31_presence_update(&p, &in);
    }
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    CHECK(take_events() == (S31_PRESENCE_EV_GRACE_START | S31_PRESENCE_EV_GRACE_EXPIRED |
                            S31_PRESENCE_EV_WANTED_CHANGED));

    /* Flaky mic outside a call: the first return is quick, a repeat drop within
     * 5 min needs a steady 30 s mic, and a 20 s on/off mic never flaps HFP. */
    if (settle_headset(&p)) return 1;
    step(&p, true, false, false, 10250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP && !p.slow_return);
    step(&p, true, true, false, 1250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP); /* first return: 1 s */
    step(&p, true, false, false, 10250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP && p.slow_return);
    for (int i = 0; i < 6; ++i) {
        step(&p, true, true, false, 20000U);
        CHECK(p.wanted == S31_PRESENCE_A2DP);
        step(&p, true, false, false, 20000U);
        CHECK(p.wanted == S31_PRESENCE_A2DP);
    }
    step(&p, true, true, false, 29000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP);
    step(&p, true, true, false, 1250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP && !p.slow_return); /* steady 30 s: back */
    /* A drop more than 5 min after the last one is quick again. */
    step(&p, true, true, false, S31_PRESENCE_REPEAT_DROP_WINDOW_MS);
    step(&p, true, false, false, 10250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP && !p.slow_return);
    step(&p, true, true, false, 1250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);

    /* Car call forwarding (CR-V, 12-07): the car runs calls, so HFP is wanted with no
     * mic at all, and a mic lost in a call never moves the call to the phone. */
    s31_presence_init(&p, g_now);
    step_fwd(&p, true, false, false, 250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP && p.car_calls);
    take_events();
    step_fwd(&p, true, false, true, 60000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP);
    CHECK((take_events() & (S31_PRESENCE_EV_GRACE_START | S31_PRESENCE_EV_GRACE_EXPIRED)) == 0U);
    /* A Lark that comes and goes mid-call changes nothing either. */
    step_fwd(&p, true, true, true, 5000U);
    step_fwd(&p, true, false, true, 30000U);
    CHECK(p.wanted == S31_PRESENCE_A2DP_HFP && !p.rearm_pending);
    CHECK((take_events() & S31_PRESENCE_EV_GRACE_EXPIRED) == 0U);
    /* Forwarding off outside a call, no mic: back to music only, not a flaky-mic drop. */
    step(&p, true, false, false, 250U);
    CHECK(p.wanted == S31_PRESENCE_A2DP && !p.car_calls && !p.slow_return);
    /* No car: nothing, forwarding or not. */
    step_fwd(&p, false, false, false, S31_PRESENCE_CAR_ABSENT_MS + 500U);
    CHECK(p.wanted == S31_PRESENCE_NONE);
    return 0;
}

static int gate_tests(void)
{
    s31_presence_gate_t g;
    g_start = 0U;

    /* Headset wanted: page both, drop nothing. */
    g = s31_presence_gate(S31_PRESENCE_A2DP_HFP, 100000U, true, 100000U, true);
    CHECK(g.page_hfp && g.page_a2dp && !g.drop_hfp && !g.drop_a2dp);

    /* Car only: never page HFP; drop it once it has settled. */
    g = s31_presence_gate(S31_PRESENCE_A2DP, 500U, false, 0U, false);
    CHECK(!g.page_hfp && g.page_a2dp && !g.drop_hfp && !g.drop_a2dp);
    g = s31_presence_gate(S31_PRESENCE_A2DP, 500U, true, 2999U, true);
    CHECK(!g.drop_hfp);
    g = s31_presence_gate(S31_PRESENCE_A2DP, 500U, true, 3000U, true);
    CHECK(g.drop_hfp && !g.drop_a2dp); /* no inbound hold for HFP when a car is there */

    /* No car: page nothing; an inbound phone is kept 60 s for the 32UE to find the car. */
    g = s31_presence_gate(S31_PRESENCE_NONE, 59999U, true, 59999U, true);
    CHECK(!g.page_hfp && !g.page_a2dp && !g.drop_hfp && !g.drop_a2dp);
    g = s31_presence_gate(S31_PRESENCE_NONE, 60000U, true, 60000U, true);
    CHECK(g.drop_hfp && g.drop_a2dp);
    g = s31_presence_gate(S31_PRESENCE_NONE, 60000U, false, 0U, false);
    CHECK(!g.drop_hfp && !g.drop_a2dp);
    return 0;
}

static int retry_tests(void)
{
    s31_phone_retry_t retry = {0};
    g_start = UINT32_MAX - 100U;
    CHECK(!s31_phone_retry_step(&retry, false, g_start));
    CHECK(s31_phone_retry_step(&retry, true, g_start));
    CHECK(s31_phone_retry_step(&retry, true, g_start + S31_PRESENCE_PHONE_RETRY_MS - 1U));
    CHECK(!s31_phone_retry_step(&retry, true, g_start + S31_PRESENCE_PHONE_RETRY_MS));
    CHECK(!s31_phone_retry_step(&retry, true, g_start + S31_PRESENCE_PHONE_RETRY_MS + 1U));
    CHECK(!s31_phone_retry_step(&retry, false, g_start + S31_PRESENCE_PHONE_RETRY_MS + 2U));
    CHECK(s31_phone_retry_step(&retry, true, g_start + S31_PRESENCE_PHONE_RETRY_MS + 3U));
    CHECK(!s31_phone_retry_step(&retry, false, g_start + S31_PRESENCE_PHONE_RETRY_MS + 4U));
    return 0;
}

int main(void)
{
    if (gate_tests() || retry_tests() || action_tests() || hold_yield_tests()) {
        return 1;
    }
    const uint32_t starts[] = {0U, 123456U, UINT32_MAX - 30000U, UINT32_MAX - 100U};
    for (unsigned int i = 0; i < sizeof(starts) / sizeof(starts[0]); ++i) {
        if (run(starts[i])) {
            return 1;
        }
    }
    puts("presence policy tests passed");
    return 0;
}
