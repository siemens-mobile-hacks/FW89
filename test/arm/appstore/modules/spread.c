/* SPDX-License-Identifier: MIT */
/* The library "spread": words with the address of the core's core_value, each in an erase block of
 * its own, one of them after the imports' veneers, and a call. With CALLER, a console program that
 * uses it. */
#include <stdio.h>

#include <fw89/package.h>

#ifdef CALLER
FW89_CONSOLE_PROGRAM("reader", "1.0");
FW89_REQUIRES("spread", "1.0");
extern int spread_sum(void);

int main(void) {
	printf("sum %d\n", spread_sum());
	return 0;
}
#else
FW89_LIBRARY("spread", "1.0");
FW89_EXPORT(spread_sum);
extern int core_value;
int core_add(int a, int b);

struct part {
	char pad[66000];
	const int *value;
};
static const struct part part[2] = {{.value = &core_value}, {.value = &core_value}};
static volatile struct part variable = {.pad = {1}, .value = &core_value};
static volatile unsigned parts = 2;
/* They point into the module, so a relink in place leaves them alone. */
static const char *const volatile own[600] = {[0 ... 599] = part[1].pad};

int spread_sum(void) {
	int sum = *variable.value;
	for (unsigned i = 0; i < parts; i++)
		sum = core_add(sum, *part[i].value);
	return sum + *own[parts];
}
#endif
