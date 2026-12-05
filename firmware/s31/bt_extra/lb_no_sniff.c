/* LarkBridge S31: keep the phone ACL out of host-requested sniff/hold/park.
 *
 * The default link policy override (BTA_DM_LINK_POLICY_SETTINGS) only makes the
 * controller refuse sniff requested by the phone. Bluedroid's BTA power manager
 * still asks for sniff itself through BTM_SetPowerMode (e.g. ~80 ms after an
 * HFP SLC comes up), and the v6.1-rc1 S31 controller can then double-free an LMP
 * buffer (tlsf "block already marked as free" in r_olc_acl_datapath_lmp_tx) or
 * assert in olc_acl_sniff.c. Linked with -Wl,--wrap=BTM_SetPowerMode, this
 * refuses every non-active request; BTA records the mode as failed and stops. */
#include "common/bt_target.h"
#include "stack/btm_api.h"

tBTM_STATUS __real_BTM_SetPowerMode(UINT8 pm_id, BD_ADDR remote_bda, tBTM_PM_PWR_MD *p_mode);

static volatile UINT32 s_lb_sniff_refused;

UINT32 larkbridge_sniff_refused_count(void)
{
    return s_lb_sniff_refused;
}

tBTM_STATUS __wrap_BTM_SetPowerMode(UINT8 pm_id, BD_ADDR remote_bda, tBTM_PM_PWR_MD *p_mode)
{
    if (p_mode != NULL && (p_mode->mode & ~BTM_PM_MD_FORCE) != BTM_PM_MD_ACTIVE) {
        ++s_lb_sniff_refused;
        return BTM_MODE_UNSUPPORTED;
    }
    return __real_BTM_SetPowerMode(pm_id, remote_bda, p_mode);
}

/* Bluedroid's AV code re-enables HCI_ENABLE_SNIFF_MODE per link once A2DP is up
 * (bta_sys_set_policy), which lets the phone put the ACL into sniff again.
 * Linked with -Wl,--wrap=BTM_SetLinkPolicy: strip sniff/hold/park from every
 * per-link policy written from outside btm_acl.c. */
tBTM_STATUS __real_BTM_SetLinkPolicy(BD_ADDR remote_bda, UINT16 *settings);

static volatile UINT32 s_lb_policy_masked;

UINT32 larkbridge_link_policy_masked_count(void)
{
    return s_lb_policy_masked;
}

tBTM_STATUS __wrap_BTM_SetLinkPolicy(BD_ADDR remote_bda, UINT16 *settings)
{
    const UINT16 low_power = HCI_ENABLE_SNIFF_MODE | HCI_ENABLE_HOLD_MODE | HCI_ENABLE_PARK_MODE;
    if (settings != NULL && (*settings & low_power) != 0U) {
        *settings &= (UINT16)~low_power;   /* keep the caller's cached policy honest too */
        ++s_lb_policy_masked;
    }
    return __real_BTM_SetLinkPolicy(remote_bda, settings);
}
