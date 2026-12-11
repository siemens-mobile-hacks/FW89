/* SPDX-License-Identifier: MIT */
package com.siemens.mp.wireless.messaging;

import java.io.IOException;
import java.io.InputStream;

import javax.wireless.messaging.SizeExceededException;

/* The Siemens API's copy of JSR-205's MessagePart (MMS before WMA 2.0); nothing sends it. */
public class MessagePart extends javax.wireless.messaging.MessagePart {
	public MessagePart(byte[] contents, int offset, int length, String mimeType, String contentId,
	        String contentLocation, String enc) throws SizeExceededException {
		super(contents, offset, length, mimeType, contentId, contentLocation, enc);
	}

	public MessagePart(byte[] contents, String mimeType, String contentId, String contentLocation,
	        String enc) throws SizeExceededException {
		super(contents, mimeType, contentId, contentLocation, enc);
	}

	public MessagePart(InputStream is, String mimeType, String contentId, String contentLocation,
	        String enc) throws IOException, SizeExceededException {
		super(is, mimeType, contentId, contentLocation, enc);
	}
}
