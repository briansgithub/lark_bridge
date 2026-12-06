#ifndef OUTPUT_HFP_AG_H
#define OUTPUT_HFP_AG_H

#include "esp_err.h"

#include <stdbool.h>
#include <stdint.h>

/* Phone presence toward the car: an HFP Audio Gateway with no active call.
 * Cars that only list phones look for this service (UUID 0x111F) when they
 * search. Calls are not relayed yet: dialling is refused and no SCO opens.
 * Every command the car sends is logged as "CARBTN hfp ...". */

/* Load the NVS switch (default on). Call before output_hfp_ag_init(). */
void output_hfp_ag_load_setting(void);
bool output_hfp_ag_enabled(void);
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

#endif
