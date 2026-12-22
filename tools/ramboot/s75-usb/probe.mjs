// SPDX-License-Identifier: MIT
// Use the kit's RAM loader and existing console mode on a single UART handle.
// Cable changes can deliver a NUL. Only a test runner should treat that as EOF.
import { readFile } from 'node:fs/promises';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

// The kit's boot.ts fixes its preloader directory relative to that module.
// For LOADER use the serial library's provider with an existing S75 binary.
async function loadSelected(source, port, payloadPath, selected) {
    const { Preloader89 } = await source('node_modules/@sie-js/serial/dist/src/index.node.js');
    const { decodeHeader } = await source('src/header.ts');
    const payload = await readFile(payloadPath);
    const header = decodeHeader(payload);
    if (header?.board !== 'siemens-s75' || header.cpu !== 'pmb8876' ||
        header.platform !== 'siemens' || header.loadAddress !== 0x82000)
        throw new Error('Expected an S75 internal RAM image.');
    const preloader = new Preloader89(port);
    await port.flush();
    console.error('Waiting for BootROM...');
    await preloader.connect({
        platform: header.platform,
        preloaderCode(info) {
            if (info.bootLoader !== 'bsl' || info.cpu !== header.cpu || info.platform !== header.platform)
                throw new Error('Expected Siemens PMB8876 on UART.');
            return readFile(selected);
        },
    });
    await preloader.setSpeed(115200);
    console.error('Preloader ready. Loading S75 RAM program.');
    await preloader.writeMemory(header.loadAddress, payload);
    await preloader.execute(header.loadAddress, header.loadAddress, payload);
}

async function main() {
    const [host, device, payloadPath, selected] = process.argv.slice(2);
    const source = file => import(pathToFileURL(join(host, file)));
    const { register } = await source('node_modules/tsx/dist/esm/api/index.mjs');
    register();
    const { openPort, DEFAULT_FORMAT } = await source('src/serial.ts');
    const { loadPayload } = await source('src/boot.ts');
    const { forwardOutput } = await source('src/hostCommands.ts');
    const port = await openPort(device, 115200, DEFAULT_FORMAT);
    try {
        if (selected)
            await loadSelected(source, port, payloadPath, selected);
        else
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
