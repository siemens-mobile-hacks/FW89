/* SPDX-License-Identifier: MIT */
package java.util;

public class Timer {
	public Timer() {}
	public Timer(boolean daemon) {}
	public Timer(String name) {}
	public Timer(String name, boolean daemon) {}
	public void schedule(TimerTask task, long delay) {}
	public void schedule(TimerTask task, long delay, long period) {}
	public void schedule(TimerTask task, Date time) {}
	public void schedule(TimerTask task, Date firstTime, long period) {}
	public void scheduleAtFixedRate(TimerTask task, long delay, long period) {}
	public void scheduleAtFixedRate(TimerTask task, Date firstTime, long period) {}
	public void cancel() {}
	public int purge() { return 0; }
}
