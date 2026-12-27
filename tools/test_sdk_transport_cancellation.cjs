const fs = require("node:fs");
const path = require("node:path");
const http = require("node:http");
const crypto = require("node:crypto");
const { spawn } = require("node:child_process");
const [consumer, dll, file] = process.argv.slice(2);
if (!consumer || !dll || !file) throw new Error("Expected consumer, DLL and requests file");
const requests = fs.readFileSync(file, "utf8").trim().split(/\r?\n/).map(JSON.parse);
const selected = requests.map((request, i) => ({ request, line: i + 1 }))
    .filter(({ request }) => ["stream", "websocket"].includes(request.operation));
let httpRequests = 0, upgrades = 0;
let fault = "";
let timeoutServerFinished = false;
const server = http.createServer((req, res) => {
    ++httpRequests;
    if (fault === "disconnect") {
        res.writeHead(200, { "Content-Type": "text/plain", "Content-Length": "100" });
        res.write("first chunk");
        const timer = setTimeout(() => res.destroy(), 100);
        res.once("close", () => clearTimeout(timer));
        return;
    }
    if (fault === "timeout") {
        res.writeHead(200, { "Content-Type": "text/plain", "Content-Length": "100" });
        res.write("first chunk");
        const timer = setTimeout(() => { timeoutServerFinished = true; res.end("last chunk"); }, 10000);
        res.once("close", () => clearTimeout(timer));
        return;
    }
    res.writeHead(200, { "Content-Type": "text/plain" });
    res.write("first chunk");
    const timer = setTimeout(() => res.end("last chunk"), 100);
    res.once("close", () => clearTimeout(timer));
});
server.on("upgrade", (req, socket) => {
    ++upgrades;
    const accept = crypto.createHash("sha1").update(req.headers["sec-websocket-key"] +
        "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest("base64");
    socket.write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n");
    socket.write(Buffer.concat([Buffer.from([0x81, 4]), Buffer.from("pong")]));
    socket.on("data", () => socket.end(Buffer.from([0x88, 2, 3, 232])));
    socket.on("error", () => {});
});
async function main() {
    await new Promise((resolve, reject) => server.once("error", reject).listen(0, "127.0.0.1", resolve));
    const port = String(server.address().port);
    try {
        for (const { request, line } of selected) {
            for (const cancel of [false, true]) {
                const args = [dll, file, String(line), "--host", "127.0.0.1", "--port", port,
                    cancel ? "--cancel" : "--stream"];
                const executable = path.join(consumer, "hermit_execute_example" + (process.platform === "win32" ? ".exe" : ""));
                const result = await new Promise((resolve, reject) => {
                    const child = spawn(executable, args);
                    let output = "", diagnostic = "";
                    const timer = setTimeout(() => child.kill(), 15000);
                    child.stdout.on("data", data => { output += data; });
                    child.stderr.on("data", data => { diagnostic += data; });
                    child.once("error", reject);
                    child.once("close", code => { clearTimeout(timer); resolve({ code, output, diagnostic }); });
                });
                if (result.code !== 0 || !result.output.includes(request.operation === "stream" ? "first chunk" : "pong"))
                    throw new Error("Transport callback failed " + request.backend + "/" + request.operation + " cancel=" + cancel);
            }
        }
        const sockets = selected.filter(x => x.request.operation === "websocket").length;
        if (upgrades !== sockets * 2 || httpRequests !== (selected.length - sockets) * 2)
            throw new Error("Unexpected transport dispatch count");
        const stream = selected.find(x => x.request.operation === "stream");
        if (!stream) throw new Error("Missing HTTP stream example");
        fault = "disconnect";
        const executable = path.join(consumer, "hermit_execute_example" + (process.platform === "win32" ? ".exe" : ""));
        const disconnected = await new Promise((resolve, reject) => {
            const child = spawn(executable, [dll, file, String(stream.line), "--host", "127.0.0.1", "--port", port, "--stream"]);
            let output = "", diagnostic = "";
            const timer = setTimeout(() => child.kill(), 15000);
            child.stdout.on("data", data => { output += data; });
            child.stderr.on("data", data => { diagnostic += data; });
            child.once("error", reject);
            child.once("close", code => { clearTimeout(timer); resolve({ code, output, diagnostic }); });
        });
        if (disconnected.code !== 1 || !disconnected.output.includes("first chunk")
            || !disconnected.diagnostic.includes("Hermit status 2"))
            throw new Error("Truncated stream must report a backend error after partial output");
        const temporary = fs.mkdtempSync(path.join(consumer, "sdk-timeout-"));
        const timeoutFile = path.join(temporary, "request.jsonl");
        try {
            fs.writeFileSync(timeoutFile, JSON.stringify({ ...stream.request, request_timeout: 1 }) + "\n");
            fault = "timeout";
            const timedOut = await new Promise((resolve, reject) => {
                const child = spawn(executable, [dll, timeoutFile, "1", "--host", "127.0.0.1", "--port", port, "--stream"]);
                let output = "", diagnostic = "";
                const timer = setTimeout(() => child.kill(), 15000);
                child.stdout.on("data", data => { output += data; });
                child.stderr.on("data", data => { diagnostic += data; });
                child.once("error", reject);
                child.once("close", code => { clearTimeout(timer); resolve({ code, output, diagnostic }); });
            });
            if (timedOut.code !== 1 || !timedOut.output.includes("first chunk")
                || !timedOut.diagnostic.includes("Hermit status 2") || timeoutServerFinished)
                throw new Error("Timed out stream must report a backend error after partial output");
        } finally {
            if (fs.existsSync(timeoutFile)) fs.unlinkSync(timeoutFile);
            fs.rmdirSync(temporary);
        }
        console.log("Validated normal and cancelled callbacks for " + selected.length + " transport examples.");
    } finally { server.close(); }
}
main().catch(error => { console.error(error.message); process.exitCode = 1; });
