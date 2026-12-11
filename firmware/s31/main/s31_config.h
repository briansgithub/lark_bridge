#pragma once

#include <stdint.h>

enum {
    S31_LARK_USB_VID = 0x3547,
    S31_LARK_USB_PID = 0x0407,

    S31_AUDIO_SAMPLE_RATE_HZ = 48000,
    S31_AUDIO_CHANNELS = 2,
    S31_AUDIO_BITS_PER_SAMPLE = 16,

    S31_I2S_BCLK_GPIO = 47,
    S31_I2S_WS_GPIO = 48,
    S31_I2S_DATA_GPIO = 45,

    S31_LINK_UART_PORT = 1,
    S31_LINK_UART_TX_GPIO = 43,
    S31_LINK_UART_RX_GPIO = 44,
    /* 921600 since the car-mic uplink (CALL_AUDIO, about 18 kB/s); must match the 32UE. */
    S31_LINK_UART_BAUD = 921600,

    S31_LINK_HEARTBEAT_PERIOD_MS = 500,
    S31_LINK_TIMEOUT_MS = 1400,

    S31_BT_RECONNECT_INITIAL_MS = 6000,
    S31_BT_RECONNECT_PEER_PROFILE_MS = 2000,
    S31_BT_RECONNECT_DISCONNECT_HOLD_MS = 6000,
    S31_BT_RECONNECT_MAX_MS = 30000,
    S31_BT_RECONNECT_STALL_MS = 10000,
    S31_BT_RECONNECT_RECYCLE_STALLS = 2,
    S31_BT_RECONNECT_RECYCLE_COOLDOWN_MS = 30000,
    /* Frozen phone link (bt_gateway.c, frozen_link_check): call audio still open this long
     * after a call ended (a phone closes it within 0.5 s), or a call command unanswered,
     * makes the S31 ask the phone for its calls; no answer in this long restarts the S31.
     * 2 s each (were 3 s): a live phone closes call audio and answers within 0.5 s. */
    S31_FROZEN_SCO_AFTER_CALL_MS = 2000,
    S31_FROZEN_PROBE_MS = 2000,
    /* After that restart Android pauses the music; Play is pressed once the phone is back
     * (status settled this long), if it was playing, within the window from boot (or from the
     * end of the call, for a restart during one). */
    S31_FROZEN_RESUME_SETTLE_MS = 1500,
    S31_FROZEN_RESUME_WINDOW_MS = 60000,
    /* Right after a call Android ignores Play (bench 2026-12-09: a press 1.8 s after the call
     * ended did nothing, one 26 s after worked; after a normal reject the phone itself resumed
     * at 3.7 s). So wait this long after a call, and press again until the phone reports
     * playing, this many times this far apart. */
    S31_FROZEN_RESUME_AFTER_CALL_SETTLE_MS = 4000,
    S31_FROZEN_RESUME_RETRY_MS = 3000,
    S31_FROZEN_RESUME_PRESSES = 4,
    /* Music counts as playing before a call if the phone reported it playing this close to the
     * call's start (Android pauses it for the call, and its status changes first). A restart
     * during a call, or this soon after one ended, resumes that music. Measured 2026-12-10,
     * 305 calls: pause to call start median 70 ms, p95 210 ms, max 560 ms (car). Was 5 s, which
     * also resumed music the driver had paused up to 5 s before a call. */
    S31_FROZEN_MUSIC_LOOKBACK_MS = 1500,
    S31_FROZEN_CALL_RECENT_MS = 15000,
    /* A2DP opens that get as far as the media config and then fail (BTA_AV_OPEN_EVT status 3)
     * this many times in a row, with hands-free up and no call, restart the S31: Bluedroid kept
     * state from a dropped link (car 2026-12-10 00:59: 18 failures in a row until a restart).
     * At most this many such restarts in a row, until A2DP connects again. */
    S31_A2DP_OPEN_FAIL_RESTART = 3,
    S31_A2DP_OPEN_FAIL_RESTARTS_MAX = 2,
    /* L2CAP tries Create_Connection 6 times per page; a full page of 0x0b
     * ("connection exists") with no profile up means an orphaned ACL. */
    S31_BT_CONN_EXISTS_RECYCLE = 6,
    /* After a reset that cut a live link, the phone keeps the stale ACL
     * until its link supervision timeout (the Pixel negotiates 8000 slots,
     * 5 s). Paging it before then fails with HCI 0x0B ("connection already
     * exists") and leaves Bluedroid ignoring later connect requests (D4).
     * The reconnect task starts about 0.8 s after boot, so this places the
     * first page about 6 s after reset. */
    S31_BT_RECONNECT_BOOT_HOLD_MS = 5000,
    /* Two user disconnects (HCI 0x13 from the phone) without a sustained
     * connection in between mean "stop paging me" until power cycle. */
    S31_BT_INTENTIONAL_DISCONN_LIMIT = 2,
    S31_BT_INTENTIONAL_DISCONN_RESET_MS = 120000,
    S31_BT_HCI_REMOTE_USER_TERMINATED = 0x13,

    /* Adaptive profiles (docs/plan-adaptive-profiles.md). */
    S31_PRESENCE_CAR_ABSENT_MS = 10000,  /* car link down this long = no car */
    S31_PRESENCE_MIC_LIVE_MS = 1000,     /* Lark signal this long = mic live */
    S31_PRESENCE_MIC_ABSENT_MS = 10000,  /* no Lark signal this long = no mic */
    S31_PRESENCE_GRACE_CONFIRM_MS = 2000, /* in a call: loss this long starts the beep */
    S31_PRESENCE_GRACE_MS = 15000,       /* in a call: loss this long moves the call */
    /* After a mid-call drop the phone's call state is invisible (it lives on
     * HFP), so HFP only returns once the mic has been live this long. */
    S31_PRESENCE_REARM_MS = 60000,
    /* A flaky Lark (in and out of range) must not make the phone's headset
     * connect and drop over and over: after a second mic-loss drop within the
     * window, HFP only returns once the mic has been live this long. */
    S31_PRESENCE_REPEAT_DROP_WINDOW_MS = 300000,
    S31_PRESENCE_SLOW_RETURN_MS = 30000,
    /* A phone that connects while no car is present is kept this long, so the
     * 32UE can bring the car up (it pages the car when it sees a phone). */
    S31_PRESENCE_INBOUND_HOLD_MS = 60000,
    /* An unwanted profile must be up this long before we drop it (lets the
     * phone finish connecting) and drops repeat at most this often. */
    S31_PRESENCE_DROP_SETTLE_MS = 3000,
    S31_PRESENCE_DROP_RETRY_MS = 5000,
    /* Mic lost in a call: one alert beep on the car speakers. */
    S31_ALERT_BEEP_HZ = 880,
    S31_ALERT_BEEP_MS = 400,
    S31_ALERT_BEEP_DBFS = -12,
    /* A flaky mic in a call must not beep every few seconds: one beep per minute. */
    S31_ALERT_BEEP_MIN_GAP_MS = 60000,
    /* Car voice-tag phone action: the phone took it (short high) or not (long low). */
    S31_ACTION_OK_BEEP_HZ = 1320,
    S31_ACTION_OK_BEEP_MS = 150,
    S31_ACTION_FAIL_BEEP_HZ = 330,
    S31_ACTION_FAIL_BEEP_MS = 700,
    /* Voice journal: "speak now" once the phone's audio link is up. */
    S31_JOURNAL_GO_BEEP_HZ = 880,
    S31_JOURNAL_GO_BEEP_MS = 300,
};

#define S31_BT_DEVICE_NAME "LarkBridge"
