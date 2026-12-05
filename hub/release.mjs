import { sign } from "node:crypto";
import { readFileSync, writeFileSync } from "node:fs";
import { homedir } from "node:os";
import { join } from "node:path";
import { setTimeout as delay } from "node:timers/promises";
import { imageVersion, validSignature } from "./updates.mjs";

const [action, arg, file] = process.argv.slice(2);
const url = "http://127.0.0.1:" + (process.env.LAMP_HUB_PORT ?? 8766) + "/api/updates";
async function getList() {
    const response = await fetch(url, { signal: AbortSignal.timeout(5000) });
    if (!response.ok) throw Error(await response.text());
    return response.json();
}
async function main() {
    if (action === "list") { console.log(JSON.stringify(await getList(), null, 2)); return; }
    if (action === "sign" && arg) {
        const bytes = readFileSync(arg);
        const version = imageVersion(bytes);
        const keyPath = process.env.LAMP_RELEASE_KEY ?? join(homedir(), ".config", "lamp-v3", "release-key.pem");
        const signature = sign("sha256", bytes, readFileSync(keyPath)).toString("hex");
        if (!validSignature(bytes, signature)) throw Error("Ключ не соответствует ключу проверки в прошивке.");
        writeFileSync(arg + ".sig", signature + "\n");
        console.log("Подписан релиз " + version + ", подпись в " + arg + ".sig");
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
    throw Error("node hub/release.mjs list | sign <firmware.bin> | install <lamp-id> <firmware.bin>");
}
main().catch(e => { console.error(e.message); process.exitCode = 1; });
