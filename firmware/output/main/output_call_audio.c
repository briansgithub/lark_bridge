#include "output_call_audio.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "bridge_carmic.h"
#include "bridge_sco.h"
#include "esp_hf_ag_api.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "output_bluetooth.h"
#include "output_control.h"

static const char *TAG = "output_call_audio";

/* Queue toward the car, in samples (16-bit mono): 128 ms at 16 kHz. On the heap:
 * the 32UE's static DRAM is full (the link failed with it in .bss). */
#define QUEUE_SAMPLES 2048U
/* Start sending with this much queued, and slip back to it above the max. */
#define QUEUE_START_MS 30U
#define QUEUE_MAX_MS 120U
/* Car mic toward the S31, at the car's rate: 64 ms at 16 kHz (the control task drains it
 * every 10 ms). On the heap too. */
#define MIC_SAMPLES 1024U
/* One I2S read (480 frames at 48 kHz) gives at most 160 samples at 16 kHz. */
#define FEED_SAMPLES 160U

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static int16_t *s_queue;
static size_t s_head;  /* oldest sample */
static size_t s_count; /* samples queued */
static bridge_sco_fill_t s_fill;
static _Atomic uint32_t s_rate;
static uint32_t s_queue_rate; /* the rate s_queue/s_fill were set up for, under s_mux */

/* Level meters: mean |sample| over about one second. */
typedef struct {
    uint64_t sum;
    uint32_t n;
    uint32_t level;
} meter_t;
static meter_t s_tx_meter;
static meter_t s_rx_meter;
static uint32_t s_tx_bytes;
static uint32_t s_rx_bytes;

static int16_t *s_mic;
static size_t s_mic_head;
static size_t s_mic_count;
static uint32_t s_mic_frames;
static uint32_t s_mic_drops;
static atomic_bool s_mic_wanted;

/* Only the I2S reader task touches the converter. */
static bridge_sco_down_t s_down;
static uint32_t s_down_rate;

static void meter_add(meter_t *meter, const int16_t *samples, size_t count, uint32_t rate)
{
    for (size_t i = 0U; i < count; i++) {
        int32_t v = samples[i];
        meter->sum += (uint64_t)(v < 0 ? -v : v);
    }
    meter->n += (uint32_t)count;
    if (rate != 0U && meter->n >= rate) {
        meter->level = (uint32_t)(meter->sum / meter->n);
        meter->sum = 0U;
        meter->n = 0U;
    }
}

static void queue_reset_locked(uint32_t rate)
{
    s_head = 0U;
    s_count = 0U;
    s_queue_rate = rate;
    uint32_t start = rate / 1000U * QUEUE_START_MS * sizeof(int16_t);
    uint32_t max = rate / 1000U * QUEUE_MAX_MS * sizeof(int16_t);
    uint32_t slips = s_fill.slips;
    bridge_sco_fill_init(&s_fill, start, max);
    s_fill.slips = slips;
    s_tx_meter = (meter_t){0};
    s_rx_meter = (meter_t){0};
    s_mic_head = 0U;
    s_mic_count = 0U;
}

/* Stack task: the car's mic (PCM at the SCO rate; mSBC is decoded by the stack). */
static void sco_incoming(const uint8_t *buf, uint32_t len)
{
    if (buf == NULL || len < sizeof(int16_t)) {
        return;
    }
    int16_t samples[120];
    uint32_t rate = atomic_load_explicit(&s_rate, memory_order_relaxed);
    while (len >= sizeof(int16_t)) {
        size_t n = len / sizeof(int16_t);
        if (n > sizeof(samples) / sizeof(samples[0])) {
            n = sizeof(samples) / sizeof(samples[0]);
        }
        memcpy(samples, buf, n * sizeof(int16_t));
        portENTER_CRITICAL(&s_mux);
        meter_add(&s_rx_meter, samples, n, rate);
        s_rx_bytes += (uint32_t)(n * sizeof(int16_t));
        if (s_mic != NULL && rate != 0U && s_queue_rate == rate &&
            atomic_load_explicit(&s_mic_wanted, memory_order_relaxed)) {
            if (s_mic_count + n > MIC_SAMPLES) {
                size_t drop = s_mic_count + n - MIC_SAMPLES;
                s_mic_head = (s_mic_head + drop) % MIC_SAMPLES;
                s_mic_count -= drop;
                s_mic_drops += (uint32_t)drop;
            }
            for (size_t i = 0U; i < n; i++) {
                s_mic[(s_mic_head + s_mic_count) % MIC_SAMPLES] = samples[i];
                s_mic_count++;
            }
        }
        portEXIT_CRITICAL(&s_mux);
        buf += n * sizeof(int16_t);
        len -= (uint32_t)(n * sizeof(int16_t));
    }
}

/* Stack task: fill one SCO packet (CVSD) or one mSBC frame's PCM. 0 = wait. */
static uint32_t sco_outgoing(uint8_t *buf, uint32_t len)
{
    if (buf == NULL || (len % sizeof(int16_t)) != 0U) {
        return 0U;
    }
    size_t want = len / sizeof(int16_t);
    portENTER_CRITICAL(&s_mux);
    if (s_queue_rate == 0U || want > QUEUE_SAMPLES ||
        !bridge_sco_fill_read_ok(&s_fill, s_count * sizeof(int16_t), len)) {
        portEXIT_CRITICAL(&s_mux);
        return 0U;
    }
    size_t first = QUEUE_SAMPLES - s_head;
    if (first > want) {
        first = want;
    }
    memcpy(buf, &s_queue[s_head], first * sizeof(int16_t));
    memcpy(buf + first * sizeof(int16_t), s_queue, (want - first) * sizeof(int16_t));
    meter_add(&s_tx_meter, &s_queue[s_head], first, s_queue_rate);
    meter_add(&s_tx_meter, s_queue, want - first, s_queue_rate);
    s_head = (s_head + want) % QUEUE_SAMPLES;
    s_count -= want;
    s_tx_bytes += len;
    portEXIT_CRITICAL(&s_mux);
    return len;
}

esp_err_t output_call_audio_register(void)
{
    if (s_queue == NULL) {
        s_queue = calloc(QUEUE_SAMPLES, sizeof(int16_t));
        s_mic = calloc(MIC_SAMPLES, sizeof(int16_t));
        if (s_queue == NULL || s_mic == NULL) {
            free(s_queue);
            free(s_mic);
            s_queue = NULL;
            s_mic = NULL;
            ESP_LOGE(TAG, "no memory for the car call audio queue");
            return ESP_ERR_NO_MEM;
        }
    }
    esp_err_t error = esp_hf_ag_register_data_callback(sco_incoming, sco_outgoing);
    ESP_LOGI(TAG, "car call audio callbacks: %s", esp_err_to_name(error));
    return error;
}

void output_call_audio_sco(uint32_t rate_hz)
{
    uint32_t rate = (s_queue != NULL && (rate_hz == 8000U || rate_hz == 16000U)) ? rate_hz : 0U;
    uint32_t was = atomic_exchange(&s_rate, rate);
    output_call_audio_stats_t stats;
    output_call_audio_get_stats(&stats);
    portENTER_CRITICAL(&s_mux);
    queue_reset_locked(rate);
    portEXIT_CRITICAL(&s_mux);
    if (rate != 0U) {
        ESP_LOGI(TAG, "CARSCO open at %u Hz: the far end plays on the car's call link",
                 (unsigned)rate);
        if (was == 0U) {
            /* The car's call link is a new audio path to the same car: the S31's
             * audio flows again even though the car suspended A2DP for the call. */
            output_control_note_local_audio_started();
        }
    } else if (was != 0U) {
        ESP_LOGI(TAG, "CARSCO closed (totals: sent %u B, slips %u, car mic %u B)",
                 (unsigned)stats.tx_bytes, (unsigned)stats.slips, (unsigned)stats.rx_bytes);
        if (!output_bluetooth_audio_streaming()) {
            /* Back to the A2DP rule: audio waits for the car's next stream start. */
            output_control_invalidate_local_audio();
        }
    }
}

uint32_t output_call_audio_rate(void)
{
    return atomic_load_explicit(&s_rate, memory_order_acquire);
}

void output_call_audio_feed(const int16_t *stereo, size_t frames)
{
    uint32_t rate = atomic_load_explicit(&s_rate, memory_order_acquire);
    if (rate == 0U || stereo == NULL) {
        s_down_rate = 0U;
        return;
    }
    if (rate != s_down_rate) {
        (void)bridge_sco_down_init(&s_down, rate);
        s_down_rate = rate;
    }
    int16_t mono[FEED_SAMPLES];
    bool ready = false;
    while (frames > 0U) {
        size_t chunk = frames > FEED_SAMPLES * 3U ? FEED_SAMPLES * 3U : frames;
        size_t n = bridge_sco_down_run(&s_down, stereo, chunk, mono, FEED_SAMPLES);
        stereo += chunk * 2U;
        frames -= chunk;
        portENTER_CRITICAL(&s_mux);
        if (s_queue_rate == rate && n != 0U) {
            size_t drop = bridge_sco_fill_drop(&s_fill, s_count * sizeof(int16_t),
                                               n * sizeof(int16_t)) / sizeof(int16_t);
            if (drop > s_count) {
                drop = s_count;
            }
            s_head = (s_head + drop) % QUEUE_SAMPLES;
            s_count -= drop;
            for (size_t i = 0U; i < n && s_count < QUEUE_SAMPLES; i++) {
                s_queue[(s_head + s_count) % QUEUE_SAMPLES] = mono[i];
                s_count++;
            }
            ready = s_fill.primed || s_count * sizeof(int16_t) >= s_fill.start;
        }
        portEXIT_CRITICAL(&s_mux);
    }
    if (ready) {
        /* The stack pulls packets through sco_outgoing until it returns short. */
        esp_hf_ag_outgoing_data_ready();
    }
}

void output_call_audio_mic_wanted(bool wanted)
{
    if (atomic_exchange(&s_mic_wanted, wanted) && !wanted) {
        portENTER_CRITICAL(&s_mux);
        s_mic_head = 0U;
        s_mic_count = 0U;
        portEXIT_CRITICAL(&s_mux);
    }
}

size_t output_call_audio_take_mic(uint8_t *out, size_t cap)
{
    int16_t pcm[BRIDGE_CARMIC_FRAME_SAMPLES];
    uint32_t rate;
    portENTER_CRITICAL(&s_mux);
    rate = s_queue_rate;
    if (s_mic == NULL || rate == 0U || s_mic_count < BRIDGE_CARMIC_FRAME_SAMPLES) {
        portEXIT_CRITICAL(&s_mux);
        return 0U;
    }
    for (size_t i = 0U; i < BRIDGE_CARMIC_FRAME_SAMPLES; i++) {
        pcm[i] = s_mic[s_mic_head];
        s_mic_head = (s_mic_head + 1U) % MIC_SAMPLES;
    }
    s_mic_count -= BRIDGE_CARMIC_FRAME_SAMPLES;
    s_mic_frames++;
    portEXIT_CRITICAL(&s_mux);
    return bridge_carmic_encode(rate, pcm, BRIDGE_CARMIC_FRAME_SAMPLES, out, cap);
}

void output_call_audio_get_stats(output_call_audio_stats_t *stats)
{
    portENTER_CRITICAL(&s_mux);
    stats->tx_bytes = s_tx_bytes;
    stats->slips = s_fill.slips;
    stats->tx_level = s_tx_meter.level;
    stats->rx_bytes = s_rx_bytes;
    stats->rx_level = s_rx_meter.level;
    stats->queued = (uint32_t)(s_count * sizeof(int16_t));
    stats->mic_frames = s_mic_frames;
    stats->mic_drops = s_mic_drops;
    portEXIT_CRITICAL(&s_mux);
    stats->rate = atomic_load_explicit(&s_rate, memory_order_acquire);
}
