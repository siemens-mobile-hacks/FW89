/* SPDX-License-Identifier: MIT */
package com.siemens.mp.media;

public class MediaException extends Exception {
	public MediaException() {
	}

	public MediaException(String reason) {
		super(reason);
	}
}
