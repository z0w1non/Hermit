# CLI option inventory

`Hermit/cli/command_line_options.cpp` の登録宣言を整理した long option 台帳です。336件のうち335件は通常 long option、残る1件は `--help` です。直接の C++ Config member binding は276件です。登録 group、default expression、直接のC++ `Config` member binding と scope gate はsourceに基づいて記録します（例:公開backend `koboldcpp` の内部memberは `cfg.kc`）。binding欄の `notifier:` はoption notifierが更新する値、`consumer:` は `variables_map` などから後段が読む値です。INI parser は同じ scoped option description を `parse_config_file` に渡すため、INI key はlong option名と同じです。台帳の機械的な確認は、source と台帳の option 名集合の一致、source 宣言と台帳双方での重複名を Windows では `./build.ps1 check-cli-option-inventory`、POSIX では `bash ./bootstrap-posix-toolchain.sh check-cli-option-inventory` で検証します。launcher が選択するプロジェクトの CMake を使い、`make` や `cmake` を直接呼びません。group・default・binding・scope の意味的な照合は ISS-038 の監査対象です。

要求と移行方針は [`CLI_DESIGN.md`](CLI_DESIGN.md)、課題と残る監査は [`ISSUES.md`](ISSUES.md) の ISS-038 を参照してください。

| 現行 option | 登録 group | 宣言 default expression | 設定 binding / notifier / consumer | source registration gate |
| --- | --- | --- | --- | --- |
| `--help` | 一般設定 | `—` | `consumer: help parser` | `unconditional` |
| `--backend` | 一般設定 | `""` | `consumer: backend dispatcher (variables_map)` | `unconditional` |
| `--path-base` | 一般設定 | `"."` | `cfg.base_path` | `unconditional` |
| `--logging-level` | 一般設定 | `"info"` | `notifier: log_level_notifier` | `unconditional` |
| `--logging-file` | 一般設定 | `"log"` | `cfg.log_file` | `unconditional` |
| `--config` | 一般設定 | `"config.ini"` | `cfg.config_file` | `unconditional` |
| `--logging-console` | 一般設定 | `false` | `cfg.verbose` | `unconditional` |
| `--security-allow-process-exec` | 一般設定 | `false` | `cfg.allow_process_exec` | `unconditional` |
| `--iteration-count` | 一般設定 | `1` | `cfg.number_iterations` | `unconditional` |
| `--variable` | 一般設定 | `—` | `notifier: cfg.user_defined_variables` | `unconditional` |
| `--iteration-phases` | 一般設定 | `std::vector<std::string>{ "" }` | `notifier: cfg.phases` | `unconditional` |
| `--random-seed` | 一般設定 | `-1` | `cfg.seed` | `unconditional` |
| `--presence-penalty` | Shared text generation penalty | omitted | TG/KoboldCpp request `presence_penalty`; Ollama native `options.presence_penalty`; OpenAI-compatible create request field | text `generate`, OpenAI-compatible completion/chat create, Ollama native chat/generate create |
| `--max-tokens` | Text generation request values | `—` | `notifier: cfg.text_generation.max_tokens` | `all_options || (text_backend && (command == "generate" || ((command == "completions" || command == "chat-completions") && action == "create"))) || (command == "responses" && action == "create" && (backend == "koboldcpp" || backend == "lm-studio" || backend == "llama-cpp" || backend == "ollama")) || (text_backend && command == "messages" && action == "create") || (command == "native-chat" && action == "create" && (backend == "lm-studio" || backend == "ollama")) || (command == "native-generate" && action == "create" && backend == "ollama")` |
| `--stop-sequence` | Text generation request values | `—` | `notifier: TG/Kobold config for generate; consumer: command request builder (variables_map) otherwise` | `all_options || (text_backend && (command == "generate" || (command == "messages" && action == "create") || ((command == "completions" || command == "chat-completions") && action == "create"))) || (command == "native-chat" && action == "create" && backend == "ollama") || (command == "native-generate" && action == "create" && backend == "ollama")` |
| `--temperature` | Text generation request values | `—` | `notifier: cfg.text_generation.temperature` | `all_options || (text_backend && (command == "generate" || ((command == "completions" || command == "chat-completions") && action == "create"))) || (command == "responses" && action == "create" && (backend == "koboldcpp" || backend == "lm-studio" || backend == "llama-cpp" || backend == "ollama")) || (command == "native-chat" && action == "create" && (backend == "lm-studio" || backend == "ollama")) || (command == "native-generate" && action == "create" && backend == "ollama")` |
| `--top-p` | Text generation request values | `—` | `notifier: cfg.text_generation.top_p` | `all_options || (text_backend && (command == "generate" || ((command == "completions" || command == "chat-completions") && action == "create"))) || (command == "responses" && action == "create" && (backend == "koboldcpp" || backend == "lm-studio" || backend == "llama-cpp" || backend == "ollama")) || (command == "native-chat" && action == "create" && (backend == "lm-studio" || backend == "ollama")) || (command == "native-generate" && action == "create" && backend == "ollama")` |
| `--tail-free-sampling` | Shared text generation behavior | `1.0` | `notifier: cfg.tg.common.tfs or cfg.kc.common.tfs` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--top-a` | Shared text generation behavior | `backend == "text-generation-webui" ? 0.0 : 1.0` | `notifier: cfg.tg.common.top_a or cfg.kc.common.top_a` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--top-n-sigma` | Shared text generation behavior | `0.0` | `notifier: cfg.tg.common.top_n_sigma or cfg.kc.common.nsigma` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--repetition-penalty` | Shared text generation behavior | `1.0` | `notifier: cfg.tg.common.repetition_penalty or cfg.kc.common.rep_pen` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--seed` | Generation seed | — | `notifier: cfg.text_generation.seed`; `generate` maps to `cfg.tg.common.seed` / `cfg.kc.common.sampler_seed` / `cfg.stable_diffusion.common.seed` | `all_options || (command == "generate" && (text_backend || backend == "stable-diffusion-webui")) || (text_backend && (command == "completions" || command == "chat-completions") && action == "create")` |
| `--smoothing-factor` | Shared text generation behavior | `0.0` | `notifier: cfg.tg.common.smoothing_factor or cfg.kc.common.smoothing_factor` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--xtc-threshold` | Shared text generation behavior | `0.1` | `notifier: cfg.tg.common.xtc_threshold or cfg.kc.common.xtc_threshold` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--xtc-probability` | Shared text generation behavior | `0.0` | `notifier: cfg.tg.common.xtc_probability or cfg.kc.common.xtc_probability` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--dry-multiplier` | Shared text generation behavior | `0.0` | `notifier: cfg.tg.common.dry_multiplier or cfg.kc.common.dry_multiplier` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--dry-allowed-length` | Shared text generation behavior | `2` | `notifier: cfg.tg.common.dry_allowed_length or cfg.kc.common.dry_allowed_length` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--dry-base` | Shared text generation behavior | `1.75` | `notifier: cfg.tg.common.dry_base or cfg.kc.common.dry_base` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--dry-sequence-breakers` | Shared text generation behavior | Text Generation Web UI: `default_dry_sequence_breakers`; KoboldCpp: empty | `notifier: cfg.tg.common.dry_sequence_breakers as JSON-array string or cfg.kc.common.dry_sequence_breakers as string array` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--mirostat-tau` | Shared text generation behavior | `backend == "text-generation-webui" ? 5.0 : 0.0` | `notifier: cfg.tg.common.mirostat_tau or cfg.kc.common.mirostat_tau` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--mirostat-eta` | Shared text generation behavior | `backend == "text-generation-webui" ? 0.1 : 0.0` | `notifier: cfg.tg.common.mirostat_eta or cfg.kc.common.mirostat_eta` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--mirostat-mode` | Shared text generation behavior | `0` | `notifier: cfg.tg.common.mirostat_mode or cfg.kc.common.mirostat` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--top-k` | Shared text generation behavior | `0` | `notifier: cfg.tg.common.top_k or cfg.kc.common.top_k` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--min-p` | Shared text generation behavior | `0.0` | `notifier: cfg.tg.common.min_p or cfg.kc.common.min_p` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--typical-p` | Shared text generation behavior | `1.0` | `notifier: cfg.tg.common.typical_p or cfg.kc.common.typical` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--ban-end-of-sequence-token` | Text generation behavior | `—` | `notifier: cfg.tg.common.ban_eos_token or cfg.kc.common.use_default_badwordsids` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--repetition-penalty-range` | Text generation behavior | `—` | `notifier: cfg.tg.common.repetition_penalty_range or cfg.kc.common.rep_pen_range` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--backend-host` | バックエンド接続 | `"localhost"` | `cfg.backend_connection.host` | `all_options || (api_backend && !backend.empty())` |
| `--backend-port` | バックエンド接続 | `"5000"` | `cfg.backend_connection.port` | `all_options || (api_backend && !backend.empty())` |
| `--api-key` | Backend API authentication | `""` | `cfg.backend_connection.api_key` | `api_key_command` |
| `--png-file` | PNG | `—` | `cfg.png.png_file` | `all_options || command == "png"` |
| `--executable` | Server process | `""` | `cfg.proc.server_executable_file` | `all_options || (command == "server" && action in {"start", "stop"})` |
| `--arguments` | Server startup readiness | `—` | `cfg.proc.server_arguments` | `all_options || (command == "server" && action == "start")` |
| `--ready-host` | Server startup readiness | `"localhost"` | `cfg.proc.server_host` | `all_options || (command == "server" && action == "start")` |
| `--ready-port` | Server startup readiness | `"5000"` | `cfg.proc.server_port` | `all_options || (command == "server" && action == "start")` |
| `--ready-retry-count` | Server startup readiness | `60` | `cfg.proc.server_max_retries` | `all_options || (command == "server" && action == "start")` |
| `--ready-retry-delay-ms` | Server startup readiness | `1000` | `cfg.proc.server_wait_ms` | `all_options || (command == "server" && action == "start")` |
| `--network-connect-timeout` | ネットワーク | `10` | `cfg.timeout_connect` | `all_options || (api_backend && !backend.empty()); process_command && backend.empty()` |
| `--network-request-timeout` | ネットワーク | `0` | `cfg.timeout_request` | `all_options || (api_backend && !backend.empty()); process_command && backend.empty()` |
| `--http-path` | HTTP route override | `"/"` | `cfg.llm.api_path` | `http_path_command; all_options` |
| `--http-method` | HTTP method override | `"GET"` | `cfg.llm.api_method` | `(command == "backend-api" && (action == "request" || action == "stream"))                     || (command == "server" && action == "ping" && backend == "vllm"); all_options` |
| `--request-json` | JSON request body | `""` | `cfg.llm.api_options` | `request_json_command (includes cohere-chat vllm create/stream, speech stream vllm session config, audio generate vllm, vLLM images generate/segment/edit, and vLLM videos create/create-sync); all_options` |
| `--output-file` | Generated output file | `"output"` | `cfg.llm.output_file` | `llm_output_file_command (includes vllm images generate/edit, speech create/batch/stream, audio generate, and videos create-sync/content); all_options` |
| `--prompt` | Prompt text | `""` | `notifier: cfg.llm.prompt` | `generation_input; command == "speech" && action == "stream" && backend == "vllm"; command == "embeddings" && action == "create" && embedding_backend; command == "tokenize" && action == "encode"                     && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"); all_options; command == "editor" && (action == "g2p" || action == "normalize")` |
| `--prompt-file` | Prompt file | `"prompt"` | `cfg.llm.prompt_file` | `generation_input; command == "speech" && action == "stream" && backend == "vllm"; all_options; command == "editor" && (action == "g2p" || action == "normalize")` |
| `--chat-file` | Text generation input | `""` | `cfg.llm.chat_file` | `generation_input; all_options` |
| `--generation-prefix` | Text generation input | `""` | `notifier: cfg.llm.generation_prefix` | `generation_input; all_options` |
| `--generation-suffix` | Text generation input | `""` | `notifier: cfg.llm.generation_suffix` | `generation_input; all_options` |
| `--paragraphs-file` | Text generation input | `""` | `cfg.llm.paragraphs_file` | `generation_input; all_options` |
| `--input-image` | Image task input | `""` | `cfg.llm.image_file` | `generation_input || image_operation (includes vLLM images segment/edit); all_options` |
| `--input-images` | Image edit input | `—` | `notifier: cfg.llm.image_files` | `command == "images" && action == "edit" && (backend == "koboldcpp" || backend == "vllm"); all_options` |
| `--input-mask` | Image edit input | `""` | `cfg.llm.image_mask_file` | `command == "images" && action == "edit" && (backend == "koboldcpp" || backend == "vllm"); all_options` |
| `--input-audio` | Audio task input | `""` | `cfg.llm.audio_file` | `audio_generation || (command == "speech" && (action == "transcribe" || action == "translate" || action == "realtime-transcribe")) || (command == "voices" && action == "upload" && backend == "vllm"); all_options` |
| `--video-id` | vLLM-Omni video ID | `""` | `cfg.vllm_omni_video.video_id` | `command == "videos" && (action == "show" || action == "content" || action == "delete") && backend == "vllm"; all_options` |
| `--video-variant` | vLLM-Omni video content variant | `"video"` | `cfg.vllm_omni_video.content_variant` | `command == "videos" && action == "content" && backend == "vllm"; all_options` |
| `--video-upload` | vLLM-Omni video file upload | `—` | `notifier: cfg.vllm_omni_video.upload_files` | `command == "videos" && (action == "create" || action == "create-sync") && backend == "vllm"; all_options` |
| `--voice-name` | vLLM-Omni voice registry name | `""` | `cfg.vllm_omni_voice.name` | `(command == "voices" && backend == "vllm" && (action == "upload" || action == "delete")); all_options` |
| `--consent-record-id` | vLLM-Omni voice upload | `""` | `cfg.vllm_omni_voice.consent_record_id` | `command == "voices" && backend == "vllm" && action == "upload"; all_options` |
| `--voice-reference-text` | vLLM-Omni voice upload | `""` | `cfg.vllm_omni_voice.reference_text` | `command == "voices" && backend == "vllm" && action == "upload"; all_options` |
| `--voice-description` | vLLM-Omni voice upload | `""` | `cfg.vllm_omni_voice.description` | `command == "voices" && backend == "vllm" && action == "upload"; all_options` |
| `--replace-voice` | vLLM-Omni voice upload | `false` | `cfg.vllm_omni_voice.replace_existing` | `command == "voices" && backend == "vllm" && action == "upload"; all_options` |
| `--input-video` | Video task input | `""` | `cfg.llm.video_file` | `video_generation; all_options` |
| `--llama-cpp-slot-id` | llama.cpp slot cache selection | `-1` | `cfg.llama_cpp.slot_id` | `backend == "llama-cpp" && command == "slot-cache"; all_options` |
| `--llama-cpp-slot-cache-file` | llama.cpp slot cache file | `""` | `cfg.llama_cpp.slot_cache_file` | `backend == "llama-cpp" && command == "slot-cache" && (action == "save" || action == "restore"); all_options` |
| `--llama-cpp-fail-on-no-slot` | llama.cpp slot availability | `false` | `cfg.llama_cpp.fail_on_no_slot` | `backend == "llama-cpp" && command == "server" && action == "slots"; all_options` |
| `--llama-cpp-conversation-id` | llama.cpp stream session | `""` | `cfg.llama_cpp.conversation_id` | `backend == "llama-cpp" && command == "stream-session" && (action == "resume" || action == "cancel"); all_options` |
| `--llama-cpp-stream-offset` | llama.cpp stream resume | `0` | `cfg.llama_cpp.stream_offset` | `backend == "llama-cpp" && command == "stream-session" && action == "resume"; all_options` |
| `--llama-cpp-realtime-sample-rate` | llama.cpp realtime audio | `0` | `cfg.llama_cpp.realtime_sample_rate` | `backend == "llama-cpp" && command == "speech" && action == "realtime-transcribe"; all_options` |
| `--tokenize-target` | tokenize | `—` | `cfg.llm.tokenize_target` | `command == "tokenize" && action == "encode"                     && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"); all_options` |
| `--tokenize-json` | tokenize | `""` | `cfg.llm.tokenize_options` | `command == "tokenize" && action == "encode"                     && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"); all_options` |
| `--detokenize-target` | Detokenize | `—` | `cfg.llm.detokenize_target` | `command == "tokenize" && action == "decode"                     && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"); all_options` |
| `--token-ids` | Detokenize | `—` | `notifier: cfg.llm.token_ids` | `command == "tokenize" && action == "decode"                     && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"); all_options` |
| `--websocket-send` | Backend WebSocket | `—` | `notifier: cfg.llm.api_websocket_messages` | `command == "backend-api" && action == "websocket"; all_options` |
| `--websocket-send-binary-file` | Backend WebSocket | `—` | notifier appends values to `cfg.llm.api_websocket_binary_files` | `command == "backend-api" && action == "websocket"; all_options` |
| `--websocket-receive-count` | Backend WebSocket | `1` | `cfg.llm.api_websocket_receive_count` | `command == "backend-api" && action == "websocket"; all_options` |
| `--embedding-target` | Embeddings | `—` | `cfg.llm.embedding_target` | `command == "embeddings" && action == "create" && embedding_backend; all_options` |
| `--embedding-input` | Embeddings | `—` | `notifier: cfg.llm.embedding_inputs` | `command == "embeddings" && action == "create" && embedding_backend; all_options` |
| `--embedding-options` | Embeddings | `""` | `cfg.llm.embedding_options` | `command == "embeddings" && action == "create" && embedding_backend; all_options` |
| `--embedding-token-ids` | Text Generation Web UI token embeddings | `""` | `cfg.llm.embedding_token_ids` | `command == "embeddings" && action == "create" && backend == "text-generation-webui"; all_options` |
| `--koboldcpp-json-to-grammar` | Grammar conversion | `""` | `cfg.kc.json_to_grammar_options` | `all_options; command == "grammar" && backend == "koboldcpp"` |
| `--text-generation-webui-admin-key` | Text Generation Web UI administration | `""` | `cfg.tg.admin_api_key` | `all_options; backend == "text-generation-webui" && ((command == "models" && (action == "load" || action == "unload"))                 || (command == "loras" && (action == "load" || action == "unload")))` |
| `--request-body-file` | Raw request body file | `""` | `cfg.llm.api_body_file` | `raw_request_body_command; all_options` |
| `--ollama-blob-digest` | Ollama blobs | `""` | `cfg.ollama.blob_digest` | `backend == "ollama" && command == "blobs" && (action == "exists" || action == "create"); all_options` |
| `--ollama-account-encoded-key` | Ollama account | `""` | `cfg.ollama.account_encoded_key` | `backend == "ollama" && command == "account" && action == "disconnect"; all_options` |
| `--model` | Model selection | `""` | `cfg.llm.model` | `all_options || model_option_command (includes cohere-chat create/stream, speech stream vllm, audio generate vllm, and vLLM images generate/segment)` |
| `--koboldcpp-config-filename` | KoboldCpp configuration reload | `""` | `cfg.kc.config_filename` | `command == "models" && action == "reload-config" && backend == "koboldcpp"; all_options` |
| `--http-headers` | HTTP request headers | `""` | `cfg.http_headers` | `http_headers_command (supported LLM HTTP/WebSocket handshake and realtime speech, Stable Diffusion API/Gradio, and ComfyUI request/WebSocket/asset-export operations); all_options` |
| `--completions-target` | Generation endpoint targets | `—` | `cfg.llm.completions_target` | `generation_input; all_options` |
| `--token-count-target` | Generation endpoint targets | `—` | `cfg.llm.token_count_target` | `generation_input; all_options` |
| `--chat-completions-target` | Generation endpoint targets | `—` | `cfg.llm.chat_completions_target` | `generation_input; all_options` |
| `--models-target` | Model list endpoint | `—` | `cfg.llm.models_target` | `command == "models" && action == "list"                     && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"                         || backend == "llama-cpp" || backend == "vllm" || backend == "ollama"); all_options` |
| `--request-content-type` | Request content type | `""` | `cfg.llm.api_content_type` | `explicit_content_type_command; all_options` |
| `--ollama-usage-range` | Ollama cloud usage | `"7d"` | `cfg.ollama.usage_range` | `backend == "ollama" && command == "usage" && action == "show"; all_options` |
| `--ollama-usage-scope` | Ollama cloud usage | `"self"` | `cfg.ollama.usage_scope` | `backend == "ollama" && command == "usage" && action == "show"; all_options` |
| `--ollama-usage-group-by` | Ollama cloud usage | `""` | `cfg.ollama.usage_group_by` | `backend == "ollama" && command == "usage" && action == "show"; all_options` |
| `--ollama-web-target` | Ollama web target | `"hosted"` | `cfg.ollama.web_target` | `backend == "ollama" && command == "web" && (action == "search" || action == "fetch"); all_options` |
| `--query` | Web search | `""` | `cfg.llm.web_query` | `command == "web" && action == "search" && backend in {ollama,koboldcpp}; all_options` |
| `--ollama-web-max-results` | Ollama web search | `5` | `cfg.ollama.web_max_results` | `backend == "ollama" && command == "web" && action == "search"; all_options` |
| `--ollama-web-url` | Ollama web fetch | `""` | `cfg.ollama.web_url` | `backend == "ollama" && command == "web" && action == "fetch"; all_options` |
| `--ollama-running-models-target` | Ollama running models | `—` | `cfg.ollama.running_models_target` | `backend == "ollama" && command == "models" && action == "running"; all_options` |
| `--ollama-model-info-target` | Ollama model info | `—` | `cfg.ollama.model_info_target` | `backend == "ollama" && command == "models" && action == "show"; all_options` |
| `--ollama-model-info-json` | Ollama model info | `""` | `cfg.ollama.model_info_options` | `backend == "ollama" && command == "models" && action == "show"; all_options` |
| `--ollama-model-action-target` | Ollama model action | `—` | `cfg.ollama.model_action_target` | `backend == "ollama" && command == "models" && (action == "create" || action == "copy" || action == "delete"                         || action == "pull" || action == "push"); all_options` |
| `--model-action-json` | Model action request | `""` | `cfg.llm.model_action_options` | `model_action_json_command; all_options` |
| `--vllm-server-pause-mode` | vLLM server | `"abort"` | `cfg.vllm.pause_mode` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-health-timeout-seconds` | vLLM generation readiness | `—` | `notifier: cfg.vllm.health_timeout_s` | `backend == "vllm" && command == "health" && action == "ready"; all_options` |
| `--vllm-server-checkpoint-mode` | vLLM server | `"wait"` | `cfg.vllm.checkpoint_mode` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-sleep-level` | vLLM server | `1` | `cfg.vllm.sleep_level` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-sleep-mode` | vLLM server | `"abort"` | `cfg.vllm.sleep_mode` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-sleep-reset-connector` | vLLM server | `true` | `cfg.vllm.sleep_reset_connector` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-reset-running-requests` | vLLM server | `false` | `cfg.vllm.reset_running_requests` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-reset-external-cache` | vLLM server | `false` | `cfg.vllm.reset_external_cache` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-profile-options` | vLLM server | `""` | `cfg.vllm.profile_options` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-elastic-ep-options` | vLLM server | `""` | `cfg.vllm.elastic_ep_options` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-weight-transfer-options` | vLLM server | `""` | `cfg.vllm.weight_transfer_options` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-collective-rpc-options` | vLLM server | `""` | `cfg.vllm.collective_rpc_options` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-weight-checker-options` | vLLM server | `""` | `cfg.vllm.weight_checker_options` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-wake-up-tags` | vLLM server | `—` | `notifier: cfg.vllm.wake_up_tags` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-abort-request-ids` | vLLM server | `—` | `notifier: cfg.vllm.abort_request_ids` | `backend == "vllm" && command == "server"; all_options` |
| `--vllm-server-world-size-include-data-parallelism` | vLLM server | `true` | `cfg.vllm.world_size_include_dp` | `backend == "vllm" && command == "server"; all_options` |
| `--min-completion-tokens` | Text generation behavior | `256` | `cfg.llm.min_completion_tokens` | `command == "generate" && text_backend; all_options` |
| `--max-completion-iterations` | Text generation behavior | `5` | `cfg.llm.max_completion_iterations` | `command == "generate" && text_backend; all_options` |
| `--reasoning-prefix` | Text generation behavior | `""` | `notifier: cfg.llm.reasoning_prefix` | `command == "generate" && text_backend; all_options` |
| `--reasoning-suffix` | Text generation behavior | `""` | `notifier: cfg.llm.reasoning_suffix` | `command == "generate" && text_backend; all_options` |
| `--code-block-extract` | Text generation behavior | `false` | `cfg.llm.code_block_extract` | `command == "generate" && text_backend; all_options` |
| `--generation-mode` | Text generation behavior | `"completions"` | `notifier: cfg.llm.mode` | `command == "generate" && text_backend; all_options` |
| `--text-generation-webui-best-of` | Text Generation Web UI (text-generation-webui) | `1` | `cfg.tg.completions.best_of` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-echo` | Text Generation Web UI (text-generation-webui) | `false` | `cfg.tg.completions.echo` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--frequency-penalty` | Text Generation Web UI, LM Studio, llama.cpp, vLLM, Ollama | omitted | TG/OpenAI-compatible `frequency_penalty`; Ollama `options.frequency_penalty` | text `generate`, OpenAI-compatible completion/chat create, Ollama native chat/generate create; excludes KoboldCpp because the field aliases `presence_penalty` |
| `--text-generation-webui-logprobs` | Text Generation Web UI (text-generation-webui) | `0.0` | `cfg.tg.completions.logprobs` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-response-count` | Text Generation Web UI (text-generation-webui) | `1` | `cfg.tg.completions.n` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-stream` | Text Generation Web UI (text-generation-webui) | `false` | `cfg.tg.common.stream` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-suffix` | Text Generation Web UI (text-generation-webui) | `""` | `cfg.tg.completions.suffix` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-dynamic-temperature-low` | Text Generation Web UI (text-generation-webui) | `0.75` | `cfg.tg.common.dynatemp_low` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-dynamic-temperature-high` | Text Generation Web UI (text-generation-webui) | `1.25` | `cfg.tg.common.dynatemp_high` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--dynamic-temperature-exponent` | Shared text generation behavior | `1.0` | `notifier: cfg.tg.common.dynatemp_exponent or cfg.kc.common.dynatemp_exponent` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--text-generation-webui-smoothing-curve` | Text Generation Web UI (text-generation-webui) | `1.0` | `cfg.tg.common.smoothing_curve` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-epsilon-cutoff` | Text Generation Web UI (text-generation-webui) | `0` | `cfg.tg.common.epsilon_cutoff` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-eta-cutoff` | Text Generation Web UI (text-generation-webui) | `0` | `cfg.tg.common.eta_cutoff` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-encoder-repetition-penalty` | Text Generation Web UI (text-generation-webui) | `1.0` | `cfg.tg.common.encoder_repetition_penalty` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-no-repeat-ngram-size` | Text Generation Web UI (text-generation-webui) | `0` | `cfg.tg.common.no_repeat_ngram_size` | `all_options || (command == "generate" && backend == "text-generation-webui")` |

| `--text-generation-webui-penalty-alpha` | Text Generation Web UI (text-generation-webui) | `0.9` | `cfg.tg.common.penalty_alpha` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--guidance-scale` | Shared classifier-free guidance | Text Generation Web UI `1.0`; Stable Diffusion WebUI `7.0` | `notifier: cfg.tg.common.guidance_scale` or `cfg.stable_diffusion.common.cfg_scale` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "stable-diffusion-webui"))` |
| `--text-generation-webui-prompt-lookup-token-count` | Text Generation Web UI (text-generation-webui) | `0` | `cfg.tg.common.prompt_lookup_num_tokens` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-max-tokens-per-second` | Text Generation Web UI (text-generation-webui) | `0` | `cfg.tg.common.max_tokens_second` (tokens/second cap) | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-sampling-enabled` | Text Generation Web UI (text-generation-webui) | `true` | `cfg.tg.common.do_sample` (sampling toggle) | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-dynamic-temperature` | Text Generation Web UI (text-generation-webui) | `false` | `cfg.tg.common.dynamic_temperature` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-temperature-last` | Text Generation Web UI (text-generation-webui) | `false` | `cfg.tg.common.temperature_last` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-auto-max-new-tokens` | Text Generation Web UI (text-generation-webui) | `false` | `cfg.tg.common.auto_max_new_tokens` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-add-bos-token` | Text Generation Web UI (text-generation-webui) | `true` | `cfg.tg.common.add_bos_token` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-skip-special-tokens` | Text Generation Web UI (text-generation-webui) | `true` | `cfg.tg.common.skip_special_tokens` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-static-cache` | Text Generation Web UI (text-generation-webui) | `false` | `cfg.tg.common.static_cache` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-truncation-length` | Text Generation Web UI (text-generation-webui) | `4096` | `cfg.tg.common.truncation_length` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-sampler-priority` | Text Generation Web UI (text-generation-webui) | `default_sampler_priority` | `cfg.tg.common.sampler_priority` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-custom-token-bans` | Text Generation Web UI (text-generation-webui) | `""` | `cfg.tg.common.custom_token_bans` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-negative-prompt` | Text Generation Web UI (text-generation-webui) | `""` | `cfg.tg.chat_completions.negative_prompt` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-grammar-string` | Text Generation Web UI (text-generation-webui) | `""` | `cfg.tg.common.grammar_string` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--koboldcpp-max-context-length` | KoboldCpp (koboldcpp) | `4096` | `cfg.kc.common.max_context_length` | `all_options || (command == "generate" && backend == "koboldcpp")` |

| `--koboldcpp-sampler-order` | KoboldCpp (koboldcpp) | `—` | `cfg.kc.common.sampler_order` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-dynamic-temperature-range` | KoboldCpp (koboldcpp) | `0.0` | `cfg.kc.common.dynatemp_range` | `all_options || (command == "generate" && backend == "koboldcpp")` |

| `--koboldcpp-genkey` | KoboldCpp (koboldcpp) | `""` | `cfg.kc.common.genkey` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-grammar` | KoboldCpp (koboldcpp) | `""` | `cfg.kc.common.grammar` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-grammar-retain-state` | KoboldCpp (koboldcpp) | `false` | `cfg.kc.common.grammar_retain_state` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-memory` | KoboldCpp (koboldcpp) | `""` | `cfg.kc.completions.memory` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-images` | KoboldCpp (koboldcpp) | `—` | `cfg.kc.chat_completions.images` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-trim-stop` | KoboldCpp (koboldcpp) | `true` | `cfg.kc.common.trim_stop` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-render-special` | KoboldCpp (koboldcpp) | `false` | `cfg.kc.common.render_special` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-bypass-eos` | KoboldCpp (koboldcpp) | `false` | `cfg.kc.common.bypass_eos` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-banned-tokens` | KoboldCpp (koboldcpp) | `—` | `notifier: cfg.kc.common.banned_tokens` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-dry-penalty-last-n` | KoboldCpp (koboldcpp) | `0` | `cfg.kc.common.dry_penalty_last_n` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-logprobs` | KoboldCpp (koboldcpp) | `false` | `cfg.kc.common.logprobs` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-replace-instruct-placeholders` | KoboldCpp (koboldcpp) | `false` | `cfg.kc.completions.replace_instruct_placeholders` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--stable-diffusion-webui-host` | Stable Diffusion connection | `"localhost"` | `cfg.stable_diffusion.host` | `all_options || command == "stable-diffusion-api" || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-port` | Stable Diffusion connection | `"7860"` | `cfg.stable_diffusion.port` | `all_options || command == "stable-diffusion-api" || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-api-options` | Stable Diffusion API JSON | `""` | `cfg.stable_diffusion.api_options` | `all_options || stable_diffusion_api_json_command` |
| `--stable-diffusion-api-method` | Stable Diffusion API method | `"GET"` | `cfg.stable_diffusion.api_method` | `all_options || stable_diffusion_api_method_command` |
| `--stable-diffusion-api-path` | Stable Diffusion API path | `"/openapi.json"` | `cfg.stable_diffusion.api_path` | `all_options || stable_diffusion_api_path_command` |
| `--stable-diffusion-api-body-file` | Stable Diffusion API request body | `""` | `cfg.stable_diffusion.api_body_file` | `all_options || stable_diffusion_api_body_command` |
| `--stable-diffusion-api-content-type` | Stable Diffusion API request body | `""` | `cfg.stable_diffusion.api_content_type` | `all_options || stable_diffusion_api_body_command` |
| `--stable-diffusion-api-show-response-headers` | Stable Diffusion API response headers | `false` | `cfg.stable_diffusion.api_show_response_headers` | `all_options || (stable_diffusion_api_command && action == "request")` |
| `--stable-diffusion-api-websocket-send` | Stable Diffusion API WebSocket | `—` | `notifier: cfg.stable_diffusion.api_websocket_messages` | `all_options || (stable_diffusion_api_command && action == "websocket")` |
| `--stable-diffusion-api-websocket-send-binary-file` | Stable Diffusion API WebSocket | `—` | notifier appends values to `cfg.stable_diffusion.api_websocket_binary_files` | `all_options || (stable_diffusion_api_command && action == "websocket")` |
| `--stable-diffusion-api-websocket-receive-count` | Stable Diffusion API WebSocket | `0` | `cfg.stable_diffusion.api_websocket_receive_count` | `all_options || (stable_diffusion_api_command && action == "websocket")` |
| `--stable-diffusion-api-gradio-function-index` | Gradio invocation | `-1` | `cfg.stable_diffusion.api_gradio_fn_index` | `all_options || (stable_diffusion_api_command && action == "gradio")` |
| `--stable-diffusion-api-gradio-api-name` | Gradio invocation | `""` | `cfg.stable_diffusion.api_gradio_api_name` | `all_options || (stable_diffusion_api_command && action == "gradio")` |
| `--stable-diffusion-api-gradio-files` | Gradio invocation | `""` | `cfg.stable_diffusion.api_gradio_files` | `all_options || (stable_diffusion_api_command && action == "gradio")` |
| `--stable-diffusion-api-gradio-output-dir` | Gradio invocation | `""` | `cfg.stable_diffusion.api_gradio_output_dir` | `all_options || (stable_diffusion_api_command && action == "gradio")` |
| `--stable-diffusion-api-gradio-session-hash` | Gradio invocation | `""` | `cfg.stable_diffusion.api_gradio_session_hash` | `all_options || (stable_diffusion_api_command && action == "gradio")` |
| `--stable-diffusion-api-gradio-path-prefix` | Gradio route | `""` | `cfg.stable_diffusion.api_gradio_path_prefix` | `all_options || stable_diffusion_api_gradio_command` |
| `--stable-diffusion-webui-generation-options` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.generation_options` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-prompt-file` | Stable Diffusion generation | `"prompt"` | `cfg.stable_diffusion.prompt_file` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-negative-prompt-file` | Stable Diffusion generation | `"negative_prompt"` | `cfg.stable_diffusion.negative_prompt_file` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-output-file` | Stable Diffusion generation | `"{{datetime}}.png"` | `cfg.stable_diffusion.output_file` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-prompt` | Stable Diffusion generation | `""` | `notifier: cfg.stable_diffusion.common.prompt` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-negative-prompt` | Stable Diffusion generation | `""` | `notifier: cfg.stable_diffusion.common.negative_prompt` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-styles` | Stable Diffusion generation | `—` | `cfg.stable_diffusion.common.styles` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-subseed` | Stable Diffusion generation | `-1` | `cfg.stable_diffusion.common.subseed` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-subseed-strength` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.common.subseed_strength` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-seed-resize-from-height` | Stable Diffusion generation | `-1` | `cfg.stable_diffusion.common.seed_resize_from_h` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-seed-resize-from-width` | Stable Diffusion generation | `-1` | `cfg.stable_diffusion.common.seed_resize_from_w` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-sampler-name` | Stable Diffusion generation | `"Euler a"` | `cfg.stable_diffusion.common.sampler_name` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-scheduler` | Stable Diffusion generation | `"Automatic"` | `cfg.stable_diffusion.common.scheduler` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-batch-size` | Stable Diffusion generation | `1` | `cfg.stable_diffusion.common.batch_size` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-iteration-count` | Stable Diffusion generation | `1` | `cfg.stable_diffusion.common.n_iter` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-steps` | Stable Diffusion generation | `30` | `cfg.stable_diffusion.common.steps` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-width` | Stable Diffusion generation | `1024` | `cfg.stable_diffusion.common.width` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-height` | Stable Diffusion generation | `1024` | `cfg.stable_diffusion.common.height` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-restore-faces` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.restore_faces` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-tiling` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.tiling` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-do-not-save-samples` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.do_not_save_samples` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-do-not-save-grid` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.do_not_save_grid` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-eta` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.common.eta` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-denoising-strength` | Stable Diffusion generation | `0.75` | `cfg.stable_diffusion.common.denoising_strength` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-negative-guidance-minimum-sigma` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.common.s_min_uncond` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-sigma-churn` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.common.s_churn` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-sigma-maximum` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.common.s_tmax` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-sigma-minimum` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.common.s_tmin` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-sigma-noise` | Stable Diffusion generation | `1` | `cfg.stable_diffusion.common.s_noise` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-override-settings` | Stable Diffusion generation | `—` | `notifier: cfg.stable_diffusion.common.override_settings` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-override-settings-restore-afterwards` | Stable Diffusion generation | `true` | `cfg.stable_diffusion.common.override_settings_restore_afterwards` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-refiner-checkpoint` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.refiner_checkpoint` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-refiner-switch-fraction` | Stable Diffusion generation | `0.8` | `cfg.stable_diffusion.common.refiner_switch_at` (step fraction) | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-disable-extra-networks` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.disable_extra_networks` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-comments` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.comments` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-force-task-id` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.force_task_id` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-sampler-index` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.sampler_index` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-script-name` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.script_name` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-script-args` | Stable Diffusion generation | `—` | `notifier: cfg.stable_diffusion.common.script_args` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-send-images` | Stable Diffusion generation | `true` | `cfg.stable_diffusion.common.send_images` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-save-images` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.save_images` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-adetailer-enable` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.ad_enable` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-adetailer-model` | Stable Diffusion generation | `"face_yolov8n.pt"` | `cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_model` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-adetailer-prompt` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_prompt` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-adetailer-negative-prompt` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_negative_prompt` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-infotext` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.infotext` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-mode` | Stable Diffusion generation | `"txt2img"` | `notifier: cfg.stable_diffusion.mode` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-txt2img-target` | Stable Diffusion generation | `"/sdapi/v1/txt2img"` | `cfg.stable_diffusion.txt2img.target` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-enable-high-resolution` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.txt2img.enable_hr` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-first-pass-image` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.txt2img.firstpass_image` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-first-phase-width` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.txt2img.firstphase_width` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-first-phase-height` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.txt2img.firstphase_height` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-high-resolution-scale` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.txt2img.hr_scale` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-high-resolution-upscaler` | Stable Diffusion generation | `"SwinIR_4x"` | `cfg.stable_diffusion.txt2img.hr_upscaler` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-high-resolution-second-pass-steps` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.txt2img.hr_second_pass_steps` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-high-resolution-resize-width` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.txt2img.hr_resize_x` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-high-resolution-resize-height` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.txt2img.hr_resize_y` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-high-resolution-checkpoint-name` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.txt2img.hr_checkpoint_name` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-img2img-target` | Stable Diffusion generation | `"/sdapi/v1/img2img"` | `cfg.stable_diffusion.img2img.target` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-initial-images` | Stable Diffusion generation | `—` | `cfg.stable_diffusion.img2img.init_images` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-img2img-seed-resize-from-height` | Stable Diffusion generation | `-1` | `cfg.stable_diffusion.img2img.seed_resize_from_h` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-img2img-seed-resize-from-width` | Stable Diffusion generation | `-1` | `cfg.stable_diffusion.img2img.seed_resize_from_w` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-resize-mode` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.img2img.resize_mode` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-image-guidance-scale` | Stable Diffusion generation | `1.0` | `cfg.stable_diffusion.img2img.image_cfg_scale` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-mask` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.img2img.mask` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-mask-blur-x` | Stable Diffusion generation | `4` | `cfg.stable_diffusion.img2img.mask_blur_x` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-mask-blur-y` | Stable Diffusion generation | `4` | `cfg.stable_diffusion.img2img.mask_blur_y` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-mask-blur` | Stable Diffusion generation | `4` | `cfg.stable_diffusion.img2img.mask_blur` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-mask-round` | Stable Diffusion generation | `true` | `cfg.stable_diffusion.img2img.mask_round` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-inpainting-fill` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.img2img.inpainting_fill` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-inpaint-full-resolution` | Stable Diffusion generation | `true` | `cfg.stable_diffusion.img2img.inpaint_full_res` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-inpaint-full-resolution-padding` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.img2img.inpaint_full_res_padding` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-inpainting-mask-invert` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.img2img.inpainting_mask_invert` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-initial-noise-multiplier` | Stable Diffusion generation | `1.0` | `cfg.stable_diffusion.img2img.initial_noise_multiplier` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-latent-mask` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.img2img.latent_mask` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-abg-remover-enable` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.abg_remover_enable` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--style-bert-vits2-host` | Style-Bert-VITS2 voice generation | `"localhost"` | `cfg.sb.host` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-port` | Style-Bert-VITS2 voice generation | `"5001"` | `cfg.sb.port` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-target` | Style-Bert-VITS2 voice generation | `"/voice"` | `cfg.sb.target` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-audio-target` | Style-Bert-VITS2 voice generation | `"/tools/get_audio"` | `cfg.sb.audio_target` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-audio-path` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.audio_path` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-text-file` | Style-Bert-VITS2 voice generation | `"text"` | `cfg.sb.text_file` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-text` | Style-Bert-VITS2 voice generation | `""` | `notifier: cfg.sb.text` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-encoding` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.encoding` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-model-name` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.model_name` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-model-id` | Style-Bert-VITS2 voice generation | `0` | `cfg.sb.model_id` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-speaker-name` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.speaker_name` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-speaker-id` | Style-Bert-VITS2 voice generation | `0` | `cfg.sb.speaker_id` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-stochastic-duration-predictor-ratio` | Style-Bert-VITS2 voice generation | `0.2` | `cfg.sb.sdp_ratio` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-noise` | Style-Bert-VITS2 voice generation | `0.6` | `cfg.sb.noise` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-stochastic-duration-predictor-noise-scale` | Style-Bert-VITS2 voice generation | `0.8` | `cfg.sb.noisew` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-length` | Style-Bert-VITS2 voice generation | `1` | `cfg.sb.length` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-language` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.language` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-auto-split` | Style-Bert-VITS2 voice generation | `true` | `cfg.sb.auto_split` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-split-interval` | Style-Bert-VITS2 voice generation | `0.5` | `cfg.sb.split_interval` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-assist-text` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.assist_text` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-assist-text-weight` | Style-Bert-VITS2 voice generation | `1` | `cfg.sb.assist_text_weight` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-style` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.style` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-style-weight` | Style-Bert-VITS2 voice generation | `1` | `cfg.sb.style_weight` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-reference-audio-path` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.reference_audio_path` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-output-file` | Style-Bert-VITS2 synthesis output | `"{{datetime}}.wav"` | `cfg.sb.output_file` | `all_options || (command == "generate" && backend == "style-bert-vits2")                 || (command == "editor" && (action == "synthesis" || action == "multi-synthesis"))` |
| `--style-bert-vits2-editor-word-id` | Style-Bert-VITS2 Editor dictionary | `""` | `cfg.sb.editor_word_id` | `all_options || (command == "editor" && (action == "dictionary-update" || action == "dictionary-delete"))` |
| `--comfyui-host` | ComfyUI connection | `"localhost"` | `cfg.cu.host` | `all_options || command == "comfyui" || (command == "generate" && backend == "comfyui")` |
| `--comfyui-port` | ComfyUI connection | `"8188"` | `cfg.cu.port` | `all_options || command == "comfyui" || (command == "generate" && backend == "comfyui")` |
| `--comfyui-prompt-target` | ComfyUI generation | `"/prompt"` | `cfg.cu.prompt_target` | `all_options || (command == "generate" && backend == "comfyui")` |
| `--comfyui-prompt` | ComfyUI generation | `""` | `notifier: cfg.cu.prompt` | `all_options || (command == "generate" && backend == "comfyui")` |
| `--comfyui-prompt-file` | ComfyUI generation | `"prompt.json"` | `cfg.cu.prompt_file` | `all_options || (command == "generate" && backend == "comfyui")` |
| `--comfyui-output-directory` | ComfyUI generation | `"output"` | `cfg.cu.output_directory` | `all_options || (command == "generate" && backend == "comfyui")` |
| `--comfyui-upload-images` | ComfyUI generation | `—` | `cfg.cu.upload_images` | `all_options || (command == "generate" && backend == "comfyui")` |
| `--comfyui-preserve-subdirectories` | ComfyUI generation | `false` | `cfg.cu.preserve_subdirectories` | `all_options || (command == "generate" && backend == "comfyui")` |
| `--comfyui-upload-image-target` | ComfyUI image upload route | `"/upload/image"` | `cfg.cu.upload_image_target` | `all_options || (command == "generate" && backend == "comfyui")                 || (command == "comfyui" && action == "upload-image")` |
| `--comfyui-api-method` | ComfyUI raw HTTP request | `"GET"` | `cfg.cu.api_method` | `all_options || (command == "comfyui" && action == "request")` |
| `--comfyui-api-body-file` | ComfyUI API | `""` | `cfg.cu.api_body_file` | `all_options || (command == "comfyui" && action == "request")` |
| `--comfyui-api-content-type` | ComfyUI API | `""` | `cfg.cu.api_content_type` | `all_options || (command == "comfyui" && action == "request")` |
| `--comfyui-task-id` | ComfyUI asset export task | `""` | `cfg.cu.api_task_id` | `all_options || (command == "comfyui" && action == "asset-export-status")` |
| `--comfyui-export-name` | ComfyUI asset export archive | `""` | `cfg.cu.api_export_name` | `all_options || (command == "comfyui" && (action == "asset-export-url" || action == "asset-export-download"))` |
| `--comfyui-api-raw-response` | ComfyUI API | `false` | `cfg.cu.api_raw_response` | `all_options || (command == "comfyui" && action == "request")` |
| `--comfyui-api-path` | ComfyUI API | `""` | `cfg.cu.api_path` | `all_options || (command == "comfyui" && (action == "request" || action == "websocket"))` |
| `--comfyui-api-websocket-send` | ComfyUI WebSocket | `—` | `notifier: cfg.cu.api_websocket_messages` | `all_options || (command == "comfyui" && action == "websocket")` |
| `--comfyui-api-websocket-send-binary-file` | ComfyUI WebSocket | `—` | notifier appends values to `cfg.cu.api_websocket_binary_files` | `all_options || (command == "comfyui" && action == "websocket")` |
| `--comfyui-api-websocket-receive-count` | ComfyUI WebSocket | `0` | `cfg.cu.api_websocket_receive_count` | `all_options || (command == "comfyui" && action == "websocket")` |
| `--comfyui-api-websocket-token` | ComfyUI WebSocket | `""` | `cfg.cu.api_websocket_token` | `all_options || (command == "comfyui" && action == "websocket")` |
| `--comfyui-prompt-id` | ComfyUI API | `""` | `cfg.cu.api_prompt_id` | `all_options || (command == "comfyui" && (action == "history-item" || action == "job" || action == "job-cancel"))` |
| `--comfyui-asset-id` | ComfyUI API | `""` | `cfg.cu.api_asset_id` | `all_options || (command == "comfyui" && (action == "asset-get" || action == "asset-content" || action == "asset-update" || action == "asset-delete" || action == "asset-tags-add" || action == "asset-tags-remove"))` |
| `--comfyui-asset-hash` | ComfyUI API | `""` | `cfg.cu.api_asset_hash` | `all_options || (command == "comfyui" && action == "asset-hash-exists")` |
| `--comfyui-node-class` | ComfyUI API | `""` | `cfg.cu.api_node_class` | `all_options || (command == "comfyui" && action == "object-info")` |
| `--comfyui-model-folder` | ComfyUI API | `""` | `cfg.cu.api_model_folder` | `all_options || (command == "comfyui" && (action == "models" || action == "models-folder"))` |
| `--comfyui-metadata-folder` | ComfyUI API | `""` | `cfg.cu.api_metadata_folder` | `all_options || (command == "comfyui" && action == "view-metadata")` |
| `--comfyui-userdata-path` | ComfyUI API | `""` | `cfg.cu.userdata_path` | `all_options || (command == "comfyui" && (action == "userdata-get" || action == "userdata-put"                 || action == "userdata-delete" || action == "userdata-move"))` |
| `--comfyui-userdata-destination` | ComfyUI API | `""` | `cfg.cu.userdata_destination` | `all_options || (command == "comfyui" && action == "userdata-move")` |
| `--comfyui-template-path` | ComfyUI API | `""` | `cfg.cu.api_template_path` | `all_options || (command == "comfyui" && action == "template-file")` |
| `--comfyui-upload-file` | ComfyUI API | `""` | `cfg.cu.upload_file` | `all_options || (command == "comfyui" && (action == "upload-image" || action == "upload-mask"                 || action == "asset-upload" || action == "userdata-put"))` |
| `--comfyui-event-count` | ComfyUI WebSocket | `0` | `cfg.cu.event_count` | `all_options || (command == "comfyui" && action == "events")` |
| `--comfyui-client-id` | ComfyUI WebSocket | `""` | `cfg.cu.client_id` | `all_options || (command == "comfyui" && action == "events")` |
| `--comfyui-api-prefix` | ComfyUI API | `"legacy"` | `cfg.cu.api_prefix` | `all_options || command == "comfyui"` |
| `--comfyui-user-id` | ComfyUI API | `""` | `cfg.cu.api_user_id` | `all_options || command == "comfyui"` |
| `--comfyui-api-options` | ComfyUI API action fields | `""` | `cfg.cu.api_options` | `all_options || (command == "comfyui" && (action == "request" || action == "user-create" || action == "userdata-list" || action == "userdata-list-v2" || action == "userdata-put" || action == "userdata-move" || action == "jobs" || action == "jobs-cancel" || action == "view" || action == "view-metadata" || action == "asset-upload" || action == "asset-create-from-hash" || action == "asset-list" || action == "asset-content" || action == "asset-update" || action == "asset-tags-add" || action == "asset-tags-remove" || action == "asset-tags" || action == "asset-tags-refine" || action == "asset-seed" || action == "asset-export" || action == "history" || action == "history-update" || action == "queue-update" || action == "upload-mask"))` |
