# The stock's text input (EL71 v45, S75 v40)

What the keys of the Siemens x75 editor do. The facts were measured by pressing keys on the EL71 v45
and S75 v40 stocks in pmb887x-emu and reading the text and the mode icon, and traced in the EL71 v45
code (Ghidra `/EL71`; the addresses are below). The two stocks agree wherever both were tried, except
in the symbol table's layout. FW89 gives the same results for the same keys (D139);
[README.md](README.md#multi-tap-editor) describes its editor and lists the differences.

## Case

| Mode | Meaning |
|---|---|
| `abc` | small letters |
| `Abc` | a capital for the next letter only, then `abc`. It comes by itself at the start of a sentence, and `#` asks for it anywhere, also inside a word |
| `ABC` | capitals until the mode is changed |
| `123` | digits |

- After a change of the text, `abc` and `Abc` are worked out again: `Abc` at the start of the text,
  after blanks alone, after `. ! ? :` and at least one blank, and right after `¿` or `¡`; else `abc`.
  A cursor move doesn't work it out again.
- In a contact's name every word gets its capital: `Abc` at the start and straight after a line break or
  one of the characters `0x20`-`0x2F` but the apostrophe, and `0x3A`-`0x3F` (flag `0x800` of the field,
  set by `ABEdit_AddFieldControl`, `0xa07d16ce`; `WS_IsWordSeparator`).
- An `Abc` asked for with `#` waits over a space and a cursor move.
- `#` in `abc` straight after a capital gives `ABC`, not `Abc`: `Abc`, a letter, `#` is the way to
  the lock.

## The # key

A short `#` commits a letter being chosen and steps on. Without a T9 dictionary: `abc`, `Abc`, `123`,
`abc`… With one, a run of `#` goes through the rest of the method it starts in, then the other method,
then `123`; from `123` on it is `abc`, `Abc`, `T9abc`, `T9Abc`, `123`. `ABC` goes to `abc`.

| Start | The next presses |
|---|---|
| `abc` | Abc, T9abc, T9Abc, 123, abc |
| `T9abc` | T9Abc, abc, Abc, 123, abc, Abc, T9abc |
| `T9Abc` | abc, Abc, 123, abc, Abc, T9abc, T9Abc, 123 |
| `123` | abc, Abc, T9abc, T9Abc, 123 |

These runs are from the message editor. Once, in a contact's name in Russian, right after the held
`#` list, a run went from `Абв` straight to the T9 modes and from `123` to T9 first. `T9ABC` was not
stepped on from. In an open T9 word `#` changes the case of its next letter and leaves it open. The
method last used, T9 or not, is where later editors start.

<a id="entry-modes"></a>**Entry modes.** A held `#` lists `abc`, `Abc`, `ABC`, `T9abc`, `T9Abc`,
`T9ABC`, `123` (without a dictionary, no T9 ones), with the cursor on the current one. The keys
`1`–`7` choose directly.

## Other keys

| Key | Short | Held |
|---|---|---|
| `2`–`9` | letters; one is taken 0.8 s after the key is let go | the digit |
| `1` | space, newline, `1` | `1` |
| `0` | `.,?!'"0+-()@/:_` | `0` |
| `*` | the symbol table; `*` again closes it | Options: mark text, copy, insert, *Input language* (*Automatic* and the languages) |
| Right softkey | the character before the cursor | the word before it, with the blank in front of it |
| Left, Right | one character | one word |

A held Clear, Left or Right does only the held action, and repeats it after more than a second.

At the end of the text, after a space, Right and Down do nothing on both stocks.

**Symbol table.** The cursor starts on `.` (EL71) or `*` (S75). `↵` is a newline. Down onto a short
last row goes to its last symbol.

- EL71, nine columns: `↵_!?@,'"¤`, `();:.-+&%`, `*=<>/€£$¥`, `[]{}\~^¿¡`, `§#|ΓΔΘΛΞΠ`, `ΣΦΨΩ`.
- S75, eight columns: `↵¿¡_;.,?`, `!+-"':*/`, `()¤¥$£€@`, `\&#[]{}%`, `~<=>|^§Γ`, `ΔΘΛΞΠΣΦΨ`, `Ω`.

## T9

- One press per letter. The left softkey shows the next word. After the last one comes a blank of the
  word's length, then the first again.
- Keys without a word: the first key that fails is kept as a blank and more letters are ignored.
- While the blank shows, the right softkey is *Spell*: a field "Please spell word:" of up to 32
  characters, whose text replaces the word. Cancel returns to the first word. Leaving the blank in any
  other way removes it.
- Clear takes the last key back.
- `1` ends the word with a space; a quick second `1` makes that a newline.
- `0` keeps the word open and adds a mark, `Good.`, which the next keys settle: `55` gives `Good'll`,
  `843` gives `Good.the`. A quick second `0` ends the word and goes on through key 0's characters (`,`).
- A held digit takes back the letter its press added, ends the word and adds the digit: `if5`.
- Left in an open word ends it and goes to its start; Right ends it. Otherwise they move one character,
  but a known word that the cursor reaches the end of (Left) or stands in front of (Right) opens again,
  so it can be changed or shortened. Words the dictionary lacks are passed character by character.
- A capital belongs to its place in the word and stays for every candidate.

- The texts of a saved contact's name, company and address go to the user dictionary, each field of up to
  32 characters in one piece (`ABEdit_StoreTextField`, `0xa07d3f3e`; `T9_StoreUserWord`, `0xa0957be8`).

## Code (EL71 v45)

| Function | Address |
|---|---|
| `EditCtrl_HandleModeKey` (`#` and `*`, short and held) | `0xa0a1ea4e` |
| `EditCtrl_GetNextInputMode` (the `#` cycle) | `0xa0a1e6cc` |
| `EditCtrl_CalcAutoCaseMode`, `EditCtrl_UpdateCaseMode` | `0xa0a1d5f4`, `0xa0a1df44` |
| `EditMultitap_OnKey`, `EditDigitMode_OnKey` | `0xa0af8fbe`, `0xa0af9226` |
| `EditT9_OnKey`, `EditT9_HandleTextKey` | `0xa0afa54c`, `0xa0afa1ee` |
| `EditT9_NextCandidate`, `EditT9_EndWord` | `0xa0afa154`, `0xa0af9e92` |
| `EditT9_MoveCursorLeft`, `EditT9_MoveCursorRight`, `EditT9_LoadWordAtCursor` | `0xa0afa482`, `0xa0afa4f0`, `0xa0afa412` |
| `EditGui_InputMethodList_OnKey` (the entry modes) | `0xa0a24fde` |
| `EditGui_CreateSpellDialog` | `0xa0a2362e` |
| `EditGui_SymbolTable_OnKey`, `EditSymbols_GetDefaultIndex` | `0xa0a25130`, `0xa0af81da` |
| `EditField_DeletePreviousWord` | `0xa0afcf56` |

## Not found

- How the code's `#` cycle leads to the runs measured in the message editor: read alone, it gives the
  order seen once in the contact's name.
- Which marks and endings T9 has after `0` beyond those above, and all of them in Russian.
- *Spell* on a phone: in the code it stores the word in the user dictionary (A0A249DA, A0957BE8).
- Whether the stock ever offers a next word: FW89's are its own, on keys that are free there (above),
  and so is where it offers them ([README.md](README.md#predictive-text-t9)).
