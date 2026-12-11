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
            const rotation = [0, 90, 180, 270].includes(entry?.rotation) ? entry.rotation : 0;
            const mirror = entry?.mirror === true;
            const matrix = entry?.matrix === 8 || entry?.matrix === 16 ? entry.matrix : null;
            const brightness = Number.isInteger(entry?.brightness) && entry.brightness >= 1 && entry.brightness <= 255
                ? entry.brightness : null;
            if (slot && name) records.set(id, { slot, name, rotation, mirror, matrix, brightness });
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
            records.set(id, { slot, name: defaultName(slot), rotation: 0, mirror: false, matrix: null, brightness: null });
            persistLamps();
        }
        live.set(id, { ...info, seen: now });
    }

    function updateLamp(id, patch) {
        const existing = records.get(id);
        if (!existing) return null;
        let { slot, name, rotation = 0, mirror = false, matrix = null, brightness = null } = existing;
        if (patch.brightness !== undefined) {
            if (patch.brightness !== null && (!Number.isInteger(patch.brightness)
                || patch.brightness < 1 || patch.brightness > 255)) return { error: "Яркость: от 1 до 255 или null." };
            brightness = patch.brightness;
        }
        if (patch.matrix !== undefined) {
            if (patch.matrix !== 8 && patch.matrix !== 16) return { error: "Размер матрицы: 8 или 16." };
            matrix = patch.matrix;
        }
        if (patch.rotation !== undefined) {
            if (![0, 90, 180, 270].includes(patch.rotation)) return { error: "Поворот: 0, 90, 180 или 270°." };
            rotation = patch.rotation;
        }
        if (patch.mirror !== undefined) {
            if (typeof patch.mirror !== "boolean") return { error: "Некорректное отражение." };
            mirror = patch.mirror;
        }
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
        records.set(id, { slot, name, rotation, mirror, matrix, brightness });
        persistLamps();
        return { id, slot, name, rotation, mirror, matrix, brightness };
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

    function orientationOf(id) {
        const meta = records.get(id);
        return ((meta?.rotation ?? 0) / 90) | (meta?.mirror ? 4 : 0);
    }

    function payloadForLamp(id, desired, epoch, now, update) {
        prune(now);
        const orientation = orientationOf(id);
        const matrixSetting = records.get(id)?.matrix ?? undefined;
        const brightness = records.get(id)?.brightness ?? desired.brightness;
        const activeFind = finds.get(id);
        if (activeFind && now < activeFind.until) {
            return {
                revision: 1,
                applyAtMs: activeFind.startMs,
                base: { effect: "siren", startMs: activeFind.startMs, durationMs: FIND_DURATION_MS, seed: 1 },
                interlude: null,
                brightness: Math.max(brightness, 160),
                epoch: activeFind.epoch,
                hubNowMs: now,
                orientation,
                matrix: matrixSetting,
                update,
            };
        }

        // Interlude flashes travel across the hall as a wave: each lamp starts a step later in slot order.
        const wave = scene => {
            const ordered = onlineSortedIds(now);
            if (!scene || ordered.length < 2) return scene;
            const rank = Math.max(0, ordered.indexOf(id));
            const slot = records.get(id)?.slot ?? (rank + 1);
            return { ...scene, startMs: scene.startMs + rank * WAVE_STEP_MS, seed: (scene.seed + slot * 97) >>> 0 };
        };
        const base = desired.base?.effect === "interlude" ? wave(desired.base) : desired.base;
        const interlude = wave(desired.interlude);

        return { ...desired, base, interlude, brightness, epoch, hubNowMs: now, orientation, matrix: matrixSetting, update };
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
                    rotation: meta.rotation ?? 0,
                    mirror: meta.mirror ?? false,
                    online: !!client,
                    applied: !!client && (finding || client.ack === expectedAck),
                    matrix: client?.matrix ?? meta.matrix ?? 16,
                    brightness: meta.brightness ?? null,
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
        has: id => records.has(id),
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
