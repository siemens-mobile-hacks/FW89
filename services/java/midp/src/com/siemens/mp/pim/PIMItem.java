/* SPDX-License-Identifier: MIT */
package com.siemens.mp.pim;

/* An item of a PIM list; FW89 has none (PIM). */
public interface PIMItem {
	int ATTR_NONE = 0;
	int BINARY = 0;
	int BOOLEAN = 1;
	int DATE = 2;
	int INT = 3;
	int STRING = 4;
	int STRING_ARRAY = 5;

	PIMList getPIMList();

	int[] getFields();

	int countValues(int field);

	String getString(int field, int index);

	int getInt(int field, int index);

	void commit() throws PIMException;
}
