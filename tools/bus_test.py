#!/usr/bin/env python3
"""Drive the bus-test firmware (firmware/bus-test) on the XIAO and log the result.

Each STEP is either a firmware command or a host-side wait:
  op E2 | send 55 AA E1 E1 E1 | hello | tap up 800 | stop | guard 60000 | status
  wait 2.5     sleep on the host while printing what the box reports
  settle [MAX] wait until the height stops changing for 1.5 s (default max 70 s)

Example:
  python3 tools/bus_test.py --name 01_first_tap "status" "tap down 1000" "settle"

The log goes to captures/bus-test/<name>.log. If the box still reports moving
when the steps end (or on Ctrl-C), the script sends "stop" and waits for it.
"""
import argparse
import datetime
import pathlib
import re
import sys
import time

import serial
from serial.tools import list_ports

ROOT = pathlib.Path(__file__).resolve().parent.parent
HEIGHT_RE = re.compile(r"RX\s+height\s+(\d+)")


def find_port():
    for p in list_ports.comports():
        if p.vid == 0x303A:  # Espressif USB Serial/JTAG
            return p.device
    sys.exit("No XIAO ESP32C6 found (USB VID 303A). Is it plugged in?")


class Rig:
    def __init__(self, port, log):
        self.s = serial.Serial(port, 115200, timeout=0.05)
        self.log = log
        self.buf = b""
        self.last_change = time.time()
        self.moving = False
        self.lines = []

    def pump(self, secs):
        end = time.time() + secs
        while time.time() < end:
            self.buf += self.s.read(4096)
            while b"\n" in self.buf:
                raw, self.buf = self.buf.split(b"\n", 1)
                line = raw.decode(errors="replace").rstrip()
                if not line:
                    continue
                print(line, flush=True)
                self.log.write(line + "\n")
                self.lines.append(line)
                if HEIGHT_RE.search(line) or "TX " in line:
                    self.last_change = time.time()
                m = re.search(r"SS ([0-9A-F]{2})", line)
                if m and "RX" in line:
                    self.moving = bool(int(m.group(1), 16) & 0x04)
                if "STOPPED" in line:
                    self.moving = False

    def send(self, cmd):
        self.s.write((cmd + "\n").encode())
        self.pump(0.1)

    def settle(self, max_s=70.0):
        start = time.time()
        while time.time() - start < max_s:
            self.pump(0.1)
            if not self.moving and time.time() - self.last_change > 1.5:
                return True
        print(f"## settle: still changing after {max_s:.0f} s", flush=True)
        return False

    def ensure_stopped(self):
        self.send("status")
        self.pump(0.3)
        if any("MOVING" in l for l in self.lines[-3:]) or self.moving:
            print("## box reports moving at the end: sending stop", flush=True)
            self.send("stop")
            self.settle(15)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("steps", nargs="+")
    ap.add_argument("--name", default=None, help="log name (default: timestamp)")
    ap.add_argument("--port", default=None)
    ap.add_argument("--no-final-stop", action="store_true", help="don't send stop at the end")
    a = ap.parse_args()

    name = a.name or datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    out = ROOT / "captures" / "bus-test" / f"{name}.log"
    out.parent.mkdir(parents=True, exist_ok=True)
    with open(out, "a") as log:
        log.write(f"# {datetime.datetime.now().isoformat(timespec='seconds')}  steps: {a.steps}\n")
        rig = Rig(a.port or find_port(), log)
        rig.pump(0.3)  # drain anything already queued
        try:
            for step in a.steps:
                print(f"## {step}", flush=True)
                log.write(f"## {step}\n")
                parts = step.split()
                if parts[0] == "wait":
                    rig.pump(float(parts[1]))
                elif parts[0] == "settle":
                    rig.settle(float(parts[1]) if len(parts) > 1 else 70.0)
                else:
                    rig.send(step)
            rig.pump(0.3)
        except KeyboardInterrupt:
            print("## interrupted", flush=True)
            rig.send("stop")
            rig.settle(15)
        finally:
            if not a.no_final_stop:
                rig.ensure_stopped()
    print(f"## log: {out.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
