const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const http = require("node:http");
const { spawn } = require("node:child_process");
const [consumerDirectory, dll, validator] = process.argv.slice(2);
if (!consumerDirectory || !dll || !validator) throw new Error("Expected consumer directory, DLL and installed validator");
const { check, checkStream } = require(validator);
const consumer = path.join(consumerDirectory, "hermit_execute_example" + (process.platform === "win32" ? ".exe" : ""));
const png = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+/aX8AAAAASUVORK5CYII=";
let mode = "", calls = 0;
let lastStream = "";
const server = http.createServer((req, res) => {
    ++calls;
    const chunks = [];
    req.on("data", c => chunks.push(c));
    req.on("end", () => {
        const body = Buffer.concat(chunks).toString("latin1");
        if (req.method !== "POST" || req.url !== "/v1/images/edits" ||
            !req.headers["content-type"]?.startsWith("multipart/form-data;") ||
            !body.includes('name="image"') || !body.includes('name="stream"')) {
            res.writeHead(400); res.end(); return;
        }
        res.writeHead(200, { "Content-Type": "text/event-stream" });
        const delta = { object: "image.edit.chunk", type: "ar_delta", created: 1, model: "fixture", delta: "caption" };
        const image = { object: "image.edit.chunk", type: "image", created: 1, model: "fixture", output_format: "png", size: "1x1", data: [{ b64_json: png }] };
        const events = mode === "late" ? [image, delta] : mode === "missing" ? [delta]
            : mode === "count" ? [delta, { ...image, data: [] }]
            : mode === "model" ? [delta, { ...image, model: "other" }]
            : mode === "format" ? [delta, { ...image, output_format: "jpeg" }]
            : mode === "metadata" ? [delta, { ...image, size: "" }] : [delta, image];
        const upstreamFile = process.env.HERMIT_IMAGE_EDIT_SSE;
        const payload = ["upstream", "upstream-error"].includes(mode) && upstreamFile
            ? fs.readFileSync(mode === "upstream-error" ? upstreamFile.replace(/\.sse$/, ".error.sse") : upstreamFile, "utf8")
            : events.map(e => "data: " + JSON.stringify(e) + "\n\n").join("")
            + (mode === "truncated" ? "" : "data: [DONE]\n\n")
            + (mode === "after-done" ? "data: " + JSON.stringify(delta) + "\n\n" : "");
        lastStream = payload;
        if (mode === "fragmented") {
            const parts = [...Buffer.from(payload)].map(byte => Buffer.from([byte]));
            const send = () => {
                if (!parts.length) { res.end(); return; }
                res.write(parts.shift());
                setImmediate(send);
            };
            send();
        } else res.end(payload);
    });
});
function run(args) {
    return new Promise((resolve, reject) => {
        const child = spawn(consumer, args);
        const out = [], err = [];
        const timer = setTimeout(() => child.kill(), 15000);
        child.stdout.on("data", c => out.push(c));
        child.stderr.on("data", c => err.push(c));
        child.once("error", reject);
        child.once("close", code => { clearTimeout(timer); resolve({ code, out: Buffer.concat(out).toString(), err: Buffer.concat(err).toString() }); });
    });
}
async function main() {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), "hermit-image-stream-"));
    try {
        await new Promise((resolve, reject) => server.once("error", reject).listen(0, "127.0.0.1", resolve));
        const port = String(server.address().port);
        const request = { backend: "vllm", operation: "image-edit", body: { prompt: "edit", stream: true },
            parameters: { image: "input.png" }, media: { "input.png": png } };
        if (!check(request)) throw new Error("Invalid fixture request");
        const file = path.join(dir, "request.jsonl");
        fs.writeFileSync(file, JSON.stringify(request) + "\n");
        const args = [dll, file, "1", "--host", "127.0.0.1", "--port", port, "--stream"];
        const noCallback = await run(args.slice(0, -1));
        if (noCallback.code !== 1 || !noCallback.err.includes("Hermit status 1") || calls !== 0)
            throw new Error("Missing image stream callback was not rejected before transport");
        fs.writeFileSync(file, JSON.stringify({ ...request, body: { prompt: "edit", stream: false } }) + "\n");
        const unexpectedCallback = await run(args);
        if (unexpectedCallback.code !== 1 || !unexpectedCallback.err.includes("Hermit status 1") || calls !== 0)
            throw new Error("Unexpected image stream callback was not rejected before transport");
        fs.writeFileSync(file, JSON.stringify(request) + "\n");
        const modes = ["valid", "fragmented", "late", "missing", "count", "model", "format", "metadata", "truncated", "after-done"];
        if (process.env.HERMIT_IMAGE_EDIT_SSE) modes.push("upstream", "upstream-error");
        for (mode of modes) {
            const result = await run(args);
            if (checkStream(request, lastStream) !== ["valid", "fragmented", "upstream"].includes(mode))
                throw new Error("Image stream SDK validation mismatch: " + mode);
            if (["valid", "fragmented", "upstream"].includes(mode)) {
                const images = JSON.parse(result.out.slice("caption".length));
                if (result.code !== 0 || !result.out.startsWith("caption") || images.length !== 1 ||
                    (mode !== "upstream" && images[0].data_base64 !== png)) throw new Error("Valid image stream failed");
            } else if (result.code !== 1 || !result.err.includes("Hermit status 2"))
                throw new Error("Unexpected image stream status: " + mode + " / " + result.code + " / " + result.err);
        }
        mode = "valid";
        if ((await run([...args, "--cancel"])).code !== 0 || calls !== modes.length + 1)
            throw new Error("Image stream cancellation failed");
        console.log("Image edit streaming and cancellation verified.");
    } finally {
        await new Promise(resolve => server.close(resolve));
        fs.rmSync(dir, { recursive: true, force: true });
    }
}
main().catch(error => { console.error(error.message); process.exitCode = 1; });
