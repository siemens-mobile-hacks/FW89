# The emulator aborts on a branch near the end of a page it runs as MMIO

Emulator f98915fef6, EL71, 2026-12-25. Found by `logs_test.py --board el71`.

**What happens:** `translator.c:641: record_save: Assertion 'offset <= db->record_start + db->record_len' failed`,
and the emulator is gone. The start after a crash does it nearly every time with the FW89 debug image of
that day.

**Why, as far as seen:**

1. FW89's crash log writer asks every partition of the flash for its status and puts it back to read
   array (`wait_idle()` in `hal/src/cfi/cfi_crash.c`), from SRAM with interrupts masked. That is allowed.
2. The partition then stays unmapped (`cfi_flash_romd_unmap()`) until `romd_threshold` array reads. The
   code in it runs as MMIO, one instruction in a block.
3. The Thumb instruction at 0xA00E73FA is `b.n 0xA00E73FE`. The debugger shows a block with
   `pc_first` = 0xA00E73FA and `pc_next` = 0xA00E73FE, which is less than 4 bytes from the end of a 1 KiB
   page.
4. `insn_crosses_page()` then reads the halfword at `pc_next`. It is at offset 4, and the block has
   recorded only the 2 bytes of the branch: the halfword the branch skips was never read.

It needs a taken branch over one or more instructions that lands in the last bytes of a page, in code that is
first translated while its partition is unmapped. So it comes and goes with where the linker puts code.

**Not checked:** a fix. `record_save()` could take a gap, or `insn_crosses_page()` could be left out when the
first page is MMIO, since the block ends there anyway.

**On FW89's side** nothing is wrong, and nothing works around it. Until it is fixed the EL71's `logs` test can
fail with "Connection refused".
