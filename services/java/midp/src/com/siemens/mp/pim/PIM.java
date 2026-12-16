/* SPDX-License-Identifier: MIT */
package com.siemens.mp.pim;

/*
 * The Siemens API's PIM, shaped as JSR-75's (doc/java-siemens-api.md). FW89 gives MIDlets no
 * contacts, events or to-dos: there are no lists, and opening one throws PIMException, as
 * JSR-75 does for a list the phone does not have. Games use it for "send to a friend".
 */
public class PIM {
	public static final int CONTACT_LIST = 1;
	public static final int EVENT_LIST = 2;
	public static final int TODO_LIST = 3;
	public static final int READ_ONLY = 1;
	public static final int WRITE_ONLY = 2;
	public static final int READ_WRITE = 3;

	private static final PIM instance = new PIM();

	public PIM() {
	}

	public static PIM getInstance() {
		return instance;
	}

	public PIMList openPIMList(int pimListType, int mode) throws PIMException {
		return openPIMList(pimListType, mode, null);
	}

	public PIMList openPIMList(int pimListType, int mode, String name) throws PIMException {
		if (pimListType < CONTACT_LIST || pimListType > TODO_LIST)
			throw new IllegalArgumentException("type " + pimListType);
		if (mode < READ_ONLY || mode > READ_WRITE)
			throw new IllegalArgumentException("mode " + mode);
		throw new PIMException("no PIM lists");
	}

	public String[] listPIMLists(int pimListType) {
		if (pimListType < CONTACT_LIST || pimListType > TODO_LIST)
			throw new IllegalArgumentException("type " + pimListType);
		return new String[0];
	}

	public String[] supportedSerialFormats(int type) {
		if (type < CONTACT_LIST || type > TODO_LIST)
			throw new IllegalArgumentException();
		return new String[0];
	}

	public PIMItem[] fromSerialFormat(java.io.InputStream input, String encoding)
	        throws PIMException, java.io.UnsupportedEncodingException {
		throw new PIMException("PIM import unavailable", PIMException.FEATURE_NOT_SUPPORTED);
	}

	public void toSerialFormat(PIMItem item, java.io.OutputStream output, String encoding, String format)
	        throws PIMException, java.io.UnsupportedEncodingException {
		throw new PIMException("PIM export unavailable", PIMException.FEATURE_NOT_SUPPORTED);
	}
}
