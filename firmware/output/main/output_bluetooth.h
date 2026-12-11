#ifndef OUTPUT_BLUETOOTH_H
#define OUTPUT_BLUETOOTH_H

#include "esp_err.h"
#include "sdkconfig.h"

#include "output_sink_policy.h"

#include <stdbool.h>
#include <stdint.h>

esp_err_t output_bluetooth_start(void);

/* Car UX feature 2: pairing mode, factory wipe, saved-sink management. Each
 * queues a request to the Bluetooth worker; false means the queue was full. */
bool output_bluetooth_request_pairing(void);
bool output_bluetooth_request_factory_wipe(void);
/* Forget by MRU index (address NULL) or by address. */
bool output_bluetooth_forget_sink(int index, const uint8_t *address);

typedef struct {
    output_sink_list_t sinks;
    bool pairing;
    uint32_t pairing_remaining_ms;
    bool connected;
    bool streaming;
} output_bluetooth_sinks_t;

void output_bluetooth_get_sinks(output_bluetooth_sinks_t *status);
bool output_bluetooth_stack_ready(void);
/* AVRCP TG SDP profile in effect: 13 (plain AVRCP 1.3 record, default) or 16 (IDF stock). */
uint8_t output_bluetooth_avrc_sdp_mode(void);
bool output_bluetooth_peer_connected(void);
bool output_bluetooth_car_released_for_phone(void);
/* Times the A2DP heap guard paused feeding since boot. */
uint32_t output_bluetooth_heap_guard_pauses(void);
/* Music buffers held back while the car's call link was open, since boot. */
uint32_t output_bluetooth_sco_music_skips(void);
bool output_bluetooth_audio_streaming(void);
/* The HFP AG reports a car's hands-free link (service level up/down). A car that
 * paired by searching for a phone opens only hands-free; we then open A2DP to it. */
void output_bluetooth_note_hfp_peer(const uint8_t address[6], bool connected);
#if CONFIG_LARKBRIDGE_TEST_IMAGE
/* Test-image fault hooks for Astra case 4 (lost Bluetooth events). */
bool output_bluetooth_test_fault(const char *kind);
/* Test-image peer forget: clears NVS peer, removes BT bonds, disconnects, and enters pairing mode. */
bool output_bluetooth_test_forget(void);
#endif

#endif
