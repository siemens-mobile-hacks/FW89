# PMB8875: KP_IN6 has no CAPCOM1 CC4 input

**Missing:** GPIO 6 (KP_IN6) in input function ALT2 is CAPCOM1 CC4. `pmb8875.cfg` and the emulator's
`pmb8875_capcom1_gpios` give KP_IN5 its CC0 and leave KP_IN6 out, so an edge on the pin raises nothing.

**Evidence:** the six stocks with a BlueMoon set pin 6 to `0003` (ALT2 input) and wait for its rising edge
with CAPCOM1 CCM1 MOD4 = 1, CC4_SRC and VIC line 88
([bluetooth-stock.md](../hw/bluetooth-stock.md#bluemoon-sleep)). KP_IN5 in the same function is CC0.

**Reproducer:** `emu.py start NAME --device siemens-s66 --bt-serial SOCKET …` with a board file whose part
BT_WAKE is on KP_IN6 alone; switch Bluetooth on; `qom-set /machine/peripheral/BT_WAKE open false`: F41000E4
gets no request.

**What the tests do instead:** `emu.py` connects BT_WAKE to the pin and to CAPCOM1's CC4 input. So the tests
don't show that the pin's function is right; the stocks' writes do.
