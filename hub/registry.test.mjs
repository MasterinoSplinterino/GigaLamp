import assert from "node:assert/strict";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { createRegistry } from "./registry.mjs";

test("per-lamp rotation, mirror, matrix size and brightness are saved and sent to the lamp", () => {
    const dir = mkdtempSync(join(tmpdir(), "lamp-registry-test-"));
    try {
        const registry = createRegistry(dir);
        const id = "1cdbd4f0de00";
        registry.seen(id, { matrix: 16 }, 1000);
        assert.equal(registry.payloadForLamp(id, { interlude: null }, "e", 1000).orientation, 0);
        assert.deepEqual(registry.updateLamp(id, { rotation: 180, mirror: true }).rotation, 180);
        assert.equal(registry.updateLamp(id, { rotation: 45 }).error, "Поворот: 0, 90, 180 или 270°.");
        assert.equal(registry.payloadForLamp(id, { interlude: null }, "e", 1000).orientation, 2 | 4);
        const reloaded = createRegistry(dir);
        const lamp = reloaded.listLamps(1000, "").find(l => l.id === id);
        assert.equal(lamp.rotation, 180);
        assert.equal(lamp.mirror, true);
        assert.equal(reloaded.payloadForLamp(id, { interlude: null }, "e", 1000).matrix, undefined);
        assert.equal(reloaded.updateLamp(id, { matrix: 12 }).error, "Размер матрицы: 8 или 16.");
        reloaded.updateLamp(id, { matrix: 8 });
        assert.equal(reloaded.payloadForLamp(id, { interlude: null }, "e", 1000).matrix, 8);
        assert.equal(createRegistry(dir).listLamps(1000, "").find(l => l.id === id).matrix, 8);
        assert.equal(reloaded.updateLamp(id, { brightness: 0 }).error, "Яркость: от 1 до 255 или null.");
        reloaded.updateLamp(id, { brightness: 90 });
        assert.equal(reloaded.payloadForLamp(id, { interlude: null, brightness: 100 }, "e", 1000).brightness, 90);
        const saved = createRegistry(dir);
        assert.equal(saved.listLamps(1000, "").find(l => l.id === id).brightness, 90);
        assert.equal(saved.payloadForLamp(id, { interlude: null, brightness: 100 }, "e", 1000).brightness, 90);
        saved.updateLamp(id, { brightness: null });
        assert.equal(saved.payloadForLamp(id, { interlude: null, brightness: 100 }, "e", 1000).brightness, 100);
        assert.equal(createRegistry(dir).listLamps(1000, "").find(l => l.id === id).brightness, null);
    } finally {
        rmSync(dir, { recursive: true, force: true });
    }
});
