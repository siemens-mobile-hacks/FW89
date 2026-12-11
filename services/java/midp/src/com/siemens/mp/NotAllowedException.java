/* SPDX-License-Identifier: MIT */
package com.siemens.mp;

public class NotAllowedException extends Exception {
	public NotAllowedException() {
	}

	public NotAllowedException(String msg) {
		super(msg);
	}
}
