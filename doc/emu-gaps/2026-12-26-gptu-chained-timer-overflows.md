# A chained GPTU timer costs a host event per overflow of its lowest part

- Phones: all (GPTU0 and GPTU1, T0 and T1)
- Status: open, seen in the source of qemu 0a9c588e71 (`hw/ifx/gptu/gptu.c`) and measured

## What happens

`gptu_sync_timer()` sets its deadline to the next overflow of every running part with the module clock as
input. When the parts are chained to one 32-bit timer, part A overflows every 256 clocks: about 100,000
host timer events a second at 26 MHz, though only the overflow of part D raises an interrupt.

## What should happen

The deadline of a chained timer is the overflow that has an effect: a service request, an output, a T2
trigger or a reload of a part that has one. `gptu_t01_add_ticks()` already takes any number of clocks at
once and carries them on.

## Minimal reproducer

Start T0 as `os/nuttx/arch/pmb887x/pmb887x_timer.c` does (`watch_start()`), and compare a program that
only computes with T0 running and stopped (`T0_RUN` 0).

## Effect on FW89

The watch over masked interrupts ([../hw/timers.md](../hw/timers.md)) runs T0 all the time, so everything
that computes is slower in the emulator than on a phone. Three EL71 builds run at the same time,
`camera-record-cam`, encoding one 320×240 MPEG-4 picture: 62.0 ms before the watch, 78.9 ms with it,
64.6 ms with it and T0 stopped. On a phone the timer costs no CPU time.
