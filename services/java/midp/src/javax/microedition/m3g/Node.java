/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import java.util.Vector;

public abstract class Node extends Transformable {
	public static final int NONE = 144;
	public static final int ORIGIN = 145;
	public static final int X_AXIS = 146;
	public static final int Y_AXIS = 147;
	public static final int Z_AXIS = 148;

	Node parent;
	boolean rendering = true, picking = true;
	float alpha = 1f;
	int scope = -1;
	int zTarget = NONE, yTarget = NONE;
	Node zRef, yRef;

	Node() {
	}

	void copyTo(Object3D o) {
		super.copyTo(o);
		Node n = (Node) o;
		n.rendering = rendering;
		n.picking = picking;
		n.alpha = alpha;
		n.scope = scope;
		n.zTarget = zTarget;
		n.yTarget = yTarget;
		n.zRef = zRef;
		n.yRef = yRef;
	}

	/* The node of the copy at the place of node in the original, or null. */
	static Node find(Node copy, Node orig, Node node) {
		if (orig == node)
			return copy;
		if (orig instanceof SkinnedMesh)
			return find(((SkinnedMesh) copy).skeleton, ((SkinnedMesh) orig).skeleton, node);
		if (orig instanceof Group) {
			Group go = (Group) orig, gc = (Group) copy;
			for (int i = 0; i < go.children.size(); i++) {
				Node f = find((Node) gc.children.elementAt(i), (Node) go.children.elementAt(i), node);
				if (f != null)
					return f;
			}
		}
		return null;
	}

	/* Nodes under n, in the copy of a branch, that align themselves to one of the branch's nodes
	   take its copy; one outside the branch stays the reference (JSR-184, Object3D.duplicate). */
	static void alignToCopies(Node n, Node copy, Node orig) {
		Node z = n.zRef == null ? null : find(copy, orig, n.zRef);
		Node y = n.yRef == null ? null : find(copy, orig, n.yRef);
		if (z != null)
			n.zRef = z;
		if (y != null)
			n.yRef = y;
		if (n instanceof SkinnedMesh)
			alignToCopies(((SkinnedMesh) n).skeleton, copy, orig);
		if (n instanceof Group) {
			for (int i = 0; i < ((Group) n).children.size(); i++)
				alignToCopies(((Group) n).getChild(i), copy, orig);
		}
	}

	boolean animatable(int property) {
		return property == AnimationTrack.ALPHA || property == AnimationTrack.PICKABILITY
				|| property == AnimationTrack.VISIBILITY || super.animatable(property);
	}

	void applyAnimation(int property, float[] v, int comps) {
		switch (property) {
		case AnimationTrack.ALPHA:
			alpha = Mat.clamp01(v[0]);
			break;
		case AnimationTrack.PICKABILITY:
			picking = v[0] >= 0.5f;
			break;
		case AnimationTrack.VISIBILITY:
			rendering = v[0] >= 0.5f;
			break;
		default:
			super.applyAnimation(property, v, comps);
		}
	}

	void checkTransform(float[] m) {
		if (m[12] != 0f || m[13] != 0f || m[14] != 0f || m[15] != 1f)
			throw new IllegalArgumentException();
	}

	public Node getParent() {
		return parent;
	}

	public boolean getTransformTo(Node target, Transform transform) {
		if (target == null || transform == null)
			throw new NullPointerException();
		Node root = this;
		while (root.parent != null)
			root = root.parent;
		Node troot = target;
		while (troot.parent != null)
			troot = troot.parent;
		if (root != troot)
			return false;
		float[] a = new float[16], b = new float[16];
		toRoot(a);
		target.toRoot(b);
		if (Mat.isIdentity(b)) {
			System.arraycopy(a, 0, transform.m, 0, 16);
			return true;
		}
		if (!Mat.invert(b, b))
			throw new ArithmeticException();
		Mat.mul(transform.m, b, a);
		return true;
	}

	/* This node's coordinates to its root's. */
	void toRoot(float[] out) {
		System.arraycopy(localTransform(), 0, out, 0, 16);
		for (Node n = parent; n != null; n = n.parent) {
			float[] t = n.localTransform();
			if (t != Mat.IDENTITY)
				Mat.mul(out, t, out);
		}
	}

	public void setAlignment(Node zRef, int zTarget, Node yRef, int yTarget) {
		if (zTarget < NONE || zTarget > Z_AXIS || yTarget < NONE || yTarget > Z_AXIS)
			throw new IllegalArgumentException();
		if (zRef == this || yRef == this)
			throw new IllegalArgumentException();
		if (zRef != null && zRef == yRef && zTarget == yTarget && zTarget != NONE)
			throw new IllegalArgumentException();
		this.zRef = zRef;
		this.zTarget = zTarget;
		this.yRef = yRef;
		this.yTarget = yTarget;
	}

	public Node getAlignmentReference(int axis) {
		if (axis == Z_AXIS)
			return zRef;
		if (axis == Y_AXIS)
			return yRef;
		throw new IllegalArgumentException();
	}

	public int getAlignmentTarget(int axis) {
		if (axis == Z_AXIS)
			return zTarget;
		if (axis == Y_AXIS)
			return yTarget;
		throw new IllegalArgumentException();
	}

	public final void align(Node reference) {
		alignTree(reference);
	}

	void alignTree(Node reference) {
		alignSelf(reference);
	}

	/* The direction of a target of ref, in the coordinates of this node's parent, relative to
	   this node's translation; null when it can't be had. */
	private float[] targetVector(Node ref, int target) {
		if (ref == null)
			return null;
		Transform t = new Transform();
		float[] v = new float[4];
		if (parent == null) {
			Node root = ref;
			while (root.parent != null)
				root = root.parent;
			if (root != this)
				return null;
			ref.toRoot(t.m);
		} else if (!ref.getTransformTo(parent, t)) {
			return null;
		}
		switch (target) {
		case ORIGIN:
			v[3] = 1f;
			break;
		case X_AXIS:
			v[0] = 1f;
			break;
		case Y_AXIS:
			v[1] = 1f;
			break;
		case Z_AXIS:
			v[2] = 1f;
			break;
		default:
			return null;
		}
		Mat.transform4(t.m, v, 0);
		if (target == ORIGIN) {
			v[0] -= tx;
			v[1] -= ty;
			v[2] -= tz;
		}
		return v;
	}

	private static float norm(float[] v) {
		float l = (float) Math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
		if (l > 0f) {
			v[0] /= l;
			v[1] /= l;
			v[2] /= l;
		}
		return l;
	}

	private static void cross(float[] o, float[] a, float[] b) {
		o[0] = a[1] * b[2] - a[2] * b[1];
		o[1] = a[2] * b[0] - a[0] * b[2];
		o[2] = a[0] * b[1] - a[1] * b[0];
	}

	void alignSelf(Node reference) {
		if (zTarget == NONE && yTarget == NONE)
			return;
		float[] r = new float[16];
		Mat.fromQuat(r, q);
		float[] z = {r[2], r[6], r[10], 0f}, y = {r[1], r[5], r[9], 0f};
		if (zTarget != NONE) {
			float[] v = targetVector(zRef != null ? zRef : reference, zTarget);
			if (v != null && norm(v) > 0f) {
				z = v;
			}
		}
		if (yTarget != NONE) {
			float[] v = targetVector(yRef != null ? yRef : reference, yTarget);
			if (v != null)
				y = v;
		}
		float d = y[0] * z[0] + y[1] * z[1] + y[2] * z[2];
		y[0] -= d * z[0];
		y[1] -= d * z[1];
		y[2] -= d * z[2];
		if (norm(y) == 0f)
			return;
		float[] x = new float[3];
		cross(x, y, z);
		/* The rotation whose columns are x, y, z, as a quaternion. */
		float m00 = x[0], m11 = y[1], m22 = z[2];
		float tr = m00 + m11 + m22;
		float qx, qy, qz, qw;
		if (tr > 0f) {
			float s = (float) Math.sqrt(tr + 1f) * 2f;
			qw = 0.25f * s;
			qx = (y[2] - z[1]) / s;
			qy = (z[0] - x[2]) / s;
			qz = (x[1] - y[0]) / s;
		} else if (m00 > m11 && m00 > m22) {
			float s = (float) Math.sqrt(1f + m00 - m11 - m22) * 2f;
			qw = (y[2] - z[1]) / s;
			qx = 0.25f * s;
			qy = (y[0] + x[1]) / s;
			qz = (z[0] + x[2]) / s;
		} else if (m11 > m22) {
			float s = (float) Math.sqrt(1f + m11 - m00 - m22) * 2f;
			qw = (z[0] - x[2]) / s;
			qx = (y[0] + x[1]) / s;
			qy = 0.25f * s;
			qz = (z[1] + y[2]) / s;
		} else {
			float s = (float) Math.sqrt(1f + m22 - m00 - m11) * 2f;
			qw = (x[1] - y[0]) / s;
			qx = (z[0] + x[2]) / s;
			qy = (z[1] + y[2]) / s;
			qz = 0.25f * s;
		}
		localMatrix = null;
		q[0] = qx;
		q[1] = qy;
		q[2] = qz;
		q[3] = qw;
		Mat.quatNormalize(q);
	}

	public void setAlphaFactor(float alphaFactor) {
		if (alphaFactor < 0f || alphaFactor > 1f)
			throw new IllegalArgumentException();
		alpha = alphaFactor;
	}

	public float getAlphaFactor() {
		return alpha;
	}

	public void setRenderingEnable(boolean enable) {
		rendering = enable;
	}

	public boolean isRenderingEnabled() {
		return rendering;
	}

	public void setPickingEnable(boolean enable) {
		picking = enable;
	}

	public boolean isPickingEnabled() {
		return picking;
	}

	public void setScope(int scope) {
		this.scope = scope;
	}

	public int getScope() {
		return scope;
	}

	/* Rendering and picking share read-only transforms throughout a subtree. */
	final float[] composeWith(float[] parentMatrix) {
		float[] local = localTransform();
		if (local == Mat.IDENTITY)
			return parentMatrix;
		if (parentMatrix == Mat.IDENTITY)
			return local;
		float[] result = new float[16];
		Mat.mulNode(result, parentMatrix, local);
		return result;
	}
}
