/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

/* An XList's look, as flags: FW89 keeps them and draws every list the same way. */
public class XListConfig {
	private int flags;

	public XListConfig() {
	}

	public void setFlag(int flag, boolean on) {
		if (flag < 0 || flag > 31)
			throw new IllegalArgumentException();
		flags = on ? flags | 1 << flag : flags & ~(1 << flag);
	}

	public boolean getFlag(int flag) {
		return flag >= 0 && flag <= 31 && (flags & 1 << flag) != 0;
	}
}
