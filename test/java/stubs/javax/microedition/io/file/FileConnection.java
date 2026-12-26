/* SPDX-License-Identifier: MIT */
/* A compile-time stub (tools/java/build_midlets.py). */
package javax.microedition.io.file;

import java.io.IOException;

public interface FileConnection extends javax.microedition.io.Connection {
	boolean exists();
	void create() throws IOException;
	java.util.Enumeration list() throws IOException;
}
