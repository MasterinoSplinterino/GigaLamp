import { execFile } from "node:child_process";
import { createHash, randomUUID } from "node:crypto";
import { mkdirSync, mkdtempSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { basename, join } from "node:path";
import { promisify } from "node:util";
import { imageVersion, stageUpdate, validSignature } from "./updates.mjs";

const runFile = promisify(execFile);
const maxImage = 0x1e0000;
const repoPattern = /^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/;
const releaseCache = new Map();
const usbReleaseCache = new Map();
const usbStateFile = "usb-firmware-release.json";
const usbImages = {
    "bootloader.bin": { offset: 0, limit: 0x8000 },
    "partitions.bin": { offset: 0x8000, limit: 0x1000 },
    "ota_data_initial.bin": { offset: 0xd000, limit: 0x2000 },
    "firmware.bin": { offset: 0x10000, limit: maxImage },
};
const versionPattern = /^[1-9][0-9]{0,8}$/;

async function download(url, token, fetchImpl, maxBytes, accept = "application/octet-stream") {
    const response = await fetchImpl(url, {
        headers: {
            Accept: accept,
            "X-GitHub-Api-Version": "2022-11-28",
            ...(token ? { Authorization: "Bearer " + token } : {}),
        },
        signal: AbortSignal.timeout(20000),
    });
    if (!response.ok) throw Error("GitHub вернул HTTP " + response.status + " для " + url);
    const declared = Number(response.headers.get("content-length"));
    if (Number.isFinite(declared) && declared > maxBytes) throw Error("Слишком большой ответ GitHub.");
    const bytes = Buffer.from(await response.arrayBuffer());
    if (bytes.length > maxBytes) throw Error("Слишком большой ответ GitHub.");
    return bytes;
}

function assetKey(asset) {
    return JSON.stringify([asset.id, asset.url, asset.updated_at, asset.digest]);
}

function downloadAsset(asset, token, fetchImpl, maxBytes) {
    return download((!token && asset.browser_download_url) || asset.url, token, fetchImpl, maxBytes);
}

export async function fetchFirmwareRelease({ repo, token, baseUrl = "https://api.github.com", fetchImpl = fetch, onLatest }) {
    if (!repoPattern.test(repo ?? "")) throw Error("Некорректный репозиторий релизов.");
    const root = baseUrl.replace(/\/$/, "") + "/repos/" + repo;
    const release = JSON.parse(await download(root + "/releases/latest", token, fetchImpl, 1024 * 1024, "application/vnd.github+json"));
    const tag = release.tag_name;
    const taggedVersion = /^lamp-v([1-9][0-9]{0,8})$/.exec(tag ?? "")?.[1];
    if (taggedVersion) onLatest?.(taggedVersion);
    const assets = release.assets ?? [];
    const manifestAsset = assets.find(asset => asset.name === "lamp-release.json");
    if (!manifestAsset?.url) throw Error("В последнем релизе нет lamp-release.json.");
    const cached = releaseCache.get(root);
    const cachedImageAsset = assets.find(asset => asset.name === cached?.imageName);
    if (cached?.tag === tag && cachedImageAsset
        && cached.manifestKey === assetKey(manifestAsset) && cached.imageKey === assetKey(cachedImageAsset)) {
        return { ...cached, assets };
    }

    const manifest = JSON.parse(await downloadAsset(manifestAsset, token, fetchImpl, 16 * 1024));
    if (manifest.project !== "lamp_v3" || !versionPattern.test(manifest.version ?? "")
        || (taggedVersion && manifest.version !== taggedVersion)
        || !/^[a-f0-9]{64}$/.test(manifest.sha256 ?? "") || typeof manifest.image !== "string") {
        throw Error("Некорректный манифест прошивки.");
    }
    const imageAsset = assets.find(asset => asset.name === manifest.image);
    if (!imageAsset?.url) throw Error("В релизе нет " + manifest.image + ".");
    const image = await downloadAsset(imageAsset, token, fetchImpl, maxImage);
    if (createHash("sha256").update(image).digest("hex") !== manifest.sha256) {
        throw Error("SHA-256 прошивки не совпадает с манифестом.");
    }
    if (imageVersion(image) !== manifest.version || !validSignature(image, manifest.signature)) {
        throw Error("Прошивка не прошла проверку версии или подписи.");
    }
    const loaded = { image, signature: manifest.signature, version: manifest.version, tag, assets,
                     imageName: manifest.image, manifestKey: assetKey(manifestAsset), imageKey: assetKey(imageAsset) };
    releaseCache.set(root, loaded);
    return loaded;
}

export async function fetchUsbFirmwareRelease(options, release) {
    const { repo, token, baseUrl = "https://api.github.com", fetchImpl = fetch } = options;
    release ??= await fetchFirmwareRelease(options);
    const root = baseUrl.replace(/\/$/, "") + "/repos/" + repo;
    const assets = new Map(release.assets.map(asset => [asset.name, asset]));
    const needed = ["lamp-usb.json", "lamp-usb.json.sig", ...Object.keys(usbImages).filter(name => name !== "firmware.bin")];
    const missing = needed.find(name => !assets.get(name)?.url);
    if (missing) throw Error("В релизе " + release.tag + " нет " + missing + ".");
    const cacheKey = JSON.stringify([release.tag, release.imageKey, ...needed.map(name => assetKey(assets.get(name)))]);
    const cached = usbReleaseCache.get(root);
    if (cached?.cacheKey === cacheKey) return cached;

    const [manifestBytes, signature] = await Promise.all([
        downloadAsset(assets.get("lamp-usb.json"), token, fetchImpl, 16 * 1024),
        downloadAsset(assets.get("lamp-usb.json.sig"), token, fetchImpl, 1024),
    ]);
    if (!validSignature(manifestBytes, signature.toString("utf8").trim())) {
        throw Error("USB-манифест не прошёл проверку подписи.");
    }
    const manifest = JSON.parse(manifestBytes);
    if (manifest.chip !== "esp32c3" || manifest.version !== release.version
        || !Array.isArray(manifest.images) || manifest.images.length !== Object.keys(usbImages).length) {
        throw Error("Некорректный USB-манифест прошивки.");
    }
    const files = new Set();
    const images = [];
    for (const image of manifest.images) {
        if (!Object.hasOwn(usbImages, image.file) || usbImages[image.file].offset !== image.offset || files.has(image.file)
            || !/^[a-f0-9]{64}$/.test(image.sha256 ?? "")) {
            throw Error("Некорректный состав USB-прошивки.");
        }
        files.add(image.file);
        const limit = usbImages[image.file].limit;
        const data = image.file === "firmware.bin" ? release.image
            : await downloadAsset(assets.get(image.file), token, fetchImpl, limit);
        if (!data.length || data.length > limit || createHash("sha256").update(data).digest("hex") !== image.sha256) {
            throw Error("Недопустимый размер или SHA-256 USB-образа: " + image.file);
        }
        images.push({ ...image, data });
    }
    const loaded = { version: release.version, manifest, images, cacheKey };
    usbReleaseCache.set(root, loaded);
    return loaded;
}

function readUsbState(configDir) {
    try {
        return JSON.parse(readFileSync(join(configDir, usbStateFile), "utf8"));
    } catch (error) {
        if (error.code !== "ENOENT") throw error;
        return null;
    }
}

export function usbFirmwareStatus(configDir) {
    try {
        const state = readUsbState(configDir);
        return { latest: state?.version ?? null, ready: state?.directory ? state.version : null };
    } catch {
        return { latest: null, ready: null };
    }
}

function writeUsbState(configDir, state) {
    const path = join(configDir, usbStateFile);
    const temporary = path + "." + randomUUID();
    try {
        writeFileSync(temporary, JSON.stringify(state) + "\n", { mode: 0o600 });
        renameSync(temporary, path);
    } finally {
        rmSync(temporary, { force: true });
    }
}

function observeUsbVersion(configDir, version) {
    const current = readUsbState(configDir);
    if (!current || Number(version) > Number(current.version)) {
        writeUsbState(configDir, { version, directory: null });
    }
}

export function syncUsbFirmwareRelease(configDir, release) {
    const state = readUsbState(configDir);
    if (Number(state?.version) > Number(release.version)) return { updated: false, version: state.version };
    if (state?.directory && state.version === release.version) {
        try {
            const active = join(configDir, "usb-releases", state.directory);
            const manifest = JSON.parse(readFileSync(join(active, "manifest.json"), "utf8"));
            if (JSON.stringify(manifest) === JSON.stringify(release.manifest)
                && release.images.every(image => readFileSync(join(active, image.file)).equals(image.data))) {
                return { updated: false, version: state.version };
            }
        } catch (error) {
            if (error.code !== "ENOENT" && !(error instanceof SyntaxError)) throw error;
        }
    }

    const packages = join(configDir, "usb-releases");
    mkdirSync(packages, { recursive: true, mode: 0o700 });
    const staging = mkdtempSync(join(packages, release.version + "-"));
    try {
        for (const image of release.images) writeFileSync(join(staging, image.file), image.data);
        writeFileSync(join(staging, "manifest.json"), JSON.stringify(release.manifest, null, 2) + "\n");
        // Each worker keeps the selected directory for the lifetime of a flash operation.
        writeUsbState(configDir, { version: release.version, directory: basename(staging) });
    } catch (error) {
        rmSync(staging, { recursive: true, force: true });
        throw error;
    }
    return { updated: true, version: release.version };
}

export async function checkFirmwareRelease(options) {
    const { clients, usbDevice, stage = stageUpdate, loadRelease = fetchFirmwareRelease } = options;
    const release = options.release ?? await loadRelease(options);
    const offered = [];
    for (const [id, lamp] of clients) {
        if (id === usbDevice || !lamp.confirmed || !versionPattern.test(lamp.firmware ?? "")
            || Number(lamp.firmware) >= Number(release.version)) continue;
        try {
            stage(release.image, release.signature, id, clients);
            offered.push(id);
        } catch (error) {
            if (error.status !== 409) throw error;
        }
    }
    return { version: release.version, tag: release.tag, offered };
}

function activeUsbDevice(configDir) {
    if (!configDir) return undefined;
    try {
        const status = JSON.parse(readFileSync(join(configDir, "onboarding-status.json"), "utf8"));
        if (["checking", "flashing", "wifi", "connecting"].includes(status.stage)
            && Date.now() - status.updatedAt < 240_000) return status.device;
    } catch {}
}

function startPeriodic(task, intervalMs, onError) {
    let stopped = false;
    let running = false;
    const tick = async () => {
        if (stopped || running) return;
        running = true;
        try { await task(); } catch (error) { onError(error); } finally { running = false; }
    };
    const timer = setInterval(tick, intervalMs);
    timer.unref();
    queueMicrotask(tick);
    return { stop() { stopped = true; clearInterval(timer); } };
}

export async function syncFirmwareUpdates(options) {
    const { configDir } = options;
    const release = await fetchFirmwareRelease({
        ...options,
        onLatest: configDir ? version => {
            try { observeUsbVersion(configDir, version); }
            catch (error) { console.error("GitHub USB firmware update:", error.message); }
        } : undefined,
    });
    const result = await checkFirmwareRelease({ ...options, release, usbDevice: activeUsbDevice(configDir) });
    if (result.offered.length) {
        console.log("GitHub release " + result.version + " offered to " + result.offered.length + " lamp(s)");
    }
    if (!configDir) return;
    try {
        observeUsbVersion(configDir, release.version);
        const usb = await fetchUsbFirmwareRelease(options, release);
        if (syncUsbFirmwareRelease(configDir, usb).updated) console.log("USB firmware ready: v" + usb.version);
    } catch (error) {
        console.error("GitHub USB firmware update:", error.message);
    }
}

export function startFirmwareUpdates(options) {
    const { repo, configDir, intervalMs = 60_000 } = options;
    if (!repo) return { stop() {} };
    try {
        if (configDir && !readUsbState(configDir)) writeUsbState(configDir, { version: null, directory: null });
    } catch (error) {
        console.error("GitHub USB firmware update:", error.message);
    }
    return startPeriodic(() => syncFirmwareUpdates(options), intervalMs,
        error => console.error("GitHub firmware update:", error.message));
}

export async function checkHubUpdate({ repoDir, remote = "origin", branch = "main", run = runFile }) {
    const { stdout: dirty } = await run("git", ["-C", repoDir, "status", "--porcelain"]);
    if (dirty.trim()) throw Error("Каталог хаба содержит локальные изменения; автоматическое обновление отменено.");
    await run("git", ["-C", repoDir, "fetch", "--quiet", remote, branch]);
    const { stdout: currentOutput } = await run("git", ["-C", repoDir, "rev-parse", "HEAD"]);
    const { stdout: targetOutput } = await run("git", ["-C", repoDir, "rev-parse", "FETCH_HEAD"]);
    const current = currentOutput.trim();
    const target = targetOutput.trim();
    if (current === target) return { updated: false, current, target };
    await run("git", ["-C", repoDir, "merge", "--ff-only", "FETCH_HEAD"]);
    return { updated: true, current, target };
}

export function startSelfUpdate({ repoDir, remote = "origin", branch = "main", intervalMs = 300_000, onUpdated, run = runFile }) {
    const loop = startPeriodic(async () => {
        const result = await checkHubUpdate({ repoDir, remote, branch, run });
        if (result.updated) {
            loop.stop();
            console.log("Hub updated from " + result.current + " to " + result.target + "; restarting");
            onUpdated(result);
        }
    }, intervalMs, error => console.error("GitHub hub update:", error.message));
    return loop;
}
