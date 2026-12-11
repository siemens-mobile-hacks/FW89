/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.io.IOException;
import java.util.Hashtable;

/* A jar's manifest: the headers of its main section, continuation lines joined. */
final class Manifest {
	Hashtable props = new Hashtable();

	static Manifest read(Jar jar) throws IOException {
		if (!jar.has("META-INF/MANIFEST.MF"))
			return new Manifest();
		return parse(jar.read("META-INF/MANIFEST.MF"));
	}

	/* The .jad beside the jar (its name with .jad): the attributes the manifest lacks. MIDP 1.0
	   suites often have MIDlet-1 in their .jad alone. */
	void addJad(String jarPath) {
		if (!jarPath.endsWith(".jar"))
			return;
		String jad = jarPath.substring(0, jarPath.length() - 4) + ".jad";
		if (Native.exists(jad) == 0)
			return;
		try {
			Manifest d = parse(Jar.readFile(jad), false);
			for (java.util.Enumeration e = d.props.keys(); e.hasMoreElements();) {
				Object k = e.nextElement();
				if (!props.containsKey(k))
					props.put(k, d.props.get(k));
			}
		} catch (IOException e) {
			/* a .jad that cannot be read adds nothing */
		}
	}

	static Manifest parse(byte[] bytes) throws IOException {
		return parse(bytes, true);
	}

	/* A manifest's main section ends at its first blank line; a .jad has no sections. */
	static Manifest parse(byte[] bytes, boolean sections) throws IOException {
		Manifest m = new Manifest();
		String text = Utf8.decode(bytes);
		int i = 0, n = text.length();
		while (i < n) {
			int e = text.indexOf("\n", i);
			if (e < 0)
				e = n;
			String line = text.substring(i, e);
			i = e + 1;
			while (line.endsWith("\r"))
				line = line.substring(0, line.length() - 1);
			if (line.length() == 0) {
				if (sections)
					break;
				continue;
			}
			while (i < n && text.charAt(i) == ' ') {
				e = text.indexOf("\n", i);
				if (e < 0)
					e = n;
				String cont = text.substring(i + 1, e);
				while (cont.endsWith("\r"))
					cont = cont.substring(0, cont.length() - 1);
				line += cont;
				i = e + 1;
			}
			int c = line.indexOf(':');
			if (c > 0)
				m.props.put(line.substring(0, c), line.substring(c + 1).trim());
		}
		return m;
	}

	String get(String key) {
		String v = (String)props.get(key);
		return v == null ? null : v;
	}

	String get(String key, String def) {
		String v = get(key);
		return v == null ? def : v;
	}
}
