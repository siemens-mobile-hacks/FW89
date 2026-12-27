// SPDX-License-Identifier: MIT
// Emulator-only diagnostic images, and the body of the SGOLD phones' firmware, which
// tools/sgold/contract.py then seals (doc/sgold-start.md). No installation map or fullflash output.
import { readFileSync, writeFileSync } from 'node:fs';
import type { Board } from './board.ts';
import { headerFields, makeImage, readElf } from './image.ts';

const [elf, out, profile] = process.argv.slice(2);
if (profile && profile !== 's66full')
	throw new Error('unknown SGOLD image profile');
const full = profile === 's66full';
const board: Board = {
	name: full ? 's66full' : 'r65diag',
	file: 'doc/hw/sgold-flash.md',
	flash: {
		base: 0xA0000000, size: 0x2000000, block: 0x20000, mapVersion: 1, imageIntoApps: false,
		/* No apps region: the storage knows the phone's. */
		appsMin: 0xA2000000, appsMax: 0xA2000000,
	},
	regions: [
		{ name: 'fw', kind: 'fw', start: full ? 0xA0840000 : 0xA0080000, size: full ? 0x5C0000 : 0x180000 },
	],
	bootcore: { name: 'BC65', version: 0x0200 },
	hardwareId: full ? 333 : 0,
};

const diagnostic = makeImage(board, readElf(readFileSync(elf), elf), headerFields({}));
writeFileSync(out, diagnostic);
