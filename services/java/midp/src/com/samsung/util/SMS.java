/* SPDX-License-Identifier: MIT */
package com.samsung.util;

import java.io.IOException;

/* Samsung's SMS sending: not supported on FW89. */
public final class SMS {
	public static boolean isSupported() {
		return false;
	}

	public static void send(SM sm) throws IOException {
		throw new IOException("no SMS from Java");
	}
}
