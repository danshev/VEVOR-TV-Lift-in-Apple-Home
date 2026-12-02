# Capture Plan — VEVOR lift bus, logic analyzer

> An easier-to-read version with the pictures alongside the steps is in
> [capture-plan.html](capture-plan.html). Open it in a browser.

> **Status (2026-12-01): §3 captures done on the replacement lift.** It works
> normally (the first unit was faulty: Er1, no Hall signal; RESEARCH.md §4b).
> - Captured: 02, 01b, 04, 05 (+ take 2), 06, 07, 08, 11, 09, 10 and 15, each with
>   a follow-along video and a `.session.json`.
> - Skipped: 12, since sleep was already measured, and 14 (RF remote, not needed).
> - Results: RESEARCH.md §4c.
>
> **ESP tests (2026-12-01): 1, 2 and 3 done** (RESEARCH.md §4d).
> - Test 1, listen-only: clean frames through the level shifter.
> - Test 2, send: `E1`/`E2`/`E3` and presets `D1`–`D3` work from the XIAO, with no
>   hello or `F0`. `E3` must be sent once: repeating it every 300 ms kept the lift
>   creeping.
> - Test 3: answered by test 2. The serial frame alone is enough, so the Up/Down
>   lines are not needed.
>
> - **Apple Home drives the real lift** through `firmware/lift-matter` with the UART
>   transport: within 10 counts of each target, and clean stops at 0 % and 100 %.
>
> Next: test 4 (fuzz) is optional. Power cuts: the box
> keeps its height, with no rSt (RESEARCH §4d). Still open: real device credentials.
>
> **Apple Home side (2026-11-26): working with a simulated lift.**
> `firmware/lift-matter/` is a Matter Window Covering over Thread. It is paired
> into Apple Home and tested at 45 %, full raise and full lower. The XIAO now
> runs this firmware; the listen-only firmware can be re-flashed for test 1. See
> `firmware/lift-matter/README.md`, including the Thread pairing troubleshooting.

Goal: answer every open question in [RESEARCH.md §7](RESEARCH.md#7-open-questions-our-captures-must-answer)
with timestamped captures. Raw `.sr` files and decoded logs go into the new repo
as evidence.

## The test rig

![The test rig: control box → patch cable → breakout A, which splits to breakout B (wired handset) and to the logic analyzer](img/test-rig-setup.jpg)

The control box (centre) feeds the white patch cable into breakout A (top).
Breakout A splits two ways: one ribbon runs to breakout B (middle), whose RJ45
takes the wired handset; the other runs to the logic analyzer (left). Power
brick and RF remote on the right. Photo 2026-11-26.

## 0. Safety first (5 minutes, multimeter only)

**Terminal convention.** The breakouts are unnumbered. Hold them as in the
photo: RJ45 on top, screws facing you. Terminal **1 is far left (black wire)**
and **8 is far right (orange)**:

| Terminal | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
|---|---|---|---|---|---|---|---|---|
| Wire | black | white | gray | purple | blue | green | yellow | orange |
| Role (measured) | Up line | handset→box | GND | box→handset | +5 V | pull-up | 0 V | Down line |

**Setup:** box RJ45 → white patch cable → breakout A → ribbon → breakout B,
whose empty RJ45 takes the handset. Breakout A also has a second, loose ribbon
for the analyzer. For this step, leave the handset unplugged and spread the
loose ribbon ends apart so they can't touch. Plug the lift into the wall.

![How to connect the meter](img/meter-setup.svg)

![Numbering check and how to read the results](img/meter-readings.svg)

Set the meter to DC volts. Black probe on terminal 3 (gray). Red probe on each
of the others, starting with terminal 5 (blue):

- If terminal 5 reads about 5 V, the numbering matches the RJ45 pins.
- If terminal 5 reads about 0 V, try black on 6 (green) and red on 4 (purple).
  If that reads 5 V, the breakout is mirrored: terminal N = RJ45 pin 9 − N.

| Terminal | Expect | Record |
|---|---|---|
| 5 (blue) | +5 V | ____ V |
| 2 (white) | idle-high UART (3.3 V or 5 V?) | ____ V |
| 4 (purple) | idle-high or floating | ____ V |
| 1 (black), 8 (orange) | ? (2nd UART or button pull-ups) | ____ / ____ V |
| 6 (green), 7 (yellow) | NC per yepher | ____ / ____ V |

**Results (2026-11-26):**

| Terminal | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
|---|---|---|---|---|---|---|---|---|
| Volts | 5.02 | 4.99 | GND | 4.74 | 5.02 | 5.02 | 0 | 5.02 |

- Numbering confirmed: terminal N = RJ45 pin N, not mirrored.
- The bus is 5 V logic: safe for the analyzer. The ESP32-C6 needs a level shifter.
- Pins 1, 6 and 8 are pulled up to 5 V on the box side. Don't ground them; they
  may be button inputs. See RESEARCH.md §2.

If **any** pin reads above 5.5 V, stop. Some lift boxes put 12 V on RJ45 pins.
The logic analyzer tolerates 5 V (CY7C68013A I/O is 5 V tolerant). The
**ESP32-C6 does not**, so these readings decide whether it needs a divider.

## 1. Hardware setup: tap the bus without breaking it

The two-breakout setup is already an inline tap:

- Breakout A's terminals each carry two ribbons. One goes terminal-for-terminal
  to breakout B; the handset plugs into B's empty RJ45 and keeps working.
- Both breakouts are the same model, so jack pin N on A reaches jack pin N on B.
- Captures 02 and 03 need the handset unplugged from B; all the others need it
  plugged in.

![Analyzer wiring](img/analyzer-wiring.svg)

The analyzer clips onto A's **loose** ribbon. Rule: **terminal N → CH(N−1)**.
The analyzer's 2×5 header reads CH0/CH1, CH2/CH3, CH4/CH5, CH6/CH7, GND/GND,
and its CH numbers equal sigrok's `D` numbers.

| Analyzer pin | sigrok | Loose wire (terminal) | Signal |
|---|---|---|---|
| CH0 | D0 | black (1) | **Up button line** (low while held) |
| CH1 | D1 | white (2) | **handset → box** (confirmed) |
| CH2 | D2 | — | empty |
| CH3 | D3 | purple (4) | **box → handset** (confirmed) |
| CH4 | D4 | — | empty |
| CH5 | D5 | green (6) | pulled up |
| CH6 | D6 | yellow (7) | 0 V (GND or open) |
| CH7 | D7 | orange (8) | `TxD_3` / pulled up |
| GND (either) | — | gray (3) | ground |

**Blue (terminal 5, +5 V): connect nothing and tape the loose end.**

Diagrams and the HTML page are generated: edit `notes/src/` and run
`python3 notes/src/build_html.py`.

## 2. Software

Saleae's Logic 2 refuses clone analyzers, so use sigrok. The HiLetgo
analyzer is an `fx2lafw` device.

```bash
brew install sigrok-cli
```

PulseView, the sigrok GUI, ships as a macOS DMG on sigrok.org. It is useful for
eyeballing, but `sigrok-cli` is what makes captures repeatable and scriptable.

Example capture at 1 MHz (about 104 samples per bit at 9600 baud):

```bash
sigrok-cli -d fx2lafw --config samplerate=1M --channels D0,D1,D3,D5,D6,D7 --time 30s -o captures/01_idle.sr
```

Decode both directions with timestamps:

```bash
sigrok-cli -i captures/01_idle.sr -P uart:rx=D1:baudrate=9600 -P uart:rx=D3:baudrate=9600 -A uart=rx-data --protocol-decoder-samplenum
```

Or use [`tools/decode_capture.py`](../tools/decode_capture.py), which runs
sigrok's UART decoder on each line and groups bytes into frames by idle gap. It
then classifies every frame against the known protocol and prints a timeline
plus a summary. The summary covers:

- frame interval and the TT bytes seen
- height range and up/down speed
- every command, with its repeat cadence
- any frame that doesn't match the known protocol

```bash
python3 tools/decode_capture.py captures/05_hold_up.sr --hide-repeats
```

By default it decodes pins 2 and 4 plus the unknown pins 1, 6, 7 and 8;
`--no-extra` limits it to pins 2 and 4, and
`--csv out.csv` writes all frames to a CSV file. The script has been tested on
synthetic captures, including a height whose low byte is `0x55`.

## 3. Capture matrix

One file per scenario. Say the action aloud or keep a written log of the time
you pressed each button, so captures can be lined up later.

| # | Scenario | Answers |
|---|---|---|
| 01 | Idle 30 s, handset asleep | frame period, `9x` heartbeat ratio, TT byte on our unit (A5 or AD?) |
| 02 | Unplug handset, idle 30 s (tap box side only) | does the box stream with no handset? |
| 03 | Power-cycle the box while capturing | boot frames, any handshake |
| 04 | Handset asleep → press Up once (wake) → press Up again briefly | `F0`, wake timing, first command |
| 05 | Hold Up 3 s, release | Up opcode (E1 vs E3), repeat cadence, release frame |
| 06 | Hold Down 3 s, release | Down opcode, repeat cadence, release |
| 07 | Full travel: hold Up bottom→top | speed (counts/s), limit behaviour at top |
| 08 | Full travel: hold Down top→bottom | down speed, soft-stop at bottom |
| 09 | Presets 1, 2, 3, 4, each run to completion | D1/D2/D3/D7, preset run profile |
| 10 | Preset 4, then press Down mid-move | which frame aborts a preset |
| 11 | M then 1 (save), repeat for 2–4 | C1–C4, any M frame |
| 12 | Let the display sleep (≥25 s after last press) | `55 FC` sleep frame |
| 13 | Press every other button and combination (Up+Down, M+M, long-press M) | undiscovered opcodes, e.g. settings or reset |
| 14 | *(optional)* Use the **RF remote**: up, down, stop | does the box report RF moves on the bus? Not needed: the RF remote won't be used |
| 15 | Hold Up, then yank the handset cable mid-move | dead-man behaviour (does the box stop by itself?) ⚠️ stand clear |

Capture 15 is a safety test. Do it with the lift mid-travel and nothing near the
mechanism. If the box keeps moving with no frames arriving, firmware has to
guarantee the release frame, and we need a watchdog.

### Running a capture with the follow-along video

Each remaining capture has a full-screen **follow-along video**. It tells you
what to press next, shows the key on a drawing of the handset, counts you in
(3-2-1 beeps), and times each hold. One command starts the recording and the
video together, so the capture's sample clock and the video's **T+ clock**
(top right) are one timeline. Afterwards the decoder labels every bus frame
with the step that was on screen.

![A follow-along card: "HOLD ▲ UP", the Up key ringed on the handset drawing, a 1.5 / 3 s hold timer, the lift gauge, and the T+ clock](img/follow-along-card.jpg)

```bash
python3 tools/capture_session.py --list   # rendered videos; ✓ = already captured
python3 tools/capture_session.py 05       # checklist → Enter → record + play
python3 tools/decode_capture.py captures/05_hold_up.sr --session captures/05_hold_up.session.json --hide-repeats
```

- **Phases.** Every action runs the same way:
  - amber *get ready*: the voice reads the instruction
  - 3-2-1 beeps
  - green *do it* (high tone)
  - red *let go* (two low beeps)
  - grey *hands off*
- **Open-ended steps** ("hold until it stops at the top") show a maximum
  window. Let go about 3 s after the lift stops; don't wait for the beep.
- **Don't pause the video.** If something goes wrong, press Ctrl-C in the
  terminal: the recording is discarded, and the next run starts fresh. A repeat of a
  finished capture is saved as `<id>_take2`.
- **Sync.** `capture_session.py` streams sigrok's raw samples and matches
  ffplay's playback clock against the byte count. That gives the sample index
  of video t = 0 to within about 0.1 s; it's stored in `<id>.session.json`.
  The decoder's last section lists, for each cue, the lag to the first handset
  frame and to the box's first moving frame. A rehearsal without the analyzer:
  `--driver demo --windowed --mute --out-dir /tmp/x`.
- **Two stages.**
  - Stage 1 (02, 01b, 04, 05, 06, 07, 08) uses generous windows.
  - Then decode 07/08 to get the full-stroke time, and render stage 2 (11, 09, 10, 12, 15) to fit it:
    ```bash
    python3 tools/follow_along/render.py --stage 2 --travel-up-s <up> --travel-down-s <down>
    ```
  - Session order: 02 → 01b → 04 → 05 → 06 → 07 → 08, then 11 → 09 → 10 → 12 → 15. Each capture starts where the previous one left the lift.
- **Rendering** (`tools/follow_along/`):
  - `scenarios.py` holds every cue script.
  - `render.py` builds each video: cards via headless Chrome, the clock and timers as subtitles, and voice from ElevenLabs (key file via `ELEVENLABS_KEY_FILE`, phrases cached) or `--voice say`.
  - The videos are regenerable, so they are not committed.

## 4. After the captures: active tests with the ESP32-C6

These run only after §0 says the levels are safe and §3 confirms directions.

**Design decision (2026-11-26): the ESP32-C6 is the only controller.** In the
final install the handset is unplugged and the RF remote is not used. The
handset stays useful only as a reference for the §3 captures, which show the
ESP what to copy. There's no need to share the bus or put the ESP in the middle.

### Board: Seeed Studio XIAO ESP32C6

![XIAO ESP32C6, back side: bottom row VBUS, GND, 3V3, D10, D9, D8, D7](img/xiao-esp32c6-back.jpg)

All four signals sit on the bottom header row, next to 3V3 and GND (the photo
shows the back of the board). Mapping from
[Seeed's pin map](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/).

| XIAO pin | GPIO | Shifter | Lift terminal | Role |
|---|---|---|---|---|
| 3V3 | — | LV | — | low-side reference |
| GND | — | GND | 3 (gray) | common ground |
| D9 | GPIO20 | LV2 ↔ HV2 | 4 (purple) | UART1 RX: box status |
| D8 | GPIO19 | LV3 ↔ HV3 | 2 (white) | UART1 TX: commands to box |
| D7 | GPIO17 | LV4 ↔ HV4 | 1 (black) | Up line, open-drain (only if needed) |
| D10 | GPIO18 | LV1 ↔ HV1 | 8 (orange) | Down line, open-drain (only if needed) |
| — | — | HV | 5 (blue) | high-side reference (+5 V) |

![Wiring: XIAO ESP32C6 → level shifter → breakout B](img/esp-wiring.svg)

The channel order follows the shifter's physical pin order (top row HV4, HV3,
GND, HV, HV2, HV1), which keeps wire crossings to a minimum. Wire the dashed
Up/Down lines only if test 3 shows the box needs them.

Why these pins:
- **D6 (GPIO16) stays unused.** It is UART0 TX, and the chip's ROM prints boot
  messages on it. If it were wired to the box, that text would reach the box at
  every reset.
- The XIAO's USB-C goes to the chip's own USB Serial/JTAG, so the firmware's
  console goes there (`CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG`), not to UART0.
- None of these are strapping pins. Strapping is on GPIO8, 9 (BOOT) and 15
  (user LED). GPIO3 and GPIO14 drive the board's antenna switch.
- **Every line idles inactive.** The shifter's 10 kΩ pull-ups hold all four lines
  high while the ESP resets or is unpowered: TX idle, no button "pressed".
- **Don't feed the lift's +5 V into VBUS while USB is connected.** Seeed says an
  external supply needs a diode, anode at the source and cathode at the 5V pin.

1. **Listen-only:** ESP RX on pin 4 (box→handset) through a BSS138 level shifter (the bus is 5 V).
   Decode height live over USB serial.
2. **Inject with the handset unplugged:** ESP TX → pin 2 (the handset→box line). Run the opcode table:
   E1/E2/E3, D1–D7, and a timeout test.
3. **Button lines:** check whether the box moves on the serial command alone,
   or also needs terminal 1 (Up) / terminal 8 (Down) held low the way the
   handset does. If it does, the ESP drives those lines open-drain through
   shifter channels 3 and 4.
4. **Fuzz** the unknown `C*`/`D*`/`E*` space, one byte at a time, with a hand
   on the power switch. This looks for a go-to-height or settings command.

## 5. Where this is heading: Apple Home without a bridge

Two native options on the ESP32-C6. Neither needs Homebridge or Home Assistant.

| | **Matter** (esp-matter, ESP-IDF) | **HomeSpan** (Arduino, HAP) |
|---|---|---|
| Transport | Wi-Fi **or Thread**; the C6 has an 802.15.4 radio | Wi-Fi only |
| Apple Home tile | Window Covering: open/close/stop + % slider | WindowCovering: same |
| Also works in | Google Home, Alexa, SmartThings, Home Assistant | Apple only |
| Future-proofing | Apple's stated direction; Espressif-maintained | HAP is legacy-but-stable; community library |
| Effort | Higher (ESP-IDF, Matter certs/DAC test creds, bigger binary) | Lower (Arduino sketch, ~200 LOC) |
| Needs a home hub | Yes, for remote access; Thread needs a HomePod mini/Apple TV 4K as border router | Yes, for remote access/automation |

**Decision (2026-11-26): Matter via esp-matter.** Original rationale: It fits "no bridging library" best: one standard
device that Apple Home pairs directly by scanning a QR code. It also leaves the
repo useful to non-Apple users, and running it over Thread is something the C6
is particularly good at.

Mapping to Apple Home semantics:

- Window Covering **lift %**: 0% = closed = TV hidden (down), 100% = open = TV up.
  For ceiling/drop-down mounts like Ginxo's, invert with a build flag.
- Open/Close → hold E1/E2 until the limit (or use presets as the endpoints).
- Stop → E3.
- Go-to-% → closed loop on the streamed height: hold the direction, release at
  target minus overshoot. Overshoot is calibrated from capture 07/08 speeds.
- The four hardware presets are available as extra Matter endpoints (four
  momentary "switches") or simply as Home scenes at fixed percentages.
- Safety: a firmware watchdog caps any single move at full-travel time + 20%, and
  every code path ends a move with E3.
