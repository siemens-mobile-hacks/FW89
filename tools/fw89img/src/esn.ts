// SPDX-License-Identifier: MIT
// The emulator's ESN sidecar (doc/research/emulator-audit.md, "ESN"). The emulator can't identify
// a flash whose firmware slot was replaced, so tools/emu/emu.py reads ESN and IMEI from the
// sidecar next to it and passes them explicitly.
import { existsSync } from 'node:fs';
import { join } from 'node:path';
import { REPO_ROOT } from './board.ts';

export const ESN_CACHE = join(REPO_ROOT, 'build', 'cache', 'esn');

// BASE.esn if it exists, else the cache entry emu.py keeps for the base's hash.
export function findSidecar(base: string, baseHash: string, cache = ESN_CACHE): string | undefined {
	for (const candidate of [`${base}.esn`, join(cache, `${baseHash}.esn`)]) {
		if (existsSync(candidate))
			return candidate;
	}
	return undefined;
}
