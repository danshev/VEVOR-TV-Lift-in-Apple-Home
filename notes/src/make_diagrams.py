#!/usr/bin/env python3
"""Generate the capture-plan diagrams (notes/img/*.svg).

Convention, from the photo of the actual hardware:
- Breakout drawn with the RJ45 jack on top and the screws facing the viewer.
- Terminal 1 is far left (black wire), terminal 8 far right (orange wire).
Run:  python3 notes/src/make_diagrams.py
"""
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / "img"
FONT = "-apple-system, BlinkMacSystemFont, 'Segoe UI', Helvetica, Arial, sans-serif"

NAMES = ["black", "white", "gray", "purple", "blue", "green", "yellow", "orange"]
COLORS = ["#151515", "#f7f7f7", "#9e9e9e", "#9b3f8f", "#1f5fd6", "#16a06a", "#ecc813", "#f28a2e"]
# Roles assume terminal N == RJ45 pin N (confirmed by the 5 V test in step 0).
# Measured 2026-11-26: 1/6/8 pulled up to 5 V, 7 reads 0 V, data lines idle at ~5 V.
ROLES = [("Up line", "#6a1b9a"), ("data", "#1565c0"), ("GND", "#000"), ("data", "#2e7d32"),
         ("+5 V", "#c62828"), ("pull-up", "#666"), ("0 V", "#666"), ("Down line", "#6a1b9a")]
ROLES2 = ["", "handset→box", "", "box→handset", "power", "", "", ""]
PITCH = 50


def cx(i):  # terminal i (1..8) centre x, relative to breakout origin
    return 25 + PITCH * (i - 1)


def wire(d, i, w=4, extra=""):
    """A wire path in terminal i's colour (white gets a dark outline)."""
    c = COLORS[i - 1]
    if NAMES[i - 1] == "white":
        return (f'<path d="{d}" stroke="#8a8a8a" stroke-width="{w + 2}" fill="none" {extra}/>'
                f'<path d="{d}" stroke="{c}" stroke-width="{w}" fill="none" {extra}/>')
    return f'<path d="{d}" stroke="{c}" stroke-width="{w}" fill="none" {extra}/>'


def breakout(stub=40, cable=True, title=None):
    """Breakout at origin: plug top y=0, strip y=170..285, screws cy=232, numbers ~264."""
    s = []
    if cable:
        s.append('<path d="M200 0 L 200 -40" stroke="#dcdcdc" stroke-width="12" stroke-linecap="round"/>')
    s.append('<rect x="170" y="0" width="60" height="62" rx="5" fill="#f4f4f4" stroke="#bdbdbd"/>')
    s.append('<polygon points="120,60 280,60 280,100 392,112 392,172 8,172 8,112 120,100" fill="#1f1f1f"/>')
    s.append('<rect x="0" y="170" width="400" height="115" rx="4" fill="#3fae5a" stroke="#2a7f3f" stroke-width="2"/>')
    s.append('<rect x="2" y="172" width="396" height="30" fill="#4fbf69"/>')
    for i in range(1, 9):
        x = cx(i)
        s.append(f'<circle cx="{x}" cy="232" r="15" fill="#d5ddd5" stroke="#2a7f3f"/>')
        s.append(f'<line x1="{x - 10}" y1="226" x2="{x + 10}" y2="238" stroke="#777" stroke-width="3"/>')
        s.append(f'<rect x="{x - 11}" y="254" width="22" height="22" rx="3" fill="#2a7f3f"/>')
        s.append(f'<text x="{x}" y="270" font-size="14" font-weight="700" fill="#fff" text-anchor="middle">{i}</text>')
        if stub:
            s.append(wire(f"M{x} 285 L {x} {285 + stub}", i, 5))
    if title:
        s.append(f'<text x="200" y="-52" font-size="13" fill="#333" text-anchor="middle">{title}</text>')
    return "\n".join(s)


def svg(w, h, body):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" font-family="{FONT}">\n'
            f'<rect width="{w}" height="{h}" fill="#ffffff"/>\n{body}\n</svg>\n')


def meter(x, y, reading="5.02"):
    """Meter body at (x,y), 190x240. Returns svg and jack positions (vΩ, com)."""
    s = f'''<g transform="translate({x},{y})">
<rect width="190" height="240" rx="18" fill="#f2c230" stroke="#b58e14" stroke-width="2"/>
<rect x="20" y="16" width="150" height="54" rx="6" fill="#c7d4b8" stroke="#6b7a5c"/>
<text x="95" y="54" font-size="28" font-family="Menlo, monospace" fill="#222" text-anchor="middle">{reading}</text>
<text x="95" y="92" font-size="11.5" fill="#333" text-anchor="middle">dial: DC volts (V⎓ / DCV)</text>
<text x="95" y="106" font-size="11.5" fill="#333" text-anchor="middle">20 V range if not auto</text>
<circle cx="95" cy="155" r="32" fill="#333"/>
<line x1="95" y1="155" x2="118" y2="132" stroke="#f2c230" stroke-width="6" stroke-linecap="round"/>
<text x="128" y="130" font-size="14" font-weight="700" fill="#222">V⎓</text>
<circle cx="50" cy="218" r="9" fill="#d32f2f"/><text x="64" y="222" font-size="11" fill="#333">VΩ</text>
<circle cx="140" cy="218" r="9" fill="#111"/><text x="154" y="222" font-size="11" fill="#333">COM</text>
</g>'''
    return s, (x + 50, y + 218), (x + 140, y + 218)


# ---------------------------------------------------------------- picture 1
def meter_setup():
    X0, Y0 = 300, 130  # breakout origin
    sy = Y0 + 232      # screw centre y
    b = [f'<text x="32" y="44" font-size="24" font-weight="700" fill="#1a1a1a">Step 0: Measure each terminal with the multimeter</text>',
         f'<text x="32" y="70" font-size="15" fill="#555">Lift plugged into the wall. Handset unplugged. Loose ribbon ends spread apart so they can\'t touch.</text>',
         f'<g transform="translate({X0},{Y0})">{breakout(stub=40)}</g>',
         f'<text x="{X0 + 215}" y="{Y0 - 22}" font-size="13" fill="#333">white patch cable → VEVOR box</text>',
         f'<text x="{X0 + 410}" y="{Y0 + 236}" font-size="12" fill="#2a7f3f">screws face you</text>']
    # role labels under the stubs
    for i in range(1, 9):
        x = X0 + cx(i)
        r, col = ROLES[i - 1]
        b.append(f'<text x="{x}" y="{Y0 + 350}" font-size="12" font-weight="700" fill="{col}" text-anchor="middle">{r}</text>')
        b.append(f'<text x="{x}" y="{Y0 + 365}" font-size="11" fill="#777" text-anchor="middle">{NAMES[i - 1]}</text>')
    b.append(f'<text x="{X0 + 200}" y="{Y0 + 390}" font-size="11.5" fill="#888" text-anchor="middle" font-style="italic">Measured: terminal N = RJ45 pin N (not mirrored). Bus is 5 V logic.</text>')
    m, vo, com = meter(40, 150)
    b.append(m)
    # leads routed without crossings: black (COM) inner, red (VΩ) outer
    t3, t5 = X0 + cx(3), X0 + cx(5)
    b.append(f'<path d="M{com[0]} {com[1]} L {com[0]} {Y0 + 300} L {t3 + 16} {Y0 + 300} L {t3 + 16} {sy + 12} L {t3 + 4} {sy + 3}" stroke="#111" stroke-width="4" fill="none" stroke-linejoin="round"/>')
    b.append(f'<path d="M{vo[0]} {vo[1]} L {vo[0]} {Y0 + 314} L {t5 + 16} {Y0 + 314} L {t5 + 16} {sy + 12} L {t5 + 4} {sy + 3}" stroke="#d32f2f" stroke-width="4" fill="none" stroke-linejoin="round"/>')
    b.append(f'<circle cx="{t3 + 4}" cy="{sy + 3}" r="4" fill="#111"/><circle cx="{t5 + 4}" cy="{sy + 3}" r="4" fill="#d32f2f"/>')
    # instructions
    b.append('''<g font-size="14" fill="#1a1a1a">
<rect x="30" y="548" width="900" height="160" rx="10" fill="#f6f8fa" stroke="#d0d7de"/>
<text x="50" y="578" font-weight="700">1. Black probe → terminal 3 (gray wire). Leave it there.</text>
<text x="50" y="598" fill="#555" font-size="13">Use an alligator clip, or tighten the black lead under the screw.</text>
<text x="50" y="630" font-weight="700">2. Red probe → terminal 5 (blue wire) first. Expect about +5 V.</text>
<text x="50" y="650" fill="#555" font-size="13">Proves your numbering matches the RJ45 pins.</text>
<text x="50" y="668" fill="#555" font-size="13">No 5 V? Do test 2 in Picture 2.</text>
<text x="520" y="578" font-weight="700">3. Then red on 1, 2, 4, 6, 7 and 8.</text>
<text x="520" y="598" fill="#555" font-size="13">Touch the metal screw head. A flickering last digit</text>
<text x="520" y="614" fill="#555" font-size="13">is normal on data pins: the box streams constantly.</text>
<text x="520" y="650" font-weight="700" fill="#c62828">4. Any terminal over 5.5 V → stop.</text>
<text x="520" y="670" fill="#c62828" font-size="13">Connect nothing else to it.</text>
</g>''')
    return svg(960, 730, "\n".join(b))


# ---------------------------------------------------------------- picture 2
def meter_readings():
    b = ['<text x="32" y="44" font-size="24" font-weight="700" fill="#1a1a1a">Picture 2: Check the numbering, and what each reading means</text>',
         '<rect x="24" y="68" width="400" height="640" rx="12" fill="#f6f8fa" stroke="#d0d7de"/>',
         '<text x="44" y="100" font-size="17" font-weight="700" fill="#1a1a1a">A. Does terminal N = RJ45 pin N?</text>',
         '<text x="44" y="122" font-size="13" fill="#555">Your breakout has no printed numbers, so check.</text>',
         f'<g transform="translate(64,168) scale(0.8)">{breakout(stub=26)}</g>']
    # highlight test probes on the mini breakout
    def mini(i):
        return 64 + 0.8 * cx(i)
    yS = 168 + 0.8 * 232
    for i, col in ((3, "#111"), (5, "#d32f2f")):
        b.append(f'<circle cx="{mini(i)}" cy="{yS}" r="16" fill="none" stroke="{col}" stroke-width="3"/>')
    for i, col in ((6, "#111"), (4, "#d32f2f")):
        b.append(f'<circle cx="{mini(i)}" cy="{yS}" r="16" fill="none" stroke="{col}" stroke-width="2.5" stroke-dasharray="4 3"/>')
    b.append('''<g font-size="13" fill="#1a1a1a">
<text x="44" y="454" font-weight="700">Test 1 (solid circles)</text>
<text x="44" y="474">Black on 3 (gray), red on 5 (blue).</text>
<text x="44" y="494" fill="#2e7d32" font-weight="700">≈ 5 V → numbering matches. Carry on.</text>
<text x="44" y="530" font-weight="700">Test 2, only if test 1 reads ≈ 0 V (dashed)</text>
<text x="44" y="550">Black on 6 (green), red on 4 (purple).</text>
<text x="44" y="570" fill="#b26a00" font-weight="700">≈ 5 V → your breakout is mirrored:</text>
<text x="44" y="588">terminal N is RJ45 pin 9 − N. Tell me and</text>
<text x="44" y="606">I'll relabel everything. Keep your numbering.</text>
<text x="44" y="642" font-weight="700">Neither reads 5 V?</text>
<text x="44" y="662">Check the lift is powered and the probes touch</text>
<text x="44" y="680">metal. Then tell me, and we'll map the pins</text>
<text x="44" y="698">with the meter's continuity (beep) mode.</text>
</g>''')

    # right panel: voltage bands
    b.append('<text x="452" y="100" font-size="17" font-weight="700" fill="#1a1a1a">B. What a reading means (black on GND)</text>')
    bands = [(0, 0.3, "#9e9e9e", "A"), (0.3, 3.0, "#ffe082", "B"), (3.0, 3.4, "#81c784", "C"),
             (3.4, 4.5, "#fff59d", "D"), (4.5, 5.2, "#ffb74d", "E"), (5.2, 6.0, "#e57373", "F")]
    for lo, hi, col, lab in bands:
        b.append(f'<rect x="{452 + lo * 80}" y="124" width="{(hi - lo) * 80}" height="44" fill="{col}"/>')
        b.append(f'<text x="{452 + (lo + hi) / 2 * 80}" y="151" font-size="11" font-weight="700" text-anchor="middle">{lab}</text>')
    for v in range(7):
        b.append(f'<text x="{452 + v * 80}" y="186" font-size="12" fill="#333" text-anchor="middle">{v}{" V" if v == 6 else ""}</text>')
    rows = [("#9e9e9e", "A · 0–0.3 V:", "ground, unused, or a line held low.", ""),
            ("#ffe082", "B · 0.3–3.0 V, drifting:", "floating input (nothing driving it).", "Common on unused pins. Just note it."),
            ("#81c784", "C · 3.0–3.4 V: 3.3 V logic.", "Best case: the ESP32-C6 can", "connect to this pin directly."),
            ("#fff59d", "D · 3.4–4.5 V:", "a busy 5 V data line, or an odd", "level. The logic analyzer will tell."),
            ("#ffb74d", "E · 4.5–5.2 V: 5 V.", "Expected on terminal 5 (blue). On a", "data pin, the ESP32 needs a divider."),
            ("#e57373", "F · over 5.5 V: STOP.", "May be 12 V. Don't connect the", "analyzer or ESP32 to it.")]
    y = 214
    for col, head, l1, l2 in rows:
        red = ' fill="#b71c1c"' if head.startswith("F") else ""
        b.append(f'<rect x="452" y="{y - 13}" width="16" height="16" fill="{col}"/>')
        b.append(f'<text x="476" y="{y}" font-size="13"{red}><tspan font-weight="700">{head}</tspan> {l1}</text>')
        if l2:
            b.append(f'<text x="476" y="{y + 18}" font-size="13"{red}>{l2}</text>')
        y += 46
    # record table with colours
    b.append('<text x="452" y="500" font-size="15" font-weight="700" fill="#1a1a1a">Note these down (or type them into the web page):</text>')
    x0, wcol = 452, 53.7
    b.append(f'<rect x="{x0}" y="512" width="484" height="96" fill="#fff" stroke="#d0d7de"/>')
    b.append(f'<rect x="{x0}" y="512" width="484" height="30" fill="#eaeef2" stroke="#d0d7de"/>')
    b.append(f'<text x="{x0 + 27}" y="532" font-size="13" font-weight="700" text-anchor="middle">Term.</text>')
    b.append(f'<text x="{x0 + 27}" y="563" font-size="12" text-anchor="middle" fill="#555">wire</text>')
    b.append(f'<text x="{x0 + 27}" y="595" font-size="13" font-weight="700" text-anchor="middle">Volts</text>')
    for i in range(1, 9):
        xc = x0 + wcol * i + wcol / 2
        b.append(f'<line x1="{x0 + wcol * i}" y1="512" x2="{x0 + wcol * i}" y2="608" stroke="#d0d7de"/>')
        b.append(f'<text x="{xc}" y="532" font-size="13" text-anchor="middle">{i}</text>')
        stroke = ' stroke="#888"' if NAMES[i - 1] == "white" else ""
        b.append(f'<rect x="{xc - 9}" y="550" width="18" height="10" rx="2" fill="{COLORS[i - 1]}"{stroke}/>')
        b.append(f'<text x="{xc}" y="574" font-size="10" fill="#666" text-anchor="middle">{NAMES[i - 1]}</text>')
        if i == 3:
            b.append(f'<text x="{xc}" y="597" font-size="12" fill="#888" text-anchor="middle">GND</text>')
    b.append('<text x="452" y="640" font-size="13" fill="#555">Also note whether any reading flickers.</text>')
    b.append('<text x="452" y="676" font-size="13" fill="#555" font-style="italic">Why: ESP32 pins are 3.3 V only. A 5 V signal straight</text>')
    b.append('<text x="452" y="694" font-size="13" fill="#555" font-style="italic">into one can damage it.</text>')
    return svg(960, 730, "\n".join(b))


# ---------------------------------------------------------------- picture 3
# Analyzer as photographed: label readable, 2x5 header on the right edge.
# Left column CH0 CH2 CH4 CH6 GND, right column CH1 CH3 CH5 CH7 GND.
# Terminal N -> CH(N-1); gray (3) -> GND; blue (5, +5 V) -> nothing.
CH_FOR_TERMINAL = {1: "CH0", 2: "CH1", 3: "GND", 4: "CH3", 5: None, 6: "CH5", 7: "CH6", 8: "CH7"}


def analyzer_wiring():
    X0, Y0 = 300, 150
    b = ['<text x="32" y="44" font-size="24" font-weight="700" fill="#1a1a1a">Step 1: Wire the logic analyzer (terminal N → CH N−1)</text>',
         '<text x="32" y="70" font-size="15" fill="#555">Only after Step 0 (done: max 5.02 V). Handset plugged into breakout B. Use the loose ribbon on breakout A.</text>',
         f'<g transform="translate({X0},{Y0})">{breakout(stub=0)}</g>',
         f'<text x="{X0 + 215}" y="{Y0 - 22}" font-size="13" fill="#333">white patch cable → VEVOR box</text>',
         f'<text x="{X0 + 200}" y="{Y0 - 58}" font-size="15" font-weight="700" fill="#1a1a1a" text-anchor="middle">Breakout A</text>']

    # breakout B (mini) with handset, and the A<->B ribbon
    BX, BY, BS = 40, 200, 0.45
    b.append(f'<rect x="{BX + 20}" y="{BY - 92}" width="140" height="44" rx="8" fill="#444"/>')
    b.append(f'<text x="{BX + 90}" y="{BY - 65}" font-size="13" font-weight="700" fill="#fff" text-anchor="middle">Wired handset</text>')
    b.append(f'<g transform="translate({BX},{BY}) scale({BS})">{breakout(stub=0)}</g>')
    b.append(f'<path d="M{BX + 200 * BS} {BY - 18} L {BX + 200 * BS} {BY - 48}" stroke="#dcdcdc" stroke-width="6"/>')
    b.append(f'<text x="{BX + 186}" y="{BY + 44}" font-size="13" font-weight="700" fill="#1a1a1a">Breakout B</text>')
    for i in range(1, 9):
        xb = BX + BS * cx(i)
        yb = BY + BS * 285
        ya = Y0 + 250 + (i - 1) * 7
        b.append(wire(f"M{xb} {yb} L {xb} {ya - 20} Q {xb} {ya} {xb + 20} {ya} L {X0} {ya}", i, 3))
    b.append(f'<text x="{X0 - 6}" y="{Y0 + 318}" font-size="12" fill="#555" text-anchor="end">2nd ribbon: terminal N ↔ N on B</text>')

    # loose wires from A, each ending in a tag naming its analyzer pin
    ytag = Y0 + 340
    for i in range(1, 9):
        x = X0 + cx(i)
        b.append(wire(f"M{x} {Y0 + 285} L {x} {ytag}", i, 4))
        ch = CH_FOR_TERMINAL[i]
        if ch:
            b.append(f'<rect x="{x - 22}" y="{ytag}" width="44" height="22" rx="5" fill="#fff" stroke="{COLORS[i - 1] if NAMES[i - 1] != "white" else "#8a8a8a"}" stroke-width="2"/>')
            b.append(f'<text x="{x}" y="{ytag + 15}" font-size="12" font-weight="700" fill="#1a1a1a" text-anchor="middle">{ch}</text>')
        else:
            b.append(f'<rect x="{x - 9}" y="{ytag}" width="18" height="14" rx="2" fill="#333"/>')
            b.append(f'<text x="{x}" y="{ytag + 30}" font-size="11" font-weight="700" fill="#c62828" text-anchor="middle">tape</text>')
            b.append(f'<text x="{x}" y="{ytag + 44}" font-size="11" font-weight="700" fill="#c62828" text-anchor="middle">(+5 V)</text>')
    b.append(f'<text x="{X0 + 200}" y="{ytag + 66}" font-size="12" fill="#555" text-anchor="middle">Each loose wire carries a tag: the analyzer pin it plugs into ↓</text>')

    # analyzer, as photographed
    AX, AY, AW, AH = 300, 580, 470, 180
    b.append(f'<path d="M{AX} {AY + 90} C {AX - 60} {AY + 90}, {AX - 60} {AY + 150}, {AX - 120} {AY + 150}" stroke="#222" stroke-width="7" fill="none"/>')
    b.append(f'<text x="{AX - 125}" y="{AY + 175}" font-size="12" fill="#555">USB → Mac</text>')
    b.append(f'<rect x="{AX}" y="{AY}" width="{AW}" height="{AH}" rx="14" fill="#1d1d1d"/>')
    b.append(f'<rect x="{AX + AW}" y="{AY + 40}" width="26" height="100" rx="3" fill="#2a2a2a"/>')
    b.append(f'<rect x="{AX + 10}" y="{AY + 10}" width="{AW - 20}" height="{AH - 20}" rx="10" fill="#e9e9e9"/>')
    b.append(f'<text x="{AX + 26}" y="{AY + 92}" font-size="21" font-weight="700" fill="#222">Logic Analyzer</text>')
    b.append(f'<text x="{AX + 26}" y="{AY + 140}" font-size="15" fill="#222" font-family="Georgia, serif">24Mhz8CH</text>')
    grid = [("CH0", "CH1"), ("CH2", "CH3"), ("CH4", "CH5"), ("CH6", "CH7"), ("GND", "GND")]
    fill_for = {v: k for k, v in CH_FOR_TERMINAL.items() if v}
    cxL, cxR, y0g, dy = AX + 290, AX + 322, AY + 30, 28
    b.append(f'<rect x="{cxL - 18}" y="{y0g - 16}" width="{cxR - cxL + 36}" height="{dy * 4 + 32}" rx="3" fill="none" stroke="#29a3e0" stroke-width="2"/>')
    for r, (l, rr) in enumerate(grid):
        y = y0g + r * dy
        for name, x, side in ((l, cxL, "L"), (rr, cxR, "R")):
            term = fill_for.get(name)
            if name == "GND" and side == "R":
                term = None  # one GND is enough
            if term:
                col = COLORS[term - 1]
                st = "#8a8a8a" if NAMES[term - 1] == "white" else "#29a3e0"
                b.append(f'<rect x="{x - 10}" y="{y - 10}" width="20" height="20" fill="{col}" stroke="{st}" stroke-width="2"/>')
            else:
                b.append(f'<rect x="{x - 10}" y="{y - 10}" width="20" height="20" fill="#fff" stroke="#29a3e0" stroke-width="2"/>')
        lt, rt = fill_for.get(l), (fill_for.get(rr) if rr != "GND" else None)
        b.append(f'<text x="{cxL - 26}" y="{y + 5}" font-size="14" font-weight="700" fill="#222" text-anchor="end">{l}</text>')
        b.append(f'<text x="{cxR + 26}" y="{y + 5}" font-size="14" font-weight="700" fill="#222">{rr}</text>')
        if lt:
            b.append(f'<text x="{cxL - 70}" y="{y + 5}" font-size="11" fill="#555" text-anchor="end">{NAMES[lt - 1]}</text>')
        if rt:
            b.append(f'<text x="{cxR + 66}" y="{y + 5}" font-size="11" fill="#555">{NAMES[rt - 1]}</text>')

    # notes
    b.append('''<g font-size="13" fill="#1a1a1a">
<rect x="24" y="478" width="246" height="282" rx="10" fill="#f6f8fa" stroke="#d0d7de"/>
<text x="38" y="504" font-weight="700">Loose ribbon on A → analyzer:</text>
<text x="38" y="528">black (1) → CH0</text>
<text x="38" y="548">white (2) → CH1</text>
<text x="38" y="568" font-weight="700">gray (3) → GND</text>
<text x="38" y="588">purple (4) → CH3</text>
<text x="38" y="608" font-weight="700" fill="#c62828">blue (5) → nothing, tape it</text>
<text x="38" y="628">green (6) → CH5</text>
<text x="38" y="648">yellow (7) → CH6</text>
<text x="38" y="668">orange (8) → CH7</text>
<text x="38" y="698" fill="#555" font-size="12">Rule: CH number = terminal − 1.</text>
<text x="38" y="716" fill="#555" font-size="12">CH2 and CH4 stay empty.</text>
<text x="38" y="734" fill="#555" font-size="12">sigrok names: CH0–CH7 = D0–D7.</text>
</g>''')
    return svg(960, 790, "\n".join(b))


# ---------------------------------------------------------------- picture 4
# XIAO ESP32C6 -> BSS138 shifter -> breakout B. Channels chosen to minimise crossings:
#   terminal 1 Up   <-> HV4/LV4 <-> D7  (GPIO17)
#   terminal 2 TX   <-> HV3/LV3 <-> D8  (GPIO19)
#   terminal 4 RX   <-> HV2/LV2 <-> D9  (GPIO20)
#   terminal 8 Down <-> HV1/LV1 <-> D10 (GPIO18)
# Shifter as photographed (labels facing you): top row HV4 HV3 GND HV HV2 HV1,
# bottom row LV4 LV3 GND LV LV2 LV1. XIAO drawn from the label side, turned
# 180 degrees vs the user's photo so its D7..VBUS row faces up (USB-C on the right).
def path(d, col, w=4, dash=False, outline=False):
    da = ' stroke-dasharray="9 6"' if dash else ""
    o = (f'<path d="{d}" stroke="#8a8a8a" stroke-width="{w + 2}" fill="none" stroke-linejoin="round"{da}/>'
         if outline else "")
    return o + f'<path d="{d}" stroke="{col}" stroke-width="{w}" fill="none" stroke-linejoin="round"{da}/>'


def esp_wiring():
    X0, Y0 = 280, 150               # breakout B origin
    TB = Y0 + 285                   # bottom of terminal strip
    HV_ROW = ["HV4", "HV3", "GND", "HV", "HV2", "HV1"]
    LV_ROW = ["LV4", "LV3", "GND", "LV", "LV2", "LV1"]
    SP = [330 + 56 * k for k in range(6)]          # shifter pin x
    SY_T, SY_B = 545, 655                            # shifter pin rows
    XR = ["D7", "D8", "D9", "D10", "3V3", "GND", "VBUS"]
    XX = [302 + 56 * k for k in range(7)]          # XIAO pin x, offset so verticals never overlap
    XY_T = 820
    RED = "#d32f2f"

    b = ['<text x="32" y="44" font-size="24" font-weight="700" fill="#1a1a1a">Step 4: XIAO ESP32C6 → level shifter → breakout B</text>',
         '<text x="32" y="70" font-size="15" fill="#555">Handset unplugged from B. XIAO powered by USB from the Mac only. The analyzer stays on breakout A.</text>',
         f'<g transform="translate({X0},{Y0})">{breakout(stub=0, cable=False)}</g>',
         f'<text x="{X0 + 200}" y="{Y0 - 12}" font-size="13" fill="#333" text-anchor="middle">RJ45 jack: leave empty (handset unplugged)</text>',
         f'<text x="{X0 + 200}" y="{Y0 - 34}" font-size="15" font-weight="700" fill="#1a1a1a" text-anchor="middle">Breakout B</text>']

    def hv_x(name): return SP[HV_ROW.index(name)]
    def lv_x(name): return SP[LV_ROW.index(name)]
    def xi_x(name): return XX[XR.index(name)]

    # breakout terminals -> HV row: (terminal, pin, lane y, dashed)
    top = [(1, "HV4", TB + 37, True), (2, "HV3", TB + 37, False), (3, "GND", TB + 37, False),
           (4, "HV2", TB + 63, False), (5, "HV", TB + 22, False), (8, "HV1", TB + 37, True)]
    for term, pin, lane, opt in top:
        x1, x2 = X0 + cx(term), hv_x(pin)
        d = f"M{x1} {TB} L {x1} {lane} L {x2} {lane} L {x2} {SY_T}"
        b.append(path(d, COLORS[term - 1], 4, dash=opt, outline=NAMES[term - 1] == "white"))

    # shifter body, as photographed
    b.append(f'<rect x="{SP[0] - 34}" y="{SY_T - 16}" width="{SP[-1] - SP[0] + 68}" height="{SY_B - SY_T + 32}" rx="6" fill="#1d5fa8" stroke="#123f72" stroke-width="2"/>')
    for k in range(6):
        for y, lab, ly in ((SY_T, HV_ROW[k], SY_T + 32), (SY_B, LV_ROW[k], SY_B - 21)):
            b.append(f'<rect x="{SP[k] - 9}" y="{y - 9}" width="18" height="18" fill="#222"/><rect x="{SP[k] - 3}" y="{y - 3}" width="6" height="6" fill="#d9b44a"/>')
            b.append(f'<text x="{SP[k]}" y="{ly}" font-size="13" font-weight="700" fill="#fff" text-anchor="middle">{lab}</text>')
    lx = SP[-1] + 48
    b.append(f'<text x="{lx}" y="{SY_T + 4}" font-size="12" fill="#1d5fa8" font-weight="700">5 V side</text>')
    b.append(f'<text x="{lx}" y="{SY_B + 4}" font-size="12" fill="#1d5fa8" font-weight="700">3.3 V side</text>')
    b.append(f'<text x="{lx}" y="{(SY_T + SY_B) // 2 - 4}" font-size="12" fill="#555">level shifter,</text>')
    b.append(f'<text x="{lx}" y="{(SY_T + SY_B) // 2 + 12}" font-size="12" fill="#555">labels facing you</text>')

    # LV row -> XIAO: (shifter pin, XIAO pin, lane y, colour, dashed, outline)
    bottom = [("LV4", "D7", SY_B + 65, COLORS[0], True, False),
              ("LV3", "D8", SY_B + 65, COLORS[1], False, True),
              ("LV2", "D9", SY_B + 33, COLORS[3], False, False),
              ("LV1", "D10", SY_B + 49, COLORS[7], True, False),
              ("LV", "3V3", SY_B + 81, RED, False, False),
              ("GND", "GND", SY_B + 113, COLORS[2], False, False)]
    for src, dst, lane, col, opt, outl in bottom:
        x1, x2 = lv_x(src), xi_x(dst)
        d = f"M{x1} {SY_B} L {x1} {lane} L {x2} {lane} L {x2} {XY_T}"
        b.append(path(d, col, 4, dash=opt, outline=outl))

    # XIAO, label side, turned 180 degrees vs the photo
    XL, XRt = XX[0] - 30, XX[-1] + 30
    b.append(f'<rect x="{XRt - 6}" y="{XY_T + 34}" width="44" height="54" rx="8" fill="#b8b8b8" stroke="#888"/>')
    b.append(f'<path d="M{XRt + 38} {XY_T + 61} C {XRt + 90} {XY_T + 61}, {XRt + 90} {XY_T + 120}, {XRt + 140} {XY_T + 120}" stroke="#222" stroke-width="7" fill="none"/>')
    b.append(f'<text x="{XRt + 60}" y="{XY_T + 146}" font-size="12" fill="#555">USB-C → Mac (power + logs)</text>')
    b.append(f'<rect x="{XL}" y="{XY_T - 18}" width="{XRt - XL}" height="140" rx="12" fill="#151515"/>')
    far = ["D6", "D5", "D4", "D3", "D2", "D1", "D0"]
    for k, x in enumerate(XX):
        used = XR[k] != "VBUS"
        b.append(f'<rect x="{x - 9}" y="{XY_T - 9}" width="18" height="18" fill="#2b2b2b" stroke="#777"/><rect x="{x - 3}" y="{XY_T - 3}" width="6" height="6" fill="#d9b44a"/>')
        b.append(f'<text x="{x}" y="{XY_T + 30}" font-size="13" font-weight="700" fill="{"#fff" if used else "#777"}" text-anchor="middle">{XR[k]}</text>')
        b.append(f'<rect x="{x - 9}" y="{XY_T + 95}" width="18" height="18" fill="#2b2b2b" stroke="#555"/>')
        b.append(f'<text x="{x}" y="{XY_T + 86}" font-size="11" fill="#777" text-anchor="middle">{far[k]}</text>')
    b.append(f'<text x="{(XL + XRt) // 2}" y="{XY_T + 60}" font-size="13" fill="#bbb" text-anchor="middle">XIAO ESP32C6 (label side)</text>')
    b.append(f'<text x="{(XL + XRt) // 2}" y="{XY_T + 148}" font-size="12" fill="#555" text-anchor="middle">Upside-down vs your photo, so D7…VBUS faces the shifter.</text>')
    b.append(f'<text x="{(XL + XRt) // 2}" y="{XY_T + 164}" font-size="12" fill="#c62828" text-anchor="middle" font-weight="700">VBUS: connect nothing.</text>')

    # left panel: what goes where
    b.append(f'''<g font-size="13" fill="#1a1a1a">
<rect x="20" y="138" width="240" height="476" rx="10" fill="#f6f8fa" stroke="#d0d7de"/>
<text x="34" y="164" font-weight="700" font-size="14">Breakout B → shifter</text>
<text x="34" y="186">black (1) → HV4 <tspan fill="#777">Up*</tspan></text>
<text x="34" y="206">white (2) → HV3 <tspan fill="#777">TX</tspan></text>
<text x="34" y="226">gray (3) → GND (5 V side)</text>
<text x="34" y="246">purple (4) → HV2 <tspan fill="#777">RX</tspan></text>
<text x="34" y="266" font-weight="700" fill="#1f5fd6">blue (5, +5 V) → HV</text>
<text x="34" y="286">orange (8) → HV1 <tspan fill="#777">Down*</tspan></text>
<text x="34" y="306" fill="#777">green (6), yellow (7): nothing</text>
<text x="34" y="342" font-weight="700" font-size="14">Shifter → XIAO</text>
<text x="34" y="364">LV4 → D7 <tspan fill="#777">GPIO17, Up*</tspan></text>
<text x="34" y="384">LV3 → D8 <tspan fill="#777">GPIO19, TX</tspan></text>
<text x="34" y="404">LV2 → D9 <tspan fill="#777">GPIO20, RX</tspan></text>
<text x="34" y="424">LV1 → D10 <tspan fill="#777">GPIO18, Down*</tspan></text>
<text x="34" y="444" font-weight="700" fill="{RED}">LV → 3V3</text>
<text x="34" y="464">GND (3.3 V side) → GND</text>
<text x="34" y="498" fill="#555" font-size="12">* Dashed: Up/Down lines. Wire them</text>
<text x="34" y="514" fill="#555" font-size="12">only if test 3 shows the box needs</text>
<text x="34" y="530" fill="#555" font-size="12">them. Not needed for tests 1–2.</text>
<text x="34" y="562" fill="#555" font-size="12">B's screws already hold the ribbon</text>
<text x="34" y="578" fill="#555" font-size="12">from A. Add each new wire under</text>
<text x="34" y="594" fill="#555" font-size="12">the same screw.</text>
</g>''')

    # right panel: checks before power
    b.append('''<g font-size="13" fill="#1a1a1a">
<rect x="716" y="138" width="226" height="300" rx="10" fill="#fdecea" stroke="#f5c2bd"/>
<text x="730" y="164" font-weight="700" font-size="14" fill="#b71c1c">Before powering up</text>
<text x="730" y="190">No lift wire touches an XIAO</text>
<text x="730" y="208">pin directly: every signal</text>
<text x="730" y="226">goes through the shifter.</text>
<text x="730" y="256">Blue (+5 V) goes only to HV,</text>
<text x="730" y="274">never to 3V3, VBUS or LV.</text>
<text x="730" y="304">Meter check, black on GND:</text>
<text x="730" y="322">HV pin ≈ 5 V,</text>
<text x="730" y="340">LV pin ≈ 3.3 V.</text>
<text x="730" y="370">At idle all lines sit high, so</text>
<text x="730" y="388">nothing is "pressed" while</text>
<text x="730" y="406">the XIAO restarts.</text>
</g>''')
    return svg(960, 1010, "\n".join(b))


if __name__ == "__main__":
    OUT.mkdir(parents=True, exist_ok=True)
    for name, fn in (("meter-setup", meter_setup), ("meter-readings", meter_readings),
                     ("analyzer-wiring", analyzer_wiring), ("esp-wiring", esp_wiring)):
        (OUT / f"{name}.svg").write_text(fn())
        print("wrote", OUT / f"{name}.svg")
