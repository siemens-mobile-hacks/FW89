# Where FW89 differs from the stock on purpose

FW89 follows the stock firmware wherever a difference has no reason. This page lists the differences that
someone could take for a mistake and that stay all the same, either by a decision of the owner
([D156](decisions.md#d156-the-stocks-behaviour-is-the-default-and-exceptions-are-listed)) or because the change isn't worth its price. The stock's
addresses are those of EL71v45.

Differences that a design decision explains are in [decisions.md](decisions.md); those of a subject are in its
own document.

## Decided by the owner

| What | FW89 | Stock |
|---|---|---|
| Emergency number with the keypad locked | The keypad has to be unlocked first: a held `#`, or END and OK under a closed slider | A digit that can begin an emergency number opens a number entry over the lock (A066BC46, A066B644) |
| Emergency call before the PIN | Refused while the SIM waits for its PIN or is blocked | Allowed (A09C19E2) |
| Automatic keypad lock | Off until the user sets a time | On, after 60 s (A066AD50) |
| Moving the slider while an alarm rings | Doesn't touch the alarm | Closing stops it, opening silences it and unlocks (A0673BAC) |
| Bluetooth visibility | Lasts until the user hides the phone | Ends after 5 minutes (A05B1FEC) |
| An unknown Bluetooth device while hidden | The user is asked | Rejected without a word (A091E73E) |
| A Bluetooth link without a channel | Stays until one side ends it, and keeps others out meanwhile | Dropped after 5 s (A08C9A46) |
| Hidden and system folders on the card | Files shows them | Left out (A069AB78) |
| `platformRequest` of a MIDlet | Always fails | Opens the browser, starts a call and more, after a question (A0B8AAF0) |
| Camera settings | Resolution, quality, format, zoom, exposure and flash | Also white balance and effects (A051B1CC) |

## Waiting for the owner's decision

| What | FW89 | Stock |
|---|---|---|
| Opening the slider while a call rings | Unlocks | Answers it; half-way silences the ring (A0667BB2) |
| Closing the slider in a call | The call goes on | Hangs up, unless the sound goes to an accessory (A05BD6C4) |
| Closing the slider with an app in front | As the setting says, without a question | Asks "Continue?", then goes to the idle screen and locks (A0671CBA) |
| A short END on the idle screen of a closed, unlocked phone | Opens the Phone menu | Locks again (A0671EB8) |
| The first key on a dark, locked phone | Lights the screen; the next one says how to unlock | Says so at once, but doesn't light the screen, except for END |

## Not worth implementing

| What | FW89 | Stock | Why not |
|---|---|---|---|
| Start of a call's idle frame on the E71, S75 and S68, for a neighbour's search | 1948 ticks early, the EL71's value | 1944: 0x4458 − 0x15B0 − 10000 (the table's word at E71v45 A0CA3232, S75v40 A0CCB0FA, S68v52 A0DD1FCA; the EL71v45's is 15AC at A0CAFCC6) | Four ticks are half a bit, and the search window is a frame and 160 bits long. Not tried on a phone |
| Asking the SIM every 27 s whether it is still there | Notices a dead card when it next needs it, then tries again after 5 s and every 60 s | A STATUS command every 27 s; one wrong answer means "removed" (A0CCABE6, A0CCADB2) | The card can't be taken out without the battery. Each question costs a little power, and a card that misses one answer would lose the network for nothing ([hw/sim.md](hw/sim.md), "Lost answer bytes") |
| "Room again" for the network after a full mailbox | Remembered in RAM. After a restart in between only a delete from a full mailbox reports it | Kept on the SIM (EF-SMSS) and reported at the next start (A0E2F144, A0F00A42) | Held messages may only come later. The network also tries by itself |
| Class 2 messages ("for the SIM") | Go to the phone's mailbox like all others | Stored on the SIM only, and refused when it is full (A0E2F490, A0E2F1AC) | The mailbox has more room than 20 slots, and *Copy to SIM* puts a message on the card |
| The SIM's REFRESH of kind 4 (reset) | Refused as beyond the phone's capabilities. Changed files are read again with the kinds 0 to 3 | Detaches, switches the card off and starts it again (A092E138) | A reset needs the PIN again, and cards announce changed files with the other kinds |
| The SIM's REFRESH of kinds 0 to 3 | Answered before the files are read again, all of them for each kind, with a new registration | Answered after the work. Kinds 1 to 3 keep the registration (A092E3B6, A092DE32) | Seconds without service after a rare event, instead of a second way to read the card |
| MODIFY of the network during a call | MODIFY REJECT, the call goes on | No answer, the call goes on (A0E2A7DE) | The network needn't wait for its timer |
| Forbidden networks after a failed read of the SIM's list | Remembered in RAM, not written | Written over the card's list (A0CE83B6) | The card keeps its entries |
| Channels kept for the next start | Up to four networks | The last network (A0E3A59C) | Borders and two operators' areas |
| Codes for call forwarding, barring, waiting and number hiding | Sent as USSD, as typed. Networks that don't take them that way refuse them | Turned into the supplementary service operations (A092FDC6, A09B66C0) | Much code for codes that few people type. Codes that carry a PIN or PUK are never sent |
| The turn-off's record at the start after an update, on SGOLD2 | The PMIC's old reason is recorded once more if it was a fault: the updater restarts the phone and doesn't leave FW89's mark. After every other restart there is none | None after any restart of its own (A04E6084, [hw/watchdog.md](hw/watchdog.md) fact 35) | One line too many in the crash log, after an update only |
| Lights on a nearly empty battery | As bright as set | Without a supply and less than 20 mV above the cut-off, lights above level 20 go down to 20 (A01A9E1C, A01AB0F4, A0520ED8) | It saves a little load in the last minutes; the empty alert follows soon after |
| Attributes that a PC sets over OBEX (read-only, hidden, system) | Refused with an error | Stored | FW89's file systems keep only write protection, and saying "done" would be false ([obex.md](obex.md)) |

## Left out by the owner

Features of the stock that nobody missed so far:

| What | FW89 | Stock |
|---|---|---|
| A long message whose rest doesn't come | Told a minute after its last part, once | Never told (A00ACAF6) |
| A long class 0 message | Shown whole | Each part for itself (A05C171A) |
| Cell broadcast | 8 topics, typed in Messages and kept until the phone is switched off | Topics from the SIM and languages (A092E8FC) |
| Automatic redial | None | 10 tries for causes that pass, 1 for others (A0AA5AF6, A09C1794) |
| Volume of a call on the joystick | Left and Right; Up and Down are the loudspeaker and mute | Up and Down ([keypad.md](hw/keypad.md) fact 29) |
| Sounds in a call: connected, each minute, audible DTMF | None | Settings (A0668A82) |
| Call transfer, private call in a conference | None | Both (A09BDF64, A09BDDCC) |
| AMR speech | FR, HR and EFR | AMR with link adaptation (A0BAD15C-A0BAD904) |
| Backlight times | Off after 30 s, dimmed for the last 5 s | Two steps from a table (A8F58EF8), a slow fade (A093FB3E) |
| Vibration patterns with lights | Plain pulses | Six patterns (A05AF8AC, A06E554E) |
| Modem commands on the cable | None but those that start OBEX | A full set |
| Message, tone and sound profile when an accessory is plugged in | None | All three (A066C910, A066C646) |
| Keys on the idle screen | Fixed | Can be assigned (A06722F4) |

## Safer than the stock

| What | FW89 | Stock |
|---|---|---|
| Summer time rules | Today's, from the IANA database, for 83 regions | Those of 2003 for 86 regions, wrong today in the USA, Russia, Brazil and others ([hw/alarm-stock.md](hw/alarm-stock.md), fact 23) |
| An alarm in the hour that summer time repeats | Rings the first time | Differs by region (fact 24 there) |
| An alarm in a phone that is off, with an empty battery | The phone goes off again without a sound | It rings; only the normal start checks the battery (A0548AB4) |
| A cable that fits no known code, with a PC's power on it | USB starts after 2 s | Nothing happens. A phone with a worn connector would have no USB ([usb.md](usb.md)) |
| The first USB connection fails | Tried once more | Not tried again, until a phone shows that FW89 doesn't need it either |
| The tone after a call that is busy, fails or drops | Where the call was heard, at the ear no louder than the stock's tones in a call | Always the loudspeaker, also with the phone still at the ear ([srt.md](hw/srt.md) facts C5, C6 and C9) |
