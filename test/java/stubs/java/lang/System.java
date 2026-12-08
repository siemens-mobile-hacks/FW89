/* SPDX-License-Identifier: MIT */
package java.lang;

public final class System {
	public static final java.io.PrintStream out;
	public static final java.io.PrintStream err;
	static { out = null; err = null; }
	private System() {}
	public static void arraycopy(Object src, int srcPos, Object dest, int destPos, int length) {}
	public static long currentTimeMillis() { return 0; }
	public static void exit(int status) {}
	public static void gc() {}
	public static String getProperty(String key) { return null; }
	public static int identityHashCode(Object x) { return 0; }
	public static void runFinalization() {}
	public static long nanoTime() { return 0; }
	public static void setProperty(String key, String value) {}
}
