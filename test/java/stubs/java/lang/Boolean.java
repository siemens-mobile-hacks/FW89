/* SPDX-License-Identifier: MIT */
package java.lang;

public final class Boolean {
	public static final Boolean TRUE;
	public static final Boolean FALSE;
	public static final Class TYPE;
	static { TRUE = null; FALSE = null; TYPE = null; }
	public Boolean(boolean value) {}
	public Boolean(String s) {}
	public static boolean parseBoolean(String s) { return false; }
	public static Boolean valueOf(boolean b) { return null; }
	public static Boolean valueOf(String s) { return null; }
	public boolean booleanValue() { return false; }
	public static String toString(boolean b) { return null; }
	public String toString() { return null; }
	public int hashCode() { return 0; }
	public boolean equals(Object obj) { return false; }
	public static boolean getBoolean(String name) { return false; }
	public int compareTo(Boolean b) { return 0; }
}
