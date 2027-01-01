#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Three missed items that had no room, for test/ui/missed-more.walk: missed_file.py FILE
(struct missed_file in ui/sdk/missed.c)."""

import pathlib
import struct
import sys

MORE = 3

body = struct.pack("<II33s3xII", 0, 0, b"", MORE, 0)
check = 2166136261
for byte in body:
    check = (check ^ byte) * 16777619 & 0xFFFFFFFF
path = pathlib.Path(sys.argv[1])
path.parent.mkdir(exist_ok=True)
path.write_bytes(struct.pack("<II", 0x3153494D, check) + body)
