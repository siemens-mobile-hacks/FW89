/* SPDX-License-Identifier: MIT */
/* fw89_sim_info() in words: the same text for the screen, the console and the saved file. */
#pragma once

#include <stddef.h>

#include <fw89/system/sim.h>

enum sim_numbers {
	SIM_NUMBERS_NONE,  /* neither ICCID nor IMSI: the console's lines go into the log */
	SIM_NUMBERS_START, /* the issuer's and the network's digits */
	SIM_NUMBERS_WHOLE,
};

/* For a person: headings behind FW89_TEXT_VIEW_HEADING, times of the day. For a file: also the uptime.
 */
enum sim_reader {
	SIM_READER_SCREEN,
	SIM_READER_FILE
};

#define SIM_TEXT_SIZE 9216u

size_t sim_text(const struct fw89_sim_info *i, enum sim_numbers numbers, enum sim_reader reader,
        char *out, size_t size);
