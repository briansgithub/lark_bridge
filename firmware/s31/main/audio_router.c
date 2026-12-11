#include "audio_router.h"

#include <limits.h>
#include <math.h>
#include <stdatomic.h>
#include <string.h>

#include "audio_convert.h"
#include "beep.h"
#include "bridge_carmic.h"
#include "bridge_ring.h"
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "gateway_state.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "s31_config.h"
#include "s31_telemetry.h"

#define AUDIO_RING_BYTES (32U * 1024U)
#define MIC_RING_BYTES (48U * 1024U)
#define MIC_RING_PSRAM_BYTES (256U * 1024U)
#define AEC_REFERENCE_RING_BYTES (16U * 1024U)
#define AEC_REFERENCE_RING_PSRAM_BYTES (64U * 1024U)
#define AEC_OUTPUT_RING_BYTES (8U * 1024U)
#define I2S_BLOCK_FRAMES 240U
#define I2S_BLOCK_BYTES (I2S_BLOCK_FRAMES * S31_AUDIO_CHANNELS * sizeof(int16_t))
#define HFP_INPUT_CHUNK_SAMPLES 40U
#define HFP_EXPANDED_MAX_FRAMES (HFP_INPUT_CHUNK_SAMPLES * 6U)
#define HFP_UPLINK_CHUNK_SAMPLES 40U
#define A2DP_INPUT_CHUNK_FRAMES 240U
#define A2DP_OUTPUT_MAX_FRAMES 264U

static const char *TAG = "s31_audio";
static uint8_t s_a2dp_storage[AUDIO_RING_BYTES];
static uint8_t s_hfp_storage[AUDIO_RING_BYTES];
#ifndef CONFIG_SPIRAM
static uint8_t s_mic_storage[MIC_RING_BYTES];
static uint8_t s_aec_reference_storage[AEC_REFERENCE_RING_BYTES];
#endif
static uint8_t s_aec_output_storage[AEC_OUTPUT_RING_BYTES];
/* Bluedroid's BTC task stack is intentionally small. These buffers are safe as
 * static storage because the A2DP Sink callback is the sole media producer. */
static int16_t s_a2dp_input_scratch[A2DP_INPUT_CHUNK_FRAMES * 2U];
static int16_t s_a2dp_output_scratch[A2DP_OUTPUT_MAX_FRAMES * 2U];
static int16_t s_hfp_input_scratch[HFP_INPUT_CHUNK_SAMPLES];
static int16_t s_hfp_output_scratch[HFP_EXPANDED_MAX_FRAMES * 2U];
static bridge_byte_ring_t s_a2dp_ring;
static bridge_byte_ring_t s_hfp_ring;
static bridge_byte_ring_t s_mic_ring;
static bridge_byte_ring_t s_aec_reference_ring;
static bridge_byte_ring_t s_aec_output_ring;
static s31_stereo_resampler_t s_a2dp_resampler;
static i2s_chan_handle_t s_i2s_tx;
static atomic_int s_route;
static atomic_bool s_uplink_ready;
static atomic_bool s_aec_output_reset_requested;
static atomic_bool s_a2dp_reset_requested;
static atomic_bool s_a2dp_flush_requested;
static atomic_uint_fast32_t s_aec_generation;
static atomic_uint_fast32_t s_hfp_rate_hz;
static atomic_uint_fast32_t s_a2dp_rate_hz;
static atomic_uint_fast32_t s_write_errors;
static atomic_uint_fast32_t s_underruns;
static atomic_uint_fast32_t s_overruns;
static uint32_t s_uplink_consec_underruns;
/* The car's mic (forwarded calls): link task writes, HFP uplink reads. */
static portMUX_TYPE s_carmic_mux = portMUX_INITIALIZER_UNLOCKED;
static bridge_carmic_t s_carmic;
/* A USB mic (the Lark or another) transmits now: it wins over the car's mic. */
static atomic_bool s_usb_mic_on;
/* Only the HFP uplink callback touches the fade. */
static bridge_mic_fade_t s_mic_fade;
/* Mean |sample| sent to the phone over about a second (test and telemetry). */
static atomic_uint_fast32_t s_uplink_level;
static uint64_t s_uplink_sum;
static uint32_t s_uplink_n;
/* Alert beep request: duration in ms (0 = none) and pitch; consumed by the writer. */
static atomic_uint_fast32_t s_beep_request_ms;
static atomic_uint_fast32_t s_beep_hz;
static atomic_uint_fast32_t s_beeps_played;
#if CONFIG_LARKBRIDGE_TEST_IMAGE
/* Test-image stage-isolation tone at I2S-out: 0 Hz means off. */
static atomic_uint_fast32_t s_tone_hz;
static atomic_int s_tone_dbfs;
static atomic_bool s_tone_routed;

static void fill_test_tone(int16_t *block, size_t frames, float *phase, uint32_t hz)
{
    int dbfs = atomic_load_explicit(&s_tone_dbfs, memory_order_acquire);
    float amplitude = 32767.0f * powf(10.0f, (float)dbfs / 20.0f);
    float step = 2.0f * (float)M_PI * (float)hz / (float)S31_AUDIO_SAMPLE_RATE_HZ;
    for (size_t frame = 0; frame < frames; ++frame) {
        int16_t sample = (int16_t)lrintf(amplitude * sinf(*phase));
        /* Channel-order marker for H4: left carries the tone, right is its
         * inverse at half amplitude, so right == -(left / 2) sample for
         * sample and the two channels differ by 6 dB. */
        block[frame * 2U] = sample;
        block[frame * 2U + 1U] = (int16_t)(-(sample / 2));
        *phase += step;
        if (*phase >= 2.0f * (float)M_PI) {
            *phase -= 2.0f * (float)M_PI;
        }
    }
}
#endif

static size_t write_aligned_ring(bridge_byte_ring_t *ring, const uint8_t *pcm,
                                 size_t length, size_t frame_bytes);

static void request_aec_reset(void)
{
    atomic_fetch_add_explicit(&s_aec_generation, 1U, memory_order_acq_rel);
    atomic_store_explicit(&s_aec_output_reset_requested, true, memory_order_release);
}

static void discard_ring(bridge_byte_ring_t *ring)
{
    uint8_t discard[256];
    while (bridge_byte_ring_read(ring, discard, sizeof(discard)) != 0U) {
    }
}

static void i2s_writer_task(void *argument)
{
    uint8_t block[I2S_BLOCK_BYTES];
    int16_t reference[I2S_BLOCK_FRAMES / 3U];
    bool writer_ready = false;
    bridge_route_t previous_route = BRIDGE_ROUTE_SILENCE;
    s31_beep_t beep = {0};
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    float tone_phase = 0.0f;
#endif
    (void)argument;

    for (;;) {
        bridge_route_t route = (bridge_route_t)atomic_load_explicit(&s_route, memory_order_acquire);
        bridge_byte_ring_t *source = NULL;
        size_t count = 0;
        size_t bytes_written = 0;

        if (atomic_exchange_explicit(&s_a2dp_flush_requested, false,
                                     memory_order_acq_rel)) {
            discard_ring(&s_a2dp_ring);
        }

        if (route != previous_route) {
            discard_ring(&s_a2dp_ring);
            discard_ring(&s_hfp_ring);
            previous_route = route;
        }
        if (route == BRIDGE_ROUTE_A2DP) {
            source = &s_a2dp_ring;
        } else if (route == BRIDGE_ROUTE_HFP) {
            source = &s_hfp_ring;
        }
        if (source != NULL) {
            count = bridge_byte_ring_read(source, block, sizeof(block));
        }
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        uint32_t tone_hz = (uint32_t)atomic_load_explicit(&s_tone_hz, memory_order_acquire);
        if (route != BRIDGE_ROUTE_A2DP && atomic_load(&s_tone_routed)) tone_hz = 0;
#else
        const uint32_t tone_hz = 0U;
#endif
        if (count < sizeof(block)) {
            memset(block + count, 0, sizeof(block) - count);
            /* The test tone replaces the source, so an empty ring under it is
             * not an underrun (H5 runs the tone with no phone attached). */
            if (source != NULL && tone_hz == 0U) {
                atomic_fetch_add_explicit(&s_underruns, 1U, memory_order_relaxed);
            }
        }
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        if (tone_hz != 0U) {
            fill_test_tone((int16_t *)block, I2S_BLOCK_FRAMES, &tone_phase, tone_hz);
        }
#endif
        uint32_t beep_ms = (uint32_t)atomic_exchange_explicit(&s_beep_request_ms, 0U,
                                                               memory_order_acq_rel);
        if (beep_ms != 0U) {
            s31_beep_start(&beep, (uint32_t)atomic_load(&s_beep_hz), beep_ms,
                           S31_ALERT_BEEP_DBFS, S31_AUDIO_SAMPLE_RATE_HZ);
            atomic_fetch_add_explicit(&s_beeps_played, 1U, memory_order_relaxed);
        }
        if (beep.total_frames != 0U) {
            s31_beep_mix(&beep, (int16_t *)block, I2S_BLOCK_FRAMES);
        }
        esp_err_t result = i2s_channel_write(s_i2s_tx, block, sizeof(block), &bytes_written, 1000U);
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        if (result == ESP_OK && bytes_written == sizeof(block)) {
            s31_telemetry_tap_note(S31_TAP_I2S_OUT, block, sizeof(block));
        }
#endif
        bool complete = result == ESP_OK && bytes_written == sizeof(block);
        if (complete != writer_ready) {
            writer_ready = complete;
            s31_gateway_set_i2s_ready(complete);
        }
        if (!complete) {
            atomic_fetch_add_explicit(&s_write_errors, 1U, memory_order_relaxed);
            ESP_LOGE(TAG, "I2S write failed: %s (%u/%u bytes)", esp_err_to_name(result),
                     (unsigned)bytes_written, (unsigned)sizeof(block));
            if (route == BRIDGE_ROUTE_HFP) {
                request_aec_reset();
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        } else if (route == BRIDGE_ROUTE_HFP) {
            /* Tap what was actually emitted, including any underrun zeros.
             * Queue-time HFP PCM is not an acoustic reference because the I2S
             * ring and its zero-fill policy can change the rendered stream. */
            size_t samples = s31_downsample_48k_stereo_to_mono(
                (const int16_t *)block, I2S_BLOCK_FRAMES, 16000U,
                reference, sizeof(reference) / sizeof(reference[0]));
            size_t reference_bytes = samples * sizeof(reference[0]);
            if (samples != sizeof(reference) / sizeof(reference[0]) ||
                write_aligned_ring(&s_aec_reference_ring,
                                   (const uint8_t *)reference,
                                   reference_bytes, sizeof(reference[0])) !=
                    reference_bytes) {
                request_aec_reset();
            }
        }
    }
}

esp_err_t s31_audio_router_init(void)
{
    uint8_t *mic_storage = NULL;
    size_t mic_storage_bytes = 0U;
    uint8_t *ref_storage = NULL;
    size_t ref_storage_bytes = 0U;
#ifdef CONFIG_SPIRAM
    mic_storage = heap_caps_malloc(MIC_RING_PSRAM_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (mic_storage != NULL) {
        mic_storage_bytes = MIC_RING_PSRAM_BYTES;
    } else {
        mic_storage = heap_caps_malloc(MIC_RING_BYTES, MALLOC_CAP_8BIT);
        mic_storage_bytes = MIC_RING_BYTES;
    }
    ref_storage = heap_caps_malloc(AEC_REFERENCE_RING_PSRAM_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ref_storage != NULL) {
        ref_storage_bytes = AEC_REFERENCE_RING_PSRAM_BYTES;
    } else {
        ref_storage = heap_caps_malloc(AEC_REFERENCE_RING_BYTES, MALLOC_CAP_8BIT);
        ref_storage_bytes = AEC_REFERENCE_RING_BYTES;
    }
#else
    mic_storage = s_mic_storage;
    mic_storage_bytes = sizeof(s_mic_storage);
    ref_storage = s_aec_reference_storage;
    ref_storage_bytes = sizeof(s_aec_reference_storage);
#endif
    if (mic_storage == NULL || ref_storage == NULL ||
        !bridge_byte_ring_init(&s_a2dp_ring, s_a2dp_storage, sizeof(s_a2dp_storage)) ||
        !bridge_byte_ring_init(&s_hfp_ring, s_hfp_storage, sizeof(s_hfp_storage)) ||
        !bridge_byte_ring_init(&s_mic_ring, mic_storage, mic_storage_bytes) ||
        !bridge_byte_ring_init(&s_aec_reference_ring, ref_storage, ref_storage_bytes) ||
        !bridge_byte_ring_init(&s_aec_output_ring, s_aec_output_storage,
                               sizeof(s_aec_output_storage))) {
        return ESP_ERR_INVALID_STATE;
    }
    atomic_init(&s_route, BRIDGE_ROUTE_SILENCE);
    atomic_init(&s_uplink_ready, false);
    atomic_init(&s_usb_mic_on, false);
    bridge_carmic_init(&s_carmic);
    bridge_mic_fade_init(&s_mic_fade, BRIDGE_MIC_USB);
    s31_stereo_resampler_reset(&s_a2dp_resampler);
    atomic_init(&s_aec_output_reset_requested, true);
    atomic_init(&s_a2dp_reset_requested, true);
    atomic_init(&s_a2dp_flush_requested, false);
    atomic_init(&s_aec_generation, 1U);
    atomic_init(&s_hfp_rate_hz, 16000U);
    atomic_init(&s_a2dp_rate_hz, 48000U);
    atomic_init(&s_underruns, 0U);
    atomic_init(&s_overruns, 0U);

    i2s_chan_config_t channel_config = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    esp_err_t result = i2s_new_channel(&channel_config, &s_i2s_tx, NULL);
    if (result != ESP_OK) {
        return result;
    }
    const i2s_std_config_t standard_config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(S31_AUDIO_SAMPLE_RATE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = S31_I2S_BCLK_GPIO,
            .ws = S31_I2S_WS_GPIO,
            .dout = S31_I2S_DATA_GPIO,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    result = i2s_channel_init_std_mode(s_i2s_tx, &standard_config);
    if (result == ESP_OK) {
        result = i2s_channel_enable(s_i2s_tx);
    }
    if (result != ESP_OK) {
        i2s_del_channel(s_i2s_tx);
        s_i2s_tx = NULL;
        return result;
    }
    if (xTaskCreatePinnedToCore(i2s_writer_task, "s31_i2s_tx", 4096, NULL, 11, NULL, 0) != pdPASS) {
        i2s_channel_disable(s_i2s_tx);
        i2s_del_channel(s_i2s_tx);
        s_i2s_tx = NULL;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "I2S TX ready: 48 kHz/S16/stereo, BCLK=%d WS=%d DATA=%d",
             S31_I2S_BCLK_GPIO, S31_I2S_WS_GPIO, S31_I2S_DATA_GPIO);
    return ESP_OK;
}

void s31_audio_router_set_route(bridge_route_t route)
{
    int previous = atomic_exchange_explicit(&s_route, (int)route, memory_order_acq_rel);
    if (previous != (int)route) {
        request_aec_reset();
    }
}

void s31_audio_router_set_uplink_ready(bool ready)
{
    if (!ready) {
        atomic_store_explicit(&s_aec_output_reset_requested, true, memory_order_release);
    }
    atomic_store_explicit(&s_uplink_ready, ready, memory_order_release);
}

void s31_audio_router_set_hfp_rate(uint32_t sample_rate_hz)
{
    if (sample_rate_hz == 8000U || sample_rate_hz == 16000U) {
        uint32_t previous = (uint32_t)atomic_exchange_explicit(
            &s_hfp_rate_hz, sample_rate_hz, memory_order_acq_rel);
        if (previous != sample_rate_hz) {
            request_aec_reset();
        }
    }
}

void s31_audio_router_set_a2dp_rate(uint32_t sample_rate_hz)
{
    if (sample_rate_hz == 44100U || sample_rate_hz == 48000U) {
        atomic_store_explicit(&s_a2dp_rate_hz, sample_rate_hz, memory_order_release);
        atomic_store_explicit(&s_a2dp_reset_requested, true, memory_order_release);
        atomic_store_explicit(&s_a2dp_flush_requested, true, memory_order_release);
    }
}

static size_t write_aligned_ring(bridge_byte_ring_t *ring, const uint8_t *pcm, size_t length,
                                 size_t frame_bytes)
{
    if (ring == NULL || pcm == NULL || length == 0U || frame_bytes == 0U ||
        (length % frame_bytes) != 0U || bridge_byte_ring_space(ring) < length) {
        atomic_fetch_add_explicit(&s_overruns, 1U, memory_order_relaxed);
        return 0U;
    }
    /* With one producer per ring and a consumer that only creates space, this
     * admission check makes the byte-ring write whole-frame atomic. */
    return bridge_byte_ring_write(ring, pcm, length);
}

size_t s31_audio_router_write_a2dp(const uint8_t *pcm, size_t length)
{
    if (pcm == NULL || length == 0U || (length % 4U) != 0U ||
        atomic_load_explicit(&s_route, memory_order_acquire) != BRIDGE_ROUTE_A2DP) {
        return 0U;
    }
    uint32_t rate = atomic_load_explicit(&s_a2dp_rate_hz, memory_order_acquire);
    if (atomic_exchange_explicit(&s_a2dp_reset_requested, false, memory_order_acq_rel)) {
        s31_stereo_resampler_reset(&s_a2dp_resampler);
    }
    if (rate == 48000U) {
        return write_aligned_ring(&s_a2dp_ring, pcm, length, 4U);
    }
    if (rate != 44100U) {
        return 0U;
    }

    size_t consumed_frames = 0U;
    size_t input_frames = length / 4U;
    while (consumed_frames < input_frames) {
        size_t chunk_frames = input_frames - consumed_frames;
        if (chunk_frames > A2DP_INPUT_CHUNK_FRAMES) {
            chunk_frames = A2DP_INPUT_CHUNK_FRAMES;
        }
        memcpy(s_a2dp_input_scratch, pcm + consumed_frames * 4U, chunk_frames * 4U);
        size_t output_frames = s31_resample_44100_to_48000_stereo(
            &s_a2dp_resampler, s_a2dp_input_scratch, chunk_frames,
            s_a2dp_output_scratch, A2DP_OUTPUT_MAX_FRAMES);
        if (output_frames != 0U) {
            (void)write_aligned_ring(&s_a2dp_ring,
                                     (const uint8_t *)s_a2dp_output_scratch,
                                     output_frames * 4U, 4U);
        }
        consumed_frames += chunk_frames;
    }
    return length;
}

size_t s31_audio_router_write_hfp_downlink(const uint8_t *pcm, size_t length)
{
    size_t consumed = 0;
    size_t total_written = 0;
    uint32_t rate = atomic_load_explicit(&s_hfp_rate_hz, memory_order_acquire);

    if (pcm == NULL || (length % sizeof(int16_t)) != 0U ||
        atomic_load_explicit(&s_route, memory_order_acquire) != BRIDGE_ROUTE_HFP) {
        return 0U;
    }
    while (consumed < length) {
        size_t input_bytes = length - consumed;
        if (input_bytes > sizeof(s_hfp_input_scratch)) {
            input_bytes = sizeof(s_hfp_input_scratch);
        }
        memcpy(s_hfp_input_scratch, pcm + consumed, input_bytes);
        size_t frames = s31_expand_mono_to_48k_stereo(s_hfp_input_scratch,
                                                       input_bytes / sizeof(int16_t),
                                                       rate, s_hfp_output_scratch,
                                                       HFP_EXPANDED_MAX_FRAMES);
        size_t output_bytes = frames * 2U * sizeof(int16_t);
        size_t speaker_written = write_aligned_ring(
            &s_hfp_ring, (const uint8_t *)s_hfp_output_scratch, output_bytes, 4U);
        if (speaker_written != output_bytes) {
            request_aec_reset();
            break;
        }
        total_written += speaker_written;
        consumed += input_bytes;
    }
    return total_written;
}

size_t s31_audio_router_write_lark(const uint8_t *pcm, size_t length)
{
    if (pcm == NULL || length == 0U || (length % 4U) != 0U) {
        return 0U;
    }
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    s31_telemetry_tap_note(S31_TAP_LARK_IN, pcm, length);
#endif
    if (atomic_load_explicit(&s_route, memory_order_acquire) != BRIDGE_ROUTE_HFP) {
        return 0U;
    }
    size_t written = write_aligned_ring(&s_mic_ring, pcm, length, 4U);
    if (written != length) {
        request_aec_reset();
    }
    return written;
}

size_t s31_audio_router_read_lark_for_aec(uint8_t *pcm, size_t length)
{
    if (pcm == NULL || length == 0U || (length % 4U) != 0U ||
        bridge_byte_ring_count(&s_mic_ring) < length) {
        return 0U;
    }
    return bridge_byte_ring_read(&s_mic_ring, pcm, length);
}

bool s31_audio_router_read_aec_inputs(uint8_t *mic_48k_stereo, size_t mic_length,
                                      uint8_t *reference_16k_mono,
                                      size_t reference_length)
{
    if (mic_48k_stereo == NULL || reference_16k_mono == NULL || mic_length == 0U ||
        reference_length == 0U || (mic_length % 4U) != 0U ||
        (reference_length % sizeof(int16_t)) != 0U ||
        bridge_byte_ring_count(&s_mic_ring) < mic_length ||
        bridge_byte_ring_count(&s_aec_reference_ring) < reference_length) {
        return false;
    }
    return bridge_byte_ring_read(&s_mic_ring, mic_48k_stereo, mic_length) == mic_length &&
           bridge_byte_ring_read(&s_aec_reference_ring, reference_16k_mono,
                                 reference_length) == reference_length;
}

void s31_audio_router_aec_ring_bytes(size_t *mic, size_t *reference)
{
    if (mic != NULL) {
        *mic = bridge_byte_ring_count(&s_mic_ring);
    }
    if (reference != NULL) {
        *reference = bridge_byte_ring_count(&s_aec_reference_ring);
    }
}

int32_t s31_audio_router_aec_fill_difference_samples(void)
{
    /* Normalize both FIFO depths to 16-kHz mono sample time. The value is
     * observed, not used as an absolute delay: the AEC worker captures its
     * desired offset after the configured startup alignment. */
    size_t mic_16k_samples = bridge_byte_ring_count(&s_mic_ring) / (4U * 3U);
    size_t reference_samples =
        bridge_byte_ring_count(&s_aec_reference_ring) / sizeof(int16_t);
    int64_t difference = (int64_t)mic_16k_samples - (int64_t)reference_samples;
    if (difference > INT32_MAX) {
        return INT32_MAX;
    }
    if (difference < INT32_MIN) {
        return INT32_MIN;
    }
    return (int32_t)difference;
}

size_t s31_audio_router_aec_output_bytes(void)
{
    return bridge_byte_ring_count(&s_aec_output_ring);
}

void s31_audio_router_reset_aec_inputs(void)
{
    /* The AEC worker is the sole consumer of both input rings. */
    discard_ring(&s_mic_ring);
    discard_ring(&s_aec_reference_ring);
    atomic_store_explicit(&s_aec_output_reset_requested, true, memory_order_release);
}

void s31_audio_router_reset_aec_stream(void)
{
    request_aec_reset();
}

uint32_t s31_audio_router_aec_generation(void)
{
    return (uint32_t)atomic_load_explicit(&s_aec_generation, memory_order_acquire);
}

size_t s31_audio_router_write_aec_output(const uint8_t *pcm, size_t length)
{
    if (pcm == NULL || length == 0U || (length % sizeof(int16_t)) != 0U) {
        return 0U;
    }
    /* Absorb small long-term clock drift and Bluedroid eSCO TX bursts between
     * S31 I2S (AEC producer) and remote BT HFP SCO TX (uplink consumer) without
     * resetting the AEC engine: gently trim/pad 1-2 samples when the post-AEC
     * output FIFO drifts outside [96 ms, 176 ms] at 16 kHz mono. */
    if (atomic_load_explicit(&s_uplink_ready, memory_order_acquire)) {
        size_t fill = bridge_byte_ring_count(&s_aec_output_ring);
        if (fill > 5632U && length > sizeof(int16_t)) {
            /* S31 I2S slightly faster than SCO TX: trim 1 sample. */
            size_t written = write_aligned_ring(&s_aec_output_ring, pcm,
                                                length - sizeof(int16_t),
                                                sizeof(int16_t));
            return written == length - sizeof(int16_t) ? length : written;
        }
        if (fill < 3072U &&
            bridge_byte_ring_space(&s_aec_output_ring) >= length + 2U * sizeof(int16_t)) {
            /* SCO TX slightly faster than S31 I2S: pad 1-2 samples (hold last). */
            size_t pad = fill < 2560U ? 2U : 1U;
            size_t written = write_aligned_ring(&s_aec_output_ring, pcm, length,
                                                sizeof(int16_t));
            if (written == length) {
                for (size_t p = 0U; p < pad; ++p) {
                    (void)write_aligned_ring(&s_aec_output_ring,
                                             pcm + length - sizeof(int16_t),
                                             sizeof(int16_t), sizeof(int16_t));
                }
            }
            return written;
        }
    }
    return write_aligned_ring(&s_aec_output_ring, pcm, length, sizeof(int16_t));
}

static uint32_t router_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

bool s31_audio_router_write_car_mic(uint16_t sequence, const uint8_t *payload, size_t length)
{
    portENTER_CRITICAL(&s_carmic_mux);
    bool ok = bridge_carmic_push(&s_carmic, sequence, payload, length, router_now_ms());
    portEXIT_CRITICAL(&s_carmic_mux);
    return ok;
}

void s31_audio_router_set_usb_mic_on(bool on)
{
    atomic_store_explicit(&s_usb_mic_on, on, memory_order_release);
}

void s31_audio_router_get_mic_stats(s31_mic_stats_t *stats)
{
    if (stats == NULL) {
        return;
    }
    uint32_t now = router_now_ms();
    portENTER_CRITICAL(&s_carmic_mux);
    stats->car_active = bridge_carmic_active(&s_carmic, now);
    stats->car_packets = s_carmic.packets;
    stats->car_lost = s_carmic.lost;
    stats->car_bad = s_carmic.bad;
    stats->car_slips = s_carmic.slips;
    stats->car_underruns = s_carmic.underruns;
    stats->car_level = s_carmic.level;
    stats->car_queued = (uint32_t)s_carmic.count;
    bridge_carmic_take_depth(&s_carmic, &stats->car_q_min, &stats->car_q_max);
    portEXIT_CRITICAL(&s_carmic_mux);
    stats->usb_on = atomic_load_explicit(&s_usb_mic_on, memory_order_acquire);
    stats->source = s_mic_fade.current;
    stats->switches = s_mic_fade.switches;
    stats->up_level = (uint32_t)atomic_load_explicit(&s_uplink_level, memory_order_relaxed);
}

/* The phone's call uplink: the USB mic after the AEC while it transmits, else the
 * car's mic when the car sends it (forwarded call), with a short fade between them. */
uint32_t s31_audio_router_fill_hfp_uplink(uint8_t *pcm, uint32_t length)
{
    /* Static: the Bluetooth stack's task that calls this has a small stack, and
     * it is the only caller. */
    static int16_t usb[HFP_UPLINK_CHUNK_SAMPLES * 2U];
    static int16_t car[HFP_UPLINK_CHUNK_SAMPLES * 2U];
    static int16_t mixed[HFP_UPLINK_CHUNK_SAMPLES * 2U];
    const int16_t *const sources[BRIDGE_MIC_SOURCES] = {usb, car};
    uint32_t rate = atomic_load_explicit(&s_hfp_rate_hz, memory_order_acquire);
    uint32_t requested_samples = length / sizeof(int16_t);
    uint32_t produced_total = 0;

    if (pcm == NULL || requested_samples == 0U || (length % sizeof(int16_t)) != 0U) {
        return 0U;
    }
    if (atomic_exchange_explicit(&s_aec_output_reset_requested, false,
                                 memory_order_acq_rel)) {
        discard_ring(&s_aec_output_ring);
        s_uplink_consec_underruns = 0U;
    }

    /* Sources: the processed-AEC ring and the car's mic. Raw LARK capture is
     * never an uplink source, even if readiness is set incorrectly. */
    bool usb_ready = atomic_load_explicit(&s_uplink_ready, memory_order_acquire);
    portENTER_CRITICAL(&s_carmic_mux);
    bool car_live = bridge_carmic_active(&s_carmic, router_now_ms());
    portEXIT_CRITICAL(&s_carmic_mux);
    /* The USB mic wins while it transmits and its AEC output flows. */
    bool usb_wins = usb_ready && atomic_load_explicit(&s_usb_mic_on, memory_order_acquire);
    bridge_mic_source_t target = (car_live && !usb_wins) ? BRIDGE_MIC_CAR : BRIDGE_MIC_USB;
    if (!usb_ready && !car_live && s_mic_fade.current == BRIDGE_MIC_USB) {
        atomic_store_explicit(&s_uplink_level, 0U, memory_order_relaxed);
        memset(pcm, 0, length);
        return length;
    }
    while (produced_total < requested_samples) {
        uint32_t chunk_samples = requested_samples - produced_total;
        if (chunk_samples > HFP_UPLINK_CHUNK_SAMPLES) {
            chunk_samples = HFP_UPLINK_CHUNK_SAMPLES;
        }
        uint32_t factor = rate == 8000U ? 2U : 1U;
        size_t input_samples = (size_t)chunk_samples * factor;
        size_t input_bytes = input_samples * sizeof(int16_t);
        if (usb_ready) {
            size_t received = bridge_byte_ring_read(&s_aec_output_ring, (uint8_t *)usb, input_bytes);
            if (received != input_bytes) {
                /* Silence for the rest of this request, as before the car mic. */
                usb_ready = false;
                atomic_fetch_add_explicit(&s_underruns, 1U, memory_order_relaxed);
                if (++s_uplink_consec_underruns >= 8U) {
                    s_uplink_consec_underruns = 0U;
                    atomic_store_explicit(&s_uplink_ready, false, memory_order_release);
                    request_aec_reset();
                }
            } else {
                s_uplink_consec_underruns = 0U;
            }
        }
        if (!usb_ready) {
            memset(usb, 0, input_bytes);
        }
        if (car_live) {
            portENTER_CRITICAL(&s_carmic_mux);
            (void)bridge_carmic_read(&s_carmic, car, input_samples);
            portEXIT_CRITICAL(&s_carmic_mux);
        } else {
            memset(car, 0, input_bytes);
        }
        bridge_mic_fade_run(&s_mic_fade, target, sources, mixed, input_samples);
        int16_t *destination = (int16_t *)(pcm + produced_total * sizeof(int16_t));
        for (uint32_t index = 0U; index < chunk_samples; ++index) {
            if (factor == 1U) {
                destination[index] = mixed[index];
            } else {
                destination[index] = (int16_t)(((int32_t)mixed[index * 2U] +
                                                mixed[index * 2U + 1U]) /
                                               2);
            }
            int32_t value = destination[index];
            s_uplink_sum += (uint64_t)(value < 0 ? -value : value);
        }
        s_uplink_n += chunk_samples;
        if (s_uplink_n >= rate) {
            atomic_store_explicit(&s_uplink_level, (uint32_t)(s_uplink_sum / s_uplink_n),
                                  memory_order_relaxed);
            s_uplink_sum = 0U;
            s_uplink_n = 0U;
        }
        produced_total += chunk_samples;
    }
    return length;
}

void s31_audio_router_get_stats(s31_audio_stats_t *stats)
{
    bridge_route_t route;
    size_t bytes = 0;
    if (stats == NULL) {
        return;
    }
    route = (bridge_route_t)atomic_load_explicit(&s_route, memory_order_acquire);
    if (route == BRIDGE_ROUTE_A2DP) {
        bytes = bridge_byte_ring_count(&s_a2dp_ring);
    } else if (route == BRIDGE_ROUTE_HFP) {
        bytes = bridge_byte_ring_count(&s_hfp_ring);
    }
    size_t frames = bytes / 4U;
    stats->fifo_frames = frames > UINT16_MAX ? UINT16_MAX : (uint16_t)frames;
    stats->write_errors = (uint32_t)atomic_load_explicit(&s_write_errors, memory_order_relaxed);
    stats->underruns = (uint32_t)atomic_load_explicit(&s_underruns, memory_order_relaxed);
    stats->overruns = (uint32_t)atomic_load_explicit(&s_overruns, memory_order_relaxed);
}

void s31_audio_router_beep(uint32_t hz, uint32_t ms)
{
    atomic_store(&s_beep_hz, hz);
    atomic_store_explicit(&s_beep_request_ms, ms, memory_order_release);
}

uint32_t s31_audio_router_beeps_played(void)
{
    return (uint32_t)atomic_load_explicit(&s_beeps_played, memory_order_relaxed);
}

bool s31_audio_router_set_test_tone(uint32_t hz, int32_t dbfs, bool routed)
{
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    atomic_store(&s_tone_routed, routed);
    atomic_store_explicit(&s_tone_dbfs, (int)dbfs, memory_order_release);
    atomic_store_explicit(&s_tone_hz, hz, memory_order_release);
    return true;
#else
    (void)hz;
    (void)dbfs;
    (void)routed;
    return false;
#endif
}
