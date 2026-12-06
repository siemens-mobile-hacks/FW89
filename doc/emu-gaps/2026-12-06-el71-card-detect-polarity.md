# The EL71's card detect has the wrong polarity and ignores card power

- Phone(s): el71 (the S75 is modelled correctly)
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bsp e0a5937), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: schematics research ([../hw/board-el71.md](../hw/board-el71.md) facts 15–22)
- Status: open

## What happens

`siemens-sg2-elka.toml` (included by `siemens-el71.toml`) connects an `sd-slot` whose `cd` output
drives `MMC_CD` (FCDP_RB, GPIO 77). The slot drives it **low with a card and high without**
(`qemu/hw/sd/sd-slot.c:64`, `qemu_set_irq(s->cd, !is_card_present)`), whatever the card's power
(`MMC_VCC_EN`, GPIO 58). The emulator audit confirms the levels
([../research/emulator-audit.md](../research/emulator-audit.md), "Card detect"). The S75 board
uses the same slot.

## What should happen

The EL71 service schematic (`/workspace/reference/schematic/EL71_schem/TD_Repair_EL71 Diagram
Set_R1.0.pdf`, PDF page 21, sheet48 "MMC reader") detects the card through its CD/DAT3 contact:
socket X4899 pin 2 → filter Z4801 → R4807 360K → `MMCI_CD`, with R4806 470K to GND. The card's own
DAT3 pull-up (required by the SD spec) lifts the line, and only while the card is powered by the
LP3985 regulator N4800, whose enable is `MMC_VCC_EN`. So on the EL71:

| Card | MMC_VCC_EN | MMC_CD |
|---|---|---|
| none | any | low |
| inserted | off | low |
| inserted | on | high |

On the S75 (`S75_schematic.PDF`, page 25, sheet48) the detect contact is pulled up to 1.8V_MEM1
(R4806 220K) and grounded by the card: low with a card, high without, independent of power. That
is what the emulator does, so the fix is board-specific: an EL71 slot option for an active-high
detect that follows `MMC_VCC_EN`.

Evidence is the schematic only; the stock firmware never reads pin 77 in the audit's runs, so no
stock behaviour confirms either polarity.

## Minimal reproducer

Not run (found in a document task). The audit's commands show the levels:

```sh
E=tools/emu/emu.py
$E start emu-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71"
$E mon emu-el71 xp /1wx 0xF4300154     # 0x00008100: DATA low with a card, card power off
```

On real hardware the same read with `MMC_VCC_EN` low would show DATA low with or without a card.

## Effect on FW89

T3.4's card-detect code must be written to the board: on the EL71, power the card (MMC_VCC_EN),
wait for the supply to settle, then read MMC_CD with "high = card"; on the S75, "low = card".
Code that is right for the EL71 hardware reads "no card" in the emulator, and the emulator's level
would mislead a driver tested only there. Until the slot is fixed, T3.4 can keep the polarity in
the board data (`boards/*.toml` or boardgen) and test only the S75 polarity in the emulator, or
probe the card with CMD0/ACMD41 instead of trusting the detect pin.
