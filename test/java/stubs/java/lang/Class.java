/* SPDX-License-Identifier: MIT */
package java.lang;

public final class Class {
	public String getName() { return null; }
	public boolean isInstance(Object obj) { return false; }
	public boolean isAssignableFrom(Class cls) { return false; }
	public Object newInstance() throws InstantiationException, IllegalAccessException { return null; }
	public java.io.InputStream getResourceAsStream(String name) { return null; }
	public static Class forName(String name) throws ClassNotFoundException { return null; }
}
