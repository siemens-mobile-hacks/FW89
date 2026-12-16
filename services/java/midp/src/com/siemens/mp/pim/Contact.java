/* SPDX-License-Identifier: MIT */
package com.siemens.mp.pim;

/* A contact, with JSR-75's field numbers; FW89 has none (PIM). */
public interface Contact extends PIMItem {
	int ADDR = 100;
	int BIRTHDAY = 101;
	int CLASS = 102;
	int EMAIL = 103;
	int FORMATTED_ADDR = 104;
	int FORMATTED_NAME = 105;
	int NAME = 106;
	int NICKNAME = 107;
	int NOTE = 108;
	int ORG = 109;
	int PHOTO = 110;
	int PHOTO_URL = 111;
	int PUBLIC_KEY = 112;
	int PUBLIC_KEY_STRING = 113;
	int REVISION = 114;
	int TEL = 115;
	int TITLE = 116;
	int UID = 117;
	int URL = 118;

	int getPreferredIndex(int field);
}
