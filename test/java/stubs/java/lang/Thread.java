/* SPDX-License-Identifier: MIT */
package java.lang;

public class Thread implements Runnable {
	public static final int MIN_PRIORITY;
	public static final int NORM_PRIORITY;
	public static final int MAX_PRIORITY;
	static { MIN_PRIORITY = 1; NORM_PRIORITY = 5; MAX_PRIORITY = 10; }
	private Runnable target;
	public Thread() {}
	public Thread(Runnable target) {}
	public Thread(Runnable target, String name) {}
	public Thread(String name) {}
	public static Thread currentThread() { return null; }
	public static void yield() {}
	public static void sleep(long millis) throws InterruptedException {}
	public static void sleep(long millis, int nanos) throws InterruptedException {}
	public void run() {}
	public synchronized void start() {}
	public void interrupt() {}
	public boolean isInterrupted() { return false; }
	public boolean isAlive() { return false; }
	public void join() throws InterruptedException {}
	public void join(long millis) throws InterruptedException {}
	public final String getName() { return null; }
	public final void setName(String name) {}
	public final int getPriority() { return 0; }
	public final void setPriority(int newPriority) {}
	public String toString() { return null; }
}
