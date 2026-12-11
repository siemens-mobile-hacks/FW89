/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

/* Told when an XList's highlighted element moves. */
public interface XListStateListener {
	void highlightStateChanged(XList list, int index);
}
