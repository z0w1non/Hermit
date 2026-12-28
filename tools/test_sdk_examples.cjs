const http = require("node:http");
const net = require("node:net");
const crypto = require("node:crypto");
const { isDeepStrictEqual } = require("node:util");
const path = require("node:path");
const fs = require("node:fs");
const { spawn } = require("node:child_process");
const [consumer, dll, requestsFile] = process.argv.slice(2);
if (!consumer || !dll || !requestsFile) throw new Error("Expected consumer directory, DLL and requests file");
const { checkStream, checkResult, checkBytes } = require(path.join(path.dirname(path.dirname(requestsFile)), "validate.cjs"));
const requests = fs.readFileSync(requestsFile, "utf8").trim().split(/\r?\n/).map(JSON.parse);
let sawAuth = false;
let sawAudio = false;
let expectedAudio;
let editorFixture;
let chatStreamRequests = 0;
let responseStreamRequests = 0;
let streamFault = "";
let responseFixture;
let responseFault = "";
let systemOrder;
let websocketDisconnect = false;
let websocketCloseAfterMessage = false;
let websocketFrames;
let websocketExpectedFrames = 2;
const detokenizeRequests = [];
let detokenizeBackend;
const adminRequests = [];
const server = http.createServer((req, res) => {
    const chunks = [];
    req.on("data", data => chunks.push(data));
    req.on("end", () => {
        const body = Buffer.concat(chunks).toString();
        let result;
        if (req.url.startsWith("/api/") && editorFixture) {
            const expected = editorFixture;
            if (req.method !== expected.method || req.url !== expected.path
                || (expected.body ? !isDeepStrictEqual(JSON.parse(body), expected.body) : body !== "")) {
                res.writeHead(400); res.end(); return;
            }
            if (expected.path.includes("synthesis")) {
                res.writeHead(200, { "Content-Type": "audio/wav" }); res.end(expectedAudio); return;
            }
            res.writeHead(expected.method === "POST" && expected.path === "/api/user_dict_word" ? 201 : 200,
                { "Content-Type": "application/json" });
            res.end(JSON.stringify(expected.response)); return;
        }
        if (req.url.startsWith("/api/admin/") && req.url.endsWith("_state")) {
            adminRequests.push({ path: req.url, method: req.method, authorized: req.headers.authorization === "Bearer example-test-key", body });
            result = { success: true };
        } else if (req.url.startsWith("/api/usage?") || req.url === "/api/balance") {
            if (req.method !== "GET" || req.headers.authorization) { res.writeHead(400); res.end(); return; }
            if (req.url.startsWith("/api/usage?") && (new URL(req.url, "http://localhost").searchParams.get("range") !== "7d"
                || new URL(req.url, "http://localhost").searchParams.get("scope") !== "self")) {
                res.writeHead(400); res.end(); return;
            }
            result = req.url === "/api/balance" ? {
                included: { balance_usd: 1, allowance_usd: 2, period: { from: "2026-01-01T00:00:00Z", until: "2026-02-01T00:00:00Z" } },
                purchased: { balance_usd: 0 }
            } : { range: "7d", scope: "self", granularity: "day", from: "2026-01-01T00:00:00Z",
                until: "2026-01-02T00:00:00Z", totals: { request_count: 0 }, buckets: [] };
        } else if (req.url.startsWith("/voice/vits?")) {
            if (req.method !== "GET" || new URL(req.url, "http://localhost").searchParams.get("text") !== "Hello") {
                res.writeHead(400); res.end(); return;
            }
            res.writeHead(200, { "Content-Type": "audio/wav" }); res.end(expectedAudio); return;
        }
        if (req.url === "/v1/audio/speech") {
            const input = JSON.parse(body);
            if (req.method !== "POST" || !input.input || !["audio", "sse"].includes(input.stream_format) && !input.stream) {
                res.writeHead(400); res.end(); return;
            }
            if (input.stream || input.stream_format === "sse") {
                res.writeHead(200, { "Content-Type": "text/event-stream" });
                const delta = { type: "speech.audio.delta", audio: expectedAudio.toString("base64"),
                    response_format: "wav", sample_rate: 16000, channels: 1 };
                const done = { type: "speech.audio.done", usage: { input_tokens: 1, output_tokens: 2, total_tokens: 3 } };
                res.write("event: speech.audio.delta\ndata: " + JSON.stringify(delta) + "\n\n");
                res.end("event: speech.audio.done\ndata: " + JSON.stringify(done) + "\n\n"); return;
            }
            res.writeHead(200, { "Content-Type": "audio/wav" });
            res.write(expectedAudio.subarray(0, 7)); res.end(expectedAudio.subarray(7)); return;
        }
        if (responseFixture && req.url.startsWith("/v1/responses")) {
            const send = (status, value) => {
                res.writeHead(status, { "Content-Type": "application/json" });
                res.end(JSON.stringify(value));
            };
            if (req.url === "/v1/responses" && req.method === "POST") {
                const input = JSON.parse(body);
                if (!input.background || !input.model || !input.input) return send(400, {});
                responseFixture.status = "in_progress";
            } else if (req.url === "/v1/responses/RESPONSE_ID" && req.method === "GET") {
                if (!responseFixture.status) return send(404, {});
            } else if (req.url === "/v1/responses/RESPONSE_ID/cancel" && req.method === "POST") {
                if (responseFixture.status !== "in_progress") return send(400, {});
                responseFixture.status = "cancelled";
            } else return send(404, {});
            return send(200, { id: responseFault === "id" ? "other" : "RESPONSE_ID",
                status: responseFault === "status" ? "completed" : responseFixture.status, output: [] });
        }
        if (!result) switch (req.url) {
        case "/v1/systemone": {
            const input = JSON.parse(body);
            systemOrder = [Object.keys(input.questions), Object.keys(input.questions.a.criteria)];
            result = { id: "d", object: "structured_decision", created: 1, model: "m", answers: {
                z: { type: "noul", noul: 1, probabilities: { yes: 1, no: 0 }, confidence: 1 },
                a: { type: "choice", choice: "zebra", probabilities: { zebra: 1, apple: 0 }, confidence: 1 } },
                usage: { input_tokens: 1, output_tokens: 0 }, diagnostics: {
                    z: { label_mass: 1, argmax_is_label: true }, a: { label_mass: 1, argmax_is_label: true } } };
            break;
        }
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
        case "/api/chat": {
            const input = JSON.parse(body);
            if (input.stream) {
                res.writeHead(200, { "Content-Type": "application/x-ndjson" });
                res.end('{"model":"m","created_at":"now","message":{"role":"assistant","content":"hello"},"done":true}\n');
                return;
            }
            result = { model: "m", created_at: "now", message: { role: "assistant", content: "hello" }, done: true }; break;
        }
        case "/api/v1/chat": {
            const input = JSON.parse(body);
            if (req.method !== "POST" || !input.model || !input.input || !input.stream) {
                res.writeHead(400); res.end(); return;
            }
            const result = { model_instance_id: "m", output: [{ type: "message", content: "hello" }],
                stats: { input_tokens: 1, total_output_tokens: 1, reasoning_output_tokens: 0,
                    tokens_per_second: 1, time_to_first_token_seconds: 0 } };
            res.writeHead(200, { "Content-Type": "text/event-stream" });
            for (const [type, fields] of [["chat.start", { model_instance_id: "m" }],
                ["message.delta", { content: "hello" }], ["chat.end", { result }]])
                res.write("event: " + type + "\ndata: " + JSON.stringify({ type, ...fields }) + "\n\n");
            res.end(); return;
        }
        case "/v1/chat/completions":
        case "/api/v0/chat/completions": {
            const input = JSON.parse(body);
            if (req.method !== "POST" || !input.stream || !Array.isArray(input.messages)
                || req.headers["content-type"] !== "application/json") {
                res.writeHead(400); res.end(); return;
            }
            ++chatStreamRequests;
            res.writeHead(200, { "Content-Type": "text/event-stream" });
            if (streamFault === "chat") {
                res.end('data: {"choices":[{"index":0,"delta":{"content":"hello"}}]}\n\n');
                return;
            }
            res.write('data: {"choices":[{"index":0,"delta":{"role":"assistant","content":"hello"}}]}\n\n');
            res.end('data: {"choices":[{"index":0,"delta":{},"finish_reason":"stop"}]}\n\ndata: [DONE]\n\n');
            return;
        }
        case "/v1/responses": {
            const input = JSON.parse(body);
            if (req.method !== "POST" || !input.stream || !input.model || !input.input) {
                res.writeHead(400); res.end(); return;
            }
            ++responseStreamRequests;
            res.writeHead(200, { "Content-Type": "text/event-stream" });
            if (streamFault === "responses") {
                res.end('event: response.created\ndata: {"type":"response.created","response":{"id":"r"}}\n\n');
                return;
            }
            res.write('event: response.created\ndata: {"type":"response.created","sequence_number":0,"response":{"id":"r"}}\n\n');
            res.end('event: response.completed\ndata: {"type":"response.completed","sequence_number":1,"response":{"id":"r","output":[{"type":"message","id":"m","role":"assistant","status":"completed","content":[{"type":"output_text","text":"hello","annotations":[]}]}]}}\n\n');
            return;
        }
        case "/api/embed": result = { model: "m", embeddings: [[1, 2]] }; break;
        case "/v1/audio/transcriptions":
            sawAudio = req.headers["content-type"]?.startsWith("multipart/form-data;")
                && expectedAudio && Buffer.concat(chunks).includes(expectedAudio);
            result = { text: "hello" }; break;
        case "/tokenize": result = { tokens: [1, 2] }; break;
        case "/detokenize": {
            const input = JSON.parse(body);
            detokenizeRequests.push({ path: req.url, method: req.method, input });
            result = detokenizeBackend === "vllm" ? { prompt: "hello" } : { content: "hello" }; break;
        }
        case "/api/extra/detokenize":
            detokenizeRequests.push({ path: req.url, method: req.method, input: JSON.parse(body) });
            result = { result: "hello", success: true }; break;
        case "/v1/internal/decode":
            detokenizeRequests.push({ path: req.url, method: req.method, input: JSON.parse(body) });
            result = { text: "hello" }; break;
        case "/sdapi/v1/txt2img": result = { images: ["YQBi"] }; break;
        case "/system_stats": result = { system: {}, devices: [] }; break;
        default: res.writeHead(404); res.end(); return;
        }
        res.writeHead(200, { "Content-Type": "application/json" });
        res.end(JSON.stringify(result));
    });
});
server.on("upgrade", (req, socket) => {
    if (websocketDisconnect) { socket.destroy(); return; }
    const accept = crypto.createHash("sha1").update(req.headers["sec-websocket-key"] +
        "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest("base64");
    socket.write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n");
    if (websocketFrames) {
        let buffered = Buffer.alloc(0);
        socket.on("data", data => {
            buffered = Buffer.concat([buffered, data]);
            while (buffered.length >= 6) {
                const opcode = buffered[0] & 15;
                let length = buffered[1] & 127;
                let offset = 2;
                if (!(buffered[0] & 128) || !(buffered[1] & 128)) { socket.destroy(); return; }
                if (length === 126) {
                    if (buffered.length < 8) return;
                    length = buffered.readUInt16BE(2); offset = 4;
                } else if (length === 127) {
                    if (buffered.length < 14) return;
                    const wide = buffered.readBigUInt64BE(2);
                    if (wide > 1024n * 1024n) { socket.destroy(); return; }
                    length = Number(wide); offset = 10;
                }
                if (buffered.length < offset + 4 + length) return;
                const payload = Buffer.from(buffered.subarray(offset + 4, offset + 4 + length));
                for (let i = 0; i < length; ++i) payload[i] ^= buffered[offset + i % 4];
                buffered = buffered.subarray(offset + 4 + length);
                if (opcode === 8) { socket.end(Buffer.from([0x88, 2, 0x03, 0xe8])); return; }
                websocketFrames.push({ opcode, payload });
                if (websocketFrames.length === websocketExpectedFrames) socket.write(Buffer.from([0x82, 3, 0, 1, 255]));
            }
        });
        socket.on("error", () => {});
        return;
    }
    socket.write(Buffer.concat([Buffer.from([0x81, 4]), Buffer.from("pong")]));
    if (websocketCloseAfterMessage) socket.end();
    socket.on("data", () => socket.end(Buffer.from([0x88, 2, 0x03, 0xe8])));
    socket.on("error", () => {});
});
function run(executable, args, expected, outputFile, expectedDiagnostic) {
    return new Promise((resolve, reject) => {
        const child = spawn(path.join(consumer, executable + (process.platform === "win32" ? ".exe" : "")), args);
        const stdout = [];
        let stderr = "";
        child.stdout.on("data", data => stdout.push(data));
        child.stderr.on("data", data => stderr += data.toString());
        const timer = setTimeout(() => { child.kill(); }, 20000);
        child.on("error", reject);
        child.on("close", code => {
            clearTimeout(timer);
            if (expectedDiagnostic && (stderr.includes("secret-fixture") || !stderr.includes(expectedDiagnostic)))
                reject(new Error("Unexpected diagnostic: " + stderr.trim()));
            else if (code !== expected) reject(new Error(executable + " exit " + code + " example " + (args[2] || "") + ": " + stderr.trim()));
            else resolve(outputFile ? fs.readFileSync(outputFile) : Buffer.concat(stdout));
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
        const editorExamples = requests.map((request, index) => ({ request, index })).filter(({ request }) =>
            request.backend === "style-bert-vits2" && request.operation === "request" && request.path.startsWith("/api/"));
        const uuid = "00000000-0000-0000-0000-000000000001";
        const editorResults = {
            "/api/version": "1.0", "/api/g2p": [{ mora: "ハ", tone: 0 }], "/api/normalize": "Hello",
            "/api/models_info": [{ name: "m", files: ["m"], styles: ["Neutral"], speakers: ["s"] }],
            "/api/user_dict": {}
        };
        if (editorExamples.length !== 10) throw new Error("Missing Style-Bert-VITS2 Editor examples");
        try {
            for (const { request, index } of editorExamples) {
                editorFixture = { ...request, response: editorResults[request.path] ?? { uuid } };
                const bytes = await run("hermit_execute_example", [...base, String(index + 1), ...options], 0);
                if (request.path.includes("synthesis") ? !bytes.equals(expectedAudio)
                    : !checkResult(request, JSON.parse(bytes)))
                    throw new Error("Editor response contract " + request.path);
            }
            const version = editorExamples.find(({ request }) => request.path === "/api/version");
            if (!version) throw new Error("Missing Editor version example");
            editorFixture = { ...version.request, response: { unexpected: "private-server-value" } };
            await run("hermit_execute_example", [...base, String(version.index + 1), ...options], 1,
                undefined, "Hermit status 2, HTTP 200");
        } finally { editorFixture = undefined; }
        for (const backend of ["ollama", "llama-cpp", "vllm"]) {
            const index = requests.findIndex(r => r.backend === backend && r.operation === "speech" && r.body?.stream_format === "audio");
            if (index < 0) throw new Error("Missing speech stream example");
            const args = [...base, String(index + 1), ...options];
            const audioBytes = await run("hermit_execute_example", [...args, "--stream", "--discard-chunks"], 0);
            if (!audioBytes.equals(expectedAudio) || !checkBytes(requests[index], audioBytes)) throw new Error("Speech result contract");
            await run("hermit_execute_example", [...args, "--cancel"], 0);
        }
        const sseSpeech = requests.findIndex(r => r.backend === "vllm" && r.operation === "speech" && r.body?.stream === true);
        if (sseSpeech < 0) throw new Error("Missing vLLM speech SSE example");
        const sseArgs = [...base, String(sseSpeech + 1), ...options];
        const sseAudio = await run("hermit_execute_example", [...sseArgs, "--stream", "--discard-chunks"], 0);
        if (!sseAudio.equals(expectedAudio) || !checkBytes(requests[sseSpeech], sseAudio)) throw new Error("Speech SSE result contract");
        await run("hermit_execute_example", [...sseArgs, "--cancel"], 0);
        const execute = (backend, operation, extra = [], status = 0, file) =>
            run("hermit_execute_example", [...base, line(backend, operation), ...options, ...extra], status, file);
        const systemFile = path.join(temp, "system.jsonl");
        fs.writeFileSync(systemFile, JSON.stringify({ backend: "vllm", operation: "systemone", body: {
            state: "hello", questions: { z: { type: "noul" }, a: { type: "choice", criteria: { zebra: null, apple: null } } }
        } }) + "\n");
        try {
            await run("hermit_execute_example", [dll, systemFile, "1", ...options], 0);
            if (JSON.stringify(systemOrder) !== JSON.stringify([["z", "a"], ["zebra", "apple"]]))
                throw new Error("System One question or choice order changed");
        } finally { fs.unlinkSync(systemFile); }
        const backgroundFile = path.join(temp, "background.jsonl");
        fs.writeFileSync(backgroundFile, JSON.stringify({ backend: "vllm", operation: "responses",
            body: { model: "m", input: "hello", background: true } }) + "\n");
        try {
            responseFixture = {};
            const created = JSON.parse(await run("hermit_execute_example", [dll, backgroundFile, "1", ...options], 0));
            if (created.id !== "RESPONSE_ID" || created.status !== "in_progress") throw new Error("Background creation");
            for (const [operation, status] of [["response-get", "in_progress"], ["response-cancel", "cancelled"],
                ["response-get", "cancelled"]]) {
                const result = JSON.parse(await execute("vllm", operation));
                if (result.status !== status || !checkResult({ backend: "vllm", operation,
                    body: { response_id: "RESPONSE_ID" } }, result)) throw new Error("Background lifecycle " + operation);
            }
            responseFault = "id";
            await execute("vllm", "response-get", [], 1);
            responseFixture.status = "in_progress";
            responseFault = "status";
            await execute("vllm", "response-cancel", [], 1);
        } finally {
            responseFixture = undefined;
            responseFault = "";
            fs.unlinkSync(backgroundFile);
        }
        const c = await run("hermit_c_example", [dll, JSON.stringify({
            backend: "ollama", operation: "models", host: "127.0.0.1", port
        })], 0);
        if (!JSON.parse(c).models) throw new Error("C ABI");
        await run("hermit_c_example", [dll, "--check"], 0);
        const invalid = await run("hermit_c_example", [dll, '{"secret-fixture":true}'], 1, undefined, "Hermit status");
        if (invalid.length) throw new Error("C failure wrote to stdout");
        if (!JSON.parse(await execute("ollama", "models")).models) throw new Error("models");
        process.env.HERMIT_EXAMPLE_TEST_KEY = "example-test-key";
        await execute("ollama", "models", ["--key-env", "HERMIT_EXAMPLE_TEST_KEY"]);
        const disconnected = net.createServer(socket => socket.destroy());
        await new Promise((resolve, reject) => disconnected.once("error", reject).listen(0, "127.0.0.1", resolve));
        const secureFile = path.join(temp, "secure.jsonl");
        fs.writeFileSync(secureFile, '{"backend":"ollama","operation":"usage"}\n');
        try {
            await run("hermit_execute_example", [dll, secureFile, "1", "--host", "https://127.0.0.1",
                "--port", String(disconnected.address().port), "--key-env", "HERMIT_EXAMPLE_TEST_KEY"],
                1, undefined, "Hermit status 2, HTTP 0");
        } finally { fs.unlinkSync(secureFile); await new Promise(resolve => disconnected.close(resolve)); }
        for (const action of ["check", "save", "load", "clear"]) {
            const index = requests.findIndex(r => r.backend === "koboldcpp" && r.operation === "admin-state" && r.action === action);
            if (index < 0) throw new Error("Missing admin example " + action);
            const before = adminRequests.length;
            await run("hermit_execute_example", [...base, String(index + 1), ...options, "--key-env", "HERMIT_EXAMPLE_TEST_KEY"], 0);
            const actual = adminRequests.at(-1);
            if (adminRequests.length !== before + 1 || !actual.authorized || actual.method !== "POST"
                || actual.path !== `/api/admin/${action}_state` || actual.body !== (requests[index].body ? JSON.stringify(requests[index].body) : ""))
                throw new Error("Admin example authentication or request mismatch " + action);
        }
        delete process.env.HERMIT_EXAMPLE_TEST_KEY;
        if (!sawAuth) throw new Error("authentication");
        if (JSON.parse(await execute("ollama", "generate")).response !== "hello") throw new Error("generate");
        if (JSON.parse(await execute("ollama", "chat")).message.content !== "hello") throw new Error("chat");
        if (JSON.parse(await execute("ollama", "embeddings")).embeddings[0][0] !== 1) throw new Error("embeddings");
        if (!JSON.parse(await execute("llama-cpp", "tokenize")).tokens) throw new Error("tokenize");
        for (const [backend, target, field, responseField] of [
            ["text-generation-webui", "/v1/internal/decode", "tokens", "text"],
            ["koboldcpp", "/api/extra/detokenize", "ids", "result"],
            ["llama-cpp", "/detokenize", "tokens", "content"],
            ["vllm", "/detokenize", "tokens", "prompt"]]) {
            detokenizeBackend = backend;
            const index = requests.findIndex(r => r.backend === backend && r.operation === "detokenize");
            if (index < 0) throw new Error("Missing detokenize example " + backend);
            const response = JSON.parse(await run("hermit_execute_example", [...base, String(index + 1), ...options], 0));
            const sent = detokenizeRequests.at(-1);
            if (!checkResult(requests[index], response) || response[responseField] !== "hello" || sent.path !== target || sent.method !== "POST"
                || JSON.stringify(sent.input[field]) !== "[1,2]" || Object.hasOwn(sent.input, "model"))
                throw new Error("Detokenize wire contract " + backend);
            const tokenFile = path.join(temp, "tokens.jsonl");
            fs.writeFileSync(tokenFile, JSON.stringify({ backend, operation: "detokenize", tokens_json: "[0.0,1e0,2147483647]",
                ...(backend === "vllm" ? { model: "selected-model" } : {}) }) + "\n");
            const encoded = JSON.parse(await run("hermit_execute_example", [dll, tokenFile, "1", ...options], 0));
            const normalized = detokenizeRequests.at(-1);
            if (!checkResult(requests[index], encoded) || encoded[responseField] !== "hello" || normalized.path !== target
                || JSON.stringify(normalized.input[field]) !== "[0,1,2147483647]"
                || (backend === "vllm" ? normalized.input.model !== "selected-model" : Object.hasOwn(normalized.input, "model")))
                throw new Error("Detokenize encoded wire contract " + backend);
        }
        for (const [backend, operation, httpPath] of [["ollama", "usage", "/api/usage"],
            ["ollama", "balance", "/api/balance"], ["koboldcpp", "tts", "/voice/vits"]]) {
            const index = requests.findIndex(r => r.backend === backend && r.operation === operation
                && r.parameters?.http_path === httpPath);
            if (index < 0) throw new Error("Missing route example " + httpPath);
            const response = await run("hermit_execute_example", [...base, String(index + 1), ...options], 0);
            if (operation === "tts" ? !response.equals(wav) : !Object.keys(JSON.parse(response)).length)
                throw new Error("Invalid route response " + httpPath);
        }
        const image = await execute("stable-diffusion-webui", "sd-generate", ["--output", output], 0, output);
        if (!image.equals(Buffer.from([97, 0, 98]))) throw new Error("binary image");
        fs.unlinkSync(output);
        const race = await Promise.all([1, 2].map(() => new Promise((resolve, reject) => {
            const child = spawn(path.join(consumer, "hermit_execute_example" + (process.platform === "win32" ? ".exe" : "")),
                [...base, line("stable-diffusion-webui", "sd-generate"), ...options, "--output", output]);
            child.on("error", reject);
            child.on("close", resolve);
            child.stdout.resume();
            child.stderr.resume();
        })));
        if (race.sort().join(",") !== "0,2" || !fs.readFileSync(output).equals(Buffer.from([97, 0, 98])))
            throw new Error("Concurrent output creation did not preserve the successful file");
        fs.unlinkSync(output);
        const comfyStats = requests.findIndex(r => r.backend === "comfyui" && r.operation === "comfy" && r.action === "system-stats") + 1;
        if (!comfyStats || !JSON.parse(await run("hermit_execute_example", [...base, String(comfyStats), ...options], 0)).system)
            throw new Error("comfy");
        const streamLine = requests.findIndex(r => r.backend === "ollama" && r.operation === "generate" && r.body?.stream) + 1;
        if (!streamLine) throw new Error("Missing stream fixture");
        const nativeGenerate = await run("hermit_execute_example", [...base, String(streamLine), ...options, "--stream"], 0);
        if (!nativeGenerate.toString().includes("hello") || !checkStream(requests[streamLine - 1], nativeGenerate))
            throw new Error("stream");
        const nativeChatLine = requests.findIndex(r => r.backend === "ollama" && r.operation === "chat" && r.body?.stream) + 1;
        if (!nativeChatLine) throw new Error("Missing native chat stream");
        const nativeChat = await run("hermit_execute_example", [...base, String(nativeChatLine), ...options, "--stream"], 0);
        if (!checkStream(requests[nativeChatLine - 1], nativeChat)) throw new Error("Native chat stream contract");
        const lmChatLine = requests.findIndex(r => r.backend === "lm-studio" && r.operation === "chat"
            && r.body?.stream && !r.parameters?.http_path) + 1;
        if (!lmChatLine) throw new Error("Missing LM Studio native chat stream");
        const lmChat = await run("hermit_execute_example", [...base, String(lmChatLine), ...options, "--stream"], 0);
        if (!checkStream(requests[lmChatLine - 1], lmChat)) throw new Error("LM Studio native chat contract");
        await run("hermit_execute_example", [...base, String(lmChatLine), ...options, "--cancel"], 0);
        await run("hermit_execute_example", [...base, String(streamLine), ...options, "--cancel"], 0);
        const chatExamples = requests.map((request, index) => ({ request, line: index + 1 })).filter(({ request }) =>
            request.operation === "chat" && request.backend !== "ollama" && request.body?.stream === true
            && (!request.parameters?.http_path || ["/v1/chat/completions", "/api/v0/chat/completions"].includes(request.parameters.http_path))
            && Array.isArray(request.body.messages));
        if (chatExamples.length !== 6) throw new Error("Missing OpenAI chat stream examples");
        for (const { line: number } of chatExamples) {
            const args = [...base, String(number), ...options];
            const stream = await run("hermit_execute_example", [...args, "--stream"], 0);
            if (!stream.toString().includes("[DONE]") || !checkStream(requests[number - 1], stream))
                throw new Error("Chat stream contract at line " + number);
            await run("hermit_execute_example", [...args, "--cancel"], 0);
        }
        if (chatStreamRequests !== chatExamples.length * 2) throw new Error("Chat stream dispatch count");
        const responseExamples = requests.map((request, index) => ({ request, line: index + 1 })).filter(({ request }) =>
            ["responses", "ollama-response"].includes(request.operation) && request.body?.stream === true);
        if (responseExamples.length !== 6) throw new Error("Missing Responses stream examples");
        for (const { line: number } of responseExamples) {
            const args = [...base, String(number), ...options];
            const stream = await run("hermit_execute_example", [...args, "--stream"], 0);
            if (!stream.toString().includes("response.completed") || !checkStream(requests[number - 1], stream))
                throw new Error("Responses stream contract at line " + number);
            await run("hermit_execute_example", [...args, "--cancel"], 0);
        }
        if (responseStreamRequests !== responseExamples.length * 2) throw new Error("Responses stream dispatch count");
        for (const [fault, example] of [["chat", chatExamples[0]], ["responses", responseExamples[0]]]) {
            streamFault = fault;
            await run("hermit_execute_example", [...base, String(example.line), ...options, "--stream"], 1, undefined, "Hermit status 2");
        }
        streamFault = "";
        const ws = await execute("vllm", "websocket", ["--stream"]);
        if (JSON.parse(ws).text !== "pong") throw new Error("websocket");
        const wsFile = path.join(temp, "websocket.jsonl");
        try {
            for (const backend of new Set(requests.map(request => request.backend))) {
                const binary = backend !== "stable-diffusion-webui";
                const messages = [{ text: '{"type":"ping"}' }, ...(binary ? [{ binary_base64: "AAH/" }] : [])];
                fs.writeFileSync(wsFile, JSON.stringify({ backend, operation: "websocket", path: "/events", messages }) + "\n");
                websocketExpectedFrames = messages.length;
                websocketFrames = [];
                const received = JSON.parse(await run("hermit_execute_example", [dll, wsFile, "1", ...options, "--stream"], 0));
                if (received.binary_base64 !== "AAH/" || websocketFrames.length !== messages.length
                    || websocketFrames[0].opcode !== 1 || websocketFrames[0].payload.toString() !== '{"type":"ping"}'
                    || binary && (websocketFrames[1].opcode !== 2 || !websocketFrames[1].payload.equals(Buffer.from([0, 1, 255]))))
                    throw new Error("WebSocket frame wire contract " + backend);
            }
            const payloads = [125, 126, 65535, 65536].map(size => Buffer.alloc(size, 0xa5));
            fs.writeFileSync(wsFile, JSON.stringify({ backend: "ollama", operation: "websocket", path: "/events",
                messages: payloads.map(bytes => ({ binary_base64: bytes.toString("base64") })) }) + "\n");
            websocketExpectedFrames = payloads.length;
            websocketFrames = [];
            const received = JSON.parse(await run("hermit_execute_example", [dll, wsFile, "1", ...options, "--stream"], 0));
            if (received.binary_base64 !== "AAH/" || websocketFrames.length !== payloads.length
                || websocketFrames.some((frame, index) => frame.opcode !== 2 || !frame.payload.equals(payloads[index])))
                throw new Error("WebSocket binary length boundaries");
        } finally { websocketFrames = undefined; fs.unlinkSync(wsFile); }
        websocketCloseAfterMessage = true;
        try {
            if (JSON.parse(await execute("vllm", "websocket", ["--stream"])).text !== "pong")
                throw new Error("WebSocket completed message lost after peer close");
        } finally { websocketCloseAfterMessage = false; }
        websocketDisconnect = true;
        try {
            await run("hermit_execute_example", [...base, line("vllm", "websocket"), ...options, "--stream"],
                1, undefined, "Hermit status 2, HTTP 0");
        } finally { websocketDisconnect = false; }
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
        for (const file of [output, audio, path.join(temp, "tokens.jsonl")]) if (fs.existsSync(file)) fs.unlinkSync(file);
        fs.rmdirSync(temp);
        server.close();
    }
});
