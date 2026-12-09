/* SPDX-License-Identifier: MIT */
package javax.microedition.io;

import java.io.IOException;

public interface UDPDatagramConnection extends DatagramConnection {
	int getLocalPort() throws IOException;

	String getLocalAddress() throws IOException;
}
