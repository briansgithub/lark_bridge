#ifndef OUTPUT_CONTROL_H
#define OUTPUT_CONTROL_H

#include "bridge_call.h"
#include "bridge_link.h"
#include "esp_err.h"

#include <stdbool.h>
#include <stdint.h>

esp_err_t output_control_start(void);
bool output_control_is_initialized(void);
bool output_control_link_alive(void);
bool output_control_phone_absent(void);
bool output_control_audio_allowed(void);
bool output_control_send_avrcp(uint8_t key_code, bridge_key_state_t key_state);
/* Reliable; false when there is no S31 link, the S31 lacks call control, or
 * the command is invalid. The result comes back through output_hfp_ag. */
bool output_control_send_call(const bridge_call_command_t *command);
bool output_control_report_fault(bridge_fault_code_t fault);
void output_control_set_local_ready(uint8_t ready_flags);
void output_control_invalidate_local_audio(void);
void output_control_note_local_audio_started(void);

typedef struct {
    bool initialized;
    bool link_alive;
    bool hello_valid;
    uint8_t local_ready_flags;
    uint8_t remote_ready_flags;
    uint8_t route;
    uint32_t protocol_errors;
    uint32_t reliable_failures;
} output_control_stats_t;

void output_control_get_stats(output_control_stats_t *stats);

#if CONFIG_LARKBRIDGE_TEST_IMAGE
#include "bridge_console.h"
bool output_control_test_fault(const char *kind);
void output_control_test_stats(bridge_json_t *json);
#endif

#endif
