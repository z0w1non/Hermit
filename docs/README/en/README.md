<h1><img src="../../../assets/branding/hermit-mark.svg" alt="" width="44"> Hermit</h1>

Language: [日本語](../../../README.md) | English

![Hermit workflow: prompt through connected AI backends to generated outputs](../../../assets/branding/hermit-workflow-hero.png)

Hermit is a C++20 command-line tool for using local or remote generative AI servers. One CLI connects to multiple backends for text, image, and speech generation, plus supported API operations.

## Get started

Install Hermit and the backend you want to use, then start its API server. To generate text with Ollama:

```powershell
Hermit.exe generate --backend ollama --model llama3.2 --prompt "Write a short introduction."
```

Save the result to a file with `--output-file`:

```powershell
Hermit.exe generate --backend ollama --model llama3.2 --prompt "Write a short introduction." --output-file answer.txt
```

For longer prompts, use `--prompt-file`. Frequently used settings can go in `config.ini`; values provided on the command line take precedence. In repeated generation, use `{{iteration}}` in a prompt to refer to its one-based iteration number.

```ini
backend = ollama
model = llama3.2
prompt-file = prompt.txt
output-file = answer.txt
```

## Backends and tasks

Hermit supports backends including Ollama, LM Studio, llama.cpp, vLLM, Text Generation Web UI, KoboldCpp, AUTOMATIC1111, Style-Bert-VITS2, and ComfyUI. See the [backend API coverage ledger](../../BACKEND_WEB_API_COVERAGE.md) for available operations and backend-specific conditions.

```powershell
# Image generation
Hermit.exe generate --backend stable-diffusion-webui

# Speech synthesis
Hermit.exe generate --backend style-bert-vits2

# ComfyUI workflow
Hermit.exe generate --backend comfyui

# Show command help
Hermit.exe generate --help
```

Run `Hermit.exe <command> --help` to see connection settings and options. Backends do not all provide the same features or options. See the [specification](../../SPECIFICATION.md) for details about the shared CLI and backend-specific settings.

## Build and development

Windows x64 is the current development and validation target. Build and test with the project launcher:

```powershell
./build.ps1 build
./build.ps1 test
```

Linux/macOS environment setup and runtime validation are indefinitely deferred. See [build and test instructions](../../TESTING.md) for details.

## Documentation

- [Getting started](../../TUTORIAL.md): connect to Ollama, generate text, and try prompt files, repeated runs, and INI settings
- [Specification](../../SPECIFICATION.md): complete CLI and product usage reference
- [Backend API coverage](../../BACKEND_WEB_API_COVERAGE.md): operations and support status by backend
- [CLI option inventory](../../CLI_OPTION_INVENTORY.md): option registration and scope
- [Documentation guide](../../README.md): document roles and sources of truth

## License

Hermit is distributed under the [MIT License](../../../LICENSE). See [third-party notices](../../../THIRD_PARTY_NOTICES.md) for dependency licenses and notices.
