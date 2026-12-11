/* SPDX-License-Identifier: MIT */
package com.siemens.mp.pim;

import java.util.Enumeration;

/* A list of PIM items; FW89 has none (PIM). */
public interface PIMList {
	String UNCATEGORIZED = null;

	String getName();

	void close() throws PIMException;

	Enumeration items() throws PIMException;

	Enumeration items(String matchingValue) throws PIMException;

	Enumeration items(PIMItem matchingItem) throws PIMException;
}
