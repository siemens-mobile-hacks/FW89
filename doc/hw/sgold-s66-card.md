# S66 removable storage controller

The S66's RS-MMC slot hangs off a card controller inside its display bridge,
the Epson S1D13716 on the serial DIF (the R65 BSP names the chip). This is
separate from the internal FFS volumes in [sgold-ffs.md](sgold-ffs.md) and has
nothing in common with the PMB8876 MMCI ([mmci.md](mmci.md)).

Sources: Ghidra on the Cingular S66 stock image (project `/S66`, ARM v5T
little-endian, base A0000000); traces of the same unmodified image in the
emulator; the S65 schematic in the reference set (R65 board, sheet 35). The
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
   traced branch: `A1257B08`, `A0AAB390`, `A12E5170` (not identified);
   `A12E6BE4` (logical pin 6, GPIO58, high; 0014 &= ~1000); 0180 |= 0800;
   the identity check (fact 7); 0014=0600, 000C=1027, 000E=2840,
   0010=0103, 0018=0000, 0014 |= 0001, 0012=0000; sleep 11 ticks;
   0014 &= ~0001; the memory test (fact 4); 030C &= ~1, 030C |= 2;
   0300=0003, 0110 &= ~1, 0114=0001, 0100=0001, 0110=0409; then the card
   controller init `A1395AE4` (fact 11), `A0B320A4` and `A096E748`. The
   first-boot branch writes the same registers with 25- and 21-tick sleeps.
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
    idle; with 3F masked, 20 means idle with no error. Which bit is a
    timeout and which a CRC error isn't known.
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

## FW89 driver

`hal/src/mmci/s1d13716_mmc.c` implements [hal/mmci.h](../../hal/include/hal/mmci.h)
for the SGOLD full build, whose boards are the S66 and the S65 (boardgen's
`R65_CARD`, facts 35–37); the bootcore's model string tells them apart. It's built with platform/sd and the vfat card
(`configs/common/card.defconfig`). The board gets `.has_card` from boardgen
and storaged mounts /card. Differences from the stock:

* Polled, not interrupt driven. The stock's live checks are applied after
  6104 reads 0 (facts 23, 26, 27). Each command acknowledges and enables
  the events as the live path does (600C=0070, 600A |= 0070) and reads
  6008 when 6104 is 0; afterwards 600C=01FF. The bridge interrupt isn't enabled
  (0A02 bit 7 stays as it is) because FW89 has no handler for it. Card
  detect is polled every 500 ms through 6004 bit 0, with a 100 ms debounce
  (platform/sd, when `hal_mmci_cd_attach` returns -ENOSYS).
* The controller comes up at the first card power-on, after the display has
  brought the bridge up. It reads register 0000 before writing anything and
  stops if 0000 & FC isn't 68. It then follows facts 6 and 11 from 0180 on,
  without the memory test and with the card power moved to
  `hal_mmci_power_on`. The unidentified calls of fact 6 are left out.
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
* A response error (6106 bits 0–3) is reported as -ETIMEDOUT (fact 24).
  A response counts as missing when 6008 has no response event (bit 5)
  once it has shown one since power-on; before that, when an R3 doesn't
  start with 3F, a short response doesn't start with its index, or a long
  response is all zeros. The first owner build took the unanswered CMD8
  as answered with 00000000; platform/sd's SD probe then gave up with
  -EMEDIUMTYPE (-124).
* The first owner build has `CONFIG_FW89_CARD_READONLY`: /dev/mmcsd0
  refuses writes, so /card is mounted read-only. The write path follows
  fact 27 and passes the host test, but hasn't run on a phone.

Every step logs a "s66 card:" line: the bridge identity, the controller and
detect level, power with the read-back above, each command with the raw
6104, 6106, 6008 and 6004 and the response, the clock fields and the first
read. storaged then logs the size
and the mount.

## Not known

* The pin frequency of each 6100 field, and the controller's base clock.
* What the 6002 bits, 0180, 030C, 0300, 0110, 0114, 0100 and 0A00–0A04
  do, and what the wake's unidentified calls (fact 6) do.
* Which 6106 bit means timeout and which means CRC error.
* Which PMB8875 pin the bridge interrupt reaches.
* Whether the S66 slot is wired as on the S65 schematic (the owner says
  the two phones' hardware is the same).
* Whether DIF_RB returns the bridge's data with FW89's DIF set-up. The
  first owner log answers this one: it prints register 0000.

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
