# Bus-test firmware (Seeed XIAO ESP32C6)

Sends handset command frames to the VEVOR box and prints what it reports back,
for the active tests in [CAPTURE_PLAN §4](../../notes/CAPTURE_PLAN.md). It is a
test tool. The product firmware is [`../lift-matter`](../lift-matter).

Wiring ([esp-wiring.svg](../../notes/img/esp-wiring.svg)), with the handset **unplugged**:
- RX D9 (GPIO20) ← LV2/HV2 ← terminal 4 (box status)
- TX D8 (GPIO19) → LV3/HV3 → terminal 2 (commands)

Safety, since the box latches `E1`/`E2` and has no timeout:
- **Guard:** if the box still reports moving `guard` ms after the last command, the
  firmware sends `E3` (3000 ms by default).
- **Stop retries:** a stop re-sends `E3` only every **1.5 s** until the box reports
  stopped. Faster repeats keep the lift creeping (RESEARCH §4d).
- **Lost frames:** if status frames stop during a move, it counts as moving and stops.
- **BOOT button:** pressing the XIAO's BOOT button stops at any time.

```bash
source ../../tools/esp-env.sh
idf.py build
idf.py -p /dev/cu.usbmodemXXXX flash
```

Then drive it from the Mac. Each argument is one step, and the log goes to
`captures/bus-test/<name>.log`:

```bash
python3 tools/bus_test.py --name my_test "status" "tap down 1000" "settle 15"
```

Console commands: `op XX` (sends `55 AA XX XX XX`), `send XX ..` (raw bytes),
`hello` (`AB` ×21), `tap up|down MS`, `stop`, `guard MS`, `status`. Host-only steps:
`wait S`, and `settle [MAX]` (waits until the height stops changing).
