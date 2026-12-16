/* SPDX-License-Identifier: MIT */
package javax.bluetooth;

public class UUID {
	private static final String BASE = "00001000800000805F9B34FB";
	private final String value;

	public UUID(long id) {
		this(Long.toString(id, 16), true);
	}

	public UUID(String id, boolean shortUUID) {
		int width = shortUUID ? 8 : 32;
		if (id.length() == 0 || id.length() > width)
			throw new IllegalArgumentException();
		StringBuffer s = new StringBuffer(32);
		for (int i = id.length(); i < width; i++)
			s.append('0');
		for (int i = 0; i < id.length(); i++) {
			char c = Character.toUpperCase(id.charAt(i));
			if ("0123456789ABCDEF".indexOf(c) < 0)
				throw new IllegalArgumentException();
			s.append(c);
		}
		if (shortUUID)
			s.append(BASE);
		value = s.toString();
	}

	public String toString() {
		int i = 0;
		while (i < 31 && value.charAt(i) == '0')
			i++;
		return value.substring(i);
	}

	public boolean equals(Object other) {
		return other instanceof UUID && value.equals(((UUID)other).value);
	}

	public int hashCode() {
		return value.hashCode();
	}
}
