// SPDX-License-Identifier: MIT
/* hal/src/cfi/cfi_bus.c on the host: the EBU window registers and the bus cycles (intel_chip.h). */
#pragma once

#include <stdint.h>

#include "intel_chip.h"

uint32_t hal_stm_us(void);
#define STM_TIM0 hal_stm_us()

#define EBU_ADDRSEL(n)      ((n) == 0 ? CHIP_BASE | 1u : 0u)
#define EBU_ADDRSEL_REGENAB (1u << 0)
#define EBU_BUSCON(n)       (intel_ebu_buscon[(n)])
#define EBU_BUSCON_WRITE    (1u << 31)

#define CFI_STORE16(addr, value) intel_write((addr), (value))
#define CFI_LOAD16(addr)         intel_read(addr)
