# S66 removable storage controller

The S66's RS-MMC slot hangs off a card controller inside its display bridge,
the Epson S1D13716 on the serial DIF (the R65 BSP names the chip). This is
separate from the internal FFS volumes in [sgold-ffs.md](sgold-ffs.md) and has
nothing in common with the PMB8876 MMCI ([mmci.md](mmci.md)).

Sources: Ghidra on the Cingular S66 stock image (project `/S66`, ARM v5T
little-endian, base A0000000); traces of the same unmodified image in the
emulator; the S65 schematic in the reference set (R65 board, sheets 10 and
35); Epson's public
[S1D13719 Hardware Functional Specification, Rev. 1.6](https://global-origin.epson.com/products_and_drivers/semicon/pdf/id003185.pdf),
a sibling chip whose card and clock registers match the stock's use
(fact 41; no S1D13716 document was found). The
emulator's S1D13716 returns 0 for every register read, so read-modify-write
values in a trace are the model's. Masks and constants below come from the
code. No card insertion or transfer has been observed: the emulator has no
card behind this bridge ([gap](../emu-gaps/2026-12-13-s66-mmc.md)).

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
3. Both wrap the access in `A096E72C(1)`/`A096E710(1)` (a write of 0 and
   then 1000 to a register found through RAM tables; not identified) and
   refuse to run while the bridge's pixel DMA is active (`A11D3524`, message
   "Write REG %04X while Dma").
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

6. **Wake** `A12E522C` (`bridge_wake`, state A12E5200 going 1 to 2). In the
   traced branch: `A1257B08(1)` (`clk32k_request`: the bridge's CLKI on,
   fact 39); `A0AAB390` (`A0B31D64(1, 1)`: GPIO26 and GPIO58 high, trace
   0.901229 s); `A12E5170` (the DIF's "SSL" taken by `A0B320C0` and set up
   by `A0B3176C`, `DifMgr_InitSSL`: DIF_CON=4000, DIF_CLC=0 at 0.901069 s);
   `A12E6BE4` (logical pin 6, GPIO58, high; 0014 &= ~1000); 0180 |= 0800;
   the identity check (fact 7); 0014=0600, 000C=1027, 000E=2840,
   0010=0103, 0018=0000, 0014 |= 0001, 0012=0000; sleep 11 ticks;
   0014 &= ~0001; the memory test (fact 4); 030C &= ~1 (`A096EAD4`), 030C
   |= 2 (`A096EAE0`); 0300=0003, 0110 &= ~1, 0114=0001, 0100=0001,
   0110=0409; then the card controller init `A1395AE4` (fact 11),
   `A0B320A4` and `A096E748`. The first-boot branch writes the same
   registers with 25- and 21-tick sleeps. In the trace the wake's first
   bridge access (a read of 0014) is 16 µs after its CLK32K enable.
7. The wake requires register 0000 & FC == 68, else it reports an error.
8. **Sleep** `A12E54FC` (`bridge_sleep`): card power off (`A1395A90(0)`),
   0180 bit 11 set, 0014 bit 0 set, 0012=0101, then `A12E6C04` (pin 6
   high, 0014 |= 1000, logical pin 28 low).
9. Around each panel frame the stock sets 0014 bit 12 and clears it again
   afterwards (trace: 1000 written before the pixel burst, 0000 after,
   about 29 ms apart). FW89's display writes 0014=1600 once and keeps it.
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
    interrupt. Which PMB8875 input the bridge interrupt reaches isn't known.
15. Handlers `A1396444` and `A13964AC` (`mmc_bridge_irq`, `mmc_bridge_irq2`): on 6008 bit 8
    they sleep 20 ticks (about 92 ms) and call the detect callback
    (registered by `A1395390` from `A11C3BEC`). Otherwise they OR 6008 into
    the driver's event word and dispatch `A1396370` by operation: 2 command
    `A1395B98`, 3 read `A1395DD4`, 4 write `A1396034`, 5 init clocks
    `A13956FC`, 6 reset or detect `A13954D4`, 7 presence `A1395588`.
16. **Presence** `A1395320` (`mmc_card_present`, literal 6004 at
    A1394B20): waits up to 10 one-tick sleeps while `A10BE1DC()` is 8
    (not identified), then reports a card while 6004 bit 0 is clear. With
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
    unreferenced polled `A1395084`: if 6106 bit 4 is set, reset (6104=01);
    mode, length, argument, index, 6104=60 (CMD24, CMD25); wait for 6104
    to clear; require 6106 & 6 == 0 ("Write Status %x"). Per block: the
    live path requires 6106 & 29 == 20 ("WriteNext Status %x"); 512 bytes
    into 6118 through the write routine; wait for 6104 bit 4 to clear;
    6104=14; wait for 6104 bit 2 to clear; 6106 & 9 fails the block. At the
    end wait for 6104 to clear (live: the busy event or 6004 bit 4). The
    live path enables 600A bits 2, 4, 5 (600C=34 first).

### Clocks

28. **Init clocks** `A13956FC` (operation 5): 6104=01 and wait for bit 0
    to clear; 6104=02 and wait for bit 1; the clock for 390 kHz
    (A1395D90=186); 6102 bit 0 set.
29. Operation 7, the presence check `A1395588`, is called from
    `A11C3154` (at A11C31D0) and `A13955A8`.
30. **Clock** `A1395668(kHz)` (`mmc_set_clock_khz`): q = 52000 / kHz
    (`A0836F4C(a, b)` is b / a). 6100 bits 7–4 become 3 for q below 5, 5
    for 5–62, 9 for 63–130, A for 131, E for 132–255, F above, written
    with mask FF0F; then 6104=80 and a wait for bit 7 to clear. 390 kHz
    gives q 133, field E (the trace shows 6100=00E0 at 3.76708 s). The
    pin frequency of each field isn't known.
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
    CMD1 try counter over", A11C2BD8); CMD2; CMD3 with 00010000, state 2
    required ("MMC State %i expect E_IdentState"); CMD9 with 00010000, the
    CSD and the clock (fact 31); CMD13, state 3; CMD7 (code 70), state 3;
    CMD16 with 200, state 4.
33. **Blocks** `A11C3308` (`mmc_read_sm`) and `A11C3650`
    (`mmc_write_sm`): CMD13; CMD7 if the card is in stby; the state must
    be tran ("MMC WriteBlock: wrong State %i"); address = block << 9. Read:
    CMD17 for one block, CMD18 for more, then R1 >> 16 must be 0 and CMD12
    (code 70) follows; then CMD13 must return exactly 900 ("MMC Status BR
    %x"). Write: CMD24 or CMD25 (`A11C3804` calls `A1395874`), CMD12 after
    CMD25, then CMD13 until tran, at most 50 times; the last R1 >> 16 must
    be 0 ("MMC Status BW %x").
34. Dead code: the polled SD/MMC init `A13946A0` (ACMD41 at most 5 tries,
    OCR 00FF8000 at A1394B68), `A1394F70` and `A139520C` have no
    references, and no pointer to them was found. The S66 stock drives MMC
    only.

### S65

35. The S65 runs the same card driver. `tools/re/locate.py` finds each
    routine above in an S65 stock dump at another address, most halfwords
    equal (the rest are branch offsets and pool addresses): the register
    read and write (fact 1, 2), `mmc_card_present`, `mmc_start_code` (all
    halfwords equal), `mmc_bridge_init`, `mmc_cmd`, `mmc_read`,
    `mmc_bridge_irq` and `mmc_init_sm` (432 of 466). Its strings "MMC Init
    CMD1 try counter over" and "Cmd %x Status" are there too.
36. A trace of that S65 stock in the emulator (`--device siemens-s65`, no
    card) shows what fact 32 and the no-card trace below show for the S66:
    CMD0 with start code 40 at 3.75 s, then CMD13 with 00010000 and start
    code 60 at 4.78 s.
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
42. **FW89 before this fix** never enabled CLK32K on the S65 or S66: the
    only user, hal_clk32_request, is built for the SGOLD2 phones. The
    bridge ran its panel in LCD bypass, which needs no system clock, and
    0000 read correctly, but with no CLKI the PLL had no reference. This
    matches the owner's second log: every 6xxx register read 0000, also
    right after FW89 wrote it.

43. **Card detect and pins.** On the S65 schematic (sheet 35) MMC_CD goes
    through R3584 (1 k) to the slot's contact C6, the card's VSS2; C3
    (VSS1) and the slot's pin 0 are on GND, C1 (DAT3) is tied to MMC_VCC.
    So a seated card grounds MMC_CD through its own VSS1–VSS2 link and the
    220 k pull-up (fact 13) reads high with no card. The S1D13719's SDCD#
    and SDWP pins have pull-downs of 30–144 kΩ (60 typical, its table
    6-3). On the owner's S66 (third and fourth logs below, empty slot) 6004 read 0000 with 6002 at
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
44. **S1D13719 bits behind the third log**: 6000 bit 3 (software reset),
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
45. **Stock trace before CMD0** (emulator, no card): 6000=0001, 0009,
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
    answered CMD1 with 6106=0022 and 6008=0060 (fifth log). `A1395B98`
    reads the response whatever 6106 says (`A1395470` calls
    `mmc_read_response`) and passes the 6106 & 0F result as a flag; the
    init state machine `A11C2BBC` checks that flag in its CMD2, CMD3 and
    CMD9 states but not in its CMD1 state (state 5), which looks only at
    byte 0 (3F) and the OCR's ready bit.

## Owner hardware log

The first owner build (RAM boot, `fw89-s66-card-ro-906d85ca`) logged:
register 0000 = 706A (identity check passes); 6004 = 0000 before power-on;
power-on and the 390 kHz clock (field E) done; CMD0 and an unanswered CMD8
both completed with 6104 = 0, 6106 = 0000 and a response of zeros. 6106
reading 0000 rather than 20 (idle, fact 24) after a command isn't
explained: either the controller reports nothing there, or reads of the
6xxx block return 0. The next build logs a read-back of 6000, 6002, 6004,
6100, 6102 and 6106 after power-on and the raw 6104, 6106, 6008 and 6004
after every command to tell these apart.

The second owner build (flash image `d45b905a`, release) answered it: 0000
read 706A, but 6000, 6002, 6004, 6100, 6102 and 6106 all read 0000 after
power-on, although FW89 had written 6000=0009, 6002=00E2 and the 6100
clock field; every command came back with 6104, 6106, 6008, 6004 and the
response all zero. So the card block took no writes and returned zeros:
fact 42. MMC_CD read low ("card in") only because 6004 read 0. storaged
printed "no card (cd low)", meaning no card answered; it now says
"no card answered".

The third owner build (RAM boot, `d73dc087`, with CLK32K) was first
reported with a card in the slot; the owner later said the slot was
empty in the day's later tests, and its detect reads the same as the
fourth log's, which ran with no card. CGU_CON2 bit 24 set; the PLL registers read back as written and
0014 read 06C0 (memory idle); the self-test said "writes stick". Before
power-on: 6002=00FF, 6004=0000. After 6002=00E2, 6102 bit 6 cleared, the
init clocks and 6100=00E0: 6000=0001, 6002=00E2, 6004=0019, 6100=00E0,
6102=0001, 6106=00E0. Every command then failed at once with 6104=0000,
6008=0000 and a zero response: FW89, like the stock (fact 16), launched
nothing while 6004 bit 0 was set, so no command reached the card. By
fact 43 the detect said "no card", and the "card in" of the earlier logs
was 6002's pull-downs (or the dead block).

The fourth owner build (RAM boot, `3fb2123d`) ran with the slot empty
(the owner, afterwards) and sent the commands regardless of the detect. "controller up" read 6004=0000 a few µs after 6002=00FE, and
the power-on log 6004=0001 with the same 00FE some ms later: fact 43's
10 nF still charging at the first read. With the card off (00FE) SDCMD
and SDDAT0 read 0, after 00E2 1. 6008 after each command, by fact 44:
CMD0 03C3 (raw SDCD# high, detect change, clock change, command sent,
eight clocks, reset: the set-up's flags not yet cleared), then 0240
(command sent); CMD1, CMD8 and CMD55 0260 or 0261 (command sent, response
phase over) with 6106=00E4, bit 2: no start bit within 64 clocks. The
controller clocked every command out at field E, the stock's own
identification setting (fact 30), and nothing answered on SDCMD, as
expected with no card. MMC_CD read high throughout, with the card supply
off and on: the detect works as fact 43 reads it. So far no log has had
a card in the slot with the block clocked.

The fifth owner build (RAM boot, `041778b8`, card in, 460800 baud) had
"controller up" read MMC_CD low (card in) with 6002=00FE; after power-on
6004=0018 and the MMC_VCC probe read SDCMD high (supply up). CMD0 went out
(6106=0020); CMD1 00FF8000 ended with 6008=0060 (command sent, response
phase done) and 6106=0022, response CRC error: the card answered, with
an R3 (fact 46). FW89 failed every 6106 error bit, also on an R3, and
took it as no answer; the SD fallback's CMD8 and CMD55 then got no
answer (6106=0024, Response Over), as an MMC card in that state gives.
Detect, power, clock and command issue work.

## FW89 driver

`hal/src/mmci/s1d13716_mmc.c` implements [hal/mmci.h](../../hal/include/hal/mmci.h)
for the SGOLD full build, whose boards are the S66 and the S65 (boardgen's
`R65_CARD`, facts 35–37); the bootcore's model string tells them apart. It's built with platform/sd and the vfat card
(`configs/common/card.defconfig`). The board gets `.has_card` from boardgen
and storaged mounts /card. Differences from the stock:

* The SGOLD builds have no debug console, so storaged watches the card
  for 60 s after the boot probe: once a second "storaged: pins <s>" with
  6002, 6004, 6008, 6102, 6106 and the detect level (6008 bit 8 is
  acknowledged after each line, so a set bit 8 is a detect change in the
  last second), and while no card is mounted a forced probe at 20, 40
  and 60 s ("storaged: probe again, detect ignored"), which sends the
  commands whatever the detect says. An insertion at any time is a
  detect edge (6004 bit 0 polled every 500 ms) and probes again as usual.
* "controller up" reads MMC_CD 10 ms after 6002=00FE (fact 43's
  capacitor). After power-on and before the init clocks, not in the
  stock: 6002=00EA for 10 ms pulls SDCMD down against its 10 k pull-up
  to MMC_VCC and logs whether SDCMD still reads high ("MMC_VCC up"), then
  00E2 again.
* As in the stock (fact 16), no command goes out while MMC_CD is high:
  the first after each power-on logs "no card (detect high, 6004=…):
  CMDn and the rest not sent" and the others fail at once without a
  line. Only the forced probes above send them. The controller writes
  6002=00FE (the stock's card-off value) before it reads the detect
  level for "controller up". Power-on logs 6002, 6004, 6008, 6102 and
  6106 with the card off, right after 6002=00E2, and 30 ticks later.
* Polled, not interrupt driven. The stock's live checks are applied after
  6104 reads 0 (facts 23, 26, 27). Each command acknowledges and enables
  the events as the live path does (600C=0070, 600A |= 0070) and reads
  6008 when 6104 is 0; afterwards 600C=01FF. The bridge interrupt isn't enabled
  (0A02 bit 7 stays as it is) because FW89 has no handler for it. Card
  detect is polled every 500 ms through 6004 bit 0, with a 100 ms debounce
  (platform/sd, when `hal_mmci_cd_attach` returns -ENOSYS).
* CLKI: the display turns CLK32K on (GPIO61 ALT1, CGU_CON2 bit 24) while the
  bridge is in reset on the S65 and S66, as the stock does (fact 40), and
  the card init turns it on again (no change if it is) before its first
  bridge access, as the wake does (fact 39). It stays on. The CPU governor's
  CGU_CON2 check (`hal_s66_set_cpu_mhz`) ignores that bit.
* The controller comes up at the first card power-on, after the display has
  brought the bridge up. It reads register 0000 before writing anything and
  stops if 0000 & FC isn't 68. It then follows facts 6 and 11 from 0180 on,
  without the memory test and with the card power moved to
  `hal_mmci_power_on`. The PLL starts with 0014 bit 0 set and the bridge
  held for 25 ticks, the stock's longer wait (fact 6) and over fact 41's
  100 ms; before, FW89 handed the bridge to the display during the wait,
  which cleared power save at once. The other calls of fact 6 are pin and
  DIF set-up that the display and the session already do.
* Self-test: at every power-on, before the card's power, 600A is written
  0070 and then 0100 (the stock's values; no bridge interrupt reaches the
  PMB) and read back after each. "writes stick" or "writes DROPPED" goes to
  the log.
* FIFO bytes use the single-access framing (facts 1, 2). That's the n = 1
  case of `A096FE68` and the stock's own read routine `A096FE34`.
* Bridge sessions (`hal/sgold.h`): the display takes the same lock around
  each panel update. A card session sets 0014=0600 and GPIO58 high, as the
  stock has them between frames (facts 9, 10). At the end it restores
  0014=1600 and GPIO58's previous configuration. The DIF goes to 16-bit mode
  for the session if the panel path left it in 8-bit mode. Waits longer than
  1 ms hand the bridge back to the display between polls. Every wait is
  bounded: 2.3 s for a reset, 1 s otherwise.
* The board is MMC-only (`card_mmc_only` from boardgen), so platform/sd
  identifies as the stock does first (fact 32): CMD0 twice, CMD1 with
  00FF8000 until ready, at most 50 tries, CMD2, CMD3 with RCA 1 (state 2),
  CMD9 and the CSD's clock, CMD13 (state 3), CMD7 (state 3), CMD16 with
  200 (state 4) ([D109](../decisions.md)). Not in the stock:
  * 10 ms between CMD1 tries where the stock goes on at once, so the card
    gets at least 0.5 s;
  * an MMC whose OCR reports sector mode (bits 30–29 = 10) gets bit 30 in
    the following CMD1s, block addressing, and its capacity from EXT_CSD
    (CMD8 as a one-block read, start code 68);
  * when CMD1 is never answered, SD identification follows: CMD0, CMD8,
    CMD55/ACMD41 (an SD card in an adapter), with SDHC found by CCS.
  Identification runs at the stock's 390 kHz (field E); data runs at
  platform/sd's 12 MHz MMC limit, which is field 3 like the stock's 20 MHz.
* A response error (6106 bits 0–3) is reported as -ETIMEDOUT (fact 24),
  except bit 1 (response CRC) on an R3 (CMD1, ACMD41), as the stock's
  CMD1 state does (fact 46).
  A response counts as missing when 6008 has no response event (bit 5)
  once it has shown one since power-on; before that, when an R3 doesn't
  start with 3F, a short response doesn't start with its index, or a long
  response is all zeros. The first owner build took the unanswered CMD8
  as answered with 00000000; platform/sd's SD probe then gave up with
  -EMEDIUMTYPE (-124).
* The first owner build has `CONFIG_FW89_CARD_READONLY`: /dev/mmcsd0
  refuses writes, so /card is mounted read-only. The write path follows
  fact 27 and passes the host test, but hasn't run on a phone.

Every step logs a "s66 card:" line: CGU_CON2 and GPIO61 after CLK32K, the
bridge identity, 0002, 0004, 0006, 0180, 0300 and 030C, 0000–0018 before
and after the PLL start, the card block before it's enabled, every register write of the set-up, power-on and
power-off with the value read back after it ("REG <- VALUE, reads X"), the
end of every wait with its time, the self-test, the controller and
detect level, power with the read-back above, each command with the raw
6104, 6106, 6008 and 6004 and the response, the clock fields and the first
read. storaged then logs the size
and the mount.

## Not known

* The divide ratio of each 6100 field. The base is the 52 MHz system clock
  if the S1D13719 holds for the S1D13716 (fact 41).
* Whether the bridge's SDCLK reaches the slot: no register shows it.
* No S66 schematic is in the reference set; the S65's is the only source
  for the slot wiring.
* Whether a card answers: no owner log has had a card in the slot with
  the bridge's CLKI running.
* What the 6002 bits (fact 43 is an inference) and 0180 do (neither is
  in the S1D13719), and how far
  the S1D13716 differs from the S1D13719 elsewhere (0110, 0114 and 0100
  are camera registers there, 0A00–0A04 the interrupt registers).
* Whether the S1D13716 needs the software reset of fact 41 when its
  hardware reset ran without CLKI: FW89 now starts CLKI before the reset,
  as the stock does, so this only matters if the display init is changed.
* What `A096E72C`, `A096E710` and `A096E748` write (fact 3): a register
  from RAM tables, set to 0, 1000 or ORed; perhaps the bridge interrupt's
  control on the PMB side.
* Which PMB8875 pin the bridge interrupt reaches.
* Whether the S66 slot is wired as on the S65 schematic (the owner says
  the two phones' hardware is the same).

## No-card trace boundary

The stock trace reaches 6004 and reads 6134–613E, writes 600C=0070
and 600A=0070, resets via 6104=01, then launches CMD0 at 3.767918321 s.
It returns to controller cleanup at 4.76281 s and launches CMD13 with
00010000 at 4.793789545 s. Another cleanup follows at 5.78469 s.
There is no successful CMD1, response or read in this run. Zero-valued
register reads in this model cannot establish the electrical card detect
state.

To check a local trace from a stock boot with the card argument omitted,
use the [gap reproducer](../emu-gaps/2026-12-13-s66-mmc.md) with
`--trace-io DIF,GPIO --trace-time`, then run the offline decoder.

```sh
python3 tools/sgold/mmc_trace.py build/run/sgp-card/trace.log
```

The decoder reports command launches only. In this run it printed
`CMD0 arg=00000000 start=40` and `CMD13 arg=00010000 start=60`.
It checks the GPIO selections, register write framing and ordered command
bytes. It does not infer completion or expose response or sector data.
