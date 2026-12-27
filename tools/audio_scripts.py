#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Read the stock audio-routing script from a fullflash, disassemble it, simulate a scenario.

  tools/audio_scripts.py info FULLFLASH
  tools/audio_scripts.py dis FULLFLASH [--entry NAME|WORD]
  tools/audio_scripts.py sim FULLFLASH --entry NAME[,NAME...] [--sel NAME=VALUE ...] [--json]
  tools/audio_scripts.py trace TRACE.LOG [--from S] [--to S]
  tools/audio_scripts.py check FULLFLASH --trace-log TRACE.LOG --entry ... --sel ... [--from S]

Selectors not given are 0. The stock sets ASP itself (doc/hw/audio-scripts.md, "ASP"); pass
--sel ASP=N to match it.

The format, the opcodes and their effects are written up in doc/hw/audio-scripts.md; this tool is
written from that write-up. The script is Siemens data: it is read from the owner's fullflash at
run time and nothing this tool prints may be committed.
"""
import argparse
import difflib
import json
import re
import struct
import sys
from dataclasses import dataclass, field
from pathlib import Path

FLASH_BASE = 0xA0000000
HEADER_WORDS = 0x1B

ENTRIES = {'on': 0x10, 'off': 0x11, 'e12': 0x12, 'e13': 0x13, 'e14': 0x14, 'e19': 0x19}

SELECTORS = [
	('Indep', None),
	('TestMode', ['None', 'Mic', 'Speaker', 'Receiver', 'MicLs']),
	('Action', ['PlaySpk', 'PlayWired', 'PlayBTSCO', 'PlaySpWrd', 'PlaySpkBT', 'PlayBTSBC',
		'Record', 'RecordWrd', 'RecordBT']),
	('Format', ['None', 'Call', 'AMR', 'VIDEO', 'SSE160', 'SSE161', 'SSE320', 'SSE321', 'ADPCM0',
		'ADPCM1', 'PCM0', 'PCM1', 'SRTDSP', 'SRTDSPMIX', 'SRTPWM', 'SRTPWMMIX', 'SRTDSPPWM', 'VR',
		'VRTrain']),
	('MMiOpt', ['StddHand', 'AltHand', 'StdHdsfre', 'AltHdsfre']),
	('WiredAcc', ['None', 'CK_Comf', 'CK_port', 'CK_Easy', 'Lnfit', 'CK_Pr_BT', 'CK_Cmf_Vc',
		'HsetMono', 'HsetSt', 'TTY_Ext', 'TTY', 'HsetFM', 'MP3Play', 'Comf_2', 'Voice_2',
		'Lnfit_DSP', 'Lnfit_2', 'Lft_DSP_2', 'MobSound']),
	('BT_Acc', ['None', 'CkitBT', 'CkitBTDSP', 'CkitProf', 'HsetBT', 'HsetBTR65', 'HsetBTSt']),
	('ASP', ['ASP_ON', 'ASP_OFF', 'ASP_NEW']),
	('PROV_ID', ['ROW', 'KPN', 'NeoChina']),
	('Volume', ['Step%d' % i for i in range(16)]),
	('SMVoice', ['Freq08', 'Freq11', 'Freq12', 'Freq16', 'Freq22', 'Freq24', 'Freq32', 'Freq44',
		'Freq48']),
	('AudioMute', ['None', 'Uplink', 'UplinkSt', 'Dwnlink', 'All']),
	('AudioVis', ['Bypass', '1band', 'Multiband']),
	('Equalizer', ['Bypass', 'EqSet1', 'EqSet2', 'EqSet3', 'EqSet4']),
	('3DAudio', ['Bypass', '3DSet1', '3DSet2', '3DSet3', '3DSet4']),
	('SampleChn', ['Mono', 'Stereo', 'DualMR', 'DualML']),
]
SEL_INDEX = {name.lower(): i for i, (name, _) in enumerate(SELECTORS)}

# The SGOLD phones' (DSP mask 0602) scripts: the same words, other selectors
# (doc/hw/audio-scripts.md "SGOLD").
SGOLD_SELECTORS = [
	('Indep', None),
	('WiredAcc', ['None', 'CK_Comf', 'CK_port', 'CK_Easy', 'Lnfit', 'CK_Pr_BT', 'CK_Cmf_Vc',
		'HsetMono', 'HsetSt', 'TTY_Ext', 'TTY', 'HsetFM', 'MP3Play', '', '', 'Lnfit_DSP',
		'Lnfit_2', 'Lft_DSP_2', 'MSS']),
	('BT_Acc', ['None', 'Ckit_BT', 'CkitBTDSP', 'Ckit_Prof', 'HsetBT', 'HsetBTR65', 'HsetBTSt']),
	('ClipAcc', ['None', 'LED', 'EMO']),
	('MMiOpt', ['StddHand', 'AltHand', 'StdHdsfre', 'AltHdsfre']),
	('DL_Dest', ['None', 'Speaker', 'BT', 'Wire', 'Spk+BT', 'Spk+Wr', 'Spk+BT+Wr', 'BT+Wr']),
	('DL_PCM0_S', ['None', 'MP3-AAC', 'TTS', 'SYN_ADPCM', 'MP3AAC-SR']),
	('UL_Source', ['None', 'IntMic', 'ExtMic', 'BTMic']),
	('AudioMode', ['None', 'Call', 'VoiceRec', 'Ringing', 'DTMF_Only', 'VM_Only', 'Video']),
	('VoiceMemo', ['None', 'RecAmr', 'RecFr', 'PlayAmr', 'PlayFr']),
	('AnalogS', ['None', 'FM-Radio', 'SndChip']),
	('MicMute', ['MuteOn', 'MuteOff']),
	('Slider', ['Open', 'Close']),
	('TestMode', ['None', 'Mic', 'Speaker', 'Receiver', 'MicRec']),
	('VolSpeech', ['Step%d' % i for i in range(5)]),
	('VolPlayer', ['Step%d' % i for i in range(15)]),
	('SMVoice', ['VB08', 'VB16']),
	('SMPCM0', ['P08', 'P11', 'P12', 'P16', 'P22', 'P24', 'P32', 'P44', 'P48']),
	('ChnVoice', ['Voice', 'Binaural']),
	('ChnPCM0', ['Mono', 'Stereo']),
	('ASP', ['ASP_ON', 'ASP_OFF', 'ASP_FORCE']),
	('PROV_ID', ['ROW', 'KPN', 'NeoChina']),
]

OPS = {
	0x00: 'NoCmd', 0x11: 'ASetAmpG', 0x12: 'ACtrlPPAm', 0x13: 'ACckCtrl', 0x14: 'ASwitMux',
	0x15: 'ASetAdcSR', 0x16: 'ASetDacSR', 0x17: 'AConModeS', 0x18: 'ASetMuxI', 0x19: 'AMonoCtrl',
	0x1A: 'AStCtrl', 0x1B: 'AAdcCtrl', 0x1C: 'ADacCtrl', 0x1D: 'ASetVolt', 0x1E: 'AI2S_RX_C',
	0x1F: 'AI2S_TX_C', 0x21: 'Store21', 0x22: 'DConfAux', 0x23: 'DSetVmPar', 0x24: 'DConfVBSy',
	0x25: 'DConf2S', 0x28: 'DSetVol', 0x29: 'DSetScal', 0x2A: 'DSetMicM', 0x2B: 'DConfJTab',
	0x2C: 'DConfLib', 0x2D: 'DConfPcmA', 0x2E: 'DUser14', 0x2F: 'DUser15', 0x30: 'WaitMS',
	0x31: 'ExtLSMic', 0x32: 'Exit', 0x33: 'JTabReset', 0x34: 'ExtLS', 0x35: 'ExtMic',
	0x36: 'JTabBank', 0x37: 'Nop37', 0x3A: 'DAFE_VRX1', 0x3B: 'DAFE_VRX2', 0x3C: 'DAFE_VTX',
	0x3D: 'DAFE_RING', 0x3E: 'CallFunT', 0x3F: 'CallSubC',
}

# Opcode -> (DSP command, pipe, words sent) for the commands sent as given.
DSP_PLAIN = {0x22: (25, 2, 7), 0x24: (36, 1, 3), 0x28: (40, 1, 4), 0x29: (41, 1, 2),
	0x2A: (42, 1, 1), 0x2C: (44, 1, 14), 0x2D: (45, 2, 4), 0x2E: (50, 2, 2), 0x2F: (49, 2, 4)}
DCONF_2S_TAIL = {0: 9, 1: 9, 2: 18, 3: 18, 4: 18, 5: 14, 6: 14, 7: 23}
LEFT_OUT = 0x03FF  # a branch that tools/sgold/routes.py left out
# The SGOLD's executor (S65 v58 A124A450): 2D has eight words on pipe 1, 2E, 2F and 3A-3D are errors.
SGOLD_PLAIN = {**{op: DSP_PLAIN[op] for op in (0x22, 0x24, 0x28, 0x29, 0x2A, 0x2C)}, 0x2D: (45, 1, 8)}
SGOLD_2S_TAIL = {0: 9, 1: 9, 2: 18, 3: 3}
AFE_SUB = {0x3A: 3, 0x3B: 4, 0x3C: 5, 0x3D: 6}

# PMIC registers after the stock boot (doc/hw/dsp-audio-el71.md facts 32-33, pmic-stock-writes.md).
BOOT_SHADOW = {r: 0x39 for r in (0x40, 0x41, 0x45, 0x50, 0x51, 0x53, 0x54)}
BOOT_SHADOW.update({0x44: 0x79, 0x42: 0x04, 0x5A: 0x03, 0x06: 0x1D, 0x0A: 0x06})


class ScriptError(Exception):
	pass


@dataclass
class Script:
	words: list
	offset: int
	length: int
	table_offset: int = -1
	selectors: list = field(default_factory=lambda: SELECTORS)
	entries: dict = field(default_factory=lambda: ENTRIES)
	scaling: int = 4  # the header word of DSetScal's first default
	type: int = -1  # SGOLD: hwid_get_mobile_type() of the phone it is for (audio_routing_init)

	@property
	def sgold(self):
		return self.selectors is SGOLD_SELECTORS

	def sel_index(self, name):
		return next(i for i, (n, _) in enumerate(self.selectors) if n.lower() == name.lower())

	def w(self, i):
		if i < 0 or i >= len(self.words):
			raise ScriptError('word %#x outside the script' % i)
		return self.words[i]

	@property
	def header(self):
		return self.words[:HEADER_WORDS]


def _u16s(data, off, n):
	return list(struct.unpack_from('<%dH' % n, data, off))


def find_scripts(data):
	"""Every script header in the image: words 0x15/0x17/0x18 = 2/1/4 and sane entries."""
	found = []
	for m in re.finditer(rb'(?s)\x02\x00..\x01\x00\x04\x00', data):
		off = m.start() - 0x15 * 2
		if off < 0 or off % 2:
			continue
		h = _u16s(data, off, HEADER_WORDS)
		if h[0] == 0 or h[3] == 0 or not (h[1] or h[2]):
			continue
		if any(not HEADER_WORDS <= h[e] < 0x8000 for e in range(0x10, 0x15)):
			continue
		length, table = _table_length(data, off)
		if length is None:
			length = 0x8000
		length = min(length, (len(data) - off) // 2)
		found.append(Script(_u16s(data, off, length), off, length, table))
	return found


def _table_length(data, off):
	"""The stock keeps {count, {u16 length, u32 pointer}} in its initialised data."""
	ptr = struct.pack('<I', FLASH_BASE + off)
	for m in re.finditer(re.escape(ptr), data):
		p = m.start()
		if p >= 4 and p % 4 == 0:
			length = struct.unpack_from('<H', data, p - 4)[0]
			if HEADER_WORDS < length < 0x10000:
				return length, p - 4
	return None, -1


def find_sgold_scripts(data):
	"""The SGOLD scripts of an image: word 3 = the DSP mask 0602, twelve scaling words and the format
	words. The header of the S66 and C6V stocks lacks the first word and the volume entry."""
	found = []
	for m in re.finditer(rb'\x02\x06', data):
		at = m.start()
		if at % 2 or at < 6 or len(data) - at < 0x40:
			continue
		h = _u16s(data, at - 6, 0x1B)
		if h[2] > 0xFF or not all(0x400 <= x <= 0x7FFF for x in h[4:0x10]):
			continue
		if h[0x12:0x16] == [3, 0x1A, 3, 8]:
			off, entries, scaling = at - 4, {'on': 0xF, 'off': 0x10}, 3
		elif h[0x13] == 3 and h[0x15] == 3:
			off, entries, scaling = at - 6, {'on': 0x10, 'off': 0x11, 'vol': 0x12}, 4
		else:
			continue
		length = min(0x8000, (len(data) - off) // 2)
		found.append(Script(_u16s(data, off, length), off, length, selectors=SGOLD_SELECTORS,
			entries=entries, scaling=scaling, type=_u16s(data, off + 2, 1)[0]))
	return found


def phone_script(scripts, mobile_type):
	"""The one that the stock takes on a phone of that type; without a type, the first."""
	return next((s for s in scripts if mobile_type in (None, s.type)), None)


def load(path):
	data = Path(path).read_bytes()
	scripts = find_scripts(data) or find_sgold_scripts(data)
	if not scripts:
		raise ScriptError('no audio script found in %s' % path)
	return scripts


# --- decoding ---------------------------------------------------------------------------------

@dataclass
class Cmd:
	pos: int
	op: int
	packed: bool
	absolute: bool
	argc: int
	size: int
	raw: list
	target: int = -1
	template: int = -1


def cmd_at(s, pos):
	w = s.w(pos)
	op, packed, absolute, argc = w >> 9, bool(w & 0x80), bool(w & 0x40), w & 0x3F
	nwords = (argc + 1) // 2 if packed else argc
	if op == 0:
		return Cmd(pos, op, packed, absolute, argc, 0, [])
	if op == 0x3E:
		tpl = s.w(pos + 1)
		n = bin(s.w(tpl) | (s.w(tpl + 1) << 16)).count('1')
		return Cmd(pos, op, packed, absolute, argc, 2 + n,
			[s.w(pos + 2 + i) for i in range(n)], template=tpl)
	if op == 0x3F:
		return Cmd(pos, op, packed, absolute, argc, nwords + 1, [s.w(pos + 1 + i)
			for i in range(nwords)], target=s.w(pos + 1))
	return Cmd(pos, op, packed, absolute, argc, nwords + 1,
		[s.w(pos + 1 + i) for i in range(nwords)])


def branches(s, pos):
	"""(selector, [(branch header pos, command count, length)]) of the node at pos."""
	w = s.w(pos)
	sel, n = w >> 9, w & 0x3F
	out, p = [], pos + 1
	for _ in range(n):
		h = s.w(p)
		count, length = h >> 10, h & 0x3FF
		size = 1 if count == 0 else length
		out.append((p, count, size))
		p += size
	return sel, out


def unpack_args(op, raw, argc, packed, absolute, counters):
	if op == 0x2B:
		hdr = raw[0]
		if not absolute:
			g = hdr >> 13
			hdr = (hdr + counters[g]) & 0xFFFF
			counters[g] = (counters[g] + 0x100) & 0xFFFF
		return [argc, hdr] + list(raw[1:argc])
	if packed:
		out = []
		for w in raw:
			out += [w >> 8, w & 0xFF]
		return out[:argc]
	return list(raw[:argc])


def expand_template(s, cmd):
	"""Template at T: T = override mask for args 16-31, T+1 = mask for args 0-15, T+2 = command
	word, then the fixed args. Overridden args come from the call site in order."""
	tpl = cmd.template
	mask = s.w(tpl + 1) | (s.w(tpl) << 16)
	over = [i for i in range(32) if mask >> i & 1]
	tw = s.w(tpl + 2)
	op, argc = tw >> 9, tw & 0x3F
	fixed, call = tpl + 3, cmd.pos + 2
	raw = []
	if not cmd.packed:
		k = 0
		for i in range(argc):
			if k < len(over) and over[k] == i:
				raw.append(s.w(call))
				call += 1
				k += 1
			else:
				raw.append(s.w(fixed))
				fixed += 1
	else:
		k, i = 0, 0
		while i < argc:
			src = call if k < len(over) and over[k] == i else fixed
			if src == call:
				k += 1
			hi = s.w(src) & 0xFF00
			i += 1
			if k < len(over) and over[k] == i:
				lo = s.w(call) & 0xFF
				call += 1
				k += 1
			else:
				lo = s.w(fixed) & 0xFF
				fixed += 1
			raw.append(hi | lo)
			i += 1
	return op, argc, raw


# --- disassembly ------------------------------------------------------------------------------

def sel_value_name(sel, v, selectors=SELECTORS):
	names = selectors[sel][1] if sel < len(selectors) else None
	if names and v < len(names):
		return names[v]
	return str(v)


def fmt_cmd(s, c):
	name = OPS.get(c.op, 'op%02X' % c.op)
	flags = ('p' if c.packed else '') + ('a' if c.absolute else '')
	if c.op == 0x3F:
		return '%-10s -> %04X' % (name, c.target)
	if c.op == 0x3E:
		op, argc, raw = expand_template(s, c)
		return '%-10s T%04X = %s %s' % (name, c.template, OPS.get(op, 'op%02X' % op),
			' '.join('%04X' % x for x in raw))
	args = ' '.join('%04X' % x for x in c.raw)
	return '%-10s%s %s' % (name, '.' + flags if flags else '', args)


def disassemble(s, start, out, seen=None, depth=0):
	seen = set() if seen is None else seen
	ind = '  ' * depth
	if start in seen:
		out.append('%snode %04X (shown above)' % (ind, start))
		return
	seen.add(start)
	sel, brs = branches(s, start)
	out.append('%snode %04X  select %s' % (ind, start,
		s.selectors[sel][0] if sel < len(s.selectors) else sel))
	for v, (p, count, size) in enumerate(brs):
		out.append('%s  [%s] %d cmd' % (ind, sel_value_name(sel, v, s.selectors), count))
		q, calls = p + 1, []
		for _ in range(count):
			c = cmd_at(s, q)
			out.append('%s    %04X  %s' % (ind, q, fmt_cmd(s, c)))
			if c.op == 0x3F:
				calls.append(c.target)
			if c.op == 0:
				break
			q += c.size
		for t in calls:
			disassemble(s, t, out, seen, depth + 2)


# --- simulation -------------------------------------------------------------------------------

@dataclass
class Sim:
	s: Script
	sel: list
	shadow: dict = field(default_factory=lambda: dict(BOOT_SHADOW))
	events: list = field(default_factory=list)
	counters: list = field(default_factory=lambda: [0] * 8)
	bank: int = 0
	jtab_negate: bool = False
	absolute: bool = False
	asp_value: int = 0
	trace: bool = False
	vlpreg_legacy: bool = False
	calibration: list = None  # SGOLD: DSetScal's words from the phone's EEPROM, for the script's
	volume_node: int = 0  # SGOLD: the last node that chose by a volume

	def pmic(self, reg, value):
		self.shadow[reg] = value & 0xFF
		self.events.append(('pmic', reg, value & 0xFF))

	def dsp(self, cmd, pipe, words):
		self.events.append(('dsp', cmd, pipe, [w & 0xFFFF for w in words]))

	def note(self, *what):
		self.events.append(('note',) + what)

	def sh(self, reg):
		return self.shadow.get(reg, 0)

	# The executor: one opcode with its unpacked args.
	def execute(self, op, a):
		if op == 0x11:
			path, gain = a[0], a[1]
			if path == 0 and gain != 0x39:
				return
			self.amp_gain(path, gain)
		elif op == 0x12:
			self.push_pull(a[0], a[1], a[2])
		elif op == 0x13:
			lvl, mod, dur = a[0], a[1], a[2]
			self.pmic(0x44, (self.sh(0x44) & 0x3F) | (lvl & 3) << 6)
			self.pmic(0x46, (dur & 0x1F) | (mod & 3) << 5)
		elif op == 0x14:
			reg = {1: 0x49, 2: 0x4D, 3: 0x57, 4: 0x4F, 5: 0x55}.get(a[0])
			if reg is None:
				return self.note('bad', 'ASwitMux path %d' % a[0])
			v = a[1] & 0xFF
			if reg == 0x4D:
				v |= self.sh(0x4D) & 0x40
			self.pmic(reg, v)
		elif op == 0x15:
			self.pmic(0x59, (self.sh(0x59) & 0xF0) | (a[0] & 0xF))
		elif op == 0x16:
			self.pmic(0x59, (self.sh(0x59) & 0x0F) | (a[0] & 0xF) << 4)
		elif op in (0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1E, 0x1F):
			reg = {0x17: 0x5A, 0x18: 0x56, 0x19: 0x42, 0x1A: 0x43, 0x1B: 0x4B, 0x1C: 0x52,
				0x1E: 0x5B, 0x1F: 0x5C}[op]
			self.pmic(reg, a[0])
		elif op == 0x1D:
			self.supply(a[0], a[1])
		elif self.s.sgold and (op in (0x2E, 0x2F) or op in AFE_SUB):
			self.note('bad', 'opcode %02X' % op)
		elif self.s.sgold and op in SGOLD_PLAIN:
			cmd, pipe, n = SGOLD_PLAIN[op]
			self.dsp(cmd, pipe, (list(a) + [0] * n)[:n])
		elif self.s.sgold and op == 0x25:
			tail = SGOLD_2S_TAIL.get(a[1])
			if tail is None:
				return self.note('bad', 'DConf2S form %04X' % a[1])
			self.dsp(37, 1, (list(a) + [0] * (2 + tail))[:2 + tail])
		elif op in DSP_PLAIN:
			cmd, pipe, n = DSP_PLAIN[op]
			words = (list(a) + [0] * n)[:n]
			if op in (0x2D, 0x2F):
				words[2] = 0
			self.dsp(cmd, pipe, words)
		elif op == 0x25:
			tail = DCONF_2S_TAIL.get(a[1] & 0xF)
			if tail is None:
				return self.note('bad', 'DConf2S form %04X' % a[1])
			self.dsp(37, 1, (list(a) + [0] * (2 + tail))[:2 + tail])
		elif op == 0x2B:
			count = a[0]
			if self.jtab_negate:
				count = -count
			self.jtab_negate = False
			self.dsp(43, 1, [count] + list(a[1:1 + abs(count)]))
		elif op in AFE_SUB:
			self.dsp(52, 1, [AFE_SUB[op], a[0], a[1]])
		elif op in (0x21, 0x23):
			self.note('store', OPS[op], list(a))
		elif op == 0x30:
			self.note('wait_ms', a[0])
		elif op == 0x31:
			self.note('ext_ls_mic', a[0])
		elif op == 0x32:
			self.note('exit', a[0] if a else 0)
		elif op == 0x34:
			self.note('ext_ls', a[0])
		elif op == 0x35:
			self.note('ext_mic', a[0])
		elif op in (0x36, 0x37, 0x39):
			pass
		else:
			self.note('bad', 'opcode %02X' % op)

	def amp_gain(self, path, gain):
		if path in (4, 5):
			self.pmic(0x50, gain | (0x80 if path == 4 else 0))
		elif path in (7, 8):
			self.pmic(0x53, gain | (0x80 if path == 7 else 0))
		elif path == 2:
			self.pmic(0x44, (self.sh(0x44) & 0xC0) | gain)
		elif path == 9:
			self.pmic(0x54, gain | 0x80)
			if self.sh(0x53) & 0x80:
				self.pmic(0x53, self.sh(0x53) & 0x7F)
		elif path == 6:
			self.pmic(0x51, gain)
			if self.sh(0x50) & 0x80:
				self.pmic(0x50, self.sh(0x50) & 0x7F)
		elif path in (0, 1, 3):
			self.pmic({0: 0x40, 1: 0x41, 3: 0x45}[path], gain)
		else:
			self.note('bad', 'ASetAmpG path %d' % path)

	def supply(self, which, value):
		# Only supply 0x12 (VLPREG) occurs in the scripts seen; the rest are noted, not modelled.
		if which != 0x12:
			return self.note('supply', which, value)
		reg, bit = (0x07, 0x10) if self.vlpreg_legacy else (0x4D, 0x40)
		v = self.sh(reg)
		self.pmic(reg, v | bit if value else v & ~bit)

	def push_pull(self, path, enabled, source):
		src_nib = {0: 8, 2: 9, 4: 10, 6: 11, 8: 12}
		if path in (10, 11, 12, 13):
			reg = 0x48 if path < 12 else 0x4C
			v = self.sh(reg)
			hi = path in (11, 13)
			if enabled == 1:
				if source not in src_nib:
					return self.note('bad', 'ACtrlPPAm source %d' % source)
				v = (v & 0x0F) | src_nib[source] << 4 if hi else (v & 0xF0) | src_nib[source]
			else:
				v &= 0x7F if hi else 0xF7
			self.pmic(reg, v)
		elif path in (14, 15) and source <= 8:
			self.pmic(0x4A if path == 14 else 0x4E, source)
		else:
			self.note('bad', 'ACtrlPPAm %d %d %d' % (path, enabled, source))

	def volume_args(self, a):
		if self.calibration:
			return self.calibration
		at = self.s.scaling + (6 if a[0] else 0)
		return self.s.words[at:at + 2]

	def run_cmd(self, c):
		"""One command of a branch, after decoding."""
		if c.op == 0x33:
			self.counters[:6] = [0] * 6
			self.execute(0x2B, [1, c.raw[0]])
			return
		if c.op == 0x3E:
			op, argc, raw = expand_template(self.s, c)
		else:
			op, argc, raw = c.op, c.argc, c.raw
		a = unpack_args(op, raw, argc, c.packed, self.absolute, self.counters)
		if op == 0x29:
			a = self.volume_args(a)
		elif op == 0x2B:
			a[1] = (a[1] + self.bank) & 0xFFFF
			if self.absolute:
				self.jtab_negate = True
		elif op == 0x36:
			self.bank = 0x80 if a[0] == 1 else 0
		self.execute(op, a)

	def dry_cmd(self, c):
		"""The ASP dry run decodes every command, executes none and keeps opcode 0x37's
		argument. Decoding a DConfJTab still advances the node counters, with the absolute
		flag the last real command left behind."""
		if c.op == 0x33:
			return
		if c.op == 0x3E:
			op, argc, raw = expand_template(self.s, c)
		else:
			op, argc, raw = c.op, c.argc, c.raw
		a = unpack_args(op, raw, argc, c.packed, self.absolute, self.counters)
		if op == 0x37:
			self.asp_value = a[0]

	def select(self, pos, sel):
		node, brs = branches(self.s, pos)
		v = sel[node - 1] if node else 0
		if v >= len(brs):
			raise ScriptError('node %04X: %s = %d but only %d branches' % (
				pos, self.s.selectors[node][0], v, len(brs)))
		p, count, _ = brs[v]
		if self.s.w(p) == LEFT_OUT:
			raise ScriptError('node %04X: branch %d was left out' % (pos, v))
		if self.s.sgold and self.s.selectors[node][0] in ('VolSpeech', 'VolPlayer'):
			self.volume_node = pos
		if self.trace:
			self.note('select', pos, self.s.selectors[node][0],
				sel_value_name(node, v, self.s.selectors))
		return p + 1, count

	def walk(self, entry, sel, dry=False, node=None):
		s = self.s
		pos, stack = s.w(entry) if node is None else node, []
		steps = 0
		while True:
			pos, count = self.select(pos, sel)
			done = 0
			while stack and done == count:
				pos, count, done = stack.pop()
			while done < count:
				steps += 1
				if steps > 100000:
					raise ScriptError('runaway script')
				c = cmd_at(s, pos)
				done += 1
				if not dry:
					self.absolute = c.absolute
				if c.op == 0x3F:
					stack.append((pos + c.size, count, done))
					pos = c.target
					break
				if c.op:
					pos += c.size
					(self.dry_cmd if dry else self.run_cmd)(c)
				while stack and done == count:
					pos, count, done = stack.pop()
			if not stack:
				return self.events

	def request(self, entry, prelude=None):
		"""One routing request as the stock makes it: the state is reset; open and close
		requests (not the menu's volume change, entry 0x14) first dry-run entry 0x14 with
		ASP = 2 to find the ASP value (FUN_A06022A4)."""
		self.counters[:6] = [0] * 6
		self.bank = 0
		self.absolute = False
		if prelude is None:
			prelude = entry != 0x14 and not self.s.sgold
		if prelude:
			sel = list(self.sel)
			sel[SEL_INDEX['asp'] - 1] = 2
			self.asp_value = 0
			self.walk(0x14, sel, dry=True)
			self.note('asp_dry_run', self.asp_value)
		return self.walk(entry, self.sel)

	def run(self, entry):
		return self.request(entry)

	def sgold_volume(self):
		"""A SGOLD stock's volume change: its entry, or for the older scripts of the S66 and C6V the last
		node that chose by a volume."""
		if 'vol' in self.s.entries:
			return self.request(self.s.entries['vol'])
		self.counters[:6] = [0] * 6
		self.bank = 0
		self.absolute = False
		return self.walk(None, self.sel, node=self.volume_node)


# --- emulator traces --------------------------------------------------------------------------

PIPE_BASE = {1: 0x21, 2: 0x3D}
TRACE_RE = re.compile(r'\[\s*([\d.]+)\] \[(DSP|PMIC)\]\s+WRITE\[\d\] ([0-9A-F]+): ([0-9A-F]+)'
	r'.*?(?:\[x(\d+)\])?$')
DSP_LEN = {cmd: n for cmd, _, n in DSP_PLAIN.values()}
DSP_LEN.update({52: 3})


def dsp_words(cmd, words, sgold=False):
	"""Trim a traced command to its length; the pipe also holds older commands' words."""
	if sgold and cmd in (37, 45) and len(words) > 1:
		return words[:8 if cmd == 45 else 2 + SGOLD_2S_TAIL.get(words[1], len(words))]
	if cmd == 43 and words:
		n = words[0] - 0x10000 if words[0] & 0x8000 else words[0]
		return words[:abs(n) + 1]
	if cmd == 37 and len(words) > 1:
		return words[:2 + DCONF_2S_TAIL.get(words[1] & 0xF, len(words))]
	return words[:DSP_LEN.get(cmd, len(words))]


def read_trace(path, start=0.0, end=1e9, sgold=False):
	"""PMIC writes and pipe 1/2 DSP commands of a `--trace-io DSP,PMIC --trace-time` log, in
	order, as (time, event). A command is its pipe's words when COM_SET raises the pipe's bit
	(dsp-boot.md fact 10), cut to the command's length, which is sgold's own for two of them."""
	mem, out = {}, []
	with open(path, errors='replace') as f:
		for line in f:
			m = TRACE_RE.match(line)
			if not m:
				continue
			t = float(m.group(1))
			if t > end:
				break
			addr, val = int(m.group(3), 16), int(m.group(4), 16)
			if m.group(2) == 'PMIC':
				if t >= start:
					out += [(t, ('pmic', addr, val))] * int(m.group(5) or 1)
				continue
			if 0xF6001000 <= addr < 0xF6002800:
				n = (addr - 0xF6001000) // 2
				mem[n] = val
			elif addr == 0xF600001C:
				for p, base in PIPE_BASE.items():
					if val >> p & 1:
						cmd = mem.get(base, 0)
						words = [mem.get(i, 0) for i in range(base + 1, base + 28)]
						if t >= start:
							out.append((t, ('dsp', cmd, p, dsp_words(cmd, words, sgold))))
	return out


def is_player_command(e):
	"""DCONF_PCMA from the player: start (word 2 set) or stop on pipe 1. The script's own
	DCONF_PCMA goes on pipe 2 with word 2 = 0."""
	return e[0] == 'dsp' and e[1] == 45 and (e[2] == 1 or (len(e[3]) > 2 and e[3][2] != 0))


def compare(sim_events, trace_events):
	"""Diff the DSP commands and the PMIC writes separately. Returns (ok, report lines)."""
	lines, ok = [], True
	player = [e for _, e in trace_events if is_player_command(e)]
	for e in player:
		lines.append('player (not script): ' + fmt_event(e))
	trace_events = [(t, e) for t, e in trace_events if not is_player_command(e)]
	for kind in ('dsp', 'pmic'):
		a = [fmt_event(e) for e in sim_events if e[0] == kind]
		b = [fmt_event(e) for _, e in trace_events if e[0] == kind]
		sm = difflib.SequenceMatcher(a=a, b=b, autojunk=False)
		same = sum(blk.size for blk in sm.get_matching_blocks())
		lines.append('%s: script %d, trace %d, matching %d' % (kind, len(a), len(b), same))
		for tag, i1, i2, j1, j2 in sm.get_opcodes():
			if tag == 'equal':
				continue
			ok = False
			for x in a[i1:i2]:
				lines.append('  - script ' + x)
			for x in b[j1:j2]:
				lines.append('  + trace  ' + x)
	return ok, lines


# --- command line -----------------------------------------------------------------------------

def parse_sel(items, selectors=SELECTORS):
	sel = [0] * (len(selectors) - 1)
	index = {name.lower(): i for i, (name, _) in enumerate(selectors)}
	for it in items or []:
		k, _, v = it.partition('=')
		i = index.get(k.lower())
		if i is None or i == 0:
			raise SystemExit('unknown selector %s' % k)
		names = [n.lower() for n in selectors[i][1]]
		sel[i - 1] = int(v, 0) if v[:1].isdigit() else names.index(v.lower())
	return sel


def entry_word(s, name):
	if name in s.entries:
		return s.entries[name]
	return int(name, 16)


def fmt_event(e):
	if e[0] == 'pmic':
		return 'PMIC %02X = %02X' % (e[1], e[2])
	if e[0] == 'dsp':
		return 'DSP %d [%d] %s' % (e[1], e[2], ' '.join('%04X' % w for w in e[3]))
	return ' '.join(str(x) for x in e[1:]).join(('# ', ''))


def main(argv=None):
	ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
	ap.add_argument('cmd', choices=['info', 'dis', 'sim', 'trace', 'check'])
	ap.add_argument('--trace-log', help='check: emulator trace to compare the simulation with')
	ap.add_argument('fullflash', help='fullflash; for trace, the emulator trace.log')
	ap.add_argument('--from', dest='start', type=float, default=0.0, help='trace: start time (s)')
	ap.add_argument('--to', dest='end', type=float, default=1e9, help='trace: end time (s)')
	ap.add_argument('--entry', default='on', help='on, off, e12, e13, e14, e19 or a header '
		'word in hex; sim takes a comma-separated sequence')
	ap.add_argument('--sel', action='append', metavar='NAME=VALUE')
	ap.add_argument('--trace', action='store_true', help='show the branches taken')
	ap.add_argument('--json', action='store_true')
	args = ap.parse_args(argv)
	if args.cmd == 'trace':
		for t, e in read_trace(args.fullflash, args.start, args.end):
			print('%12.6f %s' % (t, fmt_event(e)))
		return
	s = load(args.fullflash)[0]
	if args.cmd == 'info':
		h = s.header
		print('script at %#x (%#x), %d words, table %#x' % (s.offset, FLASH_BASE + s.offset,
			s.length, s.table_offset))
		if s.sgold:
			print('for mobile type %d' % s.type)
		else:
			print('version %#x hwid %#x/%#x build %#04x format %d.%d.%d.%d' % (h[0], h[1], h[2],
				h[3], h[0x15], h[0x16], h[0x17], h[0x18]))
		print('scaling 0: def %04X %04X min %04X %04X max %04X %04X' % tuple(h[s.scaling:s.scaling + 6]))
		print('scaling 1: def %04X %04X min %04X %04X max %04X %04X' % tuple(h[s.scaling + 6:s.scaling + 12]))
		for k, v in s.entries.items():
			print('entry %-4s word %#04x -> %04X' % (k, v, h[v]))
	elif args.cmd == 'dis':
		out = []
		disassemble(s, s.w(entry_word(s, args.entry)), out)
		print('\n'.join(out))
	else:
		sim = Sim(s, parse_sel(args.sel, s.selectors), trace=args.trace)
		for name in args.entry.split(','):
			sim.note('entry', name)
			ev = sim.run(entry_word(s, name))
		if args.cmd == 'check':
			ok, lines = compare(ev, read_trace(args.trace_log, args.start, args.end))
			print('\n'.join(lines))
			print('MATCH' if ok else 'DIFFERENT')
			sys.exit(0 if ok else 1)
		if args.json:
			json.dump(ev, sys.stdout)
		else:
			print('\n'.join(fmt_event(e) for e in ev))


if __name__ == '__main__':
	main()
