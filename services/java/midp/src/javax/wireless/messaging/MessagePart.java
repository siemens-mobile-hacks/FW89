/* SPDX-License-Identifier: MIT */
package javax.wireless.messaging;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;

/* A part of a multipart message (JSR-205): its bytes and its MIME headers. */
public class MessagePart {
	private final byte[] content;
	private final String mime, id, location, encoding;

	public MessagePart(byte[] contents, int offset, int length, String mimeType, String contentId,
	        String contentLocation, String enc) throws SizeExceededException {
		if (mimeType == null || contentId == null)
			throw new IllegalArgumentException();
		content = new byte[contents == null ? 0 : length];
		if (contents != null)
			System.arraycopy(contents, offset, content, 0, length);
		mime = mimeType;
		id = contentId;
		location = contentLocation;
		encoding = enc;
	}

	public MessagePart(byte[] contents, String mimeType, String contentId, String contentLocation,
	        String enc) throws SizeExceededException {
		this(contents, 0, contents == null ? 0 : contents.length, mimeType, contentId,
		        contentLocation, enc);
	}

	public MessagePart(InputStream is, String mimeType, String contentId, String contentLocation,
	        String enc) throws IOException, SizeExceededException {
		this(read(is), mimeType, contentId, contentLocation, enc);
	}

	private static byte[] read(InputStream is) throws IOException {
		if (is == null)
			return new byte[0];
		ByteArrayOutputStream out = new ByteArrayOutputStream();
		byte[] b = new byte[512];
		int n;
		while ((n = is.read(b)) > 0)
			out.write(b, 0, n);
		return out.toByteArray();
	}

	public byte[] getContent() {
		byte[] c = new byte[content.length];
		System.arraycopy(content, 0, c, 0, c.length);
		return c;
	}

	public InputStream getContentAsStream() {
		return new ByteArrayInputStream(content);
	}

	public String getContentID() {
		return id;
	}

	public String getContentLocation() {
		return location;
	}

	public String getEncoding() {
		return encoding;
	}

	public int getLength() {
		return content.length;
	}

	public String getMIMEType() {
		return mime;
	}
}
