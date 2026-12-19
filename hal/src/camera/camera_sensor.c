/* SPDX-License-Identifier: MIT */
/* Direct-CIF modules, doc/hw/camera-stock.md. */
#include <errno.h>
#include <hal/os.h>
#include "sensor.h"

#define OMNI   0x30
#define MICRON 0x5d

static int page(uint8_t number) {
	uint8_t value[] = {0, number};
	return camera_transfer(MICRON, 0xf0, false, value, 2);
}

static int identify(uint8_t id) {
	uint8_t value[2];
	int ret;
	if (id == 10) {
		ret = page(0);
		if (!ret)
			ret = camera_transfer(MICRON, 0xff, true, value, 2);
		if (ret)
			return ret;
		return value[0] == 0x14 && value[1] == 0x3a ? 0 : -ENODEV;
	}
	if (id != 8 && id != 9)
		return -EINVAL;
	ret = camera_transfer(OMNI, 10, true, value, 1);
	if (ret || value[0] != 0x96)
		return ret ? ret : -ENODEV;
	ret = camera_transfer(OMNI, 11, true, value, 1);
	if (ret)
		return ret;
	return value[0] == (id == 8 ? 0x57 : 0x52) ? 0 : -ENODEV;
}

int camera_probe(const struct camera_script *list, const struct camera_script **found) {
	*found = NULL;
	for (; list->id; list++) {
		int ret = identify(list->id);
		if (!ret) {
			*found = list;
			return 0;
		}
		hal_log(HAL_LOG_INFO, "camera: probe %u failed %d", list->id, ret);
		if (ret != -EIO && ret != -ENODEV)
			return ret;
	}
	return -ENODEV;
}

int camera_program(const struct camera_script *sensor) {
	bool paged = sensor->id == 10;
	size_t stride = paged ? 4 : 2;
	const uint8_t *p = sensor->data;
	size_t left = sensor->size;
	for (int table = 0; table < (paged ? 9 : 5); table++) {
		int current = -1;
		if (!left || !*p || *p * stride > left - 1)
			return -EINVAL;
		unsigned count = *p++;
		left -= 1 + count * stride;
		for (; count; count--, p += stride) {
			if (p[0] == 0xff && (!paged || p[1] == 0xff)) {
				unsigned ticks = paged ? p[2] | (p[3] << 8) : p[1];
				hal_msleep((ticks * 4615u + 999) / 1000);
				continue;
			}
			if (paged && current != p[1]) {
				int ret = page(p[1]);
				if (ret)
					return ret;
				current = p[1];
			}
			uint8_t value[] = {paged ? p[3] : p[1], paged ? p[2] : 0};
			int ret = camera_transfer(paged ? MICRON : OMNI, p[0], false, value, paged ? 2 : 1);
			if (ret) {
				hal_log(HAL_LOG_ERR, "camera: startup step %d reg %02x failed %d", table, p[0],
				        ret);
				return ret;
			}
		}
	}
	return left ? -EINVAL : 0;
}
