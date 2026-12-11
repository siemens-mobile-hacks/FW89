/* SPDX-License-Identifier: MIT */
package com.motorola.funlight;

/* A Motorola light region (FunLight): it keeps its colour. */
public class Region {
	private final int id;
	private int color;

	Region(int id) {
		this.id = id;
	}

	public int getID() {
		return id;
	}

	public int getColor() {
		return color;
	}

	public int setColor(int color) {
		this.color = color;
		return FunLight.SUCCESS;
	}

	public int getControl() {
		return FunLight.SUCCESS;
	}

	public void releaseControl() {
	}
}
