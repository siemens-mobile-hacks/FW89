# Flash programs cost far more host time than phone time

- Phones: el71, s75, s68, s66 (every run that writes a lot of flash)
- Status: open, cause not established; not rerun on 631b8405c5

## What happens

An idle EL71 runs at 1.00 times host time. During `fw89 fs write /data/bench.bin 4194304 3` it runs
at 0.032: 4.5 s of phone time take 139 s of host time, without any trace. An older emulator
(pmb887x-emu-bt b843c39334) programmed 14.1 million words in the time this one takes for about 4.0
million; the emulator commits between them (BUSCON.WRITE enforcement, SDRAM self-refresh status,
module bus errors) weren't bisected.

## What should happen

A word program costs about as much host time as other work.

## Minimal reproducer

Run the command above in an EL71 RAM build and compare the phone's STM (through `emu.py mon`) with
the host's clock.

## Real-time Bluetooth playback on EL71, 2026-12-20

A remote sink can run out of sound while the phone reports no underruns:

```sh
python test/emu/bluetooth_files_test.py --board el71 --no-build --name bt-sustained --audio sbc --sustained
```

The receiver prints the largest host-time interval between packets. A 60 s 48 kHz stream arrived
complete in 60.01 s, with a 22.9 ms 99th percentile interval and single gaps of 160, 187 and 188 ms,
in which the emulated CPU used 159–186 ms of host CPU time. Sampling the program counter in the gaps
shows `hal_cfi_put`, `program_chunk` and other NOR program functions, under sieffs directory updates
and the log writer's `flush_locked`. This links the gaps to flash programming; it says nothing about
the cost on a phone.

## Effect on FW89

Tests that write a lot of flash (the fill and the large write in `test/emu/ramboot_test.py` and
`ramboot_stock_test.py`, the S66's OBEX push in `disk_fill_test.py`) have their time limits in phone
time (`expect_phone`, `PhonePort`), with a multiple of it in host time only for an instance that
stops. They are slow, not wrong.
