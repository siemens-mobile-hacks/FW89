/* SPDX-License-Identifier: MIT */
/* The layout and power-cut fakes program instantly. The Intel and AMD chip models exercise
 * the scheduler and its bus cycles. */
#pragma once

int hal_cfi_program_start(
        const struct hal_cfi_chip *chip, uint32_t addr, const void *src, size_t len) {
	return hal_cfi_program(chip, addr, src, len);
}

int hal_cfi_program_poll(void) {
	abort();
}

int hal_cfi_program_next(void) {
	abort();
}

enum hal_cfi_access hal_cfi_program_access(uint32_t addr, uint32_t len, bool suspend) {
	(void)addr;
	(void)len;
	(void)suspend;
	abort();
}

void hal_cfi_program_resume(void) {
	abort();
}

void hal_sched_yield(void) {
	abort();
}
