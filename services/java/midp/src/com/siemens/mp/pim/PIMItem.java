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

	boolean isModified();

	int getAttributes(int field, int index);

	void removeValue(int field, int index);

	byte[] getBinary(int field, int index);

	void addBinary(int field, int attributes, byte[] value, int offset, int length);

	void setBinary(int field, int index, int attributes, byte[] value, int offset, int length);

	long getDate(int field, int index);

	void addDate(int field, int attributes, long value);

	void setDate(int field, int index, int attributes, long value);

	void addInt(int field, int attributes, int value);

	void setInt(int field, int index, int attributes, int value);

	void addString(int field, int attributes, String value);

	void setString(int field, int index, int attributes, String value);

	boolean getBoolean(int field, int index);

	void addBoolean(int field, int attributes, boolean value);

	void setBoolean(int field, int index, int attributes, boolean value);

	String[] getStringArray(int field, int index);

	void addStringArray(int field, int attributes, String[] value);

	void setStringArray(int field, int index, int attributes, String[] value);

	void addToCategory(String category) throws PIMException;

	void removeFromCategory(String category);

	String[] getCategories();

	int maxCategories();
}
