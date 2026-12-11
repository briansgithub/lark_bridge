#include "bridge_carmic.h"

#include <stdint.h>
#include <string.h>

size_t bridge_carmic_encode(uint32_t rate_hz, const int16_t *pcm, size_t samples,
                            uint8_t *out, size_t cap)
{
    size_t length = BRIDGE_CARMIC_HEADER_SIZE + samples * 2U;
    if ((rate_hz != 8000U && rate_hz != 16000U) || pcm == NULL || out == NULL ||
        samples == 0U || samples > BRIDGE_CARMIC_FRAME_SAMPLES || length > cap) {
        return 0U;
    }
    out[0] = (uint8_t)(rate_hz / 1000U);
    for (size_t i = 0U; i < samples; i++) {
        uint16_t v = (uint16_t)pcm[i];
        out[1U + 2U * i] = (uint8_t)(v & 0xFFU);
        out[2U + 2U * i] = (uint8_t)(v >> 8);
    }
    return length;
}

void bridge_carmic_init(bridge_carmic_t *mic)
{
    memset(mic, 0, sizeof(*mic));
    mic->q_min = SIZE_MAX;
}

void bridge_carmic_flush(bridge_carmic_t *mic)
{
    mic->head = 0U;
    mic->count = 0U;
    mic->primed = false;
    mic->last = 0;
}

static void append(bridge_carmic_t *mic, int16_t sample)
{
    if (mic->count >= BRIDGE_CARMIC_RING_SAMPLES) {
        return; /* cannot happen: the max is below the ring size */
    }
    mic->ring[(mic->head + mic->count) % BRIDGE_CARMIC_RING_SAMPLES] = sample;
    mic->count++;
}

bool bridge_carmic_push(bridge_carmic_t *mic, uint16_t sequence, const uint8_t *payload,
                        size_t length, uint32_t now_ms)
{
    if (payload == NULL || length <= BRIDGE_CARMIC_HEADER_SIZE ||
        ((length - BRIDGE_CARMIC_HEADER_SIZE) % 2U) != 0U ||
        (length - BRIDGE_CARMIC_HEADER_SIZE) / 2U > BRIDGE_CARMIC_FRAME_SAMPLES ||
        (payload[0] != 8U && payload[0] != 16U)) {
        mic->bad++;
        return false;
    }
    if (mic->seq_valid && sequence != mic->next_seq) {
        uint16_t gap = (uint16_t)(sequence - mic->next_seq);
        /* A large jump is a restarted sender, not that many lost packets. */
        mic->lost += gap < 1000U ? gap : 1U;
    }
    if (!bridge_carmic_active(mic, now_ms)) {
        bridge_carmic_flush(mic); /* a new stretch: never play leftovers from the last one */
    }
    mic->seq_valid = true;
    mic->next_seq = (uint16_t)(sequence + 1U);
    mic->packets++;
    mic->heard = true;
    mic->last_rx_ms = now_ms;

    size_t samples = (length - BRIDGE_CARMIC_HEADER_SIZE) / 2U;
    size_t incoming = payload[0] == 8U ? samples * 2U : samples;
    if (mic->count + incoming > BRIDGE_CARMIC_MAX_SAMPLES) {
        size_t keep = BRIDGE_CARMIC_START_SAMPLES > incoming ? BRIDGE_CARMIC_START_SAMPLES - incoming : 0U;
        size_t drop = mic->count > keep ? mic->count - keep : 0U;
        mic->head = (mic->head + drop) % BRIDGE_CARMIC_RING_SAMPLES;
        mic->count -= drop;
        mic->slips++;
    }
    for (size_t i = 0U; i < samples; i++) {
        const uint8_t *p = &payload[BRIDGE_CARMIC_HEADER_SIZE + 2U * i];
        int16_t v = (int16_t)(uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
        int32_t a = v < 0 ? -(int32_t)v : v;
        mic->level_sum += (uint64_t)a;
        if (payload[0] == 8U) {
            append(mic, (int16_t)(((int32_t)mic->last + v) / 2));
            mic->level_sum += (uint64_t)a;
            mic->level_n++;
        }
        append(mic, v);
        mic->last = v;
        mic->level_n++;
    }
    if (mic->count > mic->q_max) {
        mic->q_max = mic->count;
    }
    if (mic->level_n >= BRIDGE_CARMIC_RATE_HZ) {
        mic->level = (uint32_t)(mic->level_sum / mic->level_n);
        mic->level_sum = 0U;
        mic->level_n = 0U;
    }
    return true;
}

bool bridge_carmic_read(bridge_carmic_t *mic, int16_t *out, size_t samples)
{
    if (!mic->primed && mic->count >= BRIDGE_CARMIC_START_SAMPLES) {
        mic->primed = true;
    }
    if (!mic->primed || mic->count < samples) {
        if (mic->primed) {
            mic->primed = false;
            mic->underruns++;
        }
        memset(out, 0, samples * sizeof(int16_t));
        return false;
    }
    for (size_t i = 0U; i < samples; i++) {
        out[i] = mic->ring[mic->head];
        mic->head = (mic->head + 1U) % BRIDGE_CARMIC_RING_SAMPLES;
    }
    mic->count -= samples;
    if (mic->count < mic->q_min) {
        mic->q_min = mic->count;
    }
    return true;
}

void bridge_carmic_take_depth(bridge_carmic_t *mic, uint32_t *min_samples, uint32_t *max_samples)
{
    bool read = mic->q_min != SIZE_MAX;
    *min_samples = read ? (uint32_t)mic->q_min : 0U;
    *max_samples = read ? (uint32_t)mic->q_max : 0U;
    mic->q_min = SIZE_MAX;
    mic->q_max = 0U;
}

bool bridge_carmic_active(const bridge_carmic_t *mic, uint32_t now_ms)
{
    return mic->heard && (uint32_t)(now_ms - mic->last_rx_ms) < BRIDGE_CARMIC_ACTIVE_MS;
}

void bridge_mic_fade_init(bridge_mic_fade_t *fade, bridge_mic_source_t source)
{
    fade->current = (uint8_t)source;
    fade->target = (uint8_t)source;
    fade->gain = BRIDGE_MIC_FADE_SAMPLES;
    fade->switches = 0U;
}

void bridge_mic_fade_run(bridge_mic_fade_t *fade, bridge_mic_source_t target,
                         const int16_t *const sources[BRIDGE_MIC_SOURCES], int16_t *out,
                         size_t samples)
{
    if ((unsigned)target >= (unsigned)BRIDGE_MIC_SOURCES) {
        target = (bridge_mic_source_t)fade->current;
    }
    fade->target = (uint8_t)target;
    for (size_t i = 0U; i < samples; i++) {
        if (fade->current != fade->target) {
            if (fade->gain > 0U) {
                fade->gain--;
            }
            if (fade->gain == 0U) {
                fade->current = fade->target;
                fade->switches++;
            }
        } else if (fade->gain < BRIDGE_MIC_FADE_SAMPLES) {
            fade->gain++;
        }
        int32_t v = sources[fade->current][i];
        out[i] = (int16_t)(v * (int32_t)fade->gain / (int32_t)BRIDGE_MIC_FADE_SAMPLES);
    }
}
