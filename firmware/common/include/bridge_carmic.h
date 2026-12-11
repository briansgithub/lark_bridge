#ifndef BRIDGE_CARMIC_H
#define BRIDGE_CARMIC_H

/* The car's mic for forwarded calls, docs/plan-car-call-audio.md (stage 4).
 *
 * The 32UE receives the car's mic on the car's call link (SCO) and sends it to
 * the S31 in BRIDGE_MESSAGE_CALL_AUDIO packets (unreliable, sequence-numbered):
 *
 *   byte 0     car rate in kHz: 8 (CVSD) or 16 (mSBC)
 *   bytes 1..  16-bit little-endian mono PCM, at most BRIDGE_CARMIC_FRAME_SAMPLES
 *
 * The S31 keeps it in a jitter ring at 16 kHz (8 kHz input is interpolated).
 * Reads start once BRIDGE_CARMIC_START_SAMPLES are queued; an underrun gives
 * silence and waits for that margin again. Above BRIDGE_CARMIC_MAX_SAMPLES (the
 * car's clock is faster than the phone's) the oldest audio is dropped back to
 * the start margin: one slip, counted. Sequence gaps count as lost packets.
 *
 * Mic source: the USB mic (Lark, or any other USB mic on the S31) whenever it
 * transmits, else the car mic. bridge_mic_fade_run switches with a short fade
 * out and in, so a switch mid-call has no click. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BRIDGE_CARMIC_RATE_HZ 16000U
#define BRIDGE_CARMIC_HEADER_SIZE 1U
#define BRIDGE_CARMIC_FRAME_SAMPLES 60U /* 7.5 ms at 8 kHz, 3.75 ms at 16 kHz */
#define BRIDGE_CARMIC_RING_SAMPLES 4096U /* 256 ms */
#define BRIDGE_CARMIC_START_SAMPLES 640U /* 40 ms */
#define BRIDGE_CARMIC_MAX_SAMPLES 1920U  /* 120 ms */
#define BRIDGE_CARMIC_ACTIVE_MS 250U     /* car mic counts as present this long after a packet */

/* Builds a CALL_AUDIO payload; 0 if the rate or the size is wrong. */
size_t bridge_carmic_encode(uint32_t rate_hz, const int16_t *pcm, size_t samples,
                            uint8_t *out, size_t cap);

typedef struct {
    int16_t ring[BRIDGE_CARMIC_RING_SAMPLES];
    size_t head;  /* oldest sample */
    size_t count; /* samples queued */
    bool primed;
    bool seq_valid;
    uint16_t next_seq;
    bool heard;
    uint32_t last_rx_ms;
    int16_t last; /* previous 8 kHz sample, for interpolation */
    uint64_t level_sum;
    uint32_t level_n;
    /* Telemetry. */
    uint32_t packets;
    uint32_t lost;
    uint32_t bad;
    uint32_t slips;
    uint32_t underruns;
    uint32_t level; /* mean |sample| over the last second */
    size_t q_min;   /* fewest samples queued after a read since bridge_carmic_take_depth() */
    size_t q_max;   /* most samples queued after a push since then */
} bridge_carmic_t;

void bridge_carmic_init(bridge_carmic_t *mic);
/* Queue depth range (16 kHz samples) since the last call, then start a new range. Jitter
 * telemetry: min near 0 means the start level is too small, max near the slip level means
 * bursts or clock drift. Both 0 if nothing was read in between. */
void bridge_carmic_take_depth(bridge_carmic_t *mic, uint32_t *min_samples, uint32_t *max_samples);
/* Drop queued audio (call ended); counters and the sequence are kept. */
void bridge_carmic_flush(bridge_carmic_t *mic);
/* One CALL_AUDIO packet. False (counted as bad) if the payload is malformed.
 * After a pause of BRIDGE_CARMIC_ACTIVE_MS the old audio is dropped first. */
bool bridge_carmic_push(bridge_carmic_t *mic, uint16_t sequence, const uint8_t *payload,
                        size_t length, uint32_t now_ms);
/* Exactly `samples` at 16 kHz. False (and silence) while not primed. */
bool bridge_carmic_read(bridge_carmic_t *mic, int16_t *out, size_t samples);
/* A packet arrived in the last BRIDGE_CARMIC_ACTIVE_MS. */
bool bridge_carmic_active(const bridge_carmic_t *mic, uint32_t now_ms);

typedef enum {
    BRIDGE_MIC_USB = 0, /* the Lark or another USB mic, after the S31's echo canceller */
    BRIDGE_MIC_CAR = 1,
    BRIDGE_MIC_SOURCES
} bridge_mic_source_t;

#define BRIDGE_MIC_FADE_SAMPLES 160U /* 10 ms out, 10 ms in, at 16 kHz */

typedef struct {
    uint8_t current;
    uint8_t target;
    uint32_t gain; /* 0..BRIDGE_MIC_FADE_SAMPLES */
    uint32_t switches;
} bridge_mic_fade_t;

void bridge_mic_fade_init(bridge_mic_fade_t *fade, bridge_mic_source_t source);
/* Mixes `samples` from sources[current] into out, fading to `target` when it
 * differs. Every source must hold `samples` samples. */
void bridge_mic_fade_run(bridge_mic_fade_t *fade, bridge_mic_source_t target,
                         const int16_t *const sources[BRIDGE_MIC_SOURCES], int16_t *out,
                         size_t samples);

#endif
