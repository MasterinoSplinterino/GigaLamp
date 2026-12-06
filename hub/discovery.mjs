import { spawn } from "node:child_process";

export function startHubAdvertisement(port, options = {}) {
    const platform = options.platform ?? process.platform;
    const spawnProcess = options.spawn ?? spawn;
    const command = platform === "darwin" ? "dns-sd" : platform === "linux" ? "avahi-publish" : null;
    if (!command) throw new Error("mDNS discovery supports macOS and Linux only");
    const args = platform === "darwin"
        ? ["-R", "Lamp v3 Hub", "_lamp-v3._tcp", "local", String(port)]
        : ["-s", "Lamp v3 Hub", "_lamp-v3._tcp", String(port)];
    const child = spawnProcess(command, args, { stdio: "ignore" });
    let stopped = false;
    child.once("error", error => console.warn("mDNS advertisement unavailable: " + error.message));
    child.once("exit", () => {
        if (!stopped) console.warn("mDNS advertisement stopped");
    });
    return {
        stop() {
            if (stopped) return;
            stopped = true;
            child.kill();
        },
    };
}
