<h1><img src="../../../assets/branding/hermit-mark.svg" alt="" width="44"> Hermit</h1>

Language: [日本語](../../../README.md) | English

![Hermit workflow: prompt through connected AI backends to generated outputs](../../../assets/branding/hermit-workflow-hero.png)

Hermit is a C++20 command-line tool for local or remote generative AI servers. It supports text, image, audio, and video generation, ComfyUI workflows, and repeated prompt runs.

## Get started

Install Hermit and the backend you want to use, then start its API server. For example, to generate text with Ollama:

```powershell
Hermit.exe generate --backend ollama --model llama3.2 --prompt "Write a short introduction." --output-file answer.txt
```

Ollama native `/api/generate` sampling values are also available. These provider-specific options apply only to the native route.

```powershell
Hermit.exe generate --backend ollama --model llama3.2 --prompt "Write a short introduction." --ollama-num-ctx 8192 --ollama-num-gpu -1 --top-k 40 --min-p 0.05
```

KoboldCpp also provides Ollama-compatible `/api/chat` and `/api/generate` routes. Pass the native request JSON to use them. `health check --backend koboldcpp` probes the public `/ping` route available since v1.97; the default port is 5001.

`generate --backend koboldcpp --koboldcpp-logprobs` asks the backend to retain token log probabilities, while stdout and the output file contain only generated text. Retrieve the probability data separately as JSON with `generation logprobs --backend koboldcpp`. In multiuser mode, pass `--request-json '{"genkey":"..."}'` to select a specific generation.

```powershell
Hermit.exe native-chat create --backend koboldcpp --request-json '{"model":"model-name","messages":[{"role":"user","content":"Hello"}]}' --api-key "<server-password>"
```

When a command requires a model, use one available to the server. Default ports are listed below; use the server's configured port if it differs.

`--backend-port` accepts ASCII decimal values from 1 through 65535 in CLI and INI configuration. Service names, zero, and out-of-range or malformed values are rejected. If omitted, Hermit uses the selected command/backend default. INI parsing trims surrounding whitespace before validating the value.

For llama.cpp resumable streams, `--llama-cpp-conversation-id` addresses the same server-side session for resume and cancel. Treat this ID as a secret capability. When untrusted users share a server, configure server-side authentication and isolate sessions per user. Hermit does not add client-side restrictions that change the upstream ID semantics.

| Backend | Use | Default port |
| --- | --- | ---: |
| Ollama (`ollama`) | Text generation, supported audio and web operations | 11434 |
| LM Studio (`lm-studio`) | Text generation through the OpenAI-compatible API | 1234 |
| llama.cpp (`llama-cpp`) | OpenAI-compatible text and multimodal operations | 9931 |
| vLLM (`vllm`) | OpenAI-compatible API and vLLM-Omni features | 8000 |
| Text Generation Web UI (`text-generation-webui`) | Text generation and supported API operations | 5000 |
| KoboldCpp (`koboldcpp`) | Text generation and supported API operations | 5001 |
| AUTOMATIC1111 (`stable-diffusion-webui`) | Image generation and WebUI operations | 7860 |
| Style-Bert-VITS2 (`style-bert-vits2`) | Speech synthesis | 5001 |
| ComfyUI (`comfyui`) | Workflow execution and output retrieval | 8188 |

Hermit does not support every API exposed by each backend. See the [backend API coverage ledger](../../BACKEND_WEB_API_COVERAGE.md) for operation status and limitations.

## Common tasks

| Use | Command |
| --- | --- |
| Generate text | `generate` |
| Generate an image | `generate --backend stable-diffusion-webui` |
| Synthesize speech | `generate --backend style-bert-vits2` |
| Transcribe speech in real time | `speech realtime-transcribe --backend llama-cpp` |
| Run a ComfyUI workflow | `generate --backend comfyui` |
| Send a raw backend API request | `backend-api request` |
| Create embeddings | `embeddings create --backend vllm --model <model> --embedding-input "text"` |
| Detokenize token IDs | `tokenize decode --backend llama-cpp --token-ids 101 102` |

To retrieve an existing server-side WAV from Style-Bert-VITS2, pass `--style-bert-vits2-audio-path <server-path>` to `generate --backend style-bert-vits2`. The value is a path on the connected server; Hermit saves the retrieved WAV to `--style-bert-vits2-output-file`. An empty value uses normal speech synthesis.

Generated or retrieved WAV data is saved to `--style-bert-vits2-output-file`, which defaults to `{{datetime}}.wav`. Relative paths are macro-expanded, then resolved against `--path-base`; parent directories are created. Hermit does not append an extension to an explicit output path.

`--style-bert-vits2-assist-text` supplies conditioning text that can influence the synthesized voice and emotion. It is sent only when non-empty, and its default weight is 1. The upstream GUI slider is 0–1, but the HTTP API accepts an unconstrained float and Hermit preserves it. Unlike the main speech text, the assist text does not use file fallback or `{{...}}` macro expansion.

`--style-bert-vits2-style` selects a style name registered by the model. When omitted, Hermit leaves the option out and the upstream API uses its `Neutral` default. The selected model must contain the style name. `--style-bert-vits2-reference-audio-path` is a readable audio-file path on the connected server and is sent as an HTTP query value. The audio file is not uploaded, and Hermit does not resolve it against local `--path-base`. When set, the server uses `pyannote.audio` and a speaker-embedding model to infer the style vector. The API still validates the style name; specify or omit a name that exists in the model (usually `Neutral`). `--style-bert-vits2-style-weight` applies to either vector as `mean + (vector - mean) * weight`. It defaults to 1; the API imposes no range constraint and Hermit does not clamp it.

`--style-bert-vits2-language` accepts `JP`, `EN`, or `ZH`; CLI and INI parsing reject other values before sending a request. When omitted, Hermit leaves the query unset so the server uses its `config.yml` language. The selected model must support the chosen language.

`--style-bert-vits2-auto-split` is enabled by default. It synthesizes each non-empty input line separately and inserts silence between lines according to `--style-bert-vits2-split-interval` (0.5 seconds by default). Disable it to synthesize the full text in one inference call.

`--style-bert-vits2-split-interval` accepts finite, nonnegative seconds (0 inserts no silence). The upstream API sets no upper bound. Its current implementation inserts a zero-sample count based on 44.1 kHz, so the actual silence duration may differ for models with another output sample rate.

`--style-bert-vits2-length` defaults to `1` and is sent as the `/voice` `length` query parameter. The upstream passes it to inference as `length_scale` to adjust synthesized duration. The API declares no numeric range, so Hermit does not clamp it.

For a ComfyUI TLS endpoint, prefix `--comfyui-host` with `https://` for both generation and `comfyui` commands. The scheme does not infer the port: the default remains 8188, so set `--comfyui-port` explicitly when the HTTPS endpoint uses another port (for example 443). WebSocket actions use WSS with the same setting. On `comfyui` commands, `--comfyui-user-id` sends a valid value in the `comfy-user` header on HTTP actions and WebSocket handshakes.

For `/v1/embeddings`, Text Generation Web UI and vLLM accept non-negative integer token IDs through `--embedding-token-ids '[[11,12],[21,22,23]]'`; a single input can be written as `'[11,12]'`. Empty arrays and negative IDs are rejected, and token IDs cannot be combined with `--prompt` or `--embedding-input`. vLLM also requires `--model`.
Text Generation Web UI's `--text-generation-webui-max-tokens-per-second` is accepted only with completions streaming. Its default sampler priority matches the upstream preset. For Stable Diffusion WebUI, specifying a sampler index suppresses the default sampler name; explicitly specifying both selectors is rejected.
For normal TextGen generation, `--max-tokens` must be at least 1 and `--text-generation-webui-truncation-length` must exceed it. With auto-max enabled, truncation length must be at least 2. These rules preserve positive token budgets for both prompt and generated output; invalid combinations are rejected while parsing CLI or INI settings.
`tokenize decode` supports Text Generation Web UI, KoboldCpp, llama.cpp, and vLLM. Supply one or more non-negative integers with `--token-ids`.

Retrieve Text Generation Web UI billing usage with `usage show --backend text-generation-webui`. `--text-generation-webui-usage-start-date` and `--text-generation-webui-usage-end-date` are optional and may be supplied independently; each must be a real `YYYY-MM-DD` calendar date and maps to the usage API's `start_date` / `end_date` query. The currently pinned upstream handler ignores both queries and returns fixed zero usage.

For llama.cpp real-time transcription, `--model <id>` optionally selects a router model. If omitted, the server's selected model is used. A PCM16 mono file and sample rate are also required.

Start with the Ollama example above. Other backends use different `--backend` values and may require additional options. Run `Hermit.exe <command> --help` to see available settings.
The [specification](../../SPECIFICATION.md) documents option defaults and behavior; the [CLI option inventory](../../CLI_OPTION_INVENTORY.md) tracks registration and scope.

### Prompts and configuration

Pass text with `--prompt` or use `--prompt-file`. Save generated output with `--output-file`. Options can also be placed in `config.ini`; command-line values take precedence.

DRY sequence breakers for Text Generation Web UI and KoboldCpp accept multiple values, for example `--dry-sequence-breakers STOP END`. In INI, repeat the key once per value: `dry-sequence-breakers = STOP` followed by `dry-sequence-breakers = END`. Defaults and API wire formats differ by backend; see the [specification](../../SPECIFICATION.md).

Set both `--reasoning-prefix` and `--reasoning-suffix` to remove marked reasoning spans from generated output across the six text backends. If either value is empty, no spans are removed. Both settings are available in CLI and INI.

Enable `--code-block-extract` to save named fenced code blocks from responses to separate files across the six text backends. The original generated Markdown remains in normal output and chat history; a block named `stdout` is written to standard output. This option is disabled by default.

`--guidance-scale` defaults to `1.0` for Text Generation Web UI and `7.0` for Stable Diffusion WebUI; the backends send it under different request fields. Stable Diffusion img2img's `--stable-diffusion-webui-image-guidance-scale` is a separate setting. TextGen CFG availability depends on the loader and model.

For Style-Bert-VITS2, `--style-bert-vits2-model-name` takes precedence over `--style-bert-vits2-model-id`, and `--style-bert-vits2-speaker-name` takes precedence over `--style-bert-vits2-speaker-id`. If a name is empty, the corresponding ID is used; both IDs default to `0` and must be non-negative. These options are limited to `generate --backend style-bert-vits2`.

Style-Bert-VITS2 sampler options are `--style-bert-vits2-stochastic-duration-predictor-ratio` (default `0.2`), `--style-bert-vits2-noise` (default `0.6`), and `--style-bert-vits2-stochastic-duration-predictor-noise-scale` (default `0.8`). They set the Duration Predictor/SDP blend (0 uses DP only; 1 uses SDP only), noise applied to DP, and noise applied to SDP, respectively. The upstream API accepts unconstrained floats, which Hermit forwards without clamping. These options are generation-only and can also be set in INI using the option names as keys.

When `--style-bert-vits2-text` is non-empty, it is used directly; an empty value falls back to `--style-bert-vits2-text-file` (default `text`). Hermit adds `.txt` when the file has no extension and resolves relative paths against `--path-base`. It expands macros in the selected text before sending the `/voice` `text` query.

`--logging-level` sets the minimum severity (`trace`, `debug`, `info`, `warning`, `error`, or `fatal`; default `info`). `--logging-file` defaults to `log.txt`, adds `.txt` when no extension is present, resolves relative paths against `--path-base`, and creates parent directories. An empty value disables the file sink. `--logging-console` writes logs to stdout and currently suppresses text generation results from stdout; use `--output-file` to save the generated result.

`--min-completion-tokens` (default `256`) and `--max-completion-iterations` (default `5`) control the client-side continuation loop in completions mode across the six text backends. Each iteration sends one completion generation request. Hermit checks the token threshold between requests, while the maximum can stop generation earlier. Explicit values must be non-negative; zero sends no completion generation request (the token-count preflight still runs). These options are rejected in chat-completions mode.

```ini
backend = ollama
model = llama3.2
prompt-file = prompt.txt
output-file = answer.txt
```

Hermit also supports repeated generation and `{{...}}` expressions in prompts. Macro expressions can read files and use date/time or random values. The `exec(...)` process macro is disabled by default. See the [macro specification](../../SPECIFICATION.md#マクロ言語).

### Raw API requests

Use `backend-api request` for supported backends when there is no typed command for an endpoint. HTTP streaming and WebSockets are also available. Generic transport does not provide endpoint-specific schema validation or workflow support. See the [API coverage ledger](../../BACKEND_WEB_API_COVERAGE.md).

To resume a vLLM `speech duplex` session, provide `--vllm-omni-duplex-session-id`, the latest `--vllm-omni-duplex-resume-token`, and `--vllm-omni-duplex-last-server-event-seq`, the last sequence fully received before disconnect. The server replays events whose `server_event_seq` is greater than that cursor. The cursor is a non-negative integer and can also be set in INI.

`--vllm-omni-duplex-response-count` sets how many `response.done` events Hermit counts before sending `session.close`. It defaults to 1 and accepts a positive integer. Every terminal `response.done` event counts regardless of its status; Hermit acknowledges the event before closing the session. This is a client-side termination setting, not a server request field.

## Build and development

Windows x64 is the current development and validation target. Build and test with `./build.ps1`. The Linux/macOS bootstrap remains in the source tree, but environment setup and runtime verification are indefinitely deferred.

```powershell
./build.ps1 build
./build.ps1 test
```

See [build and test instructions](../../TESTING.md) for the active toolchain and deferred platform scope. Dependencies and licenses are listed in [DEPENDENCIES.md](../../DEPENDENCIES.md). Linux/macOS build and runtime verification is indefinitely deferred and is not claimed as supported.

## Documentation

- [Specification](../../SPECIFICATION.md): CLI, configuration, macros, and file handling
- [Backend API coverage ledger](../../BACKEND_WEB_API_COVERAGE.md): supported and unsupported upstream operations
- [CLI option inventory](../../CLI_OPTION_INVENTORY.md): option registration, scope, and consumers
- [Build and test instructions](../../TESTING.md): toolchain and test commands
- [Issue tracker](../../ISSUES.md): known issues and next actions
- [Documentation guide](../../README.md): document roles and sources of truth

## License

This project is licensed under the [MIT License](../../../LICENSE).
Third-party dependency notices are listed in [THIRD_PARTY_NOTICES.md](../../../THIRD_PARTY_NOTICES.md).

Stable Diffusion WebUI inpainting options follow the API/processing defaults (fill=0, full-resolution=true, padding=0), which differ from some UI defaults.
