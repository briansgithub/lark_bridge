#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge_call.h"
#include "bridge_console.h"
#include "bridge_link.h"
#include "bridge_protocol.h"

static int failures;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);   \
            ++failures;                                                                \
        }                                                                              \
    } while (0)

static bridge_call_command_t cmd(uint8_t id, uint8_t kind, const char *arg)
{
    bridge_call_command_t c;
    memset(&c, 0, sizeof(c));
    c.id = id;
    c.kind = kind;
    snprintf(c.arg, sizeof(c.arg), "%s", arg);
    return c;
}

static void test_command_round_trip(void)
{
    uint8_t payload[BRIDGE_CALL_COMMAND_PAYLOAD_SIZE];
    bridge_call_command_t in = cmd(7, BRIDGE_CALL_CMD_DIAL, "+15550100");
    bridge_call_command_t out;
    CHECK(bridge_call_command_encode(&in, payload, sizeof(payload)) == sizeof(payload));
    CHECK(bridge_call_command_decode(payload, sizeof(payload), &out));
    CHECK(out.id == 7 && out.kind == BRIDGE_CALL_CMD_DIAL && strcmp(out.arg, "+15550100") == 0);

    in = cmd(8, BRIDGE_CALL_CMD_HANGUP, "");
    CHECK(bridge_call_command_encode(&in, payload, sizeof(payload)) == sizeof(payload));
    CHECK(bridge_call_command_decode(payload, sizeof(payload), &out));
    CHECK(out.kind == BRIDGE_CALL_CMD_HANGUP && out.arg[0] == '\0');

    in = cmd(9, BRIDGE_CALL_CMD_DTMF, "#");
    CHECK(bridge_call_command_encode(&in, payload, sizeof(payload)) == sizeof(payload));
    CHECK(bridge_call_command_decode(payload, sizeof(payload), &out) && out.arg[0] == '#');
}

static void test_command_rejects_bad_input(void)
{
    uint8_t payload[BRIDGE_CALL_COMMAND_PAYLOAD_SIZE];
    bridge_call_command_t c = cmd(1, BRIDGE_CALL_CMD_DIAL, "");
    CHECK(bridge_call_command_encode(&c, payload, sizeof(payload)) == 0U); /* empty number */
    c = cmd(1, BRIDGE_CALL_CMD_DIAL, "555;0100");
    CHECK(bridge_call_command_encode(&c, payload, sizeof(payload)) == 0U); /* AT injection */
    c = cmd(1, BRIDGE_CALL_CMD_HANGUP, "1");
    CHECK(bridge_call_command_encode(&c, payload, sizeof(payload)) == 0U); /* stray arg */
    c = cmd(1, BRIDGE_CALL_CMD_DTMF, "12");
    CHECK(bridge_call_command_encode(&c, payload, sizeof(payload)) == 0U);
    c = cmd(1, 99, "");
    CHECK(bridge_call_command_encode(&c, payload, sizeof(payload)) == 0U);
    c = cmd(1, BRIDGE_CALL_CMD_ANSWER, "");
    CHECK(bridge_call_command_encode(&c, payload, sizeof(payload) - 1U) == 0U);

    bridge_call_command_t out;
    c = cmd(1, BRIDGE_CALL_CMD_DIAL, "5550100");
    CHECK(bridge_call_command_encode(&c, payload, sizeof(payload)) == sizeof(payload));
    CHECK(!bridge_call_command_decode(payload, sizeof(payload) - 1U, &out)); /* wrong size */
    uint8_t bad[BRIDGE_CALL_COMMAND_PAYLOAD_SIZE];
    memcpy(bad, payload, sizeof(bad));
    bad[2] = BRIDGE_CALL_NUMBER_MAX + 1U; /* length past the field */
    CHECK(!bridge_call_command_decode(bad, sizeof(bad), &out));
    memcpy(bad, payload, sizeof(bad));
    bad[5] = '\0'; /* NUL inside the declared length */
    CHECK(!bridge_call_command_decode(bad, sizeof(bad), &out));
    memcpy(bad, payload, sizeof(bad));
    bad[4] = '\r'; /* not a dial character */
    CHECK(!bridge_call_command_decode(bad, sizeof(bad), &out));
}

static void test_result_and_state(void)
{
    uint8_t payload[BRIDGE_CALL_STATE_PAYLOAD_SIZE];
    bridge_call_result_t r = {5, BRIDGE_CALL_CMD_DIAL, BRIDGE_CALL_RESULT_ERROR, 30}, r2;
    CHECK(bridge_call_result_encode(&r, payload, sizeof(payload)) == BRIDGE_CALL_RESULT_PAYLOAD_SIZE);
    CHECK(bridge_call_result_decode(payload, BRIDGE_CALL_RESULT_PAYLOAD_SIZE, &r2));
    CHECK(r2.id == 5 && r2.result == BRIDGE_CALL_RESULT_ERROR && r2.cme == 30);
    payload[2] = 9;
    CHECK(!bridge_call_result_decode(payload, BRIDGE_CALL_RESULT_PAYLOAD_SIZE, &r2));
    r.result = BRIDGE_CALL_RESULT_ENDED;
    CHECK(bridge_call_result_encode(&r, payload, sizeof(payload)) == BRIDGE_CALL_RESULT_PAYLOAD_SIZE);
    CHECK(bridge_call_result_decode(payload, BRIDGE_CALL_RESULT_PAYLOAD_SIZE, &r2));
    CHECK(r2.result == BRIDGE_CALL_RESULT_ENDED);
    CHECK(strcmp(bridge_call_result_name(BRIDGE_CALL_RESULT_ENDED), "ended") == 0);
    payload[2] = BRIDGE_CALL_RESULT_ENDED + 1U;
    CHECK(!bridge_call_result_decode(payload, BRIDGE_CALL_RESULT_PAYLOAD_SIZE, &r2));

    bridge_call_state_t s, s2;
    memset(&s, 0, sizeof(s));
    s.call = 1;
    s.phone = 1;
    snprintf(s.number, sizeof(s.number), "%s", "5550100");
    CHECK(bridge_call_state_encode(&s, payload, sizeof(payload)) == sizeof(payload));
    CHECK(bridge_call_state_decode(payload, sizeof(payload), &s2));
    CHECK(s2.call == 1 && s2.phone == 1 && strcmp(s2.number, "5550100") == 0);
    s.callsetup = 4;
    CHECK(bridge_call_state_encode(&s, payload, sizeof(payload)) == 0U);
    s.callsetup = 1;
    CHECK(bridge_call_state_encode(&s, payload, sizeof(payload)) == sizeof(payload));
    payload[0] = 2;
    CHECK(!bridge_call_state_decode(payload, sizeof(payload), &s2));
}

static void test_action_numbers(void)
{
    CHECK(bridge_call_action_number("9995550101") == 1);
    CHECK(bridge_call_action_number("9995550103") == 3);
    CHECK(bridge_call_action_number("19995550199") == 99);
    CHECK(bridge_call_action_number("+19995550100") == 0);
    CHECK(bridge_call_action_number("5550142") == 42);
    CHECK(bridge_call_action_number("9995550200") == -1); /* not 555-01xx */
    CHECK(bridge_call_action_number("9995551234") == -1);
    CHECK(bridge_call_action_number("29995550101") == -1); /* 11 digits, not a "1" prefix */
    CHECK(bridge_call_action_number("999555010") == -1);
    CHECK(bridge_call_action_number("555010") == -1);
    CHECK(bridge_call_action_number("*5550101") == -1);
    CHECK(bridge_call_action_number("999-555-0101") == -1); /* the car sends digits only */
    CHECK(bridge_call_action_number("911") == -1);
    /* The journal tag (555-0100) and its reserved end number (555-0101). */
    CHECK(BRIDGE_ACTION_JOURNAL == 0 && BRIDGE_ACTION_JOURNAL_END == 1);
    CHECK(bridge_call_action_number("9995550100") == BRIDGE_ACTION_JOURNAL);
    CHECK(bridge_call_action_number("5550101") == BRIDGE_ACTION_JOURNAL_END);
    /* The Plan tag (555-0102) records like the journal; 01 and 03+ do not. */
    CHECK(bridge_call_action_number("9995550102") == BRIDGE_ACTION_PLAN);
    CHECK(bridge_call_action_records(BRIDGE_ACTION_JOURNAL) && bridge_call_action_records(BRIDGE_ACTION_PLAN));
    CHECK(!bridge_call_action_records(BRIDGE_ACTION_JOURNAL_END) && !bridge_call_action_records(3) &&
          !bridge_call_action_records(-1));
    CHECK(bridge_call_action_number("9995550113") == BRIDGE_ACTION_ASSIST);
    CHECK(bridge_call_action_session(BRIDGE_ACTION_ASSIST) && !bridge_call_action_records(BRIDGE_ACTION_ASSIST));
    CHECK(bridge_call_action_session(BRIDGE_ACTION_JOURNAL) && bridge_call_action_session(BRIDGE_ACTION_PLAN));
    CHECK(!bridge_call_action_session(BRIDGE_ACTION_JOURNAL_END) && !bridge_call_action_session(3) &&
          !bridge_call_action_session(-1));
    /* 555-0104 and 555-0105 (the journal's old numbers) are ordinary actions now. */
    CHECK(bridge_call_action_number("9995550104") == 4);
    CHECK(bridge_call_action_number("5550105") == 5);
    CHECK(bridge_call_action_number("") == -1);
    CHECK(bridge_call_action_number(NULL) == -1);

    /* The action command carries "0".."99" and survives the wire. */
    bridge_call_command_t in = {.id = 7, .kind = BRIDGE_CALL_CMD_ACTION, .arg = "3"};
    bridge_call_command_t out;
    uint8_t payload[BRIDGE_CALL_COMMAND_PAYLOAD_SIZE];
    CHECK(bridge_call_command_encode(&in, payload, sizeof(payload)) == sizeof(payload));
    CHECK(bridge_call_command_decode(payload, sizeof(payload), &out));
    CHECK(out.kind == BRIDGE_CALL_CMD_ACTION && strcmp(out.arg, "3") == 0);
    snprintf(in.arg, sizeof(in.arg), "42");
    CHECK(bridge_call_command_encode(&in, payload, sizeof(payload)) == sizeof(payload));
    snprintf(in.arg, sizeof(in.arg), "100");
    CHECK(bridge_call_command_encode(&in, payload, sizeof(payload)) == 0U);
    snprintf(in.arg, sizeof(in.arg), "a");
    CHECK(bridge_call_command_encode(&in, payload, sizeof(payload)) == 0U);
    in.arg[0] = '\0';
    CHECK(bridge_call_command_encode(&in, payload, sizeof(payload)) == 0U);
    CHECK(strcmp(bridge_call_cmd_name(BRIDGE_CALL_CMD_ACTION), "action") == 0);
}

static void test_dial_allowlist(void)
{
    CHECK(bridge_call_dial_allowed("5550100", "", true));
    CHECK(bridge_call_dial_allowed("5550199", NULL, true));
    CHECK(!bridge_call_dial_allowed("5550200", "", true));
    CHECK(!bridge_call_dial_allowed("911", "", true));
    CHECK(!bridge_call_dial_allowed("911", "9995551234", true));
    CHECK(bridge_call_dial_allowed("9995551234", "9995551234", true));
    CHECK(bridge_call_dial_allowed("19995551234", "9995551234", true));
    CHECK(bridge_call_dial_allowed("+19995551234", "(999) 555-1234", true));
    CHECK(!bridge_call_dial_allowed("9995551235", "9995551234", true));
    CHECK(!bridge_call_dial_allowed("999555123", "9995551234", true));
    CHECK(!bridge_call_dial_allowed("", "9995551234", true));
    /* Strict mode (a phone with a SIM): only the allowed number. */
    CHECK(!bridge_call_dial_allowed("5550100", "", false));
    CHECK(!bridge_call_dial_allowed("5550100", "9995551234", false));
    CHECK(bridge_call_dial_allowed("9995551234", "9995551234", false));
    /* Emergency numbers are refused even when allowed. */
    CHECK(!bridge_call_dial_allowed("911", "911", true));
    CHECK(!bridge_call_dial_allowed("112", "112", false));
    CHECK(!bridge_call_dial_allowed("9111", "9111", true));
    CHECK(!bridge_call_dial_allowed("999", "999", true));
    CHECK(!bridge_call_dial_allowed("*#", "", true));
    char masked[32];
    bridge_call_mask("9995551234", masked, sizeof(masked));
    CHECK(strcmp(masked, "len=10 last2=34") == 0);
    bridge_call_mask(NULL, masked, sizeof(masked));
    CHECK(strcmp(masked, "len=0 last2=") == 0);
}

static void test_protocol_accepts_new_types(void)
{
    bridge_packet_t packet;
    memset(&packet, 0, sizeof(packet));
    packet.version = BRIDGE_PROTOCOL_VERSION;
    packet.type = BRIDGE_MESSAGE_CALL_STATE;
    packet.payload_length = BRIDGE_CALL_STATE_PAYLOAD_SIZE;
    uint8_t wire[BRIDGE_PROTOCOL_MAX_ENCODED_SIZE];
    size_t length = 0U;
    CHECK(bridge_protocol_encode(&packet, wire, sizeof(wire), &length) == 0);
    bridge_stream_decoder_t decoder;
    bridge_stream_decoder_init(&decoder);
    bridge_packet_t decoded;
    bridge_decoder_result_t result = BRIDGE_DECODER_NONE;
    for (size_t i = 0U; i < length; ++i) {
        result = bridge_stream_decoder_feed(&decoder, wire[i], &decoded);
    }
    CHECK(result == BRIDGE_DECODER_PACKET && decoded.type == BRIDGE_MESSAGE_CALL_STATE);
    packet.type = BRIDGE_MESSAGE_LAST + 1;
    CHECK(bridge_protocol_encode(&packet, wire, sizeof(wire), &length) != 0);
    bridge_tx_sequences_t sequences;
    memset(&sequences, 0, sizeof(sequences));
    CHECK(bridge_tx_next(&sequences, BRIDGE_MESSAGE_CALL_STATE) == 0U);
    CHECK(bridge_tx_next(&sequences, BRIDGE_MESSAGE_CALL_STATE) == 1U);
}

static void test_console_commands(void)
{
    bridge_console_request_t request;
    CHECK(bridge_console_parse("call car dial 5550100", BRIDGE_IMAGE_TEST, &request) ==
          BRIDGE_CONSOLE_OK);
    CHECK(request.command == BRIDGE_CMD_CALL && request.argc == 3U &&
          strcmp(request.argv[2], "5550100") == 0);
    CHECK(bridge_console_parse("call phone hangup", BRIDGE_IMAGE_RELEASE, &request) ==
          BRIDGE_CONSOLE_TEST_ONLY);
    CHECK(bridge_console_parse("call_fwd 1", BRIDGE_IMAGE_RELEASE, &request) == BRIDGE_CONSOLE_OK);
    CHECK(request.command == BRIDGE_CMD_CALL_FWD && request.argc == 1U);
    CHECK(bridge_console_parse("call_fwd", BRIDGE_IMAGE_RELEASE, &request) == BRIDGE_CONSOLE_OK);
}

int main(void)
{
    test_command_round_trip();
    test_command_rejects_bad_input();
    test_result_and_state();
    test_dial_allowlist();
    test_action_numbers();
    test_protocol_accepts_new_types();
    test_console_commands();
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return EXIT_FAILURE;
    }
    puts("call tests passed");
    return EXIT_SUCCESS;
}
