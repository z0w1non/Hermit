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
const { checkStream } = require(path.join(path.dirname(path.dirname(requestsFile)), "validate.cjs"));
{
    const request = { backend: "llama-cpp", operation: "task-events", body: { conversation_ids: ["chat::model"] } };
    const frame = event => "data: " + JSON.stringify(event) + "\n\n";
    const task = { id: 7, conv_id: "chat", status: "running", offset: 0 };
    const snapshot = frame({ event: "snapshot", tasks: [task] });
    const output = frame({ event: "task_output", conv_id: "chat", id: 7, offset: 4 });
    const exited = frame({ event: "task_exited", conv_id: "chat", task: { ...task, status: "exited" } });
    if (!checkStream(request, snapshot + output + exited) || !checkStream(request, snapshot)
        || checkStream(request, output) || checkStream(request, snapshot + snapshot)
        || checkStream(request, snapshot + output.replace('"chat"', '"other"'))
        || checkStream(request, snapshot + output.replace('"offset":4', '"offset":-1'))
        || checkStream(request, snapshot + output.slice(0, -1))) throw new Error("llama.cpp task event stream boundary");
}
{
    for (const operation of ["batch-chat", "pooling", "classify", "score", "generative-score", "cohere-embed"]) {
        const body = { model: "selected", messages: [[{ role: "user", content: "hi" }]],
            input: "hi", queries: "hi", documents: "hi", query: "hi", items: ["hi"],
            label_token_ids: [1], texts: ["hi"] };
        const request = { backend: "vllm", operation, model: "selected", body };
        if (!check(request) || check({ ...request, body: { ...body, model: "other" } }))
            throw new Error(operation + " model boundary");
    }
}
{
    const request = { backend: "vllm", operation: "token-generation", body: {
        token_ids: [1], sampling_params: { max_tokens: 2 }, output_mode: "text" } };
    const response = { output_mode: "text", choices: [{ index: 0, token_ids: [2], text: "a" }] };
    if (!check(request) || !checkResult(request, response)
        || checkResult(request, { ...response, choices: [{ token_ids: [2] }] })
        || checkResult(request, { ...response, output_mode: "tokens" })) throw new Error("Token generation result boundary");
    if (!check({ ...request, model: "selected" })
        || check({ ...request, model: "selected", body: { ...request.body, model: "other" } })
        || !check({ ...request, model: "selected", body: { ...request.body, model: "selected" } })
        || check({ ...request, body: { ...request.body, cache_salt: "invalid/salt" } }))
        throw new Error("Token generation model and salt boundary");
    const streaming = { ...request, body: { ...request.body, stream: true } };
    const frame = value => "data: " + JSON.stringify(value) + "\n\n";
    const stream = frame({ usage: null, choices: [{ index: 0, token_ids: [2], text: "a" }] }) + "data: [DONE]\n\n";
    if (!check(streaming) || !checkStream(streaming, stream)
        || checkStream(streaming, stream.replace("[DONE]", "[BROKEN]"))
        || checkStream(streaming, stream.replace('"text":"a"', '"text":2'))
        || checkStream(streaming, stream + frame({ choices: [] }))) throw new Error("Token generation stream boundary");
    const derender = { ...request, body: { ...request.body, output_mode: "derender" } };
    if (!checkResult(derender, { choices: [{ index: 0, token_ids: [], message: { role: "assistant", content: null } }] })
        || checkResult(derender, { choices: [{ index: 0, token_ids: [], message: { role: "user" } }] }))
        throw new Error("Token generation derender boundary");
    const hidden = { ...derender, body: { ...derender.body, parse_context: { include_reasoning: false } } };
    const hiddenResult = { choices: [{ index: 0, token_ids: null, message: { role: "assistant", reasoning: null } }] };
    const hiddenStream = { ...hidden, body: { ...hidden.body, stream: true } };
    const hiddenFrames = frame({ choices: [{ index: 0, token_ids: null, delta: { content: "a" } }] }) + "data: [DONE]\n\n";
    if (!checkResult(hidden, hiddenResult) || checkResult(derender, hiddenResult)
        || !checkStream(hiddenStream, hiddenFrames)
        || checkStream({ ...derender, body: { ...derender.body, stream: true } }, hiddenFrames))
        throw new Error("Hidden reasoning metadata boundary");
}
{
    const request = { backend: "text-generation-webui", operation: "messages" };
    const events = [
        { type: "message_start", message: { id: "m", type: "message", role: "assistant", model: "m",
            content: [], stop_reason: null, stop_sequence: null, usage: { input_tokens: 1, output_tokens: 0 } } },
        { type: "content_block_start", index: 0, content_block: { type: "text", text: "" } },
        { type: "content_block_delta", index: 0, delta: { type: "text_delta", text: "hello" } },
        { type: "content_block_stop", index: 0 },
        { type: "message_delta", delta: { stop_reason: "end_turn", stop_sequence: null }, usage: { output_tokens: 1 } },
        { type: "message_stop" }
    ];
    const encode = items => items.map(e => "event: " + e.type + "\ndata: " + JSON.stringify(e) + "\n\n").join("");
    if (!checkStream(request, encode(events))) throw new Error("TextGen Messages stream rejected");
    const toolEvents = [events[0], { type: "content_block_start", index: 0,
        content_block: { type: "tool_use", id: "tool1", name: "lookup", input: {} } },
        { type: "content_block_delta", index: 0, delta: { type: "input_json_delta", partial_json: '{"q":' } },
        { type: "content_block_delta", index: 0, delta: { type: "input_json_delta", partial_json: '"x"}' } },
        ...events.slice(3)];
    if (!checkStream(request, encode(toolEvents))) throw new Error("Fragmented tool input rejected");
    const named = { ...request, backend: "vllm", body: { tool_choice: { type: "tool", name: "lookup" } } };
    if (!checkStream(named, encode(toolEvents)) || checkStream(named, encode(events)))
        throw new Error("Named tool stream response mismatch");
    for (const partial_json of ["", "[]", '{"q":1,"q":2}', "{" ]) {
        const invalid = [toolEvents[0], toolEvents[1], { ...toolEvents[2], delta: { type: "input_json_delta", partial_json } },
            ...events.slice(3)];
        if (checkStream(request, encode(invalid))) throw new Error("Invalid streamed tool input accepted");
    }
    const ollama = { ...request, backend: "ollama" };
    const native = structuredClone(events);
    delete native[0].message.stop_reason;
    delete native[0].message.stop_sequence;
    delete native[4].delta.stop_sequence;
    if (!checkStream(ollama, encode(native)) || checkStream(request, encode(native)))
        throw new Error("Ollama Messages optional stop metadata boundary failed");
    for (const backend of ["llama-cpp", "vllm", "lm-studio", "koboldcpp"]) {
        const nativeRequest = { ...request, backend };
        if (!checkStream(nativeRequest, encode(native)) || checkStream(nativeRequest, encode(native.slice(0, -1))))
            throw new Error(backend + " Messages stream boundary failed");
    }
    const response = { id: "m", type: "message", role: "assistant", model: "m", content: [{ type: "text", text: "hello" }] };
    if (checkResult(named, response) || !checkResult(named, { ...response,
        content: [{ type: "tool_use", id: "t", name: "lookup", input: {} }] }))
        throw new Error("Named tool response mismatch");
    const ollamaRequest = { backend: "ollama", operation: "messages" };
    const ollamaBody = { model: "m", max_tokens: 10, messages: [{ role: "user", content: "hello" }] };
    if (!check({ ...ollamaRequest, body: ollamaBody })) throw new Error("Ollama Messages valid input rejected");
    const commonSchema = load("common.json");
    const vllmMessages = { backend: "vllm", operation: "messages", body: { model: "m", max_tokens: 10,
        messages: [{ role: "user", content: "hello" }], stop_sequences: ["a", "b", "c", "d"], top_k: null, metadata: null } };
    if (!check(vllmMessages) || check({ ...vllmMessages, body: { ...vllmMessages.body, stop_sequences: ["a", "b", "c", "d", "e"] } })
        || check({ ...vllmMessages, body: { ...vllmMessages.body, top_k: "1" } }))
        throw new Error("vLLM Messages sampler boundary failed");
    if (!check({ ...vllmMessages, body: { ...vllmMessages.body, stream: null } })
        || check({ ...vllmMessages, body: { ...vllmMessages.body, stream: "false" } }))
        throw new Error("vLLM Messages nullable stream boundary failed");
    if (!check({ ...vllmMessages, body: { ...vllmMessages.body, messages: [{ role: "system", content: "policy" }] } }))
        throw new Error("vLLM Messages system role rejected");
    for (const options of [{ tools: [{}] }, { tool_choice: { type: "tool" } }, { output_config: { effort: "invalid" } },
        { thinking: { type: "enabled" } },
        { thinking: { type: "enabled", budget_tokens: 1024 } }, { messages: [{ role: "user", content: [{ type: "tool_removal" }] }] }])
        if (check({ ...vllmMessages, body: { ...vllmMessages.body, ...options } }))
            throw new Error("vLLM Messages tool or thinking boundary accepted");
    if (!check({ ...vllmMessages, body: { ...vllmMessages.body, max_tokens: 2048, thinking: { type: "enabled", budget_tokens: 1024 } } }))
        throw new Error("vLLM Messages thinking budget rejected");
    for (const cache_salt of ["", "a/b", "a@b", "a\\b", "x".repeat(129), 1])
        if (check({ ...vllmMessages, body: { ...vllmMessages.body, cache_salt } }))
            throw new Error("vLLM Messages cache salt boundary failed");
    if (!check({ ...vllmMessages, body: { ...vllmMessages.body, cache_salt: "x".repeat(128) } }))
        throw new Error("vLLM Messages cache salt limit rejected");
    for (const value of [null, false, 1, "text"])
        if (!schemaValid(value, commonSchema.$defs.noCacheControl, commonSchema)) throw new Error("Schema scalar union rejected");
    if (schemaValid({ nested: [{ cache_control: null }] }, commonSchema.$defs.noCacheControl, commonSchema))
        throw new Error("Recursive schema accepted cache_control");
    for (const patch of [{ tool_choice: null }, { metadata: {} },
        { messages: [{ role: "user", content: [{ type: "text", text: "x", cache_control: {} }] }] }]) {
        const body = { ...ollamaBody, ...patch };
        const schema = load("ollama.json");
        if (schemaValid({ ...ollamaRequest, body }, schema, schema)
            || check({ ...ollamaRequest, body }) || check({ ...ollamaRequest, body_json: JSON.stringify(body) }))
            throw new Error("Ollama Messages unsupported field accepted");
    }
    for (const backend of ["llama-cpp", "vllm", "lm-studio", "koboldcpp"]) {
        const route = { backend, operation: "messages" };
        const body = { model: "m", max_tokens: 10, messages: [{ role: "user", content: "hello" }] };
        const schema = load(backend + ".json");
        if (!check({ ...route, body }) || !schemaValid({ ...route, body }, schema, schema)
            || !checkResult(route, response)) throw new Error(backend + " Messages valid contract rejected");
        for (const invalid of [{ ...body, model: "" }, { ...body, max_tokens: 0 }, { ...body, messages: [] },
            { ...body, messages: [{ role: backend === "vllm" ? "function" : "system", content: "hello" }] }]) {
            if (check({ ...route, body: invalid }) || schemaValid({ ...route, body: invalid }, schema, schema))
                throw new Error(backend + " Messages invalid request accepted");
        }
        for (const invalid of [{ ...response, content: [{ type: "text", text: 1 }] },
            { ...response, stop_reason: false }, { ...response, usage: { input_tokens: -1, output_tokens: 1 } }])
            if (checkResult(route, invalid)) throw new Error(backend + " Messages invalid response accepted");
    }
    for (const invalid of [events.slice(0, -1), [...events, events[1]], [events[0], events[2], ...events.slice(3)],
        [events[0], events[1], { ...events[2], index: 1 }, ...events.slice(3)],
        [events[0], events[1], { ...events[2], delta: { type: "input_json_delta", partial_json: "{}" } }, ...events.slice(3)]])
        if (checkStream(request, encode(invalid))) throw new Error("Invalid TextGen Messages stream accepted");
}
{
    const request = { backend: "text-generation-webui", operation: "messages" };
    const body = { max_tokens: 10, messages: [{ role: "user", content: "hello" }] };
    const schema = load(request.backend + ".json");
    if (!check({ ...request, body: { ...body, system: "system", tools: [], temperature: null } }))
        throw new Error("TextGen messages valid options rejected");
    for (const field of ["model", "temperature", "top_p", "system", "stop_sequences", "tools", "tool_choice", "thinking", "metadata", "stream"]) {
        const invalid = { ...body, [field]: field === "stream" ? "invalid" : false };
        if (check({ ...request, body: invalid }) || check({ ...request, body_json: JSON.stringify(invalid) }))
            throw new Error("TextGen messages invalid option accepted: " + field);
    }
    for (const patch of [
        { system: [{ type: "image" }] }, { messages: [{ role: "user", content: [null] }] },
        { messages: [{ role: "user", content: [{ type: "image", source: { type: "url" } }] }] },
        { messages: [{ role: "user", content: [{ type: "tool_result", tool_use_id: "x", content: [{ type: "image" }] }] }] },
        { messages: [{ role: "assistant", content: [{ type: "tool_use", id: "x", name: "f", input: 1 }] }] },
        { tools: [{}] }, { tool_choice: { type: "unknown" } }, { tool_choice: { type: "tool" } }
    ]) {
        const invalid = { ...body, ...patch };
        if (schemaValid({ ...request, body: invalid }, schema, schema)
            || check({ ...request, body: invalid }) || check({ ...request, body_json: JSON.stringify(invalid) }))
            throw new Error("TextGen messages invalid content accepted");
    }
    const valid = { ...request, body: { ...body, system: [{ type: "text", text: "system" }],
        tools: [{ name: "lookup", input_schema: { type: "object" } }], tool_choice: { type: "tool", name: "lookup" },
        messages: [{ role: "assistant", content: [{ type: "thinking", thinking: "reason" },
            { type: "tool_use", id: "x", name: "lookup", input: {} }] },
            { role: "user", content: [{ type: "tool_result", tool_use_id: "x", content: [{ type: "text", text: "result" }] }] }] } };
    if (!check(valid) || !schemaValid(valid, schema, schema))
        throw new Error("TextGen messages valid blocks rejected");
}
{
    const model = { backend: "text-generation-webui", operation: "model", action: "load" };
    const lora = { ...model, operation: "lora" };
    for (const body of [{ model_name: "m", args: 1 }, { model_name: "m", instruction_template: false },
        { model_name: "m", instruction_template_str: [] }]) {
        if (check({ ...model, body }) || check({ ...model, body_json: JSON.stringify(body) }))
            throw new Error("TextGen model load options boundary failed");
    }
    if (!check({ ...model, body: { model_name: "m", args: null, instruction_template: "t", instruction_template_str: null } })
        || !check({ ...lora, body: { lora_names: [] } }) || check({ ...lora, body: { lora_names: [1] } })
        || check({ ...model, action: "unload", body: {} }) || check({ ...lora, action: "unload", body_json: "{}" }))
        throw new Error("TextGen management input boundary failed");
}
{
    const encode = { backend: "text-generation-webui", operation: "tokenize", prompt: "hello" };
    const decode = { backend: encode.backend, operation: "detokenize", tokens: [1, 2] };
    if (!check(encode) || check({ ...encode, body: { text: "ignored" } })
        || !check(decode) || !check({ backend: decode.backend, operation: decode.operation, tokens_json: "[1,2]" })
        || check({ ...decode, tokens: [] }) || check({ ...decode, tokens: [-1] })
        || check({ ...decode, prompt: "ignored" }) || check({ ...decode, body: {} })
        || !checkResult(encode, { tokens: [1, 2], length: 2 })
        || checkResult(encode, { tokens: [1, 2], length: 1 }))
        throw new Error("TextGen tokenizer boundary failed");
}
{
    const request = { backend: "text-generation-webui", operation: "embeddings", inputs: ["first", "second"] };
    const response = { object: "list", model: "embed", usage: { prompt_tokens: 0, total_tokens: 0 }, data: [
        { object: "embedding", index: 1, embedding: [0.2, 0.3] },
        { object: "embedding", index: 0, embedding: [0.1, 0.4] }] };
    if (!check(request) || check({ backend: request.backend, operation: request.operation })
        || !checkResult(request, response)) throw new Error("TextGen embedding acceptance failed");
    for (const body of [{ encoding_format: null }, { encoding_format: 1 }, { user: false }, { model: "ignored" }]) {
        if (check({ ...request, body }) || check({ ...request, body_json: JSON.stringify(body) }))
            throw new Error("TextGen embedding options boundary failed");
    }
    if (!check({ ...request, body: { encoding_format: "base64", user: null } }))
        throw new Error("TextGen embedding nullable user rejected");
    for (const invalid of [{ ...response, model: "" }, { ...response, usage: {} },
        { ...response, data: response.data.slice(1) },
        { ...response, data: [response.data[0], response.data[0]] },
        { ...response, data: [response.data[0], { ...response.data[1], embedding: [0.1] }] },
        { ...response, data: [response.data[0], { ...response.data[1], object: "other" }] }]) {
        if (checkResult(request, invalid)) throw new Error("TextGen embedding response boundary failed");
    }
    const encoded = { ...response, data: response.data.map(item => ({ ...item, embedding: "AACAPw==" })) };
    if (!checkResult({ ...request, body: { encoding_format: "base64" } }, encoded)
        || checkResult({ ...request, body: { encoding_format: "base64" } }, response))
        throw new Error("TextGen embedding encoding boundary failed");
}
{
    const request = { backend: "text-generation-webui", operation: "chat-prompt" };
    const bodies = [{ messages: [{}] }, { messages: [] }, { messages: [{ role: "function", content: "x" }] },
        { messages: [{ role: "user", content: null }] },
        { messages: [{ role: "user", content: [{ type: "audio" }] }] },
        { messages: [{ role: "user", content: [{ type: "image_url", image_url: {} }] }] }];
    for (const body of bodies) {
        if (check({ ...request, body }) || check({ ...request, body_json: JSON.stringify(body) }))
            throw new Error("TextGen chat prompt input boundary failed");
    }
    for (const messages of [[{ role: "user", content: [{ type: "text", text: "hello" }] }],
        [{ role: "user", content: [{ type: "image_url", image_url: { url: "data:image/png;base64,AA==" } }] }],
        [{ role: "assistant", content: null, tool_calls: [{ id: "call" }] }]]) {
        if (!check({ ...request, body: { messages } })) throw new Error("TextGen chat prompt input acceptance failed");
    }
}
{
    const request = { backend: "text-generation-webui", operation: "logits" };
    for (const body of [{}, { prompt: 1 }, { prompt: "x", use_samplers: 1 },
        { prompt: "x", top_logits: 1.5 }, { prompt: "x", temperature: "0.5" },
        { prompt: "x", top_k: "20" }]) {
        if (check({ ...request, body }) || check({ ...request, body_json: JSON.stringify(body) }))
            throw new Error("TextGen logits input boundary failed");
    }
    for (const body of [{ prompt: "" }, { prompt: "x", use_samplers: true, top_logits: null,
        temperature: 0.5, top_k: 20, sampler_priority: ["top_k"] }]) {
        if (!check({ ...request, body }) || !check({ ...request, body_json: JSON.stringify(body) }))
            throw new Error("TextGen logits input acceptance failed");
    }
}
{
    const request = { backend: "text-generation-webui", operation: "tg-image",
        body: { prompt: "blue square", n: 2, batch_count: 2 } };
    for (const body of [{}, { prompt: "" }, { prompt: "x", steps: 0 }, { prompt: "x", cfg_scale: -1 },
        { prompt: "x", batch_size: 0 }, { prompt: "x", n: 1.5 }, { prompt: "x", batch_count: null },
        { prompt: "x", image_seed: "1" }, { prompt: "x", response_format: false }, { prompt: "x", user: 1 }]) {
        if (check({ ...request, body }) || check({ backend: request.backend, operation: request.operation,
            body_json: JSON.stringify(body) }))
            throw new Error("TextGen image input boundary failed");
    }
    if (!check({ ...request, body: { prompt: "x", batch_size: null, model: null, user: null } }))
        throw new Error("TextGen nullable image options failed");
    const image = { b64_json: "iVBORw0KGgo=" };
    const response = { created: 1, data: [image, image, image, image] };
    if (!checkResult(request, response) || checkResult(request, { ...response, data: [] })
        || checkResult(request, { ...response, data: [image] })
        || checkResult(request, { ...response, data: [image, image, image, { b64_json: "aW1hZ2U=" }] })
        || !checkResult({ ...request, body: { prompt: "blue square", response_format: "url" } },
            { created: 1, data: [{ url: "data:image/png;base64,iVBORw0KGgo=" }] })
        || checkResult({ ...request, body: { prompt: "blue square", response_format: "url" } },
            { created: 1, data: [{ url: "https://example.invalid/image.png" }] }))
        throw new Error("TextGen image response contract failed");
}
{
    const request = { backend: "vllm", operation: "count-message-tokens" };
    if (!checkResult(request, { input_tokens: 0, context_management: { original_input_tokens: 0 } })
        || checkResult(request, { input_tokens: 0, context_management: {} }) !== false)
        throw new Error("vLLM count tokens context management contract");
}
{
    for (const backend of ["vllm", "llama-cpp"]) {
        const request = { backend, operation: "count-message-tokens" };
        const body = { model: "m", messages: [{ role: "user", content: "hello" }] };
        const schema = load(backend + ".json");
        if (!check({ ...request, body })) throw new Error("Count message tokens valid input rejected");
        if (backend === "vllm") {
            const advanced = { model: "m", messages: [{ role: "system", content: "policy" }],
                thinking: { type: "enabled", budget_tokens: 1024 }, tools: [{ name: "lookup", input_schema: {} }] };
            if (!check({ ...request, body: advanced }) || !schemaValid({ ...request, body: advanced }, schema, schema))
                throw new Error("vLLM count message tokens advanced input rejected");
            for (const patch of [{ tools: [{}] }, { thinking: { type: "enabled" } }, { tool_choice: { type: "tool" } }])
                if (check({ ...request, body: { ...advanced, ...patch } }))
                    throw new Error("vLLM count message tokens invalid options accepted");
        }
        for (const invalid of [{}, { ...body, model: "" }, { ...body, messages: [{}] },
            { ...body, messages: [{ role: backend === "vllm" ? "function" : "system", content: "hello" }] }])
            if (check({ ...request, body: invalid }) || schemaValid({ ...request, body: invalid }, schema, schema))
                throw new Error("Count message tokens invalid input accepted");
    }
    for (const backend of ["text-generation-webui", "koboldcpp", "lm-studio", "ollama"])
        if (check({ backend, operation: "count-message-tokens", body: { model: "m", messages: [] } }) !== false)
            throw new Error("Unsupported count message tokens route exposed");
}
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
        {
            const request = { backend: "comfyui", operation: "stream", method: "GET", path: "/system_stats",
                host: "127.0.0.1", port };
            if (check(request)) throw new Error("ComfyUI generic stream is not supported");
            cases.push({ key: "comfyui/stream", name: "unsupported operation", request });
        }
        for (const backend of ["text-generation-webui", "koboldcpp", "llama-cpp", "vllm"]) {
            const base = { backend, operation: "detokenize", host: "127.0.0.1", port };
            if (!check({ ...base, tokens: [0, 2147483647] })
                || !check({ ...base, tokens_json: "[0.0,1e0]" })) throw new Error("Valid token IDs rejected");
            for (const fields of [{ tokens: [] }, { tokens: [-1] }, { tokens: [1.5] },
                { tokens: [2147483648] }, { tokens_json: "[4294967297]" }, { tokens_json: "[]" },
                { tokens: [1], body: {} }, { tokens: [1], prompt: "ignored" }, { tokens: [1], inputs: ["ignored"] }]) {
                const request = { ...base, ...fields };
                if (check(request)) throw new Error("Invalid token IDs accepted by " + backend);
                cases.push({ key: backend + "/detokenize", name: "invalid tokens", request });
            }
        }
        for (const value of ["0", "65536", "99999", "000001", "80\n", "80\r", "80\u2028", "+80", " 80", "80 "]) {
            const request = { backend: "ollama", operation: "models", host: "127.0.0.1", port: value };
            if (check(request)) throw new Error("SDK accepted invalid port");
            cases.push({ key: "ollama/models", name: "invalid port", request });
        }
        {
            for (const operation of ["request", "stream"]) {
                const base = { backend: "ollama", operation, host: "127.0.0.1", port, path: "/api/test" };
                for (const method of ["GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"])
                    if (!check({ ...base, method })) throw new Error("Valid HTTP method rejected");
                for (const [name, fields] of [
                    ["method", { method: "get" }], ["unsupported method", { method: "TRACE" }],
                    ["scalar body", { body: "text" }], ["encoded scalar", { body_json: "1" }],
                    ["empty binary", { data_base64: "" }], ["invalid binary", { data_base64: "!" }],
                    ["binary and JSON", { data_base64: "YQ==", body: {} }],
                    ["content type control", { content_type: "text/plain\r\nX: y" }]
                ]) {
                    const request = { ...base, ...fields };
                    if (check(request)) throw new Error("SDK accepted HTTP " + name);
                    cases.push({ key: "ollama/" + operation, name, request });
                }
            }
        }
        {
            const base = { backend: "ollama", operation: "websocket", host: "127.0.0.1", port, path: "/ws" };
            if (!check({ ...base, messages: [{ text: '{"type":"ping"}' }, { binary_base64: "YQ==" }] }))
                throw new Error("Valid WebSocket frames rejected");
            for (const [name, fields] of [
                ["method", { method: "POST" }], ["body", { body: {} }],
                ["upgrade header", { headers: { Upgrade: "websocket" } }],
                ["key header", { headers: { "Sec-WebSocket-Key": "fixture" } }],
                ["non-object frame", { messages: [{ text: "[]" }] }],
                ["invalid JSON frame", { messages: [{ text: "ping" }] }],
                ["duplicate frame field", { messages: [{ text: '{"a":1,"a":2}' }] }],
                ["invalid binary", { messages: [{ binary_base64: "!" }] }],
                ["frame order", { messages: [{ binary_base64: "YQ==" }, { text: "{}" }] }]
            ]) {
                const request = { ...base, ...fields };
                if (check(request)) throw new Error("SDK accepted WebSocket " + name);
                cases.push({ key: "ollama/websocket", name, request });
            }
            const handshake = { ...base, operation: "websocket-handshake" };
            for (const fields of [{ method: "POST" }, { messages: [] }, { receive_count: 1 }]) {
                const request = { ...handshake, ...fields };
                if (check(request)) throw new Error("SDK accepted unused handshake options");
                cases.push({ key: "ollama/websocket-handshake", name: "unused options", request });
            }
        }
        {
            for (const operation of ["request", "stream", "websocket", "websocket-handshake"]) {
                const base = { backend: "ollama", operation, host: "127.0.0.1", port };
                for (const path of ["/", "/models/a%2Fb?cursor=x%20y", "/path?next=..%2Fother"])
                    if (!check({ ...base, path })) throw new Error("Valid local target rejected");
                for (const path of ["relative", "//remote/path", "/a/../b", "/a/%2e%2e/b", "/a/%252e%252e/b",
                    "/a%2F..%2Fb", "/a%5Cb", "/a%00b", "/a%7Fb", "/a%", "/a?x=%GG", "/a#fragment", "/a b", "/a\\b"]) {
                    const request = { ...base, path };
                    if (check(request)) throw new Error("SDK accepted unsafe local target " + operation);
                    cases.push({ key: "ollama/" + operation, name: "unsafe target", request });
                }
            }
        }
        {
            const base = { backend: "ollama", operation: "models", host: "127.0.0.1", port };
            if (!check({ ...base, headers: { "X-Trace": "value\tpart" } })
                || !check({ ...base, headers_json: "" })) throw new Error("Valid header rejected");
            for (const [name, fields] of [
                ["reserved host", { headers: { Host: "example" } }],
                ["reserved type", { headers: { "Content-Type": "application/json" } }],
                ["invalid name", { headers: { "X Bad": "value" } }],
                ["control value", { headers: { "X-Trace": "a\r\nb" } }],
                ["case duplicate", { headers: { "X-Trace": "a", "x-trace": "b" } }],
                ["encoded duplicate", { headers_json: '{"X-Trace":"a","x-trace":"b"}' }],
                ["authorization conflict", { api_key: "fixture", headers: { Authorization: "Bearer other" } }]
            ]) {
                const request = { ...base, ...fields };
                if (check(request)) throw new Error("SDK accepted " + name);
                cases.push({ key: "ollama/models", name, request });
            }
            const messages = examples.find(example => example.backend === "text-generation-webui" && example.operation === "messages");
            if (!messages) throw new Error("Missing TextGen messages example");
            const conflict = { ...messages, host: "127.0.0.1", port, api_key: "fixture", headers: { "X-Api-Key": "other" } };
            if (check(conflict)) throw new Error("SDK accepted native API key conflict");
            cases.push({ key: "text-generation-webui/messages", name: "native API key conflict", request: conflict });
        }
        {
            const base = { backend: "llama-cpp", operation: "tts", host: "127.0.0.1", port };
            const multipart = { ...base, data_base64: "YQ==", content_type: "multipart/form-data; boundary=test" };
            for (const [name, request] of [
                ["missing input", { ...base, body: { input: "" } }],
                ["format", { ...base, body: { input: "hello", response_format: "mp3" } }],
                ["flow steps", { ...base, body: { input: "hello", flow_steps: 1025 } }],
                ["zero speed", { ...base, body_json: '{"input":"hello","speed":0}' }],
                ["missing boundary", { ...multipart, content_type: "multipart/form-data" }],
                ["multipart model", { ...multipart, model: "model" }]
            ]) {
                if (check(request)) throw new Error("SDK accepted invalid llama.cpp TTS " + name);
                cases.push({ key: "llama-cpp/tts", name, request });
            }
        }
        for (const backend of ["vllm", "llama-cpp", "ollama", "koboldcpp", "lm-studio"]) {
            for (const [name, fields] of [["missing model", { prompt: "hello" }],
                ["missing input", { model: "m" }], ["invalid input", { model: "m", body: { input: 1 } }],
                ["conflicting input", { model: "m", prompt: "hello", body: { input: "other" } }]]) {
                const request = { backend, operation: "responses", host: "127.0.0.1", port, ...fields };
                if (check(request)) throw new Error("SDK accepted invalid Responses request " + backend + "/" + name);
                cases.push({ key: backend + "/responses", name, request });
            }
        }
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
            const array = { __ndarray__: true, dtype: "|u1", shape: [1, 1, 3], data_base64: "AAAA" };
            const base = { backend: "vllm", operation: "openpi-session", host: "127.0.0.1", port,
                body: { requests: [{ endpoint: "infer", images: { image: array } }, { endpoint: "reset" }] } };
            if (!check(base)) throw new Error("SDK rejected OpenPI session");
            for (const requests of [[], [{ endpoint: "other" }], [{ endpoint: null }], [{ sampling_params: { n: 0 } }],
                ...[{ shape: [2, 2, 3] }, { dtype: "|f4" }, { data_base64: "AAAB=" }, { shape: [-1] }]
                    .map(change => [{ images: { image: { ...array, ...change } } }])]) {
                const request = { ...base, body: { requests } };
                if (check(request)) throw new Error("SDK accepted invalid OpenPI session");
                cases.push({ key: "vllm/openpi-session", name: "invalid OpenPI session", request });
            }
        }
        {
            const base = { backend: "vllm", operation: "speech-stream", host: "127.0.0.1", port, prompt: "hello" };
            if (!check(base)) throw new Error("SDK rejected speech stream");
            for (const change of [{ prompt: "" }, { body: { input: "ignored" } }, { body: { stream: true } },
                { body: { response_format: "mp3" } }, { body: { text_input_mode: "unknown" } },
                { body: { stream_audio: 1 } }]) {
                const request = { ...base, ...change };
                if (check(request)) throw new Error("SDK accepted invalid speech stream");
                cases.push({ key: "vllm/speech-stream", name: "invalid speech stream", request });
            }
        }
        {
            const base = { backend: "vllm", operation: "duplex", host: "127.0.0.1", port, model: "m", body: {},
                messages: [{ text: '{"type":"input.text.append","text":"hello"}' }] };
            if (!check(base)) throw new Error("SDK rejected duplex session");
            for (const request of [{ ...base, parameters: { response_count: 0 } }, { ...base, messages: [] },
                { ...base, messages: [{ text: '{"type":"session.close"}' }] },
                { ...base, messages: [{ text: '{"type":"a","type":"b"}' }] },
                { ...base, parameters: { resume_mode: true } }]) {
                if (check(request)) throw new Error("SDK accepted invalid duplex session");
                cases.push({ key: "vllm/duplex", name: "invalid duplex session", request });
            }
            const resume = { backend: "vllm", operation: "duplex", host: "127.0.0.1", port,
                parameters: { resume_mode: true, resume_session_id: "s", resume_token: "t", last_received_server_event_seq: 0 } };
            if (!check(resume)) throw new Error("SDK rejected duplex resume");
        }
        {
            for (const operation of ["cohere-chat", "cohere-chat-stream"]) {
                const base = { backend: "vllm", operation, host: "127.0.0.1", port,
                    body: { model: "m", messages: [{ role: "user", content: "hello" }] } };
                if (!check({ ...base, model: "m" })) throw new Error("SDK rejected matching Cohere model");
                const request = { ...base, model: "other" };
                if (check(request)) throw new Error("SDK accepted conflicting Cohere model");
                cases.push({ key: "vllm/" + operation, name: "conflicting model", request });
            }
        }
        {
            const base = { backend: "vllm", operation: "rerank", host: "127.0.0.1", port,
                body: { model: "m", query: "q", documents: ["a"] } };
            if (!check({ ...base, model: "m" })) throw new Error("SDK rejected matching rerank model");
            const request = { ...base, model: "other" };
            if (check(request)) throw new Error("SDK accepted conflicting rerank model");
            cases.push({ key: "vllm/rerank", name: "conflicting model", request });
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
                { lines: [{ ...line, silenceAfter: -1 }, line] },
                { lines: [{ ...line, speaker: "speaker" }] }]],
            ["/api/user_dict_word", "POST", { surface: "a", pronunciation: "a", accent_type: 0 },
                [{ surface: "a", pronunciation: "a", accent_type: -1 }, { surface: "a", pronunciation: "a", accent_type: 0, priority: 11 }]],
            ["/api/user_dict_word/not-a-uuid", "PUT", { surface: "a", pronunciation: "a", accent_type: 0 }, []]
        ];
        if (!check({ ...editorBase, path: "/api/synthesis", method: "POST", body: { ...line, speaker: "speaker" } })
            || !check({ ...editorBase, path: "/api/multi_synthesis", method: "POST",
                body: { lines: [{ ...line, speaker: null }] } }))
            throw new Error("Editor speaker scope boundary");
        for (const path of ["/api/version", "/api/models_info", "/api/user_dict"]) {
            const request = { ...editorBase, path, method: "GET" };
            if (!check(request) || check({ ...request, body: {} })
                || check({ ...request, body_json: "{}" }) || check({ ...request, method: "POST" }))
                throw new Error("SDK accepted an invalid editor read request " + path);
            for (const invalid of [{ ...request, body: {} }, { ...request, body_json: "{}" },
                { ...request, method: "POST" }])
                cases.push({ key: path, name: "editor read", request: invalid });
        }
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
            const schema = load(example.backend + ".json").oneOf.find(rule =>
                rule.properties.operation.const === example.operation);
            // Check operation-specific required inputs as well as fields inside
            // backend JSON bodies. Discriminator fields are covered separately.
            for (const field of schema.required || []) {
                if (["backend", "operation", "action"].includes(field) || !Object.hasOwn(example, field)) continue;
                const request = structuredClone(example);
                delete request[field];
                if (check(request))
                    throw new Error("SDK validator accepted missing required input "
                        + [example.backend, example.operation, field].join("/"));
                if (JSON.stringify(request).includes("@file:")) continue;
                request.host = "127.0.0.1";
                request.port = port;
                cases.push({ key: [example.backend, example.operation, example.action || ""].join("/"),
                    name: "missing " + field, request });
            }
            if (!example.body || typeof example.body !== "object" || Array.isArray(example.body)) continue;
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
