// SPDX-License-Identifier: MIT
// Emulator-only diagnostic slot (doc/hw/sgold-flash.md, fact 6).
// No installation map or fullflash output.
import { readFileSync, writeFileSync } from 'node:fs';
import type { Board } from './board.ts';
import { headerFields, makeImage, readElf } from './image.ts';

const board: Board = {
	name: 's66diag',
	file: 'doc/hw/sgold-flash.md',
	flash: { base: 0xA0000000, size: 0x2000000, block: 0x20000, mapVersion: 1 },
	regions: [
		{ name: 'fw', kind: 'fw', start: 0xA0080000, size: 0x1A0000 },
		// The diagnostic has no saved stock copy or recovery entry.
		{ name: 'stock', kind: 'stock', start: 0, size: 0 },
	],
	bootcore: { name: 'BC65', version: 0x0200 },
	hardwareId: 333,
};
const [elf, out] = process.argv.slice(2);
const diagnostic = makeImage(board, readElf(readFileSync(elf), elf), headerFields({}));
writeFileSync(out, diagnostic);
