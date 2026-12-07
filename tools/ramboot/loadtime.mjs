#!/usr/bin/env node
// SPDX-License-Identifier: MIT
// Estimates how long the bsp's boot.sh takes to load a RAM-boot payload (doc/ramboot.md, "Load
// times"). Usage: node tools/ramboot/loadtime.mjs PAYLOAD... [--speeds 115200,460800,921600]
//
// The payload goes in 4 KiB WRITE requests (the preloader's max_payload), each LZ4-compressed with
// the bsp host's own compressor when that is smaller, exactly as @sie-js/serial's
// Preloader89.writeMemoryChunk does: 1 sync byte + a 24-byte header + the payload, answered by one
// status byte. Per request the preloader also decompresses and runs its bitwise CRC-32 over the
// 4 KiB (about 70 cycles per byte at 26 MHz: 6 instructions per bit, loaders/preloader/src/crc.c),
// and GO runs it over the whole image. USB_TURNAROUND_MS is one write/read round trip through a
// USB-serial adapter. The boot ROM stage (the 4248-byte preloader at 115200) is added once.
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '../..');
const LZ4 = join(ROOT, 'third_party/bsp/host/node_modules/@sie-js/serial/dist/src/lz4.js');
const { compressLz4Block, createLz4HashTable } = await import(pathToFileURL(LZ4).href);

const PAGE = 0x1000;
const FRAME = 1 + 24;
const STATUS = 1;
const CRC_CYCLES_PER_BYTE = 70;
const PRELOADER_HZ = 26e6;
const USB_TURNAROUND_MS = 2;
const PRELOADER_BYTES = 4248;
const ROM_BAUD = 115200;
const BITS_PER_BYTE = 10;

const args = process.argv.slice(2);
let speeds = [115200, 460800, 921600];
const files = [];
for (let i = 0; i < args.length; i++) {
	if (args[i] === '--speeds')
		speeds = args[++i].split(',').map(Number);
	else
		files.push(args[i]);
}
if (!files.length) {
	console.error('usage: node tools/ramboot/loadtime.mjs PAYLOAD... [--speeds A,B,...]');
	process.exit(2);
}

const table = createLz4HashTable();
for (const file of files) {
	const data = readFileSync(file);
	let wire = 0;
	let chunks = 0;
	for (let at = 0; at < data.length; at += PAGE) {
		const chunk = data.subarray(at, Math.min(at + PAGE, data.length));
		const packed = compressLz4Block(chunk, table);
		const size = packed.length !== 0 && packed.length < chunk.length ? packed.length : chunk.length;
		wire += FRAME + size + STATUS;
		chunks++;
	}
	const crcS = (n) => n * CRC_CYCLES_PER_BYTE / PRELOADER_HZ;
	const perChunkS = crcS(PAGE) + USB_TURNAROUND_MS / 1000;
	const romS = PRELOADER_BYTES * BITS_PER_BYTE / ROM_BAUD;
	console.log(`${file}: ${data.length} bytes, ${chunks} requests, ${wire} bytes on the wire ` +
		`after LZ4 (${(100 * wire / data.length).toFixed(0)}%), GO checks for ${crcS(data.length).toFixed(1)} s`);
	for (const baud of speeds) {
		const total = romS + wire * BITS_PER_BYTE / baud + chunks * perChunkS + crcS(data.length);
		const raw = data.length * BITS_PER_BYTE / baud;
		console.log(`  ${String(baud).padStart(7)} baud: about ${total.toFixed(0)} s ` +
			`(the bytes alone without LZ4 would take ${raw.toFixed(0)} s)`);
	}
}
