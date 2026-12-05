import { randomBytes } from "node:crypto";
import { existsSync, readFileSync, renameSync, writeFileSync } from "node:fs";
import { join } from "node:path";

const ONLINE_TIMEOUT_MS = 5000;
const FIND_DURATION_MS = 6000;
const WAVE_STEP_MS = 280;

function writeJsonAtomic(file, value) {
    const tmp = `${file}.tmp.${process.pid}.${randomBytes(4).toString("hex")}`;
    writeFileSync(tmp, JSON.stringify(value, null, 2) + "\n", { mode: 0o600 });
    renameSync(tmp, file);
}

function readJson(file, fallback) {
    if (!existsSync(file)) return fallback;
    try {
        return JSON.parse(readFileSync(file, "utf8"));
    } catch {
        return fallback;
    }
}

export function createRegistry(configDir) {
    const lampsFile = join(configDir, "lamps.json");
    const stateFile = join(configDir, "hub-state.json");
    const records = new Map();
    const live = new Map();
    const finds = new Map();

    const savedLamps = readJson(lampsFile, {});
    if (savedLamps && typeof savedLamps === "object") {
        for (const [id, entry] of Object.entries(savedLamps)) {
            if (!/^[a-f0-9]{12}$/.test(id)) continue;
            const slot = Number.isInteger(entry?.slot) && entry.slot >= 1 && entry.slot <= 99 ? entry.slot : null;
            const name = typeof entry?.name === "string" && entry.name.trim() ? entry.name.trim().slice(0, 32) : null;
            if (slot && name) records.set(id, { slot, name });
        }
    }

    const savedState = readJson(stateFile, {});
    const initialBrightness = Number.isInteger(savedState?.brightness)
        && savedState.brightness >= 1 && savedState.brightness <= 255
        ? savedState.brightness : 64;
    const validPalette = value => typeof value === "string"
        && (/^(?:blue|cyan|violet|sunset|gold|red|emerald|rainbow)$/.test(value) || /^#[0-9a-f]{6}$/.test(value));
    const initialPalette = validPalette(savedState?.palette) ? savedState.palette : "blue";
    let stateCache = { brightness: initialBrightness, palette: initialPalette };

    function persistLamps() {
        const out = {};
        for (const [id, entry] of records) out[id] = entry;
        writeJsonAtomic(lampsFile, out);
    }

    function saveBrightness(brightness) {
        stateCache = { ...stateCache, brightness };
        writeJsonAtomic(stateFile, stateCache);
    }

    function savePalette(palette) {
        stateCache = { ...stateCache, palette };
        writeJsonAtomic(stateFile, stateCache);
    }

    function nextFreeSlot() {
        const used = new Set([...records.values()].map(r => r.slot));
        for (let s = 1; s <= 99; s++) {
            if (!used.has(s)) return s;
        }
        return records.size + 1;
    }

    function defaultName(slot) {
        return "Лампа " + String(slot).padStart(2, "0");
    }

    function prune(now) {
        for (const [id, state] of live) {
            if (now - state.seen > ONLINE_TIMEOUT_MS) live.delete(id);
        }
        for (const [id, activeFind] of finds) {
            if (now >= activeFind.until) finds.delete(id);
        }
    }

    function seen(id, info, now) {
        if (!records.has(id)) {
            const slot = nextFreeSlot();
            records.set(id, { slot, name: defaultName(slot) });
            persistLamps();
        }
        live.set(id, { ...info, seen: now });
    }

    function updateLamp(id, patch) {
        const existing = records.get(id);
        if (!existing) return null;
        let { slot, name } = existing;
        if (patch.name !== undefined) {
            if (typeof patch.name !== "string") return { error: "Некорректное имя лампы." };
            const cleaned = patch.name.replace(/[\u0000-\u001f]/g, "").trim();
            if (!cleaned || cleaned.length > 32) return { error: "Имя лампы: от 1 до 32 символов." };
            name = cleaned;
        }
        if (patch.slot !== undefined) {
            const nextSlot = Number(patch.slot);
            if (!Number.isInteger(nextSlot) || nextSlot < 1 || nextSlot > 10) {
                return { error: "Номер позиции: от 1 до 10." };
            }
            if (nextSlot !== slot) {
                for (const [otherId, other] of records) {
                    if (otherId !== id && other.slot === nextSlot) {
                        other.slot = slot;
                        if (other.name === defaultName(nextSlot)) other.name = defaultName(slot);
                        break;
                    }
                }
                if (name === defaultName(slot) && patch.name === undefined) name = defaultName(nextSlot);
                slot = nextSlot;
            }
        }
        records.set(id, { slot, name });
        persistLamps();
        return { id, slot, name };
    }

    function removeLamp(id, now) {
        prune(now);
        if (!records.has(id)) return { status: 404, error: "Лампа не найдена." };
        if (live.has(id)) return { status: 409, error: "Нельзя удалить лампу, пока она на связи." };
        records.delete(id);
        finds.delete(id);
        persistLamps();
        return { status: 200 };
    }

    function toggleFind(id, now) {
        prune(now);
        if (!live.has(id)) return { status: 409, error: "Лампа не на связи." };
        if (finds.has(id)) {
            finds.delete(id);
            return { status: 200, finding: false };
        }
        finds.set(id, {
            epoch: randomBytes(6).toString("hex"),
            startMs: now + 80,
            until: now + FIND_DURATION_MS,
        });
        return { status: 200, finding: true, durationMs: FIND_DURATION_MS };
    }

    function onlineSortedIds(now) {
        prune(now);
        return [...live.keys()].sort((a, b) => {
            const sa = records.get(a)?.slot ?? 999;
            const sb = records.get(b)?.slot ?? 999;
            return sa - sb || a.localeCompare(b);
        });
    }

    function payloadForLamp(id, desired, epoch, now, update) {
        prune(now);
        const activeFind = finds.get(id);
        if (activeFind && now < activeFind.until) {
            return {
                revision: 1,
                applyAtMs: activeFind.startMs,
                base: { effect: "siren", startMs: activeFind.startMs, durationMs: FIND_DURATION_MS, seed: 1 },
                interlude: null,
                brightness: Math.max(desired.brightness, 160),
                epoch: activeFind.epoch,
                hubNowMs: now,
                update,
            };
        }

        let interlude = desired.interlude;
        if (interlude) {
            const ordered = onlineSortedIds(now);
            if (ordered.length > 1) {
                const rank = Math.max(0, ordered.indexOf(id));
                const slot = records.get(id)?.slot ?? (rank + 1);
                interlude = {
                    ...interlude,
                    startMs: interlude.startMs + rank * WAVE_STEP_MS,
                    seed: (interlude.seed + slot * 97) >>> 0,
                };
            }
        }

        return { ...desired, interlude, epoch, hubNowMs: now, update };
    }

    function listLamps(now, expectedAck, updatesList = []) {
        prune(now);
        const updateById = new Map(updatesList.map(item => [item.id, item]));
        const ids = new Set([...records.keys(), ...live.keys()]);
        return [...ids]
            .map(id => {
                const meta = records.get(id) ?? { slot: 99, name: id };
                const client = live.get(id);
                const upd = updateById.get(id);
                const finding = finds.has(id);
                return {
                    id,
                    slot: meta.slot,
                    name: meta.name,
                    online: !!client,
                    applied: !!client && (finding || client.ack === expectedAck),
                    matrix: client?.matrix ?? 16,
                    firmware: client?.firmware ?? upd?.firmware ?? null,
                    confirmed: client?.confirmed ?? upd?.confirmed ?? false,
                    finding,
                    updateState: upd?.state ?? "idle",
                    targetFirmware: upd?.target ?? null,
                };
            })
            .sort((a, b) => a.slot - b.slot || a.id.localeCompare(b.id));
    }

    return {
        clients: live,
        initialBrightness,
        initialPalette,
        saveBrightness,
        savePalette,
        prune,
        seen,
        updateLamp,
        removeLamp,
        toggleFind,
        payloadForLamp,
        listLamps,
    };
}
