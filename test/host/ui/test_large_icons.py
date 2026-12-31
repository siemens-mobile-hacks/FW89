#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""tools/ui/large_icons.py on made-up sources, and the messages for a use it can't read."""

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools/ui'))
import large_icons  # noqa: E402

B, F = 'bold', 'fill'


class Scan(unittest.TestCase):
    def scan(self, source, chosen=''):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'apps').mkdir()
            (root / 'apps/a.c').write_text(source)
            (root / 'large.toml').write_text('[use]\n' + chosen)
            old = large_icons.ROOT, large_icons.CHOSEN, large_icons.LIST
            large_icons.ROOT, large_icons.CHOSEN = root, root / 'large.toml'
            large_icons.LIST = root / 'ICONS'
            try:
                used, bad = large_icons.scan()
            finally:
                large_icons.ROOT, large_icons.CHOSEN, large_icons.LIST = old
        return set(used), bad

    def found(self, source, *icons):
        self.assertEqual(self.scan(source), (set(icons), []))

    def test_constants(self):
        self.found('fw89_screen_set_empty_message(s, FW89_ICON_USER, _("a, (b"), NULL);', ('user', B))
        self.found('fw89_screen_set_empty_message(s,\n\tFW89_ICON_USER |\n\t\tFW89_ICON_FILL, "x", 0);', ('user', F))
        self.found('ui_icon(c, FW89_ICON_LOCK_SIMPLE | FW89_ICON_FILL, UI_IS_HERO, 1);',
                   ('lock-simple', F))

    def test_choices(self):
        self.found('fw89_screen_set_empty_message(s, a(1, b) ? FW89_ICON_FILE : c == 2 ? FW89_ICON_USER : '
                   'FW89_ICON_NONE, 0, 0);', ('file', B), ('user', B))
        self.found('fw89_screen_set_empty_message(s, (a ? FW89_ICON_FILE : FW89_ICON_USER) | FW89_ICON_FILL, 0, 0);',
                   ('file', F), ('user', F))

    def test_sizes(self):
        self.found('fw89_panel_add_icon(s, p, 0, icon, FW89_ICON_SIZE_LIST, 0);')
        self.found('ui_icon(p, e->icon, big ? UI_IS_LIST : UI_IS_MENU, 0);')
        self.found('ui_icon(p, FW89_ICON_USER, big ? UI_IS_HERO : UI_IS_MENU, 0);', ('user', B))
        self.found('ui_icon(p, FW89_ICON_USER, size, 0);', ('user', B))

    def test_changed_later(self):
        change = 'fw89_element_set_icon(s, e, FW89_ICON_X);'
        self.found('e = fw89_panel_add_icon(s, p, 0, FW89_ICON_USB, FW89_ICON_SIZE_LARGE, 0);' + change,
                   ('usb', B), ('x', B))
        self.found('e = fw89_panel_add_icon(s, p, 0, FW89_ICON_USB, FW89_ICON_SIZE_LIST, 0);' + change)

    def test_not_uses(self):
        self.found('// fw89_screen_set_empty_message(s, icon, 0, 0);\n/* fw89_screen_set_empty_message(s, icon, 0, 0) */\n"fw89_screen_set_empty_message(s, i, 0)";')
        self.found('void fw89_screen_set_empty_message(fw89_screen *s, uint16_t icon, const char *a, const char *b) {}')

    def test_chosen(self):
        source = '\n\nfw89_screen_set_empty_message(s, f->icon, 0, 0);'
        used, bad = self.scan(source)
        self.assertFalse(used)
        self.assertEqual(len(bad), 1)
        self.assertIn('apps/a.c:3: ', bad[0])
        self.assertIn('[use] in large.toml', bad[0])
        self.assertIn('"apps/a.c: f->icon" = [', bad[0])
        line = '"apps/a.c: f->icon" = ["user", "x fill"]\n'
        self.assertEqual(self.scan(source, line), ({('user', B), ('x', F)}, []))
        self.assertIn('no source has this use', self.scan('', line)[1][0])
        self.assertIn('"no-such"', self.scan(source, '"apps/a.c: f->icon" = ["no-such"]')[1][0])

    def test_unknown_constant(self):
        message = self.scan('fw89_screen_set_empty_message(s, FW89_ICON_NEW, 0, 0);')[1][0]
        self.assertIn('FW89_ICON_NEW: not an icon', message)
        self.assertIn('add_icon.py', message)


if __name__ == '__main__':
    unittest.main()
