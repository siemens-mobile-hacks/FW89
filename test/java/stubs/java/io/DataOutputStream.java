/* SPDX-License-Identifier: MIT */
package java.io;

public class DataOutputStream extends OutputStream implements DataOutput {
	public DataOutputStream(OutputStream out) {}
	public final void write(int b) throws IOException {}
	public final void write(byte[] b, int off, int len) throws IOException {}
	public final void writeBoolean(boolean v) throws IOException {}
	public final void writeByte(int v) throws IOException {}
	public final void writeShort(int v) throws IOException {}
	public final void writeChar(int v) throws IOException {}
	public final void writeInt(int v) throws IOException {}
	public final void writeLong(long v) throws IOException {}
	public final void writeUTF(String str) throws IOException {}
	public final int size() { return 0; }
	public void flush() throws IOException {}
	public void close() throws IOException {}
}
