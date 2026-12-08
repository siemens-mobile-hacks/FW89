/* SPDX-License-Identifier: MIT */
package java.io;

public class OutputStreamWriter extends Writer {
	public OutputStreamWriter(OutputStream out) {}
	public OutputStreamWriter(OutputStream out, String enc) throws UnsupportedEncodingException {}
	public void write(char[] cbuf, int off, int len) throws IOException {}
	public void flush() throws IOException {}
	public void close() throws IOException {}
	public String getEncoding() { return null; }
}
