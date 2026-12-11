import assert from "node:assert/strict";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import test from "node:test";
import { createHub } from "./server.mjs";

test("version 6 lamp can renew an old hub token with the Wi-Fi key", async () => {
    const configDir = mkdtempSync(join(tmpdir(), "lamp-token-renewal-"));
    try {
        writeFileSync(join(configDir, "onboarding.json"), JSON.stringify({ ssid: "Gigalamp", password: "test-password" }));
        const hub = createHub({ port: 0, configDir });
        await new Promise(resolve => hub.server.listen(0, "127.0.0.1", resolve));
        const base = `http://127.0.0.1:${hub.server.address().port}/api/lamp/sync`;
        const headers = {
            Authorization: "Bearer " + "f".repeat(32),
            "X-Lamp-Id": "aabbcc000003",
            "X-Lamp-Firmware": "6",
            "X-Lamp-Confirmed": "1",
            "X-Lamp-Wifi-Key": "test-password",
        };
        try {
            const wrongKey = await fetch(base, { headers: { ...headers, "X-Lamp-Wifi-Key": "wrong" } });
            assert.equal(wrongKey.status, 401);
            const oldFirmware = await fetch(base, { headers: { ...headers, "X-Lamp-Firmware": "5" } });
            assert.equal(oldFirmware.status, 401);
            const renewed = await fetch(base, { headers });
            assert.equal(renewed.status, 200);
            const payload = await renewed.json();
            assert.equal(payload.hubToken, hub.token);
            const next = await fetch(base, {
                headers: { ...headers, Authorization: "Bearer " + payload.hubToken, "X-Lamp-Wifi-Key": "" },
            });
            assert.equal(next.status, 200);
            assert.equal((await next.json()).hubToken, undefined);
        } finally {
            await new Promise(resolve => hub.server.close(resolve));
        }
    } finally {
        rmSync(configDir, { recursive: true, force: true });
    }
});
