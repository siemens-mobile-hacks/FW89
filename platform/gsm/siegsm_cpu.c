/* SPDX-License-Identifier: MIT */
/* SieGSM's CPU clock requests (siegsm/port/l1hw.h) on FW89's governor (platform/cpu.h): layer 1 and
 * the SIM driver both ask. */
#include <platform/cpu.h>
#include <siegsm/port/l1hw.h>

void l1hw_cpu_request(enum l1hw_cpu_client client, enum l1hw_cpu_level level) {
	static const enum cpu_client clients[] = {[L1HW_CPU_L1] = CPU_CLIENT_L1,
	        [L1HW_CPU_RADIO] = CPU_CLIENT_RADIO,
	        [L1HW_CPU_SIM] = CPU_CLIENT_SIM};
	static const enum cpu_level levels[] = {[L1HW_CPU_LOW] = CPU_LEVEL_6M5,
	        [L1HW_CPU_52M] = CPU_LEVEL_52M,
	        [L1HW_CPU_104M] = CPU_LEVEL_104M};

	cpu_request(clients[client], levels[level]);
}
