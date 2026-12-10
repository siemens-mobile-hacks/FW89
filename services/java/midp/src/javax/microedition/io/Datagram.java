/* SPDX-License-Identifier: MIT */
package javax.microedition.io;

import java.io.IOException;

public interface Datagram {
	String getAddress();

	void setAddress(String addr) throws IOException;

	String getLocalAddress();

	int getLocalPort();

	int getPort();

	void setPort(int port);

	int getLength();

	void setLength(int len);

	void setData(byte[] buffer, int offset, int len);

	byte[] getData();

	int getOffset();

	void reset();
}
