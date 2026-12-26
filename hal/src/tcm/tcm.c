/* SPDX-License-Identifier: MIT */
#include <hal/tcm.h>
#include <stdint.h>

#define TCM_STATUS_DTCM (1u << 16)
#define REGION_ENABLE 1u
#define REGION_SIZE_MASK (0xFu << 2)
#define REGION_SIZE_8K (4u << 2)

void *hal_dtcm_on(void) {
	uint32_t status, region;
	__asm__ volatile("mrc p15, 0, %0, c0, c0, 2" : "=r"(status));
	if (!(status & TCM_STATUS_DTCM))
		return NULL;
	__asm__ volatile("mcr p15, 0, %0, c9, c1, 0" : : "r"(HAL_DTCM_BASE | REGION_ENABLE));
	__asm__ volatile("mrc p15, 0, %0, c9, c1, 0" : "=r"(region));
	/* The size field is the CPU's own and read-only. */
	if ((region & REGION_SIZE_MASK) != REGION_SIZE_8K || !(region & REGION_ENABLE))
		return NULL;
	volatile uint32_t *mem = (volatile uint32_t *)HAL_DTCM_BASE;
	const uint32_t words = HAL_DTCM_SIZE / sizeof(*mem);
	for (uint32_t i = 0; i < words; i++)
		mem[i] = i * 0x9E3779B9u;
	for (uint32_t i = 0; i < words; i++) {
		if (mem[i] != i * 0x9E3779B9u)
			return NULL;
		mem[i] = 0;
	}
	return (void *)HAL_DTCM_BASE;
}
