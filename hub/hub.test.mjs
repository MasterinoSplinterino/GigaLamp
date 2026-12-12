import assert from "node:assert/strict";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { createHub, HUB_EFFECTS } from "./server.mjs";

const configDir = mkdtempSync(join(tmpdir(), "lamp-hub-test-"));
let nowMs = 10_000;
const clock = () => nowMs;

async function start(port = 0) {
    const hub = createHub({ port, configDir, clock, leadMs: 100 });
    await new Promise(resolve => hub.server.listen(port, "127.0.0.1", resolve));
    const addr = hub.server.address();
    const base = `http://127.0.0.1:${addr.port}`;
    return { ...hub, base };
}

async function req(base, path, options = {}) {
    const res = await fetch(base + path, options);
    const text = await res.text();
    let json = null;
    try { json = JSON.parse(text); } catch {}
    return { status: res.status, text, json };
}

try {
    let hub = await start();

    // 1. Health & initial status
    const health = await req(hub.base, "/api/health");
    assert.equal(health.status, 200);
    assert.equal(health.json.ok, true);
    assert.equal(health.json.online, 0);

    // 2. Sync two lamps and verify auto-slot assignment
    const syncLamp = (id, ack = "000000000000/0", matrix = "16", fw = "2") =>
        req(hub.base, "/api/lamp/sync", {
            headers: {
                Authorization: "Bearer " + hub.token,
                "X-Lamp-Id": id,
                "X-Lamp-Ack": ack,
                "X-Lamp-Matrix": matrix,
                "X-Lamp-Firmware": fw,
                "X-Lamp-Confirmed": "1",
            },
        });

    const lampA = "aabbcc000001";
    const lampB = "aabbcc000002";
    const firstA = await syncLamp(lampA);
    const firstB = await syncLamp(lampB);
    assert.equal(firstA.status, 200);
    assert.equal(firstB.status, 200);

    let st = await req(hub.base, "/api/status");
    assert.equal(st.json.online, 2);
    assert.equal(st.json.total, 2);
    assert.equal(st.json.lamps[0].id, lampA);
    assert.equal(st.json.lamps[0].slot, 1);
    assert.equal(st.json.lamps[1].id, lampB);
    assert.equal(st.json.lamps[1].slot, 2);

    // 3. Test every effect command including new GyverLamp2 animations
    for (const effect of [...HUB_EFFECTS, "timer 75"]) {
        const cmd = await req(hub.base, "/api/command", {
            method: "POST",
            headers: { "X-Lamp-Panel": "1" },
            body: effect,
        });
        assert.equal(cmd.status, 200, `command ${effect} failed`);
        if (effect === "solid" || effect === "stripe") {
            nowMs += 101;
            const ready = await syncLamp(lampA, undefined, "16", "14");
            assert.equal(ready.json.base.effect, effect);
            const old = await syncLamp(lampB, undefined, "16", "13");
            assert.equal(old.json.base.effect, "off");
            const status = await req(hub.base, "/api/status");
            assert.equal(status.json.effect, effect);
            assert.equal(status.json.lamps.find(l => l.id === lampB).needsColorTestUpdate, true);
        }
    }

    const countdown = await req(hub.base, "/api/command", {
        method: "POST",
        headers: { "X-Lamp-Panel": "1" },
        body: "countdown",
    });
    assert.equal(countdown.status, 200);
    nowMs += 100;
    const countdownStatus = await req(hub.base, "/api/status");
    assert.equal(countdownStatus.json.effect, "countdown");
    assert.equal(countdownStatus.json.remainingMs, 20_000);
    const countdownSync = await syncLamp(lampA);
    assert.equal(countdownSync.json.base.effect, "countdown");
    assert.equal(countdownSync.json.base.durationMs, 20_000);
    nowMs += 20_000;
    const expiredCountdown = await req(hub.base, "/api/status");
    assert.equal(expiredCountdown.json.effect, "interlude");
    assert.equal(expiredCountdown.json.remainingMs, 0);
    const secondCountdown = await syncLamp(lampB);
    assert.equal(secondCountdown.json.base.seed, countdownSync.json.base.seed);
    assert.equal(countdownSync.json.base.interludeSeed >>> 4, expiredCountdown.json.hall.seed);
    assert.equal(secondCountdown.json.base.interludeSeed >>> 4, expiredCountdown.json.hall.seed);
    assert.notEqual(countdownSync.json.base.interludeSeed, secondCountdown.json.base.interludeSeed);

    // Acknowledge latest revision from both lamps
    const syncA2 = await syncLamp(lampA);
    const expectedAck = `${syncA2.json.epoch}/${syncA2.json.revision}`;
    await syncLamp(lampA, expectedAck);
    await syncLamp(lampB, expectedAck);
    st = await req(hub.base, "/api/status");
    assert.equal(st.json.applied, 2);

    // 4. Test slot swap & rename
    const edited = await req(hub.base, `/api/lamps/${lampB}`, {
        method: "POST",
        headers: { "X-Lamp-Panel": "1", "Content-Type": "application/json" },
        body: JSON.stringify({ slot: 1, name: "Сцена левая" }),
    });
    assert.equal(edited.status, 200);
    assert.equal(edited.json.lamps[0].id, lampB);
    assert.equal(edited.json.lamps[0].slot, 1);
    assert.equal(edited.json.lamps[0].name, "Сцена левая");
    assert.equal(edited.json.lamps[1].id, lampA);
    assert.equal(edited.json.lamps[1].slot, 2);

    // 5. A shared clock and shuffle, with a different position for each lamp.
    await req(hub.base, "/api/command", {
        method: "POST",
        headers: { "X-Lamp-Panel": "1" },
        body: "interlude",
    });
    const hallB = await syncLamp(lampB);
    const hallA = await syncLamp(lampA);
    assert.equal(hallB.json.base.effect, "interlude");
    assert.equal(hallA.json.interlude, null);
    assert.equal(hallA.json.base.startMs, hallB.json.base.startMs);
    assert.equal(hallA.json.base.seed >>> 4, hallB.json.base.seed >>> 4);
    assert.equal(hallA.json.base.seed & 15, 1);
    assert.equal(hallB.json.base.seed & 15, 0);
    nowMs += 100;
    const hallStatus = await req(hub.base, "/api/status");
    assert.equal(hallStatus.json.hall.seed, hallA.json.base.seed >>> 4);

    // 6. Per-lamp Find highlight affects only lampA
    const findOn = await req(hub.base, `/api/lamps/${lampA}/find`, {
        method: "POST",
        headers: { "X-Lamp-Panel": "1" },
    });
    assert.equal(findOn.status, 200);
    assert.equal(findOn.json.finding, true);
    const duringFindA = await syncLamp(lampA);
    const duringFindB = await syncLamp(lampB);
    assert.equal(duringFindA.json.base.effect, "siren");
    assert.notEqual(duringFindA.json.epoch, duringFindB.json.epoch);
    assert.equal(duringFindB.json.base.effect, "interlude");

    // Advance past 6s find window -> lampA returns to active show
    nowMs += 6500;
    const afterFindA = await syncLamp(lampA);
    assert.equal(afterFindA.json.base.effect, "interlude");
    assert.deepEqual(afterFindA.json.base, hallA.json.base);
    assert.equal(afterFindA.json.epoch, duringFindB.json.epoch);

    // 7. Brightness & palette persistence + registry persistence across hub restart
    const bri = await req(hub.base, "/api/command", {
        method: "POST",
        headers: { "X-Lamp-Panel": "1" },
        body: "brightness 140",
    });
    assert.equal(bri.status, 200);
    const pal = await req(hub.base, "/api/command", {
        method: "POST",
        headers: { "X-Lamp-Panel": "1" },
        body: "palette #0088ff",
    });
    assert.equal(pal.status, 200);
    assert.equal(pal.json.palette, "#0088ff");
    const syncWithColor = await syncLamp(lampA);
    assert.equal(syncWithColor.json.base.color, "#0088ff");
    const previousBrightnessRevision = syncWithColor.json.revision;
    const individualBrightness = await req(hub.base, `/api/lamps/${lampA}`, {
        method: "POST",
        headers: { "X-Lamp-Panel": "1", "Content-Type": "application/json" },
        body: JSON.stringify({ brightness: 42 }),
    });
    assert.equal(individualBrightness.status, 200);
    assert.equal(individualBrightness.json.lamps.find(lamp => lamp.id === lampA).brightness, 42);
    const brightnessSync = await syncLamp(lampA);
    assert.equal(brightnessSync.json.brightness, 42);
    assert.ok(brightnessSync.json.revision > previousBrightnessRevision);
    assert.equal((await syncLamp(lampB)).json.brightness, 140);
    await req(hub.base, `/api/lamps/${lampA}`, {
        method: "POST",
        headers: { "X-Lamp-Panel": "1", "Content-Type": "application/json" },
        body: JSON.stringify({ brightness: null }),
    });
    assert.equal((await syncLamp(lampA)).json.brightness, 140);

    // Cannot delete online lamp
    const delOnline = await req(hub.base, `/api/lamps/${lampA}`, {
        method: "DELETE",
        headers: { "X-Lamp-Panel": "1" },
    });
    assert.equal(delOnline.status, 409);

    // Restart hub with same configDir
    await new Promise(resolve => hub.server.close(resolve));
    hub = await start();
    st = await req(hub.base, "/api/status");
    assert.equal(st.json.brightness, 140);
    assert.equal(st.json.palette, "#0088ff");
    assert.equal(st.json.total, 2);
    assert.equal(st.json.lamps[0].name, "Сцена левая");
    assert.equal(st.json.lamps[0].slot, 1);

    // Offline lamp can be deleted
    const delOffline = await req(hub.base, `/api/lamps/${lampA}`, {
        method: "DELETE",
        headers: { "X-Lamp-Panel": "1" },
    });
    assert.equal(delOffline.status, 200);
    assert.equal(delOffline.json.total, 1);

    // 8. Preview endpoint serves new GyverLamp2 effects with custom palettes
    for (const eff of ["solid", "stripe", "gradient", "confetti", "particles", "vortex", "lava", "comets", "sparkler", "countdown"]) {
        const pBlue = await fetch(`${hub.base}/preview/frames/${eff}/16?palette=blue`);
        assert.equal(pBlue.status, 200, `preview ${eff} blue failed`);
        const pHex = await fetch(`${hub.base}/preview/frames/${eff}/16?palette=%230072ff`);
        assert.equal(pHex.status, 200, `preview ${eff} hex failed`);
        const buf = await pBlue.arrayBuffer();
        assert.ok(buf.byteLength > 0);
    }

    await new Promise(resolve => hub.server.close(resolve));
    console.log("All hub tests passed!");
} finally {
    rmSync(configDir, { recursive: true, force: true });
}
