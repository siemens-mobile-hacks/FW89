# How a stock-firmware patch plays music to a Bluetooth headset

## Scope

The stock EL71 can't play music to a stereo headset (A2DP). A third-party patch for EL71v45 adds
that. This file says how the patch works and what FW89's own sender
([bluetooth.md](bluetooth.md), [../bluetooth.md](../bluetooth.md)) can learn from it.

The patch has no licence. **Nothing here is its code or data, and none may be copied into FW89.**
Its encoder is BlueZ's `libsbc` (LGPL), another reason not to take anything. The patch files and the
patched flash aren't in the repository.

There are two patches, called here:

- **A2DP patch** (version 0.5): the engine, 33,644 bytes in all, code at A1A60000–A1A6834F.
- **MTU patch**: 172 bytes that raise the stock's L2CAP and buffer sizes. Its author made it for PAN
  and calls it experimental.

Both matched the EL71v45 dump on every old byte. The E71v45 versions weren't examined.

**Status** in the tables:

- *code*: read in the patch or the stock (Ghidra program `/EL71`)
- *emulator*: seen in pmb887x-emu with a virtual headset
- *counted*: instructions counted in a CPU emulator, without cache misses or flash wait states
- *calculated*: arithmetic from the other facts
- *guess*: not proven

Nothing was tried on a phone. How well the patch plays on a real one isn't known.

## Sound from the player

| # | Fact | Status |
|---|---|---|
| 1 | The patch hooks the two places where the stock hands sound to the DSP: a decoded PCM frame (A06E4840) and a block of ADPCM (A06DF4DA). It decodes the ADPCM itself. It takes one source at a time. | code |
| 2 | While it streams, the DSP gets zeros, so the loudspeaker is silent. The audio route isn't changed. In the emulator the phone's sound output went to exact silence. | code, emulator |
| 3 | The sound goes into a ring of 32,768 stereo samples: **743 ms at 44.1 kHz**. The player's volume (0–15) is applied on the way in. | code |
| 4 | While the ring holds less than 300 ms, the hook asks the player for the next frame early. The stock's decoder so runs ahead of the DSP's clock until the ring is filled. | code |
| 5 | Sending starts with silence until the ring holds 300 ms. Above 600 ms it drops sound down to 300 ms. An empty ring gives silence. | code |
| 6 | A linear-interpolation resampler always runs, also when both rates are equal. It moves the rate by up to ±0.5 % to keep the ring's level, because the player's clock and the sender's clock differ. | code |

## SBC

| # | Fact | Status |
|---|---|---|
| 7 | All encoding runs on the ARM, in ARM mode. The DSP does none of it. | code |
| 8 | The code runs from flash. No copy to RAM was found; RAM holds only state and buffers. | code |
| 9 | Preferred format: 44.1 kHz, joint stereo, 16 blocks, 8 subbands, loudness allocation, **bitpool 35**. The sink's limits apply, up to 53. The emulator run used exactly this with the MTU patch. | code, emulator |
| 10 | The bitpool doesn't change while playing. | code |
| 11 | An optional text file on the card, `a2dp.txt`, sets the headset's address, the bitpool, and joint stereo or mono. | code, emulator |

Instructions for one stereo SBC frame (128 samples), with a noisy stereo signal at 44.1 kHz:

| Encoder | Bitpool 35 | Bitpool 47 | Bitpool 53 |
|---|---:|---:|---:|
| Patch, with its resampler | 45,000 (15.5 MIPS) | 45,700 (15.8) | 46,100 (15.9) |
| FW89, all on the ARM | 32,600 (11.2) | 33,700 (11.6) | 34,400 (11.9) |
| FW89, analysis on the DSP | 12,800 (4.4) | 13,900 (4.8) | 14,600 (5.0) |

In the patch at bitpool 35, the analysis filter takes 21,000, the resampler 10,700, joint stereo
and scale factors 5,500, packing 4,700 and bit allocation 1,200. The patch's copy into the ring,
and FW89's queue, HCI and UART work, aren't counted.

## Packets and queues

| # | Fact | Status |
|---|---|---|
| 12 | A media packet takes as many SBC frames as fit the L2CAP MTU, at most 15. | code |
| 13 | The patch asks the stock for a sending MTU of 672 and falls back to 48 if that fails. | code |
| 14 | **Without the MTU patch the stock allows at most 335**, checked at A0920714. The stream then ran with MTU 48: one frame a packet, 48 bytes, 32 kHz, bitpool 11, 250 packets/s. | code, emulator |
| 15 | With the MTU patch the MTU was 672: 7 frames a packet, 594 bytes, 44.1 kHz, bitpool 35, about 49 packets/s. | emulator |
| 16 | HCI packets stay at the controller's 339 bytes, so a 594-byte packet goes as two. | code |
| 17 | The patch sees no HCI credits. It hands a packet to the stock when at least 8 of the stock's 36 sending buffers are free (counter A8DA226E). Up to about 28 HCI packets can wait there. The stock does the flow control. | code |
| 18 | If the stock has no room, the encoded packet is kept and tried again at the next tick. It isn't encoded twice or dropped. | code |

The MTU patch raises these limits to 1696, enlarges the 26 receiving and 36 sending buffers (about
85 KB more RAM), and accepts one more kind of first ACL fragment.

What a larger MTU saves on the air, if every HCI packet goes as one DH5 (339 bytes, five slots) or
less (*calculated*):

| Bitpool | Frame | Frames per 339-byte HCI packet: FW89 today | With MTU 672 | Fewer HCI packets |
|---:|---:|---:|---:|---:|
| 35 | 83 bytes | 3 | 3.5 | 14 % |
| 47 | 107 bytes | 3 | 3 | none |
| 53 | 119 bytes | 2 | 2.5 | 20 % |

## Timing

| # | Fact | Status |
|---|---|---|
| 19 | A 4.615 ms timer drives the sender. Its clock is the stock's GSM frame counter. | code |
| 20 | **It keeps 250 ms more sound sent than has been played.** The first 250 ms go out as fast as the link takes them, then packets follow real time. The headset's buffer so covers a stall. | code, emulator |
| 21 | Without the MTU patch, the lead at the headset was 242 to 259 ms at 12 moments spread over 36 s. Between them were pauses of 232, 298 and 1377 ms on a busy host. After each, a burst brought the lead back; the lead covered the first one fully (32 ms were left). After the longest pause 66 packets (264 ms) were missing, sequence numbers included. The patch or the virtual link may have lost them. | emulator |
| 22 | With the MTU patch, no packet was missing in 40 s. The lead was 231 to 256 ms for 6 s and then fell, as the emulator ran slower than real time. By the phone's own clock the speed was right: 37.1 s of sound in 36.6 s. | emulator |
| 23 | When it falls more than 400 ms behind real time, it skips that sound and moves the RTP timestamp with it. It doesn't try to catch up. | code |
| 24 | It sends at most 16 packets a tick. | code |
| 25 | About 2 s after the last sound it ends the stream. In the emulator, a pause closed the stream and the connection. | code, emulator |

## Task and radio

| # | Fact | Status |
|---|---|---|
| 26 | The engine has its own task at priority 0x58, where lower is more urgent. The stock's Bluetooth stack (0x40) and file system (0x50) come before it, the user interface (0x5B, 0x64) after it. | code |
| 27 | It calls nothing for controller sleep, sniff, link policy, role, packet types, flush timeout or the CPU clock. All that stays as in the stock. | code |
| 28 | The stock connects with packet types 0xCC18, allows a role switch, and sets link policy 0x000F (all modes allowed). FW89 uses the same packet types and also allows the switch. No sniff request was seen. | emulator |
| 29 | The stock lets the controller sleep while music plays: about 41 wake-ups a second, near one for each HCI packet. FW89 keeps it awake during audio. | emulator |
| 30 | It has no AVRCP: no headset buttons and no headset volume. No AAC. The headset only ever saw connections to the AVDTP service. | code, emulator |

## What this means for FW89

- **Nothing to take from the encoder.** FW89 needs 3.5 times fewer instructions with the DSP, and
  1.4 times fewer without it.
- **The lead was the main difference** (fact 20). FW89 gave sound to the sender in real time, with no
  lead, and forgot a delay of more than 100 ms. It now keeps the same 250 ms
  (`services/audiod/src/lead.h`). Unlike the patch it never skips sound after a stall: it fills the
  lead again. A lead bridges short stalls. It doesn't help when the average speed is too low.
- **A larger MTU** can save HCI packets at bitpool 35 and 53, not at FW89's default of 47.
- FW89's sender already has the right place in the priorities: 165 while streaming, above the
  decoder and the user interface.

## Reproducing the results, and what is unverified

- Apply the patches to a copy of an EL71v45 dump. Start it with `emu.py` with `--sdcard`,
  `--bt-socket` and a virtual headset (`tools/emu/bt_peer.py`, `Headset` in
  `test/emu/bt_headset.py`). Put the virtual headset's address in `a2dp.txt` on the card. The
  phone's start-up sound already makes the patch connect; enter the passcode, then play a file in
  the media player.
- In both runs the phone dropped the first connection right after pairing. The next sound connected
  normally. The likely reason is that the start had timed out while the passcode was on the screen
  (*guess*).
- HCI data packets go by DMA and weren't in the register trace. Fact 16 and the use of the 36
  buffers were therefore not seen running.
- Unknown: the cost in real CPU time with cache misses, the behaviour on a real radio link, how
  much sound a given headset buffers, and whether the patch plays without gaps on a phone.
