const http = require("node:http");
const crypto = require("node:crypto");
const path = require("node:path");
const fs = require("node:fs");
const { spawn } = require("node:child_process");
const [consumer, dll, requestsFile] = process.argv.slice(2);
if (!consumer || !dll || !requestsFile) throw new Error("Expected consumer directory, DLL and requests file");
const requests = fs.readFileSync(requestsFile, "utf8").trim().split(/\r?\n/).map(JSON.parse);
let sawAuth = false;
let sawAudio = false;
let expectedAudio;
const server = http.createServer((req, res) => {
    const chunks = [];
    req.on("data", data => chunks.push(data));
    req.on("end", () => {
        const body = Buffer.concat(chunks).toString();
        let result;
        switch (req.url) {
        case "/api/tags":
            if (req.headers.authorization === "Bearer example-test-key") sawAuth = true;
            result = { models: [] }; break;
        case "/api/generate": {
            const input = JSON.parse(body);
            if (input.stream) {
                res.writeHead(200, { "Content-Type": "application/x-ndjson" });
                res.end('{"model":"m","created_at":"now","response":"hello","done":true}\n');
                return;
            }
            result = { model: "m", created_at: "now", response: "hello", done: true }; break;
        }
        case "/api/chat": result = { model: "m", created_at: "now", message: { role: "assistant", content: "hello" }, done: true }; break;
        case "/api/embed": result = { model: "m", embeddings: [[1, 2]] }; break;
        case "/v1/audio/transcriptions":
            sawAudio = req.headers["content-type"]?.startsWith("multipart/form-data;")
                && expectedAudio && Buffer.concat(chunks).includes(expectedAudio);
            result = { text: "hello" }; break;
        case "/tokenize": result = { tokens: [1, 2] }; break;
        case "/detokenize": result = { content: "hello" }; break;
        case "/sdapi/v1/txt2img": result = { images: ["YQBi"] }; break;
        case "/system_stats": result = { system: {}, devices: [] }; break;
        default: res.writeHead(404); res.end(); return;
        }
        res.writeHead(200, { "Content-Type": "application/json" });
        res.end(JSON.stringify(result));
    });
});
server.on("upgrade", (req, socket) => {
    const accept = crypto.createHash("sha1").update(req.headers["sec-websocket-key"] +
        "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest("base64");
    socket.write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n");
    socket.write(Buffer.concat([Buffer.from([0x81, 4]), Buffer.from("pong")]));
    socket.on("data", () => socket.end(Buffer.from([0x88, 2, 0x03, 0xe8])));
    socket.on("error", () => {});
});
function run(executable, args, expected, outputFile, expectedDiagnostic) {
    return new Promise((resolve, reject) => {
        const child = spawn(path.join(consumer, executable + (process.platform === "win32" ? ".exe" : "")), args);
        let stdout = "", stderr = "";
        child.stdout.on("data", data => stdout += data.toString());
        child.stderr.on("data", data => stderr += data.toString());
        const timer = setTimeout(() => { child.kill(); }, 20000);
        child.on("error", reject);
        child.on("close", code => {
            clearTimeout(timer);
            if (expectedDiagnostic && (stderr.includes("secret-fixture") || !stderr.includes(expectedDiagnostic)))
                reject(new Error("Unexpected diagnostic"));
            else if (code !== expected) reject(new Error(executable + " exit " + code));
            else resolve(outputFile ? fs.readFileSync(outputFile) : Buffer.from(stdout));
        });
    });
}
server.listen(0, "127.0.0.1", async () => {
    const port = String(server.address().port);
    const temp = fs.mkdtempSync(path.join(consumer, "sdk-example-"));
    const output = path.join(temp, "output.bin");
    const audio = path.join(temp, "audio.wav");
    const wav = Buffer.alloc(46);
    wav.write("RIFF", 0); wav.writeUInt32LE(38, 4); wav.write("WAVEfmt ", 8);
    wav.writeUInt32LE(16, 16); wav.writeUInt16LE(1, 20); wav.writeUInt16LE(1, 22);
    wav.writeUInt32LE(16000, 24); wav.writeUInt32LE(32000, 28); wav.writeUInt16LE(2, 32);
    wav.writeUInt16LE(16, 34); wav.write("data", 36); wav.writeUInt32LE(2, 40);
    expectedAudio = wav;
    fs.writeFileSync(audio, wav);
    try {
        const line = (backend, operation) => {
            const index = requests.findIndex(r => r.backend === backend && r.operation === operation);
            if (index < 0) throw new Error("Missing fixture " + backend + "/" + operation);
            return String(index + 1);
        };
        const base = [dll, requestsFile];
        const options = ["--host", "127.0.0.1", "--port", port];
        const c = await run("hermit_c_example", [dll, JSON.stringify({
            backend: "ollama", operation: "models", host: "127.0.0.1", port
        })], 0);
        if (!JSON.parse(c).models) throw new Error("C ABI");
        await run("hermit_c_example", [dll, "--check"], 0);
        const invalid = await run("hermit_c_example", [dll, '{"secret-fixture":true}'], 1, undefined, "Hermit status");
        if (invalid.length) throw new Error("C failure wrote to stdout");
        const execute = (backend, operation, extra = [], status = 0, file) =>
            run("hermit_execute_example", [...base, line(backend, operation), ...options, ...extra], status, file);
        if (!JSON.parse(await execute("ollama", "models")).models) throw new Error("models");
        process.env.HERMIT_EXAMPLE_TEST_KEY = "example-test-key";
        await execute("ollama", "models", ["--key-env", "HERMIT_EXAMPLE_TEST_KEY"]);
        delete process.env.HERMIT_EXAMPLE_TEST_KEY;
        if (!sawAuth) throw new Error("authentication");
        if (JSON.parse(await execute("ollama", "generate")).response !== "hello") throw new Error("generate");
        if (JSON.parse(await execute("ollama", "chat")).message.content !== "hello") throw new Error("chat");
        if (JSON.parse(await execute("ollama", "embeddings")).embeddings[0][0] !== 1) throw new Error("embeddings");
        if (!JSON.parse(await execute("llama-cpp", "tokenize")).tokens) throw new Error("tokenize");
        const image = await execute("stable-diffusion-webui", "sd-generate", ["--output", output], 0, output);
        if (!image.equals(Buffer.from([97, 0, 98]))) throw new Error("binary image");
        fs.unlinkSync(output);
        const comfyStats = requests.findIndex(r => r.backend === "comfyui" && r.operation === "comfy" && r.action === "system-stats") + 1;
        if (!comfyStats || !JSON.parse(await run("hermit_execute_example", [...base, String(comfyStats), ...options], 0)).system)
            throw new Error("comfy");
        const streamLine = requests.findIndex(r => r.backend === "ollama" && r.operation === "generate" && r.body?.stream) + 1;
        if (!streamLine) throw new Error("Missing stream fixture");
        if (!(await run("hermit_execute_example", [...base, String(streamLine), ...options, "--stream"], 0)).toString().includes("hello"))
            throw new Error("stream");
        await run("hermit_execute_example", [...base, String(streamLine), ...options, "--cancel"], 0);
        const ws = await execute("vllm", "websocket", ["--stream"]);
        if (JSON.parse(ws).text !== "pong") throw new Error("websocket");
        const streamArgs = [dll, "127.0.0.1", port];
        if (!(await run("hermit_stream_example", streamArgs, 0)).toString().includes("hello"))
            throw new Error("stream example");
        await run("hermit_stream_example", [...streamArgs, "--cancel"], 0);
        if (JSON.parse(await run("hermit_websocket_example", streamArgs, 0)).text !== "pong")
            throw new Error("websocket example");
        await run("hermit_execute_example", [...base, "0"], 2);
        await run("hermit_execute_example", [...base, line("ollama", "models"), "--host", "127.0.0.1", "--port", "0"], 1);
        if (JSON.parse(await run("hermit_execute_example", [...base, line("ollama", "transcribe"), ...options,
            "--file", "audio=" + audio], 0)).text !== "hello") throw new Error("transcription");
        if (!sawAudio) throw new Error("transcription multipart");
        for (const extra of [Buffer.alloc(2, 0x7f), Buffer.alloc(4, 0x7f), Buffer.from(Array.from({ length: 256 }, (_, i) => i))]) {
            const variant = Buffer.concat([wav, extra]);
            variant.writeUInt32LE(variant.length - 8, 4);
            variant.writeUInt32LE(variant.length - 44, 40);
            expectedAudio = variant;
            sawAudio = false;
            fs.writeFileSync(audio, variant);
            await run("hermit_execute_example", [...base, line("ollama", "transcribe"), ...options,
                "--file", "audio=" + audio], 0);
            if (!sawAudio) throw new Error("transcription base64 padding");
        }
        fs.writeFileSync(audio, wav);
        await run("hermit_execute_example", [...base, line("ollama", "transcribe"), ...options], 2);
        await run("hermit_execute_example", [...base, line("stable-diffusion-webui", "sd-generate"),
            ...options, "--output", audio], 2);
        if (!fs.readFileSync(audio).equals(wav)) throw new Error("Existing output changed");
        console.log("SDK example loopback checks passed");
    } catch (error) { console.error(error); process.exitCode = 1; }
    finally {
        for (const file of [output, audio]) if (fs.existsSync(file)) fs.unlinkSync(file);
        fs.rmdirSync(temp);
        server.close();
    }
});
