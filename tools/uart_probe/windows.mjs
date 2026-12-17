// SPDX-License-Identifier: MIT
import { appendFileSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { release } from 'node:os';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { createInterface } from 'node:readline/promises';
import assert from 'node:assert/strict';
import { SerialPort } from 'serialport-rs';
import { Preloader89 } from '@sie-js/serial';
import { UploadPort } from './diagnostics.mjs';
import { uploadKeyed, readChip, usbPlan, runSuite } from './probe.mjs';

const board = process.argv[2];
const check = board === 'check';
assert(check || ['s66', 's75'].includes(board));
const root = import.meta.dirname;
const filename = join(root, '..', board + '-' + new Date().toISOString().replace(/[:.]/g, '-') + '.log');
const results = [];
for (const stream of [process.stdout, process.stderr]) {
    const write = stream.write.bind(stream);
    stream.write = (chunk, ...args) => {
        appendFileSync(filename, chunk);
        return write(chunk, ...args);
    };
}
const print = console.log;
console.log = (...args) => {
    print(...args);
    if (typeof args[0] !== 'string' || !args[0].startsWith('{"seq":')) return;
    const row = JSON.parse(args[0]);
    if (!row.retrieving) results.push(row);
};
const sha = data => createHash('sha256').update(data).digest('hex');
function load(name) {
    const data = readFileSync(join(root, name));
    const expected = JSON.parse(readFileSync(join(root, 'checksums.json'), 'utf8'));
    assert(sha(data) === expected[name], 'Checksum mismatch for ' + name);
    return data;
}
function images(model) {
    const cpu = model === 's66' ? 'pmb8875' : 'pmb8876';
    const binary = load(model + '.bin');
    assert.equal(binary.toString('ascii', 4, 11), cpu.toUpperCase());
    assert.equal(binary.readUInt32LE(12), 0xb0000000);
    assert.equal(binary.toString('ascii', 16, 36).split('\0')[0], 'siemens-' + model);
    return { binary, cpu, keyedCode: load(model + '-boot.bin') };
}
async function choose(ports) {
    const candidates = ports.filter(p => /^COM\d+$/i.test(p.path));
    const matches = candidates.filter(p => p.vendorId === '0403' && p.productId === '6001');
    const rl = createInterface({ input: process.stdin, output: process.stdout });
    try {
        const suggested = matches.length === 1 ? matches[0].path : '';
        const answer = (await rl.question('FT232 COM port' + (suggested ? ' [Enter for ' + suggested + ']' : ' (e.g. COM4)') + ' > ')).trim().toUpperCase() || suggested;
        const path = /^\d+$/.test(answer) ? 'COM' + answer : answer;
        assert(/^COM[1-9]\d*$/i.test(path), 'Invalid COM port');
        const info = candidates.find(p => p.path.toUpperCase() === path.toUpperCase());
        if (info?.vendorId && info?.productId)
            assert(/^0?403$/i.test(info.vendorId) && info.productId === '6001', 'Select the FT232 (0403:6001)');
        return path;
    } finally {
        rl.close();
    }
}
function driver(path) {
    try {
        const ps = join(process.env.SystemRoot, 'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe');
        const script = "$id = Get-CimInstance Win32_PnPEntity | Where-Object { $_.Name -like '*(" + path +
            ")' } | Select-Object -First 1 -ExpandProperty PNPDeviceID; " +
            "if ($id) { Get-CimInstance Win32_PnPSignedDriver | Where-Object { $_.DeviceID -eq $id } | " +
            "Select-Object -First 1 DriverProviderName,DriverVersion,DriverDate | ConvertTo-Json -Compress }";
        const details = execFileSync(ps, ['-NoProfile', '-NonInteractive', '-Command', script],
            { encoding: 'utf8', timeout: 8000, stdio: ['ignore', 'pipe', 'ignore'] }).trim();
        if (details) return JSON.parse(details);
    } catch {}
    return 'unavailable';
}
async function main() {
    print('FW89 UART comparison  |  ' + board.toUpperCase() + '  |  Windows ' + release() + '  |  Node ' + process.version);
    const plan = usbPlan();
    const pattern = sha(plan[0].data);
    assert.equal(pattern, '3daac6957339efb54c2fd9e17a7fc70e1596242288996778eb25c4fd800bc19c');
    const ports = await SerialPort.list();
    for (const p of ports) print(p.path, p.vendorId ?? '-', p.productId ?? '-');
    if (check) {
        images('s75');
        images('s66');
        print('PASS. Runtime, serial binding, port enumeration, RAM images and test pattern checked. No port opened.');
        return;
    }
    const { binary, cpu, keyedCode } = images(board);
    const path = await choose(ports);
    print('');
    const speed = 230400;
    print(JSON.stringify({ board, path, speed, driver: driver(path), payload: sha(binary), pattern, planned: plan.length }));
    const port = new UploadPort({ path, baudRate: 115200, dataBits: 8, parity: 'none', hupcl: false });
    await port.open();
    try {
        await port.setSignals({ dtr: false, rts: false, brk: false });
        print('With the phone switched off, briefly press the red button at Waiting for BootROM.');
        await uploadKeyed(port, Preloader89, board, cpu, keyedCode, binary, speed);
        await readChip(port, board);
        await runSuite(port, plan, speed);
    } finally {
        await port.close();
    }
    for (const burst of [0, 63, 64]) {
        const rows = results.filter(r => r.burst === burst);
        const clean = rows.filter(r => r.match && !r.framing && !r.overrun);
        print((burst || 'continuous') + '   ' + clean.length + '/' + rows.length + ' clean, extra bytes ' +
            rows.map(r => r.extraBytes).join(', '));
    }
}
main().catch(e => { console.error(e); process.exitCode = 1; }).finally(() => print('Log saved to ' + filename));
