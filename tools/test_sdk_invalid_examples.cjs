const fs = require("node:fs");
const path = require("node:path");
const { spawnSync } = require("node:child_process");
const [consumer, dll, file] = process.argv.slice(2);
if (!consumer || !dll || !file) throw new Error("Expected consumer, DLL and invalid requests file");
const exe = path.join(consumer, "hermit_execute_example" + (process.platform === "win32" ? ".exe" : ""));
const lines = fs.readFileSync(file, "utf8").trim().split(/\r?\n/);
for (let i = 0; i < lines.length; ++i) {
    const result = spawnSync(exe, [dll, file, String(i + 1)], { timeout: 15000, encoding: "utf8" });
    if (result.error || result.status !== 1 || !/Hermit status 1, HTTP 0/.test(result.stderr) || result.stdout)
        throw new Error("Invalid request was not rejected before transport at line " + (i + 1));
}
console.log("SDK rejected " + lines.length + " invalid requests before transport.");
