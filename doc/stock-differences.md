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
| Emergency number with the keypad locked | Only a held `#` does something. The keypad has to be unlocked first | A digit that can begin an emergency number opens a number entry over the lock (A066BC46, A066B644) |
| Emergency call before the PIN | Refused while the SIM waits for its PIN or is blocked | Allowed (A09C19E2) |
| Automatic keypad lock | Off until the user sets a time | On, after 60 s (A066AD50) |
| Moving the slider while an alarm rings | Doesn't touch the alarm | Closing stops it, opening silences it and unlocks (A0673BAC) |
| Bluetooth visibility | Lasts until the user hides the phone | Ends after 5 minutes (A05B1FEC) |
| An unknown Bluetooth device while hidden | The user is asked | Rejected without a word (A091E73E) |
| A Bluetooth link without a channel | Stays until one side ends it, and keeps others out meanwhile | Dropped after 5 s (A08C9A46) |
| Hidden and system folders on the card | Files shows them | Left out (A069AB78) |
| `platformRequest` of a MIDlet | Always fails | Opens the browser, starts a call and more, after a question (A0B8AAF0) |
| Camera settings | Resolution, quality and format | Also zoom, exposure, white balance and effects (A051B1CC) |

## Not worth implementing

| What | FW89 | Stock | Why not |
|---|---|---|---|
| Asking the SIM every 27 s whether it is still there | Notices a dead card when it next needs it, then tries again after 5 s and every 60 s | A STATUS command every 27 s; one wrong answer means "removed" (A0CCABE6, A0CCADB2) | The card can't be taken out without the battery. Each question costs a little power, and a card that misses one answer would lose the network for nothing ([hw/sim.md](hw/sim.md), "Lost answer bytes") |
| Codes for call forwarding, barring, waiting and number hiding | Sent as USSD, as typed. Networks that don't take them that way refuse them | Turned into the supplementary service operations (A092FDC6, A09B66C0) | Much code for codes that few people type. Codes that carry a PIN or PUK are never sent |
| Attributes that a PC sets over OBEX (read-only, hidden, system) | Refused with an error | Stored | FW89's file systems have no place for these marks, and saying "done" would be false ([obex.md](obex.md)) |

## Safer than the stock

| What | FW89 | Stock |
|---|---|---|
| Summer time rules | Today's, from the IANA database, for 83 regions | Those of 2003 for 86 regions, wrong today in the USA, Russia, Brazil and others ([hw/alarm-stock.md](hw/alarm-stock.md), fact 23) |
| An alarm in the hour that summer time repeats | Rings the first time | Differs by region (fact 24 there) |
| An alarm in a phone that is off, with an empty battery | The phone goes off again without a sound | It rings; only the normal start checks the battery (A0548AB4) |
| A cable that fits no known code, with a PC's power on it | USB starts after 2 s | Nothing happens. A phone with a worn connector would have no USB ([usb.md](usb.md)) |
| The first USB connection fails | Tried once more | Not tried again, until a phone shows that FW89 doesn't need it either |
