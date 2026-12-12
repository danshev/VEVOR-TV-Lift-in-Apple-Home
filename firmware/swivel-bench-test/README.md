# Swivel bench-test firmware (Seeed XIAO ESP32C6)

First power-on test of the TV mount's swivel drive: a goBILDA Yellow Jacket
(5203, 50.9:1, 12 V) on the 28:1 worm gearbox, driven by a Pololu DRV8874 carrier
(#4035), with the encoder counted by the ESP32's PCNT. It is a test tool for
milestone M2 of the firmware plan, not the product firmware. The pins match the
final design (firmware-plan.md, section 6), so the same wiring carries over.

The limit switches and 1N5822 diodes are left out. The firmware stops the motor
on its own instead (see "Safety" below).

## What you need

- XIAO ESP32-C6, USB-C cable to the Mac
- Pololu DRV8874 carrier, Yellow Jacket with its encoder cable, worm gearbox
- 12 V 5 A supply (with the panel jack or bare leads)
- Jumper wires; 18-20 AWG for the 12 V and motor runs
- Optional: a 100 uF or larger electrolytic rated 25 V or more

## Wiring (everything unplugged)

![Bench wiring](wiring.svg)

| From | To | Notes |
|---|---|---|
| DRV8874 **SLEEP** | XIAO **D5** | |
| DRV8874 **EN/IN1** | XIAO **D3** | PWM |
| DRV8874 **PH/IN2** | XIAO **D4** | direction |
| DRV8874 **CS** | XIAO **D0** | current sense, about 1.1 V per amp |
| DRV8874 **PMODE** | **GND** | Required. If PMODE floats the chip starts in half-bridge mode and won't drive the motor properly |
| DRV8874 **GND** (either pin; both are joined on the board) | XIAO **GND** | |
| DRV8874 VREF, IMODE, FAULT, VM | nothing | VREF is pulled up to SLEEP on the board. That sets a current limit of about 2.9 A at 3.3 V logic |
| 12 V supply **+** | DRV8874 **VIN** | not VM. VIN has reverse-polarity protection |
| 12 V supply **−** | DRV8874 **GND** (top-left, next to VIN) | this also gives the XIAO and the supply a common ground |
| Motor **red** lead | DRV8874 **OUT1** | 3.5 mm bullets |
| Motor **black** lead | DRV8874 **OUT2** | if it turns the "wrong" way, that's fine for now; the firmware has `set flip 1` |
| Encoder pin 2, **red** (GND) | XIAO **GND** | |
| Encoder pin 1, **black** (VCC) | XIAO **3V3** | Never 12 V. Use 3.3 V, not 5 V, so A and B stay at 3.3 V logic |
| Encoder pin 3, **yellow** (A) | XIAO **D1** | |
| Encoder pin 4, **white** (B) | XIAO **D2** | if A and B are swapped, the firmware tells you, and it's harmless |

**The encoder's colours are backwards from the usual convention: black is power
(VCC) and red is ground.** Black goes to 3V3 and red to GND. Reversing those two
can kill the encoder. A and B the wrong way round does no harm.

If you have the capacitor, put it across VIN and GND right at the DRV8874,
stripe (−) to GND.

The XIAO is powered from the Mac's USB on the bench. Leave the 5 V buck out, and
never connect the buck to the XIAO's 5V pin while USB is plugged in.

Clamp the motor and gearbox to the bench. Put a tape flag on the gearbox's
output hub so you can see where it points. Nothing should be attached to the hub.

## Flash

On the Mac, in your clone of this repo:

```bash
git fetch origin && git checkout claude/project-thread-7mlm21
source tools/esp-env.sh
cd firmware/swivel-bench-test
idf.py set-target esp32c6
idf.py -p /dev/cu.usbmodemXXXX flash monitor
```

Flash with the 12 V supply **off**. Then turn on the 12 V and press the XIAO's
RESET button, so it measures the current-sense zero with the driver powered.
Type commands into the monitor and press Enter. Ctrl+] leaves the monitor.

## Test steps

Type each line and press Enter. After each move the firmware prints a `DONE`
line; paste those back into the project thread.

1. `status`. You should see `driver awake`, a current near 0 mA, and A and B as 0 or 1.
2. `run 20 1000`. The motor turns slowly for a second. The `DONE` line says how
   many counts it moved and whether the encoder agrees with the direction.
   - `NO COUNTS` means the encoder isn't counting: check its power and the A/B wires.
   - `encoder runs backwards` means swap the A and B wires (D1 and D2).
3. `run -20 1000`. The same, the other way. The counts should go negative.
4. `hub 90`. The hub should turn exactly a quarter turn and stop. Check the tape flag.
   Then `hub -90` to bring it back. If it stopped at about 22° instead, goBILDA's
   1425.1 counts per turn is per channel rather than 4×: type `set cpr 5700.4` and retry.
   If the gearbox isn't on the motor yet, use `rev 1` and watch the motor shaft instead.
5. `hub 180`. Half a turn, the real swivel's travel. It takes about 12 s at the
   default 50 %. Note the hub deg/s and the mA it reports while cruising.
6. `run 100 3000`. Full speed. Expect about 117 motor rpm and 25 hub deg/s with
   no load, and a few hundred mA.
7. After any stop, try to turn the hub by hand. The worm should hold it.

You can stop the motor at any time with `stop`, by pressing Enter on an empty
line, or with the XIAO's BOOT button.

## Commands

| Command | What it does |
|---|---|
| `run PCT [MS]` | Drive at PCT % duty (−100 to 100) for MS ms (default 1000), with a ramp |
| `rev N [PCT]` | Move N turns of the motor's output shaft (default 30 %) |
| `hub DEG [PCT]` | Move DEG degrees at the worm gearbox's output (default 50 %) |
| `counts N [PCT]` | Move N encoder counts (default 30 %) |
| `stop` | Brake now |
| `status` | Position, speed, current, raw encoder pins |
| `zero` | Set the position to 0 |
| `sleep`, `wake` | DRV8874 SLEEP low or high (asleep, the motor coasts) |
| `log on`, `log off` | Live lines every 100 ms while moving |
| `set NAME VALUE` | `cpr` (1425.1), `worm` (28), `ramp` ms (400), `trip` mA (2500), `maxms` (30000), `approach` counts (400), `apct` % (25), `flip` (0) |

## Safety

With no limit switches in the circuit, the firmware stops the motor when:

- a command runs longer than `maxms` (30 s),
- the current stays above `trip` (2500 mA) for 200 ms,
- it drives at 15 % or more for 400 ms with no encoder counts (a stall or a dead encoder),
- a move runs the wrong way by more than 200 counts,
- you press BOOT, type `stop`, or press Enter on an empty line.

A stop pulls EN low, which brakes the motor, and the worm holds the hub.

## Numbers it uses

- 1425.1 counts per motor-output turn (goBILDA: 28 × 50.9), counted in 4× quadrature
- 28 motor turns per hub turn, so 110.8 counts per hub degree
- 20 kHz PWM on EN, PH/EN mode, 10 ms control loop
