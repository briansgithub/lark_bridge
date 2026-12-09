#pragma once

#include <stdint.h>

/* The controller's AFH channel assessment, turned off on the S31.
 *
 * Car logs 2026-12-08/09: the S31's controller froze the phone link five times (LMP response
 * timeout, then HCI 0x22). Every time, its own AFH report (LMP_channel_classification, TX 7F-11)
 * was in flight beside the phone's eSCO setup (RX 7F-0C, at a ring) or eSCO removal (RX 7F-0D,
 * after a call), and neither finished. With channel assessment off the S31 has no classification
 * of its own to report, so it never sends that PDU; the phone still picks the hop channels. */
typedef enum {
    S31_BT_AFH_PENDING = 0, /* not sent yet, or no answer yet */
    S31_BT_AFH_OFF = 1,     /* the controller confirmed assessment is off */
    S31_BT_AFH_FAILED = 2,  /* refused, or still on when read back (logged) */
} s31_bt_afh_state_t;

/* Turns channel assessment off (from the Bluetooth task). Call after every esp_bluedroid_enable():
 * its HCI_Reset turns assessment back on. */
void s31_bt_afh_assessment_off(void);

s31_bt_afh_state_t s31_bt_afh_state(void);
