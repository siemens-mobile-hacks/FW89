# SPDX-License-Identifier: MIT
"""Source-level compatibility checks against the last published SDK for a platform."""
import re
from pathlib import Path

import gen_api_table as api


# Public functions removed on purpose. Packages that import one have to be released again.
REMOVED = {'fw89_device_info'}  # 0.106


def snapshot(sdk):
    """Keep readable declarations in the SDK build directory, out of the phone metadata."""
    public, errors = api.prototypes(api.INCLUDE)
    if errors:
        raise ValueError(errors[0])
    functions = {name: decl for name, decl, _ in public}
    internal = set(api.libc_names(api.FIRMWARE))
    private = {}
    types = {}
    root = Path(__file__).resolve().parents[2]
    headers = list(api.contract_headers(api.INCLUDE))
    for folder in ('services', 'platform', 'hal', 'lib', 'ui'):
        headers.extend(sorted((root / folder).rglob('*.h')))
    expression = re.compile(r'\b(' + '|'.join(map(re.escape, sorted(internal))) + r')\s*\(')
    for header in headers:
        text = api.strip(header.read_text())
        if expression.search(text):
            for st in api.statements(text):
                match = expression.search(st)
                if match and '{' not in st and not st.startswith(('static ', 'typedef ')):
                    private[match[1]] = st
        for kind, name, fields in re.findall(r'\b(struct|enum|union)\s+(\w+)\s*\{(.*?)^\}', text, re.S | re.M):
            types[f'{kind} {name}'] = ' '.join(fields.split())
    used = {}
    todo = list(private.values())
    while todo:
        for name in re.findall(r'\b(?:struct|enum|union) \w+', todo.pop()):
            if name in types and name not in used:
                used[name] = types[name]
                todo.append(types[name])
    return dict(sdk=sdk, public=functions, private=private, structures=used,
                internal=sorted(internal), libc=sorted(api.libc_names(api.LIBC)))


def compare(old, new):
    if old == new:
        return
    if int(new['sdk'].split('.')[0]) > int(old['sdk'].split('.')[0]):
        return
    for group in ('public', 'private', 'structures'):
        for name, signature in old[group].items():
            if group == 'public' and name in REMOVED:
                continue
            if new[group].get(name) != signature:
                raise ValueError(f'{group}: {name} changed or disappeared. Keep the old interface '
                                 'and add the new one under a new name')
    for group in ('internal', 'libc'):
        gone = set(old[group]) - set(new[group])
        if gone:
            raise ValueError(f'{group}: missing exports {sorted(gone)}')
    if tuple(map(int, new['sdk'].split('.'))) <= tuple(map(int, old['sdk'].split('.'))):
        raise ValueError('raise FW89_SDK_VERSION for new public or internal exports')
