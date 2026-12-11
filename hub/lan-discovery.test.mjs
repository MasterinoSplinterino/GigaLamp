import assert from "node:assert/strict";
import test from "node:test";
import { checkLamp, scanAddresses } from "./lan-discovery.mjs";

const settings = { ssid: "Gigalamp", password: "test-password" };
const options = {
    address: "192.168.1.93",
    port: 8766,
    token: "a".repeat(32),
    settings,
    localHost: "orangepi3b.local",
    clients: new Map(),
};

function statusResponse(value) {
    return new Response(JSON.stringify(value), { status: 200, headers: { "Content-Type": "application/json" } });
}

test("LAN scan is bounded to a small IPv4 subnet and excludes the hub", () => {
    const addresses = scanAddresses("192.168.1.93", "255.255.255.0");
    assert.equal(addresses.length, 253);
    assert(addresses.includes("192.168.1.1"));
    assert(addresses.includes("192.168.1.254"));
    assert(!addresses.includes("192.168.1.93"));
    assert.deepEqual(scanAddresses("192.168.1.93", "255.255.0.0"), []);
    assert.deepEqual(scanAddresses("invalid", "255.255.255.0"), []);
});

test("unrecognized and pre-discovery lamps are ignored", async () => {
    let calls = 0;
    const fetchImpl = async () => {
        calls++;
        return statusResponse({ effect: "gradient", matrix: 16 });
    };
    assert.equal(await checkLamp("192.168.1.105", { ...options, fetchImpl }), null);
    assert.equal(calls, 1);
});

test("an already synchronized lamp is not joined again", async () => {
    let calls = 0;
    const clients = new Map([["aabbcc000001", { seen: 9000 }]]);
    const fetchImpl = async () => {
        calls++;
        return statusResponse({ lamp: true, id: "aabbcc000001", firmware: "6" });
    };
    const result = await checkLamp("192.168.1.105", { ...options, clients, fetchImpl, now: 10_000 });
    assert.deepEqual(result, { id: "aabbcc000001", address: "192.168.1.105", online: true });
    assert.equal(calls, 1);
});

test("a known offline lamp is left to sync without a forced reboot", async () => {
    let calls = 0;
    const clients = new Map();
    const isLampKnown = id => id === "aabbcc000001";
    const fetchImpl = async () => {
        calls++;
        return statusResponse({ lamp: true, id: "aabbcc000001", firmware: "6" });
    };
    const result = await checkLamp("192.168.1.105", { ...options, clients, isLampKnown, fetchImpl, now: 10_000 });
    assert.deepEqual(result, { id: "aabbcc000001", address: "192.168.1.105", online: false });
    assert.equal(calls, 1);
});

test("a discovered lamp receives current hub settings and Wi-Fi proof", async () => {
    const calls = [];
    const recent = new Map();
    const fetchImpl = async (url, init) => {
        calls.push([url, init]);
        if (url.endsWith("/api/join")) return new Response("Joined", { status: 200 });
        return statusResponse({ lamp: true, id: "aabbcc000002", firmware: "6" });
    };
    const result = await checkLamp("192.168.1.105", { ...options, fetchImpl, recent });
    assert.deepEqual(result, { id: "aabbcc000002", address: "192.168.1.105", joined: true });
    const pending = await checkLamp("192.168.1.105", { ...options, fetchImpl, recent });
    assert.deepEqual(pending, { id: "aabbcc000002", address: "192.168.1.105", joining: true });
    assert.equal(calls.length, 3);
    assert.equal(calls.filter(([url]) => url.endsWith("/api/join")).length, 1);
    assert.equal(calls[1][1].headers["X-Lamp-Wifi-Key"], settings.password);
    assert.deepEqual(JSON.parse(calls[1][1].body), {
        ...settings,
        host: options.address,
        port: options.port,
        token: options.token,
        localHost: options.localHost,
    });
});
