# Firmware and package notices

The build writes separate host files in `build/<image>/notices/`. The image's file is
`firmware.txt` and each package listed in `licenses.toml` has a file named after the package.
Neither the core nor installed packages contain these generated texts. Keep the notices
available separately when preparing a release.

    gen_licenses.py --density regular|compact --text --out FILE [--nuttx-libs DIR] [--telephony]
                    [--osmocom DIR] [--java] [--helix] [--sgold] [--packaged LIST]
    gen_licenses.py --package NAME --out FILE [--sgold]
    gen_licenses.py --check

Without `--text`, the density mode writes packed C tables for host tests. `--plain` adds
their reference data. `test/host/ui/test_licenses.c` compares the decoded bytes.

## What it lists

`licenses.toml` names the components: FW89 itself first, then the rows of `THIRD_PARTY.md` whose
code or data is in the image, each with its licence files. A component can depend on the board's
density (the regular screens' Noto fonts and Phosphor icons, the compact ones' pixel fonts), on
telephony (Osmocom, from the fetched sources), on Java or Helix being built in, or on a NuttX export
library having members (NuttX apps). The `--packaged` list excludes the components with
separate notices. The build checks their texts with `--package` and fails for an empty result.

- NuttX's `LICENSE` keeps the Apache-2.0 text and only the per-file notices of files whose
  objects are in the NuttX export's libraries (`--nuttx-libs`, by `arm-none-eabi-ar t`) or that
  name no file; the whole file is 416 KB, too much to show. Without `--nuttx-libs` (the host)
  only the notices that name no file stay.
- The generator joins paragraphs and converts characters outside ASCII to fallback text.
  The original files in the source tree remain authoritative.
- A component with `notice = false` is not listed: its licence asks for no notice in a binary
  (`why` says which terms). These are zlib and lodepng (the Zlib licence: the notice is required
  in source distributions only), bzip2 and FatFs (likewise), stb_image and dr_flac (taken under
  their public-domain alternatives), and minih264e and the boot image (CC0). They stay in
  `THIRD_PARTY.md`.
- With `--java` FW89's own entry doesn't only say "MIT": its text starts with the statement that the
  image contains phoneME (GPL-2.0-only) and is therefore GPL-2.0 as a whole (D61), and the list
  shows "MIT; this image: GPL-2.0".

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
