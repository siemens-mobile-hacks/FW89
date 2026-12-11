/* SPDX-License-Identifier: MIT */
package com.siemens.mp.wireless.messaging;

import javax.wireless.messaging.Message;
import javax.wireless.messaging.SizeExceededException;

/* The Siemens API's copy of JSR-205's MultipartMessage. */
public interface MultipartMessage extends Message {
	boolean addAddress(String type, String address);

	void addMessagePart(MessagePart part) throws SizeExceededException;

	String[] getAddresses(String type);

	String getHeader(String headerField);

	MessagePart getMessagePart(String contentID);

	MessagePart[] getMessageParts();

	String getStartContentId();

	String getSubject();

	boolean removeAddress(String type, String address);

	void removeAddresses();

	void removeAddresses(String type);

	boolean removeMessagePart(MessagePart part);

	boolean removeMessagePartId(String contentID);

	boolean removeMessagePartLocation(String contentLocation);

	void setHeader(String headerField, String headerValue);

	void setStartContentId(String contentId);

	void setSubject(String subject);
}
