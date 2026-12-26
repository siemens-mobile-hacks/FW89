# S75 W2182 camera registers

Read with the [stock camera notes](camera-stock.md), S75 v47. Checked the labeled
functions in S75v47 and the GPU write trace from booting a copy of v47 with
`tools/emu/emu.py start NAME --device siemens-s75 --flash "$FW89_FULLFLASH_S75" --trace-io GPU`,
then Enter, Left, Enter, Enter (open Camera, take a picture). The trace is from the emulator,
including its particular PLL trim result. It is not a measurement of an individual phone.

- v40 has the same tables with descriptors at A13ADADC (OV9650) and A13ADBC4 (AU70), so
  `tools/re/stock_camera.py` finds them by their lengths and checks their hash.
- A02ADD6C selects the list at A13AA3C8 and A13AA3D4. A0317918 starts OV9650 with
  descriptors 0 and 14 at A13B0F20. Tables 12, 1 and 9 give 50 Hz, normal brightness
  and auto white balance, 17 and 19 select VGA and full size. A0318674 starts AU70
  with 0, 1, 17 at A13B1008, then flicker, brightness, white balance and 16.
  Trace matches 13, 2, 10 for these defaults, 20 for preview and 23 for the still
  sequencer (page 2, D2, CC, CB). Table order in the generated file groups the two
  mode changes last. Descriptors and delay markers use the EL71 layout.
- A02AC750, A03AB554 and A03ACC50. After the 32 kHz multiplier (B4 = 5100016D,
  B8 = 408C), the PLL divider at 84 is 09101F01, 88 settles at 2B005100 and 8C
  at 08040841. VCLK C0 uses 7D for detect and 4D for AU70 operation. Camera
  control 83C goes to 1A310 then A310. A0354DF4/A0354F84 set F08 prescale 0808,
  start and stop, F0C base 10000000, one address byte.
- A03CE698 to A03E3E64 and A03E2CB4. SDRAM window 190 = 9FFF8000 covers
  800000..9FFFFF. 19C = 7DDD7333, 18C = 00600011, pulse bit 31 of 198
  over 01700031 then 194 = 2C002A4A. VIP 810 = 4080, 814 = 810, 81C = 5,
  824 = 18. 808 has inclusive end line above start and 80C byte width above offset.
  1308 = 22 selects three planar buffers, each 16 lines of 4:2:2 in SRAM
  (100000..11FFFF), Y/U/V addresses at 130C + 12*i, mirrored at 13A4 + 12*i.
  133C/1340/1344/1348 are pitch, (lines-1,width-1), block size and watermark.
- A0399150/A0399014, A03D238C. 13A0 = 86020 follows VIP in FIFO mode.
  13D4..13E0 describe the input and block geometry. 0C1C = width above height,
  0C10 = 886254 for 4:2:2 to 4:2:0 quarter-size preview (bits 9:8 select
  power-of-two reduction). Stock uses unity zoom 110 at C28 with route 56 at 13EC.
  1354 = 60061 for two planar output banks, low two bits count minus one.
  Pointers from 1358 and pitch/size/block/watermark from 1388. 139C bit 1
  denotes completed bank 0. Stop VIP at 820 before reading. A03F0814 uses
  memory offsets and bursts via index 6. FW89 uses one bank and its own encoders.

### Clock calibration

A03AC20C programs the divider. A03ABEE0 switches SCLK off the PLL during tuning.
A03ABBF8 (AhiClk_CalibratePll) uses DAC code D in 88 bits 23:20 and walks the
offset (15:14) then gain (13:11) to bracket the desired frequency. For 192 MHz
the trace stops at 161, the target is 160 (ten reference periods). With a 12 MHz
reference and lock setting 9, counts at or below 1 are unusable. The lower
measurement tries 7, 6, B, A, E, 9 and the first working choice indexes the final
DAC code through 3, 3, 4, 4, 5, 5 (A0445954 and A044595A). A03ABB38 selects PLL2
(source 1) in 94, pulses bit 9, starts bit 8 and waits 20 us. A0 bit 2 is overflow,
otherwise count is 94 bits 23:16. A03ABEE0 temporarily sets 84's high byte to 45,
clears 88 bit 6 and DAC bits, delays 400 us and restores the lock setting.
The driver rejects a chip outside the measured range instead of forcing the
trace's gain and offset.

OV9650 operating modes at A03174EC use pointers A0317180 (modes 1/2),
A0317184 (3/4), A0317188 and A031718C (5, selected by a sensor flag).
These resolve to descriptors 17, 18, 19 and 20. FW89 uses the normal 17 and 19.
A031704C, A03171B4 and A03172D0 handle flicker, white balance and brightness.
The trace after a Micron still restarts at the reset writes of table 0.
