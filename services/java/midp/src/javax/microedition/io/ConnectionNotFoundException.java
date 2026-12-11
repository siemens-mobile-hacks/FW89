/* SPDX-License-Identifier: MIT */
package javax.microedition.io;

/* CLDC's: the VM's ROM has it, and that one is used on the phone; this one is for javac and
   the host tests. */
public class ConnectionNotFoundException extends java.io.IOException {
	public ConnectionNotFoundException() {
	}

	public ConnectionNotFoundException(String s) {
		super(s);
	}
}
