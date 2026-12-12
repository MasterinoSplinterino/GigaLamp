import { randomBytes, timingSafeEqual } from "node:crypto";
import { execFile, spawn } from "node:child_process";
import { promisify } from "node:util";
import { createServer } from "node:http";
import { existsSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { homedir, hostname, networkInterfaces } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { previewFrames } from "./preview.mjs";
import { startBleBridge } from "./ble.mjs";
import { startHubAdvertisement } from "./discovery.mjs";
import { startLanDiscovery } from "./lan-discovery.mjs";
import { startFirmwareUpdates, startSelfUpdate, usbFirmwareStatus } from "./github-updates.mjs";
import { createRegistry, hallSeed } from "./registry.mjs";
import { downloadImage, offerUpdate, onLampSync, updateList } from "./updates.mjs";

const panel = new URL("../firmware/Lamp_v3/src/panel.html", import.meta.url);
const setup = new URL("./setup.html", import.meta.url);
const provision = new URL("./provision.py", import.meta.url);
const usbBridge = fileURLToPath(new URL("./lamp_usb.py", import.meta.url));
const runFile = promisify(execFile);

export const HUB_EFFECTS = new Set([
    "gradient", "color", "solid", "stripe", "pulse", "sparkler", "countdown", "siren", "off", "perlin",
    "comets", "rain", "helix", "confetti", "particles", "vortex", "lava",
]);

const needsColorTestUpdate = (effect, firmware) =>
    (effect === "solid" || effect === "stripe") && !(Number(firmware) >= 14);

export const HUB_PALETTES = new Set([
    "blue", "cyan", "violet", "sunset", "gold", "red", "emerald", "rainbow",
]);

export function isValidPalette(value) {
    return typeof value === "string" && (HUB_PALETTES.has(value) || /^#[0-9a-f]{6}$/.test(value));
}

function detectLanAddress(preferredInterface, explicitAddress) {
    if (explicitAddress) return explicitAddress;
    const ifaces = networkInterfaces();
    const preferred = preferredInterface
        ? [preferredInterface]
        : (process.platform === "darwin"
            ? ["en0", "en1", "en2"]
            : ["eth0", "end0", "enp1s0", "enp2s0", "wlan0", "wlp1s0"]);
    for (const name of preferred) {
        const found = ifaces[name]?.find(a => a.family === "IPv4" && !a.internal);
        if (found) return found.address;
    }
    for (const entries of Object.values(ifaces)) {
        const found = entries?.find(a => a.family === "IPv4" && !a.internal);
        if (found) return found.address;
    }
    return undefined;
}

function isLocalAddress(remoteAddress) {
    return remoteAddress === "127.0.0.1" || remoteAddress === "::1" || remoteAddress === "::ffff:127.0.0.1";
}

function matches(a, b) {
    const bytes = Buffer.from(a ?? "");
    const expected = Buffer.from(b);
    return bytes.length === expected.length && timingSafeEqual(bytes, expected);
}

function onboardingStatus(configDir) {
    try {
        const value = JSON.parse(readFileSync(join(configDir, "onboarding-status.json"), "utf8"));
        return { stage: value.stage, message: value.message, device: value.device, version: value.version,
            updatedAt: value.updatedAt };
    } catch { return null; }
}

function reply(res, code, body, type = "text/plain; charset=utf-8") {
    res.writeHead(code, { "Content-Type": type, "Cache-Control": "no-store" });
    res.end(body);
}

function json(res, body, code = 200) {
    return reply(res, code, JSON.stringify(body), "application/json");
}

async function readBody(req, maxBytes) {
    const chunks = [];
    let size = 0;
    for await (const chunk of req) {
        size += chunk.length;
        if (size > maxBytes) return null;
        chunks.push(chunk);
    }
    return Buffer.concat(chunks).toString("utf8");
}

export function createHub(options = {}) {
    const port = Number(options.port ?? process.env.LAMP_HUB_PORT ?? 8766);
    const lanHost = options.address ?? process.env.LAMP_HUB_ADDRESS;
    const wifiInterface = options.interface ?? process.env.LAMP_HUB_INTERFACE;
    const pairingAddress = () => detectLanAddress(wifiInterface, lanHost);
    const localHost = !lanHost && /^[a-z0-9-]{1,63}\.local$/i.test(hostname()) ? hostname() : undefined;
    const serialPort = options.serialPort ?? process.env.LAMP_HUB_SERIAL_PORT;
    const pioPython = join(homedir(), ".platformio", "penv", "bin", "python");
    const serialPython = options.python ?? process.env.LAMP_HUB_PYTHON ?? (existsSync(pioPython) ? pioPython : "python3");
    const configDir = options.configDir ?? process.env.LAMP_HUB_CONFIG ?? join(homedir(), ".config", "lamp-v3");
    const clock = options.clock ?? (() => Math.floor(performance.now()));
    const leadMs = options.leadMs ?? 110;
    const interludeMs = 4200;
    const startedAt = Date.now();
    const epoch = randomBytes(6).toString("hex");

    mkdirSync(configDir, { recursive: true, mode: 0o700 });
    const tokenFile = join(configDir, "hub-token");
    try {
        writeFileSync(tokenFile, randomBytes(16).toString("hex") + "\n", { flag: "wx", mode: 0o600 });
    } catch (error) {
        if (error.code !== "EEXIST") throw error;
    }
    const token = readFileSync(tokenFile, "utf8").trim();
    if (!/^[a-f0-9]{32}$/.test(token)) throw new Error("Invalid hub token file");
    let wifiPassword;
    try {
        wifiPassword = JSON.parse(readFileSync(join(configDir, "onboarding.json"), "utf8")).password;
    } catch {}
    if (typeof wifiPassword !== "string" || !wifiPassword) wifiPassword = undefined;

    const registry = createRegistry(configDir);
    let currentPalette = registry.initialPalette;
    const scene = (effect, startMs, durationMs = 300_000, seed = 1723, color = currentPalette) =>
        ({ effect, startMs, durationMs, seed, color });
    let desired = {
        revision: 1,
        applyAtMs: 0,
        base: scene("gradient", 0),
        interlude: null,
        brightness: registry.initialBrightness,
    };
    let active = desired;
    let provisioning = false;
    let usbQueue = Promise.resolve();
    let pendingFrame;

    function useUsb(operation) {
        const task = usbQueue.then(operation);
        usbQueue = task.catch(() => {});
        return task;
    }

    function usbFrame(command) {
        if (command === "frame" && pendingFrame) return pendingFrame;
        const args = [usbBridge, command];
        if (serialPort) args.push(serialPort);
        const task = useUsb(async () => {
            const { stdout } = await runFile(serialPython, args, { timeout: 2400, maxBuffer: 4096 });
            return JSON.parse(stdout);
        });
        if (command === "frame") {
            pendingFrame = task;
            const clear = () => { if (pendingFrame === task) pendingFrame = undefined; };
            task.then(clear, clear);
        } else {
            pendingFrame = undefined;
        }
        return task;
    }

    function pairOverUsb(config) {
        return new Promise((resolve) => {
            const args = [fileURLToPath(provision)];
            if (serialPort) args.push(serialPort);
            const child = spawn(serialPython, args, { stdio: ["pipe", "pipe", "ignore"] });
            child.stdin.on("error", () => {});
            child.on("error", () => resolve(false));
            child.on("close", code => resolve(code === 0));
            child.stdout.resume();
            child.stdin.end(JSON.stringify(config));
        });
    }

    function status(includeLocalMeta = false) {
        const now = clock();
        if (now >= desired.applyAtMs) active = desired;
        const { base, interlude } = active;
        const deadline = base.startMs + base.durationMs;
        const timed = base.effect === "timer" || base.effect === "countdown";
        const remainingMs = timed ? Math.max(0, deadline - now) : 0;
        const alarm = timed && remainingMs === 0;
        const finishedEffect = base.effect === "countdown" ? "interlude" : "siren";
        let effect = alarm ? finishedEffect : base.effect;
        if (interlude && now >= interlude.startMs && now < interlude.startMs + interludeMs
            && (!alarm || interlude.startMs >= deadline)) effect = "interlude";
        const expectedAck = epoch + "/" + desired.revision;
        const lamps = registry.listLamps(now, expectedAck, updateList(registry.clients));
        const onlineLamps = lamps.filter(lamp => lamp.online);
        for (const lamp of onlineLamps) {
            if (!lamp.finding && needsColorTestUpdate(effect, lamp.firmware)) {
                lamp.applied = false;
                lamp.needsColorTestUpdate = true;
            }
        }
        const applied = onlineLamps.filter(lamp => lamp.applied).length;
        const result = {
            hub: true,
            online: onlineLamps.length,
            total: lamps.length,
            applied,
            effect,
            matrix: onlineLamps[0]?.matrix ?? 16,
            remainingMs,
            brightness: desired.brightness,
            palette: currentPalette,
            lamps,
            onboarding: onboardingStatus(configDir),
            usbFirmware: usbFirmwareStatus(configDir),
        };
        if (effect === "interlude") {
            const start = interlude?.startMs ?? (base.effect === "countdown" ? deadline : base.startMs);
            result.hall = { seed: hallSeed(1, start) >>> 4, elapsedMs: Math.max(0, now - start) };
        }
        if (includeLocalMeta) {
            const addr = pairingAddress();
            if (addr) result.lanUrl = `http://${addr}:${port}/`;
        }
        return result;
    }

    function changeScene(command) {
        const timer = /^timer(?: ([0-9]+))?$/.exec(command);
        const brightness = /^brightness ([0-9]+)$/.exec(command);
        const paletteMatch = /^palette ([a-z]+|#[0-9a-fA-F]{6})$/.exec(command);
        if (!timer && !brightness && !paletteMatch && !HUB_EFFECTS.has(command) && command !== "interlude") return false;
        const seconds = Number(timer?.[1] ?? 300);
        const level = Number(brightness?.[1]);
        const nextPalette = paletteMatch?.[1]?.toLowerCase();
        if (seconds < 1 || seconds > 86400
            || (brightness && (level < 1 || level > 255))
            || (paletteMatch && !isValidPalette(nextPalette))) return false;
        status();
        const start = clock() + leadMs;
        const next = { revision: desired.revision + 1, applyAtMs: start };
        if (brightness) {
            desired = { ...next, base: desired.base, interlude: desired.interlude, brightness: level };
            registry.saveBrightness(level);
        } else if (paletteMatch) {
            currentPalette = nextPalette;
            desired = {
                ...next,
                base: { ...desired.base, color: nextPalette },
                interlude: desired.interlude ? { ...desired.interlude, color: nextPalette } : null,
                brightness: desired.brightness,
            };
            registry.savePalette(nextPalette);
        } else {
            const seed = command === "interlude" ? start >>> 0 : 1723;
            const durationMs = command === "countdown" ? 20_000 : seconds * 1000;
            desired = {
                ...next,
                base: scene(timer ? "timer" : command, start, durationMs, seed),
                interlude: null,
                brightness: desired.brightness,
            };
        }
        return true;
    }

    async function routes(req, res) {
        const local = isLocalAddress(req.socket.remoteAddress);
        const url = new URL(req.url, "http://localhost");
        const pathname = url.pathname;

        if (pathname === "/api/updates" || pathname.startsWith("/api/updates/")) {
            if (!local) return reply(res, 404, "Not found");
            status();
            if (pathname === "/api/updates" && req.method === "GET") return json(res, updateList(registry.clients));
            const target = /^\/api\/updates\/([0-9a-f]{12})$/.exec(pathname);
            if (!target || req.method !== "POST") return reply(res, 404, "Not found");
            if (req.headers["x-lamp-panel"] !== "1") return reply(res, 403, "Use the release tool");
            return offerUpdate(req, res, target[1], registry.clients, reply);
        }

        const download = /^\/api\/lamp\/update\/([a-f0-9]{16})$/.exec(pathname);
        if (download && req.method === "GET") {
            if (!matches(req.headers.authorization, "Bearer " + token)) return reply(res, 401, "Pairing required");
            const bytes = downloadImage(req.headers["x-lamp-id"], download[1]);
            if (!bytes) return reply(res, 404, "Not found");
            res.setHeader("Content-Length", bytes.length);
            return reply(res, 200, bytes, "application/octet-stream");
        }

        if (local && req.method === "GET" && pathname.startsWith("/preview/")) {
            if (pathname === "/preview/") return reply(res, 200, readFileSync(new URL("./preview.html", import.meta.url)), "text/html; charset=utf-8");
            const framePath = /^\/preview\/frames\/([a-z]+)\/(8|16)$/.exec(pathname);
            if (framePath && (HUB_EFFECTS.has(framePath[1]) || ["timer", "interlude"].includes(framePath[1]))) {
                const palette = (url.searchParams.get("palette") ?? "blue").toLowerCase();
                if (!isValidPalette(palette)) return reply(res, 400, "Invalid palette");
                return reply(res, 200, await previewFrames(framePath[1], framePath[2], palette), "application/octet-stream");
            }
            return reply(res, 404, "Not found");
        }

        if (pathname === "/usb" || pathname.startsWith("/usb/")) {
            if (!local) return reply(res, 404, "Not found");
            if ((pathname === "/usb" || pathname === "/usb/") && req.method === "GET") {
                return reply(res, 200, readFileSync(panel), "text/html; charset=utf-8");
            }
            let command = "frame";
            if (pathname === "/usb/api/command" && req.method === "POST") {
                if (req.headers["x-lamp-panel"] !== "1") return reply(res, 403, "Use the lamp panel");
                command = await readBody(req, 48);
                if (!HUB_EFFECTS.has(command) && command !== "interlude" && command !== "timer"
                    && !/^(?:timer [0-9]{1,5}|brightness [0-9]{1,3}|matrix (?:8x8|16x16)|palette (?:blue|cyan|violet|sunset|gold|red|emerald|rainbow|#[0-9a-f]{6}))$/.test(command)) {
                    return reply(res, 400, "Неизвестная команда.");
                }
                const [action, value] = command.split(" ");
                if ((action === "brightness" && (+value < 1 || +value > 255))
                    || (action === "timer" && value && (+value < 1 || +value > 86400))) {
                    return reply(res, 400, "Значение вне диапазона.");
                }
            } else if (pathname !== "/usb/api/status" || req.method !== "GET") {
                return reply(res, 404, "Not found");
            }
            if (provisioning) return reply(res, 409, "Идёт привязка платы.");
            try {
                return json(res, await usbFrame(command));
            } catch (error) {
                if (error.code === 3) return reply(res, 409, "Лампой управляет Wi-Fi хаб. Откройте пульт хаба.");
                if (error.code === 4) return reply(res, 409, "Обновите прошивку для USB-пульта.");
                return reply(res, 503, "Проверьте USB-кабель и закройте монитор порта.");
            }
        }

        if (pathname === "/api/lamp/sync" && req.method === "GET") {
            const authorized = matches(req.headers.authorization, "Bearer " + token);
            const renewing = !authorized && wifiPassword && matches(req.headers["x-lamp-wifi-key"], wifiPassword)
                && Number(req.headers["x-lamp-firmware"]) >= 6;
            if (!authorized && !renewing) return reply(res, 401, "Pairing required");
            const id = req.headers["x-lamp-id"];
            if (typeof id !== "string" || !/^[a-f0-9]{12}$/.test(id)) return reply(res, 400, "Invalid lamp ID");
            const now = clock();
            const firmware = req.headers["x-lamp-firmware"];
            const confirmed = req.headers["x-lamp-confirmed"] === "1";
            registry.seen(id, {
                ack: req.headers["x-lamp-ack"],
                matrix: Number(req.headers["x-lamp-matrix"]) === 8 ? 8 : 16,
                firmware,
                confirmed,
            }, now);
            const update = onLampSync(id, firmware, confirmed, req.headers["x-lamp-attempt"], req.headers["x-lamp-update"]);
            const payload = registry.payloadForLamp(id, desired, epoch, now, update);
            // Unknown scenes cause older lamps to reject the whole sync packet,
            // including the OTA offer. Keep those lamps dark until upgraded.
            if (needsColorTestUpdate(payload.base.effect, firmware)) {
                payload.base = { ...payload.base, effect: "off" };
            }
            if (renewing) payload.hubToken = token;
            return json(res, payload);
        }

        if (pathname === "/setup") {
            if (!local) return reply(res, 404, "Not found");
            if (req.method === "GET") return reply(res, 200, readFileSync(setup), "text/html; charset=utf-8");
            if (req.method !== "POST" || req.headers["x-lamp-panel"] !== "1") return reply(res, 403, "Use the setup page");
            if (provisioning) return reply(res, 409, "Привязка уже выполняется.");
            const host = pairingAddress();
            if (!host) return reply(res, 503, "Подключите компьютер к сети и повторите привязку.");
            const text = await readBody(req, 512);
            let config;
            try { config = JSON.parse(text); } catch { return reply(res, 400, "Проверьте имя сети и пароль."); }
            if (typeof config?.ssid !== "string" || !config.ssid || Buffer.byteLength(config.ssid) > 32
                || typeof config.password !== "string" || Buffer.byteLength(config.password) > 64
                || (config.password && Buffer.byteLength(config.password) < 8)
                || /[\u0000-\u001f]/.test(config.ssid + config.password)) {
                return reply(res, 400, "Проверьте имя сети и пароль.");
            }
            if (provisioning) return reply(res, 409, "Привязка уже выполняется.");
            provisioning = true;
            try {
                const paired = await useUsb(() => pairOverUsb({ ssid: config.ssid, password: config.password, host, localHost, port, token }));
                return paired ? reply(res, 200, "Настройки переданы лампе. Проверьте подключение на пульте.")
                    : reply(res, 503, "Плата не ответила. Проверьте USB и закройте другие мониторы порта.");
            } finally {
                provisioning = false;
            }
        }


        if (pathname === "/api/health" && req.method === "GET") {
            const current = status(false);
            return json(res, {
                ok: true,
                uptimeSec: Math.floor((Date.now() - startedAt) / 1000),
                online: current.online,
                total: current.total,
                applied: current.applied,
                effect: current.effect,
                port,
            });
        }

        if (pathname === "/api/lamps" && req.method === "GET") {
            return json(res, status(false).lamps);
        }

        const findRoute = /^\/api\/lamps\/([0-9a-f]{12})\/find$/.exec(pathname);
        if (findRoute && req.method === "POST") {
            if (req.headers["x-lamp-panel"] !== "1") return reply(res, 403, "Use the lamp panel");
            const result = registry.toggleFind(findRoute[1], clock());
            if (result.error) return reply(res, result.status, result.error);
            return json(res, { ...result, status: status(local) });
        }

        const lampRoute = /^\/api\/lamps\/([0-9a-f]{12})$/.exec(pathname);
        if (lampRoute) {
            if (req.headers["x-lamp-panel"] !== "1") return reply(res, 403, "Use the lamp panel");
            if (req.method === "POST") {
                const text = await readBody(req, 512);
                let body;
                try { body = JSON.parse(text); } catch { return reply(res, 400, "Неверный JSON."); }
                const updated = registry.updateLamp(lampRoute[1], body ?? {});
                if (!updated) return reply(res, 404, "Лампа не найдена.");
                if (updated.error) return reply(res, 400, updated.error);
                if (Object.hasOwn(body ?? {}, "brightness")) {
                    desired = { ...desired, revision: desired.revision + 1, applyAtMs: clock() + leadMs };
                }
                return json(res, status(local));
            }
            if (req.method === "DELETE") {
                const removed = registry.removeLamp(lampRoute[1], clock());
                if (removed.error) return reply(res, removed.status, removed.error);
                return json(res, status(local));
            }
        }

        if (pathname === "/" && req.method === "GET") return reply(res, 200, readFileSync(panel), "text/html; charset=utf-8");
        if (pathname === "/api/status" && req.method === "GET") return json(res, status(local));
        if (pathname === "/api/command" && req.method === "POST") {
            if (req.headers["x-lamp-panel"] !== "1") return reply(res, 403, "Use the lamp panel");
            const command = await readBody(req, 48);
            if (!command || !changeScene(command)) return reply(res, 400, "Invalid scene");
            return json(res, status(local));
        }
        return reply(res, 404, "Not found");
    }

    const server = createServer((req, res) => routes(req, res).catch(() => {
        if (!res.headersSent) reply(res, 500, "Hub error");
        else res.destroy();
    }));

    return { server, token, port, configDir, clients: registry.clients, isLampKnown: registry.has };
}

const isMain = process.argv[1] && fileURLToPath(import.meta.url) === process.argv[1];
if (isMain) {
    const { server, port, configDir, clients, token, isLampKnown } = createHub();
    const advertisement = startHubAdvertisement(port);
    const ble = startBleBridge(port, configDir);
    const lanDiscovery = startLanDiscovery({
        port, token, configDir, clients, isLampKnown, address: detectLanAddress(process.env.LAMP_HUB_INTERFACE, process.env.LAMP_HUB_ADDRESS),
    });
    server.listen(port, "0.0.0.0", () => console.log("Lamp hub at http://127.0.0.1:" + port + "/"));

    let redirectServer;
    const previewPort = Number(process.env.LAMP_HUB_PREVIEW_PORT);
    if (previewPort && previewPort !== port) {
        redirectServer = createServer((_req, res) => {
            res.writeHead(302, { Location: "http://127.0.0.1:" + port + "/" });
            res.end();
        }).listen(previewPort, "127.0.0.1");
    }

    const firmwareUpdates = startFirmwareUpdates({
        repo: process.env.LAMP_GITHUB_RELEASE_REPO,
        token: process.env.GH_TOKEN,
        configDir,
        clients,
        intervalMs: Number(process.env.LAMP_HUB_FIRMWARE_UPDATE_INTERVAL_MS ?? 300_000),
    });
    const selfUpdate = process.env.LAMP_HUB_SELF_UPDATE === "1" ? startSelfUpdate({
        repoDir: fileURLToPath(new URL("..", import.meta.url)),
        onUpdated: () => shutdown(),
    }) : { stop() {} };

    const shutdown = () => {
        firmwareUpdates.stop();
        selfUpdate.stop();
        advertisement.stop();
        lanDiscovery.stop();
        ble.stop();
        redirectServer?.close();
        server.close(() => process.exit(0));
        setTimeout(() => process.exit(0), 2000).unref();
    };
    process.on("SIGINT", shutdown);
    process.on("SIGTERM", shutdown);
}
