/* SPDX-License-Identifier: MIT */
package com.siemens.mp.misc;

/* The Siemens API's permission checks: FW89 asks nothing and refuses nothing. */
public class Security {
	public Security() {
	}

	public static boolean SecurityCheck(int type, Object param) {
		return true;
	}

	public static boolean ConfirmationRequest(String text, int type, Object param) {
		return true;
	}
}
