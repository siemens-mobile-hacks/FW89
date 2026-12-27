/* SPDX-License-Identifier: MIT */
package java.io;

public class ByteArrayOutputStream extends OutputStream {
	protected byte[] buf;
	protected int count;
	public ByteArrayOutputStream() {}
	public ByteArrayOutputStream(int size) {}
	public void write(int b) {}
	public void write(byte[] b, int off, int len) {}
	public void writeTo(OutputStream out) throws IOException {}
	public void reset() {}
	public byte[] toByteArray() { return null; }
	public int size() { return 0; }
	public String toString() { return null; }
	public String toString(String enc) { return null; }
}
