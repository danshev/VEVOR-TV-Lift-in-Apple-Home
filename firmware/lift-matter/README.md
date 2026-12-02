# VEVOR TV lift as a Matter accessory (Thread, Seeed XIAO ESP32C6)

Puts the lift in Apple Home as a native Matter **Window Covering**. No bridge
and no Home Assistant are needed.

- **100 % in Apple Home = TV fully raised**, 0 % = fully lowered.
- You get up, down and stop buttons, plus a position slider. Siri and automations work too.
- It runs over **Thread**. You need an Apple TV 4K or HomePod (mini) as the home hub and border router.

> [!WARNING]
> **The lift's motor isn't rated to run continuously.** Treat it as a **10 % duty
> cycle**: about **2 minutes of running, then 18 minutes of rest**. A full raise plus a
> full lower is about 90 s, so two round trips in a row would exceed it.
>
> **The firmware enforces this.** It counts motor run time against a 120 s allowance,
> which refills over 18 minutes of rest. The allowance survives reboots and power cuts:
> it's saved after each move and once a minute while resting. Time with the XIAO
> unpowered doesn't count as rest.
> - A move that won't fit is **refused**: the lift doesn't move, and Home's slider jumps
>   back to where the lift is.
> - A move already running is never stopped by this limit.
>
> **If the lift suddenly ignores Apple Home, check the log for a duty-cycle block.**
> Connect the XIAO by USB and run:
>
> ```bash
> idf.py -p /dev/cu.usbmodemXXXX monitor --no-reset
> ```
>
> `--no-reset` keeps the XIAO running, so the allowance isn't disturbed. Send the
> command from Home again, and look for:
>
> ```
> W (165258) lift: Home: go to 0% refused, motor resting (duty cycle): 115 s of 120 s used, try again in 422 s
> ```
>
> Wait the time it gives (at most 18 minutes), then try again. After each move the log
> also prints `motor run time: N s of 120 s allowance used`.
>
> The limits are settings: menuconfig → *VEVOR lift I/O* → *Motor duty cycle*. Use
> your lift manual's figure if it gives one. Background: [RESEARCH.md §4d](../../notes/RESEARCH.md).

> **Status (2026-12-01): drives the real lift from Apple Home.** Moves land within
> 10 counts (about 2 mm), and 0 % and 100 % stop at the box's limits. Results are in
> [RESEARCH.md §4d](../../notes/RESEARCH.md).
> - Transport: menuconfig → *VEVOR lift I/O* → *UART to the real box*. The default
>   is still *Simulated box*, which needs no wiring.
> - With the UART, **unplug the handset**, since it shares the command line.
> - Limits, speeds, coast and the start delay are calibrated from captures of our
>   unit (§4c).

## How it fits together

```
Apple Home ──Matter/Thread──▶ WindowCovering cluster (connectedhomeip)
                                   │ HandleMovement / HandleStopMotion
                                   ▼
                              LiftDelegate (main/lift_service.cpp)
                                   │ lift_ctrl_go_to / lift_ctrl_stop   (mutex)
                                   ▼
 lift task, every 20 ms:  box frames ──▶ lift_ctrl (go-to-height state machine)
                                         │ UP / DOWN / RELEASE
                                         ▼
                          transport: simulator today, UART on D8/D9 next
                                   │
                                   └─ ScheduleWork ─▶ Current/Target position attributes
```

- **[`../components/vevor_lift`](../components/vevor_lift)** holds the
  hardware-independent C. There's no ESP-IDF in it, so it builds and is tested
  on a desktop:
  - `vevor_proto`: status-frame parser, checked against real captures.
  - `lift_ctrl`: the motion controller.
  - `lift_sim`: a simulated box that speaks the same protocol.
- **[`../components/vevor_lift_io`](../components/vevor_lift_io)** is the
  ESP-IDF side: one transport (simulated box today, UART next) plus the
  calibration, both set in menuconfig under *VEVOR lift I/O*. Other apps that
  embed the lift use these two components and add only their own glue.
- **The controller runs in its own task.** That way its safety checks don't
  depend on the Matter stack being responsive:
  - it refuses to move without fresh frames, or in rSt or error states
  - every move ends with Release, re-sent until the box reports it has stopped
  - it stops if frames stop arriving, if the lift doesn't start, if it stalls, or if a move runs too long
  - a full raise or lower lets the box stop at its own limit
- **Matter positions are inverted.** In Matter, 0 = open (raised) and 10000 =
  closed (lowered); Apple Home displays 100 − that.

## Build, flash, pair

```bash
source ../../tools/esp-env.sh        # ESP-IDF v6.0.2 + esp-matter release/v1.6.1
idf.py set-target esp32c6
idf.py build
idf.py -p /dev/cu.usbmodemXXXX erase-flash flash monitor
```

- The binary is about 1.7 MB and fits esp-matter's standard 4 MB OTA layout
  (`partitions.csv`, two 1.9 MB slots).
- **Pairing codes are printed at boot.** This build uses Matter's public
  development credentials:
  - QR code: [`docs/pairing-qr-dev.png`](docs/pairing-qr-dev.png) (`MT:Y.K9042C00KA0648G00`)
  - manual code: **3497-011-2332**
- **Apple Home warns "Uncertified Accessory".** Choose *Add Anyway*.
- **Accessory details in Home:** Manufacturer *Open-source DIY*, Model *VEVOR TV Lift*,
  Firmware *0.1.0*. Change them in
  [`main/matter_project_config.h`](main/matter_project_config.h). The serial number is
  still `TEST_SN`, from `CONFIG_USE_TEST_SERIAL_NUMBER`.
- **Factory reset:** hold BOOT for 5 s and release, or type
  `matter esp factoryreset` on the console.
- **Flashing another app (listen-only, bus-test) wipes the pairing.** Those apps
  sit where this one keeps its Matter data. Afterwards, `erase-flash`, flash this
  app, remove the old accessory from Home, and pair again.

## Two Thread settings that matter

Both are in `sdkconfig.defaults`:

1. **`CONFIG_LWIP_HOOK_IP6_SELECT_SRC_ADDR_CUSTOM=y`.** OpenThread picks the
   IPv6 source address, as ESP-IDF's own OpenThread examples do. Otherwise
   lwIP may answer an off-mesh peer from the mesh-local address, which border
   routers drop.
2. **No lwIP route hooks.** esp-matter's *Wi-Fi* defaults enable
   `CONFIG_ENABLE_ROUTE_HOOK`, a Wi-Fi workaround. Don't merge those into a
   Thread build.

## Troubleshooting: pairing stalls at "Connecting…" / "Setting Up…"

**Symptom.** The device log shows the following, then the iPhone eventually gives up:

```
OpCreds: successfully created fabric index 0x1 via AddNOC
Mle: Role detached -> child
CASE Server received Sigma1 message
Sent Sigma2 msg
Msg Retransmission ... failure (max retries:4)
```

**What it means.** The accessory joined Thread, but its replies never reach
the **iPhone**, which runs that step of commissioning over Wi-Fi.

**Cause we hit.** Two non-Apple Thread border routers (OpenThread Border Router
firmware, probably Aqara hubs) sat on a separate IoT SSID.
- Every border router advertises a route to all private LAN addresses (`fc00::/7`).
- OpenThread breaks ties by taking the first one listed in the network data, which was one of those.
- So all Thread → iPhone traffic went to a router that couldn't reach the
  iPhone's SSID.
- Accessories that were already paired kept working, because the hubs reach them over the mesh.

**Fix.** Pair with the iPhone joined to the *same Wi-Fi network as those border
routers*, then switch back. Long term, put all Thread border routers on the same
network as your iPhone and hubs, or route IPv6 between the networks.

**How to tell.** This build has the OpenThread CLI on the USB console:
- `matter esp ot_cli parent`
- `... netdata show`
- `... ping <iPhone IPv6>`: the iPhone's address is in Settings → Wi-Fi → ⓘ.
  Pinging the internet via NAT64 (`<OMR prefix>:ffff::808:808`) shows whether
  the accessory side is healthy.

The Thread Group's *Thread Network Diagnostics* iOS app lists every border
router and its firmware.

## Next steps

- [x] UART transport: TX D8/GPIO19 → terminal 2, RX D9/GPIO20 ← terminal 4
      ([wiring](../../notes/img/esp-wiring.svg)). Tested from Apple Home, 2026-12-01.
- [x] Reversal from Home: it stops (one E3), waits about 0.8 s, then goes the other way.
- [x] Calibrate from a working lift: `bottom`, `top`, `coast` 55, speeds 26/20 mm/s,
      0.4 s start delay, 65 s move cap (2026-12-01 captures).
- [x] Power cuts, idle and mid-move: the box keeps its height and comes back ready,
      with no rSt (RESEARCH §4d). If rSt ever appears, the firmware refuses to move and
      logs it; reset with the handset (hold ▼). No automatic reset drive is built.
- [x] Capture 15 (dead-man): the box keeps moving with no handset at all, so it
      latches E1/E2 and the firmware must always send E3 (it does, with retries).
- [x] Motor duty cycle: 120 s of run time per 18 min (10 %), kept across reboots. A move
      that won't fit is refused, and Home's slider snaps back. Settings: menuconfig →
      *VEVOR lift I/O* → *Motor duty cycle*. See RESEARCH §4d.
- [ ] Before release: real device credentials, and trim console logging.
