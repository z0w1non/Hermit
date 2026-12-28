const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const read = name => fs.readFileSync(path.join(root, name), "utf8").replace(/\r\n/g, "\n");
const backends = ["text-generation-webui", "koboldcpp", "lm-studio", "vllm", "llama-cpp",
    "ollama", "style-bert-vits2", "stable-diffusion-webui", "comfyui"];
const string = { type: "string" };
const nonempty = { type: "string", minLength: 1 };
const strings = { type: "array", items: string };
const integer = { type: "integer" };
const unsigned = { type: "integer", minimum: 0 };
const boolean = { type: "boolean" };
const number = { type: "number" };
const parameters = {};
const source = read("library/hermit_library.cpp");
const names = source.split("const std::vector<std::string> parameter_names{")[1].split("};")[0];
for (const match of names.matchAll(/"([a-z_]+)"/g)) parameters[match[1]] = string;
for (const name of ["sample_rate", "slot_id", "model_id", "speaker_id", "max_results", "sleep_level", "response_count", "gradio_fn_index"])
    parameters[name] = integer;
for (const name of ["offset", "last_received_server_event_seq"]) parameters[name] = unsigned;
for (const name of ["fail_on_no_slot", "pause_clear_cache", "sleep_reset_connector", "reset_running_requests", "reset_external_cache",
    "world_size_include_dp", "auto_split", "resume_mode", "gradio_output", "reload"]) parameters[name] = boolean;
for (const name of ["assist_text_weight", "style_weight", "sdp_ratio", "noise", "noisew", "length", "split_interval"])
    parameters[name] = number;
for (const name of ["images", "uploads", "wake_up_tags", "abort_request_ids"]) parameters[name] = strings;
parameters.gradio_files = {};
const schema = "https://json-schema.org/draft/2020-12/schema";
const filename = { type: "string", minLength: 1, maxLength: 128, pattern: "^(?!\\.{1,2}(?![\\s\\S]))[A-Za-z0-9._-]+(?![\\s\\S])" };
const base64Pattern = "^(?:[A-Za-z0-9+/]{4})*(?:[A-Za-z0-9+/]{2}==|[A-Za-z0-9+/]{3}=)?(?![\\s\\S])";
const base64 = { type: "string", contentEncoding: "base64", pattern: base64Pattern };
const nonemptyBase64 = { ...base64, minLength: 4 };
const common = {
    $schema: schema,
    $defs: {
        noCacheControl: { anyOf: [
            { type: "object", not: { required: ["cache_control"] }, additionalProperties: { $ref: "#/$defs/noCacheControl" } },
            { type: "array", items: { $ref: "#/$defs/noCacheControl" } },
            { type: ["string", "number", "boolean", "null"] }
        ] },
        parameters: { type: "object", properties: parameters, additionalProperties: false },
        media: { type: "object", propertyNames: filename, additionalProperties: nonemptyBase64 },
        message: { oneOf: [
            { type: "object", required: ["text"], properties: { text: string }, additionalProperties: false },
            { type: "object", required: ["binary_base64"], properties: { binary_base64: base64 }, additionalProperties: false }
        ] },
        request: {
            type: "object", required: ["backend", "operation"], additionalProperties: false,
            allOf: [
                { if: { required: ["parameters"], properties: { parameters: { anyOf: [
                    ...["target", "model_id", "model_name", "encoding", "speaker_id", "speaker_name", "language",
                        "assist_text", "assist_text_weight", "style", "style_weight", "sdp_ratio", "noise", "noisew",
                        "length", "auto_split", "split_interval", "reference_audio_path"].map(field => ({ required: [field] }))
                ] } } }, then: { properties: { backend: { const: "style-bert-vits2" }, operation: { const: "synthesize" } } } },
                { if: { required: ["parameters"], properties: { parameters: { required: ["audio_path"] } } },
                    then: { properties: { backend: { const: "style-bert-vits2" }, operation: { const: "audio-get" } } } }
            ],
            properties: {
                backend: string, operation: string, host: { type: "string", minLength: 1,
                    pattern: "^[^\\x00-\\x20\\x7f]+(?![\\s\\S])" },
                port: { type: "string", pattern: "^(?=[0-9]{1,5}(?![\\s\\S]))(?=.*[1-9])(?:[0-5][0-9]{4}|[0-9]{1,4}|6[0-4][0-9]{3}|65[0-4][0-9]{2}|655[0-2][0-9]|6553[0-5])(?![\\s\\S])" },
                model: string, prompt: string, method: string, path: string, body: {},
                body_json: string, headers: { type: "object", additionalProperties: string }, headers_json: string,
                api_key: string, connect_timeout: { type: "integer", minimum: 1, maximum: 2147483 },
                request_timeout: { type: "integer", minimum: 1, maximum: 2147483 },
                inputs: strings, inputs_json: string, tokens: { type: "array", items: integer }, tokens_json: string,
                action: string, content_type: string, data_base64: nonemptyBase64,
                filename, media: { $ref: "#/$defs/media" }, parameters: { $ref: "#/$defs/parameters" },
                messages: { type: "array", items: { $ref: "#/$defs/message" } },
                receive_count: { type: "integer", minimum: 1, maximum: 10000 }
            },
            not: { anyOf: [["body", "body_json"],
                ["headers", "headers_json"], ["inputs", "inputs_json"], ["tokens", "tokens_json"]]
                .map(required => ({ required })) }
        },
        result: { type: "object", required: ["status", "http_status", "data"],
            properties: { status: { type: "integer", minimum: 0, maximum: 4 },
                http_status: { type: "integer", minimum: 0, maximum: 599 },
                data: { type: "string", description: "Result bytes; encoding depends on the operation." } },
            additionalProperties: false }
    }
};
const reference = read("docs/DLL_OPERATION_REFERENCE.md").split("## parameters の field")[0];
const operations = new Map(backends.map(b => [b, new Set()]));
const descriptions = new Map();
for (const match of reference.matchAll(/^\| `([a-z0-9-]+)` \| ([^|]+) \| ([^|]+) \|/gm)) {
    const [, operation, names, description] = match;
    descriptions.set(operation, description.trim());
    const selected = names === "全 backend" ? backends :
        names === "comfyui 以外" ? backends.filter(b => b !== "comfyui") : names.split("、");
    if (operation === "lora") selected.push("llama-cpp");
    for (const backend of selected) {
        if (!operations.has(backend)) throw new Error("Unknown backend " + backend);
        operations.get(backend).add(operation);
    }
}
const examples = read("library/examples/requests.jsonl").trim().split("\n").map(JSON.parse);
const actionsByRoute = new Map();
const addActions = (backend, operation, actions) => actionsByRoute.set(backend + "/" + operation, actions);
addActions("ollama", "model", ["create", "copy", "delete", "pull", "push"]);
addActions("llama-cpp", "model", ["load", "unload", "download", "delete"]);
addActions("lm-studio", "model", ["load", "unload", "download", "download-status"]);
addActions("text-generation-webui", "model", ["load", "unload"]);
addActions("llama-cpp", "lora", ["set"]);
addActions("text-generation-webui", "lora", ["load", "unload"]);
addActions("vllm", "lora", ["load", "unload", "sagemaker-load", "sagemaker-unload"]);
addActions("koboldcpp", "admin-state", ["check", "save", "load", "clear"]);
addActions("koboldcpp", "kc-generation", ["check", "abort", "logprobs"]);
addActions("koboldcpp", "server-feature", ["shared-story-status", "shared-story-get", "shared-story-set",
    "server-saves-list", "server-saves-load", "server-saves-save", "server-shutdown"]);
addActions("llama-cpp", "slot", ["save", "restore", "erase"]);
addActions("llama-cpp", "storage-settings", ["get", "set"]);
addActions("stable-diffusion-webui", "gradio", ["gradio", "gradio-call"]);
const actionDoc = read("docs/DLL_ACTION_REFERENCE.md");
for (const [heading, backend, operation] of [["comfy", "comfyui", "comfy"],
    ["stable-diffusion-api", "stable-diffusion-webui", "stable-diffusion-api"]]) {
    const section = actionDoc.split("## " + heading + "\n")[1].split("\n## ")[0];
    addActions(backend, operation, [...section.matchAll(/^\| `([a-z0-9-]+)` \|/gm)].map(m => m[1]));
}
const vllmSource = read("Hermit/llm_vllm_server_api.cpp");
const vllmActions = new Set([...vllmSource.split("constexpr std::array kStaticTargets{")[1].split("\n                };")[0]
    .matchAll(/std::string_view\{ "([a-z0-9-]+)" \}/g)].map(m => m[1]));
for (const m of vllmSource.split("constexpr std::array kStaticTargets{")[0].matchAll(/action == "([a-z0-9-]+)"/g))
    vllmActions.add(m[1]);
for (const m of vllmSource.matchAll(/cfg\.llm\.model_action == "([a-z0-9-]+)"/g))
    vllmActions.add(m[1]);
addActions("vllm", "server-action", [...vllmActions]);
const outputs = new Map([["common.json", common]]);
const index = [];
const binaryOperations = new Set(["speech", "tts", "synthesize", "audio-get", "sd-generate",
    "image", "image-edit", "image-upscale", "video-sync", "video-download"]);
const streamingOperations = new Set(["stream", "websocket", "router-model-events", "stream-resume", "task-events",
    "gradio", "kc-generation-stream", "video-stream", "video-stream-output", "duplex", "openpi-session",
    "transcribe-realtime", "cohere-chat-stream"]);
const optionalCallback = new Set(["generate", "chat", "completion", "infill", "responses", "ollama-response", "response-get",
    "messages", "transcribe", "translate", "token-generation"]);
const mutations = new Set(["model", "lora", "slot", "server-action", "server-feature", "admin-state",
    "reload-config", "create-blob", "voice-upload", "voice-delete", "video-delete", "stream-cancel", "response-cancel",
    "sb-refresh", "comfy-generate", "video", "music-prepare", "stream-control", "task-create", "task-stop", "tools-call"]);
const readOnly = new Set(["models", "get-model", "model-info", "show-model", "running-models", "health", "version",
    "properties", "loras", "voices", "response-get", "image-options", "image-models", "image-loras", "image-samplers",
    "image-schedulers", "image-upscalers", "image-latent-upscale-modes", "image-progress",
    "sb-models", "sb-status", "phonemes", "video-list", "video-get", "metrics", "slots", "task-events", "task-output", "tools-list"]);
// Reviewed fixed GET paths. Query-bearing requests are not classified here.
const requestReadPaths = {
    "llama-cpp": ["/health", "/v1/health", "/props", "/slots", "/metrics", "/lora-adapters", "/v1/models"],
    "lm-studio": ["/api/v1/models", "/api/v0/models", "/v1/models"],
    "vllm": ["/health", "/version", "/metrics", "/v1/models", "/load", "/is_paused", "/is_sleeping",
        "/weight_info", "/checkpoint/status", "/kv_event_sources", "/tokenizer_info", "/v1/audio/voices"],
    "text-generation-webui": ["/v1/models", "/v1/internal/health", "/v1/internal/model/info",
        "/v1/internal/model/list", "/v1/internal/lora/list"],
    "koboldcpp": ["/v1/models", "/api/tags", "/api/ps", "/api/version", "/props", "/ping",
        "/system_stats", "/object_info", "/models/checkpoints", "/models/loras"],
    "stable-diffusion-webui": ["/sdapi/v1/cmd-flags", "/sdapi/v1/memory", "/sdapi/v1/scripts",
        "/sdapi/v1/extensions", "/internal/pending-tasks"],
    "comfyui": ["/prompt", "/history", "/queue", "/object_info", "/models", "/system_stats",
        "/api/jobs", "/users", "/settings", "/api/deploy/summary", "/api/agent/identity", "/api/workflows", "/api/assets"]
};
const actionEffects = {
    "text-generation-webui/model": { load: "may_change_server_state", unload: "may_change_server_state" },
    "text-generation-webui/lora": { load: "may_change_server_state", unload: "may_change_server_state" },
    "vllm/lora": { load: "may_change_server_state", unload: "may_change_server_state",
        "sagemaker-load": "may_change_server_state", "sagemaker-unload": "may_change_server_state" },
    "llama-cpp/lora": { set: "may_change_server_state" },
    "llama-cpp/slot": { erase: "may_change_server_state", restore: "may_change_server_state", save: "may_change_server_state" },
    "llama-cpp/storage-settings": { get: "read_only", set: "may_change_server_state" },
    "llama-cpp/model": { delete: "may_change_server_state", download: "may_change_server_state",
        load: "may_change_server_state", unload: "may_change_server_state" },
    "ollama/model": { copy: "may_change_server_state", create: "may_change_server_state", delete: "may_change_server_state",
        pull: "may_change_server_state", push: "may_change_server_state" },
    "lm-studio/model": { "download-status": "read_only", load: "may_change_server_state",
        unload: "may_change_server_state", download: "may_change_server_state" },
    "koboldcpp/admin-state": { check: "read_only", clear: "may_change_server_state",
        load: "may_change_server_state", save: "may_change_server_state" },
    "koboldcpp/server-feature": { "server-saves-list": "read_only", "shared-story-get": "read_only",
        "shared-story-status": "read_only", "server-saves-load": "may_change_server_state",
        "server-saves-save": "may_change_server_state", "server-shutdown": "may_change_server_state",
        "shared-story-set": "may_change_server_state" },
    "vllm/server-action": Object.fromEntries(["info", "is-paused", "is-scaling-elastic-ep",
        "is-sleeping", "kv-event-sources", "load", "metrics", "ping", "tokenizer-info", "version",
        "weight-info", "world-size", "fault-tolerance-status", "checkpoint-status"].map(action => [action, "read_only"]))
};
// Classify every management action. Unknown additions must be reviewed explicitly.
const classifyActions = (read, change, dependent = []) => Object.fromEntries([
    ...read.map(action => [action, "read_only"]),
    ...change.map(action => [action, "may_change_server_state"]),
    ...dependent.map(action => [action, "operation_dependent"])
]);
actionEffects["koboldcpp/kc-generation"] = classifyActions(["check", "logprobs"], ["abort"]);
actionEffects["stable-diffusion-webui/gradio"] = classifyActions([], ["gradio", "gradio-call"]);
actionEffects["comfyui/comfy"] = classifyActions([
    "queue", "history", "history-item", "chat-files", "chat-history", "chat-waiting", "deploy-summary", "prompt-status", "object-info", "subgraphs", "subgraph", "node-replacements",
    "models", "models-folder", "models-experimental", "models-experimental-folder", "model-preview", "embeddings",
    "extensions", "features", "asset-list", "asset-get", "asset-content", "asset-hash-exists", "asset-tags",
    "asset-tags-refine", "asset-seed-status", "asset-export-status", "asset-export-url", "asset-export-download",
    "view", "view-metadata", "system-stats", "default-workflow", "workflow-templates", "template-file", "i18n",
    "web-ui", "users", "settings-get", "userdata-list", "userdata-list-v2", "userdata-get", "jobs", "job"
], [
    "queue-update", "history-update", "chat-create", "chat-input", "chat-reset", "deploy-bundle", "interrupt", "free", "upload-image", "upload-mask", "asset-update",
    "asset-delete", "asset-tags-add", "asset-tags-remove", "asset-upload", "asset-create-from-hash", "asset-seed",
    "asset-seed-cancel", "asset-prune", "asset-export", "user-create", "settings-set", "userdata-put",
    "userdata-delete", "userdata-move", "job-cancel", "jobs-cancel"
]);
actionEffects["stable-diffusion-webui/stable-diffusion-api"] = classifyActions([
    "progress", "routes", "gradio-info", "gradio-queue-status", "pending-tasks", "quicksettings-hint", "ping",
    "profile-startup", "sysinfo", "sysinfo-download", "png-info", "options", "cmd-flags", "samplers", "schedulers",
    "upscalers", "latent-upscale-modes", "stable-diffusion-webui-models", "stable-diffusion-webui-vae",
    "hypernetworks", "face-restorers", "realesrgan-models", "prompt-styles", "embeddings", "memory",
    "scripts", "script-info", "extensions"
], [
    "gradio-startup-events", "gradio-reset", "interrogate", "interrupt", "skip", "options-set", "create-embedding",
    "create-hypernetwork", "train-embedding", "train-hypernetwork", "refresh-embeddings", "refresh-checkpoints",
    "refresh-vae", "unload-checkpoint", "reload-checkpoint", "server-kill", "server-restart", "server-stop"
], ["internal-progress", "extra-single-image", "extra-batch-images"]);
const vllmEffects = actionEffects["vllm/server-action"];
for (const action of ["pause", "resume", "sleep", "wake-up", "release-kv-cache", "reset-prefix-cache",
    "reset-mm-cache", "reset-encoder-cache", "scale-elastic-ep", "fault-tolerance-apply", "set-weight-version",
    "weight-checker", "collective-rpc", "checkpoint-prepare", "checkpoint-restore", "abort-requests",
    "abort-token-requests", "start-profile", "stop-profile", "init-weight-transfer", "start-weight-update", "update-weights",
    "finish-weight-update", "shutdown-weight-transfer", "start-draft-weight-update", "omni-sleep", "omni-wake-up"])
    vllmEffects[action] = "may_change_server_state";
for (const action of ["run", "invocations"]) vllmEffects[action] = "operation_dependent";
// Some media operations wrap multiple files in JSON instead of returning raw bytes.
const mediaForms = {
    "vllm/image": "base64_file_array", "vllm/image-edit": "base64_file_array",
    "koboldcpp/image-upscale-batch": "base64_file_array", "comfyui/comfy-generate": "base64_named_file_array",
    "vllm/video-depth": "json_base64_video_depth", "vllm/video-bodies": "json_base64_vertices",
    "vllm/speech-stream": "base64_audio_array"
};
const healthForms = {
    "llama-cpp/metrics": "server_bytes", "ollama/disconnect": "server_bytes",
    "koboldcpp/info": "server_bytes", "koboldcpp/show-model": "server_bytes",
    "koboldcpp/image-interrogate": "raw_text",
    "ollama/health": "text_or_empty", "koboldcpp/health": "server_bytes",
    "vllm/health": "server_bytes"
};
const rawMedia = new Set(["ollama/speech", "llama-cpp/speech", "vllm/speech", "llama-cpp/tts",
    "koboldcpp/tts", "koboldcpp/image", "koboldcpp/image-edit", "koboldcpp/image-upscale",
    "koboldcpp/music", "vllm/audio-generate", "vllm/video-sync", "vllm/video-download",
    "style-bert-vits2/synthesize", "style-bert-vits2/audio-get", "stable-diffusion-webui/sd-generate"]);
const responseSchemas = {
    "ollama/models": { type: "object", required: ["models"], properties: { models: { type: "array", items: {
        type: "object", required: ["name"], properties: { name: string } } } } },
    "ollama/generate": { type: "object", required: ["model", "created_at", "response", "done"], properties: {
        model: nonempty, created_at: string, response: string, done: { const: true } } },
    "ollama/chat": { type: "object", required: ["model", "created_at", "message", "done"], properties: {
        model: nonempty, created_at: string, done: { const: true }, message: { type: "object", required: ["role"],
            properties: { role: { const: "assistant" }, content: string, tool_calls: { type: "array", items: {
                type: "object", required: ["function"], properties: { function: { type: "object", required: ["name", "arguments"],
                    properties: { name: string, arguments: { type: "object" } } } } } } } } } },
    "ollama/embeddings": { type: "object", required: ["model", "embeddings"], properties: {
        model: nonempty, embeddings: { type: "array", minItems: 1,
            items: { type: "array", minItems: 1, items: number } },
        total_duration: unsigned, load_duration: unsigned, prompt_eval_count: unsigned } },
    "llama-cpp/tokenize": { type: "object", required: ["tokens"], properties: {
        tokens: { type: "array", items: { anyOf: [unsigned, { type: "object", required: ["id", "piece"],
            properties: { id: unsigned, piece: { anyOf: [string, { type: "array", items: { type: "integer", minimum: 0, maximum: 255 } }] } } }] } } } },
    "llama-cpp/detokenize": { type: "object", required: ["content"], properties: { content: string } }
};
const nonnegativeNumber = { type: "number", minimum: 0 };
for (const backend of ["llama-cpp", "text-generation-webui"])
    responseSchemas[backend + "/health"] = { type: "object", required: ["status"], properties: { status: { const: "ok" } } };
responseSchemas["koboldcpp/admin-options"] = { type: "array", items: nonempty };
for (const operation of ["admin-state", "reload-config"])
    responseSchemas["koboldcpp/" + operation] = { type: "object", required: ["success"], properties: {
        success: { const: true }, old_states: { type: "array", items: { type: "object" } } } };
responseSchemas["koboldcpp/image-progress"] = { type: "object", required: ["progress", "eta_relative", "state"], properties: {
    progress: { type: "number", minimum: 0, maximum: 1 }, eta_relative: nonnegativeNumber, state: { type: "object" },
    current_image: { anyOf: [string, { type: "null" }] }, textinfo: { anyOf: [string, { type: "null" }] } } };
for (const operation of ["properties", "image-result"]) responseSchemas["koboldcpp/" + operation] = { type: "object" };
responseSchemas["koboldcpp/image-options"] = { type: "object" };
const kcCatalog = (required, properties) => ({ type: "array", items: { type: "object", required, properties } });
const kcNullableString = { anyOf: [string, { type: "null" }] };
responseSchemas["koboldcpp/image-latent-upscale-modes"] = { type: "array", maxItems: 0 };
responseSchemas["koboldcpp/image-models"] = kcCatalog(["title", "model_name", "filename"], {
    title: string, model_name: string, filename: string, hash: kcNullableString, sha256: kcNullableString, config: kcNullableString });
responseSchemas["koboldcpp/image-loras"] = kcCatalog(["name", "alias", "path"], {
    name: nonempty, alias: string, path: string, metadata: { anyOf: [{ type: "object" }, { type: "null" }] } });
responseSchemas["koboldcpp/image-samplers"] = kcCatalog(["name", "aliases", "options"], {
    name: nonempty, aliases: strings, options: { type: "object", additionalProperties: string } });
responseSchemas["koboldcpp/image-schedulers"] = kcCatalog(["name", "label"], {
    name: nonempty, label: string, aliases: { anyOf: [strings, { type: "null" }] },
    default_rho: { anyOf: [number, { type: "null" }] }, need_inner_model: { anyOf: [boolean, { type: "null" }] } });
responseSchemas["koboldcpp/image-upscalers"] = kcCatalog(["name"], {
    name: nonempty, model_name: kcNullableString, model_path: kcNullableString, model_url: kcNullableString,
    scale: { anyOf: [number, { type: "null" }] } });
const nullableString = { anyOf: [string, { type: "null" }] };
const nullableObject = { anyOf: [{ type: "object" }, { type: "null" }] };
const arrayOf = items => ({ type: "array", items });
const rerankDocument = { anyOf: [string, { type: "object" }, { type: "array" }, { type: "null" }] };
responseSchemas["llama-cpp/rerank"] = { anyOf: [
    { type: "array", items: { type: "object", required: ["index", "score"],
        properties: { index: unsigned, score: number, text: string, document: rerankDocument } } },
    { type: "object", required: ["results"], properties: { results: arrayOf({ type: "object",
        required: ["index", "relevance_score"], properties: { index: unsigned, relevance_score: number,
            text: string, document: rerankDocument } }) } }
], description: "TEI array or Jina results. Indices must be unique and refer to submitted documents." };
const speechUsage = { type: "object", required: ["input_tokens", "output_tokens", "total_tokens", "input_token_details"],
    properties: { input_tokens: unsigned, output_tokens: unsigned, total_tokens: unsigned,
        input_token_details: { type: "object", required: ["text_tokens", "audio_tokens"],
            properties: { text_tokens: unsigned, audio_tokens: unsigned } } } };
responseSchemas["vllm/speech-batch"] = { type: "object", required: ["id", "results", "total", "succeeded", "failed"],
    properties: { id: nonempty, total: unsigned, succeeded: unsigned, failed: unsigned,
        results: arrayOf({ type: "object", required: ["index", "status"], properties: { index: unsigned },
            anyOf: [
                { required: ["audio_data", "media_type", "usage"], properties: {
                    status: { const: "success" }, audio_data: nonempty, media_type: nonempty, usage: speechUsage } },
                { required: ["error"], properties: { status: { const: "error" }, error: nonempty } }
            ] }) }, description: "Results are ordered by input index. Counts and token totals must agree." };
responseSchemas["koboldcpp/json-to-grammar"] = { anyOf: [
    { type: "object", required: ["grammar"], properties: { grammar: string } },
    { type: "object", required: ["result", "success"], properties: { result: string, success: { const: true } } }
] };
responseSchemas["lm-studio/decision"] = { type: "object", required: ["answers"], properties: { answers: { type: "array" } } };
responseSchemas["lm-studio/show-model"] = { type: "object",
    required: ["id", "type", "publisher", "arch", "compatibility_type", "quantization", "state", "max_context_length"],
    properties: { id: string, type: string, publisher: string, arch: string, compatibility_type: string,
        quantization: string, state: string, max_context_length: number } };
responseSchemas["vllm/batch-chat"] = { type: "object", required: ["choices"], properties: {
    choices: { type: "array", minItems: 1, items: { type: "object", required: ["index", "message"],
        properties: { index: unsigned, message: { type: "object", required: ["role"], properties: { role: { const: "assistant" } } } } } } },
    description: "One uniquely indexed choice per submitted conversation." };
responseSchemas["vllm/derender"] = { type: "object", required: ["choices"], properties: {
    choices: { type: "array", minItems: 1, items: { type: "object", required: ["index"], properties: { index: unsigned } } } },
    description: "Completion choices contain text; chat choices contain a message with a role." };
responseSchemas["vllm/image-segment"] = { type: "object", required: ["created", "width", "height", "mask_format", "data"],
    properties: { created: integer, width: { type: "integer", minimum: 1 }, height: { type: "integer", minimum: 1 },
        mask_format: { enum: ["png", "rle"] }, data: arrayOf({ type: "object", required: ["score", "box", "mask"],
            properties: { score: { type: "number", minimum: 0, maximum: 1 },
                box: { type: "array", minItems: 4, maxItems: 4, items: number },
                mask: { anyOf: [string, { type: "object", required: ["size", "counts"], properties: {
                    size: { type: "array", minItems: 2, maxItems: 2, items: unsigned }, counts: arrayOf(unsigned) } }] } } }) },
    description: "Mask format, box bounds and RLE dimensions must match the request and image." };
responseSchemas["vllm/video-segment"] = { type: "object",
    required: ["created", "model", "width", "height", "num_frames", "fps", "objects", "frames"],
    properties: { created: integer, model: nonempty, width: { type: "integer", minimum: 1 },
        height: { type: "integer", minimum: 1 }, num_frames: { type: "integer", minimum: 1, maximum: 2048 },
        fps: { type: "number", minimum: 0 }, objects: arrayOf({ type: "object", required: ["id", "prompt", "mask_video"],
            properties: { id: unsigned, prompt: nonempty, mask_video: { anyOf: [string, { type: "null" }] } } }),
        frames: arrayOf({ type: "object", required: ["frame_index", "instances"], properties: { frame_index: unsigned,
            instances: arrayOf({ type: "object", required: ["id", "score", "box", "mask"], properties: {
                id: unsigned, score: { type: "number", minimum: 0, maximum: 1 },
                box: { type: "array", minItems: 4, maxItems: 4, items: number }, mask: { type: "object" } } }) } }) },
    description: "Frame indices, object IDs and masks must match the submitted video and requested format." };
responseSchemas["vllm/loras"] = { type: "object", required: ["object", "data"], properties: {
    object: { const: "list" }, data: arrayOf({ type: "object", required: ["id"], properties: { id: string } }) } };
responseSchemas["text-generation-webui/loras"] = { type: "object", required: ["lora_names"],
    properties: { lora_names: strings } };
const utcTimestamp = { type: "string", pattern: "^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}(\\.[0-9]+)?Z(?![\\s\\S])" };
const usageMetrics = { request_count: unsigned, usage_usd: nonnegativeNumber, input_tokens: unsigned,
    cached_input_tokens: unsigned, output_tokens: unsigned };
const usageGroups = arrayOf({ type: "object", required: ["model", "request_count"],
    properties: { model: nonempty, ...usageMetrics } });
const usageBucket = { type: "object", required: ["from", "until", "request_count"], properties: {
    from: utcTimestamp, until: utcTimestamp, ...usageMetrics, partial: boolean, groups: usageGroups } };
responseSchemas["ollama/usage"] = { type: "object",
    required: ["range", "scope", "granularity", "from", "until", "totals", "buckets"], properties: {
        range: { enum: ["24h", "7d", "30d"] }, scope: { enum: ["self", "team"] },
        granularity: { enum: ["hour", "day"] }, from: utcTimestamp, until: utcTimestamp,
        group_by: { const: "model" }, totals: { type: "object", required: ["request_count"],
            properties: { ...usageMetrics, groups: usageGroups,
                remainder: { type: "object", required: ["request_count"], properties: usageMetrics } } },
        buckets: arrayOf(usageBucket)
    }, allOf: [{ if: { properties: { group_by: { const: "model" } }, required: ["group_by"] },
        then: { properties: { totals: { required: ["groups"] }, buckets: { items: { required: ["groups"] } } } } }] };
const legacyLimit = { type: "object", required: ["remaining_percent", "resets_at"], properties: {
    remaining_percent: { type: "number", minimum: 0, maximum: 100 }, resets_at: utcTimestamp } };
responseSchemas["ollama/balance"] = { type: "object", required: ["included", "purchased"], properties: {
    included: { type: "object", properties: { balance_usd: nonnegativeNumber, allowance_usd: nonnegativeNumber,
        period: { type: "object", required: ["from", "until"], properties: { from: utcTimestamp, until: utcTimestamp } },
        session: legacyLimit, weekly: legacyLimit }, anyOf: [
            { required: ["balance_usd", "allowance_usd", "period"] }, { required: ["session"] }, { required: ["weekly"] }] },
    purchased: { type: "object", required: ["balance_usd"], properties: { balance_usd: nonnegativeNumber } }
} };
responseSchemas["ollama/account"] = { anyOf: [
    { type: "object", required: ["id", "email", "name"], properties: {
        id: { type: "string", pattern: "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$" },
        email: string, name: string, bio: string, avatarurl: string, firstname: string, lastname: string, plan: string } },
    { type: "object", required: ["error", "signin_url"], properties: {
        error: { const: "unauthorized" }, signin_url: { type: "string", pattern: "^https://ollama[.]com/connect[?]" } } }
] };
responseSchemas["ollama/web-search"] = { type: "object", required: ["results"], properties: {
    results: { anyOf: [arrayOf({ type: "object", properties: { title: string, url: string, content: string } }), { type: "null" }] } } };
responseSchemas["ollama/web-fetch"] = { type: "object", required: ["title", "content", "links"], properties: { title: string, content: string, links: { anyOf: [strings, { type: "null" }] } } };
responseSchemas["ollama/blob-check"] = { type: "object", required: ["exists"], properties: { exists: boolean } };
responseSchemas["koboldcpp/loras"] = arrayOf({ type: "object", required: ["name", "alias", "path"],
    properties: { name: nonempty, alias: string, path: string, metadata: { anyOf: [{ type: "null" }, { type: "object" }] } } });
responseSchemas["llama-cpp/lora"] = { type: "object", required: ["success"], properties: { success: { const: true } } };
const serverObject = (required, properties) => ({ type: "object", required, properties });
const serverStatus = status => serverObject(["status"], { status: { const: status } });
const rpcId = { anyOf: [string, integer] };
responseSchemas["koboldcpp/mcp"] = { type: "object", required: ["jsonrpc", "id"], properties: {
    jsonrpc: { const: "2.0" }, id: rpcId,
    error: serverObject(["code", "message"], { code: integer, message: string }),
    result: { anyOf: [
        serverObject(["protocolVersion", "capabilities", "serverInfo"], { protocolVersion: string, capabilities: { type: "object" },
            serverInfo: serverObject(["name", "version"], { name: string, version: string }) }),
        serverObject(["tools"], { tools: arrayOf(serverObject(["name", "inputSchema"], { name: string, inputSchema: { type: "object" } })), nextCursor: string }),
        serverObject(["content"], { content: arrayOf(serverObject(["type"], { type: string })), isError: boolean })
    ] }
}, oneOf: [{ required: ["result"], not: { required: ["error"] } }, { required: ["error"], not: { required: ["result"] } }] };
const serverActionResponses = {
    ...Object.fromEntries(["omni-sleep", "omni-wake-up"].map(action => {
        const ack = serverObject(["task_id", "status", "stage_id", "rank", "freed_bytes", "metadata"], {
            task_id: nonempty, status: { const: "SUCCESS" }, stage_id: unsigned, rank: unsigned,
            freed_bytes: unsigned, metadata: { type: "object" }
        });
        const acks = { type: "array", minItems: 1, items: ack };
        return [action, { anyOf: [acks, serverObject(["status", "acks"], { status: { const: "SUCCESS" }, acks })] }];
    })),
    version: serverObject(["version"], { version: nonempty }),
    load: serverObject(["server_load"], { server_load: unsigned }),
    info: serverObject(["vllm_config", "vllm_env", "system_env"], { vllm_config: { anyOf: [string, { type: "object" }] },
        vllm_env: { type: "object" }, system_env: { type: "object" } }),
    "kv-event-sources": { type: "object", additionalProperties: { type: "object" } },
    pause: serverStatus("paused"), resume: serverStatus("resumed"),
    "is-paused": serverObject(["is_paused"], { is_paused: boolean }),
    "is-sleeping": serverObject(["is_sleeping"], { is_sleeping: boolean }),
    sleep: serverObject(["status", "level"], { status: { const: "sleeping" }, level: integer }),
    "wake-up": serverObject(["status", "tags"], { status: { enum: ["awake", "sleeping"] }, tags: { anyOf: [strings, { type: "null" }] } }),
    "release-kv-cache": serverStatus("kv_cache_released"),
    "reset-prefix-cache": serverObject(["success"], { success: { const: true } }),
    "world-size": serverObject(["world_size"], { world_size: { type: "integer", minimum: 1 } }),
    "scale-elastic-ep": serverObject(["message"], { message: string }),
    "is-scaling-elastic-ep": serverObject(["is_scaling_elastic_ep", "phase", "epoch", "error", "requested_data_parallel_size"], {
        is_scaling_elastic_ep: boolean, phase: string, epoch: { anyOf: [integer, { type: "null" }] },
        error: { anyOf: [string, { type: "null" }] }, requested_data_parallel_size: { anyOf: [integer, { type: "null" }] } }),
    "fault-tolerance-apply": serverObject(["message", "request_id"], { message: string }),
    "fault-tolerance-status": serverObject(["schema_version", "total_engines", "engines"], {
        schema_version: { const: 1 }, total_engines: unsigned,
        engines: arrayOf(serverObject(["id", "status"], { id: integer, status: string })) }),
    "set-weight-version": serverObject(["success", "new_version"], { success: { const: true }, new_version: string }),
    ...Object.fromEntries(["checkpoint-prepare", "checkpoint-status", "checkpoint-restore"].map(action =>
        [action, serverObject(["state"], { state: string, error: string })])),
    "weight-checker": { anyOf: [
        serverObject(["checksums"], { checksums: { type: "object", additionalProperties: { type: "string", pattern: "^[0-9a-fA-F]{64}$" } } }),
        serverStatus("reset"), serverObject(["match", "mismatches"], { match: boolean, mismatches: strings })
    ] },
    "collective-rpc": serverObject(["results"], { results: { type: "array" } }),
    "tokenizer-info": { type: "object" }, "weight-info": { type: "object" }, run: { type: "object" }
};
responseSchemas["llama-cpp/model"] = serverObject(["success"], { success: { const: true } });
responseSchemas["text-generation-webui/model"] = { type: "string", const: "OK" };
const downloadStatus = { enum: ["downloading", "paused", "completed", "failed"] };
const optionalDownloadFields = { total_size_bytes: nonnegativeNumber, started_at: string, completed_at: string,
    job_id: nonempty, bytes_per_second: nonnegativeNumber, downloaded_bytes: nonnegativeNumber, estimated_completion: string };
const completedDownload = { if: { required: ["status"], properties: { status: { const: "completed" } } },
    then: { required: ["completed_at"], properties: { completed_at: nonempty } } };
const lmModelActions = {
    load: serverObject(["type", "instance_id", "load_time_seconds", "status"], {
        type: { enum: ["llm", "embedding", "decision"] }, instance_id: nonempty,
        load_time_seconds: nonnegativeNumber, status: { const: "loaded" },
        load_config: serverObject(["context_length"], { context_length: nonnegativeNumber, eval_batch_size: { type: "number" },
            num_experts: { type: "number" }, flash_attention: boolean, offload_kv_cache_to_gpu: boolean }) }),
    unload: serverObject(["instance_id"], { instance_id: nonempty }),
    download: { ...serverObject(["status"], { status: { enum: [...downloadStatus.enum, "already_downloaded"] }, ...optionalDownloadFields }),
        allOf: [completedDownload, { if: { properties: { status: { const: "already_downloaded" } } },
            then: { not: { anyOf: ["job_id", "total_size_bytes", "started_at"].map(key => ({ required: [key] })) } } }] },
    "download-status": { ...serverObject(["job_id", "status"], { status: downloadStatus, ...optionalDownloadFields }),
        allOf: [completedDownload] }
};
const ollamaSuccess = serverObject(["status"], { status: { const: "success" }, digest: string, total: unsigned, completed: unsigned });
const ollamaModelActionResponses = Object.fromEntries(["copy", "create", "delete", "pull", "push"].map(action =>
    [action, ["copy", "delete"].includes(action) ? { anyOf: [ollamaSuccess, { type: "null" }] } : ollamaSuccess]));
const kcAdminResponse = serverObject(["success"], {
    success: { const: true }, new_state_size: number, new_tokens: number,
    old_states: { type: "array", items: { type: "object", properties: { tokens: number, size: number } } }
});
const kcAdminActions = Object.fromEntries(["check", "save", "load", "clear"].map(action => [action, kcAdminResponse]));
const kcStoryStatus = { turn_major: integer, turn_minor: integer, idle: boolean, data_format: string };
const kcStoryFields = ["turn_major", "turn_minor", "idle", "data_format"];
const kcServerActions = {
    "shared-story-status": serverObject(kcStoryFields, kcStoryStatus),
    "shared-story-set": serverObject([...kcStoryFields, "success"], { ...kcStoryStatus, success: { const: true } }),
    "server-saves-list": strings,
    "server-saves-load": serverObject(["success", "data"], { success: { const: true },
        data: { anyOf: [{ type: "null" }, serverObject(["title", "format", "data"], { title: string, format: string, data: string })] } }),
    "server-saves-save": serverObject(["success"], { success: { const: true }, error: string }),
    "server-shutdown": serverObject(["success"], { success: { const: true }, error: string })
};
const kcGenerationActions = {
    abort: serverObject(["success", "done"], { success: { enum: ["true", "false"] }, done: { enum: ["true", "false"] } }),
    logprobs: { type: "object", properties: { logprobs: { anyOf: [{ type: "object" }, { type: "null" }] } } }
};
const llamaSuccess = serverObject(["success"], { success: { const: true } });
const llamaModelActions = Object.fromEntries(["load", "unload", "download", "delete"].map(action => [action, llamaSuccess]));
const tgActionSuccess = { type: "string", const: "OK" };
const llamaSlotActions = {
    save: { type: "object", required: ["id_slot", "n_saved", "n_written", "filename"], properties: {
        id_slot: unsigned, n_saved: unsigned, n_written: unsigned, filename: string,
        timings: { type: "object", required: ["save_ms"], properties: { save_ms: number } } } },
    restore: { type: "object", required: ["id_slot", "n_restored", "n_read", "filename"], properties: {
        id_slot: unsigned, n_restored: unsigned, n_read: unsigned, filename: string,
        timings: { type: "object", required: ["restore_ms"], properties: { restore_ms: number } } } },
    erase: { type: "object", required: ["id_slot", "n_erased"], properties: { id_slot: unsigned, n_erased: unsigned } }
};
const sdList = (required, properties) => arrayOf(serverObject(required, properties));
const nullable = rule => ({ anyOf: [rule, { type: "null" }] });
const sdActionResponses = {
    "gradio-info": serverObject(["named_endpoints", "unnamed_endpoints"], Object.fromEntries(
        ["named_endpoints", "unnamed_endpoints"].map(key => [key, { type: "object", additionalProperties:
            serverObject(["parameters", "returns"], { parameters: { type: "array" }, returns: { type: "array" } }) }]))),
    "gradio-queue-status": serverObject(["queue_size", "queue_eta"], { queue_size: unsigned, queue_eta: nonnegativeNumber,
        msg: { const: "estimation" }, rank: nullable(unsigned), avg_event_process_time: nullable(nonnegativeNumber),
        avg_event_concurrent_process_time: nullable(nonnegativeNumber), rank_eta: nullable(nonnegativeNumber) }),
    "gradio-startup-events": boolean, "gradio-reset": serverObject(["success"], { success: boolean }),
    routes: { type: "object", required: ["paths"], properties: { paths: { type: "object" } } },
    options: { type: "object" }, "options-set": { anyOf: [{ type: "null" }, { type: "object" }] },
    "internal-progress": serverObject(["active", "queued", "completed"], { active: boolean, queued: boolean,
        completed: boolean, progress: nullable(number), eta: nullable(number), live_preview: nullable(string),
        id_live_preview: nullable(integer), textinfo: nullable(string) }),
    "pending-tasks": serverObject(["size", "tasks"], { size: unsigned, tasks: strings }),
    "cmd-flags": { type: "object" }, ping: { type: "object" }, "profile-startup": { type: "object" },
    "quicksettings-hint": sdList(["name", "label"], { name: string, label: string }),
    ...Object.fromEntries(["interrupt", "skip", "refresh-checkpoints", "refresh-embeddings", "refresh-vae",
        "reload-checkpoint", "unload-checkpoint"].map(action => [action, { type: "object" }])),
    progress: serverObject(["progress", "eta_relative", "state"], {
        progress: number, eta_relative: number, state: { type: "object" }, current_image: nullable(string), textinfo: nullable(string) }),
    samplers: sdList(["name", "aliases", "options"], { name: string, aliases: strings, options: { type: "object" } }),
    schedulers: sdList(["name", "label"], { name: string, label: string, aliases: nullable(strings), default_rho: nullable(number), need_inner_model: nullable(boolean) }),
    upscalers: sdList(["name"], { name: string, model_name: nullable(string), model_path: nullable(string), model_url: nullable(string), scale: nullable(number) }),
    "latent-upscale-modes": sdList(["name"], { name: string }),
    "stable-diffusion-webui-models": sdList(["title", "model_name", "filename"], {
        title: string, model_name: string, filename: string, hash: nullable(string), sha256: nullable(string), config: nullable(string) }),
    "stable-diffusion-webui-vae": sdList(["model_name", "filename"], { model_name: string, filename: string }),
    hypernetworks: sdList(["name"], { name: string, path: nullable(string) }),
    "face-restorers": sdList(["name"], { name: string, cmd_dir: nullable(string) }),
    "realesrgan-models": sdList(["name"], { name: string, path: nullable(string), scale: nullable(integer) }),
    "prompt-styles": sdList(["name"], { name: string, prompt: nullable(string), negative_prompt: nullable(string) }),
    embeddings: serverObject(["loaded", "skipped"], Object.fromEntries(["loaded", "skipped"].map(key =>
        [key, { type: "object", additionalProperties: serverObject(["shape", "vectors"], {
            shape: integer, vectors: integer, step: integer, sd_checkpoint: string, sd_checkpoint_name: string }) }]))),
    memory: serverObject(["ram", "cuda"], { ram: { type: "object" }, cuda: { type: "object" } }),
    scripts: serverObject([], { txt2img: strings, img2img: strings }),
    "script-info": sdList(["args"], { name: string, is_alwayson: boolean, is_img2img: boolean, args: { type: "array" } }),
    extensions: sdList(["name", "remote", "branch", "commit_hash", "version", "commit_date", "enabled"], {
        name: string, remote: string, branch: string, commit_hash: string, version: string, commit_date: string, enabled: boolean }),
    "png-info": serverObject(["info", "items", "parameters"], { info: string, items: { type: "object" }, parameters: { type: "object" } }),
    interrogate: serverObject(["caption"], { caption: string }),
    "extra-single-image": serverObject(["html_info"], { html_info: string, image: string }),
    "extra-batch-images": serverObject(["html_info", "images"], { html_info: string, images: strings }),
    ...Object.fromEntries(["create-embedding", "create-hypernetwork", "train-embedding", "train-hypernetwork"]
        .map(action => [action, serverObject(["info"], { info: string })]))
};
  responseSchemas["koboldcpp/web-search"] = arrayOf({ type: "object", required: ["title", "url", "desc", "content"],
      properties: { title: string, url: string, desc: string, content: string } });
// The upstream plan is extensible and does not require individual fields.
responseSchemas["koboldcpp/music-prepare"] = { type: "object", properties: {
    caption: string, lyrics: string, bpm: { type: "number" }, duration: { type: "number" },
    keyscale: string, timesignature: string, vocal_language: string, task_type: string,
    seed: integer, audio_codes: string, abc: string, semantic_prefix: { type: "array", items: integer },
    musicfamily: string, rewrite_caption: boolean
} };
responseSchemas["llama-cpp/router-models"] = { type: "object", required: ["data"], properties: {
    data: { type: "array", items: { type: "object", required: ["id", "status"], properties: {
        id: nonempty, status: { type: "object", required: ["value"], properties: { value: string } } } } } } };
const assetRecord = serverObject(["id", "name", "created_at", "updated_at", "tags", "user_metadata"], {
    id: nonempty, name: string, created_at: string, updated_at: string, tags: strings, user_metadata: { type: "object" },
    size: { anyOf: [unsigned, { type: "null" }] }, is_immutable: boolean,
    metadata: { anyOf: [{ type: "object" }, { type: "null" }] },
    ...Object.fromEntries(["hash", "loader_path", "display_name", "asset_hash", "mime_type", "preview_url",
        "preview_id", "job_id", "prompt_id", "last_access_time"].map(key => [key, { anyOf: [string, { type: "null" }] }]))
});
const assetProgress = fields => serverObject(fields, Object.fromEntries(
    ["scanned", "total", "created", "skipped"].map(key => [key, unsigned])));
const comfyActionResponses = {
    "deploy-summary": serverObject(["custom_nodes", "models"], { custom_nodes: unsigned, models: unsigned }),
    "deploy-bundle": serverObject(["url", "bundle_id", "workspace_id", "expires_at"], {
        url: nonempty, bundle_id: nonempty, workspace_id: nonempty, expires_at: nonempty }),
    "chat-files": strings,
    "chat-create": serverObject(["filename"], { filename: nonempty }),
    "chat-reset": serverObject(["filename"], { filename: string }),
    "chat-input": serverObject(["request_id"], { request_id: nonempty }),
    "chat-history": arrayOf(serverObject(["kind", "text", "message_id"], {
        kind: { enum: ["user", "assistant"] }, text: string, message_id: string })),
    "chat-waiting": arrayOf(serverObject(["prompt_id", "request_id", "node_id"], {
        prompt_id: nonempty, request_id: nonempty, node_id: string })),
    "view-metadata": { type: "object", additionalProperties: string },
    "system-stats": serverObject(["system", "devices"], { system: { type: "object" }, devices: arrayOf({ type: "object" }) }),
    users: { anyOf: [serverObject(["storage", "users"], { storage: string, users: { type: "object", additionalProperties: string } }),
        serverObject(["storage", "migrated"], { storage: string, migrated: boolean })] },
    "user-create": string,
    jobs: serverObject(["jobs", "pagination"], { jobs: arrayOf(serverObject(["id", "status"], { id: nonempty, status: string })),
        pagination: serverObject(["offset", "limit", "total", "has_more"], { offset: unsigned,
            limit: { anyOf: [unsigned, { type: "null" }] }, total: unsigned, has_more: boolean }) }),
    job: serverObject(["id", "status"], { id: nonempty, status: string }),
    "jobs-cancel": serverObject(["cancelled"], { cancelled: boolean }),
    "userdata-list-v2": arrayOf(serverObject(["name", "path", "type"], {
        name: string, path: string, type: { enum: ["file", "directory"] }, size: unsigned, modified: number })),
    "userdata-list": arrayOf({ anyOf: [string, strings, { type: "object" }] }),
    "prompt-status": serverObject(["exec_info"], { exec_info: serverObject(["queue_remaining"], { queue_remaining: unsigned }) }),
    queue: serverObject(["queue_running", "queue_pending"], { queue_running: { type: "array" }, queue_pending: { type: "array" } }),
    history: { type: "object" }, "history-item": { type: "object" },
    "object-info": { type: "object" }, models: strings, "models-folder": strings,
    embeddings: strings, extensions: strings, features: { type: "object" },
    "default-workflow": { type: "object" }, "workflow-templates": { type: "object" }, i18n: { type: "object" },
    "job-cancel": serverObject(["cancelled"], { cancelled: boolean }),
    subgraphs: { type: "object", propertyNames: nonempty, additionalProperties: {
        ...serverObject(["source", "name", "info"], { source: string, name: string, info: { type: "object" } }),
        not: { anyOf: [{ required: ["path"] }, { required: ["data"] }] } } },
    subgraph: { anyOf: [{ type: "null" }, {
        ...serverObject(["source", "name", "info", "data"], { source: string, name: string, info: { type: "object" }, data: string }),
        not: { required: ["path"] } }] },
    "node-replacements": { type: "object", propertyNames: nonempty, additionalProperties: arrayOf(
        serverObject(["new_node_id"], { new_node_id: nonempty })) },
    "asset-upload": serverObject(["id", "name", "created_new", "created_at", "updated_at", "tags", "user_metadata"], {
        id: nonempty, name: nonempty, created_new: boolean, created_at: nonempty, updated_at: nonempty,
        tags: strings, user_metadata: { type: "object" } }),
    "asset-create-from-hash": serverObject(["id", "name", "created_new", "created_at", "updated_at", "tags", "user_metadata"], {
        id: nonempty, name: nonempty, created_new: boolean, created_at: nonempty, updated_at: nonempty,
        tags: strings, user_metadata: { type: "object" } }),
    "asset-hash-exists": serverObject(["exists"], { exists: boolean }),
    "asset-get": assetRecord, "asset-update": assetRecord,
    "asset-list": serverObject(["assets", "total", "has_more"], { assets: arrayOf(assetRecord), total: unsigned,
        has_more: boolean, next_cursor: { anyOf: [string, { type: "null" }] } }),
    "asset-tags": serverObject(["tags", "total", "has_more"], { tags: arrayOf(serverObject(["name", "count"],
        { name: nonempty, count: unsigned })), total: unsigned, has_more: boolean }),
    "asset-tags-refine": serverObject(["tag_counts"], { tag_counts: { type: "object", propertyNames: nonempty,
        additionalProperties: unsigned } }),
    "asset-tags-add": serverObject(["added", "already_present", "total_tags"], { added: strings, already_present: strings, total_tags: strings }),
    "asset-tags-remove": serverObject(["removed", "not_present", "total_tags", "protected"], {
        removed: strings, not_present: strings, total_tags: strings, protected: strings }),
    "asset-seed": { anyOf: [serverStatus("started"), serverObject(["status", "progress", "errors"], {
        status: { const: "completed" }, progress: assetProgress(["scanned", "total", "created", "skipped"]), errors: strings })] },
    "asset-seed-status": serverObject(["state", "errors"], { state: nonempty, errors: strings,
        progress: { anyOf: [assetProgress([]), { type: "null" }] } }),
    "asset-seed-cancel": serverObject(["status"], { status: { enum: ["cancelling", "idle"] } }),
    "asset-prune": serverObject(["status", "marked"], { status: { enum: ["completed", "cancelled"] }, marked: unsigned }),
    "asset-export": serverObject(["task_id", "status", "message"], { task_id: nonempty, status: { const: "created" }, message: string }),
    "asset-export-status": serverObject(["id", "task_name", "idempotency_key", "payload", "status", "create_time", "update_time"], {
        id: nonempty, task_name: { const: "task:export" }, idempotency_key: string, payload: { type: "object" },
        status: { enum: ["created", "running", "completed", "failed"] }, create_time: string, update_time: string,
        result: { type: "object" }, error_message: string }),
    "asset-export-url": serverObject(["url"], { url: string }),
    "models-experimental": arrayOf(serverObject(["name", "folders", "extensions"], { name: string, folders: strings, extensions: strings })),
    "models-experimental-folder": arrayOf(serverObject(["name", "pathIndex", "modified", "created", "size"], {
        name: string, pathIndex: integer, modified: { type: "number" }, created: { type: "number" }, size: { type: "number" } }))
};
responseSchemas["llama-cpp/storage-settings"] = { type: "object", required: ["writable"],
    properties: { writable: boolean, path: string, settings: { anyOf: [{ type: "object" }, { type: "null" }] } },
    if: { properties: { writable: { const: true } } }, then: { required: ["path", "settings"] } };
responseSchemas["llama-cpp/task-output"] = { type: "object",
    required: ["id", "conv_id", "status", "output", "next", "skipped"], properties: {
        id: unsigned, conv_id: string, status: string, output: string, next: unsigned, skipped: unsigned } };
responseSchemas["llama-cpp/task-create"] = { type: "object", required: ["id", "conv_id", "status", "offset"],
    properties: { id: unsigned, conv_id: string, status: string, offset: unsigned } };
responseSchemas["llama-cpp/task-stop"] = { type: "object", required: ["id", "conv_id", "status"],
    properties: { id: unsigned, conv_id: string, status: { enum: ["stopped", "exited"] } } };
responseSchemas["llama-cpp/slots"] = arrayOf({ type: "object", required: ["id", "is_processing"],
    properties: { id: unsigned, is_processing: boolean } });
responseSchemas["llama-cpp/tools-list"] = arrayOf({ type: "object", required: ["tool", "display_name", "type", "permissions", "definition"],
      properties: { tool: nonempty, display_name: string, type: string, permissions: { type: "object",
          required: ["write"], properties: { write: boolean } }, uses_cwd: boolean, mcp_server: string,
          definition: { type: "object" } } });
  responseSchemas["llama-cpp/tools-call"] = { type: "object" };
responseSchemas["llama-cpp/slot"] = { anyOf: [
    ...[["n_saved", "n_written", "save_ms"], ["n_restored", "n_read", "restore_ms"]].map(([count, io, timing]) => ({
        type: "object", required: ["id_slot", count, io, "filename"], properties: {
            id_slot: unsigned, [count]: unsigned, [io]: unsigned, filename: string,
            timings: { type: "object", required: [timing], properties: { [timing]: { type: "number" } } }
        }
    })),
    { type: "object", required: ["id_slot", "n_erased"], properties: { id_slot: unsigned, n_erased: unsigned } }
] };
responseSchemas["llama-cpp/stream-control"] = { type: "object", required: ["success"],
    properties: { success: boolean, message: string } };
responseSchemas["llama-cpp/stream-lookup"] = arrayOf({ type: "object",
    required: ["conversation_id", "is_done", "total_bytes", "started_at", "completed_at"], properties: {
        conversation_id: string, is_done: boolean, total_bytes: integer, started_at: integer, completed_at: integer
    } });
responseSchemas["llama-cpp/properties"] = { type: "object",
    required: ["default_generation_settings", "total_slots", "modalities", "is_sleeping"], properties: {
        default_generation_settings: { type: "object" }, total_slots: unsigned, modalities: { type: "object" },
        is_sleeping: boolean } };
responseSchemas["llama-cpp/loras"] = arrayOf({ type: "object", required: ["id", "path", "scale"],
    properties: { id: unsigned, path: string, scale: number, task_name: string, prompt_prefix: string,
        alora_invocation_string: string } });
responseSchemas["koboldcpp/voices"] = { anyOf: [arrayOf(string), arrayOf({ type: "object" }),
    { type: "object", required: ["status", "voices"], properties: { status: { const: "ok" }, voices: arrayOf(string) } }],
    description: "Format depends on the selected speaker endpoint." };
const encodedFile = { type: "object", required: ["content_type", "data_base64"], properties: {
    content_type: nonempty, data_base64: nonemptyBase64 } };
for (const key of ["vllm/image", "vllm/image-edit", "koboldcpp/image-upscale-batch"])
    responseSchemas[key] = arrayOf(encodedFile);
responseSchemas["comfyui/comfy-generate"] = arrayOf({ type: "object", required: ["name", "data_base64"],
    properties: { name: nonempty, data_base64: base64 } });
responseSchemas["vllm/speech-stream"] = { type: "array", minItems: 1, items: { ...base64, minLength: 1 } };
const matrix = columns => ({ type: "array", minItems: 3, maxItems: 3,
    items: { type: "array", minItems: columns, maxItems: columns, items: number } });
responseSchemas["vllm/video-depth"] = { type: "object", required: ["metadata", "video_base64", "depth_base64"],
    properties: { video_base64: { ...base64 },
        depth_base64: { ...base64 },
        metadata: { type: "object", required: ["created", "model", "width", "height", "num_frames", "fps", "metric", "depth_min", "depth_max"],
            properties: { created: integer, model: nonempty, width: { type: "integer", minimum: 1 },
                height: { type: "integer", minimum: 1 }, num_frames: { type: "integer", minimum: 1, maximum: 2048 },
                fps: { anyOf: [{ type: "number", minimum: 0 }, { type: "null" }] }, metric: boolean, inverse: boolean,
                depth_min: number, depth_max: number, frame_indices: arrayOf(unsigned),
                cameras: { anyOf: [{ type: "null" }, { type: "object", required: ["convention", "intrinsics", "extrinsics"],
                    properties: { convention: nonempty, intrinsics: arrayOf(matrix(3)), extrinsics: arrayOf(matrix(4)) } }] } } } } };
const fixedNumbers = length => ({ type: "array", minItems: length, maxItems: length, items: number });
const keypoints = dimensions => ({ type: "array", minItems: 70, maxItems: 70, items: fixedNumbers(dimensions) });
const bodyFields = { id: integer, box: fixedNumbers(4), focal_length: number, camera_translation: fixedNumbers(3),
    keypoints_3d: keypoints(3), keypoints_2d: keypoints(2), global_rotation: fixedNumbers(3),
    body_pose: fixedNumbers(133), hand_pose: fixedNumbers(108), shape: fixedNumbers(45), scale: fixedNumbers(28) };
responseSchemas["vllm/video-bodies"] = { type: "object", required: ["metadata", "vertices_base64"],
    properties: { vertices_base64: { ...base64 },
        metadata: { type: "object", required: ["created", "model", "width", "height", "num_frames", "fps",
            "keypoint_names", "skeleton", "convention", "frames"], properties: {
            created: integer, model: nonempty, width: { type: "integer", minimum: 1 },
            height: { type: "integer", minimum: 1 }, num_frames: { type: "integer", minimum: 1, maximum: 2048 },
            fps: { anyOf: [number, { type: "null" }] }, convention: nonempty,
            keypoint_names: { type: "array", minItems: 70, maxItems: 70, items: nonempty },
            skeleton: arrayOf({ type: "array", minItems: 2, maxItems: 2, items: { type: "integer", minimum: 0, maximum: 69 } }),
            frames: arrayOf({ type: "object", required: ["frame_index", "bodies"], properties: {
                frame_index: { type: "integer", minimum: 0, maximum: 2047 },
                bodies: arrayOf({ type: "object", required: Object.keys(bodyFields), properties: bodyFields }) } }) } } } };
responseSchemas["koboldcpp/image-options"] = { type: "object" };
responseSchemas["style-bert-vits2/phonemes"] = arrayOf({ type: "array", minItems: 2, maxItems: 2,
    prefixItems: [nonempty, integer], items: false });
const percentage = { type: "number", minimum: 0, maximum: 100 };
responseSchemas["style-bert-vits2/sb-status"] = { type: "object",
    required: ["devices", "gpu", "cpu_percent", "memory_total", "memory_available", "memory_used", "memory_percent"],
    properties: { devices: arrayOf(nonempty), cpu_percent: percentage, memory_percent: percentage,
        memory_total: unsigned, memory_available: unsigned, memory_used: unsigned,
        gpu: arrayOf({ type: "object", required: ["gpu_id", "gpu_load", "gpu_memory"], properties: {
            gpu_id: unsigned, gpu_load: { type: "number", minimum: 0, maximum: 1 },
            gpu_memory: { type: "object", required: ["total", "used", "free"],
                properties: { total: nonnegativeNumber, used: nonnegativeNumber, free: nonnegativeNumber } } } }) } };
const completionChoices = { type: "object", required: ["choices"], properties: {
    choices: { type: "array", minItems: 1, items: { type: "object", required: ["text"], properties: {
        text: string, index: unsigned, finish_reason: { anyOf: [string, { type: "null" }] } } } } } };
for (const backend of ["text-generation-webui", "lm-studio", "llama-cpp", "vllm"]) responseSchemas[backend + "/generate"] = completionChoices;
responseSchemas["koboldcpp/generate"] = { type: "object", required: ["results"], properties: {
    results: { type: "array", minItems: 1, items: { type: "object", required: ["text"], properties: { text: string } } } } };
const completionRecord = { type: "object", properties: { content: string, tokens: { type: "array", items: integer }, stop: boolean } };
for (const operation of ["completion", "infill"]) responseSchemas["llama-cpp/" + operation] = {
    anyOf: [completionRecord, { type: "array", items: completionRecord }], description: "Non-streaming native completion response." };
const ollamaModel = { type: "object", required: ["name", "model", "digest", "size", "details", "modified_at"], properties: {
    name: string, model: string, digest: string, size: unsigned, details: { type: "object" }, modified_at: string } };
responseSchemas["ollama/models"] = { type: "object", required: ["models"], properties: {
    models: { type: "array", items: ollamaModel } } };
responseSchemas["koboldcpp/models"] = { type: "object", required: ["models"], properties: {
    models: { type: "array", items: { type: "object" } } } };
responseSchemas["text-generation-webui/models"] = { type: "object", required: ["model_names"], properties: { model_names: strings } };
for (const backend of ["llama-cpp", "vllm"])
    responseSchemas[backend + "/models"] = { type: "object", required: ["object", "data"], properties: {
        object: { const: "list" }, data: { type: "array", items: { type: "object", required: ["id"], properties: { id: string } } } } };
responseSchemas["lm-studio/models"] = { type: "object", required: ["models"], properties: { models: { type: "array", items: {
    type: "object", required: ["type", "publisher", "key", "display_name", "quantization", "size_bytes", "loaded_instances", "max_context_length", "format"],
    properties: { type: { enum: ["llm", "embedding", "decision"] }, publisher: string, key: string, display_name: string,
        quantization: { anyOf: [{ type: "null" }, { type: "object", required: ["name", "bits_per_weight"],
            properties: { name: nullableString, bits_per_weight: number } }] }, size_bytes: number,
        max_context_length: { anyOf: [number, { type: "null" }] }, format: { enum: ["gguf", "mlx", null] },
        loaded_instances: { type: "array", items: { type: "object", required: ["id", "config"], properties: {
            id: string, config: { type: "object", required: ["context_length"], properties: { context_length: number,
                eval_batch_size: number, parallel: number, flash_attention: { anyOf: [boolean, { const: "auto" }] },
                num_experts: number, offload_kv_cache_to_gpu: boolean } } } } },
        params_string: nullableString, architecture: nullableString, description: nullableString,
        variants: strings, selected_variant: string, decision_type: string, has_vision_adapter: boolean,
        capabilities: { type: "object", required: ["vision", "trained_for_tool_use"], properties: {
            vision: boolean, trained_for_tool_use: boolean, reasoning: { type: "object", required: ["allowed_options", "default"],
                properties: { allowed_options: strings, default: string } } } } },
    allOf: [{ if: { required: ["variants"] }, then: { required: ["selected_variant"] } },
        { if: { required: ["selected_variant"] }, then: { required: ["variants"] } }] } } } };
const openAiEmbeddings = { type: "object", required: ["object", "data", "model", "usage"], properties: {
    object: { const: "list" }, model: nonempty,
    data: { type: "array", minItems: 1, items: { type: "object", required: ["object", "index", "embedding"],
        properties: { object: { const: "embedding" }, index: unsigned,
            embedding: { anyOf: [{ type: "array", minItems: 1, items: number }, nonempty] } } } },
    usage: { type: "object", required: ["prompt_tokens", "total_tokens"], properties: { prompt_tokens: unsigned, total_tokens: unsigned } }
}, description: "OpenAI-compatible embeddings route. Native routes and requested encoding may differ." };
responseSchemas["llama-cpp/health"] = { type: "object", required: ["status"], properties: { status: { const: "ok" } } };
// OpenAI-compatible Responses fields. Providers may omit optional metadata and
// introduce new output item types, so retain additional fields and types.
// https://platform.openai.com/docs/api-reference/responses/object
const responseUsage = { type: "object", properties: {
    input_tokens: unsigned, output_tokens: unsigned, total_tokens: unsigned,
    input_tokens_details: { anyOf: [{ type: "object", properties: { cached_tokens: unsigned } }, { type: "null" }] },
    output_tokens_details: { anyOf: [{ type: "object", properties: { reasoning_tokens: unsigned } }, { type: "null" }] }
} };
const responseContent = { type: "object", properties: {
    type: string, text: string, refusal: string, annotations: { type: "array" },
    logprobs: { anyOf: [{ type: "array" }, { type: "null" }] }
} };
const responseOutputItem = { type: "object", required: ["type"], properties: {
    type: nonempty, id: string, status: string, role: string,
    content: { type: "array", items: responseContent }, name: string, arguments: string, call_id: string,
    summary: { type: "array", items: responseContent }
} };
for (const backend of ["ollama", "llama-cpp", "koboldcpp", "vllm", "lm-studio"])
    responseSchemas[backend + "/responses"] = { type: "object", required: ["id", "output"], properties: {
        id: nonempty, object: { const: "response" }, created_at: number, model: string, status: string,
        output: { type: "array", items: responseOutputItem }, output_text: string,
        usage: { anyOf: [responseUsage, { type: "null" }] },
        error: { anyOf: [{ type: "object", properties: { code: string, message: string } }, { type: "null" }] },
        incomplete_details: { anyOf: [{ type: "object", properties: { reason: string } }, { type: "null" }] }
    } };
responseSchemas["ollama/ollama-response"] = responseSchemas["ollama/responses"];
const vllmOutputItem = { ...responseOutputItem, allOf: [
    { if: { properties: { type: { const: "message" } } }, then: { required: ["id", "content", "role", "status"], properties: {
        role: { const: "assistant" }, status: { enum: ["in_progress", "completed", "incomplete"] },
        content: { type: "array", items: { type: "object", required: ["type"], properties: { type: string }, allOf: [
            { if: { properties: { type: { const: "output_text" } } }, then: { required: ["text", "annotations"],
                properties: { text: string, annotations: { type: "array" }, logprobs: { anyOf: [{ type: "array" }, { type: "null" }] } } } },
            { if: { properties: { type: { const: "refusal" } } }, then: { required: ["refusal"], properties: { refusal: string } } }
        ] } } } } },
    { if: { properties: { type: { const: "function_call" } } }, then: { required: ["arguments", "call_id", "name"],
        properties: { arguments: string, call_id: string, name: string } } },
    { if: { properties: { type: { const: "reasoning" } } }, then: { required: ["id", "summary"],
        properties: { id: string, summary: { type: "array", items: { type: "object", required: ["type", "text"],
            properties: { type: { const: "summary_text" }, text: string } } } } } }
] };
responseSchemas["vllm/responses"] = { ...responseSchemas["vllm/responses"], properties: {
    ...responseSchemas["vllm/responses"].properties, output: { type: "array", items: vllmOutputItem } } };
responseSchemas["vllm/response-get"] = responseSchemas["vllm/responses"];
responseSchemas["vllm/response-cancel"] = { ...responseSchemas["vllm/responses"],
    required: ["id", "output", "status"], properties: { ...responseSchemas["vllm/responses"].properties,
        status: { const: "cancelled" } } };
responseSchemas["ollama/compact"] = { type: "object", required: ["id", "object", "created_at", "output"], properties: {
    id: nonempty, object: { const: "response.compaction" }, created_at: unsigned,
    output: { type: "array", minItems: 1, maxItems: 1, items: { type: "object", required: ["type", "encrypted_content"],
        properties: { type: { const: "compaction" }, encrypted_content: nonempty } } } } };
responseSchemas["vllm/tokenize"] = { type: "object", required: ["count", "max_model_len", "tokens"], properties: {
    count: unsigned, max_model_len: { type: "integer", minimum: 1 }, tokens: { type: "array", items: unsigned },
    token_strs: { anyOf: [strings, { type: "null" }] } } };
responseSchemas["koboldcpp/tokenize"] = { type: "object", required: ["value"], properties: {
    value: number, ids: { type: "array", items: integer }, tokens: { type: "array", items: integer } },
    anyOf: [{ required: ["ids"] }, { required: ["tokens"] }] };
responseSchemas["koboldcpp/detokenize"] = { type: "object", required: ["result", "success"], properties: { result: string, success: boolean } };
responseSchemas["vllm/detokenize"] = { type: "object", required: ["prompt"], properties: { prompt: string } };
responseSchemas["llama-cpp/apply-template"] = { type: "object", required: ["prompt"], properties: { prompt: string } };
responseSchemas["text-generation-webui/model-info"] = { type: "object", required: ["model_name", "lora_names"],
    properties: { model_name: string, lora_names: strings } };
const modelDetail = { type: "object", required: ["id", "object", "created", "owned_by"], properties: {
    id: string, object: { const: "model" }, created: integer, owned_by: string } };
for (const backend of ["text-generation-webui", "ollama"]) responseSchemas[backend + "/get-model"] = modelDetail;
const tokenCount = { type: "object", required: ["object", "input_tokens"], properties: {
    object: { const: "response.input_tokens" }, input_tokens: unsigned } };
for (const operation of ["count-chat-tokens", "count-response-tokens"]) responseSchemas["llama-cpp/" + operation] = tokenCount;
for (const backend of ["vllm", "llama-cpp"])
    responseSchemas[backend + "/count-message-tokens"] = { type: "object", required: ["input_tokens"], properties: {
        input_tokens: unsigned, context_management: { anyOf: [{ type: "null" }, { type: "object", properties: {
            original_input_tokens: unsigned } }] } } };
responseSchemas["vllm/count-message-tokens"].properties.context_management.anyOf[1].required = ["original_input_tokens"];
responseSchemas["llama-cpp/vertex-predict"] = { type: "object", required: ["predictions"], properties: {
    predictions: { type: "array", minItems: 1 } } };
responseSchemas["text-generation-webui/billing"] = { type: "object", required: ["total_usage"], properties: { total_usage: number } };
responseSchemas["text-generation-webui/health"] = { type: "object", required: ["status"], properties: { status: { const: "ok" } } };
responseSchemas["text-generation-webui/chat-prompt"] = { type: "object", required: ["prompt"], properties: { prompt: string } };
responseSchemas["text-generation-webui/tokenize"] = { type: "object", required: ["tokens", "length"], properties: {
    tokens: { type: "array", items: integer }, length: unsigned }, description: "Length must equal the number of tokens." };
responseSchemas["text-generation-webui/detokenize"] = { type: "object", required: ["text"], properties: { text: string } };
const numericMap = { type: "object", additionalProperties: number };
responseSchemas["text-generation-webui/logits"] = { anyOf: [numericMap, { type: "object", required: ["logits"], properties: { logits: numericMap } }] };
responseSchemas["text-generation-webui/moderations"] = { type: "object", required: ["results"], properties: {
    results: { type: "array", items: { type: "object", required: ["flagged", "categories", "category_scores"], properties: {
        flagged: boolean, categories: { type: "object", additionalProperties: boolean },
        category_scores: numericMap } } } }, description: "Result count must match input except for the disabled moderation stub." };
responseSchemas["text-generation-webui/tg-image"] = { type: "object", required: ["created", "data"], properties: {
    created: integer, data: { type: "array", items: { type: "object", anyOf: [{ required: ["b64_json"], properties: { b64_json: string } },
        { required: ["url"], properties: { url: string } }] } } } };
for (const operation of ["model", "lora", "stop"]) responseSchemas["text-generation-webui/" + operation] = { const: "OK" };
for (const backend of ["text-generation-webui", "llama-cpp", "vllm"])
    responseSchemas[backend + "/transcribe"] = { type: "object", required: ["text"], properties: { text: string },
        description: "JSON response format only. Other requested formats may return text or streamed events." };
const audioSegment = { type: "object", required: ["text", "start", "end"], properties: {
    text: string, start: nonnegativeNumber, end: nonnegativeNumber, id: { anyOf: [string, integer] }, speaker: string } };
const audioWord = { type: "object", required: ["word", "start", "end"], properties: {
    word: string, start: nonnegativeNumber, end: nonnegativeNumber } };
for (const backend of ["text-generation-webui", "llama-cpp", "vllm", "koboldcpp"])
    responseSchemas[backend + "/transcribe"] = { type: "object", required: ["text"], properties: {
        text: string, task: string, language: string, duration: number, usage: { type: "object" },
        segments: { type: "array", items: audioSegment }, words: { type: "array", items: audioWord } },
        description: "JSON response format only. Segment and word end times must be at least their start times." };
for (const backend of ["vllm", "ollama"])
    responseSchemas[backend + "/translate"] = { ...responseSchemas["vllm/transcribe"],
        description: "JSON translation response only. Other formats and streaming are selected by the request." };
responseSchemas["ollama/transcribe"] = responseSchemas["vllm/transcribe"];
responseSchemas["koboldcpp/music-transcribe"] = { type: "object", required: ["text", "abc"],
    properties: { text: string, abc: string } };
responseSchemas["ollama/version"] = { type: "object", required: ["version"], properties: { version: nonempty } };
responseSchemas["koboldcpp/version"] = responseSchemas["ollama/version"];
responseSchemas["ollama/running-models"] = { type: "object", required: ["models"], properties: {
    models: { type: "array", items: { ...ollamaModel, required: ollamaModel.required.filter(key => key !== "modified_at"),
        properties: { ...ollamaModel.properties, expires_at: string, size_vram: unsigned, context_length: unsigned } } } } };
responseSchemas["koboldcpp/running-models"] = { type: "object", required: ["models"], properties: {
    models: { type: "array", items: { type: "object" } } } };
const ollamaShow = { type: "object", properties: {
    ...Object.fromEntries(["runner", "license", "parameters", "template", "system", "renderer", "parser", "template_source",
        "remote_model", "remote_host", "modified_at", "requires"].map(key => [key, string])),
    ...Object.fromEntries(["licenses", "capabilities", "voices"].map(key => [key, strings])),
    ...Object.fromEntries(["details", "model_info", "projector_info"].map(key => [key, { type: "object" }])),
    serving_context_length: unsigned, messages: { type: "array", items: { type: "object", required: ["role", "content"],
        properties: { role: string, content: string, thinking: string, tool_name: string, tool_call_id: string,
            images: { type: "array", items: { type: "object" } }, tool_calls: { type: "array", items: { type: "object" } } } } } } };
responseSchemas["ollama/show-model"] = { ...ollamaShow, properties: { ...ollamaShow.properties,
    manifests: { type: "array", items: ollamaShow } } };
responseSchemas["ollama/cloud-status"] = { type: "object", required: ["cloud"], properties: {
    cloud: { type: "object", required: ["disabled", "source"], properties: {
        disabled: boolean, source: { enum: ["none", "env", "config", "both"] } } } } };
responseSchemas["ollama/recommendations"] = { type: "object", required: ["recommendations"], properties: {
    recommendations: { type: "array", items: { type: "object", required: ["model", "description"], properties: {
        model: nonempty, description: string, context_length: unsigned, max_output_tokens: unsigned,
        vram_bytes: unsigned, required_plan: string } } },
    mappings: { type: "object", additionalProperties: { type: "object", required: ["model"],
        properties: { model: nonempty, required_plan: string } } } } };
responseSchemas["vllm/cohere-chat"] = { type: "object", required: ["id", "finish_reason", "message"], properties: {
    id: nonempty, finish_reason: string, message: { type: "object" },
    usage: { anyOf: [{ type: "object" }, { type: "null" }] }, logprobs: { anyOf: [{ type: "array" }, { type: "null" }] } } };
responseSchemas["vllm/cohere-embed"] = { type: "object", required: ["id", "embeddings", "meta"], properties: {
    id: string, meta: { type: "object" }, texts: strings, embeddings: { type: "object", minProperties: 1,
        additionalProperties: { type: "array", items: { anyOf: [string, { type: "array", items: number }] } } } },
    description: "Requested embedding types and input counts must match the response." };
const videoJob = { type: "object", required: ["id", "status"], properties: {
    id: nonempty, status: nonempty, created_at: integer } };
for (const operation of ["video", "video-get"]) responseSchemas["vllm/" + operation] = videoJob;
const videoJobs = { type: "array", items: videoJob };
responseSchemas["vllm/video-list"] = { anyOf: [videoJobs, { type: "object", required: ["data"], properties: { data: videoJobs } }] };
responseSchemas["vllm/video-delete"] = { type: "object", description: "The response body may be empty." };
responseSchemas["vllm/voices"] = { type: "object", required: ["voices", "uploaded_voices"], properties: {
    voices: strings, uploaded_voices: { type: "array", items: { type: "object",
        required: ["name", "consent", "created_at", "file_size", "mime_type"], properties: {
            name: string, consent: string, created_at: number, file_size: number, mime_type: string } } } } };
responseSchemas["vllm/voice-upload"] = { type: "object", required: ["success", "voice"], properties: {
    success: { const: true }, voice: { type: "object", required: ["name"], properties: { name: string } } } };
responseSchemas["vllm/voice-delete"] = { type: "object", required: ["success"], properties: { success: { const: true } } };
const nameToId = { type: "object", propertyNames: nonempty, additionalProperties: unsigned };
const idToName = { type: "object", propertyNames: { type: "string", pattern: "^[0-9]+$" }, additionalProperties: nonempty };
const styleModels = { type: "object", propertyNames: { type: "string", pattern: "^[0-9]+$" },
    additionalProperties: { type: "object", required: ["config_path", "model_path", "device", "spk2id", "id2spk", "style2id"],
        properties: { config_path: nonempty, model_path: nonempty, device: nonempty,
            spk2id: nameToId, id2spk: idToName, style2id: nameToId } } };
for (const operation of ["sb-models", "sb-refresh"]) responseSchemas["style-bert-vits2/" + operation] = styleModels;
const editorUuid = { type: "string", pattern: "^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}(?![\\s\\S])" };
const editorWord = { type: "object", required: ["surface", "part_of_speech", "part_of_speech_detail_1",
    "part_of_speech_detail_2", "part_of_speech_detail_3", "inflectional_type", "inflectional_form", "stem",
    "yomi", "pronunciation", "accent_associative_rule", "priority", "context_id", "accent_type", "mora_count"],
    properties: { ...Object.fromEntries(["surface", "part_of_speech", "part_of_speech_detail_1",
        "part_of_speech_detail_2", "part_of_speech_detail_3", "inflectional_type", "inflectional_form",
        "stem", "yomi", "pronunciation", "accent_associative_rule"].map(key => [key, string])),
        priority: { type: "integer", minimum: 0, maximum: 10 }, context_id: integer,
        accent_type: unsigned, mora_count: unsigned } };
const editorUuidResponse = { type: "object", required: ["uuid"], properties: { uuid: editorUuid } };
const styleEditorResponses = {
    "/api/version": string, "/api/normalize": string,
    "/api/g2p": arrayOf({ type: "object", required: ["mora", "tone"], properties: { mora: string, tone: integer } }),
    "/api/models_info": arrayOf({ type: "object", required: ["name", "files", "styles", "speakers"],
        properties: { name: string, files: strings, styles: strings, speakers: strings } }),
    "/api/user_dict": { type: "object", propertyNames: editorUuid, additionalProperties: editorWord },
    "/api/user_dict_word": editorUuidResponse
};
// The Editor is a separate HTTP server accessed through the request operation.
// Publish its request shapes as well as its response schemas.
const editorText = { type: "object", required: ["text"], properties: { text: string } };
const editorSynthesis = { type: "object", required: ["model", "modelFile", "text", "moraToneList"],
    properties: {
        model: string, modelFile: string, text: string,
        moraToneList: arrayOf({ type: "object", required: ["mora", "tone"],
            properties: { mora: string, tone: { enum: [0, 1] } } }),
        style: string, assistText: string, speaker: { type: ["string", "null"] },
        ...Object.fromEntries(["styleWeight", "assistTextWeight", "noise", "noisew", "sdpRatio",
            "silenceAfter", "pitchScale", "intonationScale"].map(key => [key, number])),
        speed: { type: "number", exclusiveMinimum: 0 }, language: { enum: ["JP", "EN", "ZH"] }
    } };
const editorWordRequest = { type: "object", required: ["surface", "pronunciation", "accent_type"],
    properties: { surface: string, pronunciation: string,
        accent_type: { type: "integer", minimum: 0, maximum: 2147483647 },
        priority: { type: "integer", minimum: 0, maximum: 10 } } };
// Upstream multi_synthesis does not pass speaker to model.infer.
const editorMultiLine = { ...editorSynthesis, properties: { ...editorSynthesis.properties, speaker: { type: "null" } } };
const styleEditorRequests = {
    "/api/g2p": editorText, "/api/normalize": editorText,
    "/api/synthesis": editorSynthesis,
    "/api/multi_synthesis": { type: "object", required: ["lines"], properties: { lines: {
        type: "array", minItems: 1, items: editorMultiLine } } },
    "/api/user_dict_word": editorWordRequest
};
const messageBlock = { type: "object", required: ["type"], properties: { type: { enum: ["text", "thinking", "tool_use"] } }, allOf: [
    { if: { properties: { type: { const: "text" } } }, then: { required: ["text"], properties: { text: string } } },
    { if: { properties: { type: { const: "thinking" } } }, then: { required: ["thinking"], properties: { thinking: string } } },
    { if: { properties: { type: { const: "tool_use" } } }, then: { required: ["id", "name", "input"],
        properties: { id: string, name: string, input: { type: "object" } } } }
] };
const anthropicMessage = { type: "object", required: ["id", "type", "role", "model", "content"], properties: {
    id: nonempty, type: { const: "message" }, role: { const: "assistant" }, model: nonempty,
    content: { type: "array", items: messageBlock }, stop_reason: string,
    stop_sequence: { anyOf: [string, { type: "null" }] }, usage: { type: "object", required: ["input_tokens", "output_tokens"],
        properties: { input_tokens: unsigned, output_tokens: unsigned } } } };
for (const backend of ["llama-cpp", "koboldcpp", "lm-studio", "vllm"])
    responseSchemas[backend + "/messages"] = anthropicMessage;
responseSchemas["vllm/messages"] = { ...anthropicMessage, properties: { ...anthropicMessage.properties,
    stop_reason: { enum: ["end_turn", "max_tokens", "stop_sequence", "tool_use", null] },
    usage: { anyOf: [anthropicMessage.properties.usage, { type: "null" }] } } };
responseSchemas["ollama/messages"] = { ...anthropicMessage,
    required: [...anthropicMessage.required, "stop_reason", "usage"],
    properties: { ...anthropicMessage.properties, stop_reason: { enum: ["end_turn", "max_tokens", "tool_use", "stop_sequence"] } } };
responseSchemas["text-generation-webui/messages"] = { ...anthropicMessage,
    required: [...anthropicMessage.required, "stop_reason", "stop_sequence", "usage"] };
const openAiChat = { type: "object", required: ["choices"], properties: {
    choices: { type: "array", minItems: 1, items: { type: "object", required: ["message"], properties: {
        index: unsigned, message: { type: "object", properties: {
            role: string, content: { anyOf: [string, { type: "null" }] }, reasoning: { anyOf: [string, { type: "null" }] },
            tool_calls: { type: "array" } } } } } } } };
for (const backend of ["text-generation-webui", "koboldcpp", "llama-cpp", "vllm"])
    responseSchemas[backend + "/chat"] = openAiChat;
for (const operation of ["chat", "generate"]) {
    const base = responseSchemas["text-generation-webui/" + operation];
    responseSchemas["text-generation-webui/" + operation] = { ...base,
        required: [...base.required, "id", "model", "usage"], properties: { ...base.properties,
            id: nonempty, model: nonempty, created: unsigned,
            object: { const: operation === "chat" ? "chat.completion" : "text_completion" },
            usage: { type: "object", properties: { prompt_tokens: unsigned, completion_tokens: unsigned, total_tokens: unsigned } } } };
}
const nullableVllm = rule => ({ anyOf: [rule, { type: "null" }] });
const vllmUsage = { type: "object", required: ["prompt_tokens", "completion_tokens", "total_tokens"], properties: {
    prompt_tokens: unsigned, completion_tokens: nullableVllm(unsigned), total_tokens: unsigned,
    prompt_tokens_details: nullableVllm({ type: "object", properties: {
        cached_tokens: nullableVllm(unsigned), created_cache_tokens: nullableVllm(unsigned),
        multimodal_tokens: nullableVllm({ type: "object", additionalProperties: unsigned }) } }),
    completion_tokens_details: nullableVllm({ type: "object", properties: { reasoning_tokens: unsigned } }) } };
const vllmMetrics = { type: "object", properties: {
    ...Object.fromEntries(["time_to_first_token_ms", "time_to_first_content_token_ms", "generation_time_ms", "queue_time_ms",
        "mean_itl_ms", "tokens_per_second"].map(name => [name, nullableVllm(number)])),
    speculative_decoding: nullableVllm({ type: "object", required: ["mean_acceptance_length", "draft_acceptance_rate",
        "acceptance_histogram", "num_spec_steps", "num_accepted_draft_tokens", "num_draft_tokens", "num_spec_tokens",
        "num_verified_draft_tokens"], properties: {
        mean_acceptance_length: number, draft_acceptance_rate: number, acceptance_histogram: { type: "array", items: integer },
        ...Object.fromEntries(["num_spec_steps", "num_accepted_draft_tokens", "num_draft_tokens", "num_spec_tokens", "num_verified_draft_tokens"]
            .map(name => [name, integer])),
        ...Object.fromEntries(["per_step_accepted", "per_step_drafted", "per_step_verified"]
            .map(name => [name, nullableVllm({ type: "array", items: integer })])) } }) } };
const vllmChatLogprobs = { type: "object", properties: { content: nullableVllm({ type: "array", items: {
    type: "object", required: ["token", "logprob"], properties: { token: string, logprob: number,
        bytes: nullableVllm({ type: "array", items: integer }), top_logprobs: { type: "array", items: {
            type: "object", required: ["token", "logprob"], properties: { token: string, logprob: number,
                bytes: nullableVllm({ type: "array", items: integer }) } } } } } }) } };
const vllmCompletionLogprobs = { type: "object", properties: { text_offset: { type: "array", items: integer },
    token_logprobs: { type: "array", items: nullableVllm(number) }, tokens: strings,
    top_logprobs: { type: "array", items: nullableVllm({ type: "object", additionalProperties: number }) } } };
const vllmFunctionCall = { type: "object", required: ["name", "arguments"], properties: { name: string, arguments: string } };
const vllmMessage = { type: "object", required: ["role"], properties: {
    role: string, content: nullableVllm(string), refusal: nullableVllm(string), reasoning: nullableVllm(string),
    annotations: nullableVllm({ type: "array", items: { type: "object" } }),
    audio: nullableVllm({ type: "object", required: ["id", "data", "expires_at", "transcript"], properties: {
        id: string, data: string, expires_at: integer, transcript: string } }),
    function_call: nullableVllm(vllmFunctionCall), tool_calls: { type: "array", items: {
        type: "object", required: ["function"], properties: { id: string, type: { const: "function" }, function: vllmFunctionCall } } }
} };
for (const operation of ["chat", "generate"]) {
    const base = responseSchemas["vllm/" + operation];
    responseSchemas["vllm/" + operation] = { ...base, required: [...base.required, "model", "usage"], properties: {
        ...base.properties, model: nonempty, usage: vllmUsage, id: string, created: unsigned,
        object: { const: operation === "chat" ? "chat.completion" : "text_completion" },
        service_tier: { anyOf: [string, { type: "null" }] }, system_fingerprint: { anyOf: [string, { type: "null" }] },
        kv_transfer_params: { anyOf: [{ type: "object" }, { type: "null" }] },
        ec_transfer_params: { anyOf: [{ type: "object" }, { type: "null" }] }, metrics: nullableVllm(vllmMetrics),
        ...(operation === "chat" ? {
            prompt_logprobs: nullableVllm({ type: "array", items: nullableVllm({ type: "object" }) }),
            prompt_token_ids: nullableVllm({ type: "array", items: unsigned }), prompt_text: nullableVllm(string)
        } : {})
    } };
    const choice = responseSchemas["vllm/" + operation].properties.choices.items;
    responseSchemas["vllm/" + operation].properties.choices = { ...base.properties.choices, items: {
        ...choice, required: [...choice.required, "index"], properties: { ...choice.properties, index: unsigned, finish_reason: nullableVllm(string),
            ...(operation === "chat" ? { message: vllmMessage } : {}),
            stop_reason: nullableVllm({ anyOf: [integer, string] }),
            logprobs: nullableVllm(operation === "chat" ? vllmChatLogprobs : vllmCompletionLogprobs),
            token_ids: nullableVllm({ type: "array", items: integer }), routed_experts: nullableVllm(string),
            weight_versions: nullableVllm({ type: "array", items: { type: "object", required: ["version", "start", "end"],
                properties: { version: string, start: integer, end: integer } } }),
            ...(operation === "generate" ? {
                prompt_logprobs: nullableVllm({ type: "array", items: nullableVllm({ type: "object" }) }),
                prompt_token_ids: nullableVllm({ type: "array", items: integer })
            } : {}) }
    } };
}
for (const backend of ["text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm"])
    responseSchemas[backend + "/embeddings"] = openAiEmbeddings;
const scoreRecord = { type: "object", required: ["index", "object", "score"], properties: {
    index: unsigned, object: { const: "score" }, score: number } };
for (const operation of ["score", "generative-score"])
    responseSchemas["vllm/" + operation] = { type: "object", required: ["data"], properties: {
        data: { type: "array", minItems: 1, items: scoreRecord } } };
const decisionName = { anyOf: [string, { type: "null" }] };
const vllmCacheSalt = { anyOf: [{ type: "string", minLength: 1, maxLength: 128,
    pattern: "^[^@/\\\\\\x00]+$" }, { type: "null" }] };
const decisionChoice = { anyOf: [string, boolean] };
const decisionAnswer = (type, required, properties) => ({ ...serverObject(["name", ...required], {
    type: { const: type }, name: decisionName, ...properties }), additionalProperties: false });
const decisionAnswers = { anyOf: [
    decisionAnswer("predicate", ["probability"], { probability: { type: "number" } }),
    decisionAnswer("choice", ["choice", "probabilities", "confidence"], { choice: decisionChoice,
        probabilities: arrayOf(serverObject(["value", "probability"], { value: decisionChoice, probability: { type: "number" } })),
        confidence: { type: "number" } }),
    decisionAnswer("score", ["score", "probabilities", "confidence"], { score: { type: "number" },
        probabilities: arrayOf(serverObject(["value", "label", "probability"], { value: integer, label: string, probability: { type: "number" } })),
        confidence: { type: "number" } })] };
responseSchemas["vllm/decision"] = serverObject(["model", "answers", "usage"], { model: string,
    answers: arrayOf(decisionAnswers), usage: serverObject(["input_tokens", "input_tokens_details", "output_tokens", "output_tokens_details", "total_tokens"], {
        input_tokens: integer, input_tokens_details: serverObject([], { cached_tokens: integer, cache_write_tokens: integer }),
        output_tokens: integer, output_tokens_details: serverObject([], { reasoning_tokens: integer }), total_tokens: integer }) });
responseSchemas["lm-studio/systemone"] = { type: "object", required: ["answers"], properties: {
    answers: { type: "object" } }, description: "Answer keys correspond to the submitted question IDs." };
const probabilityMap = { type: "object", additionalProperties: { type: "number" } };
const stringMap = { type: "object", additionalProperties: string };
const systemAnswer = { anyOf: [
    serverObject(["type", "noul", "probabilities", "confidence"], { type: { const: "noul" }, noul: { type: "number" }, probabilities: probabilityMap, confidence: { type: "number" } }),
    serverObject(["type", "choice", "probabilities", "confidence"], { type: { const: "choice" }, choice: string, probabilities: probabilityMap, confidence: { type: "number" } }),
    serverObject(["type", "score", "legend", "probabilities", "confidence"], { type: { const: "score" }, score: { type: "number" }, legend: stringMap, probabilities: probabilityMap, confidence: { type: "number" } })] };
const diagnostics = { type: "object", additionalProperties: serverObject(["label_mass", "argmax_is_label"], {
    label_mass: { type: "number" }, argmax_is_label: boolean }) };
responseSchemas["vllm/systemone"] = serverObject(["id", "object", "created", "model", "answers", "usage", "diagnostics"], {
    id: string, object: { const: "structured_decision" }, created: integer, model: string,
    answers: { type: "object", additionalProperties: systemAnswer },
    usage: serverObject(["input_tokens", "output_tokens"], { input_tokens: integer, output_tokens: integer }), diagnostics,
    joint: { anyOf: [{ type: "null" }, serverObject(["canvases"], { canvases: arrayOf(serverObject(["questions", "width", "slots"], {
        questions: strings, width: integer, slots: arrayOf(integer) })) })] } });
responseSchemas["ollama/systemone"] = { type: "object", required: ["model", "answers", "usage"], properties: {
    model: nonempty, answers: { type: "object", additionalProperties: { type: "object" } },
    usage: { type: "object", required: ["input_tokens", "output_tokens"], properties: {
        input_tokens: unsigned, output_tokens: unsigned } } },
    description: "The model must match the request and each question ID must have an answer object." };
responseSchemas["vllm/rerank"] = { type: "object", required: ["results"], properties: {
    results: { type: "array", items: { type: "object", required: ["index", "relevance_score"], properties: {
        index: unsigned, relevance_score: number, document: { anyOf: [string, { type: "object" }, { type: "array" }, { type: "null" }] } } } } } };
responseSchemas["vllm/pooling"] = { type: "object", required: ["data"], properties: {
    data: { type: "array", items: { type: "object", required: ["index", "data"], properties: { index: unsigned } } } } };
responseSchemas["vllm/classify"] = { type: "object", required: ["data"], properties: {
    data: { type: "array", minItems: 1, items: { type: "object", required: ["index", "label", "probs", "num_classes"], properties: {
        index: unsigned, label: { anyOf: [string, { type: "null" }] }, probs: { type: "array", minItems: 1, items: number },
        num_classes: { type: "integer", minimum: 1 } } } } } };
const tokenIds = { type: "array", items: unsigned };
const rendered = { type: "object", required: ["token_ids"], properties: { token_ids: { ...tokenIds, minItems: 1 } } };
responseSchemas["vllm/render"] = { anyOf: [rendered, { type: "array", minItems: 1, items: rendered }] };
responseSchemas["vllm/token-generation"] = { type: "object", required: ["choices"], properties: {
    request_id: string, model: { anyOf: [string, { type: "null" }] },
    created: { anyOf: [integer, { type: "null" }] }, usage: { anyOf: [{ type: "object" }, { type: "null" }] },
    prompt_logprobs: { anyOf: [{ type: "array" }, { type: "null" }] },
    prompt_token_id_logprobs: { anyOf: [string, { type: "null" }] },
    prompt_token_ids: { anyOf: [tokenIds, { type: "null" }] },
    ...Object.fromEntries(["mm_placeholders", "mm_hashes", "metrics", "kv_transfer_params", "ec_transfer_params"]
        .map(key => [key, { anyOf: [{ type: "object" }, { type: "null" }] }])),
    output_mode: { enum: ["tokens", "text", "derender"] }, choices: { type: "array", minItems: 1,
        items: { type: "object", required: ["index", "token_ids"], properties: { token_ids: { anyOf: [tokenIds, { type: "null" }] },
            index: integer, stop_reason: { anyOf: [integer, string, { type: "null" }] },
            routed_experts: { anyOf: [string, { type: "null" }] },
            sampling_mask: { anyOf: [{ type: "array", items: { type: "array", items: integer } }, { type: "null" }] },
            weight_versions: { anyOf: [{ type: "array", items: { type: "object" } }, { type: "null" }] },
            logprobs: { anyOf: [{ type: "object" }, { type: "null" }] },
            finish_reason: { anyOf: [string, { type: "null" }] }, text: string, message: { type: "object" } } } } } };
responseSchemas["lm-studio/chat"] = { type: "object", required: ["model_instance_id", "output", "stats"], properties: {
    model_instance_id: nonempty, response_id: nonempty,
    output: { type: "array", items: { type: "object", required: ["type"], properties: {
        type: { enum: ["message", "reasoning", "tool_call", "invalid_tool_call"] } }, allOf: [
        { if: { properties: { type: { enum: ["message", "reasoning"] } } }, then: { required: ["content"], properties: { content: string } } },
        { if: { properties: { type: { const: "tool_call" } } }, then: { required: ["tool", "arguments", "output", "provider_info"],
            properties: { tool: nonempty, arguments: { type: "object" }, output: string,
                provider_info: { type: "object", required: ["type"], properties: { type: { enum: ["plugin", "ephemeral_mcp"] },
                    plugin_id: string, server_label: string } } } } },
        { if: { properties: { type: { const: "invalid_tool_call" } } }, then: { required: ["reason", "metadata"],
            properties: { reason: string, metadata: { type: "object", required: ["type", "tool_name"], properties: {
                type: { enum: ["invalid_name", "invalid_arguments"] }, tool_name: string, arguments: { type: "object" } } } } } }
    ] } }, stats: { type: "object", required: ["input_tokens", "total_output_tokens", "reasoning_output_tokens",
        "tokens_per_second", "time_to_first_token_seconds"], properties: Object.fromEntries([
        "input_tokens", "total_output_tokens", "reasoning_output_tokens", "tokens_per_second", "time_to_first_token_seconds",
        "model_load_time_seconds"].map(key => [key, nonnegativeNumber])) } } };
const lmStudioPathSchemas = {
    "ollama/embeddings": {
        "/v1/embeddings": openAiEmbeddings,
        "/api/embeddings": { type: "object", required: ["embedding"], properties: {
            embedding: { type: "array", minItems: 1, items: number } } }
    },
    "llama-cpp/embeddings": {
        "/embedding": { type: "array", minItems: 1, items: { type: "object", required: ["embedding"], properties: {
            embedding: { anyOf: [{ type: "array", minItems: 1, items: number },
                { type: "array", minItems: 1, items: { type: "array", minItems: 1, items: number } }] } } } },
        "/embeddings": { type: "array", minItems: 1, items: { type: "object", required: ["embedding"], properties: {
            embedding: { anyOf: [{ type: "array", minItems: 1, items: number },
                { type: "array", minItems: 1, items: { type: "array", minItems: 1, items: number } }] } } } }
    },
    "text-generation-webui/models": {
        "/v1/models": { type: "object", required: ["object", "data"], properties: {
            object: { const: "list" }, data: { type: "array", items: { type: "object",
                required: ["id", "object", "created", "owned_by"], properties: {
                    id: nonempty, object: string, created: integer, owned_by: string } } } } }
    },
    "koboldcpp/generate": { "/v1/completions": completionChoices, "/api/generate": { type: "object", required: ["model", "created_at", "response", "done"], properties: {
        model: nonempty, created_at: string, response: string, done: { const: true } } } },
    "koboldcpp/chat": { "/api/chat": { type: "object", required: ["model", "created_at", "message", "done"], properties: {
        model: nonempty, created_at: string, done: { const: true }, message: { type: "object", required: ["role"],
            properties: { role: { const: "assistant" }, content: string } } } } },
    "koboldcpp/models": {
        "/v1/models": { type: "object", required: ["object", "data"], properties: {
            object: { const: "list" }, data: { type: "array", items: { type: "object", required: ["id"], properties: { id: nonempty } } } } }
    },
    "lm-studio/models": {
        "/v1/models": { type: "object", required: ["object", "data"], properties: {
            object: { const: "list" }, data: { type: "array", items: { type: "object", required: ["id"], properties: { id: nonempty } } } } },
        "/api/v0/models": { type: "object", required: ["object", "data"], properties: {
            object: { const: "list" }, data: { type: "array", items: { type: "object",
                required: ["id", "type", "publisher", "arch", "compatibility_type", "quantization", "state", "max_context_length"],
                properties: { ...Object.fromEntries(["id", "type", "publisher", "arch", "compatibility_type", "quantization", "state"]
                    .map(key => [key, string])), max_context_length: number } } } } }
    },
    "lm-studio/chat": { "/v1/chat/completions": openAiChat, "/api/v0/chat/completions": openAiChat },
    "lm-studio/embeddings": { "/v1/embeddings": openAiEmbeddings, "/api/v0/embeddings": openAiEmbeddings }
};
for (const backend of backends) {
    const paths = [...operations.get(backend)].sort().map(operation => {
        const actions = actionsByRoute.get(backend + "/" + operation);
        const properties = { backend: { const: backend }, operation: { const: operation } };
        if (backend === "style-bert-vits2" && operation === "synthesize")
            properties.parameters = { type: "object", properties: { model_name: string, encoding: string,
                model_id: { type: "integer", minimum: 0, maximum: 2147483647 },
                speaker_id: { type: "integer", minimum: 0, maximum: 2147483647 },
                language: { enum: ["", "JP", "EN", "ZH"] }, split_interval: { type: "number", minimum: 0 } } };
        if (backend === "style-bert-vits2" && ["synthesize", "phonemes"].includes(operation)) {
            properties.prompt = nonempty;
        }
        if (backend === "style-bert-vits2" && operation === "audio-get") {
            properties.parameters = { type: "object", required: ["audio_path"], properties: { audio_path: nonempty } };
        }
        if (backend === "vllm" && operation === "tokenize")
            properties.body = { type: "object", properties: {
                add_special_tokens: boolean, return_token_strs: boolean,
                add_generation_prompt: boolean, continue_final_message: boolean,
                chat_template: { anyOf: [string, { type: "null" }] },
                chat_template_kwargs: { anyOf: [{ type: "object" }, { type: "null" }] },
                reasoning_effort: { anyOf: [{ enum: ["none", "minimal", "low", "medium", "high", "xhigh", "max"] }, { type: "null" }] },
                documents: { anyOf: [{ type: "array", items: { type: "object", additionalProperties: string } }, { type: "null" }] },
                response_format: { anyOf: [{ type: "object" }, { type: "null" }] },
                media_io_kwargs: { anyOf: [{ type: "object", additionalProperties: { type: "object" } }, { type: "null" }] },
                mm_processor_kwargs: { anyOf: [{ type: "object" }, { type: "null" }] },
                tools: { anyOf: [{ type: "array", items: { type: "object" } }, { type: "null" }] },
                messages: { type: "array", minItems: 1, items: { type: "object", required: ["role"], properties: { role: string } } }
            }, not: { anyOf: [{ required: ["prompt"] }, { required: ["model"] }] } };
        if (backend === "vllm" && operation === "responses") {
            const nullableField = rule => ({ anyOf: [rule, { type: "null" }] });
            const penalty = nullableField({ type: "number", minimum: -2, maximum: 2 });
            const verbosity = nullableField({ enum: ["low", "medium", "high"] });
            const textFormat = { type: "object", required: ["type"], properties: {
                type: { enum: ["text", "json_object", "json_schema"] }, name: string, schema: { type: "object" },
                description: nullableField(string), strict: nullableField(boolean) },
                if: { properties: { type: { const: "json_schema" } } }, then: { required: ["name", "schema"] } };
            const structured = { type: "object", properties: {
                json: nullableField({ anyOf: [string, { type: "object" }] }), regex: nullableField(string),
                choice: nullableField(strings), grammar: nullableField(string), json_object: nullableField(boolean),
                disable_any_whitespace: boolean, disable_additional_properties: boolean,
                whitespace_pattern: nullableField(string), structural_tag: nullableField(string),
                _backend: nullableField(string), _backend_was_auto: boolean } };
            properties.body = { type: "object", properties: {
                input: { anyOf: [string, { type: "array", items: { type: "object" } }] },
                background: nullableField(boolean), stream: boolean, store: nullableField(boolean),
                instructions: nullableField(string), previous_response_id: nullableField(string),
                max_output_tokens: nullableField(integer), max_tool_calls: nullableField(integer),
                metadata: nullableField({ type: "object", additionalProperties: string }),
                logit_bias: nullableField({ type: "object", additionalProperties: number }),
                parallel_tool_calls: nullableField(boolean), include_reasoning: boolean,
                service_tier: { enum: ["auto", "default", "flex", "scale", "priority"] },
                temperature: nullableField(number), top_p: nullableField(number), top_k: nullableField(integer),
                min_p: nullableField(number), top_logprobs: nullableField(integer),
                presence_penalty: penalty, frequency_penalty: penalty, repetition_penalty: nullableField(number),
                truncation: nullableField({ enum: ["auto", "disabled"] }), user: nullableField(string),
                skip_special_tokens: nullableField(boolean), spaces_between_special_tokens: boolean,
                include_stop_str_in_output: boolean, ignore_eos: boolean, seed: nullableField(integer),
                stop: nullableField({ anyOf: [string, { type: "array", maxItems: 4, items: string }] }),
                stop_token_ids: nullableField({ type: "array", items: integer }),
                priority: { type: "integer", minimum: -2147483648, maximum: 2147483647 },
                request_id: string, session_id: nullableField(string),
                prompt_cache_key: nullableField(string), prompt_cache_retention: nullableField({ enum: ["in_memory", "24h"] }),
                safety_identifier: nullableField(string), watermarking: nullableField(boolean),
                mm_payload: { enum: ["tensors", "metadata", "none"] }, return_mm_kwargs: nullableField(boolean),
                cache_salt: vllmCacheSalt,
                enable_response_messages: boolean, previous_input_messages: nullableField({ type: "array", items: { type: "object" } }),
                thinking_token_budget: nullableField(integer),
                reasoning: nullableField({ type: "object", properties: {
                    effort: nullableField({ enum: ["none", "minimal", "low", "medium", "high", "xhigh", "max"] }),
                    context: nullableField({ enum: ["auto", "current_turn", "all_turns"] }),
                    summary: nullableField({ enum: ["auto", "concise", "detailed"] }),
                    generate_summary: nullableField({ enum: ["auto", "concise", "detailed"] }), mode: nullableField(string) } }),
                text: nullableField({ type: "object", properties: { format: nullableField(textFormat), verbosity } }),
                prompt: nullableField({ type: "object", required: ["id"], properties: {
                    id: string, version: nullableField(string), variables: nullableField({ type: "object" }) } }),
                prompt_cache_options: nullableField({ type: "object", properties: { mode: { enum: ["implicit", "explicit"] },
                    ttl: { const: "30m" }, comparison_response_id: nullableField(string), prewarm: nullableField(boolean) } }),
                structured_outputs: nullableField(structured),
                media_io_kwargs: nullableField({ type: "object", additionalProperties: { type: "object" } }),
                ...Object.fromEntries(["mm_processor_kwargs", "vllm_xargs", "kv_transfer_params", "ec_transfer_params", "chat_template_kwargs"]
                    .map(name => [name, nullableField({ type: "object" })])),
                include: nullableField(strings), tools: nullableField({ type: "array", items: { type: "object" } }),
                tool_choice: { anyOf: [{ enum: ["none", "auto", "required"] },
                    { type: "object", required: ["type", "name"], properties: { type: { enum: ["function", "custom"] }, name: string } },
                    { type: "object", required: ["type", "mode", "tools"], properties: { type: { const: "allowed_tools" },
                        mode: { enum: ["auto", "required"] }, tools: { type: "array" } } },
                    { type: "object", required: ["type", "server_label"], properties: { type: { const: "mcp" },
                        server_label: string, name: nullableField(string) } },
                    { type: "object", required: ["type"], properties: { type: { enum: ["file_search", "web_search_preview", "computer", "computer_use_preview", "computer_use", "web_search_preview_2025_03_11", "image_generation", "code_interpreter", "programmatic_tool_calling", "apply_patch", "shell"] } } }] }
            } };
        }
        if (backend === "vllm" && ["generate", "chat"].includes(operation)) {
            const nullableField = rule => ({ anyOf: [rule, { type: "null" }] });
            const streamOptions = { type: "object", properties: { include_usage: nullableField(boolean), continuous_usage_stats: nullableField(boolean) } };
            const structured = { type: "object", properties: {
                json: nullableField({ anyOf: [string, { type: "object" }] }), regex: nullableField(string),
                choice: nullableField(strings), grammar: nullableField(string), json_object: nullableField(boolean),
                disable_any_whitespace: boolean, disable_additional_properties: boolean,
                whitespace_pattern: nullableField(string), structural_tag: nullableField(string),
                _backend: nullableField(string), _backend_was_auto: boolean } };
            const common = {
                model: nullableField(string), stream: boolean, stream_options: nullableField(streamOptions),
                temperature: nullableField(number), top_p: nullableField(number), top_k: nullableField(integer),
                min_p: nullableField(number), repetition_penalty: nullableField(number),
                presence_penalty: nullableField({ type: "number", minimum: -2, maximum: 2 }),
                frequency_penalty: nullableField({ type: "number", minimum: -2, maximum: 2 }),
                logit_bias: nullableField({ type: "object", additionalProperties: number }),
                max_tokens: nullableField(integer), n: nullableField(integer), seed: nullableField(integer),
                stop: nullableField({ anyOf: [string, { type: "array", items: string }] }),
                stop_token_ids: nullableField({ type: "array", items: integer }),
                allowed_token_ids: nullableField({ type: "array", items: integer }),
                logprob_token_ids: nullableField({ type: "array", items: integer }),
                bad_words: nullableField(strings), user: nullableField(string), use_beam_search: boolean,
                length_penalty: number, include_stop_str_in_output: boolean, ignore_eos: boolean,
                min_tokens: integer, skip_special_tokens: nullableField(boolean), spaces_between_special_tokens: boolean,
                truncate_prompt_tokens: nullableField(integer), truncation_side: nullableField(string), prompt_logprobs: nullableField(integer),
                add_special_tokens: boolean, priority: integer, request_id: string, session_id: nullableField(string),
                return_tokens_as_token_ids: boolean, return_token_ids: boolean, return_weight_versions: boolean,
                routed_experts_prompt_start: integer, return_token_offsets: nullableField(boolean),
                mm_payload: { enum: ["tensors", "metadata", "none"] }, return_mm_kwargs: nullableField(boolean),
                cache_salt: vllmCacheSalt, thinking_token_budget: nullableField(integer), stream_interval: nullableField(integer),
                structured_outputs: nullableField(structured), repetition_detection: nullableField({ type: "object", properties: {
                    max_pattern_size: integer, min_pattern_size: integer, min_count: integer } }),
                kv_transfer_params: nullableField({ type: "object" }), ec_transfer_params: nullableField({ type: "object" }),
                vllm_xargs: nullableField({ type: "object" })
            };
            const specific = operation === "chat" ? {
                messages: { type: "array", items: { type: "object", required: ["role"], properties: { role: string } } },
                max_completion_tokens: nullableField(integer), logprobs: nullableField(boolean), top_logprobs: nullableField(integer),
                tools: nullableField({ type: "array", items: { type: "object" } }),
                tool_choice: nullableField({ anyOf: [{ enum: ["none", "auto", "required"] },
                    { type: "object", required: ["function"], properties: { type: { const: "function" },
                        function: { type: "object", required: ["name"], properties: { name: string } } } }] }),
                reasoning_effort: nullableField({ enum: ["none", "minimal", "low", "medium", "high", "xhigh", "max"] }),
                include_reasoning: boolean, parallel_tool_calls: nullableField(boolean), watermarking: nullableField(boolean),
                echo: boolean, add_generation_prompt: boolean, continue_final_message: boolean,
                documents: nullableField({ type: "array", items: { type: "object", additionalProperties: string } }),
                chat_template: nullableField(string), chat_template_kwargs: nullableField({ type: "object" }),
                media_io_kwargs: nullableField({ type: "object", additionalProperties: { type: "object" } }),
                mm_processor_kwargs: nullableField({ type: "object" }), return_prompt_text: nullableField(boolean),
                response_format: nullableField({ type: "object" })
            } : {
                prompt: nullableField({ anyOf: [string, strings, { type: "array", items: unsigned },
                    { type: "array", items: { type: "array", items: unsigned } }] }), echo: nullableField(boolean), logprobs: nullableField(integer),
                suffix: nullableField(string), watermarking: nullableField(boolean),
                prompt_embeds: nullableField({ anyOf: [string, { type: "array" }] }), response_format: nullableField({ type: "object" })
            };
            properties.body = { type: "object", properties: { ...common, ...specific } };
        }
        if (backend === "text-generation-webui" && ["generate", "chat", "logits", "chat-prompt", "messages"].includes(operation)) {
            const nullableField = rule => ({ anyOf: [rule, { type: "null" }] });
            const fields = (names, rule) => Object.fromEntries(names.split(" ").map(name => [name, rule]));
            const sampler = {
                ...fields("dynatemp_low dynatemp_high dynatemp_exponent smoothing_factor smoothing_curve min_p typical_p xtc_threshold xtc_probability epsilon_cutoff eta_cutoff tfs top_a top_n_sigma adaptive_target adaptive_decay dry_multiplier dry_base repetition_penalty encoder_repetition_penalty penalty_alpha guidance_scale mirostat_tau mirostat_eta", number),
                ...fields("top_k dry_allowed_length no_repeat_ngram_size repetition_penalty_range mirostat_mode prompt_lookup_num_tokens max_tokens_second truncation_length seed", integer),
                ...fields("do_sample dynamic_temperature temperature_last auto_max_new_tokens ban_eos_token add_bos_token enable_thinking preserve_thinking skip_special_tokens static_cache", boolean),
                ...fields("custom_token_bans negative_prompt dry_sequence_breakers grammar_string reasoning_effort", string),
                preset: nullableField(string), sampler_priority: nullableField({ anyOf: [string, strings] })
            };
            const common = { ...sampler, model: nullableField(string), stream: nullableField(boolean),
                stream_options: nullableField({ type: "object", properties: { include_usage: nullableField(boolean), continuous_usage_stats: nullableField(boolean) } }),
                ...fields("frequency_penalty presence_penalty temperature top_p", nullableField(number)),
                ...fields("max_tokens n", nullableField(integer)), user: nullableField(string),
                logit_bias: nullableField({ type: "object", additionalProperties: number }),
                stop: nullableField({ anyOf: [string, strings] }) };
            const specific = operation === "logits" ? {
                prompt: string, use_samplers: boolean, top_logits: nullableField(integer),
                ...fields("frequency_penalty presence_penalty temperature top_p", nullableField(number)),
                max_tokens: nullableField(integer)
            } : operation === "generate" ? {
                prompt: nullableField({ anyOf: [string, { type: "array" }] }), messages: nullableField({ type: "array", items: { type: "object" } }),
                best_of: nullableField(integer), echo: nullableField(boolean), logprobs: nullableField(integer), suffix: nullableField(string)
            } : {
                messages: { type: "array", ...(operation === "chat-prompt" ? { minItems: 1 } : {}),
                    items: { type: "object", required: ["role"], properties: {
                        role: operation === "chat-prompt" ? { type: "string", not: { const: "function" } } : string } } },
                ...fields("mode", string), ...fields("instruction_template instruction_template_str character name2 context greeting name1 user_bio chat_template_str chat_instruct_command", nullableField(string)),
                ...fields("logprobs", nullableField(boolean)), ...fields("top_logprobs max_completion_tokens", nullableField(integer)),
                ...fields("function_call tool_choice", nullableField({ anyOf: [string, { type: "object" }] })),
                ...fields("functions tools", nullableField({ type: "array", items: { type: "object" } })), continue_: boolean
            };
            const textBlock = { type: "object", required: ["type", "text"], properties: { type: { const: "text" }, text: string } };
            const thinkingBlock = { type: "object", required: ["type", "thinking"], properties: { type: { const: "thinking" }, thinking: string } };
            const toolUse = { type: "object", required: ["type", "id", "name", "input"], properties: {
                type: { const: "tool_use" }, id: string, name: string, input: { type: "object" } } };
            const imageBlock = { type: "object", required: ["type", "source"], properties: {
                type: { const: "image" }, source: { type: "object", required: ["type", "data"],
                    properties: { type: { const: "base64" }, data: string, media_type: string } } } };
            const toolResult = { type: "object", required: ["type", "tool_use_id", "content"], properties: {
                type: { const: "tool_result" }, tool_use_id: string,
                content: { anyOf: [string, { type: "array", items: textBlock }] } } };
            const messageFor = (role, blocks) => ({ type: "object", required: ["role", "content"], properties: {
                role: { const: role }, content: { anyOf: [string, { type: "array", items: { anyOf: blocks } }] } } });
            properties.body = operation === "messages" ? { type: "object", required: ["messages", "max_tokens"], properties: {
                ...sampler, model: nullableField(string), messages: { type: "array", minItems: 1, items: {
                    anyOf: [messageFor("user", [textBlock, thinkingBlock, imageBlock, toolResult]),
                        messageFor("assistant", [textBlock, thinkingBlock, toolUse])] } },
                max_tokens: { type: "integer", minimum: 1 }, system: nullableField({ anyOf: [string, { type: "array", items: textBlock }] }),
                temperature: nullableField(number), top_p: nullableField(number), stop_sequences: nullableField(strings), stream: boolean,
                tools: nullableField({ type: "array", items: { type: "object", required: ["name"],
                    properties: { name: { type: "string", minLength: 1 }, description: string, input_schema: { type: "object" } } } }),
                tool_choice: nullableField({ anyOf: [
                    { type: "object", required: ["type"], properties: { type: { enum: ["auto", "any", "none"] } } },
                    { type: "object", required: ["type", "name"], properties: { type: { const: "tool" }, name: { type: "string", minLength: 1 } } }
                ] }),
                ...fields("thinking metadata", nullableField({ type: "object" }))
            } } : operation === "chat-prompt"
                ? { type: "object", required: ["messages"], properties: { ...common, ...specific } }
                : operation === "logits"
                ? { type: "object", required: ["prompt"], properties: { ...sampler, ...specific } }
                : { type: "object", properties: { ...common, ...specific } };
        }
        if (backend === "stable-diffusion-webui" && operation === "sd-generate") {
            const fields = (names, rule) => Object.fromEntries(names.split(" ").map(name => [name, rule]));
            properties.parameters = { type: "object", properties: { image: nonempty, mask: nonempty, negative_prompt: string } };
            properties.body = { type: "object", not: { anyOf: [{ required: ["init_images"] }, { required: ["mask"] }] }, properties: {
                ...fields("prompt negative_prompt sampler_name scheduler refiner_checkpoint firstpass_image hr_upscaler hr_checkpoint_name hr_sampler_name hr_scheduler hr_prompt hr_negative_prompt force_task_id sampler_index script_name infotext latent_mask", string),
                ...fields("seed subseed seed_resize_from_h seed_resize_from_w batch_size n_iter steps width height firstphase_width firstphase_height hr_second_pass_steps hr_resize_x hr_resize_y resize_mode mask_blur_x mask_blur_y mask_blur inpainting_fill inpaint_full_res_padding inpainting_mask_invert", integer),
                ...fields("subseed_strength cfg_scale eta denoising_strength s_min_uncond s_churn s_tmax s_tmin s_noise refiner_switch_at hr_scale image_cfg_scale initial_noise_multiplier", number),
                ...fields("restore_faces tiling do_not_save_samples do_not_save_grid override_settings_restore_afterwards disable_extra_networks enable_hr mask_round inpaint_full_res include_init_images save_images", boolean),
                ...fields("override_settings comments alwayson_scripts", { type: "object" }),
                styles: strings, script_args: { type: "array" }, send_images: { const: true }
            } };
        }
        if (backend === "text-generation-webui" && operation === "embeddings")
            properties.body = { type: "object", properties: { encoding_format: string,
                user: { anyOf: [string, { type: "null" }] } }, not: { anyOf: [
                    { required: ["input"] }, { required: ["model"] }] } };
        if (operation === "count-message-tokens") {
            properties.body = { type: "object", required: ["model", "messages"], properties: {
                model: nonempty, messages: { type: "array", items: { type: "object", required: ["role", "content"],
                    properties: { role: { enum: ["user", "assistant"] }, content: { anyOf: [string, { type: "array" }] } } } },
                stream: boolean
            } };
        }
        if ((operation === "messages" && ["koboldcpp", "lm-studio", "vllm", "llama-cpp", "ollama"].includes(backend))
            || (operation === "count-message-tokens" && backend === "vllm")) {
            properties.body = { type: "object", required: ["model", "max_tokens", "messages"], properties: {
                model: nonempty, max_tokens: { type: "integer", minimum: 1 }, stream: boolean,
                messages: { type: "array", minItems: 1, items: { type: "object", required: ["role", "content"], properties: {
                    role: { enum: ["user", "assistant"] }, content: { anyOf: [string, { type: "array" }] } } } }
            }, ...(backend === "ollama" ? { not: { anyOf: [{ required: ["tool_choice"] }, { required: ["metadata"] }] } } : {}) };
            const vllmToolChange = { type: "object", required: ["type"], properties: {
                type: { enum: ["tool_reference", "tool_definition"] }, name: string,
                definition: { type: "object", required: ["name", "input_schema"], properties: {
                    name: string, input_schema: { type: "object" }, type: { enum: ["custom", null] } } } },
                if: { properties: { type: { const: "tool_reference" } } }, then: { required: ["name"] },
                else: { required: ["definition"] } };
            const vllmBlock = { type: "object", required: ["type"], properties: {
                type: { enum: ["text", "image", "tool_use", "tool_result", "tool_reference", "thinking", "redacted_thinking", "tool_addition", "tool_removal"] } },
                allOf: [
                    { if: { properties: { type: { enum: ["tool_addition", "tool_removal"] } } },
                        then: { required: ["tool"], properties: { tool: vllmToolChange } } },
                    { if: { properties: { type: { const: "tool_removal" } } },
                        then: { properties: { tool: { properties: { type: { const: "tool_reference" } } } } } }
                ] };
            const noToolChange = { allOf: [vllmBlock, { not: { type: "object", required: ["type"],
                properties: { type: { enum: ["tool_addition", "tool_removal"] } } } }] };
            const vllmMessage = { type: "object", required: ["role", "content"], properties: {
                role: { enum: ["user", "assistant", "system"] }, content: { anyOf: [string, { type: "array" }] } },
                if: { properties: { role: { enum: ["user", "assistant"] } } },
                then: { properties: { content: { items: noToolChange } } }, else: { properties: { content: { items: vllmBlock } } } };
            const vllmTool = { type: "object", required: ["name", "input_schema"], properties: {
                type: { enum: ["custom", null] }, name: string, input_schema: { type: "object" },
                description: { anyOf: [string, { type: "null" }] }, strict: { anyOf: [boolean, { type: "null" }] },
                defer_loading: { anyOf: [boolean, { type: "null" }] } } };
            const vllmChoice = { type: "object", required: ["type"], properties: { type: { enum: ["auto", "any", "tool", "none"] },
                name: { anyOf: [string, { type: "null" }] }, disable_parallel_tool_use: { anyOf: [boolean, { type: "null" }] } },
                if: { properties: { type: { const: "tool" } } }, then: { required: ["name"], properties: { name: nonempty } } };
            const vllmThinking = { type: "object", required: ["type"], properties: {
                type: { enum: ["enabled", "disabled", "adaptive", "between_tools"] } },
                allOf: [
                    { if: { properties: { type: { const: "enabled" } } }, then: { required: ["budget_tokens"],
                        properties: { budget_tokens: { type: "integer", minimum: 1024 }, display: { enum: ["summarized", "omitted", "updates", null] } } } },
                    { if: { properties: { type: { const: "adaptive" } } }, then: { properties: { display: { enum: ["summarized", "omitted", "updates", null] } } } }
                ] };
            const vllmOutput = { type: "object", properties: { effort: { enum: ["low", "medium", "high", "xhigh", "max", null] },
                format: { anyOf: [{ type: "object", required: ["type"], properties: { type: { const: "json_schema" },
                    schema: { anyOf: [{ type: "object" }, { type: "null" }] } } }, { type: "null" }] } } };
            if (backend === "vllm") Object.assign(properties.body.properties, {
                messages: { type: "array", minItems: 1, items: vllmMessage },
                stream: { anyOf: [boolean, { type: "null" }] },
                metadata: { anyOf: [{ type: "object" }, { type: "null" }] },
                system: { anyOf: [string, { type: "array", items: noToolChange }, { type: "null" }] },
                temperature: { anyOf: [number, { type: "null" }] }, top_p: { anyOf: [number, { type: "null" }] },
                top_k: { anyOf: [integer, { type: "null" }] },
                stop_sequences: { anyOf: [{ type: "array", items: string, maxItems: 4 }, { type: "null" }] },
                ...Object.fromEntries(["kv_transfer_params", "ec_transfer_params", "vllm_xargs", "chat_template_kwargs"]
                    .map(key => [key, { anyOf: [{ type: "object" }, { type: "null" }] }])),
                output_config: { anyOf: [vllmOutput, { type: "null" }] },
                thinking: { anyOf: [vllmThinking, { type: "null" }] }, tool_choice: { anyOf: [vllmChoice, { type: "null" }] },
                tools: { anyOf: [{ type: "array", items: vllmTool }, { type: "null" }] },
                mm_payload: { enum: ["tensors", "metadata", "none"] },
                return_mm_kwargs: { anyOf: [boolean, { type: "null" }] },
                watermarking: { anyOf: [boolean, { type: "null" }] },
                cache_salt: vllmCacheSalt, min_tokens: integer
            });
            if (operation === "count-message-tokens") {
                properties.body.required = ["model", "messages"];
                properties.body.properties.messages.minItems = 0;
                const fields = properties.body.properties;
                properties.body.properties = Object.fromEntries(
                    ["model", "messages", "output_config", "system", "thinking", "tool_choice", "tools", "chat_template_kwargs"]
                        .map(key => [key, fields[key]]));
            }
        }
        const required = [];
        if (operation === "speech" && ["ollama", "llama-cpp", "vllm"].includes(backend)) {
            required.push("body");
            const voice = backend === "llama-cpp" ? { anyOf: [nonempty, { type: "object", required: ["id"],
                properties: { id: nonempty } }] } : nonempty;
            properties.body = { type: "object", required: ["input"], properties: {
                input: { ...nonempty, ...(backend === "ollama" ? { maxLength: 4096 } : {}) },
                model: nonempty, voice, response_format: { enum: backend === "vllm"
                    ? ["wav", "pcm", "mp3", "flac", "opus"] : ["wav", "pcm"] },
                ...(backend === "vllm" ? { speed: { type: "number", minimum: 0.25, maximum: 4 }, stream: boolean,
                    stream_format: { enum: ["", "audio", "sse", null] } }
                    : { speed: backend === "ollama" ? { const: 1 } : { type: "number" },
                        instructions: backend === "ollama" ? { const: "" } : string, stream_format: { const: "audio" } })
            } };
            if (backend === "vllm") {
                properties.body.allOf = [{ if: { anyOf: [
                    { required: ["stream"], properties: { stream: { const: true } } },
                    { required: ["stream_format"], properties: { stream_format: { enum: ["audio", "sse"] } } }
                ] }, then: { properties: { response_format: { enum: ["wav", "pcm"] }, speed: { const: 1 } } } }];
            }
        }
        if (["messages", "count-message-tokens"].includes(operation)) required.push("body");
        if (operation === "detokenize") {
            properties.tokens = { type: "array", minItems: 1, items: { type: "integer", minimum: 0, maximum: 2147483647 } };
        }
        if (backend === "text-generation-webui" && ["tokenize", "detokenize"].includes(operation)) {
            if (operation === "tokenize") required.push("prompt");
        }
        if (backend === "text-generation-webui" && ["chat-prompt", "messages"].includes(operation)) required.push("body");
        if (backend === "text-generation-webui" && operation === "logits") required.push("body");
        if (backend === "text-generation-webui" && operation === "tg-image") {
            const positive = { type: "integer", minimum: 1 };
            const nullable = rule => ({ anyOf: [rule, { type: "null" }] });
            properties.body = { type: "object", required: ["prompt"], properties: {
                prompt: nonempty, negative_prompt: string, size: string, steps: positive,
                cfg_scale: { type: "number", minimum: 0 }, image_seed: integer,
                batch_size: nullable(positive), n: positive, batch_count: positive,
                model: nullable(string), response_format: string, user: nullable(string)
            } };
            required.push("body");
        }
        if (backend === "llama-cpp" && operation === "rerank") {
            const item = { anyOf: [string, { type: "object" }] };
            const items = { type: "array", minItems: 1, items: item };
            properties.body = { type: "object", required: ["query"], properties: {
                query: item, documents: items, texts: items, model: string, top_n: unsigned, return_text: boolean
            }, oneOf: [{ required: ["documents"], not: { required: ["texts"] } },
                { required: ["texts"], not: { required: ["documents"] } }] };
            required.push("body");
        }
        if (backend === "vllm" && ["render", "derender"].includes(operation)) {
            properties.body = { type: "object", properties: { stream: { const: false } } };
            required.push("body");
        }
        if (backend === "vllm" && operation === "batch-chat") {
            const message = { type: "object", required: ["role", "content"], properties: {
                role: string, content: { anyOf: [string, { type: "array" }] } } };
            properties.body = { type: "object", required: ["messages"], properties: {
                messages: { type: "array", minItems: 1, items: { type: "array", minItems: 1, items: message } },
                model: string, stream: { const: false }, use_beam_search: { const: false }, n: { const: 1 }
            }, not: { required: ["tools"] } };
            required.push("body");
        }
        if (backend === "style-bert-vits2" && ["synthesize", "phonemes"].includes(operation)) required.push("prompt");
        if (backend === "style-bert-vits2" && operation === "audio-get") required.push("parameters");
        if (actions) {
            properties.action = { enum: [...actions].sort() };
            required.push("action");
        }
        if (operation === "request" || operation === "stream" || operation === "websocket" || operation === "websocket-handshake") {
            properties.path = { type: "string", minLength: 1 };
            required.push("path");
        }
        if (backend === "lm-studio" && ["models", "embeddings", "generate", "chat"].includes(operation)) {
            const paths = {
                models: ["/api/v1/models", "/api/v0/models", "/v1/models"],
                embeddings: ["/v1/embeddings", "/api/v0/embeddings"],
                generate: ["/v1/completions", "/api/v0/completions"],
                chat: ["/api/v1/chat", "/v1/chat/completions", "/api/v0/chat/completions"]
            };
            properties.parameters = { type: "object", properties: { http_path: { enum: paths[operation] } } };
        }
        if (backend === "koboldcpp" && ["generate", "chat"].includes(operation))
            properties.parameters = { type: "object", properties: {
                http_path: operation === "generate" ? { enum: ["/api/generate", "/v1/completions"] } : { const: "/api/chat" } } };
        if (backend === "koboldcpp" && operation === "models")
            properties.parameters = { type: "object", properties: { http_path: { enum: ["/api/tags", "/v1/models"] } } };
        if (backend === "koboldcpp" && operation === "tts")
            properties.parameters = { type: "object", properties: { http_path: { enum: ["/api/extra/tts", "/tts_to_audio",
                "/v1/audio/speech", "/audio/speech", "/voice/vits"] } } };
        if (backend === "text-generation-webui" && operation === "models")
            properties.parameters = { type: "object", properties: { http_path: { enum: ["/v1/models", "/v1/internal/model/list"] } } };
        if (backend === "llama-cpp" && operation === "embeddings")
            properties.parameters = { type: "object", properties: { http_path: { enum: ["/v1/embeddings", "/embeddings", "/embedding"] } } };
        if (backend === "koboldcpp" && operation === "embeddings")
            properties.parameters = { type: "object", properties: { http_path: { enum: ["/api/extra/embeddings", "/v1/embeddings", "/api/embed"] } } };
        if (backend === "text-generation-webui" && operation === "billing")
            properties.parameters = { type: "object", properties: {
                billing_start_date: string, billing_end_date: string } };
        if (backend === "ollama" && ["web-search", "web-fetch"].includes(operation))
            properties.parameters = { type: "object", additionalProperties: false, properties: {
                web_target: { enum: ["local", "hosted"] },
                ...(operation === "web-search" ? { query: nonempty, max_results: { type: "integer", minimum: 1, maximum: 10 } } : { url: nonempty }) },
                required: [operation === "web-search" ? "query" : "url"] };
        if (backend === "koboldcpp" && operation === "web-search") {
            properties.parameters = { type: "object", additionalProperties: false,
                required: ["query"], properties: { query: nonempty } };
            required.push("parameters");
        }
        if (backend === "ollama" && ["web-search", "web-fetch"].includes(operation)) required.push("parameters");
        if (backend === "ollama" && operation === "usage")
            properties.parameters = { type: "object", additionalProperties: false, properties: {
                usage_range: { enum: ["24h", "7d", "30d"] }, usage_scope: { enum: ["self", "team"] },
                usage_group_by: { enum: ["", "model"] }, http_path: { const: "/api/usage" } } };
        if (backend === "ollama" && operation === "balance")
            properties.parameters = { type: "object", additionalProperties: false, properties: { http_path: { const: "/api/balance" } } };
        if (backend === "ollama" && ["blob-check", "create-blob"].includes(operation)) {
            properties.parameters = { type: "object", additionalProperties: false, required: ["digest"],
                properties: { digest: { type: "string", pattern: "^sha256:[0-9a-f]{64}(?![\\s\\S])" } } };
            required.push("parameters");
            if (operation === "create-blob") required.push("data_base64");
        }
        if (backend === "ollama" && operation === "disconnect") {
            properties.parameters = { type: "object", additionalProperties: false, required: ["account_key"],
                properties: { account_key: nonempty } };
            required.push("parameters");
        }
        if (operation === "transcribe") required.push("data_base64");
        if (["transcribe", "translate"].includes(operation) && ["vllm", "ollama"].includes(backend)) {
            required.push("model");
            properties.model = nonempty;
        }
        if (operation === "translate" && ["ollama", "vllm"].includes(backend)) {
            required.push("parameters", "media");
            properties.parameters = { type: "object", required: ["audio"], properties: { audio: filename } };
        }
        if (backend === "llama-cpp" && operation === "transcribe") {
            required.push("content_type");
            properties.content_type = { type: "string", pattern: "^[Mm][Uu][Ll][Tt][Ii][Pp][Aa][Rr][Tt]/[Ff][Oo][Rr][Mm]-[Dd][Aa][Tt][Aa]\\s*;" };
        }
        if (["transcribe", "translate"].includes(operation) && ["vllm", "text-generation-webui", "ollama", "koboldcpp"].includes(backend)) {
            const safeField = { type: "string", pattern: "^[A-Za-z0-9_\\[\\]-]+(?![\\s\\S])" };
            properties.body = { type: "object", propertyNames: safeField,
                not: { anyOf: [["file"], ["model"], ["timestamp_granularities", "timestamp_granularities[]"]]
                    .map(required => ({ required })) },
                properties: { timestamp_granularities: { anyOf: [string,
                    { type: "array", items: string }, { type: "null" }] } } };
            if (backend === "koboldcpp") properties.body = { type: "object", additionalProperties: false,
                properties: { language: string, langcode: string, prompt: string, suppress_non_speech: boolean } };
            if (backend === "ollama") {
                properties.body.not = { anyOf: [properties.body.not, { required: ["timestamp_granularities"] }] };
            }
        }
        if (backend === "vllm" && ["transcribe", "translate"].includes(operation)) {
            properties.body = { type: "object", properties: {
                stream: boolean, response_format: string, stream_include_usage: boolean,
                stream_continuous_usage_stats: boolean } };
        }
        if (backend === "vllm" && ["response-get", "response-cancel"].includes(operation)) {
            properties.body = { type: "object", required: ["response_id"], additionalProperties: false,
                properties: { response_id: { type: "string", pattern: "^[A-Za-z0-9_-]+(?![\\s\\S])" },
                    ...(operation === "response-get" ? { stream: boolean, starting_after: unsigned } : {}) } };
            required.push("body");
        }
        if (operation === "stream-cancel" || operation === "stream-resume") {
            properties.parameters = { type: "object", required: ["conversation_id"],
                properties: { conversation_id: { type: "string", minLength: 1 } } };
            required.push("parameters");
        }
        if (backend === "llama-cpp" && operation === "task-events") {
            properties.body = { type: "object", required: ["conversation_ids"], additionalProperties: false,
                properties: { conversation_ids: { type: "array", minItems: 1,
                    items: { type: "string", minLength: 1, pattern: "^[^,]+$" } } } };
            required.push("body");
        }
        if (backend === "llama-cpp" && operation === "stream-lookup") {
            properties.body = { type: "object", required: ["conversation_ids"], additionalProperties: false, properties: {
                conversation_ids: { type: "array", items: nonempty } } };
            required.push("body");
        }
        if (backend === "llama-cpp" && ["task-output", "task-stop"].includes(operation)) {
            properties.body = { type: "object", required: ["conv_id", "id"], additionalProperties: false,
                properties: { conv_id: nonempty, id: { type: "integer", minimum: 1, maximum: 2147483647 },
                    ...(operation === "task-output" ? { from: unsigned } : {}) } };
            required.push("body");
        }
        if (backend === "llama-cpp" && operation === "task-create") {
            properties.body = { type: "object", required: ["conv_id", "from_exec_id"], additionalProperties: false,
                properties: { conv_id: nonempty, from_exec_id: { type: "integer", minimum: 1, maximum: 2147483647 } } };
            required.push("body");
        }
        if (backend === "llama-cpp" && operation === "stream-control") {
            properties.body = { type: "object", required: ["id", "action"], properties: {
                id: nonempty, action: { const: "reasoning_end" }, model: string } };
            required.push("body");
        }
        if (operation === "slot") {
            properties.parameters = { type: "object", required: ["slot_id"],
                properties: { slot_id: { type: "integer", minimum: 0 }, slot_file: string }, additionalProperties: false };
            required.push("parameters");
        }
        if (backend === "llama-cpp" && operation === "slots")
            properties.parameters = { type: "object", properties: { fail_on_no_slot: boolean }, additionalProperties: false };
        const conditions = [];
        if (backend === "ollama" && operation === "speech")
            conditions.push({ anyOf: [{ required: ["model"], properties: { model: nonempty } },
                { required: ["body"], properties: { body: { required: ["model"] } } }] });
        if (backend === "llama-cpp" && operation === "tools-list")
            conditions.push({ not: { anyOf: ["body", "body_json", "data_base64"].map(field => ({ required: [field] })) } });
        if (backend === "llama-cpp" && operation === "tools-call") {
            properties.body = { type: "object", required: ["tool", "params"], additionalProperties: false,
                properties: { tool: nonempty, params: { type: "object",
                    not: { anyOf: ["cwd", "runtime", "conversation_id", "resp_type"].map(field => ({ required: [field] })) } } } };
            properties.parameters = { type: "object", additionalProperties: false,
                properties: { conversation_id: { type: "string", minLength: 1, pattern: "^[^\\u0000-\\u001f\\u007f]+(?![\\s\\S])" } } };
            required.push("body");
        }
        if (backend === "ollama" && operation === "messages")
            conditions.push({ properties: { body: { $ref: "common.json#/$defs/noCacheControl",
                not: { anyOf: [{ required: ["tool_choice"] }, { required: ["metadata"] }] } } } });
        if (backend === "vllm" && ["transcribe", "translate"].includes(operation)) {
            conditions.push({ if: { required: ["body"], properties: { body: { required: ["stream"],
                properties: { stream: { const: true } } } } },
                then: { properties: { body: { properties: { response_format: {
                    enum: operation === "transcribe" ? ["json", "diarized_json"] : ["json"] } } } } } });
        }
        if (backend === "vllm" && ["generate", "chat"].includes(operation)) {
            const field = operation === "chat" ? "messages" : "prompt";
            const alternatives = [{ required: ["body"], properties: { body: { required: [field] } } }, { required: ["body_json"] }];
            if (operation === "generate") alternatives.push({ required: ["prompt"] });
            conditions.push({ anyOf: alternatives });
        }
        if (backend === "vllm" && operation === "responses")
            conditions.push({ anyOf: [{ required: ["prompt"] },
                { required: ["body"], properties: { body: { required: ["input"] } } },
                { required: ["body_json"] }] });
        if (backend === "vllm" && operation === "response-get")
            conditions.push({ if: { properties: { body: { required: ["starting_after"] } }, required: ["body"] },
                then: { properties: { body: { required: ["stream"], properties: { stream: { const: true } } } } } });
        if (backend === "vllm" && ["response-get", "response-cancel"].includes(operation))
            conditions.push({ not: { anyOf: ["model", "prompt", "method", "path", "parameters", "action"]
                .map(field => ({ required: [field] })) } });
        const when = (action, then) => conditions.push({ if: { properties: { action: { const: action } },
            required: ["action"] }, then });
        if (backend === "llama-cpp" && operation === "storage-settings") {
            when("get", { not: { anyOf: [{ required: ["body"] }, { required: ["body_json"] }] } });
            when("set", { required: ["body"], properties: { body: { type: "object" } } });
        }
        if (backend === "ollama" && ["web-search", "web-fetch"].includes(operation)) {
            conditions.push({ if: { properties: { parameters: { properties: { web_target: { const: "local" } },
                required: ["web_target"] } }, required: ["parameters"] },
                then: { properties: { api_key: { const: "" } } },
                else: { required: ["api_key", "host"], properties: { api_key: nonempty,
                    host: { type: "string", pattern: "^https://" } } } });
            if (operation === "web-fetch") properties.parameters.properties.url = {
                ...nonempty, pattern: "^[hH][tT][tT][pP][sS]?://[^/\\s?#]+" };
        }
        const bodyField = (name, value, extra = {}) => ({ required: ["body"], properties: {
            body: { type: "object", required: [name], properties: { [name]: value }, ...extra } } });
        if (backend === "ollama" && ["usage", "balance"].includes(operation))
            conditions.push({ if: { required: ["parameters"], properties: { parameters: { required: ["http_path"] } } },
                then: { properties: { api_key: { const: "" } } },
                else: { required: ["api_key", "host"], properties: { api_key: nonempty,
                    host: { type: "string", pattern: "^https://" } } } });
        if (backend === "koboldcpp" && operation === "tts")
            conditions.push({ if: { required: ["parameters"], properties: { parameters: { required: ["http_path"],
                properties: { http_path: { const: "/voice/vits" } } } } },
                then: bodyField("text", nonempty, { maxProperties: 1 }) });
        if (backend === "llama-cpp" && operation === "tts") {
            conditions.push({ if: { required: ["data_base64"] },
                then: { required: ["content_type"], properties: { content_type: {
                    type: "string", pattern: "^multipart/form-data;.*boundary=[^;\\s]+" } },
                    not: { required: ["model"], properties: { model: nonempty } } },
                else: { required: ["body"], properties: { body: { type: "object", properties: {
                    input: string, prompt: string, lang: string, raw_prompt: boolean, voice: string,
                    speaker_ref_b64: string, speaker_ref_text: string, model: string,
                    response_format: { enum: ["wav", "pcm", "pcm16"] }, stream: boolean,
                    top_k: { type: "integer", minimum: 0 }, seed: { type: "integer", minimum: -1 },
                    flow_steps: { type: "integer", minimum: 0, maximum: 1024 }, n_predict: { type: "integer", minimum: 1 },
                    top_p: { type: "number", minimum: 0, maximum: 1 }, temperature: { type: "number", minimum: 0 },
                    repeat_penalty: { type: "number", exclusiveMinimum: 0 }, speed: { type: "number", exclusiveMinimum: 0 },
                    loudness: { type: "number", maximum: 0 }, cfg_scale: { type: "number", minimum: 0 }
                }, anyOf: [{ required: ["input"], properties: { input: nonempty } },
                    { required: ["prompt"], properties: { prompt: nonempty } }] } } } });
        }
        if (backend === "koboldcpp" && operation === "image-result")
            conditions.push(bodyField("genkey", nonempty, { maxProperties: 1 }));
        if (backend === "koboldcpp" && ["music-prepare", "music"].includes(operation))
            conditions.push({ required: ["body"], properties: { body: { type: "object", minProperties: 1,
                ...(operation === "music" ? { properties: { use_mp3: boolean, response_format: { enum: ["wav", "mp3"] } } } : {}) } } });
        if (backend === "koboldcpp" && ["music-prepare", "music"].includes(operation))
            conditions.push({ properties: { body: { type: "object", properties: {
                ...Object.fromEntries(["caption", "lyrics", "keyscale", "timesignature", "vocal_language", "audio_codes",
                    "music_reference_audio_data", "abc"].map(key => [key, string])),
                ...Object.fromEntries(["bpm", "duration", "audio_cover_strength", "lm_temperature", "lm_cfg_scale",
                    "lm_top_p", "lm_rep_pen", "guidance_scale", "shift", "codes_top_p", "codes_temperature",
                    "semantic_top_p", "semantic_temperature", "abc_temperature", "abc_top_p",
                    "semantic_repetition_penalty"].map(key => [key, { type: "number" }])),
                inference_steps: operation === "music" ? { type: "number" } : integer,
                ...Object.fromEntries(["seed", "lm_top_k", "codes_top_k", "num_inference_steps",
                    "semantic_top_k", "abc_top_k", "semantic_min_tokens", "semantic_max_tokens"].map(key => [key, integer])),
                ...Object.fromEntries(["gen_codes", "rewrite_caption", "stereo", "use_mp3"].map(key => [key, boolean])),
                musicfamily: { enum: ["acestep", "yue2"] }, response_format: { enum: ["wav", "mp3"] },
                cot: { enum: ["full", "melody", "off"] }, semantic_prefix: { type: "array", items: integer }
            } } } });
        if (backend === "koboldcpp" && operation === "kc-generation") {
            for (const action of ["check", "logprobs"]) conditions.push({
                if: { required: ["action"], properties: { action: { const: action } } },
                then: { properties: { body: { type: "object", required: ["genkey"], properties: { genkey: nonempty } } } }
            });
        }
        if (operation === "slot") {
            for (const action of ["save", "restore"]) when(action, { properties: { parameters: {
                required: ["slot_file"], properties: { slot_file: nonempty } } } });
        }
        if (operation === "model" && backend === "ollama") {
            for (const action of ["create", "delete", "pull", "push"]) when(action, bodyField("model", nonempty));
            when("copy", { required: ["body"], properties: { body: { type: "object",
                required: ["source", "destination"], properties: { source: nonempty, destination: nonempty } } } });
        }
        if (operation === "model" && backend === "llama-cpp") {
            for (const action of ["load", "unload"]) when(action, { required: ["model"], properties: { model: nonempty },
                not: { anyOf: [{ required: ["body"] }, { required: ["body_json"] }] } });
            when("delete", { required: ["model"], properties: { model: nonempty, body: { type: "object", required: ["sidecar"],
                additionalProperties: false, properties: { sidecar: { enum: ["mmproj", "mtp", "dflash", "eagle3", "dspark"] } } } } });
            when("download", { ...bodyField("model", nonempty), not: { required: ["model"] } });
        }
        if (operation === "model" && backend === "lm-studio") {
            for (const action of ["load", "download"]) when(action, bodyField("model", nonempty));
            when("unload", bodyField("instance_id", nonempty));
            when("download-status", bodyField("job_id", nonempty));
        }
        if (backend === "text-generation-webui" && ["model", "lora"].includes(operation)) {
            const nullable = rule => ({ anyOf: [rule, { type: "null" }] });
            if (operation === "model") when("load", { required: ["body"], properties: { body: {
                type: "object", required: ["model_name"], properties: { model_name: nonempty,
                    args: nullable({ type: "object" }), instruction_template: nullable(string),
                    instruction_template_str: nullable(string) } } } });
            else when("load", bodyField("lora_names", strings));
            when("unload", { not: { anyOf: [{ required: ["body"] }, { required: ["body_json"] }] } });
        }
        if (operation === "lora" && backend === "llama-cpp") {
            when("set", { required: ["body"], properties: { body: { type: "array", items: {
                type: "object", required: ["id", "scale"], properties: { id: unsigned, scale: number } } } } });
        }
        if (operation === "lora" && backend === "vllm") {
            for (const action of ["load", "unload", "sagemaker-load", "sagemaker-unload"])
                when(action, bodyField("lora_name", nonempty));
            const flags = { load_inplace: boolean, is_3d_lora_weight: boolean };
            for (const action of ["load", "sagemaker-load"])
                when(action, { properties: { body: { required: ["lora_path"], properties: { lora_path: nonempty, ...flags } } } });
            for (const action of ["unload", "sagemaker-unload"])
                when(action, { properties: { body: { type: "object", properties: flags } } });
            when("sagemaker-unload", { properties: { body: { type: "object", properties: {
                lora_name: { ...nonempty, pattern: String.raw`^(?!.*(?:^|/)[.]{1,2}(?:/|$))[^\\\x00-\x1f\x7f]+(?![\s\S])` } } } } });
        }
        if (operation === "admin-state") {
            required.push("api_key");
            properties.api_key = nonempty;
            for (const action of ["save", "load"]) when(action, bodyField("slot", unsigned));
        }
        if (operation === "comfy" && backend === "comfyui") {
            const objectBody = schema => ({ required: ["body"], properties: { body: { type: "object", ...schema } } });
            when("deploy-summary", { not: { required: ["body"] } });
            when("deploy-bundle", { properties: { body: { type: "object", additionalProperties: false,
                properties: { workflow: { anyOf: [{ type: "object" }, { type: "null" }] },
                    name: { anyOf: [{ type: "string", maxLength: 200 }, { type: "null" }] } } } } });
            const chatBody = fields => objectBody({ required: fields, additionalProperties: false,
                properties: Object.fromEntries(fields.map(field => [field, field === "text" ? string : nonempty])) });
            for (const action of ["chat-create", "chat-history", "chat-reset"]) when(action, chatBody(["filename"]));
            when("chat-waiting", chatBody(["client_id"]));
            when("chat-input", chatBody(["prompt_id", "request_id", "client_id", "text"]));
            when("chat-files", { not: { required: ["body"] } });
            when("user-create", objectBody({ required: ["username"], maxProperties: 1,
                properties: { username: nonempty } }));
            when("history-update", objectBody({
                anyOf: [{ required: ["clear"] }, { required: ["delete"] }],
                properties: { clear: boolean, delete: { type: "array", items: nonempty } }
            }));
            when("queue-update", objectBody({ minProperties: 1 }));
            const queryFlag = { anyOf: [string, boolean] };
            when("userdata-list", objectBody({ required: ["dir"], additionalProperties: false,
                properties: { dir: nonempty, recurse: queryFlag, full_info: queryFlag, split: queryFlag } }));
            when("userdata-list-v2", { properties: { body: { type: "object", additionalProperties: false,
                properties: { path: string } } } });
            for (const action of ["userdata-put", "userdata-move"])
                when(action, { properties: { body: { type: "object", additionalProperties: false,
                    properties: { full_info: queryFlag, overwrite: queryFlag } } } });
            when("upload-mask", objectBody({ required: ["original_ref"], properties: {
                original_ref: { type: "object", required: ["filename"], properties: {
                    filename: { type: "string", minLength: 1, pattern: "^(?!.*\\.\\.)[^/\\\\]+$" },
                    subfolder: { type: "string", pattern: "^(?!/)(?!.*\\.\\.)[^\\\\]*$" }
                } }
            } }));
            when("upload-image", { properties: { body: { type: "object", not: { required: ["original_ref"] } } } });
        }
        if (operation === "gradio") required.push("body");
        if (operation === "health" && backend === "vllm") {
            properties.action = { enum: ["check", "ready"] };
        }
        if (operation === "vertex-predict") {
            required.push("body");
            properties.body = { type: "object", required: ["instances"], properties: {
                instances: { type: "array", minItems: 1, maxItems: 128, items: { type: "object",
                    required: ["@requestFormat"], properties: { "@requestFormat": nonempty } } } } };
        }
        if (operation === "json-to-grammar") {
            required.push("body");
            properties.body = { type: "object", required: ["schema"], properties: { schema: { type: "object" } } };
        }
        if (operation === "chat" && backend === "lm-studio") {
            conditions.push({ if: { required: ["parameters"], properties: { parameters: { required: ["http_path"],
                properties: { http_path: { enum: ["/v1/chat/completions", "/api/v0/chat/completions"] } } } } },
                then: { required: ["body"], properties: { body: { type: "object", required: ["messages"],
                    properties: { messages: { type: "array" }, model: nonempty, stream: boolean } } } },
                else: { required: ["body"], properties: { body: { type: "object", required: ["model", "input"], properties: {
                    model: nonempty, input: { anyOf: [string, { type: "array" }] }, stream: boolean } } } } });
        }
        if (operation === "score" && backend === "vllm") {
            const scoreInput = { anyOf: [string, { type: "object" }, { type: "array", minItems: 1 }] };
            required.push("body");
            properties.body = { type: "object", required: ["queries", "documents"],
                properties: { queries: scoreInput, documents: scoreInput, model: string, user: string,
                    truncate_prompt_tokens: { type: "integer", minimum: -1 } } };
        }
        if (backend === "vllm" && ["classify", "pooling", "rerank"].includes(operation)) {
            const input = { anyOf: [string, { type: "array", minItems: 1 },
                ...(operation !== "classify" ? [{ type: "object" }] : [])] };
            required.push("body");
            properties.body = { type: "object", required: operation === "rerank" ? ["query", "documents"] : ["input"],
                properties: { model: string, ...(operation === "rerank" ? {
                    query: input, documents: input, top_n: unsigned, return_documents: boolean
                } : { input, ...(operation === "pooling" ? { task: string } : { user: string,
                    truncate_prompt_tokens: { type: "integer", minimum: -1 } }) }) } };
        }
        if (operation === "generative-score" && backend === "vllm") {
            required.push("body");
            properties.body = { type: "object", required: ["query", "items", "label_token_ids"], properties: {
                query: string, items: { type: "array", minItems: 1, items: string },
                label_token_ids: { type: "array", minItems: 1, items: unsigned }, model: string,
                item_first: boolean, apply_softmax: boolean, cache_salt: vllmCacheSalt } };
        }
        if (operation === "token-generation" && backend === "vllm") {
            required.push("body");
            const nullable = rule => ({ anyOf: [rule, { type: "null" }] });
            const integers = { type: "array", items: integer };
            const sampling = { type: "object", properties: {
                ...Object.fromEntries("n top_k min_tokens output_text_buffer_length".split(" ").map(key => [key, integer])),
                ...Object.fromEntries("presence_penalty frequency_penalty repetition_penalty temperature top_p min_p".split(" ").map(key => [key, number])),
                ...Object.fromEntries("flat_logprobs detokenize skip_special_tokens spaces_between_special_tokens include_stop_str_in_output ignore_eos skip_clone".split(" ").map(key => [key, boolean])),
                ...Object.fromEntries("seed max_tokens logprobs prompt_logprobs prompt_logprob_start stream_interval thinking_token_budget".split(" ").map(key => [key, nullable(integer)])),
                watermarking: nullable(boolean), skip_reading_prefix_cache: nullable(boolean),
                stop: nullable({ anyOf: [string, strings] }), stop_token_ids: nullable(integers),
                prompt_logprob_token_ids: nullable({ type: "array", items: integers }),
                logprob_token_ids: nullable(integers), allowed_token_ids: nullable(integers),
                bad_words: nullable(strings), logit_bias: nullable({ type: "object", additionalProperties: number }),
                structured_outputs: nullable({ type: "object" }), extra_args: nullable({ type: "object" }),
                repetition_detection: nullable({ type: "object" }), output_kind: { enum: [0, 1, 2] }
            } };
            properties.body = { type: "object", required: ["token_ids", "sampling_params"], properties: {
                token_ids: { type: "array", minItems: 1, items: unsigned }, sampling_params: sampling,
                request_id: string, model: nullable(string), token_offsets: nullable({ type: "array", items: {
                    type: "array", minItems: 2, maxItems: 2, items: integer } }),
                features: nullable({ type: "object" }), content_parts: nullable({ type: "array", items: { type: "object" } }),
                reasoning_ended: nullable(boolean), reasoning_parser_kwargs: nullable({ type: "object" }),
                return_token_ids: nullable(boolean), parse_context: nullable({ type: "object", properties: {
                    tools: nullable({ type: "array", items: { type: "object" } }),
                    tool_choice: nullable({ anyOf: [{ enum: ["none", "auto", "required"] }, { type: "object" }] }),
                    parallel_tool_calls: nullable(boolean), include_reasoning: boolean,
                    return_tokens_as_token_ids: nullable(boolean), chat_template_kwargs: { type: "object" },
                    history_tool_call_cnt: unsigned } }),
                stream_options: nullable({ type: "object", properties: { include_usage: boolean, continuous_usage_stats: boolean } }),
                cache_salt: vllmCacheSalt, priority: { type: "integer", minimum: -2147483648, maximum: 2147483647 },
                kv_transfer_params: nullable({ type: "object" }), ec_transfer_params: nullable({ type: "object" }),
                output_mode: { enum: ["tokens", "text", "derender"] }, stream: nullable(boolean) } };
        }
        if (backend === "vllm" && ["image-segment", "video-segment", "video-depth", "video-bodies"].includes(operation)) {
            const box = { type: "array", minItems: 4, maxItems: 4, items: number };
            const frames = { type: "array", minItems: 1, maxItems: 2048, items: {
                type: "object", required: ["frame_index", "instances"], properties: {
                    frame_index: { type: "integer", minimum: 0, maximum: 2047 },
                    instances: arrayOf({ type: "object", required: ["id", "box"], properties: {
                        id: { type: "integer", minimum: -2147483648, maximum: 2147483647 }, box,
                        mask: { type: "object", required: ["size", "counts"], properties: {
                            size: { type: "array", minItems: 2, maxItems: 2, items: unsigned }, counts: arrayOf(unsigned) } } } }) } } };
            const properties = operation === "image-segment" ? { prompt: string, model: string,
                boxes: { type: "array", minItems: 1, maxItems: 64, items: box },
                box_labels: arrayOf({ type: "integer", minimum: 0, maximum: 1 }),
                score_threshold: { type: "number", minimum: 0, maximum: 1 },
                mask_threshold: { type: "number", minimum: 0, maximum: 1 }, mask_format: { enum: ["png", "rle"] } }
                : operation === "video-segment" ? { prompt: string, prompts: arrayOf(nonempty), mask_video: boolean, model: nonempty }
                : operation === "video-depth" ? { input_size: { type: "integer", minimum: 14, maximum: 1022 },
                    max_res: { type: "integer" }, frame_stride: { type: "integer", minimum: 1 },
                    colormap: { enum: ["grayscale", "inferno"] }, return_depth: boolean, model: nonempty }
                : { frames, intrinsics: { anyOf: [{ type: "array" }, { type: "object" }] },
                    use_masks: boolean, return_vertices: boolean, model: nonempty };
            conditions.push({ properties: { body: { type: "object", properties,
                ...(["video-depth", "video-bodies", "video-segment"].includes(operation) ? { additionalProperties: false } : {}) } } });
        }
        if (backend === "vllm" && ["video", "video-sync"].includes(operation)) {
            required.push("body");
            properties.body = { type: "object", required: ["prompt"], properties: { prompt: nonempty, model: nonempty,
                ...Object.fromEntries(["input_reference", "input_references", "guide_files", "control_reference",
                    "source_reference", "mask_reference", "source_video", "source_audio", "video_noise_mask",
                    "audio_noise_mask"].map(field => [field, false])) } };
        }
        if (backend === "vllm" && ["image", "image-edit"].includes(operation)) {
            required.push("body");
            const stringList = { anyOf: [string, arrayOf(string)] };
            properties.body = { type: "object", required: ["prompt"], properties: {
                prompt: nonempty, model: nonempty, n: { type: "integer", minimum: 1, maximum: 10 },
                size: string, output_format: { enum: ["png", "jpg", "jpeg", "webp"] },
                output_compression: { type: "integer", minimum: 0, maximum: 100 },
                response_format: { enum: operation === "image" ? ["b64_json", "file"] : ["b64_json"] },
                negative_prompt: string, num_inference_steps: integer, guidance_scale: number,
                true_cfg_scale: number, seed: integer,
                ...(operation === "image-edit" ? { stream: boolean, url: stringList, reference_image: stringList,
                    mask_image: stringList, image: false, "image[]": false } : { user: { anyOf: [string, { type: "null" }] } }) } };
        }
        if (backend === "vllm" && ["video-get", "video-delete", "video-download"].includes(operation)) {
            required.push("parameters");
            properties.parameters = { type: "object", required: ["video_id"], properties: {
                video_id: { type: "string", minLength: 1, pattern: "^(?!\\.{1,2}$)[^\\x00-\\x1f\\x7f]+$" },
                ...(operation === "video-download" ? { variant: { enum: ["video", "lidar"] } } : {}) } };
        }
        if (operation === "systemone") {
            required.push("body");
            if (backend === "vllm") {
                const nullable = rule => ({ anyOf: [rule, { type: "null" }] });
                const media = nullable(arrayOf(string));
                properties.body = { type: "object", additionalProperties: false, required: ["state", "questions"], properties: {
                    model: nullable(string), state: {}, questions: { type: "object", minProperties: 1, additionalProperties: {
                        type: "object", additionalProperties: false, required: ["type"], properties: {
                            type: { enum: ["noul", "choice", "score"] }, instructions: {}, criteria: {} }, allOf: [
                            { if: { properties: { type: { const: "choice" } } }, then: { required: ["criteria"], properties: {
                                criteria: { type: "object", minProperties: 1 } } } },
                            { if: { properties: { type: { const: "score" } } }, then: { required: ["criteria"], properties: {
                                criteria: { type: "array", minItems: 2 } } } },
                            { if: { properties: { type: { const: "noul" } } }, then: { properties: {
                                criteria: { anyOf: [{ type: "null" }, { type: "object", additionalProperties: false,
                                    properties: { true: {}, false: {} } }] } } } }
                        ] } }, instructions: nullable(string), images: media, audio: media, videos: media,
                    chat_template_kwargs: nullable({ type: "object" }), joint: boolean, cache_salt: vllmCacheSalt,
                    priority: integer, request_id: string } };
            } else properties.body = { type: "object", required: ["model", "state", "questions"], properties: {
                model: nonempty, state: { anyOf: [nonempty, { type: "object" }, { type: "array" }] },
                questions: { type: "object", minProperties: 1, additionalProperties: {
                    type: "object", required: ["type"], properties: { type: { enum: ["noul", "choice", "score"] },
                        instructions: string } } } } };
        }
        if (operation === "decision") {
            required.push("body");
            const instruction = backend === "vllm" ? { type: "string", maxLength: 1048576 }
                : { anyOf: [string, { type: "array" }] };
            const decisionText = { type: "string", maxLength: 1048576 };
            const question = { type: "object", ...(backend === "vllm" ? { additionalProperties: false } : {}), required: ["type", "instructions"], properties: { instructions: instruction,
                type: backend === "vllm" ? { enum: ["predicate", "choice", "score"] } : string,
                ...(backend === "vllm" ? { name: decisionText, choices: {}, levels: {} } : {}) },
                ...(backend === "vllm" ? { allOf: [
                    { if: { properties: { type: { const: "choice" } } }, then: { required: ["choices"], properties: {
                        choices: { type: "array", minItems: 2, maxItems: 255, items: { type: "object", additionalProperties: false, required: ["value"],
                            properties: { value: { anyOf: [string, boolean] }, description: decisionText } } } } } },
                    { if: { properties: { type: { const: "score" } } }, then: { required: ["levels"], properties: {
                        levels: { type: "array", minItems: 2, maxItems: 10, items: { type: "object", additionalProperties: false, required: ["label"],
                            properties: { label: decisionText, description: decisionText } } } } } }
                ], ...{ not: { anyOf: [
                    { properties: { type: { const: "predicate" } }, anyOf: [{ required: ["choices"] }, { required: ["levels"] }] },
                    { properties: { type: { const: "choice" } }, required: ["levels"] },
                    { properties: { type: { const: "score" } }, required: ["choices"] }
                ] } } } : {}) };
            const inputPart = { type: "object", additionalProperties: false, required: ["type", "text"], properties: { type: { const: "input_text" }, text: { type: "string", maxLength: 10485760 } } };
            const input = backend === "vllm" ? { anyOf: [{ type: "string", maxLength: 10485760 }, { type: "array", maxItems: 131072, items: { type: "object", additionalProperties: false,
                required: ["role", "content"], properties: { type: { const: "message" }, role: { const: "user" },
                    type: { const: "message" }, content: { anyOf: [{ type: "string", maxLength: 10485760 }, { type: "array", maxItems: 16384, items: inputPart }] } } } }] }
                : { anyOf: [string, { type: "array" }] };
            properties.body = { type: "object", ...(backend === "vllm" ? { additionalProperties: false } : {}), required: ["model", "input", "questions"], properties: {
                model: backend === "vllm" ? decisionText : nonempty, input, ...(backend === "vllm" ? { safety_identifier: { anyOf: [{ type: "string", maxLength: 128 }, { type: "null" }] },
                    cache_salt: vllmCacheSalt, joint: boolean } : {}),
                questions: { type: "array", minItems: 1, ...(backend === "vllm" ? { maxItems: 200 } : {}),
                    items: question } } };
        }
        if (operation === "server-action" && backend === "vllm") {
            for (const [action, field, value] of [
                ["invocations", null, null], ["run", "stage_input", { type: "object" }],
                ["scale-elastic-ep", "new_data_parallel_size", { type: "integer", minimum: 1 }],
                ["init-weight-transfer", "init_info", { type: "object" }],
                ["update-weights", "update_info", { type: "object" }],
                ["set-weight-version", "new_version", nonempty], ["collective-rpc", "method", nonempty],
                ["weight-checker", "action", { enum: ["checksum", "reset", "compare"] }],
                ["fault-tolerance-apply", "instruction", { enum: ["retry", "scale_down"] }],
                ["omni-sleep", "stage_ids", { type: "array", minItems: 1, items: unsigned }],
                ["omni-wake-up", "stage_ids", { type: "array", minItems: 1, items: unsigned }]
            ]) when(action, { required: ["body"], properties: { body: { type: "object",
                ...(field ? { required: [field], properties: { [field]: value } } : {}) } } });
        }
        if (backend === "vllm" && operation === "server-action") {
            when("info", { properties: { parameters: { type: "object", properties: {
                server_info_format: { enum: ["text", "json"] } } } } });
            when("run", { properties: { body: { properties: { replica_id: { ...unsigned, maximum: 2147483647 } } } } });
            when("scale-elastic-ep", { properties: { body: { properties: { drain_timeout: { type: "integer", minimum: 1 } } } } });
            when("fault-tolerance-apply", { properties: { body: { required: ["request_id"], properties: {
                request_id: nonempty, params: { type: "object", properties: { abort: boolean } } } } } });
            when("collective-rpc", { properties: { body: { properties: {
                args: { type: "array" }, kwargs: { type: "object" },
                timeout: { anyOf: [{ type: "number", minimum: 0 }, { type: "null" }] } } } } });
            when("weight-checker", { properties: { body: {
                if: { properties: { action: { const: "compare" } }, required: ["action"] },
                then: { required: ["baseline"], properties: { baseline: { type: "object", additionalProperties: {
                    type: "string", pattern: "^[0-9a-fA-F]{64}(?![\\s\\S])" } } } },
                else: { not: { required: ["baseline"] } }
            } } });
            when("finish-weight-update", { properties: { body: { type: "object",
                properties: { weight_version: nonempty } } } });
        }
        // JSON text is parsed by the SDK. Structured bodies receive the additional schema checks here.
        const allowJsonBody = rule => {
            if (!rule?.required?.includes("body")) return;
            rule.required = rule.required.filter(field => field !== "body");
            rule.anyOf = [{ required: ["body"] }, { required: ["body_json"] }];
        };
        const routeRule = { required, ...(operation !== "transcribe" ? {
            not: { anyOf: [["body", "data_base64"], ["body_json", "data_base64"]].map(required => ({ required })) }
        } : {}) };
        if (operation === "detokenize") {
            routeRule.oneOf = [{ required: ["tokens"] }, { required: ["tokens_json"] }];
            routeRule.not = { anyOf: ["body", "body_json", "inputs", "inputs_json", "prompt"]
                .map(field => ({ required: [field] })) };
        }
        if (backend === "text-generation-webui" && ["tokenize", "detokenize"].includes(operation)) {
            routeRule.not = { anyOf: ["body", "body_json", "inputs", "inputs_json", ...(operation === "tokenize"
                ? ["tokens", "tokens_json"] : ["prompt"])].map(field => ({ required: [field] })) };
        }
        if (backend === "style-bert-vits2" && ["synthesize", "audio-get", "sb-models", "sb-refresh", "sb-status", "phonemes"].includes(operation))
            routeRule.not = { anyOf: ["body", "body_json", "data_base64"].map(field => ({ required: [field] })) };
        allowJsonBody(routeRule);
        for (const condition of conditions) {
            allowJsonBody(condition);
            allowJsonBody(condition.then);
            allowJsonBody(condition.else);
        }
        const exampleLines = examples.flatMap((r, i) => r.backend === backend && r.operation === operation ? [i + 1] : []);
        const key = backend + "/" + operation;
        const response = operation === "websocket-handshake" ? "empty"
            : operation === "request" ? "server_bytes"
            : key === "llama-cpp/stream-cancel" ? "empty" : key === "ollama/create-blob" ? "status_text"
            : key === "ollama/signout" ? "null_or_empty"
            : mediaForms[key] || healthForms[key] || (rawMedia.has(key) ? "raw_media_bytes"
            : streamingOperations.has(operation) ? "callback_bytes"
            : binaryOperations.has(operation) ? "binary_or_operation_specific" : "operation_specific");
        const effects = mutations.has(operation) ? "may_change_server_state"
            : readOnly.has(operation) ? "read_only" : "operation_dependent";
        const perActionEffects = actions && actionEffects[key];
        // Transport errors do not establish whether a request reached the server.
        // This is caller guidance, not an instruction to replay a request automatically.
        const retryAdvice = effect => effect === "read_only" ? "retry_if_still_needed"
            : "inspect_state_before_retry";
        const retry = retryAdvice(effects);
        const actionRetry = perActionEffects && Object.fromEntries(
            Object.entries(perActionEffects).map(([action, effect]) => [action, retryAdvice(effect)]));
        const callback = (operation === "speech" && ["ollama", "llama-cpp", "vllm"].includes(backend))
            || key === "llama-cpp/tts" ? "operation_dependent"
            : streamingOperations.has(operation) ? "required"
            : optionalCallback.has(operation) && (!["transcribe", "translate"].includes(operation) || ["ollama", "vllm"].includes(backend))
                ? "operation_dependent" : "unused";
        const responseSchema = responseSchemas[backend + "/" + operation];
        index.push({ backend, operation, actions: actions ? [...actions].sort() : [],
            description: descriptions.get(operation), response, effects, retry_advice: retry, callback,
            ...(operation === "request" && requestReadPaths[backend] ? { path_method_effects:
                Object.fromEntries(requestReadPaths[backend].map(path => [path, { GET: "read_only" }])) } : {}),
            ...(key === "ollama/request" ? { path_method_effects: {
                "/api/version": { GET: "read_only", HEAD: "read_only" },
                "/api/tags": { GET: "read_only" }, "/api/ps": { GET: "read_only" },
                "/api/status": { GET: "read_only" }
            } } : {}),
            ...(key === "style-bert-vits2/request" ? { path_method_effects: {
                "/api/version": { GET: "read_only" }, "/api/models_info": { GET: "read_only" },
                "/api/user_dict": { GET: "read_only" }, "/api/g2p": { POST: "read_only" },
                "/api/normalize": { POST: "read_only" },
                "/api/user_dict_word": { POST: "may_change_server_state" },
                "/api/user_dict_word/{uuid}": { PUT: "may_change_server_state", DELETE: "may_change_server_state" },
                "/api/synthesis": { POST: "operation_dependent" },
                "/api/multi_synthesis": { POST: "operation_dependent" }
            } } : {}),
            ...(perActionEffects ? { action_effects: perActionEffects } : {}),
            ...(actionRetry ? { action_retry_advice: actionRetry } : {}),
            ...(key === "comfyui/comfy" ? { action_response_forms: {
                "asset-content": "raw_media_bytes", "asset-delete": "empty", "asset-export-download": "raw_media_bytes",
                "model-preview": "raw_media_bytes", "settings-set": "empty", "userdata-delete": "empty",
                "history-update": "empty", "queue-update": "empty", interrupt: "empty", free: "empty",
                "upload-image": "server_bytes", "upload-mask": "server_bytes",
                "settings-get": "server_bytes",
                "userdata-get": "server_bytes", "userdata-put": "server_bytes", "userdata-move": "server_bytes",
                "template-file": "server_bytes", view: "server_bytes", "web-ui": "server_bytes" } } : {}),
            ...(key === "vllm/server-action" ? { action_response_schemas: serverActionResponses } : {}),
            ...(key === "vllm/server-action" ? { action_response_forms: {
                ping: "empty", metrics: "server_bytes", invocations: "server_bytes",
                ...Object.fromEntries(["abort-requests", "abort-token-requests", "finish-weight-update", "init-weight-transfer",
                    "reset-encoder-cache", "reset-mm-cache", "shutdown-weight-transfer", "start-draft-weight-update", "start-profile", "start-weight-update",
                    "stop-profile", "update-weights"].map(action => [action, "server_bytes"]))
            } } : {}),
            ...(key === "comfyui/comfy" ? { action_response_schemas: comfyActionResponses } : {}),
            ...(key === "lm-studio/model" ? { action_response_schemas: lmModelActions } : {}),
            ...(lmStudioPathSchemas[key] ? { path_response_schemas: lmStudioPathSchemas[key] } : {}),
            ...(key === "style-bert-vits2/request" ? {
                path_response_schemas: styleEditorResponses, path_request_schemas: styleEditorRequests } : {}),
            ...(key === "ollama/model" ? { action_response_schemas: ollamaModelActionResponses } : {}),
            ...(key === "koboldcpp/admin-state" ? { action_response_schemas: kcAdminActions } : {}),
            ...(key === "koboldcpp/server-feature" ? { action_response_schemas: kcServerActions,
                action_response_forms: { "shared-story-get": "server_bytes" } } : {}),
            ...(key === "koboldcpp/kc-generation" ? { action_response_schemas: kcGenerationActions,
                action_response_forms: { check: "server_bytes" } } : {}),
            ...(key === "llama-cpp/model" ? { action_response_schemas: llamaModelActions } : {}),
            ...(key === "llama-cpp/lora" ? { action_response_schemas: { set: llamaSuccess } } : {}),
            ...(key === "vllm/lora" ? { action_response_schemas: { load: string, unload: string } } : {}),
            ...(key === "llama-cpp/slot" ? { action_response_schemas: llamaSlotActions } : {}),
            ...(key === "llama-cpp/storage-settings" ? { action_response_schemas: {
                get: responseSchemas[key], set: responseSchemas[key] } } : {}),
            ...(["text-generation-webui/model", "text-generation-webui/lora"].includes(key)
                ? { action_response_schemas: Object.fromEntries(["load", "unload"].map(action => [action, tgActionSuccess])) } : {}),
            ...(key === "stable-diffusion-webui/stable-diffusion-api" ? { action_response_schemas: sdActionResponses } : {}),
            ...(key === "stable-diffusion-webui/stable-diffusion-api" ? { action_response_forms: {
                sysinfo: "server_bytes", "sysinfo-download": "server_bytes", "server-kill": "server_bytes",
                "server-restart": "server_bytes", "server-stop": "server_bytes"
            } } : {}),
            ...(key === "stable-diffusion-webui/gradio" ? { action_response_forms: {
                gradio: "callback_bytes", "gradio-call": "callback_bytes"
            } } : {}),
            ...(key === "vllm/lora" ? { action_response_forms: {
                "sagemaker-load": "server_bytes", "sagemaker-unload": "server_bytes"
            } } : {}),
            ...(responseSchema ? { response_schema: responseSchema } : {}), example_lines: exampleLines });
        return { description: descriptions.get(operation), properties, ...routeRule,
            ...(conditions.length ? { allOf: conditions } : {}) };
    });
    outputs.set(backend + ".json", { $schema: schema, allOf: [{ $ref: "common.json#/$defs/request" }], oneOf: paths });
}
outputs.set("index.json", { version: 1, examples: "../examples/requests.jsonl", routes: index });
const dir = path.join(root, "library/contracts");
if (!process.argv.includes("--check")) fs.mkdirSync(dir, { recursive: true });
for (const [name, value] of outputs) {
    const content = JSON.stringify(value, null, 2) + "\n";
    const file = path.join(dir, name);
    if (process.argv.includes("--check")) {
        if (!fs.existsSync(file) || fs.readFileSync(file, "utf8").replace(/\r\n/g, "\n") !== content)
            throw new Error("Stale contract " + name);
    } else fs.writeFileSync(file, content);
}
