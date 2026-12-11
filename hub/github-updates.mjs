import { execFile } from "node:child_process";
import { createHash } from "node:crypto";
import { promisify } from "node:util";
import { imageVersion, stageUpdate, validSignature } from "./updates.mjs";

const runFile = promisify(execFile);
const maxImage = 0x1e0000;
const repoPattern = /^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/;
const releaseCache = new Map();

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

export async function fetchFirmwareRelease({ repo, token, baseUrl = "https://api.github.com", fetchImpl = fetch }) {
    if (!repoPattern.test(repo ?? "")) throw Error("Некорректный репозиторий релизов.");
    const root = baseUrl.replace(/\/$/, "") + "/repos/" + repo;
    const release = JSON.parse(await download(root + "/releases/latest", token, fetchImpl, 1024 * 1024, "application/vnd.github+json"));
    const cached = releaseCache.get(root);
    if (cached?.tag === release.tag_name) return cached;
    const manifestAsset = release.assets?.find(asset => asset.name === "lamp-release.json");
    if (!manifestAsset?.url) throw Error("В последнем релизе нет lamp-release.json.");
    const manifest = JSON.parse(await download(manifestAsset.url, token, fetchImpl, 16 * 1024, "application/vnd.github+json"));
    if (manifest.project !== "lamp_v3" || !/^[1-9][0-9]{0,8}$/.test(manifest.version ?? "")
        || !/^[a-f0-9]{64}$/.test(manifest.sha256 ?? "") || typeof manifest.image !== "string") {
        throw Error("Некорректный манифест прошивки.");
    }
    const imageAsset = release.assets?.find(asset => asset.name === manifest.image);
    if (!imageAsset?.url) throw Error("В релизе нет " + manifest.image + ".");
    const image = await download(imageAsset.url, token, fetchImpl, maxImage);
    if (createHash("sha256").update(image).digest("hex") !== manifest.sha256) {
        throw Error("SHA-256 прошивки не совпадает с манифестом.");
    }
    if (imageVersion(image) !== manifest.version || !validSignature(image, manifest.signature)) {
        throw Error("Прошивка не прошла проверку версии или подписи.");
    }
    const loaded = { image, signature: manifest.signature, version: manifest.version, tag: release.tag_name };
    releaseCache.set(root, loaded);
    return loaded;
}

export async function checkFirmwareRelease(options) {
    const { clients, stage = stageUpdate, loadRelease = fetchFirmwareRelease } = options;
    const release = await loadRelease(options);
    const offered = [];
    for (const [id, lamp] of clients) {
        if (!lamp.confirmed || !/^[1-9][0-9]{0,8}$/.test(lamp.firmware ?? "")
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

export function startFirmwareUpdates({ repo, token, clients, intervalMs = 60_000, fetchImpl = fetch }) {
    if (!repo) return { stop() {} };
    return startPeriodic(async () => {
        const result = await checkFirmwareRelease({ repo, token, clients, fetchImpl });
        if (result.offered.length) {
            console.log("GitHub release " + result.version + " offered to " + result.offered.length + " lamp(s)");
        }
    }, intervalMs, error => console.error("GitHub firmware update:", error.message));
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
