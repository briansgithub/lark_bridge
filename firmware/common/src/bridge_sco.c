#include "bridge_sco.h"

bool bridge_sco_down_init(bridge_sco_down_t *down, uint32_t out_rate_hz)
{
    if (down == NULL) {
        return false;
    }
    down->phase = 0U;
    down->acc = 0;
    down->factor = (out_rate_hz == 8000U || out_rate_hz == 16000U)
                       ? BRIDGE_SCO_I2S_RATE_HZ / out_rate_hz
                       : 0U;
    return down->factor != 0U;
}

size_t bridge_sco_down_run(bridge_sco_down_t *down, const int16_t *stereo, size_t frames,
                           int16_t *out, size_t cap)
{
    size_t produced = 0U;
    if (down == NULL || down->factor == 0U || stereo == NULL || out == NULL) {
        return 0U;
    }
    for (size_t i = 0U; i < frames && produced < cap; i++) {
        down->acc += (int32_t)stereo[2U * i] + (int32_t)stereo[2U * i + 1U];
        if (++down->phase == down->factor) {
            /* The mean of 2 * factor samples is always within int16 range. */
            out[produced++] = (int16_t)(down->acc / (int32_t)(2U * down->factor));
            down->phase = 0U;
            down->acc = 0;
        }
    }
    return produced;
}

void bridge_sco_fill_init(bridge_sco_fill_t *fill, size_t start, size_t max)
{
    fill->start = start;
    fill->max = max > start ? max : start;
    fill->primed = false;
    fill->slips = 0U;
}

size_t bridge_sco_fill_drop(bridge_sco_fill_t *fill, size_t count, size_t incoming)
{
    if (count + incoming <= fill->max) {
        return 0U;
    }
    size_t keep = fill->start > incoming ? fill->start - incoming : 0U;
    size_t drop = count > keep ? count - keep : 0U;
    drop &= ~(size_t)1U; /* whole 16-bit samples */
    if (drop != 0U) {
        fill->slips++;
    }
    return drop;
}

bool bridge_sco_fill_read_ok(bridge_sco_fill_t *fill, size_t count, size_t len)
{
    if (!fill->primed) {
        if (count < fill->start) {
            return false;
        }
        fill->primed = true;
    }
    return len != 0U && count >= len;
}

uint32_t bridge_sco_level(const int16_t *samples, size_t count)
{
    if (samples == NULL || count == 0U) {
        return 0U;
    }
    uint64_t sum = 0U;
    for (size_t i = 0U; i < count; i++) {
        int32_t v = samples[i];
        sum += (uint64_t)(v < 0 ? -v : v);
    }
    return (uint32_t)(sum / count);
}
