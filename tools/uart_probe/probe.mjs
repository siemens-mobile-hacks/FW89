// SPDX-License-Identifier: MIT
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';
import { setTimeout as sleep } from 'node:timers/promises';
import { createHash } from 'node:crypto';
import assert from 'node:assert/strict';
import { spawn, execFileSync } from 'node:child_process';
import { createInterface } from 'node:readline';

const MAGIC = 0x39545255;
const limit = 131072;
const dir = import.meta.dirname;
const kit = existsSync(join(dir, '../bsp/host'));
const images = kit ? dir : join(dir, '../../build/uart-probe');
const sha = b => createHash('sha256').update(b).digest('hex');
const xor = b => b.reduce((v, x) => v ^ x, 0);
const log = data => console.log(JSON.stringify(data));
const words = (...v) => {
    const b = Buffer.alloc(v.length * 4);
    v.forEach((x, i) => b.writeUInt32LE(x, 4 * i));
    return b;
};
function crc(b) {
    let x = -1;
    for (const byte of b) {
        x ^= byte;
        for (let i = 0; i < 8; i++) x = (x >>> 1) ^ ((x & 1) ? 0xedb88320 : 0);
    }
    return ~x >>> 0;
}
function command(op, size, seq) {
    const head = words(MAGIC, op, size, seq);
    return Buffer.concat([head, words(crc(head))]);
}
function pattern(name, size, file) {
    if (name === 'startup') {
        const data = readFileSync(file);
        assert.equal(data.length, limit, 'Expected exactly one 128 KiB startup sector');
        return data.subarray(0, size);
    }
    if (name === 'ff-no-xor') return Buffer.alloc(size, 0xff);
    if (name === 'ff-blocks') {
        assert(size % 64 === 0 && size < limit, 'ff-blocks requires --size a multiple of 64 below 131072');
        const data = pattern('ff-marked', size, file);
        for (let i = 0; i < size; i += 64) data.writeUInt16LE(i / 64, i);
        return data;
    }
    if (name === 'ff-window') {
        assert(size >= 16 && size < limit, 'ff-window requires --size between 16 and 131071');
        return pattern('ff-marked', size, file);
    }
    if (name === 'ff-marked') {
        assert(size >= 16, 'ff-marked needs at least 16 bytes');
        const data = Buffer.alloc(size, 0xff);
        for (let i = 0; i < 16; i++) data[size - 16 + i] = 0x30 + i;
        return data;
    }
    if (name === 'random') {
        let seed = 0x887589;
        return Buffer.alloc(size).map(() => {
            seed ^= seed << 13; seed ^= seed >>> 17; seed ^= seed << 5;
            return seed & 255;
        });
    }
    assert(['ff', '00', '55', 'aa'].includes(name), 'Unknown pattern ' + name);
    return Buffer.alloc(size, parseInt(name, 16));
}
async function read(port, size, timeout = 5000) {
    const b = await port.read(size, timeout);
    assert.equal(b?.length, size, 'Incomplete receiver reply, expected ' + size + ' bytes');
    return b;
}
function unpack(b) {
    assert.equal(b.readUInt32LE(0), MAGIC, 'Invalid receiver signature');
    return Array.from({ length: b.length / 4 }, (_, i) => b.readUInt32LE(i * 4));
}
function differences(tx, rx) {
    let mismatches = 0;
    const examples = [];
    for (let i = 0; i < Math.max(tx.length, rx.length); i++) {
        if (tx[i] === rx[i]) continue;
        mismatches++;
        if (examples.length < 8)
            examples.push({ offset: i, expected: tx[i] ?? null, actual: rx[i] ?? null });
    }
    return { mismatches, examples };
}
// Compare all 64 bytes before counting a block as a repeat.
function inspectBlocks(data, rx) {
    let next = 0, repeats = 0, unknown = 0;
    const exceptions = [];
    for (let i = 0; i < rx.length; i += 64) {
        const block = rx.subarray(i, i + 64);
        const id = block.length === 64 ? block.readUInt16LE() : null;
        const exact = id !== null && block.equals(data.subarray(id * 64, id * 64 + 64));
        if (exact && id === next) {
            next++;
            continue;
        }
        if (exact && id < next) repeats++;
        else unknown++;
        if (exceptions.length < 12) exceptions.push({ offset: i, next, id, exact });
    }
    return { repeats, unknown, completeInOrder: next * 64 === data.length, exceptions };
}
async function startMonitor(device) {
    const child = spawn('sudo', ['-n', 'python3', '-I', '-S', join(dir, 'usbmon.py'), device],
        { stdio: ['pipe', 'pipe', 'inherit'] });
    const lines = createInterface({ input: child.stdout })[Symbol.asyncIterator]();
    const close = () => child.stdin.end();
    child.stdin.on('error', () => child.stdout.destroy());
    async function request(code) {
        if (code) child.stdin.write(code);
        const line = await lines.next();
        assert(!line.done, 'USB monitor stopped before sending a result');
        return JSON.parse(line.value);
    }
    try {
        const hello = await request();
        assert(hello.ready);
        log({ usbmon: hello });
        return { request, close };
    } catch (e) {
        close();
        throw e;
    }
}

async function trial(port, seq, name, data, burst, gap, mode, speed, fault, monitor) {
    const tx = Buffer.concat([data, Buffer.from([xor(data)])]);
    const windowed = name === 'ff-window' || name === 'ff-blocks';
    const omit = windowed || name === 'ff-no-xor';
    const capacity = windowed ? limit : data.length;
    const reference = omit ? data : tx;
    const expected = crc(reference);
    await port.write(command(mode === 'single' ? 2 : 1, capacity, seq));
    assert.deepEqual(unpack(await read(port, 8)), [MAGIC, seq]);
    // Emulator regression checks exercise corruption and a lost trailer.
    const wire = Buffer.from(tx);
    if (fault === 'twoBits') {
        wire[9] ^= 1;
        wire[17] ^= 1;
    }
    if (monitor) assert((await monitor.request('B')).started);
    const start = performance.now();
    if (!burst) {
        await port.write(wire.subarray(0, -1));
    } else {
        for (let i = 0; i < data.length; i += burst) {
            const block = data.subarray(i, i + burst);
            await port.write(block);
            await sleep(Math.ceil(10000 * block.length / speed) + gap);
        }
    }
    if (!omit && fault !== 'short') await port.write(wire.subarray(-1));
    await port.drain();
    const elapsed = Math.round(performance.now() - start);
    const report = await read(port, 48, 15000);
    const usb = monitor ? await monitor.request('E') : undefined;
    const [, id, count, sum, tail, fe, oe, first, peak, us, actual, check] = unpack(report);
    assert.equal(check, crc(report.subarray(0, 44)), 'Corrupt report on return path');
    assert.equal(id, seq);
    assert(count <= capacity + 1);
    const match = count === reference.length && expected === actual;
    const result = { seq, name, mode, burst, gapMs: burst ? gap : 0, length: data.length,
        txMs: elapsed, rxUs: us, receivedIncludingXor: count, expectedXor: omit ? null : tx.at(-1),
        rxXor: sum, trailer: tail === 0xffffffff ? null : tail, framing: fe, overrun: oe,
        firstFlagAt: first === 0xffffffff ? null : first, fifoPeak: peak,
        expectedCRC32: expected, receivedCRC32: actual, match };
    if (usb) {
        usb.hostMatch = usb.valid && usb.submitted === reference.length && usb.sha256 === sha(reference);
        usb.phoneMatchesSubmission = usb.valid && count === usb.submitted && actual === usb.crc32;
        result.usb = usb;
        monitor.rows.push({ seq, burst, extra: count - reference.length, valid: usb.valid,
            hostMatch: usb.hostMatch, phoneMatch: match });
    }
    if (windowed) {
        result.extraBytes = count - data.length;
        result.capacityReached = count === capacity + 1;
        result.markerOffset = match ? data.length - 16 : null;
    }
    if (!match && count) {
        log({ ...result, retrieving: true });
        await port.write(command(3, count, seq));
        const rx = await read(port, count, 5000 + Math.ceil(15000 * count / speed));
        assert.equal(crc(rx), actual, 'Dump corrupted on return path or RAM changed');
        Object.assign(result, differences(reference, rx));
        if (windowed) {
            const at = rx.indexOf(data.subarray(-16));
            result.markerOffset = at < 0 ? null : at;
            if (name === 'ff-blocks') result.blocks = inspectBlocks(data, rx);
            else result.firstNonFF = rx.findIndex(b => b !== 0xff);
            result.last32 = rx.subarray(-32).toString('hex');
        }
    }
    if (omit && !windowed) result.extraBytes = count - data.length;
    if (fault === 'twoBits') {
        assert.equal(match, false);
        assert.equal(sum, tail);
        assert.equal(result.mismatches, 2);
        assert.equal(result.examples[0].offset, 9);
    } else if (fault === 'short') {
        assert.equal(count, data.length);
        assert.equal(result.mismatches, 1);
        assert.equal(result.trailer, null);
    }
    log(result);
    return match && (!usb || usb.hostMatch) && !fe && !oe && (omit ? tail === 0xffffffff : sum === tail);
}
// One boot, fixed baud. Alternate modes within the same receiver session.
function suitePlan(startup) {
    const plan = [];
    const add = (mode, name, size = limit, burst = 0, gap = 0) =>
        plan.push({ mode, name, data: pattern(name, size, startup), burst, gap });
    for (const mode of ['single', 'fifo'])
        for (const name of ['ff', '00', '55', 'aa', 'random', 'startup']) add(mode, name);
    for (const name of ['ff-no-xor', 'ff-marked']) add('fifo', name);
    add('fifo', 'ff-blocks', 126976);
    for (const burst of [0, 512, 63, 64]) add('fifo', 'ff-window', 126976, burst);
    for (const burst of [63, 64, 32]) add('single', 'startup', limit, burst, burst === 32 ? 4 : 0);
    return plan;
}

function usbPlan() {
    const data = pattern('ff-window', 126976);
    return [0, 63, 64, 0, 64, 63, 0, 63, 64, 0, 64, 63].map(burst =>
        ({ name: 'ff-window', mode: 'fifo', data, burst, gap: 0 }));
}

async function runSuite(port, plan, speed, monitor) {
    const summary = [];
    const start = performance.now();
    try {
        for (const t of plan) {
            const seq = summary.length + 1;
            const label = [t.mode, t.name, t.burst, t.gap].join('/');
            console.error(`[${seq}/${plan.length}] ${label}`);
            const ok = await trial(port, seq, t.name, t.data, t.burst, t.gap, t.mode, speed, undefined, monitor);
            summary.push({ label, ok });
        }
    } finally {
        if (monitor) {
            monitor.close();
            log({ usbSummary: monitor.rows });
        }
        const failed = summary.filter(t => !t.ok).map(t => t.label);
        log({ completed: summary.length, planned: plan.length, failures: failed.length,
            failed, seconds: Math.round((performance.now() - start) / 1000) });
        if (failed.length) process.exitCode = 2;
    }
}

export async function uploadKeyed(port, Preloader89, board, cpu, keyedCode, binary, speed) {
    const loader = new Preloader89(port);
    await port.flush();
    console.error('Waiting for BootROM...');
    await loader.connect({ platform: 'siemens', preloaderCode: info => {
        assert(info.cpu === cpu && info.platform === 'siemens' && info.bootLoader === 'bsl',
            'Unexpected boot target for ' + board);
        return keyedCode;
    } });
    await loader.setSpeed(speed);
    console.error('Preloader ready, loading UART probe');
    const address = binary.readUInt32LE(12);
    port.watching = true;
    try {
        await loader.writeMemory(address, binary);
        port.resetReply();
        await loader.execute(address, address, binary);
    } finally {
        port.watching = false;
        port.resetReply();
    }
}

export async function readChip(port, board) {
    const [, chip, con, bg, fdv, fpi, fifo] = unpack(await read(port, 28));
    assert.equal(chip & 0xff00, board === 's66' ? 0x1a00 : 0x1b00, 'Unexpected chip');
    log({ chip: chip.toString(16), con, bg, fdv, fpi, fifo });
}

export { usbPlan, runSuite };

async function main() {
    const { values: v } = parseArgs({ options: {
        device: { type: 'string', short: 'd' }, board: { type: 'string' },
        speed: { type: 'string', default: '230400' }, startup: { type: 'string' },
        size: { type: 'string', default: String(limit) }, repeat: { type: 'string', default: '1' },
        bursts: { type: 'string', default: '0' }, gap: { type: 'string', default: '4' },
        keyed: { type: 'boolean' }, suite: { type: 'boolean' }, usbmon: { type: 'boolean' },
        selftest: { type: 'boolean' }, patterns: { type: 'string' }, mode: { type: 'string', default: 'single' },
    } });
    const speed = Number(v.speed), size = Number(v.size), repeat = Number(v.repeat), gap = Number(v.gap);
    const bursts = v.bursts.split(',').map(Number);
    assert(v.device && ['s66', 's75', 's68', 'el71'].includes(v.board), 'Specify -d DEVICE --board s66|s75|s68|el71');
    assert([57600, 115200, 230400, 460800, 614400, 921600].includes(speed));
    assert(Number.isInteger(size) && size > 0 && size <= limit);
    assert(Number.isInteger(repeat) && repeat > 0 && repeat <= 100);
    assert(Number.isInteger(gap) && gap >= 0 && gap <= 100);
    assert(bursts.every(n => Number.isInteger(n) && (n === 0 || (n >= 16 && n <= limit))));
    assert(['fifo', 'single'].includes(v.mode));
    const names = v.patterns?.split(',') ?? ['ff', '00', '55', 'aa', 'random', ...(v.startup ? ['startup'] : [])];
    const keyedDir = { s66: 'bsp-keyed', s68: 'bsp-keyed-s68', s75: 'bsp-keyed-s75' }[v.board];
    assert(!v.keyed || (kit && keyedDir), '--keyed requires an S66, S68 or S75 hardware kit');
    const host = join(dir, kit ? '../bsp/host' : '../../third_party/bsp/host');
    const cpu = v.board === 's66' ? 'pmb8875' : 'pmb8876';
    let keyedCode;
    if (v.keyed) {
        const file = 'preloader-siemens-' + cpu + '.bin';
        keyedCode = readFileSync(join(dir, '..', keyedDir, 'boot', file));
        const standard = readFileSync(join(host, '../boot', file));
        assert(keyedCode.length === standard.length && !keyedCode.equals(standard),
            'Expected a device-specific preloader in ' + keyedDir);
    }
    if (v.suite) {
        assert(v.startup && !v.selftest && !v.patterns && repeat === 1 && size === limit &&
            v.bursts === '0' && gap === 4 && v.mode === 'single',
            '--suite needs --startup FILE and controls its own patterns, mode, repeats, size and pacing');
    }
    if (v.usbmon) {
        const supported = (v.board === 's66' && v.keyed) || v.board === 's75';
        assert(supported && !v.suite && !v.startup && !v.patterns && !v.selftest &&
            speed === 230400 && size === limit && repeat === 1 && v.bursts === '0' && gap === 4 &&
            v.mode === 'single' && /^\/dev\/ttyUSB[0-9]+$/.test(v.device),
            'Use --board s66 --keyed or --board s75 [--keyed] with -d /dev/ttyUSBn --usbmon');
        execFileSync('python3', ['-I', '-S', join(dir, 'usbmon.py'), v.device, '--check'], { stdio: 'inherit' });
        if (!existsSync('/sys/module/usbmon')) execFileSync('sudo', ['-n', 'modprobe', 'usbmon'], { stdio: 'inherit' });
    }
    const plan = v.usbmon ? usbPlan() : v.suite ? suitePlan(v.startup) : null;
    const tests = plan ? [...new Map(plan.map(t => [t.name, t.data]))] :
        names.map(name => [name, pattern(name, size, v.startup)]);
    const payloadPath = join(images, v.board + '.bin');
    const binary = readFileSync(payloadPath);
    assert.equal(binary.toString('ascii', 4, 11), v.board === 's66' ? 'PMB8875' : 'PMB8876');
    assert.equal(binary[11], 0, 'Expected a Siemens payload');
    assert.equal(binary.readUInt32LE(12), 0xb0000000, 'Expected an external RAM payload');
    assert.equal(binary.toString('ascii', 16, 36).split('\0')[0], 'siemens-' + v.board);
    if (kit) {
        const hashes = readFileSync(join(dir, 'SHA256SUMS'), 'utf8').split('\n');
        assert(hashes.includes(sha(binary) + '  ' + v.board + '.bin'), 'Probe checksum mismatch');
    }
    const metadata = { board: v.board, keyed: !!v.keyed, speed, size, repeat, bursts, gap, mode: v.mode,
        payload: sha(binary), patterns: tests.map(([name, b]) => [name, sha(b)]) };
    if (plan) {
        log({ board: v.board, keyed: !!v.keyed, speed, suite: v.usbmon ? 'usbmon' : true, planned: plan.length,
            payload: metadata.payload, patterns: metadata.patterns });
        if (v.usbmon) console.error('Allow about 2–3 minutes.');
        else if (speed === 230400) console.error('Allow about 3–6 minutes including error readbacks.');
    } else log(metadata);
    const { register } = await import(pathToFileURL(join(host, 'node_modules/tsx/dist/esm/api/index.mjs')));
    register();
    const source = file => import(pathToFileURL(join(host, 'src', file)));
    const { openPort, DEFAULT_FORMAT } = await source('serial.ts');
    const { loadPayload } = await source('boot.ts');
    const port = await openPort(v.device, 115200, DEFAULT_FORMAT);
    try {
        if (keyedCode) {
            // The private kit only supplies the handset's preloader binary.
            const { Preloader89 } = await import(pathToFileURL(join(host,
                'node_modules/@sie-js/serial/dist/src/index.node.js')));
            await uploadKeyed(port, Preloader89, v.board, cpu, keyedCode, binary, speed);
        } else {
            await loadPayload(port, { payloadPath, speed });
        }
        await readChip(port, v.board);
        if (plan) {
            const monitor = v.usbmon ? await startMonitor(v.device) : undefined;
            if (monitor) monitor.rows = [];
            await runSuite(port, plan, speed, monitor);
            return;
        }
        let seq = 0, failures = 0;
        if (v.selftest) {
            for (const fault of ['twoBits', 'short'])
                await trial(port, ++seq, fault, pattern('random', 96), 0, 0, v.mode, speed, fault);
            log({ selftest: 'passed' });
        }
        for (let round = 0; round < repeat; round++)
            for (const [name, data] of tests)
                for (const burst of bursts)
                    if (!await trial(port, ++seq, name, data, burst, gap, v.mode, speed)) failures++;
        log({ completed: seq - (v.selftest ? 2 : 0), failures });
        if (failures) process.exitCode = 2;
    } finally {
        await port.close();
    }
}
if (process.argv[1] && pathToFileURL(process.argv[1]).href === import.meta.url)
    main().catch(e => { console.error(e); process.exitCode = 1; });
