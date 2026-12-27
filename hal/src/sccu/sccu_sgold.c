/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD's sleep routine, from doc/hw/sgold-sleep.md facts 6 to 13: one routine with the stocks'
 * three orders and, by the RF strap, their second variant. tools/re/stock_sgold_sleep.py runs it
 * beside each stock's.
 *
 * It runs from the ITCM, as the stocks' does, and has to: the second variant turns the AHB's clock off
 * before it waits (CGU_CON1 = 01110001), so nothing but the TCM can be read there. So it is one block
 * of position-independent code, which hal_sccu_init() copies.
 */
#include <board.h>
#define FW89_REGS_PMB8875
#include "sccu_sgold.h"

/* The routine's registers; r12 is the wait's. */
#define R(name) R_##name
#define R_n     "r0"
#define R_fl    "r1"
#define R_t     "r2"
#define R_u     "r3"
#define R_end   "r4"
#define R_con1  "r5"
#define R_con2  "r6"
#define R_osc   "r7"
#define R_sccu  "r8"
#define R_cgu   "r9"
#include "sccu_steps.h"

#define N_ORDER_B 4
#define N_ORDER_C 8
#define N_SECOND  16
_Static_assert(N_ORDER_B == SGOLD_SLEEP_ORDER_B && N_ORDER_C == SGOLD_SLEEP_ORDER_C &&
                       N_SECOND == SGOLD_SLEEP_SECOND && FLAG_STICK == SGOLD_SLEEP_STICK,
        "sccu_sgold.h");
_Static_assert(SCCU_BASE == 0xF4600000 && CGU_BASE == 0xF4500000, "bases");

/* CGU_CON1 and CON2 as they were found; orders B and C the other way round. */
#define CLOCKS_BACK                                                                                \
	"tst " R(fl) ", #" S(N_ORDER_B) " | " S(N_ORDER_C) "\n\t"                                       \
	"streq " R(con1) ", [" R(cgu) ", #" S(CGU_CON1_OFF) "]\n\t"                                      \
	"str " R(con2) ", [" R(cgu) ", #" S(CGU_CON2_OFF) "]\n\t"                                        \
	"strne " R(con1) ", [" R(cgu) ", #" S(CGU_CON1_OFF) "]\n\t"

__asm__("\t.section .text.sgold_sleep_routine, \"ax\", %progbits\n"
        "\t.arm\n"
        "\t.p2align 5\n"
        "\t.global sgold_sleep_routine\n"
        "\t.type sgold_sleep_routine, %function\n"
        "sgold_sleep_routine:\n\t"
        "push {r4-r9, lr}\n\t"
        "mov " R(sccu) ", #0xF4000000\n\t"
        "orr " R(cgu) ", " R(sccu) ", #0x500000\n\t"
        "orr " R(sccu) ", " R(sccu) ", #0x600000\n"
        /* Fact 7 */
        DCACHE_OFF("c14")
        "\t" DRAIN
        CON1_LOW
        "ldr " R(con2) ", [" R(cgu) ", #" S(CGU_CON2_OFF) "]\n\t"
        "bic " R(t) ", " R(con2) ", #0x30000000\n\t"
        "bic " R(t) ", " R(t) ", #0x300\n\t"
        "orr " R(t) ", " R(t) ", #7\n\t"
        "str " R(t) ", [" R(cgu) ", #" S(CGU_CON2_OFF) "]\n\t"
        SLEEP_FRAMES
        SDRAM_IN(end)
        LOCK_WATCH_OFF
        CPU_STOP
        PLL_OFF
        "tst " R(fl) ", #" S(N_SECOND) "\n\t"
        "movne " R(t) ", #0x01000000\n\t"
        "orrne " R(t) ", " R(t) ", #0x110000\n\t"
        "orrne " R(t) ", " R(t) ", #1\n\t"
        "strne " R(t) ", [" R(cgu) ", #" S(CGU_CON1_OFF) "]\n\t"
        "bl 71f\n\t"
        /* Fact 9 */
        CPU_START("7", N_STEP_CPU_CLOCK)
        "tst " R(fl) ", #" S(N_SECOND) "\n\t"
        "beq 14f\n\t"
        "mov " R(u) ", #0\n"
        "13:\tmov " R(u) ", " R(u) "\n\t"
        "add " R(u) ", " R(u) ", #1\n\t"
        "cmp " R(u) ", #45\n\t"
        "blo 13b\n\t"
        "mov " R(t) ", #0\n\t"
        "str " R(t) ", [" R(cgu) ", #" S(CGU_CON1_OFF) "]\n"
        "14:\t" PLL_ON
        SET(cgu, CGU_CON1_OFF, 0x20000)
        /* Facts 10 and 11: SDRAM and the cache before the wait for the frame, on order C after it. */
        "tst " R(fl) ", #" S(N_ORDER_C) "\n\t"
        "bne 15f\n\t"
        SDRAM_OUT(end)
        DCACHE_ON
        "15:\tmov " R(end) ", #" S(END_FULL_N) "\n\t"
        "ldr " R(t) ", [" R(sccu) ", #" S(SCCU_WAKE_SRC_OFF) "]\n\t"
        "tst " R(t) ", #" S(N_SRR) "\n\t"
        "beq 9f\n\t"
        "orr " R(t) ", " R(t) ", #" S(N_CLRR) "\n\t"
        "str " R(t) ", [" R(sccu) ", #" S(SCCU_WAKE_SRC_OFF) "]\n\t"
        "bl 71f\n"
        "9:\t" FRAME_OR_EARLY
        "11:\t" CLOCKS_BACK
        "tst " R(fl) ", #" S(N_ORDER_C) "\n\t"
        "beq 16f\n\t"
        SDRAM_OUT(osc)
        DCACHE_ON
        "16:\t" LOCK_WATCH_ON
        "b 33f\n"
        /* Fact 13 */
        "20:\tmov " R(end) ", #" S(END_ABANDONED_N) "\n\t"
        CPU_START("21", N_STEP_CPU_ABANDONED)
        "tst " R(fl) ", #" S(N_ORDER_C) "\n\t"
        "bne 22f\n\t"
        SDRAM_OUT(osc)
        CLOCKS_BACK
        "b 23f\n"
        "22:\t" CLOCKS_BACK
        SDRAM_OUT(osc)
        "23:\t" DCACHE_ON
        "\t" LOCK_WATCH_ON
        GSM_START("34", N_STEP_GSM_ABANDONED)
        "b 33f\n"
        STUCK
        /* The stocks' wait for an interrupt: at the same place of a cache line, 1414, after the same
           jump away and back, which empties the pipeline. */
        "\t.p2align 5\n"
        "70:\tmov pc, r12\n"
        "71:\t" DRAIN
        "add r12, pc, #0\n\t"
        "b 70b\n\t"
        "mcr p15, 0, " R(t) ", c7, c0, 4\n\t"
        "bx lr\n"
        "33:\tmov r0, " R(end) "\n\t"
        "pop {r4-r9, pc}\n"
        "\t.global sgold_sleep_routine_end\n"
        "sgold_sleep_routine_end:\n"
        "\t.size sgold_sleep_routine, . - sgold_sleep_routine\n"
        "\t.previous\n");
