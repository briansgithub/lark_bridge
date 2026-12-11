/* Uplink packet size for CVSD on a plain SCO link (see hfp_sco_fix.h).
 *
 * The HF client's control block belongs to the Bluetooth (BTU) task, so the
 * change is posted there with the stack's "post to task" message (btu_hcif.c
 * uses the same) and made between two BTA events. */
#include "hfp_sco_fix.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_log.h"

#include "common/bt_target.h"
#include "osi/allocator.h"
#include "stack/bt_types.h"
#include "stack/btm_api.h"
#include "stack/btu.h"
#include "bta_hf_client_int.h"
#include "bta/bta_hf_client_co.h"

static const char *TAG = "s31_sco";
static atomic_uint s_fixes;

typedef struct {
    post_to_task_hack_t hack;
    uint16_t pkt_bytes;
} fix_msg_t;

static void fix_work(BT_HDR *msg)
{
    fix_msg_t *work = (fix_msg_t *)msg->data;
    tBTA_HF_CLIENT_SCB *scb = &bta_hf_client_cb.scb;
    if (scb->sco_state == BTA_HF_CLIENT_SCO_OPEN_ST && scb->air_mode == BTM_SCO_AIR_MODE_CVSD &&
        scb->out_pkt_len == 0U) {
        scb->out_pkt_len = work->pkt_bytes;
        if (scb->in_pkt_len == 0U) {
            scb->in_pkt_len = work->pkt_bytes;
        }
        bta_hf_client_sco_co_open(scb->sco_idx, scb->air_mode, (UINT8)work->pkt_bytes,
                                  BTA_HF_CLIENT_CI_SCO_DATA_EVT);
        atomic_fetch_add_explicit(&s_fixes, 1U, memory_order_relaxed);
        ESP_LOGW(TAG, "CVSD on a plain SCO link: uplink packets set to %u bytes",
                 (unsigned)work->pkt_bytes);
    }
    osi_free(msg);
}

void s31_hfp_sco_fix_cvsd(uint32_t pkt_bytes)
{
    if (pkt_bytes == 0U || pkt_bytes > 255U || (pkt_bytes % 2U) != 0U) {
        return;
    }
    BT_HDR *msg = (BT_HDR *)osi_malloc(sizeof(BT_HDR) + sizeof(fix_msg_t));
    if (msg == NULL) {
        return;
    }
    memset(msg, 0, sizeof(BT_HDR) + sizeof(fix_msg_t));
    msg->event = BTU_POST_TO_TASK_NO_GOOD_HORRIBLE_HACK;
    fix_msg_t *work = (fix_msg_t *)msg->data;
    work->hack.callback = fix_work;
    work->pkt_bytes = (uint16_t)pkt_bytes;
    if (!btu_task_post(SIG_BTU_HCI_MSG, msg, 0)) {
        osi_free(msg);
    }
}

uint32_t s31_hfp_sco_fix_count(void)
{
    return atomic_load_explicit(&s_fixes, memory_order_relaxed);
}
