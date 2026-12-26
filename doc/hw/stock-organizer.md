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

## Reminders of appointments and birthdays

| # | Fact | Source | Status |
|---|---|---|---|
| 5 | The next reminder is an entry of the calendar service's RTC alarms ([alarm-stock.md](alarm-stock.md), facts 2 and 4), so it wakes the phone and also **starts one that is off**. | `RTCAL_InitAlarm` A08D754C, `RTCAL_OnAlarmElapsed` A08D827C | read |
| 6 | **A phone that is off** waits for the organizer's data, up to 99 short steps, and shows the reminder. When its window closes, the phone goes off again, or back to charging, without the alarm clock's question. | `CSMROOT_HandleMessage` A05AB4DC (0x6D14, 0x6400) | read |
| 7 | In a phone that is on it comes over the idle screen. The keypad is unlocked for it and locked afterwards. | `IdleScreen_HandleAlarmEvent` A066DCF0, event 1 | read |
| 8 | **It shows for 45 s**, then all that are due are dismissed. | `OrgAlarmGui_Show` A09A2BB0, A09A4594, `OrgReminder_OnMenuCommand` A08FE4C6 (3) | read |
| 9 | **Snooze** offers 5, 15, 60, 720 and 1440 minutes. 5 is chosen at first; for a single birthday 1440. | `OrgReminderMenu_onKey` A09ABAEA, `OrgReminder_OnMenuCommand` (0) | read |
| 10 | During a voice call it only beeps, and is dismissed. | `OrgReminder_ShowAlert` A08FE400 | read |
| 11 | Its sound is a fixed one, played as an event, not the alarm clock's. | `OrgAlarm_PlayReminderSound` A09A45A6 | read |
| 12 | A new appointment has a reminder 15 minutes before it. The time may be up to 99 minutes, hours, days or weeks. | `Organizer_InitEntryDefaults` A08FBCB4, `Organizer_SetReminderOffset` A08FC118 | read; that it is switched on at first is inferred |
| 13 | **A contact has a birthday**, with a reminder that is off at first, and its time: the one set as default, or 9:00. | `ABEdit_AddBirthdayControls` A07D1B9A, `ABEdit_AddReminderControls` A07D1A0A, `OrgEdit_AddReminderTimeFields` A07D1922 | read |
| 14 | The birthday reminder shows the age and offers a call, an SMS, an MMS and an e-mail. The calendar shows birthdays when it is set to. | `OrgAlarmGui_FillTexts` A09A3762, `OrgAlarmGui_BirthdayMenuOnKey` A09A2946, `Organizer_GetShowBirthdays` A08BEF52 | read; the calendar by name |

FW89 differs in 8 (it tells of a missed one), 10 (it snoozes instead) and 11 (the alarm's tone, at the
profile's volume), and has neither the actions of 14 nor the free times of 12
([../ui/README.md](../ui/README.md#reminders)).
