/* AFH channel assessment off (see bt_afh.h).
 *
 * ESP-IDF has no call for HCI_Write_AFH_Channel_Assessment_Mode (Bluedroid's vendor-command call
 * forces the vendor opcode group), so the command is built here in Bluedroid's own command
 * buffers and queued from the Bluetooth (BTU) task, like btsnd_hcic_set_afh_channels() does.
 * A read-back confirms it. The answers arrive in the HCI task, which hands them to the
 * callbacks below. */
#include "bt_afh.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>

#include "esp_log.h"

#include "common/bt_target.h"
#include "hci/hci_layer.h"
#include "osi/allocator.h"
#include "stack/bt_types.h"
#include "stack/btu.h"
#include "stack/hcidefs.h"
#include "stack/hcimsgs.h"

#define AFH_ASSESSMENT_DISABLED 0x00U

static const char *TAG = "s31_afh";
static atomic_int s_state = S31_BT_AFH_PENDING;

/* HCI task: Command Complete. The callback owns the event packet. */
static void command_complete(BT_HDR *response, void *context)
{
    (void)context;
    /* event code, length, credits, then opcode (2), status, return parameters */
    const uint8_t *p = response->data + response->offset + 3U;
    uint16_t opcode = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
    uint8_t status = p[2];
    if (opcode == HCI_WRITE_AFH_ASSESSMENT_MODE) {
        if (status != HCI_SUCCESS) {
            atomic_store(&s_state, S31_BT_AFH_FAILED);
            ESP_LOGW(TAG, "controller refused AFH channel assessment off: status 0x%02x", status);
        }
    } else if (status != HCI_SUCCESS || response->len < 7U) {
        atomic_store(&s_state, S31_BT_AFH_FAILED);
        ESP_LOGW(TAG, "AFH channel assessment read-back failed: status 0x%02x", status);
    } else if (p[3] == AFH_ASSESSMENT_DISABLED) {
        int expected = S31_BT_AFH_PENDING;
        (void)atomic_compare_exchange_strong(&s_state, &expected, S31_BT_AFH_OFF);
        ESP_LOGI(TAG, "AFH channel assessment off: the phone link sends no channel reports");
    } else {
        atomic_store(&s_state, S31_BT_AFH_FAILED);
        ESP_LOGW(TAG, "AFH channel assessment still on after the write (mode %u)", (unsigned)p[3]);
    }
    osi_free(response);
}

/* HCI task: Command Status (only an error for these commands). With this callback set the
 * HCI layer leaves the command to us. */
static void command_status(uint8_t status, BT_HDR *command, void *context)
{
    (void)context;
    hci_cmd_metadata_t *metadata = HCI_GET_CMD_METAMSG(command);
    atomic_store(&s_state, S31_BT_AFH_FAILED);
    ESP_LOGW(TAG, "AFH command 0x%04x answered with status 0x%02x", metadata->opcode, status);
    hci_free_cmd_buf(command);
}

static bool queue_command(uint16_t opcode, const uint8_t *params, uint8_t length)
{
    BT_HDR *command = HCI_GET_CMD_BUF(length);
    if (command == NULL) {
        return false;
    }
    uint8_t *pp = command->data + command->offset;
    UINT16_TO_STREAM(pp, opcode);
    UINT8_TO_STREAM(pp, length);
    if (length != 0U) {
        ARRAY_TO_STREAM(pp, params, length);
    }
    hci_cmd_metadata_t *metadata = HCI_GET_CMD_METAMSG(command);
    metadata->command_complete_cb = command_complete;
    metadata->command_status_cb = command_status;
    metadata->opcode = opcode;
    hci_layer_get_interface()->transmit_command(command, command_complete, command_status, NULL);
    return true;
}

/* BTU task. */
static void assessment_off_work(BT_HDR *msg)
{
    static const uint8_t disabled = AFH_ASSESSMENT_DISABLED;
    bool queued = queue_command(HCI_WRITE_AFH_ASSESSMENT_MODE, &disabled, 1U) &&
                  queue_command(HCI_READ_AFH_ASSESSMENT_MODE, NULL, 0U);
    if (!queued) {
        atomic_store(&s_state, S31_BT_AFH_FAILED);
        ESP_LOGW(TAG, "no memory for the AFH channel assessment commands");
    }
    osi_free(msg);
}

void s31_bt_afh_assessment_off(void)
{
    atomic_store(&s_state, S31_BT_AFH_PENDING);
    BT_HDR *msg = (BT_HDR *)osi_malloc(sizeof(BT_HDR) + sizeof(post_to_task_hack_t));
    if (msg == NULL) {
        atomic_store(&s_state, S31_BT_AFH_FAILED);
        ESP_LOGW(TAG, "no memory to turn AFH channel assessment off");
        return;
    }
    memset(msg, 0, sizeof(BT_HDR) + sizeof(post_to_task_hack_t));
    msg->event = BTU_POST_TO_TASK_NO_GOOD_HORRIBLE_HACK;
    ((post_to_task_hack_t *)msg->data)->callback = assessment_off_work;
    if (!btu_task_post(SIG_BTU_HCI_MSG, msg, 0)) {
        osi_free(msg);
        atomic_store(&s_state, S31_BT_AFH_FAILED);
        ESP_LOGW(TAG, "Bluetooth task queue full: AFH channel assessment stays on");
    }
}

s31_bt_afh_state_t s31_bt_afh_state(void)
{
    return (s31_bt_afh_state_t)atomic_load(&s_state);
}
