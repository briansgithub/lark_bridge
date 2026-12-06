#include "output_hfp_ag.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_hf_ag_api.h"
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "output_bluetooth.h"
#include "output_fake_call.h"
#include "output_peer_store.h"
#include "sdkconfig.h"

static const char *TAG = "output_hfp_ag";

static bool s_enabled = true;
static atomic_bool s_slc_up;
static atomic_bool s_initialized;
static portMUX_TYPE s_peer_mux = portMUX_INITIALIZER_UNLOCKED;
static esp_bd_addr_t s_slc_peer;

void output_hfp_ag_load_setting(void)
{
    uint8_t value = 1U;
    if (output_peer_store_load_u8("hfp_ag", &value) == ESP_OK) {
        s_enabled = value != 0U;
    }
}

bool output_hfp_ag_enabled(void)
{
    return s_enabled;
}

bool output_hfp_ag_slc_up(void)
{
    return atomic_load_explicit(&s_slc_up, memory_order_acquire);
}

static void respond_error(esp_bd_addr_t address)
{
    (void)esp_hf_ag_cmee_send(address, ESP_HF_AT_RESPONSE_CODE_ERR, ESP_HF_CME_AG_FAILURE);
}

static void respond_ok(esp_bd_addr_t address)
{
    (void)esp_hf_ag_cmee_send(address, ESP_HF_AT_RESPONSE_CODE_OK, ESP_HF_CME_AG_FAILURE);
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

#if CONFIG_LARKBRIDGE_TEST_IMAGE
/* Car call-button probe: play a phone with one fake call (see output_fake_call.h).
 * Laptop commands: fault call_in | call_out | call_active | call_end |
 * call_sco_keep | call_sco_drop | call_sco_open | call_hold | call_unhold. */
#define FAKE_CALL_NUMBER "5550100"
static portMUX_TYPE s_fake_mux = portMUX_INITIALIZER_UNLOCKED;
static fake_call_state_t s_fake = FAKE_CALL_IDLE;
static bool s_fake_incoming;
static atomic_bool s_sco_keep;
static atomic_bool s_hold_car;

bool output_hfp_ag_probe_holds_car(void)
{
    return atomic_load(&s_hold_car);
}

/* The car's hands-free link dropped: a phone would forget the call too, and a
 * stale state would show the car a phantom call on the next connection. */
static void fake_forget(void)
{
    portENTER_CRITICAL(&s_fake_mux);
    fake_call_state_t prev = s_fake;
    s_fake = FAKE_CALL_IDLE;
    portEXIT_CRITICAL(&s_fake_mux);
    if (prev != FAKE_CALL_IDLE) {
        ESP_LOGW(TAG, "CARCALL %s -> idle (car link dropped)", fake_call_state_name(prev));
    }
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

static fake_call_state_t fake_get(bool *incoming)
{
    portENTER_CRITICAL(&s_fake_mux);
    fake_call_state_t state = s_fake;
    if (incoming != NULL) {
        *incoming = s_fake_incoming;
    }
    portEXIT_CRITICAL(&s_fake_mux);
    return state;
}

/* Move the fake call to `next` and tell the car with the indicators a phone sends. */
static void fake_set(esp_bd_addr_t peer, fake_call_state_t next, bool incoming, const char *cause)
{
    portENTER_CRITICAL(&s_fake_mux);
    fake_call_state_t prev = s_fake;
    s_fake = next;
    s_fake_incoming = incoming;
    portEXIT_CRITICAL(&s_fake_mux);
    fake_call_ind_t ind = fake_call_indicators(next, incoming);
    esp_hf_call_status_t call = ind.call ? ESP_HF_CALL_STATUS_CALL_IN_PROGRESS
                                         : ESP_HF_CALL_STATUS_NO_CALLS;
    esp_hf_call_setup_status_t setup = (esp_hf_call_setup_status_t)ind.callsetup;
    char number[] = FAKE_CALL_NUMBER;
    esp_err_t error;
    if (next == FAKE_CALL_IDLE) {
        error = esp_hf_ag_end_call(peer, 0, 0, call, setup, NULL, ESP_HF_CALL_ADDR_TYPE_UNKNOWN);
    } else if (next == FAKE_CALL_DIALING || next == FAKE_CALL_ALERTING) {
        error = esp_hf_ag_out_call(peer, ind.num_active, 0, call, setup, number,
                                   ESP_HF_CALL_ADDR_TYPE_UNKNOWN);
    } else {
        error = esp_hf_ag_answer_call(peer, ind.num_active, 0, call, setup,
                                      next == FAKE_CALL_INCOMING ? number : NULL,
                                      ESP_HF_CALL_ADDR_TYPE_UNKNOWN);
    }
    ESP_LOGW(TAG, "CARCALL %s -> %s (%s): %s", fake_call_state_name(prev),
             fake_call_state_name(next), cause, esp_err_to_name(error));
}

static bool fake_on_car(esp_bd_addr_t peer, fake_call_car_cmd_t cmd, const char *cause)
{
    bool incoming = false;
    fake_call_state_t state = fake_get(&incoming);
    fake_call_step_t step = fake_call_on_car(state, cmd);
    if (step.accept && step.next != state) {
        fake_set(peer, step.next, cmd == FAKE_CALL_CAR_DIAL ? false : incoming, cause);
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
    bool incoming = false;
    fake_call_state_t state = fake_get(&incoming);
    if (strcmp(kind, "call_in") == 0 && state == FAKE_CALL_IDLE) {
        fake_set(peer, FAKE_CALL_INCOMING, true, "laptop");
    } else if (strcmp(kind, "call_out") == 0 && state == FAKE_CALL_IDLE) {
        fake_set(peer, FAKE_CALL_DIALING, false, "laptop");
        fake_set(peer, FAKE_CALL_ALERTING, false, "laptop");
    } else if (strcmp(kind, "call_active") == 0 && state != FAKE_CALL_ACTIVE) {
        fake_set(peer, FAKE_CALL_ACTIVE, incoming, "laptop");
    } else if (strcmp(kind, "call_end") == 0) {
        fake_set(peer, FAKE_CALL_IDLE, incoming, "laptop");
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

/* Runs in the Bluedroid BTC task. */
static void hfp_ag_callback(esp_hf_cb_event_t event, esp_hf_cb_param_t *param)
{
    switch (event) {
    case ESP_HF_CONNECTION_STATE_EVT: {
        esp_hf_connection_state_t state = param->conn_stat.state;
        atomic_store_explicit(&s_slc_up, state == ESP_HF_CONNECTION_STATE_SLC_CONNECTED,
                              memory_order_release);
        ESP_LOGI(TAG, "HFP AG link %02x:%02x:%02x:%02x:%02x:%02x state=%d peer_feat=0x%lx",
                 param->conn_stat.remote_bda[0], param->conn_stat.remote_bda[1],
                 param->conn_stat.remote_bda[2], param->conn_stat.remote_bda[3],
                 param->conn_stat.remote_bda[4], param->conn_stat.remote_bda[5], (int)state,
                 (unsigned long)param->conn_stat.peer_feat);
        if (state == ESP_HF_CONNECTION_STATE_SLC_CONNECTED) {
            portENTER_CRITICAL(&s_peer_mux);
            memcpy(s_slc_peer, param->conn_stat.remote_bda, sizeof(s_slc_peer));
            portEXIT_CRITICAL(&s_peer_mux);
            output_bluetooth_note_hfp_peer(param->conn_stat.remote_bda, true);
        } else if (state == ESP_HF_CONNECTION_STATE_DISCONNECTED) {
            output_bluetooth_note_hfp_peer(param->conn_stat.remote_bda, false);
#if CONFIG_LARKBRIDGE_TEST_IMAGE
            fake_forget();
#endif
        }
        break;
    }
    case ESP_HF_AUDIO_STATE_EVT: {
        bool up = param->audio_stat.state == ESP_HF_AUDIO_STATE_CONNECTED ||
                  param->audio_stat.state == ESP_HF_AUDIO_STATE_CONNECTED_MSBC;
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        bool keep = atomic_load(&s_sco_keep);
#else
        bool keep = false;
#endif
        ESP_LOGI(TAG, "CARBTN hfp SCO state=%d (%s)", (int)param->audio_stat.state,
                 !up ? "down" : keep ? "kept for the probe" : "dropped: no call audio relayed yet");
        if (up && !keep) {
            (void)esp_hf_ag_audio_disconnect(param->audio_stat.remote_addr);
        }
        break;
    }
    case ESP_HF_CIND_RESPONSE_EVT: {
        /* Network present; full signal and battery; call state from the probe (none in release). */
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        fake_call_ind_t ind = fake_call_indicators(fake_get(NULL), false);
#else
        fake_call_ind_t ind = fake_call_indicators(FAKE_CALL_IDLE, false);
#endif
        (void)esp_hf_ag_cind_response(param->cind_rep.remote_addr,
                                      ind.call ? ESP_HF_CALL_STATUS_CALL_IN_PROGRESS
                                               : ESP_HF_CALL_STATUS_NO_CALLS,
                                      (esp_hf_call_setup_status_t)ind.callsetup,
                                      ESP_HF_NETWORK_STATE_AVAILABLE, 5,
                                      ESP_HF_ROAMING_STATUS_INACTIVE, 5,
                                      ESP_HF_CALL_HELD_STATUS_NONE);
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
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        fake_call_ind_t ind = fake_call_indicators(fake_get(&incoming), incoming);
#else
        fake_call_ind_t ind = fake_call_indicators(FAKE_CALL_IDLE, incoming);
#endif
        ESP_LOGI(TAG, "CARBTN hfp CLCC? (calls listed: %d)", ind.clcc_status >= 0);
        if (ind.clcc_status >= 0) {
            char number[] = "5550100";
            (void)esp_hf_ag_clcc_response(param->clcc_rep.remote_addr, 1,
                                          (esp_hf_current_call_direction_t)ind.clcc_incoming,
                                          (esp_hf_current_call_status_t)ind.clcc_status,
                                          ESP_HF_CURRENT_CALL_MODE_VOICE,
                                          ESP_HF_CURRENT_CALL_MPTY_TYPE_SINGLE, number,
                                          ESP_HF_CALL_ADDR_TYPE_UNKNOWN);
        }
        /* index 0 ends the list with OK. */
        (void)esp_hf_ag_clcc_response(param->clcc_rep.remote_addr, 0, 0, 0, 0, 0, NULL,
                                      ESP_HF_CALL_ADDR_TYPE_UNKNOWN);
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
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        if (fake_call_on_car(fake_get(NULL), FAKE_CALL_CAR_DIAL).accept) {
            respond_ok(param->out_call.remote_addr);
            (void)fake_on_car(param->out_call.remote_addr, FAKE_CALL_CAR_DIAL, "car dial");
            fake_set(param->out_call.remote_addr, FAKE_CALL_ALERTING, false, "car dial");
            break;
        }
#endif
        /* Calls are placed on the phone for now. */
        respond_error(param->out_call.remote_addr);
        break;
    case ESP_HF_ATA_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp ATA (answer)");
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        (void)fake_on_car(param->ata_rep.remote_addr, FAKE_CALL_CAR_ANSWER, "car ATA");
#endif
        break;
    case ESP_HF_CHUP_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp CHUP (hang up / reject)");
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        (void)fake_on_car(param->chup_rep.remote_addr, FAKE_CALL_CAR_HANGUP, "car CHUP");
#endif
        break;
    case ESP_HF_BVRA_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp BVRA=%d (voice recognition)", (int)param->vra_rep.value);
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        /* Confirm like a phone would, so the car shows its voice screen. */
        (void)esp_hf_ag_vra_control(param->vra_rep.remote_addr, param->vra_rep.value);
#endif
        break;
    case ESP_HF_VTS_RESPONSE_EVT:
        ESP_LOGI(TAG, "CARBTN hfp VTS=%s (DTMF)", param->vts_rep.code ? param->vts_rep.code : "");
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
        atomic_store_explicit(&s_initialized, true, memory_order_release);
        ESP_LOGI(TAG, "HFP Audio Gateway on: cars see a phone service (no call relay yet)");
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
