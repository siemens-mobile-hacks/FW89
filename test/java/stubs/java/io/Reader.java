/* SPDX-License-Identifier: MIT */
package java.io;

public abstract class Reader {
	protected Reader() {}
	public abstract int read() throws IOException;
	public int read(char[] cbuf) throws IOException { return 0; }
	public abstract int read(char[] cbuf, int off, int len) throws IOException;
	public long skip(long n) throws IOException { return 0; }
	public boolean ready() throws IOException { return false; }
	public abstract void close() throws IOException;
	public void mark(int readAheadLimit) throws IOException {}
	public void reset() throws IOException {}
	public boolean markSupported() { return false; }
}
