#pragma once

/* Which profiles LarkBridge should offer the phone, from what is actually
 * connected (docs/plan-adaptive-profiles.md). Pure logic, no IDF: host-tested.
 *
 *   car + live mic -> A2DP + HFP (headset)
 *   car + call fwd -> A2DP + HFP (the car runs calls; the mic does not matter)
 *   car only       -> A2DP (speaker; calls stay on the phone)
 *   no car         -> nothing (paired, idle)
 *
 * Call with the raw inputs at least once a second. Timers are wrap-safe. */

#include <stdbool.h>
#include <stdint.h>

#include "s31_config.h"

typedef enum {
    S31_PRESENCE_NONE = 0,
    S31_PRESENCE_A2DP,
    S31_PRESENCE_A2DP_HFP,
} s31_presence_profiles_t;

/* Events returned by s31_presence_update (bit mask). */
enum {
    S31_PRESENCE_EV_GRACE_START = 1U << 0,   /* mic lost in a call: beep */
    S31_PRESENCE_EV_GRACE_CANCEL = 1U << 1,  /* mic back within the grace */
    S31_PRESENCE_EV_GRACE_EXPIRED = 1U << 2, /* drop HFP: call moves to phone */
    S31_PRESENCE_EV_WANTED_CHANGED = 1U << 3,
};

typedef struct {
    bool car_link_up;  /* 32UE reports audio to a car */
    bool mic_signal;   /* last Lark window had signal (not digital silence) */
    bool call_active;  /* HFP call/ring/setup state from the phone */
    uint32_t now_ms;
    bool car_calls;    /* the 32UE forwards car call buttons (call_fwd on) */
    bool phone_action; /* a car voice-tag action waits for, or just used, the phone's HFP */
} s31_presence_input_t;

typedef struct {
    bool car_present;
    uint32_t car_down_since_ms;
    bool car_raw;

    bool mic_live;
    bool mic_raw;
    uint32_t mic_raw_since_ms; /* when mic_raw last changed */

    bool in_call;
    bool car_calls;
    bool phone_action;         /* last input's phone_action */
    bool grace_active;
    bool rearm_pending;        /* HFP dropped mid-call; waiting for a long live mic */
    bool slow_return;          /* repeated idle mic-loss drops; waiting for a steady mic */
    bool idle_dropped;         /* idle_drop_ms is valid */
    uint32_t idle_drop_ms;     /* last time HFP was dropped for mic loss outside a call */

    s31_presence_profiles_t wanted;
} s31_presence_t;

static inline void s31_presence_init(s31_presence_t *p, uint32_t now_ms)
{
    p->car_present = false;
    p->car_down_since_ms = now_ms;
    p->car_raw = false;
    p->mic_live = false;
    p->mic_raw = false;
    p->mic_raw_since_ms = now_ms;
    p->in_call = false;
    p->car_calls = false;
    p->phone_action = false;
    p->grace_active = false;
    p->rearm_pending = false;
    p->slow_return = false;
    p->idle_dropped = false;
    p->idle_drop_ms = now_ms;
    p->wanted = S31_PRESENCE_NONE;
}

static inline uint32_t s31_presence_elapsed(uint32_t since_ms, uint32_t now_ms)
{
    return (uint32_t)(now_ms - since_ms);
}

/* Remaining grace before the call moves to the phone; 0 when no grace runs. */
static inline uint32_t s31_presence_grace_remaining_ms(const s31_presence_t *p, uint32_t now_ms)
{
    if (!p->grace_active) {
        return 0U;
    }
    uint32_t lost = s31_presence_elapsed(p->mic_raw_since_ms, now_ms);
    return lost >= (uint32_t)S31_PRESENCE_GRACE_MS ? 0U : (uint32_t)S31_PRESENCE_GRACE_MS - lost;
}

static inline void s31_presence_debounce(s31_presence_t *p, const s31_presence_input_t *in)
{
    /* Car: present at once, absent only after a sustained drop. */
    if (in->car_link_up) {
        p->car_present = true;
    } else if (p->car_raw) {
        p->car_down_since_ms = in->now_ms;
    }
    p->car_raw = in->car_link_up;
    if (!in->car_link_up && p->car_present &&
        s31_presence_elapsed(p->car_down_since_ms, in->now_ms) >= (uint32_t)S31_PRESENCE_CAR_ABSENT_MS) {
        p->car_present = false;
    }

    /* Mic: live after a short stretch of signal, gone after a long silence. */
    if (in->mic_signal != p->mic_raw) {
        p->mic_raw = in->mic_signal;
        p->mic_raw_since_ms = in->now_ms;
    }
    uint32_t held = s31_presence_elapsed(p->mic_raw_since_ms, in->now_ms);
    if (p->mic_raw && held >= (uint32_t)S31_PRESENCE_MIC_LIVE_MS) {
        p->mic_live = true;
    } else if (!p->mic_raw && held >= (uint32_t)S31_PRESENCE_MIC_ABSENT_MS) {
        p->mic_live = false;
    }

    if (p->rearm_pending && p->mic_raw && held >= (uint32_t)S31_PRESENCE_REARM_MS) {
        p->rearm_pending = false;
    }
    if (p->slow_return && p->mic_raw && held >= (uint32_t)S31_PRESENCE_SLOW_RETURN_MS) {
        p->slow_return = false;
    }
}

static inline uint32_t s31_presence_update(s31_presence_t *p, const s31_presence_input_t *in)
{
    uint32_t events = 0U;
    s31_presence_profiles_t before = p->wanted;

    s31_presence_debounce(p, in);
    p->car_calls = in->car_calls;
    bool action_before = p->phone_action;
    p->phone_action = in->phone_action;

    s31_presence_profiles_t base = S31_PRESENCE_NONE;
    if (p->car_present) {
        bool headset = p->mic_live && !p->rearm_pending && !p->slow_return;
        base = headset || in->car_calls ? S31_PRESENCE_A2DP_HFP : S31_PRESENCE_A2DP;
    }
    if (in->phone_action) {
        /* The action came from the car's dial, so the car is there even before car_present
         * settles: the phone's HFP carries the action to the phone. */
        base = S31_PRESENCE_A2DP_HFP;
    }

    if (in->call_active) {
        p->in_call = true;
        /* HFP never comes or goes mid-call, except the mic-loss rule; music
         * (A2DP alone) may follow the car. */
        if (p->wanted != S31_PRESENCE_A2DP_HFP) {
            /* (A phone action is the car asking for HFP: it may bring HFP up mid-call.) */
            p->wanted = base == S31_PRESENCE_A2DP_HFP && !in->phone_action ? S31_PRESENCE_A2DP : base;
        } else {
            uint32_t lost = p->mic_raw ? 0U : s31_presence_elapsed(p->mic_raw_since_ms, in->now_ms);
            if (in->car_calls || in->phone_action) {
                /* The car runs the call (its own mic when the Lark is off): a lost mic
                 * never moves the call to the phone. A voice journal (phone_action) is
                 * the same: the phone's self-managed call records the car's mic. */
                if (p->grace_active) {
                    p->grace_active = false;
                    events |= S31_PRESENCE_EV_GRACE_CANCEL;
                }
            } else if (p->mic_raw) {
                if (p->grace_active) {
                    p->grace_active = false;
                    events |= S31_PRESENCE_EV_GRACE_CANCEL;
                }
            } else if (lost >= (uint32_t)S31_PRESENCE_GRACE_MS) {
                if (!p->grace_active) {
                    events |= S31_PRESENCE_EV_GRACE_START; /* missed ticks: still beep once */
                }
                p->grace_active = false;
                p->rearm_pending = true;
                p->wanted = S31_PRESENCE_A2DP;
                events |= S31_PRESENCE_EV_GRACE_EXPIRED;
            } else if (!p->grace_active && lost >= (uint32_t)S31_PRESENCE_GRACE_CONFIRM_MS) {
                p->grace_active = true;
                events |= S31_PRESENCE_EV_GRACE_START;
            }
        }
    } else {
        p->in_call = false;
        if (p->grace_active) {
            p->grace_active = false;
            events |= S31_PRESENCE_EV_GRACE_CANCEL;
        }
        if (before == S31_PRESENCE_A2DP_HFP && base == S31_PRESENCE_A2DP && !p->mic_live &&
            !in->car_calls && !action_before) {
            /* (Not after an action: its HFP was only borrowed, the mic did not fail.) */
            /* Headset dropped for mic loss outside a call. A second such drop
             * soon after the first means a flaky mic: slow the next return. */
            if (p->idle_dropped && s31_presence_elapsed(p->idle_drop_ms, in->now_ms) <
                                       (uint32_t)S31_PRESENCE_REPEAT_DROP_WINDOW_MS) {
                p->slow_return = true;
            }
            p->idle_dropped = true;
            p->idle_drop_ms = in->now_ms;
        }
        p->wanted = base;
    }

    if (p->wanted != before) {
        events |= S31_PRESENCE_EV_WANTED_CHANGED;
    }
    return events;
}

#define S31_PRESENCE_PHONE_RETRY_MS 60000U

typedef struct {
    uint32_t started_ms;
    bool released;
} s31_phone_retry_t;

/* One retry window per car release. An ordinary car loss never opens it. */
static inline bool s31_phone_retry_step(s31_phone_retry_t *retry, bool car_released,
                                       uint32_t now_ms)
{
    if (car_released && !retry->released) {
        retry->started_ms = now_ms;
    }
    retry->released = car_released;
    return car_released &&
           (uint32_t)(now_ms - retry->started_ms) < S31_PRESENCE_PHONE_RETRY_MS;
}

/* What the reconnect worker should do with the phone link for `wanted`. */
typedef struct {
    bool page_hfp;
    bool page_a2dp;
    bool drop_hfp;
    bool drop_a2dp;
} s31_presence_gate_t;

/* acl_up_ms: how long the phone ACL has been up (0 if down); hfp_up_ms: how long
 * HFP has been connected (0 if not). */
static inline s31_presence_gate_t s31_presence_gate(s31_presence_profiles_t wanted,
                                                    uint32_t acl_up_ms, bool hfp_up,
                                                    uint32_t hfp_up_ms, bool a2dp_up)
{
    s31_presence_gate_t gate;
    bool held = acl_up_ms < (uint32_t)S31_PRESENCE_INBOUND_HOLD_MS;
    gate.page_a2dp = wanted != S31_PRESENCE_NONE;
    gate.page_hfp = wanted == S31_PRESENCE_A2DP_HFP;
    gate.drop_hfp = hfp_up && !gate.page_hfp &&
                    hfp_up_ms >= (uint32_t)S31_PRESENCE_DROP_SETTLE_MS &&
                    (wanted != S31_PRESENCE_NONE || !held);
    gate.drop_a2dp = a2dp_up && !gate.page_a2dp && !held;
    return gate;
}

/* A post-action HFP hold (phone_action) only keeps the phone's headset warm for the car's next
 * voice tag. A real call must not land on it: with no live mic and no call forwarding nothing
 * would carry the caller's voice until the hold ran out. So the hold yields to any call the
 * phone reports that is not the journal's own: a ring (an incoming call is never the journal's
 * outgoing self-managed call), or any call state once the journal no longer masks calls
 * (its session plus S31_JOURNAL_MASK_TAIL_MS). */
static inline bool s31_presence_hold_yields(uint8_t call, uint8_t callsetup, bool journal_masked)
{
    if (callsetup == 1U) {
        return true;
    }
    return !journal_masked && (call != 0U || callsetup != 0U);
}

static inline const char *s31_presence_name(s31_presence_profiles_t wanted)
{
    switch (wanted) {
    case S31_PRESENCE_A2DP:
        return "a2dp";
    case S31_PRESENCE_A2DP_HFP:
        return "a2dp_hfp";
    default:
        return "none";
    }
}
