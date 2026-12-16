/* SPDX-License-Identifier: MIT */
package java.security;

/* The array-oriented message digest API of the EL71. */
public abstract class MessageDigest {
	public static MessageDigest getInstance(String algorithm) throws NoSuchAlgorithmException {
		String name = algorithm.toUpperCase();
		if (name.equals("SHA") || name.equals("SHA-1") || name.equals("SHA1"))
			return new Hash(20);
		if (name.equals("SHA-256") || name.equals("SHA256"))
			return new Hash(32);
		throw new NoSuchAlgorithmException(algorithm);
	}

	public abstract void reset();
	public abstract void update(byte[] input, int offset, int len);
	public abstract int digest(byte[] output, int offset, int len) throws DigestException;

	private static native boolean process(int size, byte[] state, byte[] data, int offset,
	        int length, boolean finish);

	private static final class Hash extends MessageDigest {
		private final int size;
		private final byte[] state = new byte[112];

		Hash(int size) {
			this.size = size;
			reset();
		}

		public synchronized void reset() {
			if (!process(size, state, null, 0, 0, false))
				throw new IllegalStateException();
		}

		public synchronized void update(byte[] input, int offset, int len) {
			if (offset < 0 || len < 0 || offset > input.length - len)
				throw new ArrayIndexOutOfBoundsException();
			if (len > 0 && !process(size, state, input, offset, len, false))
				throw new IllegalStateException();
		}

		public synchronized int digest(byte[] output, int offset, int len) throws DigestException {
			if (len < size || offset < 0 || offset > output.length - len)
				throw new DigestException();
			if (!process(size, state, output, offset, size, true))
				throw new DigestException();
			reset();
			return size;
		}
	}
}
