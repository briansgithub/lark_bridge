#!/usr/bin/env python3
"""Turn a car_capture.py run into a pass/fail drive report.

Usage: car_report.py <car_..._s31.log> [<car_..._output.log>]

Reads the S31's 1 s stats lines (and the 32UE's, if given) and prints:
  - every transition of what LarkBridge offers the phone (none / a2dp / a2dp_hfp),
    with the trigger (car, mic, call) and how long the phone link took to follow;
  - each mid-call mic loss: beep time, cancel or call move, and its timing;
  - problems: reboots and their reset reason, panics, stack recycles, strikes,
    reconnect suppression, HFP flapping, and transitions slower than the targets.

Exit code 0 when no problem was found, 1 otherwise. Older logs without the
presence fields still get the reboot/panic/recycle checks."""
import json
import re
import sys
from dataclasses import dataclass, field

HFP_CONNECTED = 3     # esp_hf_client SLC connected
A2DP_CONNECTED = 2    # esp_a2d connected
TARGET_S = {"a2dp_hfp": 20.0, "a2dp": 30.0, "none": 90.0}  # link settles after a change
GRACE_S = 15.0
FLAP_WINDOW_S = 300.0
FLAP_LIMIT = 3        # uncommanded HFP drops in FLAP_WINDOW_S that count as flapping
PANIC_RE = re.compile(rb"Guru Meditation|abort\(\) was called|assert failed|"
                      rb"Backtrace:|panic'ed|\bassert\b.*\.c")
POWER_RESETS = {"poweron", "usb", "sw", "unknown"}  # power cycles, flashing, our own reboot


def reboot(rep, t, board, reset):
    """A power cycle (car ignition, replug) is normal; a crash or brownout is not."""
    if reset in POWER_RESETS:
        rep.say(t, f"{board} restarted (reset={reset})")
    else:
        rep.problem(t, f"{board} rebooted (reset={reset})")


ATTACH_RE = re.compile(rb"^=== (\w+) attached .* at (\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)")


@dataclass
class Sample:
    t: float               # seconds since the first sample (survives reboots)
    up_ms: int
    reset: str
    hfp: int
    a2dp: int
    presence: dict
    bt: dict


@dataclass
class Report:
    lines: list = field(default_factory=list)
    problems: list = field(default_factory=list)

    def say(self, t, msg):
        self.lines.append(f"{fmt(t)}  {msg}")

    def problem(self, t, msg):
        self.problems.append(f"{fmt(t)}  {msg}")


def fmt(t):
    m, s = divmod(int(t), 60)
    h, m = divmod(m, 60)
    return f"+{h:d}:{m:02d}:{s:02d}"


def read_stats(path):
    """Return (stats dicts, panic lines, attach time, count of "malloc failed" lines)."""
    samples, panics, attach = [], [], None
    alloc_fail = 0
    with open(path, "rb") as f:
        for raw in f:
            if b"malloc failed" in raw:
                alloc_fail += 1
            m = ATTACH_RE.match(raw)
            if m and attach is None:
                attach = m.group(2).decode()
            if PANIC_RE.search(raw):
                panics.append(raw.strip()[:160].decode("utf-8", "replace"))
            if raw.startswith(b"UE "):
                continue  # bench logs interleave the 32UE with this prefix
            i = raw.find(b'{"t":"stats"')
            if i < 0:
                continue
            try:
                samples.append(json.loads(raw[i:]))
            except ValueError:
                continue  # a line cut by a reconnect
    return samples, panics, attach, alloc_fail


def timeline(stats):
    """Stats -> Samples on one clock. A drop in up_ms is a reboot; time keeps going."""
    out, offset, last_up = [], 0.0, None
    for s in stats:
        up = s.get("up_ms")
        if up is None:
            continue
        if last_up is not None and up < last_up:
            offset = out[-1].t + 1.0 - up / 1000.0  # assume ~1 s lost across the reboot
        elif last_up is None:
            offset = -up / 1000.0
        last_up = up
        bt = s.get("bt") or {}
        out.append(Sample(up / 1000.0 + offset, up, s.get("reset", "?"), bt.get("hfp_state", -1),
                          bt.get("a2dp_state", -1), s.get("presence") or {}, bt))
    return out


def analyse_s31(samples, rep):
    if not samples:
        rep.problem(0, "no S31 stats lines found")
        return
    prev = samples[0]
    rep.say(prev.t, f"start: wanted={prev.presence.get('wanted', '?')} hfp={prev.hfp} "
                    f"a2dp={prev.a2dp} reset={prev.reset}")
    pending = None          # (since, wanted) waiting for the link to follow
    hfp_drops = []          # HFP lost while LarkBridge still offered the headset
    grace = None            # time the current mid-call grace started
    for s in samples[1:]:
        p, q = s.presence, prev.presence
        if s.up_ms < prev.up_ms:
            reboot(rep, s.t, "S31", s.reset)
            pending = grace = None
        for key, label in (("recycles", "BT stack recycle"),
                           ("intentional_disconn_count", "user-disconnect strike")):
            a, b = prev.bt.get(key), s.bt.get(key)
            if a is not None and b is not None and b > a and s.up_ms >= prev.up_ms:
                (rep.say if key == "recycles" and s.bt.get("conn_exists", 0) > prev.bt.get(
                    "conn_exists", 0) else rep.problem)(s.t, f"{label} ({a} -> {b})")
        if s.bt.get("reconnect_suppressed") and not prev.bt.get("reconnect_suppressed"):
            rep.problem(s.t, "phone reconnect suppressed (strike limit)")

        for key in ("car", "mic", "in_call", "slow"):
            if key in p and p.get(key) != q.get(key):
                rep.say(s.t, f"{key} {'on' if p[key] else 'off'}")
        if p.get("wanted") and p.get("wanted") != q.get("wanted"):
            rep.say(s.t, f"offer {q.get('wanted')} -> {p['wanted']}")
            pending = (s.t, p["wanted"])

        if (prev.hfp == HFP_CONNECTED and s.hfp != HFP_CONNECTED and s.up_ms >= prev.up_ms and
                q.get("wanted") == p.get("wanted") == "a2dp_hfp"):
            rep.say(s.t, "HFP dropped although the headset was still offered")
            hfp_drops = [t for t in hfp_drops if s.t - t < FLAP_WINDOW_S] + [s.t]
            if len(hfp_drops) == FLAP_LIMIT:
                rep.problem(s.t, f"HFP flapping: {FLAP_LIMIT} unrequested drops in "
                                 f"{FLAP_WINDOW_S:.0f} s")
        if s.hfp != prev.hfp or s.a2dp != prev.a2dp:
            rep.say(s.t, f"phone link hfp={s.hfp} a2dp={s.a2dp}")

        if pending:
            since, want = pending
            settled = {"a2dp_hfp": s.hfp == HFP_CONNECTED and s.a2dp == A2DP_CONNECTED,
                       "a2dp": s.hfp != HFP_CONNECTED and s.a2dp == A2DP_CONNECTED,
                       "none": s.hfp != HFP_CONNECTED and s.a2dp != A2DP_CONNECTED}.get(want)
            if p.get("in_call") and want != "a2dp":
                pending = None  # in a call HFP is frozen on purpose
            elif settled:
                rep.say(s.t, f"  settled {want} in {s.t - since:.1f} s")
                if s.t - since > TARGET_S[want]:
                    rep.problem(s.t, f"slow: {want} took {s.t - since:.1f} s "
                                     f"(target {TARGET_S[want]:.0f} s)")
                pending = None
            elif s.t - since > TARGET_S[want] * 3:
                rep.problem(s.t, f"never settled to {want} ({s.t - since:.0f} s)")
                pending = None

        if p.get("beeps", 0) > q.get("beeps", 0):
            rep.say(s.t, "beep (mic lost in a call)")
        if p.get("grace_ms", 0) and not q.get("grace_ms", 0):
            grace = s.t
        if grace is not None and not p.get("grace_ms", 0):
            if p.get("rearm") and not q.get("rearm"):
                rep.say(s.t, f"call moved to the phone {s.t - grace + 2:.1f} s after the mic loss")
                if s.t - grace + 2 > GRACE_S + 3:
                    rep.problem(s.t, "call moved late")
            else:
                rep.say(s.t, f"grace cancelled after {s.t - grace:.1f} s")
            grace = None
        prev = s
    last = samples[-1]
    rep.say(last.t, f"end: wanted={last.presence.get('wanted', '?')} hfp={last.hfp} a2dp={last.a2dp} "
                    f"recycles={last.bt.get('recycles', '?')}")


def analyse_output(stats, rep):
    for prev, s in zip(timeline(stats), timeline(stats)[1:]):
        if s.up_ms < prev.up_ms:
            reboot(rep, s.t, "32UE", s.reset)
    if stats:
        heap = (stats[-1].get("heap") or {}).get("min")
        pauses = (stats[-1].get("a2dp") or {}).get("heap_pause")
        rep.lines.append(f"32UE: {len(stats)} samples, heap min {heap}, A2DP heap-guard pauses {pauses}")
        # The A2DP heap guard (e374509) holds free heap near 12 KB on purpose.
        if heap is not None and heap < 10240:
            rep.problem(0, f"32UE heap low ({heap} bytes)")


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    rep = Report()
    stats, panics, attach, _ = read_stats(argv[1])
    rep.lines.append(f"S31 log {argv[1]} (first attach {attach or '?'}; times are since then)")
    analyse_s31(timeline(stats), rep)
    for line in panics:
        rep.problem(0, f"S31 panic/assert: {line}")
    if len(argv) > 2:
        ostats, opanics, _, alloc_fail = read_stats(argv[2])
        analyse_output(ostats, rep)
        if alloc_fail:
            rep.problem(0, f"32UE Bluetooth allocations failed {alloc_fail} times (malloc failed)")
        for line in opanics:
            rep.problem(0, f"32UE panic/assert: {line}")
    print("\n".join(rep.lines))
    print()
    if rep.problems:
        print(f"PROBLEMS ({len(rep.problems)}):")
        print("\n".join("  " + p for p in rep.problems))
        return 1
    print("PASS: no problems found")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
