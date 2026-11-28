# Listen-only firmware (Seeed XIAO ESP32C6)

Reads the VEVOR box's status frames (RJ45 pin 4, 9600 8N1, 5 V) through the
BSS138 level shifter. It prints every change, plus a summary every 5 s, over the
XIAO's USB-C. **It never transmits.** No TX pin is assigned, and D7, D8 and D10
are never configured.

Wiring: [notes/img/esp-wiring.svg](../../notes/img/esp-wiring.svg). This
firmware only needs:
- terminal 4 → HV2, and LV2 → D9 (GPIO20)
- terminal 5 → HV, and 3V3 → LV
- terminal 3 → shifter GND (5 V side), and XIAO GND → shifter GND (3.3 V side)

```bash
source ../../tools/esp-env.sh
idf.py build
idf.py -p /dev/cu.usbmodemXXXX flash monitor
```

Expected output with the lift box powered:

```
[    1.234 s] height  3212 ( 73.0 cm) | last dir none | SS 80 rSt (reset needed)
[    1.300 s] heartbeat TT 9C  | last dir none | SS 80 rSt (reset needed)
[    6.000 s] -- last 5 s: 61 status, 6 heartbeat, 0 boot, 0 unknown, 0 junk bytes, 0 UART errors, avg interval 74.6 ms
```

The frame parser lives in the shared component
[`../components/vevor_lift`](../components/vevor_lift) (`vevor_proto.c`). It has
no ESP-IDF dependencies, so you can check it on a desktop against a real capture:

```bash
cd ../components/vevor_lift
sigrok-cli -i ../../../captures/03_boot_then_reset.sr -P uart:rx=D3:baudrate=9600 -B uart=rx > /tmp/bytes.bin
cc -I include src/vevor_proto.c test/parser_test.c -o /tmp/parser_test && /tmp/parser_test /tmp/bytes.bin
```

Against capture 03 it gives 1294 status, 129 heartbeat and 6 boot frames with 0
junk bytes. That matches `tools/decode_capture.py`.
