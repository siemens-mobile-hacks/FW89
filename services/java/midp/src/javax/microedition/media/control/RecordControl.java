/* SPDX-License-Identifier: MIT */
package javax.microedition.media.control;

import java.io.IOException;
import java.io.OutputStream;

import javax.microedition.media.Control;
import javax.microedition.media.MediaException;

/* JSR-135's recording control. FW89 records nothing: no Player hands one out. */
public interface RecordControl extends Control {
	void setRecordStream(OutputStream stream);

	void setRecordLocation(String locator) throws IOException, MediaException;

	String getContentType();

	void startRecord();

	void stopRecord();

	void commit() throws IOException;

	int setRecordSizeLimit(int size) throws MediaException;

	void reset() throws IOException;
}
