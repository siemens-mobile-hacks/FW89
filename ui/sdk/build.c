/* SPDX-License-Identifier: MIT */
#include "ui/build.h"

#include "fw89_build.h"
#include "sdk_port.h"

#define FIRST_BLOCK __attribute__((section(".fw89.build")))

const char ui_build_commit[] FIRST_BLOCK = FW89_BUILD_COMMIT;
const char ui_build_date[] FIRST_BLOCK = FW89_BUILD_DATE;

const char *sdk_port_build(const char **date) {
	*date = ui_build_date;
	return ui_build_commit;
}
