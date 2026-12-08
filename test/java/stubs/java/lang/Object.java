/* SPDX-License-Identifier: MIT */
package java.lang;

public class Object {
	public Object() {}
	public boolean equals(Object obj) { return this == obj; }
	public int hashCode() { return 0; }
	public String toString() { return null; }
	public final void notify() {}
	public final void notifyAll() {}
	public final void wait() throws InterruptedException {}
	public final void wait(long timeout) throws InterruptedException {}
	public final void wait(long timeout, int nanos) throws InterruptedException {}
	public final Class getClass() { return null; }
}
