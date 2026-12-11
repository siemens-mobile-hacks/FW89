/* SPDX-License-Identifier: MIT */
package fw89.j2me.file;

import java.io.IOException;

import javax.microedition.io.Connection;

import com.sun.cldc.io.ConnectionBaseInterface;

/* "file:" for the VM's Connector, through its fallback protocol path "fw89"
   (services/java/src/vm.c): JSR-75's FileConnection (fw89.midp.FileConn). */
public class Protocol implements ConnectionBaseInterface {
	public Connection openPrim(String name, int mode, boolean timeouts) throws IOException {
		return new fw89.midp.FileConn(name, mode);
	}
}
