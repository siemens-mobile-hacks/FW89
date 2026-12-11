/* SPDX-License-Identifier: MIT */
package com.sun.cldc.io;

import java.io.IOException;

import javax.microedition.io.Connection;

/* The VM's (its ROM has it, and that one is used on the phone): what Connector asks of a protocol
   class. This one is for javac and the host tests; build_midp.py leaves it out of the jar. */
public interface ConnectionBaseInterface {
	Connection openPrim(String name, int mode, boolean timeouts) throws IOException;
}
