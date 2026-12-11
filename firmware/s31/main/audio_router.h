#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bridge_session.h"
#include "esp_err.h"

typedef struct {
    uint16_t fifo_frames;
    uint32_t underruns;
    uint32_t overruns;
    uint32_t write_errors;
} s31_audio_stats_t;

/* Mic for the phone's call: a USB mic (after the AEC) or the car's mic. */
typedef struct {
    bool usb_on;        /* a USB mic transmits (presence) */
    bool car_active;    /* car-mic packets arriving */
    uint8_t source;     /* bridge_mic_source_t in use: 0 USB, 1 car */
    uint32_t switches;
    uint32_t car_packets;
    uint32_t car_lost;
    uint32_t car_bad;
    uint32_t car_slips;
    uint32_t car_underruns;
    uint32_t car_level;
    uint32_t car_queued; /* samples at 16 kHz */
    uint32_t car_q_min;  /* queue range since the last stats call, samples at 16 kHz (0, 0: not read) */
    uint32_t car_q_max;
    uint32_t up_level;   /* mean |sample| sent to the phone, last second */
} s31_mic_stats_t;

esp_err_t s31_audio_router_init(void);
void s31_audio_router_set_route(bridge_route_t route);
/* Mix a short alert tone into the car output (any route). */
void s31_audio_router_beep(uint32_t hz, uint32_t ms);
uint32_t s31_audio_router_beeps_played(void);
void s31_audio_router_set_uplink_ready(bool ready);
void s31_audio_router_set_hfp_rate(uint32_t sample_rate_hz);
void s31_audio_router_set_a2dp_rate(uint32_t sample_rate_hz);
size_t s31_audio_router_write_a2dp(const uint8_t *pcm, size_t length);
size_t s31_audio_router_write_hfp_downlink(const uint8_t *pcm, size_t length);
size_t s31_audio_router_write_lark(const uint8_t *pcm, size_t length);
size_t s31_audio_router_read_lark_for_aec(uint8_t *pcm, size_t length);
bool s31_audio_router_read_aec_inputs(uint8_t *mic_48k_stereo, size_t mic_length,
                                      uint8_t *reference_16k_mono,
                                      size_t reference_length);
int32_t s31_audio_router_aec_fill_difference_samples(void);
size_t s31_audio_router_aec_output_bytes(void);
void s31_audio_router_reset_aec_inputs(void);
void s31_audio_router_reset_aec_stream(void);
uint32_t s31_audio_router_aec_generation(void);
/* Diagnostic: bytes buffered in the LARK mic ring and the HFP reference ring. */
void s31_audio_router_aec_ring_bytes(size_t *mic, size_t *reference);
/* Processed AEC output is always 16-kHz signed little-endian mono PCM. */
size_t s31_audio_router_write_aec_output(const uint8_t *pcm, size_t length);
uint32_t s31_audio_router_fill_hfp_uplink(uint8_t *pcm, uint32_t length);
/* Link task: one BRIDGE_MESSAGE_CALL_AUDIO payload (the car's mic). */
bool s31_audio_router_write_car_mic(uint16_t sequence, const uint8_t *payload, size_t length);
/* Presence task: a USB mic transmits, so it is the call's mic. */
void s31_audio_router_set_usb_mic_on(bool on);
void s31_audio_router_get_mic_stats(s31_mic_stats_t *stats);
void s31_audio_router_get_stats(s31_audio_stats_t *stats);
/* Test images only: replace the I2S-out stream with a tone (hz == 0 stops it).
 * Returns false in release images, which never generate test audio. */
bool s31_audio_router_set_test_tone(uint32_t hz, int32_t dbfs, bool routed);
