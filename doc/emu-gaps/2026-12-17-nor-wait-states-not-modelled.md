# Memory timing: flash read cost ignores the chip select's wait states and burst mode

- Phones: all, with `PMB887X_MEMORY_TIMING=1` (seen on the s66)
- Status: open, seen in the source of 631b8405c5

## What happens

A flash line fill costs the fixed `FLASH_CODE_FIRST`, `FLASH_READ_FIRST` and `FLASH_LINE` of
`qemu/hw/ifx/soc/pmb887x/timings/memory.c`, scaled only by the CPU and EBU clocks and the
synchroniser. The chip select that serves the read isn't looked at: an asynchronous alias with every
BUSAP phase at its maximum (BUSCON 80520637, BUSAP FFFFFFFF) costs the same 89 ns as CS0 in
synchronous burst mode (BUSCON A2520E00, BUSAP 89321220, BFCON 00004B43, flash RCR 20CF).

## What should happen

An asynchronous read follows its BUSAP phases (ADDRC, AHOLDC, CMDDELAY, WAITRDC, DATAC, RDRECOVC)
times CMULT, in EBU cycles per 16-bit access, 16 accesses per 32-byte line; burst flash costs the
BFCON latency plus a word per burst clock. The stock S66 switches CS0 to burst right after the PLL
([../hw/sgold-startup.md](../hw/sgold-startup.md) fact 9). The owner's S66 on the asynchronous alias
felt like 26 MHz while CGU said 104 MHz, and inflated a 38016 byte boot image in 50 ms against 20 ms
in the emulator. In burst mode it measured a line fill of 726 ns from flash and 770 ns from SDRAM,
about 8 times the emulator's 89 and 87 ns.

## Minimal reproducer

Boot two S66 images with `PMB887X_MEMORY_TIMING=1`, one running from the asynchronous alias and one
from CS0 in burst mode: their
`cpu: 103.9 MHz measured (104 configured), line fill flash 89 ns, sdram 87 ns` lines are identical.

## Effect on FW89

The emulator can't show that a NOR timing makes FW89 slow. The burst set-up is checked there only
for its register sequence and for booting, its speed on the phone by the `cpu:` line.
