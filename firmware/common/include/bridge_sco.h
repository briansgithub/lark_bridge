#ifndef BRIDGE_SCO_H
#define BRIDGE_SCO_H

/* Call audio for the car's own call link (SCO), docs/plan-car-call-audio.md.
 *
 * Downlink: the S31 sends the phone's call audio on I2S as 48 kHz stereo, each
 * 8 or 16 kHz phone sample repeated 6 or 3 times. The 32UE averages blocks of
 * 48000 / rate frames (both channels) back to the car's rate: CVSD 8 kHz or
 * mSBC 16 kHz. When phone and car rates match this returns the phone's samples
 * exactly (if the blocks line up), and from 16 kHz to 8 kHz it is a short
 * low-pass. A block that spans two calls carries over in `acc`.
 *
 * Queue: the bytes waiting for the car. Reads start once `start` bytes are
 * queued (so the stack's own SCO queue starts with a margin against the 10 ms
 * I2S bursts); afterwards every full packet is handed over. Above `max` bytes
 * (the car's clock is slower than the S31's) the oldest bytes are dropped down
 * to `start`: one slip, counted. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BRIDGE_SCO_I2S_RATE_HZ 48000U

typedef struct {
    uint32_t factor; /* 48000 / output rate: 6 (8 kHz) or 3 (16 kHz) */
    uint32_t phase;  /* input frames summed into acc so far */
    int32_t acc;
} bridge_sco_down_t;

/* False (and factor 0) unless out_rate_hz is 8000 or 16000. */
bool bridge_sco_down_init(bridge_sco_down_t *down, uint32_t out_rate_hz);
/* 48 kHz interleaved stereo in, mono out; returns output samples (at most cap). */
size_t bridge_sco_down_run(bridge_sco_down_t *down, const int16_t *stereo, size_t frames,
                           int16_t *out, size_t cap);

typedef struct {
    size_t start; /* bytes queued before the first read */
    size_t max;   /* above this, drop the oldest bytes down to start */
    bool primed;
    uint32_t slips;
} bridge_sco_fill_t;

void bridge_sco_fill_init(bridge_sco_fill_t *fill, size_t start, size_t max);
/* Bytes to drop from the queue's oldest end before `incoming` bytes are added
 * to a queue holding `count`. Counts a slip when nonzero. */
size_t bridge_sco_fill_drop(bridge_sco_fill_t *fill, size_t count, size_t incoming);
/* May a packet of `len` bytes be read from a queue holding `count`? */
bool bridge_sco_fill_read_ok(bridge_sco_fill_t *fill, size_t count, size_t len);

/* Mean absolute level of 16-bit samples (0..32768), for telemetry. */
uint32_t bridge_sco_level(const int16_t *samples, size_t count);

#endif
