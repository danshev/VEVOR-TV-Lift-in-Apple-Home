#!/usr/bin/env python3
"""Render the follow-along capture videos.

For each capture in scenarios.py this writes, under captures/follow-along/:
  <id>.mp4        1920x1080 video: cards, a shared T+ clock, count-ins, timers,
                  voice prompts and cue tones
  <id>.cues.json  the exact start/end of every phase, in video seconds

Pipeline (stdlib Python + tools already on the Mac):
  cards   SVG per phase -> PNG with headless Chrome (cached by content hash)
  overlay clock / count-in / timers / progress bars as an ASS subtitle file
  audio   voice (ElevenLabs, cached; or macOS `say`) + generated tones, mixed here
  encode  ffmpeg: concat of card stills + subtitles + audio -> H.264/AAC

Usage:
  ELEVENLABS_KEY_FILE=/path/to/key python3 tools/follow_along/render.py            # stage 1
  python3 tools/follow_along/render.py 05_hold_up --voice say                     # quick test
  python3 tools/follow_along/render.py --stage 2 --travel-up-s 41 --travel-down-s 38
  python3 tools/follow_along/render.py --list
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import wave
from array import array
from concurrent.futures import ThreadPoolExecutor
from dataclasses import asdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from scenarios import KEY_NAMES, Capture, Params, Step, captures  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
OUT = ROOT / "captures" / "follow-along"
CARDS = OUT / "cards"
VOICE_CACHE = OUT / "voice-cache"
PHOTO = ROOT / "notes" / "img" / "handset.jpg"
LAYOUT = json.loads((HERE / "handset_buttons.json").read_text())
CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"

W, H = 1920, 1080
SR = 24000  # audio sample rate
LEAD_S, END_S = 3.0, 5.0
COUNT_S = 3.0
TAP_S = 1.4
RELEASE_S = 1.2
# The handset sends its sleep frame 11.5-12.2 s after the last key (captures 04/05,
# 2026-12-01); its next press only wakes it. Wake taps come at least this long after
# the previous key, so the handset is reliably asleep and the tap never moves the lift.
WAKE_GAP_S = 14.0
WAKE_SAY = "Tap to wake."

# ElevenLabs voice: "Matilda" (clear, professional, American), multilingual v2.
EL_VOICE = "XrExE9yKIg1WjnnlVkGX"
EL_MODEL = "eleven_multilingual_v2"
EL_SETTINGS = {"stability": 0.6, "similarity_boost": 0.75}

FONT = "-apple-system, BlinkMacSystemFont, 'Helvetica Neue', Helvetica, Arial, sans-serif"
BG, PANEL, FG, MUTED = "#0f1113", "#1a1d21", "#f2f2f2", "#9aa3ad"
PHASE = {  # phase -> (pill text, colour)
    "lead": ("RECORDING", "#60a5fa"),
    "prep": ("GET READY", "#f5a524"),
    "count": ("GET READY", "#f5a524"),
    "wake": ("WAKE", "#38bdf8"),
    "do": ("DO IT NOW", "#22c55e"),
    "manual": ("DO IT NOW", "#f97316"),
    "release": ("LET GO", "#ef4444"),
    "wait": ("HANDS OFF", "#a78bfa"),
    "observe": ("HANDS OFF", "#94a3b8"),
    "idle": ("HANDS OFF", "#60a5fa"),
    "end": ("DONE", "#60a5fa"),
}


# ============================================================== timeline

def build_timeline(cap: Capture, voice_len) -> dict:
    """Expand steps into phases. voice_len(text) -> seconds (synthesizes if needed)."""
    phases, tones, voices = [], [], []
    t = 0.0
    n = len(cap.steps)

    def add(kind, dur, step_i, step, **kw):
        nonlocal t
        ph = {"t0": round(t, 3), "t1": round(t + dur, 3), "phase": kind, "step": step_i,
              "label": step.label if step else kw.get("label", kind),
              "key": step.key if step else None}
        ph.update(kw)
        phases.append(ph)
        t += dur
        return ph

    add("lead", LEAD_S, 0, None, label="lead-in")
    last_key = None  # time of the last expected key press/release (the pre-roll leaves it asleep)
    for i, s in enumerate(cap.steps, 1):
        if s.kind == "idle":
            vl = voice_len(s.say) if s.say else 0
            if vl > s.secs - 1:
                sys.exit(f"{cap.id} step {i}: idle voice ({vl:.1f} s) doesn't fit in {s.secs} s")
            if s.say:
                voices.append((t + 0.2, s.say))
            add("idle", s.secs, i, s)
            continue
        # prep: long enough for the voice, plus a breath before the count-in
        vl = voice_len(s.say) if s.say else 0
        prep = max(s.prep, vl + 0.9 if vl else 0)
        waking = s.wake and s.key and s.kind in ("hold", "tap", "hold_until", "press_wait")
        if waking and last_key is not None and t + prep < last_key + WAKE_GAP_S:
            prep = last_key + WAKE_GAP_S - t  # wait until the handset is surely asleep
        if prep > 0:
            if s.say:
                voices.append((t + 0.3, s.say))
            add("prep", prep, i, s)
        if waking:
            wl = voice_len(WAKE_SAY)
            tones.append((t, "go_short"))
            voices.append((t + 0.35, WAKE_SAY))
            last_key = t + 1.0
            add("wake", max(2.0, 0.35 + wl + 0.4), i, s)
        if s.count_in:
            for k in range(3):
                tones.append((t + k, "beep"))
            add("count", COUNT_S, i, s)
        go = t
        if s.kind == "hold":
            tones.append((t, "go_long"))
            add("do", s.secs, i, s, go=go)
            last_key = t + 1.0  # release, allowing for reaction time
            if s.release:
                tones.append((t, "release"))
                add("release", RELEASE_S, i, s)
        elif s.kind == "hold_until":
            tones.append((t, "go_long"))
            add("do", s.secs, i, s, go=go, open_ended=True)
            last_key = t  # released by the end of the window at the latest
            tones.append((t, "release"))
            add("release", RELEASE_S, i, s, backstop=True)
        elif s.kind in ("tap", "press_wait"):
            tones.append((t, "go_short"))
            last_key = t + 1.0
            add("do", s.do_s or TAP_S, i, s, go=go)
            if s.kind == "press_wait" and s.secs > 0:
                add("wait", s.secs, i, s)
        elif s.kind == "manual":
            tones.append((t, "go_long"))
            add("manual", s.secs, i, s, go=go)
        if s.observe > 0:
            add("observe", s.observe, i, s)
    voices.append((t + 0.8, "Done. Hands off. Recording stops in a few seconds."))
    tones.append((t, "done"))
    add("end", END_S, n + 1, None, label="end")
    return {"phases": phases, "tones": tones, "voices": voices, "duration": round(t, 3)}


# ============================================================== cards (SVG)

def esc(s: str) -> str:
    return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def wrap(text: str, width: int) -> list[str]:
    lines, cur = [], ""
    for w in text.split():
        if len(cur) + len(w) + 1 > width and cur:
            lines.append(cur)
            cur = w
        else:
            cur = f"{cur} {w}".strip()
    if cur:
        lines.append(cur)
    return lines


def handset_svg(x0, y0, active, colour, dim_all=False) -> str:
    L = LAYOUT
    bw, bh = L["body"]["w"], L["body"]["h"]
    s = [f'<rect x="{x0}" y="{y0}" width="{bw}" height="{bh}" rx="{L["body"]["rx"]}" fill="#232323" stroke="#3d3d3d" stroke-width="3"/>',
         f'<rect x="{x0 + 8}" y="{y0 + 8}" width="{bw - 16}" height="{bh * 0.45}" rx="{L["body"]["rx"] - 8}" fill="#2a2a2a" opacity="0.5"/>']
    d = L["display"]
    s.append(f'<rect x="{x0 + d["x"]}" y="{y0 + d["y"]}" width="{d["w"]}" height="{d["h"]}" rx="12" fill="#060606" stroke="#333"/>')
    s.append(f'<text x="{x0 + d["x"] + d["w"] / 2}" y="{y0 + d["y"] + d["h"] / 2 + 30}" font-size="84" font-family="Menlo, monospace" '
             f'font-weight="700" fill="#172433" text-anchor="middle">88</text>')
    s.append(f'<text x="{x0 + d["x"] + d["w"] / 2}" y="{y0 + bh - 22}" font-size="22" fill="#666" text-anchor="middle">display</text>')
    ks, gap = L["key_size"], L["key_gap"]
    ky = y0 + (bh - ks) / 2
    for i, k in enumerate(L["keys"]):
        kx = x0 + L["keys_x"] + i * (ks + gap)
        cx, cy = kx + ks / 2, ky + ks / 2
        is_active = k["id"] in (active if isinstance(active, (list, tuple)) else [active]) and not dim_all
        op = 1.0 if is_active or (not active and not dim_all) else 0.32
        g = [f'<g opacity="{op}">']
        if is_active:
            s.append(f'<rect x="{kx - 18}" y="{ky - 18}" width="{ks + 36}" height="{ks + 36}" rx="30" fill="none" '
                     f'stroke="{colour}" stroke-width="12" filter="url(#glow)"/>')
        g.append(f'<rect x="{kx}" y="{ky}" width="{ks}" height="{ks}" rx="18" fill="{"#161616" if not is_active else "#0b0b0b"}" stroke="#5a5a5a" stroke-width="2"/>')
        if k["legend"] == "chevron-up":
            g.append(f'<polyline points="{cx - 28},{cy + 14} {cx},{cy - 14} {cx + 28},{cy + 14}" fill="none" stroke="#fff" stroke-width="10" stroke-linecap="round" stroke-linejoin="round"/>')
        elif k["legend"] == "chevron-down":
            g.append(f'<polyline points="{cx - 28},{cy - 14} {cx},{cy + 14} {cx + 28},{cy - 14}" fill="none" stroke="#fff" stroke-width="10" stroke-linecap="round" stroke-linejoin="round"/>')
        else:
            g.append(f'<text x="{cx}" y="{cy + 24}" font-size="70" font-weight="800" fill="#fff" text-anchor="middle">{k["legend"]}</text>')
        g.append("</g>")
        s += g
    return "\n".join(s)


def plug_svg(x0, y0, colour, unplug: bool) -> str:
    """Breakout B with the handset's RJ45 plug coming out of (or going into) it."""
    s = []
    # the handset (small, far left) and its cable
    hx, hy = x0 + 20, y0 + 90
    s.append(f'<rect x="{hx}" y="{hy}" width="240" height="70" rx="22" fill="#232323" stroke="#3d3d3d" stroke-width="3"/>')
    s.append(f'<text x="{hx + 120}" y="{hy + 46}" font-size="28" fill="#aaa" text-anchor="middle">handset</text>')
    bx, by = x0 + 640, y0 + 150          # breakout B board (top-left)
    jx = bx + 170                         # jack x
    py = by - 150 if unplug else by - 95  # plug y: pulled out / about to go in
    s.append(f'<path d="M{hx + 240} {hy + 35} C {hx + 420} {hy + 35}, {jx + 40} {py - 30}, {jx + 40} {py}" '
             f'stroke="#d8d8d8" stroke-width="12" fill="none"/>')
    s.append(f'<rect x="{bx}" y="{by}" width="420" height="120" rx="10" fill="#3fae5a" stroke="#2a7f3f" stroke-width="3"/>')
    s.append(f'<text x="{bx + 210}" y="{by + 78}" font-size="38" font-weight="700" fill="#fff" text-anchor="middle">breakout B</text>')
    s.append(f'<rect x="{jx}" y="{by - 50}" width="80" height="50" rx="6" fill="#f4f4f4" stroke="#bbb"/>')
    s.append(f'<rect x="{jx + 8}" y="{py}" width="64" height="64" rx="6" fill="#dfe8f0" stroke="{colour}" stroke-width="6"/>')
    ax = bx + 520
    if unplug:
        s.append(f'<path d="M{ax} {by + 40} L {ax} {by - 130}" stroke="{colour}" stroke-width="16" marker-end="url(#arrow)"/>')
        s.append(f'<text x="{ax + 40}" y="{by - 30}" font-size="40" font-weight="800" fill="{colour}">PULL OUT</text>')
    else:
        s.append(f'<path d="M{ax} {by - 140} L {ax} {by + 30}" stroke="{colour}" stroke-width="16" marker-end="url(#arrow)"/>')
        s.append(f'<text x="{ax + 40}" y="{by - 30}" font-size="40" font-weight="800" fill="{colour}">PLUG IN</text>')
    return "\n".join(s)


def gauge_svg(pos, target, colour, measured) -> str:
    x, y0, y1 = 1640, 200, 600
    s = [f'<text x="1680" y="160" font-size="28" font-weight="700" fill="{MUTED}" text-anchor="middle">LIFT{"" if measured else " (≈)"}</text>',
         f'<rect x="{x}" y="{y0}" width="80" height="{y1 - y0}" rx="40" fill="{PANEL}" stroke="#2c3138" stroke-width="2"/>',
         f'<text x="{x - 18}" y="{y0 + 10}" font-size="24" fill="{MUTED}" text-anchor="end">top</text>',
         f'<text x="{x - 18}" y="{y1}" font-size="24" fill="{MUTED}" text-anchor="end">bottom</text>']
    yy = lambda f: y1 - 30 - f * (y1 - y0 - 60)  # noqa: E731
    if target is not None:
        ty = yy(target)
        s.append(f'<line x1="{x - 10}" y1="{ty}" x2="{x + 90}" y2="{ty}" stroke="{colour}" stroke-width="4" stroke-dasharray="10 8"/>')
        s.append(f'<text x="{x + 100}" y="{ty + 9}" font-size="24" fill="{colour}">preset</text>')
    if pos is not None:
        a, b = pos
        if abs(b - a) > 0.02:
            s.append(f'<line x1="{x + 40}" y1="{yy(a)}" x2="{x + 40}" y2="{yy(b) + (14 if b > a else -14)}" stroke="{colour}" stroke-width="10" marker-end="url(#arrow)"/>')
            s.append(f'<rect x="{x + 6}" y="{yy(a) - 16}" width="68" height="32" rx="6" fill="none" stroke="{MUTED}" stroke-width="3" stroke-dasharray="6 5"/>')
        s.append(f'<rect x="{x + 6}" y="{yy(b) - 16}" width="68" height="32" rx="6" fill="{colour}"/>')
        s.append(f'<text x="{x + 40}" y="{yy(b) + 8}" font-size="20" font-weight="700" fill="#111" text-anchor="middle">TV</text>')
    return "\n".join(s)


def photo_svg() -> str:
    """The user's handset photo, cropped to the handset, as a small inset (bottom right)."""
    c = LAYOUT["photo_crop"]
    crop = OUT / "work" / "handset-crop.jpg"
    if not crop.exists() or crop.stat().st_mtime < PHOTO.stat().st_mtime:
        crop.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(PHOTO), "-vf",
                        f"crop={c['w']}:{c['h']}:{c['x']}:{c['y']}", "-q:v", "3", str(crop)], check=True)
    b64 = base64.b64encode(crop.read_bytes()).decode()
    return (f'<clipPath id="pc"><rect x="1500" y="680" width="360" height="270" rx="16"/></clipPath>'
            f'<image x="1500" y="680" width="360" height="270" preserveAspectRatio="xMidYMid slice" '
            f'clip-path="url(#pc)" href="data:image/jpeg;base64,{b64}"/>'
            f'<rect x="1500" y="680" width="360" height="270" rx="16" fill="none" stroke="#2c3138" stroke-width="2"/>'
            f'<text x="1680" y="985" font-size="24" fill="{MUTED}" text-anchor="middle">your handset</text>')


_PHOTO_CACHE: list[str] = []


def card_svg(c: dict) -> str:
    pill, colour = PHASE[c["phase"]]
    if c.get("pill"):
        pill = c["pill"]
    b = [f'<rect width="{W}" height="{H}" fill="{BG}"/>',
         f'<defs><filter id="glow" x="-30%" y="-30%" width="160%" height="160%"><feGaussianBlur stdDeviation="6" result="b"/>'
         f'<feMerge><feMergeNode in="b"/><feMergeNode in="SourceGraphic"/></feMerge></filter>'
         f'<marker id="arrow" viewBox="0 0 10 10" refX="5" refY="5" markerWidth="3" markerHeight="3" orient="auto-start-reverse">'
         f'<path d="M0 0 L10 5 L0 10 z" fill="{colour}"/></marker></defs>',
         f'<rect width="{W}" height="110" fill="{PANEL}"/>',
         f'<rect x="0" y="106" width="{W}" height="6" fill="{colour}"/>']
    pw = 30 + 22 * len(pill)
    b.append(f'<rect x="40" y="27" width="{pw}" height="56" rx="28" fill="{colour}"/>')
    b.append(f'<text x="{40 + pw / 2}" y="66" font-size="30" font-weight="800" fill="#111" text-anchor="middle" letter-spacing="1">{esc(pill)}</text>')
    b.append(f'<text x="{60 + pw}" y="66" font-size="30" fill="{FG}">{esc(c["cap_title"])}</text>')
    if c.get("step_n"):
        b.append(f'<text x="1380" y="66" font-size="28" fill="{MUTED}" text-anchor="end">step {c["step_i"]} / {c["step_n"]}</text>')
    # title
    if c.get("kicker"):
        b.append(f'<text x="60" y="165" font-size="30" font-weight="700" fill="{MUTED}" letter-spacing="2">{esc(c["kicker"])}</text>')
    title = c["title"]
    size = min(100, int(1380 / (0.64 * max(1, len(title)))))
    b.append(f'<text x="60" y="{165 + 15 + size * 0.85:.0f}" font-size="{size}" font-weight="800" fill="{colour}">{esc(title)}</text>')
    if c.get("detail"):
        b.append(f'<text x="60" y="320" font-size="40" fill="#dcdcdc">{esc(c["detail"])}</text>')
    # art
    art = c.get("art", "handset")
    if art in ("unplug", "plug"):
        b.append(plug_svg(60, 380, colour, art == "unplug"))
    else:
        b.append(handset_svg(60, 380, c.get("key"), colour, dim_all=art == "hands_off" or c["phase"] in ("observe", "wait", "idle", "lead", "end", "release")))
    # expect
    if c.get("expect"):
        b.append(f'<text x="60" y="880" font-size="26" font-weight="700" fill="{MUTED}" letter-spacing="2">EXPECT</text>')
        for j, line in enumerate(wrap(c["expect"], 78)[:2]):
            b.append(f'<text x="60" y="{922 + j * 42}" font-size="34" fill="{FG}">{esc(line)}</text>')
    # next strip
    if c.get("next"):
        b.append(f'<rect x="40" y="1000" width="1400" height="64" rx="14" fill="{PANEL}"/>')
        b.append(f'<text x="64" y="1043" font-size="30" fill="{MUTED}"><tspan font-weight="800">NEXT ›</tspan>  {esc(c["next"])}</text>')
    # right column
    b.append(gauge_svg(c.get("pos"), c.get("target"), colour, c.get("measured", False)))
    if not _PHOTO_CACHE:
        _PHOTO_CACHE.append(photo_svg())
    b.append(_PHOTO_CACHE[0])
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" '
            f'font-family="{FONT}">\n' + "\n".join(b) + "\n</svg>")


def card_for(cap: Capture, ph: dict, params: Params) -> dict:
    steps = cap.steps
    s: Step | None = steps[ph["step"] - 1] if 1 <= ph["step"] <= len(steps) else None
    nxt = steps[ph["step"]] if ph["step"] < len(steps) and ph["phase"] in ("observe", "release", "wait", "idle", "do", "manual") else None
    if ph["phase"] == "lead":
        nxt = steps[0] if steps else None
    c = {"phase": ph["phase"], "cap_title": f'{cap.id.split("_")[0]} · {cap.title}', "step_i": ph["step"],
         "step_n": len(steps) if s else 0, "measured": params.measured,
         "next": (nxt.title + (f" — {nxt.detail}" if nxt.detail else "")) if nxt else ""}
    k = ph["phase"]
    if k == "lead":
        c.update(title="RECORDING — CLOCK SYNCED", detail="hands off; the first step starts in a moment",
                 expect="The T+ clock (top right) is the shared timeline. Don't pause the video.")
    elif k == "end":
        c.update(title="DONE — HANDS OFF", detail="recording stops by itself in a few seconds",
                 expect="Leave everything as it is until the terminal says the capture is saved.")
    elif s is not None:
        c.update(title=s.title, detail=s.detail, expect=s.expect, key=[s.key, s.key2] if s.key2 else s.key, art=s.art,
                 pos=list(s.pos) if s.pos else None, target=s.target)
        if k in ("prep", "count"):
            c["kicker"] = "NEXT"
            c["next"] = ""
            if k == "prep" and s.wake and s.kind in ("hold", "tap", "hold_until", "press_wait"):
                c["next"] = f"first: one tap on {KEY_NAMES[s.wake_key or s.key]} to wake the display"
        elif k == "wake":
            c.update(title=f"TAP {KEY_NAMES[s.wake_key or s.key]} ONCE TO WAKE", kicker="FIRST", key=s.wake_key or s.key,
                     detail="the display lights; the lift should not move",
                     expect="Bus: F0 (wake) only.", next=s.title + (f" — {s.detail}" if s.detail else ""))
        elif k == "release":
            c.update(title="LET GO NOW" if not ph.get("backstop") else "LET GO NOW (IF YOU HAVEN'T)",
                     detail="hands off the handset", key=None)
        elif k == "observe":
            c.update(title="HANDS OFF", detail="watch the lift and the display", kicker=f"after: {s.label}")
        elif k == "wait":
            c.update(title=f"PRESET {s.key} RUNNING — HANDS OFF", detail="wait for the lift to stop", key=None)
        elif k == "manual":
            c["pill"] = "DO IT NOW"
    return c


def render_cards(cards: list[dict]) -> list[Path]:
    CARDS.mkdir(parents=True, exist_ok=True)
    paths, todo = [], []
    for c in cards:
        svg = card_svg(c)
        h = hashlib.sha1(svg.encode()).hexdigest()[:16]
        p = CARDS / f"{h}.png"
        paths.append(p)
        if not p.exists() and (h, svg) not in todo:
            todo.append((h, svg))

    def one(item):
        h, svg = item
        with tempfile.TemporaryDirectory() as td:
            html = Path(td) / "c.html"
            html.write_text(f'<!doctype html><meta charset="utf-8"><style>html,body{{margin:0;background:{BG}}}'
                            f'svg{{display:block}}</style>{svg}')
            out = Path(td) / "c.png"
            subprocess.run([CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars", "--no-first-run",
                            "--force-device-scale-factor=1", f"--window-size={W},{H}", f"--user-data-dir={td}/ud",
                            f"--screenshot={out}", html.as_uri()], capture_output=True, timeout=60)
            if not out.exists():
                sys.exit(f"Chrome failed to render card {h}")
            shutil.move(str(out), CARDS / f"{h}.png")

    if todo:
        print(f"  rendering {len(todo)} new card(s)…")
        with ThreadPoolExecutor(4) as ex:
            list(ex.map(one, todo))
    return paths


# ============================================================== overlay (ASS)

def ass_time(t: float) -> str:
    cs = int(round(t * 100))
    return f"{cs // 360000}:{cs // 6000 % 60:02d}:{cs // 100 % 60:02d}.{cs % 100:02d}"


def ass_col(hexrgb: str) -> str:
    r, g, b = hexrgb[1:3], hexrgb[3:5], hexrgb[5:7]
    return f"&H00{b}{g}{r}&".upper()


def build_ass(tl: dict) -> str:
    head = f"""[Script Info]
ScriptType: v4.00+
PlayResX: {W}
PlayResY: {H}
WrapStyle: 2
ScaledBorderAndShadow: yes

[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Clock,Menlo,62,&H00FFFFFF,&H00FFFFFF,&H00000000,&H00000000,-1,0,0,0,100,100,0,0,1,0,0,9,0,0,0,1
Style: Timer,Menlo,76,&H00FFFFFF,&H00FFFFFF,&H00000000,&H00000000,-1,0,0,0,100,100,0,0,1,0,0,5,0,0,0,1
Style: Count,Helvetica Neue,190,&H00FFFFFF,&H00FFFFFF,&H00000000,&H00000000,-1,0,0,0,100,100,0,0,1,0,0,5,0,0,0,1
Style: Bar,Menlo,20,&H00FFFFFF,&H00FFFFFF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,7,0,0,0,1

[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
"""
    ev = []

    def e(t0, t1, style, text, layer=0):
        if t1 - t0 > 0.004:
            ev.append(f"Dialogue: {layer},{ass_time(t0)},{ass_time(t1)},{style},,0,0,0,,{text}")

    dur = tl["duration"]
    # shared clock, 0.1 s resolution
    steps = int(math.ceil(dur * 10))
    for i in range(steps):
        t = i / 10
        e(t, min(dur, (i + 1) / 10), "Clock", r"{\pos(1880,24)}" + f"T+ {i // 600:02d}:{i // 10 % 60:02d}.{i % 10}")

    bx, by, bw, bh = 60, 820, 1380, 22

    def bar(t0, t1, colour, frac_fn):
        e(t0, t1, "Bar", r"{\pos(%d,%d)\p1\1c%s}m 0 0 l %d 0 %d %d 0 %d{\p0}" % (bx, by, ass_col("#2a2f36"), bw, bw, bh, bh))
        n = max(1, int(round((t1 - t0) * 10)))
        for i in range(n):
            a = t0 + (t1 - t0) * i / n
            z = t0 + (t1 - t0) * (i + 1) / n
            w = max(1, int(bw * frac_fn(i / n)))
            e(a, z, "Bar", r"{\pos(%d,%d)\p1\1c%s}m 0 0 l %d 0 %d %d 0 %d{\p0}" % (bx, by, ass_col(colour), w, w, bh, bh), 1)

    phases = tl["phases"]
    # time of next GO for prep countdowns
    for idx, ph in enumerate(phases):
        k, t0, t1 = ph["phase"], ph["t0"], ph["t1"]
        colour = PHASE[k][1]
        tc = r"{\pos(740,730)\1c%s}" % ass_col(colour)
        if k == "prep":
            go = next((p["go"] for p in phases[idx:] if "go" in p), t1)
            # integer countdown to GO, changing on whole seconds before GO
            s = t0
            while s < t1 - 1e-6:
                left = math.ceil(go - s - 1e-6)
                nxt = min(t1, go - (left - 1))
                e(s, nxt, "Timer", tc + f"GO in {left}")
                s = nxt
        elif k == "wake":
            e(t0, t1, "Count", r"{\pos(740,720)\1c%s}" % ass_col(colour) + "TAP")
        elif k == "count":
            for j in range(3):
                e(t0 + j, min(t1, t0 + j + 1), "Count", r"{\pos(740,720)\1c%s}" % ass_col(colour) + str(3 - j))
        elif k in ("do", "manual"):
            length = t1 - t0
            if ph.get("open_ended"):
                for i in range(int(round(length * 10))):
                    e(t0 + i / 10, t0 + (i + 1) / 10, "Timer", tc + f"{i / 10:5.1f} s   (max {length:g} s)")
                bar(t0, t1, colour, lambda f: f)
            elif k == "do" and ph.get("label", "").startswith("save preset"):
                e(t0, t1, "Count", r"{\pos(740,720)\1c%s}" % ass_col(colour) + "NOW")
            elif length <= TAP_S + 0.01 and k == "do":
                e(t0, t1, "Count", r"{\pos(740,720)\1c%s}" % ass_col(colour) + "NOW")
            else:
                for i in range(int(round(length * 10))):
                    e(t0 + i / 10, t0 + (i + 1) / 10, "Timer", tc + f"{(i + 1) / 10:.1f} / {length:g} s")
                bar(t0, t1, colour, lambda f: f)
        elif k in ("observe", "wait", "idle"):
            length = t1 - t0
            s = t0
            while s < t1 - 1e-6:
                left = math.ceil(t1 - s - 1e-6)
                nxt = min(t1, t1 - (left - 1))
                txt = f"{left // 60}:{left % 60:02d} left" if k != "observe" else f"next in {left}"
                e(s, nxt, "Timer", tc + txt)
                s = nxt
            bar(t0, t1, colour, lambda f: 1 - f)
    return head + "\n".join(ev) + "\n"


# ============================================================== audio

def tone(freq, dur, vol=0.5, freq2=None):
    n = int(dur * SR)
    out = []
    fade = int(0.008 * SR)
    for i in range(n):
        f = freq if freq2 is None else freq + (freq2 - freq) * i / n
        env = min(1.0, i / fade, (n - i) / fade)
        out.append(vol * env * math.sin(2 * math.pi * f * i / SR))
    return out


TONES = {
    "beep": tone(880, 0.12, 0.45),
    "go_long": tone(1320, 0.45, 0.55),
    "go_short": tone(1320, 0.22, 0.55),
    "release": tone(523, 0.16, 0.6) + [0.0] * int(0.08 * SR) + tone(523, 0.16, 0.6),
    "done": tone(660, 0.18, 0.4) + tone(440, 0.3, 0.4),
}


def decode_pcm(path: Path) -> list[float]:
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", str(path), "-ac", "1", "-ar", str(SR), "-f", "s16le", "-"],
                         capture_output=True, check=True).stdout
    a = array("h")
    a.frombytes(raw)
    return [v / 32768 for v in a]


class Voice:
    def __init__(self, engine: str, key_file: str | None):
        self.engine = engine
        self.key = None
        if engine == "eleven":
            kf = key_file or os.environ.get("ELEVENLABS_KEY_FILE")
            if not kf or not Path(kf).exists():
                sys.exit("ElevenLabs voice needs --voice-key-file or ELEVENLABS_KEY_FILE (or use --voice say).")
            self.key = Path(kf).read_text().strip()
        VOICE_CACHE.mkdir(parents=True, exist_ok=True)
        self.pcm: dict[str, list[float]] = {}

    def _path(self, text: str) -> Path:
        ident = json.dumps([self.engine, EL_VOICE, EL_MODEL, EL_SETTINGS, text] if self.engine == "eleven"
                           else [self.engine, "Samantha", text])
        h = hashlib.sha1(ident.encode()).hexdigest()[:16]
        return VOICE_CACHE / (f"{h}.mp3" if self.engine == "eleven" else f"{h}.aiff")

    def get(self, text: str) -> list[float]:
        if text in self.pcm:
            return self.pcm[text]
        p = self._path(text)
        if not p.exists():
            if self.engine == "eleven":
                req = urllib.request.Request(
                    f"https://api.elevenlabs.io/v1/text-to-speech/{EL_VOICE}?output_format=mp3_44100_128",
                    data=json.dumps({"text": text, "model_id": EL_MODEL, "voice_settings": EL_SETTINGS}).encode(),
                    headers={"xi-api-key": self.key, "Content-Type": "application/json", "Accept": "audio/mpeg"})
                try:
                    data = urllib.request.urlopen(req, timeout=60).read()
                except urllib.error.HTTPError as ex:
                    sys.exit(f"ElevenLabs error {ex.code}: {ex.read()[:300]!r}")
                p.write_bytes(data)
                print(f"  voice: synthesized “{text[:60]}”")
            else:
                subprocess.run(["say", "-v", "Samantha", "-o", str(p), text], check=True)
        pcm = decode_pcm(p)
        # trim leading/trailing near-silence so timing is tight
        thr = 0.01
        a = next((i for i, v in enumerate(pcm) if abs(v) > thr), 0)
        z = len(pcm) - next((i for i, v in enumerate(reversed(pcm)) if abs(v) > thr), 0)
        self.pcm[text] = pcm[max(0, a - int(0.03 * SR)):min(len(pcm), z + int(0.05 * SR))]
        return self.pcm[text]

    def length(self, text: str) -> float:
        return len(self.get(text)) / SR


def mix_audio(tl: dict, voice: Voice, path: Path):
    n = int(math.ceil(tl["duration"] * SR)) + SR
    buf = array("d", bytes(8 * n))
    spans = []

    def put(t, samples, tag):
        i0 = int(round(t * SR))
        for j, v in enumerate(samples):
            if i0 + j < n:
                buf[i0 + j] += v
        spans.append((t, t + len(samples) / SR, tag))

    for t, name in tl["tones"]:
        put(t, TONES[name], "tone")
    for t, text in tl["voices"]:
        put(t, voice.get(text), "voice")
    # a voice must never overlap a tone (tones carry the timing)
    sp = sorted(spans)
    for (a0, a1, at), (b0, b1, bt) in zip(sp, sp[1:]):
        if b0 < a1 - 1e-3 and {at, bt} == {"tone", "voice"}:
            sys.exit(f"voice/tone overlap at {b0:.2f} s — lengthen the prep or shorten the phrase")
    pcm = array("h", (max(-32767, min(32767, int(v * 32767))) for v in buf))
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(pcm.tobytes())


# ============================================================== main

def render(cap: Capture, params: Params, voice: Voice) -> dict:
    print(f"{cap.id}: {cap.title}")
    tl = build_timeline(cap, voice.length)
    cards = [card_for(cap, ph, params) for ph in tl["phases"]]
    paths = render_cards(cards)
    work = OUT / "work" / cap.id
    work.mkdir(parents=True, exist_ok=True)
    with open(work / "concat.txt", "w") as fh:
        for ph, p in zip(tl["phases"], paths):
            fh.write(f"file '{p}'\nduration {ph['t1'] - ph['t0']:.3f}\n")
        fh.write(f"file '{paths[-1]}'\n")
    (work / "overlay.ass").write_text(build_ass(tl))
    mix_audio(tl, voice, work / "audio.wav")
    mp4 = OUT / f"{cap.id}.mp4"
    cmd = ["ffmpeg", "-v", "error", "-y", "-f", "concat", "-safe", "0", "-i", "concat.txt", "-i", "audio.wav",
           "-vf", "fps=30,subtitles=overlay.ass", "-t", f"{tl['duration']:.3f}",
           "-c:v", "libx264", "-preset", "medium", "-tune", "stillimage", "-pix_fmt", "yuv420p", "-crf", "20",
           "-c:a", "aac", "-b:a", "128k", "-movflags", "+faststart", str(mp4)]
    subprocess.run(cmd, cwd=work, check=True)
    cues = {
        "id": cap.id, "title": cap.title, "stage": cap.stage, "duration_s": tl["duration"],
        "params": asdict(params), "preroll": cap.preroll,
        "phases": [{k: v for k, v in ph.items()} for ph in tl["phases"]],
        "steps": [{"step": i, "label": s.label, "kind": s.kind, "key": s.key,
                   "go_s": next((ph["go"] for ph in tl["phases"] if ph["step"] == i and "go" in ph), None)}
                  for i, s in enumerate(cap.steps, 1)],
        "voices": [{"t": round(t, 3), "text": x} for t, x in tl["voices"]],
        "tones": [{"t": round(t, 3), "tone": x} for t, x in tl["tones"]],
    }
    (OUT / f"{cap.id}.cues.json").write_text(json.dumps(cues, indent=1, ensure_ascii=False))
    print(f"  → {mp4.relative_to(ROOT)}  ({tl['duration']:.1f} s)")
    return cues


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("ids", nargs="*", help="capture ids or prefixes (e.g. 05); default: all of --stage")
    ap.add_argument("--stage", default="1", choices=["1", "2", "all"])
    ap.add_argument("--travel-up-s", type=float, help="measured full-stroke time up (stage 2)")
    ap.add_argument("--travel-down-s", type=float, help="measured full-stroke time down (stage 2)")
    ap.add_argument("--voice", default="eleven", choices=["eleven", "say"])
    ap.add_argument("--voice-key-file", help="ElevenLabs API key file (or env ELEVENLABS_KEY_FILE)")
    ap.add_argument("--list", action="store_true", help="list captures and exit")
    a = ap.parse_args()

    params = Params()
    if a.travel_up_s or a.travel_down_s:
        params = Params(up_s=a.travel_up_s or a.travel_down_s, down_s=a.travel_down_s or a.travel_up_s, measured=True)
    caps = captures(params)
    if a.list:
        for c in caps:
            print(f"stage {c.stage}  {c.id:<26} {c.title}  ({len(c.steps)} steps)")
        return
    if a.ids:
        caps = [c for c in caps if any(c.id == i or c.id.startswith(i) for i in a.ids)]
    elif a.stage != "all":
        caps = [c for c in caps if c.stage == int(a.stage)]
    if not caps:
        sys.exit("no matching captures (see --list)")
    voice = Voice(a.voice, a.voice_key_file)
    for c in caps:
        render(c, params, voice)


if __name__ == "__main__":
    main()
