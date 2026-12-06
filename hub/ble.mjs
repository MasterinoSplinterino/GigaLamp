import { spawn } from "node:child_process";
import { fileURLToPath } from "node:url";

export function startBleBridge(port, configDir, options = {}) {
    const platform = options.platform ?? process.platform;
    const spawnProcess = options.spawn ?? spawn;
    const log = options.log ?? (message => console.warn(message));
    if (platform !== "linux" || process.env.LAMP_HUB_BLE === "0") return { stop() {} };
    const script = options.script ?? fileURLToPath(new URL("./ble_bridge.py", import.meta.url));
    let stopped = false;
    let child;
    let restartTimer;

    function launch() {
        child = spawnProcess("python3", [script], {
            env: { ...process.env, LAMP_HUB_PORT: String(port), LAMP_HUB_CONFIG: configDir },
            stdio: ["ignore", "ignore", "pipe"],
        });
        child.stderr.on("data", chunk => log(chunk.toString().trim()));
        child.once("error", error => log("Bluetooth bridge unavailable: " + error.message));
        child.once("close", () => {
            if (!stopped) restartTimer = setTimeout(launch, options.restartMs ?? 2000);
        });
    }

    launch();
    return {
        stop() {
            stopped = true;
            clearTimeout(restartTimer);
            child?.kill();
        },
    };
}
