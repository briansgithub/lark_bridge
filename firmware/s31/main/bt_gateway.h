#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bridge_call.h"
#include "esp_err.h"
#include "sdkconfig.h"

esp_err_t s31_bt_gateway_init(void);
bool s31_bt_phone_connected(void);
/* A car voice-tag action waits for, or just used, the phone's HFP, or a voice journal session is
 * on (presence keeps HFP up). */
bool s31_bt_phone_action_wants_hfp(void);
bool s31_bt_avrcp_command_supported(uint8_t command);
/* origin identifies the car tap (bridge_tap_origin of output session and sequence); a repeat
 * with the same origin is a retry of the same tap. */
esp_err_t s31_bt_send_avrcp(uint8_t command, uint8_t key_state, uint32_t origin);
/* A car key from the output: true when it is the car's own Play after a call or session that
 * began with the music off (car_play_guard.h); the caller then drops it. */
bool s31_bt_car_play_dropped(uint8_t command);
#if CONFIG_LARKBRIDGE_TEST_IMAGE
/* Test-image fault hooks for Astra case 5 (stranded AVRCP release). */
bool s31_bt_test_fault(const char *kind);
/* call phone <answer|hangup|redial|dial N|voice 0|1|dtmf D>; call allow <number|none> */
bool s31_bt_call_test(const char *target, const char *verb, const char *arg);
#endif

/* Call control (bridge_call.h). s31_bt_call_command: ESP_OK = sent to the phone,
 * ESP_ERR_INVALID_STATE = no hands-free link, ESP_ERR_NOT_ALLOWED = refused by the
 * test dial allowlist, ESP_FAIL = the stack refused it. */
esp_err_t s31_bt_call_command(const bridge_call_command_t *command);
/* Copies the phone's call state; returns a generation that changes with it. */
uint32_t s31_bt_call_state(bridge_call_state_t *state);
/* The same for the output: during a voice journal session (and S31_JOURNAL_MASK_TAIL_MS after)
 * the phone's own journal call is hidden; only a ringing incoming call shows. */
uint32_t s31_bt_call_state_for_output(bridge_call_state_t *state);
/* Takes the phone's answer to the last command (or a timeout), once. */
bool s31_bt_call_take_result(bridge_call_result_t *result);
void s31_bt_call_counters(uint32_t *commands, uint32_t *failures);

typedef struct {
    int hfp_service_state;
    int a2dp_connection_state;
    uint32_t a2dp_rx_packets; /* sink data callbacks since boot; wraps */
    uint32_t a2dp_rx_bytes;   /* decoded PCM bytes since boot; wraps */
    bool hfp_audio_connected;
    uint32_t recycles;     /* local stack recycles since boot */
    uint32_t lmp_to;       /* phone links dropped for an LMP response timeout (0x22) since boot */
    uint32_t frozen_rst;   /* S31 restarts for a frozen phone link since power-on */
    uint32_t sco_in;       /* HFP SCO packets from the phone since boot */
    uint32_t sco_in_len;   /* length of the last one */
    uint32_t sco_out;      /* uplink requests from the stack since boot */
    uint32_t sco_out_len;  /* length asked for by the last one */
    uint32_t sco_fix;      /* CVSD plain-SCO links whose uplink size was fixed */
    uint32_t conn_exists;  /* pages that failed with HCI 0x0b since boot */
    bool avrcp_connected;
    bool hfp_profile_ready;
    bool a2dp_profile_ready;
    bool peer_bound;
    bool reconnect_suppressed;          /* feature 1: two user disconnects */
    unsigned int intentional_disconn_count;
    uint8_t peer[6];
} s31_bt_status_t;

void s31_bt_get_status(s31_bt_status_t *status);

/* Car UX feature 3B: pops one pending BRIDGE_MESSAGE_MEDIA_META record (0 when
 * none). Called only from link_task. */
size_t s31_bt_meta_next_record(uint8_t *output, size_t capacity);
/* A new output session: resend all known metadata. */
void s31_bt_meta_resync(void);
