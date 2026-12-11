/* SPDX-License-Identifier: MIT */
package com.siemens.mp.wireless.messaging;

/* The Siemens API's copy of WMA's MessageConnection; Connector.open("mms:...") fails on FW89. */
public interface MessageConnection extends javax.wireless.messaging.MessageConnection {
	String MULTIPART_MESSAGE = "multipart";
}
