/* SPDX-License-Identifier: MIT */
package java.lang;

public abstract class Number {
	public Number() {}
	public byte byteValue() { return 0; }
	public short shortValue() { return 0; }
	public abstract int intValue();
	public abstract long longValue();
	public abstract float floatValue();
	public abstract double doubleValue();
}
