#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the S75 USB CDC RAM control from the extracted Linux kit."""

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import time


HERE = Path(__file__).resolve().parent
USB = Path("/sys/bus/usb/devices")
BANNER = b"USB CDC ACM: waiting up to 60 s for a terminal"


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


def start(loader, port, payload):
    print(f"Connect the powered-off S75 to UART {port}.", flush=True)
    print("When you see 'Waiting for BootROM', briefly press the red power key.", flush=True)
    runtime = "bash" if loader.suffix == ".sh" else "node"
    command = [runtime, str(loader), "-d", str(port), "--speed", "115200", str(payload)]
    with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as proc:
        try:
            for line in proc.stdout:
                print(line.decode(errors="replace").rstrip(), flush=True)
                if BANNER in line:
                    return
            raise SystemExit("No RAM startup banner. Keep the UART cable connected and check the loader output.")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    proc.kill()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="check the kit without opening the UART")
    args = parser.parse_args()
    payload = HERE / "app.bin"
    if not payload.is_file() or hashlib.sha256(payload.read_bytes()).hexdigest() != (
        "927c5befaeafc4c663e7cc9e8e84b1149da87f5885b8e6d72aeaea53a295eb83"
    ):
        raise SystemExit("The tested S75 app.bin is missing or changed. Extract the kit again.")
    if not shutil.which("node"):
        raise SystemExit("Install Node.js for the FW89-hw RAM loader.")
    loader = loader_path()
    print(f"S75 RAM control ready. Using {loader}", flush=True)
    if args.check:
        return
    if not USB.is_dir():
        raise SystemExit("Run on a Linux host with /sys/bus/usb/devices available.")
    port = uart_port()
    before = devices()
    start(loader, port, payload)
    print("\nSWAP NOW. Unplug UART at the phone and connect the native USB cable to the PC.", flush=True)
    print("Watching Linux for 1209:0001 for up to 60 seconds.", flush=True)
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline:
        new = devices() - before
        if new:
            print(f"PASS. Linux enumerated 1209:0001 on {min(new)[0]}.")
            return
        time.sleep(0.1)
    raise SystemExit("No new 1209:0001 in 60 seconds. This does not establish a hardware fault.")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        raise SystemExit("Stopped.")
