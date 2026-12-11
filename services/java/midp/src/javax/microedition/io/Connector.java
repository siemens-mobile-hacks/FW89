/* SPDX-License-Identifier: MIT */
package javax.microedition.io;

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/*
 * FW89's Generic Connection Framework (doc/java.md): the connections the phone does not
 * have yet end in an IOException; the interfaces are the specification's.
 */
public class Connector {
	public static final int READ = 1;
	public static final int WRITE = 2;
	public static final int READ_WRITE = 3;

	private Connector() {
	}

	public static Connection open(String name) throws IOException {
		return open(name, READ_WRITE, false);
	}

	public static Connection open(String name, int mode) throws IOException {
		return open(name, mode, false);
	}

	public static Connection open(String name, int mode, boolean timeouts) throws IOException {
		if (name == null)
			throw new IllegalArgumentException("no name");
		if (mode != READ && mode != WRITE && mode != READ_WRITE)
			throw new IllegalArgumentException("bad mode");
		int c = name.indexOf(':');
		if (c < 0)
			throw new IllegalArgumentException("no protocol");
		String protocol = name.substring(0, c);
		/* As the VM's Connector with its fallback path "fw89" (services/java/src/vm.c). */
		Class cl;
		try {
			cl = Class.forName("fw89.j2me." + protocol + ".Protocol");
		} catch (ClassNotFoundException e) {
			throw new ConnectionNotFoundException(protocol);
		}
		try {
			return ((com.sun.cldc.io.ConnectionBaseInterface)cl.newInstance()).openPrim(
			        name.substring(c + 1), mode, timeouts);
		} catch (InstantiationException e) {
			throw new IOException(e.toString());
		} catch (IllegalAccessException e) {
			throw new IOException(e.toString());
		}
	}

	public static DataInputStream openDataInputStream(String name) throws IOException {
		return new DataInputStream(openInputStream(name));
	}

	public static DataOutputStream openDataOutputStream(String name) throws IOException {
		return new DataOutputStream(openOutputStream(name));
	}

	public static InputStream openInputStream(String name) throws IOException {
		return ((InputConnection)open(name, READ, false)).openInputStream();
	}

	public static OutputStream openOutputStream(String name) throws IOException {
		return ((OutputConnection)open(name, WRITE, false)).openOutputStream();
	}
}
