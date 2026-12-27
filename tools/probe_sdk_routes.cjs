// Exercise request construction against an isolated rejecting loopback server.
// A received request proves dispatch only. It does not prove response semantics.
const http = require("node:http");
const fs = require("node:fs");
const path = require("node:path");
const { spawn } = require("node:child_process");
const [consumer, dll, requestsFile] = process.argv.slice(2);
if (!consumer || !dll || !requestsFile) throw new Error("Expected consumer directory, DLL and requests file");
const requests = fs.readFileSync(requestsFile, "utf8").trim().split(/\r?\n/).map(JSON.parse);
function execute(line, port, fixture) {
    return new Promise((resolve, reject) => {
        const args = [dll, requestsFile, String(line), "--host", "127.0.0.1", "--port", port];
        const request = requests[line - 1];
        if (["admin-state", "admin-options"].includes(request.operation)) args.push("--key-env", "HERMIT_ROUTE_FIXTURE_KEY");
        const markers = new Set([...JSON.stringify(request).matchAll(/@file:([a-zA-Z0-9_-]+)/g)].map(m => m[1]));
        for (const marker of markers) args.push("--file", marker + "=" + fixture);
        if (["stream", "websocket", "router-model-events", "stream-resume", "task-events", "gradio", "kc-generation-stream", "transcribe-realtime",
            "video-stream", "video-stream-output", "duplex", "openpi-session"].includes(request.operation)
            || request.body?.stream === true) args.push("--stream");
        const exe = path.join(consumer, "hermit_execute_example" + (process.platform === "win32" ? ".exe" : ""));
        const child = spawn(exe, args, { env: { ...process.env, HERMIT_ROUTE_FIXTURE_KEY: "fixture" }, stdio: ["ignore", "ignore", "pipe"] });
        let diagnostic = "";
        child.stderr.on("data", data => { diagnostic = (diagnostic + data).slice(0, 2000); });
        const timer = setTimeout(() => child.kill(), 15000);
        child.on("error", reject);
        child.on("close", code => { clearTimeout(timer); resolve({ code, diagnostic }); });
    });
}
async function run() {
    const fixtureDir = fs.mkdtempSync(path.join(consumer, "route-probe-"));
    const fixture = path.join(fixtureDir, "input.bin");
    fs.writeFileSync(fixture, Buffer.from("fixture!"));
    const missing = [];
    const expectedRejections = [];
    let next = 1;
    async function worker() {
        let received = 0;
        const server = http.createServer((req, res) => {
            ++received;
            req.resume();
            res.writeHead(400, { "Content-Type": "application/json" });
            res.end('{"error":"fixture"}');
        });
        server.on("upgrade", (req, socket) => {
            ++received;
            socket.end("HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n");
        });
        await new Promise((resolve, reject) => server.once("error", reject).listen(0, "127.0.0.1", resolve));
        try {
            const port = String(server.address().port);
            while (next <= requests.length) {
                const line = next++;
                const before = received;
                const result = await execute(line, port, fixture);
                if (received === before) {
                    const request = requests[line - 1];
                    const record = { line, backend: request.backend, operation: request.operation, action: request.action, ...result };
                    // Cloud usage and balance require HTTPS and a credential. This HTTP fixture supplies neither.
                    if (request.backend === "ollama" && ["usage", "balance"].includes(request.operation) && result.code === 1)
                        expectedRejections.push(record);
                    else missing.push(record);
                }
            }
        } finally { server.close(); }
    }
    try {
        await Promise.all(Array.from({ length: 6 }, worker));
        missing.sort((a, b) => a.line - b.line);
        console.log(JSON.stringify({ total: requests.length, reached: requests.length - missing.length - expectedRejections.length,
            expectedRejections, missing }, null, 2));
        if (missing.length) process.exitCode = 1;
    } catch (error) { console.error(error); process.exitCode = 1; }
    finally { fs.unlinkSync(fixture); fs.rmdirSync(fixtureDir); }
}
run().catch(error => { console.error(error); process.exitCode = 1; });
