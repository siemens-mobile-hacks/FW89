// SPDX-License-Identifier: MIT
// The DSP startup stream: PLOAD/DLOAD records closed by a BRANCH (doc/research/dsp.md, "Boot").
// The limits are those of the bsp's tools/dsp/extract_dsp_firmware.pl, which wrote the hashes in
// scripts/blob-hashes.txt.
import { hex, view } from './util.ts';

const PLOAD = 0;
const DLOAD = 1;
const BRANCH = 2;
const MAX_RECORDS = 256;
const MAX_WORDS = 0x1000;

export interface DspStream {
	length: number;
	pload: number;
	dload: number;
	branch: number;
	records: number;
}

// Walks the stream at OFFSET: the stream, or why there is none. ADDRESS is only for messages.
export function walkStream(data: Uint8Array, offset: number, address: number): DspStream | string {
	const v = view(data);
	const where = (at: number) => `DSP stream at ${hex(address)}: record at ${hex(address + at - offset)}`;
	const stream = { length: 0, pload: 0, dload: 0, branch: 0, records: 0 };
	let at = offset;
	for (let i = 0; i < MAX_RECORDS; i++) {
		if (at + 4 > data.length)
			return `${where(at)} runs past the end of the flash`;
		const type = v.getUint16(at, true);
		const destination = v.getUint16(at + 2, true);
		if (type === BRANCH) {
			stream.length = at + 4 - offset;
			stream.branch = destination;
			stream.records = i + 1;
			return stream;
		}
		if (type !== PLOAD && type !== DLOAD)
			return `${where(at)} has type 0x${hex(type, 4)}, not PLOAD, DLOAD or BRANCH: no stream at this address`;
		if (at + 6 > data.length)
			return `${where(at)} runs past the end of the flash`;
		const words = v.getUint16(at + 4, true);
		if (words > MAX_WORDS || destination + words > 0x10000)
			return `${where(at)} loads ${words} words at 0x${hex(destination, 4)}, which is not a valid record`;
		if (type === PLOAD)
			stream.pload += words;
		else
			stream.dload += words;
		at += 6 + words * 2;
	}
	return `DSP stream at ${hex(address)} has no BRANCH within ${MAX_RECORDS} records`;
}

// Where a search may start: a PLOAD to P:0000 of 1 to MAX_WORDS words (doc/hw/dsp-boot.md fact 18).
export function streamStartsAt(data: Uint8Array, at: number): boolean {
	if (data[at] !== PLOAD || data[at + 1] !== 0 || data[at + 2] !== 0 || data[at + 3] !== 0 || at + 6 > data.length)
		return false;
	const words = data[at + 4] | (data[at + 5] << 8);
	return words > 0 && words <= MAX_WORDS;
}
