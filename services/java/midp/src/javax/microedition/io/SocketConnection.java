/* SPDX-License-Identifier: MIT */
package javax.microedition.io;

public interface SocketConnection extends StreamConnection {
	byte DELAY = 0;
	byte LINGER = 1;
	byte KEEPALIVE = 2;
	byte SNDBUF = 3;
	byte RCVBUF = 4;

	void setSocketOption(byte option, int value) throws IllegalArgumentException;

	int getSocketOption(byte option) throws IllegalArgumentException;

	String getLocalAddress();

	int getLocalPort();

	String getAddress();

	int getPort();
}
