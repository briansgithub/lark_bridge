#pragma once

/* Call audio on the car's own call link (SCO), docs/plan-car-call-audio.md.
 *
 * Downlink: while the car's SCO is up, the 48 kHz I2S stream from the S31 (the
 * phone's call audio during a call) is converted to the car's rate (CVSD 8 kHz,
 * mSBC 16 kHz) and handed to the Bluetooth stack, which sends it to the car.
 * Uplink: the car's mic is queued here and sent to the S31 as CALL_AUDIO packets
 * (bridge_carmic.h) by the control task, while the S31 accepts them. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Register the stack's SCO data callbacks. Call after esp_hf_ag_init(). */
esp_err_t output_call_audio_register(void);
/* The car's SCO opened at rate_hz (8000 or 16000), or closed (0). */
void output_call_audio_sco(uint32_t rate_hz);
uint32_t output_call_audio_rate(void);
/* From the I2S reader task: 48 kHz interleaved stereo frames. */
void output_call_audio_feed(const int16_t *stereo, size_t frames);

/* Control task: queue the car's mic only while the S31 takes it. */
void output_call_audio_mic_wanted(bool wanted);
/* Control task: one CALL_AUDIO payload into out, or 0 if a full frame is not queued. */
size_t output_call_audio_take_mic(uint8_t *out, size_t cap);

typedef struct {
    uint32_t rate;     /* car SCO rate, 0 = closed */
    uint32_t tx_bytes; /* PCM bytes handed to the stack for the car */
    uint32_t slips;    /* queue overflows (car clock slower than the S31's) */
    uint32_t tx_level; /* mean |sample| of the last second sent, 0..32768 */
    uint32_t rx_bytes; /* PCM bytes from the car's mic */
    uint32_t rx_level; /* mean |sample| of the last second received */
    uint32_t queued;   /* bytes waiting now */
    uint32_t mic_frames; /* CALL_AUDIO payloads taken for the S31 */
    uint32_t mic_drops;  /* car-mic samples dropped (link slower than the car) */
} output_call_audio_stats_t;
void output_call_audio_get_stats(output_call_audio_stats_t *stats);
