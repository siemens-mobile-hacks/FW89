/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/system/target.h>

/* What digit KEY (1 to 9) does when it is held; id "" for nothing. */
int speed_read(unsigned key, struct fw89_target *t);
/* t NULL or id "": nothing. -EINVAL for a number with other characters than digits and a leading
   "+". */
int speed_write(unsigned key, const struct fw89_target *t);
/* Settings reset: apps and pages go, the user's phone numbers stay. */
int speed_reset(void);
