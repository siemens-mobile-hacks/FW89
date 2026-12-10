/* SPDX-License-Identifier: MIT */
package javax.microedition.io;

public interface SecurityInfo {
	String getSuiteName();

	String getSuiteVersion();

	String getSubject();

	String getIssuer();

	boolean isSigned();
}
