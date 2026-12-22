#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check the first S75 hot plug in a timed PMIC,GPIO,SCU,CGU,USB emulator trace."""

import argparse
from pathlib import Path
import re


ACCESS = re.compile(
    r"^\[\s*(\d+\.\d+)\] \[(?:USB|PMIC|GPIO|CGU|SCU)\]\s+(READ|WRITE)\[\d+\] "
    r"[0-9A-F]+: ([0-9A-F]+) \((\w+)\)")
SUPPLY = "PMIC_SUPPLY_ENABLE_2"
TX = "GPIO_PIN12_AC_TX"
SWITCH = "GPIO_PIN53_SERIAL_EN"


def check(lines):
    regs = {}
    steps = {}
    for line in lines:
        m = ACCESS.match(line)
        if not m:
            continue
        stamp, op, raw, name = m.groups()
        t, value = float(stamp), int(raw, 16)
        if op == "READ":
            if "attach" in steps and name in ("USB_SETUP_PACKET0", "USB_SETUP_PACKET1"):
                index = int(name[-1])
                key = f"setup{index}"
                if key not in steps:
                    if value != (0x80, 0x06)[index]:
                        raise ValueError(f"unexpected first {name} = {raw}")
                    steps[key] = t
            continue
        prev = regs.get(name, 0)
        regs[name] = value
        if "attach" in steps:
            if name == SUPPLY and not value & 2:
                break
            if name == "USB_EVENT_INT_STATUS" and value == 8:
                steps.setdefault("reset", t)
            if name == "USB_DEVICE_ADDRESS" and value & 127:
                steps["address"] = t
                break
            continue
        if name == TX and value == 0x100:
            steps["release"] = t
        if name == "SCU_RST_REQ" and value & 0x200:
            steps["assert"] = t
        if name == "SCU_RST_REQ" and prev & 0x200 and not value & 0x200:
            steps["clear"] = t
        if name == "USB_CLC" and value == 0x100:
            steps["clock"] = t
        if name == SWITCH and value == 0x500:
            steps["isolate"] = t
        if name == "USB_CFG" and value == 3:
            steps["phy"] = t
        if name == "USB_CONTROL" and value == 1:
            steps["enable"] = t
        if name == SUPPLY and value == 0x0b:
            if prev != 9:
                raise ValueError(f"unexpected prior supply {prev:02x}")
            osc = regs.get("CGU_OSC", 0)
            n, m = (osc >> 16) & 63, (osc >> 24) & 15
            if 26 * (n + 1) != 104 * (m + 1):
                raise ValueError("expected a 104 MHz PLL")
            # Only compare shared fields. The rest also controls CPU, card and DMA.
            for reg, mask, expected in (
                ("CGU_OSC", 0x1111, 0x1111), ("CGU_CON0", 0xff000000, 0x11000000),
                ("CGU_CON2", 0xc000, 0x8000), ("CGU_CON3", 0x03000000, 0x01000000),
                (TX, 0xffff, 0x100), (SWITCH, 0xffff, 0x500), ("USB_CLC", 0xffff, 0x100),
                ("USB_CFG", 0xff, 3), ("USB_CONTROL", 0xff, 1), ("USB_DEVICE_ADDRESS", 127, 0),
                ("USB_EP_ENABLE_LOW", 1, 1), ("USB_EVENT_INT_ENABLE", 0x28, 0x28),
                ("USB_GLOBAL_INT_ENABLE", 0x26, 0x26),
            ):
                if reg not in regs or regs[reg] & mask != expected:
                    raise ValueError(f"unexpected or missing {reg} at pull-up")
            steps["attach"] = t

    order = "release assert clear clock isolate phy enable attach reset setup0 setup1 address".split()
    for key in order:
        if key not in steps:
            raise ValueError(f"missing {key} on first attachment")
    if [steps[key] for key in order] != sorted(steps.values()):
        raise ValueError("unexpected order " + " ".join(sorted(steps, key=steps.get)))
    return " ".join(f"{key}={(steps[key] - steps['attach']) * 1000:.3f}"
                    for key in ("release", "isolate", "reset", "setup0", "address"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path, nargs="+")
    args = parser.parse_args()
    failed = False
    print("Milliseconds relative to PMIC 07=0B. First SETUP must start 80 06.")
    for trace in args.trace:
        try:
            with trace.open(errors="replace") as lines:
                print(trace.name, check(lines))
        except (ValueError, OSError) as exc:
            failed = True
            print(trace.name, "FAIL", exc)
    raise SystemExit(int(failed))


if __name__ == "__main__":
    main()
