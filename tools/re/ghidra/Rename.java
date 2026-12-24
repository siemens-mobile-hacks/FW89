// Name identified stock functions in a program and save it (AGENTS.md, "Reverse engineering").
// Args: <addr> <name> [<addr> <name>...]. Where no function exists one is made. Only a function
// without a name of its own (FUN_...) is named: an existing name is never replaced, but reported.
// The program is saved only when something was named. Output to stdout.
// SPDX-License-Identifier: MIT
//@category FW89
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.SourceType;

public class Rename extends GhidraScript {
	@Override
	public void run() throws Exception {
		String[] a = getScriptArgs();
		if (a.length < 2 || a.length % 2 != 0)
			throw new IllegalArgumentException("args: <addr> <name> [<addr> <name>...]");
		boolean changed = false;
		for (int i = 0; i < a.length; i += 2) {
			Address addr = toAddr(a[i]);
			Function f = getFunctionAt(addr);
			if (f == null) {
				f = createFunction(addr, a[i + 1]);
				if (f == null) {
					println("no function at " + a[i]);
					continue;
				}
				println("named " + f.getName() + " at " + addr + " (new function)");
				changed = true;
				continue;
			}
			if (a[i + 1].equals(f.getName())) {
				println("kept " + f.getName() + " at " + addr);
				continue;
			}
			String old = f.getName();
			if (f.getSymbol().getSource() != SourceType.DEFAULT) {
				println("not named " + a[i + 1] + ": " + addr + " is already " + old);
				continue;
			}
			f.setName(a[i + 1], SourceType.USER_DEFINED);
			println("named " + f.getName() + " at " + addr + " (was " + old + ")");
			changed = true;
		}
		if (changed) {
			currentProgram.save("named by tools/re/ghidra_rename.sh", monitor);
			println("saved");
		}
	}
}
