// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { existsSync, linkSync, readFileSync, readdirSync, symlinkSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { test } from 'node:test';
import { readHeader } from '../src/header.ts';
import { boardToml, dummyElf, dummyImage, fileHash, runTool, testBase, testBoard, tmpDir } from './helpers.ts';

// A boards dir with the test board, a base, an ELF and an image made by mkimage.
function setup(toml = boardToml()) {
	const { dir: boards, board } = testBoard(toml);
	const dir = tmpDir();
	const base = join(dir, 'base.bin');
	writeFileSync(base, testBase());
	const elf = join(dir, 'fw.elf');
	writeFileSync(elf, dummyElf());
	const image = join(dir, 'fw.img');
	const r = runTool(['mkimage', '--board', 'test', '--boards', boards, '--elf', elf, '--out', image, '--version', '0.1.0', '--git-id', 'abcdef12']);
	assert.equal(r.status, 0, r.stderr);
	return { boards, board, dir, base, elf, image, baseHash: fileHash(base) };
}

const listing = (dir: string) => readdirSync(dir).sort().map((f) => `${f}:${fileHash(join(dir, f))}`);

test('mkimage writes an image with the header filled in', () => {
	const { image } = setup();
	const h = readHeader(readFileSync(image))!;
	assert.equal(h.board, 'test');
	assert.equal(h.gitId, 0xABCDEF12);
	assert.equal(h.fwVersion, 0x00010000);
});

test('build-flash without --out checks everything and writes nothing', () => {
	const { boards, dir, base, image, baseHash } = setup();
	const before = listing(dir);
	const r = runTool(['build-flash', '--board', 'test', '--boards', boards, '--base', base, '--image', image], dir);
	assert.equal(r.status, 0, r.stderr);
	assert.match(r.stdout, /checks passed; nothing written \(no --out\)/);
	assert.deepEqual(listing(dir), before);
	assert.equal(fileHash(base), baseHash);
});

test('build-flash writes the flash, verify passes on it, the base is unchanged', () => {
	const { boards, dir, base, image, baseHash } = setup();
	const out = join(dir, 'flash.bin');
	const r = runTool(['build-flash', '--board', 'test', '--boards', boards, '--base', base, '--image', image, '--out', out]);
	assert.equal(r.status, 0, r.stderr);
	assert.match(r.stdout, /wrote .*flash\.bin/);
	assert.match(r.stderr, /warning: no ESN sidecar/);
	assert.ok(!existsSync(`${out}.esn`));
	assert.deepEqual(readdirSync(dir).filter((f) => f.includes('partial')), []);
	assert.ok(readFileSync(out).subarray(0x100000, 0x160000).every((b) => b === 0xFF), 'the apps area is erased');

	const v = runTool(['verify', '--board', 'test', '--boards', boards, '--base', base, '--flash', out]);
	assert.equal(v.status, 0, v.stderr);
	assert.match(v.stdout, /kept regions BCORE, EELITE, EEFULL are identical to the base/);
	assert.equal(fileHash(base), baseHash);
});

test('build-flash --install-out writes fw and the erased apps area, one run from fw\'s start (map 5)', () => {
	const { boards, dir, base, image } = setup();
	const install = join(dir, 'install.bin');
	const r = runTool(['build-flash', '--board', 'test', '--boards', boards, '--base', base, '--image', image, '--install-out', install]);
	assert.equal(r.status, 0, r.stderr);
	assert.match(r.stdout, /install {2}.*install\.bin: 917504 bytes to write at A0080000 \(flash offset 00080000\)/);
	assert.match(r.stdout, /no full flash written/);
	const data = readFileSync(install);
	assert.deepEqual(data.subarray(0, readFileSync(image).length), readFileSync(image));
	assert.ok(data.subarray(readFileSync(image).length).every((b) => b === 0xFF));

	const gap = boardToml().replace('name = "apps"\nkind = "apps"', 'name = "hole"\nkind = "spare"')
		.replace('name = "spare"\nkind = "spare"', 'name = "apps"\nkind = "apps"');
	writeFileSync(join(boards, 'gap.toml'), gap);
	const g = runTool(['mkimage', '--board', 'gap', '--boards', boards, '--elf', join(dir, 'fw.elf'), '--out', join(dir, 'gap.img')]);
	assert.equal(g.status, 0, g.stderr);
	const e = runTool(['build-flash', '--board', 'gap', '--boards', boards, '--base', base, '--image', join(dir, 'gap.img'), '--install-out', join(dir, 'gap.bin')]);
	assert.equal(e.status, 1);
	assert.match(e.stderr, /the image's regions aren't one run \(a gap at A0100000\)/);
	assert.ok(!existsSync(join(dir, 'gap.bin')));

	const old = runTool(['build-flash', '--board', 'test', '--boards', boards, '--base', base, '--image', image, '--stock-midi-bank']);
	assert.equal(old.status, 2, 'flash map 5 has no stock region to copy a bank into');
});

test('build-flash copies the base\'s ESN sidecar next to the output', () => {
	const { boards, dir, base, image } = setup();
	writeFileSync(`${base}.esn`, 'ESN = "12345678"\nIMEI = "490154203237518"\n');
	const out = join(dir, 'flash.bin');
	const r = runTool(['build-flash', '--board', 'test', '--boards', boards, '--base', base, '--image', image, '--out', out]);
	assert.equal(r.status, 0, r.stderr);
	assert.equal(readFileSync(`${out}.esn`, 'utf8'), readFileSync(`${base}.esn`, 'utf8'));
	assert.doesNotMatch(r.stderr, /ESN/);
});

test('--out that is the base, a symlink or a hard link to it is refused', () => {
	const { boards, dir, base, image, baseHash } = setup();
	const link = join(dir, 'link.bin');
	symlinkSync(base, link);
	const hard = join(dir, 'hard.bin');
	linkSync(base, hard);
	for (const out of [base, link, hard, join(dir, '.', 'base.bin')]) {
		const r = runTool(['build-flash', '--board', 'test', '--boards', boards, '--base', base, '--image', image, '--out', out]);
		assert.equal(r.status, 1);
		assert.match(r.stderr, /is the base .* refusing to overwrite an input/);
	}
	const r = runTool(['build-flash', '--board', 'test', '--boards', boards, '--base', base, '--image', image, '--out', image]);
	assert.match(r.stderr, /is the image/);
	assert.equal(fileHash(base), baseHash);
});

test('negative: a wrong board, an oversized image', () => {
	const { boards, dir, base, image, baseHash } = setup();
	const out = join(dir, 'flash.bin');
	const run = (args: string[]) => runTool(['build-flash', '--boards', boards, '--base', base, '--out', out, ...args]);

	writeFileSync(join(boards, 'other.toml'), boardToml().replace('name = "BC85"', 'name = "BC75"'));
	let r = run(['--board', 'other', '--image', image]);
	assert.equal(r.status, 1);
	assert.match(r.stderr, /bootcore is BC85 v0300, board "other" expects BC75 v0300: wrong board/);

	const big = join(dir, 'big.img');
	writeFileSync(big, new Uint8Array(0x80001));
	r = run(['--board', 'test', '--image', big]);
	assert.equal(r.status, 1);
	assert.match(r.stderr, /image is 524289 bytes; the fw region holds 524288/);

	r = runTool(['mkimage', '--board', 'test', '--boards', boards, '--elf', (() => {
		const elf = join(dir, 'big.elf');
		writeFileSync(elf, dummyElf(0xA0080000, 0x80000));
		return elf;
	})(), '--out', join(dir, 'big2.img')]);
	assert.equal(r.status, 1);
	assert.match(r.stderr, /outside the fw region/);

	assert.ok(!existsSync(out), 'no output after a refusal');
	assert.deepEqual(readdirSync(dir).filter((f) => f.includes('partial')), []);
	assert.equal(fileHash(base), baseHash);
});

test('negative: verify refuses a flash with a kept-region byte changed', () => {
	const { boards, dir, base, image } = setup();
	const out = join(dir, 'flash.bin');
	assert.equal(runTool(['build-flash', '--board', 'test', '--boards', boards, '--base', base, '--image', image, '--out', out]).status, 0);
	const flash = readFileSync(out);
	flash[0x1E0100] ^= 0x01;
	writeFileSync(out, flash);
	const r = runTool(['verify', '--board', 'test', '--boards', boards, '--base', base, '--flash', out]);
	assert.equal(r.status, 1);
	assert.match(r.stderr, /error: kept region EEFULL differs from the base in 1 bytes, the first at A01E0100/);
});

test('negative: an image for another board is refused', () => {
	const { boards, dir, base } = setup();
	const { board: other } = testBoard(boardToml(), 'other');
	const image = join(dir, 'other.img');
	writeFileSync(image, dummyImage(other));
	const r = runTool(['build-flash', '--board', 'test', '--boards', boards, '--base', base, '--image', image]);
	assert.equal(r.status, 1);
	assert.match(r.stderr, /image is for board "other", not "test"/);
});

test('usage errors', () => {
	assert.equal(runTool([]).status, 2);
	assert.equal(runTool(['--help']).status, 0);
	let r = runTool(['frobnicate']);
	assert.equal(r.status, 2);
	assert.match(r.stderr, /unknown command "frobnicate"/);
	r = runTool(['verify', '--board', 'el71', '--base', 'x']);
	assert.match(r.stderr, /--flash is required/);
	r = runTool(['verify', '--board', 'el71', '--base', 'x', '--flash', 'y', '--image', 'z']);
	assert.match(r.stderr, /verify doesn't take --image/);
	r = runTool(['inspect', '/nonexistent.bin']);
	assert.equal(r.status, 1);
	assert.match(r.stderr, /can't read the fullflash \/nonexistent\.bin: ENOENT/);
});

test('inspect on a FW89 flash shows the FW89 header', () => {
	const { boards, dir, base, image } = setup();
	const out = join(dir, 'flash.bin');
	assert.equal(runTool(['build-flash', '--board', 'test', '--boards', boards, '--base', base, '--image', image, '--out', out]).status, 0);
	const r = runTool(['inspect', out, '--boards', boards]);
	assert.equal(r.status, 0, r.stderr);
	assert.match(r.stdout, /model {7}test /);
	assert.match(r.stdout, /0x00 trampoline {2}ldr pc, \[pc, #-4\] -> A0080100/);
	assert.match(r.stdout, /header v2, board "test", firmware 0\.1\.0, git ABCDEF12/);
	assert.match(r.stdout, /flash map v1: fw A0080000-A00FFFFF, apps A0100000-A015FFFF/);
	assert.doesNotMatch(r.stdout, /stock region index/);
	assert.match(r.stdout, /no stock partition table found/);
});

// The test board as boardgen would write it (tools/boardgen/README.md, flashmap.json).
function flashmapOf(board: ReturnType<typeof testBoard>['board']): string {
	return JSON.stringify({
		format: 1,
		board: board.name,
		flash: { base: board.flash.base, size: board.flash.size, block: board.flash.block, map_version: board.flash.mapVersion, region: board.regions },
		bootcore: board.bootcore,
		dsp: { mask: 0x0801, personality: 'test', stream_sha256: [] },
	});
}

test('--flashmap stands in for --board and --boards', () => {
	const { boards, board, dir, base, elf, image } = setup();
	const flashmap = join(dir, 'flashmap.json');
	writeFileSync(flashmap, flashmapOf(board));

	const image2 = join(dir, 'fw2.img');
	let r = runTool(['mkimage', '--flashmap', flashmap, '--elf', elf, '--out', image2, '--version', '0.1.0', '--git-id', 'abcdef12']);
	assert.equal(r.status, 0, r.stderr);
	assert.equal(fileHash(image2), fileHash(image));

	const out = join(dir, 'a.bin');
	const out2 = join(dir, 'b.bin');
	assert.equal(runTool(['build-flash', '--board', 'test', '--boards', boards, '--base', base, '--image', image, '--out', out]).status, 0);
	r = runTool(['build-flash', '--flashmap', flashmap, '--board', 'test', '--base', base, '--image', image, '--out', out2]);
	assert.equal(r.status, 0, r.stderr);
	assert.equal(fileHash(out2), fileHash(out));
	assert.equal(runTool(['verify', '--flashmap', flashmap, '--base', base, '--flash', out2]).status, 0);
	r = runTool(['inspect', out2, '--flashmap', flashmap, '--json']);
	assert.equal(r.status, 0, r.stderr);
	assert.equal(JSON.parse(r.stdout).board, 'test');

	r = runTool(['verify', '--flashmap', flashmap, '--board', 'el71', '--base', base, '--flash', out2]);
	assert.equal(r.status, 1);
	assert.match(r.stderr, /--board el71 doesn't match .*flashmap\.json, which is for board "test"/);
	r = runTool(['verify', '--flashmap', flashmap, '--boards', boards, '--base', base, '--flash', out2]);
	assert.equal(r.status, 2);
	assert.match(r.stderr, /--flashmap and --boards exclude each other/);
	r = runTool(['verify', '--base', base, '--flash', out2]);
	assert.equal(r.status, 2);
	assert.match(r.stderr, /--board or --flashmap is required/);
});

test('outputs cannot replace secondary backups or each other', () => {
	const { boards, dir, base, image, baseHash } = setup();
	const other = join(dir, 'other.bin');
	writeFileSync(other, readFileSync(base));
	const args = ['build-flash', '--board', 'test', '--boards', boards, '--base', base, '--image', image];
	for (const option of ['--out', '--install-out']) {
		const r = runTool([...args, '--also', 'test=' + other, '--also', 'test=' + base, option, other]);
		assert.equal(r.status, 1);
		assert.match(r.stderr, /refusing to overwrite an input/);
		assert.equal(fileHash(other), baseHash);
	}
	const esn = other + '.esn';
	linkSync(base, esn);
	const sidecar = runTool([...args, '--out', other]);
	assert.match(sidecar.stderr, /refusing to overwrite an input/);
	assert.equal(fileHash(esn), baseHash);
	const r = runTool([...args, '--out', image + '.out', '--install-out', image + '.out']);
	assert.equal(r.status, 1);
	assert.match(r.stderr, /must be different files/);
	assert.equal(fileHash(other), baseHash);
});

test('inspect rejects truncated fullflashes before reading the slot', () => {
	const path = join(tmpDir(), 'short.bin');
	for (const length of [0, 0x80037, 0x800ff]) {
		writeFileSync(path, Buffer.alloc(length));
		const r = runTool(['inspect', path]);
		assert.notEqual(r.status, 0);
		assert.match(r.stderr, /not a fullflash/);
		assert.doesNotMatch(r.stderr, /RangeError|DataView/);
	}
});
