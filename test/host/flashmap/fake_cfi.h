// SPDX-License-Identifier: MIT
#pragma once

#include <setjmp.h>
#include <stdint.h>

/* The whole flash window, FW89_FLASH_SIZE bytes at FW89_FLASH_BASE. */
extern uint8_t *fake_flash;
extern unsigned fake_erases, fake_programs, fake_unlocked_now;
extern jmp_buf fake_panic_jmp;
extern char fake_panic_msg[256];

void fake_init(void);

/* platform/flashmap reads the CPU's flash window through this. */
#define FLASHMAP_PTR(a) ((const void *)(fake_flash + ((a) - 0xA0000000u)))
