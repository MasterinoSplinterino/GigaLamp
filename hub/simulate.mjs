import { execFile, spawn } from "node:child_process";
import { createServer } from "node:http";
import { existsSync, mkdirSync, readFileSync, statSync } from "node:fs";
import { homedir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { promisify } from "node:util";

const runFile = promisify(execFile);
const here = relative => fileURLToPath(new URL(relative, import.meta.url));
const hubPort = Number(process.env.LAMP_HUB_PORT ?? 8766);
const hubUrl = process.env.LAMP_HUB_URL ?? `http://127.0.0.1:${hubPort}`;
const simPort = Number(process.env.LAMP_SIM_PORT ?? 8767);
const lampCount = Math.max(1, Math.min(10, Number(process.env.LAMP_SIM_COUNT ?? 10)));
const configDir = process.env.LAMP_HUB_CONFIG ?? join(homedir(), ".config", "lamp-v3");
const tokenFile = join(configDir, "hub-token");
const simHtml = here("./sim.html");

const srcDir = here("../firmware/Lamp_v3/src/");
const simFrameSrc = here("./sim-frame.cpp");
const buildDir = here("../firmware/Lamp_v3/build/");
const simFrameBin = join(buildDir, "sim-frame");
const FRAME_BYTES = 16 * 16 * 3;
const INTERLUDE_MS = 4200;

async function ensureRenderer() {
    const sources = [simFrameSrc, join(srcDir, "scenes.cpp"), join(srcDir, "scenes.h")];
    const latest = Math.max(...sources.map(f => statSync(f).mtimeMs));
    const built = existsSync(simFrameBin) ? statSync(simFrameBin).mtimeMs : 0;
    if (built < latest) {
        mkdirSync(buildDir, { recursive: true });
        await runFile("c++", ["-std=c++17", "-O2", "-I", srcDir, simFrameSrc, join(srcDir, "scenes.cpp"), "-o", simFrameBin]);
    }
}

function startFrameWorker() {
    const child = spawn(simFrameBin, [], { stdio: ["pipe", "pipe", "inherit"] });
    let pending = [];
    let chunks = [];
    let buffered = 0;

    child.stdout.on("data", chunk => {
        chunks.push(chunk);
        buffered += chunk.length;
        while (pending.length && buffered >= pending[0].need) {
            const job = pending.shift();
            const full = Buffer.concat(chunks, buffered);
            const slice = full.subarray(0, job.need);
            const rest = full.subarray(job.need);
            chunks = rest.length ? [rest] : [];
            buffered = rest.length;
            job.resolve(slice);
        }
    });

    function renderBatch(specs) {
        return new Promise((resolve, reject) => {
            if (child.killed || child.exitCode !== null) return reject(new Error("Renderer exited"));
            pending.push({ need: specs.length * FRAME_BYTES, resolve });
            const payload = specs
                .map(s => `${s.effect} ${Math.max(0, Math.floor(s.elapsedMs))} ${Math.floor(s.durationMs)} ${s.seed >>> 0} ${s.color || "blue"} ${s.brightness}`)
                .join("\n") + "\n";
            child.stdin.write(payload);
        });
    }

    return { renderBatch, close: () => child.kill() };
}

function readToken() {
    return readFileSync(tokenFile, "utf8").trim();
}

const lamps = Array.from({ length: lampCount }, (_, i) => ({
    index: i + 1,
    id: "a100000000" + (i + 1).toString(16).padStart(2, "0"),
    online: true,
    matrix: 16,
    firmware: "17",
    latencyMs: 8 + (i % 4) * 7,
    ack: "000000000000/0",
    receivedRevision: "",
    pendingShow: null,
    activeShow: null,
    clockOffsetMs: 0,
    lastSyncOkMs: 0,
    lastError: null,
    syncing: false,
}));

function visibleSceneFor(lamp, localNow) {
    if (!lamp.online) return { effect: "off", elapsedMs: 0, durationMs: 300000, seed: 1723, color: "blue", brightness: 0 };
    if (lamp.pendingShow && localNow >= lamp.pendingShow.applyAtLocal) {
        lamp.activeShow = lamp.pendingShow;
        lamp.ack = `${lamp.activeShow.epoch}/${lamp.activeShow.revision}`;
        lamp.pendingShow = null;
    }
    const show = lamp.activeShow;
    if (!show) return { effect: "gradient", elapsedMs: localNow, durationMs: 300000, seed: 1723, color: "blue", brightness: 64 };
    const { base, interlude, brightness } = show;
    const baseElapsed = Math.max(0, localNow - base.startLocal);
    const alarm = (base.effect === "timer" || base.effect === "countdown") && baseElapsed >= base.durationMs;
    const deadline = base.startLocal + base.durationMs;
    if (interlude && localNow >= interlude.startLocal && localNow - interlude.startLocal < INTERLUDE_MS
        && (!alarm || interlude.startLocal >= deadline)) {
        return {
            effect: "interlude",
            elapsedMs: localNow - interlude.startLocal,
            durationMs: INTERLUDE_MS,
            seed: interlude.seed,
            color: interlude.color || "blue",
            brightness,
        };
    }
    if (alarm) {
        return {
            effect: base.effect === "countdown" ? "interlude" : "siren",
            elapsedMs: localNow - deadline,
            durationMs: 300000,
            seed: base.interludeSeed ?? base.seed,
            color: base.color || "blue",
            brightness,
        };
    }
    return {
        effect: base.effect,
        elapsedMs: baseElapsed,
        durationMs: base.durationMs,
        seed: base.seed,
        color: base.color || "blue",
        brightness,
    };
}

async function pollLamp(lamp) {
    if (!lamp.online || lamp.syncing) return;
    lamp.syncing = true;
    try {
        const token = readToken();
        const before = Math.floor(performance.now());
        const res = await fetch(`${hubUrl}/api/lamp/sync`, {
            headers: {
                Authorization: "Bearer " + token,
                "X-Lamp-Id": lamp.id,
                "X-Lamp-Ack": lamp.ack,
                "X-Lamp-Matrix": String(lamp.matrix),
                "X-Lamp-Firmware": lamp.firmware,
                "X-Lamp-Confirmed": "1",
            },
            signal: AbortSignal.timeout(1200),
        });
        const after = Math.floor(performance.now());
        if (!res.ok) throw new Error(`HTTP ${res.status}`);
        const data = await res.json();
        const sampleTime = before + Math.floor((after - before) / 2);
        const offset = sampleTime - data.hubNowMs;
        lamp.clockOffsetMs = offset;
        lamp.lastSyncOkMs = after;
        lamp.lastError = null;
        const revKey = `${data.epoch}/${data.revision}`;
        if (revKey !== lamp.receivedRevision) {
            lamp.receivedRevision = revKey;
            lamp.pendingShow = {
                epoch: data.epoch,
                revision: data.revision,
                brightness: data.brightness,
                applyAtLocal: offset + data.applyAtMs + lamp.latencyMs,
                base: { ...data.base, startLocal: offset + data.base.startMs },
                interlude: data.interlude ? { ...data.interlude, startLocal: offset + data.interlude.startMs } : null,
            };
        }
        visibleSceneFor(lamp, after);
    } catch (err) {
        lamp.lastError = err.message;
    } finally {
        lamp.syncing = false;
    }
}

async function readBody(req) {
    const chunks = [];
    for await (const c of req) chunks.push(c);
    return Buffer.concat(chunks).toString("utf8");
}

function reply(res, code, body, type = "application/json") {
    res.writeHead(code, { "Content-Type": type, "Cache-Control": "no-store" });
    res.end(body);
}

await ensureRenderer();
const worker = startFrameWorker();

const timers = lamps.map((lamp, idx) => setInterval(() => { pollLamp(lamp); }, 110 + (idx % 3) * 10));

const server = createServer(async (req, res) => {
    const url = new URL(req.url, "http://localhost");
    try {
        if (url.pathname === "/" && req.method === "GET") {
            return reply(res, 200, readFileSync(simHtml), "text/html; charset=utf-8");
        }
        if (url.pathname === "/api/sim/frames" && req.method === "GET") {
            const now = Math.floor(performance.now());
            const specs = lamps.map(lamp => visibleSceneFor(lamp, now));
            const raw = await worker.renderBatch(specs);
            const meta = lamps.map((lamp, i) => ({
                index: lamp.index,
                id: lamp.id,
                online: lamp.online,
                connected: lamp.online && now - lamp.lastSyncOkMs < 2500,
                effect: specs[i].effect,
                color: specs[i].color,
                brightness: specs[i].brightness,
                remainingMs: specs[i].effect === "timer" ? Math.max(0, specs[i].durationMs - specs[i].elapsedMs) : 0,
                ack: lamp.ack,
                finding: !!(lamp.activeShow && lamp.activeShow.base.effect === "siren" && lamp.activeShow.base.durationMs === 6000),
                error: lamp.lastError,
            }));
            return reply(res, 200, JSON.stringify({ hubUrl, lamps: meta, frames: raw.toString("base64") }));
        }
        if (url.pathname === "/api/sim/toggle" && req.method === "POST") {
            const { id, online } = JSON.parse(await readBody(req));
            const lamp = lamps.find(l => l.id === id);
            if (!lamp) return reply(res, 404, JSON.stringify({ error: "Not found" }));
            lamp.online = typeof online === "boolean" ? online : !lamp.online;
            if (!lamp.online) {
                lamp.pendingShow = null;
                lamp.receivedRevision = "";
            } else {
                pollLamp(lamp);
            }
            return reply(res, 200, JSON.stringify({ id: lamp.id, online: lamp.online }));
        }
        if (url.pathname === "/api/sim/preset" && req.method === "POST") {
            const { mode } = JSON.parse(await readBody(req));
            if (mode === "all-on") {
                lamps.forEach(l => { l.online = true; pollLamp(l); });
            } else if (mode === "all-off") {
                lamps.forEach(l => { l.online = false; l.pendingShow = null; l.receivedRevision = ""; });
            } else if (mode === "drop-two") {
                lamps.forEach((l, i) => {
                    l.online = i !== 2 && i !== 7;
                    if (!l.online) { l.pendingShow = null; l.receivedRevision = ""; }
                    else pollLamp(l);
                });
            }
            return reply(res, 200, JSON.stringify({ ok: true }));
        }
        reply(res, 404, JSON.stringify({ error: "Not found" }));
    } catch (err) {
        reply(res, 500, JSON.stringify({ error: err.message }));
    }
});

server.listen(simPort, "127.0.0.1", () => {
    console.log(`Lamp 10-unit simulator at http://127.0.0.1:${simPort}/ -> hub ${hubUrl}`);
});

const shutdown = () => {
    timers.forEach(clearInterval);
    worker.close();
    server.close(() => process.exit(0));
    setTimeout(() => process.exit(0), 1500).unref();
};
process.on("SIGINT", shutdown);
process.on("SIGTERM", shutdown);
