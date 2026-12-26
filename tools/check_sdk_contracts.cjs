const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const { valid, load, check, checkResult, checkStream } = require("../library/validate.cjs");
const tokenizeRequest = { backend: "vllm", operation: "tokenize", prompt: "hello" };
const vllmSystemRequest = { backend: "vllm", operation: "systemone", body: { state: "hello", questions: {
    q: { type: "noul" }, c: { type: "choice", criteria: { yes: null } }, s: { type: "score", criteria: ["a", "b"] } } } };
const vllmSystemResult = { id: "d", object: "structured_decision", created: 1, model: "m", answers: {
    q: { type: "noul", noul: 0.8, probabilities: { yes: 0.8, no: 0.2 }, confidence: 0.8 },
    c: { type: "choice", choice: "yes", probabilities: { yes: 1 }, confidence: 1 },
    s: { type: "score", score: 0.5, legend: { 0: "a", 1: "b" }, probabilities: { 0: 0.5, 1: 0.5 }, confidence: 0.5 } },
    usage: { input_tokens: 2, output_tokens: 0 }, diagnostics: Object.fromEntries(["q", "c", "s"].map(k =>
        [k, { label_mass: 0.9, argmax_is_label: true }])), joint: null };
if (!check(vllmSystemRequest) || !checkResult(vllmSystemRequest, vllmSystemResult)
    || !checkResult(vllmSystemRequest, { ...vllmSystemResult, joint: { canvases: [{ questions: ["q", "c"], width: 2, slots: [0, 1] }] } })
    || checkResult(vllmSystemRequest, { ...vllmSystemResult, joint: { canvases: [{ questions: ["unknown"], width: 1, slots: [0] }] } })
    || checkResult(vllmSystemRequest, { ...vllmSystemResult, joint: { canvases: [{ questions: ["q"], width: 1, slots: [] }] } })
    || checkResult(vllmSystemRequest, { ...vllmSystemResult, diagnostics: {} })
    || checkResult(vllmSystemRequest, { ...vllmSystemResult, answers: { ...vllmSystemResult.answers,
        c: { ...vllmSystemResult.answers.c, choice: "unknown" } } })
    || checkResult(vllmSystemRequest, { ...vllmSystemResult, answers: { ...vllmSystemResult.answers,
        q: { ...vllmSystemResult.answers.q, probabilities: { yes: 1 } } } })
    || checkResult(vllmSystemRequest, { ...vllmSystemResult, answers: { ...vllmSystemResult.answers,
        s: { ...vllmSystemResult.answers.s, legend: { 0: "b", 1: "a" } } } })
    || checkResult(vllmSystemRequest, { ...vllmSystemResult, answers: { ...vllmSystemResult.answers,
        q: { ...vllmSystemResult.answers.q, noul: "0.8" } } })
    || !check({ ...vllmSystemRequest, body: { ...vllmSystemRequest.body, model: null, images: null,
        questions: Object.fromEntries(Array.from({ length: 100 }, (_, i) => [String(i), { type: "noul" }])) } })
    || check({ ...vllmSystemRequest, body: { ...vllmSystemRequest.body, images: [1] } })
    || check({ ...vllmSystemRequest, body: { ...vllmSystemRequest.body, questions: { q: { type: "score", criteria: ["a"] } } } }))
    throw new Error("vLLM System One contract failed");
const vllmDecisionRequest = { backend: "vllm", operation: "decision", body: { model: "m", input: "hello",
    questions: [{ type: "predicate", instructions: "Is it a greeting?" },
        { type: "choice", name: "choice", instructions: "Choose", choices: [{ value: "a" }, { value: "b" }] },
        { type: "score", instructions: "Score", levels: [{ label: "low" }, { label: "high" }] }] } };
const decisionResult = { model: "m", answers: [
    { type: "predicate", name: null, probability: 0.8 },
    { type: "choice", name: "choice", choice: "a", probabilities: [{ value: "a", probability: 0.8 }, { value: "b", probability: 0.2 }], confidence: 0.8 },
    { type: "score", name: null, score: 0.7, probabilities: [{ value: 0, label: "low", probability: 0.3 },
        { value: 1, label: "high", probability: 0.7 }], confidence: 0.7 }],
    usage: { input_tokens: 2, input_tokens_details: { cached_tokens: 0 }, output_tokens: 1,
        output_tokens_details: { reasoning_tokens: 0 }, total_tokens: 3 } };
const decisionBody = vllmDecisionRequest.body;
for (const cache_salt of ["", "x".repeat(129), "a/b", "a@b", "a\\b", "a\0b"]) {
    if (check({ ...vllmDecisionRequest, body: { ...decisionBody, cache_salt } })
        || check({ ...vllmSystemRequest, body: { ...vllmSystemRequest.body, cache_salt } })
        || check({ backend: "vllm", operation: "responses", body: { input: "hello", cache_salt } })
        || check({ backend: "vllm", operation: "generate", prompt: "hello", body: { cache_salt } })
        || check({ backend: "vllm", operation: "chat", body: { messages: [{ role: "user", content: "hi" }], cache_salt } }))
        throw new Error("vLLM cache salt boundary failed");
}
if (!check({ ...vllmDecisionRequest, body: { ...decisionBody, cache_salt: "😀".repeat(128) } }))
    throw new Error("vLLM cache salt Unicode boundary failed");
if (!check({ ...vllmDecisionRequest, body: { ...decisionBody, questions: Array(200).fill(decisionBody.questions[0]),
    safety_identifier: "😀".repeat(128), cache_salt: "salt" } })
    || check({ ...vllmDecisionRequest, body: { ...decisionBody, questions: Array(201).fill(decisionBody.questions[0]) } })
    || check({ ...vllmDecisionRequest, body: { ...decisionBody, safety_identifier: "😀".repeat(129) } })
    || check({ ...vllmDecisionRequest, body: { ...decisionBody, cache_salt: "" } })
    || check({ ...vllmDecisionRequest, body: { ...decisionBody, questions: [{ type: "choice", instructions: "q", choices: [{ value: "a" }, { value: "a" }] }] } })
    || check({ ...vllmDecisionRequest, body: { ...decisionBody, questions: [{ type: "predicate", instructions: "q", name: null }] } })
    || check({ ...vllmDecisionRequest, body: { ...decisionBody, unknown: true } })
    || !check({ ...vllmDecisionRequest, body: { ...decisionBody, cache_salt: null, safety_identifier: null } }))
    throw new Error("vLLM decision input boundaries failed");
if (!checkResult(vllmDecisionRequest, decisionResult)
    || checkResult(vllmDecisionRequest, { ...decisionResult, model: null })
    || checkResult(vllmDecisionRequest, { ...decisionResult, answers: [
        { ...decisionResult.answers[0], type: "choice" }, ...decisionResult.answers.slice(1)] })
    || checkResult(vllmDecisionRequest, { ...decisionResult, usage: {} })
    || checkResult(vllmDecisionRequest, { ...decisionResult, usage: { ...decisionResult.usage, input_tokens_details: { cached_tokens: "0" } } })
    || checkResult(vllmDecisionRequest, { ...decisionResult, answers: [{ name: null, probability: "0.8" }, ...decisionResult.answers.slice(1)] })
    || checkResult(vllmDecisionRequest, { ...decisionResult, answers: [decisionResult.answers[0],
        { ...decisionResult.answers[1], probabilities: [{ value: 1, probability: 0.8 }] }, decisionResult.answers[2]] })
    || checkResult(vllmDecisionRequest, { ...decisionResult, answers: [decisionResult.answers[0],
        { ...decisionResult.answers[1], choice: "unknown" }, decisionResult.answers[2]] })
    || checkResult(vllmDecisionRequest, { ...decisionResult, answers: [decisionResult.answers[0],
        decisionResult.answers[1], { ...decisionResult.answers[2], probabilities: [
            { value: 0, label: "high", probability: 0.3 }, { value: 1, label: "low", probability: 0.7 }] }] })
    || checkResult(vllmDecisionRequest, { ...decisionResult, answers: [decisionResult.answers[0], decisionResult.answers[1],
        { ...decisionResult.answers[2], probabilities: [{ value: 2, probability: 0.7 }] }] })
    || checkResult(vllmDecisionRequest, { ...decisionResult, answers: [] }))
    throw new Error("vLLM decision response contract failed");
const sdRequest = { backend: "stable-diffusion-webui", operation: "sd-generate", prompt: "hello" };
if (!check({ ...sdRequest, body: { steps: 2, cfg_scale: 7, send_images: true } })
    || !check({ ...sdRequest, media: { "image.png": "YQ==", "mask.png": "YQ==" }, parameters: { image: "image.png", mask: "mask.png" } })
    || check({ ...sdRequest, body: { send_images: false } }) || check({ ...sdRequest, body: { steps: "2" } })
    || check({ ...sdRequest, parameters: { mask: "mask.png" } }) || check({ ...sdRequest, body: { init_images: ["a"] } })
    || check({ ...sdRequest, body_json: '{"mask":"a"}' }))
    throw new Error("Stable Diffusion generation contract failed");
const textgenChat = { backend: "text-generation-webui", operation: "chat", body: { messages: [{ role: "user", content: "hello" }] } };
if (!check({ ...textgenChat, body: { ...textgenChat.body, do_sample: true, min_p: 0.1, sampler_priority: ["temperature"] } })
    || check({ ...textgenChat, body: { ...textgenChat.body, do_sample: "true" } })
    || check({ ...textgenChat, body: { ...textgenChat.body, top_k: 1.5 } }))
    throw new Error("TextGen sampler input contract failed");
const vllmChat = { backend: "vllm", operation: "chat", body: { messages: [{ role: "user", content: "hello" }] } };
const vllmChatResult = { model: "m", usage: { prompt_tokens: 2, completion_tokens: 1, total_tokens: 3 },
    choices: [{ index: 0, message: { role: "assistant", content: "hello", reasoning: null } }] };
if (!checkResult(vllmChat, vllmChatResult)
    || checkResult(vllmChat, { ...vllmChatResult, choices: [{ index: 0, message: { role: "assistant", reasoning: 1 } }] })
    || checkResult(vllmChat, { ...vllmChatResult, usage: { prompt_tokens: -1 } })
    || !checkResult(vllmChat, { ...vllmChatResult, prompt_token_ids: [1], prompt_text: null, metrics: { queue_time_ms: 1 } })
    || checkResult(vllmChat, { ...vllmChatResult, prompt_token_ids: ["1"] })
    || checkResult(vllmChat, { ...vllmChatResult, choices: [{ index: 0, message: { role: "assistant" },
        logprobs: { content: [{ token: "a", logprob: "bad" }] } }] })
    || checkResult(vllmChat, { ...vllmChatResult, metrics: { queue_time_ms: "1" } }))
    throw new Error("vLLM nullable reasoning response failed");
if (!check({ ...vllmChat, body: { ...vllmChat.body, temperature: 0.5, reasoning_effort: "low" } })
    || check({ ...vllmChat, body: { ...vllmChat.body, temperature: "hot" } })
    || check({ ...vllmChat, body: { ...vllmChat.body, presence_penalty: 3 } })
    || check({ ...vllmChat, body: { ...vllmChat.body, structured_outputs: { choice: [1] } } })
    || check({ backend: "vllm", operation: "chat", body: { temperature: 0.5 } })
    || !check({ backend: "vllm", operation: "generate", body: { prompt: [1, 2] } })
    || !check({ backend: "vllm", operation: "generate", prompt: "hello", body: { max_tokens: 4 } }))
    throw new Error("vLLM generation input contract failed");
const tokenizeResult = { count: 1, max_model_len: 32, tokens: [1], token_strs: ["a"] };
if (!checkResult(tokenizeRequest, tokenizeResult)
    || checkResult(tokenizeRequest, { ...tokenizeResult, count: 2 })
    || checkResult(tokenizeRequest, { ...tokenizeResult, token_strs: [] })
    || checkResult({ ...tokenizeRequest, body: { return_token_strs: true } }, { count: 1, max_model_len: 32, tokens: [1] }))
    throw new Error("vLLM tokenizer result alignment failed");
if (!check({ ...tokenizeRequest, body: { return_token_strs: true } })
    || check({ ...tokenizeRequest, body: { return_token_strs: "yes" } })
    || check({ ...tokenizeRequest, body: { messages: [{ role: "user", content: "hello" }] } })
    || !check({ backend: "vllm", operation: "tokenize", body: { messages: [{ role: "user", content: "hello" }] } }))
    throw new Error("vLLM tokenizer input contract failed");
const styleSynthesis = { backend: "style-bert-vits2", operation: "synthesize", prompt: "hello",
    parameters: { model_name: "voice-model", encoding: "utf-8" } };
if (!check(styleSynthesis) || check({ ...styleSynthesis, operation: "sb-status" })
    || check({ ...styleSynthesis, backend: "ollama", operation: "generate" }))
    throw new Error("Style-Bert-VITS2 synthesis parameter scope failed");
module.exports = { valid, load, check };
if (require.main === module) {
const examples = fs.readFileSync(path.join(root, "library/examples/requests.jsonl"), "utf8").trim().split(/\r?\n/).map(JSON.parse);
const invalidExamples = fs.readFileSync(path.join(root, "library/examples/invalid-requests.jsonl"), "utf8")
    .trim().split(/\r?\n/).map(JSON.parse);
for (const [index, request] of invalidExamples.entries())
    if (check(request)) throw new Error("Invalid example accepted at line " + (index + 1));
const embeddingRequest = { backend: "ollama", operation: "embeddings", inputs: ["a", "b"] };
const openaiEmbeddingRequest = { ...embeddingRequest, parameters: { http_path: "/v1/embeddings" } };
const openaiEmbeddingResult = { object: "list", model: "m", usage: { prompt_tokens: 2, total_tokens: 2 },
    data: [{ object: "embedding", index: 0, embedding: [1, 2] }, { object: "embedding", index: 1, embedding: [3, 4] }] };
if (!checkResult(openaiEmbeddingRequest, openaiEmbeddingResult) ||
    checkResult(openaiEmbeddingRequest, { model: "m", embeddings: [[1, 2], [3, 4]] }) ||
    checkResult(openaiEmbeddingRequest, { ...openaiEmbeddingResult, data: [openaiEmbeddingResult.data[0]] }))
    throw new Error("Invalid OpenAI embedding response validation");
if (check({ backend: "vllm", operation: "server-action", action: "version", parameters: { server_info_format: "text" } })
    || check({ backend: "vllm", operation: "server-action", action: "info", parameters: { pause_clear_cache: false } }))
    throw new Error("vLLM server parameter scope contract failed");
for (const format of ["json", "text"]) {
    const request = { backend: "vllm", operation: "server-action", action: "info", parameters: { server_info_format: format } };
    const response = { vllm_config: format === "text" ? "config" : {}, vllm_env: {}, system_env: {} };
    if (!check(request) || check({ ...request, parameters: { server_info_format: "other" } })
        || !checkResult(request, response) || checkResult(request, { ...response, vllm_config: format === "text" ? {} : "config" }))
        throw new Error("vLLM server info format contract failed");
}
for (const operation of ["response-get", "response-cancel"]) {
    const request = { backend: "vllm", operation, body: { response_id: "resp_123" } };
    const response = { id: "resp_123", output: [], status: "cancelled" };
    if (!check(request) || check({ ...request, body: { response_id: "../x" } })
        || check({ ...request, body: { response_id: "" } }) || !checkResult(request, response)
        || check({ ...request, model: "m" }) || check({ ...request, path: "/other" })
        || checkResult(request, { ...response, id: "other" })
        || (operation === "response-cancel" && checkResult(request, { ...response, status: "completed" })))
        throw new Error("vLLM response access contract failed");
}
const lookup = { backend: "llama-cpp", operation: "stream-lookup", body: { conversation_ids: ["a"] } };
const control = { backend: "llama-cpp", operation: "stream-control", body: { id: "a", action: "reasoning_end" } };
if (!check(control) || check({ ...control, body: { ...control.body, id: "" } })
    || check({ ...control, body: { ...control.body, action: "other" } })
    || check({ ...control, body: { ...control.body, model: 1 } }))
    throw new Error("llama.cpp stream control contract failed");
const session = { conversation_id: "a", is_done: false, total_bytes: 1, started_at: 1, completed_at: 0 };
const slotRequest = { backend: "llama-cpp", operation: "slot", action: "save",
    parameters: { slot_id: 2, slot_file: "slot.bin" } };
if (!check(slotRequest) || check({ ...slotRequest, parameters: { slot_id: 2 } })
    || check({ ...slotRequest, parameters: { slot_id: 2, slot_file: 1 } })
    || !check({ backend: "llama-cpp", operation: "slots", parameters: { fail_on_no_slot: true } })
    || check({ backend: "llama-cpp", operation: "slots", parameters: { fail_on_no_slot: 1 } }))
    throw new Error("llama.cpp slot input contract failed");
const slotResponse = { id_slot: 2, n_saved: 1, n_written: 10, filename: "slot.bin" };
if (!checkResult(slotRequest, slotResponse) || checkResult(slotRequest, { ...slotResponse, id_slot: 3 })
    || checkResult(slotRequest, { ...slotResponse, filename: "other.bin" }))
    throw new Error("llama.cpp slot response correlation failed");
if (!check(lookup) || !check({ backend: lookup.backend, operation: lookup.operation, body_json: '{"conversation_ids":["a"]}' })
    || check({ ...lookup, body: {} }) || check({ ...lookup, body: { conversation_ids: [""] } })
    || !checkResult(lookup, [session]) || !checkResult(lookup, [])
    || checkResult(lookup, [{ ...session, conversation_id: "b" }]))
    throw new Error("llama.cpp stream lookup contract failed");
const chatStream = { backend: "vllm", operation: "chat" };
if (!check({ ...chatStream, body: { messages: [{ role: "user", content: "hello" }],
    tool_choice: { type: "function", function: { name: "lookup" } } } })
    || check({ ...chatStream, body: { messages: [{ role: "user" }], tool_choice: { function: {} } } })
    || check({ backend: "vllm", operation: "responses", body: { input: "hello", tool_choice: { type: "function" } } })
    || !check({ backend: "vllm", operation: "responses", body: { input: "hello", tool_choice: { type: "function", name: "lookup" } } }))
    throw new Error("vLLM tool choice contract failed");
const completionStream = { backend: "vllm", operation: "generate" };
const completionBytes = 'data: {"choices":[{"index":0,"text":"hello","finish_reason":"stop"}]}\n\ndata: [DONE]\n\n';
if (!checkStream(completionStream, completionBytes)
    || checkStream(completionStream, completionBytes.replace('"text":"hello"', '"text":1'))
    || checkStream(completionStream, completionBytes.replace('data: [DONE]', '')))
    throw new Error("Completion stream contract failed");
const chatBytes = 'data: {"choices":[{"index":0,"delta":{"content":"hello"},"finish_reason":"stop"}]}\n\ndata: [DONE]\n\n';
if (checkStream(chatStream, chatBytes.replace('"finish_reason":"stop"', '"finish_reason":null'))
    || checkStream(chatStream, chatBytes.replace('"index":0', '"index":2'))
    || checkStream(chatStream, chatBytes.replace('data: [DONE]',
        'data: {"choices":[{"index":0,"delta":{"content":"late"}}]}\n\ndata: [DONE]'))
    || checkStream({ ...chatStream, body: { n: 2 } }, chatBytes))
    throw new Error("Chat stream choice termination failed");
const responseStream = { backend: "llama-cpp", operation: "responses" };
const responseBytes = 'event: response.completed\ndata: {"type":"response.completed","response":{"id":"r","output":[]}}\n\n';
const vllmResponseStream = { backend: "vllm", operation: "response-get", body: { response_id: "r", stream: true } };
const vllmResponse = { backend: "vllm", operation: "responses" };
const outputMessage = { type: "message", id: "m", role: "assistant", status: "completed",
    content: [{ type: "output_text", text: "hello", annotations: [] }] };
if (!checkResult(vllmResponse, { id: "r", output: [outputMessage] })
    || checkResult(vllmResponse, { id: "r", output: [{ ...outputMessage, content: [{ type: "output_text", text: 1 }] }] })
    || checkResult(vllmResponse, { id: "r", output: [{ type: "function_call", name: "lookup" }] })
    || !checkResult(vllmResponse, { id: "r", output: [{ type: "future_extension", value: 1 }] }))
    throw new Error("vLLM response output contract failed");
const vllmResponseBytes = [
    { type: "response.output_text.delta", sequence_number: 2, delta: "hello" },
    { type: "response.completed", sequence_number: 3, response: { id: "r", output: [] } }
].map(event => "data: " + JSON.stringify(event) + "\n\n").join("");
if (!checkStream(vllmResponseStream, vllmResponseBytes)
    || checkStream(vllmResponseStream, vllmResponseBytes.replace('"sequence_number":3', '"sequence_number":2'))
    || checkStream(vllmResponseStream, vllmResponseBytes.replace('"delta":"hello"', '"delta":2'))
    || checkStream(vllmResponseStream, vllmResponseBytes.replace('"id":"r"', '"id":"other"'))
    || !checkStream({ ...vllmResponseStream, body: undefined, body_json: JSON.stringify(vllmResponseStream.body) }, vllmResponseBytes))
    throw new Error("vLLM response stream sequence failed");
const ndjson = { backend: "ollama", operation: "generate" };
const ndjsonBytes = '{"model":"m","created_at":"now","response":"hello","done":true}\n';
const nativeChat = { backend: "lm-studio", operation: "chat" };
const llamaCompletion = { backend: "llama-cpp", operation: "completion" };
const llamaBytes = 'data: {"content":"hello","stop":false}\n\ndata: {"content":"","stop":true}\n\n';
const nativeBytes = [
    ["chat.start", { model_instance_id: "m" }],
    ["message.delta", { content: "hello" }],
    ["chat.end", { result: { model_instance_id: "m", output: [{ type: "message", content: "hello" }],
        stats: { input_tokens: 1, total_output_tokens: 1, reasoning_output_tokens: 0,
            tokens_per_second: 1, time_to_first_token_seconds: 0 } } }]
].map(([type, fields]) => "event: " + type + "\ndata: " + JSON.stringify({ type, ...fields }) + "\n\n").join("");
if (!checkStream(chatStream, Buffer.from(chatBytes)) || checkStream(chatStream, chatBytes.split("data: [DONE]")[0])
    || checkStream(chatStream, chatBytes.replace('"index":0', '"index":-1'))
    || !checkStream(responseStream, responseBytes) || checkStream(responseStream, responseBytes.replace("event: response.completed", "event: response.failed"))
    || checkStream(responseStream, responseBytes + responseBytes)
    || !checkStream(ndjson, ndjsonBytes) || checkStream(ndjson, ndjsonBytes.trim())
    || checkStream(ndjson, Buffer.from([0xff])) || checkStream({ backend: "ollama", operation: "models" }, "{}") !== null
    || !checkStream(nativeChat, nativeBytes) || checkStream(nativeChat, nativeBytes.replace('"content":"hello"', '"content":3'))
    || checkStream(nativeChat, nativeBytes.replace("event: chat.start", "event: message.start"))
    || checkStream(nativeChat, nativeBytes.replace('"input_tokens":1', '"input_tokens":-1'))
    || !checkStream(llamaCompletion, llamaBytes) || checkStream(llamaCompletion, llamaBytes.replace('"stop":true', '"stop":false'))
    || checkStream(llamaCompletion, llamaBytes.replace('"content":"hello"', '"content":2')))
    throw new Error("Stream contract failed");
for (const request of [
    { ...chatStream, body: { stream_options: { include_usage: true } } },
    { ...chatStream, body_json: '{"stream_options":{"include_usage":true}}' }
]) {
    const withUsage = chatBytes.replace('data: [DONE]',
        'data: {"choices":[],"usage":{"prompt_tokens":2,"completion_tokens":1,"total_tokens":3}}\n\ndata: [DONE]');
    if (checkStream(request, chatBytes) || !checkStream(request, withUsage)
        || checkStream(request, withUsage.replace('"total_tokens":3', '"total_tokens":4')))
        throw new Error("Stream usage request contract failed");
}
const responseRequest = { backend: "vllm", operation: "responses" };
for (const backend of ["vllm", "text-generation-webui"]) {
    const request = { backend, operation: "generate", body: { n: 2 } };
    const result = { id: "r", model: "m", usage: { prompt_tokens: 2, completion_tokens: 3, total_tokens: 5 },
        choices: [{ index: 0, text: "a" }, { index: 1, text: "b" }] };
    if (!checkResult(request, result) || checkResult(request, { ...result, choices: [result.choices[0]] })
        || checkResult(request, { ...result, choices: [result.choices[0], result.choices[0]] })
        || checkResult(request, { ...result, usage: { ...result.usage, total_tokens: 1 } }))
        throw new Error("Completion choice and usage alignment failed: " + backend);
}
if (!check({ ...responseRequest, prompt: "hello", body: { temperature: 0.5, store: true } })
    || !check({ ...responseRequest, body: { input: [{ role: "user", content: "hello" }], stop: ["end"] } })
    || check({ ...responseRequest, body: { input: "hello", presence_penalty: 3 } })
    || check({ ...responseRequest, body: { input: "hello", stream: "true" } })
    || check({ ...responseRequest, prompt: "hello", body: { input: "different" } })
    || check({ ...responseRequest, body: { temperature: 0.5 } }))
    throw new Error("vLLM Responses input fields failed");
for (const [operation, accepted, rejected] of [
    ["image-models", [{ title: "m", model_name: "m", filename: "m.safetensors", hash: null }], [{ title: "m" }]],
    ["image-loras", [{ name: "l", alias: "l", path: "l", metadata: null }], [{ name: "", alias: "l", path: "l" }]],
    ["image-samplers", [{ name: "s", aliases: [], options: { method: "x" } }], [{ name: "s", aliases: [1], options: {} }]],
    ["image-schedulers", [{ name: "s", label: "S", default_rho: null }], [{ name: "s", label: "S", need_inner_model: 1 }]],
    ["image-upscalers", [{ name: "u", scale: 2 }], [{ name: "u", scale: "2" }]],
    ["image-latent-upscale-modes", [], ["unexpected"]]
]) {
    const request = { backend: "koboldcpp", operation };
    if (!checkResult(request, accepted) || checkResult(request, rejected))
        throw new Error("KoboldCpp catalog contract failed: " + operation);
}
const responseResult = { id: "resp_1", object: "response", status: "completed", output: [
    { type: "message", id: "msg_1", status: "completed", role: "assistant", content: [{ type: "output_text", text: "hello", annotations: [], logprobs: null }] },
    { type: "function_call", call_id: "call_1", name: "lookup", arguments: "{}" }
], usage: { input_tokens: 2, output_tokens: 1, total_tokens: 3 } };
if (!checkResult(responseRequest, responseResult)
    || checkResult(responseRequest, { ...responseResult, id: "" })
    || checkResult(responseRequest, { ...responseResult, output: [{ type: "message", content: [{ type: "output_text", text: 2 }] }] })
    || checkResult(responseRequest, { ...responseResult, usage: { input_tokens: -1 } }))
    throw new Error("Responses field contract failed");
const downloadStatus = { backend: "lm-studio", operation: "model", action: "download-status", body: { job_id: "job/id" } };
if (!check(downloadStatus) || check({ ...downloadStatus, body: { job_id: "../job" } })
    || check({ ...downloadStatus, body: { job_id: "job", extra: true } })
    || !checkResult(downloadStatus, { job_id: "job/id", status: "downloading" })
    || checkResult(downloadStatus, { job_id: "other", status: "downloading" }))
    throw new Error("LM Studio download status contract failed");
const llamaDelete = { backend: "llama-cpp", operation: "model", action: "delete", model: "m" };
const llamaDownload = { backend: "llama-cpp", operation: "model", action: "download", body: { model: "m" } };
if (!check(llamaDelete) || !check({ ...llamaDelete, body: { sidecar: "mmproj" } })
    || check({ ...llamaDelete, body: { model: "m" } }) || check({ ...llamaDelete, body: { sidecar: "unknown" } })
    || !check(llamaDownload) || check({ ...llamaDownload, model: "m" }))
    throw new Error("llama.cpp model input contract failed");
const nativeEmbedding = { backend: "llama-cpp", operation: "embeddings", prompt: "a" };
const nativeSingle = { ...nativeEmbedding, parameters: { http_path: "/embedding" } };
const nativeBatch = { ...nativeEmbedding, parameters: { http_path: "/embeddings" } };
if (!check(nativeSingle) || !check(nativeBatch) || check({ ...nativeEmbedding, parameters: { http_path: "/invalid" } })
    || !checkResult(nativeSingle, [{ embedding: [1, 2] }]) || checkResult(nativeSingle, { embedding: [1, 2] })
    || !checkResult(nativeBatch, [{ index: 0, embedding: [1, 2] }]) || checkResult(nativeBatch, { embedding: [1, 2] }))
    throw new Error("Native embedding path contract failed");
const pooling = { backend: "vllm", operation: "pooling", body: { input: ["a", "b"] } };
const score = { backend: "vllm", operation: "score", body: { queries: ["a", "b"], documents: ["x"] } };
if (!checkResult(score, { data: [{ index: 0, object: "score", score: 0.5 }] })
    || checkResult(score, { data: [{ index: 1, object: "score", score: 0.5 }] })
    || checkResult({ ...score, operation: "generative-score", body: { items: ["a", "b"] } },
        { data: [{ index: 0, object: "score", score: 0.5 }] }))
    throw new Error("Score index contract failed");
if (!checkResult(pooling, { data: [{ index: 1, data: [1] }, { index: 0, data: [2] }] })
    || checkResult(pooling, { data: [{ index: 0, data: [1] }, { index: 0, data: [2] }] })
    || checkResult(pooling, { data: [{ index: 0, data: [1] }] }))
    throw new Error("Pooling index contract failed");
for (const action of ["load", "unload", "sagemaker-load", "sagemaker-unload"]) {
    const request = { backend: "vllm", operation: "lora", action };
    const body = { lora_name: "org/adapter", lora_path: "/models/adapter", load_inplace: false, is_3d_lora_weight: true };
    if (!check({ ...request, body }) || !check({ ...request, body_json: JSON.stringify(body) })
        || check({ ...request, body: { ...body, load_inplace: 1 } })
        || check({ ...request, body: { ...body, is_3d_lora_weight: "false" } }))
        throw new Error("vLLM LoRA flag contract failed " + action);
    if (action.endsWith("load") && !action.endsWith("unload")
        && check({ ...request, body: { lora_name: "adapter" } }))
        throw new Error("vLLM LoRA path required " + action);
}
const llamaLora = { backend: "llama-cpp", operation: "lora", action: "set" };
if (!check({ ...llamaLora, body: [] }) || !check({ ...llamaLora, body_json: '[{"id":0,"scale":-0.5}]' })
    || check({ ...llamaLora, body: [{ id: -1, scale: 1 }] })
    || check({ ...llamaLora, body: [{ id: 1, scale: "1" }] })
    || check({ ...llamaLora, body: [{ scale: 1 }] }))
    throw new Error("llama.cpp LoRA settings contract failed");
const sageUnload = { backend: "vllm", operation: "lora", action: "sagemaker-unload" };
for (const name of [".", "..", "a/../b", "a/./b", ...[92, 10, 127].flatMap(c => ["a" + String.fromCharCode(c) + "b", "a" + String.fromCharCode(c)])])
    if (check({ ...sageUnload, body: { lora_name: name } }))
        throw new Error("Unsafe SageMaker adapter segment accepted");
const weightFinish = { backend: "vllm", operation: "server-action", action: "finish-weight-update" };
for (const [operation, field, value] of [["web-search", "query", "hello"], ["web-fetch", "url", "https://example.com/"]]) {
    const request = { backend: "ollama", operation, parameters: { web_target: "local", [field]: value } };
    if (!check(request) || check({ ...request, api_key: "fixture" })
        || check({ ...request, parameters: { ...request.parameters, web_target: "invalid" } })
        || check({ ...request, host: "bad host" })
        || check({ ...request, host: "https://example.com\n", api_key: "fixture", parameters: { [field]: value } })
        || check({ ...request, parameters: { [field]: value } })
        || !check({ ...request, host: "https://example.com", api_key: "fixture", parameters: { [field]: value } })
        || check({ ...request, host: "http://example.com", api_key: "fixture", parameters: { [field]: value } })
        || (operation === "web-fetch" && check({ ...request, parameters: { ...request.parameters, url: "file:///tmp/a" } }))
        || (operation === "web-search" && check({ ...request, parameters: { ...request.parameters, max_results: 11 } })))
        throw new Error("Ollama local web contract failed: " + operation);
}
const serverRequest = action => ({ backend: "vllm", operation: "server-action", action });
for (const [action, good, bad] of [
    ["run", { stage_input: {}, replica_id: 0 }, { stage_input: {}, replica_id: -1 }],
    ["scale-elastic-ep", { new_data_parallel_size: 1, drain_timeout: 1 }, { new_data_parallel_size: 1, drain_timeout: 0 }],
    ["fault-tolerance-apply", { instruction: "retry", request_id: "r", params: { abort: true } },
        { instruction: "retry", request_id: "r", params: { abort: 1 } }],
    ["fault-tolerance-apply", { instruction: "scale_down", request_id: "r" }, { instruction: "retry" }],
    ["collective-rpc", { method: "m", args: [], kwargs: {}, timeout: null }, { method: "m", timeout: -1 }],
    ["collective-rpc", { method: "m" }, { method: "m", args: {} }],
    ["weight-checker", { action: "compare", baseline: { tensor: "a".repeat(64) } }, { action: "compare" }],
    ["weight-checker", { action: "checksum" }, { action: "checksum", baseline: {} }],
    ["weight-checker", { action: "compare", baseline: {} }, { action: "compare", baseline: { tensor: "bad" } }]
]) {
    const request = serverRequest(action);
    if (!check({ ...request, body: good }) || !check({ ...request, body_json: JSON.stringify(good) })
        || check({ ...request, body: bad }) || check({ ...request, body_json: JSON.stringify(bad) }))
        throw new Error("vLLM server input contract failed: " + action);
}
if (!check(weightFinish) || !check({ ...weightFinish, body: { weight_version: "v1" } })
    || check({ ...weightFinish, body: { weight_version: "" } })
    || check({ ...weightFinish, body: { weight_version: 1 } })
    || check({ ...weightFinish, body_json: '{"weight_version":""}' }))
    throw new Error("Weight finish contract failed");
const billing = { backend: "text-generation-webui", operation: "billing" };
if (!check({ ...billing, parameters: { billing_start_date: "2024-02-29" } })
    || check({ ...billing, parameters: { billing_start_date: "2025-02-29" } })
    || check({ ...billing, parameters: { billing_end_date: "2026-13-01" } }))
    throw new Error("Billing calendar date contract failed");
const lmChat = { backend: "lm-studio", operation: "chat", parameters: { http_path: "/api/v0/chat/completions" },
    body: { model: "m", messages: [{ role: "user", content: "hello" }] } };
const lmModels = { backend: "lm-studio", operation: "models", parameters: { http_path: "/v1/models" } };
if (!check(lmChat) || check({ ...lmChat, parameters: { http_path: "/api/v1/chat" } })
    || check({ ...lmModels, parameters: { http_path: "/invalid" } })
    || !checkResult(lmChat, { choices: [{ message: { role: "assistant", content: "hello" } }] })
    || checkResult(lmChat, { output: [] })
    || !checkResult(lmModels, { object: "list", data: [{ id: "m" }] })
    || checkResult(lmModels, { models: [] }))
    throw new Error("LM Studio path contract failed");
const systemRequest = { backend: "lm-studio", operation: "systemone", body: { questions: { a: {}, b: {} } } };
const decisionRequest = { backend: "lm-studio", operation: "decision", body: { questions: [{}, {}] } };
if (!checkResult(systemRequest, { answers: { a: {}, b: {} } }) || checkResult(systemRequest, { answers: { a: {} } })
    || !checkResult(decisionRequest, { answers: [{}, {}] }) || checkResult(decisionRequest, { answers: [{}] }))
    throw new Error("Decision answer relation check failed");
const moderationRequest = { backend: "text-generation-webui", operation: "moderations", body: { input: ["a", "b"] } };
const moderation = { flagged: false, categories: { test: false }, category_scores: { test: 0 } };
if (!checkResult(moderationRequest, { results: [moderation] })
    || !checkResult(moderationRequest, { results: [moderation, moderation] })
    || checkResult(moderationRequest, { results: [{ ...moderation, flagged: true }] })
    || checkResult(moderationRequest, { results: [{ ...moderation, category_scores: { test: 0.5 } }] }))
    throw new Error("Moderation relation check failed");
const binaryAction = { backend: "vllm", operation: "lora", action: "load" };
if (checkResult(binaryAction, {}) !== null || checkResult({ ...binaryAction, action: "unknown" }, {}) !== null
    || checkResult({ backend: "koboldcpp", operation: "kc-generation" }, {}) !== null
    || check({ backend: "koboldcpp", operation: "kc-generation" }))
    throw new Error("Non-JSON or missing action response accepted");
if (!checkResult(embeddingRequest, { model: "m", embeddings: [[1, 2], [3, 4]] })
    || checkResult(embeddingRequest, { model: "m", embeddings: [[1, 2]] })
    || checkResult(embeddingRequest, { model: "m", embeddings: [[1], [2, 3]] })
    || checkResult({ backend: "ollama", operation: "embeddings", inputs_json: '["a","b"]' },
        { model: "m", embeddings: [[1, 2]] }))
    throw new Error("Embedding relation check failed");
const batchRequest = { backend: "vllm", operation: "batch-chat", body: { messages: [[], []] } };
const choice = index => ({ index, message: { role: "assistant" } });
if (!checkResult(batchRequest, { choices: [choice(1), choice(0)] })
    || checkResult(batchRequest, { choices: [choice(0), choice(0)] })
    || checkResult(batchRequest, { choices: [choice(0)] }))
    throw new Error("Batch relation check failed");
const rankRequest = { backend: "llama-cpp", operation: "rerank", body_json: '{"documents":["a","b"]}' };
if (!checkResult(rankRequest, [{ index: 1, score: 0.5 }])
    || checkResult(rankRequest, [{ index: 2, score: 0.5 }])
    || checkResult(rankRequest, [{ index: 1, score: 0.5 }, { index: 1, score: 0.2 }]))
    throw new Error("Ranking relation check failed");
const segmentImage = { backend: "vllm", operation: "image-segment" };
const videoJob = { backend: "vllm", operation: "video-get", parameters: { video_id: "job" } };
if (!check(videoJob) || check({ ...videoJob, parameters: { video_id: ".." } })
    || check({ ...videoJob, parameters: {} }) || !checkResult(videoJob, { id: "job", status: "completed" })
    || checkResult(videoJob, { id: "other", status: "completed" })
    || !check({ backend: "vllm", operation: "video", body: { prompt: "test" } })
    || check({ backend: "vllm", operation: "video", body: { prompt: "" } })
    || check({ backend: "vllm", operation: "video", body: { prompt: "test", source_video: "file" } }))
    throw new Error("Video job contract failed");
const segmentInput = { backend: "vllm", operation: "image-segment", parameters: { image: "i.png" }, media: { "i.png": "YQ==" } };
const videoInput = { backend: "vllm", operation: "video-segment", parameters: { video: "v.mp4" }, media: { "v.mp4": "YQ==" } };
const depthInput = { ...videoInput, operation: "video-depth" };
const bodiesInput = { ...videoInput, operation: "video-bodies" };
if (!check({ ...segmentInput, body: { boxes: [[0, 0, 1, 1]], box_labels: [1] } })
    || check({ ...segmentInput, body: { boxes: [[0, 0, 1, 1]], box_labels: [1, 0] } })
    || check({ ...segmentInput, body: { prompt: "x", score_threshold: 2 } })
    || check({ ...videoInput, body: { prompts: [] } })
    || check({ ...depthInput, body: { input_size: 15 } })
    || check({ ...depthInput, body: { max_res: 0 } })
    || !check({ ...bodiesInput, body: { frames: [{ frame_index: 0, instances: [{ id: 1, box: [0, 0, 1, 1] }] }] } })
    || check({ ...bodiesInput, body: { frames: [{ frame_index: 0, instances: [
        { id: 1, box: [0, 0, 1, 1] }, { id: 1, box: [0, 0, 1, 1] }] }] } }))
    throw new Error("Segmentation and video input correlation failed");
const bodyRequest = { backend: "vllm", operation: "video-bodies",
    body: { frames: [{ frame_index: 0, instances: [{ id: 5 }] }], return_vertices: true } };
const rig = { id: 5, box: [0, 0, 2, 2], focal_length: 1, camera_translation: [0, 0, 1],
    keypoints_3d: Array.from({ length: 70 }, () => [0, 0, 0]), keypoints_2d: Array.from({ length: 70 }, () => [0, 0]),
    global_rotation: [0, 0, 0], body_pose: Array(133).fill(0), hand_pose: Array(108).fill(0),
    shape: Array(45).fill(0), scale: Array(28).fill(0) };
const bodyResponse = { metadata: { created: 1, model: "m", width: 2, height: 2, num_frames: 1, fps: null,
    keypoint_names: Array(70).fill("point"), skeleton: [[0, 69]], convention: "mhr",
    frames: [{ frame_index: 0, bodies: [rig] }] }, vertices_base64: Buffer.from([80, 75, 3, 4]).toString("base64") };
if (!checkResult(bodyRequest, bodyResponse) || checkResult(bodyRequest, { ...bodyResponse, vertices_base64: "" })
    || checkResult(bodyRequest, { ...bodyResponse, metadata: { ...bodyResponse.metadata, skeleton: [[0, 70]] } })
    || checkResult(bodyRequest, { ...bodyResponse, metadata: { ...bodyResponse.metadata,
        frames: [{ frame_index: 0, bodies: [{ ...rig, id: 6 }] }] } })
    || checkResult(bodyRequest, { ...bodyResponse, metadata: { ...bodyResponse.metadata,
        frames: [{ frame_index: 0, bodies: [{ ...rig, body_pose: [] }] }] } }))
    throw new Error("Video bodies correlation failed");
const fileBodyRequest = { backend: "vllm", operation: "video-bodies", parameters: { frames: "frames.json" },
    media: { "frames.json": Buffer.from(JSON.stringify(bodyRequest.body.frames)).toString("base64") },
    body: { return_vertices: true } };
if (!checkResult(fileBodyRequest, bodyResponse) || checkResult(fileBodyRequest, { ...bodyResponse,
    metadata: { ...bodyResponse.metadata, frames: [{ frame_index: 0, bodies: [{ ...rig, id: 6 }] }] } }))
    throw new Error("Video bodies file correlation failed");
const depthRequest = { backend: "vllm", operation: "video-depth", body: { frame_stride: 2, return_depth: true } };
const depthResponse = { metadata: { created: 1, model: "m", width: 2, height: 2, num_frames: 2, fps: 12,
    metric: false, depth_min: 0, depth_max: 1, frame_indices: [0, 2] },
    video_base64: Buffer.from("0000ftyp0000").toString("base64"), depth_base64: Buffer.from([80, 75, 3, 4]).toString("base64") };
if (!checkResult(depthRequest, depthResponse)
    || checkResult(depthRequest, { ...depthResponse, depth_base64: "" })
    || checkResult(depthRequest, { ...depthResponse, video_base64: "AAAA" })
    || checkResult(depthRequest, { ...depthResponse, metadata: { ...depthResponse.metadata, frame_indices: [0, 1] } })
    || checkResult(depthRequest, { ...depthResponse, metadata: { ...depthResponse.metadata, depth_min: 2 } })
    || checkResult(depthRequest, { ...depthResponse, metadata: { ...depthResponse.metadata,
        cameras: { convention: "opencv", intrinsics: [], extrinsics: [] } } }))
    throw new Error("Video depth correlation failed");
const pngMask = Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]).toString("base64");
const imageSegment = { created: 1, width: 2, height: 2, mask_format: "png",
    data: [{ score: 0.5, box: [0, 0, 2, 2], mask: pngMask }] };
const rleSegment = { ...imageSegment, mask_format: "rle",
    data: [{ ...imageSegment.data[0], mask: { size: [2, 2], counts: [0, 4] } }] };
if (!checkResult(segmentImage, imageSegment)
    || checkResult(segmentImage, { ...imageSegment, data: [{ ...imageSegment.data[0], mask: "AAAA" }] })
    || checkResult(segmentImage, rleSegment)
    || !checkResult({ ...segmentImage, body: { mask_format: "rle" } }, rleSegment)
    || checkResult({ ...segmentImage, body: { mask_format: "rle" } },
        { ...rleSegment, data: [{ ...rleSegment.data[0], mask: { size: [2, 2], counts: [3] } }] })
    || checkResult(segmentImage, { ...imageSegment, data: [{ ...imageSegment.data[0], box: [0, 0, 3, 2] }] }))
    throw new Error("Image segmentation correlation failed");
const segmentVideo = { backend: "vllm", operation: "video-segment", body: { mask_video: true } };
const mp4Mask = Buffer.from("0000ftyp0000").toString("base64");
const videoSegment = { created: 1, model: "m", width: 2, height: 2, num_frames: 1, fps: 1,
    objects: [{ id: 2, prompt: "object", mask_video: mp4Mask }],
    frames: [{ frame_index: 0, instances: [{ ...rleSegment.data[0], id: 2 }] }] };
if (!checkResult(segmentVideo, videoSegment)
    || checkResult(segmentVideo, { ...videoSegment, fps: 0 })
    || checkResult(segmentVideo, { ...videoSegment, frames: [] })
    || checkResult(segmentVideo, { ...videoSegment, objects: [{ id: 2, prompt: "object", mask_video: null }] })
    || checkResult(segmentVideo, { ...videoSegment, objects: [...videoSegment.objects, ...videoSegment.objects] })
    || checkResult(segmentVideo, { ...videoSegment, frames: [{ frame_index: 0,
        instances: [{ ...videoSegment.frames[0].instances[0], id: 3 }] }] }))
    throw new Error("Video segmentation correlation failed");
const speechRequest = { backend: "vllm", operation: "speech-batch", body: { items: [{}] } };
const speechResult = { id: "b", total: 1, succeeded: 0, failed: 1,
    results: [{ index: 0, status: "error", error: "failed" }] };
if (!checkResult(speechRequest, speechResult) || checkResult(speechRequest, { ...speechResult, failed: 0 })
    || checkResult(speechRequest, { ...speechResult, total: 2 }))
    throw new Error("Speech batch relation check failed");
const speechSuccess = { id: "b", total: 2, succeeded: 1, failed: 1, results: [
    { index: 0, status: "success", audio_data: "YQ==", media_type: "audio/wav",
        usage: { input_tokens: 3, output_tokens: 2, total_tokens: 5, input_token_details: { text_tokens: 2, audio_tokens: 1 } } },
    { index: 1, status: "error", error: "empty input" }
] };
const speechBatch = { ...speechRequest, body: { items: [{ input: "hello" }, { input: "" }] } };
if (!checkResult(speechBatch, speechSuccess)
    || checkResult(speechBatch, { ...speechSuccess, results: [...speechSuccess.results].reverse() })
    || checkResult(speechBatch, { ...speechSuccess, results: [{ ...speechSuccess.results[0], audio_data: "invalid" }, speechSuccess.results[1]] })
    || checkResult(speechBatch, { ...speechSuccess, results: [{ ...speechSuccess.results[0],
        usage: { ...speechSuccess.results[0].usage, total_tokens: 4 } }, speechSuccess.results[1]] }))
    throw new Error("Speech batch audio and usage contract failed");
const responseForms = new Set(["operation_specific", "server_bytes", "callback_bytes", "empty", "raw_media_bytes",
    "raw_text", "base64_file_array", "base64_audio_array", "json_base64_vertices", "json_base64_video_depth",
    "status_text", "text_or_empty", "null_or_empty", "base64_named_file_array", "binary_or_operation_specific"]);
for (const route of load("index.json").routes) {
    if (!responseForms.has(route.response) || (route.response === "operation_specific"
        && !route.response_schema && !route.action_response_schemas && !route.action_response_forms))
        throw new Error("Missing response contract " + route.backend + "/" + route.operation);
    for (const action of route.actions) {
        if (!route.action_response_schemas?.[action] && !route.action_response_forms?.[action])
            throw new Error("Missing action response contract " + route.backend + "/" + route.operation + "/" + action);
        if (!route.action_effects?.[action])
            throw new Error("Missing action effects " + route.backend + "/" + route.operation + "/" + action);
    }
    for (const [action, form] of Object.entries(route.action_response_forms || {})) {
        if (!route.actions.includes(action) || !["raw_media_bytes", "empty", "server_bytes", "callback_bytes"].includes(form)
            || route.action_response_schemas?.[action])
            throw new Error("Invalid action response form " + route.backend + "/" + action);
    }
    for (const [action, rule] of Object.entries(route.action_response_schemas || {})) {
        if (!route.actions.includes(action) || !rule.type && !rule.anyOf)
            throw new Error("Invalid action response schema " + route.backend + "/" + action);
    }
    for (const [action, effect] of Object.entries(route.action_effects || {})) {
        if (!route.actions.includes(action) || !["read_only", "may_change_server_state", "operation_dependent"].includes(effect))
            throw new Error("Invalid action effect " + route.backend + "/" + route.operation + "/" + action);
    }
}
for (const port of ["1", "00001", "65535"]) if (!check({ backend: "ollama", operation: "models", port }))
    throw new Error("Valid port rejected");
for (const port of ["0", "00000", "65536", "99999", "100000"]) if (check({ backend: "ollama", operation: "models", port }))
    throw new Error("Invalid port accepted");
if (!check({ backend: "llama-cpp", operation: "apply-template", body_json: '{"messages":[]}' })
    || !check({ backend: "ollama", operation: "model", action: "copy", body_json: '{"source":"a","destination":"b"}' })
    || check({ backend: "ollama", operation: "model", action: "copy" })) throw new Error("JSON body alternatives failed");
if (!check({ backend: "comfyui", operation: "comfy", action: "user-create", body_json: '{"username":"user"}' })
    || check({ backend: "comfyui", operation: "comfy", action: "user-create", body_json: '{"username":""}' })
    || check({ backend: "comfyui", operation: "comfy", action: "user-create", body_json: '{' }))
    throw new Error("JSON body validation failed");
for (const [field, good, bad] of [
    ["headers_json", '{"X-Test":"value"}', '{"X-Test":1}'],
    ["inputs_json", '["a","b"]', '["a",1]'],
    ["tokens_json", '[1,2]', '[1,"2"]']
]) {
    const request = { backend: "llama-cpp", operation: "request", path: "/test" };
    if (!check({ ...request, [field]: good }) || check({ ...request, [field]: bad })
        || check({ ...request, [field]: "{" })) throw new Error("JSON field validation failed " + field);
}
if (check({ backend: "llama-cpp", operation: "request", path: "/test", body_json: '{"a":{"x":1,"\\u0078":2}}' })
    || !check({ backend: "llama-cpp", operation: "request", path: "/test", body_json: '{"a":[{"x":1},{"x":2}],"b":"\\\"x\\\""}' }))
    throw new Error("Duplicate JSON key validation failed");
const transcription = { backend: "vllm", operation: "transcribe" };
if (checkResult({ ...transcription, body: { response_format: "text" } }, "hello") !== null
    || !checkResult(transcription, { text: "hello", words: [{ word: "hello", start: 0, end: 1 }] })
    || checkResult(transcription, { text: "hello", words: [{ word: "hello", start: 2, end: 1 }] })
    || checkResult({ ...transcription, body_json: '{"response_format":"srt"}' }, "subtitle") !== null)
    throw new Error("Transcription format or timing contract failed");
const imageEdit = { backend: "vllm", operation: "image-edit", body: { prompt: "edit" }, media: { "input.png": "YQ==" } };
if (!check({ ...imageEdit, parameters: { image: "input.png" } })
    || check({ ...imageEdit, parameters: { image: "missing.png" } })
    || check({ ...imageEdit, parameters: { images: ["missing.png"] } })
    || check({ ...imageEdit, parameters: { uploads: ["file=missing.png"] } }))
    throw new Error("Media reference validation failed");
if (!check({ ...transcription, data_base64: "YQ==", filename: "audio.wav" })
    || ["", "abc", "!!!!", "Y=Q=", "YQ==\n"].some(data_base64 => check({ ...transcription, data_base64 }))
    || check({ backend: "ollama", operation: "models", data_base64: "YQ==" })
    || check({ backend: "ollama", operation: "models", filename: "audio.wav" })
    || check({ backend: "vllm", operation: "image-edit", media: { "image.png": "!!!!" } }))
    throw new Error("Binary input validation failed");
// Exercise media sizes used by audio and images as well as invalid padding.
const largeMedia = "A".repeat(8 * 1024 * 1024);
if (!check({ ...transcription, data_base64: largeMedia }) ||
    ["A===", "=AAA", "AA=A", "AAA", "AAAA=", "AA==\n"].some(data_base64 =>
        check({ ...transcription, data_base64 })))
    throw new Error("Base64 length or padding validation failed");
for (const operation of ["generate", "responses"]) {
    const key = operation === "generate" ? "prompt" : "input";
    const request = { backend: "ollama", operation, model: "m", prompt: "hello" };
    if (!check({ ...request, body: { model: "m", [key]: "hello" } })
        || check({ ...request, body: { model: "other" } })
        || check({ ...request, body_json: JSON.stringify({ [key]: "other" }) }))
        throw new Error("Conflicting input validation failed " + operation);
}
for (const [operation, good, bad] of [
    ["image-result", { genkey: "key" }, { genkey: "key", extra: true }],
    ["music-prepare", { prompt: "melody" }, {}],
    ["music", { prompt: "melody", response_format: "wav" }, { response_format: "ogg" }]
]) {
    const request = { backend: "koboldcpp", operation };
    if (!check({ ...request, body_json: JSON.stringify(good) }) || check({ ...request, body: bad }))
        throw new Error("KoboldCpp body validation failed " + operation);
}
for (const action of ["check", "logprobs"]) {
    const request = { backend: "koboldcpp", operation: "kc-generation", action };
    if (!check(request) || !check({ ...request, body: { genkey: "key" } }) || check({ ...request, body: {} }))
        throw new Error("KoboldCpp generation validation failed " + action);
}
for (const [action, body, expected] of [
    ["user-create", { username: "user" }, true],
    ["user-create", { username: "" }, false],
    ["user-create", { username: "user", extra: 1 }, false],
    ["history-update", { clear: false }, true],
    ["history-update", { delete: ["prompt"] }, true],
    ["history-update", {}, false],
    ["history-update", { delete: [""] }, false],
    ["history-update", { clear: "true" }, false],
    ["queue-update", {}, false],
    ["userdata-list", { dir: "folder", recurse: true }, true],
    ["userdata-list", { dir: "folder", path: "other" }, false],
    ["userdata-list-v2", { path: "folder" }, true],
    ["userdata-list-v2", { recurse: true }, false],
    ["upload-mask", { original_ref: { filename: "image.png", subfolder: "folder" } }, true],
    ["upload-mask", { original_ref: { filename: "../image.png" } }, false],
    ["upload-mask", { original_ref: { filename: "image.png", subfolder: "/folder" } }, false],
    ["upload-image", { original_ref: {} }, false]
]) {
    if (check({ backend: "comfyui", operation: "comfy", action, body }) !== expected)
        throw new Error("Invalid ComfyUI request contract " + action);
}
for (const [index, request] of examples.entries()) {
    const prepared = { ...request };
    if (request.operation === "admin-state") prepared.api_key = "fixture";
    if (request.media) prepared.media = Object.fromEntries(Object.entries(request.media)
        .map(([name, value]) => [name, value.startsWith("@file:") ? "YQ==" : value]));
    if (request.data_base64?.startsWith("@file:")) prepared.data_base64 = "YQ==";
    if (!check(prepared)) throw new Error("Invalid SDK example at line " + (index + 1));
    if (check({ ...request, operation: "unknown-operation" })) throw new Error("Unknown operation accepted");
    if (check({ ...request, connect_timeout: 0 })) throw new Error("Invalid timeout accepted");
    if (check({ ...request, parameters: { unknown_parameter: true } })) throw new Error("Unknown parameter accepted");
}
for (const request of [
    { backend: "ollama", operation: "models", body: {}, body_json: "{}" },
    { backend: "ollama", operation: "models", headers: {}, headers_json: "{}" },
    { backend: "llama-cpp", operation: "slot", action: "save", parameters: { slot_id: -1 } },
    { backend: "ollama", operation: "model", action: "unknown" },
    { backend: "llama-cpp", operation: "vertex-predict", body: { instances: [{}] } },
    { backend: "vllm", operation: "score", body: { queries: [], documents: ["x"] } },
    { backend: "vllm", operation: "generative-score", body: { query: "x", items: ["y"] } },
    { backend: "vllm", operation: "token-generation", body: { token_ids: [1], sampling_params: {}, stream: true } },
    { backend: "vllm", operation: "server-action", action: "set-weight-version", body: {} },
    { backend: "vllm", operation: "decision", body: { model: "m", input: "x", questions: [{ type: "choice", instructions: "x", choices: [{ value: "one" }] }] } },
    { backend: "vllm", operation: "decision", body: { model: "m", input: "x", questions: [{ type: "score", instructions: "x" }] } },
    { backend: "vllm", operation: "decision", body: { model: "m", input: [{ role: "assistant", content: "x" }], questions: [{ type: "predicate", instructions: "x" }] } },
    { backend: "koboldcpp", operation: "json-to-grammar", body: { type: "object" } },
    { backend: "ollama", operation: "models", media: { "../secret": "YQ==" } }
]) if (check(request)) throw new Error("Invalid request accepted " + JSON.stringify(request));
const routes = load("index.json").routes;
const usageRequest = { backend: "ollama", operation: "usage", parameters: {
    usage_range: "24h", usage_scope: "team", usage_group_by: "model" } };
const usageResult = { range: "24h", scope: "team", granularity: "hour", group_by: "model",
    from: "aZ", until: "bZ", totals: { request_count: 0, groups: [] }, buckets: [] };
if (!checkResult(usageRequest, usageResult)
    || checkResult(usageRequest, { ...usageResult, range: "7d" })
    || checkResult(usageRequest, { ...usageResult, scope: "self" })
    || checkResult(usageRequest, { ...usageResult, granularity: "day" })
    || checkResult(usageRequest, { ...usageResult, totals: { request_count: 0 } })
    || checkResult(usageRequest, { ...usageResult, buckets: [{ from: "aZ", until: "bZ", request_count: 0 }] }))
    throw new Error("Ollama usage request/response correlation failed");
const serverActions = routes.find(r => r.backend === "vllm" && r.operation === "server-action").action_response_schemas;
for (const [action, body, good, bad] of [
    ["fault-tolerance-apply", { request_id: "r" }, { message: "ok", request_id: "r" }, { message: "ok", request_id: "other" }],
    ["set-weight-version", { new_version: "v1" }, { success: true, new_version: "v1" }, { success: true, new_version: "v2" }],
    ["weight-checker", { action: "checksum" }, { checksums: {} }, { status: "reset" }],
    ["weight-checker", { action: "reset" }, { status: "reset" }, { match: true, mismatches: [] }],
    ["weight-checker", { action: "compare", baseline: {} }, { match: false, mismatches: ["tensor"] }, { match: true, mismatches: ["tensor"] }]
]) {
    const request = { backend: "vllm", operation: "server-action", action };
    for (const input of [{ ...request, body }, { ...request, body_json: JSON.stringify(body) }])
        if (!checkResult(input, good) || checkResult(input, bad)) throw new Error("vLLM response correlation failed: " + action);
}
const comfyActions = routes.find(r => r.backend === "comfyui" && r.operation === "comfy").action_response_schemas;
const lmActions = routes.find(r => r.backend === "lm-studio" && r.operation === "model").action_response_schemas;
const ollamaActions = routes.find(r => r.backend === "ollama" && r.operation === "model").action_response_schemas;
const kcAdmin = routes.find(r => r.backend === "koboldcpp" && r.operation === "admin-state").action_response_schemas;
const kcServer = routes.find(r => r.backend === "koboldcpp" && r.operation === "server-feature").action_response_schemas;
const kcGeneration = routes.find(r => r.backend === "koboldcpp" && r.operation === "kc-generation").action_response_schemas;
const llamaModel = routes.find(r => r.backend === "llama-cpp" && r.operation === "model").action_response_schemas;
const llamaSlot = routes.find(r => r.backend === "llama-cpp" && r.operation === "slot").action_response_schemas;
const tgModel = routes.find(r => r.backend === "text-generation-webui" && r.operation === "model").action_response_schemas;
const sdActions = routes.find(r => r.backend === "stable-diffusion-webui" && r.operation === "stable-diffusion-api").action_response_schemas;
for (const [rules, action, good, bad] of [
    [sdActions, "samplers", [{ name: "Euler", aliases: [], options: {} }], [{ name: "Euler" }]],
    [sdActions, "progress", { progress: 0, eta_relative: 0, state: {} }, { progress: "0" }],
    [sdActions, "embeddings", { loaded: {}, skipped: {} }, { loaded: [] }],
    [llamaModel, "load", { success: true }, { success: false }],
    [llamaSlot, "save", { id_slot: 0, n_saved: 1, n_written: 2, filename: "slot" }, { id_slot: 0 }],
    [llamaSlot, "erase", { id_slot: 0, n_erased: 1 }, { id_slot: 0, n_erased: -1 }],
    [tgModel, "load", "OK", { status: "OK" }],
    [kcAdmin, "check", { success: true, old_states: [{ tokens: 2, size: 3 }] }, { success: false }],
    [kcServer, "server-saves-load", { success: true, data: null }, { success: true, data: {} }],
    [kcServer, "shared-story-status", { turn_major: 1, turn_minor: 0, idle: true, data_format: "json" }, { idle: true }],
    [kcGeneration, "abort", { success: "true", done: "false" }, { success: true, done: false }],
    [kcGeneration, "logprobs", { logprobs: null }, { logprobs: [] }],
    [lmActions, "load", { type: "llm", instance_id: "m", load_time_seconds: 0, status: "loaded" }, { status: "loaded" }],
    [lmActions, "download", { status: "already_downloaded" }, { status: "already_downloaded", job_id: "x" }],
    [lmActions, "download-status", { job_id: "x", status: "completed", completed_at: "now" }, { job_id: "x", status: "completed" }],
    [ollamaActions, "copy", null, { status: "failed" }],
    [ollamaActions, "pull", { status: "success" }, { status: "downloading" }]
]) if (!valid(good, rules[action], rules[action]) || valid(bad, rules[action], rules[action]))
    throw new Error("Invalid model action response " + action);
for (const [action, good, bad] of [
    ["asset-hash-exists", { exists: true }, { exists: 1 }],
    ["asset-list", { assets: [], total: 0, has_more: false }, { assets: [{}], total: 1, has_more: false }],
    ["asset-tags-add", { added: [], already_present: [], total_tags: [] }, { added: [] }],
    ["asset-seed", { status: "started" }, { status: "completed", progress: {}, errors: [] }],
    ["asset-prune", { status: "completed", marked: 0 }, { status: "completed", marked: -1 }],
    ["models-experimental", [{ name: "m", folders: [], extensions: [] }], [{ name: "m" }]]
]) if (!comfyActions[action] || !valid(good, comfyActions[action], comfyActions[action])
    || valid(bad, comfyActions[action], comfyActions[action])) throw new Error("Invalid ComfyUI action response " + action);
for (const [action, good, bad] of [
    ["version", { version: "1" }, { version: "" }],
    ["pause", { status: "paused" }, { status: "resumed" }],
    ["wake-up", { status: "awake", tags: null }, { status: "awake", tags: [1] }],
    ["fault-tolerance-status", { schema_version: 1, total_engines: 1, engines: [{ id: 0, status: "healthy" }] },
        { schema_version: 2, total_engines: 1, engines: [] }],
    ["weight-checker", { checksums: { a: "a".repeat(64) } }, { checksums: { a: "bad" } }]
]) if (!serverActions[action] || !valid(good, serverActions[action], serverActions[action])
    || valid(bad, serverActions[action], serverActions[action])) throw new Error("Invalid server action response " + action);
const responseCases = [
    ["koboldcpp", "mcp", { jsonrpc: "2.0", id: 1, result: { tools: [{ name: "x", inputSchema: {} }] } },
        { jsonrpc: "2.0", id: 1, result: { tools: [] }, error: { code: 1, message: "x" } }],
    ["koboldcpp", "mcp", { jsonrpc: "2.0", id: "x", error: { code: -1, message: "failed" } },
        { jsonrpc: "2.0", id: "x", error: { code: "1", message: "failed" } }],
    ["ollama", "usage", { range: "24h", scope: "self", granularity: "hour", from: "aZ", until: "bZ",
        totals: { request_count: 1 }, buckets: [] }, { range: "24h", scope: "self", granularity: "hour",
        from: "aZ", until: "bZ", group_by: "model", totals: { request_count: 1 }, buckets: [] }],
    ["ollama", "balance", { included: { session: { remaining_percent: 50, resets_at: "aZ" } },
        purchased: { balance_usd: 0 } }, { included: { session: { remaining_percent: 101, resets_at: "aZ" } },
        purchased: { balance_usd: 0 } }],
    ["ollama", "account", { error: "unauthorized", signin_url: "https://ollama.com/connect?x" },
        { error: "unauthorized", signin_url: "http://example.com" }],
    ["ollama", "web-search", { results: [{ title: "x" }] }, { results: [{ title: 1 }] }],
    ["ollama", "web-fetch", { links: ["x"] }, { links: [1] }],
    ["ollama", "blob-check", { exists: false }, { exists: 0 }],
    ["llama-cpp", "slots", [{ id: 0, is_processing: false }], [{ id: -1, is_processing: false }]],
    ["llama-cpp", "slot", { id_slot: 0, n_saved: 1, n_written: 10, filename: "slot.bin" },
        { id_slot: 0, n_saved: 1, filename: "slot.bin" }],
    ["llama-cpp", "slot", { id_slot: 0, n_restored: 1, n_read: 10, filename: "slot.bin" },
        { id_slot: 0, n_restored: -1, n_read: 10, filename: "slot.bin" }],
    ["llama-cpp", "slot", { id_slot: 0, n_erased: 1 }, { id_slot: 0, n_erased: -1 }],
    ["llama-cpp", "stream-control", { success: true }, { success: "true" }],
    ["llama-cpp", "stream-lookup", [{ conversation_id: "a", is_done: false, total_bytes: 1,
        started_at: 1, completed_at: 0 }], [{ conversation_id: "a", is_done: false }]],
    ["koboldcpp", "image-progress", { progress: 0.5, eta_relative: 1, state: {} }, { progress: 2, eta_relative: 1, state: {} }],
    ["koboldcpp", "reload-config", { success: true }, { success: false }],
    ["koboldcpp", "generate", { results: [{ text: "hello" }] }, { results: [{}] }],
    ["vllm", "generate", { model: "m", usage: { prompt_tokens: 1, completion_tokens: 1, total_tokens: 2 },
        choices: [{ index: 0, text: "hello" }] }, { choices: [] }],
    ["llama-cpp", "completion", { content: "hello", stop: true }, { content: 1 }],
    ["ollama", "chat", { model: "m", created_at: "now", message: { role: "assistant", content: "hello" }, done: true }, { done: true }],
    ["ollama", "generate", { model: "m", created_at: "now", response: "hello", done: true }, { model: "m", response: "hello", done: false }],
    ["llama-cpp", "embeddings", { object: "list", model: "m", data: [{ object: "embedding", index: 0, embedding: [1] }],
        usage: { prompt_tokens: 1, total_tokens: 1 } }, { object: "list", model: "m", data: [], usage: {} }],
    ["vllm", "classify", { data: [{ index: 0, label: "a", probs: [1], num_classes: 1 }] }, { data: [{ index: 0, label: "a", probs: ["1"], num_classes: 1 }] }],
    ["vllm", "render", { token_ids: [0, 1] }, { token_ids: [-1] }],
    ["vllm", "rerank", { results: [{ index: 0, relevance_score: 1 }] }, { results: [{ index: 0 }] }],
    ["vllm", "pooling", { data: [{ index: 0, data: [1] }] }, { data: [{ index: -1, data: [] }] }],
    ["llama-cpp", "health", { status: "ok" }, { status: "loading" }],
    ["llama-cpp", "vertex-predict", { predictions: [{}] }, { predictions: [] }],
    ["text-generation-webui", "billing", { total_usage: 1 }, { total_usage: "1" }],
    ["llama-cpp", "transcribe", { text: "hello" }, { text: 1 }],
    ["koboldcpp", "music-transcribe", { text: "hello", abc: "X:1" }, { text: "hello" }],
    ["ollama", "cloud-status", { cloud: { disabled: false, source: "env" } }, { cloud: { disabled: false, source: "unknown" } }],
    ["ollama", "version", { version: "1" }, { version: "" }],
    ["ollama", "compact", { id: "a", object: "response.compaction", created_at: 0,
        output: [{ type: "compaction", encrypted_content: "x" }] }, { id: "a", output: [] }],
    ["ollama", "running-models", { models: [] }, { models: [{}] }],
    ["ollama", "show-model", { details: {}, capabilities: ["completion"] }, { capabilities: [1] }],
    ["vllm", "cohere-chat", { id: "a", finish_reason: "complete", message: {} }, { id: "", message: {} }],
    ["vllm", "video-list", { data: [{ id: "a", status: "queued" }] }, { data: [{ id: "a" }] }],
    ["vllm", "voice-delete", { success: true }, { success: false }],
    ["style-bert-vits2", "sb-models", { "0": { config_path: "c", model_path: "m", device: "cpu",
        spk2id: { speaker: 0 }, id2spk: { "0": "speaker" }, style2id: {} } }, [{ name: "m" }]],
    ["style-bert-vits2", "sb-refresh", {}, { "bad": {} }],
    ["text-generation-webui", "tokenize", { tokens: [1], length: 1 }, { tokens: [1], length: -1 }],
    ["text-generation-webui", "moderations", { results: [{ flagged: false, categories: {}, category_scores: {} }] },
        { results: [{ flagged: false, categories: { a: 1 }, category_scores: {} }] }],
    ["koboldcpp", "transcribe", { text: "hello", words: [{ word: "hello", start: 0, end: 1 }] },
        { text: "hello", words: [{ word: "hello", start: "0", end: 1 }] }],
    ["ollama", "messages", { id: "m", type: "message", role: "assistant", model: "m", content: [{ type: "text", text: "hello" }],
        stop_reason: "end_turn", usage: { input_tokens: 1, output_tokens: 1 } },
        { id: "m", type: "message", role: "assistant", model: "m", content: [{ type: "tool_use", name: "x" }],
            stop_reason: "end_turn", usage: { input_tokens: 1, output_tokens: 1 } }],
    ["vllm", "token-generation", { choices: [{ token_ids: [1] }] }, { choices: [{ token_ids: [-1] }] }],
    ["vllm", "score", { data: [{ index: 0, object: "score", score: 0.5 }] }, { data: [{ index: -1, object: "score", score: 0.5 }] }],
    ["vllm", "generative-score", { data: [{ index: 0, object: "score", score: 0 }] }, { data: [{ index: 0, object: "score", score: "0" }] }],
    ["vllm", "decision", decisionResult, { answers: [] }],
    ["lm-studio", "systemone", { answers: { q: true } }, { answers: [] }],
    ["vllm", "systemone", vllmSystemResult, { answers: { q: false } }],
    ["ollama", "systemone", { model: "m", answers: { q: {} }, usage: { input_tokens: 1, output_tokens: 2 } },
        { model: "m", answers: { q: {} }, usage: { input_tokens: -1, output_tokens: 2 } }],
    ["llama-cpp", "generate", { choices: [{ text: "hello" }] }, { choices: [] }],
    ["llama-cpp", "properties", { default_generation_settings: {}, total_slots: 1, modalities: {},
        is_sleeping: false }, { default_generation_settings: {}, total_slots: -1, modalities: {}, is_sleeping: false }],
    ["lm-studio", "decision", { answers: [] }, { answers: {} }],
    ["lm-studio", "show-model", { id: "m", type: "llm", publisher: "p", arch: "a", compatibility_type: "gguf",
        quantization: "q", state: "loaded", max_context_length: 1024 }, { id: "m" }],
    ["vllm", "batch-chat", { choices: [{ index: 0, message: { role: "assistant" } }] },
        { choices: [{ index: 0, message: { role: "user" } }] }],
    ["vllm", "image-segment", { created: 1, width: 2, height: 2, mask_format: "png", data: [] },
        { created: 1, width: 0, height: 2, mask_format: "png", data: [] }],
    ["vllm", "video-segment", { created: 1, model: "m", width: 2, height: 2, num_frames: 1, fps: 1,
        objects: [], frames: [{ frame_index: 0, instances: [] }] }, { created: 1, model: "m", width: 2, height: 2, num_frames: 0, fps: 1, objects: [], frames: [] }],
    ["ollama", "translate", { text: "hello", words: [{ word: "hello", start: 0, end: 1 }] }, { text: 1 }],
    ["llama-cpp", "rerank", [{ index: 0, score: 0.5 }], [{ index: 0 }]],
    ["vllm", "speech-batch", { id: "b", total: 1, succeeded: 0, failed: 1,
        results: [{ index: 0, status: "error", error: "failed" }] },
        { id: "b", total: 1, succeeded: 0, failed: 1, results: [{ index: 0, status: "error" }] }],
    ["koboldcpp", "json-to-grammar", { result: "grammar", success: true }, { result: "grammar", success: false }],
    ["koboldcpp", "image-upscalers", [{ name: "upscaler", scale: 2 }], [{ name: "" }]],
    ["llama-cpp", "loras", [{ id: 0, path: "adapter", scale: 0.5 }], [{ id: -1, path: "adapter", scale: 0.5 }]],
    ["text-generation-webui", "loras", { lora_names: ["adapter"] }, { lora_names: [1] }],
    ["vllm", "loras", { object: "list", data: [{ id: "adapter" }] }, { object: "list", data: [{}] }],
    ["koboldcpp", "image-models", [{ title: "m", model_name: "m", filename: "m" }], [{ title: "m" }]],
    ["koboldcpp", "image-loras", [{ name: "m", alias: "a", path: "p" }], [{ name: "", alias: "a", path: "p" }]],
    ["koboldcpp", "image-samplers", [{ name: "s", aliases: [], options: { x: "y" } }],
        [{ name: "s", aliases: [], options: { x: 1 } }]],
    ["koboldcpp", "image-schedulers", [{ name: "s", label: "S" }], [{ name: "s" }]],
    ["koboldcpp", "image-latent-upscale-modes", [], ["mode"]],
    ["style-bert-vits2", "phonemes", [["a", 1], ["i", 0]], [["a", "1"]]],
    ["style-bert-vits2", "sb-status", { devices: ["cpu"], gpu: [], cpu_percent: 5, memory_total: 10,
        memory_available: 5, memory_used: 5, memory_percent: 50 }, { devices: [], gpu: [], cpu_percent: 101,
        memory_total: 10, memory_available: 5, memory_used: 5, memory_percent: 50 }],
    ["vllm", "image-edit", [{ content_type: "image/png", data_base64: "iVBORw0KGgo=" }], [{ content_type: "image/png" }]],
    ["koboldcpp", "image-upscale-batch", [{ content_type: "image/png", data_base64: "AA==" }], [{}]],
    ["comfyui", "comfy-generate", [{ name: "image.png", data_base64: "AA==" }], [{ data_base64: "AA==" }]],
    ["vllm", "speech-stream", ["AA=="], [{ data_base64: "AA==" }]],
    ["vllm", "video-depth", { metadata: { created: 1, model: "m", width: 2, height: 2, num_frames: 1,
        fps: 1, metric: false, depth_min: 0, depth_max: 1 }, video_base64: "MDAwMGZ0eXAwMDAw", depth_base64: "" }, { metadata: {} }],
    ["vllm", "video-bodies", { metadata: { created: 1, model: "m", width: 2, height: 2, num_frames: 1,
        fps: null, keypoint_names: Array(70).fill("point"), skeleton: [], convention: "mhr", frames: [] },
        vertices_base64: "" }, { vertices_base64: "AA==" }],
    ["lm-studio", "chat", { model_instance_id: "m", output: [{ type: "message", content: "hello" }],
        stats: { input_tokens: 1, total_output_tokens: 1, reasoning_output_tokens: 0,
            tokens_per_second: 1, time_to_first_token_seconds: 0 } },
        { model_instance_id: "m", output: [{ type: "message" }], stats: {} }]
];
for (const [backend, operation, good, bad] of responseCases) {
    const rule = routes.find(r => r.backend === backend && r.operation === operation)?.response_schema;
    if (!rule || !valid(good, rule, rule) || valid(bad, rule, rule))
        throw new Error("Invalid response contract " + backend + "/" + operation);
}
const classifyRequest = { backend: "vllm", operation: "classify", body: { input: ["a", "b"] } };
const classifyResult = { data: [
    { index: 0, label: "A", probs: [0.2, 0.8], num_classes: 2 },
    { index: 1, label: null, probs: [0.6, 0.4], num_classes: 2 }
] };
if (!checkResult(classifyRequest, classifyResult) ||
    checkResult(classifyRequest, { data: classifyResult.data.slice(0, 1) }) ||
    checkResult(classifyRequest, { data: [classifyResult.data[0], classifyResult.data[0]] }) ||
    checkResult(classifyRequest, { data: [{ ...classifyResult.data[0], num_classes: 3 }, classifyResult.data[1]] }))
    throw new Error("Invalid classification response validation");
function imageArchive(names) {
    const locals = [], directory = [];
    let offset = 0;
    for (const filename of names) {
        const name = Buffer.from(filename);
        const local = Buffer.alloc(30 + name.length);
        local.writeUInt32LE(0x04034b50);
        local.writeUInt16LE(name.length, 26);
        name.copy(local, 30);
        const central = Buffer.alloc(46 + name.length);
        central.writeUInt32LE(0x02014b50);
        central.writeUInt16LE(name.length, 28);
        central.writeUInt32LE(offset, 42);
        name.copy(central, 46);
        locals.push(local);
        directory.push(central);
        offset += local.length;
    }
    const entries = Buffer.concat(directory);
    const end = Buffer.alloc(22);
    end.writeUInt32LE(0x06054b50);
    end.writeUInt16LE(names.length, 8);
    end.writeUInt16LE(names.length, 10);
    end.writeUInt32LE(entries.length, 12);
    end.writeUInt32LE(offset, 16);
    return Buffer.concat([...locals, entries, end]).toString("base64");
}
const archiveRequest = { backend: "vllm", operation: "image", body: { prompt: "test", n: 2, response_format: "file" } };
const archiveResult = names => [{ content_type: "application/zip", data_base64: imageArchive(names) }];
if (!checkResult(archiveRequest, archiveResult(["1.png", "2.png"])) ||
    checkResult(archiveRequest, archiveResult(["1.png"])) ||
    checkResult(archiveRequest, archiveResult(["1.png", "1.png"])) ||
    checkResult(archiveRequest, archiveResult(["1.png", "2.jpg"])) ||
    checkResult(archiveRequest, [{ content_type: "application/zip", data_base64: "UEsDBA==" }]))
    throw new Error("Invalid image archive validation");
for (const [format, mime, bytes] of [
    ["png", "image/png", Buffer.from([137, 80, 78, 71, 13, 10, 26, 10])],
    ["jpeg", "image/jpeg", Buffer.from([255, 216, 255])],
    ["webp", "image/webp", Buffer.from("RIFFxxxxWEBP")]
]) {
    const request = { backend: "vllm", operation: "image", body: { prompt: "test", output_format: format } };
    const result = [{ content_type: mime, data_base64: bytes.toString("base64") }];
    if (!checkResult(request, result) || checkResult(request, []) ||
        checkResult(request, [{ ...result[0], data_base64: "AAAA" }]) ||
        checkResult(request, [{ ...result[0], content_type: "application/octet-stream" }]) ||
        checkResult({ ...request, body: { ...request.body, n: 2 } }, result))
        throw new Error("Invalid image response validation for " + format);
}
const actionCount = routes.reduce((count, route) => count + route.actions.length, 0);
console.log("Validated " + examples.length + " SDK request examples, negative cases, " + responseCases.length
    + " response samples and " + actionCount + " action response contracts.");
}
