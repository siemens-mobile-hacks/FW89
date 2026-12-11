/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

/* An XList's search by the letter keys (never called on FW89). */
public interface CharSearchListener {
	void charSearch(XList list, String text);
}
