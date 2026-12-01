#!/usr/bin/env python3
"""Record a logic-analyzer capture while playing its follow-along video, on one clock.

  python3 tools/capture_session.py 05            # 05_hold_up: checklist, Enter, record + play
  python3 tools/capture_session.py 05 --driver demo   # rehearse without the analyzer
  python3 tools/capture_session.py --list

What it does:
  1. Shows the capture's pre-roll checklist and waits for Enter.
  2. Starts sigrok-cli (all 8 channels, 1 MHz) streaming raw samples to stdout,
     and saves them to captures/<id>.bin.
  3. As soon as samples flow, starts the video full screen (ffplay). ffplay's
     own playback clock lines are matched against the byte count, so the
     sample index of video t = 0 is known (to roughly one USB buffer).
  4. Converts the raw file to captures/<id>.sr (channels named D0..D7, as in
     every other capture) and writes captures/<id>.session.json, which
     tools/decode_capture.py --session uses to label the bus timeline.

If an id already has a capture, the new one is saved as <id>_take2, _take3, ….
Ctrl-C stops both and discards the partial recording.
"""
from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CAPS = ROOT / "captures"
VIDEOS = CAPS / "follow-along"
SAMPLERATE = 1_000_000
TAIL_S = 4.0  # keep recording this long after the video ends (ffplay starts ~1 s late)


def find_cues(prefix: str) -> Path:
    matches = sorted(p for p in VIDEOS.glob("*.cues.json") if p.name.startswith(prefix))
    if not matches:
        sys.exit(f"No rendered video matches '{prefix}'. Render it first: python3 tools/follow_along/render.py {prefix}")
    if len(matches) > 1:
        sys.exit("Ambiguous id; matches: " + ", ".join(p.name.removesuffix(".cues.json") for p in matches))
    return matches[0]


def out_name(cid: str) -> str:
    name, n = cid, 1
    while (CAPS / f"{name}.sr").exists() or (CAPS / f"{name}.bin").exists() or (CAPS / f"{name}.session.json").exists():
        n += 1
        name = f"{cid}_take{n}"
    return name


def check_device(driver: str) -> None:
    if driver == "demo":
        return
    r = subprocess.run(["sigrok-cli", "--driver", driver, "--scan"], capture_output=True, text=True, timeout=30)
    if "The following devices were found" not in r.stdout:
        sys.exit(f"Logic analyzer ({driver}) not found. Is its USB cable plugged in?")


def main() -> None:
    global CAPS
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("id", nargs="?", help="capture id or prefix, e.g. 05")
    ap.add_argument("--driver", default="fx2lafw", help="sigrok driver (default fx2lafw; 'demo' to rehearse)")
    ap.add_argument("--simple", action="store_true",
                    help="fallback: record straight to .sr and start the video after a fixed 1.5 s")
    ap.add_argument("--windowed", action="store_true", help="play in a window instead of full screen")
    ap.add_argument("--yes", action="store_true", help="don't wait for Enter")
    ap.add_argument("--mute", action="store_true", help="play without sound (rehearsals)")
    ap.add_argument("--out-dir", help="save the capture here instead of captures/ (rehearsals)")
    ap.add_argument("--list", action="store_true", help="list rendered videos")
    a = ap.parse_args()

    if a.list or not a.id:
        for p in sorted(VIDEOS.glob("*.cues.json")):
            c = json.loads(p.read_text())
            done = "✓" if (CAPS / f"{c['id']}.sr").exists() else " "
            print(f"{done} {c['id']:<26} {c['duration_s']:6.1f} s  {c['title']}")
        return

    if a.out_dir:
        CAPS = Path(a.out_dir).resolve()
        CAPS.mkdir(parents=True, exist_ok=True)
    for tool in ("sigrok-cli", "ffplay"):
        if not shutil.which(tool):
            sys.exit(f"{tool} not found")
    cues_path = find_cues(a.id)
    cues = json.loads(cues_path.read_text())
    video = VIDEOS / f"{cues['id']}.mp4"
    name = out_name(cues["id"])
    rec_s = int(cues["duration_s"] + TAIL_S + 0.999)

    print(f"\n=== {cues['id']}: {cues['title']} ===  (video {cues['duration_s']:.0f} s, recording {rec_s} s → captures/{name}.sr)\n")
    print("Before you start:")
    for item in cues["preroll"]:
        print(f"  [ ] {item}")
    print()
    check_device(a.driver)
    if not a.yes:
        try:
            input("Press Enter to start recording and the video (Ctrl-C to cancel)… ")
        except KeyboardInterrupt:
            print("\nCancelled.")
            return

    caffeinate = subprocess.Popen(["caffeinate", "-dims", "-w", str(os.getpid())])
    sig_cmd = ["sigrok-cli", "-d", a.driver, "--config", f"samplerate={SAMPLERATE}",
               "--channels", ",".join(f"D{i}" for i in range(8)), "--time", f"{rec_s}s"]
    play_cmd = ["ffplay", "-hide_banner", "-autoexit", "-window_title", f"{cues['id']} follow-along"]
    if not a.windowed:
        play_cmd.append("-fs")
    if a.mute:
        play_cmd.append("-an")
    play_cmd.append(str(video))

    bin_path = CAPS / f"{name}.bin"
    sr_path = CAPS / f"{name}.sr"
    started = dt.datetime.now().astimezone().isoformat(timespec="seconds")
    session = {"id": cues["id"], "capture": sr_path.name, "cues_file": str(cues_path.relative_to(ROOT)),
               "video": str(video.relative_to(ROOT)), "video_duration_s": cues["duration_s"],
               "samplerate": SAMPLERATE, "driver": a.driver, "started": started,
               "sigrok_cmd": " ".join(sig_cmd), "mode": "simple" if a.simple else "stream"}

    sig = player = None
    try:
        if a.simple:
            t_sig = time.monotonic()
            sig = subprocess.Popen(sig_cmd + ["-o", str(sr_path)], stderr=subprocess.PIPE)
            time.sleep(1.5)
            t_play = time.monotonic()
            player = subprocess.Popen(play_cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            # sigrok's own start-up delay is unknown here; the decoder's cue-lag report shows the offset
            session.update(video_t0_sample=int((t_play - t_sig) * SAMPLERATE), t0_method="wall-clock (simple)")
            sig.wait()
        else:
            sig = subprocess.Popen(sig_cmd + ["-O", "binary"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0)
            received = 0
            lock = threading.Lock()
            clock_pts: list[tuple[int, float]] = []  # (bytes received, ffplay clock) pairs

            def watch_player(proc):
                buf = b""
                while True:
                    ch = proc.stderr.read(1)
                    if not ch:
                        return
                    if ch in b"\r\n":
                        m = re.match(rb"\s*(-?\d+\.\d+)\s+(M-A|M-V|A-V)", buf)
                        if m and len(clock_pts) < 400:
                            with lock:
                                n = received
                            v = float(m.group(1))
                            if v > 0.05:
                                clock_pts.append((n, v))
                        buf = b""
                    else:
                        buf += ch

            with open(bin_path, "wb") as fh:
                first = sig.stdout.read(65536)
                if not first:
                    raise RuntimeError("sigrok produced no data: " + sig.stderr.read().decode(errors="replace"))
                fh.write(first)
                received = len(first)
                launch_bytes = received
                player = subprocess.Popen(play_cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
                threading.Thread(target=watch_player, args=(player,), daemon=True).start()
                print(f"Recording… video playing. (Ctrl-C aborts)")
                while True:
                    chunk = sig.stdout.read(65536)
                    if not chunk:
                        break
                    fh.write(chunk)
                    with lock:
                        received += len(chunk)
            sig.wait()
            if sig.returncode != 0:
                raise RuntimeError("sigrok-cli failed: " + sig.stderr.read().decode(errors="replace"))
            # ffplay's clock lines: sample index of video t=0 = bytes at that line − clock × samplerate
            ests = [n - v * SAMPLERATE for n, v in clock_pts]
            if len(ests) >= 5:
                t0 = int(statistics.median(ests))
                spread = (statistics.quantiles(ests, n=10)[8] - statistics.quantiles(ests, n=10)[0]) / SAMPLERATE
                session.update(video_t0_sample=t0, t0_method="ffplay clock vs byte count",
                               t0_spread_s=round(spread, 3), t0_points=len(ests))
            else:
                session.update(video_t0_sample=launch_bytes, t0_method="player launch (no clock lines seen)")
            session["player_launch_sample"] = launch_bytes
            session["samples"] = received
            print("Converting to .sr…")
            subprocess.run(["sigrok-cli", "-I", f"binary:numchannels=8:samplerate={SAMPLERATE}", "-i", str(bin_path),
                            "-C", ",".join(f"{i}=D{i}" for i in range(8)), "-o", str(sr_path)], check=True)
            bin_path.unlink()
        if player:
            try:
                player.wait(timeout=5)
            except subprocess.TimeoutExpired:
                player.terminate()
    except KeyboardInterrupt:
        print("\nAborted: discarding the partial recording.")
        for p in (sig, player):
            if p and p.poll() is None:
                p.terminate()
        for f in (bin_path, sr_path):
            f.unlink(missing_ok=True)
        return
    except RuntimeError as ex:
        for p in (sig, player):
            if p and p.poll() is None:
                p.terminate()
        bin_path.unlink(missing_ok=True)
        sys.exit(str(ex))
    finally:
        caffeinate.terminate()

    session["cues"] = {k: cues[k] for k in ("phases", "steps", "params", "stage")}
    sess_path = CAPS / f"{name}.session.json"
    sess_path.write_text(json.dumps(session, indent=1, ensure_ascii=False))
    print(f"\nSaved {sr_path} and {sess_path.name}")
    print(f"  video t=0 at sample {session['video_t0_sample']} ({session['t0_method']}"
          + (f", spread {session.get('t0_spread_s')} s" if "t0_spread_s" in session else "") + ")")
    print(f"Decode: python3 tools/decode_capture.py {sr_path} --session {sess_path} --hide-repeats")


if __name__ == "__main__":
    main()
