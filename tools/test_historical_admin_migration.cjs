// Exercise migrated historical admin examples against a loopback server.
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const http = require("node:http");
const { execFileSync, spawn } = require("node:child_process");
const { check } = require("../library/validate.cjs");
const [revision, consumer, dll] = process.argv.slice(2);
if (!/^[a-f0-9]{7,40}$/i.test(revision || "") || !consumer || !dll) throw new Error("Expected revision, consumer and DLL");
const historical = execFileSync("git", ["show", revision + ":library/examples/requests.jsonl"], { encoding: "utf8" })
    .trim().split(/\r?\n/).map(JSON.parse).filter(r => r.backend === "koboldcpp" && r.operation === "admin-state");
if (!historical.length) throw new Error("No historical admin examples");
const observed = [];
const server = http.createServer((req, res) => {
    const chunks = [];
    req.on("data", c => chunks.push(c));
    req.on("end", () => {
        const body = Buffer.concat(chunks).toString();
        observed.push({ path: req.url, method: req.method, authorized: req.headers.authorization === "Bearer fixture", body });
        res.writeHead(200, { "Content-Type": "application/json" });
        res.end(JSON.stringify({ success: true }));
    });
});
function run(args) {
    return new Promise((resolve, reject) => {
        const child = spawn(path.join(consumer, "hermit_execute_example" + (process.platform === "win32" ? ".exe" : "")), args,
            { env: { ...process.env, HERMIT_MIGRATION_KEY: "fixture" } });
        const timer = setTimeout(() => child.kill(), 15000);
        child.once("error", reject);
        child.once("close", code => { clearTimeout(timer); resolve(code); });
    });
}
async function main() {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), "hermit-admin-migration-"));
    try {
        await new Promise(resolve => server.listen(0, "127.0.0.1", resolve));
        const port = String(server.address().port);
        for (const old of historical) {
            const request = { ...old, api_key: "fixture" };
            if (check(old) || !check(request)) throw new Error("Unexpected historical authentication contract");
            const file = path.join(dir, "request.jsonl");
            fs.writeFileSync(file, JSON.stringify(request) + "\n");
            const before = observed.length;
            const code = await run([dll, file, "1", "--host", "127.0.0.1", "--port", port]);
            const actual = observed.at(-1);
            const expectedBody = old.body ? JSON.stringify(old.body) : "";
            if (code !== 0 || observed.length !== before + 1 || !actual.authorized || actual.method !== "POST"
                || actual.path !== "/api/admin/" + old.action + "_state" || actual.body !== expectedBody)
                throw new Error("Migrated admin request failed: " + old.action);
        }
        console.log("Historical admin migrations verified: " + historical.length);
    } finally {
        await new Promise(resolve => server.close(resolve));
        fs.rmSync(dir, { recursive: true, force: true });
    }
}
main().catch(error => { console.error(error.message); process.exitCode = 1; });
