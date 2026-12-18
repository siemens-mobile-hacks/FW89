# S-Gold 208 MHz evidence and the S66 cable path

The C75v22 community patch has a credible path to 208 MHz and a user
success report. It selects a doubled phase for AHB, leaves the main PLL
alone and changes external memory configuration. No evidence here
qualifies this mode on the S66. The S66 hardware run with FW89 08b9a599
stopped **before** the 104 MHz transition. Its first image check at
26 MHz and straps 46/46 passed.

## Which hardware was identified

| Phone | Physical or documentary evidence | BSP identification |
| --- | --- | --- |
| S66 | [Cable readout](sgold-startup.md) SCU_MANID 1823 and SCU_CHIPID 1A05, revision 05. [Stock trace](sgold-s66-clocks.md) peaks at 104 MHz. | HWID 333, S65 inheritance |
| C75 | [Service Repair Documentation, §5, p. 18](https://www.manualslib.com/manual/1204594/Siemens-C75.html?page=18) identifies PMB8875. The patch targets firmware v22. | HWID 341 |
| C72 | [Siemens Level 3 Theory of Operation, p. 9](https://firmware.center/firmware/Siemens/C65%20%28Hera%29/Service%20Docs/TD_Repair_L3_Theory%20of%20Operation_C65_C70_CX70_C72-IFX_R1.0.pdf#page=9) lists D1000 L50610-G6196-D670, PMB8875 V1X. [Page 22](https://firmware.center/firmware/Siemens/C65%20%28Hera%29/Service%20Docs/TD_Repair_L3_Theory%20of%20Operation_C65_C70_CX70_C72-IFX_R1.0.pdf#page=22) gives 125 MHz for ARM and 104 MHz for DSP. | HWID 5005 |

All three BSP board files in `lib/data/board/` inherit
`include/siemens-sgl-r65.toml`, which specifies PMB8875 revision 05.
That shared emulator setting cannot establish the silicon revision of
a physical C75 or C72. The available C72 evidence does not include an
independent 208 MHz result. The [S65 family service rating](sgold-s66-clocks.md)
also puts 208 MHz outside the specified ARM range.

## C75v22 patch and reference match

Local archive `dev_zone/cx75v25_overclock/` contains Dimadze's C75v22
v1.0 port by m.ksy, `cpu_oc_c75v22_363.vkp`, SHA-256 prefix
`4965a4d5db506ca3`. The CP1251 topic extract `dsc.txt`, lines 325–330,
and archived allsiemens topic `viewtopicc6d5.html` report a successful
port. These are copies of the same report. No chip register dump,
independent timing measurement or sustained memory test accompanies it.
The later discussion in `viewtopic5ff9.html` mentions differing benchmark
results on M65 and CF75 running C75 firmware, which are different boards.

For the 2026-12-13 comparison, the local C75v22 reference
`ps2_helper_patch_src/VKP/C75v22/FF.bin` (SHA-256 prefix
`456a6691b4f57fc2`) matched the original words at **all four** patch
sites below. This identifies the relevant routines without establishing
the provenance of the entire reference. Ghidra 12.1.3 DEV ARM v5T
little-endian analysis used base A0000000 and private copies of the
relevant ranges. No modified firmware was booted or distributed.

### High-clock selection

1. A0210D14–A0210D2C requests the main PLL, then phase 2. If the PLL
   needs starting, A0210830–A021084C sets CGU_OSC bit 0, waits for
   CGU_STAT bit 13 and sets CGU_OSC bit 8. This path relies on the
   previously selected PLL ratio.
2. A02108C4–A021091C returns early if the requested phase is already
   powered. Otherwise it clears that phase's power and bypass-release
   bits. The altered site A02108F4 goes through A01FFF00–A01FFF0C to
   set the CGU_CON0 phase 2 byte to 08. A02108F8–A021091C powers the
   requested phase, releases bypass and spins for approximately 100
   iterations. For phase 2 these are CGU_OSC bits 2 and 10 respectively.
   The hook affects the shared phase configuration helper.
3. A0210D34–A0210D44 disables CPU division and selects the PLL for
   EBU in CGU_CON2. A0210CDC–A0210D10 performs a one-time handshake,
   setting SCU_EBUCLC2 F4400044 bit 0 and waiting for bit 4.
4. At A0210D4C–A0210D58, the changed instruction at A0210D54 selects
   source 4 (phase 2) in CGU_CON1 bits 22–20 instead of source 2 (PLL).
   A0210D98–A0210E08 dispatches levels 4 and 5 to this path. Lower
   levels use the PLL with a CPU divider on the path shown.
5. A0883F50 redirects the clock display to A01FFF10–A01FFF2C.
   This reports 208 when the source field matches phase 2, otherwise
   104. It measures neither actual oscillator frequency nor throughput.

With the 104 MHz PLL, the phase 2 byte 08 encodes K1 = 1, K2 = 0.
The BSP PMB8875 CGU definitions give 104 × 12 / (6 × 1 + 0) = 208 MHz.
The CPU divides AHB, so a 208 MHz CPU requires **208 MHz AHB** on
this path. An independent EBU selector can retain the 104 MHz PLL.
Given [S66 RAM's existing selectors](sgold-s66-clocks.md), unchanged
FPI1 and SYS stay at 52 MHz and FPI2 at 26 MHz. Any peripheral directly
clocked by AHB still sees the increase. EBU input frequency alone does
not establish SDRAM pin frequency or bus timing.

### External memory is a separate part of the port

The fourth altered site A021AEF8 calls A01FFF30–A01FFF60 at startup.
It clears EBU_CON F0000010 bit 26 (SDCMSEL) and writes 20 to both
SDRMOD registers F0000060 and F0000068 (CAS 2, burst 1).

Two distinct CX75v25 v1.2 patches in the same archive illustrate the
board dependency. `cpu_208mhz_notlmb_126.vkp` (3e99013e0452ba80)
at A01FFA40–A01FFA58 clears SDCMSEL and uses SDRMOD 30 (CAS 3,
burst 1). `cpu_208mhz_lmb_169.vkp` (05c275912f047708) at
A01FFA40–A01FFA6C additionally replaces EBU_CON, EBU_BFCON and both
SDRMCON values. These file labels describe the author's variants.
Neither is a measurement of LMB frequency or an S66 memory profile.

The S66 cable loader has already placed live code and data in SDRAM
with mode 33 (CAS 3, burst 8). Its memory and the stock cold setup
differ. The C75 startup hook cannot establish that changing either
controller in place would preserve those bytes. A different ARM clock
also requires independent supply, thermal and sustained timing evidence.
No supply changes or clock transitions were made for this comparison.

## S66 layout check before any transition

The installed Siemens PMB8875 preloader SHA-256 prefix
`9a300cb94fea0c35` matches the probe logic in BSP
`loaders/preloader/src/sdram.c`. Binary offsets 05C4–05D8 retain
the first column width yielding the greatest number of address bits.
05F4–0628 construct the final SDRMCON0 and SDRMOD0. For a 23-bit
window, SDRMCON0 is 0087CFFF OR (width × 00081000), with width 0–3.
This yields 0087CFFF, 008FDFFF, 0097EFFF or 009FFFFF. AWIDTH and PAGEM
must agree. The emulator selected width 0. The S66 stock cold setup
uses AWIDTH 2, which does not prove the physical cable probe selected 2.

FW89 5d43e112 retains the initial guard and reports its register snapshot
before the transition. The first 08b9a599 rejection alone cannot identify
which condition failed. An actual mismatch needs its own explanation
before any check is changed.

## S65 family and FW89's flash image (2026-12-17)

The same topic (`dsc.txt`) has the S65-family attempts: a CX70v56 and an S65v58 patch raise the
PLL itself (CGU_OSC ratio, "slow" 020880E3 and "high" 010780E3 at CX70 A082DBFC), which also
speeds up FPI1 and breaks the UARTs (the S65v58 "UART slow-down" companion patch at A1261D38 and
A1261548); CPUClockTool.elf sets 52–136 MHz that way. None of them selects phase 2, and no S65 or
S66 user report of 208 MHz was found locally. The phase 2 patches (C75v22 "works well",
CX75v13 v1.02) are the PMB8875 evidence; FW89's flash image follows them and keeps the PLL and the
EBU at 104 MHz ([sgold-s66-clocks.md](sgold-s66-clocks.md) "208 MHz"). The owner reports 208 MHz
as known to work on the S66 and S65. The first FW89 hardware run at 208 MHz (S66, image
d45b905a, 2026-12-18) crashed; that image had left the patches' SDRAM mode change out. All three
patches above set burst length 1 beside the cleared SDCMSEL (C75 20, CX75 30), so since then FW89
does too, keeping the S66's CAS 2, and checks NOR and SDRAM right after the switch.
