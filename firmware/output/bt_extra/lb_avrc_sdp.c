/* LarkBridge: rewrite the AVRCP Target SDP record in place (compiled into __idf_bt).
 *
 * IDF v6.0.2 advertises our TG as AVRCP 1.6 (cover art on) / AVCTP 1.4, category 1,
 * with the browsing PSM in AdditionalProtocolDescriptorLists. We implement only
 * AVRCP 1.3 metadata (no browsing, no player selection). This presents the record a
 * plain AVRCP 1.3 TG would publish, so a head unit never takes the 1.4+ paths. */
#include "common/bt_target.h"
#include "stack/sdp_api.h"
#include "stack/sdpdefs.h"
#include "stack/avct_api.h"
#include "stack/avrc_api.h"
#include "bta_ar_int.h"

#include <stdbool.h>

bool larkbridge_avrc_tg_sdp_v13(void)
{
    UINT32 handle = bta_ar_cb.sdp_tg_handle;
    if (handle == 0) {
        return false;
    }
    tSDP_PROTOCOL_ELEM proto[2] = {
        {UUID_PROTOCOL_L2CAP, 1, {AVCT_PSM, 0}},
        {UUID_PROTOCOL_AVCTP, 1, {AVCT_REV_1_2, 0}},
    };
    UINT8 features[2] = {0x00, AVRC_SUPF_TG_CAT1};
    BOOLEAN ok = SDP_AddProtocolList(handle, 2, proto);
    (void)SDP_DeleteAttribute(handle, ATTR_ID_ADDITION_PROTO_DESC_LISTS); /* FALSE if absent */
    ok &= SDP_AddProfileDescriptorList(handle, UUID_SERVCLASS_AV_REMOTE_CONTROL, AVRC_REV_1_3);
    ok &= SDP_AddAttribute(handle, ATTR_ID_SUPPORTED_FEATURES, UINT_DESC_TYPE, 2, features);
    return ok == TRUE;
}
