/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

import javax.microedition.lcdui.Choice;

/* The Siemens API's options menu: an implicit XList; choosing an entry sends SELECT_COMMAND. */
public class OptionsMenu extends XList {
	public OptionsMenu(String title) {
		super(title, Choice.IMPLICIT, null);
	}
}
