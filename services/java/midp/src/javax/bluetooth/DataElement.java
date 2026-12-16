/* SPDX-License-Identifier: MIT */
package javax.bluetooth;

import java.util.Vector;

public class DataElement {
	public static final int NULL = 0, BOOL = 40, UUID = 24, STRING = 32, URL = 64;
	public static final int DATSEQ = 48, DATALT = 56;
	public static final int U_INT_1 = 8, U_INT_2 = 9, U_INT_4 = 10, U_INT_8 = 11, U_INT_16 = 12;
	public static final int INT_1 = 16, INT_2 = 17, INT_4 = 18, INT_8 = 19, INT_16 = 20;

	private final int type;
	private long number;
	private Object value;

	public DataElement(int type) {
		this.type = type;
		if (type == DATSEQ || type == DATALT)
			value = new Vector();
		else if (type != NULL)
			throw new IllegalArgumentException();
	}

	public DataElement(boolean flag) {
		type = BOOL;
		number = flag ? 1 : 0;
	}

	public DataElement(int type, long n) {
		this.type = type;
		if (type >= U_INT_1 && type <= U_INT_4) {
			int bits = 8 << (type - U_INT_1);
			if (n < 0 || n >= (1L << bits))
				throw new IllegalArgumentException();
		} else if (type >= INT_1 && type < INT_8) {
			long limit = 1L << ((8 << (type - INT_1)) - 1);
			if (n < -limit || n >= limit)
				throw new IllegalArgumentException();
		} else if (type != INT_8)
			throw new IllegalArgumentException();
		number = n;
	}

	private static byte[] copy(byte[] a) {
		byte[] b = new byte[a.length];
		System.arraycopy(a, 0, b, 0, a.length);
		return b;
	}

	public DataElement(int type, Object data) {
		this.type = type;
		if ((type == STRING || type == URL) && data instanceof String ||
		        type == UUID && data instanceof UUID)
			value = data;
		else if ((type == INT_16 || type == U_INT_16 || type == U_INT_8) &&
		        data instanceof byte[] && ((byte[])data).length == (type == U_INT_8 ? 8 : 16))
			value = copy((byte[])data);
		else
			throw new IllegalArgumentException();
	}

	private Vector sequence() {
		if (!(value instanceof Vector))
			throw new ClassCastException();
		return (Vector)value;
	}

	public void addElement(DataElement e) {
		if (e == null)
			throw new NullPointerException();
		sequence().addElement(e);
	}

	public void insertElementAt(DataElement e, int index) {
		if (e == null)
			throw new NullPointerException();
		sequence().insertElementAt(e, index);
	}

	public boolean removeElement(DataElement e) {
		if (e == null)
			throw new NullPointerException();
		return sequence().removeElement(e);
	}

	public int getSize() {
		return sequence().size();
	}

	public int getDataType() {
		return type;
	}

	public long getLong() {
		if (value != null || type == NULL || type == BOOL)
			throw new ClassCastException();
		return number;
	}

	public boolean getBoolean() {
		if (type != BOOL)
			throw new ClassCastException();
		return number != 0;
	}

	public Object getValue() {
		if (value == null)
			throw new ClassCastException();
		if (value instanceof Vector)
			return sequence().elements();
		return value instanceof byte[] ? copy((byte[])value) : value;
	}
}
