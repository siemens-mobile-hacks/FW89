# Writing a DIF register before CLC enables the module aborts on hardware, not in the emulator

- Phone(s): el71 (seen on hardware). Other modules and phones: probably the same, not checked.
- Emulator: /workspace/pmb887x-emu-bt, commit b843c39334, binary
  /workspace/pmb887x-emu-bt/build/pmb887x-emu
- Found by: the owner's RAM boot of FW89 on the EL71, 2026-12-14 (display work, research review
  items 6, 8 and 25)
- Status: open

## What happens

An uncommitted FW89 change made `controller_setup()` in `hal/src/dif/dif.c` write
`DIF_RUNCTRL = 0` (DIF base 0xF7100000, offset 0x10) before `DIF_CLC`.

- **On the owner's EL71** (RAM boot, 208 MHz) this is a data abort:
  - `arm_dataabort: Data abort. PC: a8237368 FAR: f7100010 FSR: 00000008`, in `controller_setup`
    (dif.c, the RUNCTRL write), called from `hal_dif_init` and then `display_init`.
  - FSR 0x08 is a precise external abort: the bus refuses the access.
- **In the emulator** the same image passed `display_test.py`, `power_test.py` and the HAL `dif`
  suite on the EL71. The register access is accepted silently.

## What should happen

While a module's CLC has the module disabled (the reset state), an access to its other
registers should end in an external abort, as on the real EL71.

- **Evidence:** the hardware log above. The only change between a working and a crashing image
  was this one write before CLC. The image with the write after CLC boots past `display_init` on
  the same phone. Confirmed by the owner's run of build sha256 7e215b55… on 2026-12-14.
- **Not checked:**
  - Whether reads abort too.
  - Whether other CLC modules behave the same: USIF, MMCI, GPTU, I2C and others.
  - Whether a CLC with only DISR clear, or with RMC = 0, still aborts.

  Check against the stock firmware's order, or with a bsp test on hardware.

## Minimal reproducer

Bare code, EL71 board, emulator vs hardware, with DIF_CLC in its reset state:

```c
*(volatile uint32_t *)0xF7100010 = 0;   /* DIF_RUNCTRL before DIF_CLC */
/* hardware: data abort, FAR f7100010, FSR 08; emulator: no fault */
```

In FW89: in `hal/src/dif/dif.c` `controller_setup()`, put `DIF_RUNCTRL = 0;` before
`DIF_CLC = …`, build `python3 tools/fw89.py build --board el71 --ram --debug`, and run
`test/emu/display_test.py --board el71`. The test passes. On hardware the boot stops at
`display_init`.

## Effect on FW89

- The emulator can't catch a register access made before CLC enables its module, so such bugs
  reach hardware. The rule is now a comment in `controller_setup()`.
- With the model, every emulator test would cover it. Until then, review CLC order by hand in
  any new hal/ init or recovery path.
