/* SPDX-License-Identifier: MIT */
package com.siemens.mp.media;

public interface Controllable {
	Control[] getControls();

	Control getControl(String controlType);
}
