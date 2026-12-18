#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compiler launcher that enforces the layering table (doc/architecture.md#layers) in the build.

  check_includes.py --layer lib|services|init|sdk|ui|apps --root ROOT --nuttx-include DIR -- CC ARGS...

The top-level CMakeLists.txt puts it in front of the compiler for every FW89 target. Before the
compiler runs, it reads the source file's #include lines and those of every FW89 header they
reach, resolves each one with the compiler's own search path (-iquote, -I, -isystem,
-idirafter) and refuses the compile if a header resolves outside what the layer may include:

  every layer  never NuttX's own headers (DIR/nuttx/, DIR/arch/), hal/, os/ or the bsp
  lib          lib/
  services     lib/, services/, platform/include/, third_party/
  init         as services, plus ui/include/ (services/init starts the UI and passes it the
               UI's console commands) and sdk/include/fw89/ (the debug builds' TLS test server
               shares the SDK's TLS client's calls)
  sdk          lib/, services/, platform/include/ and sdk/ (sdk/src implements the SDK calls
               outside the UI; the TLS client asks the RTC whether the clock was set), Mbed
               TLS's and lodepng's headers (the TLS client, fw89_inflate)
  ui           as services, plus ui/ and sdk/ (ui/ implements the SDK's UI calls)
  apps         sdk/include/fw89/ and the app's own directory apps/<app>/

Headers outside ROOT (the export's POSIX headers, GCC's) are always allowed. NuttX's POSIX
headers include <nuttx/...> themselves, so include paths alone can't keep NuttX out
(doc/spikes/S0.1-nuttx.md, export caveat 5); this reads the text instead of the preprocessor's
output, which also catches an include the preprocessor skips because its guard is already set.
Lines inside #if blocks count too. scripts/lint.py checks the same rules over the whole tree.
"""

import os
import re
import sys
from pathlib import Path

INCLUDE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')
ALLOWED = {
    'lib': ['lib/'],
    'services': ['lib/', 'services/', 'platform/include/', 'third_party/'],
    'init': ['lib/', 'services/', 'platform/include/', 'third_party/', 'ui/include/',
             'sdk/include/fw89/'],
    'sdk': ['lib/', 'services/', 'platform/include/', 'sdk/', 'third_party/mbedtls/include/',
            'third_party/lodepng/'],
    'ui': ['lib/', 'services/', 'platform/include/', 'third_party/', 'ui/', 'sdk/'],
    'apps': ['sdk/include/fw89/'],
}
NEVER = ['hal/', 'os/', 'third_party/bsp/']


def parse_args(argv):
    opts, i = {}, 0
    while i < len(argv) and argv[i] != '--':
        key = argv[i].lstrip('-').replace('-', '_')
        opts[key] = argv[i + 1]
        i += 2
    return opts, argv[i + 1:]


def search_path(cc_args):
    """(source file, quote-only directories, directories for both kinds), in search order. GCC
    searches -I before -isystem before -idirafter, whatever their order on the command line."""
    dirs = {'-iquote': [], '-I': [], '-isystem': [], '-idirafter': []}
    source, args = None, iter(cc_args)
    for arg in args:
        if arg == '-c':
            source = Path(next(args))
            continue
        for flag, dest in dirs.items():
            if arg == flag:
                dest.append(Path(next(args)))
                break
            if arg.startswith(flag):
                dest.append(Path(arg[len(flag):]))
                break
    return source, dirs['-iquote'], dirs['-I'] + dirs['-isystem'] + dirs['-idirafter']


def resolve(name, kind, current, quote, angle):
    dirs = ([current.parent] + quote + angle) if kind == '"' else angle
    for d in dirs:
        p = d / name
        if p.is_file():
            return p.resolve()
    return None


def rel_to(path, root):
    try:
        return path.relative_to(root).as_posix()
    except ValueError:
        return None


def main():
    opts, cc = parse_args(sys.argv[1:])
    layer, root = opts['layer'], Path(opts['root']).resolve()
    nuttx = Path(opts['nuttx_include']).resolve()
    source, quote, angle = search_path(cc)
    if source is None:
        os.execvp(cc[0], cc)
    source = source.resolve()
    src_rel = rel_to(source, root) or ''
    allowed = list(ALLOWED[layer])
    if layer == 'apps':
        allowed.append('/'.join(src_rel.split('/')[:2]) + '/')
    errors, seen, todo = [], {source}, [source]
    while todo:
        cur = todo.pop()
        for n, line in enumerate(cur.read_text(errors='replace').splitlines(), 1):
            m = INCLUDE.match(line)
            if not m:
                continue
            path = resolve(m.group(2), m.group(1), cur, quote, angle)
            if path is None:
                continue
            spelled = f'{m.group(1)}{m.group(2)}{">" if m.group(1) == "<" else chr(34)}'
            where = f'{cur}:{n}'
            in_nuttx = rel_to(path, nuttx)
            if in_nuttx is not None and in_nuttx.split('/')[0] in ('nuttx', 'arch'):
                errors.append(f'{where}: error: layering ({layer}): #include {spelled} is a NuttX '
                              'header; only os/ may include NuttX headers')
                continue
            if in_nuttx is not None:
                continue
            r = rel_to(path, root)
            if r is None or r.startswith('build/'):
                continue
            if any(r.startswith(p) for p in NEVER) or not any(r.startswith(p) for p in allowed):
                errors.append(f'{where}: error: layering ({layer}): #include {spelled} resolves to '
                              f'{r}, which the {layer} layer may not include '
                              '(doc/architecture.md#layers)')
                continue
            if not r.startswith('third_party/') and path not in seen:
                seen.add(path)
                todo.append(path)
    if errors:
        print('\n'.join(errors), file=sys.stderr)
        sys.exit(1)
    os.execvp(cc[0], cc)


if __name__ == '__main__':
    main()
