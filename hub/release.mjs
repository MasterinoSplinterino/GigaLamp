import { createHash, sign } from "node:crypto";
import { execFile } from "node:child_process";
import { existsSync, mkdtempSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { homedir, tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { setTimeout as delay } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import { promisify } from "node:util";
import { imageVersion, validSignature } from "./updates.mjs";

const runFile = promisify(execFile);

const [action, arg, file] = process.argv.slice(2);
const url = "http://127.0.0.1:" + (process.env.LAMP_HUB_PORT ?? 8766) + "/api/updates";
async function getList() {
    const response = await fetch(url, { signal: AbortSignal.timeout(5000) });
    if (!response.ok) throw Error(await response.text());
    return response.json();
}
function signReleaseFile(bytes) {
    const keyPath = process.env.LAMP_RELEASE_KEY ?? join(homedir(), ".config", "lamp-v3", "release-key.pem");
    const signature = sign("sha256", bytes, readFileSync(keyPath)).toString("hex");
    if (!validSignature(bytes, signature)) throw Error("Ключ не соответствует ключу проверки в прошивке.");
    return signature;
}
function signImage(file) {
    const bytes = readFileSync(file);
    const version = imageVersion(bytes);
    const signature = signReleaseFile(bytes);
    writeFileSync(file + ".sig", signature + "\n");
    console.log("Подписан релиз " + version + ", подпись в " + file + ".sig");
    return signature;
}
async function packageRelease(file, output) {
    const bytes = readFileSync(file);
    const version = imageVersion(bytes);
    const signature = existsSync(file + ".sig") ? readFileSync(file + ".sig", "utf8").trim() : signReleaseFile(bytes);
    if (!validSignature(bytes, signature)) throw Error("Подпись не соответствует образу.");
    const packager = fileURLToPath(new URL("./package_usb_firmware.py", import.meta.url));
    await runFile("python3", [packager, dirname(file), output]);
    if (!readFileSync(join(output, "firmware.bin")).equals(bytes)) throw Error("USB и OTA требуют один и тот же firmware.bin.");
    const manifestFile = join(output, "lamp-usb.json");
    renameSync(join(output, "manifest.json"), manifestFile);
    writeFileSync(manifestFile + ".sig", signReleaseFile(readFileSync(manifestFile)) + "\n");
    writeFileSync(join(output, "firmware.bin.sig"), signature + "\n");
    const manifest = {
        project: "lamp_v3",
        version,
        image: "firmware.bin",
        sha256: createHash("sha256").update(bytes).digest("hex"),
        signature,
    };
    writeFileSync(join(output, "lamp-release.json"), JSON.stringify(manifest, null, 2) + "\n");
    const usb = JSON.parse(readFileSync(manifestFile, "utf8"));
    const assets = [...usb.images.map(image => image.file), "firmware.bin.sig", "lamp-release.json",
                    "lamp-usb.json", "lamp-usb.json.sig"];
    return { version, assets: assets.map(name => join(output, name)) };
}
async function main() {
    if (action === "list") { console.log(JSON.stringify(await getList(), null, 2)); return; }
    if (action === "sign" && arg) { signImage(arg); return; }
    if (action === "package" && arg && file) {
        const { version } = await packageRelease(arg, file);
        console.log("Пакет USB и OTA v" + version + " подготовлен в " + file);
        return;
    }
    if (action === "publish" && arg) {
        const repo = process.env.LAMP_GITHUB_RELEASE_REPO;
        if (!/^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/.test(repo ?? "")) {
            throw Error("Задайте LAMP_GITHUB_RELEASE_REPO=владелец/приватный-репозиторий.");
        }
        const temporary = mkdtempSync(join(tmpdir(), "lamp-release-"));
        try {
            const { version, assets } = await packageRelease(arg, temporary);
            const { stdout } = await runFile("gh", [
                "release", "create", "lamp-v" + version, ...assets,
                "--repo", repo, "--title", "Lamp v" + version,
                "--notes", "Подписанная прошивка Lamp v3 для USB и OTA, версия " + version + ".", "--latest=true",
            ]);
            process.stdout.write(stdout);
            console.log("Релиз " + version + " опубликован в " + repo + ". Хаб скачает его автоматически.");
        } finally {
            rmSync(temporary, { recursive: true, force: true });
        }
        return;
    }
    if (action === "install" && /^[a-f0-9]{12}$/.test(arg) && file) {
        const bytes = readFileSync(file);
        const version = imageVersion(bytes);
        const signature = readFileSync(file + ".sig", "utf8").trim();
        if (!validSignature(bytes, signature)) throw Error("Подпись не соответствует образу.");
        const response = await fetch(url + "/" + arg, { method: "POST", headers: {
            "X-Lamp-Panel": "1", "X-Lamp-Signature": signature, "Content-Type": "application/octet-stream"
        }, body: bytes, signal: AbortSignal.timeout(15000) });
        if (!response.ok) throw Error(await response.text());
        const offer = await response.json();
        console.log("Лампе предложен релиз " + version + ". Ожидаю подтверждения после перезагрузки.");
        const until = Date.now() + 190000;
        while (Date.now() < until) {
            const lamp = (await getList()).find(item => item.id === arg && item.attempt === offer.id);
            if (lamp?.state === "installed") { console.log("Лампа подтвердила релиз " + version); return; }
            if (!lamp || ["rejected","failed","unconfirmed"].includes(lamp.state)) throw Error("Установка не подтверждена: " + (lamp?.state ?? "хаб перезапущен"));
            await delay(1000);
        }
        throw Error("Лампа не подтвердила загрузку релиза.");
    }
    throw Error("node hub/release.mjs list | sign <firmware.bin> | package <firmware.bin> <output> | publish <firmware.bin> | install <lamp-id> <firmware.bin>");
}
main().catch(e => { console.error(e.message); process.exitCode = 1; });
