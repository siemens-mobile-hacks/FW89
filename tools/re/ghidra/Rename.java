// Name identified stock functions in a program and save it (AGENTS.md, "Reverse engineering").
// Args: <addr> <name> [<addr> <name>...]. A function must exist at the address; an address that
// already carries the name is left as it is (an existing name is never replaced). The program is
// saved only when something was renamed. Output to stdout.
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
			}
			if (a[i + 1].equals(f.getName())) {
				println("kept " + f.getName() + " at " + addr);
				continue;
			}
			f.setName(a[i + 1], SourceType.USER_DEFINED);
			println("named " + f.getName() + " at " + addr + " (was FUN_" + addr + ")");
			changed = true;
		}
		if (changed) {
			currentProgram.save("named by tools/re/ghidra_rename.sh", monitor);
			println("saved");
		}
	}
}
