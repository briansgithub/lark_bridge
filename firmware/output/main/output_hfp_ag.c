#include "output_hfp_ag.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_hf_ag_api.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "output_bluetooth.h"
#include "output_bt_role.h"
#include "output_call_audio.h"
#include "output_control.h"
#include "output_fake_call.h"
#include "output_peer_store.h"
#include "sdkconfig.h"

static const char *TAG = "output_hfp_ag";

/* No CALL_STATE for this long (the S31 sends one every 2 s): the car's call ends. */
#define PHONE_STATE_STALE_MS 7000U
/* ATD/BLDN wait this long for the phone's answer before the car gets ERROR. */
#define DIAL_ANSWER_TIMEOUT_MS 4000U
/* Least time between two call-state changes shown to the car. */
#define CAR_INDICATOR_GAP_MS 100U
/* A forwarded call whose car SCO is not up: ask the car again this often, this many times. */
#define CAR_SCO_RETRY_MS 3000U
#define CAR_SCO_TRIES 3U

static bool s_enabled = true;
static atomic_bool s_call_fwd;
static atomic_bool s_slc_up;
static atomic_bool s_initialized;
static portMUX_TYPE s_peer_mux = portMUX_INITIALIZER_UNLOCKED;
static esp_bd_addr_t s_slc_peer;

/* The call the car is shown: a fake one (probe) or the phone's (forwarding). */
static portMUX_TYPE s_car_mux = portMUX_INITIALIZER_UNLOCKED;
static fake_call_state_t s_car = FAKE_CALL_IDLE;
static bool s_car_incoming;
static bool s_car_voice;
static char s_car_number[BRIDGE_CALL_NUMBER_MAX + 1U];
/* A second call on top of the car's active call (forwarding): the phone's
 * callsetup (a second outgoing call, or a waiting one) and callheld while its
 * call indicator is 1. Zero whenever s_car is not FAKE_CALL_ACTIVE. */
static uint8_t s_car_setup2;
static uint8_t s_car_held;
/* The phone's callsetup left over from the call that just became active (see
 * fake_call_second_setup): hidden from the car until the phone clears it. */
static bool s_car_setup_stale;

/* Forwarding bookkeeping, also under s_car_mux. */
static bool s_phone_valid;
static uint32_t s_phone_at_ms;
static bool s_dial_pending;
static uint8_t s_dial_id;
static uint32_t s_dial_deadline_ms;
static uint8_t s_next_id = 1U;
static _Atomic uint32_t s_fwd_sent;
static _Atomic uint32_t s_fwd_failed;

/* The car's call audio link (SCO). Held open during a forwarded call: the CR-V
 * shows "Handset Mode" without it (docs/plan-car-call-audio.md). */
static atomic_bool s_sco_up;
static uint32_t s_sco_try_ms;  /* control task only */
static uint32_t s_sco_tries;   /* control task only */
static uint32_t s_sco_drop_ms; /* control task only */
static uint32_t s_role_asks;   /* control task only: central requests during this call */
static uint32_t s_role_read_ms; /* control task only */
static bool s_sco_seen;        /* control task only: SCO was up during this call */

/* Voice journal (car voice tag 555-0100; bridge_call.h, docs/plan-voice-journal.md). The car is
 * shown a call of its own, whatever call_fwd says: OK to the ATD, dialing, alerting, then active
 * JOURNAL_ACTIVE_AFTER_MS later (the order the 12-11 car spike held for 3.5 min), with the car's
 * SCO kept open, which the CR-V needs (no SCO = "Handset Mode", and its hang-up sends nothing).
 * The car's mic reaches the S31 through that SCO. The car's hang-up (CHUP) ends it. All under
 * s_car_mux. */
#define JOURNAL_ACTIVE_AFTER_MS 2500U
#define JOURNAL_READY_TIMEOUT_MS 30000U /* the S31's OK (the phone has the start) by then */
#define JOURNAL_FAIL_END_MS 1500U       /* after a failure: let the S31's low beep play first */
#define JOURNAL_MAX_MS (10U * 60U * 1000U)
static bool s_journal;
static bool s_journal_ready;    /* the S31 reported the phone has the start */
static bool s_journal_shown;    /* the car's call went active */
static uint8_t s_journal_id;
static uint32_t s_journal_start_ms;
static uint32_t s_journal_end_at_ms; /* 0, or end the session then (a failure) */
static const char *s_journal_end_why;
static char s_journal_number[BRIDGE_CALL_NUMBER_MAX + 1U];

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void output_hfp_ag_load_setting(void)
{
    uint8_t value = 1U;
    if (output_peer_store_load_u8("hfp_ag", &value) == ESP_OK) {
        s_enabled = value != 0U;
    }
    value = 0U;
    (void)output_peer_store_load_u8("call_fwd", &value);
    atomic_store(&s_call_fwd, value != 0U);
}

bool output_hfp_ag_enabled(void)
{
    return s_enabled;
}

bool output_hfp_ag_call_fwd(void)
{
    return atomic_load(&s_call_fwd);
}

bool output_hfp_ag_slc_up(void)
{
    return atomic_load_explicit(&s_slc_up, memory_order_acquire);
}

static bool slc_peer(esp_bd_addr_t peer)
{
    if (!output_hfp_ag_slc_up()) {
        return false;
    }
    portENTER_CRITICAL(&s_peer_mux);
    memcpy(peer, s_slc_peer, sizeof(esp_bd_addr_t));
    portEXIT_CRITICAL(&s_peer_mux);
    return true;
}

static void respond_error(esp_bd_addr_t address)
{
    (void)esp_hf_ag_cmee_send(address, ESP_HF_AT_RESPONSE_CODE_ERR, ESP_HF_CME_AG_FAILURE);
}

static void respond_ok(esp_bd_addr_t address)
{
    (void)esp_hf_ag_cmee_send(address, ESP_HF_AT_RESPONSE_CODE_OK, ESP_HF_CME_AG_FAILURE);
}

/* Answer a dial the car is waiting on, if the car is still connected. */
static void respond_dial(bool ok, const char *why)
{
    esp_bd_addr_t peer;
    bool linked = slc_peer(peer);
    if (linked) {
        if (ok) {
            respond_ok(peer);
        } else {
            respond_error(peer);
        }
    }
    ESP_LOGI(TAG, "CALLFWD dial answered %s to the car (%s)%s", ok ? "OK" : "ERROR", why,
             linked ? "" : ", car gone");
}

/* Every command the car sends is logged as "CARBTN hfp ..." so a drive log shows
 * which button sends what (tools/car_buttons.py lists them). Dialled numbers are
 * masked to their last two digits. */
static void log_dial(const esp_hf_cb_param_t *param)
{
    const char *num = param->out_call.num_or_loc;
    if (num == NULL) {
        ESP_LOGI(TAG, "CARBTN hfp BLDN (redial last number)");
        return;
    }
    size_t len = strlen(num);
    ESP_LOGI(TAG, "CARBTN hfp ATD type=%s len=%u last2=%s",
             param->out_call.type == ESP_HF_DIAL_MEM    ? "memory"
             : param->out_call.type == ESP_HF_DIAL_VOIP ? "voip"
                                                         : "number",
             (unsigned)len, len >= 2U ? num + len - 2U : num);
}

static fake_call_state_t car_get(bool *incoming)
{
    portENTER_CRITICAL(&s_car_mux);
    fake_call_state_t state = s_car;
    if (incoming != NULL) {
        *incoming = s_car_incoming;
    }
    portEXIT_CRITICAL(&s_car_mux);
    return state;
}

static void journal_end(const char *why, bool tell_phone);

static bool journal_active(void)
{
    portENTER_CRITICAL(&s_car_mux);
    bool on = s_journal;
    portEXIT_CRITICAL(&s_car_mux);
    return on;
}

/* Forwarding or a journal shows the car a call: its SCO carries the call audio. */
static bool car_wants_sco(void)
{
    if (journal_active()) {
        return true;
    }
    return output_hfp_ag_call_fwd() && car_get(NULL) != FAKE_CALL_IDLE;
}

#if CONFIG_LARKBRIDGE_TEST_IMAGE
static atomic_bool s_sco_keep;
#endif
/* What a phone-action dial (555-01NN) answers the car: ERROR (default, no call ever starts)
 * or OK (test images: `fault action_reply_ok`, to see how the car shows it). */
static atomic_bool s_action_reply_ok;

static bool sco_keep(void)
{
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    if (atomic_load(&s_sco_keep)) {
        return true;
    }
#endif
    return car_wants_sco();
}

/* Idle or an outgoing call that is not answered yet. */
static bool car_setup_only(fake_call_state_t state)
{
    return state == FAKE_CALL_IDLE || state == FAKE_CALL_DIALING || state == FAKE_CALL_ALERTING;
}

/* Orders the car's call changes against the stack's answers to AT+CLCC and
 * AT+CIND?. Both are queued to the stack from different tasks: without this, a
 * CLCC answer built from "alerting" went out after the +CIEV: 2,0 that ended the
 * call, and the rig re-created the call from it (btmon, 2 of 12 dials). The wait
 * is bounded so that a full stack queue cannot deadlock the two tasks. */
static SemaphoreHandle_t s_car_lock;
static StaticSemaphore_t s_car_lock_buf;

static bool car_lock(void)
{
    return s_car_lock != NULL && xSemaphoreTake(s_car_lock, pdMS_TO_TICKS(500)) == pdTRUE;
}

static void car_unlock(bool held)
{
    if (held) {
        xSemaphoreGive(s_car_lock);
    }
}

/* Space indicator changes like a phone does. A burst (+CIEV callsetup, call,
 * callsetup within 2 ms) left the rig's hands-free unit ignoring calls until
 * it restarted (btmon, soak 3); a car's stack may be as fragile. */
static uint32_t s_car_last_ind_ms;

static void car_indicator_gap(void)
{
    uint32_t since = now_ms() - s_car_last_ind_ms;
    if (since < CAR_INDICATOR_GAP_MS) {
        vTaskDelay(pdMS_TO_TICKS(CAR_INDICATOR_GAP_MS - since));
    }
}

/* One spaced +CIEV for the second-call overlay, ordered against CLCC/CIND answers. */
static void car_second_ciev(esp_hf_ciev_report_type_t type, uint8_t value, const char *what,
                            const char *cause)
{
    esp_bd_addr_t peer;
    if (!slc_peer(peer)) {
        return;
    }
    car_indicator_gap();
    bool held = car_lock();
    esp_err_t error = esp_hf_ag_ciev_report(peer, type, value);
    s_car_last_ind_ms = now_ms();
    car_unlock(held);
    ESP_LOGW(TAG, "CARCALL second call: %s=%u (%s): %s", what, (unsigned)value, cause,
             esp_err_to_name(error));
}

/* Show the phone's second call (callsetup while call=1) and callheld to the car. */
static void car_second_update(uint8_t setup2, uint8_t held_ind, const char *cause)
{
    portENTER_CRITICAL(&s_car_mux);
    bool active = s_car == FAKE_CALL_ACTIVE;
    uint8_t old_setup = s_car_setup2;
    uint8_t old_held = s_car_held;
    if (active) {
        s_car_setup2 = setup2;
        s_car_held = held_ind;
    }
    portEXIT_CRITICAL(&s_car_mux);
    if (!active) {
        return;
    }
    /* A phone reports a new call's setup before it holds the first one, and ends
     * the setup before it releases the hold (Pixel 9 Pro, case D). */
    if (setup2 != old_setup) {
        car_second_ciev(ESP_HF_IND_TYPE_CALLSETUP, setup2, "callsetup", cause);
    }
    if (held_ind != old_held) {
        car_second_ciev(ESP_HF_IND_TYPE_CALLHELD, held_ind, "callheld", cause);
    }
}

/* The car's active call is ending: close the overlay first, so no second call
 * or hold is left on the car (a car keeps a dialing call it was never told ended). */
static void car_second_clear(const char *cause)
{
    portENTER_CRITICAL(&s_car_mux);
    uint8_t old_setup = s_car_setup2;
    uint8_t old_held = s_car_held;
    s_car_setup2 = 0U;
    s_car_held = 0U;
    s_car_setup_stale = false;
    portEXIT_CRITICAL(&s_car_mux);
    if (old_setup != 0U) {
        car_second_ciev(ESP_HF_IND_TYPE_CALLSETUP, 0U, "callsetup", cause);
    }
    if (old_held != 0U) {
        car_second_ciev(ESP_HF_IND_TYPE_CALLHELD, 0U, "callheld", cause);
    }
}

/* Move the car's call to `next` and send the indicators a phone would. With no
 * hands-free link the state is only stored: the car reads it with AT+CIND? when
 * it connects. `number` may be NULL or empty. */
static void car_set(fake_call_state_t next, bool incoming, const char *number, const char *cause)
{
    char digits[BRIDGE_CALL_NUMBER_MAX + 1U] = {0};
    if (number != NULL) {
        snprintf(digits, sizeof(digits), "%s", number);
    }
    esp_bd_addr_t peer;
    bool linked = slc_peer(peer);
    if (next != FAKE_CALL_ACTIVE) {
        car_second_clear(cause);
    }
    if (linked) {
        car_indicator_gap();
    }
    bool held = car_lock();
    portENTER_CRITICAL(&s_car_mux);
    fake_call_state_t prev = s_car;
    s_car = next;
    s_car_incoming = incoming;
    memcpy(s_car_number, digits, sizeof(s_car_number));
    portEXIT_CRITICAL(&s_car_mux);
    if (!linked) {
        car_unlock(held);
        ESP_LOGW(TAG, "CARCALL %s -> %s (%s): no car link, stored", fake_call_state_name(prev),
                 fake_call_state_name(next), cause);
        return;
    }
    s_car_last_ind_ms = now_ms();
    fake_call_ind_t ind = fake_call_indicators(next, incoming);
    esp_hf_call_status_t call = ind.call ? ESP_HF_CALL_STATUS_CALL_IN_PROGRESS
                                         : ESP_HF_CALL_STATUS_NO_CALLS;
    esp_hf_call_setup_status_t setup = (esp_hf_call_setup_status_t)ind.callsetup;
    char *shown = digits[0] != '\0' ? digits : NULL;
    esp_err_t error;
    if (car_setup_only(prev) && car_setup_only(next)) {
        /* An outgoing call that is not (yet) answered: send only +CIEV callsetup.
         * The stack's call API opens SCO for every outgoing call; this bridge drops
         * that SCO, and when the setup then ended during the SCO teardown the stack
         * held back +CIEV: 2,0 until the SCO closed, which at times was never (car
         * left "alerting") or 20 s later (btmon, soak 4: 5 of 25 dials). Once the
         * call is answered, the call API below takes over (it sends call=1 and
         * callsetup=0 itself). */
        error = esp_hf_ag_ciev_report(peer, ESP_HF_IND_TYPE_CALLSETUP, ind.callsetup);
    } else if (next == FAKE_CALL_IDLE) {
        error = esp_hf_ag_end_call(peer, 0, 0, call, setup, NULL, ESP_HF_CALL_ADDR_TYPE_UNKNOWN);
    } else if (next == FAKE_CALL_DIALING || next == FAKE_CALL_ALERTING) {
        error = esp_hf_ag_out_call(peer, ind.num_active, 0, call, setup, shown,
                                   ESP_HF_CALL_ADDR_TYPE_UNKNOWN);
    } else {
        error = esp_hf_ag_answer_call(peer, ind.num_active, 0, call, setup,
                                      next == FAKE_CALL_INCOMING ? shown : NULL,
                                      ESP_HF_CALL_ADDR_TYPE_UNKNOWN);
    }
    car_unlock(held);
    ESP_LOGW(TAG, "CARCALL %s -> %s (%s): %s%s", fake_call_state_name(prev),
             fake_call_state_name(next), cause, esp_err_to_name(error),
             held ? "" : " (unordered: lock timeout)");
}

/* The car's hands-free link dropped: forget the shown call, so the next
 * connection starts clean (forwarding re-sends the phone's call on the next
 * CALL_STATE; a stale probe call would be a phantom). */
static void car_forget(void)
{
    portENTER_CRITICAL(&s_car_mux);
    fake_call_state_t prev = s_car;
    s_car = FAKE_CALL_IDLE;
    s_car_voice = false;
    s_car_setup2 = 0U;
    s_car_held = 0U;
    s_car_setup_stale = false;
    portEXIT_CRITICAL(&s_car_mux);
    if (prev != FAKE_CALL_IDLE) {
        ESP_LOGW(TAG, "CARCALL %s -> idle (car link dropped)", fake_call_state_name(prev));
    }
    journal_end("the car's hands-free link dropped", true);
}

/* ---- Call forwarding */

/* Queue one car command for the phone. False: not sent (no link, the S31 lacks
 * call control, or a bad argument); the caller answers the car itself. */
static bool forward(uint8_t kind, const char *arg, uint8_t *id_out)
{
    bridge_call_command_t command;
    memset(&command, 0, sizeof(command));
    portENTER_CRITICAL(&s_car_mux);
    command.id = s_next_id;
    s_next_id = s_next_id >= 199U ? 1U : (uint8_t)(s_next_id + 1U); /* 200+ are S31 test ids */
    portEXIT_CRITICAL(&s_car_mux);
    command.kind = kind;
    if (arg != NULL) {
        snprintf(command.arg, sizeof(command.arg), "%s", arg);
    }
    char masked[32];
    bridge_call_mask(command.arg, masked, sizeof(masked));
    bool sent = output_control_send_call(&command);
    if (sent) {
        atomic_fetch_add(&s_fwd_sent, 1U);
    } else {
        atomic_fetch_add(&s_fwd_failed, 1U);
    }
    ESP_LOGI(TAG, "CALLFWD tx id=%u %s%s%s -> %s", command.id, bridge_call_cmd_name(kind),
             command.arg[0] != '\0' ? " " : "", command.arg[0] != '\0' ? masked : "",
             sent ? "queued" : "NOT SENT (no S31 link or no call control)");
    if (id_out != NULL) {
        *id_out = command.id;
    }
    return sent;
}

/* ATD / BLDN: the car waits for OK or ERROR until the phone has answered. */
static void forward_dial(uint8_t kind, const char *number)
{
    portENTER_CRITICAL(&s_car_mux);
    bool busy = s_dial_pending;
    portEXIT_CRITICAL(&s_car_mux);
    if (busy) {
        respond_dial(false, "a dial is already waiting");
        return;
    }
    if (kind == BRIDGE_CALL_CMD_DIAL && !bridge_call_number_valid(number)) {
        atomic_fetch_add(&s_fwd_failed, 1U);
        respond_dial(false, "not a dial string");
        return;
    }
    uint8_t id = 0U;
    if (!forward(kind, number, &id)) {
        respond_dial(false, "not sent");
        return;
    }
    portENTER_CRITICAL(&s_car_mux);
    s_dial_pending = true;
    s_dial_id = id;
    s_dial_deadline_ms = now_ms() + DIAL_ANSWER_TIMEOUT_MS;
    portEXIT_CRITICAL(&s_car_mux);
}

/* Ends the waiting dial with `id`, if any. True when it was waiting. */
static bool take_dial(uint8_t id)
{
    portENTER_CRITICAL(&s_car_mux);
    bool match = s_dial_pending && s_dial_id == id;
    if (match) {
        s_dial_pending = false;
    }
    portEXIT_CRITICAL(&s_car_mux);
    return match;
}

/* ---- Voice journal session */

static void journal_send(int action, uint8_t *id_out)
{
    char arg[4];
    (void)snprintf(arg, sizeof(arg), "%d", action);
    bool sent = forward(BRIDGE_CALL_CMD_ACTION, arg, id_out);
    if (!sent && id_out != NULL) {
        *id_out = 0U;
    }
}

/* Ends the session: the car's call goes idle (its SCO then closes, sco_keep() is false), and
 * with tell_phone the S31 gets the end for the phone (the app stops recording). Any context. */
static void journal_end(const char *why, bool tell_phone)
{
    portENTER_CRITICAL(&s_car_mux);
    bool was = s_journal;
    s_journal = false;
    s_journal_end_at_ms = 0U;
    uint32_t began = s_journal_start_ms;
    portEXIT_CRITICAL(&s_car_mux);
    if (!was) {
        return;
    }
    if (car_get(NULL) != FAKE_CALL_IDLE) {
        car_set(FAKE_CALL_IDLE, false, NULL, why);
    }
    if (tell_phone) {
        journal_send(BRIDGE_ACTION_JOURNAL_END, NULL);
    }
    ESP_LOGI(TAG, "JOURNAL end after %lu s: %s%s", (unsigned long)((now_ms() - began) / 1000U), why,
             tell_phone ? " (end sent to the S31)" : "");
}

/* A failure reported by the S31 (or none in time): end shortly, so its low beep reaches the car. */
static void journal_fail_soon(const char *why)
{
    portENTER_CRITICAL(&s_car_mux);
    bool on = s_journal && s_journal_end_at_ms == 0U;
    if (on) {
        s_journal_end_at_ms = (now_ms() + JOURNAL_FAIL_END_MS) | 1U;
        s_journal_end_why = why;
    }
    portEXIT_CRITICAL(&s_car_mux);
    if (on) {
        ESP_LOGW(TAG, "JOURNAL failed: %s; the car's call ends in %u ms", why, JOURNAL_FAIL_END_MS);
    }
}

/* The car dialled the journal tag or the Plan tag (action: the start sent to the S31). */
static void on_car_journal(const char *number, int action)
{
    esp_bd_addr_t peer;
    if (!slc_peer(peer)) {
        return;
    }
    if (journal_active() || car_get(NULL) != FAKE_CALL_IDLE) {
        respond_dial(false, "journal: a call is already shown");
        return;
    }
    portENTER_CRITICAL(&s_car_mux);
    s_journal = true;
    s_journal_ready = false;
    s_journal_shown = false;
    s_journal_id = 0U;
    s_journal_start_ms = now_ms();
    s_journal_end_at_ms = 0U;
    snprintf(s_journal_number, sizeof(s_journal_number), "%s", number != NULL ? number : "");
    portEXIT_CRITICAL(&s_car_mux);
    respond_dial(true, action == BRIDGE_ACTION_PLAN     ? "voice plan"
                       : action == BRIDGE_ACTION_ASSIST ? "phone assistant"
                                                        : "voice journal");
    car_set(FAKE_CALL_DIALING, false, s_journal_number, "journal");
    car_set(FAKE_CALL_ALERTING, false, s_journal_number, "journal");
    uint8_t id = 0U;
    journal_send(action, &id);
    portENTER_CRITICAL(&s_car_mux);
    s_journal_id = id;
    portEXIT_CRITICAL(&s_car_mux);
    ESP_LOGI(TAG, "JOURNAL start (action %d, id=%u)%s", action, id,
             id != 0U ? "" : ": NOT sent (no S31 link)");
    if (id == 0U) {
        journal_fail_soon("no S31 link");
    }
}

/* Control task: show the call active, end on a failure, a silent S31 or the time limit. */
static void journal_tick(uint32_t now)
{
    portENTER_CRITICAL(&s_car_mux);
    bool on = s_journal;
    bool show = on && !s_journal_shown && now - s_journal_start_ms >= JOURNAL_ACTIVE_AFTER_MS &&
                s_journal_end_at_ms == 0U;
    if (show) {
        s_journal_shown = true;
    }
    bool fail_due = on && s_journal_end_at_ms != 0U && (int32_t)(now - s_journal_end_at_ms) >= 0;
    const char *why = s_journal_end_why;
    bool silent = on && !s_journal_ready && now - s_journal_start_ms >= JOURNAL_READY_TIMEOUT_MS;
    bool too_long = on && now - s_journal_start_ms >= JOURNAL_MAX_MS;
    portEXIT_CRITICAL(&s_car_mux);
    if (!on) {
        return;
    }
    if (show) {
        car_set(FAKE_CALL_ACTIVE, false, NULL, "journal");
    }
    if (fail_due) {
        journal_end(why != NULL ? why : "failed", true);
    } else if (silent) {
        journal_end("no word from the S31 that the phone has it", true);
    } else if (too_long) {
        journal_end("time limit", true);
    }
}

/* The S31's word on the session (CALL_RESULT for the start's id). True when it was the journal's. */
static bool journal_on_result(const bridge_call_result_t *result)
{
    portENTER_CRITICAL(&s_car_mux);
    bool mine = s_journal && s_journal_id != 0U && result->id == s_journal_id &&
                result->kind == BRIDGE_CALL_CMD_ACTION;
    bool ok = result->result == BRIDGE_CALL_RESULT_OK;
    if (mine && ok) {
        s_journal_ready = true;
    }
    portEXIT_CRITICAL(&s_car_mux);
    if (!mine) {
        return false;
    }
    if (ok) {
        ESP_LOGI(TAG, "JOURNAL the phone has the start (id=%u)", result->id);
    } else if (result->result == BRIDGE_CALL_RESULT_ENDED) {
        journal_end("the phone ended the session", false); /* the phone already ended its call */
    } else {
        journal_fail_soon(bridge_call_result_name(result->result));
    }
    return true;
}

/* A car command with forwarding on. ATA, CHUP, BVRA and VTS were already
 * answered OK by the stack; the phone's state then tells the car what happened. */
typedef enum { CAR_ATA, CAR_CHUP, CAR_DIAL, CAR_BLDN, CAR_BVRA, CAR_VTS } car_cmd_t;

static void forward_car_command(car_cmd_t cmd, const char *arg, int value)
{
    switch (cmd) {
    case CAR_ATA:
        (void)forward(BRIDGE_CALL_CMD_ANSWER, NULL, NULL);
        break;
    case CAR_CHUP:
        (void)forward(BRIDGE_CALL_CMD_HANGUP, NULL, NULL);
        break;
    case CAR_DIAL:
        forward_dial(BRIDGE_CALL_CMD_DIAL, arg);
        break;
    case CAR_BLDN:
        forward_dial(BRIDGE_CALL_CMD_REDIAL, NULL);
        break;
    case CAR_BVRA:
        (void)forward(value ? BRIDGE_CALL_CMD_VOICE_ON : BRIDGE_CALL_CMD_VOICE_OFF, NULL, NULL);
        break;
    case CAR_VTS: {
        char tone[2] = {arg != NULL ? arg[0] : '\0', '\0'};
        if (!bridge_call_dtmf_valid(tone)) {
            ESP_LOGW(TAG, "CALLFWD VTS ignored: not a tone");
            break;
        }
        (void)forward(BRIDGE_CALL_CMD_DTMF, tone, NULL);
        break;
    }
    }
}

void output_hfp_ag_on_call_ack(uint8_t id, uint8_t status)
{
    if (status == BRIDGE_ACK_OK) {
        ESP_LOGI(TAG, "CALLFWD ack id=%u ok (sent to the phone)", id);
        return;
    }
    atomic_fetch_add(&s_fwd_failed, 1U);
    const char *why = status == BRIDGE_ACK_NOT_READY     ? "no phone"
                      : status == BRIDGE_ACK_UNSUPPORTED ? "refused"
                      : status == OUTPUT_HFP_AG_ACK_LOST ? "no ACK"
                                                         : "invalid";
    ESP_LOGW(TAG, "CALLFWD ack id=%u FAILED: %s", id, why);
    if (take_dial(id)) {
        respond_dial(false, why);
    }
    portENTER_CRITICAL(&s_car_mux);
    bool journal_start = s_journal && s_journal_id == id;
    portEXIT_CRITICAL(&s_car_mux);
    if (journal_start) {
        journal_fail_soon(why);
    }
}

void output_hfp_ag_on_call_result(const bridge_call_result_t *result)
{
    bool ok = result->result == BRIDGE_CALL_RESULT_OK;
    if (!ok && result->result != BRIDGE_CALL_RESULT_ENDED) {
        atomic_fetch_add(&s_fwd_failed, 1U);
    }
    ESP_LOGI(TAG, "CALLFWD result id=%u %s -> %s cme=%u", result->id,
             bridge_call_cmd_name(result->kind), bridge_call_result_name(result->result),
             result->cme);
    if (journal_on_result(result)) {
        return;
    }
    if (take_dial(result->id)) {
        respond_dial(ok, bridge_call_result_name(result->result));
    }
}

void output_hfp_ag_on_call_state(const bridge_call_state_t *state)
{
    bool incoming = false;
    fake_call_state_t next =
        fake_call_from_phone(state->phone != 0U, state->call, state->callsetup, &incoming);
    portENTER_CRITICAL(&s_car_mux);
    s_phone_valid = true;
    s_phone_at_ms = now_ms();
    fake_call_state_t shown = s_car;
    bool shown_incoming = s_car_incoming;
    bool voice_change = s_car_voice != (state->voice != 0U);
    bool journal = s_journal;
    portEXIT_CRITICAL(&s_car_mux);
    if (journal) {
        /* The S31 hides the phone's journal call; a ringing call still shows and wins. */
        if (!(output_hfp_ag_call_fwd() && state->phone != 0U && state->callsetup == 1U)) {
            return;
        }
        journal_end("a phone call is ringing", true);
        shown = car_get(&shown_incoming);
    }
    if (!output_hfp_ag_call_fwd()) {
        return;
    }
    if (next != shown || (next == FAKE_CALL_INCOMING && !shown_incoming)) {
        /* A call that skipped call setup still shows "dialing" first, as phones do:
         * a car (the rig's PipeWire, at least) creates the call when callsetup
         * moves, and ignores a bare +CIEV call=1. VoIP apps can go straight to
         * active (soak iteration 12). */
        if (shown == FAKE_CALL_IDLE &&
            (next == FAKE_CALL_ALERTING || (next == FAKE_CALL_ACTIVE && !incoming))) {
            car_set(FAKE_CALL_DIALING, false, state->number, "phone");
        }
        car_set(next, incoming, state->number, "phone");
    }
    if (next == FAKE_CALL_ACTIVE) {
        portENTER_CRITICAL(&s_car_mux);
        int setup2 = fake_call_second_setup(shown != FAKE_CALL_ACTIVE, state->callsetup,
                                            &s_car_setup_stale);
        portEXIT_CRITICAL(&s_car_mux);
        car_second_update((uint8_t)setup2, state->held <= 2U ? state->held : 0U, "phone");
    }
    esp_bd_addr_t peer;
    if (voice_change && slc_peer(peer)) {
        esp_err_t error = esp_hf_ag_vra_control(
            peer, state->voice ? ESP_HF_VR_STATE_ENABLED : ESP_HF_VR_STATE_DISABLED);
        portENTER_CRITICAL(&s_car_mux);
        s_car_voice = state->voice != 0U;
        portEXIT_CRITICAL(&s_car_mux);
        ESP_LOGI(TAG, "CARCALL voice %s (phone): %s", state->voice ? "on" : "off",
                 esp_err_to_name(error));
    }
}

void output_hfp_ag_call_reset(const char *why)
{
    journal_end(why, false); /* the S31 link reset: no way to reach the phone now */
    portENTER_CRITICAL(&s_car_mux);
    s_phone_valid = false;
    bool dial = s_dial_pending;
    s_dial_pending = false;
    portEXIT_CRITICAL(&s_car_mux);
    if (dial) {
        respond_dial(false, why);
    }
    if (output_hfp_ag_call_fwd() && car_get(NULL) != FAKE_CALL_IDLE) {
        car_set(FAKE_CALL_IDLE, false, NULL, why);
    }
}

/* Control task: open the car's SCO for a forwarded active call if the stack did
 * not, and close one that outlived its call. A car that closes the SCO itself
 * during the call (a "use handset" button) is left alone. */
static void sco_tick(uint32_t now)
{
    esp_bd_addr_t peer;
    bool up = atomic_load_explicit(&s_sco_up, memory_order_acquire);
    bool active = (output_hfp_ag_call_fwd() || journal_active()) && car_get(NULL) == FAKE_CALL_ACTIVE;
    if ((uint32_t)(now - s_role_read_ms) >= 2000U && slc_peer(peer)) {
        s_role_read_ms = now;
        output_bt_role_refresh(peer);
    }
    if (!active) {
        s_sco_tries = 0U;
        s_role_asks = 0U;
        s_sco_seen = false;
        s_sco_try_ms = now;
    } else if (up) {
        s_sco_seen = true;
    } else if (!s_sco_seen && s_sco_tries < CAR_SCO_TRIES &&
               (uint32_t)(now - s_sco_try_ms) >= (s_sco_tries == 0U ? 1000U : CAR_SCO_RETRY_MS) &&
               slc_peer(peer)) {
        s_sco_try_ms = now;
        if (output_bt_role_get() == OUTPUT_BT_ROLE_PERIPHERAL && s_role_asks < 2U) {
            /* eSCO fails while the 32UE is the car's peripheral: ask for central, open next time. */
            s_role_asks++;
            output_bt_role_want_central(peer);
            ESP_LOGW(TAG, "CARCALL forwarded call without car SCO: 32UE is peripheral, central requested (%u)",
                     (unsigned)s_role_asks);
            return;
        }
        s_sco_tries++;
        esp_err_t error = esp_hf_ag_audio_connect(peer);
        ESP_LOGW(TAG, "CARCALL forwarded call without car SCO: open requested (%u/%u): %s",
                 (unsigned)s_sco_tries, (unsigned)CAR_SCO_TRIES, esp_err_to_name(error));
    }
    if (up && !sco_keep() && (uint32_t)(now - s_sco_drop_ms) >= 2000U && slc_peer(peer)) {
        s_sco_drop_ms = now;
        esp_err_t error = esp_hf_ag_audio_disconnect(peer);
        ESP_LOGI(TAG, "CARCALL car SCO with no call: close requested: %s", esp_err_to_name(error));
    }
}

void output_hfp_ag_call_tick(bool link_alive)
{
    uint32_t now = now_ms();
    portENTER_CRITICAL(&s_car_mux);
    bool dial_late = s_dial_pending && (int32_t)(now - s_dial_deadline_ms) >= 0;
    if (dial_late) {
        s_dial_pending = false;
    }
    bool stale = !link_alive || !s_phone_valid ||
                 (uint32_t)(now - s_phone_at_ms) > PHONE_STATE_STALE_MS;
    if (!link_alive) {
        s_phone_valid = false;
    }
    fake_call_state_t shown = s_car;
    portEXIT_CRITICAL(&s_car_mux);
    if (dial_late) {
        atomic_fetch_add(&s_fwd_failed, 1U);
        respond_dial(false, "no answer from the phone");
    }
    if (output_hfp_ag_call_fwd() && stale && shown != FAKE_CALL_IDLE && !journal_active()) {
        car_set(FAKE_CALL_IDLE, false, NULL, link_alive ? "phone state stale" : "S31 link down");
    }
    journal_tick(now);
    sco_tick(now);
}

esp_err_t output_hfp_ag_set_call_fwd(bool on)
{
    esp_err_t error = output_peer_store_save_u8("call_fwd", on ? 1U : 0U);
    if (error != ESP_OK) {
        return error;
    }
    bool was = atomic_exchange(&s_call_fwd, on);
    ESP_LOGI(TAG, "CALLFWD call forwarding %s", on ? "on" : "off");
    if (was && !on && car_get(NULL) != FAKE_CALL_IDLE && !journal_active()) {
        car_set(FAKE_CALL_IDLE, false, NULL, "call_fwd off");
    }
    return ESP_OK;
}

void output_hfp_ag_get_call_stats(output_hfp_ag_call_stats_t *stats)
{
    stats->fwd = output_hfp_ag_call_fwd();
    stats->car_state = fake_call_state_name(car_get(NULL));
    stats->sent = atomic_load(&s_fwd_sent);
    stats->failed = atomic_load(&s_fwd_failed);
}

#if CONFIG_LARKBRIDGE_TEST_IMAGE
/* Car call-button probe: play a phone with one fake call (see output_fake_call.h).
 * Laptop commands: fault call_in | call_out | call_active | call_end |
 * call_sco_keep | call_sco_drop | call_sco_open | call_hold | call_unhold.
 * The probe's calls are refused while forwarding is on (the phone owns the state). */
#define FAKE_CALL_NUMBER "5550100"
static atomic_bool s_hold_car;

bool output_hfp_ag_probe_holds_car(void)
{
    return atomic_load(&s_hold_car);
}

static bool fake_on_car(fake_call_car_cmd_t cmd, const char *cause)
{
    bool incoming = false;
    fake_call_state_t state = car_get(&incoming);
    fake_call_step_t step = fake_call_on_car(state, cmd);
    if (step.accept && step.next != state) {
        bool in = cmd == FAKE_CALL_CAR_DIAL ? false : incoming;
        car_set(step.next, in, FAKE_CALL_NUMBER, cause);
    }
    return step.accept;
}

bool output_hfp_ag_test_fault(const char *kind)
{
    if (strcmp(kind, "call_sco_keep") == 0 || strcmp(kind, "call_sco_drop") == 0) {
        atomic_store(&s_sco_keep, kind[9] == 'k');
        ESP_LOGW(TAG, "CARCALL car SCO will be %s", kind[9] == 'k' ? "kept" : "dropped");
        return true;
    }
    if (strcmp(kind, "call_hold") == 0 || strcmp(kind, "call_unhold") == 0) {
        atomic_store(&s_hold_car, kind[5] == 'h');
        ESP_LOGW(TAG, "CARCALL car %s without a phone", kind[5] == 'h' ? "kept" : "released as usual");
        return true;
    }
    if (strcmp(kind, "action_reply_ok") == 0 || strcmp(kind, "action_reply_error") == 0) {
        atomic_store(&s_action_reply_ok, kind[13] == 'o');
        ESP_LOGW(TAG, "CARACTION car dials of 555-01NN will be answered %s",
                 kind[13] == 'o' ? "OK" : "ERROR");
        return true;
    }
    if (strncmp(kind, "esco_", 5U) == 0) {
        return output_bt_role_test_esco(kind + 5);
    }
    if (strncmp(kind, "call_", 5U) != 0) {
        return false;
    }
    esp_bd_addr_t peer;
    if (!slc_peer(peer)) {
        ESP_LOGW(TAG, "CARCALL %s: no hands-free link to the car", kind);
        return false;
    }
    if (strcmp(kind, "call_sco_open") == 0) {
        esp_err_t error = esp_hf_ag_audio_connect(peer);
        ESP_LOGW(TAG, "CARCALL SCO open requested: %s", esp_err_to_name(error));
        return error == ESP_OK;
    }
    if (output_hfp_ag_call_fwd()) {
        ESP_LOGW(TAG, "CARCALL %s refused: call_fwd is on", kind);
        return false;
    }
    bool incoming = false;
    fake_call_state_t state = car_get(&incoming);
    if (strcmp(kind, "call_in") == 0 && state == FAKE_CALL_IDLE) {
        car_set(FAKE_CALL_INCOMING, true, FAKE_CALL_NUMBER, "laptop");
    } else if (strcmp(kind, "call_out") == 0 && state == FAKE_CALL_IDLE) {
        car_set(FAKE_CALL_DIALING, false, FAKE_CALL_NUMBER, "laptop");
        car_set(FAKE_CALL_ALERTING, false, FAKE_CALL_NUMBER, "laptop");
    } else if (strcmp(kind, "call_active") == 0 && state != FAKE_CALL_ACTIVE) {
        car_set(FAKE_CALL_ACTIVE, incoming, FAKE_CALL_NUMBER, "laptop");
    } else if (strcmp(kind, "call_end") == 0) {
        car_set(FAKE_CALL_IDLE, incoming, NULL, "laptop");
    } else {
        ESP_LOGW(TAG, "CARCALL %s refused in state %s", kind, fake_call_state_name(state));
        return false;
    }
    return true;
}
#else
bool output_hfp_ag_test_fault(const char *kind)
{
    (void)kind;
    return false;
}

bool output_hfp_ag_probe_holds_car(void)
{
    return false;
}
#endif

/* ---- Car commands (from the HFP callback, or `call car ...` in test images). */

/* A car dial of 555-01NN (a stored voice tag) is phone action NN: it goes to the S31 as an
 * action, the car's dial is answered at once, and no call starts, whatever call_fwd says. */
static void on_car_action(int action)
{
    char arg[4];
    (void)snprintf(arg, sizeof(arg), "%d", action);
    bool ok = atomic_load(&s_action_reply_ok);
    respond_dial(ok, "phone action, no call");
    bool sent = forward(BRIDGE_CALL_CMD_ACTION, arg, NULL);
    ESP_LOGI(TAG, "CARACTION %d from a car dial: %s", action,
             sent ? "sent to the S31" : "NOT sent (no S31 link)");
}

static void on_car_dial(const char *number, bool redial, bool memory)
{
    int action = redial || memory ? -1 : bridge_call_action_number(number);
    if (bridge_call_action_session(action)) {
        on_car_journal(number, action);
        return;
    }
    if (action == BRIDGE_ACTION_JOURNAL_END || journal_active()) {
        respond_dial(false, action == BRIDGE_ACTION_JOURNAL_END ? "reserved number"
                                                                : "a journal is on");
        return;
    }
    if (action >= 0) {
        on_car_action(action);
        return;
    }
    if (output_hfp_ag_call_fwd()) {
        if (memory) {
            respond_dial(false, "memory dial not supported");
            return;
        }
        /* This AG offers no three-way calling (AT+CHLD), so a car cannot end or
         * swap a second call: PipeWire refuses Hangup on both calls once one is
         * held ("not supported on this Audio Gateway"; Pixel 9 Pro, case D). Refuse
         * the second dial so the car never shows a call it cannot end. */
        if (car_get(NULL) != FAKE_CALL_IDLE) {
            respond_dial(false, "a call is in progress (no three-way calling)");
            return;
        }
        forward_car_command(redial ? CAR_BLDN : CAR_DIAL, number, 0);
        return;
    }
    esp_bd_addr_t peer;
    bool linked = slc_peer(peer);
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    if (fake_call_on_car(car_get(NULL), FAKE_CALL_CAR_DIAL).accept) {
        if (linked) {
            respond_ok(peer);
        }
        (void)fake_on_car(FAKE_CALL_CAR_DIAL, "car dial");
        car_set(FAKE_CALL_ALERTING, false, FAKE_CALL_NUMBER, "car dial");
        return;
    }
#endif
    /* Calls are placed on the phone while forwarding is off. */
    if (linked) {
        respond_error(peer);
    }
}

static void on_car_command(car_cmd_t cmd, const char *arg, int value)
{
    if (journal_active()) {
        /* The car's call is the journal: its hang-up ends it; nothing goes to the phone. */
        if (cmd == CAR_CHUP) {
            journal_end("the car hung up", true);
        } else {
            ESP_LOGI(TAG, "JOURNAL car command %d ignored", (int)cmd);
        }
        return;
    }
    if (output_hfp_ag_call_fwd()) {
        forward_car_command(cmd, arg, value);
        return;
    }
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    esp_bd_addr_t peer;
    switch (cmd) {
    case CAR_ATA:
        (void)fake_on_car(FAKE_CALL_CAR_ANSWER, "car ATA");
        break;
    case CAR_CHUP:
        (void)fake_on_car(FAKE_CALL_CAR_HANGUP, "car CHUP");
        break;
    case CAR_BVRA:
        /* Confirm like a phone would, so the car shows its voice screen. */
        if (slc_peer(peer)) {
            (void)esp_hf_ag_vra_control(peer, value ? ESP_HF_VR_STATE_ENABLED
                                                    : ESP_HF_VR_STATE_DISABLED);
        }
        break;
    default:
        break;
    }
#else
    (void)arg;
    (void)value;
#endif
}

#if CONFIG_LARKBRIDGE_TEST_IMAGE
bool output_hfp_ag_call_test(const char *verb, const char *arg)
{
    const char *a = arg != NULL ? arg : "";
    ESP_LOGW(TAG, "TEST: car command %s", verb);
    if (strcmp(verb, "ata") == 0) {
        on_car_command(CAR_ATA, NULL, 0);
    } else if (strcmp(verb, "chup") == 0) {
        on_car_command(CAR_CHUP, NULL, 0);
    } else if (strcmp(verb, "dial") == 0 && a[0] != '\0') {
        on_car_dial(a, false, false);
    } else if (strcmp(verb, "bldn") == 0) {
        on_car_dial(NULL, true, false);
    } else if (strcmp(verb, "bvra") == 0) {
        on_car_command(CAR_BVRA, NULL, strcmp(a, "0") != 0);
    } else if (strcmp(verb, "vts") == 0 && a[0] != '\0') {
        on_car_command(CAR_VTS, a, 0);
    } else {
        return false;
    }
    return true;
}
#else
bool output_hfp_ag_call_test(const char *verb, const char *arg)
{
    (void)verb;
    (void)arg;
    return false;
}
#endif

/* Runs in the Bluedroid BTC task. */
static void hfp_ag_callback(esp_hf_cb_event_t event, esp_hf_cb_param_t *param)
{
    switch (event) {
    case ESP_HF_CONNECTION_STATE_EVT: {
        esp_hf_connection_state_t state = param->conn_stat.state;
        ESP_LOGI(TAG, "HFP AG link %02x:%02x:%02x:%02x:%02x:%02x state=%d peer_feat=0x%lx",
                 param->conn_stat.remote_bda[0], param->conn_stat.remote_bda[1],
                 param->conn_stat.remote_bda[2], param->conn_stat.remote_bda[3],
                 param->conn_stat.remote_bda[4], param->conn_stat.remote_bda[5], (int)state,
                 (unsigned long)param->conn_stat.peer_feat);
        if (state == ESP_HF_CONNECTION_STATE_SLC_CONNECTED) {
            portENTER_CRITICAL(&s_peer_mux);
            memcpy(s_slc_peer, param->conn_stat.remote_bda, sizeof(s_slc_peer));
            portEXIT_CRITICAL(&s_peer_mux);
            atomic_store_explicit(&s_slc_up, true, memory_order_release);
            output_bluetooth_note_hfp_peer(param->conn_stat.remote_bda, true);
            /* Before any call: the car's call audio (eSCO) only opens with the 32UE central. */
            output_bt_role_want_central(param->conn_stat.remote_bda);
        } else {
            atomic_store_explicit(&s_slc_up, false, memory_order_release);
            if (state == ESP_HF_CONNECTION_STATE_DISCONNECTED) {
                output_bluetooth_note_hfp_peer(param->conn_stat.remote_bda, false);
                output_bt_role_forget();
                car_forget();
            }
        }
        break;
    }
    case ESP_HF_AUDIO_STATE_EVT: {
        bool msbc = param->audio_stat.state == ESP_HF_AUDIO_STATE_CONNECTED_MSBC;
        bool up = msbc || param->audio_stat.state == ESP_HF_AUDIO_STATE_CONNECTED;
        bool keep = up && sco_keep();
        atomic_store_explicit(&s_sco_up, up, memory_order_release);
        ESP_LOGI(TAG, "CARBTN hfp SCO state=%d %s frame=%u (%s)", (int)param->audio_stat.state,
                 msbc ? "mSBC" : "CVSD", (unsigned)param->audio_stat.preferred_frame_size,
                 !up    ? "down"
                 : keep ? "kept: call audio to the car"
                        : "dropped: no forwarded call");
        output_call_audio_sco(keep ? (msbc ? 16000U : 8000U) : 0U);
        if (up && !keep) {
            (void)esp_hf_ag_audio_disconnect(param->audio_stat.remote_addr);
        }
        break;
    }
    case ESP_HF_CIND_RESPONSE_EVT: {
        /* Network present; full signal and battery; the call the car is shown. */
        bool held = car_lock();
        fake_call_ind_t ind = fake_call_indicators(car_get(NULL), false);
        portENTER_CRITICAL(&s_car_mux);
        uint8_t setup2 = s_car_setup2;
        uint8_t held_ind = s_car_held;
        portEXIT_CRITICAL(&s_car_mux);
        (void)esp_hf_ag_cind_response(param->cind_rep.remote_addr,
                                      ind.call ? ESP_HF_CALL_STATUS_CALL_IN_PROGRESS
                                               : ESP_HF_CALL_STATUS_NO_CALLS,
                                      (esp_hf_call_setup_status_t)(setup2 != 0U ? setup2
                                                                                : ind.callsetup),
                                      ESP_HF_NETWORK_STATE_AVAILABLE, 5,
                                      ESP_HF_ROAMING_STATUS_INACTIVE, 5,
                                      (esp_hf_call_held_status_t)held_ind);
        car_unlock(held);
        ESP_LOGI(TAG, "CARBTN hfp CIND? (answered call=%d callsetup=%d)", ind.call,
                 ind.callsetup);
        break;
    }
    case ESP_HF_COPS_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp COPS?");
        (void)esp_hf_ag_cops_response(param->cops_rep.remote_addr, "LarkBridge");
        break;
    case ESP_HF_CLCC_RESPONSE_EVT: {
        bool incoming = false;
        bool held = car_lock();
        fake_call_ind_t ind = fake_call_indicators(car_get(&incoming), incoming);
        char number[BRIDGE_CALL_NUMBER_MAX + 1U];
        portENTER_CRITICAL(&s_car_mux);
        memcpy(number, s_car_number, sizeof(number));
        uint8_t setup2 = s_car_setup2;
        uint8_t held_ind = s_car_held;
        portEXIT_CRITICAL(&s_car_mux);
        fake_call_list_t list = fake_call_list(ind, setup2, held_ind);
        ESP_LOGI(TAG, "CARBTN hfp CLCC? (calls listed: %d)", list.count);
        for (int i = 0; i < list.count; i++) {
            (void)esp_hf_ag_clcc_response(param->clcc_rep.remote_addr, i + 1,
                                          (esp_hf_current_call_direction_t)list.call[i].incoming,
                                          (esp_hf_current_call_status_t)list.call[i].status,
                                          ESP_HF_CURRENT_CALL_MODE_VOICE,
                                          ESP_HF_CURRENT_CALL_MPTY_TYPE_SINGLE,
                                          i == 0 && number[0] != '\0' ? number : NULL,
                                          ESP_HF_CALL_ADDR_TYPE_UNKNOWN);
        }
        /* index 0 ends the list with OK. */
        (void)esp_hf_ag_clcc_response(param->clcc_rep.remote_addr, 0, 0, 0, 0, 0, NULL,
                                      ESP_HF_CALL_ADDR_TYPE_UNKNOWN);
        car_unlock(held);
        break;
    }
    case ESP_HF_CNUM_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp CNUM?");
        respond_ok(param->cnum_rep.remote_addr);
        break;
    case ESP_HF_NREC_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp NREC=%d", (int)param->nrec.state);
        respond_ok(param->nrec.remote_addr);
        break;
    case ESP_HF_VOLUME_CONTROL_EVT:
        ESP_LOGI(TAG, "CARBTN hfp %s=%d",
                 param->volume_control.type == ESP_HF_VOLUME_TYPE_SPK ? "VGS" : "VGM",
                 param->volume_control.volume);
        break;
    /* The stack has already answered ATA, AT+CHUP, AT+BVRA and AT+VTS with OK
     * (bta_ag_cmd.c), so no second result code is sent for them here. */
    case ESP_HF_DIAL_EVT:
        log_dial(param);
        on_car_dial(param->out_call.num_or_loc, param->out_call.num_or_loc == NULL,
                    param->out_call.type == ESP_HF_DIAL_MEM);
        break;
    case ESP_HF_ATA_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp ATA (answer)");
        on_car_command(CAR_ATA, NULL, 0);
        break;
    case ESP_HF_CHUP_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp CHUP (hang up / reject)");
        on_car_command(CAR_CHUP, NULL, 0);
        break;
    case ESP_HF_BVRA_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp BVRA=%d (voice recognition)", (int)param->vra_rep.value);
        on_car_command(CAR_BVRA, NULL, param->vra_rep.value != ESP_HF_VR_STATE_DISABLED);
        break;
    case ESP_HF_VTS_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp VTS=%s (DTMF)", param->vts_rep.code ? param->vts_rep.code : "");
        on_car_command(CAR_VTS, param->vts_rep.code, 0);
        break;
    case ESP_HF_UNAT_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp AT %s", param->unat_rep.unat ? param->unat_rep.unat : "");
        (void)esp_hf_ag_unknown_at_send(param->unat_rep.remote_addr, NULL);
        break;
    case ESP_HF_WBS_RESPONSE_EVT:
    case ESP_HF_BCS_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp codec event %d", (int)event);
        break;
    case ESP_HF_IND_UPDATE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp indicator update");
        break;
    case ESP_HF_PROF_STATE_EVT:
        ESP_LOGI(TAG, "HFP AG profile state=%d", (int)param->prof_stat.state);
        break;
    default:
        ESP_LOGD(TAG, "HFP AG event %d", (int)event);
        break;
    }
}

esp_err_t output_hfp_ag_init(void)
{
    atomic_init(&s_slc_up, false);
    atomic_init(&s_sco_up, false);
    if (s_car_lock == NULL) {
        s_car_lock = xSemaphoreCreateMutexStatic(&s_car_lock_buf);
    }
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    atomic_init(&s_sco_keep, false);
    atomic_init(&s_hold_car, false);
#endif
    if (!s_enabled) {
        ESP_LOGI(TAG, "HFP Audio Gateway off (hfp_ag 0)");
        return ESP_OK;
    }
    esp_err_t error = esp_hf_ag_register_callback(hfp_ag_callback);
    if (error == ESP_OK) {
        error = esp_hf_ag_init();
    }
    if (error == ESP_OK) {
        (void)output_call_audio_register();
        atomic_store_explicit(&s_initialized, true, memory_order_release);
        ESP_LOGI(TAG, "HFP Audio Gateway on: cars see a phone service (call_fwd %s)",
                 output_hfp_ag_call_fwd() ? "on" : "off");
    } else {
        ESP_LOGW(TAG, "HFP Audio Gateway init failed: %s", esp_err_to_name(error));
    }
    return error;
}

void output_hfp_ag_disconnect(void)
{
    if (!atomic_load_explicit(&s_initialized, memory_order_acquire) || !output_hfp_ag_slc_up()) {
        return;
    }
    esp_bd_addr_t peer;
    portENTER_CRITICAL(&s_peer_mux);
    memcpy(peer, s_slc_peer, sizeof(peer));
    portEXIT_CRITICAL(&s_peer_mux);
    esp_err_t error = esp_hf_ag_slc_disconnect(peer);
    ESP_LOGI(TAG, "HFP AG service-level disconnect requested: %s", esp_err_to_name(error));
}

void output_hfp_ag_connect(const uint8_t address[6])
{
    if (!atomic_load_explicit(&s_initialized, memory_order_acquire) || output_hfp_ag_slc_up()) {
        return;
    }
    esp_bd_addr_t peer;
    memcpy(peer, address, sizeof(peer));
    esp_err_t error = esp_hf_ag_slc_connect(peer);
    ESP_LOGI(TAG, "HFP AG service-level connect requested: %s", esp_err_to_name(error));
}
