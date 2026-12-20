/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* NuttX printf omits floating point on these phones. Format a finite binary64
 * as %g with 1..17 significant digits. Expand its exact decimal integer in base
 * 10000, multiplying by 5 instead of dividing by 2 for negative exponents.
 * The largest integer is (2^53-1)*5^1074, at most 767 digits. */
static inline void decimal(char out[32], double value, int precision) {
	if (value == 0) {
		strcpy(out, "0");
		return;
	}
	uint64_t bits;
	memcpy(&bits, &value, sizeof(bits));
	if (bits >> 63)
		*out++ = '-';
	int exponent = (bits >> 52) & 2047;
	uint64_t mantissa = bits & ((1ULL << 52) - 1);
	if (exponent)
		mantissa |= 1ULL << 52;
	int power = (exponent ? exponent : 1) - 1075;
	while (power < 0 && !(mantissa & 1)) {
		mantissa >>= 1;
		power++;
	}
	uint16_t blocks[192];
	int n = 0;
	while (mantissa) {
		blocks[n++] = mantissa % 10000;
		mantissa /= 10000;
	}
	int scale = power < 0 ? power : 0;
	while (power) {
		unsigned factor = 1;
		while (power && factor < 65536) {
			if (power > 0) {
				factor *= 2;
				power--;
			} else {
				factor *= 5;
				power++;
			}
		}
		unsigned carry = 0;
		for (int i = 0; i < n; i++) {
			unsigned v = blocks[i] * factor + carry;
			blocks[i] = v % 10000;
			carry = v / 10000;
		}
		while (carry) {
			blocks[n++] = carry % 10000;
			carry /= 10000;
		}
	}
	char digits[18];
	int len = 0;
	int sticky = 0;
	for (int i = n - 1; i >= 0; i--) {
		for (int divisor = 1000; divisor; divisor /= 10) {
			int digit = blocks[i] / divisor % 10;
			if (!len && !digit)
				continue;
			if (len <= precision)
				digits[len] = '0' + digit;
			else
				sticky |= digit;
			len++;
		}
	}
	int exp = len + scale - 1;
	if (len > precision) {
		len = precision;
		char next = digits[len];
		if (next > '5' || (next == '5' && (sticky || (digits[len - 1] & 1)))) {
			while (len && digits[len - 1] == '9')
				len--;
			if (!len) {
				digits[len++] = '1';
				exp++;
			} else
				digits[len - 1]++;
		}
	}
	while (len > 1 && digits[len - 1] == '0')
		len--;
	int scientific = exp < -4 || exp >= precision;
	int point = scientific ? 1 : exp + 1;
	char *p = out;
	if (point <= 0)
		*p++ = '0';
	for (int i = point < 0 ? point : 0; i < len || i < point; i++) {
		if (i == point)
			*p++ = '.';
		*p++ = i < 0 || i >= len ? '0' : digits[i];
	}
	if (scientific)
		snprintf(p, 8, "e%c%02d", exp < 0 ? '-' : '+', (exp < 0 ? -exp : exp) % 1000);
	else
		*p = 0;
}
