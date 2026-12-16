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

	Enumeration itemsByCategory(String category) throws PIMException;

	String[] getCategories() throws PIMException;

	boolean isCategory(String category) throws PIMException;

	void addCategory(String category) throws PIMException;

	void deleteCategory(String category, boolean deleteUnassignedItems) throws PIMException;

	void renameCategory(String oldName, String newName) throws PIMException;

	int maxCategories();

	boolean isSupportedField(int field);

	int[] getSupportedFields();

	boolean isSupportedAttribute(int field, int attribute);

	int[] getSupportedAttributes(int field);

	boolean isSupportedArrayElement(int field, int element);

	int[] getSupportedArrayElements(int field);

	int getFieldDataType(int field);

	String getFieldLabel(int field);

	String getAttributeLabel(int attribute);

	String getArrayElementLabel(int field, int element);

	int maxValues(int field);

	int stringArraySize(int field);
}
