/* SPDX-License-Identifier: MIT */
/* The boards' personalities (personality.h). The S68 runs the S75's DSP code. */
#include <stddef.h>
#include <string.h>

#include "personality.h"

static const struct dsp_personality personalities[] = {
        {.name = "e71-0801", .volume = 10, .fw89_code = true, .midi_channels = 2},
        {.name = "el71-0801", .volume = 10, .fw89_code = true, .midi_channels = 2},
        {.name = "s75-0801", .volume = 12, .synthesis_only = true, .midi_channels = 1},
};

const struct dsp_personality *dsp_personality(const char *name) {
	for (size_t i = 0; i < sizeof(personalities) / sizeof(personalities[0]); i++)
		if (strcmp(personalities[i].name, name) == 0)
			return &personalities[i];
	return NULL;
}
