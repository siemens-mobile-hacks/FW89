# A self-started ADC conversion never completes

- Phone(s): el71
- Emulator: /workspace/pmb887x-emu-bt, commit b843c39334 (qemu 650b85d36e, bsp 7a6bccb), the
  binary `tools/emu/emu.py` starts
- Found by: the charging investigation of 2026-12-17 ([../hw/charging.md](../hw/charging.md) facts 72, 74)
- Status: fixed in pmb887x-emu f9718681db (qemu df8146fe8b, "adc: model conversion time"): the
  conversions complete every 5.188 ms ([../hw/charging.md](../hw/charging.md) fact 74)

## What happens

In charge-only mode the stock puts its ADC driver in mode 2: the ADC starts conversions itself
instead of on TPU triggers. At 2.028 s the stock writes ADC_CTRL = 0xA0114018 (MX 0x18, TC 120 µA,
FREQ DIV_640, BUFSIZE 3, ADCON, START, PC A01B2FAC), clears and enables ADC_SRC0 (0x3000 → 0x7000
→ 0x1000, PC A05486E8–A05486F4) and waits for the end-of-conversion interrupt. The emulator never
raises it: the trace has no ADC access after 2.028 s, and the stock's AMC takes no further sample.

## What should happen

The ADC converts BUFSIZE's 8 results at the FREQ rate, sets READY and requests ADC_SRC0; the
stock's handler (`amc_adc_isr` A01B02C4) reads them and starts the next channel of its schedule.

## Minimal reproducer

The emulator's PMIC has no charger, so the stock is made to see external power only on a scratch
copy of the fullflash (never the original): FUN_a0548a44, the start-source check, at file offset
0x548A44 becomes `cmp r0,#2; moveq r0,#1; movne r0,#0; bx lr` (E3500002 03A00001 13A00000
E12FFF1E).

```sh
E="python3 tools/emu/emu.py"
cp "$FW89_FULLFLASH_EL71" tmp/el71-chargeonly.bin
python3 -c "import struct,sys;f=open(sys.argv[1],'r+b');f.seek(0x548a44);f.write(struct.pack('<4I',0xE3500002,0x03A00001,0x13A00000,0xE12FFF1E))" tmp/el71-chargeonly.bin
$E start emu-adc2 --device siemens-el71 --flash tmp/el71-chargeonly.bin --trace-io ADC --trace-time
$E wait emu-adc2 --seconds 60
$E mon emu-adc2 "xp /4bx 0xA8EA6498"     # A8EA649B = 0x02: mode 2
grep '\[ADC\]' build/run/emu-adc2/trace.log | tail -3   # last access at about 2.03 s
$E stop emu-adc2
```

## Effect on FW89

The stock's sampling rate in charge-only mode can't be measured, so FW89's charge-only L can only
follow the stock's code there, not a trace.
