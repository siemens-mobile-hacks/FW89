/* SPDX-License-Identifier: MIT */
package fw89.midp;

import javax.microedition.media.control.MetaDataControl;

/* The sequence name and copyright are leading meta events in the first
   SMF track. Never search arbitrary note or SysEx bytes for text. */
final class MidiMetadata implements MetaDataControl {
	private String title, copyright;

	private static int word(byte[] d, int i) {
		return d[i] << 24 | (d[i + 1] & 255) << 16 | (d[i + 2] & 255) << 8 | (d[i + 3] & 255);
	}

	MidiMetadata(byte[] d) {
		if (!MidiSound.isSmf(d))
			return;
		int size = word(d, 4);
		if (size < 6 || size > d.length - 16)
			return;
		int pos = size + 8;
		if (word(d, pos) != 0x4d54726b)
			return;
		size = word(d, pos + 4);
		pos += 8;
		if (size < 0 || size > d.length - pos)
			return;
		int end = pos + size;
		while (end - pos >= 4 && d[pos++] == 0 && d[pos++] == -1) {
			int event = d[pos++];
			int len = 0, n = 0, b;
			do {
				if (pos == end || ++n > 4)
					return;
				b = d[pos++] & 255;
				len = (len << 7) | (b & 127);
			} while (b >= 128);
			if (len > end - pos || event == 47)
				return;
			if (len > 0 && len <= 1024) {
				if (event == 3 && title == null)
					title = new String(d, pos, len);
				if (event == 2 && copyright == null)
					copyright = new String(d, pos, len);
			}
			pos += len;
		}
	}

	public String[] getKeys() {
		if (title == null)
			return copyright == null ? new String[0] : new String[] {COPYRIGHT_KEY};
		return copyright == null ? new String[] {TITLE_KEY} : new String[] {TITLE_KEY, COPYRIGHT_KEY};
	}

	public String getKeyValue(String key) {
		if (key == null)
			throw new IllegalArgumentException();
		return TITLE_KEY.equals(key) ? title : COPYRIGHT_KEY.equals(key) ? copyright : null;
	}
}
