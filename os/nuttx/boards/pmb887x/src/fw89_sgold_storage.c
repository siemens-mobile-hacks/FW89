/* SPDX-License-Identifier: MIT */
#include <nuttx/config.h>

#include <stddef.h>
#include <syslog.h>

#include <nuttx/fs/fs.h>

#include "fw89_sgold_storage.h"

int fw89_sgold_storage(void) {
	static const char *const dirs[] = {"/tmp", "/data", "/cache", "/config"};

	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		int ret = nx_mount(NULL, dirs[i], "tmpfs", 0, NULL);
		if (ret < 0) {
			syslog(LOG_ERR, "sgold: tmpfs %s failed %d\n", dirs[i], ret);
			return ret;
		}
	}
	syslog(LOG_INFO, "sgold: /tmp /data /cache /config in RAM\n");
	return 0;
}
