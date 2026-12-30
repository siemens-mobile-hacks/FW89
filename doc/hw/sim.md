# SIM card: supply, activation, retries

How the stock powers, activates and talks to the SIM on the SGOLD2 and SGOLD phones, the network
lists it keeps on the card, and what FW89 does.

## Summary

The card's supply is the PMIC's SUPPLY_ENABLE_1 bit 4 (with SUPPLY_MODE bit 1 for 2.9 V), SIM
regulator A → VDD_SIM by the stock's own supply table (fact 14): the stock switches it on and off
only around the card, never for audio. The stock activates the card in a fixed order with fixed
waits (supply, 0.26 ms, I/O, clock, 0.1 ms, UART, 13.8 ms with reset low, a receiver restart, reset
high), waits 13.8 ms for the ATR, and without one deactivates in the reverse order, waits 92 ms and
tries again: three attempts, then the card counts as absent. There is no card-detect input: the
stock never reads SIM_STAT without a card, so the ATR alone decides "SIM present". There is one
supply voltage setting (voltage code 10); the stock never switches classes. The SIM pins (CC_IO,
CC_CLK, CC_RST) are the module's own pads, with no GPIO set-up. Register layout and the PPS:
[gsm-l1-calibration.md](gsm-l1-calibration.md) facts 10–17.

Traces: **T-SIM-ON** `tools/emu/emu.py start si-stock-sim --device siemens-el71
--flash EL71v45.bin --accessory data-cable --trace-io PMIC,SIM --trace-time --gsm off`;
**T-SIM-NONE** the same with `--sim none`; **T-SIM-IO** the same as T-SIM-ON with
`--trace-io SCU,CGU,GPIO,SIM,PMIC,STM`.

## Facts

Facts 1–12 are the EL71's; fact 13 shows the S75 and S68 run the same sequence.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **The card's supply is SUPPLY_ENABLE_1 (0x06) bit 4.** The SIM driver's supply hook is `PASIC_SetSupply` (A04F9274; state 1 on, 2 off), which asks `PASIC_SetVoltage` (A04FB3E4) for supply 9 with voltage code 10 (on) or 0 (off). Supply 9 sets or clears shadow 0x06 bit 4 and, for code 10, sets SUPPLY_MODE (0x0A) bit 1 by read-modify-write (code 4 would clear it); it is refused unless the caller is the supply's registered owner. The only caller of `PASIC_SetSupply` is the SIM power-off routine (A0578EC8); the power-on routine (A0578E2C) calls it through the same pointer. | el71 | Ghidra A04F9274, A04FB3E4 (case 9), A0578E2C, A0578EC8 | from stock code |
| 2 | In the traces the only writes of 0x06 = 0x1D (bit 4 set) are the card's activations, and 0x0D (bit 4 clear) its deactivations: T-SIM-ON 0x0A read 06, written 06, then 0x06 = 0x1D at 2.0653 s, between SIM_CON = SIMEN (2.06510 s) and SIMIOL (2.06557 s). The bsp's real-card test powers the card with the same bit (`unit/sim/test-card.c` `sim_supply_set`). The bsp names the bit `VSIMREGA_EN` (before its dcbb44a `VAUDREGA_EN`, "audio regulator A", which was wrong). | el71, s75, s68 | T-SIM-ON, T-SIM-NONE; [pmic-stock-writes.md](pmic-stock-writes.md) (0x1D on all three phones) | verified (emulated) |
| 3 | The SUPPLY_ENABLE_1 bits 2 and 3 (`VREGMEM1/2_EN` in the bsp) are on from boot (0x0D at 0.27 s) whether or not a card answers; they are not the card's switch. | el71 | T-SIM-ON, T-SIM-NONE | verified (emulated) |
| 4 | **One supply setting.** Every activation writes the same values (0x0A = 06, 0x06 = 1D), with and without a card, over all three attempts: no 1.8 V / 3 V class selection by retry. Code 10 is 2.9 V (fact 15). | el71 | T-SIM-NONE; fact 1 | verified (emulated) |
| 5 | **Activation order** (A0578E2C, then the PMIC completion A04F9268 for the supply request, then the timer A057A1DC): CLC DISR cleared with RMC 4; CON SIMEN, INCON and SIMRST cleared; BRF 0x5D; the supply request (fact 1); when the PMIC write completes a busy-wait of 0xFF µs; CON + SIMIOL, + ERROFF (INCON and SIMT0 clear), IRQEN = ENOKINT\|ENPAR\|ENOVR, IMSC = ERR\|OK; CON + SIMON (clock on); 100 µs; CON + UARTON; a 3-tick timer (13.8 ms); then UARTON off, the receiver's events re-armed, UARTON on, and SIMRST high (0x246C). | el71 | Ghidra A0578E2C, A04F9268, A057A1DC, A06291D8; T-SIM-ON 2.065101–2.079368 s | from stock code; verified (emulated) |
| 6 | The waits measured: 0x06 write to SIMIOL 0.27 ms; SIMON to UARTON 99.5 µs; UARTON to SIMRST 13.80 ms (3 ticks of 4.615 ms; about 44 800 card clocks with reset low and the clock running). | el71 | T-SIM-ON | verified (emulated) |
| 7 | **ATR wait:** a 3-tick timer (13.8 ms) from SIMRST high. In T-SIM-ON the first ATR byte's event came 5.05 ms after SIMRST. ERROFF stays set through the ATR and the PPS and is cleared when the stock enters T=0 (0x242E). | el71 | Ghidra A057A1DC; T-SIM-ON 2.079368, 2.084422 s; gsm-l1-calibration.md fact 12 | verified (emulated) |
| 8 | **Deactivation** (A0578EC8): UARTON off and the receiver's events masked (A06292A0); SIMRST low; 10 µs; SIMON off (clock); 10 µs; SIMIOL off; the supply off (fact 1, 0x06 = 0x0D); SIMEN off; CLC DISR. T-SIM-NONE: CON 0x46C → 0x44C → 0x4C → 0x48 → 0x40, CLC 0x401, then 0x06 = 0x0D 6.5 ms later. | el71 | Ghidra A0578EC8, A06292A0; T-SIM-NONE 2.093175–2.099724 s | from stock code; verified (emulated) |
| 9 | **Retries:** without an ATR the stock deactivates (fact 8), waits 20 ticks (92 ms) and activates again, three attempts in all (attempt counter in A0578FB0); after the third it reports the card absent and stops. T-SIM-NONE: SIMRST high at 2.0794, 2.2039, 2.3239 s, 0x06 = 0x0D after each, nothing more. | el71 | Ghidra A0578FB0; T-SIM-NONE | from stock code; verified (emulated) |
| 10 | **No card detect.** Without a card the stock reads neither SIM_STAT nor SIM_RIS (T-SIM-NONE: no access); STAT SIMDET is not used to decide presence. With a card it reads STAT only in T=0 (T0END). | el71 | T-SIM-NONE, T-SIM-ON | verified (emulated) |
| 11 | **No pin set-up.** Around the activation (2.064–2.080 s) the stock writes no GPIO, SCU or CGU register for the card: the GPIO writes are the display's (DIF_CD, DIF_RD) and PM_RF2_EN, the CGU writes the DSP's clocks. FPI1 stays PLL / 2 = 52 MHz (CGU_CON1 0x00420002), so the card clock is 3.25 MHz. The SIM signals are the module's own pads (board-s68.md fact 62: CC_IO, CC_CLK, CC_RST through an ESD filter). | el71 | T-SIM-IO | verified (emulated) |
| 12 | SIM_CON SIMVCC (bit 4) is never set by the stock, though the bsp's card test sets it after the supply. | el71 | T-SIM-ON; bsp `unit/sim/test-card.c` | verified (emulated) |
| 13 | **The S75 and the S68 do the same.** Stock S75v40 and S68v52: CLC 0x403 then 0x402 at boot; at the activation CLC RMC 4, CON SIMEN, BRF 0x5D, 0x0A read 06 and written 06, 0x06 = 0x1D, then SIMIOL 0.27 ms after the PMIC write, ERROFF, SIMON, UARTON 99.5 µs later, the receiver restart and SIMRST (0x246C) 12.56 ms (S75) and 12.68 ms (S68) after UARTON. One driver serves all three boards. | s75, s68 | **T-SIM-S75** / **T-SIM-S68**: as T-SIM-ON with `--device siemens-s75 --flash S75v40lg1.bin` / `--device siemens-s68 --flash S68v52.bin` (S75 1.8419–1.8550 s, S68 3.2694–3.2826 s) | verified (emulated) |
| 14 | **The stock's supply table names the bits.** `PASIC_SetVoltage` (A04FB3E4) switches SUPPLY_ENABLE_1 (shadow A8D9E72E) per supply number: 0 bit 0 (VREG1, level in 0x09 bit 0: code 7 or 10), 2 bit 1, 7 bit 2 with SUPPLY_MODE (shadow A8D9E732) bit 0 (codes 4, 6), 8 bit 3, **9 bit 4 with SUPPLY_MODE bit 1 (codes 4, 10)**, 10 bit 5 with SUPPLY_MODE bit 2 (codes 4, 10), 5 bit 6, 6 bit 7. Only supplies 9 and 10 check the caller against a registered owner (A8D9E78C), the SIM driver (fact 1). So bit 4 is the card's regulator (the schematic's VSIMREGA → VDD_SIM, fact 18) and bit 5 the second SIM regulator, with their voltage bits 1 and 2 in SUPPLY_MODE (0x0A, the bsp's `SUPPLY_VOLTAGE_2`). The bsp's names agree since its dcbb44a; before that they were shifted by two. | el71 | Ghidra A04FB3E4 cases 0–10 | from stock code |
| 15 | **The card gets 2.9 V.** Supply 0 (VREG1, which the theory-of-operation lists as 2.9 V or 2.65 V) takes codes 10 and 7, so code 10 is 2.9 V; the SIM driver asks for code 10 (fact 1), the other choice being code 4 (1.8 V by the same list: "SIM REGa 2.9 V / 1.8 V, start-up default **off**, VDD_SIM"; "SIM REGb … on, not used"). FW89 writes the same values (SUPPLY_MODE 0x06 = bit 1 set, SUPPLY_ENABLE_1 0x1D = bit 4 set), so FW89 asks for 2.9 V as the stock does; the S68's I/O pads (VDDP_SIM) are on 2.9 V too ([board-s68.md](board-s68.md) fact 84). The stock never asks for 1.8 V (fact 4). | el71, s68 | fact 14; S68 theory of operation §10.1.1 (regulator table) and §7.5 ("SIM cards with supply voltages of 1.8V and 3V are supported") | from stock code; voltage by inference from the table |
| 16 | **No ATR on hardware, on two phones.** From a RAM boot, an S68 (Dialog PMIC 0x85, a card inserted) and an S75 (ST PMIC 0x25; whether a card was in is not recorded) both printed `sim: no ATR (-110) after 3 attempts, STAT 0x0 RIS 0x0, parity 0`: the PMIC accepted both supply writes, and in three attempts nothing reached the receiver after the reset, not a byte, a parity error or an overrun. Later images, on both phones, add `in reset 0 bytes 0 errors, events 0, CON 0x246c, PMIC 06=1d 0a=06`: the line idled high in reset (Diagnostics below). The S75's later logs are from a phone without a card, and whether the S68 had one in that later run is not recorded. An **EL71 reads its card** with the same code (`sim: up, ATR 3b 16 18 72 04 01 01 01 00, first byte 3227 us, direct, … no class indicator, STAT 0x1 RIS 0x0, parity 0`, PMIC `id 0x85` as the S68's; fact 20). | s68, s75, el71 | phone logs | verified (hardware) |
| 17 | **The stock S68's whole start, power-on to the ATR, writes nothing for the card that FW89 lacks.** SIM: CLC 0x403, 0x402, ICR OK, IRQEN 0x06, IMSC 0x05 at 1.0963 s (PC A0296788–A02967AC), then fact 13's activation from 3.2694 s (CLC 0x400 PC A03B708C, CON SIMEN A02283F8, BRF 0x5D A0296800, SIMIOL A0228A0C, ERROFF A0296058, SIMON A0228A30, UARTON A0228A44, the receiver restart and SIMRST A0229790 at 3.282624 s), the ATR from 3.2877 s. SCU: only the watchdog, interrupt routing, EBU clock, RTC interface and two reset pulses, DMA1 at 0.1347 s (A018C758) and I2C at 0.2659 s (A01B3AC8), each from and back to SCU_RST_REQ = 0; no SIM reset, no pad set-up. PMIC: the boot image at 0.2667 s (03, 04, 09 = FF, 0B, 06 = 0D, 07 = 09, 08, 0C, 0D = 00, 0E = 10, 12–14, 40–5C), the radio's rails at 1.106 s, the backlight, then 0x0A read 06 / written 06 and 0x06 = 0x1D at 3.2695 s. The registers of that boot image FW89's RAM boot never writes (0x07, 0x0D, 0x0E and the rest at their power-on values) are the only PMIC state in which FW89 differs from the stock before the activation; the EL71's stock never writes 0x0D or 0x09 at all ([pmic-stock-writes.md](pmic-stock-writes.md)). | s68 | **T-SIM-S68-BOOT**: `emu.py start --device siemens-s68 --flash S68v52.bin --accessory data-cable --trace-io SIM,SCU,PMIC,GPIO,CGU --trace-time --gsm off`, 4.6 s | verified (emulated) |
| 18 | **S68 wiring:** the card's VDD contact (X1605) and the I/O line's pull-up R1614 6K8 are both on VDD_SIM, with C1605 220N; CLK, RST and I/O go from the SGOLD2's pads through the IP4044 filter Z1601, whose clamp diodes also return to VDD_SIM (Z1601 C2). VDD_SIM is the PMIC's VSIMREGA (H1) through debug jumper XG1305, with C1332-1 2U2; VSIMREGB (G2) has only C1327 1U0 and feeds nothing. So with VDD_SIM off the card has no supply and the I/O line is pulled to 0 V. | s68 | schematic p12/sheet16, p9/sheet13 (rendered crops); ToO §13.4 ("VDD_SIM: switchable power supply for chipcard") | schematic |
| 19 | The emulator's card answers without its supply: FW89 with no PMIC write at all (SUPPLY_ENABLE_1 at the reset value 0x2F, bit 4 clear) still reads the ATR and runs T=0 ([../emu-gaps/2026-12-11-sim-card-ignores-vdd-sim.md](../emu-gaps/2026-12-11-sim-card-ignores-vdd-sim.md)). A missing supply shows only on hardware. | el71, s75, s68 | `haltest.py --board s68 --suite sim` with `supply()` returning 0 | verified (emulated) |
| 20 | **What the EL71 has that the S68 and S75 lack**, compared over every step between the PMIC and the card. *The same:* FW89's SIM code and timing (no board branch in hal/sim or platform/sim); its PMIC values for the card (0x0A = 06, 0x06 = 1D on all three); no pin set-up (CC_IO/CC_CLK/CC_RST are the SGOLD2's own pads on all three); the module clock (CLC RMC 4 from FPI1 = 52 MHz, 3.25 MHz card clock); the schematics' SIM path: VSIMREGA (H1) → VDD_SIM, VSIMREGB to a capacitor only, the card's VDD and its I/O pull-up on VDD_SIM, VDDP_SIM (L19) on 2.9V with C1134 (EL71 and S68 p7, S75 p9 drawn alike); the stock's activation (facts 5, 13). FW89's one board-gated PMIC write, SUPPLY_CONTROL_1 = 0xFF on the S68 and S75, read back 0xff before the write on both phones (no change). *Different:* (a) the PMIC part: the EL71's schematic has "MOZART" (D1300), the S68's the "Plus" D1094ED "MOZART+/TWIGO4+" (its theory of operation: chosen for the step-down at 1.5 V from start-up), and the bsp lists the ST 0x25 found on one S75 as D1094ED; the EL71 and S68 read the same id 0x85. (b) The stock's boot image before the activation (traces T-SIM-EL71/S75/S68-BOOT): all three write 03 0A, 04 40, 06 0D, 07 09, 0B 12/1A, 08, 0C, 14, the gains and 5A 03; **only the S75's and S68's also write 09 FF, 0D 00, 0E 10**, 12/13 00, 42/43, 46–4F, 52, 55–59, 5B, 5C (the S75 v47 at A025FB18 also sets its 0x0A shadow by PMIC type, [pmic.md](pmic.md) fact 17). The EL71's stock keeps 0x0D = 00 and 0x0E = 10 in its shadow (pasic_irq_init A04FA324–A04FA328, shadow 0x0D at A8D9E735) but never writes them. FW89's RAM boot writes none of 07, 0D, 0E (they keep their power-on values on every board) and leaves 46, 47, 58, 5C alone. (c) The S68's VDD_SIM passes debug jumper XG1305; the EL71's has none. (d) The cards are different cards. The emulator can't separate these: its PMIC resets to the stock values (07 09, 0D 00, 0E 10 read before `fw89 sim pmic-stock` writes them) and its card ignores the supply (fact 19). | el71, s75, s68 | **T-SIM-EL71-BOOT**, **T-SIM-S75-BOOT**: as T-SIM-S68-BOOT (fact 17) with EL71v45 and S75v40 (activation at 2.0651 s, 1.8419 s); FW89's `ramboot_test.py --board s68` PMIC trace; schematics EL71 p7/p9/p12, S68 p7/p9/p12, S75 p9/p11/p14; Ghidra A04FA29C | verified (emulated, schematic); cause open |
| 21 | **A sent byte and the card's answer raise the same OK.** In character mode the OK of the last byte before the card's turn and the OK of the card's first answer byte are one bit (RIS OK, STAT UARTOK; [gsm-l1-calibration.md](gsm-l1-calibration.md) fact 15). Nothing in STAT or RIS tells a received byte from a sent one. In the emulator at 32 clocks/ETU (9.8 µs) a sent byte's OK comes 119 µs (12 ETU, TXSPC 0; 14 ETU, 138 µs with the stock's TXSPC 2, fact 23) after the TXB write, and the card's answer byte 12 ETU after that (`hw/smartcard/iso7816.c`: 12 ETU per character; ISO 7816-3 7.2 allows 16 ETU between the start bits at the least). If the two events merge, a driver taking the OK as the send's completion leaves the answer unread in RXB. The card sends on, and another byte before RXB is read raises OVRRUN. The [current emulator models that overrun](../emu-gaps/2026-12-11-sim-card-waits-for-rxb.md). | el71, s68 (emulated); the module's design | `fw89 sim` failure lines ([Lost answer bytes](#lost-answer-bytes)); emulator source | verified (emulated) |
| 22 | **NOR buffer loads can delay SIM receive interrupts.** `/data` writes load the flash buffer with IRQ masked, aborting at checkpoints to service pending IRQs ([nor-flash.md](nor-flash.md) fact 39). On an EL71 with an MMC mounted, sends measured 312–375 µs from TXB write to IRQ service with `/data` writes in progress (119 µs at TXSPC 0 without the delay). In an S68 trace with the M58PR512LE capped at eight restarts, seven restart checkpoints found a pending SIM OK IRQ and one found a pending timer IRQ during a GET RESPONSE at 32 clocks/ETU. The SIM ERR IRQ came 497 µs after the last checkpoint, and STAT showed OVRRUN. At this rate the virtual card sends a character every 118 µs. FW89 reported one line overrun in the data-in phase and recovered at 372 clocks/ETU. The length of a buffer load on hardware is unmeasured. | el71, s68 | EL71 build with the interrupted PC captured in the IRQ trampoline; S68 installed boot with SIM and VIC traced, 10.01318–10.01449 s | verified (emulated) |
| 23 | **The spacing after the PPS, written once.** After the PPS echo's last byte (RXB 7A, ICR OK at 2.098689 s) the stock clears UARTON (CON 0x046C), clears IRQEN ENOKINT, masks OK (IMSC = ERR), then in one go: **BRF 0x5D → 0x08** (A0629938), **TXSPC 0x00 → 0x02** (A0629950), **RXSPC 0x28 → 0xFF** (A0629968), each a read-modify-write of the register's low field (BRF bits 0–6, TXSPC and RXSPC bits 0–7: read, `bic`, `orr`, write). 9.6 ms later it enters T=0 (CON 0x246E, ERROFF cleared). Neither TXSPC nor RXSPC is written again in the run (450 commands; only CHTIMER is written before each command). The three writes are the stock's rate routine FUN_a0578dcc(rate): rate 0 BRF 0x5D, TXSPC 3, RXSPC 0x28; rate 1 BRF 0x10, TXSPC 2, RXSPC 0xFF; rate 2 BRF 0x08, TXSPC 2, RXSPC 0xFF. Its callers: FUN_a057a370 checks a four-byte PPS echo (PCK) and maps PPS1 0x11 → 0, 0x94 → 1, 0x95 → 2 (any other PPS1 takes another path, A057A438); FUN_a057a2c4 (a three-byte PPS echo, no PPS1) and A0579258 use rate 0. Only rate 2 is traced: the emulator's card always has TA1 0x95 ([fixed upstream](../emu-gaps/README.md#fixed-upstream)). | el71 | **T-SIM-TXSPC**: `emu.py start --device siemens-el71 --flash EL71v45.bin --accessory data-cable --trace-io SIM --trace-time --gsm off`, 2.098689–2.108265 s; Ghidra A0578DCC–A0578E28, A0629928–A0629968, A057A2C4–A057A3DC, A0579254 | verified (emulated, rate 2); from stock code (rates 0, 1) |
| 24 | **The PPS for each TA1.** The ATR handler FUN_a05792d8 stores the interface bytes by group (base A8E35D31; TA1 value A8E35D33, presence A8E35D3F) and decides at LAB_a0579084 (A0579084–A0579260). Two counters belong to one start and are zeroed by the start request FUN_a057966c (A0579770–A0579774): the attempts A8E35D09 and the PPS counter A8E35D0A. After an accepted ATR: **no TA1, TA1 0x01 or 0x11:** no PPS, rate 0 at once (A0579128–A0579150, then A0579254: FUN_a0578dcc(0)). **TA1 0x94, 0x95, 0x96:** PPS1 = TA1, but 0x96 is asked as 0x95 (A0579158–A0579168); state 5; counter 0 or 1: PPS **FF 10 PPS1 PCK** (PCK = PPS1 ^ 0xEF), counter + 1 (A057916C–A057917C, A05791AC–A05791F8); counter 2: PPS **FF 00 FF** (FUN_a0579040(0)), counter + 1 and the attempt counter − 1, so this activation is not one of the three (A0579180–A0579184, A0579200–A0579228); counter 3: no PPS, rate 0 (A0579188–A057918C); above 3 the stock stops with a fatal error (A0579190), which the counter never reaches. **Any other TA1, 0x18 included:** state 4, PPS **FF 00 FF**, counter + 1, every activation (A0579230–A057924C): the card stays at the default rate; the stock never asks for its TA1. FUN_a0579040(x) sends FF, x, x ^ FF. **The echo** (FUN_a057a178 reads two bytes, FUN_a057a278): PPSS must be FF, else the activation fails; PPS0 bit 4 set: two more bytes, checked by FUN_a057a370; clear: one more, checked by FUN_a057a2c4. Three bytes: PCK = PPSS ^ PPS0 and T (PPS0 bits 0–3) 0 give rate 0. Four bytes: PCK = PPSS ^ PPS0 ^ PPS1, refused after a FF 00 FF (state 4), else the echoed PPS1 picks the rate: 0x11 rate 0, 0x94 rate 1, 0x95 rate 2, others refused. A refused or missing echo deactivates the card and the next activation follows the counter (FUN_a0578fb0(5): 92 ms, three attempts). So a card with TA1 0x95 that never echoes gets: PPS, PPS, FF 00 FF, then no PPS at the default rate, four activations in all. | el71 | Ghidra FUN_a05792d8 (LAB_a0579084, A0579084–A0579260), FUN_a057966c, FUN_a0579040, FUN_a057a178, FUN_a057a278, FUN_a057a2c4, FUN_a057a370; T-SIM-TXSPC for TA1 0x95 | from stock code; verified (emulated) for TA1 0x95 only |
| 25 | **ATRs the stock refuses** (FUN_a05792d8, before the TA1 rules; each a failed activation, fact 9): TD1 with T other than 0; TB1 with PI1 (bits 0–4) other than 0; TC1 other than 0 and 0xFF (extra guard time); TB2 present; TA2 present (specific mode). TC2 (the work waiting time WI) is kept, 10 without it (A05790FC–A0579118). FW89 doesn't check these (open question below). | el71 | Ghidra FUN_a05792d8 (A0579088–A05790F8 for TD1, TB1, TC1, TB2; A057911C–A0579124 for TA2; base A8E35D31: TDi +0xA+i, presence +0x16+i) | from stock code |
| 26 | **Only the IMSI is needed at start.** The reading steps go on after a file that cannot be read: 2FE2, 2F05 and 6F05 (`sim_run_pin_status_sequence` A0CEAE50), 6F7E, 6F20, 6F74, 6F78, 6F7B and 6FAD (`sim_proc_read_identity_files` A0CEBB3A), and 6F53, read only when its service is on (`sim_read_optional_files_step` A0CEB640). A failed 6F07 alone enters card state 14 (A0CEBB3A). File table A0FED2DC, 8 bytes an entry, the file ID first. | el71 | Ghidra, the addresses given | from stock code |

## Sequence (FW89, `hal/src/sim/sim.c`, SieGSM's `platform/sim/card.c`)

1. CLC RMC 4; CON = SIMEN; BRF 0x5D.
2. Supply on: 0x0A bit 1 (read-modify-write), 0x06 bit 4 (RAM boot: 0x06 = 0x1D, the stock's
   value).
3. 255 µs; CON + SIMIOL + ERROFF; events cleared; CON + SIMON; 100 µs; CON + UARTON.
4. 13.8 ms; UARTON off, events cleared, UARTON on; SIMRST high.
5. ATR (first byte within 30 ms, the others within 9600 ETU), the PPS; ERROFF cleared. Every
   byte raises the OK interrupt (IMSC = ERR | OK); its handler moves a received byte to a ring.
6. On failure fact 8's deactivation, with CLKHIGH cleared before clock and I/O are turned off
   (see SGOLD below), 92 ms, and again: three attempts. The PPS and the rate are the
   stock's for the ATR's TA1 (fact 24, SieGSM's `platform/sim/pps.c`), with its PPS counter over the
   start's activations and its extra activation; then `hal_sim_rate()` writes BRF, TXSPC and RXSPC
   (fact 23: rate 0 0x5D/3/0x28, rate 1 0x10/2/0xFF, rate 2 0x08/2/0xFF), on every activation,
   including the resets of step 8. FW89 gives both SIM interrupts priority 7, ahead of bulk
   transfers and below the TPU (8). If the receiver overruns at the negotiated rate, recovery
   goes straight to the default PPS (372 clocks per ETU). A timeout alone leaves the PPS
   sequence unchanged. A new card start gets the full sequence.
7. T=0 in software (`card.c`). The byte the card answers (the fifth header byte, the last
   data byte of a chunk, each byte after a ~INS procedure byte, the PPS's PCK) is sent with IRQ
   masked at fast rates (12 + TXSPC ETU, 138 µs at 32 clocks/ETU with TXSPC 2), and its OK is taken and cleared
   as soon as it comes (fact 21). The card's first byte then always has an OK of its own. If that
   OK is still seen 22 ETU or more after the write (only a stall longer than 12 ETU, an FIQ or
   an emulator host stall, can make it so), the send fails with -EIO instead of losing the answer.
8. An exchange that fails on the line (-ETIMEDOUT, -EIO) is retried, up to twice: the card is
   deactivated, activated again after 92 ms (ATR, PPS), CHV1 is verified again with the PIN that
   last passed, the DF path and EF of the last successful SELECTs are selected again (GSM 11.11
   6.2 file IDs: 3F MF, 7F DF, 5F DF below it, others EF), and for a GET RESPONSE the command
   before it is repeated. PIN commands and INCREASE are not repeated. A card started again after
   a stop gets its selection back the same way. Only then does layer23 see 6F 00, and
   services/telephony tries the card again 5 s later, then every 60 s. SieGSM's
   `mobile-plmn-sim-insert.patch` lets the phone register again after that (without it the PLMN
   selection stays in "A6 no SIM"). `fw89 sim lose N` makes the
   line lose the card's answer to the next N commands, to test this.
   The PIN goes to the card once per reset, only to the card that accepted it (the same EF-ICCID)
   and only with all three tries left (read from the MF). It is forgotten when no ATR comes, and at
   the first VERIFY, CHANGE, DISABLE, ENABLE or UNBLOCK of CHV1 that is refused or not answered, this
   one included. The phone then asks the user (`sim_take_pin_lost()`). A PUK is never sent again.

   This replay is FW89's own, as is the reset. The EL71v45 has neither. Its driver activates a card
   again only during the start (card states 3 to 5; A0578FB0, A0579408) and otherwise reports the
   error. After each start its card state 5 (A0CCA918) asks a hook for a stored PIN (A0CED9D4,
   A0D338C0, A0628474), which always answers that there is none, and the hooks that would keep or
   clear one (A0628488, A0628484) are empty; so state 8 (A0CCAA64) waits for the user. After every CHV
   command, also a failed one, it reads the tries with STATUS (A0CED78E), and with none left it waits
   for the PUK in state 9 (A0CCAC16).
9. A Toolkit command (TERMINAL PROFILE, FETCH, TERMINAL RESPONSE, ENVELOPE) comes from its own
   thread. While layer23 has yet to fetch a response (9F xx), which the card drops at any other
   command, it waits without the lock: 0.5 s at most after the 9F xx, and it gives up with -EBUSY
   after 2 s of such waits. layer23 never waits for the menu.

10. Half a second after the last command `sim_clock_poll()`, called by the telephony service, stops
    the card's clock and the module, if the card allows it: at the high level with bit 2 of the file
    characteristics, else at the low level with bit 0 or 3 ([stock](stock-sim.md#3-clock-stop)). They
    come from the last answer about a directory (STATUS, or SELECT with its GET RESPONSE) since the
    card's start. While the card waits for its PIN the clock runs on, as the stock's. The next command starts it and
    waits 255 µs before its first byte (at least 744 clocks, 229 µs). Unlike the stock, FW89 doesn't
    ask the card every 27 s whether it is still there.

## Lost answer bytes

If an interrupt-off section covers the moment between the last sent byte's OK and the card's first
answer byte, the two events merge and the answer is lost (fact 21); the exchange then fails at the
procedure byte, layer 23 reports "SIM reading failed" and the phone detaches. NOR writes on `/data`
at start, with a memory card mounted, are such a section (fact 22): the write-to-OK time grows from
119 µs to 312–375 µs. Steps 7 and 8 of the sequence prevent and repair this. In the emulator under
that load (EL71, 8 boots at once):

| Build | Result |
|---|---|
| without steps 7 and 8 | 8 of 8 SIM failures |
| step 8 only | 8 registered, each after two `sim: reset after -5` |
| both | 24 of 24 registered, no reset; the same on 4 S75 boots, and 4 S68 boots read their SIM |

A long IRQ mask can also overrun RXB during a burst whose send/receive turnaround succeeded.
The S68 boot trace in fact 22 shows this with a GET RESPONSE for 23 data bytes during the LOCI
update. After the eighth restart, 15 data bytes and two status bytes were still due, about 2 ms
at the measured rate. The M18 load can extend its restarts for low-latency IRQs to cover that
burst ([nor-flash.md](nor-flash.md) fact 39). The ring can buffer bytes after IRQ service moves
them out of RXB. Step 8 recovers a failed exchange at the default rate, which increases the
interval between received bytes to about 1.37 ms in the emulator.

## Diagnostics

Developer → SIM card shows the last start, the counters and the last failures in words
([../gsm.md](../gsm.md#sim-information)).

Every SIM register and PMIC value FW89 writes for the card is the stock's (facts 13, 17), and
the stock's other start-up writes hold nothing for the card, yet an S68 and an S75 gave no ATR on
hardware (fact 16). The emulator can't show why (fact 19). A failed start's `sim:` line
therefore ends with what the last attempt saw on the line:

```
sim: no ATR (-110) after 3 attempts, STAT 0x0 RIS 0x0, parity 0, in reset B bytes E errors, events N, CON 0x246c, PMIC 06=1d 0a=06
```

- **`in reset B bytes E errors`:** what the receiver took in during the 13.8 ms with UARTON on and
  reset low (`hal/src/sim/sim.c`). The card is silent in reset and
  the I/O line idles high on R1614 to VDD_SIM (fact 18), so B or E above 0 means the line was
  low: **VDD_SIM off** (or the I/O line shorted). 0 and 0 with no ATR means the line idled high,
  so VDD_SIM was there and the card did not answer.
- **`events N`:** the module's OK and ERR events in the attempt, including those of the reset
  window: 0 means nothing at all happened on the line.
- **`CON`:** SIM_CON with reset high; the stock's is 0x246C.
- **`PMIC 06=.. 0a=..`:** SUPPLY_ENABLE_1 and SUPPLY_MODE read back after the supply write (RAM
  boot: 1d and 06 expected; a negative number is a failed read). Bit 4 of 06 is the card's
  supply (fact 14).

Only the failure line carries them, once per changed result; `fw89 sim
status` prints the same. In the emulator (`haltest.py --suite sim`): `in reset 0 bytes 0 errors,
events 11, CON 0x246c`.

**`fw89 sim pmic-stock`** (S68, S75; debug console only) writes the rest of their stock boot
image near the supplies, 0x07 = 09, 0x0D = 00, 0x0E = 10 (fact 20 (b); allow-listed for those two
boards), and prints the values it read first: `sim: pmic-stock 0: 07 0x.. 0d 0x.. 0e 0x.. before,
now 09 00 10`. A `fw89 sim atr` right after tells whether those registers gate the card. 0x0E
= 0x10 keeps the watchdog's 3 s time ([watchdog.md](watchdog.md) fact 11; FW89 serves it every
1 s).

## SIM state at restart

If FW89 restarts into the stock with the card still powered, the stock can stop: an EL71 v45 with a
SIM reported an exit naming `sim_hw` (Exit 0001, CepId FFFF) after a restart from the UI. The report
has no call site, so the exact check is unknown. The emulator can't reproduce it: it resets the PMIC's
registers with the SCU (`d1094xx_reset`), and a real rail stays up.

So a restart closes the SIM interface to new transactions, gives one in flight up to 2 s to release
the card lock, inhibits later supply enables (an audio start's included) under the PMIC lock and
deactivates the card if needed. It always checks bit 4 clear in register 06 on SGOLD2, including if
recovery already switched the card off. A timeout or failed shutdown switches the phone off instead.
Power-off doesn't wait for this. In the emulator with the card clock running: SIM_CON 242C → 042C →
040C → 040C (CLKHIGH clear) → 000C → 0008, PMIC 06 = 0D, SIM_CON = 0, SIM_CLC = 0401. A restart with
a SIM on a phone is unverified.

## Preferred and forbidden networks

EL71 v45 in Ghidra. A0CEA7B8 looks up the two file
identifier bytes in the eight-byte table at A0FED2DC. Entry 6 at
A0FED30C describes EF-PLMNsel (6F30), up to 255 bytes at A8EA40F5.
Entry 20 at A0FED37C describes EF-FPLMN (6F7B), 12 bytes at A8EA40D2.
A0CE9C58 fills both buffers with FF before reading the card.

* A0CE8856 `plmn_build_candidates` checks the SIM accessors at
  A0CE943C and A0CE945C for five-byte access-technology records.
  A0FED3EC and A0FED3F4 identify the user and operator lists as
  6F60 and 6F61. A0CE8526 accepts the GSM bit (bit 7 of byte 4) or two zero
  technology bytes. If neither list is present, A0CE9480 can supply
  EF-PLMNsel. The loop scans up to 85 three-byte records, skips
  entries starting in FF and continues after empty slots.
* A0CE9274 passes SIM cache offset 46 hex to A0CE82AA
  `plmn_load_forbidden_from_sim`. It fills 36 bytes at A8EA3CB4
  with FF and copies the twelve card bytes to A8EA3CCC. A0CE82E2
  `plmn_is_forbidden` tests all twelve three-byte slots with
  `PLMN_Compare`. A0CE9286 also removes the home PLMN on load.
* A0DA7356 routes reject cause 11 to A0CE830E `plmn_forbid`.
  A0CE93E4 `plmn_is_home` excludes the home network. Adding a
  network removes its previous slot or discards the oldest slot and
  appends at A8EA3CD5. A0CE8360 `plmn_remove_forbidden` shifts
  earlier records towards the tail and clears the first slot to FF.
* Both changes call A0CE83C2 with all 36 bytes and A0CE83B6
  `plmn_save_forbidden_tail` with the last four records. A0CE960E
  `sim_cache_write_fplmn` copies these twelve bytes to the SIM cache
  and calls A0CECAFA for file index 20. The trace establishes the
  requested update, without measuring a physical SIM write.

`PLMN_Compare` at A0CE4F38 checks MCC and the first two MNC digits.
A missing third MNC digit matches any digit except for MCC 310–316,
where stock substitutes zero for the missing digit. A0CE9238 prefers
a provisioned home PLMN at SIM cache offset 28A hex, falling back to
A8EA3FDD, which A0CE9266 fills from the IMSI via A0CE4FDA.

On this EL71 v45 image the override stays disabled. Table entry 65 at
A0FED4E4 maps 4F34 to A8EA4316. A0CE9C58 initializes all three bytes
to FF. State 0x26 in A0CEB640 would read this entry only with bit 0
set in A8EA499C. A0CEC0A8 calls A0CEDBE2 at A0CEC0F2. Its complete
body returns zero, so the state machine clears the flags at A0CEC10A.
The SIM accessor therefore uses the IMSI-derived home PLMN.

### Rejecting registration on the home PLMN

In EL71 v45 the table entries at A100160C and A1001614 dispatch
events 0x0C and 0x05 to A0DA73A6 `mm_handle_registration_reject`.
For the encoded cause 0x40B (PLMN not allowed) this handler calls
A0CE94F4 with status 3 and the location at A8EFA7E4, calls A0CE8E84,
clears A8F37928 and calls `UpdateNetworkState` with state 3. It then
calls A0E38344, which calls `SetRealNetworkState` with 7. All these
steps precede applying the reject to the network lists.

A0DA7356 `mm_apply_rejected_network` receives the low byte of the
cause. For cause 11 it calls A0CE830E `plmn_forbid`, then A0CE8A10
`plmn_set_candidate_forbidden` with flag 1. The former returns without
changing the forbidden list or writing the SIM when A0CE93E4 identifies
the home network. The latter independently searches A8EA3DDC entries
of 16 bytes at A8EA3DE0 and sets byte 6 on a PLMN match. The handler
returns without restarting location updating. Reject handling therefore
does not depend on inserting the network in EF-FPLMN.

Osmocom's local `no_lupd` configuration has no identified equivalent in
this stock path. Keeping the phone in limited service when local policy
prevents an update is a SieGSM decision. The stock evidence supports
retaining the home-network exclusion and ending the failed attempt
independently of any SIM write.

## SGOLD

The PMB8875's SIM module has the PMB8876's registers and interrupts 22 and 24, and all SGOLD stocks
start the card as the EL71's does (emulator traces of `SIM` and `PMIC`, virtual SIM; the M65v58 and
M75v25 don't start in the emulator, their code has been read). SIM_CON, SIM_CLC and SIM_BRF get the
same values in the same order on the twelve that ran. The supply:

| Phones (stock read) | SUPPLY_ENABLE_1 (06) at the start and without the card | with the card |
|---|---|---|
| CX65v50, CX70v56, C65v56, C72v22, SL65v53, C75v24, ME75v22, CF75v23 (traces), M65v58 (constant at A1235844) | 0F | 1F |
| S65v58, S66v34, SK65v50, CX75v25 (traces), M75v25 (constant at A0A8D1B8) | 2F | 3F |

SUPPLY_VOLTAGE_2 (0A) = 0E goes out before every switching on, whatever the register held. Bit 5 is the
second SIM regulator, on after the PMIC's reset: the phones of the second row leave it on. It is the only
difference between the phones. The start value is a constant in the stock's PMIC start (`pasic_irq_init`,
S65v58 A1257CC8). S66v34 seeds the shadows for 06 and 0A with 2F and 0E at
A10068DC–A10068E0 and A10068F8–A10068FC. On S65v58 the card's supply comes from `SIM_Init`
through `PASIC_ControlSimResource` (A125A3F0).

FW89 builds `hal/src/sim/sim.c` for SGOLD with `SIM_SGOLD`: the supply goes through
`hal_sgold_pmic_sim()`, which writes these whole values; bit 5 is the board's `pmic_simb_on`
(`tools/boardgen/r65_stock.py`). Everything above the driver is SGOLD2's. The SP65 takes the S65's value
and the C6V the C65's: their stocks haven't been read for it.

On S66v34, both the guard-timer shutdown (`SIMDD_StartGuardTimer`, A12E700C) and
`SIMDD_DeactivateCard` (A12E75DC) clear CLC DISR before accessing SIM_CON. After lowering
SIMRST, both call A1478C30 to clear CLKHIGH before clearing SIMON and SIMIOL
(A12E7010–A12E704C, A12E75F0–A12E7628). This brings a clock stopped at the high level low
before the card's I/O and supply go off. The guard-timer path waits 10 STM ticks after lowering
SIMRST and another 10 after clearing SIMON, requests supply-off at A12E705C, then clears SIMEN
and sets CLC DISR at A12E7068–A12E7074.

S66v34 starts the retry counter at zero in `SIMDD_PowerOnCard` (A12E7794).
`SIMDD_HandleTimeout` (A12E74E8) requests that shutdown, increments the counter, and schedules
another activation after 20 OS ticks (about 92 ms) until the third attempt fails.
For an idle clock stop `SIMDD_StopClock` sets the requested CLKHIGH level, waits 255 + 255 + 100
STM ticks, then clears SIMON and sets CLC DISR (A12E7C50–A12E7C98). The clock starts again by
clearing DISR and setting SIMON (`SIMDD_ClockStart`, A12E7AC8, with A1478C48).

On the owner's CX70 a real card read well at the default rate, 372. The card's faster one lost received
bytes, so `sgold_pps.c` never asks for it.

## Open questions

- Why the S68 gave no ATR with a card in, when the EL71 does (facts 16, 20). On the S75 no run with
  a card in is recorded, so it may have no fault at all. What would separate the suspects: the card
  (swap cards between the EL71 and the S68; does the stock S68 read the S68's card?), VDD_SIM (the
  diagnostics' `in reset` count), and the "Plus" PMIC's power-on state in 0x07/0x0D/0x0E
  (`fw89 power audit`'s read and `fw89 sim pmic-stock`, then `fw89 sim atr`).
- Whether the stock sets INCON for an inverse-convention card (FW89 sets it on TS 0x03; untested).
- STAT SIMDET's meaning on hardware ([gsm-l1-calibration.md](gsm-l1-calibration.md) fact 17).
- How long a NOR buffer load holds IRQ off on hardware (fact 22). `fw89 sim status` after a boot
  with `/data` writes shows the `recoveries` count, and the APDU failure log distinguishes receiver
  overruns from timeouts and software ring overruns.
- The stock's pause between the PPS and T=0 (UARTON off, OK masked; fact 23), which FW89 doesn't
  make.
- The ATRs the stock refuses (fact 25): FW89 takes them. Whether to refuse them as the stock does.
- Rates 0 and 1 and the PPS FF 00 FF and FF 10 94 7B are the stock's code (facts 23, 24), not
  traced: the emulator's card always sends TA1 0x95
  ([fixed upstream](../emu-gaps/README.md#fixed-upstream)). FF 00 FF works on a real card: the EL71's
  card with TA1 0x18 (fact 16) answers it and runs at `372 clocks/ETU (PPS)`.
