#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""As many contacts as the phone holds, for test/ui/contacts-full.walk: contacts_file.py FILE."""

import pathlib
import sys

LIMIT = 1000  # FW89_CONTACT_MAX_COUNT

cards = [f"BEGIN:VCARD\r\nVERSION:2.1\r\nN:Person {i:03}\r\nTEL:55{i:05}\r\nEND:VCARD\r\n" for i in range(LIMIT)]
path = pathlib.Path(sys.argv[1])
path.parent.mkdir(parents=True, exist_ok=True)
path.write_text("".join(cards), newline="")
