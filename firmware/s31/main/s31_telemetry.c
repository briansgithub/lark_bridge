#include "s31_telemetry.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "aec_gate.h"
#include "audio_router.h"
#include "bridge_console.h"
#include "bt_gateway.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "presence.h"
#include "gateway_state.h"
#include "hal/usb_serial_jtag_ll.h"
#include "esp_rom_sys.h"
#include "soc/usb_serial_jtag_struct.h"
#include "link_uart.h"
#include "sdkconfig.h"
#include "uac_lark.h"

static const char *TAG = "s31_telemetry";

#if CONFIG_LARKBRIDGE_TEST_IMAGE
#define IMAGE_KIND BRIDGE_IMAGE_TEST
#else
#define IMAGE_KIND BRIDGE_IMAGE_RELEASE
#endif

#define RECORD_BYTES 2560U /* stats reach ~1.8 KB with call control and the call mic */

#if CONFIG_LARKBRIDGE_TEST_IMAGE
typedef struct {
    atomic_uint_fast32_t sequence;
    atomic_uint_fast32_t crc;
    atomic_uint_fast32_t rms;
    atomic_uint_fast32_t rms_l, rms_r, nz_blocks;
    atomic_uint_fast32_t bytes;
} tap_slot_t;

static tap_slot_t s_taps[S31_TAP_COUNT];
static const char *const TAP_NAMES[S31_TAP_COUNT] = {"i2s_out", "lark_in"};
#endif

static TaskHandle_t s_stats_task;
static TaskHandle_t s_console_task;
/* Times the console task had to kick a wedged USB TX FIFO (see console_task). */
static volatile uint32_t s_usj_kicks;
#if CONFIG_LARKBRIDGE_S31_DISABLE_SNIFF
uint32_t larkbridge_sniff_refused_count(void); /* bt_extra/lb_no_sniff.c */
uint32_t larkbridge_link_policy_masked_count(void);
#endif
#define USJ_WEDGE_MS 100U
static char s_stats_record[RECORD_BYTES];
static char s_console_record[RECORD_BYTES];

static const char *reset_name(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_POWERON:
        return "poweron";
    case ESP_RST_EXT:
        return "ext";
    case ESP_RST_SW:
        return "sw";
    case ESP_RST_PANIC:
        return "panic";
    case ESP_RST_INT_WDT:
        return "int_wdt";
    case ESP_RST_TASK_WDT:
        return "task_wdt";
    case ESP_RST_WDT:
        return "wdt";
    case ESP_RST_DEEPSLEEP:
        return "deepsleep";
    case ESP_RST_BROWNOUT:
        return "brownout";
    case ESP_RST_SDIO:
        return "sdio";
    case ESP_RST_USB:
        return "usb";
    case ESP_RST_JTAG:
        return "jtag";
    default:
        return "unknown";
    }
}

static void format_address(char *text, size_t size, const uint8_t address[6])
{
    (void)snprintf(text, size, "%02x:%02x:%02x:%02x:%02x:%02x", address[0], address[1],
                   address[2], address[3], address[4], address[5]);
}

static void emit(char *buffer, bridge_json_t *json)
{
    if (bridge_json_end(json)) {
        printf("%s\n", buffer);
    } else {
        printf("{\"t\":\"error\",\"role\":\"s31\",\"err\":\"record_overflow\"}\n");
    }
    fflush(stdout);
}

static void add_identity(bridge_json_t *json)
{
    const esp_app_desc_t *app = esp_app_get_description();
    bridge_json_str(json, "role", "s31");
    bridge_json_str(json, "version", app->version);
    bridge_json_str(json, "image", bridge_image_kind_name(IMAGE_KIND));
}

static void add_heap(bridge_json_t *json)
{
    bridge_json_object_begin(json, "heap");
    bridge_json_u32(json, "free", (uint32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT));
    bridge_json_u32(json, "min", (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
    bridge_json_u32(json, "largest",
                    (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    bridge_json_object_end(json);
}

static void add_route(bridge_json_t *json, const s31_gateway_snapshot_t *gateway)
{
    bridge_json_object_begin(json, "route");
    bridge_json_u32(json, "desired", (uint32_t)gateway->desired_route);
    bridge_json_u32(json, "authorized", (uint32_t)gateway->authorized_route);
    bridge_json_u32(json, "effective", (uint32_t)gateway->effective_route);
    bridge_json_u32(json, "generation", gateway->route_generation);
    bridge_json_object_end(json);
}

static void add_bt(bridge_json_t *json, bool with_peer)
{
    s31_bt_status_t bt;
    memset(&bt, 0, sizeof(bt));
    s31_bt_get_status(&bt);
    bridge_json_object_begin(json, "bt");
    bridge_json_i32(json, "hfp_state", bt.hfp_service_state);
    bridge_json_i32(json, "a2dp_state", bt.a2dp_connection_state);
    bridge_json_u32(json, "a2dp_rx", bt.a2dp_rx_packets);
    bridge_json_u32(json, "a2dp_bytes", bt.a2dp_rx_bytes);
    bridge_json_bool(json, "hfp_audio", bt.hfp_audio_connected);
    bridge_json_u32(json, "recycles", bt.recycles);
    bridge_json_u32(json, "lmp_to", bt.lmp_to);
    bridge_json_u32(json, "frozen_rst", bt.frozen_rst);
    bridge_json_u32(json, "sco_in", bt.sco_in);
    bridge_json_u32(json, "sco_in_len", bt.sco_in_len);
    bridge_json_u32(json, "sco_out", bt.sco_out);
    bridge_json_u32(json, "sco_out_len", bt.sco_out_len);
    bridge_json_u32(json, "sco_fix", bt.sco_fix);
    bridge_json_u32(json, "afh", bt.afh);
    bridge_json_u32(json, "conn_exists", bt.conn_exists);
    bridge_json_bool(json, "avrcp", bt.avrcp_connected);
    bridge_json_bool(json, "peer_bound", bt.peer_bound);
    bridge_json_u32(json, "intentional_disconn_count", (uint32_t)bt.intentional_disconn_count);
    bridge_json_bool(json, "reconnect_suppressed", bt.reconnect_suppressed);
    if (with_peer && bt.peer_bound) {
        char address[18];
        format_address(address, sizeof(address), bt.peer);
        bridge_json_str(json, "peer", address);
    }
    bridge_json_object_end(json);
}

static void build_stats(bridge_json_t *json, char *buffer, const char *type)
{
    s31_gateway_snapshot_t gateway;
    s31_audio_stats_t audio;
    s31_link_stats_t link;
    s31_uac_stats_t uac;

    memset(&gateway, 0, sizeof(gateway));
    memset(&audio, 0, sizeof(audio));
    memset(&link, 0, sizeof(link));
    memset(&uac, 0, sizeof(uac));
    s31_gateway_get_snapshot(&gateway);
    s31_audio_router_get_stats(&audio);
    s31_link_uart_get_stats(&link);
    s31_uac_lark_get_stats(&uac);

    bridge_json_begin(json, buffer, RECORD_BYTES, type);
    add_identity(json);
    bridge_json_u64(json, "up_ms", (uint64_t)(esp_timer_get_time() / 1000));
    bridge_json_str(json, "reset", reset_name(esp_reset_reason()));
    add_heap(json);
    bridge_json_u32(json, "ready", s31_gateway_ready_flags());
    bridge_json_u32(json, "usj_kicks", s_usj_kicks);
#if CONFIG_LARKBRIDGE_S31_DISABLE_SNIFF
    bridge_json_u32(json, "sniff_refused", larkbridge_sniff_refused_count());
    bridge_json_u32(json, "policy_masked", larkbridge_link_policy_masked_count());
#endif
    bridge_json_u32(json, "fault", (uint32_t)gateway.last_fault);
    bridge_json_bool(json, "out_link", gateway.output_link_alive);
    bridge_json_object_begin(json, "session");
    bridge_json_bool(json, "lark", gateway.session.lark_present);
    bridge_json_bool(json, "a2dp", gateway.session.a2dp_up);
    bridge_json_bool(json, "hfp", gateway.session.hfp_up);
    bridge_json_bool(json, "call", gateway.session.call_active);
    bridge_json_bool(json, "aec", gateway.session.aec_ready);
    bridge_json_object_end(json);
    s31_presence_stats_t presence;
    s31_presence_get_stats(&presence);
    bridge_json_object_begin(json, "presence");
    bridge_json_bool(json, "car", presence.car_present);
    bridge_json_bool(json, "mic", presence.mic_live);
    bridge_json_bool(json, "mic_sig", presence.mic_signal);
    bridge_json_bool(json, "in_call", presence.in_call);
    bridge_json_bool(json, "car_calls", presence.car_calls);
    bridge_json_bool(json, "rearm", presence.rearm_pending);
    bridge_json_bool(json, "slow", presence.slow_return);
    bridge_json_str(json, "wanted", s31_presence_name(presence.wanted));
    bridge_json_u32(json, "grace_ms", presence.grace_ms);
    bridge_json_u32(json, "changes", presence.changes);
    bridge_json_u32(json, "beeps", s31_audio_router_beeps_played());
    bridge_json_object_end(json);
    s31_mic_stats_t mic;
    s31_audio_router_get_mic_stats(&mic);
    bridge_json_object_begin(json, "mic");
    bridge_json_str(json, "src", mic.source == 1U ? "car" : "usb");
    bridge_json_bool(json, "usb_on", mic.usb_on);
    bridge_json_bool(json, "car", mic.car_active);
    bridge_json_u32(json, "switches", mic.switches);
    bridge_json_u32(json, "car_rx", mic.car_packets);
    bridge_json_u32(json, "car_lost", mic.car_lost);
    bridge_json_u32(json, "car_bad", mic.car_bad);
    bridge_json_u32(json, "car_slip", mic.car_slips);
    bridge_json_u32(json, "car_under", mic.car_underruns);
    bridge_json_u32(json, "car_lvl", mic.car_level);
    bridge_json_u32(json, "car_q", mic.car_queued);
    bridge_json_u32(json, "car_qmin", mic.car_q_min);
    bridge_json_u32(json, "car_qmax", mic.car_q_max);
    bridge_json_u32(json, "up_lvl", mic.up_level);
    bridge_json_object_end(json);
    bridge_call_state_t call;
    uint32_t call_cmds = 0U, call_fails = 0U;
    uint32_t call_gen = s31_bt_call_state(&call);
    s31_bt_call_counters(&call_cmds, &call_fails);
    bridge_json_object_begin(json, "callctl");
    bridge_json_bool(json, "phone", call.phone != 0U);
    bridge_json_u32(json, "call", call.call);
    bridge_json_u32(json, "setup", call.callsetup);
    bridge_json_u32(json, "held", call.held);
    bridge_json_bool(json, "voice", call.voice != 0U);
    bridge_json_u32(json, "gen", call_gen);
    bridge_json_u32(json, "cmds", call_cmds);
    bridge_json_u32(json, "fails", call_fails);
    bridge_json_object_end(json);
    add_route(json, &gateway);
    add_bt(json, false);
    bridge_json_object_begin(json, "i2s");
    bridge_json_u32(json, "fifo", audio.fifo_frames);
    bridge_json_u32(json, "write_err", audio.write_errors);
    bridge_json_u32(json, "under", audio.underruns);
    bridge_json_u32(json, "over", audio.overruns);
    bridge_json_object_end(json);
    bridge_json_object_begin(json, "uart");
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    s31_link_uart_test_stats(json);
#endif
    bridge_json_bool(json, "peer", link.peer_seen);
    bridge_json_bool(json, "hello", link.output_hello_valid);
    bridge_json_u32(json, "proto_err", link.protocol_errors);
    bridge_json_u32(json, "ovf", link.uart_fifo_ovf);
    bridge_json_u32(json, "buf_full", link.uart_buffer_full);
    bridge_json_u32(json, "frame_err", link.uart_frame_err);
    bridge_json_u32(json, "parity_err", link.uart_parity_err);
    bridge_json_u32(json, "rx_peak", link.uart_rx_peak);
    bridge_json_u32(json, "rel_fail", link.reliable_failures);
    bridge_json_u32(json, "out_fifo", link.output_fifo_frames);
    bridge_json_u32(json, "out_fifo_min", link.output_fifo_min_frames);
    bridge_json_u32(json, "out_fifo_max", link.output_fifo_max_frames);
    bridge_json_i32(json, "out_ppm", link.output_correction_ppm);
    bridge_json_object_end(json);
    bridge_json_object_begin(json, "uac");
    bridge_json_bool(json, "started", uac.capture_started);
    bridge_json_u32(json, "rx", uac.rx_packets);
    bridge_json_u32(json, "bytes", uac.rx_bytes);
    bridge_json_u32(json, "read_err", uac.read_errors);
    bridge_json_u32(json, "xfer_err", uac.transfer_errors);
    bridge_json_u32(json, "disc", uac.disconnects);
    bridge_json_u32(json, "opens", uac.opens);
    bridge_json_u32(json, "reopen", uac.reopen_attempts);
    bridge_json_u32(json, "lost", uac.events_lost);
    bridge_json_u32(json, "sig_n", uac.sig_samples);
    bridge_json_u32(json, "sig_nz", uac.sig_nonzero);
    bridge_json_u32(json, "sig_peak", uac.sig_peak);
    bridge_json_object_end(json);
    bridge_json_object_begin(json, "hwm");
    bridge_json_u32(json, "stats", (uint32_t)uxTaskGetStackHighWaterMark(s_stats_task));
    if (s_console_task != NULL) {
        bridge_json_u32(json, "console", (uint32_t)uxTaskGetStackHighWaterMark(s_console_task));
    }
    bridge_json_object_end(json);
}

/* Identity fields shared by the boot record and the `status` reply, so a host
 * that opened the port after boot still gets the full identity. */
static void add_boot_fields(bridge_json_t *json)
{
    esp_chip_info_t chip;
    uint8_t bt_address[6] = {0};
    char address[18];
    const esp_app_desc_t *app = esp_app_get_description();

    esp_chip_info(&chip);
    bool have_mac = esp_read_mac(bt_address, ESP_MAC_BT) == ESP_OK;
    format_address(address, sizeof(address), bt_address);
    bridge_json_str(json, "project", app->project_name);
    bridge_json_str(json, "idf", esp_get_idf_version());
    bridge_json_u32(json, "model", (uint32_t)chip.model);
    bridge_json_u32(json, "rev", chip.revision);
    bridge_json_u32(json, "cores", chip.cores);
    bridge_json_u32(json, "reset_code", (uint32_t)esp_reset_reason());
    bridge_json_str(json, "bt", have_mac ? address : "unavailable");
#if CONFIG_LARKBRIDGE_S31_ERASE_BONDS_ON_BOOT
    bridge_json_u32(json, "erase_bonds", 1U);
#else
    bridge_json_u32(json, "erase_bonds", 0U);
#endif
#ifdef CONFIG_LARKBRIDGE_S31_EXPERIMENTAL_AEC_UPLINK
    bridge_json_u32(json, "aec_publish", 1U);
#else
    bridge_json_u32(json, "aec_publish", 0U);
#endif
    bridge_json_u32(json, "stats_period_ms", CONFIG_LARKBRIDGE_STATS_PERIOD_MS);
}

/* Runs before the stats task exists, so it may borrow the stats buffer and
 * keep the record off app_main's small stack. */
static void emit_boot_record(void)
{
    char *buffer = s_stats_record;
    bridge_json_t json;

    bridge_json_begin(&json, buffer, RECORD_BYTES, "boot");
    add_identity(&json);
    bridge_json_str(&json, "reset", reset_name(esp_reset_reason()));
    add_boot_fields(&json);
    add_heap(&json);
    emit(buffer, &json);
}

static void stats_task(void *argument)
{
    bridge_json_t json;
    TickType_t wake = xTaskGetTickCount();
    (void)argument;
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(CONFIG_LARKBRIDGE_STATS_PERIOD_MS));
        build_stats(&json, s_stats_record, "stats");
        emit(s_stats_record, &json);
    }
}

void s31_telemetry_tap_note(s31_tap_stage_t stage, const void *pcm, size_t bytes)
{
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    if ((unsigned)stage >= S31_TAP_COUNT || pcm == NULL || bytes == 0U) {
        return;
    }
    tap_slot_t *slot = &s_taps[stage];
    uint32_t crc = bridge_crc32(0U, pcm, bytes);
    uint32_t rms = bridge_pcm16_rms((const int16_t *)pcm, bytes / sizeof(int16_t));
    bridge_pcm16_stereo_stats_t stereo;
    bridge_pcm16_stereo_stats(pcm, bytes / (2U * sizeof(int16_t)), &stereo);
    /* Odd sequence = write in progress; readers retry. One writer per stage. */
    atomic_fetch_add_explicit(&slot->sequence, 1U, memory_order_acq_rel);
    atomic_store_explicit(&slot->crc, crc, memory_order_relaxed);
    atomic_store_explicit(&slot->rms, rms, memory_order_relaxed);
    atomic_store_explicit(&slot->rms_l, stereo.rms_left, memory_order_relaxed);
    atomic_store_explicit(&slot->rms_r, stereo.rms_right, memory_order_relaxed);
    if (stereo.nonzero) atomic_fetch_add_explicit(&slot->nz_blocks, 1U, memory_order_relaxed);
    atomic_store_explicit(&slot->bytes, bytes, memory_order_relaxed);
    atomic_fetch_add_explicit(&slot->sequence, 1U, memory_order_acq_rel);
#else
    (void)stage;
    (void)pcm;
    (void)bytes;
#endif
}

static void respond_error(const char *command, const char *error)
{
    bridge_json_t json;
    bridge_json_begin(&json, s_console_record, RECORD_BYTES, "resp");
    bridge_json_str(&json, "role", "s31");
    bridge_json_str(&json, "cmd", command);
    bridge_json_bool(&json, "ok", false);
    bridge_json_str(&json, "err", error);
    emit(s_console_record, &json);
}

static void respond_selftest(void)
{
    bridge_json_t json;
    s31_gateway_snapshot_t gateway;
    s31_bt_status_t bt;
    memset(&gateway, 0, sizeof(gateway));
    memset(&bt, 0, sizeof(bt));
    s31_gateway_get_snapshot(&gateway);
    s31_bt_get_status(&bt);
    bool heap_ok = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT) >= 32768U;
    bool pass = heap_ok && gateway.i2s_ready && gateway.uart_ready && gateway.bt_stack_ready &&
                bt.hfp_profile_ready && bt.a2dp_profile_ready;
    bridge_json_begin(&json, s_console_record, RECORD_BYTES, "selftest");
    add_identity(&json);
    bridge_json_bool(&json, "pass", pass);
    bridge_json_object_begin(&json, "checks");
    bridge_json_bool(&json, "heap_min_32k", heap_ok);
    bridge_json_bool(&json, "i2s", gateway.i2s_ready);
    bridge_json_bool(&json, "uart", gateway.uart_ready);
    bridge_json_bool(&json, "bt_stack", gateway.bt_stack_ready);
    bridge_json_bool(&json, "hfp_profile", bt.hfp_profile_ready);
    bridge_json_bool(&json, "a2dp_profile", bt.a2dp_profile_ready);
    bridge_json_object_end(&json);
    emit(s_console_record, &json);
}

static void respond_tap(const char *stage_name)
{
#if CONFIG_LARKBRIDGE_TEST_IMAGE
    for (unsigned stage = 0; stage < S31_TAP_COUNT; ++stage) {
        if (strcmp(stage_name, TAP_NAMES[stage]) != 0) {
            continue;
        }
        tap_slot_t *slot = &s_taps[stage];
        uint32_t before;
        uint32_t after;
        uint32_t crc;
        uint32_t rms, rms_l, rms_r, nz_blocks;
        uint32_t bytes;
        unsigned attempts = 0;
        do {
            before = (uint32_t)atomic_load_explicit(&slot->sequence, memory_order_acquire);
            crc = (uint32_t)atomic_load_explicit(&slot->crc, memory_order_relaxed);
            rms = (uint32_t)atomic_load_explicit(&slot->rms, memory_order_relaxed);
            rms_l = atomic_load_explicit(&slot->rms_l, memory_order_relaxed);
            rms_r = atomic_load_explicit(&slot->rms_r, memory_order_relaxed);
            nz_blocks = atomic_load_explicit(&slot->nz_blocks, memory_order_relaxed);
            bytes = (uint32_t)atomic_load_explicit(&slot->bytes, memory_order_relaxed);
            after = (uint32_t)atomic_load_explicit(&slot->sequence, memory_order_acquire);
        } while ((before != after || (before & 1U) != 0U) && ++attempts < 8U);
        bridge_json_t json;
        bridge_json_begin(&json, s_console_record, RECORD_BYTES, "tap");
        add_identity(&json);
        bridge_json_str(&json, "stage", stage_name);
        bridge_json_bool(&json, "ok", before == after && (before & 1U) == 0U);
        bridge_json_u32(&json, "blocks", before / 2U);
        bridge_json_u32(&json, "bytes", bytes);
        bridge_json_str(&json, "fmt", "s16le_stereo_48k");
        bridge_json_u32(&json, "crc", crc);
        bridge_json_u32(&json, "rms", rms);
        bridge_json_u32(&json, "rms_l", rms_l);
        bridge_json_u32(&json, "rms_r", rms_r);
        bridge_json_u32(&json, "nz_blocks", nz_blocks);
        emit(s_console_record, &json);
        return;
    }
    respond_error("tap", "unknown_stage");
#else
    (void)stage_name;
    respond_error("tap", "test_image_only");
#endif
}

static void respond_tone(const bridge_console_request_t *request)
{
    uint32_t hz = 0;
    int32_t dbfs = -20;
    bool routed = strcmp(request->argv[0], "routed_i2s") == 0;
    if (request->argc == 1U) {
        hz = 0U; /* "tone off" */
    } else if (!routed && strcmp(request->argv[0], "i2s_out") != 0) {
        /* Planned stages: usb_in, hfp_in, a2dp_in (hil-rig.md section 6). */
        respond_error("tone", "stage_not_implemented");
        return;
    } else if (!bridge_console_parse_u32(request->argv[1], 20U, 20000U, &hz) ||
               !bridge_console_parse_i32(request->argv[2], -90, 0, &dbfs)) {
        respond_error("tone", "bad_args");
        return;
    }
    if (!s31_audio_router_set_test_tone(hz, dbfs, routed)) {
        respond_error("tone", "test_image_only");
        return;
    }
    bridge_json_t json;
    bridge_json_begin(&json, s_console_record, RECORD_BYTES, "resp");
    add_identity(&json);
    bridge_json_str(&json, "cmd", "tone");
    bridge_json_bool(&json, "ok", true);
    bridge_json_str(&json, "stage", hz == 0U ? "off" : request->argv[0]);
    bridge_json_u32(&json, "hz", hz);
    bridge_json_i32(&json, "dbfs", dbfs);
    emit(s_console_record, &json);
}

#if CONFIG_LARKBRIDGE_TEST_IMAGE
static bool usj_test_fault(const char *kind);
#endif

static void handle_line(const char *line)
{
    bridge_console_request_t request;
    bridge_console_result_t result = bridge_console_parse(line, IMAGE_KIND, &request);
    bridge_json_t json;

    if (result == BRIDGE_CONSOLE_EMPTY) {
        return;
    }
    if (result != BRIDGE_CONSOLE_OK) {
        respond_error(request.command != BRIDGE_CMD_INVALID
                          ? bridge_console_command_name(request.command)
                          : "?",
                      bridge_console_result_name(result));
        return;
    }
    switch (request.command) {
    case BRIDGE_CMD_STATUS:
    case BRIDGE_CMD_STATS:
        build_stats(&json, s_console_record,
                    request.command == BRIDGE_CMD_STATUS ? "status" : "stats");
        if (request.command == BRIDGE_CMD_STATUS) {
            add_boot_fields(&json);
        }
        emit(s_console_record, &json);
        break;
    case BRIDGE_CMD_SELFTEST:
        respond_selftest();
        break;
    case BRIDGE_CMD_PEERS:
        bridge_json_begin(&json, s_console_record, RECORD_BYTES, "peers");
        add_identity(&json);
        add_bt(&json, true);
        emit(s_console_record, &json);
        break;
    case BRIDGE_CMD_ROUTE: {
        s31_gateway_snapshot_t gateway;
        memset(&gateway, 0, sizeof(gateway));
        s31_gateway_get_snapshot(&gateway);
        bridge_json_begin(&json, s_console_record, RECORD_BYTES, "route");
        add_identity(&json);
        add_route(&json, &gateway);
        emit(s_console_record, &json);
        break;
    }
    case BRIDGE_CMD_TONE:
        respond_tone(&request);
        break;
    case BRIDGE_CMD_TAP:
        respond_tap(request.argv[0]);
        break;
    case BRIDGE_CMD_FAULT:
        if (strcmp(request.argv[0], "silence") == 0) {
            s31_audio_router_set_test_tone(0U, 0, false);
#if CONFIG_LARKBRIDGE_TEST_IMAGE
            s31_gateway_test_route(BRIDGE_ROUTE_SILENCE);
#endif
            s31_gateway_force_silence();
            bridge_json_begin(&json, s_console_record, RECORD_BYTES, "resp");
            add_identity(&json);
            bridge_json_str(&json, "cmd", "fault");
            bridge_json_bool(&json, "ok", true);
            bridge_json_str(&json, "kind", "silence");
            emit(s_console_record, &json);
            break;
        }
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        bool reboot = strcmp(request.argv[0], "reboot") == 0;
        if (strcmp(request.argv[0], "test_a2dp") == 0) {
            s31_gateway_test_route(BRIDGE_ROUTE_A2DP);
        } else if (strcmp(request.argv[0], "test_silence") == 0) {
            s31_gateway_test_route(BRIDGE_ROUTE_SILENCE);
        } else if (strcmp(request.argv[0], "test_off") == 0) {
            s31_gateway_test_route(-1);
        } else if (usj_test_fault(request.argv[0])) {
            /* handled */
        } else if (!reboot && !s31_link_uart_test_fault(request.argv[0]) &&
                   !s31_bt_test_fault(request.argv[0]) &&
                   !s31_aec_test_fault(request.argv[0])) {
            respond_error("fault", "unsupported_or_busy");
            break;
        }
        bridge_json_begin(&json, s_console_record, RECORD_BYTES, "resp");
        add_identity(&json);
        bridge_json_str(&json, "cmd", "fault");
        bridge_json_bool(&json, "ok", true);
        bridge_json_str(&json, "kind", request.argv[0]);
        emit(s_console_record, &json);
        if (reboot) {
            vTaskDelay(pdMS_TO_TICKS(150U));
            esp_restart();
        }
#endif
#if !CONFIG_LARKBRIDGE_TEST_IMAGE
        respond_error("fault", "kind_not_implemented");
#endif
        break;
    case BRIDGE_CMD_CALL_FWD:
        /* The switch lives on the output; the S31 always serves call commands. */
        respond_error("call_fwd", "output_only");
        break;
    case BRIDGE_CMD_CALL:
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        if (!s31_bt_call_test(request.argv[0], request.argc > 1U ? request.argv[1] : "",
                              request.argc > 2U ? request.argv[2] : "")) {
            respond_error("call", "refused_or_no_phone");
            break;
        }
        bridge_json_begin(&json, s_console_record, RECORD_BYTES, "resp");
        add_identity(&json);
        bridge_json_str(&json, "cmd", "call");
        bridge_json_bool(&json, "ok", true);
        bridge_json_str(&json, "kind", request.argv[0]);
        emit(s_console_record, &json);
#else
        respond_error("call", "test_only");
#endif
        break;
    case BRIDGE_CMD_FORGET:
        /* Bond changes stay out of v0: pairing gates use the recovery image. */
        respond_error("forget", "not_implemented");
        break;
    default:
        respond_error("?", "unknown_command");
        break;
    }
}

#if CONFIG_LARKBRIDGE_TEST_IMAGE
/* Bench probes for the console that stays silent after a USB plug-in (RX
 * still works). Each kind snapshots the IN-endpoint state first; usj_show
 * prints the last snapshot once output works again. */
static uint32_t s_usj_snap[6];
static bool s_usj_snap_valid;

static void usj_snapshot(void)
{
    s_usj_snap[0] = USB_SERIAL_JTAG.ep1_conf.val;
    s_usj_snap[1] = USB_SERIAL_JTAG.in_ep1_st.val;
    s_usj_snap[2] = USB_SERIAL_JTAG.fram_num.val;
    s_usj_snap[3] = USB_SERIAL_JTAG.int_raw.val;
    s_usj_snap[4] = USB_SERIAL_JTAG.ser_afifo_config.val;
    s_usj_snap[5] = USB_SERIAL_JTAG.bus_reset_st.val;
    s_usj_snap_valid = true;
}

static bool usj_test_fault(const char *kind)
{
    if (strcmp(kind, "usj_show") == 0) {
        printf("{\"t\":\"usj\",\"valid\":%s,\"ep1_conf\":%lu,\"in_ep1_st\":%lu,\"fram\":%lu,"
               "\"int_raw\":%lu,\"afifo\":%lu,\"bus_rst\":%lu,\"now_ep1_conf\":%lu,\"now_in_ep1_st\":%lu}\n",
               s_usj_snap_valid ? "true" : "false", (unsigned long)s_usj_snap[0],
               (unsigned long)s_usj_snap[1], (unsigned long)s_usj_snap[2],
               (unsigned long)s_usj_snap[3], (unsigned long)s_usj_snap[4],
               (unsigned long)s_usj_snap[5], (unsigned long)USB_SERIAL_JTAG.ep1_conf.val,
               (unsigned long)USB_SERIAL_JTAG.in_ep1_st.val);
        return true;
    }
    if (strcmp(kind, "usj_snap") == 0) {
        usj_snapshot();
        return true;
    }
    if (strcmp(kind, "usj_flush") == 0) {
        usj_snapshot();
        usb_serial_jtag_ll_txfifo_flush();
        return true;
    }
    if (strcmp(kind, "usj_afifo") == 0) {
        usj_snapshot();
        USB_SERIAL_JTAG.ser_afifo_config.serial_in_afifo_reset_wr = 1;
        USB_SERIAL_JTAG.ser_afifo_config.serial_in_afifo_reset_rd = 1;
        esp_rom_delay_us(10);
        USB_SERIAL_JTAG.ser_afifo_config.serial_in_afifo_reset_wr = 0;
        USB_SERIAL_JTAG.ser_afifo_config.serial_in_afifo_reset_rd = 0;
        usb_serial_jtag_ll_txfifo_flush();
        return true;
    }
    return false;
}
#endif

/* Polls the USB Serial/JTAG RX FIFO directly. The console stays on its
 * non-driver output path, so a host that is not reading can never block a
 * logging task; this task only consumes input bytes. */
static void console_task(void *argument)
{
    char line[BRIDGE_CONSOLE_MAX_LINE + 1U];
    size_t length = 0;
    bool overflow = false;
    uint32_t wedged_ms = 0;
    (void)argument;
    for (;;) {
        uint8_t chunk[32];
        uint32_t count = 0;
        /* After a USB plug-in the TX FIFO can report full while nothing is queued
         * for the host (in_ep1 idle), so output stays silent until a chip reset.
         * A write-done kick releases it (bench: 3/3). A FIFO that is merely
         * waiting for a slow host is unaffected by the extra kick. */
        if (usb_serial_jtag_ll_txfifo_writable()) {
            wedged_ms = 0;
        } else if ((wedged_ms += 20U) >= USJ_WEDGE_MS) {
            usb_serial_jtag_ll_txfifo_flush();
            ++s_usj_kicks;
            wedged_ms = 0;
        }
        if (usb_serial_jtag_ll_rxfifo_data_available()) {
            count = usb_serial_jtag_ll_read_rxfifo(chunk, sizeof(chunk));
        }
        if (count == 0U) {
            vTaskDelay(pdMS_TO_TICKS(20U));
            continue;
        }
        for (uint32_t index = 0; index < count; ++index) {
            char character = (char)chunk[index];
            if (character == '\r' || character == '\n') {
                if (overflow) {
                    respond_error("?", "too_long");
                } else if (length > 0U) {
                    line[length] = '\0';
                    handle_line(line);
                }
                length = 0;
                overflow = false;
            } else if (length < BRIDGE_CONSOLE_MAX_LINE) {
                line[length++] = character;
            } else {
                overflow = true;
            }
        }
    }
}

esp_err_t s31_telemetry_start(void)
{
    emit_boot_record();
    if (xTaskCreate(stats_task, "s31_stats", 4096, NULL, 2, &s_stats_task) != pdPASS) {
        ESP_LOGE(TAG, "could not start stats task");
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(console_task, "s31_console", 4096, NULL, 2, &s_console_task) != pdPASS) {
        ESP_LOGE(TAG, "could not start console task");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "telemetry started: image=%s stats_period_ms=%d",
             bridge_image_kind_name(IMAGE_KIND), CONFIG_LARKBRIDGE_STATS_PERIOD_MS);
    return ESP_OK;
}
