# S66 removable storage controller

The RS-MMC slot of the S66, S65, SP65, CX75 and M75: the card controller in their display bridge, the
stock's use of it, and FW89's driver. The slot hangs off a card controller inside the Epson bridge on
the serial DIF. The R65 BSP calls the bridge S1D13716, the S65 schematic and the emulator's board
files S1D13732. This is separate from the internal FFS volumes in [sgold-ffs.md](sgold-ffs.md) and
has nothing in common with the PMB8876 MMCI ([mmci.md](mmci.md)).

Addresses without a version are S66 v34 (the Cingular image); facts 47-49 have the other phones.
Sources:

* the code of S66 v34, S65 v58, SP65 (GTI dump), CX75 v13 and v25, M75 v12 and v25, ARM v5T
  little-endian, base A0000000;
* the card routines of all seven run in a CPU emulator (unicorn) against a simulated controller and
  MMC card, every register access logged (called "the run" below). It proves what the stock writes
  and decides, not how the real controller answers;
* boots of S66 v34, S65 v58, CX75 v25 and M75 v12 in pmb887x-emu with the DIF and GPIOs traced, also
  in a private build of it whose bridge has the card controller of facts 11-28 with a card behind it.
  The released one has none ([gap](../emu-gaps/2026-12-13-s66-mmc.md)): it reads 706B in 0000 and keeps
  what is written, so read-modify-write values in a trace are the model's;
* the S65 schematic in the reference set (R65 board, sheets 10 and 35);
* Epson's public [S1D13719 Hardware Functional Specification, Rev.
  1.6](https://global-origin.epson.com/products_and_drivers/semicon/pdf/id003185.pdf), a sibling chip
  whose card and clock registers match the stock's use (fact 41; no document for this bridge was
  found).

Numbers for registers, values and addresses are hexadecimal. Command
numbers, counts and rates are decimal. "Tick" is the stock OS tick of
`A082AF1C(n)`, about 4.6 ms (11 ticks took 49 ms in the trace, 30 ticks
137.6 ms).

## Facts

### Bridge transport

1. **Register write** `A096E7B0` (named `bridge_reg_write`): three DIF_TB
   words, each with its own GPIO54 select pulse, GPIO25 (RS) set after the
   select goes low: 0000 with RS low, the address with RS high, the value
   with RS high.
2. **Register read** `A096E8D4` (`bridge_reg_read`): 4000 with RS low, the
   address and 0000 with RS high, each in its own select pulse; then a
   fourth pulse with RS low in which `A0B31FF0` (`A0B328A4`–`A0B328B8`)
   writes 8000 to DIF_TB, waits for DIF_CON bit 12 (BSY) to clear and
   returns DIF_RB.
3. Both wrap the access in `A096E72C(1)`/`A096E710(1)`, which switch the bridge's interrupt off and on
   again at the PMB8875 (fact 52), and refuse to run while the bridge's pixel DMA is active
   (`A11D3524`, message "Write REG %04X while Dma").
4. **FIFO routines.** `A096FF80` runs a bridge memory test through
   registers 0022/0024/0028 and stores routine pointers at A85151D8 (write)
   and A85151DC (read):
   * test passed: write `A096FE68` (select held low: 0000 RS low, address
     RS high, then one word per byte RS high), read `A096FD60` (per byte:
     4000 RS low, address and 0000 RS high, a word clocked with 0000; the
     last with 8000), or `A096FCB0` when register 0000 bits 1–0 are 2 or
     more (one header, then words clocked with 0000, the last with 8000 and
     RS low);
   * test failed (the emulator): write `A096FEE8` (each word followed by a
     zero word, an 8-bit bus framing), read `A096FE34` (one fact-2 register
     read of 6118 per byte, low byte).
   The S66 stock guest's read pointer resolves to `A096FE34`. `A1395A28`
   and `A1395A74` install these into the card driver (+24 read, +28 write at
   A85151E0), with DMA variants `A1395968`/`A13959BC` when `A0970130()`
   is 2 or more.
5. Bit helpers: `A096EA30(reg, bit)` sets a bit by read-modify-write,
   `A096EA88` clears one, `A096EBA0` tests one, `A096F13C(reg, mask)` ORs.

### Bridge wake and display state

6. **Wake** `A12E522C` (`bridge_wake`, state A12E5200 going 1 to 2):
   `A1257B08(1)` (`clk32k_request`: the bridge's CLKI on, fact 39); `A0AAB390` (GPIO26 and GPIO58
   high); `A12E5170` (the DIF taken by `A0B320C0` and set up by `A0B3176C`: DIF_CLC=100, 16-bit
   words, DIF_BR=1, DIF_CON=000FC030); `A12E6BE4` (GPIO55 high; 0014 &= ~1000); 0180 |= 0800. The
   first wake after the start (flag at A847ADE0) and later ones then differ:

   | Step | First wake | Later wakes |
   |---|---|---|
   | identity check (fact 7) | yes | no |
   | 0014=0600 | yes | no |
   | 000C=1027, 000E=2840, 0010=0103, 0018=0000 | yes | yes |
   | 0014 \|= 0001, 0012=0000 | yes | yes |
   | wait with the PLL starting | 11 ticks (A12E5370) | 25 ticks (A12E5430) |
   | 0014 &= ~0001 | yes | yes |
   | then | the memory test (fact 4), no wait | 21 ticks |
   | 030C &= ~1 (`A096EAD4`), 030C \|= 2 (`A096EAE0`) | yes | no |
   | 0300=0003, 0110 &= ~1, 0114=0001, 0100=0001, 0110=0409 | yes | yes |

   Both end with the card controller init `A1395AE4` (fact 11), the bridge interrupt acknowledged and
   enabled (`A096E748`, `A096E710`) and a wait of 50 ticks (A12E54C0) before the bridge is used. The
   SP65, CX75 and M75 differ (facts 49-51).
7. The wake requires register 0000 & FC == 68, else it reports an error.
8. **Sleep** `A12E54FC` (`bridge_sleep`): card power off (`A1395A90(0)`), 0180 bit 11 set, 0014 bit
   0 set, 0012=0101, then `A12E6C04` (0014 |= 1000, GPIO55 low), CLK32K released, the DIF released.
9. Around each panel frame the stock sets 0014 bit 12 and clears it again
   afterwards (trace: 1000 written before the pixel burst, 0000 after,
   about 29 ms apart). FW89's display keeps it set and a card session clears it.
10. GPIO58 (DISP_CS_18) is made an output, high, at 0.65 s, before any
    bridge access. It goes low only during pixel bursts. FW89's display
    doesn't drive it.

### Card power and wiring

11. **Controller init** `A1395AE4` (`mmc_bridge_init`): driver state
    cleared; FIFO routines installed (`A1395A28(1)`); 6000=0001 then 0009;
    6104 |= 1 and wait for bit 0 to clear (no bound); card power on
    (fact 12); 600C=FFFF; 600A=0100; 6100 bit 0 cleared; 0A04 bit 7
    cleared; 0A02 |= 80.
12. **Card power** `A1395A90(on)` (`mmc_power`): on writes 6002=00E2,
    clears 6102 bit 6 and sleeps 30 ticks (trace 1.4127 to 1.5504 s); off
    sets 6102 bit 6 and writes 6002=00FE. No PMIC access goes with either.
    Which 6002 bit drives the regulator isn't known.
13. **Wiring** (S65 schematic, sheet 35 "MMC READER"; the S65 is the S66's
    R65 sibling, so the S66 wiring is presumed to match): the bridge's SD
    pins SDPO, SDCD, SDCLK, SDCMD and SDDAT0 are MMC_VCC_EN, MMC_CD,
    MMC_CLK, MMC_CMD and MMC_DAT. MMC_VCC_EN enables an LP3985 2.9 V
    regulator (N3580) from BATT+ that supplies the slot's VDD (MMC_VCC).
    CMD has 10 k and DAT 100 k pull-ups to MMC_VCC. MMC_CD has a 220 k
    pull-up to 2.9V_CIF (not MMC_VCC) and goes through 1 k to the slot.
    Only DAT0 is wired: the bus is 1-bit.

### Interrupts and card detect

14. Bridge interrupt registers: 0A00 bit 7 card interrupt pending; 0A02
    bit 7 its enable, cleared at handler entry and set again at exit; 0A04
    bit 7 cleared after handling. Card controller: 6008 status (bit 8 detect
    change, bits 2–6 transfer events), 600A enable (0100 idle, 0070 for a
    command, 0008 for a read, 0034 for a write), 600C acknowledge (1FF
    after handling, FFFF at init). 6100 bit 0 is cleared after each
    interrupt. Fact 52 has the PMB8875 input it reaches.
15. Handlers `A1396444` and `A13964AC` (`mmc_bridge_irq`, `mmc_bridge_irq2`): on 6008 bit 8
    they sleep 20 ticks (about 92 ms) and call the detect callback
    (registered by `A1395390` from `A11C3BEC`). Otherwise they OR 6008 into
    the driver's event word and dispatch `A1396370` by operation: 2 command
    `A1395B98`, 3 read `A1395DD4`, 4 write `A1396034`, 5 init clocks
    `A13956FC`, 6 reset or detect `A13954D4`, 7 presence `A1395588`.
16. **Presence** `A1395320` (`mmc_card_present`, literal 6004 at
    A1394B20): waits up to 10 one-tick sleeps while the bridge's interrupt
    state (`A10BE1DC()`) is 8, then reports a card while 6004 bit 0 is clear. With
    fact 13's pull-up this is MMC_CD low with a card. `A1395B98`,
    `A1395DD4` and `A1396034` check it before launching anything. The
    unreferenced polled path (`A1394684`) uses 6106 bit 6 clear instead.
17. 6004 bit 4 reads as DAT0 (high: not busy): for a command whose start
    code has bit 10 the live path skips the busy event when 6004 bit 4 is
    set (`A1395B98` state 2), and the write's final state waits for the
    busy event or 6004 bit 4.

### Commands and responses

18. **Idle check**: before every command, if 6106 & 3F isn't 20, write
    6104=01 and wait for bit 0 to clear. The live path bounds the wait at
    500 one-tick sleeps (`A1395B98`, `A1395DD4`); the polled path
    (`A1394CEC`) doesn't bound it.
19. **Order of a command's registers** (`A1395B98`, `A1394CEC`): 6102 =
    (6102 & ~6) | mode; the argument's four bytes, most significant first
    (`A11C2844`), to 6110, 6112, 6114, 6116; the index to 610C; the start
    code to 6104. A data command writes the block length's low byte to
    610A and its high byte to 6108 after 6102 (`A1394E18`, `A1395084`,
    `A1395DD4`), 0200 for 512 bytes.
20. **Scheduling**: `A1395760` queues a command (index, four argument
    bytes, operation 2) and `A13953C4` operation 6, each only while the
    bridge state `A12E5044()` is 2 (awake); otherwise they fail.
21. **Start code** `A1394C20` (`mmc_start_code`): CMD0 40; CMD7, CMD12,
    CMD38 70; CMD17, CMD18 68; every other command 60. The 6104 bits read
    as 40 command, 20 response, 10 busy (R1b), 08 data in, 04 data out,
    80 apply clock, 02 initialization clocks, 01 reset.
22. **Mode** `A1394CB4` (`mmc_cmd_mode`): 6102 bit 2 (long response) for
    CMD2, CMD9, CMD10; bit 1 (multiple blocks) for CMD18, CMD25.
23. **Completion**, polled (`A1394CEC`): wait for 6104 to read 0. It
    succeeds when (6106 & 6) is 0 for a code with both 40 and 20, 6106
    bit 5 is set for a code with 08, and bit 4 for a code with 04. The live
    path (`A1395B98`, state 1 then 2) writes 600C=0070 and ORs 0070 into
    600A before launching, then compares the events collected from 6008
    (fact 15) with the code's bits 40, 20 and 10. While one is missing it
    keeps waiting as long as 6104 or 6008 (literals at A1395DB4 and
    A1395DB8) reads non-zero; once both read 0 it goes on without it. Then
    it requires 6106 & 0F to be 0, else it logs "Cmd %x Status:%x". So a
    command the card doesn't answer doesn't fail there by itself once the
    handler has acknowledged 6008: the state machine's checks of the
    response (3F for R3, the R1 state, fact 32) catch it.
24. **6106 status**: bits 1 and 2 fail a command's response; bits 0 and 3
    fail a data block (`A1395084` tests 9); bit 4 is data ready; bit 5 is
    idle; with 3F masked, 20 means idle with no error. Fact 44 has the
    S1D13719's names for each bit.
25. **Response** `A139540C`: the low byte of each register, ascending, six
    bytes from 6134–613E or sixteen from 6120–613E for a long response.
    Short: byte 0 is the start and index byte (3F for R3), bytes 1–4 the
    R1 or OCR most significant first (`A11C2808`), byte 5 the CRC. Long:
    bytes 0–15 are R2 bits 127–0 (CSD parsed from byte 0 by `A11C2864`).
    `A11C2830` takes the R1 state as (r >> 9) & F.

### Data

26. **Read**, polled `A1394E18` and live `A1395DD4` (`mmc_read`): mode,
    length, argument, index, 6104=68; wait for 6104 to clear (live: event
    08); require 6106 & 1F == 10, else "Read Status %x"; 512 bytes from
    6118 through the read routine; each further block starts with 6104=08
    and repeats the check. The live path enables 600A bit 3 and
    acknowledges 600C=8 first.
27. **Write**, live `A1396034` (`mmc_write`) for operation 4, and the
    unreferenced polled `A1395084`. Fact 55 has the live path's steps. The
    polled one differs: it resets when 6106 bit 4 is set, waits for 6104 bit
    2 to clear after 6104=14, and fails a block on 6106 & 9.

### Clocks

28. **Init clocks** `A13956FC` (operation 5): 6104=01 and wait for bit 0
    to clear; 6104=02 and wait for bit 1; the clock for 390 kHz
    (A1395D90=186); 6102 bit 0 set.
29. Operation 7, the presence check `A1395588`, is called from
    `A11C3154` (at A11C31D0) and `A13955A8`.
30. **Clock** `A1395668(kHz)` (`mmc_set_clock_khz`): q = system clock in kHz / kHz
    (`A0836F4C(a, b)` is b / a), the system clock being 52000 on the S66, S65 and SP65 and 60000 on
    the CX75 and M75 (literal at A139566C; CX75 v25 A0AC2A8C). 6100 bits 7-4 get the field, written
    with mask FF0F; then 6104=80 and a wait for bit 7 to clear, without a bound.

    | q | Field | Ratio | 52 MHz | 60 MHz |
    |---|---|---|---|---|
    | below 5 | 3 | 4 | 13 MHz | 15 MHz |
    | 5-62 | 5 | 62 | 839 kHz | 968 kHz |
    | 63-130 | 9 | 130 | 400 kHz | 462 kHz |
    | 131 | A | 131 | 397 kHz | 458 kHz |
    | 132-255 | E | 255 | 204 kHz | 235 kHz |
    | 256 and more | F | 256 | 203 kHz | 234 kHz |

    The ratios are the S1D13719's (its table 10-97) and the emulator's register file has the same ones
    as measured on an S1D13732. 390 kHz gives q 133 or 153, field E on both. The S1D13719 allows
    13.75 MHz at most; the CX75 and M75 stocks go over that with a 20 MHz card.
31. **Rate after the CSD** `A11C2A1C`: TRAN_SPEED mantissa 1 10, 2 13, 4
    15, 5 20, 6 25, 7 30, 8 35, 9 40, A 45, B 50, C 55, D 60, E 70, F 80;
    unit 0 ×1, 1 ×10, 2 ×100, 3 ×1000; the product is in 10 kHz units and
    goes to `A1395668` times 10. A 20 MHz MMC gets 20000 kHz, field 3.
    Mantissa 0 or 3, a unit above 3 and some READ_BL_LEN values set the
    driver's +5C flag, which ends the init.

### MMC protocol

32. **Init** `A11C2BBC` (`mmc_init_sm`): init clocks (operation 5 via
    `A1395608`); reset or detect (operation 6 via `A13953C4`); CMD0 twice;
    CMD1 with 00FF8000 (A11C2F24) until byte 1 bit 7 (OCR ready), byte 0
    being 3F, with no delay between tries and at most 50 tries ("MMC Init
    CMD1 try counter over run", A11C2BD8; the 51st answer ends the init, ready or not. The CX75 and
    M75 v25 take 200, A0A8CE8C); CMD2; CMD3 with 00010000, state 2
    required ("MMC State %i expect E_IdentState"); CMD9 with 00010000, the
    CSD and the clock (fact 31); CMD13, state 3; CMD7 (code 70), state 3;
    CMD16 with 200, state 4. The whole init has one time-out of 216 ticks (fact 58).
33. **Blocks** `A11C3308` (`mmc_read_sm`) and `A11C3650`
    (`mmc_write_sm`): CMD13; CMD7 if the card is in stby; the state must
    be tran ("MMC WriteBlock: wrong State %i"); address = block << 9; then facts 54 to 56.
34. Dead code: the polled SD/MMC init `A13946A0` (ACMD41 at most 5 tries,
    OCR 00FF8000 at A1394B68), `A1394F70` and `A139520C` have no
    references, and no pointer to them was found. The S66 stock drives MMC
    only.

### S65

35. The S65's card driver is the S66's, instruction for instruction (fact 48).
36. Without a card, the S65 stock in the emulator (`--device siemens-s65`) writes the same registers as
    the S66's.
37. The BSP's S66 board file extends the S65's and changes only the band
    strap (HWID 333 against 323); both stocks need mobile type 6.

### Bridge clock

38. **Wiring** (S65 schematic, sheet 35 on PDF page 19 and sheet 10 on PDF
    page 6): the bridge D3501 (drawn as S1D13732B01) has its CLKI on ball
    M1, fed by net CLK32 through R3521 (0R). CLK32 is the SGOLDlite's DSPIN0,
    ball AD21, which is GPIO61 (PMB8875 register map). Its card supply is
    fact 13's LP3985 from BATT+, switched by the bridge's SDPO: no PMIC
    regulator is involved, and the stock writes none around card power
    (fact 12). The bridge's GPIO0 and GPIO1 (030C, 0300 in fact 6) are
    CAM_SENSOR_PD and CAM_SENSOR_RESET on the same sheet.
39. **CLK32K.** `A1257B08` (`clk32k_request`) counts users of the 32 kHz
    output in A847B1B0+6E0 and flags 0800 in +6D8. Its first request calls
    `A082DDD0` (`cgu_clk32k_enable`), which sets CGU_CON2 (F45000AC, base
    pool A082DF90) bit 24, CLK32K_EN; its last release calls `A082DDE4`
    (`cgu_clk32k_disable`), which clears it. GPIO61 is configured 00000020
    (output ALT1) once at boot, at 0.133379 s by A125754C (LR A1257544).
40. **Order in the stock trace** (emulator, unmodified Cingular image):
    GPIO27 (the bridge's reset) low at 0.190917 s; CLK32K on at 0.190984 s
    (CGU_CON2=2100E122, PC A082DDDC, LR A1257B3C); reset pulses until
    0.191511 s, so CLKI runs about 8 periods with the reset low; CLK32K off
    again at 0.191512 s (LR A1257B74); the panel in LCD bypass (0014=1600)
    from 0.191516 s. The wake turns CLK32K on again at 0.901228 s and it
    stays on (still set at 6.6 s, through the CPU divider switches).
41. **The S1D13719 specification** (Rev. 1.6) has the same card block as
    facts 11–28: 6000 bit 0 interface enable and bit 3 software reset,
    6004 pin states (bit 0 SDCD#, bit 4 SDDAT0), 6008/600A/600C flags,
    enables and clears (bit 8 card detect), 6100 bits 7–4 the SDCLK divide
    from the system clock, 6104 function, 6106 status, 6108/610A length,
    610C index, 6110–6116 argument, 6118 data, 6120–613E response. It has
    no 6002. Its clock registers: 000E and 0010 the PLL, 0012 bit 0 PLL
    disable (default 1), 0014 bit 0 power save (default 1), bit 6 memory
    idle status, bit 12 LCD bypass, 0016 software reset, 0018 system clock
    divide. The PLL's reference is CLKI, "always 32.768 kHz"; the stock's
    000E=2840 (N 2, L 210) gives 3 × 529 × 32.768 kHz = 52.0 MHz, the 52000
    of fact 30. Section 10.3: only 0000–0018 and 0300–030E are always
    accessible; 6100–613E aren't while 6000 bit 0 is clear. Section 11: a
    hardware reset needs at least one CLKI period, else a software reset is
    needed; the PLL takes up to 100 ms to settle, during which the chip
    should be in power save and not accessed. The S1D13719 also has an SD
    interface enable in 0004 bit 7 (its card pins are shared GPIOs); the
    stock S66 trace (60 s) writes neither 0004 nor 0016, and its only write
    outside the S1D13719's set is 0180 |= 0800, once per wake (0.901290 s,
    9.295831 s).
42. **Without CLK32K** the bridge still runs its panel in LCD bypass, which
    needs no system clock, and 0000 reads correctly, but the PLL has no
    reference. On the owner's S66 every 6xxx register then read 0000, also
    right after FW89 wrote it.

43. **Card detect and pins.** On the S65 schematic (sheet 35) MMC_CD goes
    through R3584 (1 k) to the slot's contact C6, the card's VSS2; C3
    (VSS1) and the slot's pin 0 are on GND, C1 (DAT3) is tied to MMC_VCC.
    So a seated card grounds MMC_CD through its own VSS1–VSS2 link and the
    220 k pull-up (fact 13) reads high with no card. The S1D13719's SDCD#
    and SDWP pins have pull-downs of 30–144 kΩ (60 typical, its table
    6-3). On the owner's S66 with an empty slot, 6004 read 0000 with 6002 at
    its reset value 00FF, and 0019 (SDCD#, SDCMD, SDDAT0 high) after the
    stock's 6002=00E2: the 6002 bits that E2 clears (0, 2, 3, 4) are the
    6004 bits of SDCD#, SDCLK, SDCMD and SDDAT0, and SDCLK is driven low.
    This fits 6002 bit n as a pull-down on the pin of 6004 bit n, so with
    00FF MMC_CD can't read high; the stock reads the detect only with E2
    (on) or FE (off, every pull-down but SDCD#'s). Not confirmed by any
    document. SDCMD and SDDAT0 high with E2 fit MMC_VCC being on (their
    pull-ups go to MMC_VCC, fact 13). MMC_CD also has a 10 nF capacitor
    (C3583) to ground at the bridge side, so with the 220 k it rises with a
    time constant of about 2.2 ms once a pull-down lets go.
44. **S1D13719 bits behind the readings below**: 6000 bit 3 (software reset),
    600C (all bits) and 0114 (camera control) are write-only, so 6000=0009
    reading 0001, 600C reading 0000 and 0114 reading 0000 are expected.
    6106: bit 7 reserved, bit 6 SDCD# as sampled, bit 5 Data Writable,
    bit 4 Data Readable, bit 3 data CRC error, bit 2 Response Over (no
    response within 64 clocks), bit 1 response CRC error, bit 0 Time Over;
    00E0 is SDCD# high and idle with no error, and fact 18's idle check
    (6106 & 3F == 20) passes on it. 6008 bit 9 is SDCD# raw, bit 8 the
    detect interrupt. 6102 bit 6 sets SDGPO's level (0 high, 1 low, reset
    1); fact 12's power-on clears it, so SDGPO high is the card's power on
    if SDGPO is fact 13's SDPO. 6102 bit 0 set is the 1-bit bus. 6104's
    bits are separate starts, as fact 21 reads them. 6008: bit 9 SDCD#
    raw, 8 detect change, 7 SDCLK change done, 6 command sent, 5 response
    phase done, 4 busy wait done, 3 data received, 2 data sent, 1 eight
    clocks sent, 0 synchronous reset done; 600C clears them by bit.
45. **Stock trace before CMD0** (a bridge model that reads 0 everywhere, so
    the stock takes 6004 bit 0 for a card): 6000=0001, 0009,
    6104=01, then the card power (6002=00E2, 6102=0000) at 0.9512 s, in
    the controller init; 600C=FFFF, 600A=0100, 6100 bit 0 cleared at
    1.0888 s; at 3.3055 s the init clocks: 6104=01, 6104=02, 6100=00E0,
    6104=80, 6102=0001; then 600C=01FF, 6100 bit 0 cleared, 600C=0070,
    600A=0070, 6104=01 (the idle check, the emulator's 6106 not being 20),
    6102 with mode 0, the argument, 610C=0000, 6104=40 at 3.30638 s. No
    other wait or clock-stable check lies between, and no clocks are sent
    besides 6104=02. FW89's power-on and CMD0 write the same registers in
    the same order.
46. **R3 and the CRC flag.** The controller has no switch for the
    response CRC check (S1D13719 6102, bits 5-3 reserved), so an R3, whose
    CRC field is all ones, ends with 6106 bit 1 set: the owner's card
    answered CMD1 with 6106=0022 and 6008=0060. `A1395B98`
    reads the response whatever 6106 says (`A1395470` calls
    `mmc_read_response`) and passes the 6106 & 0F result as a flag; the
    init state machine `A11C2BBC` checks that flag in its CMD2, CMD3 and
    CMD9 states but not in its CMD1 state (state 5), which looks only at
    byte 0 (3F) and the OCR's ready bit.

### Phones

47. **Where the routines are.**

    | Routine | S66 v34 | S65 v58 | SP65 | CX75 v13 | CX75 v25 | M75 v12 | M75 v25 |
    |---|---|---|---|---|---|---|---|
    | Bridge register write | A096E7B0 | A129FA4C | A1299F98 | A0ABC7BC | A0ABE9FC | A0ABA6B4 | A0ABE0A8 |
    | Bridge register read | A096E8D4 | A129FB70 | A129A0BC | A0ABC8E0 | A0ABEB20 | A0ABA7D8 | A0ABE1CC |
    | Bridge reset pulse | A12E4FD8 | A12547E4 | A124D794 | A0A88C84 | A0A8AF8C | A0A86774 | A0A8A148 |
    | Bridge wake | A12E522C | A1254A38 | A124D9E8 | A0A88DFC | A0A8B104 | A0A868EC | A0A8A2C0 |
    | Bridge sleep | A12E54FC | A1254D40 | A124DCF0 | A0A890D0 | A0A8B3D8 | A0A86BC0 | A0A8A594 |
    | Start code | A1394C20 | A12A2F30 | A129D47C | A0ABFD10 | A0AC1F70 | A0ABDC08 | A0AC161C |
    | Card present | A1395320 | A12A3630 | A129DB7C | A0AC0410 | A0AC26E0 | A0ABE308 | A0AC1D8C |
    | Stop (operation 6) | A13954D4 | A12A37E4 | A129DD30 | A0AC05C4 | A0AC2900 | A0ABE4BC | A0AC1FAC |
    | Set clock | A1395668 | A12A3978 | A129DEC4 | A0AC0758 | A0AC2A88 | A0ABE650 | A0AC2134 |
    | Init clocks | A13956FC | A12A3A0C | A129DF58 | A0AC07EC | A0AC2B1C | A0ABE6E4 | A0AC21C8 |
    | Card power | A1395A90 | A12A3DA0 | A129E2EC | A0AC0B80 | A0AC2F20 | A0ABEA78 | A0AC25CC |
    | Controller init | A1395AE4 | A12A3DF4 | A129E340 | A0AC0BD4 | A0AC2F74 | A0ABEACC | A0AC2620 |
    | Command | A1395B98 | A12A3EA8 | A129E3F4 | A0AC0C88 | A0AC3028 | A0ABEB80 | A0AC26D4 |
    | Read | A1395DD4 | A12A40E4 | A129E630 | A0AC0EC4 | A0AC3304 | A0ABEDBC | A0AC29B0 |
    | Write | A1396034 | A12A4344 | A129E890 | A0AC1124 | A0AC3594 | A0ABF01C | A0AC2C40 |
    | Bridge interrupt | A1396444 | A12A4754 | A129ECA0 | A0AC1534 | A0AC3AD0 | A0ABF42C | A0AC317C |
    | Init states | A11C2BBC | A1256B60 | A124FB10 | A0A8AB68 | A0A8CE70 | A0A88658 | A0A8C02C |
    | Read states | A11C3308 | A12572AC | A125025C | A0A8B2B4 | A0A8D5C0 | A0A88DA4 | A0A8C77C |
    | Write states | A11C3650 | A12575F4 | A12505A4 | A0A8B5FC | A0A8D918 | A0A890EC | A0A8CAD4 |
    | Sector transfer | A096B97C | A126AD7C | A126430C | A08B5044 | A08B72CC | A08B3198 | A08B61AC |
    | Wait with time-out | A096BA8C | A126AE8C | A126441C | A08B5154 | A08B73DC | A08B32A8 | A08B62BC |

48. **How alike they are.** The card block, its offsets and its values are the same on all five phones.
    The routines were compared instruction by instruction with branch offsets and pool addresses
    masked and the pool's constants compared:
    * S66 v34, S65 v58, SP65: the card driver, the protocol and the register access are identical.
      The wake and the sleep of the S65 and SP65 have a test more (fact 51).
    * CX75 v13 and M75 v12: the driver and the protocol are the S66's with 60000 for 52000 (fact 30).
    * CX75 v25 and M75 v25 are identical to each other and a later version of the same source: it
      writes trace records (a write reads 6104 and 6004 once more for them, nothing depends on it),
      takes 200 for the two limits of 50 (facts 32, 56), and refuses to read or write
      before a finished init (A0A8D8C8, A0A8DCD0).
    * In the run, all seven gave the same register writes in the same order for the init and for
      reads and writes of one and three blocks, and the same end in the error cases of
      fact 57 but for those limits.
49. **What differs by phone.**

    | | S66, S65 | SP65 | CX75, M75 |
    |---|---|---|---|
    | System clock for the divider | 52000 kHz | 52000 kHz | 60000 kHz |
    | 000E (PLL) | 2840 | 2840 | 1E48 |
    | 0004 | not written | not written | 00C0 after the reset pulse (CX75 v25 A0A8C458, M75 v25 A0A8B614) |
    | 0180 bit 11 at wake and sleep | set | cleared | set |
    | 0100 at wake | 0001 | 0001 | 0009 |
    | 0110 at wake | 0409 | 0000 | 0409 |
    | 0014 at the first wake | 0600 | 0600 | bit 0 cleared, else kept (0211 to 0210 in the trace) |
    | PLL waits, first wake | 11 ticks | 11 ticks | 32 and 21 ticks |
    | PLL waits, later wakes | 25 and 21 ticks | 25 and 21 ticks | 32 and 21 ticks |
    | DIF_BR for the bridge | 1 | 1 | 0 |
    | Tries of CMD1, polls of CMD13 after a write | 50 | 50 | 50 (v13, v12), 200 (v25) |

    From the code and from the wake and sleep in the run. The traces of the S66 v34, S65 v58, CX75 v25
    and M75 v12 show the same; the SP65's stock doesn't start in the emulator.
50. **CX75 and M75 bridge.** The bus is the S66's: 16-bit words on the DIF, GPIO54 select, GPIO25 RS,
    GPIO27 reset, the framing of facts 1 and 2 (CX75 v25 A0ABE9FC, A0ABEB20), CLK32K on GPIO61. The
    first start of the bridge (CX75 v25 A0A8C520) sets the PLL to 2840; the wake (`A0A8B104`) sets it
    to 1E48, by fact 41's formula 2 × 915 × 32.768 kHz = 59.97 MHz, before the card is used. The stock
    chooses no other FIFO routine there: it stops with a fatal error unless 0000 bits 1-0 are 3
    (A0AC0330, A0A8C484), and then uses the FIFO by DMA as the S66 does.
51. **SP65.** The wake and the sleep of the S65 and SP65 test the mobile type (S65 A1254A6C, A1254BE4,
    A1254CB8, A1254D64; SP65 at the same places from A124D9E8 and A124DCF0). Type 3 clears 0180 bit 11
    where others set it and leaves 0110 at 0 where others write 0409. The SP65 stock accepts only type
    3 (A124C5A4), the S65 stock only type 6 (A12535F4).

### Interrupts and operations

52. **Bridge interrupt.** `A096E58C` and `A096E5F0` (the same in all seven stocks) take two inputs:
    CAPCOM1 channel 0 on a rising edge with handler `A10BE13C`, whose input is GPIO5 (KP_IN5, CIF_INT
    in the bsp's board files), and SCU EXTI1 on a falling edge with handler `A10BE1AC`. Their service
    request registers F41000F4 and F44000BC get 1000 (on), 0 (off) and |= 4000 (acknowledge) from
    `A096E710`, `A096E72C` and `A096E748`. Which pin feeds EXTI1 isn't identified.
53. **How an operation runs.** The interrupt handler `A1396444` returns if 0A00 bit 7 is clear, reads
    6008, writes 600C=01FF, clears 6100 bit 0 and 0A04 bit 7, and ORs 6008 into an event word. A job
    then runs the operation's next step (`A1396370`), with 0A02 bit 7 cleared around it. So 6008 is
    acknowledged at every interrupt, and the steps below test the event word. Every operation starts
    with the presence check (fact 16) and ends with `A139549C`: event word 0, 600A=0100, 0A02 bit 7
    set; then the response registers are read (fact 25).

### Reading and writing blocks

54. **Read** `A1395DD4`, CMD17 or CMD18:
    1. 6004 bit 0 must be 0. 600C=0008; 600A |= 0008.
    2. If 6106 & 3F isn't 20: the reset of fact 18.
    3. 6102 = (6102 & ~6) | 0 for CMD17, 2 for CMD18. 610A=0000, 6108=0002 (512 bytes).
    4. The byte address to 6110, 6112, 6114, 6116, most significant byte first; 610C = 11 or 12;
       6104=0068.
    5. Wait for event 08. Then 6106 & 1F must be 10, else "Read Status %x" and the read fails.
    6. 512 bytes from 6118. If blocks are left: 6104=0008 and back to 5.
    7. End of the operation; the response read then is the R1 of CMD17 or CMD18.
55. **Write** `A1396034`, CMD24 or CMD25:
    1. 6004 bit 0 must be 0. 600C=0034; 600A |= 0034.
    2. If 6106 & 3F isn't 20: the reset of fact 18.
    3. 6102 = (6102 & ~6) | 0 for CMD24, 2 for CMD25. 610A=0000, 6108=0002.
    4. The byte address to 6110-6116; 610C = 18 or 19; 6104=0060.
    5. Wait for event 20 (the response). 6106 & 6 must be 0, else "Write Status %x".
    6. 6106 & 29 must be 20, else "WriteNext Status %x". From the second block on, this comes at event
       04 (the previous block is sent) and is where a CRC error of an earlier block is noticed.
    7. 512 bytes to 6118. From the second block on, the card may still be busy with the one before.
    8. If 6104 or 6008 shows bit 4, wait for event 10 (the previous block's busy is over).
    9. 6104=0014 (send the block, then wait for busy). If blocks are left: back to 6.
    10. After the last block, at the next event: done if 6104 reads 0, event 10 has come or 6004 bit 4
        is high; else done at the event after it. 6106 isn't read again.
    11. End of the operation; the response read then is the R1 of CMD24 or CMD25.
56. **Around the blocks** (`A11C3308`, `A11C3650`), RCA 1:
    1. CMD13. In state 3 (stby) CMD7 goes out and its response must show state 4. A card that answers
       CMD7 with the state it was in, as the MMC specification has it, fails here and
       is in tran for the next transfer.
    2. State must be 4 (tran).
    3. Read: CMD17 for one block, CMD18 for more. The top 16 bits of its R1 must be 0; after CMD18,
       CMD12 with argument 0 and start code 70, whose R1's top 16 bits must be 0. Then CMD13 must
       return exactly 00000900.
    4. Write: CMD24 for one block, CMD25 for more. After CMD25 the top 16 bits of the R1 must be 0,
       then CMD12 the same way, its R1 not checked. CMD24's R1 isn't checked either. Then CMD13 again
       and again without a pause until the state is 4; more than 50 polls (v25: 200, A0A8D934) fail
       the write. The top 16 bits of the last R1 must be 0.
    The layer above asks for up to 256 blocks at once (`A096B97C`), 4 at a time while another client
    has the card locked.

### Errors, time-outs and power

57. **What an error does.** No transfer is repeated, by the driver, the sector transfer `A096B97C` or
    the file system's `A0A23CFC` (read) and `A0A23DB4` (write). A failed one sends no CMD12 and no CMD13,
    read or write alike. After every failure, whatever its cause, the sector transfer runs operation 6
    (`A11C27E8` at A096BA34; after a time-out it has run once already, from `A11C35FC` or `A11C39EC`) and
    the presence check, operation 7 (`A11C321C`), then reports the error. The same calls follow in all
    seven stocks (S65 v58 A126AE20, SP65 A12643B0, CX75 v13 A08B50E8 and v25 A08B7370, M75 v12 A08B323C
    and v25 A08B6250). Neither operation writes 6104. The controller is reset by the next command's idle
    check (fact 18), and only if 6106 & 3F isn't 20: a read whose block never came leaves 6104=0008 and
    6106=0020 in the emulator, so the next command is written over the pending receive. The card isn't
    started again either: only a sleep (fact 61), a new card or a service command does that. A card left
    in the data state therefore fails every access until the bridge has slept.

    | Case | Stock (from the code, and in the run) |
    |---|---|
    | No card at the start | fails, nothing sent |
    | No response to CMD13, CMD24, CMD25 (6106 bit 2) | fails at once |
    | No data after CMD17, CMD18, or the card stays silent in a write | fails after 216 ticks (fact 58) |
    | CRC error of a read block | fails at once, the rest isn't read |
    | CRC error of a written block but the last | fails before the next block is sent |
    | CRC error of the last or only block (6106 bit 3) | not noticed |
    | Error bits in the R1 of CMD17, CMD18, or of CMD12 after a read | fails at once |
    | Error bits in the R1 of CMD25 | fails, but only after 216 ticks: the caller isn't told |
    | Error bits in the R1 of CMD24, or of CMD12 after a write | ignored |
    | The card stays in another state than tran after a write | fails after 50 or 200 polls. The poll counter then stays over its limit, so the next write fails without a command unless a read or an init comes first |
    | Card removed | fact 60 |

58. **Time-out.** One wait covers a whole operation, that is the whole init, or a transfer with its
    CMD13s and CMD12: 216 ticks, 997 ms (`A096BA8C`, D8 at A096BAA0; the same in all seven stocks).
    The waits for 6104 bits 0, 1 and 7 at init and clock changes have no limit; the idle check's has
    500 ticks. On a time-out the stock runs operation 6 (`A13954D4`): the operation is ended (fact
    53), 600C=01FF, 0A04 bit 7 cleared, 0A02 bit 7 set. It writes no 6104: the reset comes with the
    next command's idle check. Then it checks the presence again and reports the failure. The CX75
    and M75 stocks raise a fatal error at the time-out before that (CX75 v25 A08B7438).
59. **Card limits.** Write protection is the CSD's only: with TMP_WRITE_PROTECT or PERM_WRITE_PROTECT
    set, `A11C39EC` refuses without a command. 6004 bit 1 (SDWP) isn't used. A READ_BL_LEN below 512
    is refused, one above needs READ_BL_PARTIAL and WRITE_BL_PARTIAL (`A11C2864`). The size is
    (C_SIZE + 1) << (C_SIZE_MULT + 2) blocks. There is no high capacity: CMD1 doesn't ask for sector
    mode, no EXT_CSD is read, the address is a byte address. The bus stays 1 bit wide (6102 bit 0).
60. **Insertion and removal.** A detect change (6008 bit 8) sleeps 20 ticks, acknowledges as in fact 53
    and calls `A11C3B98`: a running operation fails at once, and a message makes the card task check
    the presence (operation 7). Without a card it aborts the volume and lets the bridge sleep; with
    one it mounts it.
61. **Power.** The bridge and the card are off when nobody uses the card: 1083 ticks (5.0 s) after the
    last access (`A12F8B50`) the bridge goes to sleep (fact 8), which switches the card off. The S66
    trace shows it, 3.51 s to 8.50 s. The next access wakes the bridge and runs the whole init again.
    The first mount comes about 3 s after the start.
62. **Panel or card, never both.** A card operation is refused while the panel has the bridge in bypass:
    on the CX75 v25 a request in another bridge state than 2 (awake) is a fatal error (A0AC2784), the
    interrupt handler `A0ABDB80` takes an event outside state 2 for the detect only, and `A0A8B544` and
    `A0A8B4A8`, which start and end the bypass around a frame, change between the states 2 and 3 only.
63. **The interrupt pin** (fact 52) is GPIO5 with configuration 00000003: input ALT2, no pull, CAPCOM1
    CC0. It is KP_IN5 in the bsp, and no SGOLD keypad with a card slot uses that line.
64. **The first start on the CX75 and M75** (CX75 v25 A0A8C458, A0A8C520, A0A8C614): CLK32K on;
    0004=00C0, 0014=1211, 000C=1027, 000E=2840, 0010=0103, 0018=0, 0012=0; 25 ticks; 0014 and 0202
    kept and set to 0; the panel is identified through 0060 and the transfer polarity set in 003C; then
    0060=0, 0202 and 0014 as they were, 0012=0101, CLK32K off. The panel is driven in bypass with the
    bridge's clock off from then on.

## Seen on the owner's S66

Readings of FW89's RAM-boot and builds on one phone. The names of the bits are in facts 43
and 44.

| Condition | Readings |
|---|---|
| any | 0000 = 706A, so the identity check (fact 7) passes |
| no CLK32K | 6000, 6002, 6004, 6100, 6102 and 6106 read 0000 after being written, and every command returns zeros: the card block takes no writes (fact 42). MMC_CD then seems low only because 6004 reads 0 |
| CLK32K on, before power-on | CGU_CON2 bit 24 set, the PLL registers read back as written, 0014 = 06C0 (memory idle), 6002 = 00FF, 6004 = 0000 |
| slot empty, after power-on | 6000 = 0001, 6002 = 00E2, 6004 = 0019, 6100 = 00E0, 6102 = 0001, 6106 = 00E0 |
| slot empty, card supply off (6002 = 00FE) | 6004 = 0000 a few µs after the write and 0001 some ms later (fact 43's 10 nF charging); SDCMD and SDDAT0 read 0, after 00E2 1 |
| slot empty, commands sent anyway | CMD0: 6008 = 03C3, then 0240; CMD1, CMD8 and CMD55: 6008 = 0260 or 0261 with 6106 = 00E4 (no start bit within 64 clocks). The controller clocks every command out at field E, and nothing answers |
| card in | MMC_CD low with 6002 = 00FE; after power-on 6004 = 0018 and SDCMD high (supply up); CMD0: 6106 = 0020; CMD1 00FF8000: 6008 = 0060, 6106 = 0022, an R3 whose CRC the controller flags (fact 46). CMD8 and CMD55 after that got no answer (6106 = 0024), as an MMC card in that state gives |

So detect, power, clock and command issue work.

**The bridge's name.** hwdb has an S1D13732 on the S65 and S66 (since 49d496a), as the S65 schematic
does (S1D13732B01). The emulator's S1D13732 answers 706B in 0000; bits 1-0 are the revision, so the
phone's 706A is the same chip code. FW89 calls it S1D13716, the name the bsp had, and drives it with
the registers traced from the stock, whatever the name.

## FW89 driver

| Part | File |
|---|---|
| The card controller, [hal/mmci.h](../../hal/include/hal/mmci.h) | `hal/src/mmci/s1d13716_mmc.c` |
| The bridge's wake and sleep (facts 6-8, 49) | `hal/src/dif/sgold_bridge.c` |
| Register access, sessions, the display's start (facts 1, 2, 64) | `hal/src/dif/sgold_display.c` |
| Identification, transfers, retries, idle sleep | `platform/sd/sd.c`, shared with SGOLD2 |
| What differs by phone (fact 49) | `struct fw89_card_bridge` from `R65_CARD_BRIDGE`, `tools/boardgen/r65_stock.py` |

FW89 writes what the stock writes, in its order, with its waits. `tools/re/stock_card_run.py` runs each
stock's own code and keeps its accesses in `test/host/platform/sgold_card.seq`; the host test
`platform.test_sd_s66` holds FW89's accesses against that file for each phone: first and later wake,
sleep, init, reads and writes of one and three blocks, and six failures with what follows them (no data, a CRC error in a read
and in a write, a block that never ends, no answer to CMD13, no card).

| Phone | Stocks run | FW89 the same | With a card in the emulator | Not proven |
|---|---|---|---|---|
| S66 | v34 | yes | stock and FW89 | writing on a phone |
| S65 | v58 | yes | stock and FW89 | reading and writing on a phone |
| SP65 | the GTI dump | yes | neither: its stock doesn't start there | the same |
| CX75 | v13, v25 | yes | stock and FW89 | the same; how the slot is wired |
| M75 | v12, v25 | yes | stock and FW89 | the same; how the slot is wired |

What a phone's log has to show is under [To test on a phone](#to-test-on-a-phone).

Differences from the stock, all deliberate:

* **Confirming CMD3.** On an S66 with an RS-MMC the bridge reports 6008=0060, 6106=0020,
  response 03 00800500 each time. The card is in IDENT with COM_CRC_ERROR set. When that
  is the only error, ask the new RCA for status with CMD13 before CMD9. Continue only on
  a clean STBY response. A model that repeats the error or sets a second error fails the probe.
* **Polling.** The stock's interrupt handler and job are one loop here: it reads 6008 until all events the
  step waits for are there, then acknowledges as the handler does. FW89 enables no interrupt at the
  PMB8875.
* **The CPU feeds the FIFO**, with the bursts the stock has for that (fact 4's `A096FE68` and `A096FCB0`);
  the stock takes the DMA controller where the bridge's memory test passes. A bridge whose revision
  (0000 bits 1-0) is below 2 is read byte by byte, as by the stock (`A096FE34`).
* **The panel waits** for one operation of up to 8 blocks and gets the bridge between operations. During
  the wake it may draw in the two waits of 30 and 50 ticks, in which the stock draws nothing.
* **The last block of a write is checked** (6106 & 29), which the stock leaves out (fact 55).
* **A failed transfer is repeated**, up to three times in all, reads and writes alike. First comes all the
  stock does (fact 57): operation 6, the presence check, and the reset if the next command finds the
  controller not idle. Then, where the stock reports the error, FW89 sends CMD12, which takes the card out
  of the data or receive state it can be left in, polls CMD13 until the card is ready, for up to 5 s
  (the stock 50 or 200 times, after a good write only), and starts the transfer again. FW89 doesn't add
  a reset of its own before CMD12: the stock launches its next command the same way.
  In an emulator with a card model that loses blocks, reads and writes alike come through on the second
  try, on the S66 and the CX75, and the files compare whole.
* **The R1 of CMD24 and of CMD12** after a write counts; the stock ignores both.
* **CMD1** is repeated every 10 ms (the stock at once), and a card that never answers it is started again
  with sector mode offered (over 2 GB), then tried as an SD card in an adapter. The stock knows only
  MMC up to 2 GB.
* **After a sleep** (fact 61, 5 s without an access) the card is identified again and must be the same:
  same CID, same size, and no detect change while the bridge slept. Otherwise it counts as removed, so
  what FW89 knows of an old card's FAT never reaches another card, or the same one after a PC wrote it.
* **The detect** is asked every 500 ms: 6008 bit 8 and 6004 bit 0 while the bridge is awake, GPIO5's level
  while it sleeps. FW89 sees with every command whether GPIO5 follows the events. If it doesn't in the
  first three commands, or calls three times without a change, the log says so, the bridge stays awake
  with the card's power off, and 6004 is asked.
* **A time-out** covers one operation, the stock's a transfer with its CMD13s and CMD12 (fact 58).

`CONFIG_FW89_CARD_READONLY` makes /card read-only; it is off in every image.

### To test on a phone

Put in a card with nothing on it that is needed, copy a few files to it in Files, switch off, take the
card out and look at it in a PC. The phone's log then has:

* `card: on: 0000=… pll … line …`: every register of the start (the values that are right are in
  [Seen on the owner's S66](#seen-on-the-owners-s66));
* `card: the bridge's interrupt line works`, or that it doesn't;
* `card: CMDn … -> 0 6008=… 6106=…` for the identification, then `storaged: card … mounted /card`;
* a line for the first read or write that went through, and for every failed one:
  `card: CMDn … block b of n -> error 6008=… 6106=before/after resp i …`. `resp` is the number of the
  command the card answered (0 to 63) and its status. When it isn't the command that was sent, the
  bridge lost a register write; when it is and no data came, the status says why.

## Not known

* The divide ratios of 6100 on these phones' own chips (fact 30 has them from a sibling and from the
  emulator's register file).
* Whether the bridge's SDCLK reaches the slot: no register shows it.
* No S66 schematic is in the reference set; the S65's is the only source
  for the slot wiring.
* Whether a card works all the way: the last log with a card stops at its
  CMD1 answer. No log yet shows a card identified, read, written or mounted.
* What 6106 reads after the last block of a write on the real chip (fact 55): if it isn't idle there,
  FW89 repeats a write that was good and in the end reports an error; the log line shows the value.
* Whether the real controller takes CMD12 while 6104 still shows a pending receive. The stock's own next
  command (CMD13) would go out over it too, but no trace of a real phone shows that case. In the log: the
  line `card: CMD12` after a failed read, with `-> 0`.
* Why a data block sometimes never comes in the emulator with a card model, on a very busy host: five
  runs of about 350 ended with the command answered, no data and three failed tries. The failed line's
  `resp` tells whether the card got the command that was sent.
* What the 6002 bits (fact 43 is an inference) and 0180 do (neither is
  in the S1D13719), and how far
  the S1D13716 differs from the S1D13719 elsewhere (0110, 0114 and 0100
  are camera registers there, 0A00–0A04 the interrupt registers).
* Which pin feeds the bridge's second interrupt input, SCU EXTI1 (fact 52).
* How the real controller answers in the error cases of fact 57: the run's controller is simulated.
* Whether the CX75 and M75 slots are wired as the S65's (fact 13). Their stocks use the same detect bit
  and polarity, power sequence and bus width; no schematic was read for them.
* Why the CX75 and M75 stocks write 0004=00C0. The S1D13719 has its SD interface enable in bit 7;
  the S66 family's cards work without the write.
* Whether the S66 slot is wired as on the S65 schematic (the owner says
  the two phones' hardware is the same).

## No-card trace boundary

The emulator's bridge reports no card (6004 bit 0 set). The S66 v34, S65 v58, CX75 v25 and M75 v12
stocks then power the card at the first wake (fact 11), read 6004 once at the mount (3.51 s on the
S66), read 6134-613E, and send no command. The bridge sleeps after 5 s, or at once on the CX75.

`tools/sgold/mmc_trace.py` lists the commands of a trace taken with `--trace-io DIF,GPIO
--trace-time`:

```sh
python3 tools/sgold/mmc_trace.py build/run/sgp-card/trace.log
```

With no card it reports "no complete MMC command launches found". It checks the GPIO selections, the
register write framing and the order of a command's bytes. It doesn't infer completion or show
responses or sector data.
