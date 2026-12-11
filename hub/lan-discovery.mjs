import { readFileSync } from "node:fs";
import { hostname, networkInterfaces } from "node:os";
import { join } from "node:path";

function addressNumber(address) {
    const parts = address.split(".").map(Number);
    return parts.length === 4 && parts.every(part => Number.isInteger(part) && part >= 0 && part <= 255)
        ? parts.reduce((value, part) => value * 256 + part, 0) : null;
}

function addressString(value) {
    return [24, 16, 8, 0].map(shift => (value >>> shift) & 255).join(".");
}

export function scanAddresses(address, netmask) {
    const host = addressNumber(address);
    const mask = addressNumber(netmask);
    if (host === null || mask === null) return [];
    const first = (host & mask) >>> 0;
    const last = (first | (~mask >>> 0)) >>> 0;
    if (last - first > 255) return [];
    const addresses = [];
    for (let value = first + 1; value < last; value++) {
        if (value !== host) addresses.push(addressString(value));
    }
    return addresses;
}

async function responseJson(fetchImpl, url, timeoutMs) {
    const response = await fetchImpl(url, { signal: AbortSignal.timeout(timeoutMs) });
    if (!response.ok) return null;
    return response.json();
}

export async function checkLamp(address, options) {
    const { port, token, settings, clients, localHost, fetchImpl = fetch, now = performance.now() } = options;
    const status = await responseJson(fetchImpl, `http://${address}/api/status`, 350);
    if (!status || status.lamp !== true || !/^[a-f0-9]{12}$/.test(status.id ?? "")
        || !/^[1-9][0-9]{0,8}$/.test(status.firmware ?? "")) return null;
    const client = clients.get(status.id);
    const known = client || options.isLampKnown?.(status.id);
    if (known) return { id: status.id, address, online: Boolean(client && now - client.seen < 5000) };
    const recent = options.recent?.get(status.id);
    if (recent && Date.now() - recent < 120_000) return { id: status.id, address, joining: true };
    const body = JSON.stringify({
        ssid: settings.ssid,
        password: settings.password,
        host: options.address,
        port,
        token,
        localHost,
    });
    const response = await fetchImpl(`http://${address}/api/join`, {
        method: "POST",
        headers: {
            "Content-Type": "application/json",
            "X-Lamp-Wifi-Key": settings.password,
        },
        body,
        signal: AbortSignal.timeout(1500),
    });
    if (response.ok) options.recent?.set(status.id, Date.now());
    return { id: status.id, address, joined: response.ok };
}

export async function scanLan(options) {
    const addresses = scanAddresses(options.address, options.netmask);
    const found = [];
    let next = 0;
    async function worker() {
        while (next < addresses.length) {
            const address = addresses[next++];
            try {
                const result = await checkLamp(address, options);
                if (result) found.push(result);
            } catch {}
        }
    }
    await Promise.all(Array.from({ length: Math.min(24, addresses.length) }, worker));
    return found;
}

export function startLanDiscovery(options) {
    const { port, token, configDir, address, fetchImpl = fetch, intervalMs = 20_000 } = options;
    let settings;
    try {
        settings = JSON.parse(readFileSync(join(configDir, "onboarding.json"), "utf8"));
    } catch {
        return { stop() {} };
    }
    if (typeof settings?.ssid !== "string" || typeof settings?.password !== "string") return { stop() {} };
    const iface = Object.values(options.interfaces ?? networkInterfaces()).flat()
        .find(item => item?.family === "IPv4" && !item.internal && item.address === address);
    if (!iface || !scanAddresses(address, iface.netmask).length) return { stop() {} };
    const localHostname = hostname();
    const localHost = /^[a-z0-9-]{1,63}$/i.test(localHostname) ? localHostname + ".local" : undefined;
    const recent = new Map();
    let stopped = false;
    let running = false;
    let timer;
    async function tick() {
        if (stopped) return;
        if (!running) {
            running = true;
            try {
                const found = await scanLan({
                    port, token, settings, address, netmask: iface.netmask, localHost,
                    clients: options.clients, isLampKnown: options.isLampKnown, fetchImpl, recent,
                });
                for (const lamp of found.filter(item => item.joined)) {
                    console.log(`Lamp ${lamp.id} joined through LAN discovery`);
                }
            } finally {
                running = false;
            }
        }
        if (!stopped) {
            timer = setTimeout(tick, intervalMs);
            timer.unref();
        }
    }
    timer = setTimeout(tick, 2000);
    timer.unref();
    return {
        stop() {
            stopped = true;
            clearTimeout(timer);
        },
    };
}
