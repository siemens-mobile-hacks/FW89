# Emulator gaps

Problems found in pmb887x-emu: bugs, and hardware it doesn't model or models wrongly. FW89 never
works around them ([../decisions.md](../decisions.md) D13). An agent writes the problem up here,
stops that item, and names the file in its report. **Only the owner** forwards reports to the
emulator or bsp projects.

**File name:** `YYYY-MM-DD-<topic>.md`.

## Template

```markdown
# <One-line problem statement>

- Phone(s): el71 / s75
- Emulator: /workspace/pmb887x-emu, commit <hash>, binary <path>
- Found by: task <ID>
- Status: open | forwarded <date> | fixed in <commit>

## What happens
## What should happen
Name the evidence: a datasheet page, a bsp test validated on hardware, or stock-firmware behaviour
on real hardware.

## Minimal reproducer
The exact commands. Prefer a bsp-style bare-metal test or a short FW89 debug build. Attach logs
and screenshots under this folder (`<file>.assets/`).

## Effect on FW89
What is blocked, and what was left undone because of it.
```

## Known before work started

These are known from research (see [../research/emulator.md](../research/emulator.md)). T0.2
confirms them and writes them up properly.

- **PMIC model (`hw/pmic/d1094xx`):** no watchdog, power-off, charger, light or interrupt
  behaviour.
- **S68 board** (a later target) inherits an SD slot it doesn't have.
- **Older automation scripts** use `PMB887X_KEYSEQ`, which the current emulator no longer
  supports. This is not a gap: the scripts are outdated.
