/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Hashtable;

/* A jar's manifest: the headers of its main section, continuation lines joined. */
final class Manifest {
	Hashtable props = new Hashtable();

	static Manifest suite(String path, String name) throws IOException {
		/* phoneME already has the suite open on the class path. */
		String entry = "META-INF/MANIFEST.MF";
		InputStream in = Midp.resource("/" + entry);
		Manifest m = read(in);
		if (in != null && m.get("MIDlet-1") == null) {
			/* A parent class loader (the host JDK) may supply an unrelated
			   manifest. Check the suite itself before seeking a JAD. */
			Jar jar = new Jar(path, name);
			m = jar.has(entry) ? parse(jar.read(entry)) : new Manifest();
		}
		m.addJad(path);
		return m;
	}

	/* A suite without a manifest can still be launched using its JAD. */
	static Manifest read(InputStream in) throws IOException {
		if (in == null)
			return new Manifest();
		try {
			byte[] buf = new byte[512];
			ByteArrayOutputStream bytes = new ByteArrayOutputStream(buf.length);
			int n;
			while ((n = in.read(buf, 0, buf.length)) > 0)
				bytes.write(buf, 0, n);
			return parse(bytes.toByteArray());
		} finally {
			in.close();
		}
	}

	/* The .jad beside the jar (its name with .jad): the attributes the manifest lacks. MIDP 1.0
	   suites often have MIDlet-1 in their .jad alone. */
	void addJad(String jarPath) {
		int end = jarPath.length() - 1;
		if (!jarPath.toLowerCase().endsWith(".jar"))
			return;
		String jad = jarPath.substring(0, end) + (jarPath.charAt(end) == 'R' ? "D" : "d");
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
