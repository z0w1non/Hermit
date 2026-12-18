<h1><img src="../../../assets/branding/hermit-mark.svg" alt="" width="44"> Hermit</h1>

Language: [日本語](../../../README.md) | English

![Hermit workflow: prompt through connected AI backends to generated outputs](../../../assets/branding/hermit-workflow-hero-v2.png)

Hermit is a C++20 command-line tool for using local or remote generative AI servers. One CLI connects to multiple backends for text, image, and speech generation, plus supported API operations.

Windows x64 is the only platform currently verified for build and execution. See the specification's [supported-environment section](../../SPECIFICATION.md#対応環境) for the status of other platforms.

## Build from source

On Windows x64, run this from the repository root in PowerShell:

```powershell
.\build.ps1 build
```

The launcher prepares the project-local toolchain and creates `build-network\hermit.exe`. See [dependencies](../../DEPENDENCIES.md) for toolchain details. If the executable is not on `PATH`, invoke it from that output location.

## Get started

Prepare a Hermit executable (build it from source above if needed) and the backend you want to use, then start its API server. To generate text with Ollama:

```powershell
hermit.exe generate --backend ollama --model llama3.2 --prompt "Write a short introduction."
```

Save the result to a file with `--output-file`:

```powershell
hermit.exe generate --backend ollama --model llama3.2 --prompt "Write a short introduction." --output-file answer.txt
```

For longer prompts, use `--prompt-file`. Frequently used settings can go in `config.ini`; values provided on the command line take precedence. In repeated generation, use `{{iteration}}` in a prompt to refer to its one-based iteration number. Macro expansion is enabled by default; disable it with `--macros-enabled false` or `macros-enabled = false` in the INI file.

```ini
backend = ollama
model = llama3.2
prompt-file = prompt.txt
output-file = answer.txt
```

## Backends and tasks

Hermit supports backends including Ollama, LM Studio, llama.cpp, vLLM, Text Generation Web UI, KoboldCpp, AUTOMATIC1111, Style-Bert-VITS2, and ComfyUI. See the [specification](../../SPECIFICATION.md) for available operations and backend-specific conditions.

```powershell
# Image generation
hermit.exe generate --backend stable-diffusion-webui --stable-diffusion-webui-prompt "A landscape at sunset"

# Speech synthesis
hermit.exe generate --backend style-bert-vits2 --style-bert-vits2-text "Hello"

# ComfyUI API-format workflow file
hermit.exe generate --backend comfyui --comfyui-prompt-file workflow.json

# Show command help
hermit.exe generate --help
```

Run `hermit.exe <command> --help` to see connection settings and options. Backends do not all provide the same features or options. See the [specification](../../SPECIFICATION.md) for details about the shared CLI and backend-specific settings.

## Documentation

- [Getting started](../../TUTORIAL.md): connect to Ollama, generate text, and try prompt files, repeated runs, and INI settings
- [Specification](../../SPECIFICATION.md): complete CLI and product usage reference
- [C++ library](../../CPP_LIBRARY.md): embedding Hermit with Boost.DLL
- [Documentation map (Japanese)](../../README.md): document roles and sources of truth

## License

Hermit is distributed under the [MIT License](../../../LICENSE). See [third-party notices](../../../THIRD_PARTY_NOTICES.md) for dependency licenses and notices.
