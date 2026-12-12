# Audio routing from the stock scripts (spike)

*2026-12-12. For the owner's request of the same day: interpret the stock firmware's audio
routing scripts instead of tabulating traced sequences by hand. This is a proposal only. Nothing
in [decisions.md](../decisions.md) changes until the owner accepts it.*

The facts are in [hw/audio-scripts.md](../hw/audio-scripts.md), referred to below as "fact N".
The host tool is [tools/audio_scripts.py](../../tools/audio_scripts.py). It finds the script in a
fullflash, disassembles it, simulates a request into PMIC writes and DSP commands, and compares
the simulation with an emulator trace. Its output is Siemens data and is never committed. Its
test, [test/host/tools/test_audio_scripts.py](../../test/host/tools/test_audio_scripts.py), uses
only synthetic script bytes.

## 1. Where the scripts and the interpreter are

- **One script per firmware**, in flash: EL71v45 A081112E (0x3836 words, about 28 KB), S75v40
  A03F95E2, S75v47 A03F8CF2, S68v52 A03BD822 (fact 1). A one-entry table {length, pointer} in
  initialised data points to it (fact 2). The header carries the version, the hardware ID, the
  DSetScal defaults, five entry positions and a format check (fact 3).
- The firmware picks the flash script by hardware ID. An EELITE block (45) could replace it, but
  none of the four fullflashes has one (fact 4).
- **Interpreter** EL71 A0510B00–A0513150 (audio_routing_interpret A051201E and its helpers) and
  **executor** A04B33E0. They are byte-identical on all three phones apart from offsets and
  literal pools (fact 5). The message handler is AudioRouting_MsgProc A04B4872 (fact 22).

## 2. Format and instruction set (brief)

- **Words:** u16 little-endian. A **node** is `selector << 9 | branches`. A **branch** is
  `count << 10 | length`, followed by `count` commands. A **command** is
  `op << 9 | packed 80 | absolute 40 | argc` (facts 6–8).
- **Control flow:** a selector picks the branch. 3F CallSubC calls a node (32-deep stack); 3E
  CallFunT calls a template with per-arg overrides; 0 NoCmd is an empty slot. There are no loops
  and no conditions besides the selectors (facts 9–11).
- **"Syscalls"** (executor, facts 17–21):
  - **PMIC (11–1F):** amplifier gains (40/41/44/45/50/51/53/54), push-pull paths (48/4C/4A/4E),
    click (44/46), switch muxes (49/4D/57/4F/55), ADC/DAC rates (59), mode (5A), mux (56), mono
    and stereo control (42/43, with a resource vote on bit 2), ADC/DAC control (4B/52), I2S
    (5B/5C), supplies (1D; only supply 12, register 4D bit 6, is used).
  - **DSP (22–2F, 3A–3D):** 25 AUX, 36, 37 DConf2S, 40 volume, 41 scaling, 42 mic mode, 43 JTAB
    (with auto-numbered record headers and a bank, facts 12–13), 44 LIB, 45 PCMA, 49, 50, 52 AFE.
  - **Control:** 30 WaitMS (suspends the request), 31 ExtLSMic (handshake with an external
    amplifier client), 32 Exit (fatal), 34/35 unused, 36/37 bookkeeping.
- **ASP:** before an open or close, entry 14 is dry-run to compute the ASP selector. The dry
  run's JTAB counters carry into the real request (fact 16). Without this the S75's graph headers
  come out wrong. With it, they match.

## 3. Scenarios and how the stock selects one

A request is one of five entries (fact 22): **on** (first user), **off** (last user), **e12**
(another user joins), **e13** (a user leaves, others remain) and **e14** (volume or MMI change).
The scenario within an entry is the selector vector (fact 23). The audio path fills it from the
audio type, the device, the accessory, the handsfree flags, the sample rate, the channel count
and the volume step (fact 24). These scenarios differ in the script: loudspeaker, wired
headset (mono/stereo, FM, MP3 player), car kits, TTY, Bluetooth SCO/A2DP, handset and handsfree
calls, recording, voice recognition, AMR/video, MIDI (SSE), SRT tones, the 3D/EQ/visualiser
modes, test modes, and the rate and channel variants of each. The S75 has 380 reachable nodes;
S75 and S68 also branch on the provider ID (fact 25).

## 4. Cross-check against what FW89 traced

Every traced sequence was compared, and all of them **match**, apart from the one difference
below (facts 40–50):
- EL71: the 44.1 kHz loudspeaker start, the headset mono and stereo graphs at 32/44.1/48 kHz,
  52 = 70 / 43 = 01, the stop with its second 4D write, both volume curves, and the switch-on
  melody in a fresh trace (33/33 DSP commands, 27/27 PMIC writes).
- S75: the mono and stereo graphs at 32/44.1/48 kHz (dsp-audio-s75.md facts 13, 17, 18), the
  volume curve, and the switch-on melody (39/39, 30/30). The 0.2 s pause in the S75 start is a
  WaitMS 200 in the script.
- S68: the switch-on melody (35/35, 27/27).
- **New, untraced before:** a voice call between the stock EL71 and the stock S75 on the Osmocom
  network. EL71 call start and end match. S75 ringtone (MIDI), answer and end match, except **one
  write: at the S75 call end the stock leaves 4D = 40, the script gives 4D = 00** (fact 49, open).
- Findings for FW89's existing tables:
  - the S75 headset curve in the script (register 53, gain field 33, 32, 30, …, 18) is not the
    2D…11 that `platform/pmic/route.c` assumes (simulated; no stock S75 headset trace exists);
  - stereo below 32 kHz uses block length 140, not 640 (simulated);
  - the speaker curves of all three phones and the EL71/S68 headset curve agree with route.c.
- Ordering: in a trace the PMIC writes lag the DSP commands, because the stock queues its I2C
  writes (fact 26). The doc listings that interleave the two show the trace order, not the
  script order. Neither stream is reordered.

## 5. Feasibility

**Verdict: feasible.** The format is small and fully decoded. The simulator, about 300 lines of
Python, reproduces every traced sequence. The interpreter has no stock-code dependencies besides
the PMIC, the DSP command pipes and a timer.

What the commands need from FW89:

| Script command | FW89 today | Needed |
|---|---|---|
| PMIC register writes (11–1C, 1E, 1F) | `hal_pmic_write` / `hal_pmic_update`; `hal_pmic_audio_*` wraps a few fixed sequences | a shadow per audio register (several commands are read-modify-write: 44, 48, 4C, 4D, 50, 53, 59); writing in script order |
| 19/1A resource vote on bit 2 | none | find out what FUN_A04D50B8/5114/526C hold (a clock or a supply); probably a no-op or a power hold |
| 1D supply 12 (4D bit 6) | not modelled as a supply | one `hal_pmic_update`; the S75 call-end difference (fact 49) must be understood first |
| DSP 25, 36, 37, 40–45, 49, 50 | `dsp_audio_command`, `dsp_audio_jtab` | nothing new; the JTAB numbering moves into the interpreter |
| DSP 52 AFE, 37 AFE profiles (calls) | none | only needed with voice calls; the commands themselves go through `dsp_audio_command` |
| 30 WaitMS | none in the audio path | a sleep in the routing thread (the request must not run in an IRQ) |
| 31 ExtLSMic (S75 16×, S68 2×, EL71 0×) | none | find out what the client is (likely the S75's external amplifier or the W2182); until then answer at once |
| 32 Exit | | report an error, leave the route as it is |

**Licensing.** The script is Siemens data. Like the DSP stream (D1, D12), it would be copied from
the user's fullflash at build time into the `stock` region, checked against accepted SHA-256
hashes per firmware version, and never committed. The interpreter is FW89's own MIT code, written
from the facts in hw/audio-scripts.md, not from decompiler output. Today `platform/dsp/personality.c`
and `platform/pmic/route.c` commit traced values as facts, and the interpreter would make them
unnecessary. Because the script is a stock data blob, the owner must accept it under D1 ("only
where a rewrite is unrealistic"). The argument for accepting it: the scenario count (section 3)
makes hand tabulation unrealistic beyond the few traced cases.

## 6. Proposed design

1. **Build time** (`tools/fw89img`): a new stock-region entry, type 3 "audio script". The board
   overlay gets `[audio] script = <address>` and `script_sha256 = [...]`, as `[dsp] stream` has.
   The length comes from the table (fact 2) or from the overlay. The header's format words and
   hardware ID are checked. An unknown hash is an error. With an empty list there is no entry,
   and the firmware falls back to today's personality tables (during the transition only).
2. **On the phone** (`platform/audio/route_script.c`, MIT): an interpreter over the mapped stock
   entry.
   - `audio_route_request(entry, const uint8_t sel[15])` runs one request. It resets the state,
     does the ASP dry run for on/off, walks the tree with the 32-deep stack, and calls the
     executor.
   - The executor keeps a shadow of PMIC registers 40–5C and writes through `hal_pmic_*`. It
     sends DSP commands through `dsp_audio_command`. WaitMS sleeps. ExtLSMic returns at once.
   - Limits: the stack depth (32), the step count, positions within the script, and the branch
     index below the branch count. A bad script fails the request, never the system.
3. **Selectors** come from FW89's own audio requests, mapped as in fact 24. The player knows the
   format, rate and channels. The accessory service knows the device and accessory. The volume
   service knows the step. Users are counted so that on/e12/e13/off are used as the stock uses
   them.
4. **Callers.** `pcm.c` and `midi.c` stop sending the graph, LIB, AUX and route writes themselves
   and make an "on" request. Volume changes make an "e14" request, and the stop makes "off". What
   stays in the player is what the script doesn't send: PCMA start/stop with the block length,
   the buffer protocol, and the SRT tone player's extra writes (fact 27).
5. **Tests.**
   - Host tests of the C interpreter on synthetic scripts (the same cases as the Python test).
   - A host test that runs the C interpreter and `audio_scripts.py` on the owner's fullflash and
     compares the outputs. It is skipped without `FW89_FULLFLASH_<B>`.
   - Emulator acceptance: `audio_scripts.py check` on traces of FW89 playing the same scenarios
     (speaker and headset, three rates, volume steps, stop).

## 7. Tasks and effort

| Task | Effort |
|---|---|
| fw89img entry type 3, overlay keys, hashes for EL71v45, S75v40/v47, S68v52; boardgen | 1 day |
| C interpreter and executor with host tests (synthetic) and the cross-test against the Python tool | 2–3 days |
| Selector fill and user counting; wire pcm.c, midi.c and volume to requests; drop the personality graphs and route.c tables once matched | 2–3 days |
| Research: the 19/1A resource vote, the ExtLSMic client on the S75, the S75 call-end 4D difference | 1–2 days |
| Emulator acceptance on all three phones (speaker, headset, rates, steps, stop, switch-on melody) | 1–2 days |
| Later, with voice calls: the call scenarios (AFE profiles, 52) need no new interpreter work | — |

About 1.5–2 weeks in total.

## 8. Risks

- **Coverage of firmware versions:** the script differs per version (S75v40 and v47 differ), so
  each accepted version needs a hash. Other versions build without audio routing until they are
  added.
- **Unmodelled semantics:** the bit 2 resource vote, the ExtLSMic client and the S75's supply 12
  at call end. All three are outside today's FW89 scenarios except possibly the first. They
  need the research task before S75 calls.
- **Timing:** the stock queues PMIC writes asynchronously, while FW89 writes synchronously. The
  order within each stream is the same. The relative order of PMIC and DSP differs from the
  stock's by up to a few hundred microseconds. The traces show no dependency on it, but it is
  not proven.
- **WaitMS in the request path:** a 200 ms wait (S75) must not block the player's buffer
  feeding. The request needs its own thread or a deferred continuation.
- **D1:** the owner may prefer not to add another stock data blob. The alternative is to keep
  tabulating traces, with `audio_scripts.py` used offline to produce the values as facts.

## 9. Recommendation

Adopt the interpreter (design above), with the script as a hash-checked stock-region entry. Start
with media playback on all three phones, where the cross-check already matches, and drop the
personality graphs and the route.c gain tables once the emulator acceptance passes. In the
meantime, correct the S75 headset curve in route.c only after a stock S75 headset trace confirms
fact 50.

## Evidence

- `python3 tools/audio_scripts.py info|dis|sim|trace|check ...` on EL71v45, S75v40, S75v47 and
  S68v52 (the commands and windows are in the facts' Source column).
- Traces T-EL71-BOOT, T-S75-BOOT, T-S68-BOOT and T-CALL (hw/audio-scripts.md, "Traces used"),
  kept in the spike worktree's `tmp/` and not committed.
- `test/host/tools/test_audio_scripts.py`: 11 tests on a synthetic script.
