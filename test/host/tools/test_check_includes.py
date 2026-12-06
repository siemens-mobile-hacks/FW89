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
    'lib/l/include/l/l.h': '#include <stdio.h>\n',
    'hal/include/hal/os.h': '',
    'third_party/v/v.h': '#include <nuttx/config.h>\n',
    'services/s/include/s/s.h': '#include <arch/irq.h>\n',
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

    def test_third_party_headers_are_not_scanned(self):
        r = self.compile('services', 'services/s/src/s.c', '#include <v.h>\n', 'third_party/v')
        self.assertEqual(r.returncode, 0, r.stderr)


if __name__ == '__main__':
    unittest.main()
