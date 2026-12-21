// SPDX-License-Identifier: MIT
import { copyFileSync, existsSync, readFileSync, realpathSync, renameSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';
import { parseArgs } from 'node:util';
import { type Board, DEFAULT_BOARDS, IMAGE_KINDS, loadBoard, loadFlashmap, offsetOf, regionOf } from './board.ts';
import { findSidecar } from './esn.ts';
import { buildFlash, mismatchText, verifyKept } from './flash.ts';
import { readHeader, versionText } from './header.ts';
import { headerFields, makeImage, readElf } from './image.ts';
import { formatReport, inspect, reportJson } from './inspect.ts';
import { Fw89ImgError, fail, hex, sha256 } from './util.ts';

export const USAGE = `usage:
  fw89img inspect FULLFLASH [--board B] [--json]
  fw89img build-flash --board B --base FULLFLASH --image IMG [--out OUT] [--data-image LFS.bin]
                     [--also BOARD=FULLFLASH ...] [--install-out FILE]
  fw89img mkimage --board B --elf ELF --out IMG [--version X.Y.Z] [--git-id HEX] [--dirty] [--debug]
  fw89img verify --board B --base FULLFLASH --flash FLASH

Every command takes --boards DIR (default: the repository's boards/), or
--flashmap FILE (boardgen's build/B/gen/flashmap.json) in place of --board and --boards.
build-flash without --out or --install-out runs every check and writes nothing.
--also checks another phone that shares the image and its own backup. --install-out writes the
image's regions (fw and the erased apps area, one contiguous run) as one file to write at the
fw region's start: with --also, the same file installs on every phone named.
See tools/fw89img/README.md.
`;

export interface Io {
	out: (text: string) => void;
	err: (text: string) => void;
}

class UsageError extends Error {}

const OPTIONS = {
	board: { type: 'string' },
	boards: { type: 'string' },
	flashmap: { type: 'string' },
	base: { type: 'string' },
	image: { type: 'string' },
	out: { type: 'string' },
	'data-image': { type: 'string' },
	also: { type: 'string', multiple: true },
	'install-out': { type: 'string' },
	elf: { type: 'string' },
	flash: { type: 'string' },
	version: { type: 'string' },
	'git-id': { type: 'string' },
	dirty: { type: 'boolean' },
	debug: { type: 'boolean' },
	json: { type: 'boolean' },
	help: { type: 'boolean', short: 'h' },
} as const;

type Values = ReturnType<typeof parseArgs<{ options: typeof OPTIONS; allowPositionals: true }>>['values'];

const ALLOWED: Record<string, (keyof Values)[]> = {
	'inspect': ['board', 'boards', 'flashmap', 'json'],
	'build-flash': ['board', 'boards', 'flashmap', 'base', 'image', 'out', 'data-image', 'also', 'install-out'],
	'mkimage': ['board', 'boards', 'flashmap', 'elf', 'out', 'version', 'git-id', 'dirty', 'debug'],
	'verify': ['board', 'boards', 'flashmap', 'base', 'flash'],
};

function need(values: Values, name: keyof Values): string {
	const value = values[name];
	if (typeof value !== 'string')
		throw new UsageError(`--${name} is required`);
	return value;
}

// The board from --flashmap, or --board in --boards; undefined when neither is given.
function selectBoard(values: Values): Board | undefined {
	if (values.flashmap === undefined)
		return values.board ? loadBoard(values.board, values.boards ?? DEFAULT_BOARDS) : undefined;
	if (values.boards !== undefined)
		throw new UsageError('--flashmap and --boards exclude each other');
	const board = loadFlashmap(values.flashmap);
	if (values.board !== undefined && values.board !== board.name)
		fail(`--board ${values.board} doesn't match ${values.flashmap}, which is for board "${board.name}"`);
	return board;
}

// The path a file has or would have, with symlinks resolved.
function canonical(path: string): string {
	const full = resolve(path);
	if (existsSync(full))
		return realpathSync(full);
	const dir = dirname(full);
	return join(existsSync(dir) ? realpathSync(dir) : dir, basename(full));
}

function sameFile(a: string, b: string): boolean {
	if (canonical(a) === canonical(b))
		return true;
	try {
		const sa = statSync(a);
		const sb = statSync(b);
		return sa.dev === sb.dev && sa.ino === sb.ino;
	} catch {
		return false;
	}
}

// Refuses an output path that is, or resolves to, one of the inputs.
function guardOut(out: string, inputs: Record<string, string | undefined>): void {
	for (const [what, path] of Object.entries(inputs)) {
		if (path !== undefined && sameFile(out, path))
			fail(`--out ${out} is the ${what} (${path}); refusing to overwrite an input`);
	}
	if (existsSync(out) && statSync(out).isDirectory())
		fail(`--out ${out} is a directory`);
}

// Writes through a temporary file next to OUT; CHECK runs on what was written, before the rename.
function writeOut(out: string, data: Uint8Array, check?: (written: Uint8Array) => void): void {
	const tmp = `${out}.partial-${process.pid}`;
	rmSync(tmp, { force: true });
	try {
		writeFileSync(tmp, data, { flag: 'wx' });
		check?.(readFileSync(tmp));
		renameSync(tmp, out);
	} finally {
		rmSync(tmp, { force: true });
	}
}

function read(path: string, what: string): Uint8Array {
	try {
		return readFileSync(path);
	} catch (error) {
		fail(`can't read the ${what} ${path}: ${(error as NodeJS.ErrnoException).code ?? (error as Error).message}`);
	}
}

async function cmdInspect(files: string[], values: Values, io: Io): Promise<void> {
	if (files.length !== 1)
		throw new UsageError('inspect takes one FULLFLASH');
	const board = selectBoard(values);
	const report = await inspect(files[0], read(files[0], 'fullflash'), { board, boards: values.boards ?? DEFAULT_BOARDS });
	io.out(values.json ? reportJson(report) : formatReport(report));
}

// The end of the install file: the image's regions (IMAGE_KINDS) from fw on, which must touch.
function installEnd(board: Board): number {
	let end = regionOf(board, 'fw').start;
	for (const r of board.regions.filter((x) => IMAGE_KINDS.includes(x.kind)).sort((a, b) => a.start - b.start)) {
		if (r.start !== end)
			fail(`${board.file}: the image's regions aren't one run (a gap at ${hex(end)}): no install file`);
		end = r.start + r.size;
	}
	return end;
}

function cmdBuildFlash(values: Values, io: Io, board: Board): void {
	const basePath = need(values, 'base');
	const imagePath = need(values, 'image');
	const dataPath = values['data-image'];
	const out = values.out;

	const installOut = values['install-out'];
	const inputs: Record<string, string | undefined> = {
		base: basePath, image: imagePath, 'data image': dataPath, 'base sidecar': `${basePath}.esn`,
	};
	const also = (values.also ?? []).map((arg, i) => {
		const eq = arg.indexOf('=');
		if (eq <= 0)
			throw new UsageError(`--also takes BOARD=FULLFLASH, not ${arg}`);
		const name = arg.slice(0, eq);
		inputs[`${name} base #${i + 1}`] = arg.slice(eq + 1);
		return { board: loadBoard(name, values.boards ?? DEFAULT_BOARDS), base: read(arg.slice(eq + 1), `${name} base`) };
	});
	if (installOut !== undefined)
		guardOut(installOut, inputs);
	if (out !== undefined) {
		guardOut(out, inputs);
		guardOut(`${out}.esn`, { ...inputs, 'flash output': out, 'install output': installOut });
		if (installOut !== undefined && sameFile(out, installOut))
			fail('--out and --install-out must be different files');
	}

	const base = read(basePath, 'base');
	const image = read(imagePath, 'image');
	const dataImage = dataPath === undefined ? undefined : read(dataPath, 'data image');
	const flash = buildFlash({ base, board, image, dataImage, also });
	if (installOut !== undefined) {
		const from = offsetOf(board, regionOf(board, 'fw').start);
		const install = flash.subarray(from, offsetOf(board, installEnd(board)));
		writeOut(installOut, install, () => {});
		io.out(`install  ${installOut}: ${install.length} bytes to write at ${hex(regionOf(board, 'fw').start)}` +
		       ` (flash offset ${hex(from)}), sha256 ${sha256(install)}` +
		       (also.length ? `, for ${[board.name, ...also.map((o) => o.board.name)].join(' and ')}` : '') + '\n');
	}

	const header = readHeader(image)!;
	const lines = [
		`fw       ${image.length} bytes at ${hex(regionOf(board, 'fw').start)}, board "${header.board}", firmware ${versionText(header.fwVersion)}, git ${hex(header.gitId)}`,
		`data     ${dataImage ? `${dataImage.length} bytes from ${dataPath}` : 'erased'}`,
		'kept     BCORE, EELITE, EEFULL identical to the base',
	];
	if (out === undefined) {
		io.out(`${lines.join('\n')}\n${installOut === undefined ? 'checks passed; nothing written (no --out)' : 'no full flash written (no --out)'}\n`);
		return;
	}
	writeOut(out, flash, (written) => {
		const mismatches = verifyKept(base, written, board);
		if (mismatches.length)
			fail(`after writing: ${mismatchText(mismatches)}; the output was deleted`);
	});

	const esnOut = `${out}.esn`;
	const sidecar = findSidecar(basePath, sha256(base));
	if (sidecar) {
		copyFileSync(sidecar, esnOut);
		lines.push(`esn      ${esnOut} (from ${sidecar})`);
	} else {
		rmSync(esnOut, { force: true });
		io.err(`fw89img: warning: no ESN sidecar for the base (neither ${basePath}.esn nor emu.py's cache); `
			+ `FW89 boots without one, but to keep the phone's identity run:\n`
			+ `  python3 tools/emu/emu.py esn ${basePath} --device siemens-${board.name} --out ${esnOut}\n`);
	}
	io.out(`${lines.join('\n')}\nwrote ${out}\n`);
}

function cmdMkimage(values: Values, io: Io, board: Board): void {
	const elfPath = need(values, 'elf');
	const out = need(values, 'out');
	guardOut(out, { ELF: elfPath });
	const fields = headerFields({ version: values.version, gitId: values['git-id'], dirty: values.dirty, debug: values.debug });
	const image = makeImage(board, readElf(read(elfPath, 'ELF'), elfPath), fields);
	writeOut(out, image);
	const header = readHeader(image)!;
	io.out(`wrote ${out}: ${image.length} bytes for board "${board.name}", firmware ${versionText(header.fwVersion)}, git ${hex(header.gitId)}, sha256 ${header.sha256}\n`);
}

function cmdVerify(values: Values, io: Io, board: Board): void {
	const basePath = need(values, 'base');
	const flashPath = need(values, 'flash');
	const base = read(basePath, 'base');
	const flash = read(flashPath, 'flash');
	const mismatches = verifyKept(base, flash, board);
	if (mismatches.length)
		fail(mismatchText(mismatches));
	io.out(`verify: kept regions ${board.regions.filter((r) => r.kind === 'kept').map((r) => r.name).join(', ')} are identical to the base\n`);
}

export async function run(argv: string[], io: Io): Promise<number> {
	try {
		const { values, positionals } = parseArgs({ args: argv, options: OPTIONS, allowPositionals: true, strict: true });
		const [command, ...rest] = positionals;
		if (values.help || command === 'help' || command === undefined) {
			io.out(USAGE);
			return command === undefined && !values.help ? 2 : 0;
		}
		const allowed = ALLOWED[command];
		if (!allowed)
			throw new UsageError(`unknown command "${command}"`);
		for (const key of Object.keys(values) as (keyof Values)[]) {
			if (key !== 'help' && !allowed.includes(key))
				throw new UsageError(`${command} doesn't take --${key}`);
		}
		if (command === 'inspect') {
			await cmdInspect(rest, values, io);
			return 0;
		}
		if (rest.length)
			throw new UsageError(`${command} takes no positional arguments`);
		const board = selectBoard(values);
		if (!board)
			throw new UsageError('--board or --flashmap is required');
		if (command === 'build-flash')
			cmdBuildFlash(values, io, board);
		else if (command === 'mkimage')
			cmdMkimage(values, io, board);
		else
			cmdVerify(values, io, board);
		return 0;
	} catch (error) {
		if (error instanceof Fw89ImgError) {
			io.err(`fw89img: error: ${error.message}\n`);
			return 1;
		}
		const code = (error as NodeJS.ErrnoException).code;
		if (error instanceof UsageError || code?.startsWith('ERR_PARSE_ARGS')) {
			io.err(`fw89img: ${(error as Error).message}\n${USAGE}`);
			return 2;
		}
		if (code && /^E[A-Z]+$/.test(code)) {
			io.err(`fw89img: error: ${(error as Error).message}\n`);
			return 1;
		}
		throw error;
	}
}
