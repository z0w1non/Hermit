const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const { valid, load, check, checkResult, checkBytes, checkStream, getResponseSchema } = require("../library/validate.cjs");
{
    const requests = [
        { backend: "style-bert-vits2", operation: "synthesize" },
        { backend: "style-bert-vits2", operation: "audio-get" },
        ...["/api/synthesis", "/api/multi_synthesis"].map(path =>
            ({ backend: "style-bert-vits2", operation: "request", path, method: "POST" }))
    ];
    for (const request of requests) {
        for (const container of ["RIFF", "RIFX", "RF64", "BW64"]) {
            if (!checkBytes(request, Buffer.from(container + "xxxxWAVEdata")))
                throw new Error("Style-Bert-VITS2 WAV container rejected");
        }
        for (const invalid of [Buffer.from("RIFFxxxxWAV"), Buffer.from("RIFFxxxxWEBP"),
            Buffer.from("OggSxxxxWAVE"), "RIFFxxxxWAVE"])
            if (checkBytes(request, invalid)) throw new Error("Invalid Style-Bert-VITS2 WAV accepted");
    }
}
for (const backend of ["ollama", "llama-cpp", "vllm"]) {
    const request = { backend, operation: "speech", model: "m", body: { input: "Hello" } };
    const { body, ...encoded } = request;
    const { model, ...withoutModel } = request;
    if (!check(request) || !check({ ...encoded, body_json: '{"input":"Hello"}' })
        || check({ ...request, body: {} }) || check({ ...request, body: { input: "" } })
        || check({ ...request, body: { input: "Hello", response_format: "unknown" } })
        || check({ ...request, body: { input: "Hello", stream_format: "unknown" } }))
        throw new Error("Speech input contract failed: " + backend);
    if (backend === "ollama" && (check(withoutModel)
        || check({ ...request, body: { input: "a".repeat(4097) } })
        || check({ ...request, body: { input: "Hello", speed: 2 } })))
        throw new Error("Ollama speech boundary failed");
    if (backend === "vllm" && (check({ ...request, body: { input: "Hello", stream: true, response_format: "mp3" } })
        || check({ ...request, body: { input: "Hello", stream_format: "sse", speed: 2 } })))
        throw new Error("vLLM speech streaming boundary failed");
    if (backend === "llama-cpp" && (!check({ ...request, body: { input: "Hello", voice: { id: "speaker" } } })
        || check({ ...request, body: { input: "Hello", voice: {} } })))
        throw new Error("llama.cpp speech voice boundary failed");
}
{
    const request = { backend: "koboldcpp", operation: "music", body: { caption: "melody" } };
    const wav = Buffer.from("RIFFxxxxWAVEdata");
    const mp3 = { ...request, body_json: '{"response_format":"mp3"}', body: undefined };
    if (!checkBytes(request, wav) || !checkBytes(request, new Uint8Array(Buffer.concat([Buffer.from("x"), wav]).subarray(1)))
        || checkBytes(request, Buffer.from("RIFFxxxxWAV")) || checkBytes(request, Buffer.from("ID3data"))
        || !checkBytes(mp3, Buffer.from("ID3data")) || !checkBytes(mp3, Buffer.from([255, 251, 0, 0]))
        || checkBytes(mp3, wav) || checkBytes(mp3, "ID3data")
        || checkBytes({ ...mp3, body_json: "{" }, wav) !== false
        || !checkBytes({ backend: "ollama", operation: "speech" }, wav)
        || checkBytes({ backend: "llama-cpp", operation: "speech" }, Buffer.from("not audio"))
        || !checkBytes({ backend: "llama-cpp", operation: "speech", body: { response_format: "pcm" } }, Buffer.from([1, 2]))
        || checkBytes({ backend: "ollama", operation: "speech", body: { response_format: "pcm" } }, Buffer.from([1])))
        throw new Error("KoboldCpp music byte contract failed");
}
{
    const request = { backend: "llama-cpp", operation: "tts" };
    const wav = Buffer.from("RIFFxxxxWAVEdata");
    const multipart = { ...request, data_base64: "YQ==", content_type: "multipart/form-data; boundary=test" };
    if (!check({ ...request, body: { prompt: "Hello", response_format: "pcm16", flow_steps: 12 } })
        || !check(multipart) || check({ ...multipart, content_type: "multipart/form-data" })
        || check({ ...multipart, model: "model" }) || check({ ...request, body: { input: "" } })
        || check({ ...request, body_json: '{"input":"Hello","flow_steps":1025}' })
        || check({ ...request, body: { input: "Hello", response_format: "mp3" } }))
        throw new Error("llama.cpp native TTS input contract failed");
    if (!checkBytes(request, wav) || checkBytes(request, Buffer.from("WAVE"))
        || checkBytes({ backend: "llama-cpp", operation: "transcribe" }, wav) !== null
        || !checkBytes({ ...request, body_json: '{"response_format":"pcm16"}' }, Buffer.from([1, 2]))
        || checkBytes({ ...request, body: { response_format: "pcm" } }, Buffer.from([1]))
        || checkBytes({ ...request, body: { response_format: "mp3" } }, wav)
        || checkBytes({ ...request, body: { response_format: "mp3" } }, Buffer.from("ID3data")))
        throw new Error("llama.cpp native TTS byte contract failed");
}
for (const operation of ["audio-generate", "speech"]) {
    const request = format => ({ backend: "vllm", operation, body: { response_format: format } });
    for (const [format, bytes] of [["wav", Buffer.from("RIFFxxxxWAVEdata")], ["mp3", Buffer.from("ID3data")],
        ["flac", Buffer.concat([Buffer.from("fLaC"), Buffer.alloc(40)])], ["pcm", Buffer.from([1, 2])],
        ["opus", Buffer.from("OggSxxxxOpusHead")]]) {
        if (!checkBytes(request(format), bytes) || checkBytes(request(format), Buffer.alloc(0))
            || checkBytes(request(format), Buffer.from("invalid")) && format !== "pcm")
            throw new Error("vLLM audio byte contract failed: " + format);
    }
    if (checkBytes(request("pcm"), Buffer.from([1])) || checkBytes(request("unknown"), Buffer.alloc(2)))
        throw new Error("vLLM audio byte boundary failed");
}
{
    const request = { backend: "vllm", operation: "pooling", body: { input: ["a", "b"] } };
    const data = [{ index: 0, data: [1] }, { index: 1, data: [2] }];
    if (!checkResult(request, { data }) || checkResult(request, { data: [] })
        || checkResult(request, { data: [data[0], data[0]] })
        || checkResult(request, { data: [data[0], { index: 2, data: [2] }] })
        || !checkResult({ ...request, body: { input: [1, 2, 3] } }, { data: [data[0]] }))
        throw new Error("vLLM pooling result count or index mismatch");
}
{
    const request = { backend: "llama-cpp", operation: "rerank", body: { query: "q", texts: ["a", "b"] } };
    const results = [{ index: 0, score: 0.9 }];
    if (!check(request) || !checkResult(request, results)
        || checkResult(request, [{ index: 2, score: 0.9 }])
        || checkResult(request, [...results, ...results]))
        throw new Error("llama.cpp rerank texts correlation failed");
    for (const body of [{ query: "q" }, { query: "q", texts: [] }, { query: "q", texts: [1] },
        { query: "q", texts: ["a"], documents: ["b"] }, { query: "q", texts: ["a"], top_n: -1 }])
        if (check({ ...request, body })) throw new Error("Invalid llama.cpp rerank accepted");
}
{
    const render = { backend: "vllm", operation: "render", body: { messages: [{ role: "user", content: "hello" }] } };
    const response = { choices: [{ token_ids: [1, 2] }] };
    const derender = { backend: "vllm", operation: "derender", body: { generate_responses: [response] } };
    if (!check(render) || !check(derender)
        || !check({ ...render, path: "/v1/completions/render", body: { prompt: [1, 2] } })
        || !check({ ...derender, path: "/v1/chat/completions/derender", body: { generate_response: response } }))
        throw new Error("Valid render/derender rejected");
    for (const request of [
        { ...render, body: { messages: [] } }, { ...render, body: { ...render.body, stream: true } },
        { ...render, path: "/unknown" },
        { ...render, path: "/v1/responses/render", body: { input: "hello", previous_response_id: "id" } },
        { ...derender, body: { generate_responses: [{ ...response, output_mode: "text" }] } },
        { ...derender, body: { ...derender.body, prompt_tokens: [1, 2] } },
        { ...derender, body: { ...derender.body, prompt_token_ids: [[-1]] } }
    ]) if (check(request)) throw new Error("Invalid render/derender accepted");
}
{
    const request = { backend: "vllm", operation: "batch-chat", model: "m",
        body: { messages: [[{ role: "user", content: "hello" }]] } };
    const { body, ...base } = request;
    if (!check(request) || !check({ ...base, body_json: JSON.stringify(body) }))
        throw new Error("Valid batch chat rejected");
    for (const change of [{ messages: [] }, { messages: [[]] }, { messages: [[{ role: "user" }]] },
        { stream: true }, { tools: [] }, { use_beam_search: true }, { n: 2 }]) {
        if (check({ ...request, body: { ...request.body, ...change } }))
            throw new Error("Invalid batch chat accepted");
    }
}
for (const [operation, field, good, bad] of [
    ["video-stream", "events_file", [{ type: "video.frame", data: "YQ==" }, { type: "video.query", text: "hello" }],
        [[], [{ type: "video.query", text: "hello" }], [{ type: "video.frame", data: "!" }]]],
    ["video-stream-output", "controls_file", [{ at: 0, event: { type: "session.playback", position_seconds: 0 } }],
        [[{ at: -1, event: { type: "session.ping" } }],
            [{ at: 0, event: { type: "session.stop" } }, { at: 1, event: { type: "session.ping" } }],
            [{ at: 0, event: { type: "session.playback", position_seconds: -1 } }]]]
]) {
    const request = { backend: "vllm", operation, parameters: { [field]: "events.json" },
        body: operation === "video-stream" ? {} : { prompt: "hello" } };
    const withEvents = events => ({ ...request, media: { "events.json": Buffer.from(JSON.stringify(events)).toString("base64") } });
    if (!check(withEvents(good)) || bad.some(events => check(withEvents(events))))
        throw new Error("Video stream event validation: " + operation);
}
const editStream = { backend: "vllm", operation: "image-edit", body: { prompt: "edit", stream: true } };
const editDelta = 'data: {"object":"image.edit.chunk","type":"ar_delta","created":1,"model":"fixture","delta":"caption"}\n\n';
const editImage = 'data: {"object":"image.edit.chunk","type":"image","created":1,"model":"fixture","output_format":"png","size":"1x1","data":[{"b64_json":"iVBORw0KGgo="}]}\n\n';
const editDone = 'data: [DONE]\n\n';
if (!checkStream(editStream, editDelta + editImage + editDone)
    || checkStream(editStream, editImage + editDelta + editDone)
    || checkStream(editStream, editDelta + editDone)
    || checkStream(editStream, editImage + editImage + editDone)
    || checkStream(editStream, editImage)
    || checkStream({ ...editStream, body: { n: 2 } }, editImage + editDone)
    || checkStream(editStream, editImage.replace("iVBORw0KGgo=", "YQ==") + editDone)
    || checkStream(editStream, editImage + editDone + editDelta))
    throw new Error("Image edit stream contract failed");
const loraRoute = load("index.json").routes.find(route => route.backend === "vllm" && route.operation === "lora");
if (loraRoute?.action_response_schemas?.load?.type !== "string" || loraRoute.action_response_schemas.unload?.type !== "string"
    || loraRoute.action_response_forms["sagemaker-unload"] !== "server_bytes"
    || checkResult({ backend: "vllm", operation: "lora", action: "load" }, "Success") !== false
    || !checkResult({ backend: "vllm", operation: "lora", action: "load", body: { lora_name: "adapter" } },
        "Success: LoRA adapter 'adapter' added successfully."))
    throw new Error("vLLM LoRA response forms are inconsistent");
const { minLength, ...binaryRule } = load("common.json").$defs.request.properties.data_base64;
for (const [value, expected] of [["", true], ["YQ==", true], ["YWI=", true], ["YWJj", true],
    ["a", false], ["aaaaa", false], ["a===", false], ["ab=c", false], ["YQ==\n", false],
    ["A".repeat(4 * 1024 * 1024), true]]) {
    if (valid(value, binaryRule, {}) !== expected) throw new Error("Base64 schema boundary failed");
}
const lmEmbedding = { backend: "lm-studio", operation: "embeddings", model: "m", prompt: "hello",
    parameters: { http_path: "/api/v0/embeddings" } };
const lmEmbeddingResult = { object: "list", model: "m", data: [
    { object: "embedding", index: 0, embedding: [0.1, 0.2] } ], usage: { prompt_tokens: 1, total_tokens: 1 } };
if (!checkResult(lmEmbedding, lmEmbeddingResult) || checkResult(lmEmbedding, { ...lmEmbeddingResult, data: [] })
    || checkResult(lmEmbedding, { ...lmEmbeddingResult, usage: {} })
    || checkResult(lmEmbedding, { ...lmEmbeddingResult, data: [{ object: "embedding", index: 1, embedding: [1] }] })
    || checkResult(lmEmbedding, { ...lmEmbeddingResult, data: [{ object: "embedding", index: 0, embedding: "AAAAAA==" }] }))
    throw new Error("LM Studio legacy embedding response contract failed");
const embeddingInput = { backend: "ollama", operation: "embeddings", model: "m", prompt: "hello" };
if (!check(embeddingInput) || check({ ...embeddingInput, body: { model: "other" } })
    || check({ ...embeddingInput, body: { input: ["other"] } })
    || check({ ...embeddingInput, parameters: { http_path: "/api/embeddings" }, inputs: ["a", "b"] })
    || !check({ backend: "ollama", operation: "embeddings", model: "m", body: { input: [{ text: "hello" }] } })
    || check({ backend: "ollama", operation: "embeddings", model: "m", body: { input: [{ unknown: "x" }] } })
    || check({ ...lmEmbedding, body: { encoding_format: "base64" } })
    || !check({ backend: "vllm", operation: "embeddings", model: "m", body: { input: [{ role: "user", content: "hi" }] } }))
    throw new Error("Embedding input contract failed");
const vectorRequest = { backend: "vllm", operation: "embeddings", inputs: ["a", "b"], body: { dimensions: 2 } };
const vectorResult = { ...lmEmbeddingResult, data: [
    { object: "embedding", index: 0, embedding: [1, 2] }, { object: "embedding", index: 1, embedding: [3, 4] } ] };
const encodedRequest = { ...vectorRequest, body: { encoding_format: "base64", dimensions: 2 } };
const encodedResult = { ...vectorResult, data: vectorResult.data.map(item => ({ ...item,
    embedding: Buffer.alloc(8).toString("base64") })) };
if (!checkResult(vectorRequest, vectorResult) || !checkResult(encodedRequest, encodedResult)
    || checkResult(vectorRequest, encodedResult) || checkResult(encodedRequest, vectorResult)
    || checkResult(encodedRequest, { ...encodedResult, data: [encodedResult.data[0],
        { ...encodedResult.data[1], embedding: Buffer.alloc(4).toString("base64") }] })
    || checkResult({ ...vectorRequest, body: { dimensions: 3 } }, vectorResult))
    throw new Error("Embedding encoding and dimension contract failed");
const tokenVectorRequest = { backend: "vllm", operation: "embeddings", body: { input: [10, 20] } };
const singleVectorResult = { ...vectorResult, data: [vectorResult.data[0]] };
if (!checkResult(tokenVectorRequest, singleVectorResult)
    || checkResult(tokenVectorRequest, vectorResult)
    || !checkResult({ ...tokenVectorRequest, body: { input: [[10], [20]] } }, vectorResult))
    throw new Error("Embedding token input count contract failed");
const nativeVectors = { backend: "ollama", operation: "embeddings", body: { input: [{ text: "a" }, { image: "b" }], dimensions: 2 } };
if (!checkResult(nativeVectors, { model: "m", embeddings: [[1, 2], [3, 4]] })
    || checkResult(nativeVectors, { model: "m", embeddings: [[1, 2]] })
    || checkResult(nativeVectors, { model: "m", embeddings: [[1], [2]] })
    || checkResult(nativeVectors, { model: "m", embeddings: [[1, 2], [3, 4]], total_duration: -1 })
    || checkResult(nativeVectors, { model: "m", embeddings: [[1, 2], [3, 4]], prompt_eval_count: 1.5 }))
    throw new Error("Native embedding input count or dimension contract failed");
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
    || check({ backend: "vllm", operation: "responses", model: "m", body: { input: "hello", cache_salt } })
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
const editorRequest = { backend: "style-bert-vits2", operation: "request" };
const editorId = "550e8400-e29b-41d4-a716-446655440000";
const editorUpdate = { ...editorRequest, path: "/api/user_dict_word/" + editorId, method: "PUT" };
if (!getResponseSchema(editorUpdate)?.rule || !getResponseSchema({ ...editorRequest, path: "/api/g2p?x=1" })?.rule
    || getResponseSchema({ ...editorRequest, path: "/unregistered" }) !== null)
    throw new Error("Editor response schema lookup failed");
if (!checkResult(editorUpdate, { uuid: editorId }) || checkResult(editorUpdate, { uuid: "invalid" })
    || checkResult(editorUpdate, { uuid: "550e8400-e29b-41d4-a716-446655440001" })
    || !checkResult({ ...editorRequest, path: "/api/g2p" }, [{ mora: "a", tone: 0 }])
    || checkResult({ ...editorRequest, path: "/api/g2p" }, [["a", 0]])
    || !checkResult({ ...editorRequest, path: "/api/models_info" }, [{ name: "m", files: [], styles: [], speakers: [] }])
    || checkResult({ ...editorRequest, path: "/api/models_info" }, [{ name: "m" }])
    || !checkResult({ ...editorRequest, path: "/api/normalize" }, "hello")
    || checkResult({ ...editorRequest, path: "/api/normalize" }, {}))
    throw new Error("Style-Bert-VITS2 Editor response contract failed");
const editorWord = { surface: "a", part_of_speech: "", part_of_speech_detail_1: "",
    part_of_speech_detail_2: "", part_of_speech_detail_3: "", inflectional_type: "",
    inflectional_form: "", stem: "", yomi: "", pronunciation: "", accent_associative_rule: "",
    priority: 5, context_id: 1348, accent_type: 1, mora_count: 2 };
const editorDictionary = { ...editorRequest, path: "/api/user_dict", method: "GET" };
if (!checkResult(editorDictionary, { [editorId]: editorWord })
    || checkResult(editorDictionary, { [editorId]: { ...editorWord, accent_type: 3 } })
    || checkResult(editorDictionary, { invalid: editorWord })
    || checkResult(editorDictionary, { [editorId]: { ...editorWord, priority: 11 } }))
    throw new Error("Style-Bert-VITS2 Editor dictionary response contract failed");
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
const usageTimes = { range: "24h", scope: "self", granularity: "hour", from: "2026-01-01T00:00:00Z",
    until: "2026-01-01T02:00:00Z", totals: { request_count: 0 }, buckets: [
        { from: "2026-01-01T00:00:00Z", until: "2026-01-01T01:00:00Z", request_count: 0 },
        { from: "2026-01-01T01:00:00.000Z", until: "2026-01-01T02:00:00Z", request_count: 0 }] };
const usageRoute = { backend: "ollama", operation: "usage", parameters: { usage_range: "24h" } };
if (!checkResult(usageRoute, usageTimes)
    || checkResult(usageRoute, { ...usageTimes, until: usageTimes.from })
    || checkResult(usageRoute, { ...usageTimes, buckets: [...usageTimes.buckets].reverse() })
    || checkResult(usageRoute, { ...usageTimes, buckets: [...usageTimes.buckets, usageTimes.buckets[0]] })
    || checkResult(usageRoute, { ...usageTimes, buckets: [{ ...usageTimes.buckets[0],
        until: "2026-01-01T02:00:00.000000001Z" }] }))
    throw new Error("Ollama usage time ordering failed");
const balanceRoute = { backend: "ollama", operation: "balance" };
const balanceTimes = { included: { balance_usd: 0, allowance_usd: 1,
    period: { from: "2026-01-01T00:00:00.001Z", until: "2026-01-01T00:00:00.002Z" } },
    purchased: { balance_usd: 0 } };
if (!checkResult(balanceRoute, balanceTimes) || checkResult(balanceRoute, { ...balanceTimes,
    included: { ...balanceTimes.included, period: { from: balanceTimes.included.period.until,
        until: balanceTimes.included.period.from } } })) throw new Error("Ollama balance time ordering failed");
const toolsList = { backend: "llama-cpp", operation: "tools-list" };
const toolsCall = { backend: "llama-cpp", operation: "tools-call", body: { tool: "get_info", params: {} } };
if (!check(toolsCall) || check({ ...toolsCall, body: { tool: "", params: {} } })
    || check({ ...toolsCall, body: { tool: "get_info", params: [] } })
    || check({ ...toolsCall, body: { tool: "get_info", params: { cwd: "ignored" } } })
    || !check({ ...toolsCall, parameters: { conversation_id: "chat" } })
    || check({ ...toolsCall, parameters: { conversation_id: "chat\nother" } })
    || ["", "chat\n", "chat\r", "chat\u007f"].some(conversation_id =>
        check({ ...toolsCall, parameters: { conversation_id } }))
    || !checkResult(toolsCall, { plain_text_response: "info" }) || checkResult(toolsCall, []))
    throw new Error("llama.cpp tool call contract failed");
const tool = { tool: "get_info", display_name: "Info", type: "builtin", permissions: { write: false }, definition: {} };
if (!check(toolsList) || check({ ...toolsList, body: {} }) || !checkResult(toolsList, [tool])
    || checkResult(toolsList, [{ ...tool, permissions: null }])
    || checkResult(toolsList, [{ ...tool, permissions: { write: 1 } }])
    || checkResult(toolsList, [{ ...tool, type: "mcp" }])
    || checkResult(toolsList, [{ ...tool, type: "mcp", mcp_server: "" }])
    || !checkResult(toolsList, [{ ...tool, type: "mcp", mcp_server: "server" }])
    || checkResult(toolsList, [tool, tool])) throw new Error("llama.cpp tools catalog contract failed");
const taskEvents = { backend: "llama-cpp", operation: "task-events", body: { conversation_ids: ["a"] } };
if (!check(taskEvents) || check({ ...taskEvents, body: { conversation_ids: [] } })
    || check({ ...taskEvents, body: { conversation_ids: ["a,b"] } }))
    throw new Error("llama.cpp task events contract failed");
const control = { backend: "llama-cpp", operation: "stream-control", body: { id: "a", action: "reasoning_end" } };
if (!check(control) || check({ ...control, body: { ...control.body, id: "" } })
    || check({ ...control, body: { ...control.body, action: "other" } })
    || check({ ...control, body: { ...control.body, model: 1 } }))
    throw new Error("llama.cpp stream control contract failed");
const session = { conversation_id: "a", is_done: false, total_bytes: 1, started_at: 1, completed_at: 0 };
const slotRequest = { backend: "llama-cpp", operation: "slot", action: "save",
    parameters: { slot_id: 2, slot_file: "slot.bin" } };
const storageRequest = { backend: "llama-cpp", operation: "storage-settings", action: "get" };
const taskOutput = { backend: "llama-cpp", operation: "task-output", body: { conv_id: "chat::model", id: 7, from: 2 } };
const createTask = { backend: "llama-cpp", operation: "task-create", body: { conv_id: "chat::model", from_exec_id: 7 } };
if (!check(createTask) || check({ ...createTask, body: { conv_id: "chat", from_exec_id: 0 } })
    || !checkResult(createTask, { id: 7, conv_id: "chat", status: "running", offset: 0 })
    || checkResult(createTask, { id: 7, conv_id: "other", status: "running", offset: 0 })
    || checkResult(createTask, { id: 8, conv_id: "chat", status: "running", offset: 0 }))
    throw new Error("llama.cpp task create contract failed");
const taskValue = { id: 7, conv_id: "chat", status: "running", output: "abc", next: 5, skipped: 0 };
const stopTask = { backend: "llama-cpp", operation: "task-stop", body: { conv_id: "chat", id: 7 } };
if (!check(stopTask) || check({ ...stopTask, body: { ...stopTask.body, from: 0 } })
    || !checkResult(stopTask, { id: 7, conv_id: "chat", status: "stopped" })
    || checkResult(stopTask, { id: 7, conv_id: "chat", status: "running" })
    || checkResult(stopTask, { id: 8, conv_id: "chat", status: "stopped" }))
    throw new Error("llama.cpp task stop contract failed");
if (!check(taskOutput) || check({ ...taskOutput, body: { conv_id: "chat", id: 0 } })
    || !checkResult(taskOutput, taskValue) || checkResult(taskOutput, { ...taskValue, id: 8 })
    || checkResult(taskOutput, { ...taskValue, conv_id: "other" }))
    throw new Error("llama.cpp task output contract failed");
const faultStatus = { backend: "vllm", operation: "server-action", action: "fault-tolerance-status" };
const faultValue = { schema_version: 1, total_engines: 2, engines: [{ id: 0, status: "healthy" }, { id: 1, status: "healthy" }] };
if (!checkResult(faultStatus, faultValue) || checkResult(faultStatus, { ...faultValue, total_engines: 3 })
    || checkResult(faultStatus, { ...faultValue, engines: [faultValue.engines[0], faultValue.engines[0]] })
    || checkResult(faultStatus, { ...faultValue, engines: [{ id: -1, status: "healthy" }, faultValue.engines[1]] }))
    throw new Error("vLLM fault status correlation failed");
const storageSet = { ...storageRequest, action: "set" };
if (!check(storageRequest) || check({ ...storageRequest, body: {} }) || check(storageSet)
    || check({ ...storageSet, body: [] }) || !check({ ...storageSet, body: { theme: "dark" } })
    || !check({ ...storageSet, body_json: '{"theme":"dark"}' })
    || !checkResult(storageRequest, { writable: false })
    || !checkResult(storageSet, { writable: true, path: "ui.json", settings: null })
    || checkResult(storageRequest, { writable: true }))
    throw new Error("llama.cpp storage settings contract failed");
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
    || !checkResult(lookup, [{ ...session, conversation_id: "a::model" }])
    || check({ ...lookup, body: { conversation_ids: ["a"], extra: true } })
    || checkResult(lookup, [{ ...session, conversation_id: "b" }]))
    throw new Error("llama.cpp stream lookup contract failed");
const chatStream = { backend: "vllm", operation: "chat" };
if (!check({ ...chatStream, body: { messages: [{ role: "user", content: "hello" }],
    tool_choice: { type: "function", function: { name: "lookup" } } } })
    || check({ ...chatStream, body: { messages: [{ role: "user" }], tool_choice: { function: {} } } })
    || check({ backend: "vllm", operation: "responses", model: "m", body: { input: "hello", tool_choice: { type: "function" } } })
    || !check({ backend: "vllm", operation: "responses", model: "m", body: { input: "hello", tool_choice: { type: "function", name: "lookup" } } }))
    throw new Error("vLLM tool choice contract failed");
const completionStream = { backend: "vllm", operation: "generate" };
const completionBytes = 'data: {"choices":[{"index":0,"text":"hello","finish_reason":"stop"}]}\n\ndata: [DONE]\n\n';
const audioStream = { backend: "vllm", operation: "transcribe" };
const ollamaAudioStream = { backend: "ollama", operation: "transcribe" };
const ollamaAudioBytes = 'data: {"type":"transcript.text.delta","delta":"hello"}\n\ndata: {"type":"transcript.text.done","text":"hello"}\n\n';
if (!checkStream(ollamaAudioStream, ollamaAudioBytes)
    || !checkStream(ollamaAudioStream, ollamaAudioBytes + 'data: [DONE]\n\n')
    || checkStream(ollamaAudioStream, ollamaAudioBytes.replace('"delta":"hello"', '"delta":1'))
    || checkStream(ollamaAudioStream, ollamaAudioBytes + ollamaAudioBytes)
    || checkStream(ollamaAudioStream, 'data: [DONE]\n\n')) throw new Error("Ollama audio stream contract failed");
const audioBytes = 'data: {"id":"a","object":"transcription.chunk","created":1,"model":"m","choices":[{"delta":{"content":"hello"}}]}\n\ndata: [DONE]\n\n';
const diarizedStream = { ...audioStream, body: { response_format: "diarized_json" } };
const audioRequest = { ...audioStream, model: "m", data_base64: "AAAAAA==" };
if (!check({ ...audioRequest, body: { stream: true, response_format: "diarized_json" } })
    || check({ ...audioRequest, body: { stream: true, response_format: "text" } })
    || check({ ...audioRequest, operation: "translate", body: { stream: true, response_format: "diarized_json" } })
    || check({ ...audioRequest, body: { stream: true, stream_include_usage: 1 } }))
    throw new Error("Audio stream request contract failed");
const diarizedBytes = 'data: {"type":"transcript.text.segment","id":"s","start":0,"end":1,"text":"hello"}\n\ndata: {"type":"transcript.text.done","text":"hello"}\n\ndata: [DONE]\n\n';
if (!checkStream(audioStream, audioBytes) || checkStream(audioStream, audioBytes.replace('"id":"a"', '"id":""'))
    || checkStream(audioStream, audioBytes.replace('"content":"hello"', '"content":1'))
    || checkStream(audioStream, 'data: [DONE]\n\n') || !checkStream(diarizedStream, diarizedBytes)
    || checkStream(diarizedStream, diarizedBytes.replace('"end":1', '"end":-1'))
    || checkStream(diarizedStream, diarizedBytes.replace('transcript.text.done', 'transcript.text.delta'))
    || checkStream({ backend: "vllm", operation: "translate", body: { stream_include_usage: true } },
        audioBytes.replace("transcription.chunk", "translation.chunk"))) throw new Error("Audio stream contract failed");
const finalAudioUsage = 'data: {"id":"a","object":"transcription.chunk","created":1,"model":"m","choices":[],"usage":{"prompt_tokens":2,"completion_tokens":3,"total_tokens":5}}\n\n';
const audioUsageRequest = { ...audioStream, body: { stream_include_usage: true } };
if (!checkStream(audioUsageRequest, audioBytes.replace('data: [DONE]', finalAudioUsage + 'data: [DONE]'))
    || checkStream(audioUsageRequest, audioBytes)
    || checkStream(audioStream, audioBytes.replace('"id":"a"', '"error":null,"id":"a"'))
    || checkStream(ollamaAudioStream, ollamaAudioBytes.replace('"type":"transcript.text.delta"', '"error":null,"type":"transcript.text.delta"'))
    || checkStream(diarizedStream, diarizedBytes.replace('"type":"transcript.text.segment"', '"error":null,"type":"transcript.text.segment"')))
    throw new Error("Audio stream usage and error boundaries failed");
const lmCompletion = { backend: "lm-studio", operation: "generate", parameters: { http_path: "/api/v0/completions" } };
if (!checkStream(lmCompletion, completionBytes)
    || checkStream(lmCompletion, completionBytes.replace('"finish_reason":"stop"', '"finish_reason":null'))
    || checkStream(lmCompletion, completionBytes.replace('data: [DONE]',
        'data: {"choices":[{"index":0,"text":"late"}]}\n\ndata: [DONE]'))
    || checkStream({ ...lmCompletion, body: { n: 2 } }, completionBytes))
    throw new Error("LM Studio completion stream contract failed");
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
    || checkStream(vllmResponseStream, vllmResponseBytes.replace('"sequence_number":3,', ''))
    || checkStream(vllmResponseStream, vllmResponseBytes.replace('"sequence_number":2,', ''))
    || checkStream(vllmResponseStream, vllmResponseBytes.replace('"sequence_number":2', '"sequence_number":-1'))
    || checkStream(vllmResponseStream, vllmResponseBytes.replace('"sequence_number":3', '"sequence_number":4'))
    || checkStream(vllmResponseStream, vllmResponseBytes.replace('"output":[]', '"output":[],"status":"incomplete"'))
    || !checkStream(vllmResponseStream, vllmResponseBytes.replace('"output":[]', '"output":[],"status":"completed"'))
    || !checkStream(vllmResponseStream, vllmResponseBytes.replace('response.completed', 'response.incomplete')
        .replace('"output":[]', '"output":[],"status":"incomplete"'))
    || checkStream(vllmResponseStream, vllmResponseBytes.replace('"sequence_number":3', '"sequence_number":2'))
    || checkStream(vllmResponseStream, vllmResponseBytes.replace('"delta":"hello"', '"delta":2'))
    || checkStream(vllmResponseStream, vllmResponseBytes.replace('"id":"r"', '"id":"other"'))
    || !checkStream({ ...vllmResponseStream, body: undefined, body_json: JSON.stringify(vllmResponseStream.body) }, vllmResponseBytes))
    throw new Error("vLLM response stream sequence failed");
const resumedResponse = { ...vllmResponseStream, body: { ...vllmResponseStream.body, starting_after: 1 } };
if (!checkStream(resumedResponse, vllmResponseBytes)
    || checkStream(resumedResponse, vllmResponseBytes.replace('"sequence_number":2', '"sequence_number":1'))
    || checkStream(resumedResponse, vllmResponseBytes.replace('"sequence_number":2,', ''))
    || !checkStream({ ...resumedResponse, body: undefined, body_json: JSON.stringify(resumedResponse.body) }, vllmResponseBytes))
    throw new Error("vLLM response stream resume boundary failed");
const createdResponseBytes = [
    { type: "response.created", sequence_number: 0, response: { id: "r", status: "in_progress" } },
    { type: "response.in_progress", sequence_number: 1, response: { id: "r", status: "in_progress" } },
    { type: "response.completed", sequence_number: 2, response: { id: "r", output: [], status: "completed" } }
];
const encodeResponseEvents = events => events.map(event => "data: " + JSON.stringify(event) + "\n\n").join("");
if (!checkStream(vllmResponse, encodeResponseEvents(createdResponseBytes))
    || checkStream(vllmResponse, encodeResponseEvents(createdResponseBytes.slice(1)))
    || checkStream(vllmResponse, encodeResponseEvents([createdResponseBytes[0],
        { ...createdResponseBytes[0], sequence_number: 1 }, createdResponseBytes[2]]))
    || checkStream(vllmResponse, encodeResponseEvents([{ ...createdResponseBytes[0], response: { id: "r", status: "completed" } },
        ...createdResponseBytes.slice(1)]))
    || !checkStream(resumedResponse, encodeResponseEvents([createdResponseBytes[2]])))
    throw new Error("vLLM response stream creation lifecycle failed");
const koboldNative = { backend: "koboldcpp", operation: "generate", parameters: { http_path: "/api/generate" } };
for (const [operation, path] of [["usage", "/api/usage"], ["balance", "/api/balance"]]) {
    const local = { backend: "ollama", operation, parameters: { http_path: path } };
    const hosted = { backend: "ollama", operation, host: "https://ollama.com", api_key: "fixture" };
    if (!check(local) || !check(hosted) || check({ ...local, api_key: "fixture" })
        || check({ ...hosted, host: "http://localhost" }) || check({ ...local, parameters: { http_path: "/other" } })
        || check({ backend: "ollama", operation })) throw new Error("Ollama cloud target boundary failed");
}
const koboldCompletion = { backend: "koboldcpp", operation: "generate", parameters: { http_path: "/v1/completions" } };
const koboldChat = { backend: "koboldcpp", operation: "chat" };
for (const [request, bytes] of [[koboldCompletion, completionBytes], [koboldChat, chatBytes]]) {
    if (!checkStream(request, bytes)
        || checkStream(request, bytes.replace('"finish_reason":"stop"', '"finish_reason":null'))
        || checkStream(request, bytes.replace('"index":0', '"index":2'))
        || checkStream({ ...request, body: { n: 2 } }, bytes)
        || checkStream(request, bytes.replace('data: [DONE]', bytes.split('data: [DONE]')[0] + 'data: [DONE]'))
        || checkStream(request, bytes.replace('data: [DONE]', '')))
        throw new Error("KoboldCpp OpenAI stream termination failed");
}
const nativeRecord = { model: "m", created_at: "now", response: "hello", done: true, eval_count: 2 };
if (!checkResult(koboldNative, nativeRecord)
    || checkResult(koboldNative, { ...nativeRecord, eval_count: -1 })
    || !checkStream(koboldNative, JSON.stringify(nativeRecord) + "\n")
    || checkStream(koboldNative, JSON.stringify({ ...nativeRecord, eval_count: null }) + "\n")
    || checkResult(koboldNative, { ...nativeRecord, done: false }))
    throw new Error("KoboldCpp native conversation contract failed");
const ndjson = { backend: "ollama", operation: "generate" };
const ndjsonBytes = '{"model":"m","created_at":"now","response":"hello","done":true}\n';
const nativeChat = { backend: "lm-studio", operation: "chat" };
const llamaCompletion = { backend: "llama-cpp", operation: "completion" };
const llamaBytes = 'data: {"content":"hello","stop":false}\n\ndata: {"content":"","stop":true}\n\n';
const koboldStream = { backend: "koboldcpp", operation: "kc-generation-stream" };
const koboldBytes = 'event: message\ndata: {"token":"hello","finish_reason":null}\n\nevent: message\ndata: {"token":"","finish_reason":"length"}\n\n';
if (!checkStream(koboldStream, koboldBytes)
    || checkStream(koboldStream, koboldBytes.replace('"length"', 'null'))
    || checkStream(koboldStream, koboldBytes.replace('"length"', '"error"'))
    || checkStream(koboldStream, koboldBytes.replace('"token":"hello"', '"token":3'))
    || checkStream(koboldStream, koboldBytes + koboldBytes)
    || checkStream(koboldStream, koboldBytes.replace("event: message", "event: error"))
    || checkStream(koboldStream, koboldBytes.trim())) throw new Error("Kobold stream contract failed");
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
const responseRequest = { backend: "vllm", operation: "responses", model: "m" };
for (const backend of ["vllm", "llama-cpp", "ollama", "koboldcpp", "lm-studio"]) {
    const request = { backend, operation: "responses" };
    for (const fields of [{ model: "m", prompt: "hello" }, { body: { model: "m", input: [] } },
        { model: "m", body_json: '{"input":"hello"}' }])
        if (!check({ ...request, ...fields })) throw new Error("Valid Responses input rejected: " + backend);
    for (const fields of [{}, { model: "m" }, { prompt: "hello" }, { body: { model: "", input: "hello" } },
        { model: "m", body: { input: null } }, { model: "m", prompt: "hello", body: { input: "other" } }])
        if (check({ ...request, ...fields })) throw new Error("Invalid Responses input accepted: " + backend);
}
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
const nativeEmbedding = { backend: "llama-cpp", operation: "embeddings", model: "m", prompt: "a" };
const nativeSingle = { ...nativeEmbedding, parameters: { http_path: "/embedding" } };
const nativeBatch = { ...nativeEmbedding, parameters: { http_path: "/embeddings" } };
if (!check(nativeSingle) || !check(nativeBatch) || check({ ...nativeEmbedding, parameters: { http_path: "/invalid" } })
    || !checkResult(nativeSingle, [{ embedding: [1, 2] }]) || checkResult(nativeSingle, { embedding: [1, 2] })
    || !checkResult(nativeSingle, [{ embedding: [[1, 2], [3, 4]] }])
    || checkResult(nativeSingle, [{ embedding: [[1, 2], [3]] }])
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
        || check({ ...request, parameters: { ...request.parameters, [operation === "web-search" ? "url" : "query"]: "ignored" } })
        || (operation === "web-fetch" && check({ ...request, parameters: { ...request.parameters, max_results: 1 } }))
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
const kcWeb = { backend: "koboldcpp", operation: "web-search", parameters: { query: "hello" } };
const kcWebResult = { title: "Title", url: "https://example.com", desc: "Summary", content: "Text" };
if (!checkResult(kcWeb, [kcWebResult]) || !checkResult(kcWeb, [])
    || checkResult(kcWeb, [{ ...kcWebResult, desc: null }]) || checkResult(kcWeb, ["text"]))
    throw new Error("KoboldCpp web search response");
if (!check(kcWeb) || check({ ...kcWeb, parameters: { query: "hello", web_target: "local" } })
    || check({ ...kcWeb, parameters: {} })) throw new Error("KoboldCpp web search scope");
for (const parameters of [{ query: "ignored" }, { url: "ignored" }, { web_target: "local" }, { max_results: 2 }])
    if (check({ backend: "ollama", operation: "models", parameters })) throw new Error("Unscoped web parameter accepted");
for (const operation of ["blob-check", "create-blob"]) {
    const request = { backend: "ollama", operation, parameters: { digest: "sha256:" + "a".repeat(64) },
        ...(operation === "create-blob" ? { data_base64: "YQ==" } : {}) };
    if (!check(request) || check({ ...request, parameters: {} })
        || check({ ...request, parameters: { digest: "sha256:" + "A".repeat(64) } })
        || check({ ...request, parameters: { digest: "sha256:abc" } })) throw new Error("Blob digest boundary");
    if (operation === "create-blob" && check({ backend: "ollama", operation, parameters: request.parameters }))
        throw new Error("Blob data required");
}
for (const account_key of ["", ".", "..", "a/../b", "a\\b", "a\n"])
    if (check({ backend: "ollama", operation: "disconnect", parameters: { account_key } })) throw new Error("Account key boundary");
if (!check({ backend: "ollama", operation: "disconnect", parameters: { account_key: "key/id" } })) throw new Error("Account key encoding");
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
const koboldModels = { backend: "koboldcpp", operation: "models", parameters: { http_path: "/v1/models" } };
if (!check(koboldModels) || check({ ...koboldModels, parameters: { http_path: "/invalid" } })
    || !checkResult(koboldModels, { object: "list", data: [{ id: "m" }] })
    || checkResult(koboldModels, { object: "list", data: [{ id: "" }] })
    || checkResult(koboldModels, { models: [] }))
    throw new Error("KoboldCpp OpenAI model list contract failed");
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
if (checkResult(binaryAction, {}) !== false || checkResult({ ...binaryAction, action: "unknown" }, {}) !== null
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
const videoDelete = { ...videoJob, operation: "video-delete" };
if (!checkResult(videoDelete, "") || !checkResult(videoDelete, {}) || !checkResult(videoDelete, { id: "job" })
    || checkResult(videoDelete, { id: "other" })) throw new Error("Video delete ID correlation failed");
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
    body: { frames: [{ frame_index: 0, instances: [{ id: 5, box: [0, 0, 2, 2] }] }], return_vertices: true } };
const rig = { id: 5, box: [0, 0, 2, 2], focal_length: 1, camera_translation: [0, 0, 1],
    keypoints_3d: Array.from({ length: 70 }, () => [0, 0, 0]), keypoints_2d: Array.from({ length: 70 }, () => [0, 0]),
    global_rotation: [0, 0, 0], body_pose: Array(133).fill(0), hand_pose: Array(108).fill(0),
    shape: Array(45).fill(0), scale: Array(28).fill(0) };
const bodyResponse = { metadata: { created: 1, model: "m", width: 2, height: 2, num_frames: 1, fps: null,
    keypoint_names: Array(70).fill("point"), skeleton: [[0, 69]], convention: "mhr",
    frames: [{ frame_index: 0, bodies: [rig] }] }, vertices_base64: Buffer.from([80, 75, 3, 4]).toString("base64") };
for (const frames of [[], [{ frame_index: -1, instances: [] }], [{ frame_index: 2048, instances: [] }],
    [{ frame_index: 0, instances: [{ id: 2147483648, box: [0, 0, 2, 2] }] }],
    [{ frame_index: 0, instances: [{ id: 5, box: [0, 0, 2, 2] }, { id: 5, box: [0, 0, 2, 2] }] }]]) {
    if (checkResult({ ...bodyRequest, body: { ...bodyRequest.body, frames } }, bodyResponse))
        throw new Error("Invalid video bodies frame input accepted");
}
if (!checkResult(bodyRequest, bodyResponse) || checkResult(bodyRequest, { ...bodyResponse, vertices_base64: "" })
    || checkResult({ ...bodyRequest, body: { ...bodyRequest.body, frames: [
        ...bodyRequest.body.frames, ...bodyRequest.body.frames ] } }, bodyResponse)
    || checkResult({ ...bodyRequest, body: { ...bodyRequest.body, frames: [
        { frame_index: 0, instances: [{ id: 5, box: [0, 0, 3, 2] }] } ] } }, bodyResponse)
    || checkResult({ ...bodyRequest, body: { ...bodyRequest.body, frames: [
        { frame_index: 0, instances: [{ id: 5, box: [0, 0, 2, 2], mask: { size: [2, 2], counts: [3] } }] } ] } }, bodyResponse)
    || checkResult(bodyRequest, { ...bodyResponse, metadata: { ...bodyResponse.metadata, skeleton: [[0, 70]] } })
    || checkResult(bodyRequest, { ...bodyResponse, metadata: { ...bodyResponse.metadata,
        frames: [{ frame_index: 0, bodies: [{ ...rig, id: 6 }] }] } })
    || checkResult(bodyRequest, { ...bodyResponse, metadata: { ...bodyResponse.metadata,
        frames: [{ frame_index: 0, bodies: [{ ...rig, body_pose: [] }] }] } }))
    throw new Error("Video bodies correlation failed");
const fileBodyRequest = { backend: "vllm", operation: "video-bodies", parameters: { frames: "frames.json" },
    media: { "frames.json": Buffer.from(JSON.stringify(bodyRequest.body.frames)).toString("base64") },
    body: { return_vertices: true } };
const cameraMatrix = [[2, 0, 1], [0, 2, 1], [0, 0, 1]];
for (const [operation, field] of [["video-stream", "events_file"], ["video-stream-output", "controls_file"]]) {
    const request = { backend: "vllm", operation, parameters: { [field]: "input.json" },
        ...(operation === "video-stream-output" ? { body: { prompt: "hello" } } : {}) };
    const events = operation === "video-stream" ? [{ type: "video.frame", data: "YQ==" }, { type: "video.query", text: "hello" }] : [];
    if (check(request) || !check({ ...request, media: { "input.json": Buffer.from(JSON.stringify(events)).toString("base64") } }))
        throw new Error("Video stream must provide referenced media");
}
if (check({ ...fileBodyRequest, parameters: { frames: "missing.json" } })
    || check({ ...fileBodyRequest, parameters: { ...fileBodyRequest.parameters, intrinsics: "missing.json" } }))
    throw new Error("Video bodies must provide all referenced JSON files");
const invalidUtf8Frames = Buffer.concat([
    Buffer.from('[{"frame_index":0,"instances":[],"extra":"'), Buffer.from([0xff]), Buffer.from('"}]')
]).toString("base64");
const invalidUtf8Camera = Buffer.concat([
    Buffer.from('{"0":[[2,0,1],[0,2,1],[0,0,1]],"extra":"'), Buffer.from([0xff]), Buffer.from('"}')
]).toString("base64");
if (check({ ...fileBodyRequest, media: { "frames.json": invalidUtf8Frames } })
    || check({ ...fileBodyRequest, parameters: { ...fileBodyRequest.parameters, intrinsics: "camera.json" },
        media: { ...fileBodyRequest.media, "camera.json": invalidUtf8Camera } })
    || checkResult({ ...fileBodyRequest, media: { "frames.json": invalidUtf8Frames } }, bodyResponse))
    throw new Error("Video bodies JSON files must be valid UTF-8");
if (!check({ ...bodyRequest, body: { ...bodyRequest.body, intrinsics: cameraMatrix } })
    || !check({ ...bodyRequest, body: { ...bodyRequest.body, intrinsics: { "0": cameraMatrix } } })
    || check({ ...bodyRequest, body: { ...bodyRequest.body, intrinsics: [[2, 0, 1], [0, 3, 1], [0, 0, 1]] } })
    || check({ ...bodyRequest, body: { ...bodyRequest.body, intrinsics: { "1": cameraMatrix } } })
    || check({ ...fileBodyRequest, parameters: { ...fileBodyRequest.parameters, intrinsics: "camera.json" },
        media: { ...fileBodyRequest.media, "camera.json": Buffer.from(JSON.stringify({ "1": cameraMatrix })).toString("base64") } })
    || check({ ...fileBodyRequest, media: { "frames.json": Buffer.from(JSON.stringify([
        { frame_index: 0, instances: [] }, { frame_index: 0, instances: [] } ])).toString("base64") } }))
    throw new Error("Video bodies camera or file input validation failed");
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
    || checkResult({ ...depthRequest, body: { frame_stride: 0, return_depth: true } }, depthResponse)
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
    for (const [path, methods] of Object.entries(route.path_method_effects || {})) {
        if (!path.startsWith("/") || !Object.keys(methods).length) throw new Error("Invalid path effect");
        for (const [method, effect] of Object.entries(methods)) {
            if (!["GET", "HEAD", "OPTIONS", "POST", "PUT", "PATCH", "DELETE"].includes(method)
                || !["read_only", "may_change_server_state", "operation_dependent"].includes(effect))
                throw new Error("Invalid path method effect");
        }
    }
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
        if (!route.actions.includes(action) || !["raw_media_bytes", "raw_text", "empty", "server_bytes", "callback_bytes"].includes(form)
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
const transcription = { backend: "vllm", operation: "transcribe", model: "m" };
const multipartAudio = { ...transcription, model: "m", data_base64: "YQ==", filename: "audio.wav" };
if (!check({ ...multipartAudio, body: { timestamp_granularities: ["word", "segment"] } })
    || check({ ...multipartAudio, body: { model: "other" } })
    || check({ ...multipartAudio, body: { file: "other" } })
    || check({ ...multipartAudio, body: { "bad\nname": "x" } })
    || check({ ...multipartAudio, body: { timestamp_granularities: ["word", 1] } })
    || check({ ...multipartAudio, body: { timestamp_granularities: [], "timestamp_granularities[]": "word" } })
    || check({ ...multipartAudio, backend: "koboldcpp", filename: "audio.ogg" })
    || check({ ...multipartAudio, backend: "koboldcpp", body: { suppress_non_speech: "true" } })
    || !check({ ...multipartAudio, backend: "koboldcpp", body: { language: "en", suppress_non_speech: true } })
    || check({ ...multipartAudio, backend: "llama-cpp" })
    || !check({ ...multipartAudio, backend: "llama-cpp", content_type: "multipart/form-data; boundary=test" })
    || check({ backend: "vllm", operation: "translate" })
    || check({ backend: "ollama", operation: "translate", parameters: { audio: "missing.wav" }, media: { "a.wav": "YQ==" } })
    || !check({ backend: "ollama", operation: "translate", model: "m", parameters: { audio: "a.wav" }, media: { "a.wav": "YQ==" } }))
    throw new Error("Multipart audio request contract failed");
if (checkResult({ ...transcription, body: { response_format: "text" } }, "hello") !== null
    || !checkResult(transcription, { text: "hello", words: [{ word: "hello", start: 0, end: 1 }] })
    || checkResult(transcription, { text: "hello", words: [{ word: "hello", start: 2, end: 1 }] })
    || checkResult({ ...transcription, body_json: '{"response_format":"srt"}' }, "subtitle") !== null)
    throw new Error("Transcription format or timing contract failed");
const imageEdit = { backend: "vllm", operation: "image-edit", body: { prompt: "edit" }, media: { "input.png": "YQ==" } };
{
    const nested = depth => { let value = null; while (depth--) value = [value]; return value; };
    const request = { backend: "ollama", operation: "generate", model: "m", prompt: "hi", body: { nested: nested(130) } };
    const encoded = r => { const { body, ...rest } = r; return { ...rest, body_json: JSON.stringify(body) }; };
    if (check(request) || check(encoded(request)))
        throw new Error("Excessive JSON depth accepted");
    const shallow = { ...request, body: { nested: nested(120) } };
    if (!check(shallow) || !check(encoded(shallow)))
        throw new Error("Valid nested JSON rejected");
    const cycle = {}; cycle.self = cycle;
    const sparse = [1, , 3]; sparse.extra = 2;
    if (check({ ...shallow, body: { value: sparse } })
        || checkResult({ backend: "ollama", operation: "embeddings" }, sparse) !== false)
        throw new Error("Sparse arrays with extra properties accepted");
    if (check({ ...shallow, body: cycle }) || checkResult({ backend: "ollama", operation: "embeddings" }, cycle) !== false
        || checkStream({ ...shallow, body: cycle }, "") !== false) throw new Error("Cyclic JSON accepted");
    for (const value of ["\ud800", "\udc00", NaN, Infinity, 1n, new Date(), [, 1]])
        if (check({ ...shallow, body: { value } })) throw new Error("Non-JSON value accepted");
    if (!check({ ...shallow, body: { value: "😀" } })
        || check({ ...shallow, body: { ["\ud800"]: 1 } })) throw new Error("Unicode validation failed");
}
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
    ["music-prepare", { caption: "melody", bpm: 120, semantic_prefix: [1, 2], seed: 1.0 }, { bpm: "120" }],
    ["music-prepare", { musicfamily: "yue2", cot: "full" }, { semantic_prefix: [1, "2"] }],
    ["music-prepare", { response_format: "wav" }, { musicfamily: "other" }],
    ["music-prepare", { inference_steps: 8 }, { inference_steps: 1.5 }],
    ["music", { inference_steps: 1.5, caption: "melody" }, { inference_steps: "8" }],
    ["music", { semantic_prefix: [1, 2] }, { semantic_prefix: [1, "2"] }],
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
    if (request.backend === "ollama" && ["usage", "balance"].includes(request.operation)
        && !request.parameters?.http_path) prepared.api_key = "fixture";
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
    { backend: "vllm", operation: "token-generation", body: { token_ids: [1], sampling_params: { temperature: "invalid" }, stream: true } },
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
    from: "2026-01-01T00:00:00Z", until: "2026-01-02T00:00:00Z", totals: { request_count: 0, groups: [] }, buckets: [] };
if (!checkResult(usageRequest, usageResult)
    || checkResult(usageRequest, { ...usageResult, range: "7d" })
    || checkResult(usageRequest, { ...usageResult, scope: "self" })
    || checkResult(usageRequest, { ...usageResult, granularity: "day" })
    || checkResult(usageRequest, { ...usageResult, totals: { request_count: 0 } })
    || checkResult(usageRequest, { ...usageResult, buckets: [{ from: "2026-01-01T00:00:00Z", until: "2026-01-02T00:00:00Z", request_count: 0 }] }))
    throw new Error("Ollama usage request/response correlation failed");
const rankedUsage = { ...usageResult, totals: { request_count: 3, groups: [
    { model: "first", request_count: 2 }, { model: "second", request_count: 1 }] },
    buckets: [{ from: "2026-01-01T00:00:00Z", until: "2026-01-02T00:00:00Z", request_count: 1, groups: [{ model: "second", request_count: 1 }] }] };
if (!checkResult(usageRequest, rankedUsage)
    || checkResult(usageRequest, { ...rankedUsage, totals: { ...rankedUsage.totals,
        groups: [...rankedUsage.totals.groups, rankedUsage.totals.groups[0]] } })
    || checkResult(usageRequest, { ...rankedUsage, buckets: [{ ...rankedUsage.buckets[0],
        groups: [...rankedUsage.totals.groups].reverse() }] })
    || checkResult(usageRequest, { ...rankedUsage, buckets: [{ ...rankedUsage.buckets[0],
        groups: [{ model: "unknown", request_count: 1 }] }] }))
    throw new Error("Ollama usage model group ordering failed");
for (const invalid of ["aZ", "2026-02-29T00:00:00Z", "2026-01-01T24:00:00Z",
    "2026-01-01T00:00:00.Z", "2026-01-01T00:00:00+00:00", "2026-01-01T00:00:00Z\n"]) {
    if (checkResult(usageRequest, { ...usageResult, from: invalid }) || checkResult(
        { backend: "ollama", operation: "balance" },
        { included: { session: { remaining_percent: 50, resets_at: invalid } }, purchased: { balance_usd: 0 } }))
        throw new Error("Invalid Ollama UTC timestamp accepted");
}
if (!checkResult(usageRequest, { ...usageResult, from: "2024-02-29T00:00:00.123456789Z" }))
    throw new Error("Valid Ollama UTC timestamp rejected");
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
    ["koboldcpp", "music-prepare", { caption: "Example", bpm: 120, semantic_prefix: [1, 2], extra: true },
        { caption: "Example", semantic_prefix: ["1"] }],
    ["koboldcpp", "music-prepare", { audio_codes: "", rewrite_caption: true }, { rewrite_caption: "true" }],
    ["koboldcpp", "mcp", { jsonrpc: "2.0", id: 1, result: { tools: [{ name: "x", inputSchema: {} }] } },
        { jsonrpc: "2.0", id: 1, result: { tools: [] }, error: { code: 1, message: "x" } }],
    ["koboldcpp", "mcp", { jsonrpc: "2.0", id: "x", error: { code: -1, message: "failed" } },
        { jsonrpc: "2.0", id: "x", error: { code: "1", message: "failed" } }],
    ["ollama", "usage", { range: "24h", scope: "self", granularity: "hour", from: "2026-01-01T00:00:00Z", until: "2026-01-02T00:00:00Z",
        totals: { request_count: 1 }, buckets: [] }, { range: "24h", scope: "self", granularity: "hour",
        from: "2026-01-01T00:00:00Z", until: "2026-01-02T00:00:00Z", group_by: "model", totals: { request_count: 1 }, buckets: [] }],
    ["ollama", "balance", { included: { session: { remaining_percent: 50, resets_at: "2026-01-01T00:00:00Z" } },
        purchased: { balance_usd: 0 } }, { included: { session: { remaining_percent: 101, resets_at: "2026-01-01T00:00:00Z" } },
        purchased: { balance_usd: 0 } }],
    ["ollama", "account", { error: "unauthorized", signin_url: "https://ollama.com/connect?x" },
        { error: "unauthorized", signin_url: "http://example.com" }],
    ["ollama", "web-search", { results: null }, { results: [{ title: 1 }] }],
    ["ollama", "web-fetch", { title: "Page", content: "Body", links: null }, { content: "Body" }],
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
    ["vllm", "token-generation", { choices: [{ index: 0, token_ids: [1] }] }, { choices: [{ index: 0, token_ids: [-1] }] }],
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
if (process.argv[2] === "--schema-cases") {
    for (const [backend, operation, good, bad] of responseCases) {
        const rule = routes.find(r => r.backend === backend && r.operation === operation)?.response_schema;
        for (const value of [good, bad])
            console.log(JSON.stringify({ response_schema: rule, value, valid: valid(value, rule, rule) }));
    }
}
if (process.argv[2] !== "--schema-cases") {
    for (const [backend, operation, good, bad] of responseCases) {
        const request = examples.find(example => example.backend === backend && example.operation === operation)
            || { backend, operation };
        for (const value of [good, bad]) {
            try { checkResult(request, value); }
            catch { throw new Error("Result validator threw for " + backend + "/" + operation); }
        }
        for (const body of [null, false, 0, "", [], {}, { questions: [null] }, { input: [null] }]) {
            try { checkResult({ ...request, body }, good); }
            catch { throw new Error("Result validator threw for malformed request context " + backend + "/" + operation); }
        }
        for (const key of Object.keys(request.body || {})) {
            for (const value of [null, false, 0, "", [], {}]) {
                try { checkResult({ ...request, body: { ...request.body, [key]: value } }, good); }
                catch { throw new Error("Result validator threw for request field " + backend + "/" + operation + "/" + key); }
            }
        }
        const visit = (value, trail, depth) => {
            if (!value || typeof value !== "object" || depth > 3) return;
            for (const key of Object.keys(value).slice(0, 8)) {
                const next = [...trail, key];
                for (const replacement of [null, false, 0, "", [], {}]) {
                    const copy = structuredClone(good);
                    let parent = copy;
                    for (const segment of next.slice(0, -1)) parent = parent[segment];
                    parent[key] = replacement;
                    try { checkResult(request, copy); }
                    catch { throw new Error("Result validator threw for " + backend + "/" + operation + "/" + next.join("/")); }
                }
                visit(value[key], next, depth + 1);
            }
        };
        visit(good, [], 0);
    }
}
const classifyRequest = { backend: "vllm", operation: "classify", body: { input: ["a", "b"] } };
const upscaleRequest = { backend: "koboldcpp", operation: "image-upscale-batch",
    parameters: { images: ["a.png", "b.png"] } };
const pngFile = { content_type: "image/png", data_base64: "iVBORw0KGgo=" };
if (!checkResult(upscaleRequest, [pngFile, pngFile]) || checkResult(upscaleRequest, [pngFile])
    || checkResult(upscaleRequest, [pngFile, { ...pngFile, data_base64: "AA==" }])
    || checkResult(upscaleRequest, [pngFile, { ...pngFile, content_type: "image/jpeg" }])
    || checkResult(upscaleRequest, [pngFile, { ...pngFile, data_base64: "invalid!" }]))
    throw new Error("Invalid batch image response validation");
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
const speechStream = { backend: "vllm", operation: "speech", body: { input: "test", stream: true, response_format: "pcm" } };
const speechDelta = 'event: speech.audio.delta\ndata: {"type":"speech.audio.delta","audio":"AQIDBA==","response_format":"pcm","sample_rate":24000,"channels":1}\n\n';
const speechDone = 'event: speech.audio.done\ndata: {"type":"speech.audio.done","usage":{"input_tokens":1,"output_tokens":2,"total_tokens":3}}\n\n';
const speechBytes = speechDelta + speechDone;
if (!checkStream(speechStream, Buffer.from(speechBytes)) || checkStream(speechStream, speechDelta)
    || checkStream(speechStream, speechDone) || checkStream(speechStream, speechBytes + speechDelta)
    || checkStream(speechStream, speechBytes.replace("AQIDBA==", "%%%"))
    || checkStream(speechStream, speechBytes.replace('"pcm"', '"wav"'))
    || checkStream(speechStream, speechBytes.replace('"channels":1', '"channels":0'))
    || checkStream(speechStream, speechBytes.replace('AQIDBA==', 'AQID'))
    || !checkStream(speechStream, speechDelta + speechDelta + speechDone)
    || checkStream(speechStream, speechDelta + speechDelta.replace('24000', '48000') + speechDone)
    || checkStream(speechStream, speechDelta + speechDelta.replace('"channels":1', '"channels":2') + speechDone)
    || checkStream(speechStream, speechBytes.replace('"total_tokens":3', '"total_tokens":4'))
    || checkStream(speechStream, speechBytes.replace('event: speech.audio.done', 'event: speech.audio.error')))
    throw new Error("Invalid vLLM speech SSE validation");
const wavSpeechStream = { ...speechStream, body: { input: "test", stream: true, response_format: "wav" } };
const wavDelta = speechDelta.replace('"pcm"', '"wav"').replace('AQIDBA==', Buffer.from("RIFFxxxxWAVEdata").toString("base64"));
if (!checkStream(wavSpeechStream, wavDelta + speechDone)
    || checkStream(wavSpeechStream, wavDelta.replace(Buffer.from("RIFFxxxxWAVEdata").toString("base64"), 'AQIDBA==') + speechDone))
    throw new Error("Invalid vLLM speech SSE audio signature validation");
if (checkStream({ ...speechStream, body: { input: "test", stream_format: "audio" } }, speechBytes) !== null)
    throw new Error("Binary audio is not an SSE stream");
const cohereStream = { backend: "vllm", operation: "cohere-chat-stream" };
const cohereBytes = 'data: {"type":"message-start","id":"x"}\n\ndata: {"type":"content-delta"}\n\ndata: {"type":"message-end"}\n\n';
const routerStream = { backend: "llama-cpp", operation: "router-model-events" };
const routerBytes = 'data: {"model":"test","event":"status_change","data":{"status":"loaded"}}\n\n';
if (!checkStream(cohereStream, cohereBytes) || checkStream(cohereStream, cohereBytes.replace("message-start", "content-start"))
    || checkStream(cohereStream, cohereBytes.replace('"id":"x"', '"id":""'))
    || checkStream(cohereStream, cohereBytes + cohereBytes) || checkStream(cohereStream, cohereBytes.trim())
    || !checkStream(cohereStream, cohereBytes + "data: [DONE]\n\n")
    || checkStream(cohereStream, "data: [DONE]\n\n" + cohereBytes)
    || checkStream(cohereStream, cohereBytes + "data: [DONE]\n\ndata: [DONE]\n\n")
    || !checkStream(routerStream, routerBytes) || checkStream(routerStream, routerBytes.replace('"model":"test"', '"model":3'))
    || checkStream(routerStream, routerBytes.replace('{"status":"loaded"}', '[]')))
    throw new Error("Invalid Cohere or router SSE validation");
const omniSpeechResultRequest = { backend: 'vllm', operation: 'speech-stream' };
if (!checkResult(omniSpeechResultRequest, ['YQ==', 'Yg==']) || checkResult(omniSpeechResultRequest, [])
    || checkResult(omniSpeechResultRequest, ['']) || checkResult(omniSpeechResultRequest, ['not base64']))
    throw new Error('Invalid speech segment response');
const videoRequest = { backend: 'vllm', operation: 'video-stream' };
const videoEvents = [{ type: 'response.text.delta', delta: 'hello' }, { type: 'response.text.done', text: 'hello' },
    { type: 'session.done' }];
const videoOutputRequest = { backend: 'vllm', operation: 'video-stream-output' };
const videoOutputEvents = [{ type: 'video.start', format: 'm4s', request_id: 'v' },
    { type: 'video.chunk_metadata', request_id: 'v', byte_length: 2 }, { video_chunk_base64: 'YWE=' },
    { type: 'session.done', request_id: 'v', chunks: 1, stopped: false }];
const videoBytes = events => events.map(event => JSON.stringify(event)).join('\n') + '\n';
if (!checkStream(videoRequest, videoBytes(videoEvents))
    || !checkStream(videoRequest, videoBytes([{ type: 'response.output_audio.delta', data: 'YQ==', format: 'wav' },
        { type: 'video.frames.consumed', frame_ids: [1], frames: [{}], latest_pts_ms: null }, videoEvents[2]]))
    || checkStream(videoRequest, videoBytes([{ type: 'response.output_audio.delta', data: 'YQ==', format: 'pcm' }, videoEvents[2]]))
    || checkStream(videoRequest, videoBytes([{ type: 'response.output_audio.delta', data: 'invalid', format: 'wav' }, videoEvents[2]]))
    || checkStream(videoRequest, videoBytes([{ type: 'video.frames.consumed', frame_ids: [], frames: [], }, videoEvents[2]]))
    || checkStream(videoRequest, videoBytes(videoEvents.slice(0, -1)))
    || checkStream(videoRequest, videoBytes(videoEvents).replace('"delta":"hello"', '"delta":1'))
    || !checkStream(videoOutputRequest, videoBytes(videoOutputEvents))
    || checkStream(videoOutputRequest, videoBytes(videoOutputEvents).replace('"byte_length":2', '"byte_length":3'))
    || checkStream(videoOutputRequest, videoBytes(videoOutputEvents).replace('"chunks":1', '"chunks":2'))
    || checkStream(videoOutputRequest, videoBytes([videoOutputEvents[0], videoOutputEvents[2], videoOutputEvents[3]])))
    throw new Error('Invalid video stream lifecycle');
const llamaToolStream = { backend: 'llama-cpp', operation: 'stream', method: 'POST', path: '/tools' };
const toolFrames = 'data: {"chunk":"hello"}\n\ndata: {"done":true}\n\n';
if (!checkStream(llamaToolStream, toolFrames)
    || !checkStream(llamaToolStream, 'data: {"done":true,"error":"failed"}\n\n')
    || checkStream(llamaToolStream, toolFrames.trim())
    || checkStream(llamaToolStream, 'data: {"chunk":42}\n\ndata: {"done":true}\n\n')
    || checkStream(llamaToolStream, toolFrames + 'data: {"done":true}\n\n')
    || checkStream(llamaToolStream, 'data: [DONE]\n\n'))
    throw new Error('Invalid llama.cpp tool stream lifecycle');
const openpiRequest = { backend: 'vllm', operation: 'openpi-session',
    body: { requests: [{ endpoint: 'infer', sampling_params: { n: 2 } }, { endpoint: 'reset' }] } };
const openpiEvents = [
    { type: 'policy_server_config', config: { action_horizon: 2, action_dim: 1 } },
    { endpoint: 'infer', result: { __ndarray__: true, dtype: '|u1', shape: [2, 2, 1], data_base64: 'AAAAAA==' } },
    { endpoint: 'reset', result: { status: 'reset successful' } }
];
const openpiBytes = events => events.map(event => JSON.stringify(event)).join('\n') + '\n';
if (!checkStream(openpiRequest, openpiBytes(openpiEvents))
    || checkStream(openpiRequest, openpiBytes(openpiEvents).trim())
    || checkStream(openpiRequest, openpiBytes([openpiEvents[0], openpiEvents[2], openpiEvents[1]]))
    || checkStream(openpiRequest, openpiBytes(openpiEvents).replace('"shape":[2,2,1]', '"shape":[1,2,1]'))
    || checkStream(openpiRequest, openpiBytes(openpiEvents).replace('AAAAAA==', 'AAAA'))
    || checkStream(openpiRequest, openpiBytes(openpiEvents).replace('reset successful', 'failed')))
    throw new Error('Invalid OpenPI session validation');
const duplexRequest = { backend: 'vllm', operation: 'duplex' };
const duplexEvents = [
    { type: 'session.created', session: { id: 's', capabilities: {} } },
    { type: 'response.created', server_event_seq: 1 },
    { type: 'response.audio.delta', server_event_seq: 2, delta: 'YQ==' },
    { type: 'response.done', server_event_seq: 3, response: { status: 'completed' } },
    { type: 'session.closed', server_event_seq: 4 }
];
const duplexBytes = events => events.map(event => JSON.stringify(event)).join('\n') + '\n';
const resumedDuplexEvents = [
    { type: 'session.resumed', session: { id: 's' }, session_id: 's', resume_token: 'rotated', server_event_seq: 1 },
    { type: 'response.done', server_event_seq: 2, response: { status: 'completed' } },
    { type: 'session.closed', server_event_seq: 3 }
];
if (!checkStream(duplexRequest, duplexBytes(duplexEvents))
    || !checkStream({ ...duplexRequest, parameters: { resume_mode: true, resume_session_id: 's' } }, duplexBytes(resumedDuplexEvents))
    || checkStream({ ...duplexRequest, parameters: { resume_mode: true, resume_session_id: 'other' } }, duplexBytes(resumedDuplexEvents))
    || checkStream(duplexRequest, duplexBytes(duplexEvents).trim())
    || checkStream(duplexRequest, duplexBytes(duplexEvents).replace('"server_event_seq":2', '"server_event_seq":1'))
    || checkStream(duplexRequest, duplexBytes(duplexEvents).replace('"completed"', '"failed"'))
    || !checkStream(duplexRequest, duplexBytes(duplexEvents).replace('"completed"', '"cancelled"'))
    || !checkStream(duplexRequest, duplexBytes(duplexEvents).replace('"completed"', '"incomplete"'))
    || checkStream(duplexRequest, duplexBytes(duplexEvents).replace('"YQ=="', '"invalid"'))
    || checkStream(duplexRequest, duplexBytes([duplexEvents[0], duplexEvents[2], ...duplexEvents.slice(3)]))
    || !checkStream(duplexRequest, duplexBytes(duplexEvents).replace('"response.audio.delta"', '"response.output_audio.delta"').replace('"delta"', '"data"'))
    || !checkStream(duplexRequest, duplexBytes(duplexEvents).replace('"response.audio.delta"', '"response.output_audio.delta"'))
    || checkStream({ ...duplexRequest, parameters: { response_count: 2 } }, duplexBytes(duplexEvents))
    || checkStream(duplexRequest, duplexBytes(duplexEvents.filter(event => event.type !== 'response.created')))
    || checkStream(duplexRequest, duplexBytes(duplexEvents.filter(event => event.type !== 'response.done')))
    || checkStream(duplexRequest, duplexBytes([...duplexEvents.slice(0, 3),
        { type: 'response.created', server_event_seq: 3 }, ...duplexEvents.slice(3)]))
    || checkStream(duplexRequest, duplexBytes([...duplexEvents, duplexEvents[2]]))
    || checkStream(duplexRequest, duplexBytes([duplexEvents[0], { type: 'error', server_event_seq: 1 }, ...duplexEvents.slice(1)])))
    throw new Error('Invalid duplex lifecycle validation');
const actionCount = routes.reduce((count, route) => count + route.actions.length, 0);
if (process.argv[2] !== "--schema-cases")
    console.log("Validated " + examples.length + " SDK request examples, negative cases, " + responseCases.length
        + " response samples and " + actionCount + " action response contracts.");
}
