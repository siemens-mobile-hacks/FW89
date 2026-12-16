/* SPDX-License-Identifier: MIT */
package com.siemens.mp.pim;

/* The contacts; FW89 has none (PIM). */
public interface ContactList extends PIMList {
	Contact createContact();

	void removeContact(Contact contact) throws PIMException;

	Contact importContact(Contact contact);
}
