# Hermit 開発構成リファレンス

この文書は Hermit の内部構成を保守する開発者向け資料です。利用者が Hermit を使うための CLI、設定、backend、macro、入出力の仕様は [`SPECIFICATION.md`](SPECIFICATION.md) を参照してください。ビルドと検証の手順は [`TESTING.md`](TESTING.md)、依存とライセンスは [`DEPENDENCIES.md`](DEPENDENCIES.md)、C++ 規約は [`CODE_STYLE.md`](CODE_STYLE.md) が正本です。

## ビルド構成

`CMakeLists.txt` が build configuration の正本です。CMake 3.20 以降、C++20 と GCC/Clang で `hermit_core`、`hermit`、module ごとの test executable を構成します。Boost (`program_options`, `url`, `nowide`, `stacktrace`, `log`, `filesystem`) は CMake package discovery を使います。Linux/macOS target は libcurl 7.86 以降を使い、Windows system libraries は Windows target にだけ link します。vcpkg は任意で、CMake toolchain file を指定して利用できます。

`Makefile` は app と test を同じ CMake build tree に構成し、test executable を通常の app build から除外して `hermit_core` を共有します。Windows toolchain は `bootstrap-toolchain.ps1` が管理します。Debian/Ubuntu と macOS 用 `bootstrap-posix-toolchain.sh` および OS ごとの adapter は source に保持しますが、実行環境の用意と検証は無期限保留です。Windows adapter は `Hermit/platform/windows/`、将来の POSIX adapter は `Hermit/platform/posix/` にあります。POSIX WebSocket/WSS は libcurl を使う設計です。macOS build workflow は Homebrew curl の link 確認を定義していますが、POSIX 実行は現在の検証対象外です。

Visual Studio solution は削除済みです。残存する Visual Studio project files と `.vsconfig` は supported workflow では使いません。Windows x64/MSYS2/GCC の build/test が現行の検証経路です。POSIX の compiler/build/runtime matrix は無期限保留です。依存と license は [`DEPENDENCIES.md`](DEPENDENCIES.md)、build/test の実行方法は [`TESTING.md`](TESTING.md)、性能計測の方法と結果は [`../build-profile/README.md`](../build-profile/README.md) を参照してください。


## ソースファイル構成

`hermit_test_core` は共通 context/utility、`hermit_test_core_cli` は CLI/INI、`hermit_test_core_runtime` は backend API dispatch と runtime orchestration の CTest module です。元の Google Test suite/case 名と filter は維持します。各 module の実行方法は [`TESTING.md`](TESTING.md) を参照してください。

| ファイル | 概要 |
| --- | --- |
| `Hermit/Hermit.hpp` | 公開型、設定、名前空間 API、テンプレート実装、共通マクロを定義するヘッダー。 |
| `Hermit/errors.hpp` | PascalCase の Hermit 例外階層、`ThrowException` / `ThrowNestedException` と Boost error_info 型別名。HTTP 実装の Boost.Beast 型は公開せず、Boost.System のエラーコードと整数ステータスを使用。 |
| `Hermit/value.hpp` | 透過コンテナ別名、`StringHash`、`StringMap` / `StringViewMap` / unordered 版の文字列キー用コンテナ。 |
| `Hermit/platform.hpp` | `BOOST_OS_*` platform detection macros only; Windows SDK headers are excluded. |
| `Hermit/platform/platform_http_adapter.hpp` | Internal interface for OS-specific secure HTTP executors. |
| `Hermit/platform/windows/windows_api.hpp` | Windows SDK headers and macro isolation for Windows-only translation units. |
| `Hermit/platform/posix/public_curl_adapter.cpp` | libcurl-based Linux/macOS HTTPS transport with TLS verification and response streaming. |
| `Hermit/context.hpp` | 値型、マクロ値参照、実行コンテキスト（MakePushed）、GetOrThrow / GetOptional template helper、トークン数結果型。 |
| `Hermit/llm_types.hpp` | LLM バックエンド共通インターフェース（GetRequestForCompletions / ParseResponseForCompletions / GetRequestForTokenCount / ParseResponseForTokenCount / GetRequestForChatCompletions / ParseResponseForChatCompletions / GetMaxTokens / GetTruncationLength）と生成モード。 |
| `Hermit/command_line.hpp` | CLI 解析 API と `ParseResult` の軽量宣言。Boost.Program_options/Describe は実装境界へ限定。 |
| `Hermit/cli/command_line_models_internal.hpp` | 複数 backend の models command と KoboldCpp Admin state command configuration helper の private 宣言。 |
| `Hermit/cli/command_line_ollama_service_internal.hpp` | Ollama cloud/account/blob/web command parser helper の private 宣言。 |
| `Hermit/cli/command_line_sb_editor_internal.hpp` | Style-Bert-VITS2 Editor parser helper の private 宣言。 |
| `Hermit/cli/command_line_server_internal.hpp` | server action parser helper の private 宣言。 |
| `Hermit/cli/command_line_stable_diffusion_api_internal.hpp` | Stable Diffusion API command parser helper の private 宣言。 |
| `Hermit/app_types.hpp` | 実行モード `CommandMode` を定義する。command/action と公開 option の対応は本書の CLI 仕様を参照する。 |
| `Hermit/string_utils.hpp` | `Base64Encode` / `UnescapeString` など文字列、Base64、エスケープ、トークン処理 API。prompt truncation は token-count callback を受け取れる。 |
| `Hermit/filesystem.hpp` | `ReadFileToString` / `WriteFile` などのファイル入出力、パス解決、画像 MIME 変換 API。`FileReader` / `FileWriter` callback で読み書きの最終パスと mode を受け取る。 |
| `Hermit/tcp.hpp` | `Tcp` transport 型と HTTP request/response/callback alias、TCP 接続、HTTP リクエスト、タイムアウト API。注入 transport を含む HTTP response status の検証境界。応答 body は最大128 MiBに制限する。 |
| `Hermit/types.hpp` | 共通型ヘッダー。例外、値型、コンテキストを束ねる安定した入口。 |
| `Hermit/llm_config.hpp` | 共通 LLM backend 名、生成/会話/task 設定と model/API target、および `OllamaParameters`、`VllmServerParameters`、`VllmOmniVideoParameters`（video job・stream event/control file）、`VllmOmniDuplexParameters`（response count と session resume credentials/cursor）、`LlamaCppParameters` の provider-owned operation 設定型。 |
| `Hermit/media_config.hpp` | Style-Bert-VITS2 `SbParameters` は server/editor 接続、音声設定、output と editor dictionary word UUID を保持する。ComfyUI `CuParameters` と画像情報型 `ImageInfo` は ComfyUI 設定、filesystem `FileReader` による画像/userdata/API body 読込注入境界、generic HTTP/WebSocket/API path 設定、asset UUID/BLAKE3 hash を保持する。 |
| `Hermit/stable_diffusion_config.hpp` | Stable Diffusion WebUI の mode、共通、text-to-image、image-to-image 設定型、生成 request の追加 JSON fields、API action/options/response header 表示、Gradio API info/queue status/reset/dependency index/API name/file input/output directory/session/path prefix。image-to-image 専用 seed resize 値は `-1` を既定値とし、未指定時は共通値を使う。 |
| `Hermit/tg_kc_config.hpp` | Text Generation Web UI / KoboldCpp / OpenAI 互換 LLM server の設定型（`TgParameters`、`KcParameters`、`AdetailerParameters`、`AlwaysOnScripts` など）・要求応答 adapter。provider 固有の管理 credential、billing query、生成設定は各 provider 型が所有する。 |
| `Hermit/config.hpp` | 全バックエンド設定を束ねる実行時構成型 `Config`。共通 HTTP 接続先/credential は `BackendConnectionParameters`、portable text generation overrides は `TextGenerationOptions`、Ollama/vLLM/llama.cpp 固有設定は各 provider parameters が所有する。vLLM-Omni duplex は `vllm_omni_duplex` に応答数と再接続設定を保持する。ログレベルは Boost.Log 非依存の `log::SeverityLevel` で保持する。 |
| `Hermit/builtin.hpp` | PascalCase の組み込み macro callback、macro context、file reader / environment / generate・summarize LLM HTTP executor の注入 API。登録される macro key は外部文法として小文字を維持する。 |
| `Hermit/http.hpp` | URL パラメーター設定テンプレート `UrlParamsSetter`。 |
| `Hermit/llm.hpp` | 互換集約用入口（`llm_api.hpp`、`llm_json_api.hpp`、`llm_tcp_api.hpp` を含む）。 `Completions` / `ChatCompletions`、`ListModels`、OpenAI-compatible `ListOpenaiModels` / `GetOpenaiModel`、llama.cpp / Ollama OpenAI-compatible speech、TG audio transcription、Ollama and KoboldCpp native-compatible chat/generate JSON/NDJSON streaming and System One、Ollama account/cloud-status/model-recommendation/health/blob/web-search/web-fetch operations、llama.cpp chat-template application / completion control / LoRA management / rerank / audio transcription and Realtime transcription, Ollama と vLLM の audio transcription/translation multipart API・Realtime transcription / rerank / pooling / classification / score / generative scoring / renderer / derenderer / LoRA management / Cohere Chat / Embed API、vLLM-Omni full-duplex session、OpenPI binary MessagePack policy session と video streaming input/output、segmentation/depth/bodies result and job lifecycle、embedding・model lifecycle・汎用 HTTP streaming（file reader 注入 overload を含む）・WebSocket handshake/frame/session API。 |
| `Hermit/llm_api.hpp` | backend API declarations。`Config`、`Context`、`LlmBackendParameters` と JSON-heavy API declarations を分離し、TCP executor / Boost.Beast/Asio への依存を含めない。 |
| `Hermit/llm_json_api.hpp` | JSON 型を引数・戻り値に持つ chat completion API 宣言。nlohmann JSON を必要とする利用側だけが include する。 |
| `Hermit/llm_video_types.hpp` | JSON metadata を値保持する vLLM-Omni video result types。video API 実装と互換 aggregate header だけが完全定義を必要とする。 |
| `Hermit/llm_tcp_api.hpp` | 互換 TCP executor overloads。`llm_api.hpp` と `tcp.hpp` に依存する。 |
| `Hermit/generation.hpp` | Feature-scoped ComfyUI, Style-Bert-VITS2, and Stable Diffusion API headers bundled as the legacy aggregate compatibility entry point. |
| `Hermit/cu_generation_api.hpp` | ComfyUI prompt submission and generated-file polling declarations over TCP/HTTP executor boundaries. |
| `Hermit/cu_output_api.hpp` | ComfyUI generated-file metadata, wait callback, and output writer API declarations. |
| `Hermit/cu_runtime_api.hpp` | ComfyUI management, upload orchestration, and binary output mode declarations with forward-declared runtime types. |
| `Hermit/sb_api.hpp` | Full Style-Bert-VITS2 API aggregate over JSON-heavy and light generation declarations. |
| `Hermit/sb_runtime_api.hpp` | Style-Bert-VITS2 generation/audio executor declarations used by runtime dispatch without JSON response declarations. |
| `Hermit/sd_runtime_api.hpp` | Stable Diffusion CLI runtime operations declared against type-erased HTTP/stream/WebSocket executors. |
| `Hermit/sd_api.hpp` | Stable Diffusion の生成・typed HTTP API 宣言。Config、Stable Diffusion parameter、transport 実装の完全定義を取り込まない。 |
| `Hermit/sd_tcp_api.hpp` | Stable Diffusion の従来 TCP executor overload 宣言を集約用互換入口から公開する。 |
| `Hermit/sd_tcp_api.cpp` | Stable Diffusion の TCP transport 互換 overload を HTTP API implementation から分離する。 |
| `Hermit/log.hpp` | `StringToSeverityLevel`、`CreateStream` / `InitLogCout` / `InitLogFile` / `InitLog`、ログマクロ、差し替え可能なログ stream factory。sink・書式実装ヘッダーは `.cpp` に限定。 |
| `Hermit/log_types.hpp` | Boost.Log に依存しない `SeverityLevel` 型と kPascalCase 列挙子。実行時設定が保持するログレベル境界。 |
| `Hermit/runtime.hpp` | iteration、seed、差し替え可能な生成物 writer・HTTP executor・画像 reader とアプリケーション実行 API。 |
| `Hermit/runtime_kc_image_dispatch.hpp` | KoboldCpp image service CLI dispatch の内部宣言。`Config` を前方宣言し、HTTP executor 型だけを使う。 |
| `Hermit/runtime_llm_image_dispatch.hpp` | LLM image generation/edit/segmentation CLI dispatch の内部宣言。`Config` は前方宣言し、HTTP/stream executor 型を使う。 |
| `Hermit/runtime_vllm_omni_video_dispatch.hpp` | vLLM-Omni video CLI dispatch の内部関数宣言。`Config` を前方宣言し、HTTP executor 型だけを公開する。 |
| `Hermit/core.hpp` | コマンド・モード変換、`ValueToString` / `ValueReferenceToString`、基盤処理の公開宣言。 |
| `Hermit/lru.hpp` | トークン数 LRU キャッシュ型 `LruCache` と `GetTokens` / `ToFile` / `FromFile` API。 |
| `Hermit/lru_impl.hpp` | LRU のテンプレート実体と CBOR ファイル永続化。設定・filesystem・ログに依存する非公開実装境界。reader/writer callback で保存と復元を差し替え可能。 |
| `Hermit/templates.hpp` | 乱数、unwrap、値変換、variant 取得の共通テンプレート。 |
| `Hermit/templates_core.hpp` | parser など軽量な翻訳単位が利用する unwrap／型特性の最小テンプレート。重いログ・変換依存を持たない。 |
| `Hermit/parser_types.hpp` | Boost.Spirit parser の式 AST 型と kPascalCase 演算子 enum、Fusion 適応定義。 |
| `Hermit/parser.hpp` | parser の文法記号、文法テンプレート、MakeGrammarHandle / Parse / EvaluateRecursive / Evaluate API、単独・複合代入で共用する非テンプレート演算子適用境界。`Config` は前方宣言で参照する。 |
| `Hermit/parser_grammar_impl.hpp` | Boost.Spirit の属性変換と document grammar 構築の実装定義。`parser.cpp` のみが参照する。 |
| `Hermit/parser_visitor_impl.hpp` | 式 operator template の実装定義。`parser_expression_operators.cpp` のみが参照する。 |
| `Hermit/parser_visitor_types.hpp` | AST 評価 visitor の型宣言と variant visitor 実装。演算子 template 定義から分離し `parser_visitors.cpp` に提供する。 |
| `Hermit/parser_evaluation_internal.hpp` | parser と visitor の間の `EvaluateAst`、operator TU が所有する真偽評価を呼ぶ `EvaluateCondition` 内部宣言。 |
| `Hermit/parser_internal.hpp` | Spirit grammar rule と symbol の内部宣言。 |
| `Hermit/core.cpp` | 設定値、コンテキスト、LRU キャッシュ、マクロなどの基盤処理。 |
| `Hermit/parser.cpp` | プロンプト・フェーズ・マクロの解析処理。 |
| `Hermit/parser_visitors.cpp` | AST node・placeholder・macro evaluation visitor。式の operator dispatch は専用 TU へ分離する。 |
| `Hermit/parser_expression_operators.cpp` | 代入・論理・比較・算術・prefix/suffix operator の式評価と Boost.Variant visitor instantiation。 |
| `Hermit/parser_grammar_symbols.hpp` | Spirit 文法の symbol 型の完全定義。 |
| `Hermit/parser_lexical_rules.hpp` | 字句・基本値 rule の component。 |
| `Hermit/parser_primary_macro_rules.hpp` | primary／macro rule の component。lexical component を参照する。 |
| `Hermit/parser_unary_postfix_rules.hpp` | unary／postfix rule の component。primary／macro component を参照する。 |
| `Hermit/parser_arithmetic_comparison_rules.hpp` | 算術・比較・論理 rule の component。unary／postfix component を参照する。 |
| `Hermit/parser_assignment_document_rules.hpp` | conditional expression と document grammar rules の component。 |
| `Hermit/public.hpp` | `ExpandMacro` の軽量な公開 API 宣言。`Config` と `Context` は前方宣言し、重い実装ヘッダーに依存しない。 |
| `Hermit/legacy.hpp` | 既存 `Hermit.hpp` の互換用集約ヘッダー。 |
| `Hermit/llm_http_api_internal.hpp` | LLM HTTP translation units 用の内部 request builder と backend request validation 宣言。public API ではない。 |
| `Hermit/llm_audio_internal.hpp` | Speech synthesis/recognition TU 間で共有する audio MIME/filename/multipart helper と audio request builder の内部宣言。 |
| `Hermit/public_types.hpp` | Beast 型を公開しない LLM／HTTP 型消去境界。`HttpMethod`、`HttpRequestData`、`HttpResponseData`、`HttpExecutor`、`HttpStreamExecutor`、WebSocket handshake/message/session executor、binary frame message source/handler、`LlmBackend` などの公開型と GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS の HTTP method、Content-Type、binary response metadata、response header pairs、timeout、authorization、追加 request headers、secure transport、stream callback、wait/storage callback を定義する。 |
| `Hermit/public_http_api.hpp` | HTTP request data を使う型消去 adapter 宣言。`public_types.hpp` だけに依存し、TCP/Beast を引き込まない。 |
| `Hermit/public_http_adapter.hpp` / `.cpp` | 既存 Tcp executor と型消去 HTTP 境界の互換 adapter。`public_http_api.hpp` を含み、TCP overloads はこの入口に残す。EnsureSuccess / MakeHttpRequestData / AddHttpHeaders / MakeHttpRequest / MakeHttpExecutor / MakeHttpStreamExecutor / MakeTcpExecutor が応答と request を変換し、HTTP 追加 header を共通検証して型消去 request または Beast request へ適用し、2xx HTTP status を検証し、逐次 response chunks を伝達する。vLLM の構造化 501 response が未対応の Rust frontend を明示する場合、Python frontend への切替案内を付ける。`http://` / `https://` scheme を接続先から解釈し、HTTPS は secure executor へ振り分ける。 |
| `Hermit/platform/platform_http_adapter.hpp` | 汎用 HTTP 層と OS ごとの HTTPS executor を結ぶ内部 interface。 |
| `Hermit/platform/windows/public_winhttp_adapter.cpp` | WinHTTP による Windows HTTPS request / streaming transport。OS の既定証明書検証を使い、redirect を自動追跡しない。 |
| `Hermit/platform/windows/public_websocket_adapter.cpp` | WinHTTP による Windows `ws://` / `wss://` upgrade、text/binary frame、duplex session transport。secure request は Windows の既定証明書検証を使い、redirect を自動追跡しない。 |
| `Hermit/platform/posix/public_curl_adapter.cpp` | libcurl による Linux/macOS HTTPS request / response streaming。証明書と hostname の検証は libcurl TLS backend が行い、redirect を自動追跡しない。 |
| `Hermit/platform/posix/public_curl_websocket_adapter.cpp` | libcurl 7.86 以降による Linux/macOS `ws://` / `wss://` handshake、text/binary frame、duplex session transport。TLS certificate verification は選択された libcurl TLS backend が行い、redirect を自動追跡しない。 |
| `Hermit/platform/posix/curl_runtime.hpp` | POSIX HTTP と WebSocket adapter が共有する libcurl global initialization。 |
| `Hermit/public_websocket_adapter.hpp` | Beast 型を公開せず、handshake-only executor、bounded text-frame executor、text/binary duplex session executor の共通契約を提供する。CMake はWindowsで WinHTTP platform adapter、POSIXでlibcurl adapterを選択する。 |
| `Hermit/public_websocket_adapter.cpp` | 旧Beast adapter実装。CMake/Makefileのsupported buildでは選択せず、過去のVisual Studio project files用に残す。 |
| `Hermit/builtin.cpp` | 組み込みマクロと動的変数の設定。 |
| `Hermit/builtin_expand.cpp` | parser による macro 展開境界。 |
| `Hermit/builtin_registry.cpp` | builtin マクロ登録と引数数検証。 |
| `Hermit/builtin_path.cpp` | `root_path`、`parent_path`、`file_stem`、`file_extension` のパス操作 macro。 |
| `Hermit/builtin_environment.cpp` | `get_env` / `set_env` と環境アクセサー境界。 |
| `Hermit/builtin_input.cpp` | 日時マクロ、対話入力判定、標準入力読み取り。 |
| `Hermit/builtin_llm.cpp` | `generate`／`summarize` の LLM 呼び出し macro。 |
| `Hermit/tcp.cpp` | HTTP 用 TCP 接続と request/response transport。 |
| `Hermit/filesystem.cpp` | ファイル読み書き、パス解決、プロンプトファイル処理。 |
| `Hermit/llm.cpp` | Completions request、token count、通常 completion output。 |
| `Hermit/llm_chat_output.cpp` | Chat Completions の multimodal message 構築、会話履歴 file read/write、chat output と UUID/file-name generation。 |
| `Hermit/llm_text_processing.cpp` | response の区間 marker 除去。 |
| `Hermit/llm_model_api.cpp` | backend model list/detail、served-model list・dynamic LoRA list/load/unload、KoboldCpp properties、Ollama model detail、LM Studio model lifecycle API. |
| `Hermit/llm_llamacpp_model_api.cpp` | llama.cpp router model load/unload, download, and delete operations with action-specific success validation. |
| `Hermit/llm_ollama_model_api.cpp` | Ollama version and cloud status, blob existence/create, experimental model recommendations, and model lifecycle actions. |
| `Hermit/llm_kc_admin_api.cpp` | KoboldCpp model info/properties access, config reload, Admin option listing, and save/load/check/clear state operations. |
| `Hermit/llm_llamacpp_runtime_api.cpp` | llama.cpp slots listing/cache save/restore/erase, Prometheus metrics and properties, and apply-template endpoint contracts. |
| `Hermit/llm_lora_api.cpp` | vLLM LoRA list/load/unload and SageMaker adapter management, plus llama.cpp LoRA list and scale configuration contracts. |
| `Hermit/llm_openai_model_api.cpp` | OpenAI-compatible model list/detail endpoints and record validation for supported backends. |
| `Hermit/llm_vllm_server_api.cpp` | vLLM server request/action construction, option normalization, API key policy and HTTP execution. Action path resolution is isolated in `GetVllmServerActionTarget`; response validation is delegated to the validation TU. |
| `Hermit/llm_vllm_server_validation_internal.hpp` | vLLM server/Omni request-response contract validation private boundary。Config は forward declaration。 |
| `Hermit/llm_vllm_server_validation.cpp` | vLLM server action response schema/status validation and Omni stage ID/ACK contract validation. |
| `Hermit/llm_health_api.cpp` | vLLM liveness/readiness、llama.cpp health、Ollama root health、KoboldCpp `/ping` health request/response contracts. |
| `Hermit/llm_server_internal.hpp` | Server health/action request header validation declaration, forward-declaring Config and HTTP request types. |
| `Hermit/llm_server_internal.cpp` | Shared server request-header validation and conversion of invalid header declarations to command-line errors. |
| `Hermit/llm_ollama_cloud_api.cpp` | Ollama local account profile/signout/encoded-key disconnect、cloud usage/balance、hosted direct and local-server-proxied web search/fetch request, authentication, query, and response contract validation. |
| `Hermit/llm_native_conversation_api.cpp` | LM Studio native/OpenAI-compatible/REST v0 chat and streaming request validation and response contracts. |
| `Hermit/llm_ollama_native_conversation_api.cpp` | Ollama native chat/generate request construction, NDJSON streaming, and request/response contract validation. |
| `Hermit/llm_decisions_api.cpp` | LM Studio and vLLM Decisions request/response contract validation. |
| `Hermit/llm_openai_responses_api.cpp` | OpenAI Responses create/stream/compact、Responses SSE event/lifecycle validation、llama.cpp Responses/Chat Completions input token counting、Ollama Responses compatibility。 |
| `Hermit/llm_anthropic_api.cpp` | Anthropic Messages request/response validation、共有 API と SSE streaming、Text Generation Web UI/Ollama compatibility、message token count。 |
| `Hermit/llm_system_one_api.cpp` | LM Studio、Ollama、vLLM の System One request validation、HTTP request construction と response contract validation。 |
| `Hermit/llm_task_api.cpp` | llama.cpp rerank と KoboldCpp JSON-to-grammar conversion. vLLM batch chat/rerank/pooling/classification/scoring/token generation は `llm_vllm_task_api.cpp` へ分離する。 |
| `Hermit/llm_vllm_task_api.cpp` | vLLM batch chat、rerank、pooling/classification/scoring、structured token-generation API request/stream operations. |
| `Hermit/llm_vllm_cohere_api.cpp` | vLLM Cohere Chat/Embed request and response validation, including Cohere SSE streaming. |
| `Hermit/llm_render_api.cpp` | vLLM OpenAI/Anthropic renderer and derenderer request/response contracts. |
| `Hermit/llm_embedding_api.cpp` | Backend-specific embedding request/response validation for native, OpenAI-compatible, and multimodal embedding APIs. |
| `Hermit/llm_image_api.cpp` | vLLM-Omni OpenAI-compatible multi-image generation and file/ZIP responses. Segmentation/edit are isolated in `llm_vllm_omni_image_api.cpp`; KoboldCpp image operations are isolated in `llm_koboldcpp_image_api.cpp`. |
| `Hermit/llm_koboldcpp_image_api.cpp` | KoboldCpp OpenAI-compatible image generation/edit, interrogation/progress/results, Extras upscale/batch and response validation/base64 image decoding. |
| `Hermit/llm_vllm_omni_image_api.cpp` | vLLM-Omni image segmentation and edit operations, including JSON/multipart validation, streaming SSE, and image response decoding. |
| `Hermit/llm_image_multipart_internal.cpp` | Shared image multipart field/file serialization and field-name validation. |
| `Hermit/llm_image_catalog_api.cpp` | KoboldCpp A1111-compatible image options, upscaler/latent mode/model/LoRA/sampler/scheduler catalog request and response validation. |
| `Hermit/llm_video_api.cpp` | vLLM-Omni video async/sync generation, job list/status/delete, MP4 content, multipart uploads, and response decoding. Segmentation/depth contracts are isolated in `llm_video_contract_internal.cpp`. |
| `Hermit/llm_video_contract_internal.cpp` | vLLM-Omni video segmentation/depth option and response contract validation. |
| `Hermit/llm_video_contract_internal.hpp` | Internal contract declarations using nlohmann JSON; only video API implementation includes it. |
| `Hermit/llm_video_bodies_api.cpp` | vLLM-Omni video bodies estimation, frame/intrinsics request validation, body/keypoint/camera/rig response validation, vertex NPZ decoding, and bodies multipart upload. |
| `Hermit/llm_websocket_api.cpp` | Generic backend-api WebSocket handshake, frame, and session forwarding. |
| `Hermit/llm_realtime_transcription_api.cpp` | llama.cpp/vLLM Realtime transcription session setup, PCM16 chunking, event sequencing, and output validation. |
| `Hermit/llm_omni_speech_stream_api.cpp` | vLLM-Omni duplex speech session and segmented speech stream contracts. |
| `Hermit/llm_video_stream_api.cpp` | vLLM-Omni video input streaming and video output session contracts, including fragmented MP4 chunk framing and lifecycle. |
| `Hermit/llm_openpi_api.cpp` | vLLM-Omni OpenPI policy session, NumPy ndarray/scalar marker conversion, bounded-depth JSON response normalization, handshake/infer/reset sequencing, and advertised action capability/output-shape validation. |
| `Hermit/llm_openpi_messagepack_internal.cpp` | OpenPI MessagePack serialization and bounded-depth parsing with string-only map-key normalization and the 64 MiB frame limit. |
| `Hermit/llm_openpi_messagepack_internal.hpp` | Internal declarations for OpenPI MessagePack encode/decode operations. |
| `Hermit/llm_token_api.cpp` | llama.cpp/KoboldCpp/vLLM tokenization and detokenization request/response validation. |
| `Hermit/llm_tg_api.cpp` | Text Generation Web UI billing usage/moderation/health/model admin/chat prompt/LoRA/token encode/decode API。 |
| `Hermit/llm_http_api.cpp` | 汎用 HTTP request/response execution と TG audio/billing response validation。Style-Bert-VITS2 Editor の検証は `sb_editor_api.cpp` へ委譲する。 |
| `Hermit/sb_editor_api.cpp` | Style-Bert-VITS2 Editor の JSON request schemas、version/G2P/normalize/model-list/user-dictionary response schemas、synthesis WAV、user dictionary mutation response validation。 |
| `Hermit/llm_kc_mcp_api.cpp` | KoboldCpp MCP JSON-RPC `initialize`/`tools/list`/`tools/call` request/response validation. |
| `Hermit/llm_generation_api.cpp` | llama.cpp Vertex AI prediction・completion/infill/chat control/resumable streams と KoboldCpp generation operations. |
| `Hermit/llm_http_request.cpp` | 汎用 HTTP request data construction、method/path/header/body validation、auth・timeout 設定。 |
| `Hermit/llm_http_stream_api.cpp` | 汎用 HTTP stream forwarding と TG/vLLM/Ollama OpenAI-compatible completion、llama.cpp versioned/unversioned OpenAI-compatible completion aliases、multipart typed requests 用 OpenAI Chat Completions SSE validation executor、llama.cpp router model SSE、vLLM diarized transcription SSE の契約検証。completion stream の `continuous_usage_stats` は vLLM で検証し、公式 schema が `include_usage` のみを定義する Text Generation Web UI/LM Studio/Ollama では request transport 前に拒否、KoboldCpp/llama.cpp では caller extension として転送する（per-frame usage は保証しない）。`stream_options` の usage boolean は `null` を `false` として扱う。 |
| `Hermit/llm_speech_api.cpp` | llama.cpp/Ollama/KoboldCpp speech synthesis と KoboldCpp TTS create。llama.cpp native TTS は `llm_llamacpp_tts_api.cpp`、KoboldCpp/vLLM-Omni voice API は `llm_speech_voice_api.cpp`、vLLM-Omni synthesis/generation/batch は `llm_vllm_omni_speech_api.cpp` に委譲する。 |
| `Hermit/llm_speech_voice_api.cpp` | KoboldCpp speaker list と vLLM-Omni built-in/uploaded voice list、upload/delete contracts。 |
| `Hermit/llm_vllm_omni_speech_api.cpp` | vLLM-Omni speech create/stream, audio generation, and batch request/response contracts including SSE event validation. |
| `Hermit/llm_llamacpp_tts_api.cpp` | llama.cpp native TTS の JSON/multipart request validation、streaming と binary audio response validation。 |
| `Hermit/llm_music_api.cpp` | KoboldCpp music prepare/generate の JSON plan request と binary audio response validation。 |
| `Hermit/llm_audio_transcription_api.cpp` | TG/vLLM/KoboldCpp audio transcription/translation、KoboldCpp music transcription、llama.cpp native transcription、multipart/JSON/SSE audio response validation. Owns shared audio JSON and vLLM transcription event validators. |
| `Hermit/llm_ollama_audio_transcription_api.cpp` | Ollama audio transcription/translation HTTP and SSE request/response contracts. |
| `Hermit/llm_websocket_api.cpp` | backend-api generic WebSocket handshake/frame/session API。 |
| `Hermit/llm_realtime_transcription_api.cpp` | llama.cpp/vLLM realtime transcription session control, PCM16 chunking, and event/output validation. |
| `Hermit/llm_omni_speech_stream_api.cpp` | vLLM-Omni full-duplex speech session sequencing と segmented speech stream clients。 |
| `Hermit/llm_video_stream_api.cpp` | vLLM-Omni video input streaming と video output session clients、fragmented MP4 chunk persistence。 |
| `Hermit/stable-diffusion-webui.cpp` | Stable Diffusion の画像生成要求、定型 API、汎用 JSON/raw HTTP request・response streaming・任意 route WebSocket、iterator reset。Gradio は専用 `sd_gradio_api.cpp` に委譲する。 |
| `Hermit/sd_api.hpp` | Stable Diffusion generation・typed HTTP API 宣言を aggregate header から分離し、Config と parameters は前方宣言する。 |
| `Hermit/sd_tcp_api.hpp` | Stable Diffusion の既存 TCP executor overload を互換公開する機能別宣言。 |
| `Hermit/sd_tcp_api.cpp` | 既定/注入 TCP executor overload を担当し、Beast/TCP 依存を専用 TU に閉じ込める。 |
| `Hermit/sd_gradio_api.hpp` | Gradio operation の typed executor API。Config、file、HTTP/WebSocket transport の完全定義を公開せず宣言する。 |
| `Hermit/sd_gradio_api.cpp` | Legacy Gradio `/config` schema、file serializers、multipart/queue WebSocket execution。共有 request builder と path/session validation も管理し、modern call は専用 TU へ委譲する。 |
| `Hermit/sd_gradio_api_internal.hpp` | Gradio modern/legacy transport をつなぐ private request builder、path/session helper、modern call 宣言。 |
| `Hermit/sd_gradio_api_call.cpp` | Modern Gradio `/call` input/file upload、SSE completion、FileData output download。 |
| `Hermit/sd_api_request_internal.hpp` | Stable Diffusion generic request builder と Gradio path normalization の非公開翻訳単位境界。 |
| `Hermit/sd_api_request.cpp` | Generic request header/path/body validation と `HttpRequestData` 構築。 |
| `Hermit/style-bert-vits2.cpp` | Style-Bert-VITS2 の音声生成要求、WAV response header、G2P mora/tone pair、model metadata と status response の schema validation。 |
| `Hermit/comfyui.cpp` | ComfyUI の画像・userdata upload と汎用 API request 作成。専用操作に加えて `comfyui request` の任意 HTTP method/path/raw body/header/content type を転送する。`--comfyui-api-prefix` による legacy / `/api` duplicate route の選択と、既に `/api` で始まる target の二重 prefix 防止を行う。Generic `/internal/...` route は alias を持たない frontend sub-app のため `/api` prefix を付加しない。 |
| `Hermit/cu_api.hpp` | ComfyUI HTTP request and management-with-reader declarations. Runtime-only management declarations live in `cu_runtime_api.hpp`. |
| `Hermit/cu_upload_api.hpp` | ComfyUI image/file upload request declarations. Runtime orchestration declarations are in `cu_runtime_api.hpp`. |
| `Hermit/cu_asset_api_internal.hpp` | ComfyUI Asset API request-body と response validators の非公開 TU 境界。 |
| `Hermit/cu_manage_api_internal.hpp` | ComfyUI management response validation を委譲する軽量 boundary。`Config` と `HttpResponseData` は forward declaration のみ。 |
| `Hermit/cu_manage_asset_api_internal.hpp` | ComfyUI Asset request action の構築を委譲する内部境界。 |
| `Hermit/cu_manage_validation_internal.hpp` | ComfyUI userdata path、API path、user ID、UUID、export filename、Asset hash validators の軽量宣言。 |
| `Hermit/cu_asset_api.cpp` | ComfyUI Asset API multipart body、CRUD/tag/seed/prune/export response validation。 UUID syntax validation は shared ComfyUI validation TU を利用する。 |
| `Hermit/cu.cpp` | ComfyUI API 用 multipart body、image/file upload、request header と画像 upload 群の組み立て。 |
| `Hermit/cu_manage_api.cpp` | ComfyUI の generic・userdata・job・image upload action の route/body 構築、header の入力検証と request dispatch。Asset request actions は専用 TU へ委譲する。 |
| `Hermit/cu_manage_asset_api.cpp` | ComfyUI Asset action の route/body 構築と upload request 準備。validation と multipart body は専用 helper を利用する。 |
| `Hermit/cu_manage_api_response.cpp` | ComfyUI management action の HTTP status/content-type/body・JSON contract validation と Asset response validator dispatch。 |
| `Hermit/cu_manage_validation.cpp` | JSON/transport に依存しない ComfyUI userdata/API path、user ID、UUID、export filename、Asset hash validation。 |
| `Hermit/cu_generation.cpp` | ComfyUI prompt 送信と生成完了待機、generated-file metadata 取得。 |
| `Hermit/cu_output.cpp` | 生成画像の保存先検証と binary response storage。 |
| `Hermit/cu_websocket.cpp` | ComfyUI `/ws` / `/api/ws` event receive を共通 WebSocket session executor へ接続し、text/binary event を出力する。arbitrary route の generic WebSocket text frame send/receive と route/header/timeout 構築も担当する。 |
| `Hermit/cu_websocket_api.hpp` | ComfyUI WebSocket 実装に必要な event executor・handler・operation 宣言だけを公開し、generation aggregate と TCP adapter への依存を避ける。 |
| `Hermit/cli/command_line.cpp` | CLI/INI の parsing、general command routing、設定後処理。generation validation/config dispatch、text/media/task、backend management、ComfyUI/backend API option routing は private helper 翻訳単位へ分離する。 |
| `Hermit/cli/command_line_generation_internal.hpp` | Generation command validation/configuration の private boundary。Config と Boost.Program_options variables_map は forward declaration。 |
| `Hermit/cli/command_line_generation.cpp` | Generation backend の選択、generation-specific option validation、および Config mapping。 |
| `command_line_text_generation.cpp` | Native/OpenAI-compatible/Responses/Anthropic generation options の CLI validation と request JSON への merge、OpenAI-compatible backend route/date 判定。 |
| `Hermit/cli/command_line_comfyui.cpp` | ComfyUI API action 群の CLI validation と Config dispatch。 |
| `Hermit/cli/command_line_comfyui_options_internal.hpp` | ComfyUI option schema と action registration の軽量 private boundary。Config と Boost.Program_options options_description は forward declaration。 |
| `Hermit/cli/command_line_comfyui_options.cpp` | ComfyUI prompt、HTTP/WebSocket、asset、model、userdata option schema と action-specific group registration。 |
| `Hermit/cli/command_line_generation_backend_options_internal.hpp` | Stable Diffusion WebUI と Style-Bert-VITS2 generation option 群の軽量 private boundary。Config と Boost.Program_options options_description は forward declaration。 |
| `Hermit/cli/command_line_generation_backend_options.cpp` | Stable Diffusion WebUI txt2img/img2img と Style-Bert-VITS2 generation/output/editor option schema および route-specific registration。 |
| `Hermit/cli/command_line_legacy_generation_options_internal.hpp` | Text Generation Web UI と KoboldCpp legacy generation option 群の軽量 private boundary。Config と Boost.Program_options options_description は forward declaration。 |
| `Hermit/cli/command_line_legacy_generation_options.cpp` | Text Generation Web UI と KoboldCpp の backend generation option schema と route-specific registration。 |
| `Hermit/cli/command_line_backend_api.cpp` | generic backend API action の CLI validation と Config dispatch。 |
| `Hermit/cli/command_line_text_api.cpp` | Native chat/generate、Responses、Completions、Anthropic Messages、llama.cpp response operations の command-specific validation と Config dispatch。 |
| `Hermit/cli/command_line_media_routes.cpp` | music、voices、audio、speech command の backend-specific validation と Config dispatch。 |
| `Hermit/cli/command_line_llm_task.cpp` | llama.cpp、vLLM、Cohere、OpenPI の高度な LLM task options の validation と Config dispatch。 |
| `Hermit/cli/command_line_backend_management.cpp` | backend health check と LoRA list/load/unload/set options の validation と Config dispatch。 |
| `Hermit/cli/command_line_vllm_server_options_internal.hpp` | vLLM server/readiness option 群を登録する軽量 private boundary。Config と Boost.Program_options options_description は forward declaration。 |
| `Hermit/cli/command_line_vllm_server_options.cpp` | vLLM server lifecycle/action と readiness option schema および command-specific group 登録。 |
| `Hermit/cli/command_line_ollama_generation_options_internal.hpp` | Ollama native generation option group の軽量 private boundary。Config と Boost.Program_options options_description は forward declaration。 |
| `Hermit/cli/command_line_ollama_generation_options.cpp` | Ollama native generation option schema と group 登録。 |
| `Hermit/cli/command_line_stable_diffusion_api_options_internal.hpp` | Stable Diffusion API option groups の lightweight private boundary。Config と Boost.Program_options options_description は forward declaration。 |
| `Hermit/cli/command_line_stable_diffusion_api_options.cpp` | Stable Diffusion API request/WebSocket/Gradio option schema と route-specific group 登録。 |
| `Hermit/cli/command_line_vllm_video_options_internal.hpp` | vLLM-Omni video option 群を登録する軽量 private boundary。Config と Boost.Program_options options_description は forward declaration。 |
| `Hermit/cli/command_line_vllm_video_options.cpp` | vLLM-Omni video upload、body、stream、job ID の option schema と command-specific group 登録。 |
| `Hermit/cli/command_line_llamacpp_session_options_internal.hpp` | llama.cpp slot、stream、realtime speech option 群を登録する軽量 private boundary。Config と Boost.Program_options options_description は forward declaration。 |
| `Hermit/cli/command_line_llamacpp_session_options.cpp` | llama.cpp slot-cache、resumable stream、realtime speech option schema と route-specific group registration。 |
| `Hermit/cli/command_line_media.cpp` | images/videos command option validation and Config dispatch. |
| `Hermit/cli/command_line_request_options.cpp` | Shared request JSON model override used by API create commands. |
| `Hermit/cli/command_line_models.cpp` | Text Generation Web UI、KoboldCpp、LM Studio、llama.cpp、vLLM、Ollama、Style-Bert-VITS2 の model list/show/lifecycle CLI validation と Config dispatch。 KoboldCpp Admin state actions も構成する。 |
| `Hermit/cli/command_line_ollama_service.cpp` | Ollama usage/balance, cloud status, account, blob, hosted/local web operations の CLI validation と Config dispatch。 |
| `Hermit/cli/command_line_sb_editor.cpp` | Style-Bert-VITS2 Editor の version、text、synthesis、dictionary 操作を HTTP request 設定へ変換する private parser helper。 |
| `Hermit/cli/command_line_server.cpp` | KoboldCpp local shutdown/properties、llama.cpp slots/metrics/properties、vLLM server operations の validation と Config dispatch。 |
| `Hermit/cli/command_line_stable_diffusion_api.cpp` | Stable Diffusion WebUI API action 群の CLI validation と Config dispatch。全 action と method/path/body rules を保持する。 |
| `Hermit/cli/command_line_options.cpp` | Boost.Program_options の共通 CLI/INI option schema と command-specific option group の選択。Text Generation Web UI/KoboldCpp generation・vLLM server/readiness・vLLM-Omni video・llama.cpp slot/stream/realtime speech・Ollama native generation・Stable Diffusion/Style-Bert-VITS2 generation・Stable Diffusion API・ComfyUI schema は専用 TU へ委譲する。vLLM-Omni full-duplex は `speech duplex` leaf に WebSocket events と response count を登録し、OpenPI policy session は `robot-policy session` leaf で request JSON と connection headers/auth を受け取る。ComfyUI generic request は `comfyui-api-method/path/options/body-file/content-type/headers/raw-response`、route prefix は `comfyui-api-prefix`。Style-Bert-VITS2 Editor dictionary update/delete は `style-bert-vits2-editor-word-id` を使う。SD の `stable-diffusion-api-show-response-headers` は generic request の応答 header を stderr へ表示する。 |
| `Hermit/cli/command_line_help_internal.hpp` | CLI usage/help renderer の private declaration。Boost.Program_options options_description は forward declaration。 |
| `Hermit/cli/command_line_help.cpp` | CLI の static usage guide と dynamic options_description を Nowide stdout へ描画する。 |
| `Hermit/string_utils.cpp` | 文字列変換・分割・URL 関連の共通処理。 |
| `Hermit/string_extra.cpp` | 追加の文字列整形・エンコード処理。 |
| `Hermit/log.cpp` | ログ出力とログレベル制御。 |
| `Hermit/runtime_support.cpp` | 標準入力・日時 context の設定、filename sanitization、language identifier の拡張子変換。 |
| `Hermit/iteration.cpp` | seed 設定、generation/output、generation iteration を担当する。CLI command dispatch は `runtime_main.cpp` へ分離する。 |
| `Hermit/runtime_main.cpp` | CLI parse 後の dispatch、backend handler 選択、HTTP/WebSocket executor の構成と error boundary。image/video handler 本体は delegated TU に委譲する。 |
| `Hermit/runtime_kc_image_dispatch.cpp` | KoboldCpp image upscale/batch, interrogation, progress/result/options and sampler/upscaler/model/scheduler listing dispatch. Owns image output filename handling. |
| `Hermit/runtime_llm_image_dispatch.cpp` | KoboldCpp/vLLM-Omni image generation, editing, segmentation dispatch and generated image output persistence. |
| `Hermit/runtime_vllm_omni_video_dispatch.cpp` | vLLM-Omni video command dispatch、streaming output, depth/body result persistence, and video file output. Keeps video result types and Nowide file stream implementation out of the runtime coordinator. |
| `Hermit/main.cpp` | Windows エントリーポイント。 |
| `test/test_main.cpp` | Google Test runner entry point. |
| `test/test_core.cpp` | CMake module anchor for the `hermit_test_core` executable. |
| `test/core/foundation_cache.cpp` | LRU cache and persistence contracts in `hermit_test_core`. |
| `test/core/foundation_cli.cpp` | CLI parser contracts in `hermit_test_core`. |
| `test/core/foundation_context.cpp` | Context ownership, inheritance, and typed value contracts in `hermit_test_core`. |
| `test/core/foundation_media.cpp` | Image loading and log-severity mapping contracts in `hermit_test_core`. |
| `test/core/foundation_modes.cpp` | Public command/backend mode and request-target conversions in `hermit_test_core`. |
| `test/core/foundation_utilities.cpp` | String and value utility contracts in `hermit_test_core`. |
| `test/core/config.cpp` | CLI and INI configuration parsing, scoped schema, and configuration precedence contracts. |
| `test/core/runtime.cpp` | Generation/output orchestration, injected transport/storage boundaries, and loopback runtime integration contracts. |
| `test/core/cli.cpp` | General CLI parsing, help behavior, and cross-backend command-line configuration contracts. |
| `test/core/cli_ollama.cpp` | Ollama model, cloud, account, blob, and web command-line contracts. |
| `test/core/cli_model_management.cpp` | LM Studio, llama.cpp, Text Generation Web UI, and KoboldCpp model-management and metadata command contracts. |
| `test/core/cli_generation_api.cpp` | Backend text-generation, response, image, and editor command-line request configuration contracts. |
| `test/core/cli_sampler_options.cpp` | Cross-backend sampler and generation-option range, default, and scope contracts. |
| `test/core/cli_multimodal.cpp` | Backend health, audio, realtime, and multimodal command-line contracts. |
| `test/core/cli_vllm_server.cpp` | vLLM server action and server-option command-line contracts. |
| `test/core/cli_stable_diffusion_api.cpp` | Stable Diffusion API and Gradio command-line contracts. |
| `test/core/cli_backend_api.cpp` | Generic backend HTTP, streaming, WebSocket, and MCP command-line contracts. |
| `test/core/cli_comfyui.cpp` | ComfyUI typed command and option-scope contracts. |
| `test/core/cli_embeddings.cpp` | Embedding, tokenize, detokenize, and related local-LLM option contracts. |
| `test/core/cli_option_contracts.cpp` | Shared backend option names and cross-backend option-compatibility contracts. |
| `test/core/text_api.cpp` | Text backend API and request/response dispatch integration contracts. |
| `test/core/text_media.cpp` | Text backend media, streaming, and generation dispatch integration contracts. |
| `test/core/sd_vllm_api.cpp` | Stable Diffusion and vLLM API dispatch integration contracts. |
| `test/core/omni_comfyui_api.cpp` | vLLM-Omni and ComfyUI API dispatch integration contracts. |
| `test/core/comfyui_media_api.cpp` | ComfyUI media API dispatch integration contracts. |
| `test/core/loopback_http_server.hpp` | Shared loopback HTTP test server used by core dispatch integration sources. |
| `test/core/cli_test_support.hpp` | Minimal command-line argument and output-redirection helpers shared by CLI parser test translation units. |
| `test/test_support.hpp` | テスト共通ヘルパー、出力リダイレクタ、Mock 型。 |
| `test/test_builtin.cpp` | builtin の依存性注入、公開 macro 名の登録と旧名拒否、および LLM 専用 macro が backend 不在時に token counter / HTTP request を呼ばない契約のテスト。 |
| `test/test_parser.cpp` | parser の AST 構造、公開式評価、演算子優先順位と重複token境界、制御構文を含む非式構文の拒否、再帰展開・停止条件テスト。 |
| `test/test_filesystem.cpp` | filesystem のパス、拡張子、MIME 変換テスト。 |
| `test/test_llm.cpp` | LLM の純粋な Markdown・項目リスト変換テスト。 |
| `test/test_cu.cpp` | ComfyUI multipart 要求生成、Asset API CRUD/tag/hash/scanner/export request と response contract、queue/control/history/object-info/models/embeddings/extensions/features/upload-image/upload-mask/view/metadata、WebSocket event stream、mounted/static frontend route family と custom-node arbitrary route の method/path/raw body/Content-Type forwarding、および共通 session request 構築 contract tests。 |
| `test/test_sb.cpp` | Style-Bert-VITS2 の URL・transport・WAV/G2P/model/status response schema contract tests。 |
| `test/test_stable_diffusion_webui.cpp` | Stable Diffusion WebUI の要求生成・PNG パラメーター・HTTP method/path/header/raw body・binary response・generic response streaming/WebSocket message・Gradio `/info` schema、`/reset` response、built-in route family forwarding、caller-serialized custom component values、file upload/HTTP/queue 契約テスト。 |
| `test/test_tcp.cpp` | TCP transport 注入・Content-Type からの text/binary response 判定テスト。 |
| `test/test_llm_backend.cpp` | TG／Kobold backend と OpenAI-compatible API の要求・応答、KoboldCpp native/XTTS/OpenAI-compatible TTS の request schema と WAV/MP3 binary response、vLLM-Omni OpenPI MessagePack policy session と advertised action capability/shape、Style-Bert-VITS2 Editor route forwarding/response schemas、Chat/tool-call delta 形式、音声 multipart / SSE、共通モック契約のテスト。 |
| `CMakeLists.txt` | C++20 library/application target と個別 test module target を定義するビルド構成。 |
| `scripts/check_cli_option_inventory.cmake` | source option 名と `CLI_OPTION_INVENTORY.md`、source 宣言と inventory の重複名、直接 Config binding、認識済み test reference を検査し、backend API 台帳と DEVELOPMENT_PLAN の件数 gate を読み込む launcher 用 CMake script。 |
| `scripts/check_backend_api_inventory.cmake` | backend API operation ID の重複を拒否し、退役重複行を除いた現行 operation 数・保留数と、API/CLI別・合計の作業 unit 数が DEVELOPMENT_PLAN と一致するか検査する。 |
| `Makefile` | Unix Makefiles または MinGW Makefiles generator を指定する入口。検出論理 thread 数の整数半分−1（最低1 job）を上限に並列化し、ccache launcher と既存 CMake build tree の差分依存判定を利用する。MSYS2 の launcher path は CMake cache と同じ形式に正規化し、設定不一致による不要な再configureを避ける。 |
| `bootstrap-toolchain.ps1` / `bootstrap-posix-toolchain.sh` | Windows またはPOSIXのpackage managerからbuild toolchainと依存を取得し、Makefile targetを呼び出すbootstrap入口。Windows は `pacman -Q` で必要 package の不足を確認してから system update を行い、照会エラーは不足と区別して終了する。POSIXでは `bash` から実行する。 |
| `Hermit/platform/windows/public_winhttp_adapter.cpp` | Windows HTTPS の WinHTTP platform adapter。 |
| `Hermit/platform/windows/public_websocket_adapter.cpp` | Windows WebSocket handshake/text-binary frame/session の WinHTTP platform adapter。 |
| `Hermit/platform/posix/public_curl_adapter.cpp` | Linux/macOS libcurl HTTPS request and stream adapter. |


## ヘッダー依存関係
CMake target は toolchain の既定設定を使用します。compiler 固有の intermediate file、debug information、link settings は CMake generator と toolchain file が管理します。

ヘッダーは、共通型、設定型、機能 API の順に依存する構成です。実装 `.cpp` は原則として担当機能の API ヘッダーを起点に参照します。公開 aggregate header は互換入口として残し、production source は必要な機能 header を直接 include します。完全型が不要な境界では前方宣言・opaque type を使い、重い include と template 定義を最小の header/TU に隔離して差分 compile の波及を抑えます。方針の詳細は [`CODE_STYLE.md`](CODE_STYLE.md) を参照してください。

依存関係は Make 記法の `ターゲット: 依存先` で表記します。

```make
types.hpp: errors.hpp value.hpp context.hpp
context.hpp: errors.hpp value.hpp boost/variant.hpp
errors.hpp: <filesystem> <exception> <string> boost/system/error_code.hpp boost/current_function.hpp boost/exception/all.hpp boost/stacktrace.hpp
lru.hpp: context.hpp filesystem.hpp boost/multi_index_container.hpp boost/multi_index/hashed_index.hpp boost/multi_index/sequenced_index.hpp
lru_impl.hpp: lru.hpp config.hpp errors.hpp filesystem.hpp log.hpp nlohmann/json.hpp <cstdint> <filesystem> <ios> <vector>
templates.hpp: context.hpp templates_core.hpp errors.hpp log.hpp boost/lexical_cast.hpp boost/variant/get.hpp
llm_types.hpp: nlohmann/json.hpp boost/describe.hpp
llm_config.hpp: llm_types.hpp <cstdint> <string> <vector>
tg_kc_config.hpp: llm_types.hpp nlohmann/json.hpp boost/describe.hpp
stable_diffusion_config.hpp: tg_kc_config.hpp nlohmann/json.hpp boost/describe.hpp
media_config.hpp: filesystem.hpp <string> <string_view> <vector>
app_types.hpp: <string> <string_view> <vector>
config.hpp: context.hpp lru.hpp app_types.hpp llm_config.hpp tg_kc_config.hpp stable_diffusion_config.hpp media_config.hpp log_types.hpp <optional> <string> <vector>
command_line.hpp: context.hpp <istream> <string> <string_view> <vector>
command_line_models_internal.hpp: command_line.hpp <string_view> boost/program_options/variables_map forward declaration
command_line_text_generation_internal.hpp: command_line.hpp <string_view> boost/program_options/variables_map forward declaration
command_line_comfyui_internal.hpp: command_line.hpp <string> Config forward declaration
command_line_backend_api_internal.hpp: command_line.hpp <string> Config forward declaration
command_line_text_api_internal.hpp: command_line.hpp <optional> <string> Config / Boost.Program_options variables_map forward declarations
command_line_media_internal.hpp: command_line.hpp <optional> <string> Config / Boost.Program_options variables_map forward declarations
command_line_llm_task_internal.hpp: command_line.hpp <optional> <string> Config / Boost.Program_options variables_map forward declarations
command_line_backend_management_internal.hpp: command_line.hpp <optional> <string> Config / Boost.Program_options variables_map forward declarations
command_line_ollama_service_internal.hpp: command_line.hpp <string_view> boost/program_options/options_description.hpp
command_line_vllm_server_options_internal.hpp: <string_view> Config / Boost.Program_options options_description forward declarations
command_line_ollama_generation_options_internal.hpp: Config / Boost.Program_options options_description forward declarations
command_line_stable_diffusion_api_options_internal.hpp: <string_view> Config / Boost.Program_options options_description forward declarations
command_line_vllm_video_options_internal.hpp: <string_view> Config / Boost.Program_options options_description forward declarations
command_line_llamacpp_session_options_internal.hpp: <string_view> Config / Boost.Program_options options_description forward declarations
command_line_comfyui_options_internal.hpp: <string_view> Config / Boost.Program_options options_description forward declarations
command_line_generation_backend_options_internal.hpp: <string_view> Config / Boost.Program_options options_description forward declarations
command_line_legacy_generation_options_internal.hpp: <string_view> Config / Boost.Program_options options_description forward declarations
command_line_sb_editor_internal.hpp: <string> boost/program_options/variables_map forward declaration
command_line_server_internal.hpp: command_line.hpp <string_view> boost/program_options/variables_map forward declaration
command_line_stable_diffusion_api_internal.hpp: command_line.hpp <string_view> boost/program_options/variables_map forward declaration
string_utils.hpp: context.hpp <functional> <string> <string_view> <vector> nlohmann/json.hpp boost/archive/iterators/base64_from_binary.hpp boost/archive/iterators/binary_from_base64.hpp boost/archive/iterators/transform_width.hpp
filesystem.hpp: <filesystem> <functional> <ios> <string> <string_view> <vector>
cu_api.hpp: config.hpp cu_runtime_api.hpp filesystem.hpp public_http_api.hpp nlohmann/json.hpp <string> <string_view>
cu_upload_api.hpp: config.hpp cu_api.hpp filesystem.hpp tcp.hpp nlohmann/json.hpp <string> <string_view>
cu_websocket_api.hpp: filesystem.hpp public_types.hpp <functional> <string> <string_view> Config / CuParameters forward declarations
cu_manage_asset_api_internal.hpp: filesystem.hpp nlohmann/json.hpp public_http_api.hpp <string> Config forward declaration
cu_generation_api.hpp: cu_output_api.hpp public_types.hpp tcp.hpp <string> <string_view> <vector> Config forward declaration
cu_output_api.hpp: public_types.hpp tcp.hpp <chrono> <functional> <string> <vector> Config forward declaration
cu_runtime_api.hpp: public_types.hpp <string> Config / Context / CuParameters forward declarations
sb_api.hpp: sb_runtime_api.hpp nlohmann/json.hpp
sb_runtime_api.hpp: public_types.hpp tcp.hpp <string> <string_view> Config forward declaration
sd_runtime_api.hpp: filesystem.hpp public_types.hpp <string> <string_view> Config forward declaration
sd_gradio_api.hpp: filesystem.hpp public_types.hpp Config forward declaration
sd_api_request_internal.hpp: filesystem.hpp public_types.hpp <map> <string> <string_view> Config forward declaration
parser_types.hpp: context.hpp boost/fusion/include/adapt_struct.hpp boost/optional.hpp boost/variant.hpp
core.hpp: config.hpp app_types.hpp context.hpp stable_diffusion_config.hpp llm_types.hpp
parser.hpp: parser_types.hpp config.hpp templates.hpp boost/spirit/include/qi.hpp
parser_grammar_impl.hpp: parser_internal.hpp
parser_internal.hpp: parser_types.hpp parser_grammar_symbols.hpp parser_lexical_rules.hpp parser_primary_macro_rules.hpp parser_unary_postfix_rules.hpp parser_arithmetic_comparison_rules.hpp parser_assignment_document_rules.hpp
parser_visitor_impl.hpp: parser.hpp errors.hpp templates_core.hpp parser_visitor_types.hpp
parser_visitor_types.hpp: parser.hpp templates_core.hpp
parser_evaluation_internal.hpp: parser.hpp
parser.cpp: parser.hpp parser_internal.hpp parser_grammar_impl.hpp parser_evaluation_internal.hpp builtin.hpp errors.hpp log.hpp
parser_visitors.cpp: parser_visitor_types.hpp parser_evaluation_internal.hpp builtin.hpp log.hpp
parser_expression_operators.cpp: parser_visitor_impl.hpp parser_evaluation_internal.hpp <limits> <vector>
tcp.hpp: <chrono> <cstdint> <functional> <optional> <string_view> boost/asio/io_context.hpp boost/asio/ip/tcp.hpp boost/beast/core.hpp boost/beast/http.hpp
http.hpp: boost/url.hpp
  public_types.hpp: <functional> <chrono> <map> <optional> <string> <string_view> <vector>
public_http_api.hpp: public_types.hpp
public_http_adapter.hpp: public_http_api.hpp tcp.hpp
  platform/windows/public_winhttp_adapter.cpp: platform/platform_http_adapter.hpp public_http_adapter.hpp platform/windows/windows_api.hpp winhttp.h <algorithm> <array> <cctype> <chrono> <cstdint> <memory> <stdexcept> <string> <string_view>
  platform/windows/public_websocket_adapter.cpp: public_websocket_adapter.hpp platform/windows/windows_api.hpp winhttp.h <algorithm> <array> <atomic> <chrono> <cstdint> <exception> <memory> <mutex> <stdexcept> <string> <string_view> <thread> <utility> <vector>
  platform/posix/public_curl_adapter.cpp: platform/platform_http_adapter.hpp public_http_adapter.hpp curl/curl.h <algorithm> <charconv> <cctype> <cstdint> <exception> <limits> <memory> <stdexcept> <string> <string_view> <type_traits> <utility> <vector>
public_websocket_adapter.hpp: public_types.hpp
sd_api.hpp: filesystem.hpp public_types.hpp nlohmann/json.hpp <string> <string_view> Config and StableDiffusionParameters forward declarations
sd_tcp_api.hpp: tcp.hpp filesystem.hpp <string> <string_view> Config forward declaration
generation.hpp: cu_api.hpp cu_generation_api.hpp cu_output_api.hpp cu_runtime_api.hpp cu_upload_api.hpp cu_websocket_api.hpp sb_api.hpp sd_api.hpp sd_gradio_api.hpp sd_tcp_api.hpp
llm.hpp: config.hpp llm_api.hpp llm_json_api.hpp llm_tcp_api.hpp llm_video_types.hpp
llm_api.hpp: app_types.hpp filesystem.hpp public_types.hpp value.hpp <string> <string_view> <vector>
llm_video_types.hpp: nlohmann/json.hpp <string>
llm_json_api.hpp: llm_api.hpp nlohmann/json.hpp
llm_tcp_api.hpp: llm_json_api.hpp tcp.hpp
config.hpp filesystem.hpp media_config.hpp stable_diffusion_config.hpp tcp.hpp public_http_adapter.hpp public_types.hpp nlohmann/json.hpp
builtin.hpp: context.hpp public_types.hpp
log_types.hpp: （標準 C++ のみ）
log.hpp: log_types.hpp <filesystem> <functional> <iosfwd> <memory> <optional> <string_view> boost/log/trivial.hpp（`HERMIT_LOGGING_SOURCE_LOCATION` 有効時のみ boost/log/core.hpp 等）
runtime.hpp: config.hpp filesystem.hpp public_http_adapter.hpp tcp.hpp <string> <string_view>
platform.hpp: boost/predef.h
platform/platform_http_adapter.hpp: public_types.hpp
platform/windows/windows_api.hpp: Windows.h tlhelp32.h
Hermit.hpp: types.hpp llm_types.hpp command_line.hpp string_utils.hpp filesystem.hpp llm_config.hpp stable_diffusion_config.hpp tg_kc_config.hpp config.hpp app_types.hpp media_config.hpp lru.hpp templates.hpp lru_impl.hpp builtin.hpp http.hpp llm.hpp generation.hpp log.hpp runtime.hpp tcp.hpp core.hpp parser_types.hpp parser.hpp boost/spirit/include/qi.hpp
```

実装ファイルの直接依存も次の Make ルールで管理します。

```make
string_utils.cpp: string_utils.hpp config.hpp platform.hpp platform/windows/windows_api.hpp (Windows only) boost/algorithm/string.hpp
string_extra.cpp: llm_tcp_api.hpp config.hpp filesystem.hpp tcp.hpp public_http_adapter.hpp media_config.hpp string_utils.hpp value.hpp errors.hpp log.hpp
log.cpp: log.hpp errors.hpp filesystem.hpp value.hpp
runtime_support.cpp: builtin.hpp runtime.hpp value.hpp boost/algorithm/string.hpp <algorithm> <regex> <string> <string_view>
tcp.cpp: tcp.hpp errors.hpp log.hpp boost/beast/version.hpp
stable-diffusion-webui.cpp: config.hpp sd_api.hpp filesystem.hpp log.hpp errors.hpp string_utils.hpp public_http_api.hpp sd_api_request_internal.hpp <algorithm> <cctype> <chrono> <filesystem> <ios> <iterator> <sstream> <stdexcept> <string> <string_view> <utility> boost/url.hpp nlohmann/json.hpp
sd_tcp_api.cpp: config.hpp filesystem.hpp public_http_adapter.hpp sd_api.hpp sd_tcp_api.hpp string_utils.hpp log.hpp errors.hpp <chrono> <filesystem> <ios> <string> <string_view> nlohmann/json.hpp
sd_api_request.cpp: config.hpp filesystem.hpp public_http_api.hpp sd_api_request_internal.hpp <algorithm> <cctype> <chrono> <filesystem> <map> <stdexcept> <string> <string_view> <utility> boost/url.hpp nlohmann/json.hpp
sd_gradio_api.cpp: config.hpp filesystem.hpp public_http_api.hpp sd_api_request_internal.hpp sd_gradio_api.hpp sd_gradio_api_internal.hpp string_utils.hpp <algorithm> <charconv> <cctype> <chrono> <filesystem> <iterator> <optional> <random> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp
sd_gradio_api_call.cpp: config.hpp filesystem.hpp public_http_api.hpp sd_gradio_api_internal.hpp string_utils.hpp <algorithm> <charconv> <cctype> <filesystem> <iterator> <optional> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp
sd_gradio_api_internal.hpp: filesystem.hpp public_http_api.hpp <string> <string_view> nlohmann/json.hpp
  public_http_adapter.cpp: public_http_adapter.hpp errors.hpp <algorithm> <cctype> <limits> <string> <utility>
public_websocket_adapter.cpp (legacy Visual Studio project only): public_websocket_adapter.hpp <chrono> <exception> <string> <utility> <vector> boost/asio/connect.hpp boost/asio/ip/tcp.hpp boost/asio/steady_timer.hpp boost/beast/core.hpp boost/beast/websocket.hpp
  platform/posix/public_curl_websocket_adapter.cpp: public_websocket_adapter.hpp platform/posix/curl_runtime.hpp tcp.hpp <algorithm> <array> <cerrno> <charconv> <chrono> <cctype> <cstdint> <functional> <limits> <memory> <new> <optional> <poll.h> <stdexcept> <string> <string_view> <utility> <vector> curl/curl.h curl/websockets.h
  platform/posix/public_curl_adapter.cpp: platform/platform_http_adapter.hpp public_http_adapter.hpp platform/posix/curl_runtime.hpp curl/curl.h <algorithm> <charconv> <cctype> <cstdint> <exception> <limits> <memory> <stdexcept> <string> <string_view> <type_traits> <utility> <vector>
sb.cpp: sb_api.hpp config.hpp filesystem.hpp http.hpp tcp.hpp public_http_adapter.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstdint> <stdexcept> <string> <string_view> <utility>
cu.cpp: cu_upload_api.hpp filesystem.hpp http.hpp log.hpp errors.hpp public_http_adapter.hpp string_utils.hpp tcp.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <chrono> <cctype> <cstdint> <filesystem> <iomanip> <random> <sstream> <stdexcept> <string> <string_view> <utility> <vector>
cu_generation.cpp: config.hpp cu_generation_api.hpp cu_websocket_api.hpp tcp.hpp log.hpp errors.hpp public_http_adapter.hpp boost/url.hpp nlohmann/json.hpp <chrono> <string> <string_view> <thread> <vector>
cu_output.cpp: config.hpp cu_output_api.hpp cu_websocket_api.hpp filesystem.hpp tcp.hpp http.hpp runtime.hpp public_http_adapter.hpp errors.hpp boost/url.hpp <algorithm> <chrono> <filesystem> <ios> <string> <vector>
cu_websocket.cpp: config.hpp cu_websocket_api.hpp filesystem.hpp http.hpp public_http_api.hpp public_websocket_adapter.hpp string_utils.hpp <algorithm> <cctype> <chrono> <iterator> <stdexcept> <string> <string_view> <vector> boost/nowide/iostream.hpp boost/url.hpp nlohmann/json.hpp
cu_manage_api.cpp: errors.hpp filesystem.hpp cu_api.hpp cu_asset_api_internal.hpp cu_manage_api_internal.hpp cu_manage_asset_api_internal.hpp cu_manage_validation_internal.hpp http.hpp log.hpp public_http_adapter.hpp string_utils.hpp <algorithm> <cctype> <filesystem> <stdexcept> <string> <string_view> <utility> <vector> boost/url.hpp nlohmann/json.hpp
cu_manage_asset_api.cpp: config.hpp filesystem.hpp cu_api.hpp cu_asset_api_internal.hpp cu_manage_asset_api_internal.hpp cu_manage_validation_internal.hpp http.hpp <algorithm> <cctype> <filesystem> <ios> <stdexcept> <string> <string_view> <utility> <vector> boost/url.hpp nlohmann/json.hpp
command_line.cpp: command_line.hpp command_line_help_internal.hpp command_line_generation_internal.hpp command_line_api_options_internal.hpp command_line_backend_api_internal.hpp command_line_backend_management_internal.hpp command_line_comfyui_internal.hpp command_line_llm_task_internal.hpp command_line_media_internal.hpp command_line_models_internal.hpp command_line_ollama_service_internal.hpp command_line_sb_editor_internal.hpp command_line_server_internal.hpp command_line_stable_diffusion_api_internal.hpp command_line_text_api_internal.hpp command_line_text_generation_internal.hpp config.hpp filesystem.hpp string_utils.hpp log.hpp boost/program_options.hpp boost/nowide/iostream.hpp nlohmann/json.hpp <algorithm> <cmath> <filesystem> <fstream> <memory> <optional> <string> <string_view> <utility> <vector>
command_line_help.cpp: command_line_help_internal.hpp boost/nowide/iostream.hpp boost/program_options.hpp
command_line_backend_management.cpp: command_line_backend_management_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options/variables_map.hpp <optional> <string>
command_line_vllm_server_options.cpp: config.hpp command_line_vllm_server_options_internal.hpp boost/program_options.hpp <cmath> <string> <string_view> <vector>
command_line_ollama_generation_options.cpp: config.hpp command_line_ollama_generation_options_internal.hpp boost/program_options.hpp <cmath> <string>
command_line_stable_diffusion_api_options.cpp: config.hpp command_line_stable_diffusion_api_options_internal.hpp string_utils.hpp boost/program_options.hpp <string> <string_view> <vector>
command_line_vllm_video_options.cpp: config.hpp command_line_vllm_video_options_internal.hpp boost/program_options.hpp <string> <string_view> <vector>
command_line_llamacpp_session_options.cpp: config.hpp command_line_llamacpp_session_options_internal.hpp boost/program_options.hpp <string_view>
command_line_comfyui_options.cpp: config.hpp command_line_comfyui_options_internal.hpp string_utils.hpp boost/program_options.hpp <string> <string_view> <vector>
command_line_generation_backend_options.cpp: config.hpp command_line_generation_backend_options_internal.hpp string_utils.hpp nlohmann/json.hpp boost/program_options.hpp <string> <string_view> <vector>
command_line_legacy_generation_options.cpp: config.hpp command_line_legacy_generation_options_internal.hpp string_utils.hpp boost/algorithm/string.hpp boost/program_options.hpp <string> <string_view> <vector>
command_line_llm_task.cpp: command_line_llm_task_internal.hpp command_line_api_options_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options/variables_map.hpp nlohmann/json.hpp <optional> <string>
command_line_media_routes.cpp: command_line_media_internal.hpp command_line_api_options_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options/variables_map.hpp nlohmann/json.hpp <optional> <string> <string_view>
command_line_text_api.cpp: command_line_text_api_internal.hpp command_line_api_options_internal.hpp command_line_text_generation_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options/variables_map.hpp <optional> <string>
command_line_text_generation.cpp: command_line_text_generation_internal.hpp command_line.hpp config.hpp boost/program_options.hpp boost/nowide/iostream.hpp nlohmann/json.hpp <chrono> <cstddef> <string> <string_view> <vector>
command_line_comfyui.cpp: command_line_comfyui_internal.hpp config.hpp boost/nowide/iostream.hpp nlohmann/json.hpp <string>
command_line_backend_api.cpp: command_line_backend_api_internal.hpp config.hpp boost/nowide/iostream.hpp <string>
command_line_media.cpp: command_line_api_options_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options/variables_map.hpp nlohmann/json.hpp <string> <string_view>
command_line_request_options.cpp: command_line_api_options_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options/variables_map.hpp nlohmann/json.hpp <string_view>
command_line_models.cpp: command_line_models_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options/variables_map.hpp <string>
command_line_stable_diffusion_api.cpp: command_line_stable_diffusion_api_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options/variables_map.hpp nlohmann/json.hpp <exception> <stdexcept> <string>
command_line_ollama_service.cpp: command_line_ollama_service_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options.hpp <algorithm> <string> <string_view>
command_line_sb_editor.cpp: command_line_sb_editor_internal.hpp config.hpp filesystem.hpp boost/program_options.hpp boost/nowide/iostream.hpp nlohmann/json.hpp <string>
command_line_server.cpp: command_line_server_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options.hpp <algorithm> <string> <string_view>
command_line_generation_internal.hpp: command_line.hpp boost/program_options/variables_map forward declaration
command_line_generation.cpp: command_line_generation_internal.hpp config.hpp string_utils.hpp boost/program_options.hpp boost/nowide/iostream.hpp <array> <cmath> <exception> <string> <string_view> <vector>
command_line_options.cpp: command_line.hpp command_line_comfyui_options_internal.hpp command_line_generation_backend_options_internal.hpp command_line_legacy_generation_options_internal.hpp command_line_llamacpp_session_options_internal.hpp command_line_ollama_generation_options_internal.hpp command_line_stable_diffusion_api_options_internal.hpp command_line_vllm_server_options_internal.hpp command_line_vllm_video_options_internal.hpp config.hpp log.hpp string_utils.hpp boost/program_options.hpp nlohmann/json.hpp <string> <vector>
filesystem.cpp: filesystem.hpp config.hpp builtin.hpp string_utils.hpp errors.hpp log.hpp runtime.hpp boost/nowide/fstream.hpp boost/range/algorithm.hpp
runtime_kc_image_dispatch.hpp: public_types.hpp Config forward declaration
runtime_vllm_omni_video_dispatch.hpp: public_types.hpp Config forward declaration
runtime_main.cpp: runtime.hpp runtime_kc_image_dispatch.hpp runtime_llm_image_dispatch.hpp runtime_vllm_omni_video_dispatch.hpp config.hpp filesystem.hpp builtin.hpp llm_tcp_api.hpp cu_generation_api.hpp cu_runtime_api.hpp cu_websocket_api.hpp sb_runtime_api.hpp sd_runtime_api.hpp sd_gradio_api.hpp sd_tcp_api.hpp command_line.hpp log.hpp public_http_adapter.hpp public_websocket_adapter.hpp string_utils.hpp boost/exception/diagnostic_information.hpp boost/nowide/iostream.hpp <exception> <iostream> <stdexcept>
runtime_kc_image_dispatch.cpp: runtime_kc_image_dispatch.hpp config.hpp filesystem.hpp llm_api.hpp boost/nowide/iostream.hpp <filesystem> <ios> <string> <string_view> <vector>
runtime_llm_image_dispatch.cpp: runtime_llm_image_dispatch.hpp config.hpp filesystem.hpp llm_api.hpp boost/nowide/iostream.hpp <filesystem> <ios> <string> <string_view> <vector>
runtime_vllm_omni_video_dispatch.cpp: runtime_vllm_omni_video_dispatch.hpp config.hpp filesystem.hpp llm_api.hpp llm_video_types.hpp public_websocket_adapter.hpp boost/nowide/fstream.hpp boost/nowide/iostream.hpp <filesystem> <ios> <stdexcept> <string> <string_view> <vector>
llm.cpp: llm_http_api_internal.hpp llm_tcp_api.hpp public_http_adapter.hpp config.hpp filesystem.hpp builtin.hpp string_utils.hpp tcp.hpp log.hpp runtime.hpp boost/beast/http.hpp boost/nowide/iostream.hpp nlohmann/json.hpp <algorithm> <chrono> <ios> <stdexcept> <string> <string_view> <utility> <vector>
llm_chat_output.cpp: llm_api.hpp llm_json_api.hpp llm_tcp_api.hpp config.hpp filesystem.hpp builtin.hpp string_utils.hpp log.hpp errors.hpp templates.hpp boost/date_time/posix_time/posix_time.hpp boost/nowide/iostream.hpp nlohmann/json.hpp <algorithm> <cctype> <cstdint> <filesystem> <iomanip> <ios> <locale> <map> <ostream> <sstream> <string> <string_view> <utility>
llm_text_processing.cpp: llm_api.hpp log.hpp <string> <string_view>
llm_model_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <chrono> <cstdint> <string> <string_view> <utility> <vector>
llm_llamacpp_model_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <chrono> <string> <string_view> <utility> <vector>
llm_ollama_model_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp filesystem.hpp nlohmann/json.hpp <algorithm> <chrono> <cstddef> <cstdint> <filesystem> <ios> <stdexcept> <string> <string_view> <utility> <vector>
llm_kc_admin_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cstdint> <map> <stdexcept> <string> <string_view> <utility>
llm_llamacpp_runtime_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <chrono> <cstdint> <stdexcept> <string> <string_view> <utility> <vector>
llm_lora_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <chrono> <cstdint> <stdexcept> <string> <string_view> <utility>
llm_openai_model_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <chrono> <string> <utility>
llm_vllm_server_api.cpp: llm_api.hpp llm_server_internal.hpp llm_vllm_server_validation_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <array> <chrono> <cstdint> <limits> <stdexcept> <string> <string_view> <utility> <vector>
llm_vllm_server_validation.cpp: config.hpp errors.hpp llm_vllm_server_validation_internal.hpp public_http_api.hpp nlohmann/json.hpp <algorithm> <cstdint> <limits> <stdexcept> <string> <string_view> <vector>
llm_health_api.cpp: llm_api.hpp llm_server_internal.hpp public_http_api.hpp config.hpp errors.hpp http.hpp boost/url.hpp nlohmann/json.hpp <chrono> <cmath> <stdexcept> <string> <string_view> <utility>
llm_server_internal.cpp: llm_server_internal.hpp config.hpp errors.hpp public_http_api.hpp <stdexcept>
llm_ollama_cloud_api.cpp: llm_api.hpp public_http_api.hpp config.hpp errors.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <chrono> <cstdint> <string> <string_view> <utility>
llm_native_conversation_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <chrono> <cstddef> <stdexcept> <string> <string_view> <utility>
llm_ollama_native_conversation_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <cstdint> <stdexcept> <string> <string_view> <utility>
llm_decisions_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <string> <utility>
llm_openai_responses_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <chrono> <cstdint> <stdexcept> <string> <string_view> <utility>
llm_anthropic_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <cstdint> <stdexcept> <string> <string_view> <utility>
llm_system_one_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cstdint> <string> <utility>
llm_task_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cstddef> <string> <string_view> <utility>
llm_vllm_task_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <cstdint> <string> <string_view> <utility>
llm_vllm_cohere_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <cstdint> <string> <string_view> <utility>
llm_render_api.cpp: llm_api.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cstddef> <string> <utility>
llm_tg_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cstddef> <string> <string_view> <utility>
llm_embedding_api.cpp: llm_api.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cstddef> <cstdint> <string> <string_view> <utility>
llm_image_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp string_utils.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cctype> <cmath> <stdexcept> <string> <string_view> <utility> <vector>
llm_koboldcpp_image_api.cpp: llm_api.hpp llm_http_api_internal.hpp llm_image_multipart_internal.hpp public_http_api.hpp string_utils.hpp config.hpp errors.hpp filesystem.hpp boost/url/url.hpp nlohmann/json.hpp <algorithm> <chrono> <cctype> <cmath> <filesystem> <stdexcept> <string> <string_view> <utility> <vector>
llm_vllm_omni_image_api.cpp: llm_api.hpp llm_http_api_internal.hpp llm_image_multipart_internal.hpp public_http_api.hpp string_utils.hpp config.hpp errors.hpp filesystem.hpp nlohmann/json.hpp <algorithm> <chrono> <cctype> <cmath> <cstdint> <filesystem> <ios> <limits> <stdexcept> <string> <string_view> <utility> <vector>
llm_image_multipart_internal.cpp: llm_image_multipart_internal.hpp errors.hpp <algorithm> <cctype> <filesystem> <string> <string_view>
llm_image_catalog_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <stdexcept> <string> <utility>
llm_video_api.cpp: llm_api.hpp llm_video_types.hpp llm_video_contract_internal.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp string_utils.hpp boost/url/url.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <filesystem> <ios> <stdexcept> <string> <string_view> <utility> <vector>
llm_video_contract_internal.cpp: llm_video_contract_internal.hpp config.hpp errors.hpp string_utils.hpp nlohmann/json.hpp <algorithm> <cmath> <cstdint> <limits> <set> <string> <string_view> <vector>
llm_video_contract_internal.hpp: nlohmann/json.hpp
llm_video_bodies_api.cpp: llm_api.hpp llm_video_types.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp string_utils.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cmath> <cstdint> <filesystem> <ios> <limits> <map> <set> <stdexcept> <string> <string_view> <utility> <vector>
llm_token_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cstdint> <string> <string_view> <utility>
llm_http_api_internal.hpp: config.hpp filesystem.hpp public_types.hpp <string_view>
llm_server_internal.hpp: Config forward declaration, public_api::HttpRequestData forward declaration
llm_vllm_server_validation_internal.hpp: <cstdint> <string> <string_view> <vector> nlohmann/json.hpp public_http_api.hpp Config forward declaration
llm_http_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp nlohmann/json.hpp <filesystem> <ios>
sb_editor_api.cpp: llm_http_api_internal.hpp public_http_api.hpp config.hpp nlohmann/json.hpp <array> <cmath> <stdexcept> <string> <string_view>
llm_kc_mcp_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp nlohmann/json.hpp <filesystem> <ios> <stdexcept> <string> <string_view>
llm_generation_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <stdexcept> <string> <string_view> <utility>
llm_http_request.cpp: llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <filesystem> <ios> <stdexcept> <string> <string_view> <utility>
llm_http_stream_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp filesystem.hpp nlohmann/json.hpp <algorithm> <cstddef> <cstdint> <filesystem> <ios> <limits> <stdexcept> <string> <string_view>
llm_speech_api.cpp: llm_api.hpp llm_http_api_internal.hpp llm_audio_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cmath> <cstddef> <filesystem> <ios> <stdexcept> <string> <string_view> <utility>
llm_speech_voice_api.cpp: llm_api.hpp llm_audio_internal.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <filesystem> <ios> <stdexcept> <string> <string_view> <utility>
llm_vllm_omni_speech_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp errors.hpp string_utils.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cmath> <cstddef> <cstdint> <exception> <limits> <stdexcept> <string> <string_view> <utility> <vector>
llm_llamacpp_tts_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstdint> <filesystem> <ios> <stdexcept> <string> <string_view> <utility>
llm_music_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <filesystem> <ios> <stdexcept> <string> <utility>
llm_audio_transcription_api.cpp: llm_api.hpp llm_http_api_internal.hpp llm_audio_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp string_utils.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <cstdint> <filesystem> <ios> <stdexcept> <string> <string_view> <utility>
llm_ollama_audio_transcription_api.cpp: llm_api.hpp llm_audio_internal.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp nlohmann/json.hpp <algorithm> <cctype> <cstddef> <stdexcept> <string> <string_view>
llm_audio_internal.hpp: filesystem.hpp <filesystem> <string> <string_view>
llm_image_multipart_internal.hpp: <filesystem> <string> <string_view>
llm_websocket_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <filesystem> <ios> <iterator> <stdexcept> <string> <string_view> <utility> <vector>
llm_realtime_transcription_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp string_utils.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <cstddef> <filesystem> <ios> <stdexcept> <string> <string_view>
llm_omni_speech_stream_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp string_utils.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <cstdint> <iterator> <mutex> <stdexcept> <string> <string_view> <utility> <vector>
llm_video_stream_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp config.hpp filesystem.hpp errors.hpp string_utils.hpp nlohmann/json.hpp <algorithm> <chrono> <cmath> <cstdint> <filesystem> <ios> <limits> <optional> <stdexcept> <string> <string_view> <utility> <vector>
llm_openpi_api.cpp: llm_api.hpp llm_http_api_internal.hpp public_websocket_adapter.hpp config.hpp filesystem.hpp errors.hpp string_utils.hpp nlohmann/json.hpp <cstddef> <cstdint> <limits> <set> <stdexcept> <string> <string_view> <utility> <vector>
llm_openpi_messagepack_internal.cpp: llm_openpi_messagepack_internal.hpp nlohmann/json.hpp <cstddef> <cstdint> <stdexcept> <string_view> <vector>
llm_openpi_messagepack_internal.hpp: nlohmann/json.hpp <cstdint> <string_view> <vector>
builtin.cpp: builtin.hpp config.hpp filesystem.hpp string_utils.hpp llm.hpp parser.hpp templates.hpp errors.hpp boost/date_time/posix_time/posix_time.hpp boost/lexical_cast.hpp boost/nowide/cstdlib.hpp boost/nowide/iostream.hpp
builtin_path.cpp: builtin.hpp templates.hpp
builtin_environment.cpp: builtin.hpp templates.hpp boost/nowide/cstdlib.hpp
builtin_input.cpp: builtin.hpp boost/date_time/posix_time/posix_time.hpp boost/nowide/iostream.hpp boost/predef.hpp
builtin_llm.cpp: builtin.hpp llm_api.hpp config.hpp string_utils.hpp templates.hpp
core.cpp: core.hpp templates.hpp lru_impl.hpp
main.cpp: runtime.hpp
```

### 残存する集約責務と依存

| 実装 | 現状 | 追加分割を保留する理由 |
| --- | --- | --- |
| `builtin.cpp` | 機能別ヘッダーと Boost の直接依存 | 組み込みマクロ、parser 評価、LLM 呼び出し、プロセス実行を直接参照し、`Hermit.hpp` 依存を除去済み。 |
| `command_line.cpp` | `command_line.hpp`, feature internal headers, `config.hpp`, `filesystem.hpp`, `log.hpp`, `string_utils.hpp`, Boost.Program_options, nlohmann/json | CLI/INI parse、Config merge、general routing と validation を担当する。generation、text API、media、LLM task、ComfyUI、generic backend API など command-specific routing は private helper TUs へ分離した。 |
| `command_line_generation.cpp` | `command_line_generation_internal.hpp`, `command_line.hpp`, `config.hpp`, `string_utils.hpp`, Boost.Program_options, Boost.Nowide, `<array>`, `<cmath>`, `<exception>`, `<string>`, `<string_view>`, `<vector>` | generation backend validation/config mapping を Parse 本体から切り離し、backend-specific changes の差分再コンパイル範囲を狭める。 |
| `command_line_text_generation.cpp` | `command_line_text_generation_internal.hpp`, `command_line.hpp`, `config.hpp`, Boost.Program_options, Boost.Nowide, nlohmann/json, `<chrono>`, `<cstddef>`, `<string>`, `<string_view>`, `<vector>` | generation options の request mapping を parser本体から隔離し、backend-specific mapping changes の差分再コンパイル範囲を狭める。 |
| `command_line_comfyui.cpp` | `command_line_comfyui_internal.hpp`, `config.hpp`, Boost.Nowide, nlohmann/json | ComfyUI request options と action-specific validation を parser本体から隔離する。 |
| `command_line_backend_api.cpp` | `command_line_backend_api_internal.hpp`, `config.hpp`, Boost.Nowide | generic backend API action validation を parser本体から隔離する。 |
| `command_line_text_api.cpp` | text API internal headers, `config.hpp`, Boost.Nowide, Boost.Program_options variables_map, `<optional>`, `<string>` | native/OpenAI-compatible/Anthropic request operation の action validation と Config dispatch を parser本体から隔離する。 |
| `command_line_media_routes.cpp` | media internal/API options headers, `config.hpp`, Boost.Nowide, Boost.Program_options variables_map, nlohmann/json, `<optional>`, `<string>`, `<string_view>` | music/voice/audio/speech validation と command mode dispatch を parser本体から隔離する。 |
| `command_line_llm_task.cpp` | LLM task/API options internal headers, `config.hpp`, Boost.Nowide, Boost.Program_options variables_map, nlohmann/json, `<optional>`, `<string>` | LLM task-specific validation と command mode dispatch を parser本体から隔離する。 |
| `command_line_backend_management.cpp` | backend management internal header, `config.hpp`, Boost.Nowide, Boost.Program_options variables_map, `<optional>`, `<string>` | health と LoRA の backend routing validation を parser本体から隔離する。 |
| `command_line_models.cpp` | `command_line_models_internal.hpp`, `config.hpp`, Boost.Nowide, Boost.Program_options | backend ごとの models action validation、既定 port、route/mode dispatch を担当する。全既存 model 操作を保持する。 |
| `command_line_ollama_service.cpp` | `command_line_ollama_service_internal.hpp`, `config.hpp`, Boost.Program_options | Ollama usage/balance, cloud status, account show/signout/encoded-key disconnect, blobs, hosted/local web operation の option validation と接続先・command mode 設定を担当する。 |
| `command_line_sb_editor.cpp` | `command_line_sb_editor_internal.hpp`, `config.hpp`, `filesystem.hpp`, Boost.Program_options, nlohmann/json | Style-Bert-VITS2 Editor version/text/synthesis/dictionary operation を method・path・body・port 設定へ変換する。Editor 固有 request rules と汎用 CLI routing を分離する。 |
| `command_line_server.cpp` | `command_line_server_internal.hpp`, `config.hpp`, Boost.Program_options | llama.cpp server status、vLLM action の option validation と port・command mode 設定を担当する。 |
| `command_line_stable_diffusion_api.cpp` | `command_line_stable_diffusion_api_internal.hpp`, `config.hpp`, Boost.Nowide, Boost.Program_options, nlohmann/json | Stable Diffusion API action allowlist、option compatibility、request/body validation と command mode dispatch を担当する。 |
| `core.cpp` | `core.hpp`, `templates.hpp`, `lru_impl.hpp` | 基盤 API、コンテキスト、値変換、モード変換を実装。LRU のテンプレート実体と JSON/filesystem 永続化は専用実装ヘッダーへ分離済み。 |
| `parser.cpp` | 標準ヘッダー + `parser.hpp` + `parser_internal.hpp` + `parser_grammar_impl.hpp` + `parser_evaluation_internal.hpp` + builtin/errors/log API | Spirit grammar 構築と非テンプレート AST 評価境界を参照する。評価 visitor 実装は別翻訳単位へ分離。 |
| `parser_visitors.cpp` | `parser_visitor_types.hpp`, `parser_evaluation_internal.hpp`, `builtin.hpp`, `log.hpp` | AST node・placeholder・macro evaluation visitor。演算子 template 実装を include せず、真偽評価と operator dispatch は専用 TU に委譲する。`templates_core.hpp` は visitor type header の内部依存。 |
| `parser_expression_operators.cpp` | `parser_visitor_impl.hpp`, `parser_evaluation_internal.hpp`, `<limits>`, `<vector>` | 代入・論理・比較・算術・prefix/suffix operator の式評価と Boost.Variant visitor instantiation、および visitor が共有する operator implementation を所有する。 |
| `llm.cpp` | `llm_http_api_internal.hpp`, `llm_tcp_api.hpp`, `public_http_adapter.hpp`, `config.hpp`, `filesystem.hpp`, `builtin.hpp`, `string_utils.hpp`, `tcp.hpp`, `log.hpp`, `runtime.hpp`, Boost.Beast, Boost.Nowide, nlohmann/json | Completion request、token count、TCP compatibility executor. |
| `llm_chat_output.cpp` | `llm_api.hpp`, `llm_json_api.hpp`, `llm_tcp_api.hpp`, `config.hpp`, `filesystem.hpp`, `builtin.hpp`, `string_utils.hpp`, `log.hpp`, `errors.hpp`, `templates.hpp`, Boost.DateTime/Nowide, nlohmann/json | Multimodal chat message construction, conversation history persistence and chat output. |
| `llm_text_processing.cpp` | `llm_api.hpp`, `log.hpp`, `<string>`, `<string_view>` | Response section marker removal. |
| `stable-diffusion-webui.cpp` | `config.hpp`, `sd_api.hpp`, `filesystem.hpp`, `log.hpp`, `errors.hpp`, `string_utils.hpp`, `public_http_api.hpp`, Boost.URL | Stable Diffusion request composition と typed/raw HTTP execution を担当する。Generic API request builder、Gradio execution、従来 TCP compatibility overload は各専用 TU へ分け、aggregate `generation.hpp` と Beast/TCP transport adapter を実装依存から除外する。 |
| `sd_tcp_api.cpp` | `config.hpp`, `filesystem.hpp`, `sd_api.hpp`, `sd_tcp_api.hpp`, `tcp.hpp`, `log.hpp`, `errors.hpp`, `string_utils.hpp`, nlohmann/json | Stable Diffusion の旧 TCP request executor overload と既定 TCP transport adapter を担当する。 |

上記は責務と依存が現時点で凝集している。さらなる分割は内部 API 再設計を伴うため、差分ビルド計測で効果が確認できる場合に行う。

依存方向は、原則として `共通型 → 設定型 → 機能 API → 実装` とし、機能ヘッダーから実装 `.cpp` をインクルードしません。

すべての分割ヘッダーは専用の include guard を持ちます。Windows 固有 API は `platform/windows/` に隔離し、共通 `platform.hpp` は OS 検出だけを提供します。CLI の実装と private helper は `Hermit/cli/` にまとめ、公開の `command_line.hpp` は共通 include root に残します。
