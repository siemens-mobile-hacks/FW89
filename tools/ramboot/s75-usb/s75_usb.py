#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the S75 USB CDC RAM control from the extracted Linux kit."""

import argparse
import hashlib
import os
from pathlib import Path
import select
import shutil
import subprocess
import termios
import time
import tty


HERE = Path(__file__).resolve().parent
USB = Path("/sys/bus/usb/devices")
BANNER = b"USB CDC ACM: waiting up to 60 s for a terminal"
CONTROL_SHA = "927c5befaeafc4c663e7cc9e8e84b1149da87f5885b8e6d72aeaea53a295eb83"
PROBE_SHA = "2a9497538d610a64ee1826be90aa5253e0df7506f91ea47fb69c1010e3d96416"


def loader_path():
    kit = os.environ.get("FW89_HW")
    roots = [Path(kit)] if kit else [
        HERE, HERE.parent, HERE.parent / "FW89-hw",
        *(parent.parent / "FW89-hw" for parent in HERE.parents if parent.name == "FW89-wt"),
        Path.cwd(), Path.cwd() / "FW89-hw",
    ]
    for root in dict.fromkeys(roots):
        loader = root / "bsp/host/boot.js"
        if loader.is_file() and (loader.parent / "node_modules/tsx").exists():
            return loader.resolve()
        wrapper = root / "bsp/boot.sh"
        if wrapper.is_file():
            return wrapper.resolve()
    searched = "\n  ".join(str(root / "bsp") for root in dict.fromkeys(roots))
    raise SystemExit(f"No S75 RAM loader found. Set FW89_HW to the folder containing s75.sh.\n"
                     f"Checked the following directories\n  {searched}")


def uart_port():
    if os.environ.get("DEV"):
        port = Path(os.environ["DEV"])
    else:
        ports = []
        for device in Path("/sys/class/tty").glob("ttyUSB*"):
            if (device / "device/driver").resolve().name == "ftdi_sio":
                ports.append(Path("/dev") / device.name)
        if len(ports) != 1:
            raise SystemExit("Connect one FTDI UART cable, or select its port with DEV=/dev/ttyUSB0.")
        port = ports[0]
    if not port.is_char_device() or not os.access(port, os.R_OK | os.W_OK):
        raise SystemExit(f"Cannot open {port} for UART. Check the cable, port and permissions.")
    return port


def devices():
    found = set()
    for port in USB.iterdir():
        try:
            if (port / "idVendor").read_text().strip().lower() != "1209":
                continue
            if (port / "idProduct").read_text().strip().lower() == "0001":
                found.add((port.name, (port / "devnum").read_text().strip()))
        except OSError:
            continue  # USB interfaces lack these files and devices can disappear.
    return found


def start(loader, port, payload, banner):
    print(f"Connect the powered-off S75 to UART {port}.", flush=True)
    print("When you see 'Waiting for BootROM', briefly press the red power key.", flush=True)
    runtime = "bash" if loader.suffix == ".sh" else "node"
    command = [runtime, str(loader), "-d", str(port), "--speed", "115200", str(payload)]
    with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as proc:
        try:
            tail = b""
            deadline = None
            while True:
                timeout = None if deadline is None else max(0, deadline - time.monotonic())
                if not select.select([proc.stdout], [], [], timeout)[0]:
                    raise SystemExit("RAM startup stalled. Do not swap cables. Keep the last UART lines.")
                data = os.read(proc.stdout.fileno(), 4096)
                if not data:
                    break
                print(data.decode(errors="replace"), end="", flush=True)
                tail = (tail + data)[-8192:]
                if b"cut here" in tail and deadline is None:
                    deadline = time.monotonic() + 8
                if b"S75: PMIC read failed" in tail:
                    raise SystemExit("PMIC unavailable. No USB attempt was made.")
                if banner in tail:
                    return
            raise SystemExit("No RAM startup banner. Keep the UART cable connected and check the loader output.")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    proc.kill()


def read_report(port):
    print("\nSWAP BACK. Reconnect the UART cable to the phone. Leave the PC end attached.", flush=True)
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        tty.setraw(fd)
        attrs = termios.tcgetattr(fd)
        attrs[2] = (attrs[2] | termios.CLOCAL | termios.CREAD) & ~termios.CRTSCTS
        attrs[4] = attrs[5] = termios.B115200
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        deadline = time.monotonic() + 42
        tail = b""
        while time.monotonic() < deadline:
            os.write(fd, b"S75?")
            if select.select([fd], [], [], 0.4)[0]:
                chunk = os.read(fd, 2048)
                if not chunk:
                    break
                tail = (tail + chunk)[-4096:]
                for line in tail.split(b"\n")[:-1]:
                    if line.startswith(b"S75 RESULT ") and b"detach=" in line:
                        print(line.decode("ascii", errors="replace").strip())
                        return
            time.sleep(0.1)
        raise SystemExit("No UART report received. The USB result alone cannot verify the probe finished.")
    finally:
        os.close(fd)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", nargs="?", choices=["control", "probe"], default="control")
    parser.add_argument("--check", action="store_true", help="check the kit without opening the UART")
    args = parser.parse_args()
    probe = args.mode == "probe"
    payload = HERE / ("probe.bin" if probe else "app.bin")
    expected = PROBE_SHA if probe else CONTROL_SHA
    if not payload.is_file() or hashlib.sha256(payload.read_bytes()).hexdigest() != expected:
        raise SystemExit(f"The tested S75 binary is missing or changed at {payload}.")
    if not shutil.which("node"):
        raise SystemExit("Install Node.js for the FW89-hw RAM loader.")
    loader = loader_path()
    print(f"S75 RAM {args.mode} ready. Using {loader}", flush=True)
    if args.check:
        return
    if not USB.is_dir():
        raise SystemExit("Run on a Linux host with /sys/bus/usb/devices available.")
    port = uart_port()
    before = devices()
    if probe:
        print("Keep the PC end of the UART cable plugged in for the return report.", flush=True)
    start(loader, port, payload, b", starting CDC\n" if probe else BANNER)
    print("\nSWAP NOW. Unplug UART at the phone and connect the native USB cable to the PC.", flush=True)
    duration = 17 if probe else 60
    print(f"Watching Linux for 1209:0001 for up to {duration} seconds.", flush=True)
    deadline = time.monotonic() + duration
    found = False
    while time.monotonic() < deadline:
        new = devices() - before
        if new and not found:
            print(f"PASS. Linux enumerated 1209:0001 on {min(new)[0]}.", flush=True)
            if not probe:
                return
            found = True
        time.sleep(0.1)
    if not found:
        print(f"No new 1209:0001 in {duration} seconds.", flush=True)
    if probe:
        read_report(port)
    if not found:
        raise SystemExit(1)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        raise SystemExit("Stopped.")
