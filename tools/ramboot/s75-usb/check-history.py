# SPDX-License-Identifier: MIT
"""Compare an S75 FW89 log with Linux kernel messages on standard input."""

import argparse
import re
import sys
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("phone_log", type=Path)
    args = parser.parse_args()
    log = args.phone_log.read_text(errors="replace")
    ids = set(re.findall(r"\bimei: ([0-9]{15}) \(otp\b", log))
    if len(ids) != 1:
        parser.error("Expected a log with one distinct 15-digit OTP identifier")
    target = ids.pop()
    pending = {}
    devices = serials = matches = 0
    for n, line in enumerate(sys.stdin):
        if "-- Boot " in line or "-- Reboot --" in line:
            pending.clear()
        event = re.search(r"\busb (\d+-\d+(?:\.\d+)*): (.*)", line)
        if not event:
            continue
        port, msg = event.groups()
        if msg.startswith(("new ", "USB disconnect", "reset ", "New USB device found")):
            pending.pop(port, None)
        if re.match(r"New USB device found, idVendor=11f5, idProduct=0004\b", msg, re.I):
            pending[port] = n
            devices += 1
        if msg.startswith("SerialNumber:") and port in pending and n - pending.pop(port) <= 32:
            serials += 1
            matches += msg.split(":", 1)[1].strip() == target
    print(f"Siemens 11f5:0004 records {devices}, with serial {serials}, exact matches {matches}")
    if not matches:
        print("No match is inconclusive. History may be incomplete or the serial format may differ.")


if __name__ == "__main__":
    main()
