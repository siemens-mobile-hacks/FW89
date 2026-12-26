# The stock's ringtone switch and organizer (EL71 v45)

What FW89 follows in its idle screen, Calendar and Contacts. Facts from the EL71 v45 code (Ghidra
`/EL71`); "read" means the function was read, "name" that only its name in the project says so.

## All ringtones off (held `*`)

| # | Fact | Source | Status |
|---|---|---|---|
| 1 | The factory settings give a held `*` on the idle screen the function `NAT_TONES_ON_OFF` (`FAK_KEY_STAR`); it is also a menu entry (`MenuAct_TONES_ON_OFF`). | A0671EB8, A06F6642 | read |
| 2 | Without a call it turns a flag in RAM and shows a popup (texts 0x27E and 0x27F, the latter "All ringtones switched off."). During a call it mutes the microphone instead. | `CallUI_ToggleRingtonesOrMicMute` A070FA60 | read |
| 3 | The flag makes melodies and tones silent, key tones included; the profile and its vibration aren't touched. | `Ringtones_SetState` A059B8A4, `PlayMelody_GetVolume` A059AC80; callers `SoundAE_PlayMelody`, `SoundAE_PlayKeySound`, `PlayInfoTone`, `Countdown_PlaySound` | read; the callers by name |
| 4 | Choosing a profile switches the ringtones on again. The flag is set at the sound's start, so it isn't kept over a restart. | `ProfileUI_ActivateProfile` A06FFC54, `Audio_InitAll` A0501E30 | read; the start by its caller |
