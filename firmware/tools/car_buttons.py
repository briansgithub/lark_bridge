"""List what the car sent for each button press in a call-button probe log.

    py -3 firmware/tools/car_buttons.py car_<ts>_output.log

Reads the 32UE log written by car_capture.py. The firmware logs every command the
car sends as `CARBTN avrcp ...` (media keys) or `CARBTN hfp ...` (hands-free AT
commands), and every fake-call change as `CARCALL ...`. Notes typed into
car_capture.py (`>>> HH:MM:SS NOTE ...`) start a new group, so typing what you are
about to press, then pressing it, gives one group per button.
"""
from __future__ import annotations

import re
import sys
from collections import Counter

ESP_LINE = re.compile(r"^[IWE] \((\d+)\) [\w.]+: (CARBTN|CARCALL) (.*)$")
NOTE = re.compile(r"^>>> (\d\d:\d\d:\d\d) NOTE (.*)$")
SENT = re.compile(r"^>>> (\d\d:\d\d:\d\d) (fault call_\w+)$")
# Polled every few seconds by the car; noise in a per-button list.
POLLS = ("hfp CIND?", "hfp CLCC?", "hfp COPS?", "hfp CNUM?")


def is_poll(text: str) -> bool:
    return text.startswith(POLLS)


def parse(lines):
    """Yield (kind, stamp, text): kind is 'note', 'sent', 'car' or 'call'."""
    for raw in lines:
        line = raw.rstrip("\r\n")
        m = NOTE.match(line)
        if m:
            yield "note", m.group(1), m.group(2)
            continue
        m = SENT.match(line)
        if m:
            yield "sent", m.group(1), m.group(2)
            continue
        m = ESP_LINE.match(line)
        if m:
            stamp = f"+{int(m.group(1)) / 1000:.1f}s"
            yield ("car" if m.group(2) == "CARBTN" else "call"), stamp, m.group(3)


def report(events) -> str:
    out = []
    groups = [("(before the first note)", [])]
    counts = Counter()
    for kind, stamp, text in events:
        if kind == "note":
            groups.append((f"{stamp} {text}", []))
            continue
        if kind == "car":
            if is_poll(text):
                continue
            if text.startswith("avrcp") and text.split()[-1] == "release":
                continue
            counts[" ".join(text.split()[:2])] += 1
        groups[-1][1].append(f"  {stamp:>10}  {'laptop' if kind == 'sent' else kind:6} {text}")
    for title, items in groups:
        if not items and title.startswith("(before"):
            continue
        out.append(title)
        out.extend(items or ["  (nothing from the car)"])
    out.append("")
    out.append("Commands from the car (polls and key releases left out):")
    if counts:
        out.extend(f"  {n:4}  {what}" for what, n in counts.most_common())
    else:
        out.append("  none: check that the 32UE runs the probe image and the car was connected")
    return "\n".join(out)


def main(argv) -> int:
    if len(argv) != 2:
        print(__doc__)
        return 2
    with open(argv[1], encoding="utf-8", errors="replace") as f:
        print(report(parse(f)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
