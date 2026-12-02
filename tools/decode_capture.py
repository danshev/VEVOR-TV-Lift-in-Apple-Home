#!/usr/bin/env python3
"""Decode a VEVOR TV-lift RJ45 bus capture into a timestamped frame timeline.

Takes a sigrok capture (.sr from `sigrok-cli -d fx2lafw ... -o file.sr`), runs
sigrok's UART decoder on each bus line, groups bytes into frames by inter-byte
idle time (robust to 0x55 bytes inside payloads), and classifies them against
the protocol as currently understood (see notes/RESEARCH.md).

Usage:
  decode_capture.py captures/05_hold_up.sr
  decode_capture.py captures/05_hold_up.sr --pin2 D1 --pin4 D3 --extra pin1=D0
  decode_capture.py captures/05_hold_up.sr --summary-only
  decode_capture.py captures/05_hold_up.sr --csv out.csv
  decode_capture.py captures/05_hold_up.sr --session captures/05_hold_up.session.json --hide-repeats

With --session (written by tools/capture_session.py), every frame also gets its
time on the follow-along video's T+ clock, the video's cues are interleaved in
the timeline, and the summary lists the lag from each cue to the first bus
response.

Default channel map follows notes/CAPTURE_PLAN.md: analyzer channel n (sigrok D(n-1))
goes to RJ45 pin n, i.e. D1 = pin 2 (box TX), D3 = pin 4 (handset TX), and the
unknown pins D0 = pin 1, D5 = pin 6, D6 = pin 7, D7 = pin 8 are decoded too.
Measured 2026-11-26: the box transmits status on pin 4; pin 2 carries handset commands.
If directions turn out swapped, the classifier still works (it labels by content).
"""

from __future__ import annotations

import argparse
import csv
import json
import shutil
import statistics
import subprocess
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass, field

BAUD = 9600
BYTE_TIME_S = 10 / BAUD  # 8N1 = 10 bit times per byte
GAP_BYTE_TIMES = 1.5  # idle longer than this many byte times starts a new frame

# Opcodes as currently understood (Ginxo's sniff; yepher's Up entry is believed wrong).
OPCODES = {
    0xF0: "wake",
    0xE1: "UP (held)",
    0xE2: "DOWN (held)",
    0xE3: "release / no button",
    0xD1: "go preset 1",
    0xD2: "go preset 2",
    0xD3: "go preset 3",
    0xD7: "go preset 4",
    0xC1: "save preset 1",
    0xC2: "save preset 2",
    0xC3: "save preset 3",
    0xC4: "save preset 4",
    0xAB: "handset hello (power-up / plug-in)",
}
COUNTS_PER_CM = 44.0


@dataclass
class Frame:
    line: str  # label of the bus line it was seen on
    t: float  # seconds, start of first byte
    data: bytes
    kind: str = ""
    detail: str = ""
    fields: dict = field(default_factory=dict)


def run_uart_decoder(capture: str, channel: str, baud: int, samplerate: float | None, input_format: str | None):
    """Return list of (start_sample, byte) for one channel via sigrok-cli."""
    cmd = ["sigrok-cli", "-i", capture]
    if input_format:
        cmd += ["-I", input_format]
    cmd += [
        "-P", f"uart:rx={channel}:baudrate={baud}:format=hex",
        "-A", "uart=rx-data",
        "--protocol-decoder-samplenum",
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        sys.exit(f"sigrok-cli failed on channel {channel}:\n{proc.stderr.strip()}")
    out = []
    for line in proc.stdout.splitlines():
        # format: "<start>-<end> uart-1: <HEX>"
        try:
            span, rest = line.split(" ", 1)
            start = int(span.split("-")[0])
            value = int(rest.split(":", 1)[1].strip(), 16)
        except (ValueError, IndexError):
            continue
        out.append((start, value))
    return out


def get_samplerate(capture: str, input_format: str | None) -> float:
    cmd = ["sigrok-cli", "-i", capture]
    if input_format:
        cmd += ["-I", input_format]
    cmd += ["--show"]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    for line in proc.stdout.splitlines():
        if line.lower().startswith("samplerate:"):
            return float(line.split(":", 1)[1].strip())
    sys.exit("Could not determine samplerate (pass --samplerate).")


def group_frames(label: str, samples, samplerate: float, baud: int):
    gap = GAP_BYTE_TIMES * (10 / baud)
    frames: list[Frame] = []
    cur: list[int] = []
    cur_t = 0.0
    last_t = None
    for start, value in samples:
        t = start / samplerate
        if last_t is None or (t - last_t) > gap:
            if cur:
                frames.append(Frame(label, cur_t, bytes(cur)))
            cur, cur_t = [], t
        cur.append(value)
        last_t = t
    if cur:
        frames.append(Frame(label, cur_t, bytes(cur)))
    return frames


def classify(f: Frame) -> None:
    d = f.data
    if len(d) >= 2 and d[0] == 0x55 and d[1] == 0xAA:
        body = d[2:]
        if len(body) == 4:
            tt, lo, hi, ss = body
            kind = tt & 0xF0
            direction = {0: "none", 1: "down", 2: "up"}.get(tt & 0x03, "?3")
            if tt & 0x0C != 0x04:
                direction += f" (flags {tt & 0x0C:#04x})"
            flags = []
            if ss & 0x04:
                flags.append("moving")
            if ss & 0x80:
                flags.append("RESET-NEEDED?")
            if ss & ~0x84:
                flags.append(f"ss={ss:02x}")
            moving = ", ".join(flags) or "stopped"
            if kind == 0xA0:
                raw = lo | hi << 8
                f.kind = "status"
                f.fields = {"tt": tt, "raw": raw, "cm": raw / COUNTS_PER_CM, "dir": direction, "ss": ss}
                variant = "" if tt in (0xA4, 0xA5, 0xA6, 0xAC, 0xAD, 0xAE) else f" (variant tt={tt:02X})"
                f.detail = f"height {raw:5d} = {raw / COUNTS_PER_CM:6.1f} cm, last dir {direction}, {moving}{variant}"
                return
            if kind == 0xD0:
                f.kind = "hello-reply"
                f.fields = {"tt": tt, "dir": direction, "ss": ss, "payload": (lo, hi)}
                f.detail = f"box reply to the handset hello, payload {lo:02X} {hi:02X}, last dir {direction}, {moving}"
                return
            if kind == 0x90:
                f.kind = "heartbeat"
                f.fields = {"tt": tt, "dir": direction, "ss": ss, "payload": (lo, hi)}
                extra = "" if (lo, hi) == (0, 0) else f", payload {lo:02X} {hi:02X}"
                f.detail = f"heartbeat, last dir {direction}, {moving}{extra}"
                return
        if len(body) == 3 and body[0] == body[1] == body[2]:
            op = body[0]
            f.kind = "command"
            f.fields = {"op": op}
            f.detail = f"cmd {op:02X}: {OPCODES.get(op, 'UNKNOWN OPCODE')}"
            return
        if len(body) == 3:
            f.kind = "command?"
            f.detail = "5-byte frame but opcode copies disagree"
            return
    # back-to-back identical command frames with no idle gap (e.g. the AB hello burst)
    if len(d) > 5 and len(d) % 5 == 0 and d[:2] == b"\x55\xaa" and d == d[:5] * (len(d) // 5) \
            and d[2] == d[3] == d[4]:
        op = d[2]
        f.kind = "command"
        f.fields = {"op": op}
        f.detail = f"cmd {op:02X}: {OPCODES.get(op, 'UNKNOWN OPCODE')} ×{len(d) // 5} back to back"
        return
    if d == b"\x55\xfc":
        f.kind = "sleep"
        f.detail = "display sleep"
        return
    f.kind = "unknown"
    f.detail = f"{len(d)} bytes"


def summarize(frames: list[Frame]) -> str:
    lines = ["", "## Summary", ""]
    by_line = defaultdict(list)
    for f in frames:
        by_line[f.line].append(f)
    for label, fs in by_line.items():
        kinds = Counter(f.kind for f in fs)
        lines.append(f"- **{label}**: {len(fs)} frames: " + ", ".join(f"{k}={v}" for k, v in kinds.most_common()))

    status = [f for f in frames if f.kind == "status"]
    allbox = [f for f in frames if f.kind in ("status", "heartbeat")]
    if len(allbox) > 2:
        iv = [b.t - a.t for a, b in zip(allbox, allbox[1:]) if a.line == b.line]
        lines.append(
            f"- Box frame interval: median {statistics.median(iv) * 1000:.1f} ms, "
            f"min {min(iv) * 1000:.1f}, max {max(iv) * 1000:.1f} (status+heartbeat)"
        )
        tts = Counter(f"{f.fields['tt']:02X}" for f in allbox)
        lines.append("- TT byte values seen: " + ", ".join(f"{k}×{v}" for k, v in sorted(tts.items())))
    if status:
        raws = [f.fields["raw"] for f in status]
        lines.append(f"- Height range: {min(raws)}–{max(raws)} raw ({min(raws) / 44:.1f}–{max(raws) / 44:.1f} cm)")
        # speed over moving stretches
        moving = [f for f in status if f.fields["ss"] == 0x04]
        if len(moving) > 5:
            ups, downs = [], []
            for a, b in zip(moving, moving[1:]):
                dt = b.t - a.t
                if 0 < dt < 0.5:
                    v = (b.fields["raw"] - a.fields["raw"]) / dt
                    if v:  # frames with no height change (start/stop) say nothing about speed
                        (ups if v > 0 else downs).append(v)
            if ups:
                lines.append(f"- Up speed: median {statistics.median(ups):.0f} counts/s = {statistics.median(ups) / 44:.2f} cm/s")
            if downs:
                lines.append(f"- Down speed: median {statistics.median(downs):.0f} counts/s = {statistics.median(downs) / 44:.2f} cm/s")

    cmds = [f for f in frames if f.kind in ("command", "command?", "sleep")]
    if cmds:
        lines.append("- Commands:")
        by_op = defaultdict(list)
        for f in cmds:
            n = len(f.data) // 5 if f.kind == "command" and len(f.data) > 5 else 1
            key = f.data[:5].hex(" ").upper() + (f" (burst of {n})" if n > 1 else "")
            by_op[key].append(f.t)
        for op, ts in by_op.items():
            cadence = ""
            if len(ts) > 2:
                iv = [b - a for a, b in zip(ts, ts[1:]) if b - a < 1.0]
                if iv:
                    cadence = f", repeat median {statistics.median(iv) * 1000:.0f} ms"
            lines.append(f"  - `{op}` ×{len(ts)}, first at {ts[0]:.3f}s{cadence}")
    unknown = [f for f in frames if f.kind in ("unknown", "command?") or "UNKNOWN" in f.detail or "variant" in f.detail]
    ssv = Counter(f"{f.fields['ss']:02X}" for f in frames if f.kind in ("status", "heartbeat"))
    if ssv:
        lines.append("- SS (status) byte values: " + ", ".join(f"{k}×{v}" for k, v in sorted(ssv.items())))
    if unknown:
        lines.append(f"- ⚠️ {len(unknown)} frames don't match the known protocol. Review them in the timeline.")
    return "\n".join(lines)


def vt(t: float) -> str:
    """Seconds -> the video's T+ clock format, mm:ss.s."""
    sign = "-" if t < 0 else ""
    t = abs(t)
    return f"{sign}{int(t // 60):02d}:{t % 60:04.1f}"


CUE_PHASES = {"prep": "NEXT", "wake": "WAKE", "do": "DO", "manual": "DO", "release": "LET GO", "wait": "WAIT",
              "observe": "HANDS OFF", "idle": "HANDS OFF", "end": "END"}


def load_session(path: str) -> tuple[float, dict]:
    with open(path) as fh:
        sess = json.load(fh)
    return sess["video_t0_sample"] / sess["samplerate"], sess


def cue_lags(frames: list[Frame], sess: dict, t0: float) -> str:
    """For each cued action: lag from GO (and LET GO) to the first handset and box response."""
    cues = sess["cues"]
    lines = ["", "## Cue → bus response (video T+ clock)", "",
             f"Video t=0 is capture t={t0:.3f} s ({sess.get('t0_method', '?')}"
             + (f", spread {sess['t0_spread_s']} s" if "t0_spread_s" in sess else "") + ").", ""]
    gos = [s for s in cues["steps"] if s.get("go_s") is not None]
    cmds = [f for f in frames if f.line == "pin2" and f.kind in ("command", "command?", "sleep", "unknown")]
    moving = [f for f in frames if f.kind == "status" and f.fields["ss"] & 0x04]
    for i, s in enumerate(gos):
        go = s["go_s"]
        nxt = gos[i + 1]["go_s"] if i + 1 < len(gos) else sess["video_duration_s"] + 1.0
        lo, hi = t0 + go - 1.0, t0 + nxt - 1.0  # allow pressing up to 1 s early
        c = next((f for f in cmds if lo <= f.t < hi), None)
        m = next((f for f in moving if lo <= f.t < hi), None)
        parts = [f"first handset frame `{c.data.hex(' ').upper()}` ({c.detail}) at {c.t - t0 - go:+.2f} s"
                 if c else "no handset frame",
                 f"box moving at {m.t - t0 - go:+.2f} s" if m else "box not moving"]
        rel = next((p for p in cues["phases"] if p["step"] == s["step"] and p["phase"] == "release"), None)
        if rel:
            e3 = next((f for f in cmds if t0 + rel["t0"] - 3.0 <= f.t < hi and f.data[-1:] == b"\xe3"), None)
            parts.append(f"first E3 {e3.t - t0 - rel['t0']:+.2f} s from the LET GO cue" if e3 else "no E3 seen")
        lines.append(f"- step {s['step']} **{s['label']}** (GO at T+{vt(go)}): " + "; ".join(parts))
    return "\n".join(lines)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("capture")
    ap.add_argument("--pin2", default="D1", help="channel on RJ45 pin 2, handset -> box (default D1)")
    ap.add_argument("--pin4", default="D3", help="channel on RJ45 pin 4, box -> handset (default D3)")
    ap.add_argument("--extra", action="append", default=None, metavar="LABEL=CH",
                    help="also decode another line, e.g. pin1=D0 (default: pin1=D0 pin6=D5 pin7=D6 pin8=D7)")
    ap.add_argument("--no-extra", action="store_true", help="decode only pins 2 and 4")
    ap.add_argument("--baud", type=int, default=BAUD)
    ap.add_argument("--samplerate", type=float, help="override samplerate (Hz)")
    ap.add_argument("-I", "--input-format", help="sigrok input format, e.g. binary:numchannels=8:samplerate=1000000")
    ap.add_argument("--summary-only", action="store_true")
    ap.add_argument("--hide-repeats", action="store_true", help="collapse identical consecutive frames per line")
    ap.add_argument("--csv", help="also write all frames to this CSV")
    ap.add_argument("--session", help="session JSON from tools/capture_session.py: adds video T+ times and cues")
    args = ap.parse_args()

    if not shutil.which("sigrok-cli"):
        sys.exit("sigrok-cli not found (brew install sigrok-cli)")

    samplerate = args.samplerate or get_samplerate(args.capture, args.input_format)
    channels = [("pin2", args.pin2), ("pin4", args.pin4)]
    extras = args.extra if args.extra is not None else ["pin1=D0", "pin6=D5", "pin7=D6", "pin8=D7"]
    if args.no_extra:
        extras = []
    for e in extras:
        label, ch = e.split("=", 1)
        channels.append((label, ch))

    frames: list[Frame] = []
    for label, ch in channels:
        samples = run_uart_decoder(args.capture, ch, args.baud, samplerate, args.input_format)
        frames += group_frames(label, samples, samplerate, args.baud)
    for f in frames:
        classify(f)
    frames.sort(key=lambda f: f.t)

    t0, sess = load_session(args.session) if args.session else (0.0, None)
    vcol = (lambda t: f"{vt(t - t0):>9}  ") if sess else (lambda t: "")
    pad = " " * 11 if sess else ""
    cue_q = [p for p in sess["cues"]["phases"] if p["phase"] in CUE_PHASES] if sess else []

    def flush_cues(upto: float) -> None:
        while cue_q and t0 + cue_q[0]["t0"] <= upto:
            p = cue_q.pop(0)
            print(f"{t0 + p['t0']:10.4f}  {vt(p['t0']):>9}  ──── step {p['step']} {CUE_PHASES[p['phase']]:<9} {p['label']}")

    if not args.summary_only:
        print(f"# {args.capture}  (samplerate {samplerate / 1e6:g} MHz, {args.baud} baud)\n")
        print(f"{'t (s)':>10}  " + (f"{'video T+':>9}  " if sess else "") + f"{'line':<5} {'bytes':<20} decoded")
        last = {}
        repeats = Counter()
        for f in frames:
            flush_cues(f.t)
            key = (f.line, f.data)
            if args.hide_repeats and last.get(f.line) == f.data:
                repeats[f.line] += 1
                continue
            if args.hide_repeats and repeats[f.line]:
                print(f"{'':>10}  {pad}{f.line:<5} {'':<20} … previous frame repeated {repeats[f.line]}×")
                repeats[f.line] = 0
            last[f.line] = f.data
            print(f"{f.t:10.4f}  {vcol(f.t)}{f.line:<5} {f.data.hex(' ').upper():<20} {f.kind}: {f.detail}")
        flush_cues(1e12)
    print(summarize(frames))
    if sess:
        print(cue_lags(frames, sess, t0))

    if args.csv:
        with open(args.csv, "w", newline="") as fh:
            w = csv.writer(fh)
            w.writerow(["t_s", "video_t_s", "line", "hex", "kind", "detail"])
            for f in frames:
                w.writerow([f"{f.t:.6f}", f"{f.t - t0:.3f}" if sess else "", f.line, f.data.hex(" ").upper(),
                            f.kind, f.detail])


if __name__ == "__main__":
    main()
