#!/usr/bin/env python3
"""Filter decode_capture.py output down to state changes.

Prints a line only when a line's frame bytes differ from the previous frame on
the same line (heartbeats are tracked separately), so long captures collapse to
their interesting moments.

Usage: python3 tools/decode_capture.py CAPTURE.sr | python3 tools/changes.py
"""
import sys

last = {}
for raw in sys.stdin:
    parts = raw.split()
    if len(parts) < 3:
        continue
    try:
        float(parts[0])
    except ValueError:
        continue
    line = parts[1]
    rest = raw.split(line, 1)[1]
    frame = rest.split("  ")[1] if "  " in rest else rest
    kind = "hb" if " 9" in frame[:9] else "st"
    key = (line, kind)
    if last.get(key) != frame:
        print(raw.rstrip())
        last[key] = frame
