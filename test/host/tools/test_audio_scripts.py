# SPDX-License-Identifier: MIT
"""tools/audio_scripts.py on a synthetic script (the format of doc/hw/audio-scripts.md)."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))

import audio_scripts as a  # noqa: E402

FORMAT, VOLUME, ASP = a.SEL_INDEX['format'], a.SEL_INDEX['volume'], a.SEL_INDEX['asp']


def cmd(op, *args, packed=False, absolute=False, argc=None):
	n = len(args) if argc is None else argc
	return [op << 9 | (0x80 if packed else 0) | (0x40 if absolute else 0) | n] + list(args)


def node(selector, *branch_cmds):
	"""A selector node; each branch is a list of commands (lists of words)."""
	out = [selector << 9 | len(branch_cmds)]
	for cmds in branch_cmds:
		body = [w for c in cmds for w in c]
		out += [len(cmds) << 10 | (len(body) + 1)] + body
	return out


class Builder:
	"""Lays nodes out after the header and patches forward references."""

	def __init__(self):
		self.words = [0] * a.HEADER_WORDS

	def here(self):
		return len(self.words)

	def add(self, words):
		at = self.here()
		self.words += words
		return at


def build():
	b = Builder()
	sub = b.add(node(0, [cmd(0x2B, 0x4004, 0x0003), cmd(0x2B, 0x4004, 0x0005)]))
	tpl = b.add([0x0000, 0x0002] + cmd(0x11, 4, 0x00)[0:1] + [4])
	vol = b.add(node(VOLUME,
		[cmd(0x3E, tpl, 0x0F)],
		[cmd(0x3E, tpl, 0x1F)]))
	on = b.add(node(FORMAT,
		[cmd(0)],
		[cmd(0x16, 0x0700, packed=True, argc=1),
			cmd(0x3F, sub),
			cmd(0x3F, vol),
			cmd(0x2B, 0x6018, 0x0C47, absolute=True),
			cmd(0x28, 0x4000, 0x0000, 0x0010, 0x000C)]))
	asp = b.add(node(ASP, [cmd(0x37, 1)], [cmd(0x37, 0)], [cmd(0)]))
	off = b.add(node(0, [cmd(0x11, 4, 0x39), cmd(0x1D, 0x12, 0)]))
	h = b.words
	h[0], h[1], h[2], h[3] = 0x10, 0x28, 0x2E, 0x0801
	h[4:16] = [2000, 2000, 1000, 1000, 3000, 3000] * 2
	h[0x10], h[0x11], h[0x12], h[0x13], h[0x14] = on, off, off, off, asp
	h[0x15:0x19] = [2, 22, 1, 4]
	return b.words


def image(words, script_at=0x100):
	"""A fake flash: padding, the script, and the {count, {length, pointer}} table."""
	body = bytearray(b'\xFF' * script_at) + struct.pack('<%dH' % len(words), *words)
	while len(body) % 4:
		body += b'\xFF'
	body += struct.pack('<IHHI', 1, len(words), 0, a.FLASH_BASE + script_at)
	return bytes(body)


def sim(sel, entries=('on',)):
	s = a.find_scripts(image(build()))[0]
	m = a.Sim(s, a.parse_sel(sel))
	for e in entries:
		ev = m.run(a.ENTRIES[e])
	return [e for e in ev if e[0] != 'note']


class Find(unittest.TestCase):
	def test_header_and_table(self):
		words = build()
		found = a.find_scripts(image(words))
		self.assertEqual(len(found), 1)
		s = found[0]
		self.assertEqual(s.offset, 0x100)
		self.assertEqual(s.length, len(words))
		self.assertEqual(s.words, words)
		self.assertEqual(s.header[0x15:0x19], [2, 22, 1, 4])

	def test_no_script(self):
		self.assertEqual(a.find_scripts(b'\xFF' * 4096), [])


class Simulate(unittest.TestCase):
	def test_play(self):
		ev = sim(['Format=Call', 'Volume=Step1'])
		self.assertEqual(ev, [
			('pmic', 0x59, 0x70),
			('dsp', 43, 1, [2, 0x4004, 0x0003]),
			('dsp', 43, 1, [2, 0x4104, 0x0005]),
			('pmic', 0x50, 0x9F),
			('dsp', 43, 1, [0xFFFE, 0x6018, 0x0C47]),
			('dsp', 40, 1, [0x4000, 0x0000, 0x0010, 0x000C]),
		])

	def test_other_branch_and_template_override(self):
		self.assertEqual(sim(['Format=Call', 'Volume=Step0'])[3], ('pmic', 0x50, 0x8F))

	def test_empty_branch(self):
		self.assertEqual(sim(['Format=None']), [])

	def test_counters_reset_per_request(self):
		ev = sim(['Format=Call'], ('on', 'on'))
		jtab = [e[3][1] for e in ev if e[0] == 'dsp' and e[1] == 43]
		self.assertEqual(jtab, [0x4004, 0x4104, 0x6018] * 2)

	def test_off_and_supply(self):
		ev = sim([], ('off',))
		self.assertEqual(ev, [('pmic', 0x50, 0xB9), ('pmic', 0x4D, 0x00)])

	def test_selector_out_of_range(self):
		with self.assertRaises(a.ScriptError):
			sim(['Format=AMR'])

	def test_asp_dry_run(self):
		s = a.find_scripts(image(build()))[0]
		m = a.Sim(s, a.parse_sel(['Format=None']))
		m.request(a.ENTRIES['on'])
		self.assertEqual(m.asp_value, 0)
		m.sel[ASP - 1] = 0
		m.walk(a.ENTRIES['e14'], m.sel, dry=True)
		self.assertEqual(m.asp_value, 1)


class Disassemble(unittest.TestCase):
	def test_listing(self):
		s = a.find_scripts(image(build()))[0]
		out = []
		a.disassemble(s, s.w(a.ENTRIES['on']), out)
		text = '\n'.join(out)
		self.assertIn('select Format', text)
		self.assertIn('ASetDacSR .p 0700', text)
		self.assertIn('CallFunT', text)
		self.assertIn('select Volume', text)


class Trace(unittest.TestCase):
	def trace_text(self, events):
		lines, t = [], 1.0
		for e in events:
			t += 0.001
			if e[0] == 'pmic':
				lines.append('[%12.9f] [PMIC] WRITE[1] %02X: %02X (x)' % (t, e[1], e[2]))
				continue
			_, c, pipe, words = e
			base = a.PIPE_BASE[pipe]
			for i, w in enumerate([c] + words):
				lines.append('[%12.9f] [DSP] WRITE[2] %08X: %04X (DSP_RAM)' % (
					t, 0xF6001000 + 2 * (base + i), w))
			lines.append('[%12.9f] [DSP] WRITE[2] F600001C: %04X (COM_SET)' % (t, 1 << pipe))
		return '\n'.join(lines) + '\n'

	def test_round_trip(self):
		ev = sim(['Format=Call', 'Volume=Step1'])
		with tempfile.TemporaryDirectory() as d:
			p = Path(d) / 'trace.log'
			p.write_text(self.trace_text(ev))
			got = a.read_trace(p)
			self.assertEqual([e for _, e in got], ev)
			ok, _ = a.compare(ev, got)
			self.assertTrue(ok)
			ok, lines = a.compare(ev[:-1], got)
			self.assertFalse(ok)
			self.assertIn('  + trace  DSP 40 [1] 4000 0000 0010 000C', lines)


if __name__ == '__main__':
	unittest.main()
