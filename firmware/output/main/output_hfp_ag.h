#ifndef OUTPUT_HFP_AG_H
#define OUTPUT_HFP_AG_H

#include "bridge_call.h"
#include "esp_err.h"

#include <stdbool.h>
#include <stdint.h>

/* Phone presence toward the car: an HFP Audio Gateway. Cars that only list
 * phones look for this service (UUID 0x111F) when they search. Every command
 * the car sends is logged as "CARBTN hfp ...".
 *
 * Call forwarding (`call_fwd 1`, NVS, default off; docs/plan-call-forwarding-tests.md):
 * the car's call buttons go to the S31 as CALL_COMMAND and the phone's call
 * state comes back as CALL_STATE, which the car is shown. Call audio is not
 * relayed: no SCO stays open. With forwarding off, dialling is refused and the
 * car sees no call (the test image's probe can fake one). */

/* Load the NVS switches (hfp_ag default on, call_fwd default off). Call before output_hfp_ag_init(). */
void output_hfp_ag_load_setting(void);
bool output_hfp_ag_enabled(void);
bool output_hfp_ag_call_fwd(void);
/* Saves to NVS and applies at once (no reboot). */
esp_err_t output_hfp_ag_set_call_fwd(bool on);
/* Register and init the AG role; no-op when disabled. Call after esp_bluedroid_enable(). */
esp_err_t output_hfp_ag_init(void);
/* Ask for a service level connection to a peer we just connected for A2DP.
 * Harmless when the peer has no hands-free role (SDP fails, nothing else). */
void output_hfp_ag_connect(const uint8_t address[6]);
bool output_hfp_ag_slc_up(void);
/* Drop the current service level connection, if any (pairing mode clears the way). */
void output_hfp_ag_disconnect(void);
/* Test image: car call-button probe commands (`fault call_*`); false elsewhere. */
bool output_hfp_ag_test_fault(const char *kind);
/* Test image: `fault call_hold` keeps the car connected with no phone on the S31. */
bool output_hfp_ag_probe_holds_car(void);

/* ---- From the control task (bridge link). */
#define OUTPUT_HFP_AG_ACK_LOST 0xFFU /* no ACK after every retry */
void output_hfp_ag_on_call_state(const bridge_call_state_t *state);
void output_hfp_ag_on_call_result(const bridge_call_result_t *result);
void output_hfp_ag_on_call_ack(uint8_t id, uint8_t status);
/* New S31 boot or link timeout: the phone's state is unknown until the next CALL_STATE. */
void output_hfp_ag_call_reset(const char *why);
/* About every 100 ms: stale phone state ends the car's call; a dial without an answer fails. */
void output_hfp_ag_call_tick(bool link_alive);

typedef struct {
    bool fwd;
    const char *car_state; /* the call the car is shown */
    uint32_t sent;         /* CALL_COMMANDs queued to the S31 */
    uint32_t failed;       /* refused, not ACKed, no phone, or phone ERROR */
} output_hfp_ag_call_stats_t;
void output_hfp_ag_get_call_stats(output_hfp_ag_call_stats_t *stats);

/* Test image: `call car <ata|chup|dial N|bldn|bvra 0|1|vts D>` injects a car
 * command (the rig cannot send BLDN, BVRA or VTS). */
bool output_hfp_ag_call_test(const char *verb, const char *arg);

#endif
