/* SPDX-License-Identifier: MIT */
package java.lang;

public final class Double extends Number {
	public static final Class TYPE;
	public static final double POSITIVE_INFINITY;
	public static final double NEGATIVE_INFINITY;
	public static final double NaN;
	public static final double MAX_VALUE;
	public static final double MIN_VALUE;
	static { TYPE = null; POSITIVE_INFINITY = 0; NEGATIVE_INFINITY = 0; NaN = 0; MAX_VALUE = 0; MIN_VALUE = 0; }
	public Double(double value) {}
	public Double(String s) throws NumberFormatException {}
	public static double parseDouble(String s) throws NumberFormatException { return 0; }
	public static Double valueOf(double d) { return null; }
	public static Double valueOf(String s) { return null; }
	public static boolean isNaN(double v) { return false; }
	public static boolean isInfinite(double v) { return false; }
	public static String toString(double d) { return null; }
	public byte byteValue() { return 0; }
	public short shortValue() { return 0; }
	public int intValue() { return 0; }
	public long longValue() { return 0; }
	public float floatValue() { return 0; }
	public double doubleValue() { return 0; }
	public static double longBitsToDouble(long bits) { return 0; }
	public static long doubleToLongBits(double value) { return 0; }
	public int hashCode() { return 0; }
	public boolean equals(Object obj) { return false; }
	public int compareTo(Double anotherDouble) { return 0; }
	public String toString() { return null; }
}
