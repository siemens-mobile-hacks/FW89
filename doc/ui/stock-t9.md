# The stock T9 editor (EL71 v45, x75 family)

Facts about the predictive editor of the Siemens x75 stock firmware, gathered on 2026-12-19 for
the T9 keys task. They come from the stock's English language pack in the SE89 dump (Ghidra
`/es89/EL71`, read only, nothing saved) and from the public user guides of the S75, SL75 (the
EL71) and CX65. The stock texts are paraphrased here; none is copied. What FW89 does with them is
in [README.md](README.md#predictive-text-t9) and D139.

## Facts

| # | Fact | Where |
|---|---|---|
| 1 | The stock's T9 help says to press each key once per letter and to type to the end of a word before correcting it. | language pack, `0xa15f55cb`, `0xa15f5600` (and a second copy of the help at `0xa15d8144`) |
| 2 | The help's key list: one key, drawn with the private-use glyph U+E418, gives the next matching word; `1` is space; a key drawn with U+E406 is backspace; `0` is punctuation. | `0xa15f569e`–`0xa15f56d1`; U+E418 also at `0xa15f5677` and `0xa15d81f2` |
| 3 | The second copy adds that `*` opens the symbol table and `#` switches the edit mode. | `0xa15d8215` |
| 4 | The guides draw the next-word key as a display (soft) key with a symbol and the backspace as the clear key, which on the x75 is the right display key in the editor. So the next-word key is the left display key. Inferred from the guides; no stock code was traced to confirm the side. | S75 and CX65 guides, "T9 word suggestions" |
| 5 | A soft key labelled "Spell" removes the last suggestion and lets the user enter the word letter by letter; "Save" then adds it to the T9 dictionary. The editor asks for it with a "Please spell word:" prompt. | guides; language pack `0xa15c0f10` ("Spell"), `0xa15c03db` |
| 6 | A space, `0` (a full stop followed by a space) or moving right ends a word. Inside a word `0` stands for an apostrophe or a hyphen. | CX65 guide |
| 7 | The clear key deletes the character before the cursor and shows the next possible word for the keys left; held, it deletes the whole word. | S75 and CX65 guides |
| 8 | A short `#` cycles abc, Abc, T9abc, T9Abc and 123, and the mode shows on the top line ("T9Abc"). A held `#` lists every input mode. | S75 guide |
| 9 | A short `*` opens the special characters; a held `*` opens the input menu: input language, mark text, copy and insert, and "Text input with T9". | S75 and SL75 guides |
| 10 | Whether editors start in T9 is a setting ("T9 preferred"), with the T9 language and the T9 database's import and export next to it. | language pack `0xa15c1327`, `0xa15d3101`, `0xa15e835f` |
| 11 | In multi-tap `1` is space and a second `1` a line break. | S75 guide (doc/ui/README.md, "Keys", has the stock tables) |

## The input variants list

The stock's held `#` list as far as the sources show it, and what FW89 does (D139, owner note of
2026-12-19: "Yes, as long as it matches stock"):

| What | Stock | FW89 |
|---|---|---|
| Entries | "all input variants" (S75 guide, fact 8): the variants the short `#` steps through | abc, Abc, T9abc, T9Abc, 123 |
| Order | the short `#` cycle's: abc, Abc, T9abc, T9Abc, 123 (S75 guide) | the same |
| Labels | the top line's mode names, `T9Abc` (S75 guide) | the pill's: the case label with `T9` in front, `абв`/`Абв` in Russian |
| Selected | not found | the current variant (an `ABC` field selects `Abc` or `T9Abc`) |
| On select | the editor continues in that variant (guide; not traced in code) | sets the case and turns T9 on or off (kept for later editors, as `#`); `123` keeps T9 as it was |

The guides name no `ABC` variant in the x75 editor, so the list has none. The English language
pack (Ghidra `/EL71`, the EL71 v45 program, read only) has no strings for the list: the mode names are not text there (the `abc`, `Abc`, `ALPHA`
strings near `0xa15e05a5` are the browser's input labels, and `0xa15f4fd8` onward lists the
Chinese input methods, T9 Pinyin to T9 English). Two strings, "T9 off ... T9" and
"T9 ... T9 off" (`0xa15c1506`, `0xa15c1514`), may belong to a T9 switch but were not traced.

## Not found

- The stock code that handles the editor's keys was not traced, so the side of the next-word key
  (fact 4), the behaviour when no word matches, and what the left key shows between words are
  not confirmed from code. The glyphs U+E418 and U+E406 were not mapped to pictures.
- Whether the stock ever offers next-word suggestions: FW89's are its own (D139).
- Which entry the held `#` list selects when it opens, and whether the stock draws its entries as
  text or icons: the list's code was not traced and the guides show no picture of it.
