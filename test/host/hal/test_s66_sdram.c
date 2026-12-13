/* SPDX-License-Identifier: MIT */
#include "s66_sdram.h"

int main(void) {
	const uint32_t valid[] = {0x0087CFFF, 0x008FDFFF, 0x0097EFFF, 0x009FFFFF};
	for (unsigned i = 0; i < 4; ++i) {
		if (!s66_loader_timing(valid[i]))
			return 1;
		for (unsigned bit = 0; bit < 32; ++bit)
			if (s66_loader_timing(valid[i] ^ (UINT32_C(1) << bit)))
				return 2;
		for (unsigned page = 0; page < 8; ++page) {
			uint32_t word = (valid[i] & ~(7u << 19)) | (page << 19);
			if (s66_loader_timing(word) != (i == page))
				return 3;
		}
	}
	return s66_loader_timing(0x20D52070) ? 4 : 0;
}
