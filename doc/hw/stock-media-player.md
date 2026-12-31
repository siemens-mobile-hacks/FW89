# The stock's media player keys

What the stock's music keys and its player's `#` do, as a model for [FW89's](../ui/README.md#player).

Inputs: the EL71v45's code (Ghidra, project EL71) and emulator runs of S75v40 and EL71v45 on
2026-12-30 with songs on the card. Nothing here was tried on a phone. "Seen" is what a run showed,
"code" what the functions below do.

## The player runs beside the UI

A process of its own, `MediaProc_Main` (EL71v45 0xA06A3680), owns the player's applications. It
registers its keys with `MediaProc_RegisterKey` (0xA06A3410), takes them in `MediaProc_HandleKeyEvent`
(0xA06A3780) and moves the player to the background and back (`MediaProc_MoveToBackground`
0xA06A1468, `MediaProc_NotifyForeground` 0xA06A1188). It saves the last list, song and volume
(`MediaProc_SaveActiveState` 0xA073836C), so that a key can go on with them after a restart
(`MediaProc_LaunchLastPlayback` 0xA06A23A0).

## The music key

`MediaProc_ToggleApplication` (0xA06A1760), code:

| Where the player is | What the key does |
|---|---|
| In the background | Brings it to the front |
| In front, the player or its library | Hides it; what was there before is in front again |
| Open, but covered by another application | Raises it |
| Not running | Opens the library |

Seen on the S75: the key shows the player exactly as it was left, in the list or the single-song
view, and hides it again from either. Playback goes on. With nothing played yet it opens the library.

## Play/pause

`MediaProc_HandlePlayPauseKey` (0xA06A2720): with a player it plays or pauses; without one it launches
the last playback. Seen on both phones: from the idle screen the first press opens the player with the
last song playing, the next ones pause and resume.

## In the player

Seen on the S75: `#` switches between the list of songs and the single-song view. Its options: Play or
Pause, Play mode, Send…, To contact, Set as…, Add to playlist, Attributes, Delete, Show animation,
Open…, New…, Play on, To background, Help.
