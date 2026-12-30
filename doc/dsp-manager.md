# The DSP manager

`platform/dsp` boots the DSP with the stock startup stream, sends commands, shares the DSP between
audio, FW89's codecs and the GSM layer 1, powers it down and recovers it when it hangs. The
interface is `platform/include/platform/dsp.h`; the hardware facts are in
[hw/dsp-boot.md](hw/dsp-boot.md). SGOLD phones have a manager of their own (`sgold_*.c`,
[hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md)).

## The stock stream

The DSP always runs the stock startup stream (D12), because it sets up the command routes that the
audio path depends on. FW89's own code is added after it
([dsp-toolchain.md](dsp-toolchain.md#loading)).

- **At build time** `tools/dsp_bundle.py` uses the dump in `FW89_AUDIO_<PHONE>` or, if
  unset, `FW89_FULLFLASH_<PHONE>`. With neither set, the tool uses the model's verified
  vendor stream for application builds. It checks the SHA-256 against the board's
  `[dsp] stream_sha256` and writes the generated `gen/fw89_dsp_stream.h` (in `build/` only, never
  committed). Flash images and RAM payloads both carry it, a shared image one per phone; it takes
  about 14.7 KB. A build without an accepted stream for each of its phones fails (D124); only the
  bare bring-up builds warn.
- **At run time** `fw89_main` boots the DSP from that copy, after walking the records and checking
  the hash and the mask ID. The phone's flash isn't read for it, so what a phone's stock region
  holds doesn't matter. The log says `dsp: booted mask 0x0801 stream …` or `dsp: refused: <reason>`;
  a refused DSP stays off, audio is unavailable and nothing else is affected.

## Commands

Three pipes carry commands. Each pipe's command words have one owner at a time, a thread or the
frame interrupt:

| Pipe | Used by |
|---|---|
| 0 `DSP_PIPE_RESERVED` | layer 1's frame interrupt, and the manager's READ_DSP checks at boot and wake-up |
| 1 `DSP_PIPE_CONFIG` | threads only: configuration, FW89's codecs, MIDI |
| 2 `DSP_PIPE_PCM` | PCM configuration (threads) and layer 1's cipher key (interrupt) |

A command times out after 20 ms. `dsp_command()` wakes a powered-down DSP and keeps it awake until
the command completes; `dsp_power_hold()` keeps it awake across several.

## Claims

Stock DSP work overwrites memory that FW89's code uses. Its owner claims the memory first, and
FW89's codecs leave their frames to the ARM's decoders meanwhile. Claims count.

| Claim | Memory | Claimed by |
|---|---|---|
| `dsp_xram_claim()` | the codecs' XRAM ([hw/dsp-memory-map.md](hw/dsp-memory-map.md) fact 26) | a traffic channel |
| `dsp_staging_claim()` | shared words 0x380–0x55F (fact 28), which also covers the packet mode's XRAM writes (fact 38) | a packet channel |

## Power

`dsp_power_down()` sends IDLE, waits until the DSP has stopped its clock and then gates it, as the
stock does (boot fact 46); a DSP that doesn't stop within 1 ms has its clock cut. The wake-up is
clock-on. It returns -EBUSY while PCM plays, a command runs or a hold is taken. powerd calls it 4 s
after the last hold ended ([powerd.md](powerd.md)).

On SGOLD the last `dsp_power_release()` stops the DSP itself, at once as its stock does, and `dsp_power_hold()`
boots or wakes it ([hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md) "The DSP's clock").

## PCM output

`pcm.c` drives the stock player: 640 words per block, a ring of four blocks in front of the shared
buffer that starts when full, silence for missing blocks and 6 silence blocks (12 in stereo) before
the stop sequence, because the DSP holds about four. Rates are 32, 44.1 and 48 kHz, the three I2S
clock profiles, and 16, 22.05 and 24 kHz through the stock's profiles that convert on the DSP
([hw/dsp-audio-el71.md](hw/dsp-audio-el71.md) facts 52–53). The graph and the PMIC path come from
the stock's audio script ([audiod.md](audiod.md#routing)). Volume has 16 steps, 1 is mute.

## Hang recovery

Both families count, log and tell of a hang with the same code (`platform/dsp/hang.c`); each resets its DSP by
its stock's steps ([hw/dsp-boot.md](hw/dsp-boot.md), [hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md#restarting-the-dsp)).
What SGOLD does otherwise is at the end of this section.

**When the DSP counts as hung:**
- 3 commands in a row unanswered (`DSP_HANG_TIMEOUTS`), over all pipes or on one of them: a slot
  that never frees or a flag the DSP never clears. Any answer resets the count over all pipes and
  that of its own pipe, also a rejection or the frame interrupt's command being taken; answers on
  the other pipes don't hide a dead one. The READ_DSP checks of the boot and the wake-up don't
  count; they judge themselves.
- the frame interrupt's command unanswered for 3 command timeouts (60 ms; layer 1 sends nothing more
  on the pipe meanwhile, so it is one long wait, not a count);
- a command refused by a DSP that then doesn't acknowledge READ_DSP either. A crashed DSP clears the
  command flags and does nothing ([hw/gsm-l1-dsp.md](hw/gsm-l1-dsp.md) fact 30), so everything looks
  refused;
- no answer after the gated clock comes back;
- IDLE not answered at all (which isn't a refusal).

A writer that waits 100 ms for a block request pings the DSP (`dsp_check()`), so a hang is noticed
during playback that sends no commands. A DSP that answers but hasn't asked for a block for a second is
taken for a player that stopped: it is set up again too, once per 64 blocks played, before the writer
gives up with -ETIMEDOUT. Either way the log has `dsp: no sound for <ms> ms, the DSP was restarted|the DSP
runs`, and the missing blocks count as underruns.

**What is logged:** two lines at the hang, from any context: `dsp: hung (<why>): <n> unanswered in a
row, last command <id> on pipe <p> (<which wait>)` and `dsp: at the hang pcm= direct= midi=
codec=<FW89 command in flight> holds= gated= l1 xram=<claims> staging=<claims>`; then `dsp:
restarted after hang (<why>) in <us> us, restart <n>` or `dsp: restart after hang (<why>) failed
(<err>): the DSP stays off`. `fw89 dsp-info` adds `dsp-info: hang hung= hangs= restarts= reason=`.

**Meanwhile** threads' DSP commands fail at once (-EIO), the frame interrupt's are busy (-EBUSY,
`dsp_irq_pending()` true), and the codec groups and chained commands stop.

**The restart** happens at the next power hold or command: the pipe locks are taken once (so
commands already sent end), the slots freed, then reset and the whole stream again. The
records also restore the idle loop's words that FW89's hook replaced. A boot that fails leaves the DSP off, as one that fails at start.

**What each user does** when `dsp_restart_count()` has gone up:

| User | After a restart |
|---|---|
| FW89's codecs | forget their code, tables, overlay and failure latches at their next use, under the codec lock (`dsp_codecs_sync()`), and load again. MP3 and AAC each keep a count of timeouts across restarts: two without a successful job in between leave that codec on the ARM until reboot. |
| The PCM player | sets itself up again in the writer's thread: ring empty, route closed and opened, the next blocks prime and start it. audiod starts an output once more whose route request timed out on the hung DSP. |
| Direct output | answers -EIO (its FIFO is gone), and audiod goes on through the ring from the same position |
| MIDI | answers -EIO and the track pauses: its waves would have to be downloaded again |
| Layer 1 | is told through `dsp_on_restart()` (one subscriber, services/telephony): `DSP_EVENT_HUNG` at the hang from any context, `DSP_EVENT_RESTARTED` after the boot with no DSP lock held, `DSP_EVENT_DEAD` when it failed. The status thread restarts layer 1 as `fw89 radio off` and `on` do, and it camps again. A call it carried drops, without a detach: nothing is transmitted from the hang on, because what the modulator would send is unknown (`l1_tx_window()`). A hang that only the frame interrupt sees reaches the status thread within a second, through layer 1's worker. The log shows `telephony: dsp <hung\|restarted> (<why>), layer 1 restarts`. From the hang on it publishes no transmit window. In a call without neighbours to look for no command goes out, as in the stocks, so a hang there may be noticed only when the radio link counter runs out (some 30 s). |

**Playing across layer 1's IDLE.** The new track may already play when the radio worker sends IDLE,
on shutdown and twice during setup. Layer 1's thread commands go through `dsp_l1_command()`: for
IDLE on pipe 0 the PCM lock covers closing the route, sending IDLE, reopening the route and handing
the shared block back to the player. The ring and the direct FIFO stay in place. Frame interrupts
never take this lock: after a paging block they send IDLE only when layer 1 has the only hold
(`dsp_l1_alone()`), as the stock ([gsm-l1-dsp.md](hw/gsm-l1-dsp.md) fact 69).

**On SGOLD** (`platform/dsp/sgold_dsp.c`):

- A command is unanswered after 20 ms, and FW89 has none that the DSP refuses. The signs are three in a row,
  60 ms without an answer to the frame interrupt's (`sgold_l1.c`), and an IDLE that isn't taken when the last
  user is done. Layer 1 restarts as on SGOLD2.
- The lines at the hang are `dsp: hung (timeouts): …` and `dsp: at the hang sound= midi= microphone=<frames>
  com=<COM flags>`. The next command that starts something, or `dsp_check()`, restarts the DSP, and the
  boot counts as done when it answers READ_DSP within 500 ms of its stream's end.
- The player (`sgold_ima.c`) asks after 80 ms without a request and starts over with the packets it holds:
  `dsp: no sound for <ms> ms, …: the player starts over`. The time without sound counts as empty requests.
- The synth answers -EIO, as on SGOLD2. A recording ends with an error after 2 s without a frame
  (`out_sgold.c`); one that starts on a hung DSP is started again after the restart.

**Tests.** `test/host/platform/test_dsp.c` runs the manager, PCM and the codecs over a fake DSP: the
hang detections, the idling and wake-up cases, no false hang with answers in between, the restart,
the latches, a boot that fails, and PCM order across IDLE. `fw89 dsp-hang` (images) stops the
DSP by writing `dint; brr` over the idle loop (boot fact 27): `test/emu/dsp_hang_test.py` plays a
WAV, hangs the DSP and checks the restart, the rest of the track, layer 1 back on the cell and the
log lines. For SGOLD they are `test/host/platform/test_sgold_hang.c` and `test/emu/sgold_hang.py`, one phone for each
DSP stream: a hang in a WAV, in a MIDI file, in a recording and before a start, with the reset's register accesses
compared with the stock's steps. The recovery has been tested in the emulator only.
