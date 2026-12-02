# Hermit

Language: [日本語](../../../README.md) | English

Hermit is a C++20 command-line application for Windows. It connects to text, image, and speech generation backends, expands prompt templates, runs iterative workflows, and saves generated output.

Supported backends include [text-generation-webui](https://github.com/oobabooga/text-generation-webui), [KoboldCpp](https://github.com/LostRuins/koboldcpp), [AUTOMATIC1111 Stable Diffusion WebUI](https://github.com/AUTOMATIC1111/stable-diffusion-webui), [Style-Bert-VITS2](https://github.com/litagin02/Style-Bert-VITS2), [ComfyUI](https://github.com/Comfy-Org/ComfyUI), [LM Studio](https://lmstudio.ai/), [llama.cpp server](https://github.com/ggml-org/llama.cpp/tree/master/tools/server), [vLLM](https://github.com/vllm-project/vllm), and [Ollama](https://ollama.com/). Hermit does not implement every API exposed by these backends. See the [backend API coverage ledger](../../BACKEND_WEB_API_COVERAGE.md) for supported operations and known gaps.

## Features

- Generate text with `tg`, `kc`, OpenAI-compatible `lmstudio`, `llama-cpp`, and `vllm`, or the native `ollama` API. Select Completions or Chat Completions where supported.
- Generate and save images through Stable Diffusion WebUI, and audio through Style-Bert-VITS2.
- Submit ComfyUI workflows, upload input images, and save generated files.
- Call selected backend APIs directly with `backend-api request` and Stable Diffusion APIs with `sd-api`.
- llama.cpp's unversioned OpenAI-compatible `/completions` and `/chat/completions` aliases also receive SSE choice, usage, and `[DONE]` validation through `backend-api stream`, preserving any query string.
- Evaluate `{{...}}` expressions in prompts and supported file paths. Built-ins include file reading, text truncation, dates, random values, environment variables, and sub-prompts.
- Run multiple iterations and phases, and extract named Markdown code blocks to files.
- Extract generation parameters from PNG files and start or stop server processes on Windows.

The public macro language evaluates expressions. Assignment and statement syntax such as `if` and `while` is disabled. See the [specification](../../SPECIFICATION.md) for syntax, built-ins, and limitations.

## Requirements

- Windows x64
- Visual Studio MSVC C++20 build tools
- vcpkg with Visual Studio MSBuild integration
- Boost restored from the vcpkg manifest; Google Test is also needed to build tests

Use the repository `.vsconfig` to install the Visual Studio components. If needed, enable vcpkg integration once:

```powershell
vcpkg integrate install
```

Example Release x64 incremental build. This locates Visual Studio 18 with `vswhere.exe`, initializes its environment, and invokes MSBuild in the same console:

```powershell
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$install = & $vswhere -products * -property installationPath | Where-Object { $_ -match '\\18\\' } | Select-Object -First 1
$devcmd = Join-Path $install 'Common7\Tools\VsDevCmd.bat'
$buildCommand = 'call "{0}" -arch=x64 -host_arch=x64 && where msbuild && msbuild .\Hermit.sln /m:1 /t:Build /p:VisualStudioVersion=18.0 /p:Configuration=Release /p:Platform=x64 /v:normal' -f $devcmd
cmd.exe /d /c $buildCommand
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
```

`Hermit.sln` contains the application and test projects. Prefer `/t:Build`; use `/t:Rebuild` only when a clean build is needed. See the [specification](../../SPECIFICATION.md) and [build/test instructions](../../../.agents/skills/hermit-build-test/SKILL.md) for details.

## Command line

Run `Hermit.exe --help` for the full option list. Commands come before their options:

```powershell
Hermit.exe generate --backend tg --llm-host localhost --llm-port 5000 --llm-prompt-file prompt
```

The main backends are `tg`, `kc`, `lmstudio`, `llama-cpp`, `vllm`, `ollama`, `sd`, `sb`, and `cu`. Common commands include `generate`, `backend-api request`, `models`, `responses`, `decisions`, `embeddings`, `Tokenize`, `server`, and `png`. Option names use lowercase kebab-case, such as `--llm-api-options`; INI files use the same key, as in `llm-api-options = ...`. Only `-h` is a short option. The old `--mode` and dotted option names are not accepted. See the [CLI option reference](../../SPECIFICATION.md) for details.

Ollama's local account can be inspected with `account show --backend ollama`. It returns the profile JSON when signed in, or a `signin_url` when the local server is signed out. `account signout --backend ollama` disconnects that server's account from Ollama Cloud. These commands use the local server's stored credential and do not send `--llm-api-key`.

Use a lowercase 64-character hexadecimal `sha256:<digest>` for Ollama blobs. To create a model from GGUF or safetensors files, register each file with `blobs create` and include every filename-to-digest mapping in the `/api/create` `files` object. This example creates a model from one GGUF file.

```powershell
Hermit.exe account show --backend ollama
Hermit.exe account signout --backend ollama
$blobFile = ".\model.gguf"
$digest = (Get-FileHash $blobFile -Algorithm SHA256).Hash.ToLowerInvariant()
$fileName = Split-Path -Leaf $blobFile
Hermit.exe blobs create --backend ollama --ollama-blob-digest "sha256:$digest" --llm-api-body-file $blobFile
$files = @{}
$files[$fileName] = "sha256:$digest"
$createOptions = @{ model = "my-gguf-model"; files = $files; stream = $false } | ConvertTo-Json -Compress
Hermit.exe models create --backend ollama --llm-model-action-options $createOptions
```

For split GGUF or safetensors, register each file the same way and include all original filenames and digests in `files`. To only check whether a blob exists, use `blobs exists --backend ollama --ollama-blob-digest sha256:<digest>`.

OpenAI-compatible speech synthesis is available through `speech create --backend llama-cpp|ollama`. llama.cpp defaults to `POST /v1/audio/speech` and accepts `--llm-api-path /audio/speech` to select its unversioned alias. Ollama requires a model, an input of at most 4096 characters, a string voice when specified, and `speed:1`; it returns WAV or PCM audio at 16-bit mono 24 kHz. The current handler rejects non-empty `instructions` and `mp3`, `opus`, `aac`, or `flac` output. Both backends accept `response_format` `wav` (default) or `pcm`, and `stream_format:audio`; Hermit collects the binary response and saves it to `--llm-output-file`. llama.cpp also supports native `/tts`, selected with `--llm-api-path /tts`; JSON options support `input`/`prompt`, speaker and sampling fields, and `wav`, `pcm`, or `pcm16` output. To upload a speaker-reference file, pass a prepared multipart body with `--llm-api-body-file` and `--llm-api-content-type`.

KoboldCpp native TTS uses `speech create --backend kc --llm-api-options <json>` and `POST /api/extra/tts`; provide `input` and optional voice, language, and generation fields. To use the XTTS-compatible `POST /tts_to_audio`, set `--llm-api-path /tts_to_audio` and provide `text` with optional `speaker_wav` and `language`. Both routes return WAV by default and accept `response_format:mp3`; Hermit validates the audio MIME type and saves the binary response to `--llm-output-file`. The XTTS route does not require the KoboldCpp password.

```powershell
Hermit.exe speech create --backend ollama --llm-api-options '{"model":"tts-model","input":"Hello","voice":"af_heart"}' --llm-output-file greeting.wav
Hermit.exe speech create --backend llama-cpp --llm-api-path /tts --llm-api-options '{"prompt":"Hello","response_format":"pcm16","seed":42}' --llm-output-file greeting.pcm
Hermit.exe speech create --backend llama-cpp --llm-api-path /audio/speech --llm-api-options '{"input":"Hello"}' --llm-output-file greeting.wav
```

Text Generation Web UI transcription is available through `speech transcribe --backend tg --llm-audio-file <audio-file>`. Hermit builds the multipart `file` part; `--llm-model` selects the Whisper model and defaults to `tiny`, while `--llm-api-options` can supply optional form fields such as `language`. The JSON response must contain string `text`.

```powershell
Hermit.exe speech transcribe --backend tg --llm-audio-file speech.wav --llm-api-options '{"language":"ja"}' --llm-api-key "api-token"
```

Ollama OpenAI-compatible audio transcription and translation are available through `speech transcribe|translate --backend ollama`. Hermit builds multipart `file` and `model` fields; use `--llm-api-options` for optional fields such as `language`, `prompt`, `response_format`, `temperature`, and `timestamp_granularities`. Translation also accepts `to_language`. With `stream:true`, either operation validates the SSE `transcript.text.delta` and `transcript.text.done` events and writes received chunks to standard output. Translation requires Ollama v0.40.12 or later.

vLLM audio transcription and translation are available through `speech transcribe|translate --backend vllm`. Hermit builds multipart `file` and `model` fields and accepts additional form fields through `--llm-api-options`. With transcription `stream:true`, the default JSON response format validates `transcription.chunk` choices/deltas, optional usage, and `[DONE]`; `response_format:diarized_json` validates transcript delta/segment/final events and `[DONE]`. Translation also supports `stream:true`, validates Chat Completions-style SSE chunks and `[DONE]`, and forwards original response bytes to standard output as they arrive. `stream_include_usage` and `stream_continuous_usage_stats` are passed as form fields. Model and audio dependency support varies by vLLM installation.

```powershell
Hermit.exe speech transcribe --backend vllm --llm-audio-file speech.wav --llm-model openai/whisper-large-v3-turbo --llm-api-options '{"stream":true}' --llm-api-key "api-token"
Hermit.exe speech translate --backend vllm --llm-audio-file speech.wav --llm-model openai/whisper-large-v3 --llm-api-options '{"language":"it","stream":true}' --llm-api-key "api-token"
```

```powershell
Hermit.exe speech transcribe --backend ollama --llm-audio-file speech.wav --llm-model gemma3n --llm-api-options '{"language":"ja","response_format":"verbose_json"}'
Hermit.exe speech translate --backend ollama --llm-audio-file speech.wav --llm-model gemma3n --llm-api-options '{"to_language":"ja","stream":true}'
```

OpenAI Responses API is available through `responses create --backend kc|lmstudio|llama-cpp|ollama`. A normal request returns a JSON object; `stream:true` writes incoming SSE bytes to standard output as they arrive. KoboldCpp uses `/v1/responses` on its default port 5001; set `--llm-api-path /responses` to select its documented alias. llama.cpp also supports `responses count-tokens --backend llama-cpp` for Responses input and `chat-completions count-tokens --backend llama-cpp` for Chat Completions messages. The latter uses `/v1/chat/completions/input_tokens`; set `--llm-api-path /chat/completions/input_tokens` to select the unversioned alias. Set `--llm-api-path /responses` or `/responses/input_tokens` to use its unversioned route aliases. llama.cpp converts Responses input to a Chat Completions request and does not provide server-side response retrieval. Ollama supports its stateless API (v0.13.3+) and rejects `previous_response_id` and `conversation` continuation fields.

LM Studio Responses requests can include function or Remote MCP tools in `tools`. Enable Remote MCP in LM Studio Developer settings before using it. Hermit returns the response JSON, including MCP call/result items, unchanged; callers execute function tools themselves.

Ollama also supports `responses compact --backend ollama`, which sends conversation input to `/v1/responses/compact` and returns a compaction item. Pass its opaque `encrypted_content` into a later Responses input; Hermit preserves this payload without interpreting it.

```powershell
Hermit.exe responses create --backend lmstudio --llm-api-options '{"model":"openai/gpt-oss-20b","input":"Hello"}'
Hermit.exe responses create --backend llama-cpp --llm-api-options '{"model":"local-model","input":"Hello","extra_params":{"min_p":0.05}}'
Hermit.exe responses create --backend kc --llm-api-options '{"model":"koboldcpp/model","input":"Hello"}'
Hermit.exe responses create --backend lmstudio --llm-api-options '{"model":"openai/gpt-oss-20b","input":"Hello","stream":true}'
Hermit.exe responses create --backend llama-cpp --llm-api-options '{"model":"local-model","input":"Hello","stream":true}'
Hermit.exe responses create --backend kc --llm-api-options '{"model":"koboldcpp/model","input":"Hello","stream":true}'
Hermit.exe responses compact --backend ollama --llm-api-options '{"model":"qwen3:8b","input":[{"type":"message","role":"user","content":"Hello"}]}'
Hermit.exe responses count-tokens --backend llama-cpp --llm-api-options '{"model":"local-model","input":"Hello"}'
Hermit.exe chat-completions count-tokens --backend llama-cpp --llm-api-options '{"model":"local-model","messages":[{"role":"user","content":"Hello"}]}'
```

Anthropic Messages is available through `messages create` for LM Studio, Text Generation Web UI, vLLM, llama.cpp, and Ollama. Default ports are 1234, 5000, 8000, 9931, and 11434 respectively. TG can omit `model` to use its loaded model; LM Studio, vLLM, llama.cpp, and Ollama require it. TG/LM Studio send `--llm-api-key` as `x-api-key`; vLLM, llama.cpp, and Ollama use Bearer authentication. TG JSON responses validate stop metadata, non-negative token usage, and text/thinking/tool-use content blocks. `stream:true` passes Anthropic SSE events through to standard output; TG additionally validates event envelopes, content block lifecycle, and the terminal event while preserving the original bytes. vLLM and llama.cpp token counting is available through `messages count-tokens`.

Other implemented LM Studio operations include native stateful chat and Jev System One. For native chat, `stream:true` writes named SSE events byte-for-byte to standard output and validates the event name against its JSON type, the `chat.start` to `chat.end` lifecycle, and the terminal result. An `error` event is forwarded before the command reports failure. Jev System One streaming remains raw passthrough.

```powershell
Hermit.exe lmstudio-chat create --backend lmstudio --llm-api-options '{"model":"ibm/granite-4-micro","input":"Hello","stream":true}'
Hermit.exe messages create --backend lmstudio --llm-api-options '{"model":"ibm/granite-4-micro","max_tokens":128,"messages":[{"role":"user","content":"Hello"}],"stream":true}'
Hermit.exe messages create --backend vllm --llm-api-key "api-token" --llm-api-options '{"model":"Qwen/Qwen3-8B","max_tokens":128,"messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe messages count-tokens --backend vllm --llm-api-key "api-token" --llm-api-options '{"model":"Qwen/Qwen3-8B","messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe messages count-tokens --backend llama-cpp --llm-api-key "api-token" --llm-api-options '{"model":"local-model","messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe systemone create --backend lmstudio --llm-api-options '{"model":"decision-model","state":"I was charged twice.","questions":{"angry":{"type":"noul","instructions":"Is the customer angry?"}}}'
```

llama.cpp Vertex AI prediction compatibility is available with `vertex-ai predict --backend llama-cpp --llm-api-options <json>`. It defaults to `/predict` on port 9931; the server must run with `AIP_MODE=PREDICTION`. Vertex `instances` requests specify `@requestFormat` per instance and return a validated `predictions` array. Direct chat requests return the OpenAI chat response. A single instance can stream SSE. Set `--llm-api-path` to match a custom server-side `AIP_PREDICT_ROUTE` and `--llm-port` to match `AIP_HTTP_PORT`.

`server collective-rpc --backend vllm` calls `POST /collective_rpc` and runs the selected method on every worker. Its JSON body requires `method` and accepts optional string-array `args`, string-valued `kwargs`, and a non-negative `timeout`. This development-only API can invoke arbitrary worker methods, is registered only in development mode, and is outside the API-key prefix protection. Use it only on a trusted administrative network.

`token-generation create --backend vllm` calls `POST /inference/v1/generate` with `token_ids` and `sampling_params`. `output_mode` supports `tokens`, `text`, and `derender`; derender accepts `parse_context` from an Anthropic Messages render operation to produce assistant messages for tool/reasoning parsers. With `stream:true`, Hermit validates SSE choice/token-ID chunks, output mode, usage, and `[DONE]` while preserving and forwarding the original bytes. Standard `vllm serve` requires `--enable-scale-out` (or `--tokens-only`). Text and derender output depend on the server tokenizer and parser configuration.

```powershell
Hermit.exe token-generation create --backend vllm --llm-api-options '{"token_ids":[151644,872,198],"sampling_params":{"max_tokens":32},"output_mode":"tokens","stream":true}' --llm-api-key "api-token"
```


vLLM batch chat sends multiple conversations in one request. Streaming and tools are not supported for this operation.

```powershell
Hermit.exe batch-chat create --backend vllm --llm-api-options '{"model":"Qwen/Qwen2.5-1.5B-Instruct","messages":[[{"role":"user","content":"Capital of France?"}],[{"role":"user","content":"Capital of Japan?"}] ]}'
```

Text Generation Web UI also supports moderation, health checks, current model information, model listing/loading/unloading, token counting, and tokenization. Token counting uses `/v1/internal/token-count` and sends `--llm-api-key` as a Bearer token when set. Admin routes prefer `--llm-admin-key` and fall back to `--llm-api-key`.

```powershell
Hermit.exe moderations create --backend tg --llm-api-options '{"input":"Example text to classify"}'
Hermit.exe health check --backend tg
Hermit.exe health check --backend ollama
Hermit.exe generation stop --backend tg
Hermit.exe logits get --backend tg --llm-api-options '{"prompt":"Hello","top_logits":10}'
Hermit.exe chat-prompt create --backend tg --llm-api-options '{"messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe models info --backend tg
Hermit.exe models list --backend tg --llm-admin-key "admin-token"
Hermit.exe models load --backend tg --llm-model-action-options '{"model_name":"ExampleModel","args":{"n_gpu_layers":8}}' --llm-admin-key "admin-token"
Hermit.exe models unload --backend tg --llm-admin-key "admin-token"
Hermit.exe loras list --backend tg --llm-admin-key "admin-token"
Hermit.exe loras load --backend tg --llm-model-action-options '{"lora_names":["style-a"]}' --llm-admin-key "admin-token"
Hermit.exe loras unload --backend tg --llm-admin-key "admin-token"
Hermit.exe Tokenize encode --backend tg --llm-prompt "Hello world"
Hermit.exe Tokenize decode --backend tg --llm-token-ids 123 456
```

Use `generation stop` to stop Text Generation Web UI generation. `logits get` retrieves the next-token logits, and `chat-prompt create` returns the formatted prompt for a chat request. Both commands take their request JSON through `--llm-api-options`.

The `loras list|load|unload` commands use Text Generation Web UI admin routes. Loading accepts a `lora_names` array; `--llm-admin-key` takes precedence and `--llm-api-key` is the fallback.

For an HTTP route without a dedicated command, use `backend-api request`. JSON or object responses are printed as received; binary responses are written to standard output. The generic path does not provide per-operation schema validation or streaming/WebSocket handling.

```powershell
Hermit.exe backend-api request --backend lmstudio --llm-api-method POST --llm-api-path /v1/responses --llm-api-options '{"model":"openai/gpt-oss-20b","input":"Hello"}'
Hermit.exe backend-api request --backend ollama --llm-api-method GET --llm-api-path "/debug/pprof/goroutine?debug=1"
Hermit.exe backend-api request --backend sb --llm-api-path /openapi.json
```

`backend-api request|stream|handshake|websocket` also supports Style-Bert-VITS2. It uses `--sb-host` and `--sb-port` as the default connection address, so the generic transport can reach the server's generated `/openapi.json`, documentation pages, and custom routes while the typed `generate --backend sb` operations remain available.

The Ollama server also registers Go runtime pprof handlers. The profile index and goroutine stack are available at `GET /debug/pprof/` and `/debug/pprof/goroutine?debug=1`; profile and trace responses are binary and are written to standard output.

Use `--llm-api-body-file` for raw or multipart bodies, `--llm-api-content-type` for Content-Type, and `--llm-api-headers` for additional headers. HTTP response bodies are limited to 128 MiB. See the [API coverage ledger](../../BACKEND_WEB_API_COVERAGE.md) for operation status.

Launching child processes through the `exec(...)` macro is disabled by default. Enable `--security-allow-process-exec` or set `security-allow-process-exec = true` in the INI file only when using trusted prompts and templates.

### Configuration file

Hermit reads `config.ini` by default. The file uses INI syntax. Command-line values take precedence over values in the configuration file. Relative paths are resolved from `--path-base`.

```ini
backend = tg
llm-host = localhost
llm-port = 5000
llm-prompt-file = prompt
llm-output-file = output
logging-console = false
```

You can configure everything on the command line instead:

```powershell
Hermit.exe generate --backend kc --llm-host localhost --llm-port 5000 --llm-prompt-file prompt
```

File paths are relative to `--path-base`. Use `/` as the path separator. Text-file extensions may be omitted; `.txt` is used by default. See [startup and configuration](../../SPECIFICATION.md) for path rules and exceptions.

## Backend setup and examples

Start the server, then run `generate` with its model and connection settings. Choose an example below; replace the port if you changed the server default.

| Backend | Server setup | Default port | Minimal example |
| --- | --- | ---: | --- |
| text-generation-webui (`tg`) | Enable API in startup settings | 5000 | `Hermit.exe generate --backend tg --llm-host localhost --llm-port 5000 --llm-prompt-file prompt` |
| KoboldCpp (`kc`) | Start as an API server | 5001 | `Hermit.exe generate --backend kc --llm-host localhost --llm-port 5001 --llm-prompt-file prompt` |
| LM Studio | Start Local Server and load a model | 1234 | `Hermit.exe generate --backend lmstudio --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt` |
| llama.cpp server | Start server with a loaded model | 9931 | `Hermit.exe generate --backend llama-cpp --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt` |
| vLLM | Start the OpenAI-compatible API server | 8000 | `Hermit.exe generate --backend vllm --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt` |
| Ollama | Start Ollama and pull a model | 11434 | `Hermit.exe generate --backend ollama --llm-model "llama3.2:latest" --llm-mode chat-completions --llm-prompt-file prompt` |
| Stable Diffusion WebUI (`sd`) | Enable API at startup | 7860 | `Hermit.exe generate --backend sd --sd-prompt "sky" --sd-output-file image.png` |
| Style-Bert-VITS2 (`sb`) | Start the API server | 5001 | `Hermit.exe generate --backend sb --sb-model-name "amitaro" --sb-speaker-id 0 --sb-language JP --sb-text "Hello" --sb-output-file speech.wav` |
| ComfyUI (`cu`) | Save an API workflow as JSON and start ComfyUI | 8188 | `Hermit.exe generate --backend cu --cu-prompt-file workflow.json --cu-output-directory output` |

For text generation, replace `--llm-prompt-file prompt` with `--llm-prompt "Your question"` to pass a prompt directly. If you use a file, create `prompt.txt` in the working directory. The sections below provide server commands and additional embedding and management examples.

### text-generation-webui (`tg`)

Enable the API in the text-generation-webui startup settings, then start the server:

```powershell
Hermit.exe generate --backend tg --llm-host localhost --llm-port 5000 --llm-prompt-file prompt --llm-output-file output
```

### KoboldCpp (`kc`)

Start KoboldCpp as an API server on the default port 5001, for example:

```bat
koboldcpp.exe --model models/model.gguf --usecuda --port 5001
```

Then run Hermit:

```powershell
Hermit.exe generate --backend kc --llm-host localhost --llm-port 5001 --llm-prompt-file prompt --llm-output-file output
```

KoboldCpp also exposes a typed music workflow: `music prepare --backend kc` returns a plan JSON from caption/lyrics/options; save it and pass it with `music generate --backend kc --llm-api-body-file <plan.json>` to save WAV by default or MP3 when requested. Inline plans can use `--llm-api-options`. `music transcribe --backend kc --llm-audio-file <file>` uploads an audio file and returns JSON `text` and ABC notation. Generic `backend-api request` remains available for other routes.

List available KoboldCpp TTS voices with `speech speakers --backend kc`. By default, it calls `GET /api/extra/speakers_list` and returns the JSON string array. Set `--llm-api-path /v1/audio/voices` or `/audio/voices` to select the OpenAI-compatible route; set `/speakers_list` or `/speakers` to select an XTTS-compatible route. The OpenAI-compatible response is `{"status":"ok","voices":[...]}`; the XTTS `/speakers` response is a JSON array of speaker objects. Each endpoint's JSON response is returned unchanged, and none requires the API password.

KoboldCpp OpenAI-compatible image generation is available through `images generate --backend kc`. It requires a non-empty `prompt`; `response_format` is limited to `b64_json`. KoboldCpp returns one image even when `n` requests more, so Hermit validates the base64 PNG and writes it to `--llm-output-file` (adding `.png` when no extension is supplied). This endpoint does not use the server password; the default port is 5001.

```powershell
Hermit.exe images generate --backend kc --llm-api-options '{"prompt":"A blue square","size":"512x512","n":1}' --llm-output-file image
```

KoboldCpp image edits use `images edit --backend kc`. Hermit uploads the primary image, optional additional `--llm-image-files`, and optional `--llm-image-mask-file` as multipart data, then validates and decodes the single PNG response to `--llm-output-file`. The operation does not use the server password; the default port is 5001.

```powershell
Hermit.exe images edit --backend kc --llm-image-file input.png --llm-image-files reference.jpg --llm-image-mask-file mask.png --llm-api-options '{"prompt":"Make it blue"}' --llm-output-file edited.png
```

KoboldCpp's A1111-compatible image interrogation is available through `images interrogate --backend kc`. It sends one image to `/sdapi/v1/interrogate`, accepts `clip` (default) or `deepdanbooru`, and prints the validated caption. The endpoint does not use the server password; the default port is 5001.

```powershell
Hermit.exe images interrogate --backend kc --llm-image-file input.png --llm-api-options '{"model":"clip"}'
```

Check KoboldCpp A1111-compatible image generation progress with `images progress --backend kc`. Optional JSON fields are `genkey` and boolean `skip_current_image`; the latter avoids transferring a large current-image preview. Hermit validates progress, ETA, state, and optional image/text fields before returning the response JSON.

```powershell
Hermit.exe images progress --backend kc --llm-api-options '{"genkey":"job-42","skip_current_image":true}'
```

List available upscalers with `images upscalers --backend kc`, then upscale one image with `images upscale --backend kc`. The upscale operation posts a documented A1111 Extras request, validates and decodes its PNG/JPEG/WebP response, and saves it with the matching extension. Batch processing is available with `images upscale-batch --backend kc`; it sends multiple files in one request and saves numbered outputs based on `--llm-output-file`. The endpoint does not require the server password; the default port is 5001.

```powershell
Hermit.exe images upscalers --backend kc
Hermit.exe images upscale-batch --backend kc --llm-image-file input.png --llm-image-files second.png third.jpg --llm-api-options '{"upscaler_1":"Lanczos","upscaling_resize":2}' --llm-output-file upscaled
Hermit.exe images upscale --backend kc --llm-image-file input.png --llm-api-options '{"upscaler_1":"Lanczos","upscaling_resize":2}' --llm-output-file upscaled
```

For image input, use a vision-capable KoboldCpp model and configuration, then set `--llm-mode chat-completions` and `--llm-image-file`.

KoboldCpp exposes its configured MCP tools through `POST /mcp`. Use the dedicated command for JSON-RPC `initialize`, `tools/list`, and `tools/call` requests. It validates the request ID and method-specific result shape while preserving the response JSON. Configure MCP servers with KoboldCpp's `--mcpfile`; when a password is enabled, pass it with `--llm-api-key`.

```powershell
Hermit.exe backend-api mcp --backend kc --llm-api-options '{"jsonrpc":"2.0","id":1,"method":"tools/list","params":{}}' --llm-api-key "<server-password>"
```

Set the dynamic-temperature range with `--kc-dynatemp-range`, for example `Hermit.exe generate --backend kc --kc-dynatemp-range 0.5`. The old underscore spelling is rejected.

### OpenAI-compatible local LLM servers

LM Studio, llama.cpp server, and vLLM use OpenAI-compatible `/v1/completions` and `/v1/chat/completions` endpoints. Their default ports are 1234, 9931, and 8000. Set the server's model ID with `--llm-model`; use `--llm-api-key` if authentication is required. Token counts use `usage.prompt_tokens` from the Completions API. LM Studio 0.3.6+ also supports the legacy REST v0 routes `/api/v0/completions` and `/api/v0/chat/completions`; select them with `--llm-completions-target` and `--llm-chat-completions-target`. Stream either route with `backend-api stream --backend lmstudio --llm-api-path <route> --llm-api-options <json>`. Hermit validates the OpenAI SSE choices and `[DONE]` terminator while preserving each chunk. Chat Completion streams also validate `tool_calls` and legacy `function_call` delta indexes, function names, and string argument fragments. Tool execution and applying tool results to conversation history remain the caller's responsibility.

```powershell
Hermit.exe generate --backend lmstudio --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt
Hermit.exe generate --backend llama-cpp --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt
Hermit.exe generate --backend vllm --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt --llm-api-key "token"
```

llama.cpp supports OpenAI-compatible `POST /v1/embeddings` and native `POST /embedding` and `/embeddings` through `embeddings create`. For multimodal models, pass an `input` array containing `content` parts (text, image, audio, or video) through `--llm-embedding-options`. Native `/embedding` accepts `content` and `embd_normalize`; `content` can use the native `prompt_string` / `multimodal_data` form. `/embeddings` returns llama.cpp token-pooling output. The model and projector must support the requested modalities.

```powershell
Hermit.exe embeddings create --backend lmstudio --llm-model "embedding-model" --llm-embedding-input "first text" "second text"
Hermit.exe embeddings create --backend llama-cpp --llm-model "embedding-model" --llm-prompt "text to embed"
Hermit.exe embeddings create --backend llama-cpp --llm-model "vision-model" --llm-embedding-options '{"input":[{"content":[{"type":"image_url","image_url":{"url":"data:image/png;base64,..."}},{"type":"text","text":"Describe this image"}]}]}'
Hermit.exe embeddings create --backend llama-cpp --llm-model "embedding-model" --llm-prompt "text to embed" --llm-embedding-target /embedding --llm-embedding-options '{"embd_normalize":2}'
Hermit.exe embeddings create --backend llama-cpp --llm-model "embedding-model" --llm-embedding-input "first" "second" --llm-embedding-target /embeddings
Hermit.exe embeddings create --backend vllm --llm-model "embedding-model" --llm-prompt "text to embed" --llm-api-key "token"
```

### Ollama (`ollama`)

Ollama uses `/api/generate` and `/api/chat` on port 11434 by default. Set the local model name and tag with `--llm-model`.

```powershell
Hermit.exe generate --backend ollama --llm-model "llama3.2:latest" --llm-mode chat-completions --llm-prompt-file prompt
Hermit.exe embeddings create --backend ollama --llm-model "embeddinggemma" --llm-embedding-input "first text" "second text" --llm-embedding-options '{"truncate":false,"dimensions":256}'
```

List models with `models list`.
For KoboldCpp KV cache state, use `admin-state check|save|load|clear --backend kc --llm-api-key <admin-password>`. Save/load take a slot number in `--llm-api-options '{"slot":0}'`. Saving overwrites that slot; clear frees every saved state.

For KoboldCpp Admin mode, `models admin-list --backend kc --llm-api-key <admin-password>` lists switchable config/model filenames from `/api/admin/list_options`, including in non-router mode. `models reload-config --backend kc --llm-model <filename>` switches to one of those names; `initial_model` and `unload_model` are also supported. The optional `--llm-model-action-options` accepts only `{"baseconfig":"..."}`. This operation changes the running model/config. In llama.cpp router mode, set `--llm-models-target /models?reload=1` to refresh configured model sources; Hermit validates the returned `data` array and string model IDs. Receive router model events (including download progress and completion) as SSE with `backend-api stream --backend llama-cpp --llm-api-method GET --llm-api-path /models/sse`; event JSON envelopes are validated while original bytes are preserved. The upstream event stream defines no reconnect ID. `rerank create --backend llama-cpp` supports the server Jina and TEI formats when reranking is enabled; select among `/reranking`, `/rerank`, `/v1/rerank`, and `/v1/reranking` with `--llm-api-path`. LM Studio uses `/api/v1/models`; llama.cpp and vLLM use `/v1/models`; Ollama native listing uses `/api/tags`; KoboldCpp typed speech transcription uses multipart `POST /api/extra/transcribe` through `speech transcribe --backend kc`, with WAV/MP3/FLAC input and optional language/prompt; `speech create --backend kc` calls native `POST /api/extra/tts` by default or XTTS `POST /tts_to_audio` with `--llm-api-path /tts_to_audio`, validates and saves WAV/MP3 audio; its typed embeddings use Ollama-compatible `/api/embed` by default, OpenAI-compatible `/v1/embeddings`, or native `/api/extra/embeddings` with one text input and optional boolean `truncate`; and Text Generation Web UI uses its admin route `/v1/internal/model/list`. KoboldCpp Ollama-compatible model routes are also available through `models list|show|running --backend kc` and `models ollama-version --backend kc`; native KoboldCpp `models version` remains unchanged. These commands validate the documented list/show envelopes and version field while preserving the original response JSON. Use `models openai-list --backend tg|lmstudio|ollama` and `models openai-show --backend tg|ollama --llm-model <model>` to query OpenAI-compatible model list and detail routes. TG detail responses validate the requested ID and `object`, `created`, and `owned_by`; Ollama model responses include `created` and `owned_by` metadata. When `--llm-api-key` is set, the request uses Bearer authentication. Override the `models list` route with `--llm-models-target`.

In llama.cpp router mode, `models download` starts a background model download from a JSON body in `--llm-model-action-options`; optional `sidecars` select projector or draft files. `models delete --llm-model <id>` deletes a cached model, and `--llm-model-action-options '{"sidecar":"mmproj"}'` deletes one sidecar instead. Deletion removes local cache files, so verify the selected model first. Both operations validate the documented `success: true` response and support Bearer authentication.

```powershell
Hermit.exe models admin-list --backend kc --llm-api-key "admin-password"
Hermit.exe admin-state check --backend kc --llm-api-key "admin-password"
Hermit.exe admin-state save --backend kc --llm-api-options '{"slot":0}' --llm-api-key "admin-password"
Hermit.exe admin-state load --backend kc --llm-api-options '{"slot":0}' --llm-api-key "admin-password"
Hermit.exe admin-state clear --backend kc --llm-api-key "admin-password"
Hermit.exe models reload-config --backend kc --llm-model "chat.kcpps" --llm-api-key "admin-password"
Hermit.exe models list --backend lmstudio
Hermit.exe models list --backend llama-cpp
Hermit.exe models list --backend vllm --llm-api-key "token"
Hermit.exe models list --backend ollama
Hermit.exe models list --backend tg --llm-admin-key "admin-token"
Hermit.exe models openai-list --backend tg --llm-api-key "api-token"
Hermit.exe models openai-show --backend tg --llm-model "loaded-model" --llm-api-key "api-token"
Hermit.exe models openai-list --backend lmstudio --llm-api-key "api-token"
Hermit.exe models openai-list --backend ollama
Hermit.exe models openai-show --backend ollama --llm-model "publisher/model"
```

Ollama model details, running models, and server version are available through `models show`, `models running`, and `models version`. Model lifecycle commands accept JSON objects through `--llm-model-action-options`.

```powershell
Hermit.exe models show --backend ollama --llm-model "gemma4" --llm-model-info-options '{"verbose":true}'
Hermit.exe models running --backend ollama
Hermit.exe models version --backend ollama
Hermit.exe models pull --backend ollama --llm-model-action-options '{"model":"llama3.2","stream":false}'
Hermit.exe models copy --backend ollama --llm-model-action-options '{"source":"llama3.2","destination":"llama3.2-backup"}'
Hermit.exe models delete --backend ollama --llm-model-action-options '{"model":"custom-assistant"}'
```

LM Studio native REST model load, unload, download, and download-job status are also available from `models`:

```powershell
Hermit.exe models load --backend lmstudio --llm-model-action-options '{"model":"openai/gpt-oss-20b","context_length":16384,"flash_attention":true}'
Hermit.exe models unload --backend lmstudio --llm-model-action-options '{"instance_id":"instance-id"}'
Hermit.exe models download --backend lmstudio --llm-model-action-options '{"model":"openai/gpt-oss-20b","quantization":"Q4_K_M"}'
Hermit.exe models download-status --backend lmstudio --llm-model-action-options '{"job_id":"job-id"}'
```

The llama.cpp and Text Generation Web UI tokenization APIs are available through `Tokenize encode` and `Tokenize decode`. llama.cpp uses `/tokenize` and `/detokenize`; override these paths with `--llm-tokenize-target` or `--llm-detokenize-target` for server variants with different routes.

```powershell
Hermit.exe Tokenize encode --backend llama-cpp --llm-prompt "Hello world" --llm-tokenize-options '{"with_pieces":true}'
Hermit.exe Tokenize decode --backend llama-cpp --llm-token-ids 123 456
Hermit.exe Tokenize encode --backend tg --llm-prompt "Hello world"
Hermit.exe Tokenize decode --backend tg --llm-token-ids 123 456
```

### AUTOMATIC1111 Stable Diffusion WebUI (`sd`)

`--sd-generation-options` adds arbitrary JSON fields to txt2img/img2img requests. Server-specific extension fields are supported; fields in this JSON object take precedence over existing settings with the same key. Set the image count with `--sd-batch-size` (default: 1). The old underscore spelling is rejected.

```powershell
Hermit.exe generate --backend sd --sd-generation-options '{"hr_prompt":"high detail","custom_extension_field":{"enabled":true}}'
Hermit.exe generate --backend sd --sd-host localhost --sd-port 7860 --sd-steps 30 --sd-prompt "sky" --sd-output-file "{{datetime}}.png"
```

#### Image generation and image operations

Pass extra txt2img / img2img fields with `--sd-generation-options`. Values in this JSON object override matching command options. Image operations take Base64 image data in the `--sd-api-options` JSON object.

```powershell
Hermit.exe sd-api progress
Hermit.exe sd-api interrogate --sd-api-options '{"image":"<base64>","model":"clip"}'
Hermit.exe sd-api extra-single-image --sd-api-options '{"image":"<base64>","upscaler_1":"R-ESRGAN 4x+","upscaling_resize":2}'
Hermit.exe sd-api png-info --sd-api-options '{"image":"<base64-png>"}'
```

`interrogate` accepts `clip` or `deepdanbooru`. Use `extra-batch-images` to process multiple images. Generation example:

```powershell
Hermit.exe generate --backend sd --sd-generation-options '{"hr_prompt":"high detail","custom_extension_field":{"enabled":true}}'
```

#### Settings, models, and extensions

`options` / `options-set` read and update WebUI settings. Commands such as `samplers`, `sd-models`, and `extensions` return lists provided by the server. The `refresh-*` commands reload the corresponding list. Embedding and hypernetwork creation or training require JSON fields supported by your WebUI version.

```powershell
Hermit.exe sd-api options
Hermit.exe sd-api options-set --sd-api-options '{"samples_save":false}'
Hermit.exe sd-api samplers
Hermit.exe sd-api sd-models
Hermit.exe sd-api extensions
Hermit.exe sd-api refresh-checkpoints
Hermit.exe sd-api create-embedding --sd-api-options '{"<server-specific fields>":"<value>"}'
```

#### Status and HTTP APIs

`memory` reports RAM / VRAM use; `scripts` and `script-info` return script information. `unload-checkpoint` and `reload-checkpoint` unload and reload the current checkpoint. `pending-tasks`, `internal-progress`, `quicksettings-hint`, `ping`, `profile-startup`, and `sysinfo` commands call A1111 UI internal APIs. Run `sd-api routes` to inspect routes available on the running server.

```powershell
Hermit.exe sd-api memory
Hermit.exe sd-api scripts
Hermit.exe sd-api unload-checkpoint
Hermit.exe sd-api reload-checkpoint
Hermit.exe sd-api routes
Hermit.exe sd-api request --sd-api-method GET --sd-api-path /internal/ping
Hermit.exe sd-api websocket --sd-api-path /queue/join --sd-api-ws-send '{"fn_index":0,"session_hash":"<session>"}' --sd-api-ws-receive-count 5
Hermit.exe sd-api gradio --sd-api-gradio-api-name /predict --sd-api-options '["prompt text"]'
Hermit.exe sd-api gradio-info --sd-api-gradio-path-prefix /webui --sd-api-options '{"serialize":false}'
Hermit.exe sd-api gradio-queue-status --sd-api-gradio-path-prefix /webui
Hermit.exe sd-api gradio-startup-events --sd-api-gradio-path-prefix /webui
# Returns whether this call triggered Gradio startup callbacks; it may trigger them.
Hermit.exe sd-api request --sd-api-method POST --sd-api-path /login --sd-api-body-file gradio-login-form.txt --sd-api-content-type application/x-www-form-urlencoded --sd-api-show-response-headers
Hermit.exe sd-api gradio --sd-api-gradio-api-name /predict --sd-api-options '["prompt"]' --sd-api-headers '{"Cookie":"access-token-unsecure=<cookie>"}'
Hermit.exe sd-api gradio-reset --sd-api-gradio-path-prefix /webui --sd-api-options '{"session_hash":"shared-session","fn_index":0}'
Hermit.exe sd-api gradio --sd-api-gradio-fn-index 0 --sd-api-options '["prompt text"]'
Hermit.exe sd-api gradio --sd-api-gradio-fn-index 1 --sd-api-options '[null]' --sd-api-gradio-files '{"0":"input.png"}'
Hermit.exe sd-api gradio --sd-api-gradio-fn-index 2 --sd-api-options '["prompt"]' --sd-api-gradio-output-dir output
```

`gradio-startup-events` calls GET `/startup-events` and returns `true` when this request starts the startup callbacks or `false` when they have already run. This route can trigger startup work. Cookie headers and reverse-proxy path prefixes are supported.

Generic `request` and `stream` accept a method, path, body, and headers. Pass JSON with `--sd-api-options`; raw / multipart data with `--sd-api-body-file` and `--sd-api-content-type`; and extra headers with `--sd-api-headers`. Text, JSON, and XML responses print as text; other responses write bytes to stdout. `stream` forwards received chunks as they arrive. `websocket` connects to any local path, sends JSON objects with `--sd-api-ws-send`, then receives the requested number of frames with `--sd-api-ws-receive-count`. Binary frames print as Base64 JSON envelopes. `request --sd-api-show-response-headers` prints response headers to stderr. Send a Gradio `/login` application/x-www-form-urlencoded body file with `request`, then pass a returned `Set-Cookie` pair through `--sd-api-headers '{"Cookie":"..."}'` to Gradio operations. Response headers may contain authentication cookies; enable their output only when needed and treat the output as secret. `gradio-info` retrieves the named and unnamed endpoint schemas from Gradio `/info`; `gradio-queue-status` returns queue size and estimated wait time; `gradio`, `gradio-info`, `gradio-queue-status`, and `gradio-reset` accept a Cookie header through `--sd-api-headers`; `gradio-reset` stops a function iterator using `session_hash` and `fn_index` from `--sd-api-options`. Set the same explicit session hash on the related `gradio` call with `--sd-api-gradio-session-hash`. `--sd-api-options '{"serialize":false}'` requests raw, unserialized schema details. Use `--sd-api-gradio-path-prefix` for a reverse-proxy mount path. `gradio` selects a `/config` dependency with either `--sd-api-gradio-fn-index` or `--sd-api-gradio-api-name`. The API name is matched against dependency `api_name`; specify exactly one selector. Pass a JSON input array in component input order with `--sd-api-options`. It uses the queued WebSocket protocol for Gradio 3.2+ when queueing is enabled, and `/api/predict/` HTTP otherwise. Map component input indexes to local paths with `--sd-api-gradio-files`: `file` / `uploadbutton` inputs use `/upload`, image inputs become data URIs, audio/video/model3d inputs use Gradio FileData, standard JSON serializers parse local JSON files, and Gallery inputs use a directory containing images and `captions.json`. Path arrays support multi-file inputs where the serializer accepts them. Set `--sd-api-gradio-output-dir` to save image, file, video, gallery, and standard JSON serializer outputs and replace those response values with saved paths; server-side files are fetched through `/file=`, and streamed FileData is read to completion through `/stream/{session_hash}/{run}/{component_id}`. Gallery output is stored as a directory with its images and `captions.json`. Optional session hash and reverse proxy path prefix are set with `--sd-api-gradio-session-hash` and `--sd-api-gradio-path-prefix`. For other inputs and custom serializers, pass the component-serialized JSON value directly through `--sd-api-options`. Hermit forwards it unchanged and returns unknown serializer outputs as JSON. It does not automatically convert custom files for `--sd-api-gradio-output-dir`. The `server-kill`, `server-restart`, and `server-stop` commands require `--api-server-stop` at WebUI startup.
`--sd-seed-resize-from-h/w` applies to both generation modes. Use `--sd-img2img-seed-resize-from-h/w` for img2img-specific values; a value of `-1` inherits the common setting.

### Style-Bert-VITS2 (`sb`)

Start the Style-Bert-VITS2 API server and configure its host and port:

```powershell
Hermit.exe generate --backend sb --sb-host localhost --sb-port 5001 --sb-model-name "amitaro" --sb-speaker-id 0 --sb-language JP --sb-text "Hello" --sb-output-file "{{datetime}}.wav"
Hermit.exe generate --backend sb --sb-audio-path "models/amitaro/output.wav" --sb-output-file retrieved.wav
```

Set `--sb-audio-path` to retrieve a server-side WAV through the default `GET /tools/get_audio?path=...` route instead of synthesizing speech. For older servers that use a capitalized route, select it with `--sb-audio-target /tools/GetAudio`.

For both synthesis and retrieval, Hermit checks for `Content-Type: audio/wav` and a RIFF/WAVE header before saving the response.

When the `/voice` endpoint should decode the `text` query using a specific character encoding, pass it with `--sb-encoding utf-8`. If omitted, Hermit does not send the `encoding` parameter.

The Style-Bert-VITS2 Editor API is reachable through `backend-api request --backend sb`. The editor defaults to port 8000, so pass `--llm-port 8000`, then select routes such as `/api/version`, `/api/synthesis`, and `/api/user_dict`. For JSON bodies, provide `--llm-api-options <json>` and `--llm-api-content-type application/json`.
Use `models editor-list --backend sb` to retrieve the Editor model list. It defaults to port 8000 and validates the documented `TTSModelInfo` response schema. Set `--llm-host` and `--llm-port` to change the connection target.
Use `editor version --backend sb` to retrieve the Editor version. It fixes the request to GET `/api/version` and validates the JSON string response through the shared API pipeline. The default port is 8000.
Run Editor G2P with `editor g2p --backend sb --llm-prompt <text>`, or normalize text with `editor normalize --backend sb --llm-prompt <text>`. When `--llm-prompt` is empty, `--llm-prompt-file` supplies the input. The shared request pipeline sends JSON and validates the known response schema; the default port is 8000.
Use `editor synthesis --backend sb --llm-api-options <json> --sb-output-file <file>` for Editor speech synthesis. Provide an Editor `SynthesisRequest` JSON body; for multiple lines, use `editor multi-synthesis` with `{"lines":[...]}`. Both routes validate the request schema and WAV response before saving the audio file. The default port is 8000.
Manage the Editor user dictionary with `editor dictionary-list`, `editor dictionary-add`, `editor dictionary-update`, and `editor dictionary-delete` (each requires `--backend sb`). Add and update require JSON in `--llm-api-options` with `surface`, `pronunciation`, `accent_type`, and optional `priority`. Update and delete also require `--sb-editor-word-id <uuid>`. Responses validate UUIDs, status codes, and dictionary schemas. The default port is 8000.

Known response schemas are checked for `/api/version`, `/api/g2p`, `/api/normalize`, `/api/models_info`, and `/api/user_dict`. The dictionary is an object keyed by UUID with word records as values. Synthesis routes validate the WAV media type and RIFF/WAVE signature; user dictionary create/update/delete routes validate their status code and UUID response.
Known required fields and types are checked before sending JSON bodies to G2P/normalize, synthesis/multi-synthesis, and dictionary write routes.
Synthesis language accepts `JP`, `EN`, or `ZH`; dictionary priority is limited to `0` through `10`.
Dictionary UUID paths and mutation responses use canonical lowercase UUIDs.

Responses from the editor's `/api/version`, `/api/g2p`, `/api/normalize`, and `/api/models_info` routes are checked against their known schemas before output.

### ComfyUI (`cu`)

Start ComfyUI and save an API workflow as JSON. Pass it with `--cu-prompt-file`:

```powershell
Hermit.exe generate --backend cu --cu-host localhost --cu-port 8188 --cu-prompt-file workflow.json --cu-output-directory output
Hermit.exe generate --backend cu --cu-prompt-file workflow.json --cu-upload-images source=images/source.png mask=images/mask.png
```

Generated files are saved to `--cu-output-directory`. `--cu-preserve-subdirectories` retains server-side subdirectories. The `comfy` command provides queue, workflow, model, image, user-data, and event operations. Pass query fields with `--cu-api-options`.

#### Queue and jobs

Use `queue` and `history` to inspect workflows. `interrupt` and `free` control execution; `jobs`, `job`, and `job-cancel` inspect or cancel jobs. Pass filters through `--cu-api-options`.

```powershell
Hermit.exe comfy queue
Hermit.exe comfy history --cu-api-options '{"max_items":100,"offset":0}'
Hermit.exe comfy interrupt --cu-api-options '{"prompt_id":"prompt-id"}'
Hermit.exe comfy jobs --cu-api-options '{"status":"pending,in_progress","limit":50}'
Hermit.exe comfy job --cu-prompt-id "job-uuid"
Hermit.exe comfy job-cancel --cu-prompt-id "job-uuid"
```

#### Workflows and nodes

`object-info` returns node schemas; `workflow-templates` lists templates, and `template-file` saves a template JSON file. `default-workflow`, `prompt-status`, `i18n`, and `web-ui` return the default workflow, queue status, translations, and UI.

```powershell
Hermit.exe comfy object-info --cu-node-class "KSampler"
Hermit.exe comfy workflow-templates
Hermit.exe comfy template-file --cu-template-path "ExampleNode/example_workflows/sample.json" > sample.json
Hermit.exe comfy default-workflow
Hermit.exe comfy prompt-status
```

#### Models and images

`models`, `models-folder`, `embeddings`, `extensions`, `features`, and `system-stats` return server information. Upload images or masks with `--cu-upload-file`; pass extra multipart fields with `--cu-api-options`. Use shell redirection to save binary output from `view` or `userdata-get`.

```powershell
Hermit.exe comfy models
Hermit.exe comfy models-folder --cu-model-folder checkpoints
Hermit.exe comfy system-stats
Hermit.exe comfy upload-image --cu-upload-file images/input.png --cu-api-options '{"type":"input","subfolder":"references"}'
Hermit.exe comfy asset-upload --cu-upload-file renders/image.png --cu-api-options '{"name":"image","tags":["output"],"user_metadata":{"workflow":"demo"}}'
Hermit.exe comfy asset-list --cu-api-options '{"tags_all":["output"],"limit":50,"sort":"created_at","order":"desc"}'
Hermit.exe comfy asset-upload --cu-api-options '{"hash":"blake3:<existing-64-hex-hash>","tags":["output"]}'
Hermit.exe comfy view --cu-api-options '{"filename":"image.png","type":"output","subfolder":""}' > image.png
Hermit.exe comfy view-metadata --cu-metadata-folder checkpoints --cu-api-options '{"filename":"model.safetensors"}'
```

`asset-list` queries the optional Asset API by tags, name, and cursor/offset pagination. The Assets API requires ComfyUI to start with `--enable-assets`. `asset-upload` uses the same API. Replace the hash placeholder with a known content hash to create an asset reference without a local file. Include exactly one destination tag (`input`, `models`, or `output`); `models` also requires `model_type:<folder>`. Each call creates an asset reference, so inspect the response before retrying.

#### Users and userdata

`users` returns user information; `user-create` creates a user from `username`. `userdata-list` / `userdata-list-v2` list files. `userdata-get`, `put`, `move`, and `delete` manage them. Remote paths are relative slash-separated paths; traversal is rejected. Set `--cu-user-id` when required by a multi-user server.

```powershell
Hermit.exe comfy users
Hermit.exe comfy user-create --cu-api-options '{"username":"Example User"}'
Hermit.exe comfy userdata-list-v2 --cu-api-options '{"path":"settings"}'
Hermit.exe comfy userdata-get --cu-userdata-path settings/config.json --cu-user-id example_user_id > config.json
Hermit.exe comfy userdata-put --cu-userdata-path settings/config.json --cu-upload-file config.json --cu-api-options '{"overwrite":true}'
```

`comfy events` prints WebSocket text frames as JSON and binary frames as Base64 JSON. The default `--cu-event-count 0` keeps receiving events until interrupted.

```powershell
Hermit.exe comfy events --cu-client-id "hermit-client" --cu-event-count 20
```
## Prompts, iterations, and macros

In `tg` and `kc` modes, Hermit reads `--llm-prompt-file prompt` by default and sends the expanded text. A value passed through `--llm-prompt` takes precedence. Results are appended to `--llm-output-file output`.

Wrap expressions in `{{...}}`. For example, include the last 1024 tokens of prior output in a prompt file:

```text
Previous content:
{{tail(file("output"), 1024)}}
```

Token-count functions such as `head` and `tail` use the token-count API of `tg` or `kc`.

Use dates and iteration numbers in output paths:

```powershell
Hermit.exe generate --backend tg --iteration-count 3 --llm-output-file "chapter-{{N}}-{{datetime}}"
```

Pass multiple values to `--iteration-phases` to process phases in each iteration. Or set `--llm-paragraphs-file` to read phases from a paragraph list. The current, previous, and next phase are available as `{{phase}}`, `{{prev_phase}}`, and `{{next_phase}}`.

Enable `--llm-code-block-extract` to save named code blocks from generated Markdown to separate files. A code block named `stdout` is written to standard output instead.

See the [specification](../../SPECIFICATION.md) for expression syntax, variables, functions, and file-processing constraints.

## Server process control

`server start` launches a server process asynchronously and waits until the configured host and port accept connections:

```powershell
Hermit.exe server start --process-executable koboldcpp.exe --process-arguments "--model models/model.gguf --port 5000" --process-port 5000
```

`server stop` terminates processes matching an executable name or full path. Process enumeration and termination are implemented on Windows.

```powershell
Hermit.exe server stop --process-executable koboldcpp.exe
```

## Documentation

- [Development plan](../../DEVELOPMENT_PLAN.md): requirement progress, execution order, and held items
- [Specification](../../SPECIFICATION.md): implemented CLI options, defaults, macro syntax, file handling, and dependencies
- [Backend Web API coverage ledger](../../BACKEND_WEB_API_COVERAGE.md): API inventory and implementation/test status
- [Issue tracker](../../ISSUES.md): known issues, priorities, status, and next actions
- [Build and test instructions](../../../.agents/skills/hermit-build-test/SKILL.md)

## License

This project is distributed under the [MIT License](../../../LICENSE).
