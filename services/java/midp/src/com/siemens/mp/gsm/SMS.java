/* SPDX-License-Identifier: MIT */
package com.siemens.mp.gsm;

import java.io.IOException;

import com.siemens.mp.NotAllowedException;

/* FW89 sends no SMS from Java. */
public class SMS {
	public static int send(String number, byte[] data) throws IOException, NotAllowedException {
		throw new NotAllowedException("no SMS from Java");
	}

	public static int send(String number, String data) throws IOException, NotAllowedException {
		throw new NotAllowedException("no SMS from Java");
	}
}
