import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { mkdtempSync, readFileSync, rmSync } from "node:fs";
import { createServer } from "node:http";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { checkFirmwareRelease, checkHubUpdate, fetchFirmwareRelease, syncFirmwareUpdates } from "./github-updates.mjs";
import { downloadImage, imageVersion, onLampSync, updateList } from "./updates.mjs";

const clients = new Map([
    ["aabbcc000001", { firmware: "3", confirmed: true }],
    ["aabbcc000002", { firmware: "4", confirmed: true }],
    ["aabbcc000003", { firmware: "3", confirmed: false }],
]);
const release = { image: Buffer.from([1]), signature: "aa", version: "4", tag: "lamp-v4" };
const offered = [];
const selected = await checkFirmwareRelease({
    clients,
    loadRelease: async () => release,
    stage(image, signature, id, receivedClients) {
        assert.equal(image, release.image);
        assert.equal(signature, release.signature);
        assert.equal(receivedClients, clients);
        offered.push(id);
        return { id: "1234567890abcdef", version: "4" };
    },
});
assert.deepEqual(offered, ["aabbcc000001"]);
assert.deepEqual(selected, { version: "4", tag: "lamp-v4", offered });

function gitRunner({ dirty = "", current = "aaa", target = "bbb" } = {}) {
    const calls = [];
    return {
        calls,
        async run(command, args) {
            calls.push(args);
            assert.equal(command, "git");
            const operation = args[2];
            if (operation === "status") return { stdout: dirty };
            if (operation === "rev-parse") return { stdout: (args[3] === "HEAD" ? current : target) + "\n" };
            return { stdout: "" };
        },
    };
}

const updatedGit = gitRunner();
const updated = await checkHubUpdate({ repoDir: "/tmp/lamp", run: updatedGit.run });
assert.deepEqual(updated, { updated: true, current: "aaa", target: "bbb" });
assert.ok(updatedGit.calls.some(args => args[2] === "fetch"));
assert.ok(updatedGit.calls.some(args => args[2] === "merge" && args[3] === "--ff-only"));

const currentGit = gitRunner({ current: "bbb" });
assert.equal((await checkHubUpdate({ repoDir: "/tmp/lamp", run: currentGit.run })).updated, false);
assert.ok(!currentGit.calls.some(args => args[2] === "merge"));

const dirtyGit = gitRunner({ dirty: " M hub/server.mjs\n" });
await assert.rejects(checkHubUpdate({ repoDir: "/tmp/lamp", run: dirtyGit.run }), /локальные изменения/);
assert.ok(!dirtyGit.calls.some(args => args[2] === "fetch"));

if (process.env.LAMP_TEST_IMAGE) {
    const image = readFileSync(process.env.LAMP_TEST_IMAGE);
    const signature = readFileSync(process.env.LAMP_TEST_IMAGE + ".sig", "utf8").trim();
    const version = imageVersion(image);
    const manifest = {
        project: "lamp_v3",
        version,
        image: "firmware.bin",
        sha256: createHash("sha256").update(image).digest("hex"),
        signature,
    };
    let base;
    let imageRequests = 0;
    const server = createServer((req, res) => {
        if (req.url === "/repos/test/private/releases/latest") {
            assert.equal(req.headers.accept, "application/vnd.github+json");
            res.setHeader("Content-Type", "application/json");
            res.end(JSON.stringify({
                tag_name: "lamp-v" + version,
                assets: [
                    { name: "lamp-release.json", url: base + "/manifest" },
                    { name: "firmware.bin", url: base + "/image" },
                ],
            }));
        } else if (req.url === "/manifest") {
            assert.equal(req.headers.accept, "application/octet-stream");
            res.end(JSON.stringify(manifest));
        } else if (req.url === "/image") {
            assert.equal(req.headers.accept, "application/octet-stream");
            imageRequests++;
            res.end(image);
        } else {
            res.statusCode = 404;
            res.end();
        }
    });
    await new Promise(resolve => server.listen(0, "127.0.0.1", resolve));
    base = "http://127.0.0.1:" + server.address().port;
    try {
        const id = "aabbcc0000ff";
        const previous = String(Number(version) - 1);
        const online = new Map([[id, { firmware: previous, confirmed: true }]]);
        const loaded = await fetchFirmwareRelease({ repo: "test/private", baseUrl: base });
        assert.equal(loaded.version, version);
        assert.ok(loaded.image.equals(image));
        const result = await checkFirmwareRelease({ repo: "test/private", baseUrl: base, clients: online });
        assert.deepEqual(result.offered, [id]);
        assert.equal(imageRequests, 1);
        const offer = onLampSync(id, previous, true);
        assert.equal(offer.version, version);
        assert.ok(downloadImage(id, offer.id).equals(image));
        assert.equal(downloadImage(id, offer.id), undefined);
        onLampSync(id, version, true, offer.id, "idle");
        assert.equal(updateList(online)[0].state, "installed");
    } finally {
        await new Promise(resolve => server.close(resolve));
    }
}

if (process.env.LAMP_TEST_RELEASE_DIR) {
    const configDir = mkdtempSync(join(tmpdir(), "lamp-usb-test-"));
    const releaseDir = process.env.LAMP_TEST_RELEASE_DIR;
    const files = ["lamp-release.json", "firmware.bin"];
    const manifest = JSON.parse(readFileSync(join(releaseDir, "lamp-release.json"), "utf8"));
    const tag = "lamp-v" + manifest.version;
    const usbFiles = ["lamp-usb.json", "lamp-usb.json.sig", "bootloader.bin", "partitions.bin", "ota_data_initial.bin"];
    const id = "aabbcc0000ab";
    const older = String(Number(manifest.version) - 1);
    const options = {
        repo: "test/usb",
        baseUrl: "https://local.invalid",
        configDir,
        clients: new Map([[id, { firmware: older, confirmed: true }]]),
        async fetchImpl(url) {
            const name = url.split("/").at(-1);
            if (name === "latest") {
                return Response.json({ tag_name: tag, assets: files.map(file => ({
                    name: file, url: "https://local.invalid/" + file,
                })) });
            }
            assert.ok(files.includes(name));
            const bytes = readFileSync(join(releaseDir, name));
            if (name === "lamp-usb.json.sig" && badSignature) return new Response("deadbeef");
            return new Response(bytes);
        },
    };
    const state = () => JSON.parse(readFileSync(join(configDir, "usb-firmware-release.json"), "utf8"));
    let badSignature = true;
    try {
        await syncFirmwareUpdates(options);
        assert.deepEqual(state(), { version: manifest.version, directory: null });
        assert.equal(onLampSync(id, older, true).version, manifest.version, "Missing USB assets must not block OTA");
        options.clients.clear();
        files.push(...usbFiles);
        await syncFirmwareUpdates(options);
        assert.equal(state().directory, null, "Reject USB package with an invalid signature");
        badSignature = false;
        await syncFirmwareUpdates(options);
        const ready = state();
        assert.ok(ready.directory, "Accept USB assets added to the same tag with zero lamps online");
        const directory = join(configDir, "usb-releases", ready.directory);
        for (const name of ["firmware.bin", ...usbFiles.slice(2)]) {
            assert.deepEqual(readFileSync(join(directory, name)), readFileSync(join(releaseDir, name)));
        }
        await syncFirmwareUpdates(options);
        assert.deepEqual(state(), ready, "Keep the existing package if files are intact");
    } finally {
        rmSync(configDir, { recursive: true, force: true });
    }
}

console.log("All GitHub update tests passed!");
