# The stock's alarm clock and clock settings

## Summary

The stock's alarm clock has one alarm with weekdays. The RTC's alarm ([rtc.md](rtc.md), facts 25-27)
is armed for it all the time, so it also starts a phone that is off. Such a start is not a normal
one: the phone only rings ("alarm mode", mode 4), and the user then decides whether it stays on. The
counter holds UTC. The time zone is a region with its own summer time rules, so the clock and the
alarms move by themselves when summer time begins and ends. What FW89 does with all this is in
[../ui/README.md](../ui/README.md#alarm).

Addresses are of the EL71 v45 (Ghidra /EL71). `tools/re/locate.py` finds the same code in the S75 v40
and S68 v52 (fact 21).

## Facts

### The clock and the RTC's alarm

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **`CNT` is UTC.** The calendar service (RTCAL) keeps the RTC's time as it is and adds the zone's shift for every reader of the local time. (The swilib names of the two conversions are swapped: A08D8B72 subtracts the shift, A08D885E adds it.) The network's time is stored as UTC too. | el71 | A08D8822, A08D8B72, A08D885E, A09413F4 | from stock code |
| 2 | RTCAL's entries are **EEFULL block 5039**, 56 bytes, all times in UTC: 8 bytes each, for an appointment at +0x04, **the alarm clock at +0x0C**, type 8 at +0x14 and the automatic switch-off at +0x1C. +0x34 is a mask of what the armed alarm is for. An entry is day, month, year (16 bits, little endian), hour, minute, second, flags. | el71, s75, s68 | A08D742E (pack), A08D74C6 (unpack); six dumps read with `sieeeprom` | from stock code |
| 3 | An entry's flag 0x08 means that it is on; 0x10 and 0x20 are the kind of repeat. All six dumps have their alarm off (flags 0x00 or 0x10), so the flag of one that is on was not seen in data. | el71 | A08D742E, A08D74C6, A08D73A6 | from stock code |
| 4 | **Arming** (RTCAL_InitAlarm): the earliest entry in the future, of the appointment, the alarm clock and, with its argument 1, the automatic switch-off, goes into the RTC; without one the alarm is disabled. It runs after every change of an alarm, the date, the time or the zone. At a switch-off it runs once more without the automatic switch-off. | el71 | A08D754C; A08D7840 from A08D4C72 | from stock code |
| 5 | **When it fires** the entry must be within one minute of now; else nothing rings and the next one is armed. | el71 | A08D827C, A08D80D4, A08D8070 | from stock code |
| 6 | A new time zone moves the entries of the alarm clock and the automatic switch-off by the difference: they stay at their local time. | el71 | A08D8374 | from stock code |
| 7 | A stock that starts and finds an alarm armed that it did not set replaces or disables it (fact 4). If that alarm started the phone, nothing is due (fact 5) and the phone goes off again. | el71 | A04B0374, A08D754C, A08D8070 | from stock code (inferred for a foreign alarm) |

### The alarm clock

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 8 | **Settings** are a text file on the stock's volume FFS_1, `/system/alarmclock.pd` (default `Default/PD/alarmclock.pd` on the configuration volume). Each line is a number, `:T:`, the name, `=` and the value, ended by CR LF: `alarm_active` 0, `alarm_time` 43200 (seconds of the local day), `days_in_use` (seven digits, Monday first), `snooze_time` 540 seconds, `auto_snooze` 0. EL71, S75 and S68 have the same defaults. | el71, s75, s68 | A0673F18; the default files | from stock code |
| 9 | **State** is EEFULL block 5164, 12 bytes, flags at +4: 1 active, 2 missed, 4 snoozed, 8 and 0x10 first and second automatic snooze, 0x20 has rung. | el71 | A05C6C3C, A06739E4 | from stock code |
| 10 | **It rings for 60 s**, with the light on. | el71 | A0710CB4 | from stock code |
| 11 | **Unanswered:** with `auto_snooze` it returns after the snooze time, twice at most. Else, and after that, it counts as missed; the next start in normal mode shows it in the list of events. | el71 | A06739E4 | from stock code |
| 12 | **Snooze** is now plus `snooze_time`, and it is armed in the RTC as well: a phone switched off meanwhile starts for it. | el71 | A05C6D88 | from stock code |
| 13 | **Keys:** the right softkey "Off" and END stop it. Every other key that has a UI code snoozes when it is pressed; the volume keys are among them (keypad codes 0x0D and 0x0E, UI codes 0x0F and 0x0E). | el71 | A0710C20, softkeys A0878620, code table A0C5F56C | from stock code |
| 14 | A hook in front of that takes four codes, 0x27, 0x2D, 0x2E and 0x3A: released after a short press they snooze, held they stop. **The keypad's matrix gives none of the four** (table A08088DC), so which keys they are is open. | el71 | A0673E08 | from stock code |
| 15 | During a call (any but a data call) it snoozes at once, with one short tone. The alarm asks for sound 0x0D, a reminder for 0x0E; both are tone 5 of [srt.md](srt.md)'s call tones, 860 Hz for 210 ms. | el71 | A07109B4, `AlarmClock_PlayMelody` A0710B70, `OrgReminder_ShowAlert` A08FE400 with A09A3CE0; table A0219270, stream A02167D4 | from stock code |

### Started by the alarm

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 16 | **Alarm mode.** At a start the RTC's alarm is looked at before the power key and the charger, and without a check of the battery. In mode 4 only the sound and the ring window run: no PIN question, no radio. | el71 | A0548AB4, A05AB836, A05AB4DC | from stock code |
| 17 | **Afterwards:** the right softkey "Off" asks "Start up phone?" for 60 s; Yes starts it normally, No or no answer switches it off. **END starts it normally without a question.** Snoozed or unanswered, it goes off, with the RTC armed for the snooze or the next alarm. | el71 | A0673BAC (END: A0673D20), A06739E4, text 0x1B82 | from stock code |
| 18 | The normal start then needs more than 3200 mV; below that the phone charges if there is a charger, else it goes off. With a charger in, alarm mode ends in charge-only mode, not in a switch-off. | el71 | A0548AB4, A01A2FDC | from stock code |
| 19 | **Charge-only mode rings too**, with the same question and the same END; afterwards it shows the charging again. | el71 | A0673BAC, A06739E4 (state A8E36F58) | from stock code |
| 20 | The END key's menu has "switch off with silent alarms": the alarm still starts the phone, but sound, vibration and light effects are blocked until the next normal start. | el71 | A070FAB0, A0634670, A066D4DE | from stock code |

### Other phones

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 21 | Of the EL71's halfwords the S75 and S68 have: packing and unpacking an entry all, `rtc_alarm_set` 141 of 152, started-by-alarm 92 of 98, loading the settings 440 of 500, the ring window's keys 48 and 50 of 50, the zone's shift 59 of 62. The mode decision is the EL71's on the S68 (238 of 246), 83 of 246 on the S75, whose version was not read. | s75, s68 | S75 A08FBAE2, A025ECB0, A0302108, A034612C, A08FCEA6, A02314F8; S68 A07A2B9E, A022B610, A02D82C0, A0330584, A07A3F62, A01FB554 | from stock code |

### Time zone and summer time

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 22 | **Clock settings are EEFULL block 5353**, 10 bytes: byte 3 is the region (0 to 0x55; 0x56 a shift set by hand; larger values count as 0x21, GMT), the signed byte 6 the shift by hand in quarter hours. Dumps: EL71 0x27, S75 0x2D, S68 0x27. | el71, s75, s68 | RAM A8DA7FE4; dumps read with `sieeeprom` | from stock code |
| 23 | **86 regions** at A0C2A290, 0x21C bytes each: name, offset in standard and in summer time (minutes), the state at the start and the UTC times of the changes from 2003 to 2067. The rules are those of 2003, so many are wrong today (USA, Russia, Brazil and others). | el71 | A0C2A290 | from stock code |
| 24 | The shift for a UTC time comes from that table. In the hour that is skipped or repeated the stock's local-to-UTC conversion isn't consistent: in Europe a skipped time moves forward and a repeated one is the second; west of Greenwich it differs. | el71 | A08D8952 | from stock code |
| 25 | **Network time** sets the clock (when automatic time is on). The network's zone and its summer time are stored and told to listeners; the region is not changed. | el71 | A09413F4 | from stock code |

## Between the stock and FW89

FW89 only reads what the stock keeps, and only at its own first start.

| What | From the stock to FW89 | From FW89 to the stock |
|---|---|---|
| The alarm, its days, snooze time and `auto_snooze` | Taken over from `/cache/system/alarmclock.pd` (fact 8) as the first alarm while FW89 has no list of its own. An alarm that is off is taken over too, unless it is the factory's | Not possible: the stock has one alarm, and FW89 leaves its files alone. The stock rings what it had before |
| Its tone and volume | Not taken over: FW89 rings with the *Alarm* tone of its sound settings | - |
| A snooze that is pending, a missed alarm (fact 9) | Not taken over: they are minutes old at best | - |
| Region, or the shift by hand | Taken over from EEFULL 5353 (fact 22) while FW89 has no settings. A region with summer time becomes FW89's region with the same rule, where there is one place for it; the others become the stock's offset without summer time. Region 0 counts as never set | Not possible: FW89 doesn't write this block. The stock keeps its own region |
| The clock | The same: both keep UTC in the RTC (fact 1) | The same |
| The RTC's alarm | One the stock left is replaced by FW89's next one, or disabled. When it starts the phone, FW89 rings if the alarm it took over is due, else the phone goes off again | The register is as the stock leaves it: armed for a time, or disabled. A mark that FW89 keeps there while no alarm is armed only tells the stock that the clock is set ([rtc.md](rtc.md), fact 28). The stock replaces it with its own at its start (fact 7); if FW89's starts a phone with the stock on it, that goes off again without ringing |

After *Erase drives* the stock's alarm file is gone, so only the region can be taken over. RAM boots
read both as well.

Code: `ui/sdk/stock_clock.c`, `platform/rtc/stock_zone.c`. Tests: `test/host/ui/test_stock_clock.c`,
`test_alarm_restart.c`, `test/host/platform/test_stock_zone.c`.

## Open questions

- Which keys give the four codes of fact 14.
- The flags of an alarm that is on, seen in a dump (fact 3).
