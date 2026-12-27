const fs = require("node:fs");
const path = require("node:path");
const http = require("node:http");
const { spawn } = require("node:child_process");
const [consumer, dll, requestsFile] = process.argv.slice(2);
if (!consumer || !dll || !requestsFile) throw new Error("Expected consumer, DLL and requests file");
const { check, load, valid: schemaValid } = require(path.join(path.dirname(path.dirname(requestsFile)), "validate.cjs"));
const managedActions = new Set(load("index.json").routes.filter(route => route.actions.length)
    .map(route => route.backend + "/" + route.operation));
const examples = fs.readFileSync(requestsFile, "utf8").trim().split(/\r?\n/).map(JSON.parse);
const { checkResult } = require(path.join(path.dirname(path.dirname(requestsFile)), "validate.cjs"));
{
    const request = { backend: "vllm", operation: "generate", model: "m", prompt: "hello" };
    const metrics = { speculative_decoding: { mean_acceptance_length: 1, draft_acceptance_rate: 0.5,
        acceptance_histogram: [1], num_spec_steps: 1, num_accepted_draft_tokens: 1, num_draft_tokens: 2,
        num_spec_tokens: 2, num_verified_draft_tokens: 2 } };
    const response = { id: "id", object: "text_completion", model: "m", choices: [{ index: 0, text: "ok" }],
        usage: { prompt_tokens: 1, completion_tokens: 1, total_tokens: 2 }, metrics };
    const incomplete = { ...metrics.speculative_decoding };
    delete incomplete.num_verified_draft_tokens;
    if (checkResult(request, response) !== true || checkResult(request, { ...response,
        metrics: { speculative_decoding: incomplete } }) !== false)
        throw new Error("vLLM speculative metrics required fields");
}
for (const [action, verb] of [["load", "added"], ["unload", "removed"]]) {
    const request = { backend: "vllm", operation: "lora", action, body: { lora_name: "adapter" } };
    if (checkResult(request, "Success: LoRA adapter 'adapter' " + verb + " successfully.") !== true
        || checkResult(request, "Success: LoRA adapter 'other' " + verb + " successfully.") !== false)
        throw new Error("vLLM LoRA response identity: " + action);
}
{
    const request = { backend: "lm-studio", operation: "embeddings", model: "m", prompt: "hello",
        parameters: { http_path: "/api/v0/embeddings" } };
    const response = { object: "list", model: "m", usage: { prompt_tokens: 1, total_tokens: 1 },
        data: [{ object: "embedding", index: 0, embedding: [0.1, 0.2] }] };
    if (checkResult(request, response) !== true
        || checkResult(request, { ...response, data: [{ ...response.data[0], embedding: "AACAPw==" }] }) !== false
        || checkResult(request, { ...response, data: [...response.data, { ...response.data[0], index: 1 }] }) !== false)
        throw new Error("LM Studio REST v0 requires one numeric embedding");
}
for (const action of ["chat-create", "chat-reset", "chat-input"]) {
    const key = action === "chat-input" ? "request_id" : "filename";
    const request = { backend: "comfyui", operation: "comfy", action, body: { [key]: "expected" } };
    if (checkResult(request, { [key]: "expected" }) !== true
        || checkResult(request, { [key]: "other" }) !== false)
        throw new Error("ComfyUI response identity: " + action);
}
for (const kind of ["user", "assistant"]) {
    const request = { backend: "comfyui", operation: "comfy", action: "chat-history" };
    if (checkResult(request, [{ kind, text: "hello", message_id: "1" }]) !== true
        || checkResult(request, [{ kind }]) !== false)
        throw new Error("ComfyUI chat history: " + kind);
}
const routes = new Map();
for (const example of examples) {
    const key = [example.backend, example.operation, example.action || ""].join("/");
    if (!routes.has(key)) routes.set(key, example);
}
const mutations = [
    ["unknown field", r => ({ ...r, unexpected_field: true })],
    ["body conflict", r => ({ ...r, body: {}, body_json: "{}" })],
    ["duplicate JSON key", r => ({ ...r, body_json: '{"x":1,"x":2}' })],
    ["connect timeout", r => ({ ...r, connect_timeout: 0 })],
    ["request timeout", r => ({ ...r, request_timeout: -1 })]
];
const server = http.createServer((req, res) => { ++received; res.writeHead(400); res.end(); });
server.on("upgrade", (req, socket) => { ++received; socket.destroy(); });
let received = 0;
async function main() {
    await new Promise((resolve, reject) => server.once("error", reject).listen(0, "127.0.0.1", resolve));
    const port = String(server.address().port);
    const temporary = fs.mkdtempSync(path.join(consumer, "boundary-test-"));
    const file = path.join(temporary, "requests.jsonl");
    try {
        const cases = [];
        for (const body of [{ query: "q" }, { query: "q", texts: [] }, { query: "q", texts: [1] },
            { query: "q", texts: ["a"], documents: ["b"] }, { query: "q", texts: ["a"], top_n: -1 }]) {
            const request = { backend: "llama-cpp", operation: "rerank", body, host: "127.0.0.1", port };
            if (check(request)) throw new Error("SDK accepted invalid llama.cpp rerank");
            cases.push({ key: "llama-cpp/rerank", name: "invalid rerank", request });
        }
        for (const request of [
            { backend: "vllm", operation: "render", body: { messages: [] } },
            { backend: "vllm", operation: "render", path: "/v1/completions/render", body: { prompt: [-1] } },
            { backend: "vllm", operation: "derender", body: { generate_responses: [{ choices: [{ token_ids: [-1] }] }] } },
            { backend: "vllm", operation: "derender", body: { generate_responses: [{ choices: [{ token_ids: [1] }] }], prompt_tokens: [] } }
        ]) {
            if (check(request)) throw new Error("SDK accepted invalid " + request.operation);
            cases.push({ key: "vllm/" + request.operation, name: "invalid render context",
                request: { ...request, host: "127.0.0.1", port } });
        }
        {
            const base = { backend: "vllm", operation: "batch-chat", host: "127.0.0.1", port,
                body: { model: "m", messages: [[{ role: "user", content: "hello" }]] } };
            if (!check(base)) throw new Error("SDK rejected batch chat");
            for (const change of [{ messages: [] }, { messages: [[]] }, { messages: [[{ role: "user" }]] },
                { stream: true }, { tools: [] }, { use_beam_search: true }, { n: 2 }]) {
                const request = { ...base, body: { ...base.body, ...change } };
                if (check(request)) throw new Error("SDK accepted invalid batch chat");
                cases.push({ key: "vllm/batch-chat", name: "invalid batch chat", request });
            }
        }
        for (const [backend, operation, field] of [
            ["vllm", "video-stream", "events_file"],
            ["vllm", "video-stream-output", "controls_file"],
            ["vllm", "video-bodies", "frames"],
            ["vllm", "video-bodies", "intrinsics"],
            ["comfyui", "comfy", "upload"]
        ]) {
            const example = examples.find(item => item.backend === backend && item.operation === operation
                && Object.hasOwn(item.parameters || {}, field));
            if (!example) throw new Error("Missing media boundary example: " + field);
            const request = structuredClone(example);
            delete request.media[request.parameters[field]];
            // Published examples may contain file markers resolved by the example runner.
            for (const [name, value] of Object.entries(request.media))
                if (value.startsWith("@file:")) request.media[name] = "YQ==";
            request.host = "127.0.0.1";
            request.port = port;
            if (check(request)) throw new Error("SDK accepted missing media: " + field);
            cases.push({ key: backend + "/" + operation, name: "missing media." + field, request });
        }
        for (const [operation, field, invalid] of [
            ["video-stream", "events_file", [{ type: "video.query", text: "hello" }]],
            ["video-stream-output", "controls_file", [{ at: -1, event: { type: "session.ping" } }]]
        ]) {
            const example = examples.find(item => item.backend === "vllm" && item.operation === operation);
            const request = structuredClone(example);
            request.media[request.parameters[field]] = Buffer.from(JSON.stringify(invalid)).toString("base64");
            request.host = "127.0.0.1";
            request.port = port;
            if (check(request)) throw new Error("SDK accepted invalid video stream events: " + operation);
            cases.push({ key: "vllm/" + operation, name: "invalid event file", request });
        }
        for (const path of [undefined, "/api/v1/chat"]) {
            const base = { backend: "lm-studio", operation: "chat", host: "127.0.0.1", port,
                ...(path ? { parameters: { http_path: path } } : {}), body: { model: "m", input: "hello" } };
            if (!check({ ...base, model: "m" })) throw new Error("SDK rejected LM Studio native chat");
            for (const extra of [{ prompt: "ignored" }, { model: "other" }]) {
                const request = { ...base, ...extra };
                if (check(request)) throw new Error("SDK accepted conflicting LM Studio native chat");
                cases.push({ key: "lm-studio/chat", name: "native chat conflict", request });
            }
        }
        for (const backend of ["vllm", "text-generation-webui", "llama-cpp", "koboldcpp", "lm-studio"]) {
            const base = { backend, operation: "chat", host: "127.0.0.1", port,
                ...(backend === "lm-studio" ? { parameters: { http_path: "/v1/chat/completions" } } : {}) };
            const body = { model: "m", messages: [{ role: "user", content: "hello" }] };
            if (!check({ ...base, model: "m", body })) throw new Error("SDK rejected chat " + backend);
            for (const extra of [{ prompt: "ignored" }, { model: "other" }]) {
                const request = { ...base, body, ...extra };
                if (check(request)) throw new Error("SDK accepted conflicting chat " + backend);
                cases.push({ key: backend + "/chat", name: "conflicting chat input", request });
            }
        }
        for (const backend of ["ollama", "koboldcpp"]) {
            const native = backend === "koboldcpp" ? { parameters: { http_path: "/api/chat" } } : {};
            const base = { backend, operation: "chat", host: "127.0.0.1", port, ...native };
            const valid = { ...base, body: { model: "m", messages: [{ role: "user", content: "hello" }] } };
            if (!check(valid)) throw new Error("SDK rejected native chat " + backend);
            for (const body of [{}, { model: "m", messages: [] }, { model: "m", messages: [{}] },
                { model: "m", messages: [{ role: "user", content: 1 }] },
                { model: "m", messages: [{ role: "assistant", tool_calls: [{ function: { name: "f", arguments: [] } }] }] },
                { ...valid.body, tools: [{ type: "function", function: { name: "f" } }] }]) {
                for (const payload of [{ body }, { body_json: JSON.stringify(body) }]) {
                    const request = { ...base, ...payload };
                    if (check(request)) throw new Error("SDK accepted invalid native chat " + backend);
                    cases.push({ key: backend + "/chat", name: "native chat body", request });
                }
            }
            const generate = { backend, operation: "generate", host: "127.0.0.1", port,
                ...(backend === "koboldcpp" ? { parameters: { http_path: "/api/generate" } } : {}) };
            if (!check({ ...generate, model: "m", prompt: "hello" })) throw new Error("SDK rejected native generate");
            for (const body of [{}, { model: "m", prompt: 1 }, { model: "m", stream: "yes" }]) {
                const request = { ...generate, body };
                if (check(request)) throw new Error("SDK accepted invalid native generate " + backend);
                cases.push({ key: backend + "/generate", name: "native generate body", request });
            }
        }
        const editorBase = { backend: "style-bert-vits2", operation: "request", host: "127.0.0.1", port };
        const line = { model: "m", modelFile: "model", text: "hello", moraToneList: [{ mora: "a", tone: 0 }] };
        const editorCases = [
            ["/api/g2p", "POST", { text: "hello" }, [{}, { text: 1 }]],
            ["/api/normalize", "POST", { text: "hello" }, [{}, { text: null }]],
            ["/api/synthesis", "POST", line, [{ ...line, speed: 0 }, { ...line, language: "jp" },
                { ...line, moraToneList: [{ mora: "a", tone: 2 }] }]],
            ["/api/multi_synthesis", "POST", { lines: [line] }, [{ lines: [] },
                { lines: [{ ...line, silenceAfter: -1 }, line] }]],
            ["/api/user_dict_word", "POST", { surface: "a", pronunciation: "a", accent_type: 0 },
                [{ surface: "a", pronunciation: "a", accent_type: -1 }, { surface: "a", pronunciation: "a", accent_type: 0, priority: 11 }]],
            ["/api/user_dict_word/not-a-uuid", "PUT", { surface: "a", pronunciation: "a", accent_type: 0 }, []]
        ];
        for (const [path, method, body, invalid] of editorCases) {
            const base = { ...editorBase, path, method, body };
            const pathInvalid = path.endsWith("not-a-uuid");
            if (!pathInvalid && !check(base)) throw new Error("SDK rejected valid editor request " + path);
            for (const request of pathInvalid ? [base] : invalid.map(body => ({ ...base, body }))) {
                if (check(request)) throw new Error("SDK accepted invalid editor request " + path);
                cases.push({ key: path, name: "editor body", request });
                cases.push({ key: path, name: "editor JSON body", request: {
                    ...editorBase, path, method, body_json: JSON.stringify(request.body) } });
            }
        }
        // Style-Bert-VITS2 synthesis settings must never be silently ignored.
        const synthesisParameters = { target: "/voice", model_id: 1, speaker_id: 2, speaker_name: "speaker",
            language: "JP", assist_text: "example", assist_text_weight: 1.5, style: "Neutral",
            style_weight: 1, sdp_ratio: 0.2, noise: 0.6, noisew: 0.8, length: 1,
            auto_split: true, split_interval: 0.5, reference_audio_path: "/server/reference.wav" };
        const styleBase = { backend: "style-bert-vits2", operation: "synthesize", prompt: "hello",
            host: "127.0.0.1", port };
        for (const operation of ["synthesize", "phonemes", "audio-get"]) {
            const base = { backend: "style-bert-vits2", operation, host: "127.0.0.1", port };
            const field = operation === "audio-get" ? "audio_path" : "prompt";
            for (const value of [undefined, ""]) {
                const request = field === "prompt" ? { ...base, prompt: value }
                    : { ...base, parameters: value === undefined ? {} : { audio_path: value } };
                if (field === "prompt" && value === undefined) delete request.prompt;
                const schema = load("style-bert-vits2.json");
                if (check(request) || schemaValid(request, schema, schema))
                    throw new Error("Style-Bert-VITS2 accepted empty " + field);
                cases.push({ key: "style-bert-vits2/" + operation, name: "empty " + field, request });
            }
        }
        for (const parameters of [{}, { language: "" }, { language: "JP" }, { language: "EN" },
            { language: "ZH" }, { split_interval: 0 }, { model_id: 2147483647, speaker_id: 0 }]) {
            const request = { ...styleBase, parameters };
            const schema = load("style-bert-vits2.json");
            if (!check(request) || !schemaValid(request, schema, schema))
                throw new Error("Style-Bert-VITS2 valid language or interval rejected");
        }
        for (const parameters of [{ language: "invalid" }, { language: "jp" }, { split_interval: -0.01 },
            { model_id: -1 }, { speaker_id: -1 }, { model_id: 2147483648 }, { speaker_id: 1.5 }]) {
            const request = { ...styleBase, parameters };
            const schema = load("style-bert-vits2.json");
            if (check(request) || schemaValid(request, schema, schema))
                throw new Error("Style-Bert-VITS2 invalid language or interval accepted");
            cases.push({ key: "style-bert-vits2/synthesize", name: "language or interval", request });
        }
        for (const [name, value] of Object.entries(synthesisParameters)) {
            const valid = { backend: "style-bert-vits2", operation: "synthesize", prompt: "hello",
                host: "127.0.0.1", port, parameters: { [name]: value } };
            if (!check(valid)) throw new Error("SDK rejected synthesis parameter " + name);
            const schema = load("style-bert-vits2.json");
            if (!schemaValid(valid, schema, schema)) throw new Error("Schema rejected synthesis parameter " + name);
            for (const [backend, operation] of [["style-bert-vits2", "audio-get"],
                ["style-bert-vits2", "phonemes"], ["ollama", "generate"]]) {
                const request = { ...valid, backend, operation };
                if (check(request)) throw new Error("SDK accepted out-of-scope " + name);
                const scopedSchema = load(backend + ".json");
                if (schemaValid(request, scopedSchema, scopedSchema)) throw new Error("Schema accepted out-of-scope " + name);
                cases.push({ key: backend + "/" + operation, name: "out-of-scope " + name, request });
            }
        }
        for (const backend of ["style-bert-vits2", "ollama"]) {
            const request = { backend, operation: backend === "style-bert-vits2" ? "synthesize" : "generate",
                prompt: "hello", host: "127.0.0.1", port, parameters: { audio_path: "/server/audio.wav" } };
            if (check(request)) throw new Error("SDK accepted out-of-scope audio_path");
            cases.push({ key: backend, name: "out-of-scope audio_path", request });
        }
        for (const operation of ["synthesize", "audio-get", "sb-models", "sb-refresh", "sb-status", "phonemes"]) {
            for (const payload of [{ body: {} }, { body_json: "{}" }, { data_base64: "YQ==" }]) {
                const request = { backend: "style-bert-vits2", operation, host: "127.0.0.1", port, ...payload };
                if (check(request)) throw new Error("SDK accepted ignored body for " + operation);
                cases.push({ key: "style-bert-vits2/" + operation, name: "ignored body", request });
            }
        }
        for (const [key, example] of routes) {
            const base = { backend: example.backend, operation: example.operation, host: "127.0.0.1", port };
            if (example.action) base.action = example.action;
            const applicable = managedActions.has(example.backend + "/" + example.operation)
                ? [...mutations, ["unknown action", r => ({ ...r, action: "unknown-action" })]]
                : mutations;
            for (const [name, mutate] of applicable) {
                const request = mutate(base);
                if (check(request)) throw new Error("SDK validator accepted " + key + " / " + name);
                cases.push({ key, name, request });
            }
        }
        // Embedding adapter rejects these combinations before contacting any backend.
        for (const [backend, path] of [["lm-studio", "/api/v0/embeddings"],
            ["llama-cpp", "/embedding"], ["ollama", "/api/embeddings"],
            ["koboldcpp", "/api/extra/embeddings"]]) {
            const base = { backend, operation: "embeddings", host: "127.0.0.1", port,
                model: "m", parameters: { http_path: path } };
            const invalid = [
                ["multiple inputs", { ...base, inputs: ["a", "b"] }],
                ["reserved model", { ...base, prompt: "a", body: { model: "other" } }],
                ["conflicting input", { ...base, prompt: "a", body: { input: "b" } }]
            ];
            for (const [name, request] of invalid) {
                if (check(request)) throw new Error("SDK accepted " + backend + " / " + name);
                cases.push({ key: backend + "/embeddings", name, request });
            }
        }
        // Multipart validation must reject malformed requests before any HTTP request.
        for (const backend of ["vllm", "text-generation-webui", "ollama", "koboldcpp"]) {
            const base = { backend, operation: "transcribe", host: "127.0.0.1", port,
                model: "m", filename: "audio.wav", data_base64: "YQ==" };
            const invalid = [
                ["reserved file", { ...base, body: { file: "other" } }],
                ["reserved model", { ...base, body: { model: "other" } }],
                ["unsafe field", { ...base, body: { "bad\nname": "value" } }],
                ["timestamp conflict", { ...base, body: { timestamp_granularities: ["word"], "timestamp_granularities[]": "word" } }]
            ];
            for (const [name, request] of invalid) {
                if (check(request)) throw new Error("SDK accepted " + backend + " transcription / " + name);
                cases.push({ key: backend + "/transcribe", name, request });
            }
        }
        for (const backend of ["vllm", "ollama"]) {
            const base = { backend, operation: "translate", host: "127.0.0.1", port, model: "m" };
            for (const [name, request] of [
                ["missing audio", base],
                ["missing media", { ...base, parameters: { audio: "missing.wav" }, media: { "a.wav": "YQ==" } }]
            ]) {
                if (check(request)) throw new Error("SDK accepted " + backend + " translation / " + name);
                cases.push({ key: backend + "/translate", name, request });
            }
        }
        // Use actual published bodies for required-field omissions. Select fields
        // from the installed schema, including action-specific conditions.
        for (const example of examples) {
            if (!example.body || typeof example.body !== "object" || Array.isArray(example.body)) continue;
            const schema = load(example.backend + ".json").oneOf.find(rule =>
                rule.properties.operation.const === example.operation);
            const required = new Set(schema.properties.body?.required || []);
            for (const condition of schema.allOf || []) {
                if (example.action && condition.if?.properties?.action?.const === example.action)
                    for (const field of condition.then?.properties?.body?.required || []) required.add(field);
            }
            for (const field of required) {
                if (!Object.hasOwn(example.body, field)) continue;
                const request = structuredClone(example);
                delete request.body[field];
                if (check(request))
                    throw new Error("SDK validator accepted missing required field " +
                        [example.backend, example.operation, example.action || "", field].join("/"));
                request.host = "127.0.0.1";
                request.port = port;
                // Avoid unresolved file markers in the example runner.
                if (JSON.stringify(request).includes("@file:")) continue;
                cases.push({ key: [example.backend, example.operation, example.action || ""].join("/"),
                    name: "missing body." + field, request });
            }
        }
        fs.writeFileSync(file, cases.map(c => JSON.stringify(c.request)).join("\n") + "\n");
        let next = 0;
        async function worker() {
            while (next < cases.length) {
                const index = next++;
                const result = await new Promise((resolve, reject) => {
                    const executable = path.join(consumer, "hermit_execute_example" + (process.platform === "win32" ? ".exe" : ""));
                    const child = spawn(executable, [dll, file, String(index + 1)], { stdio: ["ignore", "pipe", "pipe"] });
                    let stdout = "", stderr = "";
                    const timer = setTimeout(() => child.kill(), 15000);
                    child.stdout.on("data", data => { stdout += data; });
                    child.stderr.on("data", data => { stderr += data; });
                    child.once("error", reject);
                    child.once("close", code => { clearTimeout(timer); resolve({ code, stdout, stderr }); });
                });
                if (result.code !== 1 || result.stdout || !/Hermit status 1, HTTP 0/.test(result.stderr))
                    throw new Error("DLL boundary failed " + cases[index].key + " / " + cases[index].name);
            }
        }
        // Wait for every worker before removing the shared request file.
        const outcomes = await Promise.allSettled(Array.from({ length: 6 }, worker));
        const failure = outcomes.find(outcome => outcome.status === "rejected");
        if (failure) throw failure.reason;
        if (received) throw new Error("Invalid requests reached the loopback server");
        console.log("SDK and DLL rejected " + cases.length + " boundary cases across " + routes.size + " routes and actions.");
    } finally {
        fs.rmSync(temporary, { recursive: true, force: true });
        server.close();
    }
}
main().catch(error => { console.error(error.message); process.exitCode = 1; });
