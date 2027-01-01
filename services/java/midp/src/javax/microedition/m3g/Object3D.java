/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import java.util.Vector;

public abstract class Object3D {
	int userID;
	Object userObject;
	Vector tracks;
	/* The animate() pass that last reached this object: a shared object is animated once. */
	int animPass;
	private static int passes;

	Object3D() {
	}

	/* A copy of this object, for duplicate(): each class copies its own fields in dup(). */
	abstract Object3D dup();

	void copyTo(Object3D o) {
		o.userID = userID;
		o.userObject = userObject;
		if (tracks != null)
			o.tracks = copyVector(tracks);
	}

	static Vector copyVector(Vector v) {
		Vector r = new Vector(v.size());
		for (int i = 0; i < v.size(); i++)
			r.addElement(v.elementAt(i));
		return r;
	}

	public final int animate(int time) {
		passes++;
		return animateTree(time, passes);
	}

	int animateTree(int time, int pass) {
		if (animPass == pass)
			return Integer.MAX_VALUE;
		animPass = pass;
		int validity = animateSelf(time);
		int n = getReferences(null);
		if (n > 0) {
			Object3D[] refs = new Object3D[n];
			getReferences(refs);
			for (int i = 0; i < n; i++) {
				if (refs[i] != null) {
					int v = refs[i].animateTree(time, pass);
					if (v < validity)
						validity = v;
				}
			}
		}
		return validity;
	}

	/* Applies this object's own animation tracks: the values of each property are summed with
	   their controllers' weights (JSR-184, Object3D.animate). */
	private int animateSelf(int time) {
		if (tracks == null || tracks.size() == 0)
			return Integer.MAX_VALUE;
		int validity = Integer.MAX_VALUE;
		int n = tracks.size();
		boolean[] done = new boolean[n];
		for (int i = 0; i < n; i++) {
			if (done[i])
				continue;
			AnimationTrack first = (AnimationTrack) tracks.elementAt(i);
			int prop = first.property;
			int comps = first.sequence.components;
			float[] sum = new float[comps < 4 ? 4 : comps];
			float[] value = new float[comps < 4 ? 4 : comps];
			float wsum = 0f;
			boolean any = false;
			for (int j = i; j < n; j++) {
				AnimationTrack t = (AnimationTrack) tracks.elementAt(j);
				if (t.property != prop)
					continue;
				done[j] = true;
				AnimationController c = t.controller;
				if (c == null)
					continue;
				if (!c.isActive(time)) {
					int until = c.timeToActive(time);
					if (until < validity)
						validity = until;
					continue;
				}
				float w = c.weight;
				int v = t.sequence.sample(c.getPosition(time), value);
				if (c.speed != 0f)
					v = 0;
				if (v < validity)
					validity = v;
				if (w == 0f)
					continue;
				any = true;
				wsum += w;
				if (prop == AnimationTrack.ORIENTATION && comps == 4) {
					/* Quaternions are blended on one hemisphere. */
					float d = sum[0] * value[0] + sum[1] * value[1] + sum[2] * value[2]
							+ sum[3] * value[3];
					if (d < 0f)
						w = -w;
				}
				for (int k = 0; k < comps; k++)
					sum[k] += w * value[k];
			}
			if (any) {
				if (prop == AnimationTrack.ORIENTATION)
					Mat.quatNormalize(sum);
				applyAnimation(prop, sum, comps);
			}
		}
		return validity;
	}

	/* Whether this class takes animation of property (AnimationTrack's constants). */
	boolean animatable(int property) {
		return false;
	}

	void applyAnimation(int property, float[] v, int comps) {
	}

	static float colorComp(float v) {
		return Mat.clamp01(v);
	}

	static int rgb(float[] v) {
		return (Mat.colorByte(v[0]) << 16) | (Mat.colorByte(v[1]) << 8) | Mat.colorByte(v[2]);
	}

	public final Object3D duplicate() {
		Object3D copy = dup();
		if (this instanceof Node)
			Node.alignToCopies((Node) copy, (Node) copy, (Node) this);
		return copy;
	}

	/* Keep a private visited set per search so even reentrant calls can
	   traverse cycles. Linear probing at most half full avoids one entry
	   object per node. Use application subclasses' hashCode and equals. */
	private static final class Visited {
		private Object3D[] table = new Object3D[32];
		private int size;

		private static int slot(Object3D[] table, Object3D node) {
			int mask = table.length - 1;
			int hash = node.hashCode();
			int i = (hash ^ (hash >>> 16)) & mask;
			while (table[i] != null && !node.equals(table[i]))
				i = (i + 1) & mask;
			return i;
		}

		boolean add(Object3D node) {
			int i = slot(table, node);
			if (table[i] != null)
				return false;
			table[i] = node;
			if (++size * 2 == table.length) {
				Object3D[] next = new Object3D[table.length * 2];
				for (int j = 0; j < table.length; j++) {
					Object3D n = table[j];
					if (n != null)
						next[slot(next, n)] = n;
				}
				table = next;
			}
			return true;
		}
	}

	public Object3D find(int userID) {
		Visited seen = new Visited();
		return find(userID, seen);
	}

	private Object3D find(int id, Visited seen) {
		if (userID == id)
			return this;
		if (!seen.add(this))
			return null;
		int n = getReferences(null);
		if (n == 0)
			return null;
		Object3D[] refs = new Object3D[n];
		getReferences(refs);
		for (int i = 0; i < n; i++) {
			if (refs[i] != null) {
				Object3D f = refs[i].find(id, seen);
				if (f != null)
					return f;
			}
		}
		return null;
	}

	public int getReferences(Object3D[] out) {
		int n = references(null);
		if (out != null) {
			if (out.length < n)
				throw new IllegalArgumentException();
			if (n != 0)
				references(out);
		}
		return n;
	}

	/* Count or write direct references in file order. Preflight the size
	   before writing into a caller's array. */
	int references(Object3D[] out) {
		int n = tracks == null ? 0 : tracks.size();
		if (out != null) {
			for (int i = 0; i < n; i++)
				out[i] = (Object3D) tracks.elementAt(i);
		}
		return n;
	}

	static int ref(Object3D[] out, int n, Object3D o) {
		if (o == null)
			return n;
		if (out != null)
			out[n] = o;
		return n + 1;
	}

	public int getUserID() {
		return userID;
	}

	public void setUserID(int userID) {
		this.userID = userID;
	}

	public Object getUserObject() {
		return userObject;
	}

	public void setUserObject(Object userObject) {
		this.userObject = userObject;
	}

	public void addAnimationTrack(AnimationTrack animationTrack) {
		if (animationTrack == null)
			throw new NullPointerException();
		if (tracks != null && tracks.contains(animationTrack))
			throw new IllegalArgumentException();
		int prop = animationTrack.property;
		if (!animatable(prop))
			throw new IllegalArgumentException();
		int comps = animationTrack.sequence.components;
		if (!componentsFit(prop, comps))
			throw new IllegalArgumentException();
		if (tracks == null)
			tracks = new Vector();
		for (int i = 0; i < tracks.size(); i++) {
			AnimationTrack t = (AnimationTrack) tracks.elementAt(i);
			if (t.property == prop && t.sequence.components != comps)
				throw new IllegalStateException();
		}
		/* Tracks of one property are kept together. */
		int at = tracks.size();
		for (int i = tracks.size() - 1; i >= 0; i--) {
			if (((AnimationTrack) tracks.elementAt(i)).property == prop) {
				at = i + 1;
				break;
			}
		}
		tracks.insertElementAt(animationTrack, at);
	}

	boolean componentsFit(int prop, int comps) {
		switch (prop) {
		case AnimationTrack.ALPHA:
		case AnimationTrack.DENSITY:
		case AnimationTrack.FAR_DISTANCE:
		case AnimationTrack.FIELD_OF_VIEW:
		case AnimationTrack.INTENSITY:
		case AnimationTrack.NEAR_DISTANCE:
		case AnimationTrack.PICKABILITY:
		case AnimationTrack.SHININESS:
		case AnimationTrack.SPOT_ANGLE:
		case AnimationTrack.SPOT_EXPONENT:
		case AnimationTrack.VISIBILITY:
			return comps == 1;
		case AnimationTrack.AMBIENT_COLOR:
		case AnimationTrack.DIFFUSE_COLOR:
		case AnimationTrack.EMISSIVE_COLOR:
		case AnimationTrack.SPECULAR_COLOR:
		case AnimationTrack.TRANSLATION:
			return comps == 3;
		case AnimationTrack.COLOR:
			return comps == 3 || comps == 4;
		case AnimationTrack.CROP:
			return comps == 2 || comps == 4;
		case AnimationTrack.ORIENTATION:
			return comps == 4;
		case AnimationTrack.SCALE:
			return comps == 1 || comps == 3;
		case AnimationTrack.MORPH_WEIGHTS:
			return comps > 0;
		}
		return false;
	}

	public AnimationTrack getAnimationTrack(int index) {
		if (tracks == null || index < 0 || index >= tracks.size())
			throw new IndexOutOfBoundsException();
		return (AnimationTrack) tracks.elementAt(index);
	}

	public void removeAnimationTrack(AnimationTrack animationTrack) {
		if (tracks != null)
			tracks.removeElement(animationTrack);
	}

	public int getAnimationTrackCount() {
		return tracks == null ? 0 : tracks.size();
	}
}
