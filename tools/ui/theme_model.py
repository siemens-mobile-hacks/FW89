# SPDX-License-Identifier: MIT
"""The colour schemes: 7cmOS's semantic tokens and built-in palettes, and FW89's own look.

doc/ui/themes/ holds 7cmOS's data, unchanged: tokens.json (each token and what it falls back to),
palettes.json (nine schemes by their anchor colours) and mint.json (the base of Mint, Blue, Violet
and Amber). FW89's scheme is doc/ui/tokens.json "color" with FW89_OVERRIDES. gen_theme.py writes
them as tables that ui/theme/scheme.c resolves on the phone; user_palettes() is the same
resolution of a .7cscheme file in Python, which test/host/ui/test_scheme.py compares with it.
"""
import json
import re
from pathlib import Path

DOC = Path(__file__).resolve().parents[2] / 'doc/ui'
COLOR = re.compile(r'#[0-9A-Fa-f]{6}(?:[0-9A-Fa-f]{2})?\Z')
ALPHA = {'dialog.scrim', 'statusbar.background'}
MODES = ('dark', 'light')
FILE_MAX = 65536

# The palette's roots that follow a token a file sets.
ROOT_TOKENS = {
    'bg': 'surface.primary', 'surface': 'surface.secondary', 'raised': 'surface.raised',
    'text': 'text.primary', 'text2': 'text.secondary', 'text3': 'text.tertiary',
    'accent': 'accent.primary', 'onAccent': 'accent.foreground',
    'accentSoft': 'accent.muted', 'line': 'border.primary',
    'ok': 'semantic.success', 'warn': 'semantic.warning', 'danger': 'semantic.error',
}

# Foreground, background, the least contrast.
CHECKS = (
    ('text.primary', 'surface.primary', 4.5),
    ('text.secondary', 'surface.primary', 4.5),
    ('text.secondary', 'surface.secondary', 4.5),
    ('accent.secondary', 'surface.primary', 4.5),
    ('accent.secondary', 'surface.secondary', 4.5),
    ('accent.secondary', 'dialog.background', 3),
    ('header.foreground', 'header.background', 4.5),
    ('header.badge.foreground', 'header.badge.background', 4.5),
    ('softbar.foreground', 'softbar.background', 4.5),
    ('softbar.center_icon', 'softbar.background', 3),
    ('list.foreground', 'list.background', 4.5),
    ('list.icon', 'list.background', 3),
    ('list.selection.foreground', 'list.selection.background', 4.5),
    ('list.selection.icon', 'list.selection.background', 3),
    ('menu.selection.foreground', 'menu.selection.background', 4.5),
    ('menu.selection.border', 'menu.background', 3),
    ('menu.selection.border', 'menu.selection.background', 3),
    ('statusbar.foreground', 'statusbar.background', 3),
    ('statusbar.foreground_muted', 'statusbar.background', 3),
    ('statusbar.warning', 'statusbar.background', 3),
    ('statusbar.critical', 'statusbar.background', 3),
    ('semantic.success', 'surface.primary', 3),
    ('semantic.warning', 'surface.primary', 3),
    ('semantic.error', 'surface.primary', 3),
    ('input.foreground', 'input.background', 4.5),
    ('input.placeholder', 'input.background', 4.5),
    ('input.focus_border', 'input.background', 3),
    ('dialog.foreground', 'dialog.background', 4.5),
    ('dialog.secondary_foreground', 'dialog.background', 4.5),
    ('toast.foreground', 'toast.background', 4.5),
    ('toast.icon', 'toast.background', 3),
    ('dialer.number', 'dialer.background', 4.5),
    ('media.foreground', 'media.background', 4.5),
)


def tokens():
    return json.loads((DOC / 'themes/tokens.json').read_text())


def rgb(color):
    return tuple(int(color[i:i + 2], 16) for i in (1, 3, 5))


def mix(x, y, weight):
    return '#' + ''.join(f'{round(a + (b - a) * weight):02X}' for a, b in zip(rgb(x), rgb(y)))


def luminance(color):
    channels = [ch / 255 for ch in rgb(color)]
    channels = [(ch / 12.92 if ch <= .04045 else ((ch + .055) / 1.055) ** 2.4) for ch in channels]
    return sum(ch * weight for ch, weight in zip(channels, (.2126, .7152, .0722)))


def contrast(a, b):
    a, b = luminance(a), luminance(b)
    return (max(a, b) + .05) / (min(a, b) + .05)


def readable(color, backgrounds, ratio, dark):
    """color, moved towards white (dark) or black until it has the contrast on every background."""
    end = '#FFFFFF' if dark else '#000000'
    for i in range(101):
        candidate = mix(color, end, i / 100) if i else color
        if all(contrast(candidate, bg) >= ratio for bg in backgrounds):
            return candidate
    raise ValueError(f'unreadable color {color} on {backgrounds}')


def authored_variant(ident, colors, dark):
    """The roots and overrides 7cmOS derives from a scheme's anchor colours."""
    bg, surface = colors['surface.primary'], colors['surface.secondary']
    raised = mix(bg, '#FFFFFF', .10 if dark else .70)
    fg = colors['text.primary']
    secondary = readable(colors['text.secondary'], (bg, surface, raised), 4.7, dark)
    accent, accent_text = colors['accent.primary'], colors['accent.foreground']
    accent = readable(accent, (accent_text,), 4.65, luminance(accent_text) < .20)
    focus = readable(colors['accent.border'], (bg, colors['accent.muted'], surface), 3.2, dark)
    ink = readable(colors['accent.border'], (bg, surface, raised), 4.7, dark)
    seeds = ('#79D8AF', '#FFC578', '#FF8490') if dark else ('#176444', '#854900', '#A51C35')
    ok, warn, danger = (readable(c, (bg, surface, raised), 4.7, dark) for c in seeds)
    high = ident == 'high_contrast'
    roots = {
        'bg': bg, 'surface': surface, 'raised': raised, 'bar': surface,
        'line': colors['border.primary'], 'text': fg, 'text2': secondary, 'text3': secondary,
        'accent': accent, 'onAccent': accent_text, 'accentSoft': colors['accent.muted'],
        'ok': ok, 'warn': warn, 'danger': danger,
        'scrim': '#000000A6' if dark else '#11131680',
        'wallTop': bg, 'wallBottom': bg if high else mix(bg, surface, .75),
        'wallGlow': bg if high else ink, 'bootGlow': fg,
    }
    overrides = {
        'accent.secondary': ink, 'accent.border': focus,
        'border.focus': focus, 'statusbar.outline': focus,
        'input.focus_border': focus, 'list.selection.border': focus, 'dialog.border': focus,
        'idle.transport_active': ink,
        'idle.clock_on_dark': '#FFFFFF', 'idle.clock_on_light': '#152124',
    }
    return roots, overrides


def fw89_overrides(roots):
    """Where FW89's own look differs from the tokens' fallbacks: the menu's focus is the accent bar
    of every list, its icons are in the accent, and a call's state is in one colour."""
    return {
        'menu.icon': roots['accent'], 'menu.selection.background': roots['accent'],
        'menu.selection.foreground': roots['onAccent'], 'menu.selection.icon': roots['onAccent'],
        'menu.selection.border': roots['accent'],
        'call.active': roots['text2'], 'call.incoming': roots['text2'], 'call.outgoing': roots['text2'],
    }


# The first of schemes(), made of 19 roots only. They draw secondary text on the focus bar as a
# paler main text (doc/ui/README.md, "Focus") and nothing behind the status bar.
PLAIN = 5


def schemes():
    """The built-in schemes in the order Settings lists them: (id, name, {mode: (roots,
    overrides)}). A name with a dot is a string's key."""
    color = json.loads((DOC / 'tokens.json').read_text())['color']
    out = [('builtin.fw89', 'FW89', {m: (color[m], fw89_overrides(color[m])) for m in MODES})]
    mint = json.loads((DOC / 'themes/mint.json').read_text())
    legacy = {'idle.transport_active': '#EA8B51', 'idle.clock_on_dark': '#FFFFFF',
              'idle.clock_on_light': '#152124'}
    hues = {
        'mint': None,
        'blue': {'dark': ('#81C3FF', '#203545'), 'light': ('#155B9B', '#DCEEFF')},
        'violet': {'dark': ('#D1ABFF', '#392B47'), 'light': ('#713CA0', '#F1E5FF')},
        'amber': {'dark': ('#FFCA79', '#433522'), 'light': ('#875100', '#FFF0CE')},
    }
    for ident, hue in hues.items():
        variants = {}
        for m in MODES:
            roots = dict(mint[m])
            if hue:
                roots.update(accent=hue[m][0], accentSoft=hue[m][1], wallGlow=hue[m][0])
            variants[m] = (roots, legacy)
        out.append((f'builtin.{ident}', f'theme.{ident}', variants))
    for p in json.loads((DOC / 'themes/palettes.json').read_text()):
        out.append((f'builtin.{p["id"]}', p['name'],
                    {m: authored_variant(p['id'], p['variants'][m], m == 'dark') for m in MODES}))
    return out


def resolve(roots, overrides):
    """Every root and token of a built-in variant."""
    aliases = tokens()

    def lookup(key):
        if key in overrides:
            return overrides[key]
        if key in roots:
            return roots[key]
        return aliases[key] if aliases[key].startswith('#') else lookup(aliases[key])

    return {key: lookup(key) for key in (*roots, *aliases)}


def object_pairs(pairs):
    result = {}
    for key, value in pairs:
        if key in result or '\0' in key:
            raise ValueError(f'duplicate or invalid JSON key {key!r}')
        result[key] = value
    return result


def invalid_constant(value):
    raise ValueError(f'invalid JSON value {value}')


def user_palettes(data):
    """The variants of a .7cscheme file's bytes, {mode: {root or token: colour}}, and its unknown
    tokens. ValueError if it is not one."""
    if len(data) > FILE_MAX:
        raise ValueError('the scheme exceeds 64 KiB')
    scheme = json.loads(data.decode('utf-8'), object_pairs_hook=object_pairs,
                        parse_constant=invalid_constant)
    if not isinstance(scheme, dict) or type(scheme.get('schema_version')) is not int:
        raise ValueError('schema_version must be an integer')
    if scheme['schema_version'] != 1:
        raise ValueError(f'unsupported schema_version {scheme["schema_version"]}')
    required = {'id': 48, 'name': 100, 'version': 32}
    optional = {'author': 100, 'license': 64, 'description': 240, 'inherits': 48}
    for key, size in (required | optional).items():
        value = scheme.get(key)
        if key in optional and value is None:
            continue
        if not isinstance(value, str) or (key in required and not value) or \
                len(value.encode('utf-8')) >= size or \
                any(ord(c) < 32 or ord(c) == 127 for c in value):
            raise ValueError(f'invalid {key}')
    if not re.fullmatch(r'user\.[a-z0-9._-]+', scheme['id']):
        raise ValueError('id must start with user. and contain lowercase ASCII')
    parent = scheme.get('inherits') or 'builtin.base'
    if parent == 'builtin.base':
        parent = 'builtin.nordic_mint'
    builtin = {ident: variants for ident, _, variants in schemes()}
    if parent not in builtin:
        raise ValueError('inherits must name a built-in scheme')
    common, variants = scheme.get('common', {}), scheme.get('variants')
    if not isinstance(common, dict) or not isinstance(variants, dict) or not variants or \
            variants.keys() - set(MODES) or any(not isinstance(v, dict) for v in variants.values()):
        raise ValueError('expected an optional common object and light and/or dark objects')
    aliases = tokens()
    result, unknown = {}, set()
    explicit_common = colors_of(common, aliases, unknown)
    for mode, layer in variants.items():
        roots, parent_set = builtin[parent][mode]
        palette = resolve(roots, parent_set)
        explicit = explicit_common | colors_of(layer, aliases, unknown)

        def lookup(key):
            if key in explicit:
                return explicit[key]
            if ROOT_TOKENS.get(key) in explicit:
                return explicit[ROOT_TOKENS[key]]
            if key in roots or key in parent_set or aliases[key].startswith('#'):
                return palette[key]
            return lookup(aliases[key])

        result[mode] = {key: lookup(key) for key in palette}
    return result, sorted(unknown)


def colors_of(layer, aliases, unknown):
    out = {}
    for key, value in layer.items():
        if key not in aliases:
            unknown.add(key)
        elif not isinstance(value, str) or not COLOR.fullmatch(value) or \
                (len(value) == 9 and key not in ALPHA):
            raise ValueError(f'invalid color for {key}')
        else:
            out[key] = value
    return out


def rgb565(color):
    r, g, b = rgb(color)
    r, g, b = r >> 3, g >> 2, b >> 3
    return f'#{(r << 3) | (r >> 2):02X}{(g << 2) | (g >> 4):02X}{(b << 3) | (b >> 2):02X}'


def low_contrast(palette):
    """The CHECKS a palette fails on the phone's RGB565 panel."""
    failed = []
    for fg, bg, least in CHECKS:
        back = palette[bg]
        if len(back) == 9:
            back = mix(palette['surface.primary'], back, int(back[7:9], 16) / 255)
        ratio = contrast(rgb565(palette[fg]), rgb565(back))
        if ratio < least:
            failed.append(f'{fg} on {bg}: {ratio:.2f}, less than {least:g}')
    return failed
