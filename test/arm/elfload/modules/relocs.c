/* SPDX-License-Identifier: MIT */
/* A console module with every relocation the compiler makes: ARM and Thumb calls both ways,
 * calls and pointers to imports (ARM and Thumb ones), a data import, .data, .bss and .rodata. */
#include <stdio.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("relocs", "1.0");
FW89_STACK_SIZE(8192);

extern int core_add(int a, int b); /* Thumb in the core */
extern int core_mul(int a, int b); /* ARM in the core */
extern int core_value;
extern int asm_rel32(void);
extern int asm_pc24(int x);
extern int asm_tail(int x);

static int counter;
static int data_init = 5;
static int (*const ops[])(int, int) = {core_add, core_mul};

__attribute__((noinline)) int arm_local(int x) {
	return x * 2;
}

__attribute__((target("thumb"), noinline)) static int thumb_helper(int x) {
	return x + 1000;
}

__attribute__((target("thumb"), noinline)) static int thumb_local(int x) {
	return thumb_helper(core_add(x, 100));
}

__attribute__((target("thumb"), noinline)) int thumb_calls_arm(int x) {
	return arm_local(x) + core_mul(x, 3);
}

static int (*fp_thumb)(int) = thumb_local;

int main(int argc, char **argv) {
	printf("add %d\n", core_add(2, 3));
	printf("ops %d %d\n", ops[0](4, 5), ops[1](4, 5));
	printf("value %d\n", core_value + 1);
	counter++;
	printf("bss %d data %d\n", counter, data_init);
	printf("thumb %d %d\n", thumb_local(1), fp_thumb(2));
	printf("t2a %d\n", thumb_calls_arm(21));
	printf("rel32 %d pc24 %d tail %d\n", asm_rel32(), asm_pc24(7), asm_tail(8));
	printf("args %d %s\n", argc, argc > 1 ? argv[1] : "-");
	return 3;
}
