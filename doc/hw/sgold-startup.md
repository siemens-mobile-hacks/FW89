# SGOLD startup on the S66

Evidence from the owner's 32 MiB Cingular S66 dump dated 2026-08-30 on the
`siemens-s66` profile of pmb887x-emu, 2026-12-13. Stock launch, no SIM, normal
data cable, trace time on. Two runs used `--trace-io SCU,EBU,GPIO,CGU,USART0`
and `--trace-io GPIO,STM,DMAC`. Addresses below are hexadecimal. The emulator
models the bus and timers but cannot qualify physical SDRAM timing.

1. A hardware breakpoint at A0080000 stopped with SP 00081EFC and CPSR A00001D3
   (ARM SVC, IRQ/FIQ masked). The first stock bus write at A009001C had LR
   A0000090. SCU_CHIPID at F4400060 read 1A05, CS0 F0000080 held A0000011 and
   CS1 F0000088 was disabled. The S66 BSP inherits the R65's PMB8875 revision 5,
   8 MiB CS1 and one Intel 0089:880D on CS0. The preserved bootcore has BC65
   at A0000870, version 0200 followed by LS at A0000200, and S66 followed by
   NUL at A0000210. The S75 and S68 retain D84's detection.
2. The strap reads at A100A320 and A100A2AC used GPIO 68,67,66,69,70 for mobile
   types 1–5 and 71,72,73 for RF, band and external step-up, respectively.
   Only 67,66 and 72 were high (bits 1,2 and 6, packed in that order). The
   registers run from F4300128 to F4300144. The S66 BSP labels that pattern
   hardware ID 333. The diagnostic checks the exact pattern, model, chip, NOR
   and bootcore. It does not extrapolate a hardware ID formula.
3. Common to both generated BSP register headers are the SCU watchdog registers,
   GPIO62, STM, the early EBU chip select registers, USART0 and pins 11/12.
   A08385E4 and A08385FC unlock and modify F4400024 around A0838554 writing
   8 to F4400028. A175C008 sets F4B00000 to 001A1A14 (1 MHz). A140C50C and
   A140C518 write 0D00 then 0F00 to F4300118. A140C558 toggles it after
   2.201, 4.402 and 6.604 seconds. See [watchdog.md](watchdog.md).
4. Clock setup uses CGU_OSC F45000A0 at A082DC4C/A082DC5C/A082D99C/A082D9B0
   (01070000, 00030000, 00030001, 00030101). CGU_CON2 F45000AC at A082DF44,
   A082DB18 and A082DAF4 passes through 20000000, 20000002 and 20000102.
   CGU_CON1 F45000A8 at A082DB9C and A082DB34 goes through 00200000,
   00200002, 00220002. CON2 then goes through 2000C102, 2000C122, 2000E122
   (A082DB18/A082DF44). The diagnostic stops there, before stock enables
   further peripherals. AHB is on the 104 MHz PLL, FPI1 on PLL/2, FPI2 on
   the oscillator. The stock DMA controller is still idle here. A1130954
   first enables DMAC_CONFIG at F3000030 around 0.65 s.
5. The first SDRAM pass programs EBU_CON F0000010 to 05000000, CS1 and its
   disabled CS5 view at A8000030 (F0000088/A8), BUSCON1/5 at F00000C8/E8
   first 30000000 then 30420200, BUSCON1 finally 30720200. BUSAP1 is zero.
   Enabling CS1 gives A8000031. SDRMOD0 F0000060 gets 23 and SDRMCON0
   F0000050 gets 20D52070. Stock repeats the final bus settings, controller
   and mode before writing 05000000 and SDRMREF0 F0000040 = 0A19. A second
   pass uses controller 1 (registers +8), BUSCON1 = 40720200 and refresh
   0A19 at F0000048. Stock PCs A082D3CC, A082D664, A082D688, 00087020,
   00087148 with callers A0832334–A08323E0. The 16 MiB window covers only
   8 MiB of physical memory. Limit all accesses to A8000000–A87FFFFF.
   The shared diagnostic leaves NOR asynchronous and write protected.
   The stock alias sequence F00000E0/F0000120/F00000A0 = 80520637/FFFFFFFF/
   A0000011 then F0000080 = A0000010 at 00087148 and 00087020 matches the
   existing SRAM probe in [nor-flash.md](nor-flash.md).
6. Cable boot uses the pinned BSP preloader (`loaders/preloader/src/sdram.c`,
   SDRAM_BASE, SDRAM_CS, sdram_get_addrsel and sdram_init). It measures CS1
   at B0000000 and configures controller 0. The window mask is 27 minus
   the number of address bits. A 23-bit window at A8000000 uses F0000088 =
   A8000041. The bare cable diagnostic retains that preloader's timing and
   clock. It neither reprograms SDRAM nor reads the 16 MiB card page list.

## S66 NuttX diagnostic sources

7. The pinned BSP's generated `pmb8875_regs.h` assigns 128 VIC slots, including
   the no-source slot 0. VIC at F2800000 has FIQ/IRQ ACK at +10/+14, CURRENT
   at +18/+1C and source controls from +30 at four-byte intervals. The priority
   occupies bits 3:0 and bit 8 selects FIQ, as on PMB8876. The external source
   test in the BSP's `unit/vic/test.c` uses SCU_EXTI0_SRC (F44000B8), VIC
   source 48. USART0 at F1000000 has TBUF source 5 and RX source 6.
8. The BSP's `unit/gptu/interrupts.c` and the PMB8875 header use GPTU0 at
   F4900000. T2CON is +18, T012RUN +60, SRSEL +DC and SRC6 +F8. Source
   6 is VIC 93. These registers, the T2A overflow selection and the
   reload setting agree with [timers.md](timers.md). The crystal is
   26 MHz. The NSH diagnostic measures GPTU0 against STM after the cable
   preloader, without a PLL change. The ARM926EJ-S CP15 wait-for-interrupt
   instruction (c7,c0,4) leaves the clocks and EBU untouched.

## S66 cable strap sampling, 2026-12-13

The owner's physical S66 BSP test printed MANID 1823 and CHIPID 1A05.
The e2eea5d0 bare test found Intel 0089:880D 32 MiB on CS0, BC65 0200 and straps 7
(hex). That last value indicates DATA high on 68, 67 and 66. It was
sampled without pin setup. It cannot identify the board as HWID 333.
The known 46 pattern requires 67, 66 and 72 high.

The Cingular S66 GPIO trace around 0.152314096–0.152358470 s shows stock
reading the eight pins in fact 2 at A100A044, setting ENAQ (bit 15) at
A100A04C and writing 0100 at A100A058. This selects input, manual control,
no pull. Initial C100/C300 values contained a pull-down. Stock configures
all eight before taking the first DATA sample at A100A320, 2.749 us after
the final 0100 write. It reads each pin a second time ~3.95 us later at
A100A2AC, then sets ENAQ at A100A2B4, leaving 8100/8300. The emulator's
externally supplied DATA bits did not change, so it cannot predict how
the physical pins settle. The cable diagnostic uses at least 4 us before
the first sample and between paired reads. Disagreement fails closed.
The original bootcore model, hardware ID, chip, NOR and bootcore checks
remain mandatory. Superseded 2026-12-16: every SGOLD build sets the pins up this way, and a
board matches on the stock's mobile type, not the exact pattern ([sgold-hwid.md](sgold-hwid.md)).

The S66 stock caller at A140C068 checks an override at A0080210 (FFFF
in this control). A140C0C0 configures the pins and A140C0CC–A140C108
packs DATA in the above order. The result at A8721C58 was 46 in stock
RAM. A140BFB8 uses bits 0–4. Mobile type 6 maps to base 323 and type 7
to 327 (A140C120/A140C124). Band bit 40 is separate. A140BF60–A140BF8C
requires type 6. The S66 BSP identifies the combined profile as 333.
The C65 BSP has 07, so accepting that value risks a model collision.

The physical retry at dd451c95 on the same S66 confirmed the distinction.
The initial sample was 07 and both configured samples were 46. The board
matched as HWID 333, CS2 and CS3 absent, with the same chip, CS0 and BC65
0200. Image checks a and b covered 22,452 bytes in six pages at 26 MHz
in 14,795 and 14,798 us, respectively. The cable memory test reported
7 whole MiB available to test from the 8 MiB board. See the
[physical log summary](../spikes/sgold-bare.md#revised-kit-and-physical-s66-observations).

## S66 password loader and transfer errors, 2026-12-17

These observations apply to the specific S66 Test.bin traced in the
emulator. Password boot reached the command loop on the recovered FW89
snapshot at 230400 baud. The dispatcher at 0x20d0–0x2118 recognizes
`A H I Q T R F C .` and ignored `W`. There is no `G` command either.
This prevents using that loader to launch the [UART probe](../uart-probe.md).

The receive loop for `F` at 0x21f4–0x2238 stores bytes starting at
0xa8000000 and accumulates their XOR in a register as they arrive.
The UART routine at 0x2564–0x2588 polls the receive flag, clears it
and reads USART0_RXB. It reports no framing or overrun details. If the
received trailer differs from the XOR, the loader sends `BB BB` and
returns to dispatch before erase or programming. Sieflasher displays
“Sent data CRC error” for this response. It is a one-byte XOR check
on the incoming transfer, independent of a later flash readback.

In an emulator-only fault injection on a disposable 32 MiB copy, one
bit at byte offset 404 of the 128 KiB startup payload was changed after
computing the trailer (0x9a). The loader rejected the transfer and
remained responsive. The startup sector and full flash both matched
their initial bytes. Reading 128 KiB at 0xa8000000 through the loader
after rejection returned all zeros. The reason is unresolved, so that
read cannot identify a damaged byte. This test establishes the rejection
path. It cannot tell whether the physical failures involved payload
bytes, the trailer, or a timing problem. Never repeat the fault injection
on hardware.
