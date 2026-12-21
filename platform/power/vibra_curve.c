/* SPDX-License-Identifier: MIT */
/* EELITE 147 and PASIC drive conversion (doc/hw/vibra.md). */
#include <errno.h>
#include <platform/vibra.h>

bool vibra_parse(struct vibra_cal *cal, const uint8_t *data, uint32_t size) {
	cal->n = 0;
	if (size < 10 || data[0] > 1 || !data[1] || data[1] > 10)
		return false;
	unsigned pos = 10;
	for (unsigned i = 0; i < data[1]; i++) {
		if (size - pos < 5)
			return false;
		struct vibra_curve *c = &cal->curves[i];
		c->n = data[pos];
		c->low = (data[pos + 1] << 8) | data[pos + 2];
		c->step = (data[pos + 3] << 8) | data[pos + 4];
		pos += 5;
		if (c->n < 2 || c->n > 5 || size - pos < c->n || !c->step ||
		    c->low + (c->n - 1) * c->step > UINT16_MAX)
			return false;
		for (unsigned j = 0; j < c->n; j++) {
			unsigned level = data[pos++];
			if (level > 100 || (j && level > c->level[j - 1]))
				return false;
			c->level[j] = level;
		}
	}
	cal->n = data[1];
	return true;
}

int vibra_code(const struct vibra_cal *cal, unsigned strength, int mv, int dk) {
	if (!cal->n || strength > 100)
		return -EINVAL;
	unsigned step = 100 / cal->n;
	if (strength < step)
		return 0;
	if (mv <= 0 || mv > 4300 || dk < 2630 || dk > 3280)
		return -ERANGE;
	unsigned row = 0;
	while (row + 1 < cal->n && strength >= (row + 1) * step + step / 2)
		row++;
	const struct vibra_curve *c = &cal->curves[row];
	unsigned level = c->level[0];
	for (unsigned i = 1; i < c->n && mv > c->low; i++) {
		int offset = mv - c->low - (int)(i - 1) * c->step;
		if (offset <= c->step) {
			level -= offset * (level - c->level[i]) / c->step;
			break;
		}
		level = c->level[i];
	}
	return (int)(level * 84 / 100);
}
