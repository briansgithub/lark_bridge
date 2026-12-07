#!/usr/bin/env bash
# bt-pin.sh - pin BlueZ to the fake-car controller by address (rig Pi only).
#
# Run at boot by larkbridge-rig-bt-pin.service, after bluetooth.service. RIG_BT_ADDR is the
# USB-BT500 (since 2026-12-07). Any other controller (the onboard BCM43438) is powered off
# and rfkill-blocked, and the unit FAILS if the pinned controller is missing,
# so selftest.sh and `systemctl --failed` show it instead of the fake car silently using
# the wrong radio.
set -euo pipefail
# shellcheck source-path=SCRIPTDIR source=lib.sh
. "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/lib.sh"
rig_load_conf

ADDR="${RIG_BT_ADDR:-}"
ALIAS="${RIG_BT_ALIAS:-LarkRig Fake Car}"
is_bdaddr "$ADDR" || die "RIG_BT_ADDR is not set to a controller address in $RIG_CONF"

rfkill_ids() {   # rfkill switch numbers of one hci device
  local path
  for path in /sys/class/bluetooth/"$1"/rfkill*; do
    [ -e "$path" ] && printf '%s\n' "${path##*/rfkill}"
  done
}

deadline=$((SECONDS + 30))
pinned=""
while [ "$SECONDS" -lt "$deadline" ]; do
  pinned="$(bt_pinned_index "$ADDR" || true)"
  [ -n "$pinned" ] && break
  sleep 1
done
[ -n "$pinned" ] || die "fake-car controller $ADDR not found (btmgmt info lists: $(bt_controllers | tr '\n' ' '))"

while read -r idx addr; do
  [ "$idx" = "$pinned" ] && continue
  warn "foreign controller $idx ($addr): powering off and blocking"
  btmgmt --index "${idx#hci}" power off >/dev/null 2>&1 || true
  for id in $(rfkill_ids "$idx"); do rfkill block "$id" || true; done
done < <(bt_controllers)

for id in $(rfkill_ids "$pinned"); do rfkill unblock "$id" || true; done
(sleep 0.5) | timeout 5 btmgmt --index "${pinned#hci}" power on >/dev/null 2>&1 ||
  warn "could not power on $pinned"
# No role switch: the 32UE stays the central (master) of the links it opens, as with the CR-V
# (2026-12-07). As peripheral, its own eSCO setup to this controller fails ("Invalid LMP
# Parameters"), so the car's call audio would never open.
hciconfig "$pinned" lp hold,sniff 2>/dev/null || warn "could not turn off role switch on $pinned"
(sleep 0.5) | timeout 5 btmgmt --index "${pinned#hci}" connectable on >/dev/null 2>&1 ||
  warn "could not set $pinned connectable"
busctl set-property org.bluez "/org/bluez/$pinned" org.bluez.Adapter1 Alias s "$ALIAS" \
  >/dev/null 2>&1 || warn "could not set the adapter alias (bluetoothd not ready?)"
ok "pinned to $pinned ($ADDR)"
