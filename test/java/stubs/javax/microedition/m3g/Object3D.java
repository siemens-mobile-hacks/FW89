/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public abstract class Object3D {
	Object3D() {}
	public final int animate(int a0) { return 0; }
	public final Object3D duplicate() { return null; }
	public Object3D find(int a0) { return null; }
	public int getReferences(Object3D[] a0) { return 0; }
	public int getUserID() { return 0; }
	public void setUserID(int a0) { }
	public Object getUserObject() { return null; }
	public void setUserObject(Object a0) { }
	public void addAnimationTrack(AnimationTrack a0) { }
	public AnimationTrack getAnimationTrack(int a0) { return null; }
	public void removeAnimationTrack(AnimationTrack a0) { }
	public int getAnimationTrackCount() { return 0; }
}
