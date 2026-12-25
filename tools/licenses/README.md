# tools/licenses: About's licence data

`gen_licenses.py` makes `fw89_licenses.c` and `fw89_licenses.h` for About > Licenses
(`apps/about`): one entry per component in the image, with the name and short licence the list
shows and the text the licence screen scrolls. The build runs it (`apps/about/CMakeLists.txt`,
and `test/host/ui/CMakeLists.txt` for the host tests); nothing it makes is committed.

    gen_licenses.py --density regular|compact --out DIR [--nuttx-libs DIR] [--telephony] [--osmocom DIR]
                    [--java] [--helix] [--packaged LIST] [--plain]
    gen_licenses.py --package NAME --out FILE
    gen_licenses.py --check

The texts are stored as raw deflate (zlib level 9). A standard licence that components carry whole
(Apache-2.0, GPL-2.0, LGPL-2.1, GPL-3.0, AGPL-3.0, MPL-2.0: `SHARED` in the script, from its first
line to its end) is stored once, however many components or files have it, when the copies are the
same with whitespace ignored; a component's text keeps a 3-byte reference in its place.
`fw89_license_unpack(i, ...)`, in the generated C, unpacks a text with `fw89_inflate` and puts the
shared texts back; About frees it when the screen goes. `--plain` also writes
`fw89_licenses_plain.c`, the texts as shown: `test/host/ui/test_licenses.c` (ctest
`ui.licenses.<board>`) unpacks every one and compares it with that, byte for byte.

## What it lists

`licenses.toml` names the components: FW89 itself first, then the rows of `THIRD_PARTY.md` whose
code or data is in the image, each with its licence files. A component can depend on the board's
density (the regular screens' Noto fonts and Phosphor icons, the compact ones' pixel fonts), on
telephony (Osmocom, from the fetched sources), on Java or Helix being built in, or on a NuttX export
library having members (NuttX apps). One with a `package` key belongs to that package: when the
image builds it as a package (`--packaged`), the package carries the text as `share/LICENSES.txt`
(`--package`, which fails when it finds no text), and About lists it once the package is installed
([../../doc/apps-store.md](../../doc/apps-store.md#what-the-image-ships-as-packages)). The texts are
the files as they are, except that:

- NuttX's `LICENSE` keeps the Apache-2.0 text and only the per-file notices of files whose
  objects are in the NuttX export's libraries (`--nuttx-libs`, by `arm-none-eabi-ar t`) or that
  name no file; the whole file is 416 KB, too much to show. Without `--nuttx-libs` (the host)
  only the notices that name no file stay.
- Paragraphs become single lines, since the screens are narrower than the files' 70-80 columns.
- The UI's fonts are shown in ASCII: `©` becomes `(c)` and so on; a line in another script (the
  Chinese and Japanese summaries in Cubic 11's licence) becomes one marker line.
- Identical texts are stored once (the two PacketVideo decoders), and so is each standard licence
  (above): NuttX, NuttX apps, Mbed TLS and PacketVideo share one Apache-2.0, Osmocom's three
  copies of GPL-2.0 are one.
- A component with `notice = false` is not listed: its licence asks for no notice in a binary
  (`why` says which terms). These are zlib and lodepng (the Zlib licence: the notice is required
  in source distributions only), bzip2 and FatFs (likewise), stb_image and dr_flac (taken under
  their public-domain alternatives), and minih264e and the boot image (CC0). They stay in
  `THIRD_PARTY.md`.
- With `--java` FW89's own entry doesn't only say "MIT": its text starts with the statement that the
  image contains phoneME (GPL-2.0-only) and is therefore GPL-2.0 as a whole (D61), and the list
  shows "MIT; this image: GPL-2.0".

The list ends with the DSP's startup code, which FW89 doesn't contain: the phone's own flash
has it (D12).

## What makes the build fail

- a component's licence file is missing;
- a vendored directory (`third_party/*`, `third_party/codecs/*`, `assets/fonts`,
  `assets/fonts/pixel`, `assets/icons/phosphor`, `assets/icons/packs/*`, `assets/images/boot`) has no licence file, or
  has one that no component shows, unless `[exempt]` names it with the reason;
- a component's row is not in `THIRD_PARTY.md`, or a row whose place is in the tree is neither a
  component nor in `[excluded]` with the reason;
- a submodule's row in `THIRD_PARTY.md` names another commit than the one git pins.

So a new vendored component needs its licence file, its `THIRD_PARTY.md` row and its entry here.
`test/host/tools/test_licenses.py` covers the rules and the packing.
