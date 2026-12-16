/* SPDX-License-Identifier: MIT */
package javax.bluetooth;

public class DeviceClass {
	private final int bits;

	public DeviceClass(int record) {
		if ((record & 0xff000000) != 0)
			throw new IllegalArgumentException();
		bits = record;
	}

	public int getServiceClasses() {
		return bits & 0xffe000;
	}

	public int getMajorDeviceClass() {
		return bits & 0x1f00;
	}

	public int getMinorDeviceClass() {
		return bits & 0xfc;
	}
}
