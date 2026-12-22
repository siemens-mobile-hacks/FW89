#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Observe xHCI root port changes before USB enumeration and new Linux disks."""

import argparse
import errno
import os
from pathlib import Path
import re
import signal
import sys
import time
from contextlib import contextmanager


USB = Path("/sys/bus/usb/devices")
BLOCK = Path("/sys/class/block")
TRACE = (Path("/sys/kernel/tracing"), Path("/sys/kernel/debug/tracing"))
EVENTS = ("xhci_handle_port_status", "xhci_get_port_status")
PORT = re.compile(r"\bport (\d+-\d+): 0x([0-9a-fA-F]{8})\b")
SAVED = re.compile(r"^(\d+\.\d+|-) (\d+-\d+) ([0-9a-fA-F]{8})\b")
SPEED = {1: "full", 2: "low", 3: "high", 4: "super", 5: "super-plus"}
FLAGS = {0: "connected", 1: "enabled", 4: "reset", 17: "connect-change", 21: "reset-complete"}
CHANGE = (1 << 4) | (1 << 17) | (1 << 21)


@contextmanager
def capture():
    # Leave global tracing, its buffers and other users' instances alone.
    root = next((p for p in TRACE if (p / "instances").is_dir()), None)
    if not root:
        raise RuntimeError("tracefs instances unavailable. Check permissions and the tracefs mount.")
    instance = root / "instances" / f"fw89-usb-{os.getpid()}"
    instance.mkdir()
    try:
        switch = instance / "tracing_on"
        switch.write_text("0")
        (instance / "buffer_size_kb").write_text("32")
        for event in EVENTS:
            paths = list((instance / "events").glob(f"*/{event}/enable"))
            if len(paths) != 1:
                raise RuntimeError(f"Missing or ambiguous {event}. Check the xHCI driver and kernel tracing.")
            fmt = (root / paths[0].relative_to(instance)).with_name("format").read_text()
            if "port %d-%d:" not in fmt:
                raise RuntimeError(f"Unsupported {event} port format.")
            paths[0].write_text("1")
        switch.write_text("1")
        if switch.read_text().strip() != "1":
            raise RuntimeError("Could not start private trace.")
        yield instance
    finally:
        # Removing this instance also disables its events on an interrupted run.
        instance.rmdir()


def report(lines):
    states = {}
    connected = {}
    lost = False
    for line in lines:
        if "LOST " in line:
            lost = True
        saved = SAVED.match(line.strip())
        if saved:
            stamp, port, raw = saved.groups()
        else:
            if not any(f"{e}:" in line for e in EVENTS):
                continue
            match = PORT.search(line)
            if not match:
                raise RuntimeError("Unrecognized xHCI port event.")
            port, raw = match.groups()
            ts = re.search(r"(\d+\.\d+):\s+xhci_", line)
            stamp = ts[1] if ts else "-"
        if raw.lower() == "ffffffff":
            raise RuntimeError("Unreadable xHCI port status. No conclusion possible.")
        value = int(raw, 16)
        state = tuple(name for bit, name in FLAGS.items() if value & (1 << bit))
        # Skip routine status polls on other ports. Keep the first transition
        # even if the port is already disconnected when the interrupt is read.
        if not saved and port not in states and "xhci_handle_port_status:" not in line and not value & CHANGE:
            continue
        if states.get(port) == value:
            continue
        states[port] = value
        detail = []
        link = (value >> 5) & 15
        detail.append({5: "RxDetect", 7: "Polling"}.get(link, f"PLS={link}"))
        if value & 1:
            speed = (value >> 10) & 15
            detail.append("speed-code=" + SPEED.get(speed, str(speed)))
            if not value & 2:
                detail.append("port-not-enabled")
            connected.setdefault(port, stamp)
        elif port in connected:
            start = connected.pop(port)
            if "-" not in (start, stamp):
                detail.append(f"observed-ms={(float(stamp) - float(start)) * 1000:.3f}")
        print(stamp, port, raw, " ".join(state) or "disconnected", *detail)
    if lost:
        raise RuntimeError("Trace lost events. Missing transitions are inconclusive.")
    if not states:
        print("No xHCI root-port change captured. Check the physical path and controller coverage.")


def devices():
    result = {}
    for path in USB.glob("[0-9]*-*"):
        if ":" in path.name:
            continue
        try:
            fields = [path.joinpath(k).read_text().strip() for k in ("devnum", "idVendor", "idProduct")]
        except OSError as exc:
            if exc.errno in (errno.ENOENT, errno.ENODEV, errno.EIO):
                continue
            raise
        result[path.name] = tuple(fields)
    return result


def disks(port):
    result = set()
    for path in BLOCK.glob("*"):
        if (path / "partition").exists() or port not in path.resolve().parts:
            continue
        try:
            sectors, ro = (path.joinpath(k).read_text().strip() for k in ("size", "ro"))
        except OSError as exc:
            if exc.errno in (errno.ENOENT, errno.ENODEV, errno.EIO):
                continue
            raise
        result.add((path.name, sectors, ro))
    return result


def observe(seconds):
    buses = [p.name for p in USB.glob("usb*") if "xhci" in (p.resolve().parent / "driver").resolve().name]
    if not buses:
        raise RuntimeError("No Linux xHCI root hubs visible.")
    before = devices()
    seen = set()
    with capture() as instance:
        print("Private xHCI trace ready. Root hubs", *sorted(buses))
        if seconds:
            print(f"Connect once to a direct PC port. Leave attached for {seconds} seconds.", flush=True)
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            for port, dev in devices().items():
                if before.get(port) == dev:
                    continue
                if (port, dev) not in seen:
                    print("device", port, f"{dev[1]}:{dev[2]}", flush=True)
                    seen.add((port, dev))
                for disk in sorted(disks(port)):
                    if (port, dev, disk) not in seen:
                        print("disk", port, disk[0], disk[1], "sectors", "ro" if disk[2] != "0" else "rw",
                              flush=True)
                        seen.add((port, dev, disk))
            time.sleep(0.1)
        (instance / "tracing_on").write_text("0")
        if seconds:
            for stats in instance.glob("per_cpu/cpu*/stats"):
                if re.search(r"^(?:overrun|dropped events):\s*[1-9]", stats.read_text(), re.M):
                    raise RuntimeError("Private trace overflow. Missing transitions are inconclusive.")
            report((instance / "trace").read_text().splitlines())
            if not seen:
                print("No new USB identity observed in sysfs.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="check tracing without a phone")
    mode.add_argument("--replay", type=Path, help="decode saved ftrace or observer output offline")
    args = parser.parse_args()
    if args.replay:
        with args.replay.open(errors="replace") as lines:
            report(lines)
    else:
        observe(0 if args.check else 25)


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    try:
        main()
    except (RuntimeError, OSError) as exc:
        sys.exit(f"Capture unavailable. {exc}")
    except KeyboardInterrupt:
        sys.exit("Capture interrupted.")
