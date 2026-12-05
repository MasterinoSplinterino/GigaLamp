import { execFile } from "node:child_process";
import { mkdir, stat } from "node:fs/promises";
import { fileURLToPath } from "node:url";
import { join } from "node:path";
import { promisify } from "node:util";

const run = promisify(execFile);
const path = relative => fileURLToPath(new URL(relative, import.meta.url));
const src = path("../firmware/Lamp_v3/src/");
const main = path("./preview.cpp");
const sources = [main, join(src, "scenes.cpp"), join(src, "scenes.h")];
const build = path("../firmware/Lamp_v3/build/");
const binary = join(build, "preview-render");
let compiling;

async function buildRenderer() {
    const times = await Promise.all(sources.map(async file => (await stat(file)).mtimeMs));
    const lastBuild = await stat(binary).catch(() => null);
    if (lastBuild && lastBuild.mtimeMs >= Math.max(...times)) return;
    await mkdir(build, { recursive: true });
    await run("c++", ["-std=c++17", "-O2", "-I", src, main, sources[1], "-o", binary]);
}

export async function previewFrames(effect, size, palette = "blue") {
    compiling ??= buildRenderer().finally(() => { compiling = undefined; });
    await compiling;
    const { stdout } = await run(binary, [effect, size, palette], { encoding: "buffer", maxBuffer: 2 * 1024 * 1024 });
    return stdout;
}
