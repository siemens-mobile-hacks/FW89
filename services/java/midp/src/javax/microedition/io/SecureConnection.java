/* SPDX-License-Identifier: MIT */
package javax.microedition.io;

public interface SecureConnection extends SocketConnection {
	SecurityInfo getSecurityInfo() throws java.io.IOException;
}
