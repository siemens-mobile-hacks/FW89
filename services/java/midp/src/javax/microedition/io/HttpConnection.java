/* SPDX-License-Identifier: MIT */
package javax.microedition.io;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

public interface HttpConnection extends ContentConnection {
	String GET = "GET";
	String POST = "POST";
	String HEAD = "HEAD";
	int HTTP_OK = 200;
	int HTTP_TEMP_REDIRECT = 302;
	int HTTP_SEE_OTHER = 303;
	int HTTP_BAD_REQUEST = 400;
	int HTTP_UNAUTHORIZED = 401;
	int HTTP_FORBIDDEN = 403;
	int HTTP_NOT_FOUND = 404;
	int HTTP_PROXY_AUTH = 407;
	int HTTP_INTERNAL_ERROR = 500;
	int HTTP_NOT_IMPLEMENTED = 501;
	int HTTP_UNAVAILABLE = 503;

	String getURL();

	String getProtocol();

	String getHost();

	String getFile();

	String getRef();

	String getQuery();

	int getPort();

	void setRequestMethod(String method) throws IOException;

	String getRequestMethod();

	void setRequestProperty(String key, String value) throws IOException;

	String getRequestProperty(String key);

	int getResponseCode() throws IOException;

	String getResponseMessage() throws IOException;

	long getExpiration() throws IOException;

	long getDate() throws IOException;

	long getLastModified() throws IOException;

	String getHeaderField(String name) throws IOException;

	int getHeaderFieldInt(String name, int fallback) throws IOException;

	long getHeaderFieldDate(String name, long fallback) throws IOException;

	String getHeaderField(int n) throws IOException;

	String getHeaderFieldKey(int n) throws IOException;

	InputStream openInputStream() throws IOException;

	OutputStream openOutputStream() throws IOException;
}
