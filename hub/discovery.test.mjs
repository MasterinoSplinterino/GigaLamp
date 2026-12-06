import assert from "node:assert/strict";
import { EventEmitter } from "node:events";
import test from "node:test";
import { startHubAdvertisement } from "./discovery.mjs";

function advertisementFor(platform) {
    const calls = [];
    const child = new EventEmitter();
    child.killed = false;
    child.kill = () => { child.killed = true; };
    const advertisement = startHubAdvertisement(8766, {
        platform,
        spawn: (...args) => {
            calls.push(args);
            return child;
        },
    });
    return { advertisement, calls, child };
}

test("macOS hub advertises the lamp service through dns-sd", () => {
    const { advertisement, calls, child } = advertisementFor("darwin");
    assert.deepEqual(calls, [["dns-sd", ["-R", "Lamp v3 Hub", "_lamp-v3._tcp", "local", "8766"], { stdio: "ignore" }]]);
    advertisement.stop();
    assert.equal(child.killed, true);
});

test("Linux hub advertises the lamp service through Avahi", () => {
    const { advertisement, calls, child } = advertisementFor("linux");
    assert.deepEqual(calls, [["avahi-publish", ["-s", "Lamp v3 Hub", "_lamp-v3._tcp", "8766"], { stdio: "ignore" }]]);
    advertisement.stop();
    assert.equal(child.killed, true);
});
