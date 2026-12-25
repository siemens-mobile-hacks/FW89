# SPDX-License-Identifier: MIT
"""scripts/setup-gsmnet.sh's build_sgsn, with stand-ins for the package tools."""
import subprocess
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[3] / 'scripts/setup-gsmnet.sh'
STUBS = """
apt_install() { :; }
sudo() { :; }
dpkg-query() { echo 1.0; }
apt-get() { mkdir -p osmo-sgsn-1.0; }
patch() { cat >/dev/null; }
dpkg-buildpackage() { :; }
dpkg-deb() { mkdir -p extract/usr/bin; echo x >extract/usr/bin/osmo-sgsn; chmod +x extract/usr/bin/osmo-sgsn; }
build_sgsn
"""


class Sgsn(unittest.TestCase):
    def test_changed_patch_is_built(self):
        text = SCRIPT.read_text()
        defs = text[:text.index('\ninstall_packages\n')] + '\n'
        with tempfile.TemporaryDirectory() as temp:
            tree = Path(temp)
            (tree / 'scripts').mkdir()
            script = tree / 'scripts/setup.sh'
            script.write_text(defs + STUBS)
            sgsn_patch = tree / 'bts/patches/osmo-sgsn-llc-ui-command.patch'
            sgsn_patch.parent.mkdir(parents=True)

            def built():
                r = subprocess.run(['bash', script], env={'PATH': '/usr/bin:/bin', 'PMB887X_BTS': f'{tree}/bts'},
                                   capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                return 'building osmo-sgsn' in r.stdout

            sgsn_patch.write_text('one')
            self.assertTrue(built())
            self.assertFalse(built())
            sgsn_patch.write_text('two')
            self.assertTrue(built())
            self.assertFalse(built())


if __name__ == '__main__':
    unittest.main()
