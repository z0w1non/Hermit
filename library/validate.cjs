const fs = require("node:fs");
const path = require("node:path");
const directory = path.join(__dirname, "contracts");
const schemas = new Map();
const base64Pattern = "^(?:[A-Za-z0-9+/]{4})*(?:[A-Za-z0-9+/]{2}==|[A-Za-z0-9+/]{3}=)?(?![\\s\\S])";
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
// Match the local target boundary used by the HTTP adapters. Query values are
// checked for valid escapes but are not interpreted as path segments.
function safeLocalTarget(target) {
    if (typeof target !== "string" || !target.startsWith("/") || target.startsWith("//")
        || /[\\#\x00-\x20\x7f]/.test(target) || /%(?![0-9a-fA-F]{2})/.test(target)) return false;
    let decoded = target.split("?", 1)[0];
    for (let depth = 0; ; ++depth) {
        decoded = decoded.replace(/%([0-9a-fA-F]{2})/g, (_, hex) => String.fromCharCode(parseInt(hex, 16)));
        if (decoded.startsWith("//") || /[\\\x00-\x1f\x7f]/.test(decoded)
            || decoded.split("/").some(segment => segment === "." || segment === "..")) return false;
        if (!/%[0-9a-fA-F]{2}/.test(decoded)) return true;
        if (depth >= 7) return false;
    }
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
function validVideoBodyIntrinsics(value, frames) {
    const matrix = m => Array.isArray(m) && m.length === 3
        && m.every(row => Array.isArray(row) && row.length === 3 && row.every(Number.isFinite))
        && m[0][0] >= 1 && m[0][0] <= 1e7 && m[1][1] === m[0][0]
        && Math.abs(m[0][2]) <= 1e7 && Math.abs(m[1][2]) <= 1e7;
    const numericMatrix = m => Array.isArray(m) && m.length === 3
        && m.every(row => Array.isArray(row) && row.length === 3 && row.every(Number.isFinite));
    if (numericMatrix(value)) return matrix(value);
    if (!Array.isArray(value) && (value === null || typeof value !== "object")) return false;
    if (!Array.isArray(frames)) return true;
    if (!frames.length || frames.some(f => !f || !Number.isInteger(f.frame_index)
        || f.frame_index < 0 || f.frame_index >= 2048)) return false;
    if (Array.isArray(value)) return value.length > 0 && frames.every(f => matrix(value[f.frame_index]));
    return value !== null && typeof value === "object"
        && frames.every(f => Object.hasOwn(value, String(f.frame_index)) && matrix(value[f.frame_index]));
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
function wellFormedUnicode(value) {
    for (let i = 0; i < value.length; ++i) {
        const code = value.charCodeAt(i);
        if (code >= 0xd800 && code <= 0xdbff) {
            const low = value.charCodeAt(++i);
            if (!(low >= 0xdc00 && low <= 0xdfff)) return false;
        } else if (code >= 0xdc00 && code <= 0xdfff) return false;
    }
    return true;
}
// Match the DLL parser's depth and Unicode limits before recursive schema checks.
function validJsonDepth(value) {
    const ancestors = new Set();
    function visit(item, depth) {
        if (depth > 128) return false;
        if (typeof item === "string") return wellFormedUnicode(item);
        if (typeof item === "number") return Number.isFinite(item);
        if (item === null || typeof item === "boolean") return true;
        if (typeof item !== "object") return false;
        if (!Array.isArray(item) && Object.getPrototypeOf(item) !== Object.prototype && Object.getPrototypeOf(item) !== null) return false;
        if (Array.isArray(item)) {
            const keys = Object.keys(item);
            if (keys.length !== item.length || keys.some((key, index) => key !== String(index))) return false;
        }
        if (ancestors.has(item)) return false;
        ancestors.add(item);
        const ok = Object.entries(item).every(([key, child]) => wellFormedUnicode(key)
            && (child === undefined && !Array.isArray(item) || visit(child, depth + 1)));
        ancestors.delete(item);
        return ok;
    }
    return visit(value, 0);
}
// JSON.parse accepts duplicate object keys, while the DLL rejects them.
function parseUnique(text) {
    const value = JSON.parse(text);
    if (!validJsonDepth(value)) throw new Error("JSON nesting exceeds 128 levels");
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
// The DLL parses JSON files as UTF-8. Buffer.toString replaces malformed
// sequences, which could turn an invalid file into an accepted request.
function parseMediaJson(encoded) {
    if (!isBase64(encoded)) throw new Error("Invalid base64");
    const bytes = Buffer.from(encoded, "base64");
    if (!bytes.length || bytes.length > 32 * 1024 * 1024) throw new Error("Invalid JSON file size");
    return parseUnique(new TextDecoder("utf-8", { fatal: true }).decode(bytes));
}
function load(name) {
    if (!/^[a-z0-9-]+\.json$/.test(name)) throw new Error("Invalid contract name");
    if (!schemas.has(name)) schemas.set(name, JSON.parse(fs.readFileSync(path.join(directory, name), "utf8")));
    return schemas.get(name);
}
// Validate the JSON Schema keywords used by the generated contracts.
function equalJson(left, right) {
    if (left === right) return true;
    if (left === null || right === null || typeof left !== "object" || typeof right !== "object") return false;
    if (Array.isArray(left) !== Array.isArray(right)) return false;
    const keys = Object.keys(left);
    return keys.length === Object.keys(right).length
        && keys.every(key => Object.hasOwn(right, key) && equalJson(left[key], right[key]));
}

function valid(value, rule, document) {
    if (typeof rule === "boolean") return rule;
    if (rule.$ref) {
        const [file, fragment] = rule.$ref.split("#");
        const target = file ? load(file) : document;
        const resolved = (fragment || "").split("/").slice(1)
            .reduce((v, key) => v?.[key.replace(/~1/g, "/").replace(/~0/g, "~")], target);
        if (resolved === undefined) throw new Error("Invalid schema reference " + rule.$ref);
        if (!valid(value, resolved, target)) return false;
        // Draft 2020-12 applies sibling constraints alongside the reference.
        const { $ref, ...siblings } = rule;
        return valid(value, siblings, document);
    }
    if (Object.hasOwn(rule, "const") && !equalJson(value, rule.const)) return false;
    if (rule.enum && !rule.enum.some(item => equalJson(value, item))) return false;
    if (rule.allOf && !rule.allOf.every(r => valid(value, r, document))) return false;
    if (rule.anyOf && !rule.anyOf.some(r => valid(value, r, document))) return false;
    if (rule.oneOf && rule.oneOf.filter(r => valid(value, r, document)).length !== 1) return false;
    if (rule.not && valid(value, rule.not, document)) return false;
    if (Object.hasOwn(rule, "if")) {
        const branch = valid(value, rule.if, document) ? rule.then : rule.else;
        if (branch !== undefined && !valid(value, branch, document)) return false;
    }
    const object = value !== null && typeof value === "object" && !Array.isArray(value);
    const matchesType = type => type === "null" ? value === null : type === "object" ? object
        : type === "array" ? Array.isArray(value) : type === "integer" ? Number.isInteger(value) : typeof value === type;
    if (rule.type && !(Array.isArray(rule.type) ? rule.type.some(matchesType) : matchesType(rule.type))) return false;
    let stringLength = 0;
    if (typeof value === "string" && (rule.minLength || rule.maxLength !== undefined))
        for (const character of value) ++stringLength;
    // The equivalent linear check avoids regexp stack exhaustion on media payloads.
    if (typeof value === "string" && (stringLength < (rule.minLength || 0)
        || stringLength > (rule.maxLength ?? Infinity)
        || (rule.pattern && rule.pattern !== base64Pattern && !new RegExp(rule.pattern).test(value))
        || ((rule.contentEncoding === "base64" || rule.pattern === base64Pattern) && !isBase64(value)))) return false;
    if (typeof value === "number" && (!Number.isFinite(value)
        || value < (rule.minimum ?? -Infinity) || value > (rule.maximum ?? Infinity)
        || (rule.exclusiveMinimum !== undefined && value <= rule.exclusiveMinimum)
        || (rule.exclusiveMaximum !== undefined && value >= rule.exclusiveMaximum))) return false;
    if (Array.isArray(value) && (value.length < (rule.minItems || 0) || value.length > (rule.maxItems ?? Infinity)
        || (rule.prefixItems && !rule.prefixItems.every((r, i) => i >= value.length || valid(value[i], r, document)))
        || (rule.items === false && value.length > (rule.prefixItems || []).length)
        || (rule.items && !value.slice((rule.prefixItems || []).length).every(v => valid(v, rule.items, document))))) return false;
    if (object) {
        if (Object.keys(value).length < (rule.minProperties || 0) || Object.keys(value).length > (rule.maxProperties ?? Infinity)) return false;
        if (rule.required && rule.required.some(key => !Object.hasOwn(value, key))) return false;
        for (const [key, item] of Object.entries(value)) {
            if (Object.hasOwn(rule, "propertyNames") && !valid(key, rule.propertyNames, document)) return false;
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
    if (!validJsonDepth(request)) return false;
    if (!/^[a-z0-9-]+$/.test(request.backend)
        || !load("index.json").routes.some(route => route.backend === request.backend))
        return false;
    const schema = load(request.backend + ".json");
    if (!valid(request, schema, schema)) return false;
    const normalized = { ...request };
    for (const [encoded, field] of [["body_json", "body"], ["headers_json", "headers"],
        ["inputs_json", "inputs"], ["tokens_json", "tokens"]]) {
        if (!Object.hasOwn(request, encoded)) continue;
        delete normalized[encoded];
        if (request[encoded] === "" && field === "body") continue;
        if (request[encoded] === "" && field === "headers") { normalized.headers = {}; continue; }
        try {
            normalized[field] = parseUnique(request[encoded]);
        } catch {
            return false;
        }
    }
    if (!valid(normalized, schema, schema)) return false;
    if (["request", "stream", "websocket", "websocket-handshake"].includes(request.operation)
        && !safeLocalTarget(request.path)) return false;
    if (["request", "stream"].includes(request.operation)) {
        if (request.method !== undefined && !["GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"].includes(request.method)) return false;
        if (request.content_type !== undefined && /[\x00-\x1f\x7f]/.test(request.content_type)) return false;
        if (Object.hasOwn(request, "data_base64") && (typeof request.data_base64 !== "string"
            || !request.data_base64.length || !isBase64(request.data_base64)
            || Object.hasOwn(request, "body") || Object.hasOwn(request, "body_json"))) return false;
        if (normalized.body !== undefined && (normalized.body === null || typeof normalized.body !== "object")) return false;
    }
    if (normalized.headers) {
        const names = new Set();
        const reserved = new Set(["host", "content-length", "transfer-encoding", "connection", "content-type"]);
        if (request.api_key) {
            const nativeMessages = request.operation === "messages" && request.backend === "text-generation-webui";
            reserved.add(nativeMessages ? "x-api-key" : "authorization");
        }
        if (["websocket", "websocket-handshake"].includes(request.operation))
            for (const name of ["upgrade", "sec-websocket-key", "sec-websocket-version", "sec-websocket-accept",
                "sec-websocket-protocol", "sec-websocket-extensions"]) reserved.add(name);
        for (const [name, value] of Object.entries(normalized.headers)) {
            const lower = name.toLowerCase();
            if (!name.length || /[^!#$%&'*+\-.^_`|~0-9A-Za-z]/.test(name) || reserved.has(lower) || names.has(lower)
                || typeof value !== "string" || /[\x00-\x08\x0a-\x1f\x7f]/.test(value)) return false;
            names.add(lower);
        }
    }
    if (request.backend === "vllm" && ["token-generation", "batch-chat", "rerank", "pooling", "classify", "score",
        "generative-score", "cohere-embed", "cohere-chat", "cohere-chat-stream"].includes(request.operation)
        && request.model && normalized.body && Object.hasOwn(normalized.body, "model")
        && request.model !== normalized.body.model) return false;
    if (request.backend === "vllm" && request.operation === "messages" && normalized.body?.thinking?.type === "enabled"
        && normalized.body.kv_transfer_params?.do_remote_decode !== true
        && normalized.body.thinking.budget_tokens >= normalized.body.max_tokens) return false;
    if (request.backend === "ollama" && request.operation === "messages") {
        const hasCacheControl = value => value !== null && typeof value === "object"
            && (Object.hasOwn(value, "cache_control") || Object.values(value).some(hasCacheControl));
        if (!normalized.body || Object.hasOwn(normalized.body, "tool_choice") || Object.hasOwn(normalized.body, "metadata")
            || hasCacheControl(normalized.body)) return false;
    }
    if (request.operation === "detokenize"
        && (!Array.isArray(normalized.tokens) || !normalized.tokens.length || !normalized.tokens.every(
            token => Number.isInteger(token) && token >= 0 && token <= 2147483647))) return false;
    if (request.backend === "text-generation-webui" && request.operation === "chat-prompt") {
        for (const message of normalized.body.messages) {
            const content = message.content;
            if (content == null) {
                if (message.role !== "assistant" || !Array.isArray(message.tool_calls) || !message.tool_calls.length) return false;
            } else if (typeof content !== "string") {
                if (!Array.isArray(content) || !content.every(part => part && typeof part === "object"
                    && (part.type === "text" && typeof part.text === "string"
                        || part.type === "image_url" && typeof part.image_url?.url === "string"))) return false;
            }
        }
    }
    if (request.backend === "style-bert-vits2" && request.operation === "request") {
        const path = request.path.split("?")[0];
        const schemas = load("index.json").routes.find(route =>
            route.backend === request.backend && route.operation === "request").path_request_schemas;
        const schema = schemas?.[path.startsWith("/api/user_dict_word/") ? "/api/user_dict_word" : path];
        if (schema && normalized.body !== undefined && !valid(normalized.body, schema, schema)) return false;
        const method = request.method || "POST";
        const read = ["/api/version", "/api/models_info", "/api/user_dict"].includes(path);
        const dictionary = path === "/api/user_dict_word" || path.startsWith("/api/user_dict_word/");
        const wordId = path.slice("/api/user_dict_word/".length);
        const uuid = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/;
        const text = ["/api/g2p", "/api/normalize"].includes(path);
        const synthesis = ["/api/synthesis", "/api/multi_synthesis"].includes(path);
        if (read && (method !== "GET" || normalized.body !== undefined)) return false;
        if (text || synthesis || dictionary) {
            const create = path === "/api/user_dict_word";
            if (dictionary && !create && !uuid.test(wordId)) return false;
            if (dictionary ? (create ? method !== "POST" : !["PUT", "DELETE"].includes(method)) : method !== "POST")
                return false;
            const body = normalized.body;
            if (dictionary && method === "DELETE") {
                if (body !== undefined) return false;
            } else {
                const object = value => value !== null && typeof value === "object" && !Array.isArray(value);
                const synthesisValid = (line, silence) => object(line)
                    && ["model", "modelFile", "text"].every(key => typeof line[key] === "string")
                    && Array.isArray(line.moraToneList) && line.moraToneList.every(mora => object(mora)
                        && typeof mora.mora === "string" && [0, 1].includes(mora.tone))
                    && ["style", "assistText"].every(key => line[key] === undefined || typeof line[key] === "string")
                    && (line.speaker === undefined || line.speaker === null || typeof line.speaker === "string")
                    && ["styleWeight", "assistTextWeight", "speed", "noise", "noisew", "sdpRatio",
                        "silenceAfter", "pitchScale", "intonationScale"].every(key => line[key] === undefined || Number.isFinite(line[key]))
                    && (line.speed === undefined || line.speed > 0)
                    && (!silence || line.silenceAfter === undefined || line.silenceAfter >= 0)
                    && (line.language === undefined || ["JP", "EN", "ZH"].includes(line.language));
                if (text && (!object(body) || typeof body.text !== "string")) return false;
                if (synthesis && (path === "/api/synthesis" ? !synthesisValid(body, false)
                    : !object(body) || !Array.isArray(body.lines) || !body.lines.length
                        || !body.lines.every((line, index) => synthesisValid(line, index + 1 < body.lines.length)))) return false;
                if (dictionary && (!object(body) || typeof body.surface !== "string" || typeof body.pronunciation !== "string"
                    || !Number.isSafeInteger(body.accent_type) || body.accent_type < 0 || body.accent_type > 2147483647
                    || body.priority !== undefined && (!Number.isInteger(body.priority) || body.priority < 0 || body.priority > 10)))
                    return false;
            }
        }
    }
    if (Object.hasOwn(request, "filename") && request.operation !== "transcribe") return false;
    if (Object.hasOwn(request, "data_base64") && !["request", "stream", "transcribe", "create-blob"].includes(request.operation)
        && !(request.operation === "tts" && request.backend === "llama-cpp")) return false;
    const parameters = request.parameters || {};
    if ((Object.hasOwn(parameters, "query") && request.operation !== "web-search")
        || (Object.hasOwn(parameters, "url") && request.operation !== "web-fetch")
        || (Object.hasOwn(parameters, "web_target") && (request.backend !== "ollama"
            || !["web-search", "web-fetch"].includes(request.operation)))
        || (Object.hasOwn(parameters, "max_results") && (request.backend !== "ollama" || request.operation !== "web-search"))) return false;
    for (const [field, operations] of [["digest", ["blob-check", "create-blob"]], ["account_key", ["disconnect"]],
        ["usage_range", ["usage"]], ["usage_scope", ["usage"]], ["usage_group_by", ["usage"]]])
        if (Object.hasOwn(parameters, field) && (request.backend !== "ollama" || !operations.includes(request.operation))) return false;
    if (request.backend === "ollama" && request.operation === "disconnect"
        && (/[\x00-\x1f\x7f\\]/.test(parameters.account_key)
            || parameters.account_key.split("/").some(part => part === "." || part === ".."))) return false;
    if (request.backend === "vllm" && request.operation === "openpi-session") {
        const requests = normalized.body?.requests;
        if (!Array.isArray(requests) || !requests.length) return false;
        const validValue = value => {
            if (Array.isArray(value)) return value.every(validValue);
            if (!value || typeof value !== "object") return true;
            if (value.__ndarray__ !== true) return Object.values(value).every(validValue);
            if (typeof value.dtype !== "string" || !Array.isArray(value.shape) || !isBase64(value.data_base64)) return false;
            const dtype = /^([<>=|]?)([biuf])(\d+)$/.exec(value.dtype);
            if (!dtype) return false;
            const size = Number(dtype[3]);
            if (!(dtype[2] === "b" ? size === 1 : dtype[2] === "f" ? [2, 4, 8].includes(size) : [1, 2, 4, 8].includes(size))
                || dtype[1] === "|" && size !== 1) return false;
            let bytes = size;
            for (const dimension of value.shape) {
                if (!Number.isSafeInteger(dimension) || dimension < 0 || !Number.isSafeInteger(bytes *= dimension)) return false;
            }
            if (bytes > 64 * 1024 * 1024) return false;
            const decoded = Buffer.from(value.data_base64, "base64");
            return decoded.length === bytes && decoded.toString("base64") === value.data_base64;
        };
        for (const entry of requests) {
            if (!entry || typeof entry !== "object" || Array.isArray(entry)) return false;
            const endpoint = Object.hasOwn(entry, "endpoint") ? entry.endpoint : "infer";
            if (!["infer", "reset"].includes(endpoint) || !validValue(entry)) return false;
            if (endpoint === "infer" && entry.sampling_params?.n !== undefined
                && (!Number.isSafeInteger(entry.sampling_params.n) || entry.sampling_params.n < 1)) return false;
        }
    }
    if (request.backend === "vllm" && request.operation === "speech-stream") {
        const config = normalized.body ?? {};
        if (typeof request.prompt !== "string" || !request.prompt || !config || typeof config !== "object" || Array.isArray(config)
            || ["type", "input", "stream", "stream_format"].some(key => Object.hasOwn(config, key))
            || (config.response_format !== undefined && !["wav", "pcm"].includes(config.response_format))
            || (config.split_granularity !== undefined && typeof config.split_granularity !== "string")
            || (config.text_input_mode !== undefined && !["buffered", "commitment"].includes(config.text_input_mode))
            || (config.stream_audio !== undefined && typeof config.stream_audio !== "boolean")) return false;
    }
    if (request.backend === "vllm" && request.operation === "duplex") {
        const count = parameters.response_count ?? 1;
        if (!Number.isSafeInteger(count) || count < 1 || count > 2147483647) return false;
        if (parameters.resume_mode === true) {
            if (!parameters.resume_session_id || !parameters.resume_token || request.messages?.length
                || normalized.body !== undefined) return false;
        } else {
            if (!request.model || !normalized.body || typeof normalized.body !== "object" || Array.isArray(normalized.body)
                || !Array.isArray(request.messages) || !request.messages.length) return false;
            for (const message of request.messages) {
                let event;
                try { event = parseUnique(message.text); } catch { return false; }
                if (!event || typeof event !== "object" || Array.isArray(event) || typeof event.type !== "string" || !event.type
                    || ["session.created", "session.closed", "session.close", "session.resume"].includes(event.type)) return false;
            }
        }
    }
    if (request.backend === "style-bert-vits2" && request.operation === "synthesize") {
        for (const id of [parameters.model_id, parameters.speaker_id])
            if (id !== undefined && (!Number.isInteger(id) || id < 0 || id > 2147483647)) return false;
        if (parameters.language !== undefined && !["", "JP", "EN", "ZH"].includes(parameters.language)) return false;
        if (parameters.split_interval !== undefined &&
            (!Number.isFinite(parameters.split_interval) || parameters.split_interval < 0)) return false;
    }
    if (request.backend === "style-bert-vits2"
        && ["synthesize", "audio-get", "sb-models", "sb-refresh", "sb-status", "phonemes"].includes(request.operation)
        && ["body", "body_json", "data_base64"].some(name => Object.hasOwn(request, name))) return false;
    if (request.operation === "translate" && ["ollama", "vllm"].includes(request.backend)
        && (typeof parameters.audio !== "string" || !Object.hasOwn(request.media || {}, parameters.audio))) return false;
    if (["transcribe", "translate"].includes(request.operation)
        && ["vllm", "text-generation-webui", "ollama", "koboldcpp"].includes(request.backend)) {
        const body = normalized.body;
        if (body !== undefined) {
            if (!body || typeof body !== "object" || Array.isArray(body)
                || Object.hasOwn(body, "file") || Object.hasOwn(body, "model")
                || Object.hasOwn(body, "timestamp_granularities") && Object.hasOwn(body, "timestamp_granularities[]")) return false;
            for (const [key, value] of Object.entries(body)) {
                if (!key || /[^A-Za-z0-9_\[\]-]/.test(key)) return false;
                if (key === "timestamp_granularities" && Array.isArray(value) && !value.every(v => typeof v === "string")) return false;
            }
        }
        if (request.backend === "ollama" && body) {
            if (Object.hasOwn(body, "timestamp_granularities") || (body.stream !== undefined && typeof body.stream !== "boolean")
                || (body.stream !== true && body.response_format !== undefined && !["json", "text", "verbose_json"].includes(body.response_format))) return false;
        }
        if (request.backend === "koboldcpp" && body !== undefined) {
            if (Object.entries(body).some(([key, value]) => !( ["language", "langcode", "prompt"].includes(key)
                && typeof value === "string" || key === "suppress_non_speech" && typeof value === "boolean" ))) return false;
        }
        if (request.backend === "koboldcpp" && !/\.(wav|mp3|flac)$/i.test(request.filename || "input.wav")) return false;
    }
    if (request.backend === "llama-cpp" && request.operation === "transcribe"
        && (typeof request.content_type !== "string" || !/^multipart\/form-data\s*;/i.test(request.content_type)
            || !/boundary=[^;\s]+/i.test(request.content_type))) return false;
    if (request.operation === "embeddings") {
        const backend = request.backend;
        const defaults = { ollama: "/api/embed", koboldcpp: "/api/embed" };
        const route = parameters.http_path || defaults[backend] || "/v1/embeddings";
        const scalar = ["/api/v0/embeddings", "/api/embeddings", "/embedding", "/api/extra/embeddings"].includes(route);
        const inputField = route === "/embedding" ? "content" : route === "/api/embeddings" ? "prompt" : "input";
        const options = normalized.body;
        if (backend !== "text-generation-webui" && !request.model) return false;
        if (backend === "text-generation-webui" && !(request.prompt || normalized.inputs?.length)) return false;
        if (scalar && normalized.inputs?.length > 1) return false;
        if (options !== undefined) {
            if (!options || typeof options !== "object" || Array.isArray(options) || Object.hasOwn(options, "model")) return false;
            if (["input", "content", ...(route === "/api/embeddings" ? ["prompt"] : [])]
                .some(key => key !== inputField && Object.hasOwn(options, key))) return false;
            if (route === "/api/v0/embeddings" && Object.hasOwn(options, "encoding_format")) return false;
            if (Object.hasOwn(options, inputField)) {
                const overrideAllowed = route === "/embedding" || route === "/embeddings"
                    || backend === "ollama" && route === "/api/embed"
                    || ["ollama", "koboldcpp", "vllm", "llama-cpp"].includes(backend) && route === "/v1/embeddings";
                if (request.prompt || normalized.inputs?.length || !overrideAllowed) return false;
                const input = options[inputField];
                const part = item => item && typeof item === "object" && typeof item.type === "string";
                const message = item => item && typeof item === "object" && typeof item.role === "string"
                    && (typeof item.content === "string" || Array.isArray(item.content) && item.content.length && item.content.every(part));
                const multimodal = item => item && Array.isArray(item.content) && item.content.length && item.content.every(part);
                const ollamaItem = item => typeof item === "string" || item && typeof item === "object"
                    && !Array.isArray(item) && Object.keys(item).length > 0 && Object.entries(item)
                        .every(([key, value]) => ["text", "image", "audio"].includes(key) && typeof value === "string");
                const validInput = backend === "llama-cpp" && route === "/embedding" ? true
                    : backend === "ollama" && route === "/api/embed"
                    ? typeof input === "string" || Array.isArray(input) && input.length && input.every(ollamaItem)
                    : Array.isArray(input) && input.length && (input.every(multimodal)
                        || backend === "vllm" && input.every(message));
                if (!validInput) return false;
            }
        }
        if (["/api/embeddings", "/api/extra/embeddings"].includes(route)
            && !(request.prompt || normalized.inputs?.[0])) return false;
    }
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
    if (request.backend === "vllm" && ["transcribe", "translate"].includes(request.operation)) {
        const body = normalized.body;
        if (body && Object.hasOwn(body, "stream") && typeof body.stream !== "boolean") return false;
        if (body?.stream === true) {
            if (body.response_format !== undefined && !(body.response_format === "json"
                || request.operation === "transcribe" && body.response_format === "diarized_json")) return false;
            for (const key of ["stream_include_usage", "stream_continuous_usage_stats"])
                if (Object.hasOwn(body, key) && typeof body[key] !== "boolean") return false;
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
    if (request.backend === "llama-cpp" && request.operation === "rerank") {
        const path = request.path ?? "/reranking";
        if (!["/reranking", "/rerank", "/v1/rerank", "/v1/reranking"].includes(path)) return false;
    }
    if (request.backend === "vllm" && request.operation === "rerank") {
        if (!["/rerank", "/v1/rerank", "/v2/rerank"].includes(request.path ?? "/v1/rerank")) return false;
    }
    if (request.backend === "vllm" && ["render", "derender"].includes(request.operation)) {
        const body = normalized.body;
        if (!body || typeof body !== "object" || Array.isArray(body)
            || (body.stream !== undefined && body.stream !== false)) return false;
        const ids = value => Array.isArray(value) && value.every(id => Number.isInteger(id) && id >= 0);
        if (request.operation === "render") {
            const path = request.path ?? "/v1/chat/completions/render";
            if (body.model !== undefined && typeof body.model !== "string") return false;
            if (path === "/v1/completions/render") {
                const p = body.prompt;
                if (typeof p !== "string" && (!Array.isArray(p) || !p.length
                    || !p.every(item => typeof item === "string" || Number.isInteger(item) && item >= 0 || ids(item)))) return false;
            } else if (["/v1/chat/completions/render", "/v1/messages/render", "/cohere/v2/chat/render"].includes(path)) {
                if (!Array.isArray(body.messages) || !body.messages.length
                    || !body.messages.every(message => message && typeof message.role === "string")) return false;
            } else if (path === "/v1/responses/render") {
                if (!(typeof body.input === "string" || Array.isArray(body.input)) || Object.hasOwn(body, "previous_response_id")) return false;
            } else return false;
        } else {
            const path = request.path ?? "/v1/completions/derender";
            const chat = path === "/v1/chat/completions/derender";
            if (!chat && path !== "/v1/completions/derender") return false;
            const responses = chat ? [body.generate_response] : body.generate_responses;
            if (!Array.isArray(responses) || !responses.length || !responses.every(response => {
                if (!response || typeof response !== "object" || Array.isArray(response)
                    || response.output_mode !== undefined && response.output_mode !== "tokens") return false;
                const choices = Object.hasOwn(response, "choices") ? response.choices : response.outputs;
                return Array.isArray(choices) && choices.length && choices.every(choice => choice && ids(choice.token_ids));
            })) return false;
            const nonnegative = n => Number.isInteger(n) && n >= 0;
            if (body.prompt_tokens !== undefined && (chat ? !nonnegative(body.prompt_tokens)
                : !Array.isArray(body.prompt_tokens) || body.prompt_tokens.length !== responses.length
                    || !body.prompt_tokens.every(nonnegative))) return false;
            if (body.prompt_token_ids !== undefined && (chat ? !ids(body.prompt_token_ids)
                : !Array.isArray(body.prompt_token_ids) || body.prompt_token_ids.length !== responses.length
                    || !body.prompt_token_ids.every(value => value === null || ids(value)))) return false;
            const context = chat ? body.chat_request : body.completion_request;
            if (context !== undefined && (!context || typeof context !== "object" || Array.isArray(context))) return false;
        }
    }
    if (request.backend === "vllm" && request.operation === "batch-chat") {
        const body = normalized.body;
        if (!body || typeof body !== "object" || Array.isArray(body)
            || !(request.model || body.model)
            || !Array.isArray(body.messages) || !body.messages.length
            || body.messages.some(conversation => !Array.isArray(conversation) || !conversation.length
                || conversation.some(message => !message || typeof message.role !== "string"
                    || !(typeof message.content === "string" || Array.isArray(message.content))))
            || (body.stream !== undefined && body.stream !== false)
            || (body.use_beam_search !== undefined && body.use_beam_search !== false)
            || Object.hasOwn(body, "tools") || (body.n !== undefined && body.n !== 1)) return false;
    }
    if (request.backend === "vllm" && request.operation === "video-bodies") {
        const b = normalized.body || {};
        if ((b.frames !== undefined && parameters.frames !== undefined)
            || (b.intrinsics !== undefined && parameters.intrinsics !== undefined)
            || (b.frames === undefined && parameters.frames === undefined)) return false;
        let videoFrames = b.frames;
        if (videoFrames === undefined && typeof parameters.frames === "string" && request.media?.[parameters.frames] !== undefined) {
            const encoded = request.media[parameters.frames];
            if (!isBase64(encoded)) return false;
            try { videoFrames = parseMediaJson(encoded); } catch { return false; }
            if (!Array.isArray(videoFrames) || !videoFrames.length || videoFrames.length > 2048
                || videoFrames.some(f => !f || !Number.isInteger(f.frame_index) || f.frame_index < 0
                    || f.frame_index >= 2048 || !Array.isArray(f.instances))) return false;
        }
        let intrinsics = b.intrinsics;
        if (intrinsics === undefined && typeof parameters.intrinsics === "string"
            && request.media?.[parameters.intrinsics] !== undefined) {
            const encoded = request.media[parameters.intrinsics];
            if (!isBase64(encoded)) return false;
            try { intrinsics = parseMediaJson(encoded); } catch { return false; }
        }
        if (intrinsics !== undefined && !validVideoBodyIntrinsics(intrinsics, videoFrames)) return false;
        if (videoFrames !== undefined) {
            const frames = new Set();
            let count = 0;
            for (const frame of videoFrames) {
                if (frames.has(frame.frame_index)) return false;
                frames.add(frame.frame_index);
                const ids = new Set();
                for (const item of frame.instances) {
                    if (!item || !Number.isInteger(item.id) || item.id < -2147483648 || item.id > 2147483647
                        || !Array.isArray(item.box) || item.box.length !== 4 || !item.box.every(Number.isFinite)) return false;
                    if (item.mask !== undefined && (!item.mask || !Array.isArray(item.mask.size)
                        || item.mask.size.length !== 2 || !item.mask.size.every(n => Number.isSafeInteger(n) && n >= 0)
                        || !Array.isArray(item.mask.counts) || !item.mask.counts.every(n => Number.isSafeInteger(n) && n >= 0)
                        || item.mask.counts.reduce((sum, n) => sum + BigInt(n), 0n) > 18446744073709551615n)) return false;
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
    const synthesisParameters = ["target", "model_id", "speaker_id", "speaker_name", "language", "assist_text",
        "assist_text_weight", "style", "style_weight", "sdp_ratio", "noise", "noisew", "length",
        "auto_split", "split_interval", "reference_audio_path"];
    if (synthesisParameters.some(name => Object.hasOwn(parameters, name))
        && (request.backend !== "style-bert-vits2" || request.operation !== "synthesize")) return false;
    if (Object.hasOwn(parameters, "audio_path")
        && (request.backend !== "style-bert-vits2" || request.operation !== "audio-get")) return false;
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
    for (const field of ["image", "mask", "audio", "video", "upload", "frames", "intrinsics", "events_file", "controls_file"]) {
        if (field === "audio" && request.operation === "transcribe") continue;
        if (Object.hasOwn(parameters, field) && !Object.hasOwn(media, parameters[field])) return false;
    }
    if (parameters.images?.some(name => !Object.hasOwn(media, name))) return false;
    if (request.backend === "vllm" && ["video-stream", "video-stream-output"].includes(request.operation)) {
        const input = request.operation === "video-stream";
        const file = input ? parameters.events_file : parameters.controls_file;
        if (input && !file) return false;
        let events = [];
        if (file !== undefined) {
            try { events = parseMediaJson(media[file]); } catch { return false; }
            if (!Array.isArray(events)) return false;
        }
        if (input) {
            let frames = 0, queries = 0;
            for (const event of events) {
                if (!event || typeof event !== "object" || Array.isArray(event)) return false;
                if (event.type === "video.frame" || event.type === "audio.chunk") {
                    if (!event.data || !isBase64(event.data)) return false;
                    if (event.type === "video.frame") ++frames;
                } else if (event.type === "video.query") {
                    if (!frames || typeof event.text !== "string" || !event.text) return false;
                    ++queries;
                } else return false;
            }
            if (!frames || !queries) return false;
            const config = normalized.body || {};
            if (typeof config !== "object" || Array.isArray(config) || Object.hasOwn(config, "type")
                || ["model", "system_prompt"].some(key => config[key] != null && typeof config[key] !== "string")
                || (config.modalities !== undefined && (!Array.isArray(config.modalities) || !config.modalities.length
                    || config.modalities.some(value => !["text", "audio"].includes(value))))
                || (config.num_frames !== undefined && (!Number.isInteger(config.num_frames) || config.num_frames < 1 || config.num_frames > 128))
                || (config.max_frames !== undefined && (!Number.isInteger(config.max_frames) || config.max_frames < 1 || config.max_frames > 256))
                || (config.use_audio_in_video !== undefined && typeof config.use_audio_in_video !== "boolean")
                || (config.enable_frame_filter !== undefined && typeof config.enable_frame_filter !== "boolean")
                || (config.frame_filter_threshold !== undefined && (!Number.isFinite(config.frame_filter_threshold)
                    || config.frame_filter_threshold < 0 || config.frame_filter_threshold > 1))
                || (config.sampling_params_list != null && (!Array.isArray(config.sampling_params_list)
                    || config.sampling_params_list.some(value => !value || typeof value !== "object" || Array.isArray(value))))) return false;
        } else {
            let at = 0, position = 0, stopped = false, playback = false;
            for (const item of events) {
                if (!item || !Number.isFinite(item.at) || item.at < at || stopped || !item.event
                    || typeof item.event !== "object" || Array.isArray(item.event)) return false;
                const event = item.event;
                at = item.at;
                if (event.type === "session.playback") {
                    if (!Number.isFinite(event.position_seconds) || event.position_seconds < position) return false;
                    position = event.position_seconds;
                    playback = true;
                } else if (event.type === "session.interaction") {
                    const interaction = event.interaction;
                    if (!interaction || !interaction.event || typeof interaction.event !== "object" || Array.isArray(interaction.event)
                        || (interaction.event_id !== undefined && typeof interaction.event_id !== "string")
                        || (interaction.transition_chunks !== undefined && (!Number.isInteger(interaction.transition_chunks)
                            || interaction.transition_chunks < 0))) return false;
                } else if (event.type === "session.ping" || event.type === "session.stop") {
                    if (Object.keys(event).length !== 1) return false;
                    stopped = event.type === "session.stop";
                } else return false;
            }
            const start = normalized.body;
            if (!start || typeof start.prompt !== "string" || !start.prompt || Object.hasOwn(start, "type")
                || (start.model !== undefined && (typeof start.model !== "string" || !start.model))
                || (start.format !== undefined && start.format !== "m4s")
                || (start.streaming_pacing !== undefined && (!start.streaming_pacing
                    || typeof start.streaming_pacing !== "object" || Array.isArray(start.streaming_pacing)
                    || (start.streaming_pacing.enabled !== undefined && typeof start.streaming_pacing.enabled !== "boolean")
                    || (start.streaming_pacing.enabled && !playback)))) return false;
        }
    }
    if (parameters.uploads?.some(upload => !upload.includes("=") || !Object.hasOwn(media, upload.slice(upload.indexOf("=") + 1))))
        return false;
    if (request.operation === "generate" || request.operation === "responses") {
        const body = normalized.body;
        if (body !== undefined && (!body || typeof body !== "object" || Array.isArray(body))) return false;
        for (const [field, key] of [["model", "model"], ["prompt", request.operation === "generate" ? "prompt" : "input"]]) {
            if (request[field] && body && Object.hasOwn(body, key) && body[key] !== request[field]) return false;
        }
        if (request.operation === "responses") {
            const model = request.model || body?.model;
            const input = request.prompt || body?.input;
            if (typeof model !== "string" || !model || !(typeof input === "string" || Array.isArray(input))) return false;
        }
    }
    const nativeOllamaChat = request.operation === "chat" && (request.backend === "ollama"
        || request.backend === "koboldcpp" && parameters.http_path === "/api/chat");
    const openAiChat = request.operation === "chat" && (["vllm", "text-generation-webui", "llama-cpp"].includes(request.backend)
        || request.backend === "koboldcpp" && !parameters.http_path
        || request.backend === "lm-studio" && ["/v1/chat/completions", "/api/v0/chat/completions"].includes(parameters.http_path));
    if (openAiChat) {
        const body = normalized.body;
        if (request.prompt || !body || !Array.isArray(body.messages)
            || request.model && Object.hasOwn(body, "model") && request.model !== body.model) return false;
    }
    if (request.backend === "lm-studio" && request.operation === "chat"
        && [undefined, "/api/v1/chat"].includes(parameters.http_path)) {
        const body = normalized.body;
        if (request.prompt || request.model && request.model !== body?.model) return false;
    }
    const nativeOllamaGenerate = request.operation === "generate" && (request.backend === "ollama"
        || request.backend === "koboldcpp" && parameters.http_path === "/api/generate");
    if (nativeOllamaChat || nativeOllamaGenerate) {
        const body = normalized.body || {};
        if (typeof body !== "object" || Array.isArray(body)) return false;
        const model = nativeOllamaGenerate ? request.model || body.model : body.model;
        if (typeof model !== "string" || !model || (body.stream !== undefined && typeof body.stream !== "boolean")) return false;
        if (nativeOllamaGenerate && body.prompt !== undefined && typeof body.prompt !== "string") return false;
        if (nativeOllamaChat) {
            if (request.prompt || request.model && request.model !== body.model || !Array.isArray(body.messages)
                || !body.messages.length || !body.messages.every(message => message && typeof message === "object"
                    && !Array.isArray(message) && typeof message.role === "string"
                    && (message.content === undefined || typeof message.content === "string")
                    && (message.tool_calls === undefined || Array.isArray(message.tool_calls)
                        && message.tool_calls.every(call => call?.function && typeof call.function.name === "string"
                            && call.function.arguments && typeof call.function.arguments === "object"
                            && !Array.isArray(call.function.arguments))))) return false;
            if (body.tools !== undefined && (!Array.isArray(body.tools) || !body.tools.every(tool => tool?.type === "function"
                && typeof tool.function?.name === "string" && tool.function.parameters
                && typeof tool.function.parameters === "object" && !Array.isArray(tool.function.parameters)))) return false;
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
    if (["websocket", "websocket-handshake"].includes(request.operation)) {
        if (request.method !== undefined && request.method !== "GET"
            || ["body", "body_json", "data_base64", "content_type"].some(key => Object.hasOwn(request, key))) return false;
        if (request.operation === "websocket-handshake" && (Object.hasOwn(request, "messages")
            || Object.hasOwn(request, "receive_count"))) return false;
        for (const message of request.messages || []) {
            if (Object.hasOwn(message, "binary_base64")) {
                if (request.backend === "stable-diffusion-webui" || !isBase64(message.binary_base64)) return false;
            } else {
                try {
                    const event = parseUnique(message.text);
                    if (!event || typeof event !== "object" || Array.isArray(event)) return false;
                } catch { return false; }
            }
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
function getResponseSchema(request) {
    if (!request || typeof request.backend !== "string" || typeof request.operation !== "string") return null;
    const route = load("index.json").routes.find(r => r.backend === request.backend && r.operation === request.operation);
    const editorPath = request.backend === "style-bert-vits2" && request.operation === "request"
        && typeof request.path === "string" ? request.path.split("?")[0] : undefined;
    const wordPrefix = "/api/user_dict_word/";
    const wordId = editorPath?.startsWith(wordPrefix) ? editorPath.slice(wordPrefix.length) : undefined;
    const rule = responseRule(route, request.action, wordId ? "/api/user_dict_word" : editorPath ?? request.parameters?.http_path);
    return rule ? { rule, editorPath, wordId } : null;
}
function validUtcTimestamp(value) {
    if (typeof value !== "string") return false;
    const match = /^(\d{4})-(\d{2})-(\d{2})T(\d{2}):(\d{2}):(\d{2})(?:\.\d+)?Z(?![\s\S])/.exec(value);
    if (!match) return false;
    const [, y, m, d, h, min, sec] = match.map(Number);
    const leap = y % 4 === 0 && (y % 100 !== 0 || y % 400 === 0);
    const days = [31, leap ? 29 : 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31];
    return m >= 1 && m <= 12 && d >= 1 && d <= days[m - 1] && h < 24 && min < 60 && sec < 60;
}
function compareUtcTimestamps(left, right) {
    const [a, b] = [left, right].map(value => {
        const [seconds, fraction = ""] = value.slice(0, -1).split(".");
        return { seconds, fraction };
    });
    if (a.seconds !== b.seconds) return a.seconds < b.seconds ? -1 : 1;
    const size = Math.max(a.fraction.length, b.fraction.length);
    const x = a.fraction.padEnd(size, "0"), y = b.fraction.padEnd(size, "0");
    return x === y ? 0 : x < y ? -1 : 1;
}
// Validate a complete captured stream. Callback chunks themselves may split UTF-8
// characters and event boundaries, so callers must concatenate bytes first.
function validOllamaMetrics(record) {
    const counters = ["total_duration", "load_duration", "prompt_eval_duration", "eval_duration",
        "prompt_eval_count", "prompt_eval_cached_count", "eval_count"];
    return counters.every(key => record[key] === undefined || Number.isSafeInteger(record[key]) && record[key] >= 0)
        && (record.done_reason === undefined || typeof record.done_reason === "string")
        && (record.thinking === undefined || typeof record.thinking === "string");
}
function checkAnthropicMessagesStream(bytes, allowOmittedStopFields, requiredToolName = null) {
    if (typeof bytes !== "string" && !Buffer.isBuffer(bytes)) return false;
    try {
        const buffer = Buffer.from(bytes);
        if (buffer.length > 128 * 1024 * 1024) return false;
        const text = new TextDecoder("utf-8", { fatal: true }).decode(buffer).replace(/\r\n/g, "\n");
        if (!text.endsWith("\n\n")) return false;
        const count = n => Number.isSafeInteger(n) && n >= 0;
        const string = v => typeof v === "string";
        const object = v => v !== null && typeof v === "object" && !Array.isArray(v);
        let started = false, delta = false, stopped = false, error = false, index = 0, block = null;
        let toolInput = null, toolBytes = 0, sawRequiredTool = false;
        for (const frame of text.slice(0, -2).split("\n\n")) {
            let name = "";
            const data = [];
            for (const line of frame.split("\n")) {
                if (line.startsWith("event:")) name = line.slice(6).replace(/^ /, "");
                if (line.startsWith("data:")) data.push(line.slice(5).replace(/^ /, ""));
            }
            if (!data.length) continue;
            const event = parseUnique(data.join("\n"));
            if (!object(event) || !string(event.type) || name && name !== event.type || stopped || error) return false;
            switch (event.type) {
            case "error":
                if (!object(event.error) || !string(event.error.type) || !string(event.error.message)) return false;
                error = true;
                break;
            case "ping":
                if (!started || delta) return false;
                break;
            case "message_start": {
                const m = event.message;
                if (started || !object(m) || !string(m.id) || !m.id || m.type !== "message" || m.role !== "assistant"
                    || !Array.isArray(m.content) || !string(m.model)
                    || (m.stop_reason !== null && !(allowOmittedStopFields && m.stop_reason === undefined))
                    || (m.stop_sequence !== null && !(allowOmittedStopFields && m.stop_sequence === undefined))
                    || !object(m.usage) || !count(m.usage.input_tokens) || !count(m.usage.output_tokens)) return false;
                started = true;
                break;
            }
            case "content_block_start": {
                const b = event.content_block;
                if (!started || delta || block || event.index !== index || !object(b)) return false;
                if (!(b.type === "text" && string(b.text) || b.type === "thinking" && string(b.thinking)
                    || b.type === "tool_use" && string(b.id) && b.id && string(b.name) && b.name && object(b.input))) return false;
                if (b.type === "tool_use" && b.name === requiredToolName) sawRequiredTool = true;
                block = b.type;
                toolInput = null;
                toolBytes = 0;
                break;
            }
            case "content_block_delta": {
                const d = event.delta;
                if (!started || !block || event.index !== index || !object(d)) return false;
                if (!(block === "text" && d.type === "text_delta" && string(d.text)
                    || block === "thinking" && d.type === "thinking_delta" && string(d.thinking)
                    || block === "thinking" && d.type === "signature_delta" && string(d.signature)
                    || block === "tool_use" && d.type === "input_json_delta" && string(d.partial_json))) return false;
                if (d.type === "input_json_delta") {
                    toolBytes += Buffer.byteLength(d.partial_json, "utf8");
                    if (toolBytes > 16 * 1024 * 1024) return false;
                    toolInput = (toolInput ?? "") + d.partial_json;
                }
                break;
            }
            case "content_block_stop":
                if (!block || event.index !== index) return false;
                if (toolInput !== null && !object(parseUnique(toolInput))) return false;
                block = null;
                ++index;
                break;
            case "message_delta": {
                const d = event.delta;
                if (!started || delta || block || !object(d) || !string(d.stop_reason)
                    || !(d.stop_sequence === null || string(d.stop_sequence) || allowOmittedStopFields && d.stop_sequence === undefined)
                    || !object(event.usage) || !count(event.usage.output_tokens)) return false;
                delta = true;
                break;
            }
            case "message_stop":
                if (!delta || block) return false;
                stopped = true;
                break;
            default: return false;
            }
        }
        return stopped && !error && (!requiredToolName || sawRequiredTool);
    } catch { return false; }
}
function checkStream(request, bytes) {
    if (!request || typeof request.backend !== "string" || typeof request.operation !== "string") return null;
    if (!validJsonDepth(request)) return false;
    const { backend, operation } = request;
    if (!load("index.json").routes.some(r => r.backend === backend && r.operation === operation)) return null;
    if (backend === "llama-cpp" && operation === "task-events") {
        if (typeof bytes !== "string" && !Buffer.isBuffer(bytes)) return false;
        try {
            const buffer = Buffer.from(bytes);
            if (buffer.length > 128 * 1024 * 1024) return false;
            const text = new TextDecoder("utf-8", { fatal: true }).decode(buffer).replace(/\r\n/g, "\n");
            const body = request.body ?? (request.body_json ? parseUnique(request.body_json) : null);
            if (!Array.isArray(body?.conversation_ids) || !body.conversation_ids.length
                || body.conversation_ids.some(id => typeof id !== "string" || !id || id.includes(","))
                || !text.endsWith("\n\n")) return false;
            const ids = new Set(body.conversation_ids.map(id => id.split("::")[0]));
            const uint = n => Number.isSafeInteger(n) && n >= 0;
            const task = t => t && typeof t === "object" && !Array.isArray(t) && uint(t.id) && t.id > 0
                && ids.has(t.conv_id) && typeof t.status === "string" && uint(t.offset);
            let snapshot = false;
            for (const frame of text.slice(0, -2).split("\n\n")) {
                const lines = frame.split("\n");
                if (lines.some(line => line && !line.startsWith(":") && !line.startsWith("data:"))) return false;
                const data = lines.filter(line => line.startsWith("data:"))
                    .map(line => line.slice(5).replace(/^ /, "")).join("\n");
                if (!data) continue;
                const event = parseUnique(data);
                if (!event || typeof event !== "object" || Array.isArray(event)) return false;
                if (event.event === "snapshot") {
                    if (snapshot || !Array.isArray(event.tasks) || !event.tasks.every(task)) return false;
                    snapshot = true;
                } else if (!snapshot || !ids.has(event.conv_id)) return false;
                else if (event.event === "task_output") {
                    if (!uint(event.id) || !event.id || !uint(event.offset)) return false;
                } else if (["task_started", "task_exited"].includes(event.event)) {
                    if (!task(event.task) || event.task.conv_id !== event.conv_id) return false;
                } else return false;
            }
            return snapshot;
        } catch { return false; }
    }
    if (backend === "llama-cpp" && operation === "stream" && request.path === "/tools") {
        try {
            if (typeof bytes !== "string" && !Buffer.isBuffer(bytes)) return false;
            const buffer = Buffer.from(bytes);
            if (buffer.length > 128 * 1024 * 1024) return false;
            const text = new TextDecoder("utf-8", { fatal: true }).decode(buffer).replace(/\r\n/g, "\n");
            if (!text.endsWith("\n\n")) return false;
            const frames = text.split("\n\n").filter(Boolean);
            let done = false;
            for (const frame of frames) {
                if (done) return false;
                const lines = frame.split("\n");
                const data = lines.filter(line => line.startsWith("data:"));
                if (lines.some(line => !line.startsWith("data:") && !line.startsWith(":") && line !== "")) return false;
                if (!data.length) continue;
                const event = parseUnique(data.map(line => line.slice(5).replace(/^ /, "")).join("\n"));
                if (!event || typeof event !== "object" || Array.isArray(event)) return false;
                if (event.done === true) {
                    if (event.error !== undefined && typeof event.error !== "string") return false;
                    done = true;
                } else if (typeof event.chunk !== "string" || Object.hasOwn(event, "done") || Object.hasOwn(event, "error")) return false;
            }
            return done;
        } catch { return false; }
    }
    if (backend === "vllm" && operation === "video-stream-output") {
        if (typeof bytes !== "string" && !Buffer.isBuffer(bytes)) return false;
        try {
            const buffer = Buffer.from(bytes);
            if (buffer.length > 128 * 1024 * 1024) return false;
            const text = new TextDecoder("utf-8", { fatal: true }).decode(buffer).replace(/\r\n/g, "\n");
            if (!text.endsWith("\n")) return false;
            const events = text.slice(0, -1).split("\n").map(parseUnique);
            let id, pending, chunks = 0, done = false;
            for (const event of events) {
                if (!event || typeof event !== "object" || done) return false;
                if (pending !== undefined) {
                    if (Object.keys(event).length !== 1 || !isBase64(event.video_chunk_base64)
                        || Buffer.from(event.video_chunk_base64, "base64").length !== pending) return false;
                    pending = undefined;
                    continue;
                }
                if (event.type === "error" || typeof event.type !== "string") return false;
                if (event.type === "video.start") {
                    if (id !== undefined || event.format !== "m4s" || typeof event.request_id !== "string" || !event.request_id) return false;
                    id = event.request_id;
                }
                else if (event.type === "video.chunk_metadata") {
                    if (event.request_id !== id || !Number.isSafeInteger(event.byte_length) || event.byte_length < 0) return false;
                    pending = event.byte_length;
                    ++chunks;
                } else if (event.type === "session.done") {
                    if (event.request_id !== id || event.chunks !== chunks || typeof event.stopped !== "boolean") return false;
                    done = true;
                } else if (id === undefined) return false;
            }
            return done && pending === undefined;
        } catch { return false; }
    }
    if (backend === "vllm" && operation === "video-stream") {
        if (typeof bytes !== "string" && !Buffer.isBuffer(bytes)) return false;
        try {
            const buffer = Buffer.from(bytes);
            if (buffer.length > 128 * 1024 * 1024) return false;
            const text = new TextDecoder("utf-8", { fatal: true }).decode(buffer).replace(/\r\n/g, "\n");
            if (!text.endsWith("\n")) return false;
            const events = text.slice(0, -1).split("\n").map(parseUnique);
            let done = false;
            for (const event of events) {
                if (!event || typeof event.type !== "string" || done || event.type === "error") return false;
                if (event.type === "response.text.delta" && typeof event.delta !== "string") return false;
                if (event.type === "response.text.done" && typeof event.text !== "string") return false;
                if (event.type === "response.output_audio.delta" && (!isBase64(event.data) || !event.data || event.format !== "wav")) return false;
                if (event.type === "video.frames.consumed" && (!Array.isArray(event.frame_ids)
                    || !Array.isArray(event.frames) || !(event.latest_pts_ms === null || Number.isFinite(event.latest_pts_ms)))) return false;
                if (event.type === "session.done") done = true;
            }
            return done;
        } catch { return false; }
    }
    if (backend === "vllm" && operation === "openpi-session") {
        if (typeof bytes !== "string" && !Buffer.isBuffer(bytes)) return false;
        try {
            const buffer = Buffer.from(bytes);
            if (buffer.length > 128 * 1024 * 1024) return false;
            const text = new TextDecoder("utf-8", { fatal: true }).decode(buffer).replace(/\r\n/g, "\n");
            if (!text.endsWith("\n")) return false;
            const events = text.slice(0, -1).split("\n").map(parseUnique);
            const body = request.body ?? (request.body_json ? parseUnique(request.body_json) : {});
            if (!Array.isArray(body.requests) || !body.requests.length || events.length !== body.requests.length + 1
                || events[0]?.type !== "policy_server_config") return false;
            const config = events[0].config;
            if (!config || typeof config !== "object" || Array.isArray(config)) return false;
            const positive = n => Number.isSafeInteger(n) && n > 0;
            for (const key of ["action_horizon", "max_action_horizon", "default_action_horizon", "action_dim"])
                if (Object.hasOwn(config, key) && !positive(config[key])) return false;
            if (Object.hasOwn(config, "action_space") && (typeof config.action_space !== "string" || !config.action_space)) return false;
            if (config.action_horizon && config.max_action_horizon && config.action_horizon > config.max_action_horizon) return false;
            if (config.action_keys && (!Array.isArray(config.action_keys) || !config.action_keys.length
                || !config.action_keys.every(k => typeof k === "string" && k) || new Set(config.action_keys).size !== config.action_keys.length)) return false;
            const ndarray = (value, n, dense, single) => {
                if (!value || value.__ndarray__ !== true || !Array.isArray(value.shape) || !value.shape.length
                    || !value.shape.every(positive) || typeof value.dtype !== "string" || !isBase64(value.data_base64)) return false;
                const match = /^([<>=|]?)([biuf])(1|2|4|8)$/.exec(value.dtype);
                if (!match || (match[1] === "|" && match[3] !== "1") || (match[2] === "b" && match[3] !== "1")
                    || (match[2] === "f" && match[3] === "1")) return false;
                const size = value.shape.reduce((a, b) => a * b, Number(match[3]));
                if (!Number.isSafeInteger(size) || size > 64 * 1024 * 1024 || Buffer.from(value.data_base64, "base64").length !== size) return false;
                const shape = value.shape;
                if (shape.length === 1) return dense && n === 1 && !config.action_horizon && !config.max_action_horizon
                    && !config.action_dim && !config.action_keys;
                if (shape.length !== 2 && shape.length !== 3 || n > 1 && (shape.length !== 3 || shape[0] !== n)) return false;
                const horizon = shape.at(-2), dim = shape.at(-1);
                return (!config.action_horizon || horizon === config.action_horizon)
                    && (!config.max_action_horizon || horizon <= config.max_action_horizon)
                    && (!config.action_dim || single && dim === config.action_dim);
            };
            for (let i = 0; i < body.requests.length; ++i) {
                const source = body.requests[i], event = events[i + 1], endpoint = source?.endpoint ?? "infer";
                if (!event || event.endpoint !== endpoint) return false;
                if (endpoint === "reset") { if (event.result?.status !== "reset successful") return false; continue; }
                if (endpoint !== "infer") return false;
                const n = source.sampling_params?.n ?? 1;
                if (!positive(n)) return false;
                const result = event.result;
                if (result?.__ndarray__ === true) {
                    if (config.action_keys || !ndarray(result, n, true, true)) return false;
                } else {
                    if (!result || typeof result !== "object" || Array.isArray(result)) return false;
                    const keys = Object.keys(result);
                    if (!keys.length || config.action_keys && (keys.length !== config.action_keys.length
                        || !config.action_keys.every(k => Object.hasOwn(result, k)))
                        || !config.action_keys && config.action_dim && keys.length > 1
                        || !keys.every(k => ndarray(result[k], n, false, keys.length === 1))) return false;
                    const leading = keys.map(k => JSON.stringify(result[k].shape.slice(0, -1)));
                    if (!leading.every(s => s === leading[0])) return false;
                }
            }
            return true;
        } catch { return false; }
    }
    if (backend === "vllm" && operation === "duplex") {
        if (typeof bytes !== "string" && !Buffer.isBuffer(bytes)) return false;
        try {
            const buffer = Buffer.from(bytes);
            if (buffer.length > 128 * 1024 * 1024) return false;
            const text = new TextDecoder("utf-8", { fatal: true }).decode(buffer).replace(/\r\n/g, "\n");
            if (!text.endsWith("\n")) return false;
            const events = text.slice(0, -1).split("\n").map(parseUnique);
            const resume = request.parameters?.resume_mode === true;
            const expected = request.parameters?.response_count ?? 1;
            if (!Number.isSafeInteger(expected) || expected < 1 || events.length < 3) return false;
            let sequence = resume ? request.parameters?.last_received_server_event_seq : undefined;
            let completed = 0, active = false, resumedInFlight = resume;
            for (const [index, event] of events.entries()) {
                if (!event || typeof event !== "object" || Array.isArray(event) || typeof event.type !== "string"
                    || ["error", "session.expired", "session.replaced", "session.resync_required"].includes(event.type)) return false;
                if (index === 0) {
                    if (event.type !== (resume ? "session.resumed" : "session.created")
                        || typeof event.session?.id !== "string" || !event.session.id
                        || (resume && (event.session.id !== request.parameters?.resume_session_id
                            || event.session_id !== request.parameters?.resume_session_id
                            || typeof event.resume_token !== "string" || !event.resume_token))
                        || (!resume && (!event.session.capabilities || typeof event.session.capabilities !== "object"))) return false;
                } else if (["session.created", "session.resumed"].includes(event.type)) return false;
                if (event.server_event_seq === undefined && ["session.created", "session.stats"].includes(event.type)) {
                    // These events can be unjournaled.
                } else {
                    if (!Number.isSafeInteger(event.server_event_seq) || event.server_event_seq < 0
                        || (sequence !== undefined && event.server_event_seq <= sequence)) return false;
                    sequence = event.server_event_seq;
                }
                if (event.type === "response.created") { if (active) return false; active = true; resumedInFlight = false; }
                if (["response.audio.delta", "response.output_audio.delta"].includes(event.type)) {
                    // vLLM-Omni realtime uses delta; video-stream variants use data.
                    const audio = event.type === "response.output_audio.delta" ? event.delta ?? event.data : event.delta ?? event.audio;
                    if ((!active && !resumedInFlight) || typeof audio !== "string" || !audio.length || !isBase64(audio)) return false;
                }
                if (event.type === "response.done") {
                      if ((!active && !resumedInFlight)
                          || !["completed", "cancelled", "incomplete"].includes(event.response?.status)) return false;
                    ++completed;
                    active = false;
                    resumedInFlight = false;
                }
                if (event.type === "session.closed" && active) return false;
                if (event.type === "session.closed" && (index !== events.length - 1 || completed < expected)) return false;
            }
            return events.at(-1).type === "session.closed" && completed >= expected && !active;
        } catch { return false; }
    }
    if (backend === "vllm" && operation === "token-generation") {
        if (typeof bytes !== "string" && !Buffer.isBuffer(bytes)) return false;
        try {
            const buffer = Buffer.from(bytes);
            if (buffer.length > 128 * 1024 * 1024) return false;
            const body = request.body ?? (request.body_json ? parseUnique(request.body_json) : {});
            if (body.stream !== true) return false;
            const mode = body.output_mode ?? "tokens";
            if (!["tokens", "text", "derender"].includes(mode)) return false;
            const text = new TextDecoder("utf-8", { fatal: true }).decode(buffer).replace(/\r\n/g, "\n");
            if (!text.endsWith("\n\n")) return false;
            let seen = false, done = false;
            const unsigned = n => Number.isSafeInteger(n) && n >= 0;
            for (const frame of text.slice(0, -2).split("\n\n")) {
                const data = frame.split("\n").filter(line => line.startsWith("data:"))
                    .map(line => line.slice(5).replace(/^ /, "")).join("\n");
                if (!data) continue;
                if (done) return false;
                if (data === "[DONE]") {
                    if (!seen) return false;
                    done = true;
                    continue;
                }
                const payload = parseUnique(data);
                if (!payload || !Array.isArray(payload.choices)
                    || (!payload.choices.length && payload.usage == null)
                    || (Object.hasOwn(payload, "output_mode") && payload.output_mode !== mode)) return false;
                if (payload.usage != null && (typeof payload.usage !== "object" || Array.isArray(payload.usage)
                    || ["completion_tokens", "prompt_tokens"].some(key =>
                        Object.hasOwn(payload.usage, key) && !unsigned(payload.usage[key])))) return false;
                for (const choice of payload.choices) {
                    const hidden = mode === "derender" && body?.parse_context?.include_reasoning === false;
                    if (!choice || !unsigned(choice.index) || !(hidden && choice.token_ids === null)
                        && (!Array.isArray(choice.token_ids) || !choice.token_ids.every(unsigned))
                        || (choice.finish_reason != null && typeof choice.finish_reason !== "string")
                        || (mode === "text" && typeof choice.text !== "string")) return false;
                    if (mode === "derender") {
                        const delta = choice.delta;
                        if (!delta || typeof delta !== "object" || Array.isArray(delta)
                            || ["role", "content", "reasoning"].some(key =>
                                Object.hasOwn(delta, key) && typeof delta[key] !== "string")
                            || (Object.hasOwn(delta, "tool_calls") && !Array.isArray(delta.tool_calls))) return false;
                    }
                }
                seen = true;
            }
            return seen && done;
        } catch { return false; }
    }
    if (["text-generation-webui", "ollama", "llama-cpp", "vllm", "lm-studio", "koboldcpp"].includes(backend) && operation === "messages") {
        let body = request.body;
        if (!body && request.body_json) { try { body = parseUnique(request.body_json); } catch { return false; } }
        const choice = body?.tool_choice;
        return checkAnthropicMessagesStream(bytes, backend !== "text-generation-webui",
            backend === "vllm" && choice?.type === "tool" ? choice.name : null);
    }
      if ((backend === "vllm" && operation === "cohere-chat-stream")
          || (backend === "llama-cpp" && operation === "router-model-events")) {
          if (typeof bytes !== "string" && !Buffer.isBuffer(bytes)) return false;
          try {
              const buffer = Buffer.from(bytes);
              if (buffer.length > 128 * 1024 * 1024) return false;
              const text = new TextDecoder("utf-8", { fatal: true }).decode(buffer).replace(/\r\n/g, "\n");
              if (!text.endsWith("\n\n")) return false;
              let started = false, ended = false, startedDone = false, count = 0;
              const types = new Set(["message-start", "content-start", "content-delta", "content-end",
                  "tool-plan-delta", "tool-call-start", "tool-call-delta", "tool-call-end",
                  "citation-start", "citation-end", "debug", "message-end"]);
              for (const frame of text.slice(0, -2).split("\n\n")) {
                  const data = frame.split("\n").filter(line => line.startsWith("data:"))
                      .map(line => line.slice(5).replace(/^ /, "")).join("\n");
                  if (!data) continue;
                  if (backend === "vllm" && data === "[DONE]" && ended && !startedDone) {
                      startedDone = true;
                      continue;
                  }
                  if (startedDone) return false;
                  const event = parseUnique(data);
                  if (!event || typeof event !== "object" || Array.isArray(event)) return false;
                  if (backend === "llama-cpp") {
                      if (typeof event.model !== "string" || typeof event.event !== "string"
                          || (event.data != null && (typeof event.data !== "object" || Array.isArray(event.data)))) return false;
                  } else {
                      if (!types.has(event.type) || ended) return false;
                      if (event.type === "message-start") {
                          if (started || typeof event.id !== "string" || !event.id) return false;
                          started = true;
                      } else if (!started) return false;
                      if (event.type === "message-end") ended = true;
                  }
                  ++count;
              }
              return backend === "llama-cpp" ? count > 0 : started && ended;
          } catch { return false; }
      }
      if (backend === "vllm" && operation === "speech"
          && (request.body?.stream === true || request.body?.stream_format === "sse"
              || (request.body_json && (() => {
                  try {
                      const body = parseUnique(request.body_json);
                      return body.stream === true || body.stream_format === "sse";
                  } catch { return false; }
              })()))) {
          if (typeof bytes !== "string" && !Buffer.isBuffer(bytes)) return false;
          try {
              const buffer = Buffer.from(bytes);
              if (buffer.length > 128 * 1024 * 1024) return false;
              const text = new TextDecoder("utf-8", { fatal: true }).decode(buffer).replace(/\r\n/g, "\n");
              if (!text.endsWith("\n\n")) return false;
              const body = request.body ?? (request.body_json ? parseUnique(request.body_json) : {});
              const format = body.response_format ?? "wav";
              if (body.stream_format === "audio") return null;
              if (!["wav", "pcm"].includes(format)) return false;
              let audio = false, done = false, sampleRate, channels, audioLength = 0;
              const header = [];
              let headerLength = 0;
              for (const frame of text.slice(0, -2).split("\n\n")) {
                  let name = "", data = [];
                  for (const line of frame.split("\n")) {
                      if (!line || line.startsWith(":")) continue;
                      const index = line.indexOf(":");
                      const field = index < 0 ? line : line.slice(0, index);
                      const value = index < 0 ? "" : line.slice(index + 1).replace(/^ /, "");
                      if (field === "event") name = value;
                      if (field === "data") data.push(value);
                  }
                  if (!name && !data.length) continue;
                  if (done || !name || !data.length) return false;
                  const event = parseUnique(data.join("\n"));
                  if (!event || event.type !== name) return false;
                  if (name === "speech.audio.delta") {
                      if (event.response_format !== format || !isBase64(event.audio) || !event.audio.length
                          || !Number.isSafeInteger(event.sample_rate) || event.sample_rate <= 0
                          || !Number.isSafeInteger(event.channels) || event.channels <= 0
                          || (audio && (sampleRate !== event.sample_rate || channels !== event.channels))) return false;
                      sampleRate = event.sample_rate;
                      channels = event.channels;
                      const decoded = Buffer.from(event.audio, "base64");
                      audioLength += decoded.length;
                      if (headerLength < 12) {
                          const part = decoded.subarray(0, 12 - headerLength);
                          header.push(part);
                          headerLength += part.length;
                      }
                      audio = true;
                  } else if (name === "speech.audio.done") {
                      const u = event.usage;
                      if (!audio || !u || ![u.input_tokens, u.output_tokens, u.total_tokens]
                          .every(n => Number.isSafeInteger(n) && n >= 0)
                          || u.input_tokens + u.output_tokens !== u.total_tokens
                          || (event.duration !== undefined && (typeof event.duration !== "number" || event.duration < 0))
                          || (event.truncated !== undefined && typeof event.truncated !== "boolean")) return false;
                      done = true;
                  } else return false;
              }
              if (!done || !audio) return false;
              if (format === "pcm") return audioLength > 0 && audioLength % 2 === 0;
              const prefix = Buffer.concat(header);
              return prefix.length === 12 && prefix.toString("latin1", 0, 4) === "RIFF"
                  && prefix.toString("latin1", 8, 12) === "WAVE";
          } catch { return false; }
      }
    if (backend === "vllm" && operation === "image-edit") {
        if (typeof bytes !== "string" && !Buffer.isBuffer(bytes)) return false;
        try {
            const buffer = Buffer.from(bytes);
            if (buffer.length > 128 * 1024 * 1024) return false;
            const text = new TextDecoder("utf-8", { fatal: true }).decode(buffer).replace(/\r\n/g, "\n");
            if (!text.endsWith("\n\n")) return false;
            const body = request.body ?? (request.body_json ? parseUnique(request.body_json) : {});
            const count = body.n ?? 1;
            const format = body.output_format === "jpg" ? "jpeg" : body.output_format ?? "png";
            if (!Number.isInteger(count) || count < 1 || count > 10) return false;
            let image = false, done = false, metadata;
            for (const frame of text.slice(0, -2).split("\n\n")) {
                const lines = frame.split("\n");
                if (lines.every(line => !line || line.startsWith(":"))) continue;
                if (done) return false;
                const data = lines.filter(line => line.startsWith("data:")).map(line => line.slice(5).replace(/^ /, "")).join("\n");
                if (data === "[DONE]") { if (!image) return false; done = true; continue; }
                const event = parseUnique(data);
                if (event?.object !== "image.edit.chunk") return false;
                if (!Number.isSafeInteger(event.created) || typeof event.model !== "string" || !event.model) return false;
                if (metadata && (metadata.created !== event.created || metadata.model !== event.model)) return false;
                metadata ??= { created: event.created, model: event.model };
                if (event.type === "ar_delta") {
                    if (image || typeof event.delta !== "string") return false;
                } else if (event.type === "image") {
                    if (image || (event.output_format !== format && !(format === "jpeg" && event.output_format === "jpg"))
                        || typeof event.size !== "string" || !event.size
                        || !Array.isArray(event.data) || event.data.length !== count ||
                        !event.data.every(item => item && hasImageSignature(item.b64_json, format))) return false;
                    image = true;
                } else return false;
            }
            return done && image;
        } catch { return false; }
    }
    const ndjson = (backend === "ollama" || backend === "koboldcpp"
        && request.parameters?.http_path === (operation === "chat" ? "/api/chat" : "/api/generate"))
        && ["chat", "generate"].includes(operation);
    const responses = ["responses", "ollama-response"].includes(operation)
        || (backend === "vllm" && operation === "response-get");
    const chat = operation === "chat";
    const completion = (["vllm", "text-generation-webui", "lm-studio"].includes(backend)
        || backend === "koboldcpp" && request.parameters?.http_path === "/v1/completions") && operation === "generate";
    const nativeCompletion = backend === "llama-cpp" && ["completion", "infill"].includes(operation);
    const nativeKobold = backend === "koboldcpp" && operation === "kc-generation-stream";
    const audio = backend === "vllm" && ["transcribe", "translate"].includes(operation);
    const ollamaAudio = backend === "ollama" && ["transcribe", "translate"].includes(operation);
    const nativeLm = backend === "lm-studio" && chat
        && [undefined, "/api/v1/chat"].includes(request.parameters?.http_path);
    if (!ndjson && !responses && !chat && !completion && !nativeCompletion && !nativeKobold && !audio && !ollamaAudio) return null;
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
                    || typeof record.created_at !== "string" || typeof record.done !== "boolean"
                    || !validOllamaMetrics(record)) return false;
                if (chat ? record.message?.role !== "assistant" || (record.message.content !== undefined && typeof record.message.content !== "string")
                    : typeof record.response !== "string") return false;
                terminal = record.done;
            }
        } else {
            if (!text.endsWith("\n\n")) return false;
            let usage = false;
            let started = false;
            let diarizedDone = false;
            let responseId;
            let responseSequence;
            let responseCreated = false;
            const finishedChoices = new Set();
            const seenChoices = new Set();
            let body = request.body;
            if (body === undefined && request.body_json) body = parseUnique(request.body_json);
            const options = body?.stream_options;
            const diarized = audio && operation === "transcribe" && body?.response_format === "diarized_json";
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
                if (ollamaAudio && terminal && data === "[DONE]" && !seenChoices.has(0)) {
                    seenChoices.add(0);
                    continue;
                }
                if (terminal || !data) return false;
                if (ollamaAudio) {
                    if (data === "[DONE]") return false;
                    const record = parseUnique(data);
                    if (!object(record) || typeof record.type !== "string" || record.type === "error" || Object.hasOwn(record, "error")
                        || record.type === "transcript.text.delta" && typeof record.delta !== "string") return false;
                    if (record.type === "transcript.text.done") {
                        if (typeof record.text !== "string" || record.usage !== undefined && !object(record.usage)) return false;
                        // Ollama may end immediately after the done event.
                        terminal = true;
                    }
                    continue;
                }
                if (audio) {
                    if (data === "[DONE]") {
                        if (!diarized && body?.stream_include_usage && !usage) return false;
                        terminal = started;
                        continue;
                    }
                    const record = parseUnique(data);
                    if (diarized) {
                        if (diarizedDone || !object(record) || Object.hasOwn(record, "error")) return false;
                        if (record.type === "transcript.text.delta" && (typeof record.delta !== "string" || typeof record.segment_id !== "string")) return false;
                        if (record.type === "transcript.text.segment" && (typeof record.id !== "string" || typeof record.text !== "string"
                            || !Number.isFinite(record.start) || record.start < 0 || !Number.isFinite(record.end) || record.end < record.start
                            || (record.speaker !== undefined && typeof record.speaker !== "string"))) return false;
                        if (record.type === "transcript.text.done") {
                            if (typeof record.text !== "string" || (record.usage !== undefined && !object(record.usage))) return false;
                            started = true;
                            diarizedDone = true;
                        }
                        continue;
                    }
                    const kind = operation === "translate" ? "translation.chunk" : "transcription.chunk";
                    if (!object(record) || Object.hasOwn(record, "error") || record.object !== kind
                        || !optionalName(record.id) || !record.id || !Number.isSafeInteger(record.created)
                        || typeof record.model !== "string" || !Array.isArray(record.choices)
                        || (operation === "translate" && usage)) return false;
                    if (responseId !== undefined && record.id !== responseId) return false;
                    responseId = record.id;
                    if (!record.choices.every(choice => object(choice) && object(choice.delta)
                        && (choice.delta.content === undefined || typeof choice.delta.content === "string")
                        && (choice.delta.role === undefined || typeof choice.delta.role === "string")
                        && optionalString(choice.finish_reason) && (choice.stop_reason == null
                            || typeof choice.stop_reason === "string" || Number.isSafeInteger(choice.stop_reason)))) return false;
                    if (record.usage != null) {
                        const u = record.usage;
                        if (!object(u) || !["prompt_tokens", "completion_tokens", "total_tokens"].every(k => Number.isSafeInteger(u[k]) && u[k] >= 0)
                            || u.total_tokens !== u.prompt_tokens + u.completion_tokens) return false;
                        if (!record.choices.length) usage = true;
                    } else if (operation === "translate" && body?.stream_continuous_usage_stats) return false;
                    started = true;
                    continue;
                }
                if (nativeKobold) {
                    const record = parseUnique(data);
                    if ((event !== undefined && event !== "message") || !record || Array.isArray(record)
                        || typeof record.token !== "string" || !Object.hasOwn(record, "finish_reason")
                        || (record.finish_reason !== null && (typeof record.finish_reason !== "string"
                            || !record.finish_reason || record.finish_reason === "error")) || record.error != null) return false;
                    terminal = record.finish_reason !== null;
                    continue;
                }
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
                    if ((["vllm", "text-generation-webui", "lm-studio"].includes(backend) || backend === "koboldcpp"
                            && (chat && !ndjson || completion)) && (chat || completion)
                        && (seenChoices.size === 0 || finishedChoices.size !== seenChoices.size
                            || [...seenChoices].some(index => index >= seenChoices.size)
                            || (Number.isSafeInteger(body?.n) && body.n > 0 && seenChoices.size !== body.n))) return false;
                    terminal = true; continue;
                }
                const record = parseUnique(data);
                if (responses) {
                    if (!record || typeof record.type !== "string" || !record.type || (event && event !== record.type)) return false;
                    if (backend === "vllm" && operation === "response-get" && body?.starting_after != null
                        && (!Number.isSafeInteger(record.sequence_number) || record.sequence_number <= body.starting_after)) return false;
                    if (backend === "vllm") {
                        if (!Number.isSafeInteger(record.sequence_number) || record.sequence_number < 0
                            || (responseSequence !== undefined && record.sequence_number !== responseSequence + 1)) return false;
                        // A new Responses stream begins with response.created. A
                        // retrieved stream can start in the middle of the history.
                        if (operation === "responses" && responseSequence === undefined
                            && (record.sequence_number !== 0 || record.type !== "response.created")) return false;
                        if (record.type === "response.created") {
                            if (responseCreated || !record.response || typeof record.response.id !== "string" || !record.response.id
                                || (record.response.status !== undefined && record.response.status !== "in_progress")) return false;
                            responseCreated = true;
                        }
                        responseSequence = record.sequence_number;
                    }
                    if (backend === "vllm" && record.type.endsWith(".delta") && typeof record.delta !== "string") return false;
                    terminal = ["response.completed", "response.incomplete"].includes(record.type);
                    if (["response.failed", "error"].includes(record.type)) return false;
                    if (terminal && record.response?.status !== undefined
                        && record.response.status !== record.type.slice("response.".length)) return false;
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
                        if ((["vllm", "text-generation-webui", "lm-studio"].includes(backend) || backend === "koboldcpp"
                            && (chat && !ndjson || completion)) && (chat || completion)) {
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
// Raw DLL results contain bytes, without HTTP response headers.
function checkBytes(request, bytes) {
    const editorAudio = request?.backend === "style-bert-vits2" && request.operation === "request"
        && typeof request.path === "string" && ["/api/synthesis", "/api/multi_synthesis"].includes(request.path.split("?")[0]);
    const styleAudio = request?.backend === "style-bert-vits2"
        && (["synthesize", "audio-get"].includes(request.operation) || editorAudio);
    if (styleAudio) {
        if (!(bytes instanceof Uint8Array)) return false;
        const data = Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        return data.length >= 12 && ["RIFF", "RIFX", "RF64", "BW64"].includes(data.toString("latin1", 0, 4))
            && data.toString("latin1", 8, 12) === "WAVE";
    }
    const music = request?.backend === "koboldcpp" && request.operation === "music";
    const omni = request?.backend === "vllm" && ["audio-generate", "speech"].includes(request.operation);
    const nativeTts = request?.backend === "llama-cpp" && request.operation === "tts";
    const speech = ["ollama", "llama-cpp"].includes(request?.backend) && request.operation === "speech";
    if (!music && !omni && !nativeTts && !speech) return null;
    if (!(bytes instanceof Uint8Array)) return false;
    let body = request.body;
    if (body === undefined && request.body_json !== undefined) {
        try { body = parseUnique(request.body_json); } catch { return false; }
    }
    const data = Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    if (nativeTts && request.data_base64 !== undefined)
        return (data.length >= 12 && data.toString("latin1", 0, 4) === "RIFF"
            && data.toString("latin1", 8, 12) === "WAVE") || (data.length > 0 && data.length % 2 === 0);
    const format = music && body?.use_mp3 === true ? "mp3" : body?.response_format ?? "wav";
    if (format === "wav") return data.length >= 12 && data.toString("latin1", 0, 4) === "RIFF"
        && data.toString("latin1", 8, 12) === "WAVE";
    if (!nativeTts && format === "mp3") return data.length >= 4 && (data.toString("latin1", 0, 3) === "ID3"
        || data[0] === 0xff && (data[1] & 0xe0) === 0xe0);
    if (omni && format === "flac") return data.length > 42 && data.toString("latin1", 0, 4) === "fLaC";
    if (((omni || speech) && format === "pcm") || (nativeTts && ["pcm", "pcm16"].includes(format)))
        return data.length > 0 && data.length % 2 === 0;
    if (omni && format === "opus") return data.toString("latin1", 0, 4) === "OggS"
        && data.subarray(0, 128).includes(Buffer.from("OpusHead"));
    return false;
}
function checkResult(request, response) {
    const schema = getResponseSchema(request);
    if (!schema) return null;
    if (!validJsonDepth(request) || !validJsonDepth(response)) return false;
    const { rule, editorPath, wordId } = schema;
    // The DLL returns zero bytes for a successful video deletion with no HTTP body.
    if (request.backend === "vllm" && request.operation === "video-delete" && response === "") return true;
    let body = request.body;
    if (body === undefined && request.body_json) {
        try { body = parseUnique(request.body_json); } catch { return false; }
    }
    if (["transcribe", "translate"].includes(request.operation)) {
        if (["ollama", "vllm", "llama-cpp"].includes(request.backend)
            && ["text", "srt", "vtt"].includes(body?.response_format)) return null;
    }
    if (!valid(response, rule, rule)) return false;
    if (request.backend === "vllm" && request.operation === "speech-stream")
        return Array.isArray(response) && response.length > 0
            && response.every(segment => isBase64(segment) && segment.length > 0);
    if (request.backend === "vllm" && request.operation === "token-generation") {
        const mode = body?.output_mode ?? "tokens";
        if (response.output_mode !== undefined && response.output_mode !== mode) return false;
        for (const choice of response.choices) {
            if (choice.token_ids === null && !(mode === "derender" && body?.parse_context?.include_reasoning === false)) return false;
            if (mode === "text" && typeof choice.text !== "string") return false;
            if (mode === "derender") {
                const message = choice.message;
                if (!message || message.role !== "assistant"
                    || (message.content != null && typeof message.content !== "string")
                    || (message.reasoning != null && typeof message.reasoning !== "string")
                    || (Object.hasOwn(message, "tool_calls") && !Array.isArray(message.tool_calls))) return false;
            }
        }
    }
    if (request.backend === "vllm" && request.operation === "messages" && body?.tool_choice?.type === "tool"
        && !response.content.some(block => block.type === "tool_use" && block.name === body.tool_choice.name)) return false;
    if (request.backend === "text-generation-webui" && request.operation === "tg-image") {
        const count = (body?.batch_size ?? body?.n ?? 1) * (body?.batch_count ?? 1);
        if (!response.data.length || Number.isSafeInteger(count) && count > 0 && response.data.length !== count) return false;
        const base64 = (body?.response_format ?? "b64_json") === "b64_json";
        return response.data.every(image => {
            const prefix = "data:image/png;base64,";
            const encoded = base64 ? image.b64_json
                : typeof image.url === "string" && image.url.startsWith(prefix) ? image.url.slice(prefix.length) : null;
            return typeof encoded === "string" && hasImageSignature(encoded, "png");
        });
    }
    if (request.backend === "vllm" && request.operation === "lora" && ["load", "unload"].includes(request.action)) {
        if (typeof body?.lora_name !== "string") return false;
        return response === "Success: LoRA adapter '" + body.lora_name
            + (request.action === "load" ? "' added successfully." : "' removed successfully.");
    }
    if (request.backend === "comfyui" && request.operation === "comfy") {
        const key = ["chat-create", "chat-reset"].includes(request.action) ? "filename"
            : request.action === "chat-input" ? "request_id" : null;
        if (key && body?.[key] !== undefined && response[key] !== body[key]) return false;
    }
    if (editorPath === "/api/user_dict" && Object.values(response).some(word => word.accent_type > word.mora_count)) return false;
    if (wordId && response.uuid !== wordId) return false;
    if ((request.backend === "ollama" || request.backend === "koboldcpp"
        && request.parameters?.http_path === (request.operation === "chat" ? "/api/chat" : "/api/generate"))
        && ["chat", "generate"].includes(request.operation) && !validOllamaMetrics(response)) return false;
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
    if (request.backend === "koboldcpp" && request.operation === "image-upscale-batch") {
        const images = request.parameters?.images;
        const count = Array.isArray(images) ? images.length + (request.parameters?.image ? 1 : 0) : undefined;
        if (count !== undefined && response.length !== count) return false;
        return response.length >= 2 && response.every(item => {
            const format = { "image/png": "png", "image/jpeg": "jpeg", "image/webp": "webp" }[item.content_type];
            return format !== undefined && hasImageSignature(item.data_base64, format);
        });
    }
    if (request.backend === "vllm" && request.operation === "video-get"
        && response.id !== request.parameters?.video_id) return false;
    if (request.backend === "vllm" && request.operation === "video-delete"
        && response.id !== undefined && response.id !== request.parameters?.video_id) return false;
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
        if (body?.frame_stride !== undefined && (!Number.isSafeInteger(body.frame_stride) || body.frame_stride < 1)) return false;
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
            try { frames = parseMediaJson(encoded); } catch { return false; }
        }
        if (frames !== undefined && (!Array.isArray(frames) || !frames.length || frames.length > 2048)) return false;
        let instanceCount = 0;
        if (Array.isArray(frames)) for (const frame of frames) {
            if (!frame || !Number.isInteger(frame.frame_index) || frame.frame_index < 0 || frame.frame_index >= 2048
                || !Array.isArray(frame.instances)) return false;
            const ids = new Set();
            for (const instance of frame.instances) {
                if (!instance || !Number.isInteger(instance.id) || instance.id < -2147483648
                    || instance.id > 2147483647 || ids.has(instance.id)) return false;
                ids.add(instance.id);
                if (++instanceCount > (body?.return_vertices === true ? 1024 : 4096)) return false;
            }
        }
        const requested = Array.isArray(frames) ? new Map(frames.map(f =>
            [f.frame_index, new Set(f.instances.map(i => i.id))])) : null;
        if (requested && requested.size !== frames.length) return false;
        if (Array.isArray(frames)) for (const frame of frames) for (const instance of frame.instances) {
            const box = instance.box;
            if (!Array.isArray(box) || box.length !== 4 || !box.every(Number.isFinite)
                || box[0] < 0 || box[1] < 0 || box[0] > box[2] || box[1] > box[3]
                || box[2] > m.width || box[3] > m.height) return false;
            if (instance.mask !== undefined) {
                const mask = instance.mask;
                if (!mask || !Array.isArray(mask.size) || mask.size.length !== 2
                    || mask.size[0] !== m.height || mask.size[1] !== m.width
                    || !Array.isArray(mask.counts) || !mask.counts.every(n => Number.isSafeInteger(n) && n >= 0)
                    || !Number.isSafeInteger(m.width) || !Number.isSafeInteger(m.height)
                    || mask.counts.reduce((sum, n) => sum + BigInt(n), 0n) !== BigInt(m.width) * BigInt(m.height))
                    return false;
            }
        }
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
    if (request.backend === "text-generation-webui" && request.operation === "tokenize"
        && response.length !== response.tokens.length) return false;
    if (request.backend === "vllm" && request.operation === "tokenize") {
        if (response.count !== response.tokens.length || (response.token_strs != null
            && response.token_strs.length !== response.tokens.length)
            || (body?.return_token_strs === true && !Array.isArray(response.token_strs))) return false;
    }
    if (request.backend === "vllm" && ["response-get", "response-cancel"].includes(request.operation)
        && (response.id !== body?.response_id
            || (request.operation === "response-cancel" && response.status !== "cancelled"))) return false;
    if (request.backend === "ollama" && request.operation === "usage") {
        if (!validUtcTimestamp(response.from) || !validUtcTimestamp(response.until)
            || response.buckets.some(bucket => !validUtcTimestamp(bucket.from) || !validUtcTimestamp(bucket.until))) return false;
        if (compareUtcTimestamps(response.from, response.until) >= 0) return false;
        let previous = response.from;
        for (const bucket of response.buckets) {
            if (compareUtcTimestamps(previous, bucket.from) > 0 || compareUtcTimestamps(bucket.from, bucket.until) >= 0
                || compareUtcTimestamps(bucket.until, response.until) > 0) return false;
            previous = bucket.until;
        }
        const range = request.parameters?.usage_range || "7d";
        const scope = request.parameters?.usage_scope || "self";
        const grouped = request.parameters?.usage_group_by === "model";
        if (response.range !== range || response.scope !== scope
            || response.granularity !== (range === "24h" ? "hour" : "day")) return false;
        if (grouped && (response.group_by !== "model" || !Array.isArray(response.totals.groups)
            || !response.buckets.every(bucket => Array.isArray(bucket.groups)))) return false;
        if (grouped) {
            // Buckets use the same ranked model selection as totals, omitting inactive models.
            const rank = new Map(response.totals.groups.map((group, index) => [group.model, index]));
            if (rank.size !== response.totals.groups.length) return false;
            for (const bucket of response.buckets) {
                let previous = -1;
                for (const group of bucket.groups) {
                    const index = rank.get(group.model);
                    if (index === undefined || index <= previous) return false;
                    previous = index;
                }
            }
        }
    }
    if (request.backend === "ollama" && request.operation === "balance") {
        const included = response.included;
        if (included.period && (!validUtcTimestamp(included.period.from) || !validUtcTimestamp(included.period.until)
            || compareUtcTimestamps(included.period.from, included.period.until) >= 0)) return false;
        for (const key of ["session", "weekly"])
            if (included[key] && !validUtcTimestamp(included[key].resets_at)) return false;
    }
    if (request.backend === "vllm" && request.operation === "server-action") {
        if (request.action === "info" && ((request.parameters?.server_info_format || "json") === "text")
            !== (typeof response.vllm_config === "string")) return false;
        if (request.action === "fault-tolerance-apply" && body?.request_id !== undefined
            && response.request_id !== body.request_id) return false;
        if (request.action === "fault-tolerance-status" && (!Array.isArray(response.engines)
            || response.total_engines !== response.engines.length
            || response.engines.some(engine => !Number.isSafeInteger(engine.id) || engine.id < 0)
            || new Set(response.engines.map(engine => engine.id)).size !== response.engines.length)) return false;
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
    if (request.backend === "llama-cpp" && ["task-output", "task-stop"].includes(request.operation)
        && (!body || response.id !== body.id || response.conv_id !== body.conv_id.split("::")[0])) return false;
    if (request.backend === "llama-cpp" && request.operation === "tools-list") {
        if (new Set(response.map(tool => tool.tool)).size !== response.length
            || response.some(tool => tool.type === "mcp" && !tool.mcp_server)) return false;
    }
    if (request.backend === "llama-cpp" && request.operation === "task-create"
        && (!body || response.id !== body.from_exec_id || response.conv_id !== body.conv_id.split("::")[0])) return false;
    if (request.backend === "llama-cpp" && request.operation === "stream-lookup"
        && Array.isArray(body?.conversation_ids)) {
        const requested = new Set(body.conversation_ids);
        if (!Array.isArray(response) || response.some(session => ![...requested].some(id =>
            session.conversation_id === id || session.conversation_id.startsWith(id + "::")))) return false;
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
        const inputOverride = body?.input;
        const count = Array.isArray(inputs) && inputs.length ? inputs.length
            : Array.isArray(inputOverride) ? (typeof inputOverride[0] === "number" ? 1 : inputOverride.length)
                : typeof request.prompt === "string" || typeof inputOverride === "string" ? 1 : undefined;
        if ((request.backend === "ollama" && request.parameters?.http_path !== "/v1/embeddings")
            || (request.backend === "koboldcpp" && request.parameters?.http_path === "/api/embed")) {
            if (request.parameters?.http_path === "/api/embeddings")
                return Array.isArray(response.embedding) && response.embedding.length > 0
                    && response.embedding.every(Number.isFinite) && count === 1;
            const vectors = response.embeddings;
            return Array.isArray(vectors) && vectors.length > 0 && (count === undefined || vectors.length === count)
                && vectors.every(v => Array.isArray(v) && v.length > 0 && v.length === vectors[0].length && v.every(Number.isFinite))
                && (!(request.backend === "ollama" && Number.isInteger(body?.dimensions) && body.dimensions > 0)
                    || vectors[0].length === body.dimensions);
        }
        if (request.backend === "llama-cpp" && ["/embedding", "/embeddings"].includes(request.parameters?.http_path)) {
            const records = Array.isArray(response) ? response : [response];
            const vector = v => Array.isArray(v) && v.length > 0 && v.every(Number.isFinite);
            const embedding = v => vector(v) || Array.isArray(v) && v.length > 0 && v.every(vector)
                && v.every(row => row.length === v[0].length);
            return records.length > 0 && (count === undefined || records.length === count)
                && records.every(record => record && embedding(record.embedding))
                && (records.every(record => Number.isInteger(record.index)) ? indexed(records, records.length, true) : records.length === 1);
        }
        const data = response.data;
        if (!Array.isArray(data)) return false;
        if (request.backend === "text-generation-webui" && (response.object !== "list"
            || typeof response.model !== "string" || !response.model.length
            || !response.usage || !["prompt_tokens", "total_tokens"].every(key =>
                Number.isSafeInteger(response.usage[key]) && response.usage[key] >= 0)
            || !data.every(item => item && item.object === "embedding"))) return false;
        if (!indexed(data, count ?? data.length, true)) return false;
        if (request.backend === "lm-studio" && request.parameters?.http_path === "/api/v0/embeddings")
            return count === 1 && data.length === 1 && Array.isArray(data[0].embedding)
                && data[0].embedding.length > 0 && data[0].embedding.every(Number.isFinite);
        const base64 = body?.encoding_format === "base64";
        const dimensions = body?.dimensions;
        const sizes = data.map(item => {
            const vector = item.embedding;
            if (base64) {
                if (!isBase64(vector) || !vector.length) return 0;
                const bytes = Buffer.from(vector, "base64").length;
                return bytes > 0 && bytes % 4 === 0 ? bytes / 4 : 0;
            }
            return Array.isArray(vector) && vector.length && vector.every(Number.isFinite) ? vector.length : 0;
        });
        if (!sizes.length || !sizes[0] || !sizes.every(size => size === sizes[0])) return false;
        if (["vllm", "ollama"].includes(request.backend) && Number.isInteger(dimensions)
            && dimensions > 0 && sizes[0] !== dimensions) return false;
    }
    if (request.operation === "batch-chat" && Array.isArray(body?.messages))
        return indexed(response.choices, body.messages.length, true);
    if (request.backend === "vllm" && request.operation === "pooling") {
        const count = Array.isArray(body?.input) && !Number.isInteger(body.input[0]) ? body.input.length : 1;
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
    const rerankDocuments = body?.documents ?? (request.backend === "llama-cpp" ? body?.texts : undefined);
    if (request.operation === "rerank" && ["llama-cpp", "vllm"].includes(request.backend)
        && rerankDocuments !== undefined) {
        const items = Array.isArray(response) ? response : response.results;
        return indexed(items, Array.isArray(rerankDocuments) ? rerankDocuments.length : 1, false);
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
// Resolve only explicitly documented method/path pairs. Generic requests can
// reach extensions with unknown side effects.
function requestGuidance(route, request) {
    const path = typeof request.path === "string" ? request.path : "";
    const key = /^\/api\/user_dict_word\/[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/.test(path)
        ? "/api/user_dict_word/{uuid}" : path;
    const hasBody = ["body", "body_json", "data_base64"].some(field => Object.hasOwn(request, field));
    const method = request.method || "POST";
    const methods = (!hasBody || ["POST", "PUT", "DELETE"].includes(method))
        && Object.hasOwn(route.path_method_effects || {}, key) ? route.path_method_effects[key] : null;
    const effect = methods && Object.hasOwn(methods, method) ? methods[method] : null;
    if (effect) return { effects: effect, retry_advice: effect === "read_only"
        ? "retry_if_still_needed" : "inspect_state_before_retry" };
    return { effects: route.action_effects?.[request.action] ?? route.effects,
        retry_advice: route.action_retry_advice?.[request.action] ?? route.retry_advice };
}

module.exports = { valid, load, check, checkResult, checkBytes, checkStream, getResponseSchema, requestGuidance };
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
        } else if (process.argv[2] === "--bytes") {
            if (!isBase64(input.data_base64)) throw new Error("Invalid base64");
            accepted = checkBytes(input.request, Buffer.from(input.data_base64, "base64"));
            if (accepted === null) throw new Error("No byte contract");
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
