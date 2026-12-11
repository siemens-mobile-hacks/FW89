// SPDX-License-Identifier: MIT
// The stock firmware's view of a directory of its /Data (FFS_0), for test/emu/ramboot_stock_test.py.
//
//   npx tsx test/emu/stock_view.mts view BOARD FULLFLASH READY.png DIR OUT.json
//   npx tsx test/emu/stock_view.mts ready BOARD FULLFLASH READY.png
//
// view boots the phone's own firmware in the emulator on FULLFLASH (written to as the phone writes
// it) until its screen matches READY.png, then lists DIR over OBEX and fetches every file of up to
// 64 KiB. OUT.json: {"ok": true, "files": {"/name": {"size": n, "sha256": hex|null}, "/sub":
// {"dir": true}}} or {"ok": false, "error": "..."}.
// ready boots it on FULLFLASH (a scratch copy: the firmware writes its FFS while it starts) until
// the screen has not changed for STEADY_MS, and saves that screen as READY.png: the idle screen,
// which is the phone's own and stays out of the repository (build/cache).
//
// It uses node-sie-ffs's end-to-end harness (tests/e2e: $NODE_SIE_FFS, by default
// /workspace/node-sie-ffs; run it from there so that its modules resolve) and its emulator
// ($SIE_FFS_E2E_EMU).
import * as crypto from "node:crypto";
import * as fs from "node:fs";
import * as path from "node:path";
import { setTimeout as delay } from "node:timers/promises";
import { pathToFileURL } from "node:url";

const NSF = process.env.NODE_SIE_FFS ?? "/workspace/node-sie-ffs";
const load = (f: string) => import(pathToFileURL(path.join(NSF, "tests/e2e", f)).href);
const phoneTs = await load("phone.ts");
const phonesTs = await load("phones.ts");
const emulatorTs = await load("emulator.ts");
const screenTs = await load("screen.ts");

// The largest file fetched: the emulated phones' serial link drops transfers of a MiB or two
const GET_MAX = 65536;
// The idle screen: no change over this long, after at least BOOT_MS
const STEADY_MS = 20000;
const BOOT_MS = 40000;
const READY_TIMEOUT_MS = 300000;
// What may differ between two looks at a steady screen: the clock, a blinking icon
const STEADY_MATCH = 0.01;

const [mode, board, fullflash, ready, dir, out] = process.argv.slice(2);
const known: Record<string, any> = { el71: phonesTs.EL71, s75: phonesTs.S75 };
// FW89's fullflashes are other firmware versions than node-sie-ffs's: the screen and the file the
// phone must send once booted ($STOCK_VIEW_PROBE, under /Data) are this run's.
const phone = {
    ...(known[board] ?? { device: `siemens-${board}`, platform: "NewSGOLD", partition: "FFS_0",
                          chunkSize: 2048 }),
    // An emulator board of the caller's, as tools/emu/emu.py writes for siemens-s75+spansion
    ...(process.env.STOCK_VIEW_DEVICE ? { device: process.env.STOCK_VIEW_DEVICE } : {}),
    fullflash: path.basename(fullflash),
    readyScreen: path.resolve(ready),
    firmwareFile: process.env.STOCK_VIEW_PROBE ?? "",
};

async function readyScreen(): Promise<void> {
    const emulated = await emulatorTs.emulate(fullflash, phone.device);
    try {
        const start = Date.now();
        let last = await emulated.screen(), since = Date.now();
        while (Date.now() - start < READY_TIMEOUT_MS) {
            await delay(1000);
            const now = await emulated.screen();
            if (screenTs.difference(now, last) > STEADY_MATCH) {
                last = now;
                since = Date.now();
            } else if (Date.now() - since >= STEADY_MS && Date.now() - start >= BOOT_MS) {
                await emulated.saveScreen(ready);
                return;
            }
        }
        throw new Error(`the screen did not settle within ${READY_TIMEOUT_MS / 1000} s`);
    } finally {
        await emulated.stop();
    }
}

async function view(): Promise<object> {
    const session = await phoneTs.boot(phone, fullflash);
    try {
        const files: Record<string, object> = {};
        const walk = async (d: string) => {
            for (const e of await session.obex.readDir(`/Data${dir}${d}`)) {
                const p = `${d}/${e.name}`;
                if (e.isDir) {
                    files[p] = { dir: true };
                    await walk(p);
                } else {
                    const data = e.size <= GET_MAX ? await session.obex.getFile(`/Data${dir}${p}`) : undefined;
                    files[p] = { size: e.size, sha256: data ? crypto.createHash("sha256").update(data).digest("hex") : null };
                }
            }
        };
        await walk("");
        return { ok: true, files };
    } finally {
        await phoneTs.shutdown(session);
    }
}

let result: object;
try {
    result = mode === "ready" ? (await readyScreen(), { ok: true }) : await view();
} catch (e) {
    result = { ok: false, error: (e as Error).message };
}
const text = JSON.stringify(result, null, 1);
if (out) {
    fs.writeFileSync(out, text);
}
console.log(text);
process.exit(0);
