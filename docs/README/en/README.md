# Hermit

Language: [日本語](../../../README.md) | English

Browse project documentation by topic in the [documentation guide](../../README.md).

Hermit is a C++20 command-line application with process and HTTPS adapters for Windows, Linux, and macOS. The Linux/macOS build and runtime matrix is still being verified. It connects to text, image, speech, and video generation backends, expands prompt templates, runs iterative workflows, and saves generated output.

Supported backends include [text-generation-webui](https://github.com/oobabooga/text-generation-webui), [KoboldCpp](https://github.com/LostRuins/koboldcpp), [AUTOMATIC1111 Stable Diffusion WebUI](https://github.com/AUTOMATIC1111/stable-diffusion-webui), [Style-Bert-VITS2](https://github.com/litagin02/Style-Bert-VITS2), [ComfyUI](https://github.com/Comfy-Org/ComfyUI), [LM Studio](https://lmstudio.ai/), [llama.cpp server](https://github.com/ggml-org/llama.cpp/tree/master/tools/server), [vLLM](https://github.com/vllm-project/vllm), and [Ollama](https://ollama.com/). Hermit does not implement every API exposed by these backends. See the [backend API coverage ledger](../../BACKEND_WEB_API_COVERAGE.md) for supported operations and known gaps.

## Features

- Generate text with `text-generation-webui`, `koboldcpp`, OpenAI-compatible `lm-studio`, `llama-cpp`, and `vllm`, or the native `ollama` API. Select Completions or Chat Completions where supported.
- Generate and save images through Stable Diffusion WebUI, and audio through Style-Bert-VITS2.
- Submit ComfyUI workflows, upload input images, and save generated files.
- Manage vLLM-Omni video generation jobs, including creation, status, content download, and deletion.
- Script vLLM-Omni full-duplex Realtime JSON events with `speech duplex`; server events are emitted as JSON Lines.
- Send OpenPI robot-policy observation/reset sessions to vLLM-Omni with binary MessagePack using `robot-policy session`.
- Call selected backend APIs directly with `backend-api request` and Stable Diffusion APIs with `stable-diffusion-api`.
- Forward arbitrary vLLM endpoint-plugin routes with backend-api request when the server explicitly allowlists the plugin through VLLM_PLUGINS. Plugin authorization and route safety remain the plugin operator's responsibility.
- llama.cpp's unversioned OpenAI-compatible `/completions` and `/chat/completions` aliases also receive SSE choice, usage, and `[DONE]` validation through `backend-api stream`, preserving any query string.
- Check llama.cpp server slots with `server slots --backend llama-cpp`; add `--llama-cpp-fail-on-no-slot` to receive HTTP 503 when no slot is available.
- Evaluate `{{...}}` expressions in prompts and supported file paths. Built-ins include file reading, text truncation, dates, random values, environment variables, and sub-prompts.
- Run multiple iterations and phases, and extract named Markdown code blocks to files.
- Extract generation parameters from PNG files and start or stop server processes on Windows.

The public macro language evaluates expressions. Assignment and statement syntax such as `if` and `while` is disabled. See the [specification](../../SPECIFICATION.md) for syntax, built-ins, and limitations.

## Build requirements

See the [dependency and license inventory](../../DEPENDENCIES.md).

- CMake 3.20 or newer, a C++20 open-source compiler (GCC or Clang), and GNU Make
- Boost (`program_options`, `url`, `nowide`, `stacktrace`, `log`, `process`, and `filesystem` components)
- Linux/macOS only: libcurl 7.86 or newer with development headers (WebSocket/WSS support). On macOS, the bootstrap selects Homebrew's keg-only curl with `CURL_ROOT` rather than the system-provided curl.
- Optional: Google Test when configuring with `HERMIT_BUILD_TESTS=ON`

Visual Studio/MSBuild is not required. Use the project launcher for every Make/CMake/CTest/compiler operation, including version checks and build profiling; do not invoke host-PATH tools. Each launcher invocation selects and validates its toolchain, so a separate `toolchain-info` preflight is unnecessary for ordinary build work. Run that target after installing/updating the toolchain or when diagnosing its selected paths and versions. If the launcher fails, record its exit code and reason rather than switching toolchains. For tests, request platform approval for project-workdir generated directory creation/writes and MSYS2 startup with the initial launcher invocation; follow the [test instructions](../../TESTING.md) for error diagnosis. If a diagnostic needs an unsupported invocation, extend the launcher to pass the selected toolchain:

```powershell
./build.ps1 build
```

On Linux/macOS, run `bash ./bootstrap-posix-toolchain.sh build`.

Run `./build.ps1 toolchain-info` on Windows or `bash ./bootstrap-posix-toolchain.sh toolchain-info` on POSIX to print the selected Make, CMake, and compiler paths and versions. Use the same launcher for build profiling and other compiler/build-tool commands.

With vcpkg, pass its CMake toolchain file using `CMAKE_TOOLCHAIN_FILE`. See [licenses and dependencies](../../DEPENDENCIES.md).

Windows uses WinHTTP and Windows process adapters. Linux/macOS use libcurl for HTTPS and POSIX process adapters; libcurl performs TLS certificate verification. CMake selects these adapters, but Linux/macOS build and runtime validation is still pending. On Windows, use MinGW-w64 or Clang/LLVM.

The launcher selects the `Unix Makefiles` generator and writes artifacts to its configured build directory. `CMakeLists.txt` is authoritative for build options. `Hermit.sln` was removed after the Makefile/GCC build was verified. Legacy Visual Studio project files remain unused by the supported build workflow.

Makefile Release builds default to `-O1 -DNDEBUG -pipe` to reduce iterative compile time; override this with `CMAKE_RELEASE_FLAGS` when higher optimization is preferred. Separate `.cpp` translation units and CMake dependency checks limit incremental builds to changed units.
## Tests

Use `./build.ps1 test` on Windows or `bash ./bootstrap-posix-toolchain.sh test` on POSIX to build and run every test module. To run only modules affected by a change, choose the `hermit_test_<module>` target corresponding to the test source:

```powershell
./build.ps1 test-affected -TestTargets hermit_test_llm_backend,hermit_test_core
./build.ps1 test-affected -TestTargets hermit_test_core -TestFilter "ParseCommandLine.*"
```

On Linux/macOS, use `TEST_TARGETS="hermit_test_core" TEST_FILTER="ParseCommandLine.*" bash ./bootstrap-posix-toolchain.sh test-affected`.

Each test source has a separate executable, and CTest runs only the selected targets. `TEST_FILTER` accepts Google Test suite/case patterns. Use the launcher `test` target when the impact cannot be bounded confidently. See the [test selection guide](../../TESTING.md) for the production-area to module map.
## Command line

Run `Hermit.exe --help` for the full option list. Commands come before their options:

For vLLM Chat Completions, an explicit `--max-tokens` maps to `max_completion_tokens`, the field recommended by the current API. It replaces `max_tokens` from the request JSON. vLLM Completions and the other five Chat Completions backends use `max_tokens`. OpenAI-compatible `completions create` and `chat-completions create` accept at most four `--stop-sequence` values.

```powershell
Hermit.exe generate --backend text-generation-webui --backend-host localhost --backend-port 5000 --prompt-file prompt --max-tokens 256 --temperature 0.7 --top-p 0.9
```

The main backends are `text-generation-webui`, `koboldcpp`, `lm-studio`, `llama-cpp`, `vllm`, `ollama`, `stable-diffusion-webui`, `style-bert-vits2`, and `comfyui`. Common commands include `generate`, `backend-api request`, `models`, `responses`, `decisions`, `embeddings`, `tokenize`, `server`, and `png`. Text generation shares `--max-tokens`, `--temperature`, and `--top-p` across `generate`, OpenAI-compatible `completions create` / `chat-completions create`, and `responses create` for KoboldCpp, LM Studio, llama.cpp, and Ollama, plus `native-chat create` for LM Studio/Ollama and `native-generate create` for Ollama. `--presence-penalty` applies to text `generate` and OpenAI-compatible create on all six text backends, plus Ollama native chat/generate. LM Studio and Ollama native `native-chat create` requests and Ollama `native-generate create` requests accept additional reverse-proxy headers through `--http-headers` for both streaming and non-streaming calls. Health checks for Text Generation Web UI, llama.cpp, Ollama, and vLLM, plus vLLM readiness checks, also accept `--http-headers`. Responses `create` also accepts additional headers on KoboldCpp, LM Studio, llama.cpp, and Ollama, including `stream:true` requests. The six text backends and Stable Diffusion WebUI share `--seed` for `generate`; OpenAI-compatible completion/chat creation also accepts it on the six text backends; its 1..999999 value maps to each API's seed field, and omitted request options preserve the request/backend defaults. In `generate`, explicit `--seed` is fixed for each iteration and cannot be combined with `--random-seed`. `--random-seed` accepts `-1` or 1..999999; `-1` chooses a seed in the shared range for each iteration. `generate` also shares `--typical-p`, `--tail-free-sampling`, `--top-a`, and `--top-n-sigma` between Text Generation Web UI and KoboldCpp. The supported `responses`, `completions`, `chat-completions`, `messages`, `native-chat`, `native-generate`, `decisions`, `systemone`, vLLM batch-chat/rerank/pooling/classify/score/generative-score/cohere-embed/render, and llama.cpp rerank create operations share `--model` to override the request JSON model field. llama.cpp `chat-control reasoning-end` maps it to the `model` query parameter. Explicit options override matching request fields, while omitted values are not added to raw request JSON. Stable Diffusion-specific generation options are available only to `generate --backend stable-diffusion-webui`; `stable-diffusion-api` exposes its connection and API operation options. Option names use lowercase kebab-case, such as `--request-json`; INI files use the same key. Only `-h` is a short option. See the [CLI option reference](../../SPECIFICATION.md) for details. Typed task APIs also accept reverse-proxy headers through `--http-headers` on vLLM batch-chat, rerank, pooling, classify, score, generative-score, token-generation, render, derender, Cohere embed, LM Studio/vLLM Decisions, LM Studio/Ollama/vLLM System One, and llama.cpp rerank.

Model detail and management commands also accept reverse-proxy headers: LM Studio `models show|load|unload|download|download-status`; Ollama `models show|running|ollama-version|create|copy|delete|pull|push`; KoboldCpp `models show|running|ollama-version|admin-list|reload-config` and `admin-state check|save|load|clear`; and llama.cpp `models load|unload|download|delete`. INI `http-headers` uses the same scope.

`web search` accepts `--http-headers` on KoboldCpp and Ollama; `web fetch` accepts it on Ollama. Ollama forwards the headers to both hosted and local web API requests. The INI key uses the same command/backend scope.

Ollama native generation also accepts `--http-headers` for `native-generate create` and forwards them on regular and streaming `/api/generate` requests.


Text Generation Web UI billing usage is available with `usage show --backend text-generation-webui`. Optional `--text-generation-webui-usage-start-date` and `--text-generation-webui-usage-end-date` values are forwarded as query parameters. The default endpoint is `http://localhost:5000`; a configured API key is sent as Bearer authorization. The pinned upstream handler returns `total_usage: 0` and ignores both date values. Typed HTTP operations for usage, moderations, image generation, model management, generation stop, logits, chat-prompt, and LoRA management accept `--http-headers` for reverse-proxy authentication.

Ollama's local account can be inspected with `account show --backend ollama`. It returns the profile JSON when signed in, or a `signin_url` when the local server is signed out. `account signout --backend ollama` disconnects that server's account from Ollama Cloud. `account disconnect --backend ollama --ollama-account-encoded-key <key>` disconnects the specified encoded key. These commands use the local server's stored credential and do not send `--api-key`.

Use a lowercase 64-character hexadecimal `sha256:<digest>` for Ollama blobs. The local Ollama API does not use [`--api-key`](https://docs.ollama.com/api/authentication); use `--http-headers` for reverse-proxy authentication. To create a model from GGUF or safetensors files, register each file with `blobs create` and include every filename-to-digest mapping in the `/api/create` `files` object. This example creates a model from one GGUF file.

```powershell
Hermit.exe account show --backend ollama
Hermit.exe account signout --backend ollama
Hermit.exe account disconnect --backend ollama --ollama-account-encoded-key "<encoded-key>"
$blobFile = ".\model.gguf"
$digest = (Get-FileHash $blobFile -Algorithm SHA256).Hash.ToLowerInvariant()
$fileName = Split-Path -Leaf $blobFile
Hermit.exe blobs create --backend ollama --ollama-blob-digest "sha256:$digest" --request-body-file $blobFile
$files = @{}
$files[$fileName] = "sha256:$digest"
$createOptions = @{ model = "my-gguf-model"; files = $files; stream = $false } | ConvertTo-Json -Compress
Hermit.exe models create --backend ollama --model-action-json $createOptions
```

For split GGUF or safetensors, register each file the same way and include all original filenames and digests in `files`. To only check whether a blob exists, use `blobs exists --backend ollama --ollama-blob-digest sha256:<digest>`.

OpenAI-compatible speech synthesis is available through `speech create --backend llama-cpp|ollama`. llama.cpp defaults to `POST /v1/audio/speech` and accepts `--http-path /audio/speech` to select its unversioned alias. Ollama requires a model, an input of at most 4096 characters, a string voice when specified, and `speed:1`; it returns WAV or PCM audio at 16-bit mono 24 kHz. The current handler rejects non-empty `instructions` and `mp3`, `opus`, `aac`, or `flac` output. Both backends accept `response_format` `wav` (default) or `pcm`, and `stream_format:audio`; Hermit collects the binary response and saves it to `--output-file`. llama.cpp also supports native `/tts`, selected with `--http-path /tts`; JSON options support `input`/`prompt`, speaker and sampling fields, and `wav`, `pcm`, or `pcm16` output. To upload a speaker-reference file, pass a prepared multipart body with `--request-body-file` and `--request-content-type`.

KoboldCpp native TTS uses `speech create --backend koboldcpp --request-json <json>` and `POST /api/extra/tts`; provide `input` and optional voice, language, and generation fields. To use the OpenAI-compatible `POST /v1/audio/speech`, set `--http-path /v1/audio/speech` (or the `/audio/speech` alias); the JSON `input`, optional voice and WAV/MP3 response are handled by the typed command with Bearer password authentication. To use the XTTS-compatible `POST /tts_to_audio`, set `--http-path /tts_to_audio` and provide `text` with optional `speaker_wav` and `language`. These routes return WAV by default and accept `response_format:mp3`; Hermit validates the audio MIME type and saves the binary response to `--output-file`. The XTTS route does not use the KoboldCpp password, so `--api-key` is rejected for this route. Use `--http-headers` for reverse-proxy authentication.

KoboldCpp speech transcription defaults to native `POST /api/extra/transcribe`. Send WAV, MP3, or FLAC through `--input-audio` for multipart upload, or provide base64/data-URL `audio_data` in `--request-json` for native JSON input. JSON mode also accepts optional `language`, `langcode`, and `prompt` strings plus `suppress_non_speech` boolean; the two audio input methods cannot be combined. Select the OpenAI-compatible `POST /v1/audio/transcriptions` or `/audio/transcriptions` alias with `--http-path`; these routes require `--input-audio`. The JSON response's `text` and optional word timestamps are validated. When the server has a password, the request sends Bearer authentication.

vLLM-Omni full-duplex Realtime is available through `speech duplex --backend vllm`. Start a new session with `--model`, a session object in `--request-json`, and one or more client events in repeated `--websocket-send` options. Server events are written to standard output as JSON Lines, and received event sequences are acknowledged with `session.event_ack`. After a disconnect, resume with the server-assigned `session_id`, the latest `resume_token`, and the last fully received `server_event_seq`: `speech duplex --backend vllm --vllm-omni-duplex-session-id <id> --vllm-omni-duplex-resume-token <token> --vllm-omni-duplex-last-server-event-seq <n>`. Hermit reconnects with `autostart=0`, performs `session.resume`, and receives replayed events; resume mode does not send a new session configuration or scripted client events. The rotated token is also emitted as JSON Lines. Treat resume tokens as secrets because they authorize session reconnection; protect them from logs and shared output. `--vllm-omni-duplex-response-count` sets how many `response.done` events to receive before Hermit closes the session; the default request timeout is 600 seconds. This requires a vLLM-Omni duplex plugin, a deployment with `session_mode: duplex`, and a compatible model. Physical audio device input/output is not implemented.

```powershell
Hermit.exe speech duplex --backend vllm --model Qwen/Qwen3-Omni --request-json '{"modalities":["text"]}' --websocket-send '{"type":"response.create","response":{"instructions":"Say hello."}}'
```

vLLM-Omni OpenPI policy sessions use `robot-policy session --backend vllm --request-json <session-script>`. The script has a non-empty `requests` array containing model-specific observation objects and optional `{"endpoint":"reset"}` entries. Inference requests may also include `session_id`, `seed`, and model-dependent `sampling_params.n`. Hermit reads the binary `policy_server_config` handshake and sends each infer/reset request in order over one WebSocket connection. Handshake and response objects are emitted as JSON Lines. Inference action arrays are validated as `[H,D]` or `[B,H,D]`; named components must share leading dimensions. They are checked against advertised `action_horizon`, `max_action_horizon`, `action_dim`, and `action_keys`. `action_space` is validated as a non-empty label and preserved in the handshake output; the response has no corresponding metadata to compare. Legacy one-dimensional vectors are accepted only when no shape capability is advertised; `default_action_horizon` is informational. Represent an ndarray in JSON with `{"__ndarray__":true,"dtype":"<f4","shape":[1],"data_base64":"AAAAAA=="}`; the wire format is binary MessagePack with OpenPI NumPy markers. Use `--http-headers` for additional reverse-proxy headers. Array dtype, shape, and observation keys must match the loaded policy, and each binary payload is limited to 64 MiB. This client does not control a physical robot.

```powershell
Hermit.exe robot-policy session --backend vllm --request-json '{"requests":[{"observation":{"state":{"__ndarray__":true,"dtype":"<f4","shape":[1],"data_base64":"AAAAAA=="}}},{"endpoint":"reset"}]}' --api-key "api-token"
```

```powershell
Hermit.exe speech create --backend ollama --request-json '{"model":"tts-model","input":"Hello","voice":"af_heart"}' --output-file greeting.wav
Hermit.exe speech create --backend llama-cpp --http-path /tts --request-json '{"prompt":"Hello","response_format":"pcm16","seed":42}' --output-file greeting.pcm
Hermit.exe speech create --backend llama-cpp --http-path /audio/speech --request-json '{"input":"Hello"}' --output-file greeting.wav
```

Text Generation Web UI transcription is available through `speech transcribe --backend text-generation-webui --input-audio <audio-file>`. Hermit builds the multipart `file` part; `--model` selects the Whisper model and defaults to `tiny`, while `--request-json` can supply optional form fields such as `language`. The route is fixed at `/v1/audio/transcriptions`, so `--http-path` is rejected. The JSON response must contain string `text`.

Typed `speech transcribe` (Text Generation Web UI, KoboldCpp, llama.cpp, vLLM, and Ollama) and `speech translate` (vLLM and Ollama) accept additional HTTP headers for reverse proxies through `--http-headers '{"X-Proxy-Token":"token"}'`.

```powershell
Hermit.exe speech transcribe --backend text-generation-webui --input-audio speech.wav --request-json '{"language":"ja"}' --api-key "api-token"
```

Ollama OpenAI-compatible audio transcription and translation are available through `speech transcribe|translate --backend ollama`. Hermit builds multipart `file` and `model` fields; use `--request-json` for optional fields such as `language`, `prompt`, `response_format`, `temperature`, and `timestamp_granularities`. Translation also accepts `to_language`. With `stream:true`, either operation validates the SSE `transcript.text.delta` and `transcript.text.done` events and writes received chunks to standard output. Translation requires Ollama v0.40.12 or later.

vLLM audio transcription and translation are available through `speech transcribe|translate --backend vllm`. Hermit builds multipart `file` and `model` fields and accepts additional form fields through `--request-json`. With transcription `stream:true`, the default JSON response format validates `transcription.chunk` choices/deltas, optional usage, and `[DONE]`; `response_format:diarized_json` validates transcript delta/segment/final events and `[DONE]`. Translation also supports `stream:true`, validates Chat Completions-style SSE chunks and `[DONE]`, and forwards original response bytes to standard output as they arrive. `stream_include_usage` and `stream_continuous_usage_stats` are passed as form fields. Model and audio dependency support varies by vLLM installation.

```powershell
Hermit.exe speech transcribe --backend vllm --input-audio speech.wav --model openai/whisper-large-v3-turbo --request-json '{"stream":true}' --api-key "api-token"
Hermit.exe speech translate --backend vllm --input-audio speech.wav --model openai/whisper-large-v3 --request-json '{"language":"it","stream":true}' --api-key "api-token"
```

```powershell
Hermit.exe speech transcribe --backend ollama --input-audio speech.wav --model gemma3n --request-json '{"language":"ja","response_format":"verbose_json"}'
Hermit.exe speech translate --backend ollama --input-audio speech.wav --model gemma3n --request-json '{"to_language":"ja","stream":true}'
```

OpenAI Responses API is available through `responses create --backend koboldcpp|lm-studio|llama-cpp|ollama`. Explicit `--max-tokens`, `--temperature`, and `--top-p` values override their request fields (`max_output_tokens`, or `max_tokens` on KoboldCpp); other JSON fields are preserved, and omitted options add no fields. A normal request returns a JSON object; `stream:true` writes incoming SSE bytes to standard output as they arrive. KoboldCpp uses `/v1/responses` on its default port 5001; set `--http-path /responses` to select its documented alias. llama.cpp also supports `responses count-tokens --backend llama-cpp` for Responses input and `chat-completions count-tokens --backend llama-cpp` for Chat Completions messages. The latter uses `/v1/chat/completions/input_tokens`; set `--http-path /chat/completions/input_tokens` to select the unversioned alias. Set `--http-path /responses` or `/responses/input_tokens` to use its unversioned route aliases. llama.cpp converts Responses input to a Chat Completions request and does not provide server-side response retrieval. Ollama supports its stateless API (v0.13.3+) and rejects `previous_response_id` and `conversation` continuation fields.

LM Studio Responses requests can include function or Remote MCP tools in `tools`. Enable Remote MCP in LM Studio Developer settings before using it. Hermit returns the response JSON, including MCP call/result items, unchanged; callers execute function tools themselves.

Ollama v0.34.0 and later support `responses compact --backend ollama`, which sends conversation input to `/v1/responses/compact` and returns a compaction item. Pass its opaque `encrypted_content` into a later Responses input; Hermit preserves this payload without interpreting it.

Web search uses the shared `web search --backend <id> --query <text>` command for Ollama and KoboldCpp. Ollama supports hosted/local targets and configurable result counts; KoboldCpp calls `/api/extra/websearch` and returns an empty array when its optional search feature is disabled.

KoboldCpp shared multiplayer stories use `shared-story status|get|set`; server-side save slots use `server-saves list|load|save`. Set `--request-json` for operations with a JSON body and `--api-key` when the server has a password configured.

```powershell
Hermit.exe responses create --backend lm-studio --request-json '{"model":"openai/gpt-oss-20b","input":"Hello"}' --max-tokens 256 --temperature 0.7 --top-p 0.9
Hermit.exe responses create --backend llama-cpp --request-json '{"model":"local-model","input":"Hello","extra_params":{"min_p":0.05}}'
Hermit.exe responses create --backend koboldcpp --request-json '{"model":"koboldcpp/model","input":"Hello"}'
Hermit.exe responses create --backend lm-studio --request-json '{"model":"openai/gpt-oss-20b","input":"Hello","stream":true}'
Hermit.exe responses create --backend llama-cpp --request-json '{"model":"local-model","input":"Hello","stream":true}'
Hermit.exe responses create --backend koboldcpp --request-json '{"model":"koboldcpp/model","input":"Hello","stream":true}'
Hermit.exe responses compact --backend ollama --request-json '{"model":"qwen3:8b","input":[{"type":"message","role":"user","content":"Hello"}]}'
Hermit.exe responses count-tokens --backend llama-cpp --request-json '{"model":"local-model","input":"Hello"}'
Hermit.exe chat-completions count-tokens --backend llama-cpp --request-json '{"model":"local-model","messages":[{"role":"user","content":"Hello"}]}'
```

Anthropic Messages is available through `messages create` for LM Studio, Text Generation Web UI, KoboldCpp, vLLM, llama.cpp, and Ollama. `--max-tokens` overrides `max_tokens`; repeated `--stop-sequence` values set the `stop_sequences` array. Default ports are 1234, 5000, 5001, 8000, 9931, and 11434 respectively. TG can omit `model` to use its loaded model; the other backends require it. TG/LM Studio send `--api-key` as `x-api-key`; KoboldCpp, vLLM, llama.cpp, and Ollama use Bearer authentication. Custom HTTP headers can be supplied as a JSON map with `--http-headers`. TG JSON responses validate stop metadata, non-negative token usage, and text/thinking/tool-use content blocks. `stream:true` passes Anthropic SSE events through to standard output; TG additionally validates event envelopes, content block lifecycle, and the terminal event while preserving the original bytes. vLLM and llama.cpp token counting is available through `messages count-tokens`.

OpenAI-compatible Chat Completions is available through `chat-completions create` for Text Generation Web UI, KoboldCpp, LM Studio, llama.cpp, vLLM, and Ollama. The command sends a `messages` JSON request. Explicit `--max-tokens`, `--temperature`, `--top-p`, `--seed`, `--presence-penalty`, and supported `--frequency-penalty` values override their matching JSON fields; repeated `--stop-sequence` values set the `stop` array. Frequency penalty supports Text Generation Web UI, LM Studio, llama.cpp, vLLM, and Ollama; KoboldCpp is excluded because its field aliases presence penalty. All other fields are preserved. Omitted options do not add fields to the JSON request. `stream:true` streams SSE to standard output. It preserves `tools`, `tool_choice`, and returned `tool_calls`; callers execute tools and provide their results in a subsequent request. Ollama native chat/generate maps repeated `--stop-sequence` values to `options.stop`. The default route is `/v1/chat/completions`; use `--http-path /chat/completions` for KoboldCpp/llama.cpp or `/api/v0/chat/completions` for LM Studio.

```powershell
Hermit.exe chat-completions create --backend vllm --api-key "api-token" --request-json '{"model":"Qwen/Qwen3-8B","messages":[{"role":"user","content":"Hello"}],"tools":[{"type":"function","function":{"name":"lookup","parameters":{"type":"object"}}}],"tool_choice":"auto"}'
Hermit.exe chat-completions create --backend koboldcpp --api-key "server-password" --request-json '{"model":"koboldcpp/model.gguf","messages":[{"role":"user","content":"Hello"}],"stream":true}'
```

Text generation through `generate --backend ...` accepts repeated `--stop-sequence` values for Text Generation Web UI, KoboldCpp, LM Studio, llama.cpp, vLLM, and Ollama. Values map to each backend API stop field. When omitted, backend defaults are preserved; Text Generation Web UI retains its built-in stop strings. KoboldCpp `--koboldcpp-trim-stop` separately controls whether a stop string is included in returned text.

OpenAI-compatible Completions is available through `completions create` for the same six backends. The command sends a `prompt` (string or array) request JSON. Explicit `--max-tokens`, `--temperature`, `--top-p`, `--presence-penalty`, and supported `--frequency-penalty` values override their matching JSON fields; repeated `--stop-sequence` values set the `stop` array. Frequency penalty supports Text Generation Web UI, LM Studio, llama.cpp, vLLM, and Ollama; KoboldCpp is excluded because its field aliases presence penalty. All other fields are preserved. Omitted options do not add fields to the JSON request. With `stream:true`, it validates choices, usage, and `[DONE]`. The default route is `/v1/completions`; select llama.cpp `/completions` or LM Studio `/api/v0/completions` with `--http-path`.

```powershell
Hermit.exe completions create --backend vllm --api-key "api-token" --request-json '{"model":"Qwen/Qwen3-8B","prompt":"Hello","user":"cli-example"}' --max-tokens 128 --temperature 0.2 --top-p 0.9
Hermit.exe completions create --backend koboldcpp --api-key "server-password" --request-json '{"model":"koboldcpp/model.gguf","prompt":"Hello","stream":true}'
```

Other implemented LM Studio operations include native stateful chat and Jev System One. For native chat, `stream:true` writes named SSE events byte-for-byte to standard output and validates the event name against its JSON type, the `chat.start` to `chat.end` lifecycle, and the terminal result. An `error` event is forwarded before the command reports failure. Jev System One streaming remains raw passthrough.

```powershell
Hermit.exe native-chat create --backend lm-studio --request-json '{"model":"ibm/granite-4-micro","input":"Hello","stream":true}'
Hermit.exe messages create --backend lm-studio --request-json '{"model":"ibm/granite-4-micro","max_tokens":128,"messages":[{"role":"user","content":"Hello"}],"stream":true}'
Hermit.exe messages create --backend vllm --api-key "api-token" --request-json '{"model":"Qwen/Qwen3-8B","max_tokens":128,"messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe messages count-tokens --backend vllm --api-key "api-token" --request-json '{"model":"Qwen/Qwen3-8B","messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe messages count-tokens --backend llama-cpp --api-key "api-token" --request-json '{"model":"local-model","messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe systemone create --backend lm-studio --request-json '{"model":"decision-model","state":"I was charged twice.","questions":{"angry":{"type":"noul","instructions":"Is the customer angry?"}}}'
```

llama.cpp Vertex AI prediction compatibility is available with `vertex-ai predict --backend llama-cpp --request-json <json>`. It defaults to `/predict` on port 9931; the server must run with `AIP_MODE=PREDICTION`. Vertex `instances` requests specify `@requestFormat` per instance and return a validated `predictions` array. Direct chat requests return the OpenAI chat response. A single instance can stream SSE. Set `--http-path` to match a custom server-side `AIP_PREDICT_ROUTE` and `--backend-port` to match `AIP_HTTP_PORT`.

`server collective-rpc --backend vllm` calls `POST /collective_rpc` and runs the selected method on every worker. Its JSON body requires `method` and accepts optional string-array `args`, string-valued `kwargs`, and a non-negative `timeout`. This development-only API can invoke arbitrary worker methods, is registered only in development mode, and is outside the API-key prefix protection. Use it only on a trusted administrative network.

`token-generation create --backend vllm` calls `POST /inference/v1/generate` with `token_ids` and `sampling_params`. `output_mode` supports `tokens`, `text`, and `derender`; derender accepts `parse_context` from an Anthropic Messages render operation to produce assistant messages for tool/reasoning parsers. With `stream:true`, Hermit validates SSE choice/token-ID chunks, output mode, usage, and `[DONE]` while preserving and forwarding the original bytes. Standard `vllm serve` requires `--enable-scale-out` (or `--tokens-only`). Text and derender output depend on the server tokenizer and parser configuration.

```powershell
Hermit.exe token-generation create --backend vllm --request-json '{"token_ids":[151644,872,198],"sampling_params":{"max_tokens":32},"output_mode":"tokens","stream":true}' --api-key "api-token"
```


vLLM batch chat sends multiple conversations in one request. Streaming and tools are not supported for this operation.

```powershell
Hermit.exe batch-chat create --backend vllm --request-json '{"model":"Qwen/Qwen2.5-1.5B-Instruct","messages":[[{"role":"user","content":"Capital of France?"}],[{"role":"user","content":"Capital of Japan?"}] ]}'
```

Text Generation Web UI also supports moderation, health checks, current model information, model listing/loading/unloading, token counting, and tokenization. Token counting uses `/v1/internal/token-count` and sends `--api-key` as a Bearer token when set. Admin routes prefer `--text-generation-webui-admin-key` and fall back to `--api-key`.

Ollama's `health check` uses `GET /` by default and validates the `Ollama is running` body. Use `--http-method HEAD` to check the same route without a response body; this command accepts only `GET` or `HEAD` for that option. Additional reverse-proxy headers can be supplied with `--http-headers`.

```powershell
Hermit.exe moderations create --backend text-generation-webui --request-json '{"input":"Example text to classify"}'
Hermit.exe health check --backend text-generation-webui
Hermit.exe health check --backend ollama
Hermit.exe health check --backend ollama --http-method HEAD
Hermit.exe generation stop --backend text-generation-webui
Hermit.exe logits get --backend text-generation-webui --request-json '{"prompt":"Hello","top_logits":10}'
Hermit.exe chat-prompt create --backend text-generation-webui --request-json '{"messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe models info --backend text-generation-webui
Hermit.exe models list --backend text-generation-webui --text-generation-webui-admin-key "admin-token"
Hermit.exe models load --backend text-generation-webui --model-action-json '{"model_name":"ExampleModel","args":{"n_gpu_layers":8}}' --text-generation-webui-admin-key "admin-token"
Hermit.exe models unload --backend text-generation-webui --text-generation-webui-admin-key "admin-token"
Hermit.exe loras list --backend text-generation-webui --text-generation-webui-admin-key "admin-token"
Hermit.exe loras load --backend text-generation-webui --model-action-json '{"lora_names":["style-a"]}' --text-generation-webui-admin-key "admin-token"
Hermit.exe loras unload --backend text-generation-webui --text-generation-webui-admin-key "admin-token"
Hermit.exe tokenize encode --backend text-generation-webui --prompt "Hello world"
Hermit.exe tokenize decode --backend text-generation-webui --token-ids 123 456
```

Use `generation stop` to stop Text Generation Web UI generation. `logits get` retrieves the next-token logits, and `chat-prompt create` returns the formatted prompt for a chat request. Both commands take their request JSON through `--request-json`.

Text Generation Web UI generation-count options use descriptive names: `--text-generation-webui-best-of`, `--text-generation-webui-response-count`, and `--text-generation-webui-prompt-lookup-token-count`.

The `loras list|load|unload` commands use Text Generation Web UI admin routes. Loading accepts a `lora_names` array; `--text-generation-webui-admin-key` takes precedence and `--api-key` is the fallback.

vLLM LoRA list/load/unload and SageMaker alias operations, plus llama.cpp LoRA list/set, accept additional reverse-proxy headers through `--http-headers`.

For an HTTP route without a dedicated command, use `backend-api request`. JSON or object responses are printed as received; binary responses are written to standard output. The generic path does not provide per-operation schema validation or streaming/WebSocket handling.

Use `backend-api stream` for response streaming. For OpenAI-compatible completion streams, `stream_options.continuous_usage_stats` is a vLLM extension. Text Generation Web UI, LM Studio, and Ollama reject it as undocumented; KoboldCpp and llama.cpp forward it as a caller extension without guaranteeing per-frame usage. A `null` `include_usage` or `continuous_usage_stats` value is treated as `false`.

```powershell
Hermit.exe backend-api request --backend lm-studio --http-method POST --http-path /v1/responses --request-json '{"model":"openai/gpt-oss-20b","input":"Hello"}'
Hermit.exe backend-api request --backend ollama --http-method GET --http-path "/debug/pprof/goroutine?debug=1"
Hermit.exe backend-api request --backend style-bert-vits2 --http-path /openapi.json
```

`backend-api request|stream|handshake|websocket` also supports Style-Bert-VITS2. It uses the shared `--backend-host` and `--backend-port` options, with port 5001 as the Style-Bert-VITS2 default, so the generic transport can reach the server's generated `/openapi.json`, documentation pages, and custom routes while the typed `generate --backend style-bert-vits2` operations remain available.

The Ollama server also registers Go runtime pprof handlers. The profile index and goroutine stack are available at `GET /debug/pprof/` and `/debug/pprof/goroutine?debug=1`; profile and trace responses are binary and are written to standard output.

Use `--request-body-file` for raw or multipart bodies and `--request-content-type` for Content-Type. The shared `--http-headers` option applies to supported LLM HTTP operations, including `embeddings create` on Text Generation Web UI, KoboldCpp, LM Studio, llama.cpp, vLLM, and Ollama; `tokenize encode|decode` on Text Generation Web UI, KoboldCpp, llama.cpp, and vLLM; `backend-api handshake|websocket`; llama.cpp/vLLM realtime transcription handshakes; Stable Diffusion API/Gradio requests; and ComfyUI requests, WebSocket, and Asset Export operations. Transport-owned WebSocket handshake headers cannot be overridden. HTTP response bodies are limited to 128 MiB. See the [API coverage ledger](../../BACKEND_WEB_API_COVERAGE.md) for operation status.

All typed Stable Diffusion API HTTP and WebSocket operations also accept additional headers through `--http-headers`.

Launching child processes through the `exec(...)` macro is disabled by default. Enable `--security-allow-process-exec` or set `security-allow-process-exec = true` in the INI file only when using trusted prompts and templates.

### Configuration file

Hermit reads `config.ini` by default. The file uses INI syntax. Command-line values take precedence over values in the configuration file. Relative paths are resolved from `--path-base`.

```ini
backend = text-generation-webui
backend-host = localhost
backend-port = 5000
prompt-file = prompt
output-file = output
logging-console = false
```

You can configure everything on the command line instead:

```powershell
Hermit.exe generate --backend koboldcpp --backend-host localhost --backend-port 5000 --prompt-file prompt
```

File paths are relative to `--path-base`. Use `/` as the path separator. Text-file extensions may be omitted; `.txt` is used by default. See [startup and configuration](../../SPECIFICATION.md) for path rules and exceptions.

## Backend setup and examples

Start the server, then run `generate` with its model and connection settings. Choose an example below; replace the port if you changed the server default.

| Backend | Server setup | Default port | Minimal example |
| --- | --- | ---: | --- |
| text-generation-webui (`text-generation-webui`) | Enable API in startup settings | 5000 | `Hermit.exe generate --backend text-generation-webui --backend-host localhost --backend-port 5000 --prompt-file prompt` |
| KoboldCpp (`koboldcpp`) | Start as an API server | 5001 | `Hermit.exe generate --backend koboldcpp --backend-host localhost --backend-port 5001 --prompt-file prompt` |
| LM Studio | Start Local Server and load a model | 1234 | `Hermit.exe generate --backend lm-studio --model "model-id" --generation-mode chat-completions --prompt-file prompt` |
| llama.cpp server | Start server with a loaded model | 9931 | `Hermit.exe generate --backend llama-cpp --model "model-id" --generation-mode chat-completions --prompt-file prompt` |
| vLLM | Start the OpenAI-compatible API server | 8000 | `Hermit.exe generate --backend vllm --model "model-id" --generation-mode chat-completions --prompt-file prompt` |
| Ollama | Start Ollama and pull a model | 11434 | `Hermit.exe generate --backend ollama --model "llama3.2:latest" --generation-mode chat-completions --prompt-file prompt` |
| Stable Diffusion WebUI (`stable-diffusion-webui`) | Enable API at startup | 7860 | `Hermit.exe generate --backend stable-diffusion-webui --stable-diffusion-webui-prompt "sky" --stable-diffusion-webui-output-file image.png` |
| Style-Bert-VITS2 (`style-bert-vits2`) | Start the API server | 5001 | `Hermit.exe generate --backend style-bert-vits2 --style-bert-vits2-model-name "amitaro" --style-bert-vits2-speaker-id 0 --style-bert-vits2-language JP --style-bert-vits2-text "Hello" --style-bert-vits2-output-file speech.wav` |
| ComfyUI (`comfyui`) | Save an API workflow as JSON and start ComfyUI | 8188 | `Hermit.exe generate --backend comfyui --comfyui-prompt-file workflow.json --comfyui-output-directory output` |

For text generation, replace `--prompt-file prompt` with `--prompt "Your question"` to pass a prompt directly. If you use a file, create `prompt.txt` in the working directory. The sections below provide server commands and additional embedding and management examples.

### text-generation-webui (`text-generation-webui`)

Enable the API in the text-generation-webui startup settings, then start the server:

```powershell
Hermit.exe generate --backend text-generation-webui --backend-host localhost --backend-port 5000 --prompt-file prompt --output-file output
```

### KoboldCpp (`koboldcpp`)

Start KoboldCpp as an API server on the default port 5001, for example:

```bat
koboldcpp.exe --model models/model.gguf --usecuda --port 5001
```

Then run Hermit:

```powershell
Hermit.exe generate --backend koboldcpp --backend-host localhost --backend-port 5001 --prompt-file prompt --output-file output
```

KoboldCpp also exposes a typed music workflow: `music prepare --backend koboldcpp` returns a plan JSON from caption/lyrics/options; save it and pass it with `music generate --backend koboldcpp --request-body-file <plan.json>` to save WAV by default or MP3 when requested. Inline plans can use `--request-json`. `music transcribe --backend koboldcpp` accepts either multipart `--input-audio <file>` or base64/data-URL `audio_data` in `--request-json`, then returns JSON `text` and ABC notation; supply exactly one audio input method. Reverse proxies can use `--http-headers`. KoboldCpp MCP and Ollama blob operations also accept this option. Generic `backend-api request` remains available for other routes.

List available KoboldCpp TTS voices with `speech speakers --backend koboldcpp`. By default, it calls `GET /api/extra/speakers_list` and returns the JSON string array. Set `--http-path /v1/audio/voices` or `/audio/voices` to select the OpenAI-compatible route; set `/speakers_list` or `/speakers` to select an XTTS-compatible route. The OpenAI-compatible response is `{"status":"ok","voices":[...]}`; the XTTS `/speakers` response is a JSON array of speaker objects. Each endpoint's JSON response is returned unchanged, and none requires the API password.

Manage vLLM-Omni TTS voices with `voices list|upload|delete --backend vllm`. Listing validates `GET /v1/audio/voices`; upload accepts `--input-audio`, `--voice-name`, and `--consent-record-id` plus optional reference text and description; delete accepts `--voice-name`. Both mutations first inspect the registry and operate only on uploaded voices. Uploading an existing name requires `--replace-voice`, and the sample must be a supported audio file no larger than 10 MiB. Supply `--api-key` when the server requires bearer authentication.

Batch vLLM-Omni TTS requests with `speech batch --backend vllm --request-json <json>`. Supply 1–32 objects in `items`, each with an `input`; batch defaults can be overridden per item. Successful audio is decoded to numbered files based on `--output-file`, and a JSON summary reports output paths and per-item failures. Partial failure saves successful items and exits with status 1. The batch endpoint returns JSON with Base64 audio and per-item token usage; it requires a vLLM-Omni TTS deployment.

Use the vLLM-Omni Videos API through `videos create|create-sync|stream|stream-output|list|show|content|delete --backend vllm`. These job operations and `videos segment|depth|bodies` accept additional HTTP headers with `--http-headers`. `create` submits an asynchronous multipart job and returns its job record; `create-sync` saves an MP4 to `--output-file`. Pass ordinary fields such as `prompt` in `--request-json`; repeat `--video-upload field=path` for file roles. `list` and `show` print job metadata. `content` saves the default MP4 variant or optional `--video-variant lidar` NPZ. `show`, `content`, and `delete` require `--video-id`. Job execution and model capabilities depend on the server/model.

Track concepts in a video with `videos segment --backend vllm --input-video <file>`. Set `prompt`, up to 16 distinct concepts in a `prompts` array, optional `mask_video:true`, and a model-dependent `model` in `--request-json`. Hermit uploads the video as multipart and validates per-frame object IDs, scores, boxes, COCO uncompressed RLE masks, and requested base64 MP4 mask videos before returning JSON. Inputs are limited to 512 MiB and 2048 frames. A vLLM-Omni deployment and a video-segmentation-capable model are required; the upstream guide documents the Transformers-format `facebook/sam3` checkpoint.

Estimate video depth with `videos depth --backend vllm --input-video <file> [--request-json <json>] [--model <id>] [--output-file <base>]`. JSON options include `input_size` (multiple of 14, 14–1022), `max_res` (positive or `-1`), `frame_stride` (positive), `colormap` (`grayscale` or `inferno`), and `return_depth`. Hermit saves the rendered MP4 as `<base>.mp4` and, when requested, the raw depth NPZ as `<base>.npz`; stdout contains response metadata and output filenames. It validates frame indices, camera matrix shapes, and MP4/NPZ signatures. Inputs are limited to 512 MiB/2048 frames. Supported fields and frame limits vary between Video Depth Anything and Depth Anything 3 models and depend on the server runtime.

vLLM-Omni streaming video input uses `videos stream --backend vllm --video-stream-events-file <json>` and connects to `/v1/video/chat/stream`. The event file is a JSON array containing ordered `video.frame` events (Base64 JPEG/PNG data and optional `frame_id`), optional `audio.chunk` events (Base64 16 kHz mono PCM16), and `video.query` events with question text. Multiple frames and queries can be sent in one session. `--request-json` supplies the `session.config` object and `--model` is optional. Hermit appends `video.done` and writes response events as JSON Lines to stdout. Hermit does not decode a video file into frames; prepare the JPEG/PNG frame sequence and optional audio chunks in the event file. Model and deployment capabilities vary.

Estimate human bodies in a video with `videos bodies --backend vllm --input-video <file> --video-frames-file <json> [--video-intrinsics-file <json>] [--model facebook/sam-3d-body-dinov3] [--output-file <base>]`. The frames JSON supplies each `frame_index` and its person `instances` with a unique integer `id`, `box`, and optional COCO uncompressed RLE `mask`. Small inputs can instead use `frames` and `intrinsics` in `--request-json`. Hermit validates multipart parts, frame/instance limits, camera intrinsics, 70 keypoints, MHR rig arrays, and an optional vertices NPZ. Set `return_vertices:true` in request JSON to save `<base>.npz`; the default base is `output`. The API processes caller-supplied boxes and does not detect people. The supported checkpoint uses the non-OSS SAM License; review its terms for use and distribution. Input videos are limited to 512 MiB/2048 frames.

vLLM-Omni generated video streaming uses `videos stream-output --backend vllm --request-json <session-start> --output-file <file> [--video-output-controls-file <json>]` with `/v1/realtime/video`. The JSON session configuration must include `prompt`; `--model` overrides its model. Hermit sets `format: m4s`, validates that each binary frame immediately follows `video.chunk_metadata` and matches its byte length, and appends frames in order to an `.mp4` file. An `error` event is also written to stdout as JSON Lines, then fails the command with its message on stderr. The result is one continuous fragmented MP4 stream; remux it externally if a progressive MP4 is required. Event metadata is written to stdout as JSON Lines. The optional controls file is an array of events scheduled by `at` seconds elapsed since `video.start`. It supports `session.playback`, model-dependent `session.interaction`, `session.ping`, and a final `session.stop`. Pacing requires at least one playback event. The fixed schedule does not track player pauses or actual playback delays. A compatible model and vLLM-Omni deployment with streaming output enabled are required.

```powershell
Hermit.exe videos stream --backend vllm --video-stream-events-file events.json --request-json '{"modalities":["text"]}' --model Qwen/Qwen3-Omni
Hermit.exe videos stream-output --backend vllm --request-json '{"prompt":"A serene lakeside sunrise","width":640,"height":384,"fps":16,"num_frames":99}' --model BestWishYsh/Helios-Distilled --output-file output.mp4
Hermit.exe videos create --backend vllm --request-json '{"prompt":"A red kite over a beach","seconds":4}' --video-upload input_reference=reference.png
Hermit.exe videos segment --backend vllm --input-video walk.mp4 --model facebook/sam3 --request-json '{"prompt":"person","prompts":["bicycle"],"mask_video":true}'
Hermit.exe videos depth --backend vllm --input-video walk.mp4 --model depth-anything/DA3-LARGE-1.1 --request-json '{"colormap":"inferno","frame_stride":2,"return_depth":true}' --output-file walk-depth
Hermit.exe videos bodies --backend vllm --input-video walk.mp4 --model facebook/sam-3d-body-dinov3 --video-frames-file people.json --output-file walk-bodies
Hermit.exe videos show --backend vllm --video-id <video-id>
Hermit.exe videos content --backend vllm --video-id <video-id> --output-file result.mp4
```

Generate sound effects, music, or ambience separately from TTS with `audio generate --backend vllm --request-json <json>`. The JSON requires `input` and can include `model`, `response_format` (`wav`, `mp3`, `flac`, `pcm`, or `opus`), `speed` (0.25–4), and model-dependent diffusion fields such as `audio_length`, `audio_start`, `negative_prompt`, `guidance_scale`, `num_inference_steps`, and `seed`. Hermit validates the response media type and non-empty binary payload before saving it to `--output-file`. A compatible vLLM-Omni model is required.

Generate images with `images generate --backend vllm --request-json <json>`. A non-empty `prompt` is required; `n` can request 1–10 images. The default `b64_json` response is decoded and saved using `output_format` (`png`, `jpeg`/`jpg`, or `webp`; default `png`) and matching extensions. `output_compression` accepts 0–100. Multiple images use numbered names. `response_format:"file"` saves one image in the selected format or a ZIP archive for multiple images. Standard fields and model-dependent extensions such as `negative_prompt`, `num_inference_steps`, `guidance_scale`, `true_cfg_scale`, and `seed` are forwarded. Use `--model` to override the body model and `--api-key` when the server requires bearer authentication. Supply proxy headers with `--http-headers`. The default port is 8000.

Run promptable image segmentation with `images segment --backend vllm --input-image <file>`. `--request-json` accepts a prompt or up to 64 exemplar boxes, optional matching 0/1 box labels, score/mask thresholds in 0–1, and `mask_format` (`png` or `rle`). Hermit validates dimensions, scores, boxes, and PNG or RLE masks before returning the JSON response. A segmentation-capable model such as SAM 3/3.1 is required; use `--http-headers` for reverse-proxy headers. The default port is 8000.

Edit images with `images edit --backend vllm --request-json <json>`. `prompt` is required. Supply `--input-image` and optional `--input-images`/`--input-mask`, or use the JSON `url` field. Use `--http-headers` for additional headers such as reverse-proxy authentication; the option is also available on vLLM image generation and segmentation. `n` accepts 1–10; `output_format` accepts `png` (default), `jpg`/`jpeg`, or `webp`, and `output_compression` accepts 0–100. Hermit validates image count, base64, and format signatures before saving to `--output-file`. On compatible multi-stage pipelines, set `stream:true` to emit AR text deltas and validate the final image and `[DONE]` SSE event. The default port is 8000.

```powershell
Hermit.exe images generate --backend vllm --model Qwen/Qwen-Image --request-json '{"prompt":"A small robot reading beside a window","n":2,"size":"1024x1024","seed":42}' --output-file robot.png
```

```powershell
Hermit.exe audio generate --backend vllm --model <model-id> --request-json '{"input":"A short rain ambience","response_format":"wav","audio_length":5}' --output-file rain.wav
```

```powershell
Hermit.exe speech batch --backend vllm --request-json '{"items":[{"input":"Hello there.","voice":"vivian"},{"input":"Goodbye."}],"language":"English"}' --output-file greeting
```

KoboldCpp OpenAI-compatible image generation is available through `images generate --backend koboldcpp`. It requires a non-empty `prompt`; `response_format` is limited to `b64_json`. KoboldCpp returns one image even when `n` requests more, so Hermit validates the base64 PNG and writes it to `--output-file` (adding `.png` when no extension is supplied). This endpoint does not use the server password, but additional HTTP headers for a reverse proxy can be supplied with `--http-headers`; the default port is 5001.

The A1111-compatible `POST /sdapi/v1/txt2img` route is available through `images generate --backend koboldcpp --http-path /sdapi/v1/txt2img`. Send arbitrary A1111/KoboldCpp JSON fields with `--request-json`; Hermit validates and saves the single PNG. Use `backend-api request` for animated/video output so the complete response is preserved.

```powershell
Hermit.exe images generate --backend koboldcpp --request-json '{"prompt":"A blue square","size":"512x512","n":1}' --output-file image
```

Retrieve the A1111-compatible `GET /sdapi/v1/options` configuration object with `images options --backend koboldcpp`. Unknown and extension fields are preserved. Additional reverse-proxy headers can be supplied with `--http-headers`.

```powershell
Hermit.exe images options --backend koboldcpp --http-headers '{"X-Proxy-Token":"secret"}'
```

KoboldCpp does not provide latent upscale modes, so its official `GET /sdapi/v1/latent-upscale-modes` route always returns an empty array. `images latent-upscale-modes --backend koboldcpp` calls the route and validates that response.

```powershell
Hermit.exe images latent-upscale-modes --backend koboldcpp
```

KoboldCpp image edits use `images edit --backend koboldcpp`. Hermit uploads the primary image, optional additional `--input-images`, and optional `--input-mask` as multipart data, then validates and decodes the single PNG response to `--output-file`. The operation does not use the server password; the default port is 5001.

Select the A1111-compatible `POST /sdapi/v1/img2img` route with `images edit --backend koboldcpp --http-path /sdapi/v1/img2img`. Hermit converts `--input-image`, optional `--input-images`, and optional `--input-mask` to JSON base64 `init_images` and `mask` fields, while forwarding other A1111/KoboldCpp request fields.

```powershell
Hermit.exe images edit --backend koboldcpp --input-image input.png --input-images reference.jpg --input-mask mask.png --request-json '{"prompt":"Make it blue"}' --output-file edited.png
```

KoboldCpp's A1111-compatible image interrogation is available through `images interrogate --backend koboldcpp`. It sends one image to `/sdapi/v1/interrogate`, accepts `clip` (default) or `deepdanbooru`, and prints the validated caption. The endpoint does not use the server password; the default port is 5001.

```powershell
Hermit.exe images interrogate --backend koboldcpp --input-image input.png --request-json '{"model":"clip"}'
```

Check KoboldCpp A1111-compatible image generation progress with `images progress --backend koboldcpp`. Optional JSON fields are `genkey` and boolean `skip_current_image`; the latter avoids transferring a large current-image preview. Hermit validates progress, ETA, state, and optional image/text fields before returning the response JSON.

```powershell
Hermit.exe images progress --backend koboldcpp --request-json '{"genkey":"job-42","skip_current_image":true}'
```

Retrieve the cached result of the latest matching KoboldCpp image request with `images cached-result --backend koboldcpp`. Pass its generation key as the only field in `--request-json`; a missing cache entry is reported as HTTP 404.

```powershell
Hermit.exe images cached-result --backend koboldcpp --request-json '{"genkey":"job-42"}'
```

List image checkpoints with `images models --backend koboldcpp`, the runtime configuration with `images options --backend koboldcpp`, latent upscale modes with `images latent-upscale-modes --backend koboldcpp`, image LoRAs with `loras list --backend koboldcpp`, samplers with `images samplers --backend koboldcpp`, and schedulers with `images schedulers --backend koboldcpp`. KoboldCpp image operations and public catalogs do not accept `--api-key`; use `--http-headers` for reverse-proxy authentication on image catalog and `loras list` as well. List available upscalers with `images upscalers --backend koboldcpp`, then upscale one image with `images upscale --backend koboldcpp`. The upscale operation posts a documented A1111 Extras request, validates and decodes its PNG/JPEG/WebP response, and saves it with the matching extension. Batch processing is available with `images upscale-batch --backend koboldcpp`; it sends multiple files in one request and saves numbered outputs based on `--output-file`. These image endpoints do not require the server password; the default port is 5001.

Image route overrides with `--http-path` select routes for generation, edit, and single-image upscale. KoboldCpp catalogs, interrogation, progress, cached-result, and batch-upscale actions use their documented fixed paths.

```powershell
Hermit.exe images upscalers --backend koboldcpp
  Hermit.exe images samplers --backend koboldcpp
  Hermit.exe images schedulers --backend koboldcpp
Hermit.exe images upscale-batch --backend koboldcpp --input-image input.png --input-images second.png third.jpg --request-json '{"upscaler_1":"Lanczos","upscaling_resize":2}' --output-file upscaled
Hermit.exe images upscale --backend koboldcpp --input-image input.png --request-json '{"upscaler_1":"Lanczos","upscaling_resize":2}' --output-file upscaled
```

For image input, use a vision-capable KoboldCpp model and configuration, then set `--generation-mode chat-completions` and `--input-image`.

For audio input, use an audio-capable KoboldCpp model. Hermit sends the file as a base64 `input_audio` content part in Chat Completions. KoboldCpp's published Chat Completions schema does not list video content; file-backed video input is available with llama.cpp and vLLM.

```powershell
Hermit.exe generate --backend koboldcpp --generation-mode chat-completions --prompt "Summarize this audio" --input-audio speech.wav --output-file summary.txt
```

KoboldCpp exposes its configured MCP tools through `POST /mcp`. Use the dedicated command for JSON-RPC `initialize`, `tools/list`, and `tools/call` requests. It validates the request ID and method-specific result shape while preserving the response JSON. Configure MCP servers with KoboldCpp's `--mcpfile`; when a password is enabled, pass it with `--api-key`.

```powershell
Hermit.exe backend-api mcp --backend koboldcpp --request-json '{"jsonrpc":"2.0","id":1,"method":"tools/list","params":{}}' --api-key "<server-password>"
```

Set the dynamic-temperature range with `--koboldcpp-dynamic-temperature-range`; both Text Generation Web UI and KoboldCpp use `--dynamic-temperature-exponent` for the shared curve exponent, for example `Hermit.exe generate --backend koboldcpp --koboldcpp-dynamic-temperature-range 0.5 --dynamic-temperature-exponent 1.2`.

Text Generation Web UI and KoboldCpp use the same Min-P threshold relative to the most likely token. Use `--min-p` with `generate` on either backend. Its range is 0 to 1, default is 0 (disabled), and both adapters send the API `min_p` field.

Text Generation Web UI and KoboldCpp share `--ban-end-of-sequence-token true|false` to suppress generation of the EOS token. When omitted, the backend default applies.

Use shared `--smoothing-factor` for Text Generation Web UI Quadratic Sampling and KoboldCpp Smoothing Factor. It maps to `smoothing_factor`; default 0 disables it.

Text Generation Web UI and KoboldCpp share Exclude Top Choices settings through `--xtc-threshold` and `--xtc-probability`, with defaults 0.1 and 0.

Text Generation Web UI and KoboldCpp share DRY multiplier, allowed length, base, and sequence breakers through `--dry-multiplier`, `--dry-allowed-length`, `--dry-base`, and `--dry-sequence-breakers`. Specify one or more breaker strings. Omitted values preserve each backend default: Text Generation Web UI uses newline, colon, quote, and asterisk; KoboldCpp uses an empty array. Hermit maps the list to each API wire shape. The numeric defaults are 0, 2, and 1.75.

Text Generation Web UI and KoboldCpp share Mirostat mode through `--mirostat-mode`. Values are integers 0..2: 0 disables it and 1/2 select the version. The adapters map to `mirostat_mode` and `mirostat`. `--mirostat-tau` and `--mirostat-eta` are also shared. When omitted, Text Generation Web UI keeps defaults 5/0.1 and KoboldCpp keeps 0/0.

Text Generation Web UI and KoboldCpp share Top-K through `--top-k` on `generate`. Zero disables the filter; positive integers set the number of candidate tokens. Both adapters send the `top_k` field, with a default of zero.

Set the repetition-penalty range with `--repetition-penalty-range` for `generate` on Text Generation Web UI or KoboldCpp. Zero means all context; a positive value limits the range to that many recent tokens. The adapter maps the shared option to `repetition_penalty_range` or `rep_pen_range`. Use the shared `--repetition-penalty`; its default is 1.0 (disabled) for both backends, and KoboldCpp values below 1 are rejected to match its API constraint.

### OpenAI-compatible local LLM servers

LM Studio, llama.cpp server, and vLLM use OpenAI-compatible `/v1/completions` and `/v1/chat/completions` endpoints. Their default ports are 1234, 9931, and 8000. Set the server's model ID with `--model`; use `--api-key` if authentication is required. Token counts use `usage.prompt_tokens` from the Completions API. LM Studio 0.3.6+ also supports the legacy REST v0 routes `/api/v0/completions` and `/api/v0/chat/completions`; select them with `--completions-target` and `--chat-completions-target`. Stream either route with `backend-api stream --backend lm-studio --http-path <route> --request-json <json>`. Hermit validates the OpenAI SSE choices and `[DONE]` terminator while preserving each chunk. Chat Completion streams also validate `tool_calls` and legacy `function_call` delta indexes, function names, and string argument fragments. Tool execution and applying tool results to conversation history remain the caller's responsibility.

```powershell
Hermit.exe generate --backend lm-studio --model "model-id" --generation-mode chat-completions --prompt-file prompt
Hermit.exe generate --backend llama-cpp --model "model-id" --generation-mode chat-completions --prompt-file prompt
Hermit.exe generate --backend vllm --model "model-id" --generation-mode chat-completions --prompt-file prompt --api-key "token"
```

llama.cpp supports OpenAI-compatible `POST /v1/embeddings` and native `POST /embedding` and `/embeddings` through `embeddings create`. For multimodal models, pass an `input` array containing `content` parts (text, image, audio, or video) through `--embedding-options`. Native `/embedding` accepts `content` and `embd_normalize`; `content` can use the native `prompt_string` / `multimodal_data` form. `/embeddings` returns llama.cpp token-pooling output. The model and projector must support the requested modalities.

Text Generation Web UI embeddings use the model selected at server startup with `OPENEDAI_EMBEDDING_MODEL` / `OPENEDAI_EMBEDDING_DEVICE`, so `--model` is not needed. Use `--embedding-input` for text batches, or `--embedding-token-ids '[1,2,3]'` for token IDs and `--embedding-token-ids '[[1,2],[3,4]]'` for a token-ID batch. Token ID input cannot be combined with text input.

```powershell
Hermit.exe embeddings create --backend lm-studio --model "embedding-model" --embedding-input "first text" "second text"
Hermit.exe embeddings create --backend llama-cpp --model "embedding-model" --prompt "text to embed"
Hermit.exe embeddings create --backend llama-cpp --model "vision-model" --embedding-options '{"input":[{"content":[{"type":"image_url","image_url":{"url":"data:image/png;base64,..."}},{"type":"text","text":"Describe this image"}]}]}'
Hermit.exe embeddings create --backend llama-cpp --model "embedding-model" --prompt "text to embed" --embedding-target /embedding --embedding-options '{"embd_normalize":2}'
Hermit.exe embeddings create --backend llama-cpp --model "embedding-model" --embedding-input "first" "second" --embedding-target /embeddings
Hermit.exe embeddings create --backend vllm --model "embedding-model" --prompt "text to embed" --api-key "token"
Hermit.exe embeddings create --backend text-generation-webui --embedding-token-ids '[1,2,3]'
```

### Ollama (`ollama`)

Ollama uses `/api/generate` and `/api/chat` on port 11434 by default. Set the local model name and tag with `--model`.

Native `/api/embed` accepts text and, on compatible models, arrays mixing strings with `text`, `image`, or `audio` objects. Supply a multimodal array through `--embedding-options`'s `input` field; image/audio values are Base64-encoded raw bytes. This override is available only for Ollama's native route. The endpoint does not currently accept video input.

```powershell
Hermit.exe embeddings create --backend ollama --model "embeddinggemma" --embedding-options '{"input":[{"text":"describe this","image":"<base64-raw-image-bytes>"}]}'
```

For audio input, `generate --backend ollama --generation-mode chat-completions --input-audio <file>` automatically uses the OpenAI-compatible `/v1/chat/completions` route, whose current upstream parser accepts base64 `input_audio.data`. A conflicting explicit `--chat-completions-target` is rejected. Ollama native `/api/chat` does not currently convert typed `input_audio` content.

```powershell
Hermit.exe generate --backend ollama --model "llama3.2:latest" --generation-mode chat-completions --prompt-file prompt
Hermit.exe embeddings create --backend ollama --model "embeddinggemma" --embedding-input "first text" "second text" --embedding-options '{"truncate":false,"dimensions":256}'
Hermit.exe embeddings create --backend ollama --model "multimodal-embedding-model" --embedding-options '{"input":[{"text":"describe","image":"<base64-image-bytes>"},{"audio":"<base64-audio-bytes>"}]}'
```

List models with `models list`.
`generate` on all six text backends, llama.cpp `completion create`, `infill complete`, `chat-control reasoning-end`, and `stream-session resume|lookup|cancel`, KoboldCpp `generation stream|check|abort|logprobs`, and `models list` on all six text backends, and `models openai-list` on Text Generation Web UI, KoboldCpp, LM Studio, and Ollama accept `--http-headers` for reverse-proxy authentication. For `generate`, headers reach both regular and streaming Completions/Chat Completions requests. The same scoped option is available as `http-headers` in INI files.
For KoboldCpp KV cache state, use `admin-state check|save|load|clear --backend koboldcpp --api-key <admin-password>`. Save/load take a slot number in `--request-json '{"slot":0}'`. Saving overwrites that slot; clear frees every saved state.

For KoboldCpp Admin mode, `models admin-list --backend koboldcpp --api-key <admin-password>` lists switchable config/model filenames from `/api/admin/list_options`, including in non-router mode. `models reload-config --backend koboldcpp --koboldcpp-config-filename <filename>` switches to one of those names; `initial_model` and `unload_model` are also supported. The optional `--model-action-json` accepts only `{"baseconfig":"..."}`. This operation changes the running model/config. In llama.cpp router mode, set `--models-target /models?reload=1` to refresh configured model sources; Hermit validates the returned `data` array and string model IDs. Receive router model events (including download progress and completion) as SSE with `backend-api stream --backend llama-cpp --http-method GET --http-path /models/sse`; event JSON envelopes are validated while original bytes are preserved. The upstream event stream defines no reconnect ID. `rerank create --backend llama-cpp` supports the server Jina and TEI formats when reranking is enabled; select among `/reranking`, `/rerank`, `/v1/rerank`, and `/v1/reranking` with `--http-path`. LM Studio uses `/api/v1/models`; llama.cpp and vLLM use `/v1/models`; Ollama native listing uses `/api/tags`; KoboldCpp typed speech transcription uses native `POST /api/extra/transcribe` by default and accepts either WAV/MP3/FLAC multipart input or JSON `audio_data` through `--request-json`; OpenAI-compatible `/v1/audio/transcriptions` and `/audio/transcriptions` selected with `--http-path` require multipart file input. JSON mode accepts optional `language`, `langcode`, `prompt`, and `suppress_non_speech` through `speech transcribe --backend koboldcpp`; `speech create --backend koboldcpp` calls native `POST /api/extra/tts` by default, OpenAI-compatible `/v1/audio/speech` or `/audio/speech`, or XTTS `POST /tts_to_audio`, validates and saves WAV/MP3 audio; its typed embeddings use Ollama-compatible `/api/embed` by default, OpenAI-compatible `/v1/embeddings`, or native `/api/extra/embeddings` with one text input and optional boolean `truncate`; and Text Generation Web UI uses its admin route `/v1/internal/model/list`. KoboldCpp `models list` defaults to public `/api/tags` and rejects `--api-key` there; Bearer auth is used only when `--models-target` explicitly selects a custom route. KoboldCpp Ollama-compatible model routes are also available through `models list|show|running --backend koboldcpp` and `models ollama-version --backend koboldcpp`; native KoboldCpp `models version` remains unchanged. These commands validate the documented list/show envelopes and version field while preserving the original response JSON. KoboldCpp public model/info operations reject `--api-key`; the partly protected native `models model` operation accepts it. Use `models openai-list --backend text-generation-webui|lm-studio|ollama` and `models openai-show --backend text-generation-webui|ollama --model <model>` to query OpenAI-compatible model list and detail routes. TG detail responses validate the requested ID and `object`, `created`, and `owned_by`; Ollama model responses include `created` and `owned_by` metadata. When `--api-key` is set for an authenticated route, the request uses Bearer authentication. Override the `models list` route with `--models-target`.

In llama.cpp router mode, `models download` starts a background model download from a JSON body in `--model-action-json`; optional `sidecars` select projector or draft files. `models delete --model <id>` deletes a cached model, and `--model-action-json '{"sidecar":"mmproj"}'` deletes one sidecar instead. Deletion removes local cache files, so verify the selected model first. Both operations validate the documented `success: true` response and support Bearer authentication.

```powershell
Hermit.exe models admin-list --backend koboldcpp --api-key "admin-password"
Hermit.exe admin-state check --backend koboldcpp --api-key "admin-password"
Hermit.exe admin-state save --backend koboldcpp --request-json '{"slot":0}' --api-key "admin-password"
Hermit.exe admin-state load --backend koboldcpp --request-json '{"slot":0}' --api-key "admin-password"
Hermit.exe admin-state clear --backend koboldcpp --api-key "admin-password"
Hermit.exe models reload-config --backend koboldcpp --koboldcpp-config-filename "chat.kcpps" --api-key "admin-password"
Hermit.exe models list --backend lm-studio
Hermit.exe models list --backend llama-cpp
Hermit.exe models list --backend vllm --api-key "token"
Hermit.exe models list --backend ollama
Hermit.exe models list --backend text-generation-webui --text-generation-webui-admin-key "admin-token"
Hermit.exe models openai-list --backend text-generation-webui --api-key "api-token"
Hermit.exe models openai-show --backend text-generation-webui --model "loaded-model" --api-key "api-token"
Hermit.exe models openai-list --backend lm-studio --api-key "api-token"
Hermit.exe models openai-list --backend ollama
Hermit.exe models openai-show --backend ollama --model "publisher/model"
```

Ollama model details, running models, and server version are available through `models show`, `models running`, and `models version`. `models show --ollama-model-info-json '{"all_manifests":true}'` requests the manifest list on Ollama v0.40.0+ and validates known metadata fields, including thinking descriptors, template messages, tensor shapes, manifest summaries, and each manifest entry. Model lifecycle commands accept JSON objects through `--model-action-json`.

```powershell
Hermit.exe models show --backend ollama --model "gemma4" --ollama-model-info-json '{"verbose":true}'
Hermit.exe models show --backend ollama --model "gemma4" --ollama-model-info-json '{"all_manifests":true}'
Hermit.exe models running --backend ollama
Hermit.exe models version --backend ollama
Hermit.exe models pull --backend ollama --model-action-json '{"model":"llama3.2","stream":false}'
Hermit.exe models copy --backend ollama --model-action-json '{"source":"llama3.2","destination":"llama3.2-backup"}'
Hermit.exe models delete --backend ollama --model-action-json '{"model":"custom-assistant"}'
```

LM Studio native REST model load, unload, download, and download-job status are also available from `models`:

```powershell
Hermit.exe models load --backend lm-studio --model-action-json '{"model":"openai/gpt-oss-20b","context_length":16384,"flash_attention":true}'
Hermit.exe models unload --backend lm-studio --model-action-json '{"instance_id":"instance-id"}'
Hermit.exe models download --backend lm-studio --model-action-json '{"model":"openai/gpt-oss-20b","quantization":"Q4_K_M"}'
Hermit.exe models download-status --backend lm-studio --model-action-json '{"job_id":"job-id"}'
```

The llama.cpp, Text Generation Web UI, KoboldCpp, and vLLM tokenization APIs are available through `tokenize encode` and `tokenize decode`. llama.cpp uses `/tokenize` and `/detokenize`; KoboldCpp uses `/api/extra/tokencount` (also `/api/extra/tokenize`) and `/api/extra/detokenize`. Override these paths with `--tokenize-target` or `--detokenize-target` for server variants with different routes. All four backends accept additional reverse-proxy headers through `--http-headers`. vLLM also accepts chat-form tokenization through `--tokenize-json` with a `messages` array and chat-template/media fields; omit `--prompt` in that mode.

```powershell
Hermit.exe tokenize encode --backend llama-cpp --prompt "Hello world" --tokenize-json '{"with_pieces":true}'
Hermit.exe tokenize decode --backend llama-cpp --token-ids 123 456
Hermit.exe tokenize encode --backend text-generation-webui --prompt "Hello world"
Hermit.exe tokenize decode --backend text-generation-webui --token-ids 123 456
Hermit.exe tokenize encode --backend vllm --model "Qwen/Qwen3-0.6B" --tokenize-json '{"messages":[{"role":"user","content":"Hello world"}],"add_generation_prompt":false}'
```

### AUTOMATIC1111 Stable Diffusion WebUI (`stable-diffusion-webui`)

`stable-diffusion-api gradio-call` invokes modern Gradio's HTTP/SSE protocol: it submits a JSON input array to `/call/{api_name}`, follows the returned event ID, validates `generating` and terminal `complete` events, and prints the final JSON array. For file inputs, pass `{"path":"<local-path>"}` to upload a local file automatically, or pass a Gradio-serialized URL such as `{"path":"https://example.test/image.png"}`. `--stable-diffusion-api-gradio-output-dir` downloads standard modern Gradio `FileData` outputs through the configured server's `/gradio_api/file=`, `/file=`, or `/c/file=` route and replaces them with saved paths. The URL origin is ignored; its recognized route is requested through the configured server. `--http-headers` is sent with the upload, submission, result, and file requests. `stable-diffusion-api gradio` remains the A1111-pinned Gradio 3.41.2 client.

`--stable-diffusion-webui-generation-options` adds arbitrary JSON fields to txt2img/img2img requests. Server-specific extension fields are supported; fields in this JSON object take precedence over existing settings with the same key. Set the image count with `--stable-diffusion-webui-batch-size` and iteration count with `--stable-diffusion-webui-iteration-count` (each defaults to 1). The old underscore spelling is rejected.

```powershell
Hermit.exe generate --backend stable-diffusion-webui --stable-diffusion-webui-generation-options '{"hr_prompt":"high detail","custom_extension_field":{"enabled":true}}'
Hermit.exe generate --backend stable-diffusion-webui --stable-diffusion-webui-host localhost --stable-diffusion-webui-port 7860 --stable-diffusion-webui-steps 30 --stable-diffusion-webui-prompt "sky" --stable-diffusion-webui-output-file "{{datetime}}.png"
```

#### Image generation and image operations

Pass extra txt2img / img2img fields with `--stable-diffusion-webui-generation-options`. Values in this JSON object override matching command options. Image operations take Base64 image data in the `--stable-diffusion-api-options` JSON object.

```powershell
Hermit.exe stable-diffusion-api progress
Hermit.exe stable-diffusion-api interrogate --stable-diffusion-api-options '{"image":"<base64>","model":"clip"}'
Hermit.exe stable-diffusion-api extra-single-image --stable-diffusion-api-options '{"image":"<base64>","upscaler_1":"R-ESRGAN 4x+","upscaling_resize":2}'
Hermit.exe stable-diffusion-api png-info --stable-diffusion-api-options '{"image":"<base64-png>"}'
```

`interrogate` accepts `clip` or `deepdanbooru`. Use `extra-batch-images` to process multiple images. Generation example:

```powershell
Hermit.exe generate --backend stable-diffusion-webui --stable-diffusion-webui-generation-options '{"hr_prompt":"high detail","custom_extension_field":{"enabled":true}}'
```

#### Settings, models, and extensions

`options` / `options-set` read and update WebUI settings. Commands such as `samplers`, `stable-diffusion-webui-models`, and `extensions` return lists provided by the server. The `refresh-*` commands reload the corresponding list. Embedding and hypernetwork creation or training require JSON fields supported by your WebUI version.

```powershell
Hermit.exe stable-diffusion-api options
Hermit.exe stable-diffusion-api options-set --stable-diffusion-api-options '{"samples_save":false}'
Hermit.exe stable-diffusion-api samplers
Hermit.exe stable-diffusion-api stable-diffusion-webui-models
Hermit.exe stable-diffusion-api extensions
Hermit.exe stable-diffusion-api refresh-checkpoints
Hermit.exe stable-diffusion-api create-embedding --stable-diffusion-api-options '{"<server-specific fields>":"<value>"}'
```

#### Status and HTTP APIs

`memory` reports RAM / VRAM use; `scripts` and `script-info` return script information. `unload-checkpoint` and `reload-checkpoint` unload and reload the current checkpoint. `pending-tasks`, `internal-progress`, `quicksettings-hint`, `ping`, `profile-startup`, and `sysinfo` commands call A1111 UI internal APIs. Run `stable-diffusion-api routes` to inspect routes available on the running server.

```powershell
Hermit.exe stable-diffusion-api memory
Hermit.exe stable-diffusion-api scripts
Hermit.exe stable-diffusion-api unload-checkpoint
Hermit.exe stable-diffusion-api reload-checkpoint
Hermit.exe stable-diffusion-api routes
Hermit.exe stable-diffusion-api request --stable-diffusion-api-method GET --stable-diffusion-api-path /internal/ping
Hermit.exe stable-diffusion-api websocket --stable-diffusion-api-path /queue/join --stable-diffusion-api-websocket-send '{"fn_index":0,"session_hash":"<session>"}' --stable-diffusion-api-websocket-receive-count 5
Hermit.exe stable-diffusion-api gradio --stable-diffusion-api-gradio-api-name /predict --stable-diffusion-api-options '["prompt text"]'
Hermit.exe stable-diffusion-api gradio-call --stable-diffusion-api-gradio-api-name predict --stable-diffusion-api-options '["prompt text"]'
Hermit.exe stable-diffusion-api gradio-info --stable-diffusion-api-gradio-path-prefix /webui --stable-diffusion-api-options '{"serialize":false}'
Hermit.exe stable-diffusion-api gradio-queue-status --stable-diffusion-api-gradio-path-prefix /webui
Hermit.exe stable-diffusion-api gradio-startup-events --stable-diffusion-api-gradio-path-prefix /webui
# Returns whether this call triggered Gradio startup callbacks; it may trigger them.
Hermit.exe stable-diffusion-api request --stable-diffusion-api-method POST --stable-diffusion-api-path /login --stable-diffusion-api-body-file gradio-login-form.txt --stable-diffusion-api-content-type application/x-www-form-urlencoded --stable-diffusion-api-show-response-headers
Hermit.exe stable-diffusion-api gradio --stable-diffusion-api-gradio-api-name /predict --stable-diffusion-api-options '["prompt"]' --http-headers '{"Cookie":"access-token-unsecure=<cookie>"}'
Hermit.exe stable-diffusion-api gradio-reset --stable-diffusion-api-gradio-path-prefix /webui --stable-diffusion-api-options '{"session_hash":"shared-session","fn_index":0}'
Hermit.exe stable-diffusion-api gradio --stable-diffusion-api-gradio-function-index 0 --stable-diffusion-api-options '["prompt text"]'
Hermit.exe stable-diffusion-api gradio --stable-diffusion-api-gradio-function-index 1 --stable-diffusion-api-options '[null]' --stable-diffusion-api-gradio-files '{"0":"input.png"}'
Hermit.exe stable-diffusion-api gradio --stable-diffusion-api-gradio-function-index 2 --stable-diffusion-api-options '["prompt"]' --stable-diffusion-api-gradio-output-dir output
```

`gradio-startup-events` calls GET `/startup-events` and returns `true` when this request starts the startup callbacks or `false` when they have already run. This route can trigger startup work. Cookie headers and reverse-proxy path prefixes are supported.

Generic `request` and `stream` accept a method, path, body, and headers. Pass JSON with `--stable-diffusion-api-options`; raw / multipart data with `--stable-diffusion-api-body-file` and `--stable-diffusion-api-content-type`; and extra headers with `--http-headers`. Text, JSON, and XML responses print as text; other responses write bytes to stdout. `stream` forwards received chunks as they arrive. `websocket` connects to any local path, sends JSON objects with `--stable-diffusion-api-websocket-send`, then receives the requested number of frames with `--stable-diffusion-api-websocket-receive-count`. Binary frames print as Base64 JSON envelopes. `request --stable-diffusion-api-show-response-headers` prints response headers to stderr. Send a Gradio `/login` application/x-www-form-urlencoded body file with `request`, then pass a returned `Set-Cookie` pair through `--http-headers '{"Cookie":"..."}'` to Gradio operations. Response headers may contain authentication cookies; enable their output only when needed and treat the output as secret. `gradio-info` retrieves the named and unnamed endpoint schemas from Gradio `/info`; `gradio-queue-status` returns queue size and estimated wait time; `gradio`, `gradio-info`, `gradio-queue-status`, and `gradio-reset` accept a Cookie header through `--http-headers`; `gradio-reset` stops a function iterator using `session_hash` and `fn_index` from `--stable-diffusion-api-options`. Set the same explicit session hash on the related `gradio` call with `--stable-diffusion-api-gradio-session-hash`. `--stable-diffusion-api-options '{"serialize":false}'` requests raw, unserialized schema details. Use `--stable-diffusion-api-gradio-path-prefix` for a reverse-proxy mount path. `gradio` selects a `/config` dependency with either `--stable-diffusion-api-gradio-function-index` or `--stable-diffusion-api-gradio-api-name`. The API name is matched against dependency `api_name`; specify exactly one selector. Pass a JSON input array in component input order with `--stable-diffusion-api-options`. It uses the queued WebSocket protocol for Gradio 3.2+ when queueing is enabled, and `/api/predict/` HTTP otherwise. Map component input indexes to local paths with `--stable-diffusion-api-gradio-files`: `file` / `uploadbutton` inputs use `/upload`, image inputs become data URIs, audio/video/model3d inputs use Gradio FileData, standard JSON serializers parse local JSON files, and Gallery inputs use a directory containing images and `captions.json`. Path arrays support multi-file inputs where the serializer accepts them. Set `--stable-diffusion-api-gradio-output-dir` to save image, file, video, gallery, and standard JSON serializer outputs and replace those response values with saved paths; server-side files are fetched through `/file=`, and streamed FileData is read to completion through `/stream/{session_hash}/{run}/{component_id}`. Gallery output is stored as a directory with its images and `captions.json`. Optional session hash and reverse proxy path prefix are set with `--stable-diffusion-api-gradio-session-hash` and `--stable-diffusion-api-gradio-path-prefix`. For other inputs and custom serializers, pass the component-serialized JSON value directly through `--stable-diffusion-api-options`. Hermit forwards it unchanged and returns unknown serializer outputs as JSON. It does not automatically convert custom files for `--stable-diffusion-api-gradio-output-dir`. The `server-kill`, `server-restart`, and `server-stop` commands require `--api-server-stop` at WebUI startup.
`--stable-diffusion-webui-seed-resize-from-height` and `--stable-diffusion-webui-seed-resize-from-width` apply to both generation modes. Use `--stable-diffusion-webui-img2img-seed-resize-from-height` and `--stable-diffusion-webui-img2img-seed-resize-from-width` for img2img-specific values; a value of `-1` inherits the common setting.

### Style-Bert-VITS2 (`style-bert-vits2`)

Start the Style-Bert-VITS2 API server and configure its host and port:

```powershell
Hermit.exe generate --backend style-bert-vits2 --style-bert-vits2-host localhost --style-bert-vits2-port 5001 --style-bert-vits2-model-name "amitaro" --style-bert-vits2-speaker-id 0 --style-bert-vits2-language JP --style-bert-vits2-text "Hello" --style-bert-vits2-output-file "{{datetime}}.wav"
Hermit.exe generate --backend style-bert-vits2 --style-bert-vits2-audio-path "models/amitaro/output.wav" --style-bert-vits2-output-file retrieved.wav
```

Set `--style-bert-vits2-audio-path` to retrieve a server-side WAV through the default `GET /tools/get_audio?path=...` route instead of synthesizing speech. For older servers that use a capitalized route, select it with `--style-bert-vits2-audio-target /tools/GetAudio`.

For both synthesis and retrieval, Hermit checks for `Content-Type: audio/wav` and a RIFF/WAVE header before saving the response.

When the `/voice` endpoint should decode the `text` query using a specific character encoding, pass it with `--style-bert-vits2-encoding utf-8`. If omitted, Hermit does not send the `encoding` parameter.

The Style-Bert-VITS2 Editor API is reachable through `backend-api request --backend style-bert-vits2`. The editor defaults to port 8000, so pass `--backend-port 8000`, then select routes such as `/api/version`, `/api/synthesis`, and `/api/user_dict`. For JSON bodies, provide `--request-json <json>` and `--request-content-type application/json`.
Use `models editor-list --backend style-bert-vits2` to retrieve the Editor model list. It defaults to port 8000 and validates the documented `TTSModelInfo` response schema. Set `--backend-host` and `--backend-port` to change the connection target.
Use `editor version --backend style-bert-vits2` to retrieve the Editor version. It fixes the request to GET `/api/version` and validates the JSON string response through the shared API pipeline. The default port is 8000.
Run Editor G2P with `editor g2p --backend style-bert-vits2 --prompt <text>`, or normalize text with `editor normalize --backend style-bert-vits2 --prompt <text>`. When `--prompt` is empty, `--prompt-file` supplies the input. The shared request pipeline sends JSON and validates the known response schema; the default port is 8000.
Use `editor synthesis --backend style-bert-vits2 --request-json <json> --style-bert-vits2-output-file <file>` for Editor speech synthesis. Provide an Editor `SynthesisRequest` JSON body; for multiple lines, use `editor multi-synthesis` with `{"lines":[...]}`. Both routes validate the request schema and WAV response before saving the audio file. The default port is 8000.
Manage the Editor user dictionary with `editor dictionary-list`, `editor dictionary-add`, `editor dictionary-update`, and `editor dictionary-delete` (each requires `--backend style-bert-vits2`). Add and update require JSON in `--request-json` with `surface`, `pronunciation`, `accent_type`, and optional `priority`. Update and delete also require `--style-bert-vits2-editor-word-id <uuid>`. Responses validate UUIDs, status codes, and dictionary schemas. The default port is 8000.

Known response schemas are checked for `/api/version`, `/api/g2p`, `/api/normalize`, `/api/models_info`, and `/api/user_dict`. The dictionary is an object keyed by UUID with word records as values. Synthesis routes validate the WAV media type and RIFF/WAVE signature; user dictionary create/update/delete routes validate their status code and UUID response.
Known required fields and types are checked before sending JSON bodies to G2P/normalize, synthesis/multi-synthesis, and dictionary write routes.
Synthesis language accepts `JP`, `EN`, or `ZH`; dictionary priority is limited to `0` through `10`.
Dictionary UUID paths and mutation responses use canonical lowercase UUIDs.

Responses from the editor's `/api/version`, `/api/g2p`, `/api/normalize`, and `/api/models_info` routes are checked against their known schemas before output.

### ComfyUI (`comfyui`)

Start ComfyUI and save an API workflow as JSON. Pass it with `--comfyui-prompt-file`:

```powershell
Hermit.exe generate --backend comfyui --comfyui-host localhost --comfyui-port 8188 --comfyui-prompt-file workflow.json --comfyui-output-directory output
Hermit.exe generate --backend comfyui --comfyui-prompt-file workflow.json --comfyui-upload-images source=images/source.png mask=images/mask.png
```

Generated files are saved to `--comfyui-output-directory`. `--comfyui-preserve-subdirectories` retains server-side subdirectories. The `comfyui` command provides queue, workflow, model, image, user-data, and event operations. Pass query fields with `--comfyui-api-options`.

`comfyui request` sends an arbitrary method and path to built-in, Asset API, custom-node, and frontend routes. `--comfyui-api-prefix api` prepends `/api` to a path that is not already prefixed. Use the default `legacy` prefix for mounted/static paths such as `/user.css`, `/extensions/{name}/...`, `/templates/...`, `/docs/...`, and frontend fallback assets, which do not have `/api/` aliases. Set `--comfyui-api-raw-response` to write binary response bytes to stdout without a trailing newline.

#### Queue and jobs

Use `queue` and `history` to inspect workflows. `interrupt` and `free` control execution; `jobs`, `job`, and `job-cancel` inspect or cancel jobs. Pass filters through `--comfyui-api-options`.

```powershell
Hermit.exe comfyui queue
Hermit.exe comfyui history --comfyui-api-options '{"max_items":100,"offset":0}'
Hermit.exe comfyui interrupt --comfyui-api-options '{"prompt_id":"prompt-id"}'
Hermit.exe comfyui jobs --comfyui-api-options '{"status":"pending,in_progress","limit":50}'
Hermit.exe comfyui job --comfyui-prompt-id "job-uuid"
Hermit.exe comfyui job-cancel --comfyui-prompt-id "job-uuid"
```

#### Workflows and nodes

`object-info` returns node schemas; `workflow-templates` lists templates, and `template-file` saves a template JSON file. `default-workflow`, `prompt-status`, `i18n`, and `web-ui` return the default workflow, queue status, translations, and UI.

```powershell
Hermit.exe comfyui object-info --comfyui-node-class "KSampler"
Hermit.exe comfyui workflow-templates
Hermit.exe comfyui template-file --comfyui-template-path "ExampleNode/example_workflows/sample.json" > sample.json
Hermit.exe comfyui default-workflow
Hermit.exe comfyui prompt-status
```

`subgraphs` lists built-in blueprint and custom-node global subgraphs. `subgraph` retrieves one entry by ID, and `node-replacements` returns the old-to-new node mappings.

```powershell
Hermit.exe comfyui subgraphs
Hermit.exe comfyui subgraph --comfyui-subgraph-id 0123456789abcdef
Hermit.exe comfyui node-replacements
```

#### Models and images

`models`, `models-folder`, `embeddings`, `extensions`, `features`, and `system-stats` return server information. The experimental model API uses `models-experimental` and `models-experimental-folder` for listings, and `model-preview` for WebP previews. Folder names must be one path segment. Preview filenames must be relative slash-separated paths; traversal, empty segments, and backslashes are rejected. The ComfyUI preview route had a path traversal vulnerability before v0.28.0, so use a patched server. Use shell redirection to save binary output. Upload images or masks with `--comfyui-upload-file`; pass extra multipart fields with `--comfyui-api-options`.

```powershell
Hermit.exe comfyui models
Hermit.exe comfyui models-folder --comfyui-model-folder checkpoints
Hermit.exe comfyui models-experimental
Hermit.exe comfyui models-experimental-folder --comfyui-model-folder checkpoints
Hermit.exe comfyui model-preview --comfyui-model-folder checkpoints --comfyui-model-path-index 0 --comfyui-model-file model.safetensors > preview.webp
Hermit.exe comfyui system-stats
Hermit.exe comfyui upload-image --comfyui-upload-file images/input.png --comfyui-api-options '{"type":"input","subfolder":"references"}'
Hermit.exe comfyui asset-upload --comfyui-upload-file renders/image.png --comfyui-api-options '{"name":"image","tags":["output"],"user_metadata":{"workflow":"demo"}}'
Hermit.exe comfyui asset-list --comfyui-api-options '{"tags_all":["output"],"limit":50,"sort":"created_at","order":"desc"}'
Hermit.exe comfyui asset-get --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef
Hermit.exe comfyui asset-hash-exists --comfyui-asset-hash blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
Hermit.exe comfyui asset-content --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef > model.safetensors
Hermit.exe comfyui asset-content --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef --comfyui-api-options '{"disposition":"inline"}' > model.safetensors
Hermit.exe comfyui asset-tags --comfyui-api-options '{"prefix":"model_type","order":"name_asc","limit":50}'
Hermit.exe comfyui asset-tags-refine --comfyui-api-options '{"tags_all":["output"],"tags_any":["model_type:checkpoints","model_type:loras"],"name_contains":"model","limit":40}'
Hermit.exe comfyui asset-upload --comfyui-api-options '{"hash":"blake3:<existing-64-hex-hash>","tags":["output"]}'
Hermit.exe comfyui asset-create-from-hash --comfyui-api-options '{"hash":"blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","tags":["output"],"user_metadata":{"source":"hermit"}}'
Hermit.exe comfyui asset-update --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef --comfyui-api-options '{"name":"renamed-model","user_metadata":{"source":"hermit"}}'
Hermit.exe comfyui asset-tags-add --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef --comfyui-api-options '{"tags":["favorite"]}'
Hermit.exe comfyui asset-tags-remove --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef --comfyui-api-options '{"tags":["favorite"]}'
Hermit.exe comfyui asset-delete --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef
Hermit.exe comfyui asset-seed --comfyui-api-options '{"roots":["output"],"wait":true}'
Hermit.exe comfyui asset-seed-status
Hermit.exe comfyui asset-seed-cancel
Hermit.exe comfyui asset-prune
Hermit.exe comfyui view --comfyui-api-options '{"filename":"image.png","type":"output","subfolder":""}' > image.png
Hermit.exe comfyui view-metadata --comfyui-metadata-folder checkpoints --comfyui-api-options '{"filename":"model.safetensors"}'
```

`asset-hash-exists` checks whether the `blake3:<64-hex-digit>` value supplied through `--comfyui-asset-hash` exists and returns `{"exists":true}` or `{"exists":false}`. `asset-get` retrieves one asset record by UUID with `--comfyui-asset-id`. `asset-content` writes the content bytes for that UUID to standard output so they can be saved with shell redirection. The content route defaults to attachment disposition; `--comfyui-api-options '{"disposition":"inline"}'` requests inline disposition. `asset-tags` lists tags with optional `prefix`, `limit`, `offset`, `order`, and `include_zero` filters. `asset-tags-refine` filters a tag histogram with `include_tags`, `exclude_tags`, `tags_all`, `tags_any`, `tags_none`, `name_contains`, and `limit`; deprecated and replacement aliases cannot be combined. `asset-list` queries the optional Asset API by tags, name, and cursor/offset pagination. The Assets API requires ComfyUI to start with `--enable-assets`. `asset-upload` uses the same API. Replace the hash placeholder with a known content hash to create an asset reference without a local file. Include exactly one destination tag (`input`, `models`, or `output`); `models` also requires `model_type:<folder>`. Each call creates an asset reference, so inspect the response before retrying.

Asset Export is asynchronous and requires `--enable-assets` plus an authenticated ComfyUI user session. `asset-export` creates and validates the task, `asset-export-status` validates its state and completion result, and `asset-export-url` validates the generated archive URL. Use the returned `export_name` with `asset-export-download` and shell redirection to save the ZIP. Pass the required Cookie or authorization header with `--http-headers`.

```powershell
Hermit.exe comfyui asset-export --comfyui-api-options '{"asset_ids":["01234567-89ab-cdef-0123-456789abcdef"],"naming_strategy":"preserve"}' --http-headers '{"Cookie":"session=..."}'
Hermit.exe comfyui asset-export-status --comfyui-task-id 4f1f3c6a-0d64-4ee5-86b0-5e558a4bf011 --http-headers '{"Cookie":"session=..."}'
Hermit.exe comfyui asset-export-url --comfyui-export-name comfy-export-2026-12-04-abcdef12.zip --http-headers '{"Cookie":"session=..."}'
Hermit.exe comfyui asset-export-download --comfyui-export-name comfy-export-2026-12-04-abcdef12.zip --http-headers '{"Cookie":"session=..."}' > assets.zip
```

`asset-create-from-hash` creates an asset reference from a content hash ComfyUI already has. Its `--comfyui-api-options` object requires `hash` and accepts optional `name`, `tags`, `user_metadata`, `mime_type`, and `preview_id`.

`asset-update` changes `name`, `user_metadata`, or `preview_id`. `asset-tags-add` and `asset-tags-remove` use a `tags` array; the system-managed `missing` and `preview` tags are rejected. `asset-delete` removes the asset record but leaves its content row and file. ComfyUI may also remove an unreferenced preview record.

`asset-seed` scans selected storage roots (`input`, `models`, or `output`). Set `wait:true` to wait for completion. `asset-seed-status` reports progress, `asset-seed-cancel` cancels a running scan, and `asset-prune` marks content outside the known roots as missing; it does not delete asset records or files. These operations require ComfyUI's `--enable-assets` flag.

#### Users and userdata

`users` returns user information; `user-create` creates a user from `username`. `userdata-list` / `userdata-list-v2` list files. `userdata-get`, `put`, `move`, and `delete` manage them. Remote paths are relative slash-separated paths; traversal is rejected. Set `--comfyui-user-id` when required by a multi-user server.

`settings-get` returns all user settings or one value selected by `--comfyui-setting-id`. `settings-set` merges a JSON object into all settings, or replaces one setting with any JSON value when an ID is supplied. Add `--comfyui-user-id` when needed by a multi-user server.

```powershell
Hermit.exe comfyui settings-get --comfyui-user-id example_user_id
Hermit.exe comfyui settings-get --comfyui-setting-id theme
Hermit.exe comfyui settings-set --comfyui-setting-id theme --comfyui-api-options '"dark"'
Hermit.exe comfyui settings-set --comfyui-api-options '{"theme":"dark"}'
```

```powershell
Hermit.exe comfyui users
Hermit.exe comfyui user-create --comfyui-api-options '{"username":"Example User"}'
Hermit.exe comfyui userdata-list-v2 --comfyui-api-options '{"path":"settings"}'
Hermit.exe comfyui userdata-get --comfyui-userdata-path settings/config.json --comfyui-user-id example_user_id > config.json
Hermit.exe comfyui userdata-put --comfyui-userdata-path settings/config.json --comfyui-upload-file config.json --comfyui-api-options '{"overwrite":true}'
```

`comfyui request` can also call arbitrary routes registered by custom nodes. Pass JSON with `--comfyui-api-options`; for multipart/form-data or other payloads, construct the complete body bytes and pass them with `--comfyui-api-body-file` and `--comfyui-api-content-type`. Route schemas and behavior depend on the installed node.

`comfyui events` prints WebSocket text frames as JSON and binary frames as Base64 JSON. The default `--comfyui-event-count 0` keeps receiving events until interrupted.

```powershell
Hermit.exe comfyui events --comfyui-client-id "hermit-client" --comfyui-event-count 20
```
## Prompts, iterations, and macros

In `text-generation-webui` and `koboldcpp` modes, Hermit reads `--prompt-file prompt` by default and sends the expanded text. A value passed through `--prompt` takes precedence. Results are appended to `--output-file output`.

Wrap expressions in `{{...}}`. For example, include the last 1024 tokens of prior output in a prompt file:

```text
Previous content:
{{tail(file("output"), 1024)}}
```

Token-count functions such as `head` and `tail` use the token-count API of `text-generation-webui` or `koboldcpp`.

Use dates and iteration numbers in output paths:

```powershell
Hermit.exe generate --backend text-generation-webui --iteration-count 3 --output-file "chapter-{{N}}-{{datetime}}"
```

Pass multiple values to `--iteration-phases` to process phases in each iteration. Or set `--paragraphs-file` to read phases from a paragraph list. The current, previous, and next phase are available as `{{phase}}`, `{{prev_phase}}`, and `{{next_phase}}`.

Enable `--code-block-extract` to save named code blocks from generated Markdown to separate files. A code block named `stdout` is written to standard output instead.

See the [specification](../../SPECIFICATION.md) for expression syntax, variables, functions, and file-processing constraints.

## Server process control

`server start` launches a server process asynchronously and waits until the configured host and port accept connections:

```powershell
Hermit.exe server start --executable koboldcpp.exe --arguments="--model models/model.gguf --port 5000" --ready-port 5000
```

`server stop` terminates processes matching an executable name or full path. Platform adapters are implemented for Windows, Linux, and macOS; Linux/macOS runtime validation is pending.

```powershell
Hermit.exe server stop --executable koboldcpp.exe
```

To stop KoboldCpp through `/api/extra/shutdown`, launch the server with `--singleinstance` and run Hermit from localhost. This API terminates the server process.

Use `server properties --backend koboldcpp` to read the public llama.cpp-compatible `/props` JSON object. `--api-key` is rejected for this public route; `--http-headers` can supply reverse-proxy headers.

```powershell
Hermit.exe server shutdown --backend koboldcpp
```

For vLLM-Omni stage memory controls, use `server omni-sleep --backend vllm --request-json '{"stage_ids":[0],"level":1}'` or `server omni-wake-up --backend vllm --request-json '{"stage_ids":[0]}'`. These call `/v1/omni/sleep` and `/v1/omni/wakeup`, validate each stage acknowledgement, and require the selected stages to have sleep mode enabled. They are separate from vLLM core `server sleep` and `server wake-up`. All vLLM `server` actions accept additional HTTP headers through `--http-headers`.

For experimental vLLM-Omni independent stage execution, use `server run --backend vllm --request-json '{"stage_input":{"prompt_token_ids":[1,2]},"replica_id":1}'` to call `POST /v1/run`. Hermit validates the `stage_input` object and optional non-negative `replica_id`, then returns the response body unchanged so it can be passed to the next stage. Additional HTTP headers can be passed with `--http-headers`. The server must set `VLLM_OMNI_ENABLE_RUN_ENDPOINT=1`. Callers build stage 0 input and decode the final `output`; expose this endpoint only to trusted callers because changing downstream stage input can crash a stage. Set `--network-request-timeout` for long inference requests.

## Documentation

- [Development plan](../../DEVELOPMENT_PLAN.md): requirement progress, execution order, and held items
- [Specification](../../SPECIFICATION.md): implemented CLI options, defaults, macro syntax, file handling, and dependencies
- [Backend Web API coverage ledger](../../BACKEND_WEB_API_COVERAGE.md): API inventory and implementation/test status
- [Issue tracker](../../ISSUES.md): known issues, priorities, status, and next actions
- [Build and test instructions](../../../.agents/skills/hermit-build-test/SKILL.md)

## License

This project is distributed under the [MIT License](../../../LICENSE).
