# No BlueMoon Bluetooth controller

**Missing:** the PMB8761 BlueMoon of the S66, S65, SP65, CX75, M75 and SK65. On these boards USART1 has
nothing behind it, and the emulator's `--serial USART1=` takes no socket; QEMU's own
`-serial none -serial unix:PATH` reaches it.

**What a model needs** (facts in [bluetooth-stock.md](../hw/bluetooth-stock.md#bluemoon-start)): reset by
the PMIC's register 58 (bit 2 high runs it), the greeting `04 FF 02 05 00` about 25 ms after the release,
the vendor commands FC11, FC8D, FC1E, FC1F, FC89, FC26 with their events, the change to 460800 after
FC1E's Command Status, and standard HCI after FC11 00 01.

**What FW89 does instead:** `tools/emu/bluemoon_peer.py` plays the chip on that socket, follows register
58 in the trace and passes standard HCI to btvirt. The stocks take it for theirs up to the first HCI
Reset. All of them close the line about 5.3 s after its answer; why isn't known. So a stock's work with
the chip after its start can't be watched.
