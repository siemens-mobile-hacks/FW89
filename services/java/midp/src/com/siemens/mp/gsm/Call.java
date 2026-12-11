/* SPDX-License-Identifier: MIT */
package com.siemens.mp.gsm;

import com.siemens.mp.NotAllowedException;

/* FW89 lets no MIDlet dial. */
public class Call {
	public static void start(String number) throws NotAllowedException {
		if (number == null || number.length() == 0)
			throw new IllegalArgumentException();
		throw new NotAllowedException("no calls from Java");
	}
}
