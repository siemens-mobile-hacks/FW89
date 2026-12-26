# How the stock keeps music playing: buffers, tasks and timing

What stands between the memory card and the DSP while the stock firmware plays an MP3 or AAC file on
the loudspeaker or a wired headset, how long each stage lasts, and what may interrupt it, next to
FW89's values. The DSP's side (commands, graphs, the block protocol) is in
[dsp-audio-el71.md](dsp-audio-el71.md), cited here as "audio fact N".

Facts only, no stock code. Addresses are the EL71v45's (Ghidra `/EL71`, fullflash offset +
0xA0000000). The S75's task priorities come from its own fullflash (v47); nothing else here was read
on the S75.

## Summary

- The stock's player task decides nothing in real time. **The interrupt level refills the DSP** from
  40 KiB PCM buffers: the next block is already prepared when the DSP asks, and no task has to run
  until a whole buffer (232 ms at 44.1 kHz stereo) is used up. One more buffer is already queued
  behind it.
- Behind that lies a PCM ring of 4 × 40 KiB, 0.93 s. Its decoder runs at a **low** priority, below
  the user interface.
- The stock's file read-ahead is small (16 KiB blocks, on demand), smaller than FW89's.
- So the stock is stable because of the depth it has *at interrupt level*. FW89 is deeper than the
  stock everywhere else, but at that one place it has 25 to 29 ms where the stock has 232 to 464 ms.

Times are for 16-bit stereo at 44.1 kHz (176,400 bytes/s) unless a rate is given.

## Facts: the chain

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | The media player plays files through the object server's PacketVideo engine: file parser node → decoder node → output node → a sink that packs the PCM into large buffers → the sound player "P_PlayPcm" → the DSP. | el71 | `ObsMpcd_CreatePlayer` A0D26DEC, `PVPlayerCWrapper_AddAudioDataSink` A00AE6BC, `PVAudioOutput_Construct` A10EAA3C, `ObsMpcd_PushInputBuffer` A0CE2870 | high |
| 2 | **MP3 and AAC are both decoded on the ARM.** The sink asks the engine for format 3, which the engine's own table names X-PCM16. The only other value is 400 (AMR frames), used when the object's word +0x1A8 is 1. For AAC see also [dsp-aac-el71.md](dsp-aac-el71.md). | el71 | `PVPlayerCWrapper_SetAudioSinkFormat` A00AD858, `PVMF_GetFormatMimeString` A10EA704, `ObsMpcd_CreatePlayer` | high |
| 3 | **PCM ring: 4 buffers of 40 KiB** (4 × 10 × 1024 bytes), 232 ms each, 929 ms together. The three numbers are variables in RAM (A8F59C3C = 4, A8F59C3D = 4, A8F59C40 = 10); a developer menu page ("Audio Buf CFG") changes the first two. | el71 | `Obs_ConfigureSoundSubObject` A0CE26A8, `Obs_DevMenu_SetAudioBuffers` A0CE1500, `PVAudioOutput_CreateCircularBuffer` A10ED54C | high for the code; the values are the program's initial data |
| 4 | The sink fills one buffer with decoded frames until the next frame doesn't fit, then hands it on without copying. With no free buffer the decoder waits until the player gives one back. | el71 | `PVAudioOutput_writeAsync` A10EC034, `PVAudioOutput_CompleteWrite` A10EBFC0, `ObsMpcd_OnBufferReleased` A0D2626C | high |
| 5 | The PCM player holds **two** of those buffers, the current and the next. When it changes to the next it posts a message (0x160A), and the object server gives it another. | el71 | `SndPly_Pcm_SetBuffers` A06E4A5C, `SndPly_Pcm_LoadPendingBuffer` A06E49DE, `Rb_HandleNextBufferRequest` A06E15D0, `ObsAudio_OnPlayerEvent` A0D6CCB8 | high |
| 6 | **The DSP is refilled in a HISR**, above every task: the DSP's request interrupt activates "H_AudioPl", which copies a frame that is *already converted* to D:D6DB, sets flag 8 and then converts the following one. Block size 640 words (7.26 ms). | el71 | `AudioHisr_Init` A04B3AEE, `AudioHisr_DispatchFirst` A04B3ABA, `SndPly_Pcm_DspFrameHandler` A06E47FE, `SndPly_Pcm_SetInfo` A06E4C26 | high |
| 7 | Files are read through the object server's cache in blocks of **16 KiB, 4 blocks a file**. Its read-ahead (up to 32 KiB, one block a pass, by a task of its own) needs an open flag that the player sets only while it plays a file still being downloaded. A local file is read on demand. | el71 | `ObsPv_FileOpen` A0D28850, `ObsMpcd_AddDataSource` A0D27300 (local file = source type 1), `FileCache_Open` A0CD5530, `FileCache_GetReadAheadBlock` A0D0CE98 | high for the code, medium for "never for local files" |

A 16 KiB block holds 1.02 s at 128 kbit/s and 0.41 s at 320 kbit/s.

## Facts: empty buffers, start, stop

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 8 | **Start:** the PCM player starts the DSP only with two buffers pending, so 464 ms of PCM are ready. | el71 | `Rb_CheckOverflow` A06E1626 (compares `Rb_CountPendingBuffers` with 2) | medium: the condition holds for two of the player's states, whose meaning wasn't traced |
| 9 | **Underrun:** when less than a block is left and there is no next buffer, the player counts it and leaves flag 8 clear. It writes no silence. The next buffer that arrives is converted and flagged at once: there is **no rebuffer level**. Audio fact 15 describes the stop sequence that follows if nothing arrives for 100–450 ms. | el71 | `SndPly_Pcm_CheckBufferEnd` A06E46AE, `SndPly_Pcm_SetBuffers` | high |
| 10 | The engine's own pause and resume on underflow (events 0x100014A and 0x1000142) report to the UI. For a local file no trigger was found; they look like streaming's. | el71 | `ObsMpcd_OnPlayerStatusEvent` A0CE1BEC | medium |
| 11 | **End:** two frames of silence, then the stop sequence. | el71 | `SndPly_Pcm_FinishPlayback` A06E479A | high |
| 12 | **Seek** stops the engine and starts it at the new position; pause sends the DSP its stop command. The buffers and the graph aren't kept over a seek, a pause or a headset plug (audio facts 14, 34). | el71 | `ObsMpcd_SetPosition` A0D25B68, `SndPly_Pcm_Pause` A06E43D0, `SndPly_Pcm_Stop` A06E444C | high for the stop; medium for a change of track, which wasn't traced separately |

## Facts: priorities

Nucleus counts down: a **lower number runs first**, and every HISR runs before every task. The
tasks have no time slice (the table at A0823D04 is empty). A task description is
an ID, a name pointer, the priority (byte 8), the stack size (bytes 10–11) and the member count;
the addresses below are those records'.

| # | Priority | Who | EL71 | S75 |
|---|---:|---|---|---|
| 13 | HISR 0 | GSM frame ("H_GS…", `init_gsm_frm_hisr` A0984FFC, description A0C499B8) | yes | not read |
| 14 | HISR 1 | sound: H_AudioPl, H_AudioRec, H_AudioVCtrl (descriptions A080878C) | yes | not read |
| 15 | 72 | **T_PlayPcm**, the PCM player's messages | A083E4D8 | A041B918 |
| 16 | 76 | the three card tasks "CARDSRV" (`CardSrv_Init` A04DF84C) | yes | not read |
| 17 | 80 | T_FS, the file system | A0809554 | A03F2DC8 |
| 18 | 84 | the other sound players (AMR, MIDI, key click) | yes | yes |
| 19 | 87 | CNV_RT, object server worker 0 | A0FF25A0 | A0FF8298 |
| 20 | 91 | **T_MMIMN, the user interface** | A080956C | A03F2DE0 |
| 21 | 92 | the object server's own task | A0FEC408 | A0FF51B4 |
| 22 | 99 / 100 | CNV_1 / T_MMIMSC | yes | yes |
| 23 | 108 | the file cache's read-ahead | A0FF1210 | not found |
| 24 | 109 | CNV_2, object server worker 2: **the media player's parser, decoder and buffer hand-over** | A0FF25D8 | A0FF82D0 |
| 25 | 110 | T_RAP | A08095A0 | A03F2E14 |

Fact 24 follows from the media player creating its object with priority 2 (`MediaCSM_CallObjectServer`,
call at A07A6968) and `Obs_CreateObjectOfType` A0CDC19C choosing the worker by that number
(`ObsServer_OnCreate` A0CDA1D8 creates the four in order). High for the EL71. The layer 1 tasks and
the Java VM's task weren't identified.

## Facts: clock, sleep, flash, GSM

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 26 | **No sound client asks for a CPU clock.** The CPU clock clients are the UI, Java, the file system and a test page; playback has none of its own, so music alone doesn't raise the clock. | el71 | callers of `clock_alloc_cpu_client` A04D666C and `SetCpuClockHi` A06252E0 | high that there is no client; the running level during music wasn't traced |
| 27 | The sound route holds the PMIC's audio supply (user bit 2) while a route is open. | el71 | `amc_power_acquire_audio` A01AC764, called by `AudioRouting_MsgProc` A04B4872 | medium |
| 28 | **Flash:** the RAM-resident driver runs erases and programs in steps: it sends the commands and returns, and a later call polls the status. Other partitions stay readable. Interrupts are masked only around an erase's two command words; a program of up to a 1 KiB region is guarded by a semaphore. | el71 | `flash_intel_erase_step` A12F5140, `flash_intel_program_step` A12F4F34, `flash_program_lock` A0570438 | high for the code; that the stepped form is the one in use follows from fact 29 |
| 29 | A second, blocking form masks interrupts and suspends the operation as soon as one is pending. Traces show no suspend command ([nor-flash.md](nor-flash.md) facts 11 and 33), so it isn't used in normal running. | el71, s75 | `flash_chip_erase_step` A8FAA454, `flash_intel_buffer_program` A12F4B28 | high |
| 30 | Nothing found holds flash writes back while music plays. | el71 | no reference from the file system's task to the sound player among the functions read | low: absence only |
| 31 | **GSM:** the frame HISR goes before the sound HISR; both go before all tasks. The DSP runs both; nothing in the player reacts to layer 1. | el71 | facts 13, 14 | high for the order |

## How long the sound survives

| What stands still | Stock | FW89 before 2026-12-26, PCM ring path | the same, direct output |
|---|---|---|---|
| Interrupts off | 1 prepared block plus what the DSP holds: 7 ms + about 29 ms (audio fact 41, measured in mono; the stereo time is inferred) | the same | the same, but each block takes two interrupts (request, then the DSP's answer) |
| The task that feeds the interrupt | **232 to 464 ms** (rest of the current buffer and the next) | **about 29 ms** (4 blocks of 640 words) | **about 25 ms** (DSP FIFO, 1,088 frames) |
| The decoder, feeder still running | not separate: worker 2 does both | about 2.18 s | about 2 s of queued granules, at most 384 KiB |
| The card | 0.7 to 0.93 s of PCM plus the rest of a 16 KiB block | 14 s at 128 kbit/s, 5.6 s at 320, plus the ring | the same |

For FW89's rows the time the DSP holds itself (about 29 ms) comes on top in both paths. Because of the
second row FW89 now keeps 232 ms ready for the interrupt at 44.1 kHz, and direct output is left to
Bluetooth ([../audiod.md](../audiod.md#the-outputs-queue)).

## FW89 beside it, before 2026-12-26

From [../audiod.md](../audiod.md), [../mp3-dsp.md](../mp3-dsp.md), `services/audiod/src` and
`platform/dsp/pcm.c`.

| Point | Stock | FW89 | FW89 is |
|---|---|---|---|
| PCM ready for the interrupt | 232–464 ms | 29 ms (`RING` 4), or 25 ms in the DSP's FIFO | **worse, 8 to 19 times** |
| Work needed for each block | none in a task | direct output: one job each 13 ms, about ten DSP transfers, each waited for by the output thread | **worse** |
| Decoded or decodable sound behind it | 0.93 s | about 2 s | better |
| File read-ahead | none for local files; 16 KiB blocks | 224 KiB ahead, 8 KiB requests, own thread | better |
| Start level | 464 ms | 200 ms decoded, 4 blocks or a nearly full FIFO at the DSP | worse for the first moments only |
| Empty buffer | flag 8 left clear, goes on at once | a block of silence, goes on at once | equal |
| Priorities | decoder below the UI, feeder above it | output 180, reader 170, decoder 160 (80 with over 300 ms ready), UI 100; above the output only input and charger 200, pager 210, power 215, watchdog 220 | better on paper; needed, because the buffer is short |
| Priority inversion | not examined | NuttX's priority inheritance is off, so the output thread can wait on a lock a lower thread holds | possible risk |
| Interrupt nesting | GSM HISR before sound HISR | handlers don't nest; one handler delays the next | equal within the DSP's 29 ms |
| CPU | no request for music | 208 MHz by default (a setting can cap it) | better |
| Flash erase | stepped, other partitions readable | the same, interrupts masked for the command sequence only | equal |
| Packet channel during music | the player isn't affected by it | direct output leaves for the ring path with a gap of about 31 ms | **worse** |
| Layer 1 IDLE command | not examined | the route is stopped and opened again | possible gap |
| Seek, pause, headset plug | full stop and start | the same | equal |
| Change of track | not traced | gapless at the same rate | equal or better |

Since then: PCM for the interrupt 232 ms (rows 1 and 2), the packet channel's gap gone with direct
output on the phone's own outputs, every gap counted and logged (`audiod: local`).

## Not established

- What is heard on the owner's phones, and whether FW89's gaps there are FIFO shortages at all.
- What the DSP plays while flag 8 stays clear (repeat or silence).
- How many blocks the DSP holds in stereo.
- The stock's CPU level and its idle and sleep modes during music; only the absence of a clock
  client is known.
- The stock's behaviour at a change of track, and with a slow or failing card.
- The S75's ring size, cache and refill: only its priorities were read.
- None of this was timed on a phone or in the emulator; all durations are computed from sizes.
