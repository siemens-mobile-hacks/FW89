/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class AnimationController extends Object3D {
	int start, end;
	float speed = 1f, weight = 1f;
	float refSequence;
	int refWorld;

	public AnimationController() {
	}

	Object3D dup() {
		AnimationController c = new AnimationController();
		copyTo(c);
		c.start = start;
		c.end = end;
		c.speed = speed;
		c.weight = weight;
		c.refSequence = refSequence;
		c.refWorld = refWorld;
		return c;
	}

	boolean isActive(int worldTime) {
		return start == end || (worldTime >= start && worldTime < end);
	}

	int timeToActive(int worldTime) {
		return worldTime < start ? start - worldTime : Integer.MAX_VALUE;
	}

	public void setActiveInterval(int start, int end) {
		if (start > end)
			throw new IllegalArgumentException();
		this.start = start;
		this.end = end;
	}

	public int getActiveIntervalStart() {
		return start;
	}

	public int getActiveIntervalEnd() {
		return end;
	}

	public void setSpeed(float speed, int worldTime) {
		refSequence = getPosition(worldTime);
		refWorld = worldTime;
		this.speed = speed;
	}

	public float getSpeed() {
		return speed;
	}

	public void setPosition(float sequenceTime, int worldTime) {
		refSequence = sequenceTime;
		refWorld = worldTime;
	}

	public float getPosition(int worldTime) {
		return refSequence + speed * (float) (worldTime - refWorld);
	}

	public int getRefWorldTime() {
		return refWorld;
	}

	public void setWeight(float weight) {
		if (weight < 0f)
			throw new IllegalArgumentException();
		this.weight = weight;
	}

	public float getWeight() {
		return weight;
	}
}
