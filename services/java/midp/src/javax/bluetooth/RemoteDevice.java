/* SPDX-License-Identifier: MIT */
package javax.bluetooth;

import java.io.IOException;
import javax.microedition.io.Connection;

public class RemoteDevice {
	private final String address;

	protected RemoteDevice(String address) {
		if (address.length() != 12)
			throw new IllegalArgumentException();
		this.address = address.toUpperCase();
		for (int i = 0; i < 12; i++)
			if ("0123456789ABCDEF".indexOf(this.address.charAt(i)) < 0)
				throw new IllegalArgumentException();
	}

	public final String getBluetoothAddress() {
		return address;
	}

	public boolean equals(Object other) {
		return other instanceof RemoteDevice && address.equals(((RemoteDevice)other).address);
	}

	public int hashCode() {
		return address.hashCode();
	}

	public boolean isTrustedDevice() {
		return false;
	}

	public String getFriendlyName(boolean query) throws IOException {
		throw new BluetoothStateException();
	}

	public static RemoteDevice getRemoteDevice(Connection connection) throws IOException {
		if (connection == null)
			throw new NullPointerException();
		throw new IllegalArgumentException();
	}

	public boolean authenticate() throws IOException {
		throw new BluetoothStateException();
	}

	public boolean authorize(Connection connection) throws IOException {
		throw new BluetoothStateException();
	}

	public boolean encrypt(Connection connection, boolean on) throws IOException {
		throw new BluetoothStateException();
	}

	public boolean isAuthenticated() {
		return false;
	}

	public boolean isAuthorized(Connection connection) throws IOException {
		return false;
	}

	public boolean isEncrypted() {
		return false;
	}
}
