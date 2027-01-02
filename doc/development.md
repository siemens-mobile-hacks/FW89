# Development

How to set up a machine, build FW89, add code to it, make the hardware kit and work in worktrees.
Checks and emulator tests are in [testing.md](testing.md), the serial console in
[debug-console.md](debug-console.md), the rules in [../AGENTS.md](../AGENTS.md).

## Setup

```sh
git clone <FW89 repository> FW89
cd FW89
# For a local SieGSM checkout next to FW89, set its absolute path before setup.
git config --local submodule.third_party/siegsm.url "$PWD/../siegsm"
# For a local FW89-stock-resources checkout alongside FW89, use its absolute path too.
git config --local submodule.third_party/stock-resources.url "$PWD/../FW89-stock-resources"
scripts/worktree-setup.sh      # in a clone: git submodule update --init, and tmp/
scripts/setup-toolchain.sh
```

Don't clone with `--recurse-submodules`: it also fetches the submodules' own submodules, which
FW89 doesn't need. FW89's own libraries (siegsm, sieffs, siesexit, sieeeprom, siecamera), Agave (fw89-agave) and FW89-stock-resources have `../`
URLs, relative to where FW89 was cloned from; each can be pointed at a local checkout as above.
The setting is shared by linked worktrees, and the setup script allows file transport for such
explicit absolute paths only.

`scripts/setup-toolchain.sh` is idempotent. Rerun it whenever the container has lost packages;
when everything is present it finishes in about two seconds. It:

- installs with apt (through sudo when not root) whatever is missing or no longer works, among them
  `gcc-arm-none-eabi`, `libnewlib-arm-none-eabi`, `libstdc++-arm-none-eabi-dev`,
  `openjdk-8-jdk-headless`, `gcc-multilib`, `g++-multilib`, `cmake`, `ninja-build`, `genromfs`,
  `python3-venv`, `perl`, `nodejs`, `node-corepack`, `qemu-user`, and the programs the test fixtures
  need;
- runs a 32-bit x86 program. The Java VM's generators and the preverifier are 32-bit host
  programs; a kernel without IA32 emulation (a VM such as the development container's: the binary
  then dies with `Exec format error`, whatever 32-bit libraries are installed) runs them through
  binfmt_misc with `qemu-i386`, which the script mounts and registers when they do not start.
  The registration lives in the kernel and is gone after every restart of the machine or VM, so
  rerun the script then;
- creates the Python venv in `.venv/` and installs `tools/requirements.txt` into it (add a needed
  Python package there, pinned);
- checks Node (20 or newer) and that `pnpm` starts. Ubuntu's corepack 0.24 cannot run pnpm 12; if
  `pnpm` does not start, the script installs pnpm 10.34.9 through corepack as the global default;
- links a small program against newlib-nano for the ARM926EJ-S, to prove the cross compiler works.

It stops with an error when a package's probe still fails after apt installed it.

Use the venv's tools with `. .venv/bin/activate` or by prefixing `PATH` with `.venv/bin`. NuttX's
build finds kconfiglib's `olddefconfig`, `menuconfig` and friends there (`tools/fw89.py` puts it
first itself). Started with a Python that has no fontTools, `tools/fw89.py` starts itself again
with `.venv/bin/python`, and CMake stops with a message when the tree has no venv and its Python
lacks fontTools.

Fetching uses https only; the development container has no ssh.

**The stock data.** Firmware, RAM payloads and generic install and update files
build without a backup. To make an emulator image, set `FW89_FULLFLASH_<PHONE>`
to the original backup of that phone. Keep backups private.

## Third-party pins

All submodules live in `third_party/`. They are initialised without `--recursive`: FW89 needs none
of their own submodules (the bsp's `third_party/printf` is for its test programs). Which upstream
revision each is at, and why, is in [../THIRD_PARTY.md](../THIRD_PARTY.md).

**Moving a pin:** check out the new revision inside the submodule, `git add third_party/<name>`,
and update [../THIRD_PARTY.md](../THIRD_PARTY.md) in the same commit. The bsp and hwdb pins follow
the emulator: take `git -C /workspace/pmb887x-emu-latest/bsp rev-parse HEAD` and the same for
`hwdb`, so the board and register data match the emulator binary. Both are read-only to FW89
([architecture.md](architecture.md) section 3).

## Image tool

`tools/fw89img/fw89img` (TypeScript) makes images (`mkimage`), builds emulator flashes from a
fullflash (`build-flash`), checks the kept regions (`verify`) and describes a fullflash (`inspect`).
Usage, the board-file format and the byte layouts of the image header are in
[../tools/fw89img/README.md](../tools/fw89img/README.md).

```sh
tools/fw89img/fw89img build-flash --board el71 --base "$FW89_FULLFLASH_EL71" \
  --image build/el71/fw89-el71.img --out build/el71/flash.bin
```

- **Dependencies** are pinned in `tools/fw89img/package.json` and `pnpm-lock.yaml` (npm registry)
  and installed by `scripts/setup-toolchain.sh`: `smol-toml` (board files), `tsx` (runs the
  TypeScript), and `@sie-js/fw`, whose `analyzeFlashLayout()` reads the stock firmware's whole
  region table for `inspect` (`@sie-js/ffs` finds only the FFS partitions). `build-flash`,
  `mkimage` and `verify` never import it.

## Building FW89

```sh
python3 tools/fw89.py build --board el71             # build/el71/fw89-el71.img, .elf
python3 tools/fw89.py build --board sgold2-132x176  # the S75, S68, C81 image:
                                                     # build/sgold2-132x176/fw89-sgold2-132x176.img
python3 tools/fw89.py build --board s75      # the same image, by one of its phones
python3 tools/fw89.py build                          # every image (--board is repeatable)
python3 tools/fw89.py build firmware            # sets of images, several at once: firmware, ram, bringup, all
python3 tools/fw89.py build --board el71 --config nsh   # NuttX's NSH image: build/el71-nsh/nuttx-nsh.img
python3 tools/fw89.py flash --board el71             # build/el71/flash.bin from $FW89_FULLFLASH_EL71
python3 tools/fw89.py run --board el71 --seconds 20  # build, flash, boot, print the serial console
python3 tools/fw89.py run --board s75 --sdcard tmp/card/card  # with a memory card: a directory or FAT image
python3 tools/fw89.py run --board el71 --data-dir tmp/data  # /data pre-loaded with the files in tmp/data
python3 tools/fw89.py mkdata --board s75 --dir tmp/data --out tmp/data.img  # just the sieffs image of /data
python3 tools/fw89.py flash --board el71 --blank-data  # /data erased: the first boot formats it
python3 tools/fw89.py clean [--board el71]
```

- `build` prints only its steps, the `size` line and a summary (image bytes and share of the fw
  region, static SDRAM and SRAM); NuttX's output goes to `build/<board>/nuttx-<config>.log` (`-v`
  shows everything). `-j N` sets the parallelism (default: all CPUs).
- **One list of images:** `tools/targets.py`. `build SET...`, `scripts/check.sh`, `tools/kit.py` and
  `scripts/save-layout.sh` all build through `tools/fw89.py build`; a new image is added there.
  With sets, `--parallel N` images build at once (default: half the cores), each with its output in
  `build/build-<image>.log`.
- **An image that is up to date is left alone** (`tools/build_stamp.py`). `build/<image>/build.json`
  holds two hashes: of everything the image is made from (the commit, every changed or new file, the
  same for each submodule, the Osmocom sources, the `FW89_*` variables with the contents of the files
  they name, the compilers) and of the files it left. Only contents count, except in a directory a
  variable names, where names, sizes and dates do. A failed build, or a source edited during one,
  leaves nothing to reuse. The commit counts because the image carries it. Otherwise only what
  changed is built. `--fresh` builds everything again, with a new NuttX tree, VM and CMake directory.
- With `ccache` installed the compilers of NuttX, phoneME and the userland run through it
  (`FW89_CCACHE=0` turns it off). It matters because any change to a defconfig, Kconfig or NuttX
  patch makes a fresh NuttX tree, which rebuilds every object of every image. The default 5 GB are
  too few for several worktrees: `ccache -M 30G`. The userland's objects are shared between worktrees:
  the compiler gets relative paths, which `CMakeLists.txt` maps for `__FILE__`. Its debug information names the sources from the tree's root: start gdb there.
- `run` names its emulator instance `<tree>-run-<board>` (`--name` to change it), passes arguments
  after `--` to QEMU, stops the instance at Ctrl-C or after `--seconds` (`--keep` leaves it
  running), and takes `--no-build`. The emulator keeps nothing the phone writes unless the instance
  is started with `emu.py start --rw`.
- `flash` and `run` take `--base FILE` instead of the environment variable, and
  `--config` like `build`. `flash` also takes `--package FILE` (an app package to preinstall) and
  `--no-default-packages`: installed images keep most apps and some libraries as packages in the
  apps area (`FW89_PACKAGED_APPS` in `CMakeLists.txt`, `OUT/packages/`), which `flash` preinstalls
  ([apps-store.md](apps-store.md)). `--install-out` and `--apps-out` write the install files of
  [install.md](install.md).

**The data image.** `flash`, `run` and `mkdata` build `build/tools/mksieffs` (the sieffs driver's
own `tools/sieffsimg`; only what is committed in `third_party/sieffs` is built) and make a sieffs
volume of the board's data region (`FFS_0` in the phone's own layout), which
`fw89img build-flash --data-image` writes. With `--data-dir` it holds that directory's files, copied
through `<out>/data-staging/`; the directory itself is not changed. Without it, `/data` is an empty
volume, the one FW89's own format writes on an erased region
(`build/data-empty/<layout>-<blocks>x<KiB>k.img`, made once and reused), so that the first boot
mounts it instead of formatting for minutes. `--blank-data` leaves the region erased and the
firmware formats it at its first boot. `flash --out FILE` writes the flash to FILE, the data image
to FILE's stem + `-data.img` and stages in FILE's stem + `-data-staging/` (for tests that run in
parallel). `mkdata` images only `--dir`. Both refuse an output that is one of their inputs or of the
dumps in `FW89_*FULLFLASH_*` and `FW89_AUDIO_*`, or lies in the data directory. A RAM-boot payload (`--ram`) builds no data image: it
mounts the phone's own FFS partitions ([ramboot.md](ramboot.md)).

**Stock data in the image.** The build validates each supplied dump. Other phones
in the shared image use [verified vendor resources](../third_party/stock-resources).
These include audio routes, DSP streams, Bluetooth commands and camera tables.
Set `FW89_AUDIO_<PHONE>` to override the resource source for that model.
SGOLD also accepts stock dumps in `FW89_SGOLD_DUMPS`.

**Images and phones.** SGOLD2 phones share an image by screen size. `boards/images.toml` defines
`sgold2-240x320` (EL71 and E71) and `sgold2-132x176` (S75, S68 and C81). All SGOLD phones use
`sgold` across 132×176, 130×130 and 128×160 panels. Each image detects the phone at startup
([architecture.md](architecture.md#3-boards)). Building by an SGOLD2 phone's name
builds the shared image, once, and then gives each of its phones its view of it in
`build/<phone>/`: `fw89-<phone>.img` and `.elf` (hard links to the image's),
`gen/flashmap.json` (the phone's own map, naming the image), the image's `gen/board.h` and
`board.c`, and a file `image` with the image's name. `flash`, `run` and the emulator tests work on
those. Two builds of one image wait for each other (`build/<image>.lock`). `flash` checks
the phone's kept regions, per phone. NuttX's NSH image, the bare-metal image and the RAM-boot
payloads are built per phone, each with board data of its own (`build/<phone>-nsh/gen/`,
`build/<phone>/gen-bare/`, `build/<phone>-ram/gen/`), so building them never changes a
phone's view. `--board s66` is the diagnostic shell, not the application.

### What `build` does

1. **boardgen** writes `OUT/gen/` (`board.h`, `board.c`, `defconfig.fragment`, `flashmap.json`;
   for a shared image `flashmap-<phone>.json` per phone).
2. **NuttX tree** `OUT/nuttx-<config>/`, made afresh when a pin (nuttx, nuttx-apps,
   sieffs), the configuration (the config's `defconfig`, `configs/common/*.defconfig`, the
   boardgen fragment), a `Kconfig` under `os/nuttx/` or a patch in `os/nuttx/patches/` changed,
   otherwise reused:
   - `nuttx/`, `apps/`: `git archive` of `third_party/nuttx` and `third_party/nuttx-apps`, plus
     the `.version` file `git describe` would give;
   - `nuttx/fs/sieffs/sieffs/`: a copy of `third_party/sieffs`, which patch 0005 compiles;
   - FW89's NuttX patches applied to that copy ([NuttX patches](#nuttx-patches));
   - `fw89/`: `hal/`, `os/nuttx/`, `platform/`, boardgen's `gen/` and the bsp's `lib/gen`, plus the
     fragment as `configs/common/boardgen.defconfig`. These are synced on every build: a file is
     copied only when its content changed, so Make rebuilds only what changed, and a file deleted
     in the source is deleted in the copy (`sync/` lists what was copied);
   - configured with `tools/configure.sh -l -a ../apps ../fw89/os/nuttx/boards/pmb887x/configs/<config>`,
     with the venv first on `PATH` (kconfiglib).
3. **NuttX with Make:** `make context`, then `make -C arch/arm/src head.o board/libboard.a`,
   then `make export`. The export package is unpacked into `OUT/nuttx-<config>/export/`, again
   keeping files whose content didn't change, so CMake recompiles only what a header change
   touches. Its `scripts/ld.script` (the board's, still with `#include <nuttx/config.h>`) is
   preprocessed into `OUT/nuttx-<config>/ld.script`.
4. **CMake** (`CMakeLists.txt`, toolchain `cmake/arm-none-eabi.cmake`, Ninja, in `OUT/cmake/`)
   builds the userland against the export and links `OUT/fw89-<board>.elf`: the head object
   first, then FW89's objects, then one `--start-group` with FW89's libraries and every library
   in the export's `libs/`; `-T ld.script --entry=__start --gc-sections`, map in
   `OUT/fw89-<board>.map`.
5. **Image:** `fw89img mkimage --flashmap OUT/gen/flashmap.json` flattens the ELF (what
   `objcopy -O binary` would do) and fills in the header at 0x00–0xFF, with the firmware metadata. The build checks the flash map. A shared
   image is made with its first phone's map; its header names the image, has hardware ID 0 and
   lists only the regions it places (fw and apps; header version 2), the same on each phone, so
   `build-flash` takes it with either phone's map.

`--config nsh` runs steps 1 and 2, a plain `make`, and step 5 on NuttX's own `nuttx` ELF:
`OUT/nuttx-nsh.elf` and `.img` (NSH on the console, ostest, assertions, the FIQ selftest).

NuttX's CMake build refuses non-Cortex ARM, and Make writes into its own tree, the apps tree and the
board's `src/`; hence Make, in a copy (`third_party/` is never written).

### NuttX export caveats

What to know about linking against `make export`, and why the steps above are as they are:

1. The export leaves out the chip's head object: it is built separately and copied to
   `OUT/nuttx-<config>/head.o`.
2. It leaves out `libboard.a` unless the final link ran, so that is built first too.
3. The export's own link settings aren't used; the link line is CMake's (step 4).
4. Without `-nostdinc`, newlib's headers leak in before NuttX's. The userland sees the export's
   `include/` and GCC's own only.
5. NuttX's POSIX headers include `<nuttx/…>` themselves, so include paths alone can't keep NuttX
   out of apps and services: `tools/check_includes.py` does ([Compiler flags and
   layers](#compiler-flags-and-layers)).

### NuttX patches

The NuttX submodule is never modified. FW89's few changes to NuttX are patches in
`os/nuttx/patches/`, which `tools/fw89.py` applies in name order to the `git archive` copy in
`OUT/nuttx-<config>/nuttx/` with `git apply` (no fuzz, paths relative to NuttX's top
directory). A patch that doesn't apply stops the build with `git apply`'s message
(`fw89: error: os/nuttx/patches/NNNN-….patch does not apply to third_party/nuttx (<tag>); rebase
it …`); changing, adding or removing a patch makes the tree afresh. Each patch starts with a
header saying what it changes and why, and must be rebased when the NuttX pin moves.

| Patch | Changes | Why |
|---|---|---|
| `0002-fat-lfn-utf8-short-names.patch` | `fs/fat`: `fat_path2dirname()` narrows the long name (UCS-2 with `CONFIG_FAT_LFN_UTF8`) character by character before trying it as a short name, and terminates it | it read the UCS-2 buffer as a C string: `big5.dat` was created as `B`, and files that have only a short name (as mtools and Windows write `README.TXT`) couldn't be opened on `/card` |
| `0003-fat-read-only-media.patch` | `fs/fat`: a block driver whose geometry says it isn't write-able is mounted read-only instead of refused with `EACCES`; open for writing, `O_CREAT`, `O_TRUNC`, unlink, mkdir, rmdir and rename fail with `EROFS`, and `fat_hwwrite()` refuses as a backstop | write-protected cards mount read-only. NuttX's `mount()` ignores `MS_RDONLY`, and a driver that refuses writes leaves FAT with a cached directory entry it can't write back, after which every read of the card fails until it is remounted |
| `0004-fat-full-length-short-names.patch` | `fs/fat`: `fat_path2dirname()` tries names of up to 12 characters (8 + dot + 3) as short names, not 11 | a file stored with a short name only whose name uses all 12 characters, such as `hellodec.elf`, gave `ENOENT` |
| `0005-sieffs.patch` | `fs/sieffs/`: NuttX's binding of the sieffs driver (`CONFIG_FS_SIEFFS`, with the block layout, the volume's name, the piece size and the record index's size; `stat()` on a read-only volume reports no write permission, which the Files app reads), compiled from the copy of `third_party/sieffs`; `fs/Kconfig`, `fs/Makefile`, `fs/mount/fs_mount.c` | the phones' own file system on `/data`; the driver has no NuttX dependency and stays in its own repository |
| `0006-arm-dataabort-fsr.patch` | `arch/arm`: the data abort handler of builds without `CONFIG_LEGACY_PAGING` prints FAR and FSR | it printed the PC alone, so a crash on the phone didn't say which address faulted or why |
| `0007-rename-no-replace.patch` | `fs/vfs/fs_rename.c`: a mount point's `rename()` no longer removes a taken target before the file system's rename, which refuses it (`EEXIST`, `EISDIR`, `ENOTDIR`); a directory is never moved into its own subdirectory. `fs/fat`: a new name that finds the old entry itself (another case of the same name) renames it | the phones' firmware refuses a taken name and Files asks for another one; the removal also lost a file renamed to another case of its own name, on sieffs and FAT |
| `0008-stack-overflow-report.patch` | `sched/sched/nxsched_checkstackoverflow.c`: a stack whose bottom `CONFIG_STACKCHECK_MARGIN` bytes were touched calls `up_stack_overflow()` instead of `DEBUGASSERT`; `STACKCHECK_MARGIN` may be set with `STACK_COLORATION` alone | the panic names the thread |
| `0009-fat-extents-pin.patch` | FAT `FIOC_FATEXTENTS` returns an open file's physical sector runs and pins its clusters against writes and truncation | RAM-boot paging reads `fw89.img` directly from sectors, so the pager can run while another thread owns the FAT lock ([ramboot.md](ramboot.md#demand-paging)) |
| `0010-sgold-ffs.patch` | `fs/sieffs`: the SGOLD phones' layout (`layout=sgold`), writable only with `CONFIG_PMB887X_SGOLD_FULL`; `-EROFS` when the mount repairs fail | the S66's `/data` |
| `0011-tun-release-pending.patch` | frees the packets still queued when a TUN device closes | Bluetooth PAN and GPRS open and close theirs |
| `0012-cond-timeout-waiters.patch` | `libs/libc/pthread`: a timed-out `pthread_cond_clockwait()` takes itself off the condition's waiter count, or consumes the post a signaller already sent it | the count only grew, so each broadcast posted once for every waiter that had ever timed out, and later waits on that condition returned at once: a 20 ms wait ran about 2,000 times a second |
| `0012-fw89-appfs.patch` | registers the file system of packaged apps (`/app`, `fw89app`) with `CONFIG_FW89_APPFS` | installed packages are read in place from the apps area |
| `0013-sieffs-usb.patch` | a volume can be claimed for USB: the mount stays, and the claim is refused while a file is open for writing | a PC writes `/data` over USB mass storage |
| `0014-sieffs-tidy.patch` | an ioctl that reclaims a volume's obsolete blocks | powerd does it while the phone is idle, so a full volume's writes don't wait for it |
| `0015-sieffs-usb-listing.patch` | entry sizes come with the directory read | listing a claimed volume with thousands of files without a path lookup per file |
| `0016-sieffs-usb-shared.patch` | calls `fw89_usb_snapshot.c` (the board's sources) for each change of a claimed volume | the phone goes on writing during USB, while the PC keeps the files as they were listed |
| `0017-sieffs-extents.patch` | `platform_volume_extents()`: where an open file of `/data` lies in the flash | the updater reads an update file in place, with no file system ([updates.md](updates.md)) |
| `0018-fat-open-dirs.patch` | FAT isn't unmounted while a directory is open; one left open by a forced unmount fails with ENODEV | handing the card to a PC, or pulling it, during a listing crashed the phone |
| `0019-fat-rename-case.patch` | `fs/fat`: a rename keeps the new name's lower case flags | `note.txt` renamed to `note.mj` was listed as `NOTE.MJ` |
| `0020-fat-any-case.patch` | `fs/fat`: a name is found in any case (ASCII, Latin-1, Greek, Cyrillic), by its long and its short name; one in the same case is preferred | `Photos` and `photos` could both be made, which a PC takes for a damaged card, and `Music` didn't find a PC's `MUSIC` |
| `0021-fat-move-directory.patch` | `fs/fat`: a directory isn't moved into itself under another spelling of its path (`EINVAL`), and its `..` follows a move | the files in it were lost; a PC's disk check reported the old `..` |
| `0022-fat-root-long-names.patch` | `fs/fat`: long names whose entries cross a sector of a FAT12/16 root directory | creating one failed with `ENOENT` and left a part of the name behind; deleting one failed with `ENOSPC`, and renaming one left two names for the same clusters |
| `0023-fat-truncate.patch` | `fs/fat`: `ftruncate()` ends a shortened file's chain with the end mark and keeps its start cluster; a longer file's zeros go behind its end wherever the handle was, and without room for them it stays as it was | the last cluster kept was marked free and went to the next file; extending overwrote the file's start |
| `0024-fat-write-position.patch` | `fs/fat`: the gap of a write behind the end is zeroed from the end of the file; cluster arithmetic that stays within the 32-bit `off_t` near 2 GB; a file of 2 GB or more opens for writing only to be replaced (`EFBIG`) | the last cluster was zeroed when it was full; the end of a file just under 2 GB came from the wrong cluster, and a write to a larger file cut it down |
| `0025-fat-directories.patch` | `fs/fat`: a new short name is compared with the whole directory's, and its number is behind the last `~`; an emptied directory without a free entry behind the last can be removed; `..` of a new folder on FAT12/16 | equal short names, which a PC takes for a damaged card; `A~B picture 2.jpeg` beside `A~B picture 1.jpeg` and some `rmdir`s failed with `ENOSPC`; a wrong `..` in one folder of a FAT16 card |
| `0026-fat-card-full.patch` | `fs/fat`: a write that finds no free cluster fails with `ENOSPC` | it was `EIO`, which the camera takes for a removed card |
| `0027-fat-unmount-waiters.patch` | `fs/fat`: an unmount wakes the threads that wait for the volume's lock, which fail with `ENODEV`; the volume's memory (its sector buffer and about 1.7 KB) stays until the next unmount | they were never woken: pulling the card while two threads read it left one asleep for good, and the watchdog switched the phone off if the UI waited for it |
| `0028-sieffs-record-index.patch` | the record index is sized by the volume; the mount's retry with a larger one works; `statfs()` counts the index's room | a third to half of `/data` could not be filled while it showed free space, and a drive with more records than the index did not open |
| `0029-fat-listing-lookup.patch` | `fs/fat`: a look-up of the name `readdir()` gave last goes straight to its entry, for the four folders listed last | `stat()` of each file of a listing searched the folder from its start: 240 files took 14,900 sector reads instead of 540, and the number grew with the square of the files (Disk usage; Files beside the music scan) |
| `0030-fat-listing-last-entry.patch` | `fs/fat`: `readdir()` gives the last entry of a folder without a free one behind it; a long name over 255 bytes of UTF-8 is listed by its short name, and removing or renaming by the short name takes the long one's entries along | a folder of 62 short names in a cluster of 2 KB listed 61 of them, and a copy left the last out; no file with 128 or more Cyrillic letters could be opened, copied or deleted |
| `0031-sieffs-lock-priority.patch` | `fs/sieffs`: who holds a volume while a thread of higher priority waits runs at that one's priority | the log's or the music's writer, reclaiming a block of a full volume, held up the UI for as long as decoders and scans kept it from the CPU |
| `0032-sieffs-write-by-piece.patch` | `fs/sieffs`: a write gives the volume free after each piece of the file; a seek to a place takes no lock | one 4 KB write on a full `/data` reclaimed blocks for 20 s, with the UI waiting for a read: its watchdog switched the phone off |
| `0033-thread-run-time.patch` | builds report each context switch to the architecture (`up_thread_ran()`) | the CPU load sampled at the tick misses threads that wake at a tick and are done before the next |
| `0036-sieffs-write-protected.patch` | `fs/sieffs`: a write-protected file isn't opened for writing (`EACCES`); `chmod()` sets and clears the protection | the stock refuses it, and FAT does on the card; `chmod()` reported a change it didn't make |
| `0037-fat-remove-write-protected.patch` | `fs/fat`: `unlink()` and `rmdir()` take a read-only entry | what a PC marked read-only stayed on the card, and every folder with it |
| `0038-fat-keep-attributes.patch` | `fs/fat`: a file that is emptied or shortened keeps "hidden" and "system" | a PC showed the file |
| `0039-fat-local-time.patch` | `fs/fat`: times on the medium are local time, converted by `fat_localtime()` and `fat_utctime()` (`fw89_card.c`) | a photo had its time in UTC on a PC, and a PC's file was off by the time zone on the phone |
| `0040-sieffs-read-during-erase.patch` | `fs/sieffs`: the reclaims a change makes due are done before it in two halves, with the volume free for readers during the erase; other changes wait at a second lock ([storage.md](storage.md)) | every read of `/data` waited for an erase of about a second |
| `0041-fat-type-limits.patch` | `fs/fat`: FAT12 up to 4084 clusters, FAT16 up to 65524, FAT32 by its boot record; a FAT32 card without a usable info sector mounts, and that sector isn't written; the count of free clusters takes in the last two ([storage.md](storage.md#memory-card)) | a card between NuttX's limits and those was written with entries of the wrong width, which lost files, or wasn't mounted |
| `0042-sieffs-usb-protected.patch` | `fs/sieffs`: the directory read for USB says whether a file is write-protected, and a save passes on what the PC did with that mark ([usb.md](usb.md#the-phone-writes-too)) | a PC got protected files without the mark, and saving one replaced it and took the protection off |
| `0043-volume-lock-priority.patch` | `fs/vfs/fs_raiselock.c`, `fs/fat`, `fs/sieffs`: who holds a FAT or sieffs volume runs at the priority of the most urgent thread that waits for it, also through a second volume's lock (instead of 0031's lock) | the scan for Java programs held the card's volume without getting the CPU from a copy, and the UI waited for the card's free space until its watchdog switched the phone off |
| `0044-fat-leading-dot.patch` | `fs/fat`: a new name that starts with a dot gets a long name and an alias; an entry that an older FW89 wrote without either is still found | `.txt` was written as a short name of eight spaces, which `fsck.vfat` calls bad and renames |
| `0045-fat-failed-reads.patch` | `fs/fat`, `fs/vfs/fs_close.c`: after a failed read no buffer passes for a sector it doesn't hold; what can't be read isn't the end of a file, a folder or a search; what can't be written isn't dropped or read around, and `close()` reports it; a folder grows by a cluster that is cleared first ([storage.md](storage.md#memory-card)) | after one failed read of a FAT sector the next write changed the wrong entries in both FATs, and healthy files were lost |
| `0046-fat-endless-directory.patch` | `fs/fat`: a search or a listing in a folder whose clusters lead back into themselves, or that is over FAT's limit of 65,536 entries, ends with `EIO` | one wrong FAT entry on a card made a search run for ever with the volume locked, and with it everything that used the card |
| `0047-fat-rename-undone.patch` | `fs/fat`: a rename that a bad sector stops leaves one entry, the old one unless that is gone already, and the `..` of a folder leads to where it is | after an error both names could stay with the same clusters, and removing one freed the other's data |

`test/host/fat` builds the driver with these patches and runs it on FAT12, FAT16 and FAT32 images,
which `fsck.vfat` (dosfstools) then checks. Without dosfstools the test is skipped.
`test/host/sieffs` builds NuttX's sieffs binding with them too, and fills volumes of each phone's size.

To make or rebase a patch, change a scratch copy of the NuttX files and write a `diff -u` with
`a/` and `b/` prefixes relative to NuttX's top directory below the header.

### codec-helix patches

`third_party/codec-helix` stays at an upstream commit. FW89's changes not yet upstream are
`git format-patch` files in `services/audiod/decoder/patches/`, ready to send upstream (`git am`
takes them). The SPDX line and a note sit after the `---` line, where `git am` ignores them.
`services/audiod/decoder/CMakeLists.txt` copies `src/` into the build tree and applies them in
name order with `git apply`; a patch that doesn't apply stops the configure step. The copy's
target is marked `FW89_THIRD_PARTY`, so it builds without FW89's warnings and include check, as
under `third_party/`. Once upstream has a patch, move the pin to include it, delete the patch,
and update the commit in [THIRD_PARTY.md](../THIRD_PARTY.md).

### Build directories

| Path | What |
|---|---|
| `build/<image>/` | a shared image's build (`sgold2-240x320`, `sgold2-132x176`, `sgold`): `fw89-<image>.elf`, `.img`, `.map`, `gen/`, `boardgen.log` |
| `build/<phone>/` | the phone's view of its image (`fw89-<phone>.img`, `.elf`, `gen/`, `image`) and its `flash.bin`; the bare-metal images (`fw89-bare`, `haltest`, …) with their own `gen-bare/` |
| `build/<image>/nuttx-fw89/` | NuttX tree of the build: `nuttx/`, `apps/`, `fw89/`, `export/`, `head.o`, `ld.script`, `tree.json` (what the tree was made from); `nuttx-fw89/` in the debug folder |
| `build/<image>/nuttx-fw89.log` | NuttX's configure and Make output |
| `build/<image>/cmake/` | CMake build directory of the userland |
| `build/<image>/phoneme/` | the Java VM |
| `build/<phone>-nsh/nuttx-nsh/`, `nuttx-nsh.{elf,img,log}` | the NSH image (`--config nsh`) |
| `build/<phone>-ram/` | RAM-boot builds (`--ram`, [ramboot.md](ramboot.md)): `fw89-<phone>.bin` (the `boot.sh` payload), `.elf`, `.map`; trees `nuttx-fw89-ram/`; `fw89-bare.bin` from `--config bare --ram` |

### Firmware configuration

Each screen and chip combination has one application image. The installed image includes the
[console](debug-console.md), [ADB](adb.md), NSH, AT, OBEX and all services supported by the
hardware. Treat physical access to the console as administrative access. USB ADB and the
authenticated Bluetooth PAN listener require explicit activation.

NuttX uses `-Os`, assertions, warnings, error output, stack colouring and a 256-byte stack
margin. Userland uses `-Og -g` on SGOLD2 and `-Os -g` on SGOLD to fit its code region.
`FW89_DIAGNOSTICS` enables console services on application targets. The 8 MiB SGOLD cable
targets retain their separate resource limits. See [RAM boot](ramboot.md) and
[SGOLD support](sgold-parity.md).

### Compiler flags and layers

- **Every userland target:** `-mcpu=arm926ej-s -mfloat-abi=soft -mthumb -std=c17
  -ffunction-sections -fdata-sections -fno-common -D__NuttX__`. Headers come only from the
  export's `include/` and GCC's own `include/` (`-nostdinc`). The export has no `<setjmp.h>`
  (`CONFIG_ARCH_SETJMP_H` is off).
- **Thumb by default; ARM** for every target defined under `third_party/codecs/` and for those
  listed in `FW89_ARM_CODE` in `CMakeLists.txt` (`-marm`). NuttX itself and `hal/` are ARM; they
  are built by NuttX's Make.
- **Layers:** `CMakeLists.txt` adds every `lib/<name>/`, `services/<name>/`, `ui/` and
  `apps/<name>/` that has a `CMakeLists.txt`. Each target sees the export, GCC's headers and the
  include directories of what it links; apps link `fw89_sdk` (`sdk/include`) and nothing else.
  FW89's own targets compile with `-Wall -Wextra -Werror`, and `tools/check_includes.py` runs in
  front of the compiler: it resolves every `#include` of the source and of the FW89 headers it
  reaches with the compiler's search path and fails the compile when one leaves the layer
  (`file:line: error: layering (apps): #include <nuttx/config.h> is a NuttX header; …`). Targets
  whose sources are under `third_party/` are neither checked nor held to `-Werror`.
- `hal/`, `platform/` and `os/nuttx/` are compiled by NuttX's Make (the chip's `Make.defs`),
  not by CMake; their objects reach the userland link through the export's `libarch.a`. Services
  include `platform/include/` for the platform API.

### Adding a library, service or app

- **Library:** `lib/<name>/CMakeLists.txt` with `add_library(fw89_<name> STATIC …)`,
  `target_include_directories(fw89_<name> PUBLIC include)` and `target_link_libraries` for the
  other libraries it uses. The same file serves the host tests (`test/host/lib/`), so it must not
  use anything firmware-only. It is found by the glob; nothing else to edit.
- **Service:** `services/<name>/CMakeLists.txt`, the same way. A service's start function is
  called from `services/init/src/fw89_main.c`. Only code that the image references is linked:
  `fw89_main` is the root.
- **App:** `apps/<name>/CMakeLists.txt` calling `fw89_app(<name> <sources>)`: a library that
  links `fw89_sdk` only, defining `const struct fw89_app_def fw89_app_<name>`
  (`sdk/include/fw89/app.h`). The top-level `CMakeLists.txt` writes the app table from every
  `fw89_app()` call and links the apps into the UI; the host UI tests do the same. An app outside
  the image is a package: [../sdk/README.md](../sdk/README.md).
- **Third-party code:** `third_party/<name>/` with its own target (see `services/mediad` for
  lodepng, and `third_party/libjpeg-turbo/fw89_jpeg.cmake`, which two services include); for ARM
  code, add the target to `FW89_ARM_CODE`. It also needs a row in
  [../THIRD_PARTY.md](../THIRD_PARTY.md).
- **Codecs:** `third_party/codecs/` is added before the layers and all its targets are compiled as
  ARM, at `-O2 -fwrapv` in firmware (`FW89_CODEC_FLAGS`). Those in C++ are built with
  `-std=gnu++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics` and the same `-nostdinc`
  headers; they use no C++ runtime and the image still links as C
  ([audiod-decoders.md](audiod-decoders.md#in-the-firmware-build)).

### Offline

Inputs are in the tree, in submodules or fetched beforehand (the Osmocom sources below).
[Agave](browser.md#agave) bundles its engine sources. `python3 tools/agave/build.py --fetch`
verifies the archive offline. `AGAVE_ARCHIVE` selects a local copy of the original full
archive and `AGAVE_SOURCE` selects a modified source tree for relinking.
The host tests and lint need neither Agave nor a network.

### Telephony

Every installed image and the SGOLD2 RAM-boot images include the Osmocom stack.
The SGOLD RAM-boot image omits it. FW89 runs OsmocomBB's layer23 with libosmo-gprs
and libosmocore as one app that does GSM service and GPRS. An image with telephony is AGPL-3.0 as a whole. The
stack and its layer 1 are in [SieGSM](../third_party/siegsm/README.md), FW89's sibling library;
FW89's side of it and what it does on the network are in [gsm.md](gsm.md).

The build needs the Osmocom sources and stops with a hint without them:

```sh
python3 tools/telephony/fetch_osmocom.py                      # sources into build/osmocom-src/
python3 tools/fw89.py run --board el71 --seconds 45   # registers on the emulator's cell
```

The script takes libosmocore, libosmo-gprs and osmocom-bb shallowly at the commits pinned in it and in
`third_party/siegsm/third_party/osmocom/PROVENANCE`, and talloc from its tarball (SHA-256 checked).
It needs the network once. `tools/telephony` and `tools/gsmnet` point into SieGSM; their generated
inputs and logs stay in FW89's build directory.

A flash or data directory may carry `fw89var/telephony/both.cfg`, the stack's configuration; when it
is missing the service writes a default one at the first start (`DEFAULT_CONFIG` in
`services/telephony/src/telephony.c`). **On a real phone that default performs a location update on
whatever network the SIM allows, as soon as layer 1 finds a cell**; radio tests on real phones
follow [gsm.md](gsm.md).

### Java

The `j2me` package supplies phoneME's CLDC 1.1 VM. The installed firmware includes this package,
while RAM boots can load it from the card. FW89 supplies the MIDP 2.0 classes and javad.
See [Java licensing](java.md#licence) for the terms of images with the VM.

**Building Java needs JDK 8** (`/usr/lib/jvm/java-8-openjdk-amd64`, or `JDK_DIR`),
**`gcc-multilib` and `g++-multilib`** and a host that runs 32-bit x86 programs ([Setup](#setup)).

- `tools/java/build_phoneme.py` builds the VM and PCSL into `OUT/phoneme`, under
  `setarch linux32`; the patches of `third_party/j2me/patches` go to the build copy, never to the
  submodule. It also puts phoneME's preverifier into `build/tools/preverify`.
- An existing `OUT/phoneme` stays in place while the VM is rebuilt and is restored when that build
  fails (the failed one is then `OUT/phoneme.failed`); `OUT/phoneme/BUILD.json` says what the VM was
  built from.
- `FW89_PHONEME_PREBUILT=DIR` makes `tools/fw89.py build` use such a finished output of another
  tree in place of building the VM. The build stops when `DIR/BUILD.json` is not what it would
  build: another phoneME commit, other patches, board, NuttX export headers or Java port sources.
- `tools/java/build_midp.py` compiles `services/java/midp/src` (JDK 8's javac, `-source 1.4`, class
  files of format 45.3, phoneME's preverifier) into `build/midp20/midp20.jar`, which every image
  shares, one image at a time (`build/midp20.lock`). It is a file of the `j2me` package, in a RAM boot
  of `/rom` (`tools/romfs.py`); `build_midp.py --check` fails when the jar is not what the sources build.
- `tools/java/build_midlets.py` builds FW89's test jars (`test/java/*.jar`; `--check` compares).

`flash --data-dir DIR` takes jars from `DIR/java/`: a `.jar` with a `.jad` naming `Main-Class` is a
CLDC program, any other jar a MIDlet suite (`MIDlet-1` in the manifest).

### NuttX side

- The chip is `os/nuttx/arch/pmb887x/` and the board `os/nuttx/boards/pmb887x/`, both "custom"
  to NuttX. One board serves every phone: the configs `#include` boardgen's defconfig fragment, and
  the board's `Kconfig` declares its `CONFIG_FW89_*` options, since NuttX drops undeclared ones.
- A defconfig must spell out the custom chip and board options (`CONFIG_ARCH_CHIP_CUSTOM=y`, the
  `…_CUSTOM_DIR` paths and their `…_DIR_RELPATH=y`): `configure.sh` links those directories before
  `olddefconfig` fills in defaults.
- The chip compiles `hal/src/`, `platform/`, `os/nuttx/adapters/` (`hal_os.c` is hal/os.h on NuttX)
  and boardgen's `gen/board.c` with the include order of the [bare-metal
  image](testing.md#bare-metal-image); NuttX's `mkdeps` needs their `VPATH` entries relative.
- `hal/os.h`'s semaphores and mutexes are opaque storage of 48 bytes, so that `hal/` compiles
  without NuttX's headers.
- **Atomics:** the ARM926 has no exclusive load and store. C11's `atomic_int` and friends work,
  through helpers that disable interrupts; `atomic_flag`, the `__sync_*` built-ins and an atomic
  NAND don't link. Never share an atomic with the FIQ handler, which the helpers don't mask.
- The cache functions clean and invalidate lines; they don't drain the write buffer.
- With the MMU on, the vectors are at the high address and virtual address 0 is unmapped, so a NULL
  dereference is a data abort.
- `board_late_initialize()` mounts procfs and starts `/dev/keys` (`pmb887x_input.c`): a kernel
  thread runs platform/input and gives each open file its own queue of `struct input_event`. It
  mounts `/data` (`fw89_data.c`) and registers the card's block driver `/dev/mmcsd0`
  (`fw89_card.c`, over platform/sd); storaged mounts `/card`.
- Boot: head.S → `hal_boot_early()` → `fw89_os_start()` (`pmb887x_start.c`): console, MMU and
  caches, `.data`/`.bss`, banner, FIQ stack, then `nx_start` on the idle stack after `.bss`, and
  NuttX starts `fw89_main` (`services/init`).
- The display API for the UI is `platform/include/platform/display.h`, called directly (no NuttX
  LCD device): LVGL's flush callback passes its area and buffer to `display_flush_async()`.

### The UI's generated files

LVGL runs on its own thread, which reads `/dev/keys`, the bus and the debug commands between
`lv_timer_handler()` runs. The fonts, strings, theme and images are generated at build time
(`ui/ui.cmake`), by each density's `fontSource` and the tokens in `doc/ui/tokens.json`:

| What | Generator | From |
|---|---|---|
| Fonts, 240 × 320 | `tools/fonts/build_fonts.py` (lv_font_conv) | the Noto subsets in `assets/fonts/`, with the Phosphor icon font of `tools/ui/gen_icons.py` |
| App pictures | `tools/ui/gen_app_icons.py` | the text grids in `assets/icons/vinyl/apps/` |
| Fonts, 132 × 176 (1 bpp) | `tools/fonts/build_pixel_fonts.py` | the bitmap fonts in `assets/fonts/pixel/` named in `tools/fonts/pixel.toml`, with the pixel-art icons of `tools/ui/gen_pixel_icons.py` |
| Strings | `tools/i18n/gen_strings.py` (`--check` finds texts the sources name and no catalog has; `tools/i18n/check_buffers.py` finds fixed buffers too small for a language) | `assets/strings/<lang>.toml` |
| Theme | `tools/ui/gen_theme.py` | `doc/ui/tokens.json` |
| Wallpaper, boot image | `tools/ui/gen_images.py` | `doc/ui/tokens.json` |

`tools/fonts/subset.py` makes the font subsets from the ranges in `tools/fonts/fonts.toml`.
`build_fonts.py --density D --cost --out DIR` prints the flash cost of each Noto range;
`tools/fonts/check_glyphs.py` fails when a string uses a character the fonts of either density
don't have.

## RAM boot

`tools/fw89.py build --ram` and `--config bare --ram` build payloads that are loaded over the
serial cable into SDRAM and run without flashing FW89. Build options, the guarantees, what they
write, the command lines and the hardware steps are in [ramboot.md](ramboot.md); the boot ROM and
preloader facts in [hw/uart-boot.md](hw/uart-boot.md); the staged procedure for real phones in
[hardware-bringup.md](hardware-bringup.md).

### Flash installs

SGOLD2 builds publish one compact `FW89_<PHONE>_From_0008.bin` under each phone's build directory
(builds: `build/<phone>/`). See [SGOLD2 flash installs](install.md) for setup,
filenames, offsets and readback. The two phones sharing an image can have different erase block
sizes. RAM and diagnostic builds do not publish these files.

For the S66 application, use `--board sgold` and the [separate S66 kit](s66-flasher.md). It has the debug console, without the commands for chips only SGOLD2 has.

### Docker kit builds

Use a checkout with its submodules initialized (`git submodule update --init`),
Bash and Docker on Linux amd64 with 32-bit x86 support. The image runs
`scripts/setup-toolchain.sh` for you. Build all three shared installs with

```sh
tools/docker-kit.sh --kit ../my-kit
```

Select one firmware image with `--image sgold2-240x320` for EL71/E71,
`--image sgold2-132x176` for S75/S68/C81 or `--image sgold` for
[all supported SGOLD phones](sgold-port.md#phones). Repeat `--image` to build a subset.
Find the files in `../my-kit/flasher/` and logs in `build/docker/kit/logs/`.
The kit prints build stages and `tail -f` commands for each image. Run them from the
checkout root in another terminal. For example, to watch the SGOLD firmware build and
its NuttX compiler output together, run

```sh
tail -f build/docker/kit/logs/build-sgold.log build/docker/sgold/nuttx-sgold-full.log
```

Native builds use `build/` in place of `build/docker/`.

The default Docker run uses `--flasher-only` and mounts no dumps. It ignores
backup paths in the environment and `kit.env`. The launcher builds `fw89-kit`
using Docker's cache and runs as your user. Docker keeps its build files in `build/docker/`
because NuttX and CMake record absolute paths. It reuses local Osmocom and Agave downloads
when available and fetches missing sources on the first build.

Both launchers accept `--fullflash "/path/to/my phone.bin"` to detect a model
and use its verified stock resources. This selects the matching shared install.
Docker mounts the backup read-only once. Docker also accepts repeated
`--fullflash MODEL=PATH` arguments for multiple phones. For emulator runs
supply a backup for each selected emulator phone. A separate emulator base
is optional. Keep the backups and emulator output private.

Use `tools/docker-kit.sh --help` for the options of `tools/kit.py`. For modes other than
`--flasher-only`, point `--kit` at an existing hardware kit (default `../FW89-hw`). The image
does not include the external emulator. Use `--quick` for a kit rebuild without acceptance
tests, or run the native workflow below for those tests.

### Publish firmware and apps

From an FW89 checkout with the native kit toolchain and the sibling
`../fw89-store-backend` checkout (PHP and Composer dependencies installed), run:

```sh
tools/publish.py
```

With staged, unstaged or untracked changes, the command builds the current commit in a
temporary Git worktree. It runs `scripts/worktree-setup.sh` there and removes the worktree
afterwards, including on failure. Local edits stay in place and are excluded from the release.
The worktree uses the same path on each run so CMake can reuse its configuration. Its build
outputs stay in `build/publish-cache` between runs, including dry runs. The normal build
checks decide which images are current. Only one publisher can use this cache at a time.
If the build commits app version bumps, the command prints the local `fw89-publish-…` branch
that holds them. Merge that branch before the next release.

This builds the three shared images, their installers, system packages and Store manifests
with `tools/kit.py --flasher-only`. Testing builds allow unsaved layouts, including after app
version bumps. Stable builds require saved layouts. Publication skips emulator acceptance tests.
Run the release checks described in [testing.md](testing.md) first.
The default firmware channel is **testing**. Use `tools/publish.py --stable --version 0.2.1`
to publish a numbered stable release. The optional number labels the release. Without it
the Store uses the dated directory name. The app catalog is shared by both channels.

- `--dry-run` builds and compares without committing, staging live uploads or publishing.
  If patch bumps are needed it reports them and stops before the second build.
- `--store PATH` selects another store checkout. Publication runs on that filesystem.
  Use the checkout serving the website to update the live feeds.
- The Store compares app contents and listings with existing uploads. A changed FW89
  package that collides with a published version gets a patch bump in its tracked
  `fw89.json` (for example, 1.0 to 1.0.1). The command commits these bumps together
  locally and rebuilds the kit so the firmware and catalog agree. It never pushes.
  The commit remains if a later step fails. Update submodules and external projects
  in their own repositories.
- External apps use the Store's `sources.json` refs and configured environment files.
  Telegram builds from GitHub with the credentials in the store's sibling
  `../fw89-telegram/.env`. Compiled credentials are readable in downloads.

The command stages a dated release and changed app directories, then calls
`php bin/console store:publish` once. This validates and publishes **all** staged uploads,
including any already pending in the store. If validation fails the command restores
the previous uploads. A rerun with unchanged release manifests, version and catalog skips publication.

### The hardware kit

With the native toolchain, `tools/kit.py --kit ../my-kit --flasher-only` builds
the same generic files. This mode is automatic for a new directory. Explicitly
exported resource paths still apply, while backup paths from `kit.env` are ignored.
For an existing hardware kit with `vkp/build.py` (default `../FW89-hw`),
`tools/kit.py` without options updates RAM, flash and emulator files for all
supported phones from the current checkout.

- **RAM boot:** `<board>/fw89-<board>.bin` (S68: also `fw89-s68-cs2.bin`; S66: the
  application payload `s66/fw89-s66-app.bin`). None for the E71 and the C81: they are only flashed, the E71 with
  `e71.sh` in the kit (both 64 MiB chips, 0020:8819 and 0089:887E).
- **Memory card** (only with `--sdcard`): `sdcard/<board>/fw89.img`, the same payload, keeping the
  image it replaces as `fw89-previous.img`. Only the EL71 and S75 have the stock patch that boots it
  (`vkp/`).
- **Flash** files go in `flasher/<image>/`. A shared image's install is two files, always written together
  ([install.md](install.md#the-apps-area-file-d111)): the core, the image itself,
  `FW89-<revision>_<PHONES>_From_0008.bin`, written at 0x80000; and the apps area,
  `FW89-<revision>_<PHONES>_Apps1_From_<addr>.bin`, the preinstalled packages and otherwise erased,
  to the end of the apps area (`tools/apps_image.py`). The kit also writes both as one file,
  `FW89-<revision>_<PHONES>_Full_From_0008.bin`: the core at 0x80000, erased up to the apps file's
  address, then the apps file, so one write at 0x80000 reflashes a phone from any older flash map.
  For an update without a cable it writes the core as `FW89-<revision>_<PHONES>.upd89` and every
  default package as one `FW89-<revision>_<PHONES>_Apps.pkg89`.
  The SGOLD phones share one set ([sgold-install.md](sgold-install.md)): `FW89-<revision>_SGOLD_Firmware_From_0084.bin`,
  the apps file for layout A, `FW89_SGOLD_Start-1_From_0008.bin`, which is the same in every build,
  and the default packages, `FW89-<revision>_SGOLD_Apps.pkg89` and `…_SGOLD_Java.pkg89`, two files so
  that Java can be left out. `…_SGOLD_CJK_font.so` is the Chinese, Japanese and Korean font, for which the 8 MiB apps area
  has no room beside all the default packages. `…_SGOLD_Extra_video_codecs.pkg89` is FFmpeg's second package
  ([video.md](video.md#two-packages)), which a running S66 can install, and `…_SGOLD_SSH_server.pkg89` the SSH server
  ([pan-ssh.md](pan-ssh.md#the-package)), which it can too. FFmpeg itself and Agave have no such file:
  a running S66 lacks the memory that their install takes, so they come with the install files only. There is no
  Full file. `FW89-<revision>_SGOLD.upd89` is the core for every SGOLD phone
  ([updates.md](updates.md#sgold)).
- **Emulator:** the whole flash, `emu/fw89-<board>-emu.bin` (not the S66).

Verify the flash files from their folder with `sha256sum -c SHA256SUMS`. Their names carry the short
Git hash at the start of the run, and `-dirty` for local edits.

Up to 16 targets build at once (`--jobs N`), each with a share of the CPUs. Fresh trees reuse
Git archives under `build/nuttx-archives/` keyed by submodule commit. The kit builds each shared
image once. The emulator tests then cover RAM boot on the EL71, S75 and S68, card boot on the
EL71 and S75 with `--sdcard`, and the S66 full image; a failure is retried once alone. The kit
installs passing boards, publishes flash files only if all selected boards passed, updates the
checksums and writes `BUILD.txt`. Logs are in `build/kit/logs/`.

- `--quick` skips the emulator tests and publishes each completed output immediately. Images that
  are up to date are only packed, as in every build. A changed one reuses its NuttX export if the
  export's own inputs and files match, a phoneME VM that passes `--check-prebuilt` and the shared
  MIDP jar.
- `--image sgold2-240x320` selects the shared firmware and both EL71 and E71 kit targets.
  The `sgold` image uses S66 for hardware kit tests and produces the universal SGOLD install.
- `--board el71` limits a run to one phone and its shared flash image. Repeat for more phones.
- `--ram-only`, `--emu-only` and `--flasher-only` are quick updates of one kind of output.
  `--ram-only` includes the loader and accepts `--sdcard`.
- `--loader-only` updates just the serial loader and the board launchers, without image builds or
  tests. The kit tests full RAM images through the staged ram89 uploader using `FW89_RAM_LOADER`;
  see [RAM boot](ramboot.md#hardware-kit-serial-upload) for the original loader.
- **Fullflashes** come from `FW89_FULLFLASH_<B>` (the tests' base, the owner's firmware) and
  `FW89_EMU_FULLFLASH_<B>` (the emulator image's base), set in the environment or in the kit's
  `kit.env`. The SGOLD image also takes DSP streams from other SGOLD phones' dumps, if named
  ([sgold-port.md](sgold-port.md)); the other streams are bundled.

## Worktrees

Parallel work happens in worktrees, each on its own branch:

```sh
git -C /workspace/FW89 worktree add -b fw89-<name> /workspace/FW89-wt/<name> main
cd /workspace/FW89-wt/<name>
scripts/worktree-setup.sh
scripts/setup-toolchain.sh
```

`scripts/worktree-setup.sh` initialises each submodule with `git submodule update --init
--reference <main tree's submodule>`, so the worktree borrows the main tree's objects and only
commits the main tree lacks are fetched. It links the main tree's `.venv`, the tools'
`node_modules` and the source caches `build/osmocom-src` and `build/nuttx-archives`, and creates
`tmp/` (gitignored, for temporary files). It is safe to rerun. In the main tree or a plain clone it
just initialises the submodules.

Because the worktree borrows objects, the main tree's submodule checkouts must stay in place
(don't `git submodule deinit` them in the main tree while worktrees exist).

### Removing stale worktrees

`scripts/worktree-prune.py` lists the worktrees and says for each why it stays; `--remove`
deletes the stale ones and `--delete-branches` their merged branches (`git branch -d`). A
worktree is stale only when nothing would be lost and nobody uses it: not locked, HEAD on main,
`git status` clean (ignored build output aside), every HEAD, branch, tag and stash of its
submodules (nested ones too) also in the main tree's submodule or on a branch of the submodule's
remote (a commit made in a worktree's submodule lives only there), no process inside it, and no git
activity for `--min-age` hours (12 by default, so a new worktree whose branch has no commits yet
stays). Keep one for good with `git worktree lock --reason "…" <path>`.

Build folders are a cache: a `build/<name>` folder that no build has touched for `--build-max-age`
days (2 by default) goes too, and so does an emulator test's folder (under `build/run`,
`build/check`, or with a `flash.bin` in an image's folder) after `--run-max-age` days (1 by
default), in the main tree and every worktree that isn't locked, unless a process uses it.
Folders that are only read once made and are costly to make again stay (`SOURCE_CACHES` in the
script). `--install-hook` adds a post-merge hook that runs `--remove --delete-branches` in the
background after every merge, logging to `.git/worktree-prune.log`.
