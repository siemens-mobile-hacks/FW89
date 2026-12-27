/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD phones' Start piece (doc/sgold-start.md): the sector at 0xA0080000, which starts this
 * firmware and is older than it on most phones. Installed images only.
 */
#pragma once

/* The number of the Start in the phone, 0 if something else started this firmware. *NEEDED: the
 * lowest one it wants. */
unsigned platform_start_piece(unsigned *needed);
