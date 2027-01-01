/* SPDX-License-Identifier: MIT */
/* The S66 shell image has no Java. */
#include <string.h>

#include <fw89/system/jars.h>

bool jars_get(struct jars *l) {
	(void)l;
	return false;
}

void jars_put(struct jars *l) {
	memset(l, 0, sizeof(*l));
}
