#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FW89 lint: layering, SPDX lines, the blob guard and FW89_VAR's root (D113).

  lint.py               scan the repository (tracked and untracked, not ignored files)
  lint.py --root DIR    scan every file under DIR as if DIR were the repository root
  lint.py --self-test   run each case in test/lint/ and check that its EXPECT rules fire

Rules are described in doc/testing.md.
"""

import argparse
import fnmatch
import hashlib
import os
import posixpath
import re
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
HASH_LIST = REPO / "scripts" / "blob-hashes.txt"
ALLOWLIST = REPO / "scripts" / "blob-allowlist.txt"
SELF_TEST_DIR = REPO / "test" / "lint"

EXCLUDED_DIRS = ("third_party/", "test/lint/")
MAX_SIZE = 512 * 1024
SIZE_EXEMPT_DIRS = ("third_party/", "test/fixtures/")
FORBIDDEN_NAMES = ("user-rom*", "*.bin", "*.fbk", "*.esn")

SPDX_SUFFIXES = {".c", ".h", ".S", ".py", ".ts", ".mjs", ".sh", ".cmake", ".asm", ".inc", ".ld",
                 ".patch"}
SPDX_NAMES = {"CMakeLists.txt"}
SPDX_SEARCH_LINES = 20
SPDX_RE = re.compile(r"SPDX-License-Identifier:\s*\S")

C_SUFFIXES = {".c", ".h", ".S", ".s", ".cc", ".cpp", ".hpp"}
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')

NUTTX_INCLUDE_RE = re.compile(r"^(nuttx|arch)/")
NUTTX_ALLOWED = ("os/", "test/host/fat/", "test/host/sieffs/")

# The bsp's generated register headers and FW89's shim over them (hal/regs/pmb887x.h).
REGS_INCLUDE_RE = re.compile(
    r"(^|/)regs/"
    r"|(^|/)gen/(cpu|dsp|board\w*|peripheral/.+)\.h$"
    r"|(^|/)pmb887[0-9x]\w*\.h$"
)
# Bare-metal emulator test programs that drive the hardware without FW89's layers, and the HAL
# tests, which check the register state the HAL leaves. The layer-1 emulator tests go through
# hal/tpu and hal/rf (since the GSM task), so they are not on this list. test/host/hal/fake/ puts
# the register macros on a host test's own register file, for hal/ sources built on the host.
REGS_ALLOWED = ("hal/", "os/nuttx/arch/", "test/emu/el71/dsp-hello/", "test/hal/",
                "test/host/hal/fake/")
# A register reached without the headers: a volatile pointer cast of an address in the
# peripheral space, where every PMB887x register block lies (0xF0000000 up).
REGS_CAST_RE = re.compile(r"\(\s*volatile[^)]*\*\s*\)\s*\(?\s*0x[Ff][0-9A-Fa-f]{7}")

# D113: FW89's own files live under one root, spelled out only in these files: the firmware's
# header, the SDK's (apps see nothing else), Java's options class and the SSH paths in Kconfig.
FW89VAR_RE = re.compile(r'"/(data|card)/fw89var\b')
FW89VAR_HEADER = "platform/include/platform/paths.h"
FW89VAR_ROOT_RE = re.compile(r'^#define FW89_VAR\s+"([^"]+)"', re.M)
FW89VAR_ALLOWED = (FW89VAR_HEADER, "sdk/include/fw89/fs.h",
                   "services/java/midp/src/fw89/midp/Centre.java",
                   "os/nuttx/boards/pmb887x/configs/common/pan.defconfig")
FW89VAR_DIRS = ("apps/", "hal/", "lib/", "os/", "platform/", "sdk/", "services/", "ui/")


def check_fw89var(root, rel, text, out):
    """Code names FW89_VAR's root only through the headers (D113); the other copies match it."""
    if not rel.startswith(FW89VAR_DIRS):
        return
    hits = [(no, line) for no, line in enumerate(text.splitlines(), 1) if FW89VAR_RE.search(line)]
    if rel not in FW89VAR_ALLOWED:
        for no, _ in hits:
            out.append(Violation("fw89var-path", rel, no,
                "\"/data/fw89var...\" or \"/card/fw89var...\" spelled out: use FW89_VAR "
                "or FW89_CARD_VAR (platform/paths.h), or "
                "FW89_FOLDER_SYSTEM (fw89/fs.h)"))
        return
    header = root / FW89VAR_HEADER
    m = FW89VAR_ROOT_RE.search(header.read_text()) if header.is_file() else None
    for no, line in hits:
        if '"/card/' in line:
            if rel != FW89VAR_HEADER:
                out.append(Violation("fw89var-path", rel, no,
                    "\"/card/fw89var...\" spelled out: use FW89_CARD_VAR (platform/paths.h)"))
            continue
        if m and f'"{m.group(1)}' not in line:
            out.append(Violation("fw89var-path", rel, no,
                f"the root differs from FW89_VAR in {FW89VAR_HEADER} ({m.group(1)})"))


# C17 and POSIX.1-2017 headers: the only system headers apps/ may include besides <fw89/...>.
LIBC_POSIX_HEADERS = set("""
assert.h complex.h ctype.h errno.h fenv.h float.h inttypes.h iso646.h limits.h locale.h math.h
setjmp.h signal.h stdalign.h stdarg.h stdatomic.h stdbool.h stddef.h stdint.h stdio.h stdlib.h
stdnoreturn.h string.h tgmath.h threads.h time.h uchar.h wchar.h wctype.h
aio.h arpa/inet.h cpio.h dirent.h dlfcn.h fcntl.h fmtmsg.h fnmatch.h ftw.h glob.h grp.h iconv.h
langinfo.h libgen.h monetary.h mqueue.h ndbm.h net/if.h netdb.h netinet/in.h netinet/tcp.h
nl_types.h poll.h pthread.h pwd.h regex.h sched.h search.h semaphore.h spawn.h strings.h
sys/ipc.h sys/mman.h sys/msg.h sys/resource.h sys/select.h sys/sem.h sys/shm.h sys/socket.h
sys/stat.h sys/statvfs.h sys/time.h sys/times.h sys/types.h sys/uio.h sys/un.h sys/utsname.h
sys/wait.h syslog.h tar.h termios.h ulimit.h unistd.h utime.h utmpx.h wordexp.h
""".split())


class Violation:
    def __init__(self, rule, path, line, message):
        self.rule, self.path, self.line, self.message = rule, path, line, message

    def __str__(self):
        where = f"{self.path}:{self.line}" if self.line else self.path
        return f"{self.rule}: {where}: {self.message}"


def read_list(path):
    if not path.exists():
        return []
    entries = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.split("#", 1)[0].strip()
        if line:
            entries.append(line)
    return entries


def load_hashes():
    hashes = set()
    for entry in read_list(HASH_LIST):
        digest = entry.split()[0].lower()
        if not re.fullmatch(r"[0-9a-f]{64}", digest):
            sys.exit(f"lint: bad SHA-256 in {HASH_LIST}: {entry}")
        hashes.add(digest)
    return hashes


def repo_files():
    out = subprocess.run(
        ["git", "-C", str(REPO), "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
        check=True, capture_output=True).stdout
    files = sorted({p for p in out.decode("utf-8").split("\0") if p})
    return [p for p in files if not p.startswith(EXCLUDED_DIRS)]


def tree_files(root):
    files = []
    for dirpath, _, names in os.walk(root):
        for name in names:
            rel = Path(dirpath, name).relative_to(root).as_posix()
            if rel != "EXPECT":
                files.append(rel)
    return sorted(files)


def lib_header(root, inc):
    """True if inc names a public header of a library under lib/ (lib/<name>/include/<inc>)."""
    lib = root / "lib"
    return lib.is_dir() and any((d / "include" / inc).is_file() for d in lib.iterdir())


def lib_include_ok(root, rel, bracket, inc):
    if inc in LIBC_POSIX_HEADERS or lib_header(root, inc):
        return True
    if bracket == '"':
        target = posixpath.normpath(posixpath.join(posixpath.dirname(rel), inc))
        return target.startswith("lib/") and (root / target).is_file()
    return False


def check_includes(root, rel, text, out):
    in_apps = rel.startswith("apps/")
    in_lib = rel.startswith("lib/")
    app_dir = "/".join(rel.split("/")[:2]) + "/" if rel.count("/") >= 2 else "apps/"
    for lineno, line in enumerate(text.splitlines(), 1):
        if REGS_CAST_RE.search(line) and not rel.startswith(REGS_ALLOWED):
            out.append(Violation("layering-regs", rel, lineno,
                "register address cast outside " + ", ".join(REGS_ALLOWED)))
        m = INCLUDE_RE.match(line)
        if not m:
            continue
        bracket, inc = m.groups()
        if NUTTX_INCLUDE_RE.match(inc) and not rel.startswith(NUTTX_ALLOWED):
            out.append(Violation("layering-nuttx", rel, lineno,
                f"NuttX header {inc} included outside " + ", ".join(NUTTX_ALLOWED)))
        if REGS_INCLUDE_RE.search(inc) and not rel.startswith(REGS_ALLOWED):
            out.append(Violation("layering-regs", rel, lineno,
                f"register header {inc} included outside " + ", ".join(REGS_ALLOWED)))
        reported = NUTTX_INCLUDE_RE.match(inc) or REGS_INCLUDE_RE.search(inc)
        if rel.startswith("hal/") and "platform" in inc.split("/"):
            out.append(Violation("layering-hal", rel, lineno,
                f"hal/ may not include platform headers: {inc}"))
        if in_lib and not reported and not lib_include_ok(root, rel, bracket, inc):
            out.append(Violation("layering-lib", rel, lineno,
                f"lib/ may include only libc/POSIX headers and lib/ headers, not {inc}"))
        if in_apps:
            if bracket == "<":
                if not inc.startswith("fw89/") and inc not in LIBC_POSIX_HEADERS:
                    out.append(Violation("layering-apps", rel, lineno,
                        f"apps/ may include only <fw89/...> and libc/POSIX headers, not <{inc}>"))
            else:
                target = posixpath.normpath(posixpath.join(posixpath.dirname(rel), inc))
                if not target.startswith(app_dir):
                    out.append(Violation("layering-apps", rel, lineno,
                        f'"{inc}" is outside the app\'s own directory {app_dir}'))


def check_file(root, rel, hashes, allow, out):
    path = root / rel
    name = posixpath.basename(rel)
    allowed = any(fnmatch.fnmatchcase(rel, pat) for pat in allow)

    if not allowed and any(fnmatch.fnmatchcase(name.lower(), pat) for pat in FORBIDDEN_NAMES):
        out.append(Violation("blob-name", rel, 0,
            "file name matches a forbidden pattern (" + ", ".join(FORBIDDEN_NAMES) + ")"))
    if path.is_symlink() or not path.is_file():
        return

    size = path.stat().st_size
    if size > MAX_SIZE and not allowed and not rel.startswith(SIZE_EXEMPT_DIRS):
        out.append(Violation("blob-size", rel, 0,
            f"{size} bytes is over {MAX_SIZE}; add it to {ALLOWLIST.relative_to(REPO)} "
            "if it really belongs in the repository"))

    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() in hashes:
        out.append(Violation("blob-hash", rel, 0,
            f"SHA-256 is listed in {HASH_LIST.relative_to(REPO)} (vendor data)"))

    suffix = posixpath.splitext(name)[1]
    if suffix in SPDX_SUFFIXES or name in SPDX_NAMES:
        head = data.decode("utf-8", "replace").splitlines()[:SPDX_SEARCH_LINES]
        if not any(SPDX_RE.search(line) for line in head):
            out.append(Violation("spdx", rel, 0,
                f"no SPDX-License-Identifier line in the first {SPDX_SEARCH_LINES} lines"))
    if suffix in C_SUFFIXES:
        check_includes(root, rel, data.decode("utf-8", "replace"), out)
    if suffix in C_SUFFIXES or suffix == ".java" or name.endswith("defconfig"):
        check_fw89var(root, rel, data.decode("utf-8", "replace"), out)
    if b"\0" not in data[:8192]:
        for no, line in enumerate(data.decode("utf-8", "replace").splitlines(), 1):
            if line.startswith(("<<<<<<< ", ">>>>>>> ")):
                out.append(Violation("merge-marker", rel, no, "unresolved merge conflict marker"))
                break


def scan(root, files):
    hashes = load_hashes()
    allow = read_list(ALLOWLIST)
    out = []
    for rel in files:
        check_file(root, rel, hashes, allow, out)
    return out


def self_test():
    cases = sorted(d for d in SELF_TEST_DIR.iterdir() if (d / "EXPECT").is_file())
    if not cases:
        print(f"lint self-test: no cases in {SELF_TEST_DIR}")
        return 1
    failed = 0
    for case in cases:
        expected = set(read_list(case / "EXPECT"))
        if expected == {"pass"}:
            expected = set()
        found = {v.rule for v in scan(case, tree_files(case))}
        label = ", ".join(sorted(expected)) or "clean"
        if found == expected:
            print(f"  self-test {case.name}: ok ({'caught ' + label if expected else label})")
        else:
            failed += 1
            print(f"  self-test {case.name}: FAIL, expected {sorted(expected)}, got {sorted(found)}")
    return 1 if failed else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--root", type=Path, help="scan all files under this directory")
    group.add_argument("--self-test", action="store_true", help="run the cases in test/lint/")
    args = parser.parse_args()

    if args.self_test:
        return self_test()
    root = args.root.resolve() if args.root else REPO
    files = tree_files(root) if args.root else repo_files()
    violations = scan(root, files)
    for v in violations:
        print(f"  {v}")
    if violations:
        print(f"lint: {len(violations)} violation(s) in {len(files)} files")
        return 1
    print(f"  {len(files)} files, no violations")
    return 0


if __name__ == "__main__":
    sys.exit(main())
