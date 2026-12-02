# vevor_lift: hardware-independent lift logic

Plain C with no ESP-IDF calls. Both firmwares use it as an ESP-IDF component,
and it builds on a desktop for tests.

| File | What it does |
|---|---|
| `vevor_proto` | Parses the box's 6-byte status frames (`55 AA TT LL HH SS`) |
| `lift_ctrl` | Go-to-height controller: start once, release early by the coast distance, re-send release until stopped, plus watchdog, stall and limit handling. Also maps heights to Matter percentages |
| `lift_sim` | A simulated box. It takes E1/E2/E3 and emits status frames every 75 ms, with fault injection for tests |

> [!IMPORTANT]
> `lift_ctrl` enforces the motor's **10 % duty cycle** (2 min on, 18 min off) when
> `duty_on_ms` is set. A move that won't fit is refused (`lift_ctrl_go_to()` returns
> false with `last_refusal == LIFT_REFUSE_DUTY`). Apps should tell the user why and how
> long to wait (`lift_ctrl_duty_wait_ms()`). Leaving `duty_on_ms` at 0 turns this off,
> so set it in any app that drives a real lift. See the
> [lift-matter README](../../lift-matter/README.md).

Tests:

```bash
cd test
cc -Wall -Wextra -I../include ../src/*.c ctrl_test.c -o /tmp/ctrl_test && /tmp/ctrl_test     # 75 checks
sigrok-cli -i ../../../../captures/03_boot_then_reset.sr -P uart:rx=D3:baudrate=9600 -B uart=rx > /tmp/bytes.bin
cc -I../include ../src/vevor_proto.c parser_test.c -o /tmp/parser_test && /tmp/parser_test /tmp/bytes.bin
```

## Using it from another app

Apps that embed the lift (this repo's `lift-matter`, or a private build that adds
more axes) depend on this component and on [`../vevor_lift_io`](../vevor_lift_io),
which adds the transport (simulated box or UART) and the calibration in menuconfig.
With the ESP-IDF component manager, in the app's `main/idf_component.yml`:

```yaml
dependencies:
  vevor_lift:
    path: <path to this repo>/firmware/components/vevor_lift
  vevor_lift_io:
    path: <path to this repo>/firmware/components/vevor_lift_io
```
