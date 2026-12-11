import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFileSync } from "node:fs";
import { createServer } from "node:http";
import { checkFirmwareRelease, checkHubUpdate, fetchFirmwareRelease } from "./github-updates.mjs";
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
            assert.equal(req.headers.accept, "application/vnd.github+json");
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

console.log("All GitHub update tests passed!");
