# The emulated microphone falls behind the timer under host load

- Phone EL71, E71
- Emulator `/workspace/pmb887x-emu-latest/build/pmb887x-emu`, commit `902ba35e62`
- Found during video recording (D140)
- Status open

## Reproducer

With the normal build environment and the EL71 v45 fullflash, on a host with a load average of
30 or more (other emulators running), run

```sh
python3 tools/fw89.py build --debug --board el71
python3 test/emu/mic_test.py --board e71 --no-build --name FW89-mic-load
python3 test/emu/camera_record_test.py --no-build --name FW89-record-load
```

On a quiet host `fw89 mic 10` gets 500 blocks over 9980 ms and a recording's `record:` line
shows about as many microphone samples as 8 per ms of their span. Under load, some runs show:

- `mic: 500 blocks over 10530 ms, gaps 27 (max 50 ms)`: the voice memo recorder's 20 ms blocks
  come further apart than 20 ms of the STM, so the uplink's sample clock runs slower than the
  ARM's timer, which a phone's single crystal never does;
- a recording whose sound, with no silence inserted by the recorder, measures 580 Hz instead of
  micfeed's 1000 Hz by zero crossings: stretches of the microphone input carry no tone, as when
  `tools/emu/micfeed.py` (a separate process) has not appended the samples yet.

FW89 times the sound by the samples and their read times (doc/audiod.md "Capture"), so the
recorder fills the time the microphone gave no samples with silence, which keeps the sound in sync
with the pictures. The tests allow for it: `camera_record_test.py` accepts silence up to the
samples missing from the span, plus two blocks, and finds the tone by its strongest frequency. A
recording's silence in a quiet run is 0.
