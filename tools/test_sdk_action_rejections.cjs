// Verify that unknown management actions are rejected before any HTTP request.
const fs = require("node:fs/promises");
const path = require("node:path");
const http = require("node:http");
const { once } = require("node:events");
const { execFile } = require("node:child_process");
const { promisify } = require("node:util");
const execute = promisify(execFile);
const [consumer, dll, data, parent] = process.argv.slice(2);
if (!consumer || !dll || !data || !parent) throw new Error("Expected installed SDK paths");

async function main() {
    const routes = JSON.parse(await fs.readFile(path.join(data, "contracts/index.json"), "utf8")).routes;
    const examples = (await fs.readFile(path.join(data, "examples/requests.jsonl"), "utf8")).trim()
        .split(/\r?\n/).map(JSON.parse);
    const cases = [];
    for (const route of routes.filter(route => route.actions.length)) {
        const example = examples.find(item => item.backend === route.backend && item.operation === route.operation);
        if (!example) throw new Error("Missing example " + route.backend + "/" + route.operation);
        cases.push({ ...example, action: "__unknown_action__" });
    }
    const directory = await fs.mkdtemp(path.join(parent, "sdk-actions-"));
    let requests = 0;
    const server = http.createServer((_, response) => { ++requests; response.writeHead(400); response.end(); });
    server.listen(0, "127.0.0.1");
    await once(server, "listening");
    try {
        const file = path.join(directory, "invalid.jsonl");
        await fs.writeFile(file, cases.map(item => JSON.stringify(item)).join("\n") + "\n");
        const exe = path.join(consumer, "hermit_execute_example" + (process.platform === "win32" ? ".exe" : ""));
        for (const [index, item] of cases.entries()) {
            let failure;
            try {
                await execute(exe, [dll, file, String(index + 1), "--host", "127.0.0.1",
                    "--port", String(server.address().port)], { timeout: 15000, windowsHide: true });
            } catch (error) { failure = error; }
            if (!failure || failure.code !== 1 || !/Hermit status 1, HTTP 0/.test(failure.stderr) || requests)
                throw new Error("Unknown action was not rejected locally: " + item.backend + "/" + item.operation);
        }
        console.log("SDK rejected unknown actions for " + cases.length + " operation/backend pairs.");
    } finally {
        await new Promise(resolve => server.close(resolve));
        await fs.rm(directory, { recursive: true, force: true });
    }
}
main().catch(error => { console.error(error.message); process.exitCode = 1; });
