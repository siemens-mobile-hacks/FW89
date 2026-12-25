// SPDX-License-Identifier: MIT
/* hal/src/cfi/cfi_bus.c on the host: the EBU window registers and the bus cycles (amd_chip.h). */
#pragma once

#include <stdint.h>

#include "amd_chip.h"

uint32_t hal_stm_us(void);
#define STM_TIM0 hal_stm_us()

#define EBU_ADDRSEL(n)      (amd_ebu_addrsel[(n)])
#define EBU_ADDRSEL_REGENAB (1u << 0)
#define EBU_BUSCON(n)       (amd_ebu_buscon[(n)])
#define EBU_BUSCON_WRITE    (1u << 31)

#define CFI_STORE16(addr, value) amd_chip_write((addr), (value))
#define CFI_LOAD16(addr)         amd_chip_read(addr)
