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
import time


HERE = Path(__file__).resolve().parent
USB = Path("/sys/bus/usb/devices")
BANNER = b"USB CDC ACM: waiting up to 60 s for a terminal"
CONTROL_SHA = "927c5befaeafc4c663e7cc9e8e84b1149da87f5885b8e6d72aeaea53a295eb83"
PROBE_SHA = "228d8084ef1c152ae41fd3aebb68a4ac88e067767ee765122f93f2781c7c49e9"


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


def preloader_path(value):
    """Accept the hardware kit's LOADER directory or an existing BSP preloader."""
    path = Path(value).expanduser()
    if path.is_dir():
        path = path / "preloader-siemens-pmb8876.bin"
    if not path.is_file():
        raise SystemExit(f"No S75 preloader found at {path}")
    with path.open("rb") as file:
        prefix = file.read(64)
    if path.suffix.lower() == ".vkd" or prefix.lstrip().lower().startswith(b"[phone"):
        raise SystemExit("V_KLay .vkd drivers are incompatible with this RAM loader. "
                         "LOADER needs the phone's existing Preloader89 .bin or its boot directory.")
    if path.suffix.lower() != ".bin" or not prefix:
        raise SystemExit("LOADER must point to a nonempty Preloader89 .bin or its boot directory.")
    return path.resolve()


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


def wait_line(proc, marker, seconds, request=False):
    """Wait for a complete UART line. Never print identifiers from a reboot."""
    deadline = time.monotonic() + seconds if seconds else None
    next_request = time.monotonic() + 0.3
    pending = b""
    booted = False
    while deadline is None or time.monotonic() < deadline:
        if not select.select([proc.stdout], [], [], 0.1)[0]:
            if request and not booted and time.monotonic() >= next_request:
                proc.stdin.write(b"S75?")
                proc.stdin.flush()
                next_request = time.monotonic() + 0.5
            continue
        # Read just through the newline. The next checkpoint can arrive in
        # the same USB serial transfer and must survive this function's return.
        chunk = os.read(proc.stdout.fileno(), 1)
        if not chunk:
            raise SystemExit("UART loader exited before the requested checkpoint.")
        pending = (pending + chunk)[-16384:]
        if chunk == b"\n":
            line = pending.rstrip(b"\r\n")
            pending = b""
            if deadline is None or b"S75:" in line or marker in line:
                print(line.decode(errors="replace"), flush=True)
            if b"cut here" in line and not booted:
                deadline = time.monotonic() + 8
            if b"Timeout, ACK not received" in line and deadline is None:
                raise SystemExit("No preloader acknowledgement. The RAM program did not start. "
                                 "Check that LOADER selects the preloader for this phone.")
            if b"S75: PMIC read failed" in line:
                raise SystemExit("PMIC unavailable. No USB attempt was made.")
            if marker in line:
                return line
            if b"FW89 " in line or b"last turn-off " in line or b"at start, start reason " in line:
                if not booted:
                    print("FW89 restarted during the probe. Stop swapping cables.", flush=True)
                    deadline = time.monotonic() + 5
                    booted = True
                if b"last turn-off " in line or b"at start, start reason " in line:
                    print(line.decode(errors="replace"), flush=True)
    if booted:
        raise SystemExit("FW89 startup detected. The RAM report was lost.")
    if marker == b"S75 RESULT ":
        raise SystemExit("No UART result. The probe may have stopped or the return path failed.")
    raise SystemExit("Checkpoint missing. Do not swap cables. Keep the last UART lines.")


def watch(before, duration):
    print("\nSWAP NOW. Move the phone from UART to native USB.", flush=True)
    print(f"Watching Linux for 1209:0001 for up to {duration} seconds.", flush=True)
    deadline = time.monotonic() + duration
    while time.monotonic() < deadline:
        new = devices() - before
        if new:
            print(f"PASS. Linux enumerated 1209:0001 on {min(new)[0]}.", flush=True)
            return True
        time.sleep(0.1)
    print(f"No new 1209:0001 in {duration} seconds.", flush=True)
    return False


def summarize_result(line):
    """Decode only the native cable interval. Power is sampled at each second's end."""
    fields = dict(item.split("=", 1) for item in line.decode("ascii", "replace").split() if "=" in item)
    power, lines = fields.get("power", ""), fields.get("lines", "")
    if fields.get("start") == "0":
        return "The phone could not start the CDC controller."
    if fields.get("configured") == "1":
        return "The phone reached USB configuration."
    if fields.get("addressed") == "1":
        return "The host assigned an address. Configuration did not complete."
    try:
        events = int(fields["events"], 16)
        setup = int(fields["setup"], 16)
    except (KeyError, ValueError):
        return "Incomplete cable report. Check the raw UART line."
    if setup != 0xffff or events & 0x20:
        return "The phone saw a SETUP request but no assigned address."
    if len(power) != 16 or len(lines) != 16 or set(power) - set("01?"):
        return "Incomplete cable report. Check the raw UART line."
    if "1" not in power:
        return "No USB power detected at the sample points. No SETUP request observed."
    # Ignore the insertion interval. Its bitmask can contain a transient J
    # or a reset indication just from the transition to SE0.
    steady = [lines[i] for i in range(1, len(power)) if power[i-1:i+1] == "11"]
    if not steady:
        return "USB power detected too briefly to assess idle. No SETUP request observed."
    if set(steady) == {"1"}:
        return (f"Both lines read low (SE0) in all {len(steady)} intervals bounded by USB power samples. "
                "No SETUP request observed. Check the D+ pull-up path.")
    return "USB power detected, but no SETUP request observed. Check the sampled line states."


def run_probe(proc):
    wait_line(proc, b"keep UART connected", None)
    print("Checking USB startup and UART return. Leave UART connected.", flush=True)
    reply = wait_line(proc, b"S75 SELF ", 18, request=True)
    if not all(field in reply.split() for field in (b"start=1", b"detach=1")):
        raise SystemExit("USB self-test failed. Leave the UART cable connected.")
    wait_line(proc, b"S75: starting cable test", 3)
    deadline = time.monotonic() + 17
    found = watch(devices(), 17)
    time.sleep(max(0, deadline - time.monotonic()))
    print("\nSWAP BACK. Move the phone to UART. Leave the PC end attached.", flush=True)
    line = wait_line(proc, b"S75 RESULT ", 42, request=True)
    print(summarize_result(line))
    return found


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
    selected = preloader_path(os.environ["LOADER"]) if "LOADER" in os.environ else None
    if selected:
        if loader.suffix != ".js":
            raise SystemExit("The FW89-hw Node.js dependencies must be installed to select a preloader.")
        print(f"Selected preloader {selected}. Phone compatibility is unverified.", flush=True)
    if args.check:
        return
    if not USB.is_dir():
        raise SystemExit("Run on a Linux host with /sys/bus/usb/devices available.")
    port = uart_port()
    print(f"Connect the powered-off S75 to UART {port}.", flush=True)
    print("At 'Waiting for BootROM', briefly press the red power key.", flush=True)
    if (probe or selected) and loader.suffix == ".js":
        if probe:
            print("Keep UART connected until the self-test has finished.", flush=True)
        host = loader.parent
        command = ["node", str(HERE / "probe.mjs"), str(host), str(port), str(payload)]
        if selected:
            command.append(str(selected))
    else:
        runtime = "bash" if loader.suffix == ".sh" else "node"
        command = [runtime, str(loader), "-d", str(port), "--speed", "115200", str(payload)]
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as proc:
        try:
            if probe:
                found = run_probe(proc)
            else:
                wait_line(proc, BANNER, None)
                found = watch(devices(), 60)
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    proc.kill()
    if not found:
        raise SystemExit(1)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        raise SystemExit("Stopped.")
