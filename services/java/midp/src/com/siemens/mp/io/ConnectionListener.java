/* SPDX-License-Identifier: MIT */
package com.siemens.mp.io;

public interface ConnectionListener {
	void receiveData(byte[] data);
}
