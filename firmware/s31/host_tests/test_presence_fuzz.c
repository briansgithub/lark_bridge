/* Random-sequence test of presence_policy.h against the behaviour rules in
 * docs/plan-adaptive-profiles.md. Inputs (car link, Lark signal, call) flip at
 * random times, ticks arrive every 0.1-1 s, and clocks start near the 32-bit wrap.
 * The rules are checked against a reference model kept here, not the policy's own
 * state. Deterministic seeds, so a failure always reproduces. */
#include "presence_policy.h"

#include <inttypes.h>
#include <stdio.h>

static uint64_t g_rng;

static uint32_t rnd(uint32_t n)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng % n);
}

/* Segment length: mostly short flickers and debounce edges, sometimes long. */
static uint32_t seg_ms(void)
{
    static const uint32_t edges[] = {
        S31_PRESENCE_MIC_LIVE_MS, S31_PRESENCE_MIC_ABSENT_MS, S31_PRESENCE_CAR_ABSENT_MS,
        S31_PRESENCE_GRACE_CONFIRM_MS, S31_PRESENCE_GRACE_MS, S31_PRESENCE_REARM_MS,
    };
    switch (rnd(4)) {
    case 0:
        return 100U + rnd(3000U);
    case 1:
        return edges[rnd(sizeof(edges) / sizeof(edges[0]))] - 1500U + rnd(3000U);
    case 2:
        return rnd(30000U);
    default:
        return rnd(120000U);
    }
}

#define FAIL(...)                                                                                  \
    do {                                                                                           \
        fprintf(stderr, "FAIL seed %" PRIu64 " tick %u t+%u ms: ", seed, tick,                     \
                (unsigned)(now - start));                                                          \
        fprintf(stderr, __VA_ARGS__);                                                              \
        fputc('\n', stderr);                                                                       \
        return 1;                                                                                  \
    } while (0)

static uint32_t since(uint32_t t0, uint32_t now)
{
    return (uint32_t)(now - t0);
}

static int run(uint64_t seed, uint32_t start, unsigned int ticks)
{
    g_rng = seed * 2654435761ULL + 88172645463325252ULL;
    s31_presence_t p;
    s31_presence_init(&p, start);
    uint32_t now = start;
    unsigned int tick = 0;

    bool car = false, mic = false, call = false;
    uint32_t car_until = now, mic_until = now, call_until = now;

    /* Reference model. Inputs count from the first tick that saw them. */
    bool m_car_present = false, m_car_raw = false;
    uint32_t m_car_down_since = start;
    bool m_mic_live = false, m_mic_prev = false;
    uint32_t m_mic_since = start;
    bool m_rearm = false;
    bool m_slow = false;             /* flaky mic: next headset return needs a steady mic */
    bool m_idle_dropped = false;
    uint32_t m_idle_drop = start;
    bool m_grace = false;      /* a START with no CANCEL/EXPIRED since */
    bool m_started = false;    /* START already sent in this call's loss episode */
    bool m_call_prev = false;
    uint32_t m_call_since = start;

    for (tick = 0; tick < ticks; ++tick) {
        now += 100U + rnd(901U);
        if ((int32_t)(now - car_until) >= 0) {
            car = rnd(4) != 0;
            car_until = now + seg_ms();
        }
        if ((int32_t)(now - mic_until) >= 0) {
            mic = rnd(3) != 0;
            mic_until = now + seg_ms();
        }
        if ((int32_t)(now - call_until) >= 0) {
            call = rnd(3) == 0;
            call_until = now + seg_ms();
        }

        s31_presence_profiles_t before = p.wanted;
        s31_presence_input_t in = {car, mic, call, now, false, false}; /* car_calls: test_presence_policy.c */
        uint32_t ev = s31_presence_update(&p, &in);
        s31_presence_profiles_t w = p.wanted;

        /* Model inputs. */
        if (car) {
            m_car_present = true;
        } else if (m_car_raw) {
            m_car_down_since = now;
        }
        m_car_raw = car;
        if (!car && m_car_present && since(m_car_down_since, now) >= S31_PRESENCE_CAR_ABSENT_MS) {
            m_car_present = false;
        }

        if (mic != m_mic_prev) {
            m_mic_prev = mic;
            m_mic_since = now;
            if (!mic) {
                m_started = false; /* a new loss episode */
            }
        }
        uint32_t mic_held = since(m_mic_since, now);
        if (mic && mic_held >= S31_PRESENCE_MIC_LIVE_MS) {
            m_mic_live = true;
        } else if (!mic && mic_held >= S31_PRESENCE_MIC_ABSENT_MS) {
            m_mic_live = false;
        }
        if (m_rearm && mic && mic_held >= S31_PRESENCE_REARM_MS) {
            m_rearm = false;
        }
        if (m_slow && mic && mic_held >= S31_PRESENCE_SLOW_RETURN_MS) {
            m_slow = false;
        }

        if (call != m_call_prev) {
            m_call_prev = call;
            m_call_since = now;
            m_started = false; /* a new call may beep again for the same loss */
        }

        /* Debounced inputs match the rules. */
        if (p.car_present != m_car_present) {
            FAIL("car_present %d, expected %d", p.car_present, m_car_present);
        }
        if (p.mic_live != m_mic_live) {
            FAIL("mic_live %d, expected %d", p.mic_live, m_mic_live);
        }

        /* Events are consistent with the state change. */
        if (((ev & S31_PRESENCE_EV_WANTED_CHANGED) != 0U) != (w != before)) {
            FAIL("WANTED_CHANGED %u but %d -> %d", ev, before, w);
        }
        if ((ev & S31_PRESENCE_EV_GRACE_START) != 0U) {
            if (!call || before != S31_PRESENCE_A2DP_HFP || mic ||
                mic_held < S31_PRESENCE_GRACE_CONFIRM_MS) {
                FAIL("GRACE_START call=%d before=%d mic=%d lost=%u", call, before, mic, mic_held);
            }
            if (m_started) {
                FAIL("second GRACE_START in one call's loss (call_since %u)",
                     since(m_call_since, now));
            }
            m_started = true;
            m_grace = true;
        }
        if ((ev & S31_PRESENCE_EV_GRACE_CANCEL) != 0U) {
            if (!m_grace) {
                FAIL("GRACE_CANCEL without a grace");
            }
            if (call && !mic) {
                FAIL("GRACE_CANCEL in a call while the mic is still lost");
            }
            m_grace = false;
        }
        if ((ev & S31_PRESENCE_EV_GRACE_EXPIRED) != 0U) {
            if (!m_grace) {
                FAIL("GRACE_EXPIRED without a beep first");
            }
            if (!call || mic || mic_held < S31_PRESENCE_GRACE_MS) {
                FAIL("GRACE_EXPIRED call=%d mic=%d lost=%u", call, mic, mic_held);
            }
            m_grace = false;
            m_rearm = true;
        }
        if (p.rearm_pending != m_rearm) {
            FAIL("rearm %d, expected %d", p.rearm_pending, m_rearm);
        }
        if (p.grace_active != m_grace) {
            FAIL("grace_active %d, expected %d", p.grace_active, m_grace);
        }
        uint32_t left = s31_presence_grace_remaining_ms(&p, now);
        if (left > S31_PRESENCE_GRACE_MS || (left != 0U && !m_grace)) {
            FAIL("grace remaining %u (grace %d)", left, m_grace);
        }

        s31_presence_profiles_t base = S31_PRESENCE_NONE;
        if (m_car_present) {
            base = m_mic_live && !m_rearm && !m_slow ? S31_PRESENCE_A2DP_HFP : S31_PRESENCE_A2DP;
        }
        if (!call) {
            if (w != base) {
                FAIL("idle wanted %d, expected %d", w, base);
            }
            if (before == S31_PRESENCE_A2DP_HFP && w == S31_PRESENCE_A2DP && !m_mic_live) {
                if (m_idle_dropped && since(m_idle_drop, now) < S31_PRESENCE_REPEAT_DROP_WINDOW_MS) {
                    m_slow = true; /* second idle mic-loss drop in the window */
                }
                m_idle_dropped = true;
                m_idle_drop = now;
            }
            if (p.slow_return != m_slow) {
                FAIL("slow_return %d, expected %d", p.slow_return, m_slow);
            }
        } else if (before != S31_PRESENCE_A2DP_HFP) {
            /* Never add HFP mid-call; music follows the car. */
            s31_presence_profiles_t exp = base == S31_PRESENCE_A2DP_HFP ? S31_PRESENCE_A2DP : base;
            if (w != exp) {
                FAIL("call wanted %d, expected %d (before %d)", w, exp, before);
            }
        } else {
            /* Headset in a call: only the 15 s mic-loss rule may change it. */
            bool expire = !mic && mic_held >= S31_PRESENCE_GRACE_MS;
            s31_presence_profiles_t exp = expire ? S31_PRESENCE_A2DP : S31_PRESENCE_A2DP_HFP;
            if (w != exp) {
                FAIL("call headset wanted %d, expected %d (mic %d lost %u)", w, exp, mic,
                     mic_held);
            }
            if (expire != ((ev & S31_PRESENCE_EV_GRACE_EXPIRED) != 0U)) {
                FAIL("expiry without GRACE_EXPIRED");
            }
            if (!mic && !m_grace && !expire && mic_held >= S31_PRESENCE_GRACE_CONFIRM_MS) {
                FAIL("no beep after %u ms of mic loss", mic_held);
            }
        }
    }
    return 0;
}

int main(void)
{
    const uint32_t starts[] = {0U, 123456U, UINT32_MAX - 30000U, UINT32_MAX - 100U,
                               UINT32_MAX - 1000000U};
    unsigned int runs = 0;
    for (uint64_t seed = 1; seed <= 600; ++seed) {
        for (unsigned int i = 0; i < sizeof(starts) / sizeof(starts[0]); ++i) {
            if (run(seed, starts[i] + (uint32_t)seed, 4000U)) {
                return 1;
            }
            ++runs;
        }
    }
    printf("presence fuzz passed: %u runs x 4000 ticks\n", runs);
    return 0;
}
