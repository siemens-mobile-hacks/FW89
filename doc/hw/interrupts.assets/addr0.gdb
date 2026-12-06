# SPDX-License-Identifier: MIT
# Address-0 probe of doc/hw/interrupts.md, facts 1-3.
set pagination off
target remote 127.0.0.1:23491
printf "== ROMAMCR=%08x\n", *(unsigned int *)0xF440007C
printf "PA 0x00000000: "
x/4wx 0x00000000
printf "PA 0x00400000 (BROM): "
x/4wx 0x00400000
printf "PA 0x00080000 (SRAM as FW89 uses it): "
x/4wx 0x00080000
printf "PA 0x00800000 (SRAM home): "
x/4wx 0x00800000
set *(unsigned int *)0xF440007C = 0
printf "== ROMAMCR=%08x after clearing bit 0\n", *(unsigned int *)0xF440007C
printf "PA 0x00000000: "
x/4wx 0x00000000
set *(unsigned int *)0x00080000 = 0xA5A50001
printf "wrote A5A50001 to PA 0x00080000\n"
printf "PA 0x00000000: "
x/1wx 0x00000000
printf "PA 0x00020000: "
x/1wx 0x00020000
printf "PA 0x00800000: "
x/1wx 0x00800000
set *(unsigned int *)0x00000004 = 0xA5A50002
printf "wrote A5A50002 to PA 0x00000004\n"
printf "PA 0x00080004: "
x/1wx 0x00080004
printf "PA 0x00018000 (above 96 KiB in the first 128 KiB window): "
x/1wx 0x00018000
printf "PA 0x01000000 (ITCM): "
x/1wx 0x01000000
detach
