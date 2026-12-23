# The S75 has no microphone

- Phones: s75
- Status: open, seen in the board files of 631b8405c5

## What happens

The DSP's analog front end takes QEMU's audio input, but only boards with a
`[peripheral.MICROPHONE]` feed it: `siemens-sg2-elka.toml` (EL71, E71, S68),
`siemens-sgl-sirius.toml` and the VS7. `siemens-sg2-x75.toml` (S75) has none, so its recordings and
call uplinks are exact digital silence.

## What should happen

The S75's microphone reaches the DSP like the EL71's, so a recording or a call carries host audio.
The stock firmware records voice through it on real phones.

## Minimal reproducer

```sh
grep -rn 'peripheral.MICROPHONE' /workspace/pmb887x-emu-latest/hwdb/board
```

For a board with a microphone, feed sound with `-audio driver=wav,…,in-path=FILE`, appending samples
to FILE while the emulator runs (`tools/emu/micfeed.py`): the wav backend captures only samples
appended after it opened the file, a finished file gives silence. The stock EL71's sound recorder
records a 1 kHz tone this way and plays it back at −34 dBFS.

## Effect on FW89

Recording is tested on the EL71 and E71 (`test/emu/mic_test.py`), and can't be on the S75.
