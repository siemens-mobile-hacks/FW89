/* SPDX-License-Identifier: MIT */
package javax.bluetooth;

public class BluetoothConnectionException extends java.io.IOException {
	public static final int UNKNOWN_PSM = 1, SECURITY_BLOCK = 2, NO_RESOURCES = 3;
	public static final int FAILED_NOINFO = 4, TIMEOUT = 5, UNACCEPTABLE_PARAMS = 6;
	private final int status;

	public BluetoothConnectionException(int status) {
		this(status, null);
	}

	public BluetoothConnectionException(int status, String message) {
		super(message);
		if (status < UNKNOWN_PSM || status > UNACCEPTABLE_PARAMS)
			throw new IllegalArgumentException();
		this.status = status;
	}

	public int getStatus() {
		return status;
	}
}
