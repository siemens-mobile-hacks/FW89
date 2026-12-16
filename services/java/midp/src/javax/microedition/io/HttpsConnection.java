/* SPDX-License-Identifier: MIT */
package javax.microedition.io;

public interface HttpsConnection extends HttpConnection {
	SecurityInfo getSecurityInfo() throws java.io.IOException;

	int getPort();
}
