# With -icount the phone's time stops once the DSP runs

- Phones: el71 (the DSP core is the same for all SGOLD2 phones)
- Status: open, reproduced on 4338c1f979 (qemu 0a9c588e71)

## What happens

With `--icount shift=4`, with or without `sleep=off`, FW89 starts, runs the DSP's layer 1 and reaches
its first longer idle. From then on nothing happens: the serial log stops growing and the ARM core
stays at the instruction after its wait for interrupt (`mcr p15, 0, lr, c7, c0, 4` in
`hal_clock_wait`). The emulator itself keeps running and its monitor answers.

Without `--icount` the same image starts and runs.

## Possible cause

From the source, not tested with a change: with `-icount` the virtual clock moves over an idle time
only when `all_cpu_threads_idle()` (`system/cpus.c`) is true (`icount_start_warp_timer()`). It leaves
out CPUs with `device_cpu` set, but not the Teak core, a nested CPU with a `runner`. The round-robin
loop skips nested CPUs (`rr_next_vcpu()`), so the Teak core never counts as idle, the clock stays and
the timer that would wake the ARM core never runs out.

## What should happen

`-icount` works with the DSP running.

## Minimal reproducer

```sh
python3 tools/fw89.py build --board el71 --debug
python3 test/emu/uidemo.py --board el71 --no-build --name icount --keys-only \
    --walk test/emu/camera-latency.walk --camera image:shapes --icount shift=4,sleep=off
# FAIL el71: no "input: END released"; while it waits, R15 stays the same:
python3 tools/emu/emu.py mon icount 'info registers'
```

## Effect on FW89

`check.sh`'s `camera-latency` fails with `no "input: END released"`; `java_bench.py --timing icount`
and `video_test.py --icount` can't run.
