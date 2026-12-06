// SPDX-License-Identifier: MIT
import { run } from './cli.ts';

process.exitCode = await run(process.argv.slice(2), {
	out: (text) => process.stdout.write(text),
	err: (text) => process.stderr.write(text),
});
