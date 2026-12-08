/* Car link role (see output_bt_role.h).
 *
 * ESP-IDF has no public role-switch API, so this file uses Bluedroid's internal one. Bluedroid
 * is not thread-safe: the work is posted to its BTU task with the stack's own
 * "post to task" message (btu_hcif.c uses the same), and runs there.
 *
 * If the car refuses the switch, the 32UE asks for eSCO with "don't care" latency and
 * retransmission: as peripheral its default request (10 ms, retransmission for power) fails
 * with "Invalid LMP Parameters", the don't-care request opens (bench, 2026-12-07). */
#include "output_bt_role.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"

#include "common/bt_target.h"
#include "osi/allocator.h"
#include "stack/bt_types.h"
#include "stack/btm_api.h"
#include "stack/btu.h"

static const char *TAG = "output_bt_role";

static atomic_int s_role = OUTPUT_BT_ROLE_UNKNOWN;
static atomic_uint s_requests;
static atomic_uint s_switched;
static atomic_uint s_failed;
static atomic_uint s_not_sent;
static atomic_uint s_last_status;
static atomic_uint s_esco_relaxed; /* eSCO requests set to don't-care because the 32UE was peripheral */
static atomic_bool s_esco_test;    /* test image: a `fault esco_*` setting overrides the automatic one */
static int s_esco_mode = -1;       /* BTU task only: -1 unset, 0 stack default, 1 relaxed */

/* bta_ag_sco.c: the AG's eSCO settings for the next SCO it opens (no header exports it). */
extern void bta_ag_set_esco_param(BOOLEAN set_reset, tBTM_ESCO_PARAMS *param);

typedef struct {
    post_to_task_hack_t hack; /* must be first: the BTU task calls hack.callback */
    BD_ADDR bda;
    bool want_central;
} role_msg_t;

/* BTU task: the stack's eSCO request while central, the don't-care one while peripheral. */
static void apply_esco(UINT8 role)
{
    int mode = role == HCI_ROLE_MASTER ? 0 : 1;
    if (mode == s_esco_mode || atomic_load(&s_esco_test)) {
        return;
    }
    s_esco_mode = mode;
    if (mode == 0) {
        bta_ag_set_esco_param(FALSE, NULL);
        return;
    }
    tBTM_ESCO_PARAMS relaxed = {
        .tx_bw = BTM_64KBITS_RATE,
        .rx_bw = BTM_64KBITS_RATE,
        .max_latency = 0xFFFF,                   /* don't care */
        .voice_contfmt = BTM_VOICE_SETTING_CVSD,
        /* the stack's CVSD packet types: HV1-3 (dropped with Secure Connections), EV3, 2-EV3 */
        .packet_types = BTM_SCO_LINK_ONLY_MASK | BTM_SCO_PKT_TYPES_MASK_EV3 | BTM_SCO_PKT_TYPES_MASK_NO_3_EV3 |
                        BTM_SCO_PKT_TYPES_MASK_NO_2_EV5 | BTM_SCO_PKT_TYPES_MASK_NO_3_EV5,
        .retrans_effort = BTM_ESCO_RETRANS_DONTCARE,
    };
    bta_ag_set_esco_param(TRUE, &relaxed);
    atomic_fetch_add(&s_esco_relaxed, 1U);
    ESP_LOGW(TAG, "CARROLE 32UE stays the car's peripheral: eSCO request set to don't-care latency/retransmission");
}

static void store_role(UINT8 role)
{
    atomic_store(&s_role, role == HCI_ROLE_MASTER ? OUTPUT_BT_ROLE_CENTRAL : OUTPUT_BT_ROLE_PERIPHERAL);
    apply_esco(role);
}

/* BTU task: the controller finished a switch we asked for. */
static void switch_done(void *param)
{
    const tBTM_ROLE_SWITCH_CMPL *done = (const tBTM_ROLE_SWITCH_CMPL *)param;
    if (done == NULL) {
        return;
    }
    /* A car that refuses the switch can still report status 0x00 (seen with a link policy
     * without role switch): judge by the role the 32UE ends up with. */
    atomic_store(&s_last_status, done->hci_status);
    store_role(done->role);
    if (done->hci_status == HCI_SUCCESS && done->role == HCI_ROLE_MASTER) {
        atomic_fetch_add(&s_switched, 1U);
    } else {
        atomic_fetch_add(&s_failed, 1U);
    }
    ESP_LOGW(TAG, "CARROLE switch to central done: hci status 0x%02x, role now %s", done->hci_status,
             done->role == HCI_ROLE_MASTER ? "central" : "peripheral");
}

/* BTU task. */
static void role_work(BT_HDR *msg)
{
    role_msg_t *work = (role_msg_t *)msg->data;
    UINT8 role = 0xFF;
    if (BTM_GetRole(work->bda, &role) != BTM_SUCCESS) {
        atomic_store(&s_role, OUTPUT_BT_ROLE_UNKNOWN);
    } else {
        bool ask = work->want_central && role != HCI_ROLE_MASTER;
        if (ask) {
            atomic_store(&s_role, OUTPUT_BT_ROLE_PERIPHERAL); /* switch_done settles the eSCO request */
        } else {
            store_role(role);
        }
        if (ask) {
            tBTM_STATUS status = BTM_SwitchRole(work->bda, HCI_ROLE_MASTER, switch_done);
            if (status == BTM_CMD_STARTED) {
                atomic_fetch_add(&s_requests, 1U);
            } else {
                atomic_fetch_add(&s_not_sent, 1U);
                atomic_store(&s_last_status, status);
                store_role(role);
            }
            ESP_LOGW(TAG, "CARROLE 32UE is the car's peripheral: switch to central %s (btm %u)",
                     status == BTM_CMD_STARTED ? "requested" : "not sent", (unsigned)status);
        }
    }
    osi_free(msg);
}

static void post(const uint8_t bda[6], bool want_central)
{
    BT_HDR *msg = (BT_HDR *)osi_malloc(sizeof(BT_HDR) + sizeof(role_msg_t));
    if (msg == NULL) {
        return;
    }
    memset(msg, 0, sizeof(BT_HDR) + sizeof(role_msg_t));
    msg->event = BTU_POST_TO_TASK_NO_GOOD_HORRIBLE_HACK;
    role_msg_t *work = (role_msg_t *)msg->data;
    work->hack.callback = role_work;
    memcpy(work->bda, bda, BD_ADDR_LEN);
    work->want_central = want_central;
    if (!btu_task_post(SIG_BTU_HCI_MSG, msg, 0)) {
        osi_free(msg);
    }
}

void output_bt_role_want_central(const uint8_t bda[6])
{
    post(bda, true);
}

void output_bt_role_refresh(const uint8_t bda[6])
{
    post(bda, false);
}

int output_bt_role_get(void)
{
    return atomic_load(&s_role);
}

void output_bt_role_get_stats(output_bt_role_stats_t *out)
{
    out->role = atomic_load(&s_role);
    out->requests = atomic_load(&s_requests);
    out->switched = atomic_load(&s_switched);
    out->failed = atomic_load(&s_failed);
    out->not_sent = atomic_load(&s_not_sent);
    out->last_status = (uint8_t)atomic_load(&s_last_status);
    out->esco_relaxed = atomic_load(&s_esco_relaxed);
}

void output_bt_role_forget(void)
{
    atomic_store(&s_role, OUTPUT_BT_ROLE_UNKNOWN);
}

#if CONFIG_LARKBRIDGE_TEST_IMAGE

typedef struct {
    post_to_task_hack_t hack; /* must be first */
    bool reset;
    tBTM_ESCO_PARAMS params;
} esco_msg_t;

static void esco_work(BT_HDR *msg)
{
    esco_msg_t *work = (esco_msg_t *)msg->data;
    bta_ag_set_esco_param(work->reset ? FALSE : TRUE, &work->params);
    atomic_store(&s_esco_test, !work->reset); /* `def`: back to the automatic setting */
    s_esco_mode = work->reset ? 0 : -1;
    osi_free(msg);
}

bool output_bt_role_test_esco(const char *preset)
{
    tBTM_ESCO_PARAMS params = {
        .tx_bw = BTM_64KBITS_RATE,
        .rx_bw = BTM_64KBITS_RATE,
        .voice_contfmt = BTM_VOICE_SETTING_CVSD,
    };
    const UINT16 no_edr = BTM_SCO_PKT_TYPES_MASK_NO_2_EV3 | BTM_SCO_PKT_TYPES_MASK_NO_3_EV3 |
                          BTM_SCO_PKT_TYPES_MASK_NO_2_EV5 | BTM_SCO_PKT_TYPES_MASK_NO_3_EV5;
    bool reset = false;
    if (strcmp(preset, "s1") == 0) {
        params.max_latency = 7;
        params.packet_types = BTM_SCO_PKT_TYPES_MASK_EV3 | no_edr;
        params.retrans_effort = BTM_ESCO_RETRANS_POWER;
    } else if (strcmp(preset, "2ev3") == 0) {
        params.max_latency = 10;
        params.packet_types = BTM_SCO_PKT_TYPES_MASK_NO_3_EV3 | BTM_SCO_PKT_TYPES_MASK_NO_2_EV5 |
                              BTM_SCO_PKT_TYPES_MASK_NO_3_EV5;
        params.retrans_effort = BTM_ESCO_RETRANS_POWER;
    } else if (strcmp(preset, "dc") == 0) {
        params.max_latency = 0xFFFF;
        params.packet_types = BTM_SCO_PKT_TYPES_MASK_EV3 | BTM_SCO_PKT_TYPES_MASK_EV4 |
                              BTM_SCO_PKT_TYPES_MASK_EV5 | BTM_SCO_PKT_TYPES_MASK_NO_2_EV5 |
                              BTM_SCO_PKT_TYPES_MASK_NO_3_EV5;
        params.retrans_effort = BTM_ESCO_RETRANS_DONTCARE;
    } else if (strcmp(preset, "def") == 0) {
        reset = true;
    } else if (strncmp(preset, "x", 1U) == 0) {
        /* x<latency>_<packet types hex>_<retransmission>, e.g. x65535_3c8_255 */
        char *end = NULL;
        unsigned long latency = strtoul(preset + 1, &end, 10);
        if (end == NULL || *end != '_') return false;
        unsigned long packets = strtoul(end + 1, &end, 16);
        if (end == NULL || *end != '_') return false;
        unsigned long retrans = strtoul(end + 1, &end, 10);
        if (end == NULL || *end != '\0' || latency > 0xFFFFUL || packets > 0xFFFFUL || retrans > 0xFFUL) return false;
        params.max_latency = (UINT16)latency;
        params.packet_types = (UINT16)packets;
        params.retrans_effort = (UINT8)retrans;
    } else {
        return false;
    }
    BT_HDR *msg = (BT_HDR *)osi_malloc(sizeof(BT_HDR) + sizeof(esco_msg_t));
    if (msg == NULL) {
        return false;
    }
    memset(msg, 0, sizeof(BT_HDR) + sizeof(esco_msg_t));
    msg->event = BTU_POST_TO_TASK_NO_GOOD_HORRIBLE_HACK;
    esco_msg_t *work = (esco_msg_t *)msg->data;
    work->hack.callback = esco_work;
    work->reset = reset;
    work->params = params;
    if (!btu_task_post(SIG_BTU_HCI_MSG, msg, 0)) {
        osi_free(msg);
        return false;
    }
    ESP_LOGW(TAG, "CARROLE test eSCO settings: %s (latency %u, packets 0x%04x, retrans %u)", preset,
             (unsigned)params.max_latency, (unsigned)params.packet_types, (unsigned)params.retrans_effort);
    return true;
}
#endif
