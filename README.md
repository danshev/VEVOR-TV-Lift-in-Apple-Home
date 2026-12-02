# VEVOR TV Lift in Apple Home

Put a **VEVOR motorized TV lift** in **Apple Home** as a native Matter accessory over
Thread. There's no Homebridge, no Home Assistant and no cloud. A **Seeed XIAO ESP32C6**
takes the handset's place on the lift's RJ45 handset port.

- **100 % in Apple Home = TV fully raised**, 0 % = fully lowered. You get a position
  slider, up/down/stop, Siri and automations.
- **Moves land within about 2 mm** of the target. 0 % and 100 % stop at the lift's own limits.
- The handset's RJ45 protocol is fully documented from logic-analyzer captures, which are
  included as evidence.

> [!WARNING]
> **The lift's motor isn't rated to run continuously.** Treat it as a **10 % duty cycle**:
> about 2 minutes of running, then 18 minutes of rest. The firmware enforces this and
> **refuses** a move that won't fit: the lift doesn't move, and Home's slider jumps back.
> If the lift suddenly ignores Home, check the log for the duty-cycle message. See the
> [firmware README](firmware/lift-matter/README.md) for how.

> [!CAUTION]
> The lift's control box **latches** Up/Down and has **no timeout**. Once started, it runs
> until it gets a Release or reaches a limit. The firmware always sends Release and has
> several safety stops, but if the ESP32 loses power mid-move the lift runs to its end
> stop. Keep the area clear, and keep the **handset unplugged**: it shares the command line.

## Status

Working on our lift (2026-12-01): slider moves, full raise and lower, reversal mid-move,
power cuts and the duty-cycle limit, all tested from Apple Home. It runs on Matter's
public **development credentials**, so Home says "Uncertified Accessory" (choose *Add
Anyway*).

## What you need

| Part | Notes |
|---|---|
| VEVOR motorized TV lift with an RJ45 wired handset | Ours: 73.0–173.0 cm, 100 cm stroke |
| Seeed Studio XIAO ESP32C6 | Matter over Thread |
| 4-channel BSS138 level shifter | The lift's bus is 5 V; the ESP32 is 3.3 V |
| RJ45 screw-terminal breakout (or a cut RJ45 cable) | To reach the handset port's pins |
| Apple TV 4K or HomePod (mini) | Home hub and Thread border router |
| 5 V USB power for the XIAO | A phone charger or powered hub |

**Wiring** ([diagram](notes/img/esp-wiring.svg)):

| Lift RJ45 terminal | Shifter | XIAO |
|---|---|---|
| 4 (box → handset status) | HV2 ↔ LV2 | D9 (GPIO20), UART RX |
| 2 (handset → box commands) | HV3 ↔ LV3 | D8 (GPIO19), UART TX |
| 5 (+5 V) | HV | — |
| — | LV | 3V3 |
| 3 (GND) | GND | GND |

## Quick start

```bash
tools/setup_toolchain.sh               # ESP-IDF v6.0.2 + esp-matter release/v1.6.1 (once)
source tools/esp-env.sh
cd firmware/lift-matter
idf.py set-target esp32c6
idf.py menuconfig                      # VEVOR lift I/O -> UART to the real box
idf.py build
idf.py -p /dev/cu.usbmodemXXXX erase-flash flash monitor
```

Then add it in Apple Home with code **3497-011-2332**. Full details are in the
[firmware README](firmware/lift-matter/README.md): calibration, duty cycle,
troubleshooting, and Thread pairing pitfalls.

## The protocol in brief

9600 8N1, 5 V logic. Full write-up: [notes/RESEARCH.md](notes/RESEARCH.md).

- **Box → handset (pin 4),** every 74.5 ms: `55 AA TT LL HH SS`, with the height as a
  little-endian count, 44 counts per cm. `SS` 0x04 = moving, 0x80 = reset needed (rSt),
  0x20 = error.
- **Handset → box (pin 2):** `55 AA op op op`.

| Opcode | Meaning |
|---|---|
| `E1` / `E2` | Up / Down (latching) |
| `E3` | Release (stop): send once; repeats within ~1.5 s keep it creeping |
| `D1` `D2` `D3` `D7` | Run to preset 1–4 |
| `C1`–`C4` | Save preset 1–4 |

The box obeys these from any sender, with no wake or hello first.

## How it was worked out

![The capture rig: a logic analyzer tapping two RJ45 breakouts between the lift's control box and its handset](notes/img/test-rig-setup.jpg)

- A logic analyzer (sigrok) on an RJ45 breakout recorded the handset bus while each button
  was pressed. Follow-along videos kept a shared timeline between the person pressing and
  the decoder ([capture plan](notes/CAPTURE_PLAN.md), [tools](tools/)).
- Then an ESP32 listened, and then sent commands itself, with the handset unplugged.
- Raw captures (`captures/*.sr`, open in PulseView), their cue timelines
  (`*.session.json`) and the ESP32 test logs (`captures/bus-test/`) are all in the repo.

## Repository layout

| Path | What's there |
|---|---|
| [`firmware/lift-matter/`](firmware/lift-matter/) | The Matter accessory firmware |
| [`firmware/components/vevor_lift/`](firmware/components/vevor_lift/) | Protocol parser, go-to-height controller and simulated lift, with desktop tests |
| [`firmware/components/vevor_lift_io/`](firmware/components/vevor_lift_io/) | Transport (UART or simulator) and calibration settings |
| [`firmware/listen-only/`](firmware/listen-only/), [`firmware/bus-test/`](firmware/bus-test/) | Test firmwares used while reverse-engineering |
| [`notes/`](notes/) | Research notes, capture plan, wiring diagrams |
| [`captures/`](captures/) | Raw logic-analyzer captures and ESP32 test logs |
| [`tools/`](tools/) | Capture decoder, capture/follow-along tooling, bus-test driver |

## Credits

Builds on [yepher/vevor_tv_lift_control](https://github.com/yepher/vevor_tv_lift_control),
whose protocol notes were the starting point. Every claim here was re-checked against our
own captures.

Not affiliated with or endorsed by VEVOR. Use at your own risk.

## License

[MIT](LICENSE)
