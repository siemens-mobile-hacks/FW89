# SPDX-License-Identifier: MIT
#
# Prints the CPU, clock, EBU, watchdog and interrupt state at the moment the stock bootcore
# jumps into the firmware slot. Facts and the documented command line: doc/hw/boot-handover.md.
#
# Commands defined here:
#   handover-stop ADDR [ADDR...]  break on any of the addresses, continue, report which was hit
#   handover-dump                 print the state (reads only registers without read side effects)
#
# Register addresses and fields: bsp lib/gen/pmb8876_regs.h. Frequencies follow bsp lib/cpu.c.

set pagination off
set confirm off
set architecture armv5te

python
import gdb

OSC = 26000000
CLK32K = 32768


def rd(addr):
	data = gdb.selected_inferior().read_memory(addr, 4).tobytes()
	return int.from_bytes(data, "little")


def reg(name):
	return int(gdb.parse_and_eval("$" + name)) & 0xFFFFFFFF


def field(value, hi, lo):
	return (value >> lo) & ((1 << (hi - lo + 1)) - 1)


def mhz(hz):
	return "off" if hz == 0 else "%.3f MHz" % (hz / 1e6)


class Cgu:
	def __init__(self):
		self.osc = rd(0xF45000A0)
		self.con0 = rd(0xF45000A4)
		self.con1 = rd(0xF45000A8)
		self.con2 = rd(0xF45000AC)
		self.stat = rd(0xF45000B0)
		self.con3 = rd(0xF45000B4)

	def pll_core(self):
		if not (self.osc & 1) or not (self.stat & (1 << 13)):
			return 0
		ndiv = field(self.osc, 21, 16)
		mdiv = field(self.osc, 27, 24)
		return OSC * (ndiv + 1) // (mdiv + 1)

	def pll(self):
		if not (self.osc & (1 << 8)):
			return OSC
		return self.pll_core()

	def phase(self, n):
		if not (self.osc & (1 << (8 + n))):
			return self.pll()
		if not (self.osc & (1 << n)):
			return 0
		cfg = field(self.con0, 8 * n - 1, 8 * (n - 1))
		k1, k2 = field(cfg, 6, 3), field(cfg, 2, 0)
		core = self.pll_core()
		if core == 0 or k1 == 0 or k2 > 5:
			return 0
		div = k1 * 6 + k2
		return (core // div) * 12 + ((core % div) * 12) // div

	def ahb(self):
		sel = field(self.con1, 22, 20)
		return {0: OSC, 1: 0, 2: self.pll(), 3: self.phase(1), 4: self.phase(2),
			5: self.phase(3), 6: self.phase(4)}.get(sel, 0)

	def cpu(self):
		if not (self.con2 & (1 << 12)):
			return self.ahb()
		return self.ahb() // (field(self.con2, 9, 8) + 1)

	def ebu(self):
		sel = field(self.con2, 6, 4)
		return {0: OSC, 1: 0, 2: self.pll(), 3: self.phase(1), 4: self.phase(2),
			5: self.phase(3), 6: self.phase(4), 7: self.ahb()}[sel]

	def fsys(self):
		sel = field(self.con1, 17, 16)
		return {0: OSC, 2: self.pll() // 2}.get(sel, 0)

	def fpi1(self):
		sel = field(self.con1, 1, 0)
		if sel == 0:
			return OSC
		if sel == 1:
			return CLK32K
		if sel == 2:
			return (self.pll() // 2) >> field(self.con1, 5, 4)
		return 0

	def fpi2(self):
		if self.con1 & (1 << 25):
			return self.pll() >> (field(self.con1, 29, 28) + 1)
		if self.con1 & (1 << 24):
			return 0
		return OSC

	def dsp(self):
		sel = field(self.con2, 2, 0)
		return {0: OSC, 2: self.pll(), 3: self.phase(1)}.get(sel, 0)

	def ahb_per(self):
		sel = field(self.con3, 1, 0)
		if sel == 0:
			return OSC
		if sel == 1:
			return CLK32K
		if sel == 2:
			return (self.pll() // 2) >> field(self.con3, 5, 4)
		return 0

	def clk48m(self):
		sel = field(self.con2, 15, 14)
		base = {0: OSC, 2: self.phase(4)}.get(sel, 0)
		return base >> field(self.con3, 25, 24)

	def mmci(self):
		sel = field(self.con3, 9, 8)
		base = {0: OSC, 1: CLK32K, 2: self.phase(4)}.get(sel, 0)
		return base >> field(self.con3, 13, 12)


def dump_cpu():
	cpsr = reg("cpsr")
	modes = {0x10: "USR", 0x11: "FIQ", 0x12: "IRQ", 0x13: "SVC", 0x17: "ABT", 0x1B: "UND", 0x1F: "SYS"}
	print("== CPU")
	print("PC=%08X LR=%08X SP=%08X" % (reg("pc"), reg("lr"), reg("sp")))
	print("R0-R3=%08X %08X %08X %08X" % (reg("r0"), reg("r1"), reg("r2"), reg("r3")))
	print("CPSR=%08X mode=%s I=%d F=%d T=%d" % (cpsr, modes.get(cpsr & 0x1F, "?%02X" % (cpsr & 0x1F)),
		(cpsr >> 7) & 1, (cpsr >> 6) & 1, (cpsr >> 5) & 1))
	sctlr = reg("SCTLR_EL1")
	print("SCTLR=%08X M(MMU)=%d C(DCache)=%d W=%d I(ICache)=%d V(high vectors)=%d RR=%d L4=%d" % (
		sctlr, sctlr & 1, (sctlr >> 2) & 1, (sctlr >> 3) & 1, (sctlr >> 12) & 1, (sctlr >> 13) & 1,
		(sctlr >> 14) & 1, (sctlr >> 15) & 1))
	print("TTBR0=%08X DACR=%08X FCSEIDR=%08X" % (reg("TTBR0_EL1"), reg("DACR"), reg("FCSEIDR")))
	print("(DTCM/ITCM region registers c9,c1 are not exposed by the gdbstub: see the TCM trace)")


def dump_scu():
	print("== SCU")
	romamcr = rd(0xF440007C)
	print("ROMAMCR=%08X (BROM mounted at 0: %d)" % (romamcr, romamcr & 1))
	print("RST_SR=%08X CHIPID=%08X BOOT_FLAG=%08X" % (rd(0xF4400010), rd(0xF4400060), rd(0xF4400078)))
	con0, con1, sr = rd(0xF4400024), rd(0xF4400028), rd(0xF440002C)
	print("WDTCON0=%08X (REL=%04X ENDINIT=%d LCK=%d) WDTCON1=%08X (IR=%d DR=%d)" % (
		con0, con0 >> 16, con0 & 1, (con0 >> 1) & 1, con1, (con1 >> 2) & 1, (con1 >> 3) & 1))
	print("WDT_SR=%08X (TIM=%04X DS(disabled)=%d TO(time-out mode)=%d PR=%d OE=%d AE=%d IS=%d)" % (
		sr, sr >> 16, (sr >> 3) & 1, (sr >> 4) & 1, (sr >> 5) & 1, (sr >> 1) & 1, sr & 1, (sr >> 2) & 1))
	print("EBUCLC1=%08X EBUCLC2=%08X EBUCLC=%08X" % (rd(0xF4400040), rd(0xF4400044), rd(0xF4400048)))


def dump_cgu():
	c = Cgu()
	print("== CGU")
	print("OSC=%08X CON0=%08X CON1=%08X CON2=%08X CON3=%08X STAT=%08X" % (
		c.osc, c.con0, c.con1, c.con2, c.con3, c.stat))
	print("PLL: power=%d bypass_n=%d NDIV=%d MDIV=%d lock=%d core=%s" % (
		c.osc & 1, (c.osc >> 8) & 1, field(c.osc, 21, 16), field(c.osc, 27, 24),
		(c.stat >> 13) & 1, mhz(c.pll_core())))
	for n in range(1, 5):
		cfg = field(c.con0, 8 * n - 1, 8 * (n - 1))
		bypassed = not (c.osc >> (8 + n)) & 1
		print("PHASE%d: power=%d bypass_n=%d K1=%d K2=%d -> %s%s" % (n, (c.osc >> n) & 1,
			(c.osc >> (8 + n)) & 1, field(cfg, 6, 3), field(cfg, 2, 0), mhz(c.phase(n)),
			" (bypassed: PLL output)" if bypassed else ""))
	print("CPU=%s AHB=%s EBU=%s FSYS=%s FPI1=%s FPI2=%s DSP=%s AHB_PER=%s CLK48M=%s MMCI=%s" % (
		mhz(c.cpu()), mhz(c.ahb()), mhz(c.ebu()), mhz(c.fsys()), mhz(c.fpi1()), mhz(c.fpi2()),
		mhz(c.dsp()), mhz(c.ahb_per()), mhz(c.clk48m()), mhz(c.mmci())))
	return c


def dump_ebu():
	print("== EBU")
	print("CLC=%08X CON=%08X BFCON=%08X USERCON=%08X" % (
		rd(0xF0000000), rd(0xF0000010), rd(0xF0000020), rd(0xF0000190)))
	for n in range(7):
		addrsel = rd(0xF0000080 + n * 8)
		buscon = rd(0xF00000C0 + n * 8)
		busap = rd(0xF0000100 + n * 8)
		window = ""
		if addrsel & 1:
			base = addrsel & 0xFFFFF000
			size = 1 << (27 - field(addrsel, 7, 4))
			window = " -> %08X..%08X %s" % (base, base + size - 1,
				["async", "async-mux", "burst-flash0", "SDRAM0", "SDRAM1", "burst-flash1", "?6", "?7"][
					field(buscon, 30, 28)])
		print("CS%d ADDRSEL=%08X BUSCON=%08X BUSAP=%08X%s" % (n, addrsel, buscon, busap, window))
	for n in range(2):
		print("SDRAM%d REF=%08X CON=%08X MOD=%08X STAT=%08X" % (n, rd(0xF0000040 + n * 8),
			rd(0xF0000050 + n * 8), rd(0xF0000060 + n * 8), rd(0xF0000070 + n * 8)))


def dump_vic():
	print("== VIC")
	print("IRQ_CON=%08X FIQ_CON=%08X" % (rd(0xF280000C), rd(0xF2800008)))
	enabled = []
	for n in range(170):
		con = rd(0xF2800030 + n * 4)
		if con:
			enabled.append("%d:%X" % (n, con))
	print("CON(n)!=0: %s" % (" ".join(enabled) if enabled else "none"))


def dump_misc(cgu):
	print("== GPIO, STM, USART0")
	wadog = rd(0xF4300118)
	print("PM_WADOG (DSPOUT1, F4300118)=%08X PS=%s DIR=%s DATA=%d" % (wadog,
		"manual" if wadog & (1 << 8) else "alt", "out" if wadog & (1 << 10) else "in", (wadog >> 9) & 1))
	stm_clc = rd(0xF4B00000)
	tim0 = rd(0xF4B00010)
	rmc = field(stm_clc, 15, 8)
	div = rmc
	if rmc and cgu.con1 & (1 << 25):
		div += field(stm_clc, 23, 16)
	freq = cgu.fpi2() // div if div else 0
	elapsed = " = %.1f ms if the STM rate never changed" % (tim0 * 1000.0 / freq) if freq else ""
	print("STM_CLC=%08X TIM0=%08X (STM clock %s)%s" % (stm_clc, tim0, mhz(freq), elapsed))
	print("USART0 CLC=%08X CON=%08X BG=%08X FDV=%08X" % (
		rd(0xF1000000), rd(0xF1000010), rd(0xF1000014), rd(0xF1000018)))


class HandoverStop(gdb.Command):
	"""handover-stop ADDR [ADDR...]: break on any of the addresses and continue."""

	def __init__(self):
		super().__init__("handover-stop", gdb.COMMAND_RUNNING)

	def invoke(self, arg, from_tty):
		breakpoints = [gdb.Breakpoint("*" + a, internal=True) for a in arg.split()]
		gdb.execute("continue")
		for bp in breakpoints:
			bp.delete()
		print("== stopped at %08X" % reg("pc"))


class HandoverDump(gdb.Command):
	"""handover-dump: print the handover state."""

	def __init__(self):
		super().__init__("handover-dump", gdb.COMMAND_DATA)

	def invoke(self, arg, from_tty):
		dump_cpu()
		dump_scu()
		cgu = dump_cgu()
		dump_ebu()
		dump_vic()
		dump_misc(cgu)


HandoverStop()
HandoverDump()
end
