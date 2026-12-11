/* SPDX-License-Identifier: MIT */
package com.siemens.mp.pim;

public class PIMException extends Exception {
	public static final int FEATURE_NOT_SUPPORTED = 0;
	public static final int GENERAL_ERROR = 1;
	public static final int LIST_CLOSED = 2;
	public static final int LIST_NOT_ACCESSIBLE = 3;
	public static final int MAX_CATEGORIES_EXCEEDED = 4;
	public static final int UNSUPPORTED_VERSION = 5;
	public static final int UPDATE_ERROR = 6;

	private final int reason;

	public PIMException() {
		this(null, GENERAL_ERROR);
	}

	public PIMException(String detail) {
		this(detail, GENERAL_ERROR);
	}

	public PIMException(String detail, int reason) {
		super(detail);
		this.reason = reason;
	}

	public int getReason() {
		return reason;
	}
}
