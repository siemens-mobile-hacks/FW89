# Flash read cost ignores the chip select's wait states and burst mode

- Phone(s): s66 (every phone that reads code from NOR)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: memory-timing sources unchanged since it was filed. Filed on
  /workspace/pmb887x-emu, commit 2f6ddc8e2e (qemu 8f5e126e3e), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu (rechecked 2026-12-17: the same 89 ns for both
  images; its EBU changes, SDRAM self-refresh status and BUSCON.WRITE enforcement, don't touch the
  cost table). Found on /workspace/pmb887x-emu-bt b843c39334 (qemu 650b85d36e) and
  /workspace/pmb887x-emu 94f78e70aa
- Found by: S66 CPU speed (branch fw89-s66-speed)
- Status: open

## What happens

With `PMB887X_MEMORY_TIMING=1` a flash line fill costs the fixed `FLASH_CODE_FIRST`,
`FLASH_READ_FIRST` and `FLASH_LINE` of `qemu/hw/arm/pmb887x/board/timings/memory.c`, scaled only by
the CPU and EBU clocks and the SCU_EBUCLC2 synchronizer. The chip select that serves the read is
not looked at: an asynchronous alias with every BUSAP phase at its maximum (BUSCON 80520637, BUSAP
FFFFFFFF) costs the same as CS0 in synchronous burst mode (BUSCON A2520E00, BUSAP 89321220, BFCON
00004B43, flash RCR 20CF). FW89's S66 flash boot of commit 232fa55d ran all its code from the
first, and its measured line fill is the same 89 ns as with the stock's burst set-up.

## What should happen

The cost of a read on an asynchronous chip select follows its BUSAP phases (ADDRC, AHOLDC,
CMDDELAY, WAITRDC, DATAC, RDRECOVC) times CMULT, in EBU cycles per 16-bit access, 16 accesses
per 32-byte line; burst flash costs the BFCON latency plus a word per burst clock. Evidence: the
stock S66 switches CS0 to burst right after the PLL (doc/hw/sgold-startup.md fact 9), which it
would not bother with if the asynchronous window were as fast; the owner's S66 on the
asynchronous alias (2026-12-17) felt like 26 MHz while CGU said 104 MHz, and inflated the 38016
byte boot image in 50 ms against 20 ms in the emulator. With the burst set-up the owner's S66
printed `cpu: 104.0 MHz measured (104 configured), line fill flash 726 ns, sdram 770 ns`
(build 90564586) and its UI felt faster: line fills from both take about 8 times the
emulator's 89 and 87 ns.

## Minimal reproducer

```sh
# Both images print "cpu: 103.9 MHz measured (104 configured), line fill flash 89 ns, sdram 87 ns".
git checkout fw89-s66-speed~1   # measurement only: NOR on CS4 80520637/FFFFFFFF
python3 tools/fw89.py build --board sgold-132x176
python3 tools/sgold/full.py --board s66 --base COPY --image build/sgold-132x176/fw89-sgold-132x176.img --out tmp/a.bin
PMB887X_MEMORY_TIMING=1 python3 tools/emu/emu.py start a --device siemens-s66 --flash tmp/a.bin --serial --sim none
git checkout fw89-s66-speed     # CS0 burst as the stock
# the same steps as b: the `cpu:` lines are identical
```

## Effect on FW89

The emulator cannot show that a NOR timing makes FW89 slow, nor that the fix makes it fast; the
S66 burst set-up is checked in the emulator only for its register sequence and for booting. Its
speed is checked on the phone by the `cpu:` line.
