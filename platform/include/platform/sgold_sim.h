/* SPDX-License-Identifier: MIT */
/* The SIM card on the CX70, read once at the start and logged (platform/gsm/sgold_sim.c). */
#pragma once

#include <stddef.h>

/* Starts the reading on its own thread; nothing on the other SGOLD phones. */
void sgold_sim_start(void);
/* One receive-only look at the GSM cells around, printed ("fw89 cell-scan", sgold_cell.c): about
 * 35 s. The cells tell where the phone is. 0, -ENODEV on other phones or the radio's error. */
int sgold_cell_scan(void);

/* 1 with the card's operator name (its masked number without one), 0 when no card answered,
 * -1 before the reading ends and on other phones. */
int sgold_sim_name(char *buf, size_t len);
