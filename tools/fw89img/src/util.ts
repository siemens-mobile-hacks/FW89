// SPDX-License-Identifier: MIT
import { createHash } from 'node:crypto';

// A refusal: the CLI prints the message and exits non-zero.
export class Fw89ImgError extends Error {}

export function fail(message: string): never {
	throw new Fw89ImgError(message);
}

export function hex(value: number, digits = 8): string {
	return value.toString(16).toUpperCase().padStart(digits, '0');
}

export function sha256(data: Uint8Array): string {
	return createHash('sha256').update(data).digest('hex');
}

export function size(bytes: number): string {
	if (bytes >= 0x100000 && bytes % 0x40000 === 0)
		return `${bytes / 0x100000} MiB`;
	if (bytes % 0x400 === 0)
		return `${bytes / 0x400} KiB`;
	return `${bytes} bytes`;
}

export function isErased(data: Uint8Array): boolean {
	for (const byte of data) {
		if (byte !== 0xFF)
			return false;
	}
	return true;
}

// The share of bytes that aren't 0xFF.
export function dataShare(data: Uint8Array): number {
	let used = 0;
	for (const byte of data) {
		if (byte !== 0xFF)
			used++;
	}
	return data.length ? used / data.length : 0;
}

export function view(data: Uint8Array): DataView {
	return new DataView(data.buffer, data.byteOffset, data.byteLength);
}

export function ascii(data: Uint8Array, offset: number, length: number): string {
	const bytes = data.subarray(offset, offset + length);
	const end = bytes.indexOf(0);
	return Buffer.from(end < 0 ? bytes : bytes.subarray(0, end)).toString('latin1');
}

export function putAscii(data: Uint8Array, offset: number, length: number, text: string): void {
	if (text.length > length || !/^[\x20-\x7E]*$/.test(text))
		fail(`"${text}" doesn't fit ${length} printable ASCII bytes`);
	data.fill(0, offset, offset + length);
	data.set(Buffer.from(text, 'latin1'), offset);
}
