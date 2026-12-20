# SPDX-License-Identifier: MIT
"""Host tools built on first use (storetool, sieeeprom, mksieffs, sieffsimg), safe when several
builds and tests run at once (scripts/check.sh): one process builds while the others wait on a
lock, and the tool is compiled to a temporary name and renamed into place, so a process running
the old binary never meets a half-written one ("Text file busy")."""
import fcntl
import os
import subprocess
from pathlib import Path


def stale(out, sources):
    out = Path(out)
    return not out.exists() or any(Path(s).stat().st_mtime > out.stat().st_mtime for s in sources)


def build(out, sources, compile_cmd, **run_args):
    """OUT, rebuilt when missing or older than SOURCES by COMPILE_CMD (a command list without
    the output: "-o TEMP" is appended). Returns OUT."""
    out = Path(out)
    if not stale(out, sources):
        return out
    out.parent.mkdir(parents=True, exist_ok=True)
    with open(out.with_name(out.name + '.lock'), 'a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if stale(out, sources):
            tmp = out.with_name(f'.{out.name}.{os.getpid()}')
            try:
                subprocess.run([*map(str, compile_cmd), '-o', str(tmp)], check=True, **run_args)
                os.replace(tmp, out)
            finally:
                tmp.unlink(missing_ok=True)
    return out
