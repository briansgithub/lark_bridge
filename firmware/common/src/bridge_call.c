#include "bridge_call.h"

#include <stdio.h>
#include <string.h>

const char *bridge_call_cmd_name(uint8_t kind)
{
    switch (kind) {
    case BRIDGE_CALL_CMD_ANSWER:
        return "answer";
    case BRIDGE_CALL_CMD_HANGUP:
        return "hangup";
    case BRIDGE_CALL_CMD_DIAL:
        return "dial";
    case BRIDGE_CALL_CMD_REDIAL:
        return "redial";
    case BRIDGE_CALL_CMD_VOICE_ON:
        return "voice_on";
    case BRIDGE_CALL_CMD_VOICE_OFF:
        return "voice_off";
    case BRIDGE_CALL_CMD_DTMF:
        return "dtmf";
    case BRIDGE_CALL_CMD_ACTION:
        return "action";
    default:
        return "?";
    }
}

const char *bridge_call_result_name(uint8_t result)
{
    switch (result) {
    case BRIDGE_CALL_RESULT_OK:
        return "ok";
    case BRIDGE_CALL_RESULT_ERROR:
        return "error";
    case BRIDGE_CALL_RESULT_NO_PHONE:
        return "no_phone";
    case BRIDGE_CALL_RESULT_REFUSED:
        return "refused";
    case BRIDGE_CALL_RESULT_TIMEOUT:
        return "timeout";
    case BRIDGE_CALL_RESULT_ENDED:
        return "ended";
    default:
        return "?";
    }
}

static size_t bounded_length(const char *text, size_t limit)
{
    size_t length = 0U;
    while (length <= limit && text[length] != '\0') {
        ++length;
    }
    return length;
}

bool bridge_call_number_valid(const char *number)
{
    if (number == NULL) {
        return false;
    }
    size_t length = bounded_length(number, BRIDGE_CALL_NUMBER_MAX);
    if (length == 0U || length > BRIDGE_CALL_NUMBER_MAX) {
        return false;
    }
    for (size_t i = 0U; i < length; ++i) {
        char c = number[i];
        if (!((c >= '0' && c <= '9') || c == '*' || c == '#' || c == '+' || c == 'A' ||
              c == 'B' || c == 'C')) {
            return false;
        }
    }
    return true;
}

bool bridge_call_dtmf_valid(const char *tone)
{
    if (tone == NULL || tone[0] == '\0' || tone[1] != '\0') {
        return false;
    }
    char c = tone[0];
    return (c >= '0' && c <= '9') || c == '*' || c == '#' || (c >= 'A' && c <= 'D');
}

static bool command_valid(const bridge_call_command_t *command)
{
    switch (command->kind) {
    case BRIDGE_CALL_CMD_DIAL:
        return bridge_call_number_valid(command->arg);
    case BRIDGE_CALL_CMD_DTMF:
        return bridge_call_dtmf_valid(command->arg);
    case BRIDGE_CALL_CMD_ACTION:
        return command->arg[0] >= '0' && command->arg[0] <= '9' &&
               (command->arg[1] == '\0' ||
                (command->arg[1] >= '0' && command->arg[1] <= '9' && command->arg[2] == '\0'));
    case BRIDGE_CALL_CMD_ANSWER:
    case BRIDGE_CALL_CMD_HANGUP:
    case BRIDGE_CALL_CMD_REDIAL:
    case BRIDGE_CALL_CMD_VOICE_ON:
    case BRIDGE_CALL_CMD_VOICE_OFF:
        return command->arg[0] == '\0';
    default:
        return false;
    }
}

size_t bridge_call_command_encode(const bridge_call_command_t *command, uint8_t *payload,
                                  size_t capacity)
{
    if (command == NULL || payload == NULL || capacity < BRIDGE_CALL_COMMAND_PAYLOAD_SIZE ||
        bounded_length(command->arg, BRIDGE_CALL_NUMBER_MAX) > BRIDGE_CALL_NUMBER_MAX ||
        !command_valid(command)) {
        return 0U;
    }
    size_t length = strlen(command->arg);
    memset(payload, 0, BRIDGE_CALL_COMMAND_PAYLOAD_SIZE);
    payload[0] = command->id;
    payload[1] = command->kind;
    payload[2] = (uint8_t)length;
    memcpy(&payload[3], command->arg, length);
    return BRIDGE_CALL_COMMAND_PAYLOAD_SIZE;
}

bool bridge_call_command_decode(const uint8_t *payload, size_t length,
                                bridge_call_command_t *command)
{
    if (payload == NULL || command == NULL || length != BRIDGE_CALL_COMMAND_PAYLOAD_SIZE ||
        payload[2] > BRIDGE_CALL_NUMBER_MAX) {
        return false;
    }
    memset(command, 0, sizeof(*command));
    command->id = payload[0];
    command->kind = payload[1];
    memcpy(command->arg, &payload[3], payload[2]);
    command->arg[payload[2]] = '\0';
    /* A NUL inside the declared length would hide characters from the checks. */
    return strlen(command->arg) == payload[2] && command_valid(command);
}

size_t bridge_call_result_encode(const bridge_call_result_t *result, uint8_t *payload,
                                 size_t capacity)
{
    if (result == NULL || payload == NULL || capacity < BRIDGE_CALL_RESULT_PAYLOAD_SIZE ||
        result->result > BRIDGE_CALL_RESULT_ENDED) {
        return 0U;
    }
    payload[0] = result->id;
    payload[1] = result->kind;
    payload[2] = result->result;
    payload[3] = result->cme;
    return BRIDGE_CALL_RESULT_PAYLOAD_SIZE;
}

bool bridge_call_result_decode(const uint8_t *payload, size_t length,
                               bridge_call_result_t *result)
{
    if (payload == NULL || result == NULL || length != BRIDGE_CALL_RESULT_PAYLOAD_SIZE ||
        payload[2] > BRIDGE_CALL_RESULT_ENDED) {
        return false;
    }
    result->id = payload[0];
    result->kind = payload[1];
    result->result = payload[2];
    result->cme = payload[3];
    return true;
}

static bool state_valid(const bridge_call_state_t *state)
{
    return state->call <= 1U && state->callsetup <= 3U && state->held <= 2U &&
           state->voice <= 1U && state->phone <= 1U;
}

size_t bridge_call_state_encode(const bridge_call_state_t *state, uint8_t *payload,
                                size_t capacity)
{
    if (state == NULL || payload == NULL || capacity < BRIDGE_CALL_STATE_PAYLOAD_SIZE ||
        !state_valid(state)) {
        return 0U;
    }
    size_t length = bounded_length(state->number, BRIDGE_CALL_NUMBER_MAX);
    if (length > BRIDGE_CALL_NUMBER_MAX) {
        return 0U;
    }
    memset(payload, 0, BRIDGE_CALL_STATE_PAYLOAD_SIZE);
    payload[0] = state->call;
    payload[1] = state->callsetup;
    payload[2] = state->held;
    payload[3] = state->voice;
    payload[4] = state->phone;
    payload[5] = (uint8_t)length;
    memcpy(&payload[6], state->number, length);
    return BRIDGE_CALL_STATE_PAYLOAD_SIZE;
}

bool bridge_call_state_decode(const uint8_t *payload, size_t length, bridge_call_state_t *state)
{
    if (payload == NULL || state == NULL || length != BRIDGE_CALL_STATE_PAYLOAD_SIZE ||
        payload[5] > BRIDGE_CALL_NUMBER_MAX) {
        return false;
    }
    memset(state, 0, sizeof(*state));
    state->call = payload[0];
    state->callsetup = payload[1];
    state->held = payload[2];
    state->voice = payload[3];
    state->phone = payload[4];
    memcpy(state->number, &payload[6], payload[5]);
    state->number[payload[5]] = '\0';
    if (strlen(state->number) != payload[5] ||
        (payload[5] != 0U && !bridge_call_number_valid(state->number))) {
        return false;
    }
    return state_valid(state);
}

/* Digits only, with a North American "+1"/"1" trunk prefix removed. */
static void normalize(const char *number, char *out, size_t capacity)
{
    size_t n = 0U;
    for (size_t i = 0U; number[i] != '\0' && i < BRIDGE_CALL_NUMBER_MAX && n + 1U < capacity;
         ++i) {
        if (number[i] >= '0' && number[i] <= '9') {
            out[n++] = number[i];
        }
    }
    out[n] = '\0';
    if (n == 11U && out[0] == '1') {
        memmove(out, out + 1, n);
    }
}

/* Emergency and service short codes in common use worldwide. */
static bool emergency(const char *digits)
{
    static const char *const codes[] = {"911", "112", "999", "000", "110", "119", "118",
                                        "100", "101", "102", "108", "933", "08"};
    if (strncmp(digits, "911", 3U) == 0) {
        return true;
    }
    for (size_t i = 0U; i < sizeof(codes) / sizeof(codes[0]); ++i) {
        if (strcmp(digits, codes[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool bridge_call_dial_allowed(const char *number, const char *allowed, bool fictional_ok)
{
    if (!bridge_call_number_valid(number)) {
        return false;
    }
    char dialed[BRIDGE_CALL_NUMBER_MAX + 1U];
    normalize(number, dialed, sizeof(dialed));
    if (dialed[0] == '\0' || emergency(dialed)) {
        return false;
    }
    if (fictional_ok && strlen(dialed) == 7U && strncmp(dialed, "55501", 5U) == 0) {
        return true;
    }
    if (allowed == NULL || allowed[0] == '\0') {
        return false;
    }
    char permitted[BRIDGE_CALL_NUMBER_MAX + 1U];
    normalize(allowed, permitted, sizeof(permitted));
    return permitted[0] != '\0' && strcmp(dialed, permitted) == 0;
}

int bridge_call_action_number(const char *number)
{
    if (number == NULL || bounded_length(number, BRIDGE_CALL_NUMBER_MAX) > BRIDGE_CALL_NUMBER_MAX) {
        return -1;
    }
    for (size_t i = 0U; number[i] != '\0'; ++i) { /* digits, and "+" only first */
        if (!(number[i] >= '0' && number[i] <= '9') && !(i == 0U && number[i] == '+')) {
            return -1;
        }
    }
    char digits[BRIDGE_CALL_NUMBER_MAX + 1U];
    normalize(number, digits, sizeof(digits));
    size_t length = strlen(digits);
    const char *local = length == 10U ? digits + 3 : length == 7U ? digits : NULL;
    if (local == NULL || strncmp(local, "55501", 5U) != 0) {
        return -1;
    }
    return (local[5] - '0') * 10 + (local[6] - '0');
}

void bridge_call_mask(const char *number, char *out, size_t capacity)
{
    if (out == NULL || capacity == 0U) {
        return;
    }
    size_t length = number == NULL ? 0U : bounded_length(number, BRIDGE_CALL_NUMBER_MAX);
    snprintf(out, capacity, "len=%u last2=%s", (unsigned)length,
             length >= 2U ? number + length - 2U : (length == 1U ? number : ""));
}
