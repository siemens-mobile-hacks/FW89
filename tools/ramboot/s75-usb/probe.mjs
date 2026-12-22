// SPDX-License-Identifier: MIT
// Use the kit's RAM loader and existing console mode on a single UART handle.
// Cable changes can deliver a NUL. Only a test runner should treat that as EOF.
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

async function main() {
    const [host, device, payloadPath] = process.argv.slice(2);
    const source = file => import(pathToFileURL(join(host, file)));
    const { register } = await source('node_modules/tsx/dist/esm/api/index.mjs');
    register();
    const { openPort, DEFAULT_FORMAT } = await source('src/serial.ts');
    const { loadPayload } = await source('src/boot.ts');
    const { forwardOutput } = await source('src/hostCommands.ts');
    const port = await openPort(device, 115200, DEFAULT_FORMAT);
    try {
        await loadPayload(port, { payloadPath, speed: 115200 });
        console.error('<------- cut here ------->');
        await forwardOutput(port, device, false);
    } finally {
        await port.close();
    }
}

main().catch(error => {
    console.error(error.message);
    process.exitCode = 1;
});
