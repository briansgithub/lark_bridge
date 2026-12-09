#include "bridge_console.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *name;
    bridge_console_command_t command;
    size_t min_args;
    size_t max_args;
} command_spec_t;

static const command_spec_t COMMANDS[] = {
    {"status", BRIDGE_CMD_STATUS, 0U, 0U},
    {"selftest", BRIDGE_CMD_SELFTEST, 0U, 0U},
    {"peers", BRIDGE_CMD_PEERS, 0U, 0U},
    {"route", BRIDGE_CMD_ROUTE, 0U, 0U},
    {"stats", BRIDGE_CMD_STATS, 0U, 0U},
    /* tone <stage> <hz> <dbfs> ; "tone off" stops every generator. */
    {"tone", BRIDGE_CMD_TONE, 1U, 3U},
    {"tap", BRIDGE_CMD_TAP, 1U, 1U},
    {"fault", BRIDGE_CMD_FAULT, 1U, 1U},
    {"forget", BRIDGE_CMD_FORGET, 1U, 1U},
    {"pair", BRIDGE_CMD_PAIR, 0U, 0U},
    {"sinks", BRIDGE_CMD_SINKS, 0U, 0U},
    /* forget_sink <index|aa:bb:cc:dd:ee:ff> */
    {"forget_sink", BRIDGE_CMD_FORGET_SINK, 1U, 1U},
    /* avrc_sdp [13|16] */
    {"avrc_sdp", BRIDGE_CMD_AVRC_SDP, 0U, 1U},
    /* hfp_ag [0|1] */
    {"hfp_ag", BRIDGE_CMD_HFP_AG, 0U, 1U},
    /* call_fwd [0|1]: forward car call buttons to the phone (output board). */
    {"call_fwd", BRIDGE_CMD_CALL_FWD, 0U, 1U},
    /* call <target> <verb> [arg]: call-control test hooks (test images). */
    {"call", BRIDGE_CMD_CALL, 1U, 3U},
};

const char *bridge_console_command_name(bridge_console_command_t command)
{
    for (size_t index = 0; index < sizeof(COMMANDS) / sizeof(COMMANDS[0]); ++index) {
        if (COMMANDS[index].command == command) {
            return COMMANDS[index].name;
        }
    }
    return "invalid";
}

const char *bridge_console_result_name(bridge_console_result_t result)
{
    switch (result) {
    case BRIDGE_CONSOLE_OK:
        return "ok";
    case BRIDGE_CONSOLE_EMPTY:
        return "empty";
    case BRIDGE_CONSOLE_UNKNOWN:
        return "unknown_command";
    case BRIDGE_CONSOLE_BAD_ARGS:
        return "bad_args";
    case BRIDGE_CONSOLE_TOO_LONG:
        return "too_long";
    case BRIDGE_CONSOLE_TEST_ONLY:
        return "test_image_only";
    }
    return "invalid";
}

const char *bridge_image_kind_name(bridge_image_kind_t kind)
{
    return kind == BRIDGE_IMAGE_TEST ? "test" : "release";
}

bool bridge_console_command_is_test_only(bridge_console_command_t command)
{
    return command == BRIDGE_CMD_TONE || command == BRIDGE_CMD_TAP ||
           command == BRIDGE_CMD_FAULT || command == BRIDGE_CMD_FORGET ||
           command == BRIDGE_CMD_CALL;
}

static bool is_space(char value)
{
    return value == ' ' || value == '\t' || value == '\r' || value == '\n';
}

bridge_console_result_t bridge_console_parse(const char *line, bridge_image_kind_t image,
                                             bridge_console_request_t *request)
{
    char words[BRIDGE_CONSOLE_MAX_ARGS + 1U][BRIDGE_CONSOLE_MAX_ARG];
    size_t count = 0;
    size_t length;

    if (request == NULL) {
        return BRIDGE_CONSOLE_BAD_ARGS;
    }
    memset(request, 0, sizeof(*request));
    if (line == NULL) {
        return BRIDGE_CONSOLE_EMPTY;
    }
    for (length = 0; length <= BRIDGE_CONSOLE_MAX_LINE && line[length] != '\0'; ++length) {
    }
    if (length > BRIDGE_CONSOLE_MAX_LINE) {
        return BRIDGE_CONSOLE_TOO_LONG;
    }
    for (size_t index = 0; index < length;) {
        size_t word_length = 0;
        while (index < length && is_space(line[index])) {
            ++index;
        }
        if (index >= length) {
            break;
        }
        if (count > BRIDGE_CONSOLE_MAX_ARGS) {
            return BRIDGE_CONSOLE_BAD_ARGS;
        }
        while (index < length && !is_space(line[index])) {
            unsigned char value = (unsigned char)line[index];
            if (value < 0x21U || value > 0x7eU || word_length + 1U >= BRIDGE_CONSOLE_MAX_ARG) {
                return BRIDGE_CONSOLE_BAD_ARGS;
            }
            words[count][word_length++] = line[index++];
        }
        words[count][word_length] = '\0';
        ++count;
    }
    if (count == 0U) {
        return BRIDGE_CONSOLE_EMPTY;
    }
    for (size_t index = 0; index < sizeof(COMMANDS) / sizeof(COMMANDS[0]); ++index) {
        const command_spec_t *spec = &COMMANDS[index];
        if (strcmp(words[0], spec->name) != 0) {
            continue;
        }
        if (bridge_console_command_is_test_only(spec->command) && image != BRIDGE_IMAGE_TEST) {
            request->command = spec->command;
            return BRIDGE_CONSOLE_TEST_ONLY;
        }
        if (count - 1U < spec->min_args || count - 1U > spec->max_args) {
            return BRIDGE_CONSOLE_BAD_ARGS;
        }
        /* tone takes either "off" or exactly <stage> <hz> <dbfs>. */
        if (spec->command == BRIDGE_CMD_TONE && count != 4U &&
            !(count == 2U && strcmp(words[1], "off") == 0)) {
            return BRIDGE_CONSOLE_BAD_ARGS;
        }
        request->command = spec->command;
        request->argc = count - 1U;
        for (size_t arg = 1; arg < count; ++arg) {
            memcpy(request->argv[arg - 1U], words[arg], BRIDGE_CONSOLE_MAX_ARG);
        }
        return BRIDGE_CONSOLE_OK;
    }
    return BRIDGE_CONSOLE_UNKNOWN;
}

static bool parse_magnitude(const char *text, uint64_t limit, uint64_t *value)
{
    uint64_t result = 0;
    if (text == NULL || *text == '\0') {
        return false;
    }
    for (const char *cursor = text; *cursor != '\0'; ++cursor) {
        if (*cursor < '0' || *cursor > '9') {
            return false;
        }
        result = result * 10U + (uint64_t)(*cursor - '0');
        if (result > limit) {
            return false;
        }
    }
    *value = result;
    return true;
}

bool bridge_console_parse_u32(const char *text, uint32_t minimum, uint32_t maximum,
                              uint32_t *value)
{
    uint64_t parsed = 0;
    if (value == NULL || !parse_magnitude(text, maximum, &parsed) || parsed < minimum) {
        return false;
    }
    *value = (uint32_t)parsed;
    return true;
}

bool bridge_console_parse_i32(const char *text, int32_t minimum, int32_t maximum,
                              int32_t *value)
{
    uint64_t parsed = 0;
    bool negative;
    int64_t result;
    if (value == NULL || text == NULL) {
        return false;
    }
    negative = text[0] == '-';
    if (!parse_magnitude(negative ? text + 1 : text, (uint64_t)INT32_MAX + 1U, &parsed)) {
        return false;
    }
    result = negative ? -(int64_t)parsed : (int64_t)parsed;
    if (result < minimum || result > maximum) {
        return false;
    }
    *value = (int32_t)result;
    return true;
}

static void append(bridge_json_t *json, const char *text, size_t length)
{
    if (json->failed) {
        return;
    }
    /* Keep one byte for the terminator and one for the closing brace. */
    if (json->length + length + 2U > json->capacity) {
        json->failed = true;
        return;
    }
    memcpy(json->buffer + json->length, text, length);
    json->length += length;
    json->buffer[json->length] = '\0';
}

static void append_text(bridge_json_t *json, const char *text)
{
    append(json, text, strlen(text));
}

static void append_string(bridge_json_t *json, const char *value)
{
    append(json, "\"", 1U);
    for (const char *cursor = value != NULL ? value : ""; *cursor != '\0'; ++cursor) {
        unsigned char character = (unsigned char)*cursor;
        char escaped[8];
        if (character == '"' || character == '\\') {
            escaped[0] = '\\';
            escaped[1] = (char)character;
            append(json, escaped, 2U);
        } else if (character < 0x20U || character == 0x7fU) {
            int written = snprintf(escaped, sizeof(escaped), "\\u%04x", character);
            append(json, escaped, (size_t)written);
        } else {
            append(json, (const char *)cursor, 1U);
        }
    }
    append(json, "\"", 1U);
}

static void append_key(bridge_json_t *json, const char *key)
{
    if (!json->first) {
        append(json, ",", 1U);
    }
    json->first = false;
    append_string(json, key);
    append(json, ":", 1U);
}

void bridge_json_begin(bridge_json_t *json, char *buffer, size_t capacity, const char *type)
{
    json->buffer = buffer;
    json->capacity = capacity;
    json->length = 0;
    json->first = true;
    json->failed = buffer == NULL || capacity < 3U;
    if (!json->failed) {
        buffer[0] = '\0';
    }
    append(json, "{", 1U);
    if (type != NULL) {
        bridge_json_str(json, "t", type);
    }
}

void bridge_json_str(bridge_json_t *json, const char *key, const char *value)
{
    append_key(json, key);
    append_string(json, value);
}

void bridge_json_u32(bridge_json_t *json, const char *key, uint32_t value)
{
    bridge_json_u64(json, key, value);
}

void bridge_json_u64(bridge_json_t *json, const char *key, uint64_t value)
{
    char digits[24];
    int written = snprintf(digits, sizeof(digits), "%llu", (unsigned long long)value);
    append_key(json, key);
    append(json, digits, (size_t)written);
}

void bridge_json_i32(bridge_json_t *json, const char *key, int32_t value)
{
    char digits[16];
    int written = snprintf(digits, sizeof(digits), "%ld", (long)value);
    append_key(json, key);
    append(json, digits, (size_t)written);
}

void bridge_json_bool(bridge_json_t *json, const char *key, bool value)
{
    append_key(json, key);
    append_text(json, value ? "true" : "false");
}

void bridge_json_object_begin(bridge_json_t *json, const char *key)
{
    append_key(json, key);
    append(json, "{", 1U);
    json->first = true;
}

void bridge_json_object_end(bridge_json_t *json)
{
    append(json, "}", 1U);
    json->first = false;
}

bool bridge_json_end(bridge_json_t *json)
{
    if (json->failed || json->length + 2U > json->capacity) {
        json->failed = true;
        if (json->buffer != NULL && json->capacity > 0U) {
            json->buffer[0] = '\0';
        }
        return false;
    }
    json->buffer[json->length++] = '}';
    json->buffer[json->length] = '\0';
    return true;
}

/* CRC-32 (IEEE, reflected 0xEDB88320), one table step per byte: the test images
 * checksum every audio block in the Bluetooth tasks, where the bit-by-bit loop
 * cost the 32UE enough CPU0 time to trip the task watchdog. Const: flash, not DRAM. */
static const uint32_t s_crc32_table[256] = {
    0x00000000U, 0x77073096U, 0xEE0E612CU, 0x990951BAU, 0x076DC419U, 0x706AF48FU,
    0xE963A535U, 0x9E6495A3U, 0x0EDB8832U, 0x79DCB8A4U, 0xE0D5E91EU, 0x97D2D988U,
    0x09B64C2BU, 0x7EB17CBDU, 0xE7B82D07U, 0x90BF1D91U, 0x1DB71064U, 0x6AB020F2U,
    0xF3B97148U, 0x84BE41DEU, 0x1ADAD47DU, 0x6DDDE4EBU, 0xF4D4B551U, 0x83D385C7U,
    0x136C9856U, 0x646BA8C0U, 0xFD62F97AU, 0x8A65C9ECU, 0x14015C4FU, 0x63066CD9U,
    0xFA0F3D63U, 0x8D080DF5U, 0x3B6E20C8U, 0x4C69105EU, 0xD56041E4U, 0xA2677172U,
    0x3C03E4D1U, 0x4B04D447U, 0xD20D85FDU, 0xA50AB56BU, 0x35B5A8FAU, 0x42B2986CU,
    0xDBBBC9D6U, 0xACBCF940U, 0x32D86CE3U, 0x45DF5C75U, 0xDCD60DCFU, 0xABD13D59U,
    0x26D930ACU, 0x51DE003AU, 0xC8D75180U, 0xBFD06116U, 0x21B4F4B5U, 0x56B3C423U,
    0xCFBA9599U, 0xB8BDA50FU, 0x2802B89EU, 0x5F058808U, 0xC60CD9B2U, 0xB10BE924U,
    0x2F6F7C87U, 0x58684C11U, 0xC1611DABU, 0xB6662D3DU, 0x76DC4190U, 0x01DB7106U,
    0x98D220BCU, 0xEFD5102AU, 0x71B18589U, 0x06B6B51FU, 0x9FBFE4A5U, 0xE8B8D433U,
    0x7807C9A2U, 0x0F00F934U, 0x9609A88EU, 0xE10E9818U, 0x7F6A0DBBU, 0x086D3D2DU,
    0x91646C97U, 0xE6635C01U, 0x6B6B51F4U, 0x1C6C6162U, 0x856530D8U, 0xF262004EU,
    0x6C0695EDU, 0x1B01A57BU, 0x8208F4C1U, 0xF50FC457U, 0x65B0D9C6U, 0x12B7E950U,
    0x8BBEB8EAU, 0xFCB9887CU, 0x62DD1DDFU, 0x15DA2D49U, 0x8CD37CF3U, 0xFBD44C65U,
    0x4DB26158U, 0x3AB551CEU, 0xA3BC0074U, 0xD4BB30E2U, 0x4ADFA541U, 0x3DD895D7U,
    0xA4D1C46DU, 0xD3D6F4FBU, 0x4369E96AU, 0x346ED9FCU, 0xAD678846U, 0xDA60B8D0U,
    0x44042D73U, 0x33031DE5U, 0xAA0A4C5FU, 0xDD0D7CC9U, 0x5005713CU, 0x270241AAU,
    0xBE0B1010U, 0xC90C2086U, 0x5768B525U, 0x206F85B3U, 0xB966D409U, 0xCE61E49FU,
    0x5EDEF90EU, 0x29D9C998U, 0xB0D09822U, 0xC7D7A8B4U, 0x59B33D17U, 0x2EB40D81U,
    0xB7BD5C3BU, 0xC0BA6CADU, 0xEDB88320U, 0x9ABFB3B6U, 0x03B6E20CU, 0x74B1D29AU,
    0xEAD54739U, 0x9DD277AFU, 0x04DB2615U, 0x73DC1683U, 0xE3630B12U, 0x94643B84U,
    0x0D6D6A3EU, 0x7A6A5AA8U, 0xE40ECF0BU, 0x9309FF9DU, 0x0A00AE27U, 0x7D079EB1U,
    0xF00F9344U, 0x8708A3D2U, 0x1E01F268U, 0x6906C2FEU, 0xF762575DU, 0x806567CBU,
    0x196C3671U, 0x6E6B06E7U, 0xFED41B76U, 0x89D32BE0U, 0x10DA7A5AU, 0x67DD4ACCU,
    0xF9B9DF6FU, 0x8EBEEFF9U, 0x17B7BE43U, 0x60B08ED5U, 0xD6D6A3E8U, 0xA1D1937EU,
    0x38D8C2C4U, 0x4FDFF252U, 0xD1BB67F1U, 0xA6BC5767U, 0x3FB506DDU, 0x48B2364BU,
    0xD80D2BDAU, 0xAF0A1B4CU, 0x36034AF6U, 0x41047A60U, 0xDF60EFC3U, 0xA867DF55U,
    0x316E8EEFU, 0x4669BE79U, 0xCB61B38CU, 0xBC66831AU, 0x256FD2A0U, 0x5268E236U,
    0xCC0C7795U, 0xBB0B4703U, 0x220216B9U, 0x5505262FU, 0xC5BA3BBEU, 0xB2BD0B28U,
    0x2BB45A92U, 0x5CB36A04U, 0xC2D7FFA7U, 0xB5D0CF31U, 0x2CD99E8BU, 0x5BDEAE1DU,
    0x9B64C2B0U, 0xEC63F226U, 0x756AA39CU, 0x026D930AU, 0x9C0906A9U, 0xEB0E363FU,
    0x72076785U, 0x05005713U, 0x95BF4A82U, 0xE2B87A14U, 0x7BB12BAEU, 0x0CB61B38U,
    0x92D28E9BU, 0xE5D5BE0DU, 0x7CDCEFB7U, 0x0BDBDF21U, 0x86D3D2D4U, 0xF1D4E242U,
    0x68DDB3F8U, 0x1FDA836EU, 0x81BE16CDU, 0xF6B9265BU, 0x6FB077E1U, 0x18B74777U,
    0x88085AE6U, 0xFF0F6A70U, 0x66063BCAU, 0x11010B5CU, 0x8F659EFFU, 0xF862AE69U,
    0x616BFFD3U, 0x166CCF45U, 0xA00AE278U, 0xD70DD2EEU, 0x4E048354U, 0x3903B3C2U,
    0xA7672661U, 0xD06016F7U, 0x4969474DU, 0x3E6E77DBU, 0xAED16A4AU, 0xD9D65ADCU,
    0x40DF0B66U, 0x37D83BF0U, 0xA9BCAE53U, 0xDEBB9EC5U, 0x47B2CF7FU, 0x30B5FFE9U,
    0xBDBDF21CU, 0xCABAC28AU, 0x53B39330U, 0x24B4A3A6U, 0xBAD03605U, 0xCDD70693U,
    0x54DE5729U, 0x23D967BFU, 0xB3667A2EU, 0xC4614AB8U, 0x5D681B02U, 0x2A6F2B94U,
    0xB40BBE37U, 0xC30C8EA1U, 0x5A05DF1BU, 0x2D02EF8DU,
};

uint32_t bridge_crc32(uint32_t crc, const void *data, size_t length)
{
    const uint8_t *bytes = (const uint8_t *)data;
    crc = ~crc;
    for (size_t index = 0; index < length; ++index) {
        crc = (crc >> 8U) ^ s_crc32_table[(crc ^ bytes[index]) & 0xFFU];
    }
    return ~crc;
}

static uint32_t rms_from_sum(uint64_t sum, size_t count)
{
    if (count == 0U) {
        return 0U;
    }
    uint64_t mean = (sum + count / 2U) / count;
    /* Integer square root, rounded to nearest; mean < 2^31 so 32 bits suffice. */
    uint64_t root = 0;
    for (uint64_t bit = 1ULL << 30U; bit != 0U; bit >>= 2U) {
        if (mean >= root + bit) {
            mean -= root + bit;
            root = (root >> 1U) + bit;
        } else {
            root >>= 1U;
        }
    }
    if (mean > root) {
        ++root;
    }
    return (uint32_t)root;
}

uint32_t bridge_pcm16_rms(const int16_t *samples, size_t count)
{
    uint64_t sum = 0;
    if (samples == NULL || count == 0U) {
        return 0U;
    }
    for (size_t index = 0; index < count; ++index) {
        int32_t sample = samples[index];
        sum += (uint64_t)(sample * sample);
    }
    return rms_from_sum(sum, count);
}

void bridge_pcm16_stereo_stats(const int16_t *interleaved, size_t frames,
                               bridge_pcm16_stereo_stats_t *stats)
{
    uint64_t left = 0;
    uint64_t right = 0;
    size_t nonzero_frames = 0;
    if (stats == NULL) {
        return;
    }
    for (size_t frame = 0; interleaved != NULL && frame < frames; ++frame) {
        int32_t l = interleaved[frame * 2U];
        int32_t r = interleaved[frame * 2U + 1U];
        left += (uint64_t)(l * l);
        right += (uint64_t)(r * r);
        if (l != 0 || r != 0) ++nonzero_frames;
    }
    stats->rms_left = interleaved != NULL ? rms_from_sum(left, frames) : 0U;
    stats->rms_right = interleaved != NULL ? rms_from_sum(right, frames) : 0U;
    stats->nonzero_frames = nonzero_frames;
    stats->nonzero = nonzero_frames != 0U;
}
