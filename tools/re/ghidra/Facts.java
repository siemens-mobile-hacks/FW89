// Read-only queries for a Siemens fullflash program. Args: <command> <args...>; output to stdout.
// SPDX-License-Identifier: MIT
//   funcs  <regex>                  functions whose name matches
//   decomp <addr> [<addr>...]       decompile the functions at these addresses
//   disasm <addr> <n>               n instructions from addr
//   bytes <addr> <n>                n bytes in hex, 16 a line
//   xrefs <addr>                    references to and from the address
//   find <hex> [start end]          memory addresses where the byte pattern (?? allowed) occurs
//   code <addr> [<addr>...]         disassemble, list and decompile code Ghidra left undefined (a
//                                   routine copied to SRAM): a function at each address in this
//                                   read-only session, nothing saved
// Several commands in one run: separate them with "--" (one program load for all).
//@category FW89
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionIterator;
import ghidra.program.model.mem.Memory;
import ghidra.program.model.symbol.Reference;
import java.util.regex.Pattern;

public class Facts extends GhidraScript {
	@Override
	public void run() throws Exception {
		java.util.List<String> cur = new java.util.ArrayList<>();
		for (String s : getScriptArgs()) {
			if (s.equals("--")) {
				if (!cur.isEmpty())
					command(cur.toArray(new String[0]));
				cur.clear();
			} else {
				cur.add(s);
			}
		}
		if (!cur.isEmpty())
			command(cur.toArray(new String[0]));
	}

	private void command(String[] a) throws Exception {
		println("### " + String.join(" ", a));
		Address min = currentProgram.getMinAddress(), max = currentProgram.getMaxAddress();
		switch (a[0]) {
		case "funcs": {
			Pattern p = Pattern.compile(a[1], Pattern.CASE_INSENSITIVE);
			FunctionIterator it = currentProgram.getFunctionManager().getFunctions(true);
			while (it.hasNext()) {
				Function f = it.next();
				if (p.matcher(f.getName()).find())
					println(f.getEntryPoint() + " " + f.getName());
			}
			break;
		}
		case "decomp": {
			DecompInterface di = new DecompInterface();
			di.openProgram(currentProgram);
			for (int i = 1; i < a.length; i++) {
				Address ad = toAddr(a[i]);
				Function f = currentProgram.getFunctionManager().getFunctionAt(ad);
				if (f == null)
					f = currentProgram.getFunctionManager().getFunctionContaining(ad);
				println("// ==== " + ad + " " + (f == null ? "(no function)" : f.getName() + " @ " + f.getEntryPoint()));
				if (f == null)
					continue;
				DecompileResults r = di.decompileFunction(f, 60, monitor);
				println(r != null && r.decompileCompleted() ? r.getDecompiledFunction().getC() : "// decompile failed");
			}
			di.dispose();
			break;
		}
		case "code": {
			DecompInterface di = new DecompInterface();
			di.openProgram(currentProgram);
			for (int i = 1; i < a.length; i++) {
				Address ad = toAddr(a[i]);
				disassemble(ad);
				Function f = currentProgram.getFunctionManager().getFunctionAt(ad);
				if (f == null)
					f = createFunction(ad, null);
				println("// ==== " + ad + " " + (f == null ? "(no function)" : f.getName()));
				if (f == null)
					continue;
				for (ghidra.program.model.listing.Instruction ins :
				     currentProgram.getListing().getInstructions(f.getBody(), true))
					println("//   " + ins.getAddress() + "  " + ins);
				DecompileResults r = di.decompileFunction(f, 60, monitor);
				println(r != null && r.decompileCompleted() ? r.getDecompiledFunction().getC() : "// decompile failed");
			}
			di.dispose();
			break;
		}
		case "disasm": {
			Address ad = toAddr(a[1]);
			int n = Integer.decode(a[2]);
			for (int i = 0; i < n; i++) {
				if (currentProgram.getListing().getInstructionAt(ad) == null)
					break;
				println(ad + "  " + currentProgram.getListing().getInstructionAt(ad));
				ad = ad.add(currentProgram.getListing().getInstructionAt(ad).getLength());
			}
			break;
		}
		case "bytes": {
			Address ad = toAddr(a[1]);
			int n = Integer.decode(a[2]);
			for (int i = 0; i < n; i += 16) {
				StringBuilder sb = new StringBuilder(ad.add(i) + " ");
				for (int j = 0; j < 16 && i + j < n; j++)
					sb.append(String.format("%02X", getByte(ad.add(i + j))));
				println(sb.toString());
			}
			break;
		}
		case "xrefs": {
			Address ad = toAddr(a[1]);
			ghidra.program.model.symbol.ReferenceIterator ti = currentProgram.getReferenceManager().getReferencesTo(ad);
			while (ti.hasNext())
				println("TO   from " + ti.next());
			for (Reference r : currentProgram.getReferenceManager().getReferencesFrom(ad))
				println("FROM to   " + r);
			break;
		}
		case "find": {
			Address s = a.length > 2 ? toAddr(a[2]) : min;
			Address e = a.length > 3 ? toAddr(a[3]) : max;
			String hex = a[1].replace(" ", "");
			byte[] mask = new byte[hex.length() / 2], val = new byte[hex.length() / 2];
			for (int i = 0; i < mask.length; i++) {
				String h = hex.substring(2 * i, 2 * i + 2);
				if (h.equals("??")) {
					mask[i] = 0;
				} else {
					mask[i] = (byte) 0xFF;
					val[i] = (byte) Integer.parseInt(h, 16);
				}
			}
			// own scan in overlapping blocks: the API's findBytes takes a hex string
			Memory mem = currentProgram.getMemory();
			int step = (1 << 20), found = 0, len = mask.length;
			Address p = s;
			byte[] buf = new byte[step + len - 1];
			while (p.compareTo(e) <= 0 && found < 500) {
				int n = (int) Math.min(buf.length, e.subtract(p) + 1);
				try {
					mem.getBytes(p, buf, 0, n);
				} catch (Exception ex) {
					break;
				}
				for (int i = 0; i + len <= n && found < 500; i++) {
					boolean ok = true;
					for (int k = 0; k < len; k++)
						if (mask[k] != 0 && buf[i + k] != val[k]) {
							ok = false;
							break;
						}
					if (ok) {
						println(p.add(i).toString());
						found++;
					}
				}
				if (n < buf.length)
					break;
				p = p.add(step);
			}
			break;
		}
		default:
			println("unknown command " + a[0]);
		}
	}
}
