#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"

/* The 32UE's role on the car's link. As the car's peripheral, its own eSCO setup fails
 * ("Invalid LMP Parameters"), and with Secure Connections a plain-SCO retry is not allowed,
 * so the car's call audio never opens. These calls ask the stack to make the 32UE the
 * central. Both run the request in the Bluedroid stack task and return at once. */

#define OUTPUT_BT_ROLE_UNKNOWN (-1)
#define OUTPUT_BT_ROLE_CENTRAL 0
#define OUTPUT_BT_ROLE_PERIPHERAL 1

typedef struct {
    int role;              /* OUTPUT_BT_ROLE_*, as last read for the car */
    uint32_t requests;     /* role switches sent to the controller */
    uint32_t switched;     /* switches that ended with the 32UE central */
    uint32_t failed;       /* switches refused or failed (last_status != 0) */
    uint32_t not_sent;     /* requests the stack did not send (busy, SCO up, ...) */
    uint8_t last_status;   /* HCI status of the last switch, or the BTM status if not sent */
    uint32_t esco_relaxed; /* times the eSCO request was set to don't-care (32UE left peripheral) */
} output_bt_role_stats_t;

/* Read the role toward `bda` and, if the 32UE is peripheral, ask for central. */
void output_bt_role_want_central(const uint8_t bda[6]);
/* Read the role toward `bda` only (telemetry). */
void output_bt_role_refresh(const uint8_t bda[6]);
int output_bt_role_get(void);
void output_bt_role_get_stats(output_bt_role_stats_t *out);
void output_bt_role_forget(void);

#if CONFIG_LARKBRIDGE_TEST_IMAGE
/* Test image: eSCO settings the 32UE asks for. `preset`: s1 (EV3, 7 ms), 2ev3 (2-EV3,
 * 10 ms), dc (any packet, any latency, any retransmission), def (back to the automatic setting). */
bool output_bt_role_test_esco(const char *preset);
#endif
