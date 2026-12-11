/* SPDX-License-Identifier: MIT */
package com.samsung.util;

/* A Samsung short message; SMS.send refuses it (no messaging from Java on FW89). */
public class SM {
	private String dest, callback, data;

	public SM() {
	}

	public SM(String dest, String callback, String textMessage) {
		this.dest = dest;
		this.callback = callback;
		this.data = textMessage;
	}

	public void setDestAddress(String address) {
		dest = address;
	}

	public String getDestAddress() {
		return dest;
	}

	public void setCallbackAddress(String address) {
		callback = address;
	}

	public String getCallbackAddress() {
		return callback;
	}

	public void setData(String textMessage) {
		data = textMessage;
	}

	public String getData() {
		return data;
	}
}
