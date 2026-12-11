/* SPDX-License-Identifier: MIT */
package com.siemens.mp.io;

import com.siemens.mp.NotAllowedException;

/* The Siemens API's SMS and IrDA data link: FW89 sends no SMS from Java and has no IrDA, so
   nothing is sent and nothing arrives (doc/java-siemens-api.md). */
public class Connection {
	private ConnectionListener listener;

	public Connection(String connectTo) {
	}

	public void send(byte[] data) throws NotAllowedException {
		throw new NotAllowedException("no SMS or IrDA for Java");
	}

	public void setListener(ConnectionListener listener) {
		this.listener = listener;
	}

	public ConnectionListener getListener() {
		return listener;
	}
}
