const fs = require("node:fs");
const path = require("node:path");
const directory = path.join(__dirname, "contracts");
const schemas = new Map();
function isBase64(value) {
    if (typeof value !== "string" || value.length % 4 !== 0) return false;
    let padding = 0;
    for (let i = 0; i < value.length; ++i) {
        const c = value.charCodeAt(i);
        if (c === 61) {
            if (++padding > 2 || i < value.length - 2) return false;
        } else if (padding || !(c >= 65 && c <= 90 || c >= 97 && c <= 122 || c >= 48 && c <= 57 || c === 43 || c === 47))
            return false;
    }
    return true;
}
function hasMaskSignature(value, format) {
    if (!isBase64(value)) return false;
    const prefix = Buffer.from(value.slice(0, 16), "base64");
    return format === "png" ? prefix.subarray(0, 8).equals(Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]))
        : prefix.length >= 12 && prefix.toString("ascii", 4, 8) === "ftyp";
}
function isZipArchive(value) {
    return isBase64(value) && /^PK(?:\x03\x04|\x05\x06|\x07\x08)/.test(
        Buffer.from(value.slice(0, 8), "base64").toString("latin1"));
}
function hasImageArchiveCount(value, expected, format) {
    if (!isZipArchive(value)) return false;
    const bytes = Buffer.from(value, "base64");
    if (bytes.length < 22) return false;
    const first = Math.max(0, bytes.length - 65557);
    let end = bytes.length - 22;
    while (end >= first && (bytes.readUInt32LE(end) !== 0x06054b50 ||
        bytes.readUInt16LE(end + 20) !== bytes.length - end - 22)) --end;
    if (end < first || bytes.readUInt16LE(end + 4) || bytes.readUInt16LE(end + 6)) return false;
    const count = bytes.readUInt16LE(end + 10);
    const size = bytes.readUInt32LE(end + 12);
    let cursor = bytes.readUInt32LE(end + 16);
    if (count === 0xffff || bytes.readUInt16LE(end + 8) !== count || cursor > end || size !== end - cursor) return false;
    const directory = cursor;
    const names = new Set();
    let images = 0;
    for (let index = 0; index < count; ++index) {
        if (cursor > end || end - cursor < 46 || bytes.readUInt32LE(cursor) !== 0x02014b50) return false;
        const nameSize = bytes.readUInt16LE(cursor + 28);
        const recordSize = 46 + nameSize + bytes.readUInt16LE(cursor + 30) + bytes.readUInt16LE(cursor + 32);
        const local = bytes.readUInt32LE(cursor + 42);
        if (recordSize > end - cursor || bytes.readUInt16LE(cursor + 34) || local > directory ||
            directory - local < 30 || bytes.readUInt32LE(local) !== 0x04034b50) return false;
        const name = bytes.subarray(cursor + 46, cursor + 46 + nameSize);
        const localNameSize = bytes.readUInt16LE(local + 26);
        const dataStart = local + 30 + localNameSize + bytes.readUInt16LE(local + 28);
        const key = name.toString("hex");
        if (localNameSize !== nameSize || dataStart > directory ||
            !bytes.subarray(local + 30, local + 30 + localNameSize).equals(name) ||
            bytes.readUInt32LE(cursor + 20) > directory - dataStart || names.has(key)) return false;
        names.add(key);
        const lower = name.toString("latin1").toLowerCase();
        if (format === "png" && lower.endsWith(".png") ||
            format === "jpeg" && (lower.endsWith(".jpg") || lower.endsWith(".jpeg")) ||
            format === "webp" && lower.endsWith(".webp")) ++images;
        cursor += recordSize;
    }
    return cursor === end && images === expected;
}
function hasImageSignature(value, format) {
    if (!isBase64(value)) return false;
    const bytes = Buffer.from(value.slice(0, 16), "base64");
    if (format === "png") return bytes.subarray(0, 8).equals(Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]));
    if (format === "jpeg") return bytes.length >= 3 && bytes[0] === 255 && bytes[1] === 216 && bytes[2] === 255;
    return format === "webp" && bytes.length >= 12 && bytes.toString("ascii", 0, 4) === "RIFF"
        && bytes.toString("ascii", 8, 12) === "WEBP";
}
function validSegmentationInstance(instance, width, height, format) {
    const box = instance.box;
    if (!Array.isArray(box) || box.length !== 4 || !box.every(Number.isFinite)
        || box[0] < 0 || box[1] < 0 || box[2] > width || box[3] > height
        || box[0] > box[2] || box[1] > box[3]) return false;
    if (format === "png") return hasMaskSignature(instance.mask, "png");
    const mask = instance.mask;
    if (!mask || !Array.isArray(mask.size) || mask.size.length !== 2
        || mask.size[0] !== height || mask.size[1] !== width || !Array.isArray(mask.counts)
        || !Number.isSafeInteger(width) || !Number.isSafeInteger(height)
        || !mask.counts.every(count => Number.isSafeInteger(count) && count >= 0)) return false;
    return mask.counts.reduce((sum, count) => sum + BigInt(count), 0n) === BigInt(width) * BigInt(height);
}
// JSON.parse accepts duplicate object keys, while the DLL rejects them.
function parseUnique(text) {
    const value = JSON.parse(text);
    const stack = [];
    for (let i = 0; i < text.length; ++i) {
        const c = text[i];
        if (c === "{" || c === "[") {
            if (stack.length > 128) throw new Error("JSON nesting exceeds 128 levels");
            stack.push(c === "{" ? { keys: new Set(), expectingKey: true } : {});
        }
        else if (c === "}" || c === "]") stack.pop();
        else if (c === "," && stack.at(-1)?.keys) stack.at(-1).expectingKey = true;
        else if (c === '"') {
            const start = i++;
            while (i < text.length && text[i] !== '"') {
                if (text[i] === "\\") ++i;
                ++i;
            }
            const object = stack.at(-1);
            if (object?.expectingKey) {
                const key = JSON.parse(text.slice(start, i + 1));
                if (object.keys.has(key)) throw new Error("Duplicate JSON key");
                object.keys.add(key);
                object.expectingKey = false;
            }
        }
    }
    return value;
}
function load(name) {
    if (!/^[a-z0-9-]+\.json$/.test(name)) throw new Error("Invalid contract name");
    if (!schemas.has(name)) schemas.set(name, JSON.parse(fs.readFileSync(path.join(directory, name), "utf8")));
    return schemas.get(name);
}
// Validate the JSON Schema keywords used by the generated contracts.
function valid(value, rule, document) {
    if (typeof rule === "boolean") return rule;
    if (rule.$ref) {
        const [file, fragment] = rule.$ref.split("#");
        const target = file ? load(file) : document;
        const resolved = (fragment || "").split("/").slice(1).reduce((v, key) => v[key], target);
        if (!resolved) throw new Error("Invalid schema reference " + rule.$ref);
        return valid(value, resolved, target);
    }
    if (Object.hasOwn(rule, "const") && value !== rule.const) return false;
    if (rule.enum && !rule.enum.includes(value)) return false;
    if (rule.allOf && !rule.allOf.every(r => valid(value, r, document))) return false;
    if (rule.anyOf && !rule.anyOf.some(r => valid(value, r, document))) return false;
    if (rule.oneOf && rule.oneOf.filter(r => valid(value, r, document)).length !== 1) return false;
    if (rule.not && valid(value, rule.not, document)) return false;
    if (rule.if) {
        const branch = valid(value, rule.if, document) ? rule.then : rule.else;
        if (branch && !valid(value, branch, document)) return false;
    }
    const object = value !== null && typeof value === "object" && !Array.isArray(value);
    if (rule.type && !(rule.type === "null" ? value === null : rule.type === "object" ? object : rule.type === "array" ? Array.isArray(value)
        : rule.type === "integer" ? Number.isInteger(value) : typeof value === rule.type)) return false;
    let stringLength = 0;
    if (typeof value === "string" && (rule.minLength || rule.maxLength !== undefined))
        for (const character of value) ++stringLength;
    if (typeof value === "string" && (stringLength < (rule.minLength || 0)
        || stringLength > (rule.maxLength ?? Infinity) || (rule.pattern && !new RegExp(rule.pattern).test(value))
        || (rule.contentEncoding === "base64" && !isBase64(value)))) return false;
    if (typeof value === "number" && (!Number.isFinite(value)
        || value < (rule.minimum ?? -Infinity) || value > (rule.maximum ?? Infinity))) return false;
    if (Array.isArray(value) && (value.length < (rule.minItems || 0) || value.length > (rule.maxItems ?? Infinity)
        || (rule.prefixItems && !rule.prefixItems.every((r, i) => i >= value.length || valid(value[i], r, document)))
        || (rule.items === false && value.length > (rule.prefixItems || []).length)
        || (rule.items && !value.slice((rule.prefixItems || []).length).every(v => valid(v, rule.items, document))))) return false;
    if (object) {
        if (Object.keys(value).length < (rule.minProperties || 0) || Object.keys(value).length > (rule.maxProperties ?? Infinity)) return false;
        if (rule.required && rule.required.some(key => !Object.hasOwn(value, key))) return false;
        for (const [key, item] of Object.entries(value)) {
            if (rule.propertyNames && !valid(key, rule.propertyNames, document)) return false;
            if (rule.properties && Object.hasOwn(rule.properties, key)) {
                if (!valid(item, rule.properties[key], document)) return false;
            } else if (rule.additionalProperties === false) return false;
            else if (typeof rule.additionalProperties === "object" && !valid(item, rule.additionalProperties, document)) return false;
        }
    }
    return true;
}
function check(request) {
    if (!request || typeof request !== "object" || Array.isArray(request) || typeof request.backend !== "string")
        return false;
    if (!/^[a-z0-9-]+$/.test(request.backend) || !fs.existsSync(path.join(directory, request.backend + ".json")))
        return false;
    const schema = load(request.backend + ".json");
    if (!valid(request, schema, schema)) return false;
    const normalized = { ...request };
    for (const [encoded, field] of [["body_json", "body"], ["headers_json", "headers"],
        ["inputs_json", "inputs"], ["tokens_json", "tokens"]]) {
        if (!Object.hasOwn(request, encoded)) continue;
        delete normalized[encoded];
        if (request[encoded] === "" && field === "body") continue;
        try {
            normalized[field] = parseUnique(request[encoded]);
        } catch {
            return false;
        }
    }
    if (!valid(normalized, schema, schema)) return false;
    if (Object.hasOwn(request, "filename") && request.operation !== "transcribe") return false;
    if (Object.hasOwn(request, "data_base64") && !["request", "stream", "transcribe", "create-blob"].includes(request.operation)
        && !(request.operation === "tts" && request.backend === "llama-cpp")) return false;
    const parameters = request.parameters || {};
    if (request.backend === "stable-diffusion-webui" && request.operation === "sd-generate" && normalized.body) {
        if (normalized.body.send_images !== undefined && normalized.body.send_images !== true) return false;
        if (Object.hasOwn(normalized.body, "init_images") || Object.hasOwn(normalized.body, "mask")) return false;
    }
    if (request.backend === "stable-diffusion-webui" && request.operation === "sd-generate"
        && parameters.mask && !parameters.image) return false;
    if (request.backend === "vllm" && request.operation === "responses") {
        const body = normalized.body || {};
        if (request.prompt && Object.hasOwn(body, "input") && body.input !== request.prompt) return false;
        if (request.model && Object.hasOwn(body, "model") && body.model !== request.model) return false;
    }
    if (request.backend === "vllm" && request.operation === "tokenize") {
        const options = normalized.body;
        if (options !== undefined) {
            if (!options || Array.isArray(options) || typeof options !== "object"
                || Object.hasOwn(options, "prompt") || Object.hasOwn(options, "model")) return false;
            for (const field of ["add_special_tokens", "return_token_strs"])
                if (Object.hasOwn(options, field) && typeof options[field] !== "boolean") return false;
            if (Object.hasOwn(options, "messages") && (request.prompt || !Array.isArray(options.messages)
                || !options.messages.length || !options.messages.every(message => message && typeof message === "object"
                    && !Array.isArray(message) && typeof message.role === "string"))) return false;
        }
    }
    if (request.backend === "vllm" && request.operation === "image-segment") {
        const b = normalized.body || {};
        if ((!b.prompt && !b.boxes?.length) || Object.hasOwn(b, "image") || Object.hasOwn(b, "image[]")
            || (b.box_labels !== undefined && (!b.boxes || b.box_labels.length !== b.boxes.length))) return false;
    }
    if (request.backend === "vllm" && request.operation === "image-edit") {
        const b = normalized.body || {};
        const files = Number(Boolean(parameters.image)) + (parameters.images?.length || 0);
        if ((!files && b.url === undefined) || (files && b.url !== undefined)
            || (parameters.mask && b.mask_image !== undefined)) return false;
    }
    if (request.backend === "vllm" && request.operation === "video-segment") {
        const b = normalized.body || {};
        const prompts = new Set([...(b.prompt ? [b.prompt] : []), ...(b.prompts || [])]);
        if (!prompts.size || prompts.size > 16) return false;
    }
    if (request.backend === "vllm" && request.operation === "video-depth") {
        const b = normalized.body || {};
        if ((b.input_size !== undefined && b.input_size % 14 !== 0)
            || (b.max_res !== undefined && b.max_res !== -1 && b.max_res <= 0)) return false;
    }
    if (request.backend === "vllm" && request.operation === "video-bodies") {
        const b = normalized.body || {};
        if ((b.frames !== undefined && parameters.frames !== undefined)
            || (b.intrinsics !== undefined && parameters.intrinsics !== undefined)
            || (b.frames === undefined && parameters.frames === undefined)) return false;
        if (b.frames) {
            const frames = new Set();
            let count = 0;
            for (const frame of b.frames) {
                if (frames.has(frame.frame_index)) return false;
                frames.add(frame.frame_index);
                const ids = new Set();
                for (const item of frame.instances) {
                    const [x0, y0, x1, y1] = item.box;
                    if (ids.has(item.id) || x0 < 0 || y0 < 0 || x0 > x1 || y0 > y1) return false;
                    ids.add(item.id);
                    ++count;
                }
            }
            if (count > (b.return_vertices ? 1024 : 4096)) return false;
        }
    }
    if (Object.hasOwn(parameters, "pause_clear_cache")
        && (request.backend !== "vllm" || request.operation !== "server-action" || request.action !== "pause")) return false;
    if (Object.hasOwn(parameters, "server_info_format")
        && (request.backend !== "vllm" || request.operation !== "server-action" || request.action !== "info")) return false;
    if (Object.hasOwn(parameters, "encoding")
        && (request.backend !== "style-bert-vits2" || request.operation !== "synthesize")) return false;
    if (Object.hasOwn(parameters, "model_name")
        && (request.backend !== "style-bert-vits2" || request.operation !== "synthesize")) return false;
    if (request.backend === "ollama" && ["web-search", "web-fetch"].includes(request.operation)
        && parameters.web_target === "local" && request.api_key) return false;
    if (request.backend === "lm-studio" && request.operation === "model" && request.action === "download-status") {
        const id = normalized.body?.job_id;
        if (typeof id !== "string" || !id || /[\x00-\x1f\x7f\\]/.test(id)
            || id.split("/").some(part => part === "." || part === "..")
            || Object.keys(normalized.body).length !== 1) return false;
    }
    if (request.backend === "text-generation-webui" && request.operation === "billing") {
        for (const key of ["billing_start_date", "billing_end_date"]) {
            const date = parameters[key];
            if (date === undefined || date === "") continue;
            if (!/^\d{4}-\d{2}-\d{2}$/.test(date) || date.startsWith("0000")) return false;
            const parsed = new Date(date + "T00:00:00Z");
            if (!Number.isFinite(parsed.getTime()) || parsed.toISOString().slice(0, 10) !== date) return false;
        }
    }
    const media = request.media || {};
    for (const field of ["image", "mask", "audio", "video"]) {
        if (field === "audio" && request.operation === "transcribe") continue;
        if (Object.hasOwn(parameters, field) && !Object.hasOwn(media, parameters[field])) return false;
    }
    if (parameters.images?.some(name => !Object.hasOwn(media, name))) return false;
    if (parameters.uploads?.some(upload => !upload.includes("=") || !Object.hasOwn(media, upload.slice(upload.indexOf("=") + 1))))
        return false;
    if (request.operation === "generate" || request.operation === "responses") {
        const body = normalized.body;
        if (body !== undefined && (!body || typeof body !== "object" || Array.isArray(body))) return false;
        for (const [field, key] of [["model", "model"], ["prompt", request.operation === "generate" ? "prompt" : "input"]]) {
            if (request[field] && body && Object.hasOwn(body, key) && body[key] !== request[field]) return false;
        }
    }
    if (request.backend === "vllm" && request.operation === "decision" && Array.isArray(normalized.body?.questions)) {
        for (const question of normalized.body.questions) {
            if (question.type === "choice" && new Set(question.choices.map(choice => choice.value)).size !== question.choices.length)
                return false;
        }
    }
    if (Array.isArray(request.messages)) {
        let binarySeen = false;
        for (const message of request.messages) {
            if (Object.hasOwn(message, "binary_base64")) binarySeen = true;
            else if (binarySeen) return false;
        }
    }
    return true;
}
// Return null when no JSON response contract exists for this route.
// Additional relational checks apply when the request supplies the necessary data.
function responseRule(route, action, httpPath) {
    if (!route || (route.actions.length && !route.actions.includes(action))) return null;
    if (action && Object.hasOwn(route.action_response_forms || {}, action)) return null;
    return route.path_response_schemas?.[httpPath] || route.action_response_schemas?.[action] || route.response_schema || null;
}
// Validate a complete captured stream. Callback chunks themselves may split UTF-8
// characters and event boundaries, so callers must concatenate bytes first.
function checkStream(request, bytes) {
    if (!request || typeof request.backend !== "string" || typeof request.operation !== "string") return null;
    const { backend, operation } = request;
    if (!load("index.json").routes.some(r => r.backend === backend && r.operation === operation)) return null;
    const ndjson = backend === "ollama" && ["chat", "generate"].includes(operation);
    const responses = ["responses", "ollama-response"].includes(operation)
        || (backend === "vllm" && operation === "response-get");
    const chat = operation === "chat";
    const completion = ["vllm", "text-generation-webui"].includes(backend) && operation === "generate";
    const nativeCompletion = backend === "llama-cpp" && ["completion", "infill"].includes(operation);
    const nativeLm = backend === "lm-studio" && chat
        && [undefined, "/api/v1/chat"].includes(request.parameters?.http_path);
    if (!ndjson && !responses && !chat && !completion && !nativeCompletion) return null;
    if (typeof bytes !== "string" && !Buffer.isBuffer(bytes)) return false;
    let text;
    try {
        const buffer = Buffer.from(bytes);
        if (buffer.length > 128 * 1024 * 1024) return false;
        text = new TextDecoder("utf-8", { fatal: true }).decode(buffer);
    }
    catch { return false; }
    if (!text || Buffer.byteLength(text) > 128 * 1024 * 1024) return false;
    text = text.replace(/\r\n/g, "\n");
    let terminal = false;
    try {
        if (ndjson) {
            if (!text.endsWith("\n")) return false;
            for (const line of text.slice(0, -1).split("\n")) {
                const record = parseUnique(line);
                if (terminal || !record || typeof record.model !== "string" || !record.model
                    || typeof record.created_at !== "string" || typeof record.done !== "boolean") return false;
                if (chat ? record.message?.role !== "assistant" || (record.message.content !== undefined && typeof record.message.content !== "string")
                    : typeof record.response !== "string") return false;
                terminal = record.done;
            }
        } else {
            if (!text.endsWith("\n\n")) return false;
            let usage = false;
            let started = false;
            let responseId;
            let responseSequence;
            const finishedChoices = new Set();
            const seenChoices = new Set();
            let body = request.body;
            if (body === undefined && request.body_json) body = parseUnique(request.body_json);
            const options = body?.stream_options;
            const object = value => value !== null && typeof value === "object" && !Array.isArray(value);
            const optionalString = value => value == null || typeof value === "string";
            const optionalName = value => value == null || (typeof value === "string" && value.length > 0);
            const functionDelta = value => object(value) && optionalName(value.name) && optionalString(value.arguments);
            const chatDelta = delta => {
                if (!object(delta) || !optionalString(delta.content) || !optionalString(delta.refusal)
                    || !optionalName(delta.role) || (delta.name !== undefined && !(typeof delta.name === "string" && delta.name.length))) return false;
                if (delta.function_call != null && !functionDelta(delta.function_call)) return false;
                if (delta.tool_calls == null) return true;
                if (!Array.isArray(delta.tool_calls)) return false;
                const indexes = new Set();
                return delta.tool_calls.every(call => {
                    if (!object(call) || !Number.isInteger(call.index) || call.index < 0 || indexes.has(call.index)
                        || !optionalName(call.id) || (call.type != null && call.type !== "function")
                        || (call.function != null && !functionDelta(call.function))) return false;
                    indexes.add(call.index);
                    return true;
                });
            };
            for (const frame of text.slice(0, -2).split("\n\n")) {
                const lines = frame.split("\n");
                const data = lines.filter(line => line.startsWith("data:")).map(line => line.slice(5).replace(/^ /, "")).join("\n");
                const event = lines.find(line => line.startsWith("event:"))?.slice(6).trimStart();
                if (!data && lines.every(line => !line || line.startsWith(":"))) continue;
                if (terminal || !data) return false;
                if (nativeLm) {
                    const record = parseUnique(data);
                    if (!event || record?.type !== event || (!started && event !== "chat.start")
                        || (started && event === "chat.start")) return false;
                    const nonempty = value => typeof value === "string" && value.length > 0;
                    const object = value => value !== null && typeof value === "object" && !Array.isArray(value);
                    const provider = value => object(value) && ["plugin", "ephemeral_mcp"].includes(value.type)
                        && ["plugin_id", "server_label"].every(key => value[key] === undefined || typeof value[key] === "string");
                    const progress = value => typeof value === "number" && value >= 0 && value <= 1;
                    if (event === "chat.start") {
                        if (!nonempty(record.model_instance_id)) return false;
                        started = true;
                    } else if (["model_load.start", "model_load.progress", "model_load.end"].includes(event)) {
                        if (!nonempty(record.model_instance_id)
                            || (event === "model_load.progress" && !progress(record.progress))
                            || (event === "model_load.end" && !(typeof record.load_time_seconds === "number" && record.load_time_seconds >= 0))) return false;
                    } else if (event === "prompt_processing.progress") {
                        if (!progress(record.progress)) return false;
                    } else if (["reasoning.delta", "message.delta"].includes(event)) {
                        if (typeof record.content !== "string") return false;
                    } else if (["tool_call.start", "tool_call.arguments", "tool_call.success"].includes(event)) {
                        if (!nonempty(record.tool) || !provider(record.provider_info)
                            || (event !== "tool_call.start" && !object(record.arguments))
                            || (event === "tool_call.success" && typeof record.output !== "string")) return false;
                    } else if (event === "tool_call.failure") {
                        const metadata = record.metadata;
                        if (typeof record.reason !== "string" || !object(metadata)
                            || !["invalid_name", "invalid_arguments"].includes(metadata.type)
                            || typeof metadata.tool_name !== "string"
                            || (metadata.arguments !== undefined && !object(metadata.arguments))
                            || (metadata.provider_info !== undefined && !provider(metadata.provider_info))) return false;
                    } else if (event === "chat.end") {
                        const rule = responseRule(load("index.json").routes.find(r => r.backend === backend && r.operation === operation));
                        if (!rule || !valid(record.result, rule, rule)) return false;
                        for (const item of record.result.output) {
                            if (item.type === "tool_call" && !provider(item.provider_info)) return false;
                            if (item.type === "invalid_tool_call" && item.metadata?.provider_info !== undefined
                                && !provider(item.metadata.provider_info)) return false;
                        }
                        terminal = true;
                    } else if (!["prompt_processing.start", "prompt_processing.end", "reasoning.start",
                        "reasoning.end", "message.start", "message.end"].includes(event)) return false;
                    continue;
                }
                if (nativeCompletion) {
                    const record = parseUnique(data);
                    if (!record || typeof record !== "object" || Array.isArray(record)
                        || (record.content !== undefined && typeof record.content !== "string")
                        || (record.tokens !== undefined && (!Array.isArray(record.tokens) || !record.tokens.every(Number.isInteger)))
                        || (record.stop !== undefined && typeof record.stop !== "boolean")) return false;
                    terminal = record.stop === true;
                    continue;
                }
                if (!responses && !nativeLm && data === "[DONE]") {
                    if (options?.include_usage && !usage) return false;
                    if (["vllm", "text-generation-webui"].includes(backend) && (chat || completion)
                        && (seenChoices.size === 0 || finishedChoices.size !== seenChoices.size
                            || [...seenChoices].some(index => index >= seenChoices.size)
                            || (Number.isSafeInteger(body?.n) && body.n > 0 && seenChoices.size !== body.n))) return false;
                    terminal = true; continue;
                }
                const record = parseUnique(data);
                if (responses) {
                    if (!record || typeof record.type !== "string" || !record.type || (event && event !== record.type)) return false;
                    if (backend === "vllm" && record.sequence_number !== undefined) {
                        if (!Number.isSafeInteger(record.sequence_number) || record.sequence_number < 0
                            || (responseSequence !== undefined && record.sequence_number <= responseSequence)) return false;
                        responseSequence = record.sequence_number;
                    }
                    if (backend === "vllm" && record.type.endsWith(".delta") && typeof record.delta !== "string") return false;
                    terminal = ["response.completed", "response.incomplete"].includes(record.type);
                    if (["response.failed", "error"].includes(record.type)) return false;
                    if (record.response?.id !== undefined) {
                        if (typeof record.response.id !== "string" || !record.response.id
                            || (responseId !== undefined && responseId !== record.response.id)) return false;
                        responseId = record.response.id;
                    }
                    if (terminal && (operation === "response-get"
                        ? record.response?.id !== body?.response_id
                            || checkResult({ backend, operation: "responses" }, record.response) !== true
                        : checkResult(request, record.response) !== true)) return false;
                } else {
                    if (!Array.isArray(record?.choices) || usage || (!record.choices.length && record.usage == null)) return false;
                    if (record.usage != null) {
                        const u = record.usage;
                        if (!object(u) || !["prompt_tokens", "completion_tokens", "total_tokens"].every(k => Number.isSafeInteger(u[k]) && u[k] >= 0)
                            || u.total_tokens !== u.prompt_tokens + u.completion_tokens) return false;
                    } else if (backend === "vllm" && options?.include_usage && options?.continuous_usage_stats) return false;
                    if (!record.choices.length) usage = true;
                    const indexes = new Set();
                    for (const choice of record.choices) {
                        if (!Number.isInteger(choice.index) || choice.index < 0 || indexes.has(choice.index)
                            || (completion ? typeof choice.text !== "string" : !chatDelta(choice.delta))
                            || (choice.finish_reason != null && typeof choice.finish_reason !== "string")) return false;
                        if (["vllm", "text-generation-webui"].includes(backend) && (chat || completion)) {
                            if (finishedChoices.has(choice.index)) return false;
                            seenChoices.add(choice.index);
                            if (choice.finish_reason != null) finishedChoices.add(choice.index);
                        }
                        indexes.add(choice.index);
                    }
                }
            }
        }
    } catch { return false; }
    return terminal;
}
function checkResult(request, response) {
    if (!request || typeof request.backend !== "string" || typeof request.operation !== "string") return null;
    const route = load("index.json").routes.find(r => r.backend === request.backend && r.operation === request.operation);
    const rule = responseRule(route, request.action, request.parameters?.http_path);
    if (!rule) return null;
    let body = request.body;
    if (body === undefined && request.body_json) {
        try { body = parseUnique(request.body_json); } catch { return false; }
    }
    if (["transcribe", "translate"].includes(request.operation)) {
        if (["ollama", "vllm", "llama-cpp"].includes(request.backend)
            && ["text", "srt", "vtt"].includes(body?.response_format)) return null;
    }
    if (!valid(response, rule, rule)) return false;
    if (request.backend === "vllm" && ["image", "image-edit"].includes(request.operation)) {
        const format = body?.output_format === "jpg" ? "jpeg" : body?.output_format ?? "png";
        const count = body?.n ?? 1;
        const mime = "image/" + format;
        if (!Array.isArray(response) || !Number.isInteger(count) || count < 1) return false;
        if (request.operation === "image" && body?.response_format === "file" && count > 1)
            return response.length === 1 && response[0].content_type === "application/zip"
                && hasImageArchiveCount(response[0].data_base64, count, format);
        if (response.length !== count) return false;
        return response.every(item => item.content_type === mime && hasImageSignature(item.data_base64, format));
    }
    if (request.backend === "vllm" && request.operation === "video-get"
        && response.id !== request.parameters?.video_id) return false;
    if (request.backend === "vllm" && request.operation === "classify") {
        const input = body?.input;
        const count = Array.isArray(input) && input.length && !Number.isInteger(input[0]) ? input.length : 1;
        if (response.data.length !== count || new Set(response.data.map(item => item.index)).size !== count ||
            response.data.some(item => item.index >= count || item.probs.length !== item.num_classes)) return false;
    }
    if (request.backend === "vllm" && request.operation === "image-segment") {
        if (response.mask_format !== (body?.mask_format ?? "png")
            || !response.data.every(item => validSegmentationInstance(item, response.width, response.height, response.mask_format))) return false;
    }
    if (request.backend === "vllm" && request.operation === "video-segment") {
        if (response.fps <= 0 || response.frames.length !== response.num_frames) return false;
        const ids = new Set(response.objects.map(object => object.id));
        if (ids.size !== response.objects.length || response.objects.some(object =>
            object.mask_video === null ? body?.mask_video === true : !hasMaskSignature(object.mask_video, "mp4"))) return false;
        const indices = new Set();
        for (const frame of response.frames) {
            if (frame.frame_index >= response.num_frames || indices.has(frame.frame_index)
                || !frame.instances.every(item => ids.has(item.id)
                    && validSegmentationInstance(item, response.width, response.height, "rle"))) return false;
            indices.add(frame.frame_index);
        }
    }
    if (request.backend === "vllm" && request.operation === "video-depth") {
        const m = response.metadata;
        if ((m.fps !== null && m.fps <= 0) || m.depth_min > m.depth_max
            || !hasMaskSignature(response.video_base64, "mp4")) return false;
        const depth = response.depth_base64;
        if (depth ? !isZipArchive(depth) : body?.return_depth === true) return false;
        if (m.frame_indices !== undefined && (m.frame_indices.length !== m.num_frames
            || m.frame_indices.some((index, i) => index >= 2048 || (i > 0 && index <= m.frame_indices[i - 1])
                || (body?.frame_stride !== undefined && index !== i * body.frame_stride)))) return false;
        if (body?.frame_stride !== undefined && !Array.isArray(m.frame_indices)) return false;
        if (m.cameras != null && (m.cameras.intrinsics.length !== m.num_frames
            || m.cameras.extrinsics.length !== m.num_frames)) return false;
    }
    if (request.backend === "vllm" && request.operation === "video-bodies") {
        const m = response.metadata;
        if ((m.fps !== null && m.fps <= 0) || (body?.return_vertices === true
            ? !isZipArchive(response.vertices_base64) : response.vertices_base64 !== "")) return false;
        let frames = body?.frames;
        const framesFile = request.parameters?.frames;
        if (frames === undefined && typeof framesFile === "string") {
            const encoded = request.media?.[framesFile];
            if (!isBase64(encoded)) return false;
            try { frames = parseUnique(Buffer.from(encoded, "base64").toString("utf8")); } catch { return false; }
        }
        if (frames !== undefined && (!Array.isArray(frames) || !frames.every(f => f && Array.isArray(f.instances)
            && f.instances.every(i => i && Number.isInteger(i.id))))) return false;
        const requested = Array.isArray(frames) ? new Map(frames.map(f =>
            [f.frame_index, new Set(f.instances.map(i => i.id))])) : null;
        const seen = new Set();
        if (requested && requested.size !== m.frames.length) return false;
        for (const frame of m.frames) {
            if (seen.has(frame.frame_index) || frame.frame_index >= m.num_frames) return false;
            seen.add(frame.frame_index);
            const ids = requested?.get(frame.frame_index);
            if (requested && (!ids || ids.size !== frame.bodies.length)) return false;
            const bodyIds = new Set();
            for (const item of frame.bodies) {
                const box = item.box;
                if (item.id < -2147483648 || item.id > 2147483647 || bodyIds.has(item.id)
                    || (ids && !ids.has(item.id)) || item.focal_length <= 0
                    || box[0] < 0 || box[1] < 0 || box[0] > box[2] || box[1] > box[3]
                    || box[2] > m.width || box[3] > m.height) return false;
                bodyIds.add(item.id);
            }
        }
    }
    if (["vllm", "text-generation-webui"].includes(request.backend)
        && ["chat", "generate"].includes(request.operation)) {
        const choices = response.choices;
        const indices = choices.map(choice => choice.index);
        if (indices.some(index => index !== undefined)
            && (indices.some(index => !Number.isSafeInteger(index) || index < 0 || index >= choices.length)
                || new Set(indices).size !== choices.length)) return false;
        if (Number.isSafeInteger(body?.n) && body.n > 0 && choices.length !== body.n) return false;
        const usage = response.usage;
        if (usage && ["prompt_tokens", "completion_tokens", "total_tokens"].every(key => Number.isSafeInteger(usage[key]))
            && usage.total_tokens !== usage.prompt_tokens + usage.completion_tokens) return false;
    }
    if (request.backend === "vllm" && request.operation === "tokenize") {
        if (response.count !== response.tokens.length || (response.token_strs != null
            && response.token_strs.length !== response.tokens.length)
            || (body?.return_token_strs === true && !Array.isArray(response.token_strs))) return false;
    }
    if (request.backend === "vllm" && ["response-get", "response-cancel"].includes(request.operation)
        && (response.id !== body?.response_id
            || (request.operation === "response-cancel" && response.status !== "cancelled"))) return false;
    if (request.backend === "ollama" && request.operation === "usage") {
        const range = request.parameters?.usage_range || "7d";
        const scope = request.parameters?.usage_scope || "self";
        const grouped = request.parameters?.usage_group_by === "model";
        if (response.range !== range || response.scope !== scope
            || response.granularity !== (range === "24h" ? "hour" : "day")) return false;
        if (grouped && (response.group_by !== "model" || !Array.isArray(response.totals.groups)
            || !response.buckets.every(bucket => Array.isArray(bucket.groups)))) return false;
    }
    if (request.backend === "vllm" && request.operation === "server-action") {
        if (request.action === "info" && ((request.parameters?.server_info_format || "json") === "text")
            !== (typeof response.vllm_config === "string")) return false;
        if (request.action === "fault-tolerance-apply" && body?.request_id !== undefined
            && response.request_id !== body.request_id) return false;
        if (request.action === "set-weight-version" && body?.new_version !== undefined
            && response.new_version !== body.new_version) return false;
        if (request.action === "weight-checker") {
            if (body?.action === "checksum" && !valid(response.checksums, {
                type: "object", additionalProperties: { type: "string", pattern: "^[0-9a-fA-F]{64}(?![\\s\\S])" }
            }, rule)) return false;
            if (body?.action === "reset" && response.status !== "reset") return false;
            if (body?.action === "compare" && (typeof response.match !== "boolean" || !Array.isArray(response.mismatches)
                || !response.mismatches.every(value => typeof value === "string")
                || response.match !== (response.mismatches.length === 0))) return false;
        }
    }
    if (request.backend === "lm-studio" && request.operation === "model" && request.action === "download-status"
        && body?.job_id !== undefined && response.job_id !== body.job_id) return false;
    if (request.backend === "llama-cpp" && request.operation === "stream-lookup"
        && Array.isArray(body?.conversation_ids)) {
        const requested = new Set(body.conversation_ids);
        if (!Array.isArray(response) || response.some(session => !requested.has(session.conversation_id))) return false;
    }
    if (request.backend === "llama-cpp" && request.operation === "slot") {
        const slot = request.parameters || {};
        if (slot.slot_id !== undefined && response.id_slot !== slot.slot_id) return false;
        if (["save", "restore"].includes(request.action) && slot.slot_file !== undefined
            && response.filename !== slot.slot_file) return false;
    }
    if (["transcribe", "translate"].includes(request.operation))
        for (const field of ["segments", "words"])
            if (Array.isArray(response?.[field]) && response[field].some(item => item.end < item.start)) return false;
    let inputs = request.inputs;
    if (inputs === undefined && request.inputs_json) {
        try { inputs = parseUnique(request.inputs_json); } catch { return false; }
    }
    const indexed = (items, count, exact) => Array.isArray(items)
        && (!exact || items.length === count)
        && items.every(item => Number.isInteger(item.index) && item.index >= 0 && item.index < count)
        && new Set(items.map(item => item.index)).size === items.length;
    if (request.operation === "embeddings") {
        const count = Array.isArray(inputs) ? inputs.length
            : Array.isArray(body?.input) ? body.input.length
                : typeof request.prompt === "string" || typeof body?.input === "string" ? 1 : undefined;
        if ((request.backend === "ollama" && request.parameters?.http_path !== "/v1/embeddings")
            || (request.backend === "koboldcpp" && request.parameters?.http_path === "/api/embed")) {
            if (request.parameters?.http_path === "/api/embeddings")
                return Array.isArray(response.embedding) && response.embedding.length > 0
                    && response.embedding.every(Number.isFinite) && count === 1;
            const vectors = response.embeddings;
            return Array.isArray(vectors) && (count === undefined || vectors.length === count)
                && vectors.every(v => Array.isArray(v) && v.length > 0 && v.length === vectors[0].length);
        }
        if (request.backend === "llama-cpp" && ["/embedding", "/embeddings"].includes(request.parameters?.http_path)) {
            const records = Array.isArray(response) ? response : [response];
            return (count === undefined || records.length === count)
                && records.every(record => Array.isArray(record.embedding) && record.embedding.length > 0)
                && (records.every(record => Number.isInteger(record.index)) ? indexed(records, records.length, true) : records.length === 1);
        }
        const data = response.data;
        if (!Array.isArray(data)) return false;
        if (!indexed(data, count ?? data.length, true)) return false;
        const numeric = data.every(item => Array.isArray(item.embedding));
        if (numeric && !data.every(item => item.embedding.length === data[0].embedding.length)) return false;
    }
    if (request.operation === "batch-chat" && Array.isArray(body?.messages))
        return indexed(response.choices, body.messages.length, true);
    if (request.backend === "vllm" && request.operation === "pooling") {
        const count = Array.isArray(body?.input) && typeof body.input[0] !== "number" ? body.input.length : 1;
        return indexed(response.data, count, true);
    }
    if (request.backend === "vllm" && ["score", "generative-score"].includes(request.operation)) {
        let count = response.data.length;
        if (request.operation === "generative-score" && Array.isArray(body?.items)) count = body.items.length;
        if (request.operation === "score" && body?.queries !== undefined && body?.documents !== undefined) {
            const q = Array.isArray(body.queries) ? body.queries.length : 1;
            const d = Array.isArray(body.documents) ? body.documents.length : 1;
            count = Array.isArray(body.queries) && Array.isArray(body.documents) ? Math.min(q, d) : Math.max(q, d);
        }
        return indexed(response.data, count, true);
    }
    if (request.backend === "text-generation-webui" && request.operation === "moderations" && body?.input !== undefined) {
        const count = Array.isArray(body.input) ? body.input.length : 1;
        const results = response.results;
        if (results.length === count) return true;
        const stub = results[0];
        return count > 1 && results.length === 1 && stub.flagged === false
            && Object.values(stub.categories).every(value => value === false)
            && Object.values(stub.category_scores).every(value => value === 0);
    }
    if (request.operation === "systemone" && body?.questions && typeof body.questions === "object") {
        if (!Object.keys(body.questions).every(key => Object.hasOwn(response.answers, key))) return false;
        if (request.backend === "vllm" && Object.entries(body.questions).some(([key, question]) =>
            response.answers[key]?.type !== question.type || !Object.hasOwn(response.diagnostics, key))) return false;
        if (request.backend === "vllm") for (const [key, question] of Object.entries(body.questions)) {
            const answer = response.answers[key];
            const probabilities = answer.probabilities;
            if (question.type === "noul" && (Object.keys(probabilities).length !== 2
                || !Object.hasOwn(probabilities, "yes") || !Object.hasOwn(probabilities, "no"))) return false;
            if (question.type === "choice" && (Object.keys(probabilities).length !== Object.keys(question.criteria).length
                || Object.keys(question.criteria).some(option => !Object.hasOwn(probabilities, option))
                || !Object.hasOwn(question.criteria, answer.choice))) return false;
            if (question.type === "score" && (Object.keys(probabilities).length !== question.criteria.length
                || Object.keys(answer.legend).length !== question.criteria.length || question.criteria.some((label, index) =>
                    !Object.hasOwn(probabilities, String(index)) || !Object.hasOwn(answer.legend, String(index))
                    || typeof label === "string" && answer.legend[index] !== label))) return false;
        }
        if (request.backend === "vllm" && response.joint?.canvases?.some(canvas =>
            canvas.questions.length !== canvas.slots.length || canvas.questions.some(key => !Object.hasOwn(body.questions, key)))) return false;
        if (request.backend === "ollama" && body.model && response.model !== body.model) return false;
    }
    if (request.operation === "decision" && Array.isArray(body?.questions)
        && response.answers.length !== body.questions.length) return false;
    if (request.backend === "vllm" && request.operation === "decision" && Array.isArray(body?.questions)
        && response.answers.some((answer, index) => (answer.type !== undefined
            && answer.type !== body.questions[index]?.type) || (answer.name ?? null) !== (body.questions[index]?.name ?? null))) return false;
    if (request.backend === "vllm" && request.operation === "decision" && Array.isArray(body?.questions)) {
        for (const [index, question] of body.questions.entries()) {
            const answer = response.answers[index];
            if (question.type === "predicate") continue;
            const options = question.type === "choice" ? question.choices : question.levels;
            if (answer.probabilities.length !== options.length || answer.probabilities.some((item, option) =>
                question.type === "choice" ? item.value !== options[option].value
                    : item.value !== option || item.label !== options[option].label)) return false;
            if (question.type === "choice" && !options.some(option => option.value === answer.choice)) return false;
        }
    }
    if (request.operation === "rerank" && Array.isArray(body?.documents)) {
        const items = Array.isArray(response) ? response : response.results;
        return indexed(items, body.documents.length, false);
    }
    if (request.operation === "speech-batch") {
        const results = response.results;
        if (!Array.isArray(results) || !indexed(results, response.total, true)) return false;
        if (Array.isArray(body?.items) && results.length !== body.items.length) return false;
        if (results.some((item, index) => item.index !== index || (item.status === "success"
            && (!isBase64(item.audio_data) || !item.audio_data.length || !item.media_type.startsWith("audio/")
                || item.usage.total_tokens !== item.usage.input_tokens + item.usage.output_tokens
                || item.usage.input_token_details.text_tokens + item.usage.input_token_details.audio_tokens !== item.usage.input_tokens))))
            return false;
        return response.succeeded === results.filter(item => item.status === "success").length
            && response.failed === results.filter(item => item.status === "error").length
            && response.succeeded + response.failed === response.total;
    }
    return true;
}
module.exports = { valid, load, check, checkResult, checkStream };
if (require.main === module) {
    try {
        const input = parseUnique(fs.readFileSync(0, "utf8"));
        const response = process.argv[2] === "--response";
        let accepted;
        if (process.argv[2] === "--stream") {
            if (!isBase64(input.data_base64))
                throw new Error("Invalid base64");
            accepted = checkStream(input.request, Buffer.from(input.data_base64, "base64"));
            if (accepted === null) throw new Error("No stream contract");
        } else if (process.argv[2] === "--result") {
            accepted = checkResult(input.request, input.response);
            if (accepted === null) throw new Error("No JSON response schema");
        } else if (response) {
            const [, , , backend, operation, action] = process.argv;
            const route = load("index.json").routes.find(r => r.backend === backend && r.operation === operation);
            const rule = responseRule(route, action);
            if (!rule) throw new Error("No JSON response schema");
            accepted = valid(input, rule, rule);
        } else {
            accepted = check(input);
        }
        process.exitCode = accepted ? 0 : 1;
    } catch {
        process.exitCode = 2;
    }
}
