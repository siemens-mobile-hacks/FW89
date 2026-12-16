/* SPDX-License-Identifier: MIT */
package javax.bluetooth;

public class DiscoveryAgent {
	public static final int NOT_DISCOVERABLE = 0, GIAC = 0x9e8b33, LIAC = 0x9e8b00;
	public static final int CACHED = 0, PREKNOWN = 1;

	DiscoveryAgent() {
	}

	public RemoteDevice[] retrieveDevices(int kind) {
		if (kind != CACHED && kind != PREKNOWN)
			throw new IllegalArgumentException();
		return null;
	}

	public boolean startInquiry(int code, DiscoveryListener listener) throws BluetoothStateException {
		throw new BluetoothStateException();
	}

	public boolean cancelInquiry(DiscoveryListener listener) {
		return false;
	}

	public int searchServices(int[] ids, UUID[] services, RemoteDevice device,
	        DiscoveryListener listener) throws BluetoothStateException {
		throw new BluetoothStateException();
	}

	public boolean cancelServiceSearch(int transaction) {
		return false;
	}

	public String selectService(UUID uuid, int security, boolean master) throws BluetoothStateException {
		throw new BluetoothStateException();
	}
}
