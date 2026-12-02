# VEVOR TV Lift — Reverse-Engineering Research Notes

Working notes compiled 2026-11-26. These consolidate everything known so far,
flag contradictions between sources, and list what our own logic-analyzer
captures must confirm before anything goes into the public repo.

Confidence tags used below:

- **[confirmed]** — two or more independent sources agree, or it is directly visible in raw data.
- **[single-source]** — one source, plausible, not yet cross-checked.
- **[inferred]** — my own reading of the raw data; needs our captures to confirm.
- **[conflict]** — sources disagree.

---

## 1. System overview

```
 ┌──────────────┐  RJ45 (8P, 5 wires used)   ┌──────────────────┐   motor + hall/encoder
 │ Wired handset│◀──────────────────────────▶│  Control box     │◀──────────────────────▶ actuator
 │ STC8H1K16 MCU│   9600 8N1 UART + 5 V      │  (MCU unknown)   │
 │ 7-seg display│                            │  433 MHz RX      │◀── EV1527 RF remote
 └──────────────┘                            └──────────────────┘
```

- The control box accepts two inputs: an **RF remote** (433.92 MHz, EV1527 OOK
  encoder) and a **wired handset** on an RJ45 jack. [confirmed: yepher README, issue #2]
- The handset is a "smart" handset: it has its own MCU and talks to the box over
  UART. It is not a button-to-ground keypad. [confirmed: yepher, Ginxo]
- RF cloning (Broadlink RM4 Pro, etc.) gives up, down and stop only. Memory
  presets do not work over RF. [confirmed: yepher README, issue #2]

## 2. Physical layer

### RJ45 pinout (handset side, from yepher)

| RJ45 pin | Handset board pin | Wire | yepher label | Direction (best current reading) |
|---|---|---|---|---|
| 1 | 2 | Red | `RxD_3` | unknown (2nd UART on the handset MCU, or button lines like Jiecang's HS3?) |
| 2 | 3 | Yellow | `TxD` | **box → handset** (status/height frames) |
| 3 | 6 | White | GND | — |
| 4 | 4 | Green | `RxD` | **handset → box** (button commands) |
| 5 | 5 | Black | +5 V | box powers handset |
| 6 | — | — | NC | — |
| 7 | — | — | NC | — |
| 8 | 1 | Brown | `TxD_3` | unknown (see pin 1) |

Pin 1 is on the left with the contacts facing you and the clip facing away.

**[conflict → leaning resolved] Which pin is which direction.** yepher's labels
are hand-annotated. In `images/wiredRemote_002_2.JPG` the traces from the
connector's `RxD`/`TxD` pins **cross over** before reaching the MCU's
`TxD`/`RxD` pins. That suggests the connector labels are from the **box's**
point of view, so pin 2 `TxD` is the box transmitting. Three other sources agree:

- yepher's ESP32 README wires "ESP32 RX ← lift pin 2 (TxD)".
- cous (HA forum) used "pins 2 and 4" headless.
- The Jiecang/Jarvis desk family uses the **identical** layout: 2 = DTX
  (controller→handset), 3 = GND, 4 = HTX (handset→controller), 5 = +5 V
  ([phord/Jarvis](https://github.com/phord/Jarvis)).

Ginxo's "RX on the TX wire from the remote" is ambiguous. **Our capture confirms it.**

### Logic levels: **5 V** — measured 2026-11-26 [confirmed]

Measured with a DMM on our unit:

- Box powered, handset unplugged.
- Readings taken at a screw-terminal breakout on the box's RJ45 via a
  straight-through patch cable.
- Black probe on pin 3.

| Pin | Volts | Reading |
|---|---|---|
| 1 | 5.02 | pulled up to the 5 V rail (box side) |
| 2 | 4.99 | idle-high 5 V line; the slight dip suggests occasional traffic |
| 3 | — | reference (ground) |
| 4 | 4.74 | high, but held below the rail, e.g. a weak or diode-isolated pull-up |
| 5 | 5.02 | +5 V supply |
| 6 | 5.02 | pulled up to 5 V (NC on the handset, but live on the box side) |
| 7 | 0.00 | ground or open; a voltmeter can't tell which |
| 8 | 5.02 | pulled up to 5 V |

What this establishes:

- **The breakout's terminal N is RJ45 pin N, not mirrored.** If it were
  mirrored, terminal 6 would be pin 3 (GND) and read 0 V; it reads 5.02 V. And
  5 V appears exactly where yepher's pinout puts it (pin 5 vs pin 3).
- **The bus is 5 V logic.** The data lines idle at about 5 V. This refutes the
  earlier inference from the handset's 3.3 V MCU. The ESP32-C6 (3.6 V abs max)
  must **not** see these lines directly. Its RX needs a divider or a BSS138-style
  bidirectional level shifter.
- **ESP TX → box will probably accept 3.3 V.** The stock handset drives the box
  from a 3.3 V STC8H through 100 Ω and works. Still, with the box pulling its RX
  line up to 5 V, use the level shifter for both directions so no ESP pin is ever
  pulled above 3.3 V.
- **Pins 1, 6 and 8 are pulled up on the box side.** This matches the
  Jiecang/Jarvis layout, where 1/6/7/8 are parallel "HS" button lines with 5 V
  pull-ups that the handset pulls low.
  - If they are button inputs, grounding one could move the lift.
  - Don't ground them casually. They are candidates for a controlled test later.
  - Pin 7 reading 0 V fits either "not connected" or "ground". To tell which,
    check resistance to pin 3 with the box unplugged.
- Pin 2 (4.99 V) vs pin 4 (4.74 V) doesn't settle direction. The analyzer does
  that.
- Max voltage is 5.02 V, so the logic analyzer, which is 5 V tolerant, is safe
  on every pin.

### UART

- 9600 baud, 8 data bits, no parity, 1 stop bit. [confirmed: yepher, Ginxo, scope shot ~104 µs bit]
- Idle-high (standard TTL UART) per scope image. [single-source]

## 3. Box → handset: status frames

Every frame is 6 bytes:

```
55 AA  TT  LL HH  SS
│  │   │   └──┬┘  └─ status: 0x04 = moving, 0x00 = stopped
│  │   │      └──── height, uint16 little-endian (raw encoder units)
│  │   └─────────── type/direction (see below)
└──┴─────────────── sync
```

### Height

- `raw = LL | HH << 8`. Fully down = 3212 (0x0C8C), fully up = 7613 (0x1DBD) on
  yepher's unit. Travel = 4401 counts over 100.0 cm → **44.0 counts/cm**, which
  matches the handset showing 73.0 → 173.0. [confirmed: raw captures + display]
- Ginxo reads the same numbers. [confirmed]

### The `TT` byte — corrected interpretation [inferred]

yepher calls `A5`/`A6` "message type". Re-analysing yepher's own captures shows
the **low nibble is the direction of the last/current movement** and the high
nibble is the frame kind:

| `TT` | Meaning | Evidence (yepher captures) |
|---|---|---|
| `A5` | height frame, last direction = **down** (height decreasing) | `encoder_lower.txt`: every moving frame is `A5`; stays `A5` after stopping at bottom |
| `A6` | height frame, last direction = **up** (height increasing) | `encoder_raise.txt`: flips `A5`→`A6` 2 frames after motion starts; stays `A6` at top |
| `95` | "control"/heartbeat frame, last dir = down, payload `00 00` | ~1 in 10 frames |
| `96` | same, last dir = up | ~1 in 10 frames |

Analyser output (my script over the three capture files):

```
encoder_raise.txt  frames 0–30  A5/00 pos 3212      (idle at bottom)
                   frame 31     A5/04 pos 3212      (motion starts)
                   frame 33     A6/04 pos 3215      (direction nibble flips)
                   frame 301    A6/00 pos 7613      (stopped at top)
encoder_lower.txt  frame 0      A6/00 pos 7613
                   frame 10     A5/04 pos 7600
                   frame 399    A5/00 pos 3212
```

Height step per frame while moving: about +17 counts going up and about −11 to −12
going down (doubled deltas show dropped frames). Going down is about 30% slower
per frame, possibly from load or a deliberate soft-lower. The frame period is
unknown because the captures have no timestamps. The logic analyzer gives that.

**[conflict] `AD`/`AE`/`9D`/`9E`.** Ginxo's decode (issue #1) gives the type
bytes as `AD`/`AE` and `9D`/`9E`, and their parser filters on those values, even
though they link yepher's capture, which contains `A5`/`A6`/`95`/`96`. Ginxo's
unit is a ceiling-mounted (drop-down) lift with "reversed" direction. So either
bit 3 (`0x08`) differs between hardware/firmware variants, or it is a
transcription error. It could be a mode flag (units? mount orientation?). Our
own capture decides it for our unit. A robust parser should mask with `0xF0` for
kind and `0x03` for direction rather than match exact bytes.

### Capture artifacts to be aware of

yepher's `serialDump.go` starts a new line on **every** `0x55` byte, so any height
whose low byte is `0x55` gets split (`… A5` / `55 12 04` → really `A5 55 12 04`,
height 0x1255). The lone `55 AA` lines near the start of each file are
unexplained and may be another split or a real short frame. A length-aware
parser (sync on `55 AA`, then take exactly 4 more bytes) avoids this.

## 4. Handset → box: command frames

Frames are 5 bytes. The opcode is repeated three times with no checksum:

```
55 AA  OP OP OP
```

### Opcode table

| Action | Opcode | Source / confidence |
|---|---|---|
| Wake (sent first if handset was asleep) | `F0` | yepher + Ginxo [confirmed] |
| **Up — pressed/held** | **`E1`** | Ginxo sniffed; **confirmed on our unit (capture 17)** |
| **Down — pressed/held** | **`E2`** | Ginxo + yepher [confirmed] |
| **No button / release (stop)** | **`E3`** | Ginxo + yepher (as "down release") [confirmed] |
| Go to preset 1 | `D1` | [confirmed, capture 09] |
| Go to preset 2 | `D2` | [confirmed, capture 09] |
| Go to preset 3 | `D3` | [confirmed, capture 09] |
| Go to preset 4 | `D7` (not D4!) | [confirmed, captures 09/10] |
| Save preset 1–4 (M, then the number) | `C1` `C2` `C3` `C4` | [confirmed, capture 11]. M itself sends nothing. |
| Display sleep | `55 FC` (2 bytes) | [confirmed, many captures] |
| Handset hello (power-up / plug-in) | `AB` ×21 | [confirmed, captures 03/15] |

**[conflict] Up.** yepher's README table lists Up press = `E3` and Up release = `E1`,
which collides with "Down release = `E3`". Ginxo, who sniffed the handset's TX
line directly, reports Up = `E1` and release = `E3` for both. Ginxo's version is
self-consistent and fits a bit pattern: `E3` = `1110 0011` with both low bits set
as "nothing pressed", `E1` clears bit 1 and `E2` clears bit 0, i.e. **active-low
button bits**. yepher's ESP32 `main.c` uses the wrong table and sends `E3` for
"up press", which would do nothing. (yepher notes the ESP32 code is an
untested Cursor re-creation.) Ginxo's final ESPHome config swaps `E1`/`E2`
because their lift is ceiling-mounted and inverted.

`D7` for preset 4, versus `C4` for save-4, suggests preset recall is also a
bitfield rather than an index. To be checked against a full button sweep.

### Behaviour notes

- **Wake first.** The handset sleeps about **11.6 s** after the later of its
  last key press and the end of any lift motion (`55 FC`). Its next press only
  sends `F0` and wakes the display; the user must press again. [confirmed, §4c]
  The box doesn't need `F0`: it obeys an ESP's `E1`/`E2`/`Dx` directly. [confirmed, §4d]
- **Latching, not dead-man.** The handset sends **one** `E1`/`E2` on press and
  **one** `E3` on release, with no repeats while held. The box keeps moving
  until `E3` or a limit. **It has no command timeout:** with the handset
  unplugged mid-move it ran on to the top limit. [confirmed, capture 15; safety-relevant, §4c]
- **Presets are one-shot.** A single `Dx` frame runs the lift to the stored
  height. An arrow tap during the run overrides it (§4c). [confirmed]

## 4b. First captures on our unit (2026-11-26) [confirmed: captures/]

The rig used for every capture below. The box's RJ45 goes by patch cable to
breakout A; A splits to breakout B (handset plugged in, so the bus runs
normally) and to the logic analyzer. Pinout and analyzer channels:
[CAPTURE_PLAN.md §1](CAPTURE_PLAN.md).

![Test rig used for the captures](img/test-rig-setup.jpg)

Captures 01, 16 and 03 are in `captures/`. Decode them with
`python3 tools/decode_capture.py FILE | python3 tools/changes.py`.

**Direction: the box transmits on pin 4, and the handset on pin 2.**
- All status/heartbeat frames arrive on pin 4; all button frames on pin 2.
- This matches the handset board's labels read from the handset MCU's side
  (pin 4 = handset `RxD`).
- It contradicts yepher's ESP32 wiring and my "traces cross" inference.
- It also explains why pin 4 measured 4.74 V on a DMM: it carries constant traffic.

**Frame timing.** The box sends a frame every **74.6 ms** (about 13.4/s), even
with the handset display asleep, in the pattern 10× height frame, 1× heartbeat
(`9x 00 00`).

**Button behaviour.**
- The handset sends **one** `55 AA E2 E2 E2` on pressing Down and **one**
  `55 AA E3 E3 E3` on release, 36 s later. It does **not** repeat while held.
- The box latches the motion until `E3`.
- The `E2` / `E3` codes match Ginxo's table.
- An odd single `00` byte appears on pin 8 a few ms after each press.

**Boot sequence (capture 03).** At power-on:
- The handset sends `55 AA AB AB AB` 21 times back-to-back. **New opcode `AB`**,
  probably a handset "hello".
- The box replies 6 times with `55 AA DC 00 09 80`. **New frame type `DC`.** Its
  payload `00 09` might be a model, version or config value.
- The box then streams normally.

**Status flags (SS byte), a new reading.**

| SS | When | Meaning (hypothesis) |
|---|---|---|
| `00` | yepher, stopped | normal, idle |
| `04` | yepher moving; ours during the reset attempt | motor running |
| `80` | ours after boot, display "rSt" | position lost / reset needed |
| `84` | ours, ~1 s after pressing Down in rSt | reset drive running |
| `A0` | ours after that ~1 s, display "Er1" | `0x20` = error 1: no motion seen from the column's sensor |

**TT byte, refined.**
- The low 2 bits are the last direction: `00` none, `01` down, `10` up.
- Bit 2 (`0x04`) is always set.
- Bit 3 (`0x08`) is **set on our unit** (`AC`/`AD`, `9C`/`9D`). That matches
  Ginxo's `AD`/`AE`, but not yepher's `A5`/`A6`. It could be a hardware variant,
  or it could be tied to the reset state; recheck once the lift is homed.

**Height while in rSt/Er1.** Stuck at 3212 (73.0 cm), yepher's bottom value.
The box seems to assume the bottom until homed.

**RF remote while in Er1.** It produced no bus change and no motion.

**Up is `E1` [confirmed, capture 17].**
- The handset sends one `55 AA E1 E1 E1` on press and one `E3` on release.
- This settles the conflict in §4: Ginxo is right, yepher's table is wrong.

**In rSt (SS `80`), the box ignores `E1`.** It shows no moving flag and no
direction change. Both the wired and RF Up were tried. Only the Down reset is
accepted in this state.

**Pins 1 and 8 are parallel Up/Down button lines [confirmed, captures 03/13/16/17].**

While a button is held, the handset pulls a box-pulled-up line **low for the
whole hold**, and it sends the serial frame at the same moment:

| Button | Serial (pin 2) | Line held low | Evidence |
|---|---|---|---|
| Up | `E1` … `E3` | **pin 1** | low 3.67 s (cap 17) and 4.34 s (cap 13), matching E1→E3 |
| Down | `E2` … `E3` | **pin 8** | low 36.1 s (cap 16) and 5.89 s (cap 03), matching E2→E3 |

- This is the Jiecang "HS line" idea.
- The handset's `RxD_3`/`TxD_3` labels are just the MCU pins it repurposes as GPIO.
- Pin 6 is pulled up but stayed high in every press. It only dropped when the
  box lost power.
- Open question: does the box act on the serial frame, the line, or both?
  - If the lines alone work, the ESP32 can drive Up/Down by pulling pin 1/8 low
    through the BSS138 shifter.
  - Presets still need the serial frames.

**The handset suppresses most keys while the box reports Er1.** In a sweep of
1–4, M, M+n, held M and held 1 (capture 13), the handset sent nothing. Only Up
got through (serial + pin 1). Preset and memory opcodes must be captured on a
healthy box.

**Error codes per VEVOR manuals.**
- `Er1`/`Err1` is an M1 motor-channel fault: motor wired wrong, Hall signal
  board disconnected, or a pinched cable. Holding Down for more than 3 s clears
  it back to the reset state.
- Normal reset: hold Down. The column lowers slowly, then rises a few mm near
  the bottom; release once it stops, and "RST" clears.
- Sources:
  - https://images.thdstatic.com/catalog/pdfImages/b2/b224194e-33a8-45c4-a219-1b20946c8057.pdf
  - https://manuals.plus/vevor/shc330-motorized-tv-lift-stroke-length-39-4-in-manual

Our bus data agrees: during the reset drive (SS `84`) the height count never
changed, and after ~1.0 s the box raised `0x20` (Er1). So the box allows about
1 s for Hall pulses to appear.
- On 2026-11-26 the error persisted with all test equipment removed (handset
  directly in the box), so it is not caused by the tap.
- For firmware: this faulty box booted in rSt and needed a Down-hold reset
  before it would move up. **The healthy replacement doesn't:** it kept its height
  through power cuts, both idle and mid-move (§4d). The ESP still refuses to move
  while SS shows `80`.

**Our unit is faulty (diagnosed 2026-11-26).**
- The box behaves identically with the column cable unplugged: rSt at boot,
  then silent Er1 on Down. So it receives no Hall signal from the column.
- The fault has been present since unboxing, so it was not caused by the tap.
- The RF remote did move the column normally before the box first entered
  rSt, so the motor power path works and the Hall feedback path does not.
- Pending a VEVOR warranty replacement, the motion, height and preset
  captures are blocked. Handset-side opcode captures still work.

**Power-cycle signature.** When the box loses power, a single `00` glitch
appears on each line as it drops. On power-up, the `AB`×N / `DC 00 09 80`
exchange repeats every time.

## 4c. Replacement unit: motion, presets and safety (2026-12-01) [confirmed: captures/]

The replacement box worked from the start: no rSt, no Er1. Every capture was
recorded with a **follow-along video**. A full-screen video cued each key press
while sigrok recorded, and one script started both on a shared clock
([CAPTURE_PLAN.md §3](CAPTURE_PLAN.md), `tools/capture_session.py`). So each
capture has a `*.session.json`. `python3 tools/decode_capture.py FILE.sr
--session FILE.session.json` prints the cues in line with the bus frames.

| Capture | What was done |
|---|---|
| `02_no_handset_idle` | Handset unplugged, 30 s idle |
| `01b_idle_handset_asleep` | Handset plugged in and asleep, 40 s idle |
| `04_wake_then_up` | Two Up taps 12 s apart (both turned out to be wakes) |
| `05_hold_up` (+ `_take2`) | Hold Up 3 s twice, then a short tap |
| `06_hold_down` | Hold Down 3 s twice, then a short tap |
| `07_full_travel_up` / `08_full_travel_down` | Full stroke, holding past each limit |
| `11_presets_save` | Presets at ¼, ½, ¾ and the top (M, then the number) |
| `09_presets_run` | Run presets 1 → 2 → 3 → 4 |
| `10_preset_abort` | Preset 4 with a Down tap 8 s in; again with an Up tap |
| `15_dead_man` | Hold Up, unplug the handset mid-move, plug it back in |

**Bus basics.**
- The box streams status **with no handset attached** (02): every 74.5 ms, 10 height
  frames to 1 heartbeat, exactly as with the handset.
- **The TT byte has bit 3 set on this healthy unit too** (`AE`/`AD`, `9E`/`9D`), so
  it's a hardware or firmware variant, not tied to the reset state.
- The low 2 bits are the last direction (`10` up, `01` down).
- SS was only ever `00` (stopped) or `04` (moving).

**Range.** 3212 (bottom) to 7613 (top) counts, identical to yepher's unit:
4401 counts over 100 cm, 44 counts/cm.

**Moving.**

| | Up | Down |
|---|---|---|
| Moving flag after `E1`/`E2` | 0.09 s | 0.09 s |
| First height change | 0.4–0.5 s | 0.4 s |
| Ramp to full speed | ~4 s | ~3 s |
| Full speed | 114–121 counts/s (2.6–2.75 cm/s) | 89–93 counts/s (2.0–2.1 cm/s) |
| Full stroke | **38.3 s** (07), 38.9 s (15) | **50.1 s** (08), 50.5 s (10) |

**Stopping.**
- After `E3` the moving flag clears in **0.5–0.7 s**. The lift coasts **45–70 counts
  (1.0–1.6 cm)** past its height at the moment `E3` was sent.
- The shortest tap (~0.13 s between `E1`/`E2` and `E3`) still moves about 44 counts
  (1 cm) over 1.6–1.8 s, a minimum move.

**Limits.**
- The box stops by itself at 3212 and 7613 while the key is still held, then sits
  there with no error.
- After a `Dx` or `E1`/`E2` run to the end, the final heights were 3212/7613 exactly.

**Presets.**
- **M sends nothing.** Pressing the number afterwards sends a single `C1`–`C4`, and
  the box stores the **current height**. The presets live in the box, not the
  handset.
- `D1`, `D2`, `D3` and `D7` each run the lift to the stored height, with the same
  ramp, and stop **within ±3 counts** (0.07 cm) of it: 4331→4330, 5441→5443,
  6560→6563, 7613→7613.
- This gives a precise box-side "go to" for four heights.
- The handset stays awake for the whole run, and sleeps about 11.6 s after the
  lift stops.

**Aborting a preset (10).** An arrow tap during a preset run overrides it, like a new manual command:
- **Down tap while a preset is moving up:** the box **reverses at once**, from about
  110 counts/s up to moving down. It runs the usual tap-sized move (−44 counts) and stops.
- **Up tap while moving up:** it keeps going for the tap, then stops 0.6 s after
  `E3` (+45 counts).
- Not tested: `E3` alone, with no `E1`/`E2` before it, since the handset never sends
  that. **ESP test 2 must check it before the firmware relies on it.**

**No dead-man timeout (15) [safety].**
- The handset sent `E1`, then was unplugged before it could send `E3`. **The lift
  kept moving for 38.9 s, all the way to the top limit.**
- The box has no timeout on a latched command. It relies entirely on `E3` or a limit.

For the firmware:
- **Every move must end with `E3`, re-sent until the box reports it has
  stopped.** `lift_ctrl` already does this; it also sends `E3` if status frames
  stop arriving.
- **If the ESP resets or hangs mid-move, the lift runs to the end limit.** That's
  bounded, since the box stops itself, but the install should allow for it. Keep the
  firmware's own move watchdog: full stroke is 38/50 s, so the cap is now 65 s
  (`max_move_ms`, was 90 s).
- **Never reverse with a bare opposite command.** The box reverses instantly
  (see above). `lift_ctrl` stops first and waits until stopped.

**Handset reconnect (15).**
- Plugging the handset back in repeats the power-up handshake: `55 AA AB AB AB` ×21
  from the handset, then `55 AA DE 00 09 00` ×6 from the box.
- At boot (capture 03, rSt) the reply was `DC 00 09 80`. So the reply is a frame of
  kind `0xD0`, with the same low-nibble scheme as TT:
  - `0x0C` flags plus the last direction: `10` up after 15's climb, `00` at boot
  - payload `00 09`, perhaps a version
  - the SS byte: `00` normal, `80` rSt
- The ESP probably never needs to send `AB`, since the box streams without it (02).

**Wake and sleep, measured.**
- The handset sends `55 FC` **11.5–12.2 s** after its last key (04, 05, 06).
- When the lift moved, the timer ran from when the motion stopped, about 11.6 s
  after it (07, 09).
- The next press after `55 FC` is only `F0` (wake). The box doesn't react to `F0`.

## 4d. Sending from the ESP32-C6: bus test 2 (2026-12-01) [confirmed: captures/bus-test/]

Setup: the XIAO ESP32C6 runs `firmware/bus-test`, with TX on D8 → shifter → terminal 2,
the line the handset uses. The handset is **unplugged**. `tools/bus_test.py` drives it, and
the logs are in `captures/bus-test/`. Test 1 (listen-only, `firmware/listen-only`) came
first: 61 status and 6 heartbeat frames every 5 s, 74.6 ms apart, with no errors. That is
the same as the logic analyzer.

| Log | Sent | Result |
|---|---|---|
| 01 | `E2`, then `E3` after 1 s, then `E3` repeated every 300 ms | Moved, but **didn't stop**: crept down at ~23 counts/s (~5 mm/s) for ~95 s |
| 02 | one `E3` (repeats cancelled) | Stopped ~2 s later, at 5428 |
| 04 | `E2`, then one `E3` after 1 s | Moving flag set <0.1 s after `E2`; flag cleared 1.07 s after `E3`; coast 47; 75 counts in all |
| 05 | `E1` alone, then nothing for 4 s | Kept rising until the firmware's guard sent `E3` at 4.0 s; stopped 0.70 s later (+344 counts) |
| 05 | `D1` | Ran to 4330 (stored 4331) and stopped by itself |
| 05 | `D3`, then `E3` 3.1 s later | **`E3` alone stops a preset run**: flag clear 0.69 s after it, at 4574 |
| 05 | `D3`, then `D2` | 6563 (stored 6560), then 5440 (stored 5441) |

Findings:
- **The box obeys frames from any sender on pin 2.** No `AB` hello and no `F0` wake are
  needed, and the Up/Down lines (terminals 1 and 8) aren't needed. So test 3 is answered.
- **Send `E3` once, and don't repeat it within ~1.5 s.** The box takes 0.6–1.1 s to clear
  its moving flag after `E3`. A repeat during that time seems to restart the slow-down, so
  repeating it every 300 ms kept the lift creeping instead of stopping. The real handset
  never repeats `E3`, so the captures couldn't show this.
  - `lift_ctrl`'s `release_retry_ms` is now 1500 (was 300), as is the bus-test firmware's.
  - The simulator now restarts its coast on a repeated `E3`, and `ctrl_test` checks that a
    normal stop sends exactly one.
- **`E1`/`E2` latch** with an ESP sender too, so the firmware must always end a move with
  `E3`. The guard is a safety net.
- **Presets work from the ESP,** within ±3 counts. They give the firmware an exact box-side
  "go to" for four stored heights.

**Apple Home on the real lift (lift-matter, UART transport).** Logs: `captures/bus-test/06_home_first_moves.log`
`07_home_limits.log` and `08_home_reversal.log`.

| Home target | Target height | Landed | Off by |
|---|---|---|---|
| 53 % | 5545 | 5541 | −4 |
| 65 % | 6073 | 6083 | +10 |
| 58 % | 5765 | 5764 | −1 |
| 76 % | 6557 | 6565 | +8 |
| 60 % | 5853 | 5854 | +1 |
| 100 % | 7613 | 7613 | 0 (box stopped at its limit, after 17.9 s from 60 %) |
| 0 % | 3212 | 3212 | 0 (box stopped at its limit, after 52.3 s from the top) |
| 100 %, then 10 % at 5843 | 3652 | 3653 | +1 (reversal: `E3` at 5843, stopped at 5900, `E2` 0.82 s after the `E3`) |

- Every move ended with a **single** `E3`.
- **Reversal is safe:** the controller sends `E3`, waits for the box's moving flag to
  clear plus 250 ms of settle, then sends the opposite command. It never sends a bare
  reversal. Log: `08_home_reversal.log`.
- Dragging the Home slider sends a stream of targets, up to six in one move. The
  controller follows them without sending another `E1`/`E2`.
- Up moves land about 9 counts high. Up coasts slightly more than the 55 used, and
  down slightly less. Not worth separate settings at about 2 mm.

**Power cuts (healthy unit; lift-matter logging box events).** Log: `captures/bus-test/09_power_cut.log`.

| Test | What happened |
|---|---|
| A: cut while idle at 4098, 10 s off | On power-up the box sent `55 AA DC 00 09 00` by itself (no handset, no hello), then status at 4098, SS `00`. The next Home move (30 %) worked. |
| B: cut while rising, at ~5203 | The controller saw frames stop and sent `E3` 0.4 s later, then every 1.5 s into the dead box. After power-up the box reported 5200, SS `00`, and the move ended as "no status frames". The next Home move (50 %) worked. |

- **No rSt either way.** The box keeps its height across a power cut, even mid-move.
  So rSt (§4b) looks tied to a lost position (the faulty unit's Hall fault), not to power loss.
- The `DC 00 09 SS` reply is sent at every power-up, with or without a handset. Its SS
  byte gives the box's state straight away.
- No rSt recovery is built. The firmware refuses moves in rSt, and resetting needs the
  handset (hold ▼). This hasn't been seen on the healthy unit.

**Duty cycle (motor protection).** Log: `captures/bus-test/10_duty_cycle.log`.
- VEVOR's TV-lift manual (model DT680-A) warns that actuators "cannot work all the time
  without stopping" but gives no figure. Comparable lifts (Progressive Automations TY-05)
  specify **10 %: 2 min on, 18 min off**. No thermal cutoff in the box has been seen.
- `lift_ctrl` now counts motor time against a **120 s allowance**, which refills over
  18 min of rest (menuconfig → *Motor duty cycle*).
  - A move, or a new target mid-move, is refused if its estimated run time won't fit.
    Estimates use 114/88 counts/s plus 1.5 s.
  - A running move is never cut short.
  - The allowance is saved to flash after each move and once a minute while resting
    (60 s of rest took it from 117 s to 110 s across a reboot). Time powered off isn't credited.
- On the lift: 100 %, 0 %, 100 % used 114 s. The next 0 % was refused: "115 s of 120 s
  used, try again in 422 s". Home's slider snapped back. After a reboot the allowance
  came back at 117 s.

**A Release sent too soon after Up/Down is ignored.**
- A 99 % nudge from 100 % made the controller send `E2`, then `E3` 20 ms later, because
  the target was within the coast distance.
- The box ignored that `E3` and ran on until the retry 1.5 s later, ending 62 counts low.
- `lift_ctrl` now holds normal releases (arrived, stop, reversal) until the box reports
  its moving flag, about 90 ms after `E1`/`E2`. Safety releases are not delayed.
- The simulator models this (`start_ack_ms`). In `ctrl_test`, a 40-count request now
  moves 54 counts with one `E3`, against 152 counts and two `E3` without the fix.

## 5. Prior implementations

| Who | Approach | Status |
|---|---|---|
| yepher (`esp32/main/main.c`) | ESP-IDF, man-in-the-middle proxy between handset and box, HTTP UI | Self-described as an untested AI re-creation. Uses the wrong Up opcode. Uses GPIO 9/10 on an ESP32-WROOM, which are wired to the SPI flash on most modules and will typically crash the board. Doesn't repeat held commands. |
| Ginxo (issue #1) | ESPHome on ESP32-C3, replaces handset, HA cover entity, parses height | Working for them. Uses fixed time delays rather than closing the loop on height. Has inverted ceiling-lift semantics. |
| LeeDr (issue #3) | ESP8266 GPIOs pulling handset **button pads** to GND, plus ACS712 TV-current sense and IR receiver | Working. Keeps the handset in circuit. |
| WBoweIII (issue #2) | Broadlink RM4 Pro learns 433 MHz up/down/stop → Hubitat | Working, no presets. |
| cous (HA forum, via yepher) | Serial at 9600 on pins 2/4, handset removed | Reported working incl. presets; never sends `F0`. |

## 6. External research (beyond the yepher repo)

### 6.1 VEVOR-specific: one more independent source

Apart from yepher's repo, the only independent data on the VEVOR TV lift is the
Home Assistant forum thread
[Brand new to Home Assistant](https://community.home-assistant.io/t/brand-new-to-home-assistant/367252).
There, **cous** replicated yepher's notes on his own lift (Feb 2022) and reported:

- "pins 2 and 4 … at 9600 baud".
- The button frames work, and the height "streams back continuously from the driver".
- He **removed the wired handset entirely** and runs the box from a
  microcontroller alone. So the box needs no handset handshake, and it streams
  status with no handset attached.
- "I don't use the 0xF0 command for anything." The wake frame is a
  handset-display concern, not something the box requires.
- Byte 3 is `0xA5` and byte 6 is `0x04`/`0x00` for moving/stopped. This agrees
  with yepher. cous calls the height "millimetres", but 7613 ≠ 1730 mm, so that
  is loose wording. raw/44 = cm matches the display.

Nothing else turned up: no GitHub repo, gist, Reddit, Hackaday, EEVblog or
YouTube write-up. GitHub "vevor + esp32" hits are all diesel heaters, a
different product and protocol.

### 6.2 The `55 AA` framing appears to be unique

No other published lift or desk protocol uses `55 AA` + tripled opcode + no
checksum. Comparison:

| Family | Pins (TX/GND/RX/5V) | Baud | Frame | Checksum |
|---|---|---|---|---|
| **VEVOR TV lift** | 2 / 3 / 4 / 5 | 9600 | `55 AA op op op` cmd; `55 AA tt ll hh ss` status | none (tripled opcode) |
| Jiecang / Jarvis / Uplift ([phord/Jarvis](https://github.com/phord/Jarvis)) | 2 / 3 / 4 / 5 **(identical)** | 9600 | `F1 F1 cmd len … sum 7E` / `F2 F2 …` | 8-bit sum |
| Loctek / Flexispot ([iMicknl/LoctekMotion_IoT](https://github.com/iMicknl/LoctekMotion_IoT)) | 6 / 7 / 5 / 8 + pin 4 wake | 9600 | `9B len type … crc crc 9D`; height as 7-seg patterns | CRC16-Modbus |
| Kaidi ([xvzf/kaidi-desk-controller-protocol](https://github.com/xvzf/kaidi-desk-controller-protocol)) | — | 9600 | `68 01 … sum 16` | sum |
| Touchstone / Shenghua TV lifts ([PDF](https://ftp.touchstonehomeproducts.com/documents/support/Lifts/Shenghua%20TV%20Lifts/RS232%20Controls%20-%20ValueLine%20PRO%20TV%20Lift.pdf)) | RS-232 on RJ45 | 1200 | ASCII `UP` / `DN` | none |
| Speaka ceiling mount ([blog](https://blog.cuas.at/ingmarsretro/2025/02/21/motorized-tv-ceiling-mount-control-via-home-assistant/?lang=en)) | internal RF→MCU | 9600 | `AA 06 04 25 03 D5 … 55` (10 bytes) | sum? |
| Linak / IKEA | — | — | 12 V single-wire LIN, not UART | — |

**Takeaway:** VEVOR uses the common Jiecang-style RJ45 physical layer (pins,
5 V supply, 9600 baud) but its own framing. The box is probably from a different
OEM that reuses the convention.

**Lead:** Jiecang puts parallel button lines (HS0–HS3) on pins 1, 6, 7 and 8.
yepher's `RxD_3`/`TxD_3` sit on pins 1 and 8. Probe them. They may be
"dumb" button inputs on the box, which would give a fallback control path.

**Design idea borrowed from Jiecang:** Jiecang supports "go to height"
(`1B` + mm). Nobody has found anything like that on VEVOR. If it doesn't exist,
arbitrary-percentage moves must be closed-loop: hold up/down while watching
height, then release.

### 6.3 RF remote

- yepher identified an EV1527 encoder and "433 MHz AM". The Broadlink user in
  issue #2 learned it at 433.92 MHz. [confirmed]
- A different VEVOR product (a projector screen) uses **315 MHz**
  ([HA thread](https://community.home-assistant.io/t/vevor-projection-screen-radio-control/1013406)).
  VEVOR is not consistent across products. Check your own remote's FCC ID or crystal.
- RF can't do presets, so it is not the primary path. It remains a fallback that
  needs no wiring. **Our build doesn't use RF at all** (decision 2026-11-26).

### 6.4 Apple Home: what exists

- No public project puts a TV lift directly into HomeKit. Every VEVOR
  integration so far goes ESPHome → Home Assistant → (HomeKit Bridge).
- **HomeSpan** is a native HAP library for ESP32 Arduino that supports the C6.
  - It has a `WindowCovering` service. See
    [HomeSpan/SomfyPlus](https://github.com/HomeSpan/SomfyPlus) for a position-slider example.
  - A desk has been done this way:
    [ap539813/Heigh-adjustable-desk-automation-using-apple-home](https://github.com/ap539813/Heigh-adjustable-desk-automation-using-apple-home).
  - HAP over Wi-Fi only, no Matter.
- **Espressif HomeKit ADK**:
  [ma-lwa-re/dreamdesk](https://github.com/ma-lwa-re/dreamdesk) drives an IKEA/Logicdata
  desk natively.
- **Matter** via esp-matter or Arduino-ESP32's
  [Matter Window Covering endpoint](https://docs.espressif.com/projects/arduino-esp32/en/latest/matter/ep_window_covering.html)
  runs on the C6 over Wi-Fi **or Thread**. Apple Home supports Matter window
  coverings natively.
- HAP-ESPHome is alpha and has no cover support, so it doesn't fit.

### 6.5 Pitfalls collected from related projects

- **5 V UART into a 3.3 V ESP32** is the most common way people damage boards.
  Measure first (see §2).
- **Back-feeding:** Don't plug in USB while the dev board is powered from the
  lift's +5 V pin, unless the board has a VIN diode
  ([itspriddle](https://github.com/itspriddle/uplift-desk-esphome)).
- *(Not applicable here: our ESP replaces the handset outright.)*
  **MITM breaks the handset** unless firmware bridges both directions
  ([Loctek#34](https://github.com/iMicknl/LoctekMotion_IoT/issues/34)).
  Alternatively, share the bus. That requires knowing whether the box tolerates
  two talkers.
- **Range errors:** Jiecang boxes driven past their limits throw "ASr"/reset
  errors that need a power cycle
  ([Desky thread](https://community.home-assistant.io/t/desky-standing-desk-esphome-works-with-desky-uplift-jiecang-assmann-others/383790)).
  Mitigations:
  - Clamp targets to the observed range.
  - Always end a move with a release frame.
  - Add a firmware watchdog that stops any move after N seconds (full travel
    plus margin).

## 7. Open questions our captures must answer

1. ~~Idle voltage on each pin~~ **Answered:** 5 V logic. See §2. Still open: the current available on pin 5.
2. ~~Direction of pins 2 and 4~~ **Answered:** box → pin 4, handset → pin 2 (§4b). Pins 1/8: see 12.
3. ~~Status frame period~~ **Answered:** 74.5 ms, and the box streams with no handset attached (§4c, capture 02).
4. ~~Handset byte stream~~ **Answered** (§4, §4c): one frame on press and one `E3` on release, no
   repeats; `F0` wake; M sends nothing, then `C1`–`C4`; `55 FC` after ~11.6 s; `AB` hello.
5. ~~`TT` values~~ **Answered:** `AE`/`AD` and `9E`/`9D` on our healthy unit (§4c).
6. ~~Dead-man~~ **Answered:** there is no timeout. The box runs to the limit without `E3` (§4c, capture 15).
7. ~~Preset abort~~ **Answered:** an arrow tap overrides a preset run (§4c), and `E3` alone
   stops one (§4d).
8. ~~`F0` before commands~~ **Answered:** not needed. The box obeys an ESP sender directly,
   with no hello and no wake (§4d).
9. ~~Handset/ESP bus sharing vs MITM~~ **Not needed (decision 2026-11-26):**
   the ESP32-C6 replaces the handset as the only controller; the handset and RF
   remote won't be used in the final install.
10. What the box sends when the RF remote is used (does the height stream reflect it?).
    Not pursued: the RF remote won't be used.
11. **Partly answered:** the power-on/plug-in handshake is `AB` ×21, then a `Dx 00 09 SS` reply (§4b, §4c).
    Limits stop cleanly with no error. Overcurrent and obstruction codes are not seen yet.
12. ~~Pins 1/8~~ **Answered:** Up/Down lines held low by the handset (§4b).
    The serial frame alone is enough (§4d), so the ESP doesn't drive them.
    Still open: what is pin 6 for? Is pin 7 ground or open?
13. Whether a "go to height" command exists. Look for any opcode outside `C*`/`D*`/`E*`/`F0` in a full sweep.
