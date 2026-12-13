#!/usr/bin/env node
// SPDX-License-Identifier: MIT
// Installed beside ram89.bin in the hardware kit's ram89/ directory.
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';

const host = join(import.meta.dirname, '../bsp/host');
const serial = join(host, 'node_modules/@sie-js/serial/dist/src');
const { xxh32 } = await import(pathToFileURL(join(serial, 'xxh32.js')));
const { compressLz4Block, createLz4HashTable } = await import(pathToFileURL(join(serial, 'lz4.js')));
const BLOCK = 65536;
const RAM_DATA = 0x30;
const RAM_GO = 0x31;

function words(...values) {
	const data = Buffer.alloc(4 * values.length);
	values.forEach((v, i) => data.writeUInt32LE(v, i * 4));
	return data;
}

function frame(type, seq, data = Buffer.alloc(0)) {
	const header = words(0x8956, data.length);
	header[2] = type;
	header[3] = seq;
	return Buffer.concat([header, data, words(xxh32(data, xxh32(header)))]);
}

function checkImage(image) {
	if (image.length < 256 || image.length > 16 * 1024 * 1024 ||
	    image.toString('latin1', 4, 12) !== 'PMB8876\0' || image.readUInt32LE(12) !== 0xb0000000 ||
	    image.toString('latin1', 64, 68) !== 'FW89' || !(image[0x50] & 4) ||
	    image.readUInt32LE(0x5c) !== image.length)
		throw new Error('Expected an FW89 --ram image');
	const hash = createHash('sha256').update(image.subarray(0, 0x64))
		.update(Buffer.alloc(32)).update(image.subarray(0x84)).digest();
	if (!hash.equals(image.subarray(0x64, 0x84)))
		throw new Error('RAM image SHA-256 mismatch');
}

async function upload(port, image, diagnostics) {
	const table = createLz4HashTable();
	const ack = seq => frame(0x80, seq);
	async function expectAck(seq, timeout, error) {
		const reply = await port.read(12, timeout);
		if (reply?.equals(ack(seq)))
			return;
		if (diagnostics)
			await diagnostics.printReply(await diagnostics.captureReply(port, reply));
		throw new Error(error);
	}
	await expectAck(0, 3000, 'Missing ram89 ready frame');
	let hash = 0, seq = 0, wire = 0;
	const start = performance.now();
	for (let off = 0; off < image.length; off += BLOCK) {
		const raw = image.subarray(off, off + BLOCK);
		const packed = compressLz4Block(raw, table);
		const data = packed.length && packed.length < raw.length ? packed : raw;
		seq = (seq + 1) & 255;
		const packet = frame(RAM_DATA, seq, Buffer.concat([words(off, raw.length, xxh32(raw)), data]));
		hash = xxh32(raw, hash);
		let rejected;
		for (let attempt = 1; ; attempt++) {
			await port.write(packet);
			await port.drain();
			wire += packet.length + 12;
			const reply = await port.read(12, 2000);
			if (reply?.equals(ack(seq)))
				break;
			if (attempt === 5) {
				if (diagnostics)
					await diagnostics.printReply(rejected ?? await diagnostics.captureReply(port, reply));
				throw new Error(`RAM block at ${off} failed after five attempts`);
			}
			console.error(`Retrying RAM block at ${off}`);
			if (diagnostics && !rejected && reply?.length)
				rejected = await diagnostics.captureReply(port, reply, 300, 1000, true);
			else
				await port.discardUntilIdle(300, 1000);
		}
		const done = off + raw.length;
		if (process.stderr.isTTY || done === image.length || !(off % (16 * BLOCK)))
			process.stderr.write(`Loading RAM: ${done}/${image.length} bytes` +
				(process.stderr.isTTY && done < image.length ? '\r' : '\n'));
	}
	seq = (seq + 1) & 255;
	await port.write(frame(RAM_GO, seq, words(image.length, hash)));
	await expectAck(seq, 15000, 'RAM verification failed');
	console.error(`ram89: ${wire + 32} bytes on wire in ${((performance.now() - start) / 1000).toFixed(2)} s`);
}

async function main() {
	const { values, positionals } = parseArgs({ allowPositionals: true, options: {
		device: { type: 'string', short: 'd' }, speed: { type: 'string', default: '115200' },
	} });
	const speed = Number(values.speed);
	if (!values.device || positionals.length !== 1 || !Number.isSafeInteger(speed) || speed <= 0)
		throw new Error('usage: ram89 -d DEVICE [--speed BAUD] PAYLOAD');
	const image = readFileSync(positionals[0]);
	checkImage(image);
	const api = join(host, 'node_modules/tsx/dist/esm/api/index.mjs');
	const { register } = await import(pathToFileURL(api));
	register();
	const source = file => import(pathToFileURL(join(host, 'src', file)));
	const { openPort, DEFAULT_FORMAT } = await source('serial.ts');
	const { loadPayload } = await source('boot.ts');
	const { forwardOutput, diagnostics } = await source('hostCommands.ts');
	const port = await openPort(values.device, 115200, DEFAULT_FORMAT);
	try {
		await loadPayload(port, { payloadPath: join(import.meta.dirname, 'ram89.bin'), speed });
		await upload(port, image, diagnostics);
		if (process.stdin.isTTY)
			console.error('Type here for the console. Ctrl-C or Ctrl-] disconnects.');
		console.error('<------- cut here -------');
		await forwardOutput(port, values.device);
	} finally {
		await port.close();
	}
}

main().catch(error => {
	console.error(error.message);
	process.exitCode = 1;
});
