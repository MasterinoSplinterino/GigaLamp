import assert from "node:assert/strict";
import { EventEmitter } from "node:events";
import test from "node:test";
import { startBleBridge } from "./ble.mjs";

test("Linux starts the BLE bridge with the active hub configuration", () => {
    const calls = [];
    const child = new EventEmitter();
    child.stderr = new EventEmitter();
    child.kill = () => {};
    const bridge = startBleBridge(8766, "/tmp/lamp-test", {
        platform: "linux",
        script: "/tmp/ble_bridge.py",
        spawn: (...args) => {
            calls.push(args);
            return child;
        },
        log: () => {},
    });
    assert.equal(calls[0][0], "python3");
    assert.deepEqual(calls[0][1], ["/tmp/ble_bridge.py"]);
    assert.equal(calls[0][2].env.LAMP_HUB_PORT, "8766");
    assert.equal(calls[0][2].env.LAMP_HUB_CONFIG, "/tmp/lamp-test");
    bridge.stop();
});

test("macOS does not start the Linux BlueZ bridge", () => {
    let spawned = false;
    startBleBridge(8766, "/tmp/lamp-test", {
        platform: "darwin",
        spawn: () => { spawned = true; },
    });
    assert.equal(spawned, false);
});
