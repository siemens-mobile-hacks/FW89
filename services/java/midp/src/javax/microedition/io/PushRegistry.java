/* SPDX-License-Identifier: MIT */
package javax.microedition.io;

/* No background launcher or inbound connections are registered on FW89. */
public class PushRegistry {
	public static String[] listConnections(boolean available) {
		return new String[0];
	}

	public static String getMIDlet(String connection) {
		if (connection == null)
			throw new NullPointerException();
		return null;
	}

	public static String getFilter(String connection) {
		return getMIDlet(connection);
	}

	public static boolean unregisterConnection(String connection) {
		if (connection == null)
			throw new NullPointerException();
		return false;
	}

	public static void registerConnection(String connection, String midlet, String filter)
	        throws java.io.IOException, ClassNotFoundException {
		if (connection == null || midlet == null || filter == null)
			throw new NullPointerException();
		throw new ConnectionNotFoundException("push unavailable");
	}

	public static long registerAlarm(String midlet, long time)
	        throws ClassNotFoundException, ConnectionNotFoundException {
		if (midlet == null)
			throw new NullPointerException();
		throw new ConnectionNotFoundException("alarms unavailable");
	}
}
