/* Count HCI "Connection Already Exists" (0x0b) results for outgoing pages.
 *
 * When the phone's Bluetooth comes back while we page it, the controller can keep
 * a half-open ACL after Bluedroid gives up on the profile connection. Every later
 * Create_Connection then fails with 0x0b inside L2CAP's own retry loop, which
 * never reaches the GAP ACL events the app sees. The reconnect worker watches
 * this counter and recycles the stack (HCI_Reset) to clear the orphan. */
#include "common/bt_target.h"
#include "stack/bt_types.h"
#include "stack/hcidefs.h"

BOOLEAN __real_l2c_link_hci_conn_comp(UINT8 status, UINT16 handle, BD_ADDR p_bda);

static volatile UINT32 s_lb_conn_exists;

UINT32 larkbridge_conn_exists_count(void)
{
    return s_lb_conn_exists;
}

/* Test images only: pretend that many pages hit 0x0b, to exercise the recycle path. */
void larkbridge_conn_exists_inject(UINT32 count)
{
    s_lb_conn_exists += count;
}

BOOLEAN __wrap_l2c_link_hci_conn_comp(UINT8 status, UINT16 handle, BD_ADDR p_bda)
{
    if (status == HCI_ERR_CONNECTION_EXISTS) {
        ++s_lb_conn_exists;
    }
    return __real_l2c_link_hci_conn_comp(status, handle, p_bda);
}
