#include "output_hfp_ag.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_hf_ag_api.h"
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "output_bluetooth.h"
#include "output_peer_store.h"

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
        }
        break;
    }
    case ESP_HF_AUDIO_STATE_EVT:
        ESP_LOGI(TAG, "HFP AG audio state=%d (no call audio relayed yet)",
                 (int)param->audio_stat.state);
        if (param->audio_stat.state == ESP_HF_AUDIO_STATE_CONNECTED ||
            param->audio_stat.state == ESP_HF_AUDIO_STATE_CONNECTED_MSBC) {
            (void)esp_hf_ag_audio_disconnect(param->audio_stat.remote_addr);
        }
        break;
    case ESP_HF_CIND_RESPONSE_EVT:
        /* No call; network present; full signal and battery. */
        (void)esp_hf_ag_cind_response(param->cind_rep.remote_addr, ESP_HF_CALL_STATUS_NO_CALLS,
                                      ESP_HF_CALL_SETUP_STATUS_IDLE,
                                      ESP_HF_NETWORK_STATE_AVAILABLE, 5,
                                      ESP_HF_ROAMING_STATUS_INACTIVE, 5,
                                      ESP_HF_CALL_HELD_STATUS_NONE);
        ESP_LOGI(TAG, "HFP AG answered CIND (idle, service, signal 5, battery 5)");
        break;
    case ESP_HF_COPS_RESPONSE_EVT:
        (void)esp_hf_ag_cops_response(param->cops_rep.remote_addr, "LarkBridge");
        break;
    case ESP_HF_CLCC_RESPONSE_EVT:
        /* index 0 = no calls, final OK. */
        (void)esp_hf_ag_clcc_response(param->clcc_rep.remote_addr, 0, 0, 0, 0, 0, NULL,
                                      ESP_HF_CALL_ADDR_TYPE_UNKNOWN);
        break;
    case ESP_HF_CNUM_RESPONSE_EVT:
        respond_ok(param->cnum_rep.remote_addr);
        break;
    case ESP_HF_NREC_RESPONSE_EVT:
        respond_ok(param->nrec.remote_addr);
        break;
    case ESP_HF_VOLUME_CONTROL_EVT:
        ESP_LOGI(TAG, "HFP AG car volume type=%d level=%d", (int)param->volume_control.type,
                 param->volume_control.volume);
        break;
    case ESP_HF_DIAL_EVT:
        ESP_LOGW(TAG, "HFP AG: car asked to dial; calls are placed on the phone for now");
        respond_error(param->out_call.remote_addr);
        break;
    case ESP_HF_ATA_RESPONSE_EVT:
        respond_error(param->ata_rep.remote_addr);
        break;
    case ESP_HF_CHUP_RESPONSE_EVT:
        respond_error(param->chup_rep.remote_addr);
        break;
    case ESP_HF_BVRA_RESPONSE_EVT:
        respond_error(param->vra_rep.remote_addr);
        break;
    case ESP_HF_VTS_RESPONSE_EVT:
        respond_error(param->vts_rep.remote_addr);
        break;
    case ESP_HF_UNAT_RESPONSE_EVT:
        ESP_LOGI(TAG, "HFP AG unknown AT: %s", param->unat_rep.unat ? param->unat_rep.unat : "");
        (void)esp_hf_ag_unknown_at_send(param->unat_rep.remote_addr, NULL);
        break;
    case ESP_HF_WBS_RESPONSE_EVT:
    case ESP_HF_BCS_RESPONSE_EVT:
        ESP_LOGI(TAG, "HFP AG codec negotiation event %d", (int)event);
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
