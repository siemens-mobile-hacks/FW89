/* SPDX-License-Identifier: MIT */
package java.lang;

public final class Float extends Number {
	public static final Class TYPE;
	public static final float POSITIVE_INFINITY;
	public static final float NEGATIVE_INFINITY;
	public static final float NaN;
	public static final float MAX_VALUE;
	public static final float MIN_VALUE;
	static { TYPE = null; POSITIVE_INFINITY = 0; NEGATIVE_INFINITY = 0; NaN = 0; MAX_VALUE = 0; MIN_VALUE = 0; }
	public Float(float value) {}
	public Float(double value) {}
	public Float(String s) throws NumberFormatException {}
	public static float parseFloat(String s) throws NumberFormatException { return 0; }
	public static Float valueOf(float f) { return null; }
	public static Float valueOf(String s) { return null; }
	public static boolean isNaN(float v) { return false; }
	public static boolean isInfinite(float v) { return false; }
	public static String toString(float f) { return null; }
	public byte byteValue() { return 0; }
	public short shortValue() { return 0; }
	public int intValue() { return 0; }
	public long longValue() { return 0; }
	public float floatValue() { return 0; }
	public double doubleValue() { return 0; }
	public static int floatToIntBits(float value) { return 0; }
	public static float intBitsToFloat(int bits) { return 0; }
	public int hashCode() { return 0; }
	public boolean equals(Object obj) { return false; }
	public int compareTo(Float anotherFloat) { return 0; }
	public String toString() { return null; }
}
