/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

/* The Siemens API's list: MIDP's, which tells a listener where the highlight moved. */
public class XList extends javax.microedition.lcdui.List {
	private XListStateListener listener;
	private final XListConfig config;

	public XList(String title, int listType, XListConfig config) {
		super(title, listType);
		this.config = config;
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
