/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "text/text.h"

/* Base letters of U+00C0-U+00FF and U+0100-U+017F; ×, ÷ and þ stay themselves. */
static const char latin1_base[65] =
        "aaaaaaaceeeeiiiidnooooo\xd7ouuuuy\xfesaaaaaaaceeeeiiiidnooooo\xf7ouuuuy\xfey";
static const char latin_ext_a_base[129] = "aaaaaaccccccccdd"
                                          "ddeeeeeeeeeegggg"
                                          "gggghhhhiiiiiiii"
                                          "iiiijjkkklllllll"
                                          "lllnnnnnnnnnoooo"
                                          "oooorrrrrrssssss"
                                          "ssttttttuuuuuuuu"
                                          "uuuuwwyyyzzzzzzs";

uint32_t tx_fold(uint32_t cp) {
	if (cp >= 'A' && cp <= 'Z')
		return cp + 0x20;
	if (cp < 0xC0)
		return cp;
	if (cp <= 0xFF)
		return (uint8_t)latin1_base[cp - 0xC0];
	if (cp <= 0x17F)
		return (uint8_t)latin_ext_a_base[cp - 0x100];
	if (cp >= 0x391 && cp <= 0x3A9 && cp != 0x3A2)
		return cp + 0x20;
	if (cp == 0x3C2) /* final sigma */
		return 0x3C3;
	if (cp == 0x400 || cp == 0x401 || cp == 0x450 || cp == 0x451)
		return 0x435;
	if (cp >= 0x400 && cp <= 0x40F)
		return cp + 0x50;
	if (cp >= 0x410 && cp <= 0x42F)
		return cp + 0x20;
	if ((cp >= 0x460 && cp <= 0x481) || (cp >= 0x48A && cp <= 0x4BF) ||
	        (cp >= 0x4D0 && cp <= 0x4FF))
		return cp | 1;
	if (cp >= 0x4C1 && cp <= 0x4CE && (cp & 1))
		return cp + 1;
	return cp;
}

static bool is_digit(char c) {
	return c >= '0' && c <= '9';
}

int tx_collate(const char *a, const char *b) {
	const char *pa = a, *pb = b;

	while (*pa && *pb) {
		if (is_digit(*pa) && is_digit(*pb)) {
			const char *ea, *eb;
			while (*pa == '0' && is_digit(pa[1]))
				pa++;
			while (*pb == '0' && is_digit(pb[1]))
				pb++;
			for (ea = pa; is_digit(*ea); ea++)
				;
			for (eb = pb; is_digit(*eb); eb++)
				;
			size_t la = (size_t)(ea - pa), lb = (size_t)(eb - pb);
			if (la != lb)
				return la < lb ? -1 : 1;
			int c = memcmp(pa, pb, la);
			if (c)
				return c < 0 ? -1 : 1;
			pa = ea;
			pb = eb;
			continue;
		}
		uint32_t ca = tx_fold(tx_utf8_next(&pa));
		uint32_t cb = tx_fold(tx_utf8_next(&pb));
		if (ca != cb)
			return ca < cb ? -1 : 1;
	}
	if (*pa || *pb)
		return *pa ? 1 : -1;
	int c = strcmp(a, b);
	return c < 0 ? -1 : c > 0;
}
