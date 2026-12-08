/* SPDX-License-Identifier: MIT */
package java.io;

public abstract class Writer {
	protected Writer() {}
	public abstract void write(char[] cbuf, int off, int len) throws IOException;
	public void write(int c) throws IOException {}
	public void write(char[] cbuf) throws IOException {}
	public void write(String str) throws IOException {}
	public void write(String str, int off, int len) throws IOException {}
	public abstract void flush() throws IOException;
	public abstract void close() throws IOException;
}
