const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const encodedJson = value => Buffer.from(JSON.stringify(value)).toString("base64");
const read = name => fs.readFileSync(path.join(root, name), "utf8").replace(/\r\n/g, "\n");
const reference = read("docs/DLL_OPERATION_REFERENCE.md");
const recipes = [];
const groups = {
    text: ["generate", "chat", "completion", "infill", "responses", "ollama-response", "compact", "messages",
        "count-message-tokens", "count-response-tokens", "count-chat-tokens", "apply-template", "vertex-predict",
        "token-generation", "cohere-chat", "cohere-chat-stream", "cohere-embed", "batch-chat", "render", "derender",
        "decision", "systemone", "score", "generative-score", "rerank", "pooling", "classify", "moderations",
        "logits", "chat-prompt", "tg-image", "embeddings", "kc-generation-stream", "kc-generation", "json-to-grammar", "mcp"],
    tokens: ["tokenize", "detokenize"],
    management: ["model", "lora", "slot", "storage-settings", "task-create", "task-events", "task-output", "task-stop", "tools-call", "server-action", "admin-state", "server-feature", "reload-config", "response-cancel",
        "stream-control", "stream-lookup", "stream-cancel", "stream-resume", "blob-check", "create-blob",
        "web-search", "web-fetch", "get-model", "show-model", "router-models"],
    media: ["speech", "tts", "synthesize", "audio-get", "transcribe", "translate", "transcribe-realtime",
        "sd-generate", "image", "image-edit", "image-segment", "image-interrogate", "image-upscale",
        "image-upscale-batch", "audio-generate", "speech-batch", "voice-upload", "voice-delete",
        "music", "music-transcribe", "music-prepare", "video", "video-sync", "video-download",
        "video-segment", "video-depth", "video-bodies", "video-get", "video-delete", "comfy-generate"],
    transport: ["request", "stream", "websocket", "websocket-handshake", "router-model-events", "duplex",
        "openpi-session", "video-stream", "video-stream-output", "speech-stream", "gradio", "comfy", "stable-diffusion-api"]
};
const query = ["models", "health", "metrics", "slots", "tools-list", "properties", "version", "usage", "balance", "cloud-status", "response-get",
    "account", "signout", "disconnect", "recommendations", "running-models", "voices", "image-progress",
    "image-result", "image-options", "image-models", "image-loras", "image-samplers", "image-schedulers",
    "image-upscalers", "image-latent-upscale-modes", "video-list", "sb-models", "sb-refresh", "sb-status",
    "phonemes", "loras", "model-info", "billing", "stop", "info", "admin-options"];
const unclassified = new Set();
const category = name => {
    const matches = Object.entries(groups).filter(([, names]) => names.includes(name)).map(([key]) => key);
    if (query.includes(name)) matches.push("query");
    if (matches.length !== 1) unclassified.add(name + ": " + matches);
    return matches[0] || "unclassified";
};
const bodies = {
    generate: { model: "MODEL", prompt: "Hello", stream: false },
    chat: { model: "MODEL", messages: [{ role: "user", content: "Hello" }], stream: false },
    completion: { prompt: "Hello", stream: false }, infill: { input_prefix: "Hello", input_suffix: " world" },
    responses: { model: "MODEL", input: "Hello" }, "ollama-response": { model: "MODEL", input: "Hello" },
    compact: { model: "MODEL", input: "Hello" },
    "response-get": { response_id: "RESPONSE_ID" }, "response-cancel": { response_id: "RESPONSE_ID" },
    messages: { model: "MODEL", max_tokens: 32, messages: [{ role: "user", content: "Hello" }] },
    "count-message-tokens": { model: "MODEL", messages: [{ role: "user", content: "Hello" }] },
    "count-response-tokens": { model: "MODEL", input: "Hello" },
    "count-chat-tokens": { model: "MODEL", messages: [{ role: "user", content: "Hello" }] },
    "apply-template": { messages: [{ role: "user", content: "Hello" }] },
    "vertex-predict": { instances: [{ "@requestFormat": "chat", content: "Hello" }] },
    rerank: { model: "MODEL", query: "Hello", documents: ["Hello", "World"] },
    pooling: { model: "MODEL", input: "Hello" }, classify: { model: "MODEL", input: "Hello" },
    score: { model: "MODEL", queries: "Hello", documents: ["World"] },
    "generative-score": { model: "MODEL", query: "Hello", items: ["World"], label_token_ids: [1] },
    "batch-chat": { model: "MODEL", messages: [[{ role: "user", content: "Hello" }]] },
    render: { model: "MODEL", messages: [{ role: "user", content: "Hello" }] },
    derender: { generate_responses: [{ choices: [{ token_ids: [1, 2] }] }] },
    "token-generation": { model: "MODEL", token_ids: [1, 2], sampling_params: {} },
    "cohere-chat": { model: "MODEL", messages: [{ role: "user", content: "Hello" }] },
    "cohere-chat-stream": { model: "MODEL", messages: [{ role: "user", content: "Hello" }], stream: true },
    "cohere-embed": { model: "MODEL", texts: ["Hello"] },
    "systemone": { model: "MODEL", state: "Hello", questions: { question: { type: "noul", instructions: "Continue" } } },
    decision: { model: "MODEL", input: "Hello", questions: [{ type: "predicate", instructions: "Is it a greeting?" }] },
    moderations: { model: "MODEL", input: "Hello" }, logits: { prompt: "Hello" },
    "chat-prompt": { messages: [{ role: "user", content: "Hello" }] },
    "tg-image": { prompt: "A landscape" }, "json-to-grammar": { schema: { type: "object" } },
    mcp: { jsonrpc: "2.0", id: 1, method: "tools/list" },
    "stream-control": { id: "ID", action: "reasoning_end" }, "stream-lookup": { conversation_ids: ["ID"] },
    "task-create": { conv_id: "CONVERSATION_ID", from_exec_id: 1 },
    "tools-call": { tool: "get_info", params: {} },
    "task-events": { conversation_ids: ["CONVERSATION_ID"] },
    "task-output": { conv_id: "CONVERSATION_ID", id: 1, from: 0 },
    "task-stop": { conv_id: "CONVERSATION_ID", id: 1 }
};
function make(backend, operation) {
    const r = { backend, operation };
    if (backend === "ollama" && ["usage", "balance"].includes(operation)) {
        r.host = "https://ollama.com";
        // Supply the credential at execution time with --key-env.
    }
    if (bodies[operation]) r.body = bodies[operation];
    if (operation === "embeddings") { r.model = "MODEL"; r.prompt = "Hello"; }
    if (operation === "tokenize") r.prompt = "Hello";
    if (operation === "detokenize") r.tokens = [1, 2];
    if (operation === "info" && backend === "koboldcpp") r.action = "info";
    if (operation === "health" && backend === "vllm") r.action = "check";
    if (operation === "health" && backend === "ollama") r.method = "GET";
    if (operation === "chat" && backend === "lm-studio") r.body = { model: "MODEL", input: "Hello", stream: false };
    if (operation === "disconnect") r.parameters = { account_key: "REPLACE_KEY_ID" };
    if (["model", "lora", "slot", "storage-settings", "server-action", "admin-state", "server-feature", "kc-generation",
        "kc-generation-stream", "comfy", "stable-diffusion-api", "gradio"].includes(operation)) {
        const action = {
            model: backend === "ollama" ? "pull" : "load", lora: backend === "llama-cpp" ? "set" : "load",
            slot: "erase", "storage-settings": "get", "server-action": "ping", "admin-state": "check", "server-feature": "shared-story-status",
            "kc-generation": "check", "kc-generation-stream": "check", comfy: "system-stats",
            "stable-diffusion-api": "progress", gradio: "gradio-call"
        }[operation];
        r.action = action;
        if (operation === "model") {
            if (backend === "ollama") r.body = { model: "MODEL" };
            else if (backend === "llama-cpp") r.model = "MODEL";
            else if (backend === "lm-studio") r.body = { model: "MODEL" };
            else r.body = { model_name: "MODEL" };
        }
        if (operation === "lora") r.body = backend === "llama-cpp" ? [{ id: 0, scale: 1 }] :
            backend === "vllm" ? { lora_name: "adapter", lora_path: "/server/adapter" } : { lora_names: ["adapter"] };
        if (operation === "slot") r.parameters = { slot_id: 0 };
        if (operation === "storage-settings") delete r.body;
        if (operation === "admin-state") { /* Supply --key-env at execution time. */ }
        if (operation === "gradio") { r.body = ["Hello"]; r.parameters = { gradio_api_name: "predict" }; }
    }
    if (["request", "stream", "websocket", "websocket-handshake"].includes(operation)) {
        const modelRoutes = { ollama: "/api/tags", "llama-cpp": "/models", vllm: "/v1/models",
            "lm-studio": "/api/v1/models", "text-generation-webui": "/v1/internal/model/list",
            koboldcpp: "/api/tags", "stable-diffusion-webui": "/sdapi/v1/options",
            comfyui: "/system_stats", "style-bert-vits2": "/status" };
        r.path = operation.startsWith("websocket") ? "/events" : modelRoutes[backend];
        if (!operation.startsWith("websocket")) r.method = "GET";
    }
    if (operation === "stream-resume" || operation === "stream-cancel") r.parameters = { conversation_id: "ID" };
    if (operation === "blob-check" || operation === "create-blob") {
        r.parameters = { digest: "sha256:" + "0".repeat(64) };
        if (operation === "create-blob") r.data_base64 = "YQ==";
    }
    if (["web-search", "web-fetch", "reload-config"].includes(operation))
        r.parameters = operation === "web-search" ? { query: "Hello" } :
            operation === "web-fetch" ? { url: "https://example.com" } : { config_filename: "config.json" };
    if (backend === "ollama" && ["web-search", "web-fetch"].includes(operation)) r.parameters.web_target = "local";
    if (["get-model", "show-model"].includes(operation)) r.model = "MODEL";
    if (["speech", "tts", "audio-generate", "speech-batch", "speech-stream"].includes(operation))
        r.body = { model: "MODEL", input: "Hello", voice: "VOICE" };
    if (operation === "synthesize" || operation === "phonemes" || operation === "sd-generate") r.prompt = "Hello";
    if (backend === "style-bert-vits2" && operation === "synthesize")
        r.parameters = { model_name: "MODEL", encoding: "utf-8" };
    if (operation === "audio-get") r.parameters = { audio_path: "/server/audio.wav" };
    if (operation === "sd-generate") { r.parameters = { negative_prompt: "blur" }; r.body = { steps: 20 }; }
    if (operation === "comfy-generate") r.body = {
        "1": { class_type: "CheckpointLoaderSimple", inputs: { ckpt_name: "MODEL.safetensors" } },
        "2": { class_type: "CLIPTextEncode", inputs: { text: "A landscape", clip: ["1", 1] } },
        "3": { class_type: "CLIPTextEncode", inputs: { text: "blur", clip: ["1", 1] } },
        "4": { class_type: "EmptyLatentImage", inputs: { width: 512, height: 512, batch_size: 1 } },
        "5": { class_type: "KSampler", inputs: { seed: 1, steps: 20, cfg: 8, sampler_name: "euler",
            scheduler: "normal", denoise: 1, model: ["1", 0], positive: ["2", 0], negative: ["3", 0], latent_image: ["4", 0] } },
        "6": { class_type: "VAEDecode", inputs: { samples: ["5", 0], vae: ["1", 2] } },
        "7": { class_type: "SaveImage", inputs: { filename_prefix: "Hermit", images: ["6", 0] } }
    };
    if (operation === "transcribe") {
        r.data_base64 = backend === "llama-cpp" ? "@file:multipart" : "@file:audio";
        if (backend === "llama-cpp") r.content_type = "multipart/form-data; boundary=REPLACE_BOUNDARY";
        else r.filename = "input.wav";
        if (operation !== "music-transcribe") r.model = "MODEL";
    }
    if (["translate", "transcribe-realtime", "music-transcribe"].includes(operation)) {
        const raw = operation === "transcribe-realtime";
        const name = raw ? "input.pcm" : "input.wav";
        r.media = { [name]: raw ? "@file:pcm" : "@file:audio" };
        r.parameters = { audio: name };
        r.model = "MODEL";
    }
    if (["image-edit", "image-segment", "image-interrogate", "image-upscale", "image-upscale-batch"].includes(operation)) {
        r.media = { "input.png": "@file:image" }; r.parameters = operation === "image-upscale-batch" ?
            { images: ["input.png"] } : { image: "input.png" }; r.body = { model: "MODEL", prompt: "Hello" };
    }
    if (operation === "image-interrogate") r.body = { model: "clip" };
    if (operation === "image-upscale" || operation === "image-upscale-batch") {
        delete r.body;
        if (operation === "image-upscale-batch") {
            r.media["second.png"] = "@file:image";
            r.parameters.images = ["input.png", "second.png"];
        }
    }
    if (operation === "image-result") r.body = { genkey: "REPLACE_KEY" };
    if (operation === "render") r.path = "/v1/chat/completions/render";
    if (operation === "derender") r.path = "/v1/completions/derender";
    if (["image", "video", "video-sync", "music", "music-prepare"].includes(operation)) r.body = { model: "MODEL", prompt: "Hello" };
    if (operation === "music-prepare") r.body = { caption: "A short melody" };
    if (["video-download", "video-get", "video-delete"].includes(operation)) r.parameters = { video_id: "ID" };
    if (["video-segment", "video-depth", "video-bodies", "video-stream", "video-stream-output"].includes(operation)) {
        r.media = { "input.mp4": "@file:video" }; r.parameters = { video: "input.mp4" };
        if (operation === "video-depth" || operation === "video-bodies") {
            if (operation === "video-bodies") {
                r.media["frames.json"] = encodedJson([{ frame_index: 0, instances: [{ id: 0, box: [0, 0, 10, 10] }] }]);
                r.parameters.frames = "frames.json";
                r.media["intrinsics.json"] = encodedJson([[1, 0, 0], [0, 1, 0], [0, 0, 1]]);
                r.parameters.intrinsics = "intrinsics.json";
            }
        }
        if (operation === "video-stream" || operation === "video-stream-output") {
            delete r.parameters.video;
            delete r.media["input.mp4"];
            const events = operation === "video-stream";
            const name = events ? "events.json" : "controls.json";
            r.media[name] = events ? encodedJson([{ type: "video.frame", data: "YQ==" },
                { type: "video.query", text: "Describe this frame" }]) : encodedJson([]);
            r.parameters[events ? "events_file" : "controls_file"] = name;
        }
        if (operation === "video-segment") r.body = { prompt: "person" };
        if (operation === "video-stream-output") r.body = { prompt: "A landscape" };
    }
    if (operation === "voice-upload") {
        r.media = { "input.wav": "@file:audio" }; r.parameters = { audio: "input.wav", voice: "VOICE", consent: "CONSENT" };
    }
    if (operation === "voice-delete") r.parameters = { voice: "VOICE" };
    if (operation === "duplex") {
        r.model = "MODEL";
        r.body = {};
        r.messages = [{ text: '{"type":"input_text","text":"Hello"}' }];
    }
    if (operation === "openpi-session") r.body = { requests: [{ endpoint: "reset" }] };
    if (operation === "speech-stream") { delete r.body; r.prompt = "Hello"; r.model = "MODEL"; }
    if (operation === "speech-batch") r.body = { items: [{ input: "Hello", voice: "VOICE" }] };
    if (operation === "kc-generation" || operation === "kc-generation-stream") {
        if (operation === "kc-generation-stream") {
            delete r.action;
            r.body = { prompt: "Hello" };
        } else {
            delete r.body;
            r.action = "check";
        }
    }
    if (operation === "stream-resume") r.parameters.offset = 0;
    if (operation === "music") { r.media = { "input.wav": "@file:audio" }; r.parameters = { audio: "input.wav" }; }
    if (operation === "video" || operation === "video-sync") {
        r.media = { "input.png": "@file:image" };
        r.parameters = { uploads: ["input_reference=input.png"] };
    }
    return r;
}
const rows = [];
for (const line of reference.split(/\r?\n/)) {
    const match = line.match(/^\| `([a-z0-9-]+)` \| ([^|]+) \|/);
    if (!match) continue;
    const [, operation, names] = match;
    let backends = names.trim().split("、");
    const all = ["ollama", "llama-cpp", "vllm", "lm-studio", "text-generation-webui", "koboldcpp",
        "style-bert-vits2", "stable-diffusion-webui", "comfyui"];
    if (names.trim() === "全 backend") backends = all;
    if (names.trim() === "comfyui 以外") backends = all.filter(b => b !== "comfyui");
    if (names.includes("text backend")) backends = [...all.slice(0, 6), ...(operation === "websocket-handshake" ? ["style-bert-vits2"] : [])];
    if (operation === "lora") backends.push("llama-cpp");
    for (const backend of backends) {
        if (!all.includes(backend)) throw new Error("Unknown backend " + backend);
        if (operation !== "comfy" && operation !== "stable-diffusion-api")
            rows.push({ category: category(operation), request: make(backend, operation) });
    }
}
for (const [operation, paths] of Object.entries({
    models: ["/api/v0/models", "/v1/models"],
    embeddings: ["/api/v0/embeddings"],
    generate: ["/api/v0/completions"],
    chat: ["/v1/chat/completions", "/api/v0/chat/completions"]
})) {
    for (const http_path of paths) {
        const request = make("lm-studio", operation);
        request.parameters = { http_path };
        if (operation === "chat") request.body = bodies.chat;
        rows.push({ category: category(operation), request });
    }
}
rows.push({ category: "query", request: { backend: "text-generation-webui", operation: "models",
    parameters: { http_path: "/v1/models" } } });
for (const [operation, http_path] of [["usage", "/api/usage"], ["balance", "/api/balance"]])
    rows.push({ category: "query", request: { backend: "ollama", operation, parameters: { http_path } } });
rows.push({ category: "media", request: { backend: "koboldcpp", operation: "tts",
    parameters: { http_path: "/voice/vits" }, body: { text: "Hello" } } });
// The separately hosted Style-Bert-VITS2 Editor uses the generic HTTP
// operation. Include its concrete routes alongside the server examples.
const editorId = "00000000-0000-0000-0000-000000000001";
const editorLine = { model: "MODEL", modelFile: "MODEL_FILE", text: "Hello",
    moraToneList: [{ mora: "ハ", tone: 0 }] };
const editorWord = { surface: "例", pronunciation: "レイ", accent_type: 0 };
for (const [method, path, body] of [
    ["GET", "/api/version"], ["POST", "/api/g2p", { text: "Hello" }],
    ["POST", "/api/normalize", { text: "Hello" }], ["GET", "/api/models_info"],
    ["POST", "/api/synthesis", editorLine], ["POST", "/api/multi_synthesis", { lines: [editorLine] }],
    ["GET", "/api/user_dict"], ["POST", "/api/user_dict_word", editorWord],
    ["PUT", "/api/user_dict_word/" + editorId, editorWord], ["DELETE", "/api/user_dict_word/" + editorId]
]) rows.push({ category: "management", request: { backend: "style-bert-vits2", operation: "request",
    path, method, ...(body ? { body } : {}) } });
// Additional modes share the same operation and backend as the primary example.
rows.push({ category: "text", request: { backend: "ollama", operation: "generate",
    body: { model: "MODEL", prompt: "Hello", stream: true } } });
// Include a callback example for each supported streaming variant. Audio inputs
// retain their file markers and are supplied through --file by the consumer.
for (const { request } of [...rows]) {
    const { backend, operation } = request;
    if ((operation === "speech" && ["ollama", "llama-cpp", "vllm"].includes(backend))
        || (operation === "tts" && backend === "llama-cpp" && !request.data_base64)) {
        const streaming = operation === "speech" && backend !== "vllm" ? { stream_format: "audio" } : { stream: true };
        rows.push({ category: category(operation), request: { ...request, body: { ...request.body, ...streaming } } });
        if (operation === "speech" && backend === "vllm")
            rows.push({ category: category(operation), request: { ...request, body: { ...request.body, stream_format: "audio" } } });
        continue;
    }
    if (operation === "response-get") {
        rows.push({ category: category(operation), request: { ...request,
            body: { ...request.body, stream: true, starting_after: 0 } } });
        continue;
    }
    if (!["generate", "chat", "completion", "infill", "responses", "ollama-response", "messages", "transcribe", "translate", "token-generation"].includes(operation)) continue;
    if (operation === "generate" && backend === "ollama") continue;
    if (["transcribe", "translate"].includes(operation) && !["ollama", "vllm"].includes(backend)) continue;
    const body = { ...(request.body || {}), stream: true };
    rows.push({ category: category(operation), request: { ...request, body } });
}
for (const request of [
    ...["create", "delete", "push"].map(action => ({ backend: "ollama", operation: "model", action, body: { model: "MODEL" } })),
    { backend: "ollama", operation: "model", action: "copy", body: { source: "MODEL", destination: "COPY" } },
    { backend: "llama-cpp", operation: "model", action: "unload", model: "MODEL" },
    { backend: "llama-cpp", operation: "model", action: "download", body: { model: "MODEL" } },
    { backend: "llama-cpp", operation: "model", action: "delete", model: "MODEL" },
    { backend: "lm-studio", operation: "model", action: "unload", body: { instance_id: "INSTANCE" } },
    { backend: "lm-studio", operation: "model", action: "download", body: { model: "MODEL" } },
    { backend: "lm-studio", operation: "model", action: "download-status", body: { job_id: "JOB" } },
    { backend: "text-generation-webui", operation: "model", action: "unload" },
    { backend: "llama-cpp", operation: "storage-settings", action: "set", body: { theme: "dark" } },
    ...["save", "restore"].map(action => ({ backend: "llama-cpp", operation: "slot", action,
        parameters: { slot_id: 0, slot_file: "example.bin" } })),
    { backend: "vllm", operation: "lora", action: "unload", body: { lora_name: "adapter" } },
    { backend: "text-generation-webui", operation: "lora", action: "unload" },
    { backend: "koboldcpp", operation: "admin-state", action: "save", body: { slot: 0 } },
    { backend: "koboldcpp", operation: "kc-generation", action: "abort" }
]) rows.push({ category: "management", request });
for (const request of [
    ...["load", "sagemaker-load", "sagemaker-unload"].map(action => ({
        backend: "vllm", operation: "lora", action, body: { lora_name: "adapter", lora_path: "/server/adapter" }
    })).slice(1),
    ...["load", "clear"].map(action => ({
        backend: "koboldcpp", operation: "admin-state", action, ...(action === "load" ? { body: { slot: 0 } } : {})
    })),
    { backend: "koboldcpp", operation: "kc-generation", action: "logprobs" },
    ...["shared-story-get", "server-saves-list", "server-shutdown"].map(action => ({
        backend: "koboldcpp", operation: "server-feature", action
    })),
    { backend: "koboldcpp", operation: "server-feature", action: "shared-story-set",
        body: { full_update: true, sender: "example", data_format: "text", data: "Hello" } },
    { backend: "koboldcpp", operation: "server-feature", action: "server-saves-load", body: { slot: "example" } },
    { backend: "koboldcpp", operation: "server-feature", action: "server-saves-save",
        body: { slot: "example", format: "json", title: "Example", data: "{}" } },
    { backend: "stable-diffusion-webui", operation: "gradio", action: "gradio", body: ["Hello"],
        parameters: { gradio_api_name: "predict" } }
]) rows.push({ category: "management", request });
const serverActions = ["version", "load", "metrics", "kv-event-sources", "tokenizer-info", "info", "resume", "world-size",
    "is-paused", "weight-info", "is-sleeping", "wake-up", "reset-mm-cache", "reset-encoder-cache",
    "checkpoint-status", "checkpoint-restore", "invocations", "run", "scale-elastic-ep", "is-scaling-elastic-ep",
    "fault-tolerance-apply", "fault-tolerance-status", "weight-checker", "start-profile", "stop-profile",
    "init-weight-transfer", "start-weight-update", "start-draft-weight-update", "update-weights",
    "finish-weight-update", "set-weight-version", "shutdown-weight-transfer", "abort-requests",
    "abort-token-requests", "collective-rpc", "pause", "sleep", "release-kv-cache", "reset-prefix-cache",
    "checkpoint-prepare", "omni-sleep", "omni-wake-up"];
for (const action of serverActions) {
    const request = { backend: "vllm", operation: "server-action", action };
    if (action === "abort-requests" || action === "abort-token-requests") request.parameters = { abort_request_ids: ["REPLACE_ID"] };
    if (action === "info") request.parameters = { server_info_format: "text" };
    const bodies = {
        invocations: {}, run: { stage_input: {} }, "scale-elastic-ep": { new_data_parallel_size: 1 },
        "fault-tolerance-apply": { instruction: "retry", request_id: "REPLACE_ID" },
        "weight-checker": { action: "checksum" }, "init-weight-transfer": { init_info: {} },
        "update-weights": { update_info: {} }, "set-weight-version": { new_version: "example" },
        "collective-rpc": { method: "example" }, "omni-sleep": { stage_ids: [0], level: 1 },
        "omni-wake-up": { stage_ids: [0] }
    };
    if (bodies[action]) request.body = bodies[action];
    rows.push({ category: "management", request });
}
const id = "00000000-0000-0000-0000-000000000000";
const comfyActions = {
    "deploy-bundle": { headers: { "X-API-Key": "REPLACE_API_KEY" }, body: { name: "Example", workflow: {} } },
    "chat-create": { body: { filename: "example" } },
    "chat-history": { body: { filename: "example" } },
    "chat-waiting": { body: { client_id: "REPLACE_CLIENT_ID" } },
    "chat-input": { body: { prompt_id: "REPLACE_PROMPT_ID", request_id: "REPLACE_REQUEST_ID",
        client_id: "REPLACE_CLIENT_ID", text: "Hello" } },
    "chat-reset": { body: { filename: "example" } },
    "queue-update": { body: { delete: ["REPLACE_PROMPT_ID"] } },
    "history-item": { parameters: { prompt_id: "REPLACE_PROMPT_ID" } },
    "history-update": { body: { delete: ["REPLACE_PROMPT_ID"] } },
    subgraph: { parameters: { subgraph_id: "REPLACE_ID" } },
    "models-folder": { parameters: { model_folder: "checkpoints" } },
    "models-experimental-folder": { parameters: { model_folder: "checkpoints" } },
    "model-preview": { parameters: { model_folder: "checkpoints", model_path_index: "0", model_file: "model.safetensors" } },
    "upload-image": { media: { "input.png": "@file:image" }, parameters: { upload: "input.png" } },
    "upload-mask": { media: { "input.png": "@file:image" }, parameters: { upload: "input.png" }, body: { original_ref: { filename: "source.png" } } },
    "asset-hash-exists": { parameters: { asset_hash: "blake3:" + "0".repeat(64) } },
    "asset-update": { parameters: { asset_id: id }, body: { name: "Example" } },
    "asset-tags-add": { parameters: { asset_id: id }, body: { tags: ["example"] } },
    "asset-tags-remove": { parameters: { asset_id: id }, body: { tags: ["example"] } },
    "asset-upload": { media: { "input.png": "@file:image" }, parameters: { upload: "input.png" }, body: { name: "Example", tags: ["input"] } },
    "asset-create-from-hash": { body: { hash: "blake3:" + "0".repeat(64) } },
    "asset-export": { body: { asset_ids: [id] } },
    "asset-export-status": { parameters: { task_id: id } },
    "asset-export-url": { parameters: { export_name: "example.zip" } },
    "asset-export-download": { parameters: { export_name: "example.zip" } },
    view: { body: { filename: "example.png", type: "output" } },
    "view-metadata": { parameters: { metadata_folder: "checkpoints" }, body: { filename: "model.safetensors" } },
    "user-create": { body: { username: "example" } },
    "settings-set": { body: { "Comfy.ColorPalette": "dark" } },
    "userdata-list": { body: { dir: "example" } },
    "userdata-get": { parameters: { userdata_path: "example.json" } },
    "userdata-put": { parameters: { userdata_path: "example.json", upload: "example.json" }, media: { "example.json": "e30=" } },
    "userdata-delete": { parameters: { userdata_path: "example.json" } },
    "userdata-move": { parameters: { userdata_path: "example.json", userdata_destination: "renamed.json" } },
    job: { parameters: { prompt_id: id } },
    "job-cancel": { parameters: { prompt_id: id } },
    "jobs-cancel": { body: { job_ids: [id] } },
    "template-file": { parameters: { template_path: "example/template.json" } }
};
for (const action of ["asset-get", "asset-content", "asset-delete"]) comfyActions[action] = { parameters: { asset_id: id } };
const sdActions = {
    "gradio-reset": { body: { session_hash: "REPLACE_SESSION", fn_index: 0 } },
    interrogate: { body: { image: "@file:image", model: "clip" } },
    "extra-single-image": { body: { image: "@file:image" } },
    "extra-batch-images": { body: { imageList: [{ name: "input.png", data: "@file:image" }] } },
    "png-info": { body: { image: "@file:image" } },
    "options-set": { body: { samples_format: "png" } },
    "create-embedding": { body: { name: "example" } },
    "create-hypernetwork": { body: { name: "example" } },
    "train-embedding": { body: { embedding_name: "example", dataset_directory: "/server/dataset" } },
    "train-hypernetwork": { body: { hypernetwork_name: "example", dataset_directory: "/server/dataset" } },
    "internal-progress": { body: { id_task: "REPLACE_TASK_ID" } }
};
const actionReference = read("docs/DLL_ACTION_REFERENCE.md");
for (const [heading, backend, operation, examples] of [
    ["comfy", "comfyui", "comfy", comfyActions],
    ["stable-diffusion-api", "stable-diffusion-webui", "stable-diffusion-api", sdActions]
]) {
    const section = actionReference.split("## " + heading + "\n")[1]?.split("\n## ")[0];
    if (!section) throw new Error("Missing action section " + heading);
    const actions = [...section.matchAll(/^\| `([a-z0-9-]+)` \|/gm)].map(m => m[1]);
    for (const action of actions)
        rows.push({ category: "management", request: { backend, operation, action, ...examples[action] } });
}
const requests = rows.map(row => JSON.stringify(row.request)).join("\n") + "\n";
if (unclassified.size) throw new Error("Classification errors: " + [...unclassified].join("; "));
const index = ["# SDK サンプル用途索引", "",
    "[execute.cpp](../library/examples/execute.cpp) は [requests.jsonl](../library/examples/requests.jsonl) の行を実行します。MODEL、ID、VOICE、server path、media は利用環境の値へ置き換えてください。以下は入力テンプレートです。実行方法は [SDK 実行サンプル](DLL_EXAMPLES.md)、実行条件は [backend 契約](DLL_BACKEND_CONTRACTS.md) と [操作仕様](DLL_OPERATION_REFERENCE.md) を参照してください。", "",
    "| 行 | 用途 | backend | operation | action |", "| --- | --- | --- | --- | --- |",
    ...rows.map((row, i) => `| ${i + 1} | ${row.category} | ${row.request.backend} | ${row.request.operation} | ${row.request.action || "—"} |`), ""].join("\n");
for (const [file, content] of [["library/examples/requests.jsonl", requests], ["docs/DLL_EXAMPLE_INDEX.md", index]]) {
    if (process.argv.includes("--check")) {
        if (read(file).replace(/\r\n/g, "\n") !== content) throw new Error(file + " is stale");
    } else fs.writeFileSync(path.join(root, file), content);
}
