/* SPDX-License-Identifier: MIT */
package javax.wireless.messaging;

import java.util.Date;

/* WMA (JSR-120/205): FW89 has the classes, and Connector opens no "sms:", "cbs:" or "mms:"
   connection (ConnectionNotFoundException; doc/java-siemens-api.md). */
public interface Message {
	String getAddress();

	void setAddress(String addr);

	Date getTimestamp();
}
