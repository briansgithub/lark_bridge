#pragma once

#include <stdint.h>

/* Bluedroid's HF client sizes its CVSD uplink packets from the link's eSCO TX
 * packet length. A plain SCO link (HV3, which a phone can pick after an eSCO
 * attempt fails) reports that length as 0, so the stack asks the app for 0 bytes
 * and the phone hears nothing. This sets the uplink packet size to the size of
 * the packets the phone sends (in the Bluetooth task), once per SCO link. */
void s31_hfp_sco_fix_cvsd(uint32_t pkt_bytes);

/* CVSD links whose uplink size was fixed since boot. */
uint32_t s31_hfp_sco_fix_count(void);
