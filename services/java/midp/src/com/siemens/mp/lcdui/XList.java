/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

import javax.microedition.lcdui.Image;

/* The Siemens API's list: MIDP's, which tells a listener where the highlight moved. */
public class XList extends javax.microedition.lcdui.List {
	private XListStateListener listener;
	private final XListConfig config;

	private CharSearchListener search;

	public XList(String title, int listType, XListConfig config) {
		super(title, listType);
		this.config = config;
	}

	public XList(String title, int listType, String[] stringElements, Image[] imageElements,
	        XListConfig config) {
		super(title, listType, stringElements, imageElements);
		this.config = config;
	}

	/* No search by letters on FW89: the listener is kept and never called. */
	public void setCharSearchListener(CharSearchListener l) {
		search = l;
	}

	public void setSelectedIndexAfterCharSearchCallback(int index) {
		if (index >= 0 && index < size())
			setSelectedIndex(index, true);
	}

	public XListConfig getConfig() {
		return config;
	}

	public void setXListStateListener(XListStateListener l) {
		listener = l;
	}

	public XListStateListener getXListStateListener() {
		return listener;
	}

	protected void fw89Highlighted(int index) {
		XListStateListener l = listener;
		if (l != null)
			l.highlightStateChanged(this, index);
	}
}
