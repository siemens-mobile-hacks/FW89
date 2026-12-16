/* SPDX-License-Identifier: MIT */
package javax.microedition.media.protocol;

public class ContentDescriptor {
	private final String type;

	public ContentDescriptor(String type) {
		this.type = type;
	}

	public String getContentType() {
		return type;
	}
}
