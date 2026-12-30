# SPDX-License-Identifier: MIT
"""scripts/check.sh's emulator tier on a scratch tree where python3 only records its arguments."""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
STUB = """#!/bin/sh
if [ "${0##*/}" = git ]; then
	[ "$*" = 'merge-base --is-ancestor HEAD main' ] && [ "${STUB_MAIN:-0}" = 1 ]
	exit $?
fi
echo "$*" >>"$STUB_LOG"
case "$1" in
	-) echo "${STUB_GSMNET:-}"; exit "${STUB_PROBE:-0}" ;;
	test/emu/*) exit "${STUB_EXIT:-0}" ;;
	tools/targets.py) shift; exec "$REAL_PYTHON" "$REAL_ROOT/tools/targets.py" "$@" ;;
	tools/fw89.py) [ -z "${STUB_TOUCH:-}" ] || { sleep 0.05; : >"$STUB_TOUCH"; }; exit "${STUB_BUILD:-0}" ;;
	tools/sdk/layout.py) exit "${STUB_LAYOUT:-0}" ;;
esac
"""


class CheckSh(unittest.TestCase):
	def setUp(self):
		self.tmp = tempfile.TemporaryDirectory()
		self.tree = Path(self.tmp.name)
		(self.tree / 'scripts').mkdir()
		(self.tree / 'bin').mkdir()
		shutil.copy(ROOT / 'scripts/check.sh', self.tree / 'scripts')
		for stub in ('bin/python3', 'bin/git', 'bin/cmake', '.venv/bin/python',
		             'third_party/bsp/boot.sh', 'os/bare/build.sh'):
			path = self.tree / stub
			path.parent.mkdir(parents=True, exist_ok=True)
			path.write_text(STUB)
			path.chmod(0o755)

	def tearDown(self):
		self.tmp.cleanup()

	def run_emu(self, boards, tests, flashes=None, status=0, tiers=('emu',), **stub):
		"""(exit status, output, the python3 command lines) of check.sh TIERS."""
		log = self.tree / 'commands'
		log.write_text('')
		env = {k: v for k, v in os.environ.items() if not k.startswith(('FW89_', 'CHECK_'))}
		env.update(PATH=f'{self.tree}/bin:{env["PATH"]}', STUB_LOG=str(log), STUB_EXIT=str(status),
		           REAL_PYTHON=sys.executable, REAL_ROOT=str(ROOT),
		           CHECK_BOARDS=boards, CHECK_TESTS=tests, CHECK_JOBS='2', **stub)
		for board in (boards if flashes is None else flashes).split():
			env[f'FW89_FULLFLASH_{board.upper()}'] = '/nonexistent'
		r = subprocess.run([self.tree / 'scripts/check.sh', *tiers], env=env, text=True,
		                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=600)
		return r.returncode, r.stdout, log.read_text().splitlines()

	def result(self, output):
		return output.split('== summary')[1].splitlines()[1].split()[:2]

	def test_images_a_test_made(self):
		"""Deleted once it passed, kept when it failed; what was there before it stays."""
		sys.path.insert(0, str(ROOT / 'tools/emu'))
		(self.tree / 'build').mkdir()
		stub = self.tree / 'bin/python3'
		stub.write_text(f"""#!/bin/sh
case "$1" in test/emu/*) ;; *) exit 0 ;; esac
exec {sys.executable} - <<EOF
import os, sys
from pathlib import Path
sys.path.insert(0, '{ROOT}/tools/emu')
import emu
emu.ROOT = Path('{self.tree}')
made = emu.ROOT / 'build/made.bin'
made.write_bytes(b'x')
for p in (made, emu.ROOT / 'build/shared.bin', Path('/etc/hostname')):
    emu.note_source(p)
sys.exit(int(os.environ['STUB_EXIT']))
EOF
""")
		(self.tree / 'build/shared.bin').write_text('x')
		for status in (1, 0):
			self.run_emu('el71', 'settings', status=status)
			self.assertEqual((self.tree / 'build/made.bin').exists(), status == 1)
			self.assertTrue((self.tree / 'build/shared.bin').exists())
			self.assertEqual(list((self.tree / 'build').glob('check-made-*')), [])

	def test_runs(self):
		status, out, commands = self.run_emu('el71', 'idle')
		self.assertEqual((status, self.result(out)), (0, ['emu', 'PASS']), out)
		self.assertTrue(any(c.startswith('test/emu/idle_test.py') for c in commands), commands)

	def test_levels(self):
		"""One start of every phone; CHECK_FULL=1 every test of the five main phones, all everything."""
		phones = 'el71 e71 s75 s68 c81 s66 s65 c65 cx75 sk65'
		main = phones.split()[:5]
		probe = self.tree / 'tools/uart_probe/build.sh'
		probe.parent.mkdir(parents=True)
		probe.write_text(STUB)

		def run(boards, flashes=phones, **env):
			status, out, commands = self.run_emu(boards, '', flashes=flashes, **env)
			self.assertEqual(status, 0, out)
			ran = {}
			for c in commands:
				test = re.match(r'test/emu/(\w+)\.py .*--board (\w+) --name ', c)
				if test:
					ran.setdefault(test[2], []).append(test[1])
			return ran, out
		smoke, out = run('')
		self.assertEqual(smoke, {b: ['phone_smoke'] for b in phones.split()}, out)
		self.assertRegex(out, r'm75.*(skipped|SKIP)')  # no dump of it here
		full, out = run('', CHECK_FULL='1')
		self.assertEqual(sorted(full), sorted(main))
		everything, out = run('', CHECK_FULL='all', BTVIRT='/bin/true')
		self.assertEqual(sorted(everything), sorted(phones.split()))
		for board in main:
			self.assertIn('phone_smoke', full[board])
			self.assertGreater(len(full[board]), 20, board)
			self.assertLessEqual(set(full[board]), set(everything[board]) | {'bt_test'}, board)
		self.assertIn('sgold_format', everything['s66'])
		self.assertIn('phone_smoke', everything['sk65'])
		only, _ = run('c65')
		self.assertEqual(only, {'c65': ['phone_smoke']})
		status, out, _ = self.run_emu('', '', flashes='', CHECK_FULL='2')
		self.assertEqual(status, 2, out)

	def test_unknown_name(self):
		for boards, tests in (('el71', 'idel'), ('s68', 'idle'), ('el71', 'sgold-files'),
		                      ('el71', 'idle idel'), ('el71', 'el71')):
			with self.subTest(boards=boards, tests=tests):
				status, out, commands = self.run_emu(boards, tests)
				self.assertEqual(status, 2, out)
				self.assertIn(f"no emulator test '{tests.split()[-1]}'", out)
				self.assertEqual(commands, [])

	def test_nothing_ran_is_a_skip(self):
		status, out, _ = self.run_emu('el71 s68', 'idle', flashes='s68')
		self.assertEqual((status, self.result(out)), (0, ['emu', 'SKIP']), out)
		self.assertIn('idle: skipped', out)
		status, out, _ = self.run_emu('s66', 'sgold-boards', status=77)
		self.assertEqual((status, self.result(out)), (0, ['emu', 'SKIP']), out)

	def test_osmocom_network(self):
		"""Its tests are skipped, by name, where the network can't run, unless CHECK_GSMNET=1."""
		def ran(commands):
			return any(c.startswith('test/emu/cellmon_test.py') for c in commands)
		status, out, commands = self.run_emu('el71', 'cellmon')
		self.assertEqual((status, ran(commands)), (0, True), out)
		for stub in ({'STUB_GSMNET': 'no TUN'}, {'STUB_PROBE': '1'}):
			with self.subTest(stub=stub):
				status, out, commands = self.run_emu('el71', 'cellmon idle', **stub)
				self.assertEqual((status, self.result(out)), (0, ['emu', 'PASS']), out)
				self.assertRegex(out, r'Osmocom network: SKIP 1 tests: .*: cellmon')
				self.assertFalse(ran(commands), commands)
				status, out, commands = self.run_emu('el71', 'cellmon', **stub)
				self.assertEqual((status, self.result(out)), (0, ['emu', 'SKIP']), out)
		status, out, commands = self.run_emu('el71', 'cellmon', STUB_GSMNET='no TUN', CHECK_GSMNET='1')
		self.assertTrue(ran(commands), out)

	def test_failure(self):
		status, out, _ = self.run_emu('el71', 'idle', status=1)
		self.assertEqual((status, self.result(out)), (1, ['emu', 'FAIL']), out)

	def build_tools(self):
		"""What the build tier looks for."""
		(self.tree / 'tools/fw89img/node_modules/tsx').mkdir(parents=True)
		for name in ('arm-none-eabi-gcc', 'node'):
			shutil.copy(self.tree / 'bin/cmake', self.tree / 'bin' / name)

	def results(self, output):
		return [line.split()[:2] for line in output.split('== summary')[1].splitlines()[1:3]]

	def test_skipped_build_tier(self):
		"""The emulator tier builds the images itself, and fails when it can't."""
		for build, want in (('0', 'PASS'), ('1', 'FAIL')):
			with self.subTest(build=build):
				status, out, commands = self.run_emu('el71', 'idle', tiers=('build', 'emu'),
				                                     STUB_BUILD=build)
				self.assertEqual(self.results(out), [['build', 'SKIP'], ['emu', want]], out)
				self.assertEqual(status, int(build))
				self.assertEqual(len([c for c in commands if c.startswith('tools/fw89.py build')]), 1)

	def test_failed_image(self):
		"""An image the build tier failed to build fails the emulator tier, whatever its tests say."""
		self.build_tools()
		status, out, commands = self.run_emu('el71', 'idle', tiers=('build', 'emu'), STUB_BUILD='1')
		self.assertEqual((status, self.results(out)), (1, [['build', 'FAIL'], ['emu', 'FAIL']]), out)
		self.assertIn('el71 firmware image: not built in this run', out)
		self.assertTrue(any(c.startswith('test/emu/idle_test.py') for c in commands), commands)

	def test_changed_sources(self):
		self.build_tools()
		for path, want in (('lib/a.c', 'FAIL'), ('doc/ui/tokens.json', 'FAIL'),
		                   ('tools/re/vibra.py', 'FAIL'), ('lib/test/a.c', 'PASS'), ('lib/a.md', 'PASS')):
			(self.tree / path).parent.mkdir(parents=True, exist_ok=True)
			for tiers in (('build', 'emu'), ('emu',)):
				with self.subTest(path=path, tiers=tiers):
					status, out, _ = self.run_emu('el71', 'idle', tiers=tiers,
					                              STUB_TOUCH=str(self.tree / path))
					self.assertEqual(self.results(out)[len(tiers) - 1], ['emu', want], out)
					self.assertEqual(status, int(want == 'FAIL'))
					self.assertEqual(path in out, want == 'FAIL', out)
					# Built after the change.
					status, out, _ = self.run_emu('el71', 'idle', tiers=tiers)
					self.assertEqual(status, 0, out)
			(self.tree / path).unlink()

	def test_build_without_images(self):
		self.build_tools()
		status, out, _ = self.run_emu('el71', 'haltest', tiers=('build',))
		self.assertEqual((status, self.result(out)), (0, ['build', 'SKIP']), out)

	def test_saved_layouts(self):
		"""Main checks each successful shared firmware image once, regardless of its phone."""
		self.build_tools()
		images = {'build/sgold2-240x320', 'build/sgold2-132x176', 'build/sgold'}
		for boards, env, expected, success in (
				('el71 c81 c65', {'STUB_MAIN': '1'}, images, True),
				('el71 e71 c81 s68 s66 s65', {'STUB_MAIN': '1'}, images, True),
				('el71 c81 c65', {}, set(), True),
				('el71 c81 c65', {'STUB_MAIN': '1', 'STUB_BUILD': '1'}, set(), False),
				('el71 c81 c65', {'STUB_MAIN': '1', 'STUB_LAYOUT': '1'}, images, False)):
			with self.subTest(boards=boards, env=env):
				status, out, commands = self.run_emu(boards, '', tiers=('build',), **env)
				self.assertEqual(status, int(not success), out)
				checks = [c for c in commands if c.startswith('tools/sdk/layout.py check ')]
				self.assertEqual(len(checks), int(bool(expected)), commands)
				if expected:
					self.assertCountEqual(checks[0].split()[2:], expected)

	def test_sgold_frames_image(self):
		self.build_tools()
		for phone in ('s66', 'c65', 'sl65', 'c75', 'cx75'):
			for tiers in (('emu',), ('build', 'emu')):
				with self.subTest(phone=phone, tiers=tiers):
					status, out, commands = self.run_emu('s66 el71', f'sgold-frames-{phone}',
					                                     flashes=f's66 el71 {phone}', tiers=tiers)
					self.assertEqual(status, 0, out)
					builds = [c for c in commands if c.startswith('tools/fw89.py build')]
					self.assertEqual(len(builds), 1, commands)
					self.assertIn('--board sgold -j', builds[0])
					self.assertTrue(any(c.startswith(f'test/emu/sgold_frames.py --no-build --phone {phone} ')
					                    for c in commands), commands)

	def test_sgold_frames_need_only_the_selected_phone(self):
		self.build_tools()
		for boards, flashes in [('c65', 'c65'), ('s66 c65', 'c65'), ('s66 c65', 's66 c65')]:
			with self.subTest(boards=boards, flashes=flashes):
				status, out, commands = self.run_emu(boards, 'sgold-frames-c65', flashes=flashes)
				self.assertEqual(status, 0, out)
				tests = [c for c in commands if c.startswith('test/emu/sgold_frames.py ')]
				self.assertEqual(len(tests), 1, commands)
				self.assertIn('--board c65', tests[0])

	def test_sgold_bare_image(self):
		"""Built once, for the other phones too when the S66 has no fullflash."""
		for flashes in ('s75', 's66 s75'):
			with self.subTest(flashes=flashes):
				status, out, commands = self.run_emu('s66 s75', 'sgold-bare', flashes=flashes)
				self.assertEqual(status, 0, out)
				made = [c for c in commands if c == '132x176-bare' or '--board s66 --config bare' in c]
				self.assertEqual(len(made), 1, commands)

	def test_sgold_images(self):
		"""Each test alone gets the image it runs built."""
		full, ram = '--board sgold -j', '--board sgold --ram'
		for boards, tests, image in (
				('s66', 'sgold-storage-ram', ram), ('s66', 'sgold-logs', full), ('s66', 'vibration', full),
				('s66', 'adb', full), ('s66', 'sgold-reemit', full), ('s66', 'obex-speed', full),
				('s65', 'sgold-logs', full), ('s65', 'sgold-click-off', full),
				('s65', 'sgold-java-midi', full), ('s65', 'sgold-cpu-star', full),
				('s65', 'sgold-s65-card-ram', ram)):
			with self.subTest(boards=boards, tests=tests):
				status, out, commands = self.run_emu(boards, tests)
				self.assertEqual(status, 0, out)
				builds = [c for c in commands if c.startswith('tools/fw89.py build')]
				self.assertEqual(len(builds), 1, commands)
				self.assertIn(image, builds[0])


class Skips(unittest.TestCase):
	def test_sgold_tests_exit_77(self):
		env = {k: v for k, v in os.environ.items() if not k.startswith('FW89_')}
		for name, *args in (('light', '--phone', 's65'), ('charge', '--phone', 's65'), ('boards',),
		                    ('noffs',)):
			with self.subTest(name=name):
				r = subprocess.run([sys.executable, ROOT / f'test/emu/sgold_{name}.py', '--board',
				                    's66', '--name', 'none', '--no-build', *args], env=env, text=True,
				                   capture_output=True)
				self.assertEqual(r.returncode, 77, r.stdout + r.stderr)
				self.assertIn('skipped: ', r.stdout)


if __name__ == '__main__':
	unittest.main()
