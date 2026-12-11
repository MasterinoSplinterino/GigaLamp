import { createHash, randomBytes, verify } from "node:crypto";
import { readFileSync } from "node:fs";

const maxImage = 0x1e0000;
const trustKey = readFileSync(new URL("../firmware/Lamp_v3/src/release-public.pem", import.meta.url));
const jobs = new Map();

export function imageVersion(image) {
    if (image.length < 288 || image.length > maxImage || image[0] !== 0xe9 || image.readUInt16LE(12) !== 5
        || image.readUInt32LE(32) !== 0xabcd5432) throw Error("Нужен firmware.bin для XIAO ESP32-C3.");
    if (image[23] !== 1 || !createHash("sha256").update(image.subarray(0, -32)).digest().equals(image.subarray(-32))) {
        throw Error("Контрольная сумма образа ESP-IDF не совпадает.");
    }
    const field = start => image.subarray(start, start + 32).toString("ascii").split("\0")[0];
    const version = field(48);
    if (field(80) !== "lamp_v3" || !/^[1-9][0-9]{0,8}$/.test(version)) throw Error("Проверьте проект и числовой номер релиза в version.txt.");
    return version;
}

export function validSignature(image, signature) {
    return typeof signature === "string" && /^(?:[a-f0-9]{2}){8,72}$/.test(signature)
        && verify("sha256", image, trustKey, Buffer.from(signature, "hex"));
}

function currentJob(id) {
    const job = jobs.get(id);
    if (job && ["queued", "transferring"].includes(job.state) && Date.now() > job.expires) {
        job.state = "unconfirmed";
        delete job.image;
    }
    return job;
}

export function onLampSync(id, firmware, confirmed, attempt, result) {
    const job = currentJob(id);
    if (!job) return;
    if (firmware === job.offer.version && confirmed) job.state = "installed";
    else if (attempt === job.offer.id && ["failed", "rejected"].includes(result)) job.state = result;
    if (job.state !== "queued") { delete job.image; return; }
    return job.offer;
}

export function updateList(clients) {
    return Array.from(new Set([...clients.keys(), ...jobs.keys()]), id => {
        const lamp = clients.get(id);
        const job = currentJob(id);
        return { id, online: !!lamp, firmware: lamp?.firmware ?? null, confirmed: lamp?.confirmed ?? false,
                 state: job?.state ?? "idle", target: job?.offer.version ?? null, attempt: job?.offer.id ?? null };
    });
}

export function downloadImage(lampId, attempt) {
    const job = currentJob(lampId);
    if (job?.state !== "queued" || job.offer.id !== attempt) return;
    const image = job.image;
    job.state = "transferring";
    delete job.image;
    return image;
}

export function stageUpdate(image, signature, lampId, clients) {
    if (!clients.has(lampId)) throw Object.assign(Error("Лампа не на связи."), { status: 409 });
    if (!validSignature(image, signature)) throw Object.assign(Error("Проверка подписи не прошла."), { status: 400 });
    let version;
    try { version = imageVersion(image); } catch (error) { throw Object.assign(error, { status: 400 }); }
    const lamp = clients.get(lampId);
    if (!lamp?.confirmed || !/^[1-9][0-9]{0,8}$/.test(lamp.firmware ?? "") || Number(version) <= Number(lamp.firmware)) {
        throw Object.assign(Error("Нужна более новая версия и подтверждённая OTA-прошивка на плате."), { status: 409 });
    }
    if (["queued", "transferring"].includes(currentJob(lampId)?.state)) {
        throw Object.assign(Error("Уже выполняется обновление."), { status: 409 });
    }
    const offer = { id: randomBytes(8).toString("hex"), version, size: image.length,
                    hash: createHash("sha256").update(image).digest("hex"), signature };
    jobs.set(lampId, { offer, image, state: "queued", expires: Date.now() + 180000 });
    return offer;
}

export async function offerUpdate(req, res, lampId, clients, reply) {
    if (!clients.has(lampId)) return reply(res, 409, "Лампа не на связи.");
    const declared = Number(req.headers["content-length"]);
    if (!Number.isInteger(declared) || declared < 288 || declared > maxImage) return reply(res, 400, "Недопустимый размер прошивки.");
    const chunks = [];
    let length = 0;
    for await (const chunk of req) {
        length += chunk.length;
        if (length > declared) return reply(res, 400, "Недопустимый размер прошивки.");
        chunks.push(chunk);
    }
    const image = Buffer.concat(chunks);
    if (length !== declared) return reply(res, 400, "Недопустимый размер прошивки.");
    try {
        const offer = stageUpdate(image, req.headers["x-lamp-signature"], lampId, clients);
        return reply(res, 202, JSON.stringify({ id: offer.id, version: offer.version }), "application/json");
    } catch (error) {
        return reply(res, error.status ?? 400, error.message);
    }
}
