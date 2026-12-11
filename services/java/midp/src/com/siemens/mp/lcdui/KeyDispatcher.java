/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

/* Sees a Siemens Form's key presses first: true when it used the key. */
public interface KeyDispatcher {
	boolean keyEvent(int keyCode);
}
