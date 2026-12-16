#include "bt_gateway.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_router.h"
#include "bridge_call.h"
#include "bridge_link.h"
#include "bridge_session.h"
#include "bridge_tap.h"
#include "car_play_guard.h"
#include "esp_a2dp_api.h"
#include "esp_avrc_api.h"
#include "esp_bt.h"
#include "esp_bt_device.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_hf_client_api.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gateway_state.h"
#include "link_uart.h"
#include "media_meta_cache.h"
#include "presence.h"
#include "s31_peer_store.h"
#include "reconnect_timer.h"
#include "s31_config.h"
#include "hfp_sco_fix.h"

static const char *TAG = "s31_bt";
static atomic_bool s_hfp_audio_connected;
/* HFP SCO data path since boot: packets from the phone, uplink requests from the
 * stack, and the last length of each (an uplink length of 0 means the stack
 * never asks us for audio). */
/* Phone links lost to an LMP response timeout (0x22): the controller stalled in a link
 * negotiation (seen at in-band ring and call end) and no AT command got through for 30 s. */
static atomic_uint s_lmp_timeouts;
/* Set by a 0x22 drop, taken by the reconnect worker: restart the S31 instead of reconnecting.
 * Bluedroid's state from the frozen link can outlive the drop (bench 2026-12-09 14:12: the
 * hands-free audio state stayed "shutting", the phone's next two calls never opened call audio
 * on the S31, then AT timeouts). */
static atomic_bool s_lmp_drop_restart;
static atomic_bool s_lmp_drop_playing; /* the phone's play status as the link dropped */
/* Whether a call (or call setup) was on as the link dropped: the hands-free link goes down with
 * it and clears s_call_present/s_call_setup before the restart decides (bench 2026-12-10 03:22:
 * a 0x22 during an outgoing call's ringing; the restart planned no Play and the music stayed
 * off after the call). */
static atomic_bool s_lmp_drop_call;
/* When the phone's call or call setup last began (HFP callbacks), so "music before the call"
 * does not depend on the worker's tick seeing the call start. */
static _Atomic uint32_t s_call_began_ms;
/* A2DP opens in a row that reached the media config and then failed (a2dp_callback), and
 * whether the open in progress reached it. Reset when A2DP connects. */
static atomic_uint s_a2dp_open_fails;
static atomic_bool s_a2dp_open_cfg;
/* Restarts for those failures in a row (carried across them in .noinit); reconnect worker. */
static uint32_t s_a2dp_fail_restarts;
/* Frozen-link watch (frozen_link_check): AT responses from the phone, when the last call
 * ended while its call audio was open (0 = nothing to watch), a call command the phone
 * never answered, and the stack resets it made. */
static atomic_uint s_at_responses;
static atomic_uint s_call_end_ms;
static atomic_bool s_at_unanswered;
static atomic_uint s_frozen_resets;
/* A frozen link is cleared by restarting the S31 (frozen_link_restart): Bluedroid's own stack
 * recycle needs the controller to answer and asserted in fixed_pkt_queue_enqueue when it did
 * not (car 2026-12-09 02:41). .noinit RAM carries the restart count and "music was playing"
 * across the software reset; a power cycle starts clean. */
#define S31_FROZEN_PERSIST_MAGIC 0x4C42465AU /* "LBFZ" */
typedef struct {
    uint32_t magic;
    uint32_t restarts;
    uint32_t resume;
    uint32_t a2dp_fail_restarts;
    uint32_t check;
} s31_frozen_persist_t;
static __NOINIT_ATTR s31_frozen_persist_t s_frozen_persist;
/* What a frozen-link restart resumes (s31_frozen_persist_t.resume). */
enum {
    FROZEN_RESUME_NONE = 1U,       /* music was not playing */
    FROZEN_RESUME_PLAY = 2U,       /* press Play once the phone is back */
    FROZEN_RESUME_AFTER_CALL = 3U, /* a call was on: press Play once it is over */
};
/* Music to resume after a frozen-link restart: set at boot, then the reconnect worker's. */
static bool s_resume_armed;
static bool s_resume_after_call;
static bool s_resume_wait_logged;
static uint32_t s_resume_armed_ms;
static uint32_t s_resume_ready_ms;
static uint32_t s_resume_presses;
static uint32_t s_resume_pressed_ms;
#if CONFIG_LARKBRIDGE_TEST_IMAGE
static atomic_bool s_test_probe_deaf; /* `fault frozen_link`: ignore the phone's answer once */
/* `fault frozen_calls`: from now until the restart, call commands never reach the phone and
 * its answers to the check are ignored, as on a link frozen at a ring. */
static atomic_bool s_test_frozen_calls;
static atomic_bool s_test_a2dp_fail; /* a2dp_open_fail: treat A2DP as down for the check */
/* `fault journal_stall`: next journal/plan start simulates a controller freeze on eSCO setup
 * (live session, no SCO, deaf to AT+CLCC probe) to test the 5 s + 2 s recovery path. */
static atomic_bool s_test_journal_stall;
#endif
static atomic_uint s_sco_in_n;
static atomic_uint s_sco_in_len;
static atomic_uint s_sco_out_n;
static atomic_uint s_sco_out_len;
static atomic_bool s_sco_fix_asked; /* per SCO link: uplink size fix requested */
#if CONFIG_LARKBRIDGE_TEST_IMAGE
/* Phase 0 probe: keep HFP down (refuse phone-initiated SLCs) to watch Android. */
static atomic_bool s_test_hfp_hold;
static atomic_uint s_test_hfp_refused;
#endif
static atomic_bool s_avrcp_connected;
static atomic_bool s_a2dp_format_supported;
static atomic_bool s_hfp_profile_ready;
static atomic_bool s_a2dp_profile_ready;
static atomic_bool s_tap_release_pending;
static atomic_bool s_acl_exists_collision;
static atomic_int s_hfp_service_state;
static atomic_int s_a2dp_connection_state;
static atomic_uint s_hfp_connection_completions;
static atomic_uint s_a2dp_connection_completions;
static atomic_uint_fast32_t s_a2dp_rx_packets;
static atomic_uint_fast32_t s_a2dp_rx_bytes;
static bool s_call_present;
static bool s_call_setup;
static bool s_call_route_active;
static uint8_t s_next_transaction_label;
static uint8_t s_key_transaction_label[128];
/* Tap bookkeeping (bridge_tap.c) and the passthrough labels, under s_avrcp_lock. */
static bridge_tap_state_t s_tap;
static SemaphoreHandle_t s_avrcp_lock;
/* Set from the AVRCP callback on disconnect; the next submission forgets owed releases. */
static atomic_bool s_tap_reset_requested;
static portMUX_TYPE s_upstream_mux = portMUX_INITIALIZER_UNLOCKED;
static esp_bd_addr_t s_upstream_bda;
static bool s_upstream_bda_valid;
/* Feature 3B: now-playing cache, written by AVRCP CT callbacks and drained by
 * link_task, under s_meta_mux. Metadata commands use their own 4-bit labels. */
static portMUX_TYPE s_meta_mux = portMUX_INITIALIZER_UNLOCKED;
static s31_meta_cache_t s_meta;

static bool meta_phone_playing(void)
{
    portENTER_CRITICAL(&s_meta_mux);
    bool playing = s_meta.have_play_status && s_meta.play_status == ESP_AVRC_PLAYBACK_PLAYING;
    portEXIT_CRITICAL(&s_meta_mux);
    return playing;
}
static uint8_t s_meta_label;
static atomic_bool s_meta_active;
#define S31_META_ATTR_MASK                                                                    \
    (ESP_AVRC_MD_ATTR_TITLE | ESP_AVRC_MD_ATTR_ARTIST | ESP_AVRC_MD_ATTR_ALBUM |              \
     ESP_AVRC_MD_ATTR_TRACK_NUM | ESP_AVRC_MD_ATTR_NUM_TRACKS | ESP_AVRC_MD_ATTR_GENRE |      \
     ESP_AVRC_MD_ATTR_PLAYING_TIME)
#define S31_META_POS_INTERVAL_S 2U
/* Feature 1: intentional-disconnect strikes, under s_disconn_mux. RAM only, but
 * mirrored into .noinit RAM so a panic/watchdog/software reset keeps them; a power
 * cycle still starts clean. Without this, a crash during the user's second
 * disconnect rebooted with zero strikes and the S31 paged the phone again. */
static portMUX_TYPE s_disconn_mux = portMUX_INITIALIZER_UNLOCKED;
static s31_reconnect_disconn_tracker_t s_disconn;
#define S31_DISCONN_PERSIST_MAGIC 0x4C424453U /* "LBDS" */
typedef struct {
    uint32_t magic;
    uint32_t strike_count;
    uint32_t suppressed;
    uint32_t check;
} s31_disconn_persist_t;
static __NOINIT_ATTR s31_disconn_persist_t s_disconn_persist;

static uint32_t disconn_persist_check(const s31_disconn_persist_t *p)
{
    return ~(p->magic ^ (p->strike_count * 0x9E3779B1U) ^ (p->suppressed << 16));
}

/* Caller holds s_disconn_mux. */
static void disconn_persist_save_locked(void)
{
    s_disconn_persist.magic = S31_DISCONN_PERSIST_MAGIC;
    s_disconn_persist.strike_count = s_disconn.strike_count;
    s_disconn_persist.suppressed = s_disconn.suppressed ? 1U : 0U;
    s_disconn_persist.check = disconn_persist_check(&s_disconn_persist);
}

static void disconn_tracker_restore(void)
{
    esp_reset_reason_t reason = esp_reset_reason();
    bool warm = reason == ESP_RST_PANIC || reason == ESP_RST_SW || reason == ESP_RST_INT_WDT ||
                reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT;
    s31_disconn_persist_t saved = s_disconn_persist;
    bool valid = saved.magic == S31_DISCONN_PERSIST_MAGIC &&
                 saved.check == disconn_persist_check(&saved) &&
                 saved.strike_count <= (uint32_t)S31_BT_INTENTIONAL_DISCONN_LIMIT && saved.suppressed <= 1U;
    portENTER_CRITICAL(&s_disconn_mux);
    s31_disconn_tracker_init(&s_disconn);
    if (warm && valid) {
        s_disconn.strike_count = saved.strike_count;
        s_disconn.suppressed = saved.suppressed != 0U;
    }
    disconn_persist_save_locked();
    portEXIT_CRITICAL(&s_disconn_mux);
    if (warm && valid && (saved.strike_count != 0U || saved.suppressed != 0U)) {
        ESP_LOGW(TAG, "reset reason %d: kept %u/%u intentional-disconnect strikes, suppressed=%u",
                 (int)reason, (unsigned int)saved.strike_count,
                 (unsigned int)S31_BT_INTENTIONAL_DISCONN_LIMIT, (unsigned int)saved.suppressed);
    }
}

static uint32_t frozen_persist_check(const s31_frozen_persist_t *p)
{
    return ~(p->magic ^ (p->restarts * 0x9E3779B1U) ^ (p->resume << 20) ^
             (p->a2dp_fail_restarts << 26));
}

/* Boot: after a frozen-link restart, keep its count and arm the music resume. */
static void frozen_restart_restore(void)
{
    s31_frozen_persist_t saved = s_frozen_persist;
    bool valid = esp_reset_reason() == ESP_RST_SW && saved.magic == S31_FROZEN_PERSIST_MAGIC &&
                 saved.check == frozen_persist_check(&saved) &&
                 saved.resume <= FROZEN_RESUME_AFTER_CALL;
    uint32_t restarts = valid ? saved.restarts : 0U;
    atomic_store_explicit(&s_frozen_resets, restarts, memory_order_relaxed);
    s_a2dp_fail_restarts = valid ? saved.a2dp_fail_restarts : 0U;
    if (valid && saved.resume != 0U) {
        s_resume_armed = saved.resume == FROZEN_RESUME_PLAY ||
                         saved.resume == FROZEN_RESUME_AFTER_CALL;
        s_resume_after_call = saved.resume == FROZEN_RESUME_AFTER_CALL;
        s_resume_wait_logged = false;
        s_resume_armed_ms = 0U; /* the window counts from boot */
        s_resume_ready_ms = 0U;
        ESP_LOGW(TAG, "PHONELINK restarted for a frozen link (%u since power-on)%s",
                 (unsigned)restarts,
                 s_resume_after_call ? "; Play follows once the call is over"
                 : s_resume_armed    ? "; Play follows once the phone is back"
                                     : "");
    }
    s_frozen_persist.magic = S31_FROZEN_PERSIST_MAGIC;
    s_frozen_persist.restarts = restarts;
    s_frozen_persist.resume = 0U;
    s_frozen_persist.a2dp_fail_restarts = s_a2dp_fail_restarts;
    s_frozen_persist.check = frozen_persist_check(&s_frozen_persist);
}

/* Reconnect worker: the controller no longer answers, so restart the S31 (HCI_Reset through
 * Bluedroid would need it to answer). The phone reconnects about 10 s later. */
static void frozen_link_restart(uint32_t resume)
{
    s_frozen_persist.magic = S31_FROZEN_PERSIST_MAGIC;
    s_frozen_persist.restarts = atomic_load_explicit(&s_frozen_resets, memory_order_relaxed);
    s_frozen_persist.resume = resume;
    s_frozen_persist.a2dp_fail_restarts = s_a2dp_fail_restarts;
    s_frozen_persist.check = frozen_persist_check(&s_frozen_persist);
    ESP_LOGW(TAG, "PHONELINK restarting the S31 to clear the frozen link");
    vTaskDelay(pdMS_TO_TICKS(100U)); /* let the log drain */
    esp_restart();
}

static bool address_matches(const uint8_t first[ESP_BD_ADDR_LEN],
                            const uint8_t second[ESP_BD_ADDR_LEN])
{
    return memcmp(first, second, ESP_BD_ADDR_LEN) == 0;
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static bool upstream_snapshot(esp_bd_addr_t address)
{
    bool valid;

    portENTER_CRITICAL(&s_upstream_mux);
    valid = s_upstream_bda_valid;
    if (valid && address != NULL) {
        memcpy(address, s_upstream_bda, ESP_BD_ADDR_LEN);
    }
    portEXIT_CRITICAL(&s_upstream_mux);
    return valid;
}

static void upstream_identity_set(const esp_bd_addr_t address)
{
    portENTER_CRITICAL(&s_upstream_mux);
    memcpy(s_upstream_bda, address, ESP_BD_ADDR_LEN);
    s_upstream_bda_valid = true;
    portEXIT_CRITICAL(&s_upstream_mux);
}

static void upstream_identity_clear(void)
{
    portENTER_CRITICAL(&s_upstream_mux);
    memset(s_upstream_bda, 0, sizeof(s_upstream_bda));
    s_upstream_bda_valid = false;
    portEXIT_CRITICAL(&s_upstream_mux);
}

static bool accept_or_bind_upstream(const uint8_t address[ESP_BD_ADDR_LEN])
{
    bool accepted;
    bool newly_bound = false;

    portENTER_CRITICAL(&s_upstream_mux);
    if (s_upstream_bda_valid) {
        accepted = address_matches(s_upstream_bda, address);
    } else {
        memcpy(s_upstream_bda, address, ESP_BD_ADDR_LEN);
        s_upstream_bda_valid = true;
        accepted = true;
        newly_bound = true;
    }
    portEXIT_CRITICAL(&s_upstream_mux);
    if (!newly_bound) {
        return accepted;
    }
    esp_err_t result = s31_peer_store_save(address);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "could not persist Pixel identity: %s", esp_err_to_name(result));
        s31_gateway_set_fault(BRIDGE_FAULT_BLUETOOTH);
        upstream_identity_clear();
        return false;
    }
    result = esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "could not close pairing visibility: %s", esp_err_to_name(result));
    }
    ESP_LOGI(TAG, "bound upstream Pixel identity to %02x:%02x:%02x:%02x:%02x:%02x",
             address[0], address[1], address[2], address[3], address[4], address[5]);
    return true;
}

static bool upstream_allowed(const uint8_t address[ESP_BD_ADDR_LEN])
{
    bool allowed;

    portENTER_CRITICAL(&s_upstream_mux);
    allowed = s_upstream_bda_valid && address_matches(s_upstream_bda, address);
    portEXIT_CRITICAL(&s_upstream_mux);
    return allowed;
}

static uint8_t hci_reason_of(esp_bt_status_t status)
{
    /* Bluedroid reports HCI reasons offset by ESP_BT_STATUS_BASE_FOR_HCI_ERR. */
    int value = (int)status;
    if (value >= (int)ESP_BT_STATUS_BASE_FOR_HCI_ERR) {
        value -= (int)ESP_BT_STATUS_BASE_FOR_HCI_ERR;
    }
    return (uint8_t)value;
}

static void disconn_on_acl_up(const uint8_t address[ESP_BD_ADDR_LEN])
{
    if (!upstream_allowed(address)) {
        return;
    }
    portENTER_CRITICAL(&s_disconn_mux);
    bool lifted = s31_disconn_tracker_on_connected(&s_disconn, now_ms());
    unsigned int strikes = s_disconn.strike_count;
    disconn_persist_save_locked();
    portEXIT_CRITICAL(&s_disconn_mux);
    if (lifted) {
        ESP_LOGI(TAG, "phone-initiated reconnect while suppressed: auto-reconnect re-enabled, "
                      "strikes reset");
    } else if (strikes != 0U) {
        ESP_LOGI(TAG, "phone ACL up with %u/%u intentional-disconnect strikes", strikes,
                 (unsigned int)S31_BT_INTENTIONAL_DISCONN_LIMIT);
    }
}

static void disconn_on_acl_down(const uint8_t address[ESP_BD_ADDR_LEN], esp_bt_status_t reason)
{
    if (!upstream_allowed(address)) {
        return;
    }
    uint8_t hci = hci_reason_of(reason);
    portENTER_CRITICAL(&s_disconn_mux);
    s31_disconn_outcome_t outcome = s31_disconn_tracker_on_disconnect(&s_disconn, hci);
    unsigned int strikes = s_disconn.strike_count;
    disconn_persist_save_locked();
    portEXIT_CRITICAL(&s_disconn_mux);
    switch (outcome) {
    case S31_DISCONN_STRIKE:
        ESP_LOGI(TAG, "intentional disconnect (reason=0x%02x) strike %u/%u; auto-reconnect stays on",
                 hci, strikes, (unsigned int)S31_BT_INTENTIONAL_DISCONN_LIMIT);
        break;
    case S31_DISCONN_SUPPRESSED:
        ESP_LOGW(TAG, "intentional disconnect (reason=0x%02x) strike %u/%u; reconnect_suppressed=1 "
                      "until power cycle or phone-initiated connect",
                 hci, strikes, (unsigned int)S31_BT_INTENTIONAL_DISCONN_LIMIT);
        break;
    default:
        if (hci == 0x22U) {
            atomic_fetch_add_explicit(&s_lmp_timeouts, 1U, memory_order_relaxed);
            ESP_LOGW(TAG, "PHONELINK frozen: link negotiation timed out (0x22), the phone link "
                          "carried nothing for 30 s (%u since boot)",
                     atomic_load_explicit(&s_lmp_timeouts, memory_order_relaxed));
            /* AVRCP clears the play status just after this, so take it now. */
            atomic_store_explicit(&s_lmp_drop_playing, meta_phone_playing(), memory_order_relaxed);
            atomic_store_explicit(&s_lmp_drop_call, s_call_present || s_call_setup,
                                  memory_order_relaxed);
            atomic_store_explicit(&s_lmp_drop_restart, true, memory_order_release);
        }
        ESP_LOGI(TAG, "phone ACL down reason=0x%02x (not an intentional-disconnect strike)", hci);
        break;
    }
}

static bool disconn_tick_allows_reconnect(uint32_t current_ms)
{
    portENTER_CRITICAL(&s_disconn_mux);
    bool forgiven = s31_disconn_tracker_tick(&s_disconn, current_ms);
    bool allowed = s31_disconn_tracker_reconnect_allowed(&s_disconn);
    if (forgiven) {
        disconn_persist_save_locked();
    }
    portEXIT_CRITICAL(&s_disconn_mux);
    if (forgiven) {
        ESP_LOGI(TAG, "connection sustained %u ms: intentional-disconnect strikes reset",
                 (unsigned int)S31_BT_INTENTIONAL_DISCONN_RESET_MS);
    }
    return allowed;
}

static bool upstream_allows_pairing(const uint8_t address[ESP_BD_ADDR_LEN])
{
    bool allowed;

    portENTER_CRITICAL(&s_upstream_mux);
    allowed = !s_upstream_bda_valid || address_matches(s_upstream_bda, address);
    portEXIT_CRITICAL(&s_upstream_mux);
    return allowed;
}

bool s31_bt_avrcp_command_supported(uint8_t command)
{
    switch (command) {
    case ESP_AVRC_PT_CMD_VOL_UP:
    case ESP_AVRC_PT_CMD_VOL_DOWN:
    case ESP_AVRC_PT_CMD_MUTE:
    case ESP_AVRC_PT_CMD_PLAY:
    case ESP_AVRC_PT_CMD_STOP:
    case ESP_AVRC_PT_CMD_PAUSE:
    case ESP_AVRC_PT_CMD_REWIND:
    case ESP_AVRC_PT_CMD_FAST_FORWARD:
    case ESP_AVRC_PT_CMD_FORWARD:
    case ESP_AVRC_PT_CMD_BACKWARD:
        return true;
    default:
        return false;
    }
}

/* ---- Call control: car call buttons forwarded from the output board ----
 * The phone's call indicators are mirrored into s_call_state (sent to the
 * output as CALL_STATE), and one command at a time waits for the phone's
 * AT response (sent back as CALL_RESULT). See bridge_call.h. The 9 Pro answered 49 of 49
 * commands within 0.49 s (median 0.13 s; logs 2026-12-08..10); no answer in 2.5 s is a frozen
 * link (frozen_link_check), and the wheel's ring freeze restarts that much sooner (was 5 s). */
#define CALL_RESPONSE_TIMEOUT_MS 2500U
static portMUX_TYPE s_call_mux = portMUX_INITIALIZER_UNLOCKED;
static bridge_call_state_t s_call_state;
static uint32_t s_call_state_gen = 1U;
static bool s_call_pending;
static bridge_call_result_t s_call_pending_cmd; /* id and kind of the command in flight */
static uint32_t s_call_pending_ms;
static bool s_call_result_ready;
static bridge_call_result_t s_call_result;
static atomic_uint s_call_commands;
static atomic_uint s_call_failures;
/* The phone's CIND service indicator. Starts true, so a test image treats an
 * unknown phone as one with a SIM until the phone says otherwise. */
static atomic_bool s_phone_service = true;
#if CONFIG_LARKBRIDGE_TEST_IMAGE
static char s_dial_allow[BRIDGE_CALL_NUMBER_MAX + 1U]; /* RAM only; set by `call allow` */
/* `call allow only <n>`: the fictional 555-01xx range is refused too. It is also
 * refused whenever the phone reports network service: on a phone with a SIM a
 * 555 number is a real call. */
static bool s_dial_only;
/* Redial calls the phone's last number, which no allowlist can check: off until
 * `call allow redial` (RAM only). */
static bool s_redial_allow;
#endif

static void call_finish_locked(uint8_t result, uint8_t cme)
{
    if (!s_call_pending) {
        return;
    }
    s_call_pending = false;
    s_call_result = s_call_pending_cmd;
    s_call_result.result = result;
    s_call_result.cme = cme;
    s_call_result_ready = true;
}

static void call_log_state(const char *why)
{
    bridge_call_state_t copy;
    portENTER_CRITICAL(&s_call_mux);
    copy = s_call_state;
    portEXIT_CRITICAL(&s_call_mux);
    char masked[32];
    bridge_call_mask(copy.number, masked, sizeof(masked));
    ESP_LOGI(TAG, "CALLSTATE phone=%u call=%u setup=%u held=%u voice=%u number(%s) [%s]",
             copy.phone, copy.call, copy.callsetup, copy.held, copy.voice, masked, why);
}

static void call_state_phone_link(bool up)
{
    portENTER_CRITICAL(&s_call_mux);
    bool changed = s_call_state.phone != (up ? 1U : 0U);
    if (!up) {
        changed = changed || s_call_state.call || s_call_state.callsetup || s_call_state.held ||
                  s_call_state.voice;
        memset(&s_call_state, 0, sizeof(s_call_state));
        call_finish_locked(BRIDGE_CALL_RESULT_NO_PHONE, 0U);
    }
    s_call_state.phone = up ? 1U : 0U;
    if (changed) {
        ++s_call_state_gen;
    }
    portEXIT_CRITICAL(&s_call_mux);
    if (changed) {
        call_log_state(up ? "phone link up" : "phone link down");
    }
}

/* field: 0 call, 1 callsetup, 2 held, 3 voice */
static void call_state_set(int field, uint8_t value, const char *why)
{
    portENTER_CRITICAL(&s_call_mux);
    uint8_t *slot = field == 0   ? &s_call_state.call
                    : field == 1 ? &s_call_state.callsetup
                    : field == 2 ? &s_call_state.held
                                 : &s_call_state.voice;
    bool changed = *slot != value;
    *slot = value;
    if (s_call_state.call == 0U && s_call_state.callsetup == 0U && s_call_state.number[0]) {
        s_call_state.number[0] = '\0';
        changed = true;
    }
    if (changed) {
        ++s_call_state_gen;
    }
    portEXIT_CRITICAL(&s_call_mux);
    if (changed) {
        call_log_state(why);
    }
}

static void call_state_number(const char *number)
{
    portENTER_CRITICAL(&s_call_mux);
    const char *use = number != NULL && bridge_call_number_valid(number) ? number : "";
    bool changed = strcmp(s_call_state.number, use) != 0;
    if (changed) {
        strncpy(s_call_state.number, use, BRIDGE_CALL_NUMBER_MAX);
        s_call_state.number[BRIDGE_CALL_NUMBER_MAX] = '\0';
        ++s_call_state_gen;
    }
    portEXIT_CRITICAL(&s_call_mux);
    if (changed) {
        call_log_state("caller id");
    }
}

static void call_at_response(esp_hf_at_response_code_t code, esp_hf_cme_err_t cme)
{
    portENTER_CRITICAL(&s_call_mux);
    bool had = s_call_pending;
    uint8_t id = s_call_pending_cmd.id;
    uint8_t kind = s_call_pending_cmd.kind;
    call_finish_locked(code == ESP_HF_AT_RESPONSE_CODE_OK ? BRIDGE_CALL_RESULT_OK
                                                          : BRIDGE_CALL_RESULT_ERROR,
                       code == ESP_HF_AT_RESPONSE_CODE_CME ? (uint8_t)cme : 0U);
    portEXIT_CRITICAL(&s_call_mux);
    if (had) {
        if (code != ESP_HF_AT_RESPONSE_CODE_OK) {
            atomic_fetch_add(&s_call_failures, 1U);
        }
        ESP_LOGI(TAG, "PHONECMD id=%u %s -> phone %s (code=%d cme=%d)", id,
                 bridge_call_cmd_name(kind), code == ESP_HF_AT_RESPONSE_CODE_OK ? "OK" : "ERROR",
                 (int)code, (int)cme);
        /* A phone confirms AT+BVRA from the hands-free with OK only: no +BVRA:1
         * follows (it sends +BVRA:0 when its assistant ends). */
        if (code == ESP_HF_AT_RESPONSE_CODE_OK &&
            (kind == BRIDGE_CALL_CMD_VOICE_ON || kind == BRIDGE_CALL_CMD_VOICE_OFF)) {
            call_state_set(3, kind == BRIDGE_CALL_CMD_VOICE_ON ? 1U : 0U, "voice command OK");
        }
    } else {
        ESP_LOGI(TAG, "HFP AT response code=%d cme=%d (no call command waiting)", (int)code,
                 (int)cme);
    }
}

/* Phone actions (car voice tag 555-01NN -> the 32UE -> here). Android hands both AT commands
 * to apps: AT+XAPL=LB-ACTION-NN,0 as VENDOR_SPECIFIC_HEADSET_EVENT (category companyid.76,
 * which Tasker's Intent Received cannot match), and AT+IPHONEACCEV level as
 * BATTERY_LEVEL_CHANGED (Tasker can). A level repeated unchanged is not broadcast, so actions
 * 0..8 send their level and, S31_ACTION_REST_MS later, the rest level 9. The journal's start
 * and end (actions 0 and 1) send the XAPL only: level 0 would show a flat bridge battery, and
 * level 1 is an old Tasker battery-level command.
 *
 * The phone's HFP may be down (Lark off, no call forwarding): the action then waits up to
 * S31_ACTION_WAIT_MS while presence brings HFP up for it, and HFP stays wanted
 * S31_ACTION_HOLD_MS after the send. The phone's answer to the XAPL plays a tone on the car
 * output (best effort: heard only while the car plays Bluetooth audio). */
#define S31_ACTION_LEVELS 9U  /* actions 0..8 have a battery level; 9 is the rest level */
#define S31_ACTION_REST_LEVEL 9U
#define S31_ACTION_REST_MS 1500U
#define S31_ACTION_WAIT_MS 20000U
#define S31_ACTION_HOLD_MS 6000U
/* Keep the phone's HFP warm after a Plan/Journal/Gemini session ends so back-to-back calls
 * avoid tearing down and re-establishing HFP/RFCOMM (real car call_fwd=0, 12-13): a cold
 * action waits ~3 s for HFP, and hang-up -> voice button -> "call Plan" takes 10-20 s.
 * Any hold ends early when a real phone call appears (s31_presence_hold_yields). */
#define S31_JOURNAL_HFP_HOLD_MS 20000U
static _Atomic uint32_t s_action_rest_ms;     /* 0: no rest level due */
static _Atomic uint32_t s_action_pending;     /* 0: none, else action + 1 */
static _Atomic uint32_t s_action_deadline_ms; /* while pending */
static _Atomic uint32_t s_action_hfp_until_ms; /* 0: no HFP hold */
static atomic_bool s_action_await_reply;      /* the next AT answer is the XAPL's */
static _Atomic uint32_t s_action_reply_deadline_ms; /* 0, or when an unanswered XAPL/BVRA probes */
static _Atomic uint32_t s_action_last;        /* the action that XAPL carried */

/* Voice journal (BRIDGE_ACTION_JOURNAL, docs/plan-voice-journal.md): while a session is on, the
 * phone's HFP stays up; the LarkBridge app opens its audio link (a self-managed call) and records
 * the uplink. Android reports that call to this HF like any outgoing call (7a, Android 17:
 * callsetup 2, 3, call 1), so the call state sent to the output hides it during the session and
 * S31_JOURNAL_MASK_TAIL_MS after. Failures go to the output as CALL_RESULT for the start's id. */
#define S31_JOURNAL_SCO_WAIT_MS 15000U  /* phone's OK to the start -> its audio link up */
/* Probe the phone link (AT+CLCC) if eSCO still has not opened this long after PHONEACTION OK:
 * catches an esp-idf#19575 controller freeze on LMP_eSCO_link_req in ~7 s instead of 30 s 0x22,
 * while a live phone (e.g. missing app) answers OK in ~0.1 s and waits out S31_JOURNAL_SCO_WAIT_MS. */
#define S31_JOURNAL_SCO_PROBE_MS 5000U
#define S31_JOURNAL_MASK_TAIL_MS 10000U /* the phone's journal call can outlast the session */
static atomic_bool s_journal;            /* a session is on */
static atomic_bool s_journal_live;       /* the phone answered the start */
static atomic_bool s_journal_sco;        /* the phone's audio link came up in this session */
static _Atomic uint32_t s_journal_id;    /* the output's command id of the start */
static _Atomic uint32_t s_journal_action; /* the start: BRIDGE_ACTION_JOURNAL or _PLAN */
static _Atomic uint32_t s_journal_sco_deadline_ms;
static _Atomic uint32_t s_journal_sco_probe_ms; /* 0, or one-shot AT+CLCC probe deadline */
static _Atomic uint32_t s_journal_end_ms; /* 0, or when the last session ended */
/* The phone closing its audio link mid-session is either Stop on the phone (the app ends its
 * call: the phone reports call 0 about 10 ms after the link closes, 7a 12-11) or a real drop.
 * The session ends cleanly if the phone's call ends within this grace, else it failed. */
#define S31_JOURNAL_DROP_GRACE_MS 1500U
/* The Gemini tag: the assistant closes its listening link once it has the question and opens a new
 * one ~1.7-2.7 s later to speak the answer (9 Pro rig 12-13). Only a link that stays closed this
 * long means it is done; a reopen keeps the session (and the car's call) going. Its turn is over
 * once it sends +BVRA: 0 (with the answer's link, or the listening one when it heard nothing):
 * then the journal's short grace applies. */
#define S31_ASSIST_DROP_GRACE_MS 8000U
static _Atomic bool s_assist_vr_off; /* +BVRA: 0 came in this assistant session */
/* The car-Play guard (car_play_guard.h): the last call's or session's end, packed. */
static _Atomic uint32_t s_car_play_guard;
static _Atomic bool s_session_music_before; /* the music played as this session began */
static bool music_seen_recently(uint32_t current_ms);
/* `fault assist_media` (test image): once the assistant has the question (its listening link
 * closes after the beep), send AT+BVRA=0 and end the session at once. The 9 Pro then plays its
 * answer as media over A2DP, with no call audio (car 12-15 run C: 2 s after the AT+BVRA=0).
 * Ending the car's call at once lets the car switch to music before the answer starts; the 8 s
 * reopen grace kept the call up past the answer's first seconds and they were lost. */
#define S31_ASSIST_MEDIA_CLOSE_MS 10000U
static _Atomic uint32_t s_assist_media_due_ms;   /* 0, or when the listening link closed */
static _Atomic uint32_t s_assist_media_until_ms; /* 0, or the end of the answer-link watch */
#if CONFIG_LARKBRIDGE_TEST_IMAGE
static atomic_bool s_test_assist_media;
/* Test image: when the answer's first packet and first sound reach the S31 after the hand-off to
 * media, so the answer's delay splits into the phone's part and the bridge's (bench 12-16).
 * 0 = not watching, else the hand-off time | 1. */
#define S31_TEST_ONSET_PEAK 200
#define S31_TEST_ONSET_WATCH_MS 15000U
static _Atomic uint32_t s_test_onset_from_ms;
static atomic_bool s_test_onset_packet_seen;
#endif

static bool assist_media_on(void)
{
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    return atomic_load_explicit(&s_test_assist_media, memory_order_acquire);
#else
    return false;
#endif
}

/* A call or a session ended: the car's automatic Plays after it (car_play_guard.h) go to the
 * phone only if the music played as it began. */
static void car_play_guard_ended(uint32_t current_ms, bool music_before)
{
    atomic_store_explicit(&s_car_play_guard, car_play_guard_pack(current_ms, music_before),
                          memory_order_release);
}

static void car_play_guard_session_ended(uint32_t current_ms)
{
    car_play_guard_ended(current_ms,
                         atomic_load_explicit(&s_session_music_before, memory_order_acquire));
}
static _Atomic uint32_t s_journal_drop_ms; /* 0, or when the phone's audio link closed */
/* The speak-now beep waits until the car's call audio is open: the output shows the car the call
 * active 2.5 s after its dial. With the phone's HFP already up (Lark on) the phone's link opened
 * 1 s after the dial and the beep was lost (car, 12-11). */
#define S31_JOURNAL_BEEP_AFTER_MS 4000U
static _Atomic uint32_t s_journal_start_ms;
static _Atomic uint32_t s_journal_beep_at_ms; /* 0, or when the speak-now beep is due */
/* The phone may close its audio link and reopen it ~20-30 ms later with its call still up (9 Pro in
 * the car 12-12, 2 of 6 journals: once 0.6 s in, once 27 s in). The reopen cancels the drop grace
 * and the session goes on; the speak-now beep is not played a second time. */
static _Atomic bool s_journal_beeped;

static bool phone_slc_up(void)
{
    return atomic_load_explicit(&s_hfp_service_state, memory_order_acquire) ==
           ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED;
}

static void phone_action_tone(bool ok)
{
    s31_audio_router_beep(ok ? S31_ACTION_OK_BEEP_HZ : S31_ACTION_FAIL_BEEP_HZ,
                          ok ? S31_ACTION_OK_BEEP_MS : S31_ACTION_FAIL_BEEP_MS);
}

/* Whether an action also goes out as a battery level (see above). */
static bool phone_action_has_level(unsigned action)
{
    return action < S31_ACTION_LEVELS && !bridge_call_action_session((int)action) &&
           action != BRIDGE_ACTION_JOURNAL_END;
}

static void journal_result(uint8_t code, const char *why);

static void journal_hold_hfp(uint32_t current_ms)
{
    atomic_store_explicit(&s_action_hfp_until_ms,
                          (current_ms + S31_JOURNAL_HFP_HOLD_MS) | 1U,
                          memory_order_release);
}

static void phone_action_send(unsigned action)
{
    char text[24];
    /* esp_hf_client_send_xapl() rejects anything but exactly
     * ESP_BT_HF_AT_SEND_XAPL_LEN (14) characters: "LB-ACTION-0001". */
    (void)snprintf(text, sizeof(text), "LB-ACTION-%04u", action % 10000U);
    uint32_t sent_ms = now_ms();
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    if (bridge_call_action_session((int)action) &&
        atomic_exchange_explicit(&s_test_journal_stall, false, memory_order_acq_rel)) {
        atomic_store_explicit(&s_test_probe_deaf, true, memory_order_release);
        atomic_store_explicit(&s_journal_sco_deadline_ms,
                              (sent_ms + S31_JOURNAL_SCO_WAIT_MS) | 1U, memory_order_release);
        atomic_store_explicit(&s_journal_sco_probe_ms,
                              (sent_ms + S31_JOURNAL_SCO_PROBE_MS) | 1U, memory_order_release);
        atomic_store_explicit(&s_journal_live, true, memory_order_release);
        journal_result(BRIDGE_CALL_RESULT_OK, "simulated eSCO stall");
        ESP_LOGW(TAG, "TEST: PHONEACTION %u simulated frozen eSCO setup (probe in %u ms)", action,
                 (unsigned)S31_JOURNAL_SCO_PROBE_MS);
        return;
    }
#endif
    atomic_store_explicit(&s_action_last, action, memory_order_release);
    atomic_store_explicit(&s_action_await_reply, true, memory_order_release);
    atomic_store_explicit(&s_action_reply_deadline_ms, (sent_ms + CALL_RESPONSE_TIMEOUT_MS) | 1U,
                          memory_order_release);
    esp_err_t result = esp_hf_client_send_xapl(text, 0U);
    bool level = phone_action_has_level(action);
    if (result == ESP_OK && level) {
        result = esp_hf_client_send_iphoneaccev(action, false);
        atomic_store_explicit(&s_action_rest_ms, (sent_ms + S31_ACTION_REST_MS) | 1U,
                              memory_order_release);
    }
    atomic_store_explicit(&s_action_hfp_until_ms,
                          (sent_ms + S31_ACTION_REST_MS + S31_ACTION_HOLD_MS) | 1U,
                          memory_order_release);
    ESP_LOGI(TAG, "PHONEACTION %u: AT+XAPL=%s%s: %s", action, text,
             level ? " + battery level" : " (no battery level)",
             esp_err_to_name(result));
    if (result != ESP_OK) {
        atomic_store_explicit(&s_action_await_reply, false, memory_order_release);
        atomic_store_explicit(&s_action_reply_deadline_ms, 0U, memory_order_release);
        phone_action_tone(false);
    }
}

static bool journal_is_assist(void)
{
    return atomic_load_explicit(&s_journal_action, memory_order_acquire) == BRIDGE_ACTION_ASSIST;
}

static void update_call_route(void);

/* The Gemini tag: start the phone's assistant as a headset's assistant button does (AT+BVRA=1).
 * The phone answers OK (no +BVRA: 1 follows), opens its audio link and sends +BVRA: 0 when the
 * assistant ends. The OK is handled like the XAPL's (s_action_await_reply). */
static void phone_assist_now(void)
{
    uint32_t sent_ms = now_ms();
    atomic_store_explicit(&s_action_last, (uint32_t)BRIDGE_ACTION_ASSIST, memory_order_release);
    atomic_store_explicit(&s_action_await_reply, true, memory_order_release);
    atomic_store_explicit(&s_action_reply_deadline_ms, (sent_ms + CALL_RESPONSE_TIMEOUT_MS) | 1U,
                          memory_order_release);
    esp_err_t result = esp_hf_client_start_voice_recognition();
    atomic_store_explicit(&s_action_hfp_until_ms,
                          (sent_ms + S31_ACTION_REST_MS + S31_ACTION_HOLD_MS) | 1U,
                          memory_order_release);
    ESP_LOGI(TAG, "ASSIST AT+BVRA=1 (the phone's assistant, as a headset button): %s",
             esp_err_to_name(result));
    if (result != ESP_OK) {
        atomic_store_explicit(&s_action_await_reply, false, memory_order_release);
        atomic_store_explicit(&s_action_reply_deadline_ms, 0U, memory_order_release);
    }
}

/* The phone refuses AT+BVRA=1 (ERROR) while its audio link is open, e.g. an earlier answer still
 * playing after its session ended (9 Pro rig 12-13). With no call on the phone, close that link
 * first and start the assistant once it is down (phone_action_tick). */
#define S31_ASSIST_CLEAR_MS 1200U
static _Atomic uint32_t s_assist_after_ms; /* 0, or when the held AT+BVRA=1 is due */

/* After the car hangs up mid-answer, the 9 Pro's Gemini keeps its window up and finishes the
 * answer as media: play status playing with a zero-length track, heard by the car as music
 * (rig 12-13, 3 of 3). One AVRCP pause silences it. Real music has a length, so only that
 * "track" in the few seconds after the hang-up is paused. */
#define S31_ASSIST_HUSH_MS 5000U
static _Atomic uint32_t s_assist_hush_until_ms; /* 0, or the end of the watch after a hang-up */
static _Atomic bool s_assist_hush_due;          /* the worker sends the pause */
static _Atomic bool s_assist_hush_sent;         /* one pause per hang-up */
static uint32_t s_assist_hush_origin = 0xa5510000U;

/* Gemini's window left up that way makes the phone answer the next AT+BVRA=1 with ERROR, yet it
 * opens its audio link ~0.1-0.2 s later and listens again (rig 12-13). So an ERROR fails the
 * session only if no audio link follows within this time. */
#define S31_ASSIST_ERROR_SCO_MS 1500U
static _Atomic uint32_t s_assist_err_ms; /* 0, or when an ERROR'd start fails (or retries) */
/* A window left up by an answer paused mid-way (rig 12-15, A2 then A3.1) answers ERROR, reports
 * voice recognition on and opens no audio link at all. After AT+BVRA=0 the phone takes AT+BVRA=1
 * again and opens its link in 0.1 s. So the first ERROR'd start with no link this long after
 * gets AT+BVRA=0 and one more start; a second ERROR fails as before. */
#define S31_ASSIST_ERROR_RETRY_MS 700U
#define S31_ASSIST_RETRY_GAP_MS 300U
static _Atomic bool s_assist_retried; /* this session's start was sent again */

static void phone_assist_send(void)
{
    esp_bd_addr_t peer;
    if (atomic_load_explicit(&s_hfp_audio_connected, memory_order_acquire) && !s_call_present &&
        !s_call_setup && upstream_snapshot(peer)) {
        atomic_store_explicit(&s_assist_after_ms, (now_ms() + S31_ASSIST_CLEAR_MS) | 1U,
                              memory_order_release);
        ESP_LOGW(TAG, "ASSIST the phone's audio link is still open with no call: closing it, "
                      "AT+BVRA=1 in %u ms: %s",
                 S31_ASSIST_CLEAR_MS, esp_err_to_name(esp_hf_client_disconnect_audio(peer)));
        return;
    }
    atomic_store_explicit(&s_assist_after_ms, 0U, memory_order_release);
    phone_assist_now();
}

/* Sends an action now: the assistant's start goes as AT+BVRA=1, every other one as XAPL. */
static void phone_action_go(unsigned action)
{
    if (action == BRIDGE_ACTION_ASSIST) {
        phone_assist_send();
    } else {
        phone_action_send(action);
    }
}

/* Tells the output how the journal session stands (CALL_RESULT for the start's id). */
static void journal_result(uint8_t code, const char *why)
{
    uint8_t id = (uint8_t)atomic_load_explicit(&s_journal_id, memory_order_acquire);
    portENTER_CRITICAL(&s_call_mux);
    s_call_result.id = id;
    s_call_result.kind = BRIDGE_CALL_CMD_ACTION;
    s_call_result.result = code;
    s_call_result.cme = 0U;
    s_call_result_ready = true;
    portEXIT_CRITICAL(&s_call_mux);
    ESP_LOGI(TAG, "JOURNAL id=%u -> output: %s (%s)", id, bridge_call_result_name(code), why);
}

/* Ends the phone's side without waiting on AT: closes the journal call's audio link from here.
 * While that link is open as plain CVSD SCO the phone answers no AT (7a bench 12-11: the end's
 * XAPL timed out and the ACL died a minute later), so the XAPL alone cannot end the session.
 * The app ends its call when the link drops; the XAPL that was queued then drains. */
static void journal_close_audio(const char *why)
{
    if (journal_is_assist()) {
        call_state_set(3, 0U, "the assistant session ended"); /* never shown to the car afterwards */
    }
    esp_bd_addr_t peer;
    if (!atomic_load_explicit(&s_hfp_audio_connected, memory_order_acquire) || !upstream_snapshot(peer)) {
        return;
    }
    ESP_LOGI(TAG, "JOURNAL closing the phone's audio link (%s): %s", why,
             esp_err_to_name(esp_hf_client_disconnect_audio(peer)));
}

/* The session failed on this side: the output ends the car's call when it gets the result.
 * tell_phone: send the phone the end too, so the app ends its call. */
static void journal_fail(uint8_t code, const char *why, bool tell_phone)
{
    if (!atomic_exchange_explicit(&s_journal, false, memory_order_acq_rel)) {
        return;
    }
    atomic_store_explicit(&s_journal_end_ms, now_ms() | 1U, memory_order_release);
    atomic_store_explicit(&s_journal_sco_probe_ms, 0U, memory_order_release);
    car_play_guard_session_ended(now_ms());
    update_call_route();
    ESP_LOGW(TAG, "JOURNAL failed: %s", why);
    journal_result(code, why);
    phone_action_tone(false);
    if (tell_phone && phone_slc_up() && !journal_is_assist()) {
        phone_action_send(BRIDGE_ACTION_JOURNAL_END);
    }
    if (code != BRIDGE_CALL_RESULT_NO_PHONE) {
        journal_hold_hfp(now_ms());
    }
    journal_close_audio("failed");
}

/* The phone ended the session (Stop in the app): a clean end. The output ends the car's call
 * with no error cue; the phone needs no end, it already ended its call. */
static void journal_phone_ended(const char *why)
{
    if (!atomic_exchange_explicit(&s_journal, false, memory_order_acq_rel)) {
        return;
    }
    uint32_t now = now_ms();
    atomic_store_explicit(&s_journal_end_ms, now | 1U, memory_order_release);
    atomic_store_explicit(&s_journal_sco_probe_ms, 0U, memory_order_release);
    atomic_store_explicit(&s_journal_drop_ms, 0U, memory_order_release);
    car_play_guard_session_ended(now);
    journal_hold_hfp(now);
    update_call_route();
    ESP_LOGI(TAG, "JOURNAL ended on the phone: %s", why);
    journal_result(BRIDGE_CALL_RESULT_ENDED, why);
    journal_close_audio("the phone ended the session");
}

static bool journal_masks_calls(uint32_t current_ms)
{
    if (atomic_load_explicit(&s_journal, memory_order_acquire)) {
        return true;
    }
    uint32_t ended = atomic_load_explicit(&s_journal_end_ms, memory_order_acquire);
    return ended != 0U && current_ms - ended < S31_JOURNAL_MASK_TAIL_MS;
}

/* An action from the 32UE: sent now, or held until the phone's HFP is up. */
static esp_err_t phone_action_request(const bridge_call_command_t *command)
{
    unsigned action = (unsigned)strtoul(command->arg, NULL, 10);
    if (bridge_call_action_session((int)action)) {
        atomic_store_explicit(&s_journal_action, action, memory_order_release);
        atomic_store_explicit(&s_journal_live, false, memory_order_release);
        atomic_store_explicit(&s_journal_sco, false, memory_order_release);
        atomic_store_explicit(&s_journal_id, command->id, memory_order_release);
        atomic_store_explicit(&s_journal_end_ms, 0U, memory_order_release);
        atomic_store_explicit(&s_journal_sco_probe_ms, 0U, memory_order_release);
        atomic_store_explicit(&s_journal_drop_ms, 0U, memory_order_release);
        atomic_store_explicit(&s_journal_beep_at_ms, 0U, memory_order_release);
        /* The Gemini tag gets the journal's speak-now beep too, same rule: once the phone's audio
         * link is up and the car's call audio is open (Brian, car 12-12). */
        atomic_store_explicit(&s_journal_beeped, false, memory_order_release);
        atomic_store_explicit(&s_assist_vr_off, false, memory_order_release);
        atomic_store_explicit(&s_assist_err_ms, 0U, memory_order_release);
        atomic_store_explicit(&s_assist_retried, false, memory_order_release);
        atomic_store_explicit(&s_assist_hush_until_ms, 0U, memory_order_release); /* not this one's answer */
        atomic_store_explicit(&s_assist_media_due_ms, 0U, memory_order_release);
        atomic_store_explicit(&s_assist_media_until_ms, 0U, memory_order_release);
        /* The car pauses the music as it dials the tag (0x46, 0.1 s after the dial): judge by
         * what played just before too. */
        atomic_store_explicit(&s_session_music_before,
                              meta_phone_playing() || music_seen_recently(now_ms()),
                              memory_order_release);
        atomic_store_explicit(&s_journal_start_ms, now_ms(), memory_order_release);
        atomic_store_explicit(&s_journal, true, memory_order_release);
        update_call_route();
        ESP_LOGI(TAG, "JOURNAL start (action %u, id=%u)%s", action, command->id,
                 action == BRIDGE_ACTION_ASSIST ? ": the phone's assistant" : "");
    } else if (action == BRIDGE_ACTION_JOURNAL_END) {
        uint32_t now = now_ms();
        bool was = atomic_exchange_explicit(&s_journal, false, memory_order_acq_rel);
        atomic_store_explicit(&s_journal_end_ms, now | 1U, memory_order_release);
        atomic_store_explicit(&s_journal_sco_probe_ms, 0U, memory_order_release);
        if (was) {
            car_play_guard_session_ended(now);
        }
        update_call_route();
        uint32_t expected = atomic_load_explicit(&s_journal_action, memory_order_acquire) + 1U;
        bool unsent = atomic_compare_exchange_strong(&s_action_pending, &expected, 0U);
        ESP_LOGI(TAG, "JOURNAL end from the car (id=%u)%s%s", command->id,
                 was ? "" : " (no session here)", unsent ? ": the start never reached the phone" : "");
        if (unsent || !phone_slc_up()) {
            return ESP_OK; /* nothing on the phone to end */
        }
        if (journal_is_assist()) { /* (expected holds the pending value now: not the start) */
            /* Closing the assistant's audio link from here ends it (no AT+BVRA=0: the bench
             * 12-07 found S31-side removal first never stalled the link; the phone then
             * answers a voice-off with ERROR, as its assistant has ended). */
            journal_close_audio("the car ended the assistant");
            /* Its answer reads as playing a zero-length track. It may stay so (no change comes:
             * pause now) or pause and resume as media (the watch in PLAY_STATUS_RSP). */
            portENTER_CRITICAL(&s_meta_mux);
            bool answering = s_meta.have_play_status &&
                             s_meta.play_status == ESP_AVRC_PLAYBACK_PLAYING &&
                             (s_meta.flags & BRIDGE_META_FLAG_LENGTH_VALID) != 0U &&
                             s_meta.song_length_ms == 0U;
            portEXIT_CRITICAL(&s_meta_mux);
            atomic_store_explicit(&s_assist_hush_sent, answering, memory_order_release);
            if (answering) {
                atomic_store_explicit(&s_assist_hush_due, true, memory_order_release);
            }
            atomic_store_explicit(&s_assist_hush_until_ms, (now + S31_ASSIST_HUSH_MS) | 1U,
                                  memory_order_release);
            journal_hold_hfp(now);
            return ESP_OK;
        }
        phone_action_send(action);
        journal_hold_hfp(now_ms());
        journal_close_audio("the car ended the session");
        return ESP_OK;
    }
    if (phone_slc_up()) {
        phone_action_go(action);
        return ESP_OK;
    }
    atomic_store_explicit(&s_action_deadline_ms, (now_ms() + S31_ACTION_WAIT_MS) | 1U,
                          memory_order_release);
    atomic_store_explicit(&s_action_pending, action + 1U, memory_order_release);
    ESP_LOGI(TAG, "PHONEACTION %u (id=%u) waits for the phone's hands-free link", action,
             command->id);
    return ESP_OK;
}

/* Presence: keep (or bring up) the phone's HFP for a waiting or just-sent action. */
bool s31_bt_phone_action_wants_hfp(void)
{
    if (atomic_load_explicit(&s_action_pending, memory_order_acquire) != 0U ||
        atomic_load_explicit(&s_journal, memory_order_acquire)) {
        return true;
    }
    uint32_t until = atomic_load_explicit(&s_action_hfp_until_ms, memory_order_acquire);
    return until != 0U && (int32_t)(now_ms() - until) < 0;
}

/* Worker tick: send a waiting action once HFP is up (or give up), then the rest level. */
static void phone_action_tick(uint32_t current_ms)
{
    uint32_t assist_at = atomic_load_explicit(&s_assist_after_ms, memory_order_acquire);
    if (assist_at != 0U && (int32_t)(current_ms - assist_at) >= 0) {
        atomic_store_explicit(&s_assist_after_ms, 0U, memory_order_release);
        if (atomic_load_explicit(&s_journal, memory_order_acquire) && journal_is_assist()) {
            phone_assist_now(); /* once: the phone answers ERROR if its link is still open */
        }
    }
    uint32_t err_at = atomic_load_explicit(&s_assist_err_ms, memory_order_acquire);
    if (err_at != 0U && (int32_t)(current_ms - err_at) >= 0 &&
        atomic_exchange_explicit(&s_assist_err_ms, 0U, memory_order_acq_rel) != 0U) {
        if (atomic_load_explicit(&s_journal, memory_order_acquire) && journal_is_assist() &&
            !atomic_exchange_explicit(&s_assist_retried, true, memory_order_acq_rel)) {
            ESP_LOGI(TAG, "ASSIST no audio link after the ERROR: AT+BVRA=0 (%s), AT+BVRA=1 again in %u ms",
                     esp_err_to_name(esp_hf_client_stop_voice_recognition()), S31_ASSIST_RETRY_GAP_MS);
            atomic_store_explicit(&s_assist_after_ms, (current_ms + S31_ASSIST_RETRY_GAP_MS) | 1U,
                                  memory_order_release);
        } else {
            journal_fail(BRIDGE_CALL_RESULT_ERROR, "the phone answered ERROR", false);
        }
    }
    uint32_t hush_until = atomic_load_explicit(&s_assist_hush_until_ms, memory_order_acquire);
    if (hush_until != 0U && (int32_t)(current_ms - hush_until) >= 0) {
        atomic_store_explicit(&s_assist_hush_until_ms, 0U, memory_order_release);
    }
    if (atomic_exchange_explicit(&s_assist_hush_due, false, memory_order_acq_rel)) {
        ESP_LOGI(TAG, "ASSIST the ended assistant goes on as media: pausing it: %s",
                 esp_err_to_name(s31_bt_send_avrcp(ESP_AVRC_PT_CMD_PAUSE, BRIDGE_KEY_TAP,
                                                   ++s_assist_hush_origin)));
    }
    uint32_t media_until = atomic_load_explicit(&s_assist_media_until_ms, memory_order_acquire);
    if (media_until != 0U && (int32_t)(current_ms - media_until) >= 0) {
        atomic_store_explicit(&s_assist_media_until_ms, 0U, memory_order_release);
    }
    uint32_t media_due = atomic_exchange_explicit(&s_assist_media_due_ms, 0U, memory_order_acq_rel);
    if (media_due != 0U && atomic_load_explicit(&s_journal, memory_order_acquire) &&
        journal_is_assist() && !atomic_load_explicit(&s_assist_vr_off, memory_order_acquire) &&
        !atomic_load_explicit(&s_hfp_audio_connected, memory_order_acquire)) {
        /* The listening link closed and has not reopened: the assistant has the question. */
        esp_err_t vr = esp_hf_client_stop_voice_recognition();
        atomic_store_explicit(&s_assist_vr_off, true, memory_order_release);
        atomic_store_explicit(&s_assist_media_until_ms, (current_ms + S31_ASSIST_MEDIA_CLOSE_MS) | 1U,
                              memory_order_release);
        ESP_LOGI(TAG, "ASSIST answer to media: AT+BVRA=0 %s, session ended %lu ms after the "
                      "listening link closed",
                 esp_err_to_name(vr), (unsigned long)(current_ms - media_due));
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        atomic_store_explicit(&s_test_onset_packet_seen, false, memory_order_relaxed);
        atomic_store_explicit(&s_test_onset_from_ms, current_ms | 1U, memory_order_release);
#endif
        journal_phone_ended("the assistant has the question: its answer goes to media");
    }
    uint32_t beep_at = atomic_load_explicit(&s_journal_beep_at_ms, memory_order_acquire);
    if (beep_at != 0U && (int32_t)(current_ms - beep_at) >= 0) {
        atomic_store_explicit(&s_journal_beep_at_ms, 0U, memory_order_release);
        if (atomic_load_explicit(&s_journal, memory_order_acquire)) {
            atomic_store_explicit(&s_journal_beeped, true, memory_order_release);
            s31_audio_router_beep(S31_JOURNAL_GO_BEEP_HZ, S31_JOURNAL_GO_BEEP_MS);
            ESP_LOGI(TAG, "JOURNAL speak-now beep");
        }
    }
    /* (Not while the last XAPL awaits its answer or its rest level is due: those need HFP.) */
    if (atomic_load_explicit(&s_action_hfp_until_ms, memory_order_acquire) != 0U &&
        !atomic_load_explicit(&s_journal, memory_order_acquire) &&
        !atomic_load_explicit(&s_action_await_reply, memory_order_acquire) &&
        atomic_load_explicit(&s_action_rest_ms, memory_order_acquire) == 0U) {
        bridge_call_state_t call;
        (void)s31_bt_call_state(&call);
        if (s31_presence_hold_yields(call.call, call.callsetup, journal_masks_calls(current_ms))) {
            atomic_store_explicit(&s_action_hfp_until_ms, 0U, memory_order_release);
            ESP_LOGI(TAG, "PHONEACTION HFP hold released: a phone call (call=%u setup=%u)",
                     (unsigned)call.call, (unsigned)call.callsetup);
        }
    }
    uint32_t pending = atomic_load_explicit(&s_action_pending, memory_order_acquire);
    if (pending != 0U) {
        if (phone_slc_up()) {
            atomic_store_explicit(&s_action_pending, 0U, memory_order_release);
            phone_action_go(pending - 1U);
        } else if ((int32_t)(current_ms -
                             atomic_load_explicit(&s_action_deadline_ms, memory_order_acquire)) >= 0) {
            atomic_store_explicit(&s_action_pending, 0U, memory_order_release);
            ESP_LOGW(TAG, "PHONEACTION %u dropped: no phone hands-free link in %u s", pending - 1U,
                     S31_ACTION_WAIT_MS / 1000U);
            if (bridge_call_action_session((int)(pending - 1U))) {
                journal_fail(BRIDGE_CALL_RESULT_NO_PHONE, "no phone hands-free link", false);
            } else {
                phone_action_tone(false);
            }
        }
    }
    uint32_t reply_due = atomic_load_explicit(&s_action_reply_deadline_ms, memory_order_acquire);
    if (reply_due != 0U && (int32_t)(current_ms - reply_due) >= 0 &&
        atomic_exchange_explicit(&s_action_await_reply, false, memory_order_acq_rel)) {
        atomic_store_explicit(&s_action_reply_deadline_ms, 0U, memory_order_release);
        unsigned last = atomic_load_explicit(&s_action_last, memory_order_acquire);
        ESP_LOGW(TAG, "PHONEACTION %u: no AT reply in %u ms; checking phone link", last,
                 (unsigned)CALL_RESPONSE_TIMEOUT_MS);
        atomic_store_explicit(&s_at_unanswered, true, memory_order_release);
    }
    uint32_t sco_probe = atomic_load_explicit(&s_journal_sco_probe_ms, memory_order_acquire);
    if (sco_probe != 0U &&
        atomic_load_explicit(&s_journal, memory_order_acquire) &&
        atomic_load_explicit(&s_journal_live, memory_order_acquire) &&
        !atomic_load_explicit(&s_journal_sco, memory_order_acquire) &&
        (int32_t)(current_ms - sco_probe) >= 0 &&
        atomic_exchange_explicit(&s_journal_sco_probe_ms, 0U, memory_order_acq_rel) != 0U) {
        ESP_LOGW(TAG, "JOURNAL no phone audio link after %u ms; checking phone link",
                 (unsigned)S31_JOURNAL_SCO_PROBE_MS);
        atomic_store_explicit(&s_at_unanswered, true, memory_order_release);
    }
    if (atomic_load_explicit(&s_journal, memory_order_acquire) &&
        atomic_load_explicit(&s_journal_live, memory_order_acquire) &&
        !atomic_load_explicit(&s_journal_sco, memory_order_acquire) &&
        (int32_t)(current_ms - atomic_load_explicit(&s_journal_sco_deadline_ms,
                                                    memory_order_acquire)) >= 0) {
        journal_fail(BRIDGE_CALL_RESULT_TIMEOUT, "the phone opened no audio link", true);
    }
    uint32_t dropped = atomic_load_explicit(&s_journal_drop_ms, memory_order_acquire);
    uint32_t grace = journal_is_assist() && !atomic_load_explicit(&s_assist_vr_off, memory_order_acquire)
                         ? S31_ASSIST_DROP_GRACE_MS
                         : S31_JOURNAL_DROP_GRACE_MS;
    if (dropped != 0U && (int32_t)(current_ms - dropped) >= (int32_t)grace) {
        atomic_store_explicit(&s_journal_drop_ms, 0U, memory_order_release);
        if (atomic_load_explicit(&s_journal, memory_order_acquire)) {
            if (journal_is_assist()) {
                /* The assistant's link stayed closed past its answer gap: it is done. */
                journal_phone_ended("the assistant closed its audio link");
            } else {
                journal_fail(BRIDGE_CALL_RESULT_ERROR, "the phone's audio link dropped", true);
            }
        }
    }
    uint32_t due = atomic_load_explicit(&s_action_rest_ms, memory_order_acquire);
    if (due == 0U || (int32_t)(current_ms - due) < 0) {
        return;
    }
    atomic_store_explicit(&s_action_rest_ms, 0U, memory_order_release);
    esp_err_t result = esp_hf_client_send_iphoneaccev(S31_ACTION_REST_LEVEL, false);
    ESP_LOGI(TAG, "PHONEACTION rest level %u: %s", S31_ACTION_REST_LEVEL, esp_err_to_name(result));
}

esp_err_t s31_bt_call_command(const bridge_call_command_t *command)
{
    if (command == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (command->kind == BRIDGE_CALL_CMD_ACTION) {
        return phone_action_request(command); /* no call: not a pending call command */
    }
    char masked[32] = "";
    if (command->kind == BRIDGE_CALL_CMD_DIAL) {
        bridge_call_mask(command->arg, masked, sizeof(masked));
    }
    if (atomic_load_explicit(&s_hfp_service_state, memory_order_acquire) !=
        ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED) {
        ESP_LOGW(TAG, "PHONECMD id=%u %s %s -> no phone hands-free link", command->id,
                 bridge_call_cmd_name(command->kind), masked);
        atomic_fetch_add(&s_call_failures, 1U);
        return ESP_ERR_INVALID_STATE;
    }
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    bool fictional_ok = !s_dial_only &&
                        !atomic_load_explicit(&s_phone_service, memory_order_acquire);
    if (command->kind == BRIDGE_CALL_CMD_DIAL &&
        !bridge_call_dial_allowed(command->arg, s_dial_allow, fictional_ok)) {
        ESP_LOGW(TAG, "PHONECMD id=%u dial %s -> refused: not on the test dial allowlist",
                 command->id, masked);
        atomic_fetch_add(&s_call_failures, 1U);
        return ESP_ERR_NOT_ALLOWED;
    }
    if (command->kind == BRIDGE_CALL_CMD_REDIAL && !s_redial_allow) {
        ESP_LOGW(TAG, "PHONECMD id=%u redial -> refused: `call allow redial` not set", command->id);
        atomic_fetch_add(&s_call_failures, 1U);
        return ESP_ERR_NOT_ALLOWED;
    }
#endif
    esp_err_t result;
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    bool swallowed = atomic_load_explicit(&s_test_frozen_calls, memory_order_acquire);
#else
    const bool swallowed = false;
#endif
    if (swallowed) {
        result = ESP_OK; /* TEST: as on a frozen link, nothing reaches the phone or answers */
    } else {
        switch (command->kind) {
        case BRIDGE_CALL_CMD_ANSWER:
            result = esp_hf_client_answer_call();
            break;
        case BRIDGE_CALL_CMD_HANGUP:
            result = esp_hf_client_reject_call();
            break;
        case BRIDGE_CALL_CMD_DIAL:
            result = esp_hf_client_dial(command->arg);
            break;
        case BRIDGE_CALL_CMD_REDIAL:
            result = esp_hf_client_dial(NULL);
            break;
        case BRIDGE_CALL_CMD_VOICE_ON:
            result = esp_hf_client_start_voice_recognition();
            break;
        case BRIDGE_CALL_CMD_VOICE_OFF:
            result = esp_hf_client_stop_voice_recognition();
            break;
        case BRIDGE_CALL_CMD_DTMF:
            result = esp_hf_client_send_dtmf(command->arg[0]);
            break;
        default:
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (result == ESP_OK) {
        atomic_fetch_add(&s_call_commands, 1U);
        portENTER_CRITICAL(&s_call_mux);
        if (s_call_pending) {
            call_finish_locked(BRIDGE_CALL_RESULT_TIMEOUT, 0U); /* superseded */
        }
        s_call_pending = true;
        s_call_pending_cmd.id = command->id;
        s_call_pending_cmd.kind = command->kind;
        s_call_pending_ms = now_ms();
        portEXIT_CRITICAL(&s_call_mux);
    } else {
        atomic_fetch_add(&s_call_failures, 1U);
    }
    ESP_LOGI(TAG, "PHONECMD id=%u %s %s -> %s: %s", command->id,
             bridge_call_cmd_name(command->kind), masked,
             swallowed ? "TEST: swallowed (frozen phone link)" : "sent to phone",
             esp_err_to_name(result));
    return result == ESP_OK ? ESP_OK : ESP_FAIL;
}

uint32_t s31_bt_call_state(bridge_call_state_t *state)
{
    portENTER_CRITICAL(&s_call_mux);
    if (state != NULL) {
        *state = s_call_state;
    }
    uint32_t gen = s_call_state_gen;
    portEXIT_CRITICAL(&s_call_mux);
    return gen;
}

uint32_t s31_bt_call_state_for_output(bridge_call_state_t *state)
{
    bridge_call_state_t raw;
    uint32_t gen = s31_bt_call_state(&raw);
    bool masked = journal_masks_calls(now_ms());
    if (masked) {
        bool ringing = raw.callsetup == 1U;
        raw.call = 0U;
        raw.held = 0U;
        raw.voice = 0U; /* the Gemini tag's assistant is the session, not the car's voice UI */
        raw.callsetup = ringing ? 1U : 0U;
        if (!ringing) {
            raw.number[0] = '\0';
        }
        gen = (gen << 1U) | 1U; /* a new generation when the mask starts or ends */
    } else {
        gen <<= 1U;
    }
    if (state != NULL) {
        *state = raw;
    }
    return gen;
}

bool s31_bt_call_take_result(bridge_call_result_t *result)
{
    bool timed_out = false;
    portENTER_CRITICAL(&s_call_mux);
    if (s_call_pending && now_ms() - s_call_pending_ms >= CALL_RESPONSE_TIMEOUT_MS) {
        call_finish_locked(BRIDGE_CALL_RESULT_TIMEOUT, 0U);
        timed_out = true;
    }
    bool ready = s_call_result_ready;
    if (ready && result != NULL) {
        *result = s_call_result;
    }
    s_call_result_ready = false;
    portEXIT_CRITICAL(&s_call_mux);
    if (timed_out) {
        atomic_fetch_add(&s_call_failures, 1U);
        if (atomic_load_explicit(&s_hfp_service_state, memory_order_acquire) ==
            ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED) {
            atomic_store_explicit(&s_at_unanswered, true, memory_order_release);
        }
        ESP_LOGW(TAG, "PHONECMD: no AT response from the phone in %u ms",
                 (unsigned)CALL_RESPONSE_TIMEOUT_MS);
    }
    return ready;
}

void s31_bt_call_counters(uint32_t *commands, uint32_t *failures)
{
    *commands = atomic_load(&s_call_commands);
    *failures = atomic_load(&s_call_failures);
}

#if CONFIG_LARKBRIDGE_TEST_IMAGE
/* call phone <answer|hangup|redial|dial N|voice 0|1|dtmf D>, call allow <number|none> */
bool s31_bt_call_test(const char *target, const char *verb, const char *arg)
{
    static uint8_t next_id = 200U; /* test ids stay apart from the output's */
    if (target == NULL || verb == NULL || verb[0] == '\0') {
        return false;
    }
    if (strcmp(target, "allow") == 0 && strcmp(verb, "redial") == 0) {
        bool on = arg == NULL || strcmp(arg, "0") != 0;
        s_redial_allow = on;
        ESP_LOGW(TAG, "TEST: redial %s", on ? "allowed" : "refused");
        return true;
    }
    if (strcmp(target, "allow") == 0) {
        /* call allow <n> | call allow only <n> | call allow none */
        bool only = strcmp(verb, "only") == 0;
        const char *number = only ? (arg != NULL ? arg : "") : verb;
        portENTER_CRITICAL(&s_call_mux);
        bool clear = strcmp(verb, "none") == 0;
        bool ok = clear || bridge_call_number_valid(number);
        if (clear) {
            s_dial_allow[0] = '\0';
            s_dial_only = false;
        } else if (ok) {
            strncpy(s_dial_allow, number, BRIDGE_CALL_NUMBER_MAX);
            s_dial_allow[BRIDGE_CALL_NUMBER_MAX] = '\0';
            s_dial_only = only;
        }
        portEXIT_CRITICAL(&s_call_mux);
        char masked[32];
        bridge_call_mask(clear ? "" : number, masked, sizeof(masked));
        ESP_LOGW(TAG, "TEST: dial allowlist = %s%s (phone service %d)",
                 s_dial_only ? "only " : "555-01xx unless the phone has service + ",
                 ok ? masked : "(unchanged, bad number)",
                 (int)atomic_load(&s_phone_service));
        return ok;
    }
    if (strcmp(target, "phone") != 0 || verb == NULL) {
        return false;
    }
    if (strcmp(verb, "sco") == 0) {
        /* call phone sco 0|1: this side closes/opens call audio (eSCO teardown experiments) */
        esp_bd_addr_t peer;
        if (!upstream_snapshot(peer)) {
            ESP_LOGW(TAG, "TEST: sco: no phone");
            return false;
        }
        bool open = arg != NULL && strcmp(arg, "1") == 0;
        esp_err_t result = open ? esp_hf_client_connect_audio(peer) : esp_hf_client_disconnect_audio(peer);
        ESP_LOGW(TAG, "TEST: sco %s -> %s", open ? "open" : "close", esp_err_to_name(result));
        return result == ESP_OK;
    }
    bridge_call_command_t command = {.id = next_id++};
    const char *a = arg != NULL ? arg : "";
    if (strcmp(verb, "answer") == 0) {
        command.kind = BRIDGE_CALL_CMD_ANSWER;
    } else if (strcmp(verb, "hangup") == 0) {
        command.kind = BRIDGE_CALL_CMD_HANGUP;
    } else if (strcmp(verb, "redial") == 0) {
        command.kind = BRIDGE_CALL_CMD_REDIAL;
    } else if (strcmp(verb, "dial") == 0) {
        command.kind = BRIDGE_CALL_CMD_DIAL;
    } else if (strcmp(verb, "voice") == 0) {
        command.kind = strcmp(a, "0") == 0 ? BRIDGE_CALL_CMD_VOICE_OFF : BRIDGE_CALL_CMD_VOICE_ON;
        a = "";
    } else if (strcmp(verb, "dtmf") == 0) {
        command.kind = BRIDGE_CALL_CMD_DTMF;
    } else {
        return false;
    }
    if (command.kind == BRIDGE_CALL_CMD_DIAL || command.kind == BRIDGE_CALL_CMD_DTMF) {
        strncpy(command.arg, a, BRIDGE_CALL_NUMBER_MAX);
    }
    uint8_t payload[BRIDGE_CALL_COMMAND_PAYLOAD_SIZE];
    if (bridge_call_command_encode(&command, payload, sizeof(payload)) == 0U) {
        ESP_LOGW(TAG, "TEST: call phone %s: invalid argument", verb);
        return false;
    }
    return s31_bt_call_command(&command) == ESP_OK;
}
#endif

/* The phone's audio link reaches the car only on the call route. The assistant has no call
 * on the phone (voice recognition only), so its session takes the call route itself: the
 * car hears the answer while the assistant's link is open, and silence (not music) in the
 * gap between listening and answering (rig 12-13: before this the answer never reached the
 * car's call audio). */
static void update_call_route(void)
{
    /* Called from the Bluetooth task, the worker and the link task (session start/end). */
    static portMUX_TYPE route_mux = portMUX_INITIALIZER_UNLOCKED;
    taskENTER_CRITICAL(&route_mux);
    bool active = s_call_present || s_call_setup ||
                  (atomic_load_explicit(&s_journal, memory_order_acquire) && journal_is_assist());
    if (active != s_call_route_active) {
        s_call_route_active = active;
        s31_gateway_apply_session_event(active ? BRIDGE_SESSION_EVENT_CALL_STARTED
                                               : BRIDGE_SESSION_EVENT_CALL_ENDED);
    }
    taskEXIT_CRITICAL(&route_mux);
}

static void hfp_incoming_data_callback(const uint8_t *data, uint32_t length)
{
    atomic_fetch_add_explicit(&s_sco_in_n, 1U, memory_order_relaxed);
    atomic_store_explicit(&s_sco_in_len, length, memory_order_relaxed);
    s31_audio_router_write_hfp_downlink(data, length);
    /* Incoming SCO packets are the exact link cadence and continue even when
     * the LARK is absent. Always request a matching uplink packet; the router
     * supplies processed AEC audio or deterministic digital silence. */
    if (atomic_load_explicit(&s_hfp_audio_connected, memory_order_acquire)) {
        esp_hf_client_outgoing_data_ready();
    }
}

static uint32_t hfp_outgoing_data_callback(uint8_t *data, uint32_t length)
{
    atomic_fetch_add_explicit(&s_sco_out_n, 1U, memory_order_relaxed);
    atomic_store_explicit(&s_sco_out_len, length, memory_order_relaxed);
    if (length == 0U && !atomic_exchange_explicit(&s_sco_fix_asked, true, memory_order_acq_rel)) {
        /* A plain SCO link: the stack does not know the uplink packet size. Use
         * the size of the phone's packets (HV3 CVSD: 60 bytes of PCM). */
        uint32_t in_len = atomic_load_explicit(&s_sco_in_len, memory_order_relaxed);
        s31_hfp_sco_fix_cvsd(in_len != 0U ? in_len : 60U);
        return 0U;
    }
    return s31_audio_router_fill_hfp_uplink(data, length);
}

static void hfp_callback(esp_hf_client_cb_event_t event, esp_hf_client_cb_param_t *parameter)
{
    switch (event) {
    case ESP_HF_CLIENT_CONNECTION_STATE_EVT:
        atomic_store_explicit(&s_hfp_service_state, parameter->conn_stat.state,
                              memory_order_release);
        if (parameter->conn_stat.state == ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED ||
            parameter->conn_stat.state == ESP_HF_CLIENT_CONNECTION_STATE_DISCONNECTED) {
            atomic_fetch_add_explicit(&s_hfp_connection_completions, 1U, memory_order_release);
        }
        ESP_LOGI(TAG, "HFP service state=%d", parameter->conn_stat.state);
        if ((parameter->conn_stat.state == ESP_HF_CLIENT_CONNECTION_STATE_CONNECTED ||
             parameter->conn_stat.state == ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED) &&
            !accept_or_bind_upstream(parameter->conn_stat.remote_bda)) {
            ESP_LOGE(TAG, "rejecting HFP from a non-Pixel peer");
            (void)esp_hf_client_disconnect(parameter->conn_stat.remote_bda);
            break;
        }
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        if (parameter->conn_stat.state == ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED &&
            atomic_load_explicit(&s_test_hfp_hold, memory_order_acquire)) {
            unsigned refused = atomic_fetch_add(&s_test_hfp_refused, 1U) + 1U;
            ESP_LOGW(TAG, "TEST: HFP held down; dropping phone-initiated SLC (#%u)", refused);
            (void)esp_hf_client_disconnect(parameter->conn_stat.remote_bda);
        }
#endif
        if (parameter->conn_stat.state == ESP_HF_CLIENT_CONNECTION_STATE_DISCONNECTED) {
            atomic_store(&s_hfp_audio_connected, false);
            atomic_store_explicit(&s_action_await_reply, false, memory_order_release);
            atomic_store_explicit(&s_action_reply_deadline_ms, 0U, memory_order_release);
            atomic_store_explicit(&s_journal_sco_probe_ms, 0U, memory_order_release);
            s31_gateway_apply_session_event(BRIDGE_SESSION_EVENT_HFP_DOWN);
            s_call_present = false;
            s_call_setup = false;
            update_call_route();
            call_state_phone_link(false);
            if (atomic_load_explicit(&s_journal, memory_order_acquire) &&
                atomic_load_explicit(&s_journal_live, memory_order_acquire)) {
                journal_fail(BRIDGE_CALL_RESULT_NO_PHONE, "the phone's hands-free link dropped",
                             false);
            }
        } else if (parameter->conn_stat.state == ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED) {
            call_state_phone_link(true);
        }
        break;
    case ESP_HF_CLIENT_AUDIO_STATE_EVT:
        if (parameter->audio_stat.state == ESP_HF_CLIENT_AUDIO_STATE_CONNECTED ||
            parameter->audio_stat.state == ESP_HF_CLIENT_AUDIO_STATE_CONNECTED_MSBC) {
            if (!upstream_allowed(parameter->audio_stat.remote_bda)) {
                ESP_LOGE(TAG, "rejecting HFP audio from a non-Pixel peer");
                (void)esp_hf_client_disconnect_audio(parameter->audio_stat.remote_bda);
                break;
            }
            uint32_t rate = parameter->audio_stat.state == ESP_HF_CLIENT_AUDIO_STATE_CONNECTED_MSBC
                                ? 16000U
                                : 8000U;
            s31_audio_router_set_hfp_rate(rate);
            atomic_store_explicit(&s_sco_fix_asked, false, memory_order_release);
            esp_err_t result = esp_hf_client_register_data_callback(
                hfp_incoming_data_callback, hfp_outgoing_data_callback);
            if (result != ESP_OK) {
                ESP_LOGE(TAG, "HFP PCM callback registration failed: %s", esp_err_to_name(result));
                s31_gateway_set_fault(BRIDGE_FAULT_BLUETOOTH);
                break;
            }
            atomic_store(&s_hfp_audio_connected, true);
            s31_gateway_apply_session_event(BRIDGE_SESSION_EVENT_HFP_UP);
            esp_hf_client_outgoing_data_ready();
            ESP_LOGI(TAG, "HFP audio connected at %lu Hz", (unsigned long)rate);
            if (atomic_load_explicit(&s_journal, memory_order_acquire)) {
                /* The link first: the worker fails a live session whose link is not up by its
                 * deadline (rig 12-13: live set first lost that race once). */
                atomic_store_explicit(&s_journal_sco, true, memory_order_release);
                atomic_store_explicit(&s_journal_sco_probe_ms, 0U, memory_order_release);
                if (atomic_exchange_explicit(&s_assist_err_ms, 0U, memory_order_acq_rel) != 0U) {
                    atomic_store_explicit(&s_journal_sco_deadline_ms,
                                          (now_ms() + S31_JOURNAL_SCO_WAIT_MS) | 1U,
                                          memory_order_release);
                    atomic_store_explicit(&s_journal_live, true, memory_order_release);
                    ESP_LOGI(TAG, "ASSIST the phone opened its audio link after the ERROR: its "
                                  "assistant is listening");
                    journal_result(BRIDGE_CALL_RESULT_OK, "the phone's assistant opened its audio link");
                }
                uint32_t dropped = atomic_exchange_explicit(&s_journal_drop_ms, 0U, memory_order_acq_rel);
                if (dropped != 0U) {
                    ESP_LOGI(TAG, "JOURNAL the phone's audio link is back after %lu ms: session goes on",
                             (unsigned long)(now_ms() - dropped));
                }
                if (atomic_load_explicit(&s_journal_beeped, memory_order_acquire)) {
                    break;
                }
                uint32_t now = now_ms();
                uint32_t due = atomic_load_explicit(&s_journal_start_ms, memory_order_acquire) +
                               S31_JOURNAL_BEEP_AFTER_MS;
                if ((int32_t)(due - now) < 0) {
                    due = now;
                }
                atomic_store_explicit(&s_journal_beep_at_ms, due | 1U, memory_order_release);
                ESP_LOGI(TAG, "JOURNAL the phone's audio link is up: speak-now beep in %ld ms",
                         (long)(int32_t)(due - now));
            } else {
                /* A hang-up in the assistant's listen-to-answer gap finds no link to close;
                 * its answer then opens one after the session (rig 12-13). Close it. */
                uint32_t hush = atomic_load_explicit(&s_assist_hush_until_ms, memory_order_acquire);
                /* With the answer sent to media, a link it still opens is closed the same way:
                 * the 9 Pro then goes on as media (car 12-15 run B). */
                uint32_t media = atomic_load_explicit(&s_assist_media_until_ms, memory_order_acquire);
                bool watch = (hush != 0U && (int32_t)(now_ms() - hush) < 0) ||
                             (media != 0U && (int32_t)(now_ms() - media) < 0);
                esp_bd_addr_t peer;
                if (watch && !s_call_present && !s_call_setup && upstream_snapshot(peer)) {
                    ESP_LOGI(TAG, "ASSIST the ended assistant opened its answer's audio link: closing it: %s",
                             esp_err_to_name(esp_hf_client_disconnect_audio(peer)));
                }
            }
        } else if (parameter->audio_stat.state == ESP_HF_CLIENT_AUDIO_STATE_DISCONNECTED) {
            atomic_store(&s_hfp_audio_connected, false);
            atomic_store_explicit(&s_call_end_ms, 0U, memory_order_release);
            s31_gateway_apply_session_event(BRIDGE_SESSION_EVENT_HFP_DOWN);
            ESP_LOGI(TAG, "HFP audio disconnected");
            if (atomic_load_explicit(&s_journal, memory_order_acquire) &&
                atomic_load_explicit(&s_journal_sco, memory_order_acquire)) {
                atomic_store_explicit(&s_journal_drop_ms, now_ms() | 1U, memory_order_release);
                if (journal_is_assist()) {
                    bool over = atomic_load_explicit(&s_assist_vr_off, memory_order_acquire);
                    ESP_LOGI(TAG, "JOURNAL the assistant's audio link closed: it is done unless it "
                                  "reopens within %u ms%s",
                             over ? S31_JOURNAL_DROP_GRACE_MS : S31_ASSIST_DROP_GRACE_MS,
                             over ? " (its turn is over)" : " (to answer)");
                    if (!over && assist_media_on() &&
                        atomic_load_explicit(&s_journal_beeped, memory_order_acquire)) {
                        atomic_store_explicit(&s_assist_media_due_ms, now_ms() | 1U,
                                              memory_order_release); /* the worker */
                    }
                } else {
                    ESP_LOGI(TAG, "JOURNAL the phone's audio link closed: ended on the phone if its call "
                                  "ends within %u ms", S31_JOURNAL_DROP_GRACE_MS);
                }
            }
        }
        break;
    case ESP_HF_CLIENT_CIND_CALL_EVT: {
        bool was_present = s_call_present;
        bool was_on = s_call_present || s_call_setup;
        s_call_present = parameter->call.status == ESP_HF_CALL_STATUS_CALL_IN_PROGRESS;
        if (!was_on && s_call_present) {
            atomic_store_explicit(&s_call_began_ms, now_ms() | 1U, memory_order_release);
        }
        if (was_present && !s_call_present &&
            atomic_load_explicit(&s_hfp_audio_connected, memory_order_acquire)) {
            atomic_store_explicit(&s_call_end_ms, now_ms() | 1U, memory_order_release);
        } else if (s_call_present) {
            atomic_store_explicit(&s_call_end_ms, 0U, memory_order_release);
        }
        if (was_present && !s_call_present && atomic_load_explicit(&s_journal, memory_order_acquire) &&
            atomic_load_explicit(&s_journal_sco, memory_order_acquire)) {
            journal_phone_ended("the phone ended its journal call");
        }
        update_call_route();
        call_state_set(0, s_call_present ? 1U : 0U, "call");
        break;
    }
    case ESP_HF_CLIENT_CIND_CALL_SETUP_EVT: {
        bool was_on = s_call_present || s_call_setup;
        s_call_setup = parameter->call_setup.status != ESP_HF_CALL_SETUP_STATUS_IDLE;
        if (!was_on && s_call_setup) {
            atomic_store_explicit(&s_call_began_ms, now_ms() | 1U, memory_order_release);
        }
        update_call_route();
        call_state_set(1, parameter->call_setup.status <= 3 ? (uint8_t)parameter->call_setup.status
                                                             : 0U,
                       "callsetup");
        break;
    }
    case ESP_HF_CLIENT_CIND_SERVICE_AVAILABILITY_EVT:
        atomic_store_explicit(&s_phone_service,
                              parameter->service_availability.status ==
                                  ESP_HF_NETWORK_STATE_AVAILABLE,
                              memory_order_release);
        ESP_LOGI(TAG, "CALLSTATE phone network service %d",
                 (int)parameter->service_availability.status);
        break;
    case ESP_HF_CLIENT_CIND_CALL_HELD_EVT:
        call_state_set(2, parameter->call_held.status <= 2 ? (uint8_t)parameter->call_held.status
                                                           : 0U,
                       "callheld");
        break;
    case ESP_HF_CLIENT_CLIP_EVT:
        call_state_number(parameter->clip.number);
        break;
    case ESP_HF_CLIENT_BVRA_EVT:
        call_state_set(3, parameter->bvra.value == ESP_HF_VR_STATE_ENABLED ? 1U : 0U,
                       "voice recognition");
        if (parameter->bvra.value == ESP_HF_VR_STATE_ENABLED) {
            atomic_store_explicit(&s_assist_vr_off, false, memory_order_release); /* a new turn */
        } else if (atomic_load_explicit(&s_journal, memory_order_acquire) && journal_is_assist()) {
            /* Its turn is over (rig 12-13: with the answer's link, or the listening link when it
             * heard nothing); the session ends once its link is closed past the short grace. */
            atomic_store_explicit(&s_assist_vr_off, true, memory_order_release);
            ESP_LOGI(TAG, "JOURNAL the assistant's turn is over (+BVRA: 0): the session ends %u ms "
                          "after its audio link closes", S31_JOURNAL_DROP_GRACE_MS);
        }
        break;
    case ESP_HF_CLIENT_RING_IND_EVT:
        ESP_LOGI(TAG, "CALLSTATE ring");
        break;
    case ESP_HF_CLIENT_AT_RESPONSE_EVT:
        atomic_fetch_add_explicit(&s_at_responses, 1U, memory_order_release);
        if (atomic_exchange_explicit(&s_action_await_reply, false, memory_order_acq_rel)) {
            atomic_store_explicit(&s_action_reply_deadline_ms, 0U, memory_order_release);
            bool ok = parameter->at_response.code == ESP_HF_AT_RESPONSE_CODE_OK;
            unsigned last = atomic_load_explicit(&s_action_last, memory_order_acquire);
            ESP_LOGI(TAG, "PHONEACTION phone answered %s", ok ? "OK" : "ERROR");
            if (bridge_call_action_session((int)last)) {
                if (!ok && last == BRIDGE_ACTION_ASSIST &&
                    atomic_load_explicit(&s_journal, memory_order_acquire) && journal_is_assist()) {
                    bool retried = atomic_load_explicit(&s_assist_retried, memory_order_acquire);
                    unsigned wait = retried ? S31_ASSIST_ERROR_SCO_MS : S31_ASSIST_ERROR_RETRY_MS;
                    atomic_store_explicit(&s_assist_err_ms, (now_ms() + wait) | 1U, memory_order_release);
                    ESP_LOGI(TAG, "ASSIST the phone answered ERROR (its assistant may still be up): "
                                  "%s unless its audio link opens within %u ms",
                             retried ? "the session fails" : "AT+BVRA=0 and one more start", wait);
                } else if (!ok) {
                    journal_fail(BRIDGE_CALL_RESULT_ERROR, "the phone answered ERROR", false);
                } else if (atomic_load_explicit(&s_journal, memory_order_acquire)) {
                    uint32_t now = now_ms();
                    atomic_store_explicit(&s_journal_sco_deadline_ms,
                                          (now + S31_JOURNAL_SCO_WAIT_MS) | 1U,
                                          memory_order_release);
                    atomic_store_explicit(&s_journal_sco_probe_ms,
                                          (now + S31_JOURNAL_SCO_PROBE_MS) | 1U,
                                          memory_order_release);
                    atomic_store_explicit(&s_journal_live, true, memory_order_release);
                    journal_result(BRIDGE_CALL_RESULT_OK, "the phone has the start");
                }
            } else if (last != BRIDGE_ACTION_JOURNAL_END) {
                phone_action_tone(ok); /* the journal's end is silent: the car's call just ended */
            }
            break;
        }
        call_at_response(parameter->at_response.code, parameter->at_response.cme);
        break;
    case ESP_HF_CLIENT_PROF_STATE_EVT:
        atomic_store_explicit(&s_hfp_profile_ready,
                              parameter->prof_stat.state == ESP_HF_INIT_SUCCESS,
                              memory_order_release);
        ESP_LOGI(TAG, "HFP profile state=%d", parameter->prof_stat.state);
        break;
    default:
        break;
    }
}

static void a2dp_data_callback(const uint8_t *data, uint32_t length)
{
    atomic_fetch_add_explicit(&s_a2dp_rx_packets, 1U, memory_order_relaxed);
    atomic_fetch_add_explicit(&s_a2dp_rx_bytes, length, memory_order_relaxed);
    if (atomic_load_explicit(&s_a2dp_format_supported, memory_order_acquire)) {
        s31_audio_router_write_a2dp(data, length);
    }
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    uint32_t onset_from = atomic_load_explicit(&s_test_onset_from_ms, memory_order_acquire);
    if (onset_from != 0U) {
        uint32_t onset_age = now_ms() - onset_from;
        if (!atomic_exchange_explicit(&s_test_onset_packet_seen, true, memory_order_relaxed)) {
            ESP_LOGI(TAG, "TEST onset: the answer's first A2DP packet %lu ms after the hand-off",
                     (unsigned long)onset_age);
        }
        int peak = 0;
        for (uint32_t i = 0U; i + 1U < length; i += 2U) {
            int sample = (int16_t)((uint16_t)data[i] | ((uint16_t)data[i + 1U] << 8));
            int magnitude = sample < 0 ? -sample : sample;
            peak = magnitude > peak ? magnitude : peak;
        }
        if (peak >= S31_TEST_ONSET_PEAK || onset_age > S31_TEST_ONSET_WATCH_MS) {
            atomic_store_explicit(&s_test_onset_from_ms, 0U, memory_order_release);
            ESP_LOGI(TAG, "TEST onset: the answer's first sound (peak %d) %lu ms after the hand-off",
                     peak, (unsigned long)onset_age);
        }
    }
#endif
}

static void a2dp_callback(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *parameter)
{
    switch (event) {
    case ESP_A2D_CONNECTION_STATE_EVT: {
        int previous = atomic_exchange_explicit(&s_a2dp_connection_state,
                                                parameter->conn_stat.state, memory_order_acq_rel);
        if (parameter->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTING) {
            atomic_store_explicit(&s_a2dp_open_cfg, false, memory_order_relaxed);
        } else if (parameter->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
            atomic_store_explicit(&s_a2dp_open_fails, 0U, memory_order_release);
        } else if (parameter->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED &&
                   previous == ESP_A2D_CONNECTION_STATE_CONNECTING &&
                   atomic_exchange_explicit(&s_a2dp_open_cfg, false, memory_order_relaxed)) {
            unsigned int fails =
                atomic_fetch_add_explicit(&s_a2dp_open_fails, 1U, memory_order_acq_rel) + 1U;
            ESP_LOGW(TAG, "A2DP open failed after the media config (%u in a row)", fails);
        }
        if (parameter->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED ||
            parameter->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
            atomic_fetch_add_explicit(&s_a2dp_connection_completions, 1U, memory_order_release);
        }
        ESP_LOGI(TAG, "A2DP connection state=%d", parameter->conn_stat.state);
        if (parameter->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED &&
            !accept_or_bind_upstream(parameter->conn_stat.remote_bda)) {
            ESP_LOGE(TAG, "rejecting A2DP from a non-Pixel peer");
            (void)esp_a2d_sink_disconnect(parameter->conn_stat.remote_bda);
            atomic_store(&s_a2dp_format_supported, false);
            s31_gateway_apply_session_event(BRIDGE_SESSION_EVENT_A2DP_DOWN);
            break;
        }
        if (parameter->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
            atomic_store(&s_a2dp_format_supported, false);
            s31_gateway_apply_session_event(BRIDGE_SESSION_EVENT_A2DP_DOWN);
        }
        break;
    }
    case ESP_A2D_AUDIO_CFG_EVT: {
        const esp_a2d_mcc_t *codec = &parameter->audio_cfg.mcc;
        bool peer_allowed = upstream_allowed(parameter->audio_cfg.remote_bda);
        uint32_t rate = codec->cie.sbc_info.samp_freq == ESP_A2D_SBC_CIE_SF_44K
                            ? 44100U
                            : 48000U;
        bool supported = peer_allowed && codec->type == ESP_A2D_MCT_SBC &&
                         (codec->cie.sbc_info.samp_freq == ESP_A2D_SBC_CIE_SF_44K ||
                          codec->cie.sbc_info.samp_freq == ESP_A2D_SBC_CIE_SF_48K) &&
                         (codec->cie.sbc_info.ch_mode == ESP_A2D_SBC_CIE_CH_MODE_STEREO ||
                          codec->cie.sbc_info.ch_mode == ESP_A2D_SBC_CIE_CH_MODE_JOINT_STEREO);
        atomic_store(&s_a2dp_format_supported, supported);
        if (!supported) {
            ESP_LOGE(TAG, "A2DP peer/format unsupported; requiring Pixel SBC stereo at 44.1/48 kHz");
            s31_gateway_apply_session_event(BRIDGE_SESSION_EVENT_A2DP_DOWN);
            s31_gateway_set_fault(BRIDGE_FAULT_BLUETOOTH);
            (void)esp_a2d_sink_disconnect(parameter->audio_cfg.remote_bda);
        } else {
            s31_audio_router_set_a2dp_rate(rate);
            atomic_store_explicit(&s_a2dp_open_cfg, true, memory_order_relaxed);
            ESP_LOGI(TAG, "A2DP media configured at %lu Hz stereo SBC",
                     (unsigned long)rate);
        }
        break;
    }
    case ESP_A2D_AUDIO_STATE_EVT:
        if (parameter->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED &&
            atomic_load_explicit(&s_a2dp_format_supported, memory_order_acquire) &&
            upstream_allowed(parameter->audio_stat.remote_bda)) {
            s31_gateway_apply_session_event(BRIDGE_SESSION_EVENT_A2DP_UP);
        } else {
            s31_gateway_apply_session_event(BRIDGE_SESSION_EVENT_A2DP_DOWN);
        }
        break;
    case ESP_A2D_PROF_STATE_EVT:
        atomic_store_explicit(&s_a2dp_profile_ready,
                              parameter->a2d_prof_stat.init_state == ESP_A2D_INIT_SUCCESS,
                              memory_order_release);
        ESP_LOGI(TAG, "A2DP profile state=%d", parameter->a2d_prof_stat.init_state);
        break;
    default:
        break;
    }
}

static uint8_t meta_next_label(void)
{
    uint8_t label = s_meta_label;
    s_meta_label = (uint8_t)((s_meta_label + 1U) & 0x0fU);
    return label;
}

static void meta_request_track_info(void)
{
    esp_err_t md = esp_avrc_ct_send_metadata_cmd(meta_next_label(), S31_META_ATTR_MASK);
    esp_err_t ps = esp_avrc_ct_send_get_play_status_cmd(meta_next_label());
    if (md != ESP_OK || ps != ESP_OK) {
        ESP_LOGW(TAG, "metadata request: element=%s play_status=%s", esp_err_to_name(md),
                 esp_err_to_name(ps));
    }
}

static void meta_register(uint8_t event_id)
{
    uint32_t parameter = event_id == ESP_AVRC_RN_PLAY_POS_CHANGED ? S31_META_POS_INTERVAL_S : 0U;
    esp_err_t result =
        esp_avrc_ct_send_register_notification_cmd(meta_next_label(), event_id, parameter);
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "AVRCP register notification 0x%02x failed: %s", event_id,
                 esp_err_to_name(result));
    }
}

static uint8_t meta_attr_id_from_mask(uint8_t mask)
{
    for (uint8_t id = 1U; id <= BRIDGE_META_ATTR_COUNT; ++id) {
        if (mask == (uint8_t)(1U << (id - 1U))) {
            return id;
        }
    }
    return 0U;
}

static void meta_handle_ct_event(esp_avrc_ct_cb_event_t event, esp_avrc_ct_cb_param_t *parameter)
{
    if (!atomic_load_explicit(&s_meta_active, memory_order_acquire)) {
        return;
    }
    switch (event) {
    case ESP_AVRC_CT_GET_RN_CAPABILITIES_RSP_EVT: {
        esp_avrc_rn_evt_cap_mask_t caps = parameter->get_rn_caps_rsp.evt_set;
        ESP_LOGI(TAG, "phone AVRCP TG notification caps 0x%04x", (unsigned int)caps.bits);
        static const uint8_t wanted[] = {ESP_AVRC_RN_TRACK_CHANGE, ESP_AVRC_RN_PLAY_STATUS_CHANGE,
                                         ESP_AVRC_RN_PLAY_POS_CHANGED};
        for (size_t i = 0U; i < sizeof(wanted); ++i) {
            if (esp_avrc_rn_evt_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_TEST, &caps, wanted[i])) {
                meta_register(wanted[i]);
            }
        }
        break;
    }
    case ESP_AVRC_CT_CHANGE_NOTIFY_EVT: {
        uint8_t event_id = parameter->change_ntf.event_id;
        /* One-shot: re-register before anything else so no change is missed. */
        meta_register(event_id);
        if (event_id == ESP_AVRC_RN_TRACK_CHANGE) {
            portENTER_CRITICAL(&s_meta_mux);
            s31_meta_cache_track_changed(&s_meta);
            uint8_t generation = s_meta.generation;
            portEXIT_CRITICAL(&s_meta_mux);
            ESP_LOGI(TAG, "phone track changed (generation %u); requesting metadata", generation);
            meta_request_track_info();
        } else if (event_id == ESP_AVRC_RN_PLAY_STATUS_CHANGE) {
            uint8_t status = (uint8_t)parameter->change_ntf.event_parameter.playback;
            portENTER_CRITICAL(&s_meta_mux);
            bool length_valid = (s_meta.flags & BRIDGE_META_FLAG_LENGTH_VALID) != 0U;
            bool position_valid = (s_meta.flags & BRIDGE_META_FLAG_POSITION_VALID) != 0U;
            s31_meta_cache_set_play_status(&s_meta, status, length_valid, s_meta.song_length_ms,
                                           position_valid, s_meta.song_position_ms);
            portEXIT_CRITICAL(&s_meta_mux);
            ESP_LOGI(TAG, "phone play status=%u", status);
            (void)esp_avrc_ct_send_get_play_status_cmd(meta_next_label());
        } else if (event_id == ESP_AVRC_RN_PLAY_POS_CHANGED) {
            uint32_t position = parameter->change_ntf.event_parameter.play_pos;
            portENTER_CRITICAL(&s_meta_mux);
            s31_meta_cache_set_position(&s_meta, position);
            portEXIT_CRITICAL(&s_meta_mux);
        }
        break;
    }
    case ESP_AVRC_CT_METADATA_RSP_EVT: {
        uint8_t attr_id = meta_attr_id_from_mask(parameter->meta_rsp.attr_id);
        int length = parameter->meta_rsp.attr_length;
        if (attr_id == 0U || length < 0) {
            break;
        }
        portENTER_CRITICAL(&s_meta_mux);
        (void)s31_meta_cache_set_text(&s_meta, attr_id, parameter->meta_rsp.attr_text,
                                      (size_t)length);
        portEXIT_CRITICAL(&s_meta_mux);
        ESP_LOGI(TAG, "phone metadata attr=%u '%.*s'", attr_id, length > 48 ? 48 : length,
                 (const char *)parameter->meta_rsp.attr_text);
        break;
    }
    case ESP_AVRC_CT_PLAY_STATUS_RSP_EVT: {
        uint32_t length = parameter->play_status_rsp.song_length;
        uint32_t position = parameter->play_status_rsp.song_position;
        uint8_t status = (uint8_t)parameter->play_status_rsp.play_status;
        portENTER_CRITICAL(&s_meta_mux);
        s31_meta_cache_set_play_status(&s_meta, status, length != UINT32_MAX, length,
                                       position != UINT32_MAX, position);
        portEXIT_CRITICAL(&s_meta_mux);
        ESP_LOGI(TAG, "phone play status=%u len=%lu pos=%lu", status, (unsigned long)length,
                 (unsigned long)position);
        uint32_t hush_until = atomic_load_explicit(&s_assist_hush_until_ms, memory_order_acquire);
        if (status == ESP_AVRC_PLAYBACK_PLAYING && length == 0U && hush_until != 0U &&
            (int32_t)(now_ms() - hush_until) < 0 &&
            !atomic_exchange_explicit(&s_assist_hush_sent, true, memory_order_acq_rel)) {
            atomic_store_explicit(&s_assist_hush_due, true, memory_order_release); /* worker */
        }
        break;
    }
    default:
        break;
    }
}

size_t s31_bt_meta_next_record(uint8_t *output, size_t capacity)
{
    portENTER_CRITICAL(&s_meta_mux);
    size_t length = s31_meta_cache_next_record(&s_meta, output, capacity);
    portEXIT_CRITICAL(&s_meta_mux);
    return length;
}

void s31_bt_meta_resync(void)
{
    portENTER_CRITICAL(&s_meta_mux);
    s31_meta_cache_mark_all_dirty(&s_meta);
    portEXIT_CRITICAL(&s_meta_mux);
}

static void avrcp_callback(esp_avrc_ct_cb_event_t event, esp_avrc_ct_cb_param_t *parameter)
{
    if (event != ESP_AVRC_CT_CONNECTION_STATE_EVT) {
        meta_handle_ct_event(event, parameter);
    }
    if (event == ESP_AVRC_CT_CONNECTION_STATE_EVT) {
        bool accepted = parameter->conn_stat.connected
                            ? accept_or_bind_upstream(parameter->conn_stat.remote_bda)
                            : upstream_allowed(parameter->conn_stat.remote_bda);
        bool connected = parameter->conn_stat.connected && accepted;
        atomic_store(&s_avrcp_connected, connected);
        if (!connected) {
            atomic_store_explicit(&s_tap_reset_requested, true, memory_order_release);
            atomic_store_explicit(&s_tap_release_pending, false, memory_order_release);
        }
        s31_gateway_set_avrcp_connected(connected);
        ESP_LOGI(TAG, "AVRCP controller connected=%d accepted=%d",
                 parameter->conn_stat.connected, accepted);
        bool was_active = atomic_exchange_explicit(&s_meta_active, connected, memory_order_acq_rel);
        if (connected) {
            /* Capabilities first (registrations follow in its response), then
             * the current track and status so the car is filled immediately. */
            esp_err_t caps = esp_avrc_ct_send_get_rn_capabilities_cmd(meta_next_label());
            if (caps != ESP_OK) {
                ESP_LOGW(TAG, "AVRCP get capabilities failed: %s", esp_err_to_name(caps));
            }
            portENTER_CRITICAL(&s_meta_mux);
            s31_meta_cache_track_changed(&s_meta);
            portEXIT_CRITICAL(&s_meta_mux);
            meta_request_track_info();
        } else if (was_active) {
            portENTER_CRITICAL(&s_meta_mux);
            s31_meta_cache_clear(&s_meta);
            portEXIT_CRITICAL(&s_meta_mux);
            ESP_LOGI(TAG, "phone AVRCP gone: metadata cleared");
        }
    }
}

static void gap_callback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *parameter)
{
    switch (event) {
    case ESP_BT_GAP_AUTH_CMPL_EVT:
        if (parameter->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) {
            if (accept_or_bind_upstream(parameter->auth_cmpl.bda)) {
                ESP_LOGI(TAG, "Bluetooth authentication succeeded for %s",
                         parameter->auth_cmpl.device_name);
            } else {
                ESP_LOGE(TAG, "removing bond attempted by a non-Pixel peer");
                (void)esp_bt_gap_remove_bond_device(parameter->auth_cmpl.bda);
            }
        } else {
            ESP_LOGE(TAG, "Bluetooth authentication failed, status=%d",
                     parameter->auth_cmpl.stat);
        }
        break;
    case ESP_BT_GAP_CFM_REQ_EVT:
        esp_bt_gap_ssp_confirm_reply(
            parameter->cfm_req.bda,
            upstream_allows_pairing(parameter->cfm_req.bda));
        break;
    case ESP_BT_GAP_PIN_REQ_EVT: {
        esp_bt_pin_code_t pin = {'0', '0', '0', '0'};
        bool accept = upstream_allows_pairing(parameter->pin_req.bda);
        esp_bt_gap_pin_reply(parameter->pin_req.bda, accept, accept ? 4 : 0, pin);
        break;
    }
    case ESP_BT_GAP_ACL_CONN_CMPL_STAT_EVT:
        if (parameter->acl_conn_cmpl_stat.stat == ESP_BT_STATUS_HCI_CONNECTION_EXISTS ||
            (int)parameter->acl_conn_cmpl_stat.stat == ESP_HCI_ERR_CONN_ALREADY_EXISTS) {
            atomic_store_explicit(&s_acl_exists_collision, true, memory_order_release);
            ESP_LOGW(TAG, "ACL connection collision (0x0b Conn Exists) detected");
        } else if (parameter->acl_conn_cmpl_stat.stat == ESP_BT_STATUS_SUCCESS ||
                   parameter->acl_conn_cmpl_stat.stat == ESP_BT_STATUS_HCI_SUCCESS) {
            atomic_store_explicit(&s_acl_exists_collision, false, memory_order_release);
            disconn_on_acl_up(parameter->acl_conn_cmpl_stat.bda);
        }
        break;
    case ESP_BT_GAP_ACL_DISCONN_CMPL_STAT_EVT:
        disconn_on_acl_down(parameter->acl_disconn_cmpl_stat.bda,
                            parameter->acl_disconn_cmpl_stat.reason);
        break;
    default:
        break;
    }
}

static esp_err_t initialize_profiles(void)
{
    esp_err_t result = esp_bt_gap_set_device_name(S31_BT_DEVICE_NAME);
    if (result != ESP_OK) return result;
    result = esp_bt_gap_register_callback(gap_callback);
    if (result != ESP_OK) return result;

    esp_bt_io_cap_t io_capability = ESP_BT_IO_CAP_NONE;
    result = esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &io_capability,
                                           sizeof(io_capability));
    if (result != ESP_OK) return result;
    esp_bt_pin_code_t pin = {'0', '0', '0', '0'};
    result = esp_bt_gap_set_pin(ESP_BT_PIN_TYPE_FIXED, 4, pin);
    if (result != ESP_OK) return result;

    esp_bt_cod_t class_of_device = {
        .minor = 0x01, /* Audio/Video wearable headset */
        .major = ESP_BT_COD_MAJOR_DEV_AV,
    };
    result = esp_bt_gap_set_cod(class_of_device, ESP_BT_SET_COD_MAJOR_MINOR);
    if (result != ESP_OK) return result;

    result = esp_avrc_ct_register_callback(avrcp_callback);
    if (result != ESP_OK) return result;
    result = esp_avrc_ct_init();
    if (result != ESP_OK) return result;

    result = esp_a2d_register_callback(a2dp_callback);
    if (result != ESP_OK) return result;
    result = esp_a2d_sink_init();
    if (result != ESP_OK) return result;
    result = esp_a2d_sink_register_data_callback(a2dp_data_callback);
    if (result != ESP_OK) return result;

    result = esp_hf_client_register_callback(hfp_callback);
    if (result != ESP_OK) return result;
    result = esp_hf_client_init();
    if (result != ESP_OK) return result;

    return esp_bt_gap_set_scan_mode(
        ESP_BT_CONNECTABLE,
        upstream_snapshot(NULL) ? ESP_BT_NON_DISCOVERABLE : ESP_BT_GENERAL_DISCOVERABLE);
}

typedef struct {
    const char *name;
    atomic_uint *completions;
    esp_err_t (*connect)(esp_bd_addr_t);
    esp_err_t (*disconnect)(esp_bd_addr_t);
    unsigned int request_completion;
    uint32_t deadline_ms;
    bool pending;
} reconnect_profile_t;

static bool cancel_stalled_request(reconnect_profile_t *profile, esp_bd_addr_t peer,
                                   bool connected, bool disconnected, uint32_t current_ms)
{
    if (connected ||
        atomic_load_explicit(profile->completions, memory_order_acquire) != profile->request_completion) {
        profile->pending = false;
    }
    if (!profile->pending || (int32_t)(current_ms - profile->deadline_ms) < 0) {
        return false;
    }

    esp_err_t result = profile->disconnect(peer);
    ESP_LOGW(TAG, "%s reconnect stalled after %u ms; cancel request: %s",
             profile->name, S31_BT_RECONNECT_STALL_MS, esp_err_to_name(result));
    /* Give the stack another deadline to settle if it still reports connecting. */
    profile->pending = !disconnected;
    profile->deadline_ms = current_ms + S31_BT_RECONNECT_STALL_MS;
    return true;
}

static bool request_reconnect(reconnect_profile_t *profile, esp_bd_addr_t peer,
                              bool disconnected, uint32_t current_ms)
{
    if (profile->pending || !disconnected) {
        return false;
    }

    profile->request_completion = atomic_load_explicit(profile->completions, memory_order_acquire);
    esp_err_t result = profile->connect(peer);
    profile->pending = result == ESP_OK;
    profile->deadline_ms = current_ms + S31_BT_RECONNECT_STALL_MS;
    ESP_LOGI(TAG, "%s reconnect request: %s", profile->name, esp_err_to_name(result));
    return true;
}

#if CONFIG_LARKBRIDGE_TEST_IMAGE
/* Test-image fault hook to exercise local BT stack recycle on live hardware. */
static atomic_bool s_test_recycle_requested;
#endif

/* bt_extra/lb_acl_watch.c: outgoing pages that failed with HCI 0x0b. */
uint32_t larkbridge_conn_exists_count(void);
void larkbridge_conn_exists_inject(uint32_t count);

/* Local stack recycles since boot (any cause), for soak and car-log checks. */
static atomic_uint s_bt_recycles;

static esp_err_t recycle_bt_stack(void)
{
    ESP_LOGW(TAG, "recycling local BT stack to clear wedged ACL/L2CAP state");
    atomic_fetch_add_explicit(&s_bt_recycles, 1U, memory_order_relaxed);
    s31_gateway_set_bt_ready(false);
    atomic_store_explicit(&s_hfp_audio_connected, false, memory_order_release);
    atomic_store_explicit(&s_avrcp_connected, false, memory_order_release);
    if (atomic_exchange_explicit(&s_meta_active, false, memory_order_acq_rel)) {
        portENTER_CRITICAL(&s_meta_mux);
        s31_meta_cache_clear(&s_meta);
        portEXIT_CRITICAL(&s_meta_mux);
    }
    atomic_store_explicit(&s_a2dp_format_supported, false, memory_order_release);
    atomic_store_explicit(&s_hfp_profile_ready, false, memory_order_release);
    atomic_store_explicit(&s_a2dp_profile_ready, false, memory_order_release);
    atomic_store_explicit(&s_tap_reset_requested, true, memory_order_release);
    atomic_store_explicit(&s_tap_release_pending, false, memory_order_release);
    atomic_store_explicit(&s_acl_exists_collision, false, memory_order_release);
    atomic_store_explicit(&s_hfp_service_state, ESP_HF_CLIENT_CONNECTION_STATE_DISCONNECTED,
                          memory_order_release);
    atomic_store_explicit(&s_a2dp_connection_state, ESP_A2D_CONNECTION_STATE_DISCONNECTED,
                          memory_order_release);
    s_call_present = false;
    s_call_setup = false;
    update_call_route();
    portENTER_CRITICAL(&s_disconn_mux);
    s_disconn.connected = false; /* a local recycle is never a strike */
    portEXIT_CRITICAL(&s_disconn_mux);
    s31_gateway_set_avrcp_connected(false);
    s31_gateway_apply_session_event(BRIDGE_SESSION_EVENT_HFP_DOWN);
    s31_gateway_apply_session_event(BRIDGE_SESSION_EVENT_A2DP_DOWN);

    /* Per IDF docs, AVRCP must be deinitialized before A2DP. */
    (void)esp_avrc_ct_deinit();
    (void)esp_a2d_sink_deinit();
    (void)esp_hf_client_deinit();
    vTaskDelay(pdMS_TO_TICKS(500U));

    /* Recycle Bluedroid (sends HCI_Reset on re-enable to clear orphaned ACLs)
     * without toggling esp_bt_controller_disable(), which leaves ESP32-S31 rev0
     * libbtbb in an OLC resched-failed state. */
    (void)esp_bluedroid_disable();
    (void)esp_bluedroid_deinit();
    vTaskDelay(pdMS_TO_TICKS(200U));

    esp_bluedroid_config_t bluedroid_config = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    esp_err_t result = esp_bluedroid_init_with_cfg(&bluedroid_config);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "BT recycle bluedroid init failed: %s", esp_err_to_name(result));
        s31_gateway_set_fault(BRIDGE_FAULT_BLUETOOTH);
        return result;
    }
    result = esp_bluedroid_enable();
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "BT recycle bluedroid enable failed: %s", esp_err_to_name(result));
        s31_gateway_set_fault(BRIDGE_FAULT_BLUETOOTH);
        return result;
    }
    result = initialize_profiles();
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "BT recycle profile init failed: %s", esp_err_to_name(result));
        s31_gateway_set_fault(BRIDGE_FAULT_BLUETOOTH);
        return result;
    }
    s31_gateway_set_bt_ready(true);
    ESP_LOGI(TAG, "local BT stack recycle complete");
    return ESP_OK;
}

#if CONFIG_LARKBRIDGE_S31_ADAPTIVE_PROFILES
/* Plan-adaptive-profiles Phases 2-3: page only the wanted profiles and drop the
 * unwanted ones. Unwanted profiles that are down are reported as "up" to the
 * rest of the worker so it never pages them. Local drops end the ACL with HCI
 * 0x16 (local host), which never counts as a user-disconnect strike. */
static void adaptive_profiles_step(bool *hfp_up, bool *hfp_down, bool *a2dp_up, bool *a2dp_down,
                                   bool *hfp_was_up, uint32_t *hfp_up_since_ms,
                                   uint32_t *next_drop_ms, s31_phone_retry_t *phone_retry,
                                   uint32_t current_ms)
{
    if (*hfp_up && !*hfp_was_up) {
        *hfp_up_since_ms = current_ms;
    }
    *hfp_was_up = *hfp_up;

    uint32_t acl_up_ms = 0U;
    portENTER_CRITICAL(&s_disconn_mux);
    if (s_disconn.connected) {
        acl_up_ms = current_ms - s_disconn.connected_since_ms;
    }
    portEXIT_CRITICAL(&s_disconn_mux);

    s31_presence_profiles_t wanted = s31_presence_wanted();
    s31_presence_gate_t gate = s31_presence_gate(
        wanted, acl_up_ms, *hfp_up, *hfp_up ? current_ms - *hfp_up_since_ms : 0U, *a2dp_up);

    esp_bd_addr_t peer;
    if ((gate.drop_hfp || gate.drop_a2dp) && (int32_t)(current_ms - *next_drop_ms) >= 0 &&
        upstream_snapshot(peer)) {
        *next_drop_ms = current_ms + S31_PRESENCE_DROP_RETRY_MS;
        if (gate.drop_hfp) {
            ESP_LOGI(TAG, "adaptive: wanted %s, dropping HFP: %s", s31_presence_name(wanted),
                     esp_err_to_name(esp_hf_client_disconnect(peer)));
        }
        if (gate.drop_a2dp) {
            ESP_LOGI(TAG, "adaptive: wanted %s, dropping A2DP: %s", s31_presence_name(wanted),
                     esp_err_to_name(esp_a2d_sink_disconnect(peer)));
        }
    }
    if (!gate.page_hfp && *hfp_down) {
        *hfp_up = true;
        *hfp_down = false;
    }
    bool retry_phone = s31_phone_retry_step(phone_retry, s31_link_output_car_released(),
                                           current_ms);
    if (!gate.page_a2dp && !retry_phone && *a2dp_down) {
        *a2dp_up = true;
        *a2dp_down = false;
    }
}
#endif


/* Music around calls (reconnect worker only). Android pauses the music for a call (ring, dial
 * or talk) and plays it again when the call is over. A frozen-link restart in or just after the
 * call breaks that: the phone sees the S31 go away and leaves the music paused (bench
 * 2026-12-09: after a normal reject the music came back in about 3 s, after a restart at the
 * ring never). So remember whether the music played when the call began. */
/* Last tick the phone reported playing outside a call (atomic: sessions start on another task). */
static _Atomic uint32_t s_music_seen_ms;
static uint32_t s_call_gone_ms;   /* when the last call went away; 0 while one is on */
static bool s_call_was_on;
static bool s_music_before_call;

/* Whether the phone played music up to the start of the call that is on (or just was). The start
 * is the HFP callbacks' time, not this worker's tick, which can come late or not at all before a
 * drop. */
static bool music_before_call_began(uint32_t current_ms)
{
    uint32_t began = atomic_load_explicit(&s_call_began_ms, memory_order_acquire);
    uint32_t at = began != 0U ? began : current_ms;
    return s_music_seen_ms != 0U &&
           (int32_t)(at - s_music_seen_ms) <= (int32_t)S31_FROZEN_MUSIC_LOOKBACK_MS;
}

/* Whether the phone played music outside a call up to the last lookback (any task). */
static bool music_seen_recently(uint32_t current_ms)
{
    uint32_t seen = atomic_load_explicit(&s_music_seen_ms, memory_order_acquire);
    return seen != 0U && (int32_t)(current_ms - seen) <= (int32_t)S31_FROZEN_MUSIC_LOOKBACK_MS;
}

static void music_call_track(uint32_t current_ms)
{
    portENTER_CRITICAL(&s_meta_mux);
    bool playing = s_meta.have_play_status && s_meta.play_status == ESP_AVRC_PLAYBACK_PLAYING;
    portEXIT_CRITICAL(&s_meta_mux);
    bool call_on = s_call_present || s_call_setup;
    if (call_on && !s_call_was_on) {
        s_music_before_call = playing || music_before_call_began(current_ms);
        s_call_gone_ms = 0U;
    } else if (!call_on && s_call_was_on) {
        s_call_gone_ms = current_ms | 1U;
        /* A session's own phone call (the journal app's) leaves the session's record. */
        if (!journal_masks_calls(current_ms)) {
            car_play_guard_ended(current_ms, s_music_before_call);
        }
    }
    s_call_was_on = call_on;
    if (playing && !call_on) {
        s_music_seen_ms = current_ms | 1U;
    }
}

/* What the restart should resume: music playing now, or music a current or just-ended call
 * paused. call_at_drop: a call was on as the link dropped (the drop clears the call flags). */
static uint32_t frozen_resume_choice(uint32_t current_ms, bool playing, bool call_at_drop)
{
    bool call_on = s_call_present || s_call_setup || call_at_drop;
    /* A call this worker has not seen start yet: judge its music from the callbacks' start. */
    bool music_before_call = call_on && !s_call_was_on ? music_before_call_began(current_ms)
                                                       : s_music_before_call;
    bool call_recent = call_on || (s_call_gone_ms != 0U &&
                                   current_ms - s_call_gone_ms <= S31_FROZEN_CALL_RECENT_MS);
    /* A resume from the last restart still pending (car 2026-12-10 01:38: the link froze again
     * as the call ended, before Play; the next restart must not drop it). */
    if (s_resume_armed) {
        return call_on && s_resume_after_call ? FROZEN_RESUME_AFTER_CALL : FROZEN_RESUME_PLAY;
    }
    if (call_on && (playing || music_before_call)) {
        return FROZEN_RESUME_AFTER_CALL;
    }
    if (playing || (call_recent && music_before_call)) {
        return FROZEN_RESUME_PLAY;
    }
    return FROZEN_RESUME_NONE;
}

/* Reconnect worker only. Android pauses the music when the S31's Bluetooth goes away, so after
 * a frozen-link restart the phone comes back paused. If it was playing, press Play once the phone
 * is back with its status settled, unless it already plays. A call on the phone cancels it,
 * unless the restart came during a call: then Play waits for the call to be over. */
static void resume_after_reset_tick(uint32_t current_ms)
{
    if (!s_resume_armed) {
        return;
    }
    bool call_on = s_call_present || s_call_setup;
    if (call_on && s_resume_after_call) {
        s_resume_armed_ms = current_ms; /* the window restarts when the call is over */
        s_resume_ready_ms = 0U;
        if (!s_resume_wait_logged) {
            s_resume_wait_logged = true;
            ESP_LOGI(TAG, "PHONELINK the call is still on; Play waits until it is over");
        }
        return;
    }
    if (current_ms - s_resume_armed_ms > S31_FROZEN_RESUME_WINDOW_MS || call_on) {
        s_resume_armed = false;
        ESP_LOGI(TAG, "PHONELINK music not resumed after the restart (%s)",
                 call_on ? "a call is on" : "the phone did not return");
        return;
    }
    portENTER_CRITICAL(&s_meta_mux);
    bool have = s_meta.have_play_status;
    uint8_t status = s_meta.play_status;
    portEXIT_CRITICAL(&s_meta_mux);
    /* After a call, hands-free must be back too: only then is the phone's call state known. */
    bool calls_known = !s_resume_after_call ||
                       atomic_load_explicit(&s_hfp_service_state, memory_order_acquire) ==
                           ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED;
    bool back = atomic_load_explicit(&s_avrcp_connected, memory_order_acquire) &&
                atomic_load_explicit(&s_a2dp_connection_state, memory_order_acquire) ==
                    ESP_A2D_CONNECTION_STATE_CONNECTED &&
                have && calls_known;
    if (!back) {
        s_resume_ready_ms = 0U;
        return;
    }
    if (s_resume_ready_ms == 0U) {
        s_resume_ready_ms = current_ms | 1U;
        return;
    }
    if (current_ms - s_resume_ready_ms < (s_resume_after_call
                                              ? S31_FROZEN_RESUME_AFTER_CALL_SETTLE_MS
                                              : S31_FROZEN_RESUME_SETTLE_MS)) {
        return;
    }
    if (status == ESP_AVRC_PLAYBACK_PLAYING) {
        s_resume_armed = false;
        if (s_resume_presses == 0U) {
            ESP_LOGI(TAG, "PHONELINK music playing again by itself after the restart");
        } else {
            ESP_LOGI(TAG, "PHONELINK music playing again after %u Play press(es)",
                     (unsigned)s_resume_presses);
        }
        return;
    }
    if (s_resume_presses != 0U && current_ms - s_resume_pressed_ms < S31_FROZEN_RESUME_RETRY_MS) {
        return;
    }
    if (s_resume_presses >= S31_FROZEN_RESUME_PRESSES) {
        s_resume_armed = false;
        ESP_LOGW(TAG, "PHONELINK the phone did not start playing after %u Play presses",
                 (unsigned)s_resume_presses);
        return;
    }
    /* A new origin per press: the same origin would count as a retry of the previous tap. */
    uint32_t origin = 0x7e5e0000U |
                      ((atomic_load_explicit(&s_frozen_resets, memory_order_relaxed) & 0xfffU) << 4) |
                      (s_resume_presses & 0xfU);
    esp_err_t result = s31_bt_send_avrcp(ESP_AVRC_PT_CMD_PLAY, BRIDGE_KEY_TAP, origin);
    s_resume_presses++;
    s_resume_pressed_ms = current_ms | 1U;
    ESP_LOGI(TAG, "PHONELINK pressed Play after the restart (%u/%u; it was playing before%s): %s",
             (unsigned)s_resume_presses, (unsigned)S31_FROZEN_RESUME_PRESSES,
             s_resume_after_call ? " the call" : "", esp_err_to_name(result));
}

/* Reconnect worker only. The S31's controller can stop answering LMP while the phone sets
 * up or removes call audio (car logs 2026-12-08/09): nothing then passes on the phone link
 * for 30 s until it drops with 0x22, and the music stays off for 30-45 s. Two signs show it
 * early: call audio still open S31_FROZEN_SCO_AFTER_CALL_MS after the call ended, or a call
 * command (hang up, answer) the phone never answered. Either way the S31 asks the phone for
 * its calls (AT+CLCC); a phone that answers is fine, one that stays silent for
 * S31_FROZEN_PROBE_MS restarts the S31 (frozen_link_restart), and the phone reconnects. */
static void frozen_link_check(uint32_t current_ms)
{
    static bool probing;
    static uint32_t probe_ms;
    static uint32_t probe_responses;
    bool slc_up = atomic_load_explicit(&s_hfp_service_state, memory_order_acquire) ==
                  ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED;
    uint32_t ended_ms = atomic_load_explicit(&s_call_end_ms, memory_order_acquire);
    bool audio_after_call = ended_ms != 0U && !s_call_present && !s_call_setup &&
                            atomic_load_explicit(&s_hfp_audio_connected, memory_order_acquire) &&
                            current_ms - ended_ms >= S31_FROZEN_SCO_AFTER_CALL_MS;
    if (!slc_up) {
        probing = false;
        atomic_store_explicit(&s_at_unanswered, false, memory_order_release);
        return;
    }
    if (!probing) {
        bool unanswered = atomic_exchange_explicit(&s_at_unanswered, false, memory_order_acq_rel);
        if (!audio_after_call && !unanswered) {
            return;
        }
        portENTER_CRITICAL(&s_call_mux);
        bool command_waiting = s_call_pending;
        portEXIT_CRITICAL(&s_call_mux);
        if (command_waiting) {
            if (unanswered) {
                atomic_store_explicit(&s_at_unanswered, true, memory_order_release);
            }
            return; /* its answer (or timeout) comes first */
        }
        probe_responses = atomic_load_explicit(&s_at_responses, memory_order_acquire);
        if (esp_hf_client_query_current_calls() != ESP_OK) {
            return;
        }
        probing = true;
        probe_ms = current_ms;
        atomic_store_explicit(&s_call_end_ms, 0U, memory_order_release);
        ESP_LOGW(TAG, "PHONELINK check: %s; asking the phone for its calls",
                 unanswered ? "a call command got no answer"
                            : "call audio still open after the call ended");
        return;
    }
    bool answered = atomic_load_explicit(&s_at_responses, memory_order_acquire) != probe_responses;
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    if (atomic_load_explicit(&s_test_probe_deaf, memory_order_acquire) ||
        atomic_load_explicit(&s_test_frozen_calls, memory_order_acquire)) {
        answered = false;
    }
#endif
    if (answered) {
        probing = false;
        ESP_LOGI(TAG, "PHONELINK check: the phone answered in %u ms, link alive",
                 (unsigned)(current_ms - probe_ms));
        return;
    }
    if (current_ms - probe_ms < S31_FROZEN_PROBE_MS) {
        return;
    }
    probing = false;
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    atomic_store_explicit(&s_test_probe_deaf, false, memory_order_release);
#endif
    portENTER_CRITICAL(&s_meta_mux);
    bool playing = s_meta.have_play_status && s_meta.play_status == ESP_AVRC_PLAYBACK_PLAYING;
    portEXIT_CRITICAL(&s_meta_mux);
    uint32_t resume = frozen_resume_choice(current_ms, playing, false);
    atomic_fetch_add_explicit(&s_frozen_resets, 1U, memory_order_relaxed);
    ESP_LOGW(TAG, "PHONELINK frozen: no answer from the phone in %u ms (music %s)",
             (unsigned)S31_FROZEN_PROBE_MS,
             resume == FROZEN_RESUME_AFTER_CALL ? "paused by the call; Play after it"
             : playing                          ? "playing"
             : resume == FROZEN_RESUME_PLAY     ? "paused by the call that just ended"
                                                : "not playing");
    frozen_link_restart(resume);
}

/* Reconnect worker only: after a 0x22 drop, start from a clean stack. The phone was away for
 * 30 s either way, and a restart takes about as long as a reconnect. AVRCP clears the play
 * status with the link, so "playing" is the status as the link dropped (the cache kept the
 * last report through the frozen 30 s), or a playing tick of music_call_track just before. */
static void lmp_drop_restart_check(uint32_t current_ms)
{
    if (!atomic_exchange_explicit(&s_lmp_drop_restart, false, memory_order_acq_rel)) {
        return;
    }
    bool at_drop = atomic_load_explicit(&s_lmp_drop_playing, memory_order_relaxed);
    bool call_at_drop = atomic_load_explicit(&s_lmp_drop_call, memory_order_relaxed);
    uint32_t seen_age = s_music_seen_ms != 0U ? current_ms - s_music_seen_ms : UINT32_MAX;
    bool playing = at_drop || seen_age <= S31_FROZEN_MUSIC_LOOKBACK_MS;
    uint32_t resume = frozen_resume_choice(current_ms, playing, call_at_drop);
    atomic_fetch_add_explicit(&s_frozen_resets, 1U, memory_order_relaxed);
    ESP_LOGW(TAG, "PHONELINK frozen: the phone link dropped with 0x22; restarting for a clean "
                  "stack (music %s; at drop %d, call %d, seen %ld ms ago)",
             resume == FROZEN_RESUME_AFTER_CALL ? "paused by the call; Play after it"
             : resume == FROZEN_RESUME_PLAY     ? "was playing; Play once the phone is back"
                                                : "not playing",
             (int)at_drop, (int)call_at_drop, seen_age == UINT32_MAX ? -1L : (long)seen_age);
    frozen_link_restart(resume);
}

/* Reconnect worker only: A2DP opens that keep failing after the media config while
 * hands-free is up mean Bluedroid kept state from a dropped link; only a restart has cleared
 * it. Not during a call (the restart would cut its audio); at most
 * S31_A2DP_OPEN_FAIL_RESTARTS_MAX in a row, so a phone that refuses A2DP cannot loop it. */
static void a2dp_open_fail_check(uint32_t current_ms)
{
    bool a2dp_connected = atomic_load_explicit(&s_a2dp_connection_state, memory_order_acquire) ==
                          ESP_A2D_CONNECTION_STATE_CONNECTED;
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    if (atomic_load_explicit(&s_test_a2dp_fail, memory_order_acquire)) {
        a2dp_connected = false;
    }
#endif
    if (a2dp_connected) {
        s_a2dp_fail_restarts = 0U;
        return;
    }
    unsigned int fails = atomic_load_explicit(&s_a2dp_open_fails, memory_order_acquire);
    if (fails < S31_A2DP_OPEN_FAIL_RESTART ||
        atomic_load_explicit(&s_hfp_service_state, memory_order_acquire) !=
            ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED ||
        s_call_present || s_call_setup) {
        return;
    }
    if (s_a2dp_fail_restarts >= S31_A2DP_OPEN_FAIL_RESTARTS_MAX) {
        if (fails == S31_A2DP_OPEN_FAIL_RESTART) {
            ESP_LOGW(TAG, "PHONELINK A2DP keeps failing; %u restarts for it already, not again",
                     (unsigned)s_a2dp_fail_restarts);
            atomic_fetch_add_explicit(&s_a2dp_open_fails, 1U, memory_order_relaxed); /* log once */
        }
        return;
    }
    uint32_t seen_age = s_music_seen_ms != 0U ? current_ms - s_music_seen_ms : UINT32_MAX;
    bool playing = meta_phone_playing() || seen_age <= S31_FROZEN_MUSIC_LOOKBACK_MS;
    uint32_t resume = frozen_resume_choice(current_ms, playing, false);
    ++s_a2dp_fail_restarts;
    atomic_fetch_add_explicit(&s_frozen_resets, 1U, memory_order_relaxed);
    ESP_LOGW(TAG, "PHONELINK A2DP open failed %u times in a row with hands-free up; restarting "
                  "for a clean stack (%u/%u, music %s)",
             fails, (unsigned)s_a2dp_fail_restarts, (unsigned)S31_A2DP_OPEN_FAIL_RESTARTS_MAX,
             resume == FROZEN_RESUME_PLAY ? "was playing; Play once the phone is back"
                                          : "not playing");
    frozen_link_restart(resume);
}

static uint32_t s_reconnect_gate_logged = UINT32_MAX; /* reconnect worker only */
static bool s_a2dp_call_wait_logged;                  /* reconnect worker only */

static void reconnect_worker(void *context)
{
    uint32_t started_ms = now_ms();
    uint32_t next_attempt_ms = started_ms + S31_BT_RECONNECT_BOOT_HOLD_MS;
    bool boot_held = true;
    bool was_connected = false;
    bool partial_grace_armed = false;
    bool prefer_hfp = true;
    bool has_recycled = false;
    uint32_t last_recycle_ms = 0U;
    unsigned int consecutive_stalls = 0U;
    uint32_t conn_exists_seen = larkbridge_conn_exists_count();
    uint32_t backoff_ms = S31_BT_RECONNECT_INITIAL_MS;
    reconnect_profile_t hfp = {
        .name = "HFP", .completions = &s_hfp_connection_completions,
        .connect = esp_hf_client_connect, .disconnect = esp_hf_client_disconnect,
    };
    reconnect_profile_t a2dp = {
        .name = "A2DP", .completions = &s_a2dp_connection_completions,
        .connect = esp_a2d_sink_connect, .disconnect = esp_a2d_sink_disconnect,
    };
#if CONFIG_LARKBRIDGE_S31_ADAPTIVE_PROFILES
    bool hfp_was_up = false;
    uint32_t hfp_up_since_ms = 0U;
    uint32_t next_drop_ms = started_ms;
    s31_phone_retry_t phone_retry = {0};
#endif
    (void)context;
    /* After a frozen-link restart that must press Play (no call on), page A2DP first: Play needs
     * A2DP and AVRCP, and hands-free otherwise comes first and costs about 2 s (bench: A2DP up
     * 2.2 s after hands-free). A restart during a call keeps hands-free first. */
    if (s_resume_armed && !s_resume_after_call) {
        prefer_hfp = false;
        ESP_LOGI(TAG, "PHONELINK music to resume: reconnecting A2DP first");
    }

    for (;;) {
        esp_bd_addr_t peer;
        bool profiles_ready =
            atomic_load_explicit(&s_hfp_profile_ready, memory_order_acquire) &&
            atomic_load_explicit(&s_a2dp_profile_ready, memory_order_acquire);
        int hfp_state = atomic_load_explicit(&s_hfp_service_state, memory_order_acquire);
        int a2dp_state = atomic_load_explicit(&s_a2dp_connection_state, memory_order_acquire);
        bool hfp_up = hfp_state == ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED;
        bool a2dp_up = a2dp_state == ESP_A2D_CONNECTION_STATE_CONNECTED;
        uint32_t current_ms = now_ms();

        bool hfp_down = hfp_state == ESP_HF_CLIENT_CONNECTION_STATE_DISCONNECTED;
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        if (atomic_load_explicit(&s_test_hfp_hold, memory_order_acquire)) {
            hfp_up = true;   /* never page HFP while held */
            hfp_down = false;
        }
#endif
        bool a2dp_down = a2dp_state == ESP_A2D_CONNECTION_STATE_DISCONNECTED;
        /* Real link state, before adaptive profiles report unwanted profiles as up. */
        bool real_both_down = hfp_state == ESP_HF_CLIENT_CONNECTION_STATE_DISCONNECTED &&
                              a2dp_down;
#if CONFIG_LARKBRIDGE_S31_ADAPTIVE_PROFILES
        adaptive_profiles_step(&hfp_up, &hfp_down, &a2dp_up, &a2dp_down, &hfp_was_up,
                               &hfp_up_since_ms, &next_drop_ms, &phone_retry, current_ms);
#endif
        bool both_down = hfp_down && a2dp_down;

        bool force_recycle = false;
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        force_recycle = atomic_exchange_explicit(&s_test_recycle_requested, false,
                                                 memory_order_acq_rel);
#endif
        /* A page that only ever got 0x0b means the controller still holds an
         * orphaned ACL to the phone; only HCI_Reset clears it. Pages in flight
         * (CONNECTING) do not reset the count: the 0x0b retries happen inside one. */
        uint32_t conn_exists = larkbridge_conn_exists_count();
        uint32_t conn_exists_before = conn_exists_seen;
        bool real_profile_up = hfp_state == ESP_HF_CLIENT_CONNECTION_STATE_CONNECTED ||
                               hfp_state == ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED ||
                               a2dp_state == ESP_A2D_CONNECTION_STATE_CONNECTED;
        if (s31_conn_exists_should_recycle(
                &conn_exists_seen, conn_exists, real_profile_up, real_both_down,
                s31_reconnect_cooldown_elapsed(has_recycled, last_recycle_ms, current_ms))) {
            ESP_LOGW(TAG, "%u pages hit 0x0b (connection exists) with no profile up",
                     (unsigned int)(conn_exists - conn_exists_before));
            force_recycle = true;
        }
        music_call_track(current_ms);
        phone_action_tick(current_ms);
        lmp_drop_restart_check(current_ms); /* restarts the S31 after a 0x22 drop */
        a2dp_open_fail_check(current_ms);   /* restarts it when A2DP keeps failing */
        frozen_link_check(current_ms);      /* restarts the S31 on a frozen link */
        if (force_recycle) {
            (void)recycle_bt_stack();
            hfp.pending = false;
            a2dp.pending = false;
            was_connected = false;
            partial_grace_armed = false;
            prefer_hfp = true;
            consecutive_stalls = 0U;
            backoff_ms = S31_BT_RECONNECT_INITIAL_MS;
            boot_held = true;
            started_ms = now_ms();
            next_attempt_ms = started_ms + S31_BT_RECONNECT_BOOT_HOLD_MS;
            has_recycled = true;
            last_recycle_ms = started_ms;
            vTaskDelay(pdMS_TO_TICKS(250U));
            continue;
        }
        resume_after_reset_tick(current_ms);

        bool reconnect_allowed = disconn_tick_allows_reconnect(current_ms);
        if (!reconnect_allowed) {
            /* Suppressed: stay connectable (scan mode is untouched) but never page.
             * Forget any in-flight request bookkeeping so resuming starts clean. */
            hfp.pending = false;
            a2dp.pending = false;
            was_connected = false;
            partial_grace_armed = false;
            consecutive_stalls = 0U;
            backoff_ms = S31_BT_RECONNECT_INITIAL_MS;
            next_attempt_ms = current_ms + S31_BT_RECONNECT_DISCONNECT_HOLD_MS;
        } else if (!s31_reconnect_boot_held(&boot_held, started_ms, current_ms) &&
            profiles_ready && upstream_snapshot(peer)) {
            bool hfp_was_pending = hfp.pending;
            bool a2dp_was_pending = a2dp.pending;
            bool cancelled_hfp = cancel_stalled_request(&hfp, peer, hfp_up, hfp_down, current_ms);
            bool cancelled_a2dp =
                cancel_stalled_request(&a2dp, peer, a2dp_up, a2dp_down, current_ms);
            bool hfp_failed_done = hfp_was_pending && !hfp.pending && !hfp_up && !cancelled_hfp;
            bool a2dp_failed_done =
                a2dp_was_pending && !a2dp.pending && !a2dp_up && !cancelled_a2dp;

            if (hfp_up && a2dp_up) {
                was_connected = true;
                partial_grace_armed = false;
                prefer_hfp = true;
                consecutive_stalls = 0U;
                atomic_store_explicit(&s_acl_exists_collision, false, memory_order_release);
                backoff_ms = S31_BT_RECONNECT_INITIAL_MS;
                next_attempt_ms = current_ms + backoff_ms;
            } else if (hfp_up || a2dp_up) {
                was_connected = true;
                consecutive_stalls = 0U;
                atomic_store_explicit(&s_acl_exists_collision, false, memory_order_release);
                if (!partial_grace_armed || cancelled_hfp || cancelled_a2dp ||
                    hfp_failed_done || a2dp_failed_done) {
                    partial_grace_armed = true;
                    next_attempt_ms = current_ms + S31_BT_RECONNECT_PEER_PROFILE_MS;
                }
            } else {
                partial_grace_armed = false;
                if (was_connected && both_down) {
                    /* Hold quietly after a full disconnect so the phone can settle
                     * or reconnect cleanly without colliding with an outbound page. */
                    was_connected = false;
                    prefer_hfp = true;
                    consecutive_stalls = 0U;
                    backoff_ms = S31_BT_RECONNECT_INITIAL_MS;
                    next_attempt_ms = current_ms + S31_BT_RECONNECT_DISCONNECT_HOLD_MS;
                }
                if ((cancelled_hfp || cancelled_a2dp) && both_down) {
                    ++consecutive_stalls;
                    next_attempt_ms = current_ms + backoff_ms;
                    backoff_ms = s31_reconnect_next_backoff(backoff_ms);
                } else if (hfp_failed_done || a2dp_failed_done) {
                    /* Normal page timeout completed: wait a full quiet backoff window
                     * before paging again so incoming phone reconnects have open air. */
                    next_attempt_ms = current_ms + backoff_ms;
                    backoff_ms = s31_reconnect_next_backoff(backoff_ms);
                }

                bool acl_collision =
                    atomic_load_explicit(&s_acl_exists_collision, memory_order_acquire);
                if (s31_reconnect_should_recycle(consecutive_stalls, acl_collision, both_down) &&
                    s31_reconnect_cooldown_elapsed(has_recycled, last_recycle_ms, current_ms)) {
                    (void)recycle_bt_stack();
                    hfp.pending = false;
                    a2dp.pending = false;
                    was_connected = false;
                    partial_grace_armed = false;
                    prefer_hfp = true;
                    consecutive_stalls = 0U;
                    backoff_ms = S31_BT_RECONNECT_INITIAL_MS;
                    boot_held = true;
                    started_ms = now_ms();
                    next_attempt_ms = started_ms + S31_BT_RECONNECT_BOOT_HOLD_MS;
                    has_recycled = true;
                    last_recycle_ms = started_ms;
                    vTaskDelay(pdMS_TO_TICKS(250U));
                    continue;
                }
            }

            if (!(hfp_up && a2dp_up) && (int32_t)(current_ms - next_attempt_ms) >= 0) {
                s31_reconnect_target_t target = s31_reconnect_choose_profile(
                    hfp_up, hfp_down, a2dp_up, a2dp_down, hfp.pending || a2dp.pending, prefer_hfp);
                bool call_on = s_call_present || s_call_setup;
                s31_reconnect_target_t chosen = target;
                target = s31_reconnect_defer_for_call(target, call_on);
                if (target != chosen && !s_a2dp_call_wait_logged) {
                    s_a2dp_call_wait_logged = true;
                    ESP_LOGI(TAG, "A2DP reconnect waits until the call is over");
                } else if (!call_on) {
                    s_a2dp_call_wait_logged = false;
                }
                reconnect_profile_t *profile = NULL;
                bool disconnected = false;
                if (target == S31_RECONNECT_HFP) {
                    profile = &hfp;
                    disconnected = hfp_down;
                } else if (target == S31_RECONNECT_A2DP) {
                    profile = &a2dp;
                    disconnected = a2dp_down;
                }
                if (profile != NULL) {
                    bool requested = request_reconnect(profile, peer, disconnected, current_ms);
                    if (both_down) {
                        prefer_hfp = (target != S31_RECONNECT_HFP);
                    }
                    if (!requested || !profile->pending) {
                        next_attempt_ms = current_ms +
                                          ((hfp_up || a2dp_up) ? S31_BT_RECONNECT_PEER_PROFILE_MS
                                                               : backoff_ms);
                        if (both_down) {
                            backoff_ms = s31_reconnect_next_backoff(backoff_ms);
                        }
                    }
                }
            }
        }
        /* Why no page goes out while the phone is away (bench 2026-12-10 04:39: 2 of 20 frozen-
         * link restarts paged nothing until 14 s instead of 7 s). Logged when it changes. */
        if (both_down) {
            uint32_t gate = (reconnect_allowed ? 1U : 0U) | (boot_held ? 2U : 0U) |
                            (profiles_ready ? 4U : 0U) | (hfp.pending ? 8U : 0U) |
                            (a2dp.pending ? 16U : 0U) | (prefer_hfp ? 32U : 0U) |
                            ((uint32_t)(hfp_state & 0xF) << 8) | ((uint32_t)(a2dp_state & 0xF) << 12);
            if (gate != s_reconnect_gate_logged) {
                s_reconnect_gate_logged = gate;
                ESP_LOGI(TAG, "reconnect gate: allowed=%u boot_hold=%u ready=%u pending=%u/%u "
                              "prefer_hfp=%u hfp=%d a2dp=%d next in %ld ms",
                         gate & 1U, (gate >> 1) & 1U, (gate >> 2) & 1U, (gate >> 3) & 1U,
                         (gate >> 4) & 1U, (gate >> 5) & 1U, hfp_state, a2dp_state,
                         (long)(int32_t)(next_attempt_ms - current_ms));
            }
        } else {
            s_reconnect_gate_logged = UINT32_MAX;
        }
        vTaskDelay(pdMS_TO_TICKS(250U));
    }
}

esp_err_t s31_bt_gateway_init(void)
{
    atomic_init(&s_hfp_audio_connected, false);
    atomic_init(&s_avrcp_connected, false);
    atomic_init(&s_a2dp_format_supported, false);
    atomic_init(&s_hfp_profile_ready, false);
    atomic_init(&s_a2dp_profile_ready, false);
    atomic_init(&s_tap_release_pending, false);
    atomic_init(&s_tap_reset_requested, false);
    atomic_init(&s_acl_exists_collision, false);
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    atomic_init(&s_test_recycle_requested, false);
#endif
    bridge_tap_init(&s_tap);
    if (s_avrcp_lock == NULL) {
        s_avrcp_lock = xSemaphoreCreateMutex();
        if (s_avrcp_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    atomic_init(&s_hfp_service_state, ESP_HF_CLIENT_CONNECTION_STATE_DISCONNECTED);
    atomic_init(&s_a2dp_connection_state, ESP_A2D_CONNECTION_STATE_DISCONNECTED);
    memset(s_key_transaction_label, 0, sizeof(s_key_transaction_label));
    s_call_present = false;
    s_call_setup = false;
    s_call_route_active = false;
    disconn_tracker_restore();
    frozen_restart_restore();
    s31_meta_cache_init(&s_meta);
    atomic_init(&s_meta_active, false);
    esp_bd_addr_t saved_peer = {0};
    bool have_saved_peer = false;
    esp_err_t result = s31_peer_store_load(saved_peer, &have_saved_peer);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "could not load Pixel identity: %s", esp_err_to_name(result));
        upstream_identity_clear();
    } else if (have_saved_peer) {
        upstream_identity_set(saved_peer);
    } else {
        upstream_identity_clear();
    }

    result = esp_bt_controller_mem_release(ESP_BT_MODE_BLE);
    if (result != ESP_OK) return result;
    esp_bt_controller_config_t controller_config = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    result = esp_bt_controller_init(&controller_config);
    if (result != ESP_OK) return result;
    result = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
    if (result != ESP_OK) return result;

    esp_bluedroid_config_t bluedroid_config = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    result = esp_bluedroid_init_with_cfg(&bluedroid_config);
    if (result != ESP_OK) return result;
    result = esp_bluedroid_enable();
    if (result != ESP_OK) return result;
    result = initialize_profiles();
    if (result != ESP_OK) return result;
    if (xTaskCreate(reconnect_worker, "s31_bt_reconnect", 4096U, NULL, 8U, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    s31_gateway_set_bt_ready(true);
    ESP_LOGI(TAG, "BR/EDR gateway ready as %s", S31_BT_DEVICE_NAME);
    return ESP_OK;
}

#if CONFIG_LARKBRIDGE_TEST_IMAGE
/* Astra case 5: fail the next N TAP release submissions (test image only). */
static atomic_uint s_test_release_failures;
#endif

static esp_err_t submit_tap_release(uint8_t label, uint8_t command)
{
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    unsigned pending = atomic_load_explicit(&s_test_release_failures, memory_order_acquire);
    while (pending != 0U &&
           !atomic_compare_exchange_weak_explicit(&s_test_release_failures, &pending,
                                                  pending - 1U, memory_order_acq_rel,
                                                  memory_order_acquire)) {
    }
    if (pending != 0U) {
        ESP_LOGW(TAG, "TEST: injected AVRCP release submit failure (cmd=0x%02x, %u left)",
                 command, pending - 1U);
        return ESP_FAIL;
    }
#endif
    return esp_avrc_ct_send_passthrough_cmd(label, command, BRIDGE_KEY_RELEASED);
}

static bool tap_send(void *context, uint8_t label, uint8_t command, uint8_t state)
{
    (void)context;
    esp_err_t result = state == BRIDGE_KEY_STATE_RELEASED
                           ? submit_tap_release(label, command)
                           : esp_avrc_ct_send_passthrough_cmd(label, command, BRIDGE_KEY_PRESSED);
    return result == ESP_OK;
}

bool s31_bt_car_play_dropped(uint8_t command)
{
    uint32_t packed = atomic_load_explicit(&s_car_play_guard, memory_order_acquire);
    car_play_guard_result_t result;
    do {
        result = car_play_guard_key(packed, command == ESP_AVRC_PT_CMD_PLAY, now_ms());
        /* A call or session that ends meanwhile re-arms the guard: decide again on its state. */
    } while (result.next != packed &&
             !atomic_compare_exchange_weak_explicit(&s_car_play_guard, &packed, result.next,
                                                    memory_order_acq_rel, memory_order_acquire));
    if (!result.drop) {
        return false;
    }
    uint32_t press = car_play_guard_drops(packed) + 1U;
    ESP_LOGI(TAG, "CARBTN Play dropped (the car's press %lu of %u; the music was off before the "
                  "last call or session; %lu ms after %s)",
             (unsigned long)press, CAR_PLAY_GUARD_PRESSES, (unsigned long)result.age_ms,
             press == 1U ? "its end" : "the car's previous press");
    return true;
}

esp_err_t s31_bt_send_avrcp(uint8_t command, uint8_t key_state, uint32_t origin)
{
    if (!s31_bt_avrcp_command_supported(command) || key_state > BRIDGE_KEY_TAP) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_load_explicit(&s_avrcp_connected, memory_order_acquire)) {
        atomic_store_explicit(&s_tap_reset_requested, true, memory_order_release);
        atomic_store_explicit(&s_tap_release_pending, false, memory_order_release);
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_avrcp_lock, pdMS_TO_TICKS(200U)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (atomic_exchange_explicit(&s_tap_reset_requested, false, memory_order_acq_rel)) {
        bridge_tap_reset(&s_tap);
    }
    esp_err_t result;
    if (key_state == BRIDGE_KEY_TAP) {
        uint32_t stale_sent = s_tap.stale_releases_sent;
        uint32_t stale_dropped = s_tap.stale_releases_dropped;
        s_tap.next_label = s_next_transaction_label;
        bridge_tap_result_t tap = bridge_tap_submit(&s_tap, command, origin, tap_send, NULL);
        s_next_transaction_label = s_tap.next_label;
        atomic_store_explicit(&s_tap_release_pending, s_tap.release_pending,
                              memory_order_release);
        if (s_tap.stale_releases_dropped != stale_dropped) {
            ESP_LOGW(TAG, "dropped a stale AVRCP release (submit failed) for a new key");
        } else if (s_tap.stale_releases_sent != stale_sent) {
            ESP_LOGI(TAG, "released a stale AVRCP key before a new tap");
        }
        result = tap == BRIDGE_TAP_OK ? ESP_OK : ESP_FAIL;
    } else {
        uint8_t label;
        if (key_state == BRIDGE_KEY_PRESSED) {
            label = s_next_transaction_label++ & 0x0fU;
            s_key_transaction_label[command] = label;
        } else {
            label = s_key_transaction_label[command];
        }
        result = esp_avrc_ct_send_passthrough_cmd(label, command, key_state);
    }
    xSemaphoreGive(s_avrcp_lock);
    return result;
}

bool s31_bt_phone_connected(void)
{
    return atomic_load_explicit(&s_a2dp_connection_state, memory_order_acquire) ==
               ESP_A2D_CONNECTION_STATE_CONNECTED ||
           atomic_load_explicit(&s_hfp_service_state, memory_order_acquire) ==
               ESP_HF_CLIENT_CONNECTION_STATE_SLC_CONNECTED;
}

void s31_bt_get_status(s31_bt_status_t *status)
{
    if (status == NULL) {
        return;
    }
    status->hfp_service_state = atomic_load_explicit(&s_hfp_service_state, memory_order_acquire);
    status->a2dp_connection_state =
        atomic_load_explicit(&s_a2dp_connection_state, memory_order_acquire);
    status->a2dp_rx_packets =
        (uint32_t)atomic_load_explicit(&s_a2dp_rx_packets, memory_order_relaxed);
    status->a2dp_rx_bytes = (uint32_t)atomic_load_explicit(&s_a2dp_rx_bytes, memory_order_relaxed);
    status->hfp_audio_connected = atomic_load(&s_hfp_audio_connected);
    status->recycles = atomic_load_explicit(&s_bt_recycles, memory_order_relaxed);
    status->lmp_to = atomic_load_explicit(&s_lmp_timeouts, memory_order_relaxed);
    status->frozen_rst = atomic_load_explicit(&s_frozen_resets, memory_order_relaxed);
    status->sco_in = atomic_load_explicit(&s_sco_in_n, memory_order_relaxed);
    status->sco_in_len = atomic_load_explicit(&s_sco_in_len, memory_order_relaxed);
    status->sco_out = atomic_load_explicit(&s_sco_out_n, memory_order_relaxed);
    status->sco_out_len = atomic_load_explicit(&s_sco_out_len, memory_order_relaxed);
    status->sco_fix = s31_hfp_sco_fix_count();
    status->conn_exists = larkbridge_conn_exists_count();
    status->avrcp_connected = atomic_load(&s_avrcp_connected);
    status->hfp_profile_ready = atomic_load(&s_hfp_profile_ready);
    status->a2dp_profile_ready = atomic_load(&s_a2dp_profile_ready);
    status->peer_bound = upstream_snapshot(status->peer);
    portENTER_CRITICAL(&s_disconn_mux);
    status->intentional_disconn_count = s_disconn.strike_count;
    status->reconnect_suppressed = s_disconn.suppressed;
    portEXIT_CRITICAL(&s_disconn_mux);
}

#if CONFIG_LARKBRIDGE_TEST_IMAGE
static uint32_t s_test_origin = 0x7e570000U;

bool s31_bt_test_fault(const char *kind)
{
    uint8_t command;
    if (strcmp(kind, "avrcp_relfail") == 0) {
        /* The output retries a reliable AVRCP packet up to five times. */
        atomic_store_explicit(&s_test_release_failures, 5U, memory_order_release);
        ESP_LOGW(TAG, "TEST: next 5 AVRCP release submissions will fail");
        return true;
    } else if (strcmp(kind, "avrcp_next") == 0) {
        /* The next test tap is a new car tap; without this, taps repeat as retries. */
        ++s_test_origin;
        return true;
    } else if (strcmp(kind, "bt_recycle") == 0) {
        atomic_store_explicit(&s_test_recycle_requested, true, memory_order_release);
        ESP_LOGW(TAG, "TEST: requested local BT stack recycle");
        return true;
    } else if (strcmp(kind, "frozen_check") == 0) {
        /* Runs the frozen-link check now; a live phone answers it. */
        atomic_store_explicit(&s_at_unanswered, true, memory_order_release);
        ESP_LOGW(TAG, "TEST: frozen-link check requested");
        return true;
    } else if (strcmp(kind, "frozen_link") == 0) {
        /* Same, but the phone's answer is ignored: exercises the restart and reconnect. */
        atomic_store_explicit(&s_test_probe_deaf, true, memory_order_release);
        atomic_store_explicit(&s_at_unanswered, true, memory_order_release);
        ESP_LOGW(TAG, "TEST: frozen phone link simulated (the next check goes unanswered)");
        return true;
    } else if (strcmp(kind, "lmp_drop") == 0) {
        /* As if the phone link had just dropped with 0x22: exercises the restart that follows. */
        atomic_store_explicit(&s_lmp_drop_playing, meta_phone_playing(), memory_order_relaxed);
        atomic_store_explicit(&s_lmp_drop_call, s_call_present || s_call_setup,
                              memory_order_relaxed);
        /* A real drop takes hands-free down with it, which clears the call flags before the
         * restart decides; do the same so a drop during a call is tested as it happens. */
        s_call_present = false;
        s_call_setup = false;
        atomic_store_explicit(&s_lmp_drop_restart, true, memory_order_release);
        ESP_LOGW(TAG, "TEST: phone link drop with 0x22 simulated");
        return true;
    } else if (strcmp(kind, "a2dp_open_fail") == 0) {
        /* As if A2DP opens had failed after the media config enough times in a row (A2DP
         * counts as down for the check until the restart). */
        atomic_store_explicit(&s_test_a2dp_fail, true, memory_order_release);
        atomic_store_explicit(&s_a2dp_open_fails, S31_A2DP_OPEN_FAIL_RESTART,
                              memory_order_release);
        ESP_LOGW(TAG, "TEST: %u A2DP open failures simulated", (unsigned)S31_A2DP_OPEN_FAIL_RESTART);
        return true;
    } else if (strcmp(kind, "frozen_calls") == 0) {
        /* A link frozen at a ring: a wheel hang-up times out, the check goes unanswered, and
         * the S31 restarts (which clears this). */
        atomic_store_explicit(&s_test_frozen_calls, true, memory_order_release);
        ESP_LOGW(TAG, "TEST: phone link frozen for call commands until the restart");
        return true;
    } else if (strcmp(kind, "journal_stall") == 0) {
        /* Next journal/plan start simulates an LMP freeze on eSCO setup (live, no SCO, probe deaf). */
        atomic_store_explicit(&s_test_journal_stall, true, memory_order_release);
        ESP_LOGW(TAG, "TEST: next journal/plan start will simulate a frozen eSCO setup");
        return true;
    } else if (strcmp(kind, "conn_exists") == 0) {
        /* Same as a full page of 0x0b; recycles only if no profile is really up. */
        larkbridge_conn_exists_inject(S31_BT_CONN_EXISTS_RECYCLE);
        ESP_LOGW(TAG, "TEST: injected %u connection-exists page results",
                 (unsigned int)S31_BT_CONN_EXISTS_RECYCLE);
        return true;
    } else if (strcmp(kind, "hfp_hold") == 0) {
        esp_bd_addr_t peer;
        atomic_store_explicit(&s_test_hfp_hold, true, memory_order_release);
        atomic_store(&s_test_hfp_refused, 0U);
        if (upstream_snapshot(peer)) {
            esp_err_t result = esp_hf_client_disconnect(peer);
            ESP_LOGW(TAG, "TEST: HFP hold on; disconnect %s", esp_err_to_name(result));
        }
        return true;
    } else if (strcmp(kind, "beep") == 0) {
        s31_audio_router_beep(S31_ALERT_BEEP_HZ, S31_ALERT_BEEP_MS);
        ESP_LOGW(TAG, "TEST: alert beep");
        return true;
    } else if (strcmp(kind, "assist_media") == 0 || strcmp(kind, "assist_media_off") == 0) {
        bool on = kind[12] == '\0';
        atomic_store_explicit(&s_test_assist_media, on, memory_order_release);
        ESP_LOGW(TAG, "TEST: the assistant's answer goes to %s", on ? "media (AT+BVRA=0 once it "
                                                                      "has the question)"
                                                                    : "the call");
        return true;
    } else if (strcmp(kind, "mic_off") == 0 || strcmp(kind, "mic_on") == 0 ||
               strcmp(kind, "mic_auto") == 0) {
        s31_presence_test_force_mic(kind[5] == 'f' ? 0 : kind[5] == 'n' ? 1 : -1);
        return true;
    } else if (strcmp(kind, "hfp_release") == 0) {
        atomic_store_explicit(&s_test_hfp_hold, false, memory_order_release);
        ESP_LOGW(TAG, "TEST: HFP hold off after %u refused phone SLCs",
                 atomic_load(&s_test_hfp_refused));
        return true;
    } else if (strcmp(kind, "panic") == 0) {
        /* Reproduces a crash reboot (e.g. the controller sniff assert) for H-tests. */
        ESP_LOGW(TAG, "TEST: forced panic");
        abort();
    } else if (strncmp(kind, "xapl:", 5) == 0) {
        /* Phone-action channel probe: AT+XAPL=<text>,0 to the phone. Android passes vendor
         * AT commands on to apps (VENDOR_SPECIFIC_HEADSET_EVENT); this checks what arrives. */
        char text[64];
        (void)snprintf(text, sizeof(text), "%s", kind + 5);
        esp_err_t result = esp_hf_client_send_xapl(text, 0U);
        ESP_LOGW(TAG, "TEST: AT+XAPL=%s,0 sent: %s", text, esp_err_to_name(result));
        return true;
    } else if (strncmp(kind, "accev:", 6) == 0) {
        /* Same, with AT+IPHONEACCEV battery level 0-9 (Android shows it as the battery). */
        unsigned level = (unsigned)strtoul(kind + 6, NULL, 10);
        esp_err_t result = esp_hf_client_send_iphoneaccev(level > 9U ? 9U : level, false);
        ESP_LOGW(TAG, "TEST: AT+IPHONEACCEV level %u sent: %s", level, esp_err_to_name(result));
        return true;
    } else if (strcmp(kind, "avrcp_tap_stop") == 0) {
        command = ESP_AVRC_PT_CMD_STOP;
    } else if (strcmp(kind, "avrcp_tap_pause") == 0) {
        command = ESP_AVRC_PT_CMD_PAUSE;
    } else {
        return false;
    }
    /* Same entry point the UART AVRCP handler uses for a car tap. */
    esp_err_t result = s31_bt_send_avrcp(command, BRIDGE_KEY_TAP, s_test_origin);
    ESP_LOGI(TAG, "TEST: avrcp tap cmd=0x%02x result=%s release_pending=%d", command,
             esp_err_to_name(result),
             (int)atomic_load_explicit(&s_tap_release_pending, memory_order_acquire));
    return true;
}
#endif
