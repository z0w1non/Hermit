// Exercise request construction against an isolated rejecting loopback server.
// A received request proves dispatch only. It does not prove response semantics.
const http = require("node:http");
const fs = require("node:fs");
const path = require("node:path");
const { isDeepStrictEqual } = require("node:util");
const { spawn } = require("node:child_process");
const [consumer, dll, requestsFile] = process.argv.slice(2);
if (!consumer || !dll || !requestsFile) throw new Error("Expected consumer directory, DLL and requests file");
const requests = fs.readFileSync(requestsFile, "utf8").trim().split(/\r?\n/).map(JSON.parse);
const exampleCount = requests.length;
// Exercise generic request serialization independently of the published GET examples.
for (const backend of new Set(requests.map(request => request.backend))) {
    for (const method of ["GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"]) {
        for (const operation of ["request", "stream"]) {
            if (operation === "stream" && backend === "comfyui") continue;
            const base = { backend, operation, method, path: "/fixture/a%2Fb?cursor=x%20y",
                headers: { "X-Trace": "fixture" } };
            requests.push(method === "POST" ? { ...base, body: { value: [1, "two"] }, content_type: "application/json" } : base);
            if (method === "POST") requests.push({ ...base, data_base64: "AAH/", content_type: "application/octet-stream" });
        }
    }
}
function execute(line, port, fixture, probeRequests) {
    return new Promise((resolve, reject) => {
        const args = [dll, probeRequests, String(line), "--host", "127.0.0.1", "--port", port];
        const request = requests[line - 1];
        if (["admin-state", "admin-options"].includes(request.operation)) args.push("--key-env", "HERMIT_ROUTE_FIXTURE_KEY");
        const markers = new Set([...JSON.stringify(request).matchAll(/@file:([a-zA-Z0-9_-]+)/g)].map(m => m[1]));
        for (const marker of markers) args.push("--file", marker + "=" + fixture);
        if (["stream", "websocket", "router-model-events", "stream-resume", "task-events", "gradio", "kc-generation-stream", "transcribe-realtime",
            "video-stream", "video-stream-output", "duplex", "openpi-session"].includes(request.operation)
            || request.body?.stream === true || ["audio", "sse"].includes(request.body?.stream_format)) args.push("--stream");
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
    const probeRequests = path.join(fixtureDir, "requests.jsonl");
    fs.writeFileSync(fixture, Buffer.from("fixture!"));
    // Route every example to loopback without introducing duplicate JSON keys.
    const localRequests = requests.map(({ host, port, api_key, ...request }) => {
        if (request.backend === "ollama" && ["usage", "balance"].includes(request.operation))
            request.parameters = { ...request.parameters, http_path: `/api/${request.operation}` };
        return JSON.stringify(request);
    });
    fs.writeFileSync(probeRequests, localRequests.join("\n") + "\n");
    const missing = [];
    const unexpectedResults = [];
    let next = 1;
    async function worker() {
        let received = 0;
        let lastRequest;
        const server = http.createServer((req, res) => {
            ++received;
            const chunks = [];
            req.on("data", chunk => chunks.push(chunk));
            req.on("end", () => {
                lastRequest = { method: req.method, target: req.url, upgrade: false,
                    trace: req.headers["x-trace"], contentType: req.headers["content-type"], body: Buffer.concat(chunks) };
                res.writeHead(400, { "Content-Type": "application/json" });
                res.end('{"error":"fixture"}');
            });
        });
        server.on("upgrade", (req, socket) => {
            ++received;
            lastRequest = { method: req.method, target: req.url, upgrade: true };
            socket.end("HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n");
        });
        await new Promise((resolve, reject) => server.once("error", reject).listen(0, "127.0.0.1", resolve));
        try {
            const port = String(server.address().port);
            while (next <= requests.length) {
                const line = next++;
                const before = received;
                const result = await execute(line, port, fixture, probeRequests);
                const request = requests[line - 1];
                if (received !== before && (result.code !== 1 || !result.diagnostic.includes("Hermit status 2, HTTP 400"))) {
                    unexpectedResults.push({ line, backend: request.backend, operation: request.operation, ...result });
                }
                if (received !== before && ["request", "stream", "websocket", "websocket-handshake"].includes(request.operation)) {
                    const upgrade = ["websocket", "websocket-handshake"].includes(request.operation);
                    if (lastRequest.method !== (upgrade ? "GET" : request.method)
                        || lastRequest.target !== request.path || lastRequest.upgrade !== upgrade)
                        unexpectedResults.push({ line, backend: request.backend, operation: request.operation,
                            expected: { method: upgrade ? "GET" : request.method, target: request.path, upgrade }, actual: lastRequest });
                }
                if (received !== before && line > exampleCount) {
                    const bodyMatches = request.body ? (() => {
                        try { return isDeepStrictEqual(JSON.parse(lastRequest.body.toString()), request.body); }
                        catch { return false; }
                    })() : lastRequest.body.equals(Buffer.from(request.data_base64 || "", "base64"));
                    if (!bodyMatches || lastRequest.trace !== "fixture"
                        || (request.content_type && lastRequest.contentType !== request.content_type))
                        unexpectedResults.push({ line, backend: request.backend, operation: request.operation,
                            error: "generic request body or headers mismatch" });
                }
                if (received === before) {
                    const record = { line, backend: request.backend, operation: request.operation, action: request.action, ...result };
                    missing.push(record);
                }
            }
        } finally { server.close(); }
    }
    try {
        await Promise.all(Array.from({ length: 6 }, worker));
        missing.sort((a, b) => a.line - b.line);
        unexpectedResults.sort((a, b) => a.line - b.line);
        console.log(JSON.stringify({ total: requests.length, reached: requests.length - missing.length,
            missing, unexpectedResults }, null, 2));
        if (missing.length || unexpectedResults.length) process.exitCode = 1;
    } catch (error) { console.error(error); process.exitCode = 1; }
    finally { fs.unlinkSync(probeRequests); fs.unlinkSync(fixture); fs.rmdirSync(fixtureDir); }
}
run().catch(error => { console.error(error); process.exitCode = 1; });
