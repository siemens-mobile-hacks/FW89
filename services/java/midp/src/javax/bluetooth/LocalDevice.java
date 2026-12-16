/* SPDX-License-Identifier: MIT */
package javax.bluetooth;

import javax.microedition.io.Connection;

/* The PAN service has no MIDlet discovery or connection backend. */
public class LocalDevice {
	private LocalDevice() {
	}

	public static LocalDevice getLocalDevice() throws BluetoothStateException {
		throw new BluetoothStateException("Bluetooth unavailable to Java");
	}

	public static boolean isPowerOn() {
		return false;
	}

	public static String getProperty(String key) {
		if (key == null)
			throw new NullPointerException();
		return null;
	}

	public DiscoveryAgent getDiscoveryAgent() {
		return new DiscoveryAgent();
	}

	public String getFriendlyName() {
		return null;
	}

	public String getBluetoothAddress() {
		return null;
	}

	public DeviceClass getDeviceClass() {
		return null;
	}

	public boolean setDiscoverable(int mode) throws BluetoothStateException {
		throw new BluetoothStateException();
	}

	public int getDiscoverable() {
		return DiscoveryAgent.NOT_DISCOVERABLE;
	}

	public ServiceRecord getRecord(Connection notifier) {
		throw new IllegalArgumentException();
	}

	public void updateRecord(ServiceRecord record) throws ServiceRegistrationException {
		throw new ServiceRegistrationException();
	}
}
