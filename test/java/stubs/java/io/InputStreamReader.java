/* SPDX-License-Identifier: MIT */
package java.io;

public class InputStreamReader extends Reader {
	public InputStreamReader(InputStream in) {}
	public InputStreamReader(InputStream in, String enc) throws UnsupportedEncodingException {}
	public int read() throws IOException { return 0; }
	public int read(char[] cbuf, int off, int len) throws IOException { return 0; }
	public void close() throws IOException {}
	public String getEncoding() { return null; }
}
