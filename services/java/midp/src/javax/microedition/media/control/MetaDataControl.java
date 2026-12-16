/* SPDX-License-Identifier: MIT */
package javax.microedition.media.control;

public interface MetaDataControl extends javax.microedition.media.Control {
	String TITLE_KEY = "title", AUTHOR_KEY = "author", DATE_KEY = "date", COPYRIGHT_KEY = "copyright";

	String[] getKeys();

	String getKeyValue(String key);
}
