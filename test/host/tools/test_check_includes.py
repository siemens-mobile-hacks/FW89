# SPDX-License-Identifier: MIT
"""tools/check_includes.py, the compiler launcher that makes a layering violation fail the build,
on a small tree in build/host-tests/check_includes/ with `true` as the compiler."""
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / 'tools' / 'check_includes.py'
WORK = ROOT / 'build' / 'host-tests' / 'check_includes'

FILES = {
    'export/include/stdio.h': '#include <nuttx/config.h>\n',
    'export/include/nuttx/config.h': '#define CONFIG_X 1\n',
    'export/include/arch/irq.h': '',
    'sdk/include/fw89/app.h': '#include <stdio.h>\n',
    'sdk/include/private.h': '',
    'lib/l/include/l/l.h': '#include <stdio.h>\n',
    'hal/include/hal/os.h': '',
    'third_party/v/v.h': '#include <nuttx/config.h>\n',
    'services/s/include/s/s.h': '#include <arch/irq.h>\n',
    'third_party/lvgl/lvgl.h': '',
    'ui/include/ui/core.h': '',
}


class CheckIncludes(unittest.TestCase):
    def setUp(self):
        shutil.rmtree(WORK, ignore_errors=True)
        for name, text in FILES.items():
            (WORK / name).parent.mkdir(parents=True, exist_ok=True)
            (WORK / name).write_text(text)

    def compile(self, layer, source, text, *inc):
        src = WORK / source
        src.parent.mkdir(parents=True, exist_ok=True)
        src.write_text(text)
        args = [arg for d in inc for arg in ('-I', str(WORK / d))]
        cmd = [sys.executable, str(TOOL), '--layer', layer, '--root', str(WORK),
               '--nuttx-include', str(WORK / 'export/include'), '--', 'true', *args,
               '-isystem', str(WORK / 'export/include'), '-c', str(src)]
        return subprocess.run(cmd, capture_output=True, text=True)

    def test_app_with_posix_and_sdk_builds(self):
        r = self.compile('apps', 'apps/a/main.c', '#include <stdio.h>\n#include <fw89/app.h>\n'
                         '#include "local.h"\n', 'sdk/include')
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_app_including_nuttx_fails(self):
        # stdio.h has already pulled in nuttx/config.h; the direct include still counts.
        r = self.compile('apps', 'apps/a/main.c', '#include <stdio.h>\n#include <nuttx/config.h>\n',
                         'sdk/include')
        self.assertEqual(r.returncode, 1)
        self.assertIn('main.c:2: error: layering (apps): #include <nuttx/config.h> is a NuttX',
                      r.stderr)

    def test_app_leaving_its_directory_fails(self):
        r = self.compile('apps', 'apps/a/main.c', '#include "../../lib/l/include/l/l.h"\n',
                         'sdk/include')
        self.assertEqual(r.returncode, 1)
        self.assertIn('resolves to lib/l/include/l/l.h', r.stderr)

    def test_app_reaching_sdk_include_outside_fw89_fails(self):
        r = self.compile('apps', 'apps/a/main.c', '#include <fw89/app.h>\n#include <private.h>\n',
                         'sdk/include')
        self.assertEqual(r.returncode, 1)
        self.assertIn('main.c:2: error: layering (apps): #include <private.h> resolves to '
                      'sdk/include/private.h', r.stderr)

    def test_lib_including_hal_fails(self):
        r = self.compile('lib', 'lib/l/src/l.c', '#include <l/l.h>\n#include <hal/os.h>\n',
                         'lib/l/include', 'hal/include')
        self.assertEqual(r.returncode, 1)
        self.assertIn('hal/include/hal/os.h, which the lib layer may not include', r.stderr)

    def test_nuttx_through_a_fw89_header_fails(self):
        r = self.compile('services', 'services/s/src/s.c', '#include <s/s.h>\n',
                         'services/s/include')
        self.assertEqual(r.returncode, 1)
        self.assertIn('s.h:1: error: layering (services): #include <arch/irq.h>', r.stderr)

    def notes(self, extra=''):
        """The real apps/notes against the real SDK headers, with extra lines at the top."""
        shutil.copytree(ROOT / 'sdk/include', WORK / 'sdk/include', dirs_exist_ok=True)
        text = extra + (ROOT / 'apps/notes/notes.c').read_text()
        return self.compile('apps', 'apps/notes/notes.c', text, 'sdk/include', 'lib/l/include',
                            'third_party/lvgl')

    def test_notes_builds_against_the_sdk_only(self):
        r = self.notes()
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_notes_including_a_lib_header_fails(self):
        r = self.notes('#include <l/l.h>\n')
        self.assertEqual(r.returncode, 1)
        self.assertIn('notes.c:1: error: layering (apps): #include <l/l.h> resolves to '
                      'lib/l/include/l/l.h, which the apps layer may not include', r.stderr)

    def test_notes_including_lvgl_fails(self):
        r = self.notes('#include "lvgl.h"\n')
        self.assertEqual(r.returncode, 1)
        self.assertIn('resolves to third_party/lvgl/lvgl.h', r.stderr)

    def test_sdk_may_use_lib_but_not_the_ui(self):
        r = self.compile('sdk', 'sdk/src/a.c', '#include <l/l.h>\n#include <fw89/app.h>\n',
                         'lib/l/include', 'sdk/include')
        self.assertEqual(r.returncode, 0, r.stderr)
        r = self.compile('sdk', 'sdk/src/b.c', '#include <ui/core.h>\n', 'ui/include')
        self.assertEqual(r.returncode, 1)
        self.assertIn('the sdk layer may not include', r.stderr)

    def test_third_party_headers_are_not_scanned(self):
        r = self.compile('services', 'services/s/src/s.c', '#include <v.h>\n', 'third_party/v')
        self.assertEqual(r.returncode, 0, r.stderr)


if __name__ == '__main__':
    unittest.main()
