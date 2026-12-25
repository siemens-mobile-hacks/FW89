# The emulator exits when the DSP raises an interrupt with -icount

- Phones: el71 (the DSP core is the same for all SGOLD2 phones)
- Status: open, a bug of the emulator (qemu 03e962203b)

## What happens

With `--icount` (`shift=3`, `4` or `7`, with or without `sleep=off`) the emulator ends about 4 s after
the start, as soon as FW89 runs the DSP's layer 1:

```text
qemu: fatal: Raised interrupt while not in I/O function
pc=232A sp=7BF3 lp=0 bcn=0 repc=0000
```

Without `--icount` the same image starts and runs.

## Possible cause

The Teak core runs as a CPU of its own (`target/teak`). With `-icount` QEMU allows an access that
raises an interrupt only in an instruction its translator marked with `translator_io_start()`;
`target/teak` has no such call.

## What should happen

`-icount` works with the DSP running.

## Minimal reproducer

```sh
python3 tools/fw89.py build --board el71 --debug
python3 test/emu/uidemo.py --board el71 --no-build --name icount --keys-only \
    --walk test/emu/camera-latency.walk --camera image:shapes \
    --device siemens-el71+ov9650 --icount shift=4,sleep=off
grep fatal build/run/icount/emu.log
```

## Effect on FW89

`check.sh`'s `camera-latency` fails with `no "input: END released"`; `java_bench.py --timing icount`
and `video_test.py --icount` can't run.
