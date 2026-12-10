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

```powershell
Hermit.exe native-chat create --backend koboldcpp --request-json '{"model":"model-name","messages":[{"role":"user","content":"Hello"}]}' --api-key "<server-password>"
```

When a command requires a model, use one available to the server. Default ports are listed below; use the server's configured port if it differs.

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

For a ComfyUI TLS endpoint, prefix `--comfyui-host` with `https://` for both generation and `comfyui` commands, and set the port with `--comfyui-port`. WebSocket actions use WSS with the same setting. On `comfyui` commands, `--comfyui-user-id` sends a valid value in the `comfy-user` header on HTTP actions and WebSocket handshakes.

For `/v1/embeddings`, Text Generation Web UI and vLLM accept non-negative integer token IDs through `--embedding-token-ids '[[11,12],[21,22,23]]'`; a single input can be written as `'[11,12]'`. Empty arrays and negative IDs are rejected, and token IDs cannot be combined with `--prompt` or `--embedding-input`. vLLM also requires `--model`.
`tokenize decode` supports Text Generation Web UI, KoboldCpp, llama.cpp, and vLLM. Supply one or more non-negative integers with `--token-ids`.

For llama.cpp real-time transcription, `--model <id>` optionally selects a router model. If omitted, the server's selected model is used. A PCM16 mono file and sample rate are also required.

Start with the Ollama example above. Other backends use different `--backend` values and may require additional options. Run `Hermit.exe <command> --help` to see available settings.
The [specification](../../SPECIFICATION.md) documents option defaults and behavior; the [CLI option inventory](../../CLI_OPTION_INVENTORY.md) tracks registration and scope.

### Prompts and configuration

Pass text with `--prompt` or use `--prompt-file`. Save generated output with `--output-file`. Options can also be placed in `config.ini`; command-line values take precedence.

```ini
backend = ollama
model = llama3.2
prompt-file = prompt.txt
output-file = answer.txt
```

Hermit also supports repeated generation, phases, and `{{...}}` expressions in prompts. Macro expressions can read files and use date/time or random values. The `exec(...)` process macro is disabled by default. See the [macro specification](../../SPECIFICATION.md#マクロ言語).

### Raw API requests

Use `backend-api request` for supported backends when there is no typed command for an endpoint. HTTP streaming and WebSockets are also available. Generic transport does not provide endpoint-specific schema validation or workflow support. See the [API coverage ledger](../../BACKEND_WEB_API_COVERAGE.md).

## Build and development

Use `./build.ps1` on Windows and `bash ./bootstrap-posix-toolchain.sh` on Debian/Ubuntu or macOS.

```powershell
./build.ps1 build
./build.ps1 test
```

See [build and test instructions](../../TESTING.md) for toolchain setup, tests, and platform requirements. Dependencies and licenses are listed in [DEPENDENCIES.md](../../DEPENDENCIES.md). The Linux/macOS build and runtime matrix has not been verified.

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
