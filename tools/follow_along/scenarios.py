"""Cue scripts for the follow-along capture videos (single source of truth).

Each capture is a list of high-level steps. render.py expands every step into
timed phases (prep → count-in → do → release → observe), draws a card for each
phase, adds voice and tones, and writes <id>.cues.json with the exact times.
tools/capture_session.py plays the video while sigrok records, and
tools/decode_capture.py --session labels the bus timeline with those cues.

Keys on the handset, left to right: M 1 2 3 4 up down (see handset_buttons.json).

Handset sleep (measured 2026-12-01, captures 04/05): the handset sends its 55 FC
sleep frame 11.5-12.2 s after the last key press or release; the next press
then only wakes it (F0). So every key action gets a WAKE tap first, and
render.py makes sure that tap comes at least 14 s after the previous key, when
the handset is reliably asleep. Chained presses (M then 1) skip the wake.

Travel times (full stroke, seconds) are unknown until captures 07/08 are
decoded. Stage 1 uses generous fixed windows; stage 2 is re-rendered with
--travel-up-s / --travel-down-s from the measured speed.
"""
from __future__ import annotations

from dataclasses import dataclass, field

KEY_NAMES = {"up": "▲ UP", "down": "▼ DOWN", "M": "M", "1": "1", "2": "2", "3": "3", "4": "4"}
SPOKEN = {"up": "Up", "down": "Down", "M": "M", "1": "one", "2": "two", "3": "three", "4": "four"}


@dataclass
class Params:
    up_s: float = 66.0       # full-stroke time up (estimate: 67 counts/s from capture 05)
    down_s: float = 66.0     # full-stroke time down
    measured: bool = False   # False: open-ended windows use window_s
    window_s: float = 95.0   # stage-1 window for "until it stops" steps
    margin_s: float = 5.0    # stage-2: expected move time + this

    def window(self, frac: float, up: bool) -> float:
        if not self.measured:
            return self.window_s
        return round((self.up_s if up else self.down_s) * frac + self.margin_s, 1)


@dataclass
class Step:
    kind: str                  # idle | hold | tap | hold_until | press_wait | manual
    label: str                 # short cue label for the decoder, e.g. "hold UP 3 s"
    title: str                 # big instruction while doing it
    say: str = ""              # spoken during prep (or at the start of idle)
    detail: str = ""           # line under the title
    expect: str = ""           # what should happen (shown on the card)
    key: str | None = None     # handset key to highlight
    secs: float = 0.0          # hold time / window / idle time
    observe: float = 4.0       # hands-off time after the step
    release: bool = True       # show LET GO (red) after a hold
    prep: float = 5.0          # minimum prep time (auto-extended to fit the voice)
    count_in: bool = True      # 3-2-1 beeps before GO
    pos: tuple[float, float] | None = None  # expected lift position (from, to), 0 = bottom, 1 = top
    target: float | None = None             # preset target line on the gauge
    art: str = "handset"       # handset | unplug | plug | hands_off
    wake: bool = True          # tap the key once to wake the handset before the action
    wake_key: str | None = None  # key for the wake tap (default: the action's key)
    key2: str | None = None    # second key of a two-key action (M then a number)
    do_s: float | None = None  # length of a tap's DO phase (default render.TAP_S)


@dataclass
class Capture:
    id: str
    title: str
    preroll: list[str]
    steps: list[Step] = field(default_factory=list)
    stage: int = 1


# ---------------------------------------------------------------- step helpers

def hold(key: str, secs: float, pos: tuple[float, float], observe: float = 5.0, release: bool = True,
         say: str | None = None, expect: str | None = None) -> Step:
    up = key == "up"
    n = f"{secs:g}"
    return Step(
        "hold", f"hold {SPOKEN[key].upper()} {n} s", f"HOLD {KEY_NAMES[key]}",
        say=say or f"Next: hold {SPOKEN[key]} for {n} seconds. Let go at the low beep.",
        detail=f"for {n} s — let go at the low beep",
        expect=expect or (f"Lift {'rises' if up else 'lowers'}; display {'counts up' if up else 'counts down'}. "
                          f"Bus: one {'E1' if up else 'E2'} on press, E3 on release."),
        key=key, secs=secs, observe=observe, release=release, pos=pos)


def tap(key: str, pos: tuple[float, float], observe: float = 5.0, say: str | None = None,
        expect: str = "", title: str | None = None, detail: str = "", prep: float = 5.0,
        count_in: bool = True, label: str | None = None, wake: bool = True) -> Step:
    return Step(
        "tap", label or f"tap {SPOKEN[key].upper()}", title or f"TAP {KEY_NAMES[key]}",
        say=say if say is not None else f"Next: a quick tap on {SPOKEN[key]}.",
        detail=detail or "a quick press and release", expect=expect, key=key,
        observe=observe, prep=prep, count_in=count_in, pos=pos, wake=wake)


def hold_until(key: str, where: str, window: float, pos: tuple[float, float], extra: float = 3.0,
               observe: float = 5.0) -> Step:
    up = key == "up"
    return Step(
        "hold_until", f"hold {SPOKEN[key].upper()} until {where}", f"HOLD {KEY_NAMES[key]} UNTIL IT STOPS",
        say=(f"Next: hold {SPOKEN[key]} until the lift stops at the {where}. Keep holding about "
             f"{extra:g} more seconds, then let go. Don't wait for the beep."),
        detail=f"at the {where}, keep holding ~{extra:g} s more, then let go (don't wait for the beep)",
        expect=(f"Lift runs to the {where} and stops by itself. Bus: {'E1' if up else 'E2'}, then E3 on release; "
                "watch for the limit behaviour."),
        key=key, secs=window, observe=observe, pos=pos)


def press_wait(key: str, window: float, pos: tuple[float, float], target: float | None,
               observe: float = 4.0, say: str | None = None, expect: str | None = None) -> Step:
    return Step(
        "press_wait", f"press {key} (preset run)", f"PRESS {KEY_NAMES[key]} ONCE",
        say=say or f"Next: press {SPOKEN[key]} once, then hands off while the lift moves.",
        detail="one short press, then hands off until it stops",
        expect=expect or f"Lift drives to preset {key} by itself. Bus: one D-frame burst, then status only.",
        key=key, secs=window, observe=observe, pos=pos, target=target, wake_key="down")


def idle(secs: float, say: str, title: str = "HANDS OFF", detail: str = "", expect: str = "",
         pos: tuple[float, float] | None = None, label: str = "hands off") -> Step:
    return Step("idle", label, title, say=say, detail=detail, expect=expect, secs=secs, observe=0.0,
                pos=pos, art="hands_off")


def manual(art: str, label: str, title: str, say: str, detail: str, expect: str, secs: float = 3.0,
           observe: float = 0.0, prep: float = 4.0, count_in: bool = True,
           pos: tuple[float, float] | None = None) -> Step:
    return Step("manual", label, title, say=say, detail=detail, expect=expect, secs=secs, observe=observe,
                prep=prep, count_in=count_in, pos=pos, art=art, release=False)


# ---------------------------------------------------------------- captures

BASE_PREROLL = ["Logic analyzer on breakout A's loose ribbon, USB plugged into the Mac.",
                "Lift box plugged in; keep hands and objects clear of the mechanism."]
ASLEEP = "Don't touch the handset for ~15 s before pressing Enter (it must be asleep: each action starts with a wake tap)."


def captures(p: Params) -> list[Capture]:
    up = lambda s: s / p.up_s      # noqa: E731  fraction of stroke covered in s seconds
    dn = lambda s: s / p.down_s    # noqa: E731
    caps: list[Capture] = []

    caps.append(Capture("02_no_handset_idle", "No handset: does the box still stream?", BASE_PREROLL + [
        "Handset UNPLUGGED from breakout B (the analyzer still taps A).",
        "Lift anywhere, not moving."], [
        idle(30, "Recording. Hands off for thirty seconds. The handset stays unplugged.",
             detail="handset unplugged — touch nothing",
             expect="Box status frames every ~75 ms on pin 4 (or silence, if it needs the handset).",
             label="idle, no handset"),
    ]))

    caps.append(Capture("01b_idle_handset_asleep", "Idle with the handset asleep", BASE_PREROLL + [
        "Handset plugged into breakout B.",
        "Display DARK: leave everything untouched for at least 30 s before starting."], [
        idle(40, "Recording. Hands off for forty seconds.", detail="display stays dark — touch nothing",
             expect="Status frames ~75 ms, a heartbeat every 11th; TT byte on this unit.",
             label="idle, handset asleep"),
    ]))

    caps.append(Capture("04_wake_then_up", "Wake the handset, then a short Up", BASE_PREROLL + [
        "Handset plugged into breakout B.",
        "Display DARK (untouched for 30 s). Lift not at the top."], [
        tap("up", (0, 0), observe=3.0, label="wake tap UP", wake=False,
            say="Next: tap Up once. The display should only wake up.",
            title="TAP ▲ UP ONCE (WAKE)", detail="the display lights; the lift should NOT move",
            expect="Bus: F0 (wake) only. No E1, no motion."),
        tap("up", (0, up(0.5)), observe=4.0, label="short tap UP", wake=False,
            say="Now a short tap on Up, about half a second.",
            detail="about half a second", expect="Lift twitches up; bus: E1 burst, then E3."),
        idle(30, "Hands off for thirty seconds. The display should go dark after about twenty.",
             detail="wait for the display to go dark (~20 s)",
             expect="Display sleeps; bus may show the 55 FC sleep frame.", label="idle until display sleeps"),
    ]))

    a = up(3)
    caps.append(Capture("05_hold_up", "Hold Up 3 s (twice), then a tap", BASE_PREROLL + [
        ASLEEP,
        "Handset plugged into breakout B.", "Lift at or near the BOTTOM."], [
        hold("up", 3, (0, a)),
        hold("up", 3, (a, 2 * a)),
        tap("up", (2 * a, 2 * a + up(0.3)), expect="A short move; bus: E1 burst, then E3. Shows coast distance."),
    ]))

    b = 2 * a
    caps.append(Capture("06_hold_down", "Hold Down 3 s (twice), then a tap", BASE_PREROLL + [
        ASLEEP,
        "Handset plugged into breakout B.", "Lift where capture 05 left it (a little above the bottom)."], [
        hold("down", 3, (b, max(0, b - dn(3)))),
        hold("down", 3, (max(0, b - dn(3)), max(0, b - dn(6)))),
        tap("down", (max(0, b - dn(6)), 0), expect="A short move; bus: E2 burst, then E3."),
    ]))

    caps.append(Capture("07_full_travel_up", "Full travel up, bottom to top", BASE_PREROLL + [
        ASLEEP,
        "Handset plugged into breakout B.", "Lift at or near the bottom.",
        "Nothing on or above the lift that could hit anything at the top."], [
        hold_until("down", "bottom", 25.0 if not p.measured else p.window(0.15, False), (0.05, 0)),
        hold_until("up", "top", p.window(1.0, True), (0, 1)),
    ]))

    caps.append(Capture("08_full_travel_down", "Full travel down, top to bottom", BASE_PREROLL + [
        ASLEEP,
        "Handset plugged into breakout B.", "Lift at the TOP (where 07 left it)."], [
        hold_until("down", "bottom", p.window(1.0, False), (1, 0)),
    ]))

    # ---- stage 2 (re-render with measured travel times)
    # Measured 2026-12-01 (07/08): 3212-7613 counts, full stroke up 38.3 s / down 50.1 s,
    # with a ~4 s ramp to 121 counts/s up (~3 s to 91 down). Partial holds get +1 s for the ramp.
    q = 0.25
    # Save = M then the number, as ONE quick action. The wake tap uses UP (proven wake-only):
    # waking with M may itself open the save prompt, so a second M would close it again and the
    # number would RUN the preset instead (what happened on the first, aborted 11 run).
    sv = lambda n, pos: [  # noqa: E731  save the current height to preset n
        Step("tap", f"save preset {n}: M then {n}", f"PRESS M, THEN {n} — QUICKLY",
             say=f"Save preset {n}. At the beep, press M, then {SPOKEN[str(n)]} straight away.",
             detail=f"M, then {n} immediately after (well under a second)",
             expect=f"The display shows the save; the lift must NOT move. Bus: an M frame?, then C{n}?",
             key="M", key2=str(n), wake_key="up", do_s=2.5, observe=5.0, pos=(pos, pos)),
    ]
    qhold = round(p.up_s * q + 1.0, 1)
    steps11 = []
    steps11 += [hold("up", qhold, (0, q), observe=3.0)] + sv(1, q)
    steps11 += [hold("up", qhold, (q, 2 * q), observe=3.0)] + sv(2, 2 * q)
    steps11 += [hold("up", qhold, (2 * q, 3 * q), observe=3.0)] + sv(3, 3 * q)
    steps11 += [hold_until("up", "top", p.window(0.25, True), (3 * q, 1), extra=1.0, observe=3.0)] + sv(4, 1)
    caps.append(Capture("11_presets_save", "Save presets 1–4 (¼, ½, ¾, top)", BASE_PREROLL + [
        ASLEEP,
        "Handset plugged into breakout B.", "Lift at the BOTTOM (where 08 left it).",
        "This overwrites the handset's presets (fine: the handset won't be used)."], steps11, stage=2))

    caps.append(Capture("09_presets_run", "Run presets 1, 2, 3, 4", BASE_PREROLL + [
        ASLEEP,
        "Handset plugged into breakout B.", "Lift at the TOP (preset 4, where 11 left it)."], [
        press_wait("1", p.window(0.75, False), (1, q), q),
        press_wait("2", p.window(0.25, True), (q, 2 * q), 2 * q),
        press_wait("3", p.window(0.25, True), (2 * q, 3 * q), 3 * q),
        press_wait("4", p.window(0.25, True), (3 * q, 1), 1.0),
    ], stage=2))

    # The abort taps come 8 s after the preset press: well into the move, and before the
    # handset's 12 s sleep, so they act as real key presses (no wake tap in between).
    m1 = 8 * 121 * 0.6 / 4401   # ≈ position after 8 s from rest, ramp included
    caps.append(Capture("10_preset_abort", "Does a key press abort a preset run?", BASE_PREROLL + [
        ASLEEP,
        "Handset plugged into breakout B.", "Lift at the TOP (where 09 left it)."], [
        hold_until("down", "bottom", p.window(1.0, False), (1, 0), observe=3.0),
        press_wait("4", 0.0, (0, 1), 1.0, observe=0.0,
                   say="Next: press four once. A few seconds later, tap Down while it's moving."),
        tap("down", (m1, m1), observe=8.0, prep=3.6, label="abort? tap DOWN mid-preset", wake=False,
            say="", detail="a quick tap while the lift is moving up",
            expect="Does the lift stop? Bus: which frame ends the preset."),
        press_wait("4", 0.0, (m1, 1), 1.0, observe=0.0,
                   say="Next: press four again. A few seconds later, tap Up while it's moving."),
        tap("up", (2 * m1, 2 * m1), observe=8.0, prep=3.6, label="abort? tap UP mid-preset", wake=False,
            say="", detail="a quick tap while the lift is moving up",
            expect="Same direction: does it stop, or keep going?"),
        hold_until("down", "bottom", p.window(1.0, False), (2 * m1, 0), observe=3.0),
    ], stage=2))

    caps.append(Capture("15_dead_man", "Dead-man test: unplug the handset mid-move ⚠️", BASE_PREROLL + [
        ASLEEP,
        "SAFETY: nothing near the mechanism or above the TV position; stand clear.",
        "One hand free for the WALL PLUG of the lift box, within reach.",
        "Handset plugged into breakout B; lift at the bottom (where 10 left it)."], [
        hold("up", 3, (0, up(3)), observe=0.0, release=False,
             say="Next: hold Up. At the beep, keep holding and unplug the handset from breakout B with your other hand.",
             expect="Lift rises; bus: one E1."),
        manual("unplug", "UNPLUG handset from B", "UNPLUG THE HANDSET FROM B — NOW", say="",
               detail="pull the handset's RJ45 out of breakout B, then hands off",
               expect="Does the lift keep moving with no E3? (If it does, it stops at the top, ~38 s.)",
               secs=2.0, prep=0.5, count_in=False, pos=(up(3), up(5))),
        idle(45, "Hands off. Is it still moving? If you're worried, pull the wall plug.",
             title="HANDS OFF — IS IT STILL MOVING?", detail="if you're worried at any point: pull the wall plug",
             expect="Note when it stops (if at all).", label="observe after unplug"),
        manual("plug", "plug handset back into B", "PLUG THE HANDSET BACK INTO B",
               say="Next: plug the handset back into breakout B.", detail="then hands off",
               expect="Handset reconnect frames on the bus.", secs=3.0, observe=0.0),
        idle(10, "Hands off for ten seconds.", detail="touch nothing", label="observe after replug"),
    ], stage=2))
    return caps


def by_id(p: Params) -> dict[str, Capture]:
    return {c.id: c for c in captures(p)}
