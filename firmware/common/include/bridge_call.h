#ifndef BRIDGE_CALL_H
#define BRIDGE_CALL_H

/* Call control across the board link (docs/plan-call-forwarding-tests.md).
 *
 *   CALL_COMMAND  output -> S31, reliable (ACKed): a call button the car pressed.
 *                 ACK OK = sent to the phone; NOT_READY = no phone hands-free link;
 *                 UNSUPPORTED = refused (dial allowlist in test images). Every ACK
 *                 is final for this type: a call command is never retried later.
 *   CALL_RESULT   S31 -> output, best effort: the phone's answer to a command.
 *   CALL_STATE    S31 -> output, best effort, on change and every 2 s: the phone's
 *                 call indicators, so the car can show the real call.
 *
 * Both sides advertise BRIDGE_CAP_CALL_CONTROL in HELLO; neither sends these
 * types to a peer that did not. Pure C, host-tested. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BRIDGE_CALL_NUMBER_MAX 32U
#define BRIDGE_CALL_COMMAND_PAYLOAD_SIZE (3U + BRIDGE_CALL_NUMBER_MAX)
#define BRIDGE_CALL_RESULT_PAYLOAD_SIZE 4U
#define BRIDGE_CALL_STATE_PAYLOAD_SIZE (6U + BRIDGE_CALL_NUMBER_MAX)

typedef enum {
    BRIDGE_CALL_CMD_ANSWER = 1,
    BRIDGE_CALL_CMD_HANGUP = 2,   /* AT+CHUP: ends an active call or rejects a ringing one */
    BRIDGE_CALL_CMD_DIAL = 3,     /* arg = number */
    BRIDGE_CALL_CMD_REDIAL = 4,   /* AT+BLDN */
    BRIDGE_CALL_CMD_VOICE_ON = 5, /* AT+BVRA=1 */
    BRIDGE_CALL_CMD_VOICE_OFF = 6,
    BRIDGE_CALL_CMD_DTMF = 7,     /* arg = one tone character */
    BRIDGE_CALL_CMD_ACTION = 8,   /* arg = action number "0".."99": a phone action, no call */
} bridge_call_cmd_kind_t;

typedef enum {
    BRIDGE_CALL_RESULT_OK = 0,
    BRIDGE_CALL_RESULT_ERROR = 1,    /* the phone answered ERROR / +CME ERROR */
    BRIDGE_CALL_RESULT_NO_PHONE = 2, /* no hands-free link to the phone */
    BRIDGE_CALL_RESULT_REFUSED = 3,  /* the bridge refused it (dial allowlist) */
    BRIDGE_CALL_RESULT_TIMEOUT = 4,  /* no answer from the phone in time */
    BRIDGE_CALL_RESULT_ENDED = 5,    /* a recording session the phone ended: a clean end */
} bridge_call_result_code_t;

typedef struct {
    uint8_t id;   /* chosen by the output; ties log lines and the result together */
    uint8_t kind; /* bridge_call_cmd_kind_t */
    char arg[BRIDGE_CALL_NUMBER_MAX + 1U];
} bridge_call_command_t;

typedef struct {
    uint8_t id;
    uint8_t kind;
    uint8_t result; /* bridge_call_result_code_t */
    uint8_t cme;    /* +CME error code when the phone gave one, else 0 */
} bridge_call_result_t;

typedef struct {
    uint8_t call;      /* +CIEV call: 0/1 */
    uint8_t callsetup; /* 0 idle, 1 incoming, 2 dialing, 3 alerting */
    uint8_t held;      /* 0 none, 1 held+active, 2 held only */
    uint8_t voice;     /* phone voice recognition active */
    uint8_t phone;     /* hands-free link to the phone is up */
    char number[BRIDGE_CALL_NUMBER_MAX + 1U]; /* caller (+CLIP), may be empty */
} bridge_call_state_t;

const char *bridge_call_cmd_name(uint8_t kind);
const char *bridge_call_result_name(uint8_t result);

/* Dial strings: 1..32 of 0-9 * # + A B C (as the AG's dial-string check). */
bool bridge_call_number_valid(const char *number);
/* One DTMF tone: 0-9 * # A-D. */
bool bridge_call_dtmf_valid(const char *tone);

/* Returns the payload length, or 0 when the command is invalid. */
size_t bridge_call_command_encode(const bridge_call_command_t *command, uint8_t *payload,
                                  size_t capacity);
bool bridge_call_command_decode(const uint8_t *payload, size_t length,
                                bridge_call_command_t *command);
size_t bridge_call_result_encode(const bridge_call_result_t *result, uint8_t *payload,
                                 size_t capacity);
bool bridge_call_result_decode(const uint8_t *payload, size_t length,
                               bridge_call_result_t *result);
size_t bridge_call_state_encode(const bridge_call_state_t *state, uint8_t *payload,
                                size_t capacity);
bool bridge_call_state_decode(const uint8_t *payload, size_t length, bridge_call_state_t *state);

/* Test-image dial allowlist: exactly `allowed` (digits, may be empty), or 555-01xx
 * (fictional) when `fictional_ok`. A leading "+1" or "1" on an 11-digit North
 * American number is ignored on both sides. Emergency numbers are always refused,
 * even when allowed. Release images do not call this. */
bool bridge_call_dial_allowed(const char *number, const char *allowed, bool fictional_ok);

/* Phone-action numbers: a car dial of 555-01NN (fictional; 7 digits, or 10 with any area
 * code, optional "+1"/"1") is the action NN, never a call. Returns NN (0..99), or -1 for any
 * other number. */
int bridge_call_action_number(const char *number);

/* Voice journal (docs/plan-voice-journal.md): the car's tag for 555-0100 starts a session. The
 * output shows the car a call (OK, call active, car SCO open) and sends ACTION "0" to the S31;
 * the car's hang-up ends it with ACTION "1". 555-0101 itself is reserved (answered ERROR).
 * The Plan tag, 555-0102 (BRIDGE_ACTION_PLAN), is the same recording session with ACTION "2" as
 * its start (the app sends that entry to Neon Relay); its end is ACTION "1" too.
 * Actions 03-99 are ordinary phone actions.
 * The S31 answers ACTION "0" with CALL_RESULT (same id): OK once the phone has the start,
 * ENDED later = the phone ended the session (Stop on the phone): the car's call ends with no
 * error cue; anything else = the session failed (also later, e.g. the phone's audio link dropped). */
#define BRIDGE_ACTION_JOURNAL 0
#define BRIDGE_ACTION_JOURNAL_END 1
#define BRIDGE_ACTION_PLAN 2
/* The Gemini tag, 555-0113: the same car session, but the S31 starts the phone's assistant with
 * AT+BVRA=1 (as a headset's assistant button does) instead of the app; the assistant's own audio
 * link carries the talk both ways (it listens on one link, then answers on a new one). It ends
 * when the assistant finishes (its link closed 1.5 s after +BVRA: 0, else 8 s: ENDED) or on the car's
 * hang-up (ACTION "1"; the S31 closes the audio link and pauses the answer if the phone goes on
 * playing it as media). An ERROR to AT+BVRA=1 fails the session only if no audio link opens
 * within 1.5 s (the phone's assistant, still up from a hang-up, answers ERROR yet listens).
 * Like the journal it plays the speak-now beep once the assistant's audio link is up. */
#define BRIDGE_ACTION_ASSIST 13

/* Whether an action starts a recording session (the journal or the Plan tag). */
static inline bool bridge_call_action_records(int action)
{
    return action == BRIDGE_ACTION_JOURNAL || action == BRIDGE_ACTION_PLAN;
}

/* Whether an action starts a car session (shown to the car as a call): a recording or the
 * assistant. */
static inline bool bridge_call_action_session(int action)
{
    return bridge_call_action_records(action) || action == BRIDGE_ACTION_ASSIST;
}

/* Masks a number for logs: "len=10 last2=47". */
void bridge_call_mask(const char *number, char *out, size_t capacity);

#endif
