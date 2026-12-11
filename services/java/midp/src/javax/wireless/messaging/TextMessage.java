/* SPDX-License-Identifier: MIT */
package javax.wireless.messaging;

public interface TextMessage extends Message {
	String getPayloadText();

	void setPayloadText(String data);
}
