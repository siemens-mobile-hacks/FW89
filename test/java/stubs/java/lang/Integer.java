/* SPDX-License-Identifier: MIT */
package java.lang;

public final class Integer extends Number {
	public static final Class TYPE;
	public static final int MIN_VALUE;
	public static final int MAX_VALUE;
	static { TYPE = null; MIN_VALUE = 0; MAX_VALUE = 0; }
	public Integer(int value) {}
	public Integer(String s) throws NumberFormatException {}
	public static int parseInt(String s) throws NumberFormatException { return 0; }
	public static int parseInt(String s, int radix) throws NumberFormatException { return 0; }
	public static Integer valueOf(int b) { return null; }
	public static Integer valueOf(String s) throws NumberFormatException { return null; }
	public static Integer valueOf(String s, int radix) throws NumberFormatException { return null; }
	public static String toString(int v) { return null; }
	public static String toString(int v, int radix) { return null; }
	public static String toBinaryString(int i) { return null; }
	public static String toOctalString(int i) { return null; }
	public static String toHexString(int i) { return null; }
	public int hashCode() { return 0; }
	public boolean equals(Object obj) { return false; }
	public int compareTo(Integer anotherInteger) { return 0; }
	public byte byteValue() { return 0; }
	public short shortValue() { return 0; }
	public int intValue() { return 0; }
	public long longValue() { return 0; }
	public float floatValue() { return 0; }
	public double doubleValue() { return 0; }
}
