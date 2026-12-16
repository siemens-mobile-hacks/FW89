/* SPDX-License-Identifier: MIT */
package javax.bluetooth;

public interface ServiceRecord {
	int NOAUTHENTICATE_NOENCRYPT = 0, AUTHENTICATE_NOENCRYPT = 1, AUTHENTICATE_ENCRYPT = 2;

	DataElement getAttributeValue(int id);

	RemoteDevice getHostDevice();

	int[] getAttributeIDs();

	boolean populateRecord(int[] ids) throws java.io.IOException;

	String getConnectionURL(int security, boolean master);

	void setDeviceServiceClasses(int classes);

	boolean setAttributeValue(int id, DataElement value);
}
