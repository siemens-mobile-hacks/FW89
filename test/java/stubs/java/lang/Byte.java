/* SPDX-License-Identifier: MIT */
package java.lang;

public final class Byte extends Number {
	public static final Class TYPE;
	public static final byte MIN_VALUE;
	public static final byte MAX_VALUE;
	static { TYPE = null; MIN_VALUE = 0; MAX_VALUE = 0; }
	public Byte(byte value) {}
	public Byte(String s) throws NumberFormatException {}
	public static byte parseByte(String s) throws NumberFormatException { return 0; }
	public static byte parseByte(String s, int radix) throws NumberFormatException { return 0; }
	public static Byte valueOf(byte b) { return null; }
	public static Byte valueOf(String s) throws NumberFormatException { return null; }
	public static Byte valueOf(String s, int radix) throws NumberFormatException { return null; }
	public static String toString(byte v) { return null; }
	public static String toHexString(byte v) { return null; }
	public int hashCode() { return 0; }
	public boolean equals(Object obj) { return false; }
	public int compareTo(Byte anotherByte) { return 0; }
	public byte byteValue() { return 0; }
	public short shortValue() { return 0; }
	public int intValue() { return 0; }
	public long longValue() { return 0; }
	public float floatValue() { return 0; }
	public double doubleValue() { return 0; }
}
