# Hermit 技術仕様書
この文書は現行実装の技術的な振る舞い、構成、公開 CLI と設定仕様を記録します。実装と test が現行挙動の根拠となり、CLI option 登録・consumer 照合は [`CLI_OPTION_INVENTORY.md`](CLI_OPTION_INVENTORY.md) にあります。backend が提供する API operation の網羅性・upstream 契約・対応状態は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) を唯一の正本とし、本書では operation 一覧や対応状態を管理しません。各資料の責任範囲は [`README.md`](README.md) を参照してください。

## 内容

- [ビルド構成](#ビルド構成)
- [ファイル構成](#ファイル構成)
- [アプリケーション固有用語](#アプリケーション固有用語)
- [ヘッダー依存関係](#ヘッダー依存関係)
- [起動コマンドと設定](#起動コマンドと設定)
- [マクロ言語](#マクロ言語)
- [コードブロック・ファイルとログ](#コードブロック抽出とファイル名のパストラバーサル防止)
- [サーバープロセス制御](#サーバープロセス制御)
- [関連する正本](#関連する正本)

## 概要

Hermit は、ローカルまたはネットワーク上の生成 AI server を CLI から利用する C++20 アプリケーションです。テキスト・画像・音声の生成、macro 評価、反復・段階生成、HTTP API と成果物保存を提供します。現在の開発・検証対象は Windows x64 です。Linux/macOS 向け adapter と bootstrap は source に残していますが、環境準備および build/runtime 検証はユーザー指示により無期限保留です。詳細は [`DEVELOPMENT_PLAN.md`](DEVELOPMENT_PLAN.md) と [`ISSUES.md`](ISSUES.md) の ISS-040 を参照してください。

## ビルド構成

`CMakeLists.txt` が build configuration の正本です。CMake 3.20 以降、C++20 と GCC/Clang で `hermit_core`、`hermit`、module ごとの test executable を構成します。Boost (`program_options`, `url`, 
owide`, `stacktrace`, `log`, `process`, `filesystem`) は CMake package discovery を使います。Linux/macOS target は libcurl 7.86 以降を使い、Windows system libraries は Windows target にだけ link します。vcpkg は任意で、CMake toolchain file を指定して利用できます。

`Makefile` は app と test を同じ CMake build tree に構成し、test executable を通常の app build から除外して `hermit_core` を共有します。Windows toolchain は `bootstrap-toolchain.ps1` が管理します。Debian/Ubuntu と macOS 用 `bootstrap-posix-toolchain.sh` および OS ごとの adapter は source に保持しますが、実行環境の用意と検証は無期限保留です。Windows adapter は `Hermit/platform/windows/`、将来の POSIX adapter は `Hermit/platform/posix/` にあります。POSIX WebSocket/WSS は libcurl を使う設計です。macOS build workflow は Homebrew curl の link 確認を定義していますが、POSIX 実行は現在の検証対象外です。

Visual Studio solution は削除済みです。残存する Visual Studio project files と `.vsconfig` は supported workflow では使いません。Windows x64/MSYS2/GCC の build/test が現行の検証経路です。POSIX の compiler/build/runtime matrix は無期限保留です。依存と license は [`DEPENDENCIES.md`](DEPENDENCIES.md)、build/test の実行方法は [`TESTING.md`](TESTING.md)、性能計測の方法と結果は [`../build-profile/README.md`](../build-profile/README.md) を参照してください。

## ファイル構成

`hermit_test_core` は共通 process/context/utility、`hermit_test_core_cli` は CLI/INI、`hermit_test_core_runtime` は backend API dispatch と runtime orchestration の CTest module です。元の Google Test suite/case 名と filter は維持します。各 module の実行方法は [`TESTING.md`](TESTING.md) を参照してください。

| ファイル | 概要 |
| --- | --- |
| `Hermit/Hermit.hpp` | 公開型、設定、名前空間 API、テンプレート実装、共通マクロを定義するヘッダー。 |
| `Hermit/errors.hpp` | PascalCase の Hermit 例外階層、`ThrowException` / `ThrowNestedException` と Boost error_info 型別名。HTTP 実装の Boost.Beast 型は公開せず、Boost.System のエラーコードと整数ステータスを使用。 |
| `Hermit/value.hpp` | 透過コンテナ別名、`StringHash`、`StringMap` / `StringViewMap` / unordered 版の文字列キー用コンテナ。 |
| `Hermit/platform.hpp` | `BOOST_OS_*` platform detection macros only; Windows SDK headers are excluded. |
| `Hermit/platform/platform_http_adapter.hpp` | Internal interface for OS-specific secure HTTP executors. |
| `Hermit/platform/platform_process_adapter.hpp` | Internal interface for OS-specific process enumeration and termination. |
| `Hermit/platform/windows/windows_api.hpp` | Windows SDK headers and macro isolation for Windows-only translation units. |
| `Hermit/platform/posix/public_curl_adapter.cpp` | libcurl-based Linux/macOS HTTPS transport with TLS verification and response streaming. |
| `Hermit/platform/posix/process_control.cpp` | Linux `/proc` and macOS libproc process lookup with POSIX termination signals. |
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
| `Hermit/aux_config.hpp` | PNG パラメーターとサーバープロセス設定型。 |
| `Hermit/llm_config.hpp` | 共通 LLM backend 名、生成/会話/task 設定と model/API target、および `OllamaParameters`、`VllmServerParameters`、`VllmOmniVideoParameters`（video job・stream event/control file）、`VllmOmniDuplexParameters`（response count と session resume credentials/cursor）、`LlamaCppParameters` の provider-owned operation 設定型。 |
| `Hermit/media_config.hpp` | Style-Bert-VITS2 `SbParameters` は server/editor 接続、音声設定、output と editor dictionary word UUID を保持する。ComfyUI `CuParameters` と画像情報型 `ImageInfo` は ComfyUI 設定、filesystem `FileReader` による画像/userdata/API body 読込注入境界、generic HTTP/WebSocket/API path 設定、asset UUID/BLAKE3 hash を保持する。 |
| `Hermit/stable_diffusion_config.hpp` | Stable Diffusion WebUI の mode、共通、text-to-image、image-to-image 設定型、生成 request の追加 JSON fields、API action/options/response header 表示、Gradio API info/queue status/reset/dependency index/API name/file input/output directory/session/path prefix。image-to-image 専用 seed resize 値は `-1` を既定値とし、未指定時は共通値を使う。 |
| `Hermit/tg_kc_config.hpp` | Text Generation Web UI / KoboldCpp / OpenAI 互換 LLM server の設定型（`TgParameters`、`KcParameters`、`AdetailerParameters`、`AlwaysOnScripts` など）・要求応答 adapter。provider 固有の管理 credential、billing query、生成設定は各 provider 型が所有する。 |
| `Hermit/config.hpp` | 全バックエンド設定を束ねる実行時構成型 `Config`。共通 HTTP 接続先/credential は `BackendConnectionParameters`、portable text generation overrides は `TextGenerationOptions`、Ollama/vLLM/llama.cpp 固有設定は各 provider parameters が所有する。vLLM-Omni duplex は `vllm_omni_duplex` に応答数と再接続設定を保持する。ログレベルは Boost.Log 非依存の `log::SeverityLevel` で保持する。 |
| `Hermit/builtin.hpp` | PascalCase の組み込み macro callback、macro context、file reader / environment / process runner / generated・summary LLM HTTP executor の注入 API。登録される macro key は外部文法として小文字を維持する。 |
| `Hermit/http.hpp` | URL パラメーター設定テンプレート `UrlParamsSetter`。 |
| `Hermit/llm.hpp` | 互換集約用入口（`llm_api.hpp`、`llm_json_api.hpp`、`llm_tcp_api.hpp` を含む）。 `Completions` / `ChatCompletions`、`ListModels`、OpenAI-compatible `ListOpenaiModels` / `GetOpenaiModel`、llama.cpp / Ollama OpenAI-compatible speech、TG audio transcription、Ollama and KoboldCpp native-compatible chat/generate JSON/NDJSON streaming and System One、Ollama account/cloud-status/model-recommendation/health/blob/web-search/web-fetch operations、llama.cpp chat-template application / completion control / LoRA management / rerank / audio transcription and Realtime transcription, Ollama と vLLM の audio transcription/translation multipart API・Realtime transcription / rerank / pooling / classification / score / generative scoring / renderer / derenderer / LoRA management / Cohere Chat / Embed API、vLLM-Omni full-duplex session、OpenPI binary MessagePack policy session と video streaming input/output、segmentation/depth/bodies result and job lifecycle、embedding・model lifecycle・汎用 HTTP streaming（file reader 注入 overload を含む）・WebSocket handshake/frame/session API、コードブロック処理 API。 |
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
| `Hermit/runtime.hpp` | `Iterate`、seed、process launch/termination、差し替え可能な port connector・process launcher・process terminator・生成物 writer・SD/SB HTTP executor と画像 reader、アプリケーション実行 API。 |
| `Hermit/runtime_kc_image_dispatch.hpp` | KoboldCpp image service CLI dispatch の内部宣言。`Config` を前方宣言し、HTTP executor 型だけを使う。 |
| `Hermit/runtime_llm_image_dispatch.hpp` | LLM image generation/edit/segmentation CLI dispatch の内部宣言。`Config` は前方宣言し、HTTP/stream executor 型を使う。 |
| `Hermit/runtime_vllm_omni_video_dispatch.hpp` | vLLM-Omni video CLI dispatch の内部関数宣言。`Config` を前方宣言し、HTTP executor 型だけを公開する。 |
| `Hermit/core.hpp` | コマンド・モード変換、`ValueToString` / `ValueReferenceToString`、基盤処理の公開宣言。 |
| `Hermit/png.hpp` | `png_text` 名前空間の PNG tEXt `ExtractParameters` API。 |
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
| `Hermit/platform/platform_process_adapter.hpp` | runtime orchestration と OS 固有の process control 実装を結ぶ内部 interface。 |
| `Hermit/platform/windows/public_winhttp_adapter.cpp` | WinHTTP による Windows HTTPS request / streaming transport。OS の既定証明書検証を使う。 |
| `Hermit/platform/windows/public_websocket_adapter.cpp` | WinHTTP による Windows `ws://` / `wss://` upgrade、text/binary frame、duplex session transport。secure request は Windows の既定証明書検証を使う。 |
| `Hermit/platform/posix/public_curl_adapter.cpp` | libcurl による Linux/macOS HTTPS request / response streaming。証明書と hostname の検証は libcurl TLS backend が行う。 |
| `Hermit/platform/posix/public_curl_websocket_adapter.cpp` | libcurl 7.86 以降による Linux/macOS `ws://` / `wss://` handshake、text/binary frame、duplex session transport。TLS certificate verification は選択された libcurl TLS backend が行う。 |
| `Hermit/platform/posix/curl_runtime.hpp` | POSIX HTTP と WebSocket adapter が共有する libcurl global initialization。 |
| `Hermit/platform/posix/process_control.cpp` | Linux `/proc` と macOS libproc から実行ファイル path を照合し、SIGTERM を送る process adapter。 |
| `Hermit/public_websocket_adapter.hpp` | Beast 型を公開せず、handshake-only executor、bounded text-frame executor、text/binary duplex session executor の共通契約を提供する。CMake はWindowsで WinHTTP platform adapter、POSIXでlibcurl adapterを選択する。 |
| `Hermit/public_websocket_adapter.cpp` | 旧Beast adapter実装。CMake/Makefileのsupported buildでは選択せず、過去のVisual Studio project files用に残す。 |
| `test/test_public_api.cpp` | 軽量公開 API と型消去契約、HTTP response header 保持、Windows WinHTTP/POSIX libcurl loopback WebSocket Upgrade/frame/fragment/session契約、POSIX HTTPS authority検証、process no-match 契約テスト。 |
| `Hermit/builtin.cpp` | 組み込みマクロと動的変数の設定。 |
| `Hermit/builtin_expand.cpp` | parser による macro 展開境界。 |
| `Hermit/builtin_registry.cpp` | builtin マクロ登録と引数数検証。 |
| `Hermit/builtin_path.cpp` | `root`、`parent`、`stem`、`extension` のパス操作マクロ。 |
| `Hermit/builtin_environment.cpp` | `getenv`、`setenv` と環境アクセサー境界。 |
| `Hermit/builtin_process.cpp` | `exec` と Boost.Process/Asio のプロセス実行境界。 |
| `Hermit/builtin_input.cpp` | 日時マクロ、対話入力判定、標準入力読み取り。 |
| `Hermit/builtin_llm.cpp` | `generated`／`summary` の LLM 呼び出しマクロ。 |
| `Hermit/png.cpp` | PNG署名・IHDR・chunk長を検証してtEXtメタデータを挿入・抽出。 |
| `Hermit/tcp.cpp` | TCP 接続確認とサーバー待機。 |
| `Hermit/filesystem.cpp` | ファイル読み書き、パス解決、プロンプトファイル処理。 |
| `Hermit/llm.cpp` | Completions request、token count、通常 completion output。 |
| `Hermit/llm_chat_output.cpp` | Chat Completions の multimodal message 構築、会話履歴 file read/write、chat output と UUID/file-name generation。 |
| `Hermit/llm_text_processing.cpp` | Markdown code block、reasoning marker の parse・出力・除去。 |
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
| `Hermit/llm_http_stream_api.cpp` | 汎用 HTTP stream forwarding と TG/vLLM/Ollama OpenAI-compatible completion、llama.cpp versioned/unversioned OpenAI-compatible completion aliases、multipart typed requests 用 OpenAI Chat Completions SSE validation executor、llama.cpp router model SSE、vLLM diarized transcription SSE の契約検証。completion stream の `continuous_usage_stats` は vLLM で検証し、公式 schema が `include_usage` のみを定義する Text Generation Web UI/LM Studio/Ollama では request transport 前に拒否、KoboldCpp/llama.cpp では caller extension として転送する（per-frame usage は保証しない）。`stream_options` の usage boolean は 
ull` を `false` として扱う。 |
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
| `Hermit/cli/command_line.cpp` | CLI/INI の parsing、general command routing、設定後処理。generation validation/config dispatch、command-line tokenization、text/media/task、backend management、ComfyUI/backend API option routing は private helper 翻訳単位へ分離する。 |
| `Hermit/cli/command_line_generation_internal.hpp` | Generation command validation/configuration の private boundary。Config と Boost.Program_options variables_map は forward declaration。 |
| `Hermit/cli/command_line_generation.cpp` | Generation backend の選択、generation-specific option validation、および Config mapping。 |
| `Hermit/cli/command_line_tokenize.cpp` | Boost.Tokenizer を使った public command-line argument tokenizer。tokenizer 依存を parser本体から隔離する。 |
| `Hermit/cli/command_line_generation.cpp` | `command_line_generation_internal.hpp`, `command_line.hpp`, `config.hpp`, `string_utils.hpp`, Boost.Program_options, Boost.Nowide, `<array>`, `<cmath>`, `<exception>`, `<string>`, `<string_view>`, `<vector>` | generation backend validation/config mapping を Parse 本体から切り離し、backend-specific changes の差分再コンパイル範囲を狭める。 |
| `command_line_tokenize.cpp` | `command_line.hpp`, Boost.Tokenizer, `<string>`, `<string_view>`, `<vector>` | command-line tokenizer dependency を単独 TU に閉じ込める。 |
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
| `Hermit/cli/command_line_server.cpp` | server start/stop、KoboldCpp local shutdown/properties、llama.cpp slots/metrics/properties、vLLM server operations の validation と Config dispatch。 |
| `Hermit/cli/command_line_stable_diffusion_api.cpp` | Stable Diffusion WebUI API action 群の CLI validation と Config dispatch。全 action と method/path/body rules を保持する。 |
| `Hermit/cli/command_line_options.cpp` | Boost.Program_options の共通 CLI/INI option schema と command-specific option group の選択。Text Generation Web UI/KoboldCpp generation・vLLM server/readiness・vLLM-Omni video・llama.cpp slot/stream/realtime speech・Ollama native generation・Stable Diffusion/Style-Bert-VITS2 generation・Stable Diffusion API・ComfyUI schema は専用 TU へ委譲する。vLLM-Omni full-duplex は `speech duplex` leaf に WebSocket events と response count を登録し、OpenPI policy session は `robot-policy session` leaf で request JSON と connection headers/auth を受け取る。ComfyUI generic request は `comfyui-api-method/path/options/body-file/content-type/headers/raw-response`、route prefix は `comfyui-api-prefix`。Style-Bert-VITS2 Editor dictionary update/delete は `style-bert-vits2-editor-word-id` を使う。SD の `stable-diffusion-api-show-response-headers` は generic request の応答 header を stderr へ表示する。 |
| `Hermit/cli/command_line_help_internal.hpp` | CLI usage/help renderer の private declaration。Boost.Program_options options_description は forward declaration。 |
| `Hermit/cli/command_line_help.cpp` | CLI の static usage guide と dynamic options_description を Nowide stdout へ描画する。 |
| `Hermit/string_utils.cpp` | 文字列変換・分割・URL 関連の共通処理。 |
| `Hermit/string_extra.cpp` | 追加の文字列整形・エンコード処理。 |
| `Hermit/log.cpp` | ログ出力とログレベル制御。 |
| `Hermit/process.cpp` | Cross-platform process launch, port wait, and process-runner injection boundary. |
| `Hermit/iteration.cpp` | seed 設定、process lifecycle、generation/output、generation iteration を担当する。CLI command dispatch は `runtime_main.cpp` へ分離する。 |
| `Hermit/runtime_main.cpp` | CLI parse 後の dispatch、backend handler 選択、HTTP/WebSocket executor の構成と error boundary。image/video handler 本体は delegated TU に委譲する。 |
| `Hermit/runtime_kc_image_dispatch.cpp` | KoboldCpp image upscale/batch, interrogation, progress/result/options and sampler/upscaler/model/scheduler listing dispatch. Owns image output filename handling. |
| `Hermit/runtime_llm_image_dispatch.cpp` | KoboldCpp/vLLM-Omni image generation, editing, segmentation dispatch and generated image output persistence. |
| `Hermit/runtime_vllm_omni_video_dispatch.cpp` | vLLM-Omni video command dispatch、streaming output, depth/body result persistence, and video file output. Keeps video result types and Nowide file stream implementation out of the runtime coordinator. |
| `Hermit/main.cpp` | Windows エントリーポイント。 |
| `test/test_main.cpp` | Google Test runner entry point. |
| `test/test_core.cpp` | CMake module anchor for the `hermit_test_core` executable. |
| `test/core/foundation_cache.cpp` | LRU cache and persistence contracts in `hermit_test_core`. |
| `test/core/foundation_cli.cpp` | PNG extraction command integration contract in `hermit_test_core`. |
| `test/core/foundation_context.cpp` | Context ownership, inheritance, and typed value contracts in `hermit_test_core`. |
| `test/core/foundation_media.cpp` | Image loading and log-severity mapping contracts in `hermit_test_core`. |
| `test/core/foundation_modes.cpp` | Public command/backend mode and request-target conversions in `hermit_test_core`. |
| `test/core/foundation_process.cpp` | Injected process and port-wait contracts in `hermit_test_core`. |
| `test/core/foundation_utilities.cpp` | String, value, and PNG utility contracts in `hermit_test_core`. |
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
| `test/test_builtin.cpp` | builtin の依存性注入テスト。 |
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
| `Hermit/platform/windows/process_control.cpp` | Windows process enumeration and termination adapter. |
| `Hermit/platform/posix/public_curl_adapter.cpp` | Linux/macOS libcurl HTTPS request and stream adapter. |
| `Hermit/platform/posix/process_control.cpp` | Linux/macOS process path matching and SIGTERM adapter. |

## アプリケーション固有用語

| 用語 | 意味 | 関連実装・設定 |
| --- | --- | --- |
| command / backend | サブコマンドで操作を選択し、backend 操作では `--backend` で接続先を指定する。`server start\|stop` と `png extract` は backend option を受け付けない。 | `generate --backend <...>`、`server start\|stop`、`server shutdown --backend koboldcpp`、`png extract` |
| text-generation-webui / koboldcpp / lm-studio / llama-cpp / vllm / ollama | Text Generation Web UI、KoboldCpp、OpenAI 互換 LLM server 3種、Ollama native API と KoboldCpp Ollama-compatible API のテキスト生成モード。 | `CommandMode`、`LlmBackendParameters` |
| stable-diffusion-webui / style-bert-vits2 / comfyui | Stable Diffusion 画像生成・`stable-diffusion-api` 操作 / Style-Bert-VITS2 / ComfyUI の連携モード。 | `command_mode` |
| LLM | 大規模言語モデル。テキスト生成の接続先。 | `--backend`, `--model`, `--prompt` |
| Completions | prompt 文字列を送る生成 API。 | `--generation-mode completions` |
| Chat Completions | messages 配列と会話履歴を使う生成 API。 | `--generation-mode chat-completions` |
| prompt | 生成要求としてバックエンドへ渡す入力文。 | `--prompt`, `--stable-diffusion-webui-prompt` など |
| generation prefix / suffix | 生成前後に自動付加する文字列。 | `--generation-prefix`, `--generation-suffix` |
| macro | prompt 内で展開される変数記法。 | `--variable`, 組み込みマクロ |
| context | マクロ名と値を保持する実行時環境。 | `context`, `cfg.ctx` |
| N | 現在の反復番号（1 始まり）。 | 組み込み変数 `N` |
| token count | prompt のトークン数。上限超過時の分割・継続判定に使う。 | `--token-count-target` |
| LRU cache | 生成済み入力・応答を保存して再利用するキャッシュ。 | backend の server-side 機能。slot cache は `slot-cache` command から操作する。 |
| base path | 相対パスを解決する基準ディレクトリ。 | `--path-base` |
| server process command | サーバー実行ファイルを起動して readiness を待つ、または終了する操作。 | `server start`, `server stop` |
| tEXt parameters | PNG の tEXt チャンクに保存された生成パラメーター。 | `extract-png-parameters` |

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
stable_diffusion_config.hpp: aux_config.hpp tg_kc_config.hpp nlohmann/json.hpp boost/describe.hpp
media_config.hpp: filesystem.hpp <string> <string_view> <vector>
aux_config.hpp: <string>
app_types.hpp: <string> <string_view> <vector>
config.hpp: context.hpp lru.hpp app_types.hpp llm_config.hpp tg_kc_config.hpp stable_diffusion_config.hpp media_config.hpp aux_config.hpp log_types.hpp <optional> <string> <vector>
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
runtime.hpp: config.hpp filesystem.hpp public_http_adapter.hpp tcp.hpp <filesystem> <functional> <string> <string_view> <vector>
platform.hpp: boost/predef.h
platform/platform_http_adapter.hpp: public_types.hpp
platform/platform_process_adapter.hpp: <cstddef> <filesystem>
platform/windows/windows_api.hpp: Windows.h tlhelp32.h
platform/windows/process_control.cpp: platform/platform_process_adapter.hpp platform/windows/windows_api.hpp boost/algorithm/string.hpp boost/scope/defer.hpp
platform/posix/process_control.cpp: platform/platform_process_adapter.hpp <charconv> <csignal> <filesystem> <string> <system_error> <vector> unistd.h libproc.h (macOS)
png.hpp: <string> <string_view>
Hermit.hpp: types.hpp llm_types.hpp command_line.hpp string_utils.hpp filesystem.hpp aux_config.hpp llm_config.hpp stable_diffusion_config.hpp tg_kc_config.hpp config.hpp app_types.hpp media_config.hpp lru.hpp templates.hpp lru_impl.hpp builtin.hpp http.hpp llm.hpp generation.hpp log.hpp runtime.hpp tcp.hpp png.hpp core.hpp parser_types.hpp parser.hpp boost/spirit/include/qi.hpp
```

実装ファイルの直接依存も次の Make ルールで管理します。

```make
png.cpp: png.hpp errors.hpp
string_utils.cpp: string_utils.hpp config.hpp platform.hpp platform/windows/windows_api.hpp (Windows only) boost/algorithm/string.hpp
string_extra.cpp: llm_tcp_api.hpp config.hpp filesystem.hpp tcp.hpp public_http_adapter.hpp media_config.hpp string_utils.hpp value.hpp errors.hpp log.hpp
log.cpp: log.hpp errors.hpp filesystem.hpp value.hpp
process.cpp: runtime.hpp app_types.hpp value.hpp log.hpp platform.hpp command_line.hpp builtin.hpp boost/algorithm/string.hpp boost/asio/io_context.hpp boost/asio/ip/tcp.hpp boost/process/v2/*.hpp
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
command_line_tokenize.cpp: command_line.hpp boost/tokenizer.hpp <string> <string_view> <vector>
command_line_generation_internal.hpp: command_line.hpp boost/program_options/variables_map forward declaration
command_line_generation.cpp: command_line_generation_internal.hpp config.hpp string_utils.hpp boost/program_options.hpp boost/nowide/iostream.hpp <array> <cmath> <exception> <string> <string_view> <vector>
command_line_options.cpp: command_line.hpp command_line_comfyui_options_internal.hpp command_line_generation_backend_options_internal.hpp command_line_legacy_generation_options_internal.hpp command_line_llamacpp_session_options_internal.hpp command_line_ollama_generation_options_internal.hpp command_line_stable_diffusion_api_options_internal.hpp command_line_vllm_server_options_internal.hpp command_line_vllm_video_options_internal.hpp config.hpp log.hpp string_utils.hpp boost/program_options.hpp nlohmann/json.hpp <string> <vector>
filesystem.cpp: filesystem.hpp config.hpp builtin.hpp string_utils.hpp errors.hpp log.hpp runtime.hpp boost/nowide/fstream.hpp boost/range/algorithm.hpp
runtime_kc_image_dispatch.hpp: public_types.hpp Config forward declaration
runtime_vllm_omni_video_dispatch.hpp: public_types.hpp Config forward declaration
iteration.cpp: runtime.hpp config.hpp filesystem.hpp builtin.hpp llm_tcp_api.hpp cu_generation_api.hpp sb_runtime_api.hpp sd_runtime_api.hpp sd_tcp_api.hpp command_line.hpp log.hpp lru.hpp platform/platform_process_adapter.hpp <filesystem> <iostream> <random> <stdexcept> <string> <string_view> <vector> boost/nowide/args.hpp
runtime_main.cpp: runtime.hpp runtime_kc_image_dispatch.hpp runtime_llm_image_dispatch.hpp runtime_vllm_omni_video_dispatch.hpp config.hpp filesystem.hpp builtin.hpp llm_tcp_api.hpp cu_generation_api.hpp cu_runtime_api.hpp cu_websocket_api.hpp sb_runtime_api.hpp sd_runtime_api.hpp sd_gradio_api.hpp sd_tcp_api.hpp command_line.hpp png.hpp log.hpp public_http_adapter.hpp public_websocket_adapter.hpp string_utils.hpp boost/exception/diagnostic_information.hpp boost/nowide/iostream.hpp <exception> <iostream> <stdexcept>
runtime_kc_image_dispatch.cpp: runtime_kc_image_dispatch.hpp config.hpp filesystem.hpp llm_api.hpp boost/nowide/iostream.hpp <filesystem> <ios> <string> <string_view> <vector>
runtime_llm_image_dispatch.cpp: runtime_llm_image_dispatch.hpp config.hpp filesystem.hpp llm_api.hpp boost/nowide/iostream.hpp <filesystem> <ios> <string> <string_view> <vector>
runtime_vllm_omni_video_dispatch.cpp: runtime_vllm_omni_video_dispatch.hpp config.hpp filesystem.hpp llm_api.hpp llm_video_types.hpp public_websocket_adapter.hpp boost/nowide/fstream.hpp boost/nowide/iostream.hpp <filesystem> <ios> <stdexcept> <string> <string_view> <vector>
llm.cpp: llm_http_api_internal.hpp llm_tcp_api.hpp public_http_adapter.hpp config.hpp filesystem.hpp builtin.hpp string_utils.hpp tcp.hpp log.hpp runtime.hpp boost/beast/http.hpp boost/nowide/iostream.hpp nlohmann/json.hpp <algorithm> <chrono> <ios> <stdexcept> <string> <string_view> <utility> <vector>
llm_chat_output.cpp: llm_api.hpp llm_json_api.hpp llm_tcp_api.hpp config.hpp filesystem.hpp builtin.hpp string_utils.hpp log.hpp errors.hpp templates.hpp boost/date_time/posix_time/posix_time.hpp boost/nowide/iostream.hpp nlohmann/json.hpp <algorithm> <cctype> <cstdint> <filesystem> <iomanip> <ios> <locale> <map> <ostream> <sstream> <string> <string_view> <utility>
llm_text_processing.cpp: llm_api.hpp config.hpp filesystem.hpp log.hpp runtime.hpp string_utils.hpp boost/algorithm/string.hpp boost/nowide/iostream.hpp <ios> <ostream> <regex> <sstream> <string> <string_view> <vector>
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
builtin.cpp: builtin.hpp config.hpp filesystem.hpp string_utils.hpp llm.hpp parser.hpp templates.hpp errors.hpp boost/asio/error.hpp boost/asio/io_context.hpp boost/asio/read.hpp boost/asio/readable_pipe.hpp boost/date_time/posix_time/posix_time.hpp boost/lexical_cast.hpp boost/nowide/cstdlib.hpp boost/nowide/iostream.hpp boost/process/v2/environment.hpp boost/process/v2/process.hpp boost/process/v2/stdio.hpp
builtin_path.cpp: builtin.hpp templates.hpp
builtin_environment.cpp: builtin.hpp templates.hpp boost/nowide/cstdlib.hpp
builtin_process.cpp: builtin.hpp errors.hpp string_utils.hpp templates.hpp boost/asio/error.hpp boost/asio/io_context.hpp boost/asio/read.hpp boost/asio/readable_pipe.hpp boost/process/v2/environment.hpp boost/process/v2/process.hpp boost/process/v2/stdio.hpp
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
| `command_line_tokenize.cpp` | `command_line.hpp`, Boost.Tokenizer, `<string>`, `<string_view>`, `<vector>` | command-line tokenizer dependency を単独 TU に閉じ込める。 |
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
| `command_line_server.cpp` | `command_line_server_internal.hpp`, `config.hpp`, Boost.Program_options | server start/stop、llama.cpp server status、vLLM action の option validation と port・command mode 設定を担当する。 |
| `command_line_stable_diffusion_api.cpp` | `command_line_stable_diffusion_api_internal.hpp`, `config.hpp`, Boost.Nowide, Boost.Program_options, nlohmann/json | Stable Diffusion API action allowlist、option compatibility、request/body validation と command mode dispatch を担当する。 |
| `core.cpp` | `core.hpp`, `templates.hpp`, `lru_impl.hpp` | 基盤 API、コンテキスト、値変換、モード変換を実装。LRU のテンプレート実体と JSON/filesystem 永続化は専用実装ヘッダーへ分離済み。 |
| `parser.cpp` | 標準ヘッダー + `parser.hpp` + `parser_internal.hpp` + `parser_grammar_impl.hpp` + `parser_evaluation_internal.hpp` + builtin/errors/log API | Spirit grammar 構築と非テンプレート AST 評価境界を参照する。評価 visitor 実装は別翻訳単位へ分離。 |
| `parser_visitors.cpp` | `parser_visitor_types.hpp`, `parser_evaluation_internal.hpp`, `builtin.hpp`, `log.hpp` | AST node・placeholder・macro evaluation visitor。演算子 template 実装を include せず、真偽評価と operator dispatch は専用 TU に委譲する。`templates_core.hpp` は visitor type header の内部依存。 |
| `parser_expression_operators.cpp` | `parser_visitor_impl.hpp`, `parser_evaluation_internal.hpp`, `<limits>`, `<vector>` | 代入・論理・比較・算術・prefix/suffix operator の式評価と Boost.Variant visitor instantiation、および visitor が共有する operator implementation を所有する。 |
| `llm.cpp` | `llm_http_api_internal.hpp`, `llm_tcp_api.hpp`, `public_http_adapter.hpp`, `config.hpp`, `filesystem.hpp`, `builtin.hpp`, `string_utils.hpp`, `tcp.hpp`, `log.hpp`, `runtime.hpp`, Boost.Beast, Boost.Nowide, nlohmann/json | Completion request、token count、TCP compatibility executor. |
| `llm_chat_output.cpp` | `llm_api.hpp`, `llm_json_api.hpp`, `llm_tcp_api.hpp`, `config.hpp`, `filesystem.hpp`, `builtin.hpp`, `string_utils.hpp`, `log.hpp`, `errors.hpp`, `templates.hpp`, Boost.DateTime/Nowide, nlohmann/json | Multimodal chat message construction, conversation history persistence and chat output. |
| `llm_text_processing.cpp` | `llm_api.hpp`, `config.hpp`, `filesystem.hpp`, `log.hpp`, `runtime.hpp`, `string_utils.hpp`, Boost.Nowide | Markdown code blocks and reasoning marker processing. |
| `stable-diffusion-webui.cpp` | `config.hpp`, `sd_api.hpp`, `filesystem.hpp`, `log.hpp`, `errors.hpp`, `string_utils.hpp`, `public_http_api.hpp`, Boost.URL | Stable Diffusion request composition と typed/raw HTTP execution を担当する。Generic API request builder、Gradio execution、従来 TCP compatibility overload は各専用 TU へ分け、aggregate `generation.hpp` と Beast/TCP transport adapter を実装依存から除外する。 |
| `sd_tcp_api.cpp` | `config.hpp`, `filesystem.hpp`, `sd_api.hpp`, `sd_tcp_api.hpp`, `tcp.hpp`, `log.hpp`, `errors.hpp`, `string_utils.hpp`, nlohmann/json | Stable Diffusion の旧 TCP request executor overload と既定 TCP transport adapter を担当する。 |

上記は責務と依存が現時点で凝集している。さらなる分割は内部 API 再設計を伴うため、差分ビルド計測で効果が確認できる場合に行う。

依存方向は、原則として `共通型 → 設定型 → 機能 API → 実装` とし、機能ヘッダーから実装 `.cpp` をインクルードしません。

すべての分割ヘッダーは専用の include guard を持ちます。Windows 固有 API は `platform/windows/` に隔離し、共通 `platform.hpp` は OS 検出だけを提供します。CLI の実装と private helper は `Hermit/cli/` にまとめ、公開の `command_line.hpp` は共通 include root に残します。

## 起動コマンドと設定

CLI は位置引数のサブコマンドで操作を選択し、生成・モデル一覧取得で `--backend` を指定します。

```text
Hermit generate --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama|stable-diffusion-webui|style-bert-vits2|comfyui> [options]
Hermit server <start|stop> [options]
Hermit server shutdown --backend koboldcpp [options]
Hermit server slots --backend llama-cpp [--llama-cpp-fail-on-no-slot] [options]
Hermit slot-cache <save|restore|erase> --backend llama-cpp --llama-cpp-slot-id <id> [--llama-cpp-slot-cache-file <name>] [options]
Hermit server metrics --backend llama-cpp [--model <model-id>] [options]
Hermit server properties --backend llama-cpp [--model <model-id>] [options]
Hermit server properties --backend koboldcpp [options]
Hermit apply-template create --backend llama-cpp --request-json <json> [options]
Hermit infill complete --backend llama-cpp --request-json <json> [options]
Hermit speech create --backend llama-cpp [--http-path </v1/audio/speech|/audio/speech|/tts>] --request-json <json> [--model <id>] [options]
Hermit speech create --backend llama-cpp [--http-path /tts] --request-body-file <multipart-body> --request-content-type <type> [options]
Hermit speech create --backend koboldcpp [--http-path </api/extra/tts|/v1/audio/speech|/audio/speech|/tts_to_audio>] --request-json <json> [options]
Hermit speech create --backend ollama --request-json <json> [--model <id>] [options]
Hermit speech create --backend vllm --request-json <json> [--model <id>] [options]
Hermit audio generate --backend vllm --request-json <json> [--model <id>] [--output-file <path>] [options]
Hermit speech batch --backend vllm --request-json <json> [--model <id>] [--output-file <path>] [options]
Hermit speech stream --backend vllm (--prompt <text>|--prompt-file <file>) [--request-json <session-config>] [--model <id>] [options]
Hermit speech duplex --backend vllm (--model <id> --request-json <session-config> --websocket-send <JSON event>... | --vllm-omni-duplex-session-id <id> --vllm-omni-duplex-resume-token <token> --vllm-omni-duplex-last-server-event-seq <n>) [--vllm-omni-duplex-response-count <count>] [options]
Hermit robot-policy session --backend vllm --request-json <session-script> [options]
Hermit videos create --backend vllm --request-json <json> [--model <id>] [--video-upload <field=path> ...] [options]
Hermit videos create-sync --backend vllm --request-json <json> --output-file <file> [--video-upload <field=path> ...] [options]
Hermit videos stream --backend vllm --video-stream-events-file <json> [--request-json <session-config>] [--model <id>] [options]
Hermit videos stream-output --backend vllm --request-json <session-start> [--model <id>] --output-file <file> [--video-output-controls-file <json>] [options]
Hermit videos segment --backend vllm --input-video <file> [--request-json <json>] [--model <id>] [options]
Hermit videos depth --backend vllm --input-video <file> [--request-json <json>] [--model <id>] [--output-file <base>] [options]
Hermit videos bodies --backend vllm --input-video <file> [--request-json <json>] [--video-frames-file <json>] [--video-intrinsics-file <json>] [--model <id>] [--output-file <base>] [options]
Hermit videos list --backend vllm [options]
Hermit videos show --backend vllm --video-id <id> [options]
Hermit videos content --backend vllm --video-id <id> [--video-variant video|lidar] --output-file <file> [options]
Hermit videos delete --backend vllm --video-id <id> [options]
Hermit speech speakers --backend koboldcpp [options]
Hermit voices <list|upload|delete> --backend vllm [options]
Hermit music prepare --backend koboldcpp --request-json <json> [options]
Hermit music generate --backend koboldcpp (--request-json <json>|--request-body-file <plan.json>) [options]
Hermit music transcribe --backend koboldcpp [--input-audio <audio-file>] [--request-json <json>] [options]
Hermit speech transcribe --backend llama-cpp --request-body-file <multipart-body> --request-content-type <multipart-content-type> [options]
Hermit speech transcribe --backend koboldcpp [--http-path </api/extra/transcribe|/v1/audio/transcriptions|/audio/transcriptions>] [--input-audio <wav|mp3|flac>] [--request-json <json>] [options]
Hermit speech transcribe --backend text-generation-webui --input-audio <audio-file> [--model <whisper-model>] [--request-json <json>] [options]
Hermit speech transcribe --backend vllm --input-audio <audio-file> --model <model> [--request-json <json>] [options]
Hermit speech translate --backend vllm --input-audio <audio-file> --model <model> [--request-json <json>] [options]
Hermit speech transcribe|translate --backend ollama --input-audio <audio-file> --model <model> [--request-json <json>] [options]
Hermit speech realtime-transcribe --backend llama-cpp --input-audio <pcm16-mono> --llama-cpp-realtime-sample-rate <rate> [--model <id>] [options]
Hermit speech realtime-transcribe --backend vllm --input-audio <pcm16-mono> --model <id> [options]
Hermit chat-control reasoning-end --backend llama-cpp --request-json <json> [options]
Hermit stream-session <resume|lookup|cancel> --backend llama-cpp [options]
Hermit server <version|load|metrics|kv-event-sources|tokenizer-info|info|fault-tolerance-apply|fault-tolerance-status|pause|resume|is-paused|weight-info|world-size|is-sleeping|sleep|wake-up|omni-sleep|omni-wake-up|run|release-kv-cache|reset-prefix-cache|reset-mm-cache|reset-encoder-cache|start-profile|stop-profile|init-weight-transfer|start-weight-update|start-draft-weight-update|update-weights|finish-weight-update|set-weight-version|shutdown-weight-transfer|abort-requests|abort-token-requests|collective-rpc> --backend vllm [options]
Hermit server abort-token-requests --backend vllm --vllm-server-abort-request-ids <request-id...> [options]
Hermit server abort-token-requests --backend vllm --http-path /abort_requests --vllm-server-abort-request-ids <request-id...> [options] # --tokens-only server only
Hermit token-generation create --backend vllm --request-json <json> [options]
Hermit png extract [options]
Hermit models list --backend <lm-studio|llama-cpp|vllm|ollama|text-generation-webui|koboldcpp> [options]
Hermit models <load|unload> --backend llama-cpp --model <model> [options]
Hermit models download --backend llama-cpp --model-action-json <json> [options]
Hermit models delete --backend llama-cpp --model <model> [--model-action-json <json>] [options]
Hermit models openai-list --backend <text-generation-webui|koboldcpp|lm-studio|ollama> [options]
Hermit models admin-list --backend koboldcpp --api-key <admin-password> [options]
Hermit models reload-config --backend koboldcpp --koboldcpp-config-filename <filename> [--model-action-json <json>] [options]
Hermit admin-state <check|clear> --backend koboldcpp --api-key <admin-password> [options]
Hermit admin-state <save|load> --backend koboldcpp --api-key <admin-password> --request-json '{"slot":0}' [options]
Hermit shared-story get --backend koboldcpp [options]
Hermit shared-story status --backend koboldcpp [--request-json <json>] [options]
Hermit shared-story set --backend koboldcpp --request-json <json> [options]
Hermit server-saves list --backend koboldcpp [options]
Hermit server-saves <load|save> --backend koboldcpp --request-json <json> [options]
Hermit models openai-show --backend <text-generation-webui|ollama> --model <model> [options]

Hermit models show --backend <lm-studio|ollama|koboldcpp> --model <model> [options]
Hermit models running --backend <ollama|koboldcpp> [options]
Hermit models version --backend ollama [options]
Hermit models ollama-version --backend koboldcpp [options]
Hermit models recommendations --backend ollama [options]
Hermit usage show --backend ollama [--ollama-usage-range <24h|7d|30d>] [--ollama-usage-scope <self|team>] [--ollama-usage-group-by model] [options]
Hermit usage show --backend text-generation-webui [--text-generation-webui-usage-start-date <YYYY-MM-DD>] [--text-generation-webui-usage-end-date <YYYY-MM-DD>] [options]
Hermit balance show --backend ollama [options]
Hermit cloud status --backend ollama [options]
Hermit account <show|signout|disconnect> --backend ollama [--ollama-account-encoded-key <key>] [options]
Hermit web search --backend ollama --query <query> [--ollama-web-target <hosted|local>] [--ollama-web-max-results <1-10>] [options]
Hermit web search --backend koboldcpp --query <query> [options]
Hermit web fetch --backend ollama --ollama-web-url <url> [--ollama-web-target <hosted|local>] [options]
Hermit shared-story <status|get|set> --backend koboldcpp [--request-json <json>] [options]
Hermit server-saves <list|load|save> --backend koboldcpp [--request-json <json>] [options]
Hermit models <create|copy|delete|pull|push> --backend ollama --model-action-json <json> [options]
Hermit models <load|unload|download|download-status> --backend lm-studio --model-action-json <json> [options]
Hermit responses create --backend <koboldcpp|lm-studio|llama-cpp|ollama> --request-json <json> [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [options]
Hermit responses compact --backend ollama --request-json <json> [options]
Hermit responses count-tokens --backend llama-cpp --request-json <json> [options]
Hermit completions create --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama> --request-json <json> [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--stop-sequence <text>...] [--http-path <route>] [options]
Hermit native-chat create --backend lm-studio --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [options]
Hermit native-chat create --backend ollama|koboldcpp --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--stop-sequence <text>...] [options]
Hermit native-generate create --backend ollama|koboldcpp --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--stop-sequence <text>...] [options]
Hermit decisions create --backend <lm-studio|vllm> --request-json <json> [options]
Hermit messages create --backend <text-generation-webui|koboldcpp|lm-studio|vllm|llama-cpp|ollama> --request-json <json> [--model <id>] [--max-tokens <n>] [--stop-sequence <text>...] [options]
Hermit messages count-tokens --backend <vllm|llama-cpp> --request-json <json> [options]
Hermit chat-completions create --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama> --request-json <json> [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--stop-sequence <text>...] [--http-path <route>] [options]
Hermit vertex-ai predict --backend llama-cpp --request-json <json> [--http-path <path>] [options]
Hermit systemone create --backend <lm-studio|ollama|vllm> --request-json <json> [options]
Hermit batch-chat create --backend vllm --request-json <json> [options]
Hermit rerank create --backend <vllm|llama-cpp> --request-json <json>
Hermit pooling|classify|score|generative-score create --backend vllm --request-json <json> [options]
Hermit render|derender create --backend vllm --http-path <path> --request-json <json> [options]
Hermit cohere-embed create --backend vllm --request-json <json> [options]
Hermit cohere-chat create|stream --backend vllm --request-json <json> [--model <id>] [options]
Hermit moderations create --backend text-generation-webui --request-json <json> [options]
Hermit images generate --backend text-generation-webui --request-json <json> [options]
Hermit images generate --backend koboldcpp --request-json <json> [--output-file <file>] [options]
Hermit images generate --backend vllm --request-json <json> [--model <id>] [--output-file <file>] [options]
Hermit images edit --backend koboldcpp --input-image <file> --request-json <json> [--input-images <files...>] [--input-mask <file>] [--output-file <file>] [options]
Hermit images interrogate --backend koboldcpp --input-image <file> [--request-json <json>] [options]
Hermit images progress --backend koboldcpp [--request-json <json>] [options]
Hermit images cached-result --backend koboldcpp --request-json <json> [options]
Hermit images samplers --backend koboldcpp [options]
Hermit images models --backend koboldcpp [options]
Hermit images options --backend koboldcpp [options]
Hermit images latent-upscale-modes --backend koboldcpp [options]
Hermit images schedulers --backend koboldcpp [options]
Hermit images upscalers --backend koboldcpp [options]
Hermit images upscale --backend koboldcpp --input-image <file> [--request-json <json>] [--output-file <file>] [options]
Hermit images upscale-batch --backend koboldcpp [--input-image <file>] --input-images <files...> [--request-json <json>] [--output-file <prefix>] [options]
Hermit health check --backend text-generation-webui [options]
Hermit health check --backend llama-cpp [options]
Hermit health check --backend ollama [--http-method GET|HEAD] [options]
Hermit completion create --backend llama-cpp --request-json <json> [options]
Hermit health <check|ready> --backend vllm [options]
Hermit generation stop --backend text-generation-webui [options]
Hermit logits get --backend text-generation-webui --request-json <json> [options]
Hermit chat-prompt create --backend text-generation-webui --request-json <json> [options]
Hermit loras list --backend text-generation-webui [options]
Hermit loras <load|unload> --backend text-generation-webui [--model-action-json <json>] [options]
Hermit loras <list|load|unload|sagemaker-load|sagemaker-unload> --backend vllm [--model-action-json <json>] [options]
Hermit loras list --backend llama-cpp [options]
Hermit loras list --backend koboldcpp [options]
Hermit loras set --backend llama-cpp --request-json <json-array> [options]
Hermit models info --backend text-generation-webui [options]
Hermit models <info|model|max-length|max-context-length|soft-prompt|soft-prompts-list|version|true-max-context-length|performance|preloadstory> --backend koboldcpp [options]
Hermit models <load|unload> --backend text-generation-webui [--model-action-json <json>] [options]
Hermit comfyui <queue|queue-update|history|history-item|history-update|interrupt|free|events|object-info|models|models-folder|models-experimental|models-experimental-folder|model-preview|embeddings|extensions|features|upload-image|upload-mask|asset-upload|asset-create-from-hash|asset-list|asset-get|asset-content|asset-update|asset-delete|asset-hash-exists|asset-tags|asset-tags-refine|asset-tags-add|asset-tags-remove|asset-seed|asset-seed-status|asset-seed-cancel|asset-prune|asset-export|asset-export-status|asset-export-url|asset-export-download|view|view-metadata|system-stats|default-workflow|prompt-status|workflow-templates|template-file|i18n|web-ui|users|user-create|userdata-list|userdata-list-v2|userdata-get|userdata-put|userdata-delete|userdata-move|jobs|job|job-cancel|jobs-cancel> [options]
Hermit stable-diffusion-api <request|stream|websocket|gradio|gradio-call|routes|pending-tasks|internal-progress|quicksettings-hint|ping|profile-startup|sysinfo|sysinfo-download|progress|interrogate|interrupt|skip|extra-single-image|extra-batch-images|png-info|options|options-set|create-embedding|create-hypernetwork|train-embedding|train-hypernetwork|cmd-flags|samplers|schedulers|upscalers|latent-upscale-modes|stable-diffusion-webui-models|stable-diffusion-webui-vae|hypernetworks|face-restorers|realesrgan-models|prompt-styles|embeddings|refresh-embeddings|refresh-checkpoints|refresh-vae|memory|scripts|script-info|extensions|unload-checkpoint|reload-checkpoint|server-kill|server-restart|server-stop> [options]
Hermit embeddings create --backend text-generation-webui [options]
Hermit embeddings create --backend <koboldcpp|lm-studio|llama-cpp|vllm|ollama> --model <model> [options]
Hermit tokenize <encode|decode> --backend <llama-cpp|text-generation-webui|koboldcpp|vllm> [options]
```

`--mode` とドット区切りの旧オプション名は廃止しました。設定オプションは `--request-json value` のように小文字 kebab-case、INI キーは `request-json = value` とし、両方で同じ名前を使います。Boost.Program_options の long-option guessing は無効で、option 名全体の一致が必要です。短縮形は明示宣言した `-h`（`--help`）のみです。CLI 値は設定ファイルより優先されます。

Text Generation Web UI と Ollama の `models openai-show` は `--http-headers` を `GET /v1/models/{model}` request に転送します。llama.cpp の `server slots|metrics|properties`、`slot-cache save|restore|erase`、`apply-template create` も同 option を typed HTTP request に転送します。CLI と scoped INI は同じ operation scope を使います。

6つの text backend の `generate` は追加 headers を通常・streaming Completions/Chat Completions request と内部 token-count preflight request に転送します。Stable Diffusion WebUI の `generate` も TCP と HTTP の双方で画像生成 request に追加 headers を転送します。

| 値 | 動作 |
| --- | --- |
| `generate --backend text-generation-webui` | text-generation-webui とのテキスト生成 |
| `generate --backend koboldcpp` | KoboldCpp とのテキスト生成 |
| `generate --backend lm-studio` | LM Studio の OpenAI 互換 Completions / Chat Completions。Completions / Chat Completions target を `/api/v0/completions` / `/api/v0/chat/completions` に上書きすると REST v0 を使用 |
| `models load\|unload\|download\|download-status --backend lm-studio` | LM Studio native REST のモデル管理・download status |
| `generate --backend llama-cpp` | llama.cpp server の OpenAI 互換 Completions / Chat Completions |
| `models load\|unload --backend llama-cpp` | llama.cpp router mode のモデル instance をロードまたは unload |
| `generate --backend vllm` | vLLM の OpenAI 互換 Completions / Chat Completions |
| `generate --backend ollama` | Ollama native `/api/generate` / `/api/chat` |
| `generate --backend stable-diffusion-webui` | AUTOMATIC1111 Stable Diffusion WebUI の txt2img/img2img 画像生成。追加 request header は `--http-headers` で指定可能 |
| `stable-diffusion-api progress` | A1111 の `GET /sdapi/v1/progress`。`--stable-diffusion-api-options` で `skip_current_image` query を指定 |
| `stable-diffusion-api routes` | A1111 FastAPI の `GET /openapi.json` から実行中 API schema を取得 |
| `stable-diffusion-api request` | 任意 A1111 route に HTTP method/path/body/header を指定。JSON object/array body は `--stable-diffusion-api-options`、raw/binary body は `--stable-diffusion-api-body-file`、Content-Type は `--stable-diffusion-api-content-type`、追加 headers は JSON map の `--http-headers`。非 text/JSON/XML 応答は bytes を stdout へ出力し、`--stable-diffusion-api-show-response-headers` 指定時は response headers を stderr に出力 |
| `stable-diffusion-api stream` | 同じ任意 HTTP request 設定を使用し、応答 body chunk を解析せず stdout へ逐次出力。SSE 等に対応 |
| `stable-diffusion-api websocket` | 任意 path に WebSocket 接続し、`--stable-diffusion-api-websocket-send` の JSON object text frames と `--stable-diffusion-api-websocket-send-binary-file` の raw binary file frames を順に送信し、最大 `--stable-diffusion-api-websocket-receive-count` 件の text/binary frame を stdout へ出力。peer が早期 close すればそこで終了する。text frame の JSON escape は CLI/INI から受け取ったまま保持し、制御文字を含む JSON string を壊さない。 |
| `stable-diffusion-api gradio-info` | Gradio `/info` の named/unnamed endpoint schema を取得し、`serialize` boolean を query option として指定できる。reverse proxy path prefix に対応 |
| `stable-diffusion-api gradio-queue-status` | GET `/queue/status` の queue size、推定 wait time、任意 metrics を取得し schema を検証する。reverse proxy path prefix に対応 |
| `stable-diffusion-api gradio-startup-events` | GET `/startup-events` を呼び、startup callback を今回実行したかを boolean で返す。未実行の場合は callback を起動する。reverse proxy path prefix に対応 |
| `stable-diffusion-api gradio-reset` | POST `/reset` に指定 session hash と function index を送り iterator をリセットし、boolean success を検証する。reverse proxy path prefix に対応 |
| `stable-diffusion-api gradio` | `/config` dependency index または `api_name` を指定して Gradio function を呼ぶ。file/uploadbutton multipart upload と標準 image/file/video/JSON component serializer に対応。Gradio 3.2+ の queue 有効時は WebSocket、その他は `/api/predict/` HTTP を使用 |
| `stable-diffusion-api gradio-call` | modern Gradio `POST /call/{api_name}` に `data` JSON array と任意 session hash を送り、`event_id` を得て `GET /call/{api_name}/{event_id}` の SSE stream を消費する。`generating`/`complete` の JSON array を検証し、最終 `complete` array を出力する。`error`、不明 event、非 SSE response、欠けた完了 event は失敗。local file input は `{"path":"<local-path>"}` を指定するか、`--stable-diffusion-api-gradio-files` に data index と path の JSON object を渡す。どちらも `/gradio_api/upload` の multipart upload と server path への置換を行う。URL file value と完全な FileData object はそのまま送信する。`--stable-diffusion-api-gradio-output-dir` 指定時は標準 `gradio.FileData` 出力を設定済み Gradio host の `/gradio_api/file=`、`/file=`、`/c/file=` route から取得し、保存 path に置換する。返却 URL の origin は利用しない。`--http-headers` は upload、submission、result、file request へ転送する |
| `stable-diffusion-api pending-tasks`, `internal-progress` | A1111 `GET /internal/pending-tasks` と `POST /internal/progress`。後者の request は `--stable-diffusion-api-options` |
| `stable-diffusion-api quicksettings-hint`, `ping`, `profile-startup`, `sysinfo`, `sysinfo-download` | A1111 の UI 内部 API。download は応答 bytes を stdout に出力 |
| `stable-diffusion-api interrogate` | A1111 の `POST /sdapi/v1/interrogate`。`--stable-diffusion-api-options` に Base64 `image` と `clip` / `deepdanbooru` の `model` を指定 |
| `stable-diffusion-api interrupt` | A1111 の `POST /sdapi/v1/interrupt` で実行中処理を停止 |
| `stable-diffusion-api skip` | A1111 の `POST /sdapi/v1/skip` で現在の処理を skip |
| `stable-diffusion-api extra-single-image` | A1111 の `POST /sdapi/v1/extra-single-image` で画像を処理。`--stable-diffusion-api-options` に Base64 `image` と任意の upscaler fields を指定 |
| `stable-diffusion-api extra-batch-images` | A1111 の `POST /sdapi/v1/extra-batch-images` で画像一覧を処理。`--stable-diffusion-api-options` に `{name,data}` 配列の `imageList` と任意の upscaler fields を指定 |
| `stable-diffusion-api png-info` | A1111 の `POST /sdapi/v1/png-info` で PNG 情報を解析。`--stable-diffusion-api-options` に Base64 `image` を指定 |
| `stable-diffusion-api options` | A1111 の `GET /sdapi/v1/options` で WebUI 設定を取得 |
| `stable-diffusion-api options-set` | A1111 の `POST /sdapi/v1/options` で設定を更新。`--stable-diffusion-api-options` に非空 JSON object を指定 |
| `stable-diffusion-api create-embedding`, `create-hypernetwork`, `train-embedding`, `train-hypernetwork` | A1111 の各 POST API へ `--stable-diffusion-api-options` の非空 JSON object を転送。request fields はサーバー版・設定に依存 |
| `stable-diffusion-api cmd-flags` | A1111 の command-line flags JSON を取得 |
| `stable-diffusion-api samplers`, `schedulers`, `upscalers`, `latent-upscale-modes` | A1111 の sampler/scheduler/upscaler 選択肢を JSON で取得 |
| `stable-diffusion-api stable-diffusion-webui-models`, `stable-diffusion-webui-vae`, `hypernetworks`, `face-restorers`, `realesrgan-models`, `prompt-styles`, `embeddings` | A1111 のモデル・VAE・hypernetwork・restorer・style・embedding 情報を JSON で取得 |
| `stable-diffusion-api refresh-embeddings`, `refresh-checkpoints`, `refresh-vae` | A1111 の embedding/checkpoint/VAE 一覧を再読込。body は指定しない |
| `stable-diffusion-api memory`, `scripts`, `script-info`, `extensions` | A1111 の memory、txt2img/img2img script 名、script API metadata、extension metadata を取得 |
| `stable-diffusion-api unload-checkpoint`, `reload-checkpoint` | A1111 の現在の model weights を unload、または current model を device へ reload。body は指定しない |
| `stable-diffusion-api server-kill`, `server-restart`, `server-stop` | A1111 の server control API。server 起動時に `--api-server-stop` が必要。body は指定しない |
| `generate --backend style-bert-vits2` | Style-Bert-VITS2 との音声生成 |
| `generate --backend comfyui` | ComfyUI の prompt API への送信、画像アップロード |
| `comfyui queue` | ComfyUI の `GET /queue` で実行中・待機中の queue を取得 |
| `comfyui queue-update` | ComfyUI の `POST /queue` で pending queue を clear または prompt ID 指定で削除 |
| `comfyui history` | ComfyUI の `GET /history` で履歴を取得。`--comfyui-api-options` で `max_items` / `offset` query を指定 |
| `comfyui history-item` | ComfyUI の `GET /history/{prompt_id}` で指定 prompt の履歴を取得 |
| `comfyui history-update` | ComfyUI の `POST /history` で履歴全消去または prompt ID 指定削除 |
| `comfyui interrupt` | ComfyUI の `POST /interrupt` で実行中処理を停止 |
| `comfyui free` | ComfyUI の `POST /free` で指定モデルを unload、memory を解放 |
| `comfyui events` | ComfyUI の WebSocket `/ws` からイベントを受信。text frame は JSON のまま、binary frame は Base64 JSON envelope で出力 |
| `comfyui websocket` | `--comfyui-api-path` の WebSocket route へ JSON object text frames と file-backed raw binary frames を送信し、指定数を受信。binary frames は text frames の後に送る。handshake header と受信 binary frame envelope に対応 |
| `comfyui object-info` | ComfyUI の `GET /object_info` または `GET /object_info/{node_class}` で node schema を取得 |
| `comfyui subgraphs` | `GET /global_subgraphs` で blueprint / custom-node subgraph index を取得 |
| `comfyui subgraph` | `--comfyui-subgraph-id` に指定した ID の `GET /global_subgraphs/{id}` detail を取得。存在しない ID の response は JSON null |
| `comfyui node-replacements` | `GET /node_replacements` で node replacement mappings を取得 |
| `comfyui models` | ComfyUI の `GET /models` で model folder type を取得 |
| `comfyui models-folder` | ComfyUI の `GET /models/{folder}` で指定 folder の model list を取得 |
| `comfyui models-experimental` / `models-experimental-folder` | `GET /experiment/models` と `/experiment/models/{folder}` の実験的モデル一覧を取得 |
| `comfyui model-preview` | `GET /experiment/models/preview/{folder}/{path_index}/{filename}` の WebP preview を出力。folder は単一 segment、filename は traversal のない相対 slash-separated path に限定し、ComfyUI v0.28.0 以降を推奨 |
| `comfyui embeddings` | ComfyUI の `GET /embeddings` で embedding 一覧を取得 |
| `comfyui extensions` | ComfyUI の `GET /extensions` で web extension 一覧を取得 |
| `comfyui features` | ComfyUI の `GET /features` で server capability を取得 |
| `comfyui upload-image` | ComfyUI の `POST /upload/image` へ multipart で画像をアップロード |
| `comfyui upload-mask` | ComfyUI の `POST /upload/mask` へ `--comfyui-upload-file` の mask と `--comfyui-api-options` の `original_ref.filename`（任意の安全な `subfolder` を含む）を multipart で送り、uploaded mask reference を取得 |
| `comfyui asset-list` | Optional Asset API の `GET /api/assets` へ repeated tag filters と name/cursor/offset pagination を query で送り、AssetsList と各 Asset record を検証 |
| `comfyui asset-get` | `--comfyui-asset-id` の UUID を使って Optional Asset API の `GET /api/assets/{id}` を呼び、Asset record schema を検証 |
| `comfyui asset-content` | 同じ UUID で `GET /api/assets/{id}/content` を呼び、binary response を改行なしで標準出力へ出す。`--comfyui-api-options` の string `disposition` は query に指定する |
| `comfyui asset-hash-exists` | `--comfyui-asset-hash` の BLAKE3 hash を前後空白除去・小文字化して `HEAD /api/assets/hash/{hash}` を呼び、endpoint 固有に許容した HTTP 200 / 404 を `{"exists":true\|false}` に変換する。その他の非2xx status は通常どおり失敗する |
| `comfyui asset-tags` | Optional Asset API の `GET /api/tags` に prefix、pagination、order、include-zero query を送り、TagsList / TagUsage response を検証 |
| `comfyui asset-tags-refine` | Optional Asset API の `GET /api/assets/tags/refine` に反復 tag filters、name_contains、limit を送り、TagHistogram の tag_counts object を検証 |
| `comfyui asset-update` | `--comfyui-asset-id` と `--comfyui-api-options` の name / user_metadata / preview_id を使って `PUT /api/assets/{id}` を呼び、Asset response を検証 |
| `comfyui asset-delete` | `--comfyui-asset-id` で `DELETE /api/assets/{id}` を呼び、空の HTTP 204 を検証。record は削除されるが通常の content row / file は残る |
| `comfyui asset-tags-add` | `--comfyui-asset-id` と `tags` 配列で `POST /api/assets/{id}/tags` を呼び、TagsAdd response を検証 |
| `comfyui asset-tags-remove` | `--comfyui-asset-id` と `tags` 配列を JSON body として `DELETE /api/assets/{id}/tags` へ送り、TagsRemove response を検証 |
| `comfyui asset-upload` | Optional Asset API の `POST /api/assets` へ file または既存 content hash、repeated tags、任意 metadata を multipart 送信し、AssetCreated response を検証 |
| `comfyui asset-create-from-hash` | `--comfyui-api-options` の BLAKE3 hash と任意 metadata を JSON で `POST /api/assets/from-hash` へ送り、AssetCreated response と HTTP 201 を検証 |
| `comfyui asset-seed` | optional `roots` と `wait` を受け取り、filesystem scan の `POST /api/assets/seed` を呼ぶ。202 started または完了 response の schema を検証 |
| `comfyui asset-seed-status` | `GET /api/assets/seed/status` の state、progress、errors schema を検証 |
| `comfyui asset-seed-cancel` | `POST /api/assets/seed/cancel` を呼び、`cancelling` / `idle` response を検証 |
| `comfyui asset-prune` | `POST /api/assets/prune` を呼び、marked count と `completed` / `cancelled` status を検証。欠落 content の記録を更新し、asset record / file は削除しない |
| `comfyui asset-export` | `POST /api/assets/export` に job/asset IDs、naming strategy、filter、preview 指定を送り、202 `created` と task UUID を検証 |
| `comfyui asset-export-status` | `GET /api/tasks/{task_id}` の task identity、status、payload、optional result schema を検証 |
| `comfyui asset-export-url` | `GET /api/assets/exports/{exportName}` の `/api/view` URL を検証 |
| `comfyui asset-export-download` | `GET /api/view?filename={exportName}&type=temp&subfolder=exports` の ZIP bytes を無加工で標準出力へ出す |
| `comfyui view` | ComfyUI の `GET /view` から画像 bytes を取得して標準出力へ出力 |
| `comfyui view-metadata` | ComfyUI の `GET /view_metadata/{folder_name}` から safetensors metadata を取得 |
| `comfyui system-stats` | ComfyUI の `GET /system_stats` から system/device 状態を取得 |
| `comfyui default-workflow` | ComfyUI の `GET /default_workflow` から既定 workflow JSON を取得 |
| `comfyui prompt-status` | ComfyUI の `GET /prompt` から現在の queue status を取得 |
| `comfyui workflow-templates` | ComfyUI の `GET /workflow_templates` から custom node workflow template 一覧を取得 |
| `comfyui template-file` | ComfyUI の `/api/workflow_templates/{module}/...` から `--comfyui-template-path` の template file を取得 |
| `comfyui i18n` | ComfyUI の `GET /i18n` から custom node 翻訳を取得 |
| `comfyui web-ui` | ComfyUI の `GET /` から frontend HTML を標準出力へ出力 |
| `comfyui users` | ComfyUI の `GET /users` で storage 状態・ユーザー情報を取得。response は multi-user 設定により異なる |
| `comfyui user-create` | ComfyUI の `POST /users` で `--comfyui-api-options` の username を使って user を作成 |
| `comfyui settings-get` | `GET /settings` または `GET /settings/{id}` で user settings の JSON を取得。`--comfyui-setting-id` は任意 |
| `comfyui settings-set` | `POST /settings` で JSON object を merge、または `POST /settings/{id}` で指定 key の任意 JSON value を置換。`--comfyui-api-options` が必須 |
| `comfyui userdata-list` | ComfyUI の `GET /userdata` で `dir` 配下のファイル一覧を取得 |
| `comfyui userdata-list-v2` | ComfyUI の `GET /v2/userdata` で directory/file の一覧を取得 |
| `comfyui userdata-get` | ComfyUI の `GET /userdata/{file}` から raw file bytes を取得し標準出力へ出力 |
| `comfyui userdata-put` | ComfyUI の `POST /userdata/{file}` へ `--comfyui-upload-file` の raw bytes を送信 |
| `comfyui userdata-delete` | ComfyUI の `DELETE /userdata/{file}` でファイルを削除 |
| `comfyui userdata-move` | ComfyUI の `POST /userdata/{file}/move/{dest}` でファイルを移動 |
| `comfyui jobs` | ComfyUI の `GET /api/jobs` で job 一覧を取得。`--comfyui-api-options` に status/workflow_id/sort_by/sort_order/limit/offset を指定 |
| `comfyui job` | ComfyUI の `GET /api/jobs/{job_id}` で `--comfyui-prompt-id` の job を取得 |
| `comfyui job-cancel` | ComfyUI の `POST /api/jobs/{job_id}/cancel` で `--comfyui-prompt-id` の job を取消 |
| `comfyui jobs-cancel` | ComfyUI の `POST /api/jobs/cancel` で `--comfyui-api-options` の `job_ids` 配列にある job を取消 |
| `models list --backend lm-studio\|llama-cpp\|vllm\|ollama\|text-generation-webui\|koboldcpp` | 指定した LLM server のモデル一覧 API を呼び出し、JSON を標準出力へ出力。LM Studio native `/api/v1/models` は model、quantization、loaded instance/config、format、optional capabilities/reasoning・variants を検証する。llama.cpp は既定 `/v1/models` の list envelope/model ID と router `/models` の `data`/model ID を検証し、TG は admin key を使う。全6 backend で reverse proxy 用の追加 request header を `--http-headers` から転送する。KoboldCpp 既定 `/api/tags` は公開のため `--api-key` を拒否し、認証対象の別 route を `--models-target` で明示した場合のみ key を使える |
| `models download --backend llama-cpp` | Router mode の `POST /models` で model と任意 sidecar の非同期取得を開始し、`success: true` を検証 |
| `models delete --backend llama-cpp` | Router mode の `DELETE /models` で指定 model または停止中 cache の sidecar を削除し、`success: true` を検証 |
| `models openai-list --backend text-generation-webui\|koboldcpp\|lm-studio\|ollama` | OpenAI 互換 `/v1/models` を取得する。list envelope と model ID を検証し、TG/Ollama は `object`/`created`/`owned_by` も検証して JSON を出力。KoboldCpp の既定 port は `5001`、model discovery は password 不要 |
| `models admin-list --backend koboldcpp` | KoboldCpp Admin `/api/admin/list_options` から切替可能な config/model filename 配列を取得する。非 router Admin mode を含み、既定 port は 5001、`--api-key` の Admin password が必須。reverse-proxy header は `--http-headers` で指定する |
| `models reload-config --backend koboldcpp` | KoboldCpp Admin `/api/admin/reload_config` へ `--koboldcpp-config-filename` の server-side target を送り、任意の `baseconfig` を加えたうえで `success: true` を検証する。target は Admin directory の model/config、または `initial_model` / `unload_model` special name。呼び出しは runtime model/config を切替・reload・unload し、Admin mode を要する。既定 port は 5001、設定されている admin password は Bearer `--api-key` で渡し、reverse-proxy header は `--http-headers` で指定する |
| `admin-state check\|save\|load\|clear --backend koboldcpp` | KoboldCpp Admin `/api/admin/{check_state,save_state,load_state,clear_state}` を Bearer 認証付きで呼び出す。save/load は `--request-json` の非負整数 `slot`、check/clear は body なし。成功フラグと既知の数値 response fields を検証し JSON を出力。save は既存 slot を上書きし、clear は全保存 state を解放する。reverse-proxy header は `--http-headers` で指定する。CLI dispatcher から各 route/body/auth/header までの契約は `ExceptionSafeMain.maps_koboldcpp_admin_options_to_cli_requests` で確認する |
| `models openai-show --backend text-generation-webui\|ollama` | OpenAI 互換 `/v1/models/{model}` から詳細を取得する。model ID を path segment として encode し、`id`/`object`/`created`/`owned_by` を検証して JSON を出力 |
| `models show --backend lm-studio` | LM Studio REST v0 `GET /api/v0/models/{model}` で指定モデルの詳細を取得し、モデル schema を検証して JSON を出力。追加 header は `--http-headers` で指定する |
| `models show --backend ollama\|koboldcpp` | Ollama の `/api/show` で指定モデルの詳細を取得し、Ollama は既知 metadata field 型（thinking descriptor、template message、tensor shape、manifest summary を含む）と `all_manifests:true` の `manifests` 配列/各 entry、KoboldCpp は固定 placeholder object を検証して JSON を出力。追加 header は `--http-headers` で指定する |
| `models running --backend ollama\|koboldcpp` | Ollama/KoboldCpp の `/api/ps` で稼働中モデル一覧を取得。Ollama の model record schema、KoboldCpp の `models` object array を検証して JSON を出力。追加 header は `--http-headers` で指定する |
| `models version --backend ollama` (supports `--http-headers`) / `models ollama-version --backend koboldcpp` | Ollama/KoboldCpp の `/api/version` で非空の version string を取得して JSON を出力。KoboldCpp の native `/api/v1/info/version` は `models version --backend koboldcpp` を維持し、追加 header は `--http-headers` で指定する |
| `models info --backend text-generation-webui` | Text Generation Web UI `/v1/internal/model/info` から現在のモデル名と LoRA 名を取得し、JSON を出力 |
| `models editor-list --backend style-bert-vits2` | Style-Bert-VITS2 Editor `/api/models_info` から TTS model metadata を取得する。既定 port は 8000、既知の response schema を検証する |
| `editor version --backend style-bert-vits2` | Style-Bert-VITS2 Editor `/api/version` から version string を取得し、JSON string response を検証する。method/path/body は固定し、既定 port は 8000 |
| `editor g2p\|normalize --backend style-bert-vits2` | `--prompt` または `--prompt-file` のテキストを JSON request として Editor `/api/g2p` または `/api/normalize` へ送り、既知の response schema を検証する |
| `editor synthesis\|multi-synthesis --backend style-bert-vits2` | `--request-json` の `SynthesisRequest` または `lines` request を Editor へ POST し、WAV response を検証して `--style-bert-vits2-output-file` へ保存する。合成数値は有限値とし、`speed` は正数、mora tone は0または1を要求する。`silenceAfter` は複数行合成の最終行以外で使われ、その値だけ非負に制限する。複数行合成は1行以上必要とする |
| `editor dictionary-list\|dictionary-add\|dictionary-update\|dictionary-delete --backend style-bert-vits2` | `/api/user_dict` の取得と `/api/user_dict_word` の CRUD を行う。update/delete は `--style-bert-vits2-editor-word-id` の canonical UUID を使用し、既存 request/response schema を検証する |
| `models info\|model\|max-length\|max-context-length\|soft-prompt\|soft-prompts-list\|version\|true-max-context-length\|performance\|preloadstory --backend koboldcpp` | KoboldCpp のモデル・設定・バージョン・性能情報・preloaded story を取得して出力。`--http-headers` で追加 HTTP header を指定可能 |
| `models load --backend text-generation-webui` | Text Generation Web UI `/v1/internal/model/load` へ `model_name` と任意の loader/template field を送り、`"OK"` を受け取る |
| `models unload --backend text-generation-webui` | Text Generation Web UI `/v1/internal/model/unload` を呼び、`"OK"` を受け取る |
| `models create\|copy\|delete\|pull\|push --backend ollama` | Ollama の model lifecycle API を呼び、JSON/NDJSON 応答を標準出力へ出力。追加 header は `--http-headers` で指定する |
| `models load\|unload\|download\|download-status --backend lm-studio` | LM Studio native REST のモデル管理・download status API を呼び、load/unload/download/job status ごとの公式 JSON schema と状態を検証して応答 JSON を標準出力へ出力。追加 header は `--http-headers` で指定する |
| `models load\|unload\|download\|delete --backend llama-cpp` | llama.cpp router mode の `/models/load`・`/models/unload`・`/models` に操作を送り、`success=true` を検証する。追加 header は `--http-headers` で指定する |
| `server slots --backend llama-cpp` | llama.cpp `GET /slots` から slot state array を取得し、各 record の `id` と `is_processing` を検証して JSON を出力。`--llama-cpp-fail-on-no-slot` は空き slot がないときの HTTP 503 を要求 |
| `slot-cache <save\|restore\|erase> --backend llama-cpp` | llama.cpp `POST /slots/{id_slot}?action=...` で prompt cache を保存・復元・消去する。router mode は body の `model` で選択し、成功応答の slot ID、cache filename、件数を検証 |
| `server metrics --backend llama-cpp` | llama.cpp `GET /metrics` の Prometheus text を標準出力へ出力し、`llamacpp:` metric records を検証。`--model` があれば `model` query として URL encode する。server 起動時に `--metrics` が必要で、router mode では model が必須 |
| `server properties --backend llama-cpp` | llama.cpp `GET /props` から既定 generation settings、slot 数、modalities、sleep 状態などの JSON を取得・検証。runtime metadata を保持し、router mode では `--model` を `model` query に encode する |
| `server properties --backend koboldcpp` | KoboldCpp 公開 `GET /props` の JSON object を取得し、追加 metadata を保持して出力。`--api-key` は受け付けず、reverse proxy 用 `--http-headers` を適用できる。既定 port は 5001 |
| `apply-template create --backend llama-cpp` | llama.cpp `POST /apply-template` に chat `messages` を送り、推論せず model chat template 適用後の `prompt` を取得・検証する |
| `speech transcribe --backend llama-cpp` | llama.cpp `POST /v1/audio/transcriptions` または `--http-path /audio/transcriptions` で選ぶ alias へ multipart body file と Content-Type boundary を送り、JSON 応答の `text` field を検証する。他応答形式は body をそのまま出力する |
| `speech transcribe --backend text-generation-webui` | TG `POST /v1/audio/transcriptions` へ `--input-audio` から multipart `file` と optional `language` / Whisper `model` を送り、JSON response の string `text` を検証して出力する。model 省略時は `tiny`。upstream handler は `speech_recognition` と `pydub` を request 時に import して音声を decode し Whisper を実行するため、サーバー環境に package・audio decoder・利用可能な Whisper model/runtime が必要。route は固定で `--http-path` を受け付けない |
| `speech transcribe --backend koboldcpp` | 既定では KoboldCpp native `POST /api/extra/transcribe` を呼び出す。`--input-audio` から WAV/MP3/FLAC multipart `file` を送るか、native route に限り `--request-json` の base64/data-URL `audio_data` を送る。JSON input は optional `language` / `langcode` / `prompt` string と `suppress_non_speech` boolean を受け付け、multipart の `--request-json` は `language` / `prompt` を form fields にする。`--http-path /v1/audio/transcriptions\|/audio/transcriptions` は OpenAI-compatible route/alias を選び、`--input-audio` を必須とする。両入力方式は併用できない。JSON response の string `text` と optional word timestamps を検証し、Bearer password を送る。既定 port は 5001 |
| `speech transcribe --backend vllm` | vLLM `POST /v1/audio/transcriptions` へ `--input-audio` と `--model` から multipart `file` / `model` を作り、`--request-json` の追加 form fields を送る。JSON 応答の `text` と optional transcription metadata を検証する。`stream:true` は既定の `json` response format で `transcription.chunk` choice/delta/usage と `[DONE]` を検証する。`response_format:diarized_json` は SSE event と `transcript.text.done` / `[DONE]` 終端を検証する。どちらも受信 chunk を逐次出力する。server は `vllm[audio]` extra を必要とし、upload は既定25 MB（`VLLM_MAX_AUDIO_CLIP_FILESIZE_MB` で変更可能）。600秒を超える音声では `VLLM_MAX_AUDIO_DECODE_DURATION_S` の調整が必要。Transformers modeling backend は Transformers 5.23+ が必要。route は固定で `--http-path` を受け付けない |
| `speech translate --backend vllm` | vLLM `POST /v1/audio/translations` へ `--input-audio` と `--model` から multipart `file` / `model` を作り、`--request-json` の追加 form fields を送る。JSON 応答の `text` と optional translation metadata を検証する。`stream:true` は Chat Completions 形式の SSE choice/delta/usage と `[DONE]` を検証し、受信 chunk を逐次出力する |
| `speech transcribe\|translate --backend ollama` | Ollama OpenAI-compatible transcription / translation routes へ multipart `file` / `model` と追加 form fields を送り、JSON `text` / segment / word metadata を検証する。両 operation の `stream:true` は SSE transcript delta/final event を検証しながら逐次出力。`json` / `text` / `verbose_json` を受け付け、`timestamp_granularities` と `srt` / `vtt` は未対応として拒否する。route は固定で `--http-path` を受け付けない |
| `speech translate --backend ollama` | Ollama v0.40.12+ `POST /v1/audio/translations` へ multipart `file` / `model` と `to_language` などの追加 form fields を送り、JSON `text` / metadata を検証する。対応する response format は `json` / `text` / `verbose_json` |
| `speech realtime-transcribe --backend llama-cpp` | llama.cpp WebSocket `/v1/realtime?intent=transcription` へ rate を指定した PCM16 mono 音声 file を約100 ms単位で送る。`--llama-cpp-realtime-sample-rate` は必須で 8000〜192000 Hz。`session.created` 後に `session.update` で設定し、acknowledgement 後に音声を開始する。現行 server docs は異なる model rate への server-side resampling を記載する。`--model` は任意で、指定時は router `model` query に設定し、省略時は接続先の選択済み model を使う。transcript delta を標準出力へ逐次出力し completion event まで受信する |
| `speech realtime-transcribe --backend vllm` | vLLM WebSocket `/v1/realtime` へ Realtime 対応 model を設定し、PCM16 mono 16 kHz 音声 file を送る。server に `vllm[audio]` extra が必要。`session.created` 後に session.update と初期 commit を送り、最後の commit の後に `transcription.done` を受信するまで transcript delta を標準出力へ逐次出力する |
| `chat-control reasoning-end --backend llama-cpp` | llama.cpp `POST /v1/chat/completions/control` に in-flight chat `id` と `reasoning_end` action、任意 router model を送り、`success` と optional `message` を検証する。対象 completion は開始時に `reasoning_control:true` を指定している必要がある |
| `stream-session resume\|lookup\|cancel --backend llama-cpp` | native streaming completion に `--llama-cpp-conversation-id` を付けて開始し、`X-Conversation-Id` で同じ ID を登録する。resume は `GET /v1/stream` へ `conv_id` と byte `from` offset を送り SSE を逐次出力。lookup は `POST /v1/streams/lookup`、cancel は `DELETE /v1/stream` を使う。ID は session の resume/cancel capability として秘匿し、信頼できない利用者が共有する server では server 側認証と利用者間の session 分離を必須とする |
| `loras list\|set --backend llama-cpp` | `GET /lora-adapters` から loaded adapter と global scale を取得し、`POST /lora-adapters` で adapter ID ごとの global scale を更新。POST 応答の `success:true` を検証する。router mode の list は `--model` で対象を選択できる。set は `--request-json` で `{id,scale}` object array を送り、router の POST body routing と array body が両立しないため single-model server のみ対応。`ExceptionSafeMain.maps_llama_cpp_lora_list_and_set_cli_requests` は CLI→loopback で model query、array body、auth/proxy headers、応答を確認する。reverse proxy 等の追加 header は両操作で `--http-headers` を指定できる |
| `loras list\|load\|unload\|sagemaker-load\|sagemaker-unload --backend vllm` | vLLM の `/v1/models`、`/v1/load_lora_adapter`、`/v1/unload_lora_adapter` と SageMaker alias `/adapters` を使う。`load` は `--model-action-json` に非空 `lora_name` / `lora_path` と任意 boolean `load_inplace` / `is_3d_lora_weight` を取り、native route へ保持して送る。`unload` は非空 `lora_name` を送る。SageMaker `load` は `lora_name` / `lora_path` を 
ame` / `src` へ変換し、任意 boolean を保持する。SageMaker `unload` は `lora_name` を URL path segment として percent-encode した `DELETE /adapters/{name}` を空 body で送る。全 action で `--http-headers` による reverse proxy header を指定でき、設定済み `--api-key` は Bearer header として転送する。SageMaker alias 自体は vLLM の組み込み API key 保護対象外 |
| `loras list --backend koboldcpp` | `GET /sdapi/v1/loras` から KoboldCpp の画像LoRAを取得し、name/alias/path と任意の metadata を検証して出力。公開 route のため `--api-key` は適用外。reverse proxy の追加 header は `--http-headers` で指定できる |
| `completion create --backend llama-cpp` | llama.cpp native `POST /completion` に prompt/options JSON を送り、completion object または複数 prompt の array を検証。`--http-path /completions` で同一 handler alias を選択できる。`stream:true` は SSE を逐次出力 |
| `infill complete --backend llama-cpp` | llama.cpp native `POST /infill` に prefix/suffix、optional extra code context、generation options を送り、completion response または `stream:true` の SSE を出力。FIM token のある model が必要 |
| `speech create --backend llama-cpp\|ollama` | OpenAI-compatible `POST /v1/audio/speech` の WAV/PCM binary response を `--output-file` へ保存。`--http-headers` で追加 request header を指定できる。llama.cpp は JSON request の model を `--model` で上書きでき、`--http-path /audio/speech` で unversioned alias も選択可能。Ollama は v0.40.8+、model、voice string、speed 1 に対応し、既定 port は 11434。llama.cpp は任意で native `POST /tts` を選択でき、JSON body では `--model` が model field を上書きする。caller-supplied multipart body は opaque なため `--model` と併用できない。JSON/multipart speaker reference、WAV/PCM/PCM16、音声生成 response streaming に対応し、こちらにも `--http-headers` を転送する |
| `audio generate --backend vllm` | vLLM-Omni `POST /v1/audio/generate`。必須 `input` と任意の model/response_format/speed/diffusion fields を JSON で送り、response_format に対応する非空バイナリ音声を検証して `--output-file` に保存する。`--http-headers` で追加 request header を指定できる。response_format は WAV/MP3/FLAC/PCM/Opus、speed は 0.25〜4。形式と diffusion parameters の利用可否はモデルに依存し、live model behavior remains unverified |
| `videos segment --backend vllm` | vLLM-Omni `POST /v1/videos/segmentations` に `--input-video` と multipart JSON options を送る。`--http-headers` で追加 request header を指定できる。prompt または prompts から最大16 distinct concepts を指定でき、optional `mask_video` を返す。各 frame/object の ID、box/score、COCO uncompressed RLE mask と optional base64 MP4 を検証する。最大512 MiB/2048 frames、対応 model と live runtime は未検証 |
| `videos depth --backend vllm` | vLLM-Omni `POST /v1/videos/depth` に `--input-video` と `input_size` / `max_res` / `frame_stride` / `colormap` / `return_depth` を multipart 送信する。`--http-headers` で追加 request header を指定できる。base64 MP4 と任意 NPZ を検証・復号し、`--output-file` に `.mp4` / `.npz` として保存する。frame indices と任意 camera intrinsics/extrinsics の shape・有限値を検証する。最大512 MiB/2048入力frames。Video Depth Anything と Depth Anything 3 で制約が異なり、model/runtime behavior は未検証 |
| `videos bodies --backend vllm` | vLLM-Omni `POST /v1/videos/bodies` に multipart video と caller-supplied frames/boxes、任意 intrinsics を送る。`--http-headers` で追加 request header を指定できる。frame/instance 上限、box、COCO RLE mask、intrinsics、70 keypoints、camera translation、MHR rig arrays と optional vertices NPZ signature を検証し、vertices は `--output-file` の `.npz` に保存する。最大512 MiB/2048 frames、vertices 使用時1024 instances。SAM 3D Body checkpoint は非OSS SAM License で、利用・配布条件を確認する。server/model runtime は未検証 |
| `videos create\|create-sync\|list\|show\|content\|delete --backend vllm` | vLLM-Omni Videos API の非同期 multipart job 作成、同期 MP4 作成、job 一覧・状態取得、MP4/LiDAR NPZ content download、削除を行う。`--http-headers` で追加 request header を指定できる。create 系は JSON body と `--video-upload field=path` を繰り返して upload role/file を指定する。`create-sync` と `content` は binary response を `--output-file` へ保存する。モデル機能と server runtime は未検証 |
| `videos stream-output --backend vllm` | `/v1/realtime/video` へ m4s session を開始し、metadata に続く binary frame の byte length を検証して受信順に `.mp4` へ保存する。`error` event も JSON Lines として stdout へ出し、その後 message を stderr へ報告して command failure とする。metadata は JSON Lines で stdout に出る。`--video-output-controls-file` は任意の JSON array を読み、finite・非負・非減少の `at` 秒と `event` object を持つ各 item から `session.playback` / `session.interaction` / `session.ping` / `session.stop` を `video.start` 後に送信する。playback は非負 finite の `position_seconds`、interaction は object の `interaction.event`、ping/stop は `type` のみを受け付け、stop は最終 item に限る。空 array は有効。pacing 有効時は playback event が最低1つ必要。予定時刻は実際の player 状態に追従しない。fragmented MP4 は progressive MP4 と異なり、必要なら外部 remux を行う。 |
| `speech create --backend vllm` | vLLM-Omni `POST /v1/audio/speech`。必須 `input` と任意 `model`/voice/拡張 JSON fields、WAV/MP3/FLAC/PCM/Opus の binary response を検証して `--output-file` に保存。`--http-headers` で追加 request header を指定できる。`stream_format:"audio"` は WAV/PCM raw byte streaming、SSE (`stream:true` または `stream_format:"sse"`) は `speech.audio.delta` Base64 decode、`speech.audio.done` usage/終端、error event 検証に対応。vLLM-Omni と TTS model が必要 |
| `speech batch --backend vllm` | vLLM-Omni `POST /v1/audio/speech/batch`。1〜32件の `items[].input` と per-item override、部分失敗を含む応答・音声形式・Base64・token usage/count を検証。`--http-headers` で追加 request header を指定できる。成功音声を `--output-file` を基に `-0001` 等の番号付きファイルへ保存し、JSON summary を出力。項目失敗時は成功項目を保存した上で exit 1 |
| `speech stream --backend vllm` | vLLM-Omni WebSocket `/v1/audio/speech/stream`。`--prompt` または `--prompt-file` の UTF-8 テキストを code point boundary で分けて `input.text` として送り、最後に `input.done` を送る。`--request-json` は `session.config` の REST speech parameters として使い、`input`/`stream`/`stream_format` は含めない。buffered/commitment、sentence/clause split、PCM/WAV、binary `stream_audio` に対応。`audio.start`/binary/`audio.done` の segment index と byte count を検証し、`session.done` の完了 segment 数を検証する。各 segment を別ファイルに保存し、複数 segment は `--output-file` の basename に `.0001` などを付ける。vLLM-Omni TTS model が必要 |
| `speech duplex --backend vllm` | vLLM-Omni WebSocket `/v1/realtime?duplex=1`。新規 session は `--request-json` object を `session.update` 内へ送り、`--model` を適用する。複数の `--websocket-send` JSON event を `session.created` 後に順番に送信し、server event sequence と session lifecycle を検証する。応答中も入力 event を送信し、後続の `response.create` は応答完了まで保留する。barge-in と audio truncate event は server capabilities により送信可否を検査する。`input.text.append` は `optional_input_modalities` の text 宣言と `auto_response` を検査し、空入力を拒否する。切断済み session は session ID、最新 resume token、最後に受信した sequence で `autostart=0` に接続し、`session.resume` / `session.resumed` と replay sequence を検証する。受信 event は `session.event_ack` で確認する。resume token は再接続資格情報として秘密情報扱いし、JSON Lines 出力を保護する。`response.done` 指定数の後に `session.close` を送り `session.closed` を待つ。応答 event は JSON Lines として標準出力へ出す。`--network-request-timeout` は省略時600秒、指定値は1..2147483秒。duplex plugin と `session_mode: duplex` deployment が必要。物理 audio device の入出力は行わない |
| `robot-policy session --backend vllm` | vLLM-Omni OpenPI WebSocket `/v1/realtime/robot/openpi`。`--api-key` は `Api-Key` authorization scheme で送る。`--request-json` は非空 `requests` array を持つ script object とし、各 object は既定で infer、または `endpoint: reset` を指定する。infer には任意の `session_id`、`seed`、model-dependent `sampling_params.n` を含められる。
 > 1` の場合は response action array が3次元で、先頭 batch 軸が要求 sample 数と一致することを検証する。接続直後の binary MessagePack `policy_server_config` と各 response を JSON Lines で出力する。infer/reset は一件ずつ同じ接続で binary MessagePack として送信し、NumPy ndarray marker は `__ndarray__`、`dtype`、`shape`、Base64 `data_base64` で表す。受信 decoder は official OpenPI client が map key を MessagePack bin で送る形式を string key に正規化する。推論応答は単一 ndarray または各値が ndarray の string-keyed object であることを検証し、その他の schema はロード済み policy に依存する。payload 上限は64 MiB。`--network-request-timeout` は省略時600秒、指定値は1..2147483秒。物理ロボット制御は行わない |
| `speech create --backend koboldcpp` | 既定では KoboldCpp native `POST /api/extra/tts` へ JSON `input` と voice/language/seed options を送信する。native/OpenAI-compatible TTS は起動時に TTS model (`--ttsmodel`) を必要とする。Qwen3TTS と OuteTTS は追加で WavTokenizer model (`--ttswavtokenizer`) が必要。voice cloning は speaker encoder 対応の Qwen3TTS と `--ttsdir` に配置した音声に依存する。`--http-headers` は各 speech route に追加 header を渡す。`--http-path /v1/audio/speech\|/audio/speech` は OpenAI-compatible endpoint/alias を使い Bearer password を送る。`--http-path /tts_to_audio` では XTTS `POST /tts_to_audio` へ JSON `text`、optional `speaker_wav`/`language` を送信し、Bearer password を使わず `--api-key` を拒否する。各経路で WAV/MP3 content type の非空 binary response を検証し `--output-file` へ保存。native 経路のみ `use_mp3` alias を受け付ける。既定 port は 5001 |
| `speech speakers --backend koboldcpp` | KoboldCpp `GET /api/extra/speakers_list` を既定で呼び出し、または `--http-path /v1/audio/voices\|/audio/voices\|/speakers_list\|/speakers` で OpenAI/XTTS 互換 route を選択する。ネイティブ/XTTS speaker-list JSON string array、OpenAI 互換 `{status:"ok",voices:string[]}`、XTTS `/speakers` JSON object array を検証し、応答 JSON を標準出力へ返す。endpoint は公開され API password 不要のため `--api-key` を拒否し、reverse proxy header は `--http-headers` で指定できる。既定 port は 5001 |
| `voices list --backend vllm` | vLLM-Omni `GET /v1/audio/voices` を呼び出し、built-in voice string array と uploaded voice metadata array の schema を検証して JSON を標準出力へ返す。`--api-key` による Bearer auth と `--http-headers` による追加 header に対応。既定 port は 8000 |
| `voices upload --backend vllm` | `--input-audio`、`--voice-name`、`--consent-record-id` を multipart `POST /v1/audio/voices` へ送る。対応拡張子と10 MiB上限を検証し、先に registry を取得して built-in 名との衝突を拒否する。同名 uploaded voice は upstream default に従って置換する。上書き禁止は server の immutable registration policy で設定する。任意の `--voice-reference-text` と `--voice-description`、Bearer auth と `--http-headers` に対応。 |
| `voices delete --backend vllm` | `--voice-name` の upload 済み存在を先に registry で確認してから `DELETE /v1/audio/voices/{name}` を呼び出す。built-in voice は削除対象にできない。Bearer auth と `--http-headers` に対応 |
| `music prepare\|generate\|transcribe --backend koboldcpp` | KoboldCpp native `/api/extra/music/prepare` は JSON options を送り plan object を出力。`/api/extra/music/generate` は `--request-json` または JSON `--request-body-file` から plan を読み、requested WAV/MP3 binary response を `--output-file` に保存。`/api/extra/music/transcribe` は `--input-audio` の multipart `file` または `--request-json` の base64/data-URL `audio_data` を受け付け、`text` と `abc` を含む JSON を出力する。両入力方式は併用できない。JSON options で MP3 を選べる。既定 port は 5001 |
| `--llama-cpp-realtime-sample-rate` | llama.cpp Realtime transcription の PCM16 mono sample rate。`speech realtime-transcribe --backend llama-cpp` でのみ登録し、8000〜192000 Hz を必須とする。vLLM は 16000 Hz 固定のためこの option を登録せず、CLI/INI で指定すると unknown option として拒否する。入力 file に WAV header は含めない |
| `responses create --backend koboldcpp\|lm-studio\|llama-cpp\|ollama` | OpenAI Responses `POST /v1/responses` へ model/input を含む JSON を送り、通常は response object、`stream:true` では受信 SSE event の JSON `type` と event 名を照合し、terminal event の欠落・後続 event・失敗 event を検出してから受信 chunk bytes を逐次標準出力へ出力。SSE の空行 delimiter 前に EOF となった trailing frame は dispatch せず、terminal event 欠落として扱う。追加 request header は `--http-headers` で指定でき、`stream:true` の request にも転送する。明示した `--max-tokens` / `--temperature` / `--top-p` は対応する JSON field を上書きし、ほかの field は保持する。token 上限は KoboldCpp の `max_tokens`、他3 backend の `max_output_tokens` へ mapping する。KoboldCpp は既定 port 5001 で `--http-path /responses` により documented alias を選択可能。llama.cpp は既定 port 9931 で同 alias を選択可能、Responses input を Chat Completions request に変換する。Ollama は v0.13.3+ の stateless API のみ対応し、`previous_response_id` と `conversation` を拒否 |
| `responses compact --backend ollama` | Ollama v0.34.0+ の `POST /v1/responses/compact` へ stateless `model`/`input` を送り、`response.compaction` envelope と compaction item / usage を検証して `encrypted_content` を保持した JSON を出力。任意の `--http-headers` を proxy 等の追加 header として送信 |
| `responses count-tokens --backend llama-cpp` | `POST /v1/responses/input_tokens` へ Responses input を送り、`response.input_tokens` object と非負の `input_tokens` を検証して出力。追加 proxy header は `--http-headers` で指定できる。`--http-path /responses/input_tokens` で route alias を選択可能 |
| `completions create --backend text-generation-webui\|koboldcpp\|lm-studio\|llama-cpp\|vllm\|ollama` | OpenAI-compatible `POST /v1/completions` へ string/array `prompt` を含む JSON を転送し、JSON response を出力。明示した `--max-tokens` / `--temperature` / `--top-p` は対応する JSON field を上書きし、repeated `--stop-sequence` は `stop` array を上書きする。他 field は保持する。`stream:true` は SSE choices/usage/`[DONE]` を検証しながら原文 bytes を逐次出力する。llama.cpp は `/completions`、LM Studio は REST v0 `/api/v0/completions` を `--http-path` で選択可能 |
| `chat-completions create --backend text-generation-webui\|koboldcpp\|lm-studio\|llama-cpp\|vllm\|ollama` | OpenAI-compatible `POST /v1/chat/completions` へ messages JSON を転送し、JSON response を出力。明示した `--max-tokens` / `--temperature` / `--top-p` は対応する JSON field を上書きし、repeated `--stop-sequence` は `stop` array を上書きする。他 field は保持する。`stream:true` は SSE の choice/usage/`[DONE]` を検証しながら原文 bytes を逐次出力する。KoboldCpp/llama.cpp は `/chat/completions`、LM Studio は REST v0 `/api/v0/chat/completions` を `--http-path` で選択可能。`tools`/`tool_choice`/`tool_calls` を保持し、tool execution は呼び出し側が行う |
| `chat-completions count-tokens --backend llama-cpp` | `POST /v1/chat/completions/input_tokens` へ model/messages を送り、`response.input_tokens` object と非負の `input_tokens` を検証して出力。追加 proxy header は `--http-headers` で指定できる。`--http-path /chat/completions/input_tokens` で unversioned alias を選択可能 |
| 
ative-chat create --backend lm-studio` | LM Studio native `POST /api/v1/chat` へ model/input を含む JSON を送り、明示した `--max-tokens` / `--temperature` / `--top-p` を `max_output_tokens` / `temperature` / `top_p` に反映し、通常は chat response object、`stream:true` では named SSE events を byte 単位で逐次標準出力へ出力。event 名と JSON type、`chat.start` / `chat.end` の完了、終端 result を検証し、`error` event は出力後に command failure とする。`--http-headers` は両 transport で proxy 用 header を追加する |
| 
ative-chat create --backend ollama` | Ollama native `POST /api/chat` へ model/messages/tools を含む JSON を送り、明示した `--max-tokens` / `--temperature` / `--top-p` / repeated `--stop-sequence` を `options.num_predict` / `options.temperature` / `options.top_p` / `options.stop` に反映し、非 streaming response JSON または `stream:true` の NDJSON records を出力。streaming records は assistant message、metrics、終端 chunk を検証し、原文を保持する。API key は Bearer authorization で送る。`--http-headers` は両 transport で proxy 用 header を追加する。 |
| 
ative-chat create --backend ollama\|koboldcpp` | Ollama native-compatible `POST /api/chat` へ model/messages/tools を含む JSON を送り、明示した `--max-tokens` / `--temperature` / `--top-p` / repeated `--stop-sequence` を `options.num_predict` / `options.temperature` / `options.top_p` / `options.stop` に反映し、非 streaming response JSON または `stream:true` の NDJSON records を出力。streaming records は assistant message、metrics、終端 chunk を検証し、原文を保持する。KoboldCpp の既定 port は 5001、Ollama は 11434。両 backend の API key/password は Bearer authorization で送る。`--http-headers` は両 transport で proxy 用 header を追加する。 |
| 
ative-generate create --backend ollama\|koboldcpp` | Ollama native-compatible `POST /api/generate` へ model/prompt と API 固有 JSON fields を送り、明示した `--max-tokens` / `--temperature` / `--top-p` / repeated `--stop-sequence` を `options.num_predict` / `options.temperature` / `options.top_p` / `options.stop` に反映し、`stream:false` の JSON response または既定/`stream:true` の NDJSON records を出力。response field、metrics、終端 record、NDJSON media type を検証し、record bytes を保持する。KoboldCpp の既定 port は 5001、Ollama は 11434。KoboldCpp password は `--api-key` で Bearer authorization として送る。 |
| `usage show --backend ollama` | `GET https://ollama.com/api/usage` に Bearer API key と `range`/`scope`/optional `group_by=model` を送り、totals、時刻付き buckets、model groups の response contract を検証して JSON を出力。current plan の `usage_usd`/token counts と、legacy plan の request-count-only metrics を扱う。included/purchased credit balance は別操作 `balance show` が取得する。`--http-headers` は追加 header を転送します。既定 range は7日。 |
| `usage show --backend text-generation-webui` | `GET /v1/billing/usage` を呼び出し、任意の日付 option は実在する暦日 `YYYY-MM-DD` として検証してから `start_date` / `end_date` query に渡し、非負の numeric `total_usage` を検証して JSON を出力。既定 port は5000。API key が設定されている場合は Bearer authorization を使う。現在の upstream handler は fixed zero を返し、date query parameters を無視する。 |
| `balance show --backend ollama` | `GET https://ollama.com/api/balance` に Bearer API key を送り、current credits または legacy session/weekly limits を検証して JSON を出力。`--http-headers` は追加 header を転送します。 |
| `cloud status --backend ollama` | Local Ollama の experimental `GET /api/status` を呼び出し、`cloud.disabled` と `cloud.source` (
one`/`env`/`config`/`both`) を検証して JSON を出力。v0.16.2 以降。`--http-headers` は追加 header を転送します。 |
| `account show --backend ollama` | Local Ollama `POST /api/me` を呼び出す。signed-in 時は UUID/email/name と optional profile fields の JSON を検証し、signed-out の HTTP 401 は `error: unauthorized` と HTTPS `signin_url` を検証して JSON を出力。 |
| `account signout --backend ollama` | Local Ollama `POST /api/signout` を呼び出し、HTTP success と JSON 
ull` または空 body を検証。サーバーに保持された account を Ollama Cloud から切断する。 |
| `account disconnect --backend ollama --ollama-account-encoded-key <key>` | Local Ollama `DELETE /api/user/keys/{encodedKey}` を呼び出し、HTTP success を検証する。`encodedKey` は path segment として percent-encode される。 |
| `blobs exists --backend ollama --ollama-blob-digest sha256:<64-lowercase-hex>` | `HEAD /api/blobs/{digest}` を呼び出し、200/404 を `exists` JSON に変換。 |
| `blobs create --backend ollama --ollama-blob-digest sha256:<64-lowercase-hex> --request-body-file <file>` | file reader 注入で raw bytes を読み、`application/octet-stream` の `POST /api/blobs/{digest}` を行い、新規作成の201または既存 blob の200を検証。 |
| `models recommendations --backend ollama` | Ollama の experimental `GET /api/experimental/model-recommendations` を呼び出し、model recommendation fields、thinking controls、app mapping の schema を検証して JSON を出力。v0.22.1 以降。`--http-headers` は追加 header を転送します。 |
| `web search --backend ollama` | `--ollama-web-target hosted`（既定）は `POST https://ollama.com/api/web_search`、`local` は v0.18.0 以降の Ollama server に `POST /api/experimental/web_search` を送る。local route は experimental で、Ollama server 自身が hosted route へ署名付きで中継するため、server の sign-in と cloud enabled が必要（`OLLAMA_NO_CLOUD=1` では 403）。client の `--api-key` は local target で禁止。query と max_results（1～10、既定5）を送り、各 result の title/url/content は任意項目として存在時に型を検証し、JSON を出力。 |
| `web search --backend koboldcpp --query <text>` | `POST /api/extra/websearch` に `{"q":"<text>"}` を送信し、Bearer API key があれば認証に使い、JSON 配列を検証して応答をそのまま出力。機能無効時は空配列が返る。 |
| `web fetch --backend ollama` | `--ollama-web-target hosted`（既定）は `POST https://ollama.com/api/web_fetch`、`local` は v0.18.0 以降の Ollama server に `POST /api/experimental/web_fetch` を送る。local route は experimental で、Ollama server 自身が hosted route へ署名付きで中継するため、server の sign-in と cloud enabled が必要（`OLLAMA_NO_CLOUD=1` では 403）。client の `--api-key` は local target で禁止。`--ollama-web-url` の URL を送り、任意の title/content/links を存在時に型検証し、JSON を出力。 |
| `embeddings create --backend ollama\|koboldcpp` | Native `/api/embed` を既定で使い、入力数と一致する同一次元ベクトルを検証。KC は既定 port 5001、Ollama は 11434。KC は `--embedding-target /v1/embeddings` で OpenAI-compatible route、`/api/extra/embeddings` で native route を選択できる。後者は単一の非空 `input` 文字列と任意の boolean `truncate` を送り、OpenAI-style records/model/usage response を検証する。`--embedding-target /api/embeddings` では `--prompt` に単一の非空入力を要求し、deprecated な旧形式の `embedding` vector を扱う。`/v1/embeddings` では OpenAI-compatible の data record/index/model/usage schema を検証し、`encoding_format` が `float` の場合は数値 vector、KoboldCpp で `base64` の場合は文字列 vector を受け付けます。 |
| `embeddings create --backend vllm` | OpenAI-compatible `/v1/embeddings` に text input/batch、token-ID array、または `--embedding-options` の `input` override として messages-shaped multimodal input を送り、input 件数に対応する record、index、model、non-negative usage を検証する。override は typed `--prompt`、`--embedding-input`、`--embedding-token-ids` と併用できない。`encoding_format:float` は numeric vector、`base64` は non-empty string vector を受け付ける。利用可能性は embedding model/task/server chat template に依存する。 |
| `generate --backend ollama` with OpenAI completion target override | `/v1/completions` または `/v1/chat/completions` を選択すると OpenAI-compatible request/response path を使う。片方だけを指定したときはもう片方も compatibility endpoint を既定にする。OpenAI-compatible route を使う typed `generate` は、選択中 mode に対応した route の場合に限り `--request-json` で completion の suffix/best_of/echo/logit_bias/user/n:1 と chat の response_format/reasoning_effort/reasoning を追加できる。native `/api/generate` / `/api/chat` では `--request-json` を拒否する。generated fields は override 不可。native routes は default。 |
| `decisions create --backend lm-studio` | LM Studio `POST /v1/decisions` へ model/input/questions JSON を送り、answers を含む response JSON を標準出力へ出力。`--http-headers` で追加 header を指定可能 |
| `decisions create --backend vllm` | vLLM `POST /v1/decisions` へ text input と predicate/choice/score questions を送り、1質問ごとの answers と optional usage を検証して response JSON を出力。`--http-headers` で追加 header を指定可能 |
| `messages create --backend text-generation-webui\|koboldcpp\|lm-studio\|vllm\|llama-cpp\|ollama` | Anthropic `POST /v1/messages` へ Messages JSON を送り、明示した `--max-tokens` は `max_tokens` を、`--stop-sequence` は `stop_sequences` array を上書きし、他の JSON field は保持する。stop sequence は複数指定できる。`--temperature` / `--top-p` は共通 option として登録しない。message JSON または `stream:true` の SSE events を標準出力へ出力。既定 port は TG 5000、KoboldCpp 5001、LM Studio 1234、vLLM 8000、llama.cpp 9931、Ollama 11434。TG は model 省略時にロード中の model を使い、他 backend では model が必須。TG/LM Studio は `x-api-key`、KoboldCpp/vLLM/llama.cpp/Ollama は Bearer API key を使う。Ollama には既定 `anthropic-version: 2023-06-01` を付け、未対応の `tool_choice`、`metadata`、prompt cache fields を拒否する。Ollama の count-tokens は非対応で、count-tokens は vLLM/llama.cpp のみ |
| `messages count-tokens --backend vllm\|llama-cpp` | Anthropic `POST /v1/messages/count_tokens` へ model/messages と optional token-count settings を送り、非負整数 `input_tokens` と任意の context-management summary を検証して出力。既定 port は vLLM 8000、llama.cpp 9931。`--http-headers` で reverse-proxy header を指定可能。 |
| `vertex-ai predict --backend llama-cpp` | llama.cpp `AIP_MODE=PREDICTION` の `POST /predict`（`AIP_PREDICT_ROUTE` により変更可能）へ Vertex AI JSON を送り、`--http-headers` で reverse-proxy header を転送して direct chat response、`instances` / `predictions` envelope、単一 instance の SSE を処理。`@requestFormat` で内部 route の alias/path を選択。既定 port は 9931。 |
| `systemone create --backend lm-studio` | LM Studio Jev-compatible `POST /v1/systemone` へ model/state/questions JSON を送り、question ID 対応の answers JSON を標準出力へ出力。`--http-headers` で追加 header を指定可能 |
| `systemone create --backend vllm` | vLLM `POST /v1/systemone` へ model/state/questions JSON を送り、各 question ID に対応する answers を検証して JSON を標準出力へ出力。`--http-headers` で追加 header を指定可能 |
| `systemone create --backend ollama` | Ollama `POST /v1/systemone` へ model/state/questions と任意 images/keep_alive を送り、各 question ID の answer と input/output token usage を検証して JSON を標準出力へ出力。`--http-headers` で追加 header を指定可能。Ollama v0.35.0+。クラウド model はサインイン済み local server 経由で v0.40.5+。 |
| `batch-chat create --backend vllm` | vLLM `POST /v1/chat/completions/batch` へ複数 conversation を送り、conversation ごとの choices JSON を標準出力へ出力 |
| `rerank create --backend vllm\|llama-cpp` | vLLM の `/v1/rerank` または llama.cpp の `/reranking` へ request JSON を送り、結果形式別に index と score を検証して標準出力へ出力。llama.cpp は Jina `documents` / object response と TEI `texts` / array response に対応 |
| `pooling create --backend vllm` | vLLM `POST /pooling` へ model/input と任意 task を送り、任意の入れ子構造を保った pooling JSON を検証して標準出力へ出力 |
| `classify create --backend vllm` | vLLM `POST /classify` へ input を送り、各入力の label・probability vector・class 数を検証して標準出力へ出力 |
| `score create --backend vllm` | vLLM `POST /score` または `/v1/score` へ queries/documents を送り、各 score と input index を検証して出力。route は `--http-path` で選択 |
| `cohere-embed create --backend vllm` | vLLM `POST /v2/embed` へ Cohere Embed v2 の texts/images/inputs と embedding options を送り、各 requested type の vector 数・値型を検証して出力 |
| `cohere-chat create\|stream --backend vllm` | vLLM の任意 `POST /cohere/v2/chat` に Cohere Chat v2 JSON を送り、通常 JSON response envelope または Cohere SSE `message-start` → `message-end` event lifecycle を検証。Streaming は元 event chunk を標準出力へ転送し、明示 `--model` は body の model を上書きする。server には Cohere SDK と `VLLM_ENABLE_COHERE_API=1` が必要 |
| `render create --backend vllm --http-path /cohere/v2/chat/render` | Cohere Chat v2 request を vLLM token-in renderer に送り、token IDs を検証。Cohere SDK・`VLLM_ENABLE_COHERE_API=1` に加え、server の scale-out または tokens-only 設定が必要 |
| `moderations create --backend text-generation-webui` | Text Generation Web UI `POST /v1/moderations` へ input を送り、moderation results JSON を標準出力へ出力 |
| `images generate --backend text-generation-webui` | Text Generation Web UI `POST /v1/images/generations` へ prompt と任意の画像生成 JSON fields を送り、`created` と `data[]` の画像 JSON 応答を検証して標準出力へ出す。endpoint は固定で `--http-path` は受け付けず、画像を直接保存しないため `--output-file` も受け付けない |
| `images generate --backend koboldcpp` | KoboldCpp OpenAI-compatible `POST /v1/images/generations` または `/images/generations` は `created` と単一 base64 PNG を検証して保存する。`--http-path /sdapi/v1/txt2img` は A1111 JSON request を送信し、単一画像応答 envelope を検証して PNG を保存する。A1111 animated/video response は全 JSON を保持する `backend-api request` で扱う。追加 HTTP headers を `--http-headers` で指定可能 |
| `images generate --backend vllm` | vLLM-Omni `POST /v1/images/generations` へ OpenAI-compatible JSON を送り、
` の1〜10件の PNG/JPEG/WebP base64 を形式署名検証・復号して連番保存する。`--http-headers` で reverse proxy 用の追加 header を指定できる。`output_compression` は0〜100。`response_format:"file"` は1件なら指定画像形式、複数なら ZIP 応答を検証して保存。`model` は `--model` で上書き可能。形式・拡張 parameter はモデル依存 |
| `images segment --backend vllm` | vLLM-Omni `POST /v1/images/segmentations` へ画像1件と JSON parameter を multipart 送信する。`--http-headers` で reverse proxy 用の追加 header を指定できる。prompt または最大64件の exemplar boxes が必要。score/mask threshold、box labels、PNG base64/RLE mask の response schema を検証して JSON を標準出力へ返す。Segmentation 対応モデルが必要 |
| `images edit --backend vllm` | vLLM-Omni `POST /v1/images/edits` へ prompt と local image/mask file または URL を multipart 送信する。`--http-headers` で追加 HTTP header を指定できる。JSON response は要求数の PNG/JPEG/WebP base64 image を形式署名検証して保存する。`stream:true` は SSE の AR text delta、final image、`[DONE]` を検証し、delta を標準出力へ出す。streaming は multi-stage image edit pipeline のみ対応 |
| `images edit --backend koboldcpp` | OpenAI-compatible `POST /v1/images/edits` または `/images/edits` は画像・任意 mask と JSON options を multipart 送信する。`--http-path /sdapi/v1/img2img` は画像を base64 `init_images` にし、任意 mask を JSON field として A1111 route へ送り、単一画像応答 envelope を検証して PNG を保存する |
| `images interrogate --backend koboldcpp` | KoboldCpp の A1111互換 `POST /sdapi/v1/interrogate` へ1画像を Base64 JSON で送り、CLIP/DeepDanbooru caption を検証して出力 |
| `images progress --backend koboldcpp` | KoboldCpp の A1111互換 `GET /sdapi/v1/progress` から genkey/skip_current_image を指定して進捗 JSON を検証・取得 |
| `images cached-result --backend koboldcpp` | `--request-json` に必須 `genkey` を指定して A1111互換 `GET /sdapi/v1/get_last.json` の cached result object を検証・取得。未キャッシュ key の 404 はエラーとして扱う |
| `images samplers --backend koboldcpp` | 公開 A1111互換 `GET /sdapi/v1/samplers` を呼び、required 
ame`、`aliases[]`、string-valued `options` と追加fieldを検証・出力。認証を要求せず `--api-key` は適用外。reverse proxy の追加 header は `--http-headers` で指定できる |
| `images models --backend koboldcpp` | 公開 A1111互換 `GET /sdapi/v1/sd-models` を呼び、checkpoint `title`、`model_name`、`filename` と nullable hash/config 情報を検証・出力。認証を要求せず `--api-key` は適用外。reverse proxy の追加 header は `--http-headers` で指定できる |
| `images options --backend koboldcpp` | 公開 A1111互換 `GET /sdapi/v1/options` を呼び、実行中 WebUI の設定 object を拡張 field を含めて JSON 出力。`--http-headers` で追加 header を指定でき、`--api-key` は適用外 |
| `images latent-upscale-modes --backend koboldcpp` | 公開 A1111互換 `GET /sdapi/v1/latent-upscale-modes` を呼び、KoboldCpp が常に返す空 array を確認・出力。`--http-headers` で追加 header を指定でき、`--api-key` は適用外 |
| `images schedulers --backend koboldcpp` | 公開 A1111互換 `GET /sdapi/v1/schedulers` を呼び、required 
ame`/`label` と optional `aliases[]`/`default_rho`/
eed_inner_model` の型を検証して出力。認証を要求せず `--api-key` は適用外。reverse proxy の追加 header は `--http-headers` で指定できる |
| `images upscalers --backend koboldcpp` | KoboldCpp の A1111互換 `GET /sdapi/v1/upscalers` を呼び、利用可能な upscaler 名と任意 metadata を検証・取得 |
| `images upscale --backend koboldcpp` | KoboldCpp の A1111互換 `POST /sdapi/v1/upscale` へ1画像と Extras options を送り、base64 PNG/JPEG/WebP を検証・復号して拡張子を合わせて保存 |
| `images upscale-batch --backend koboldcpp` | KoboldCpp の A1111互換 `POST /sdapi/v1/extra-batch-images` へ複数画像を一括送信し、結果数と各画像データを検証して `--output-file` を基に連番・形式別ファイルへ保存 |
| `health check --backend text-generation-webui` | Text Generation Web UI `GET /v1/internal/health` を呼び、health JSON を標準出力へ出力。`--http-headers` で追加 header を指定可能 |
| `health check --backend llama-cpp` | llama.cpp public `GET /health` を呼び、`status=ok` を含む JSON を検証して出力。`--http-path /v1/health` で versioned alias を選択可能。モデル準備中の HTTP 503 は失敗、API key は送信せず、追加 header は `--http-headers` で指定可能 |
| `health check --backend koboldcpp` | KoboldCpp v1.97 以降の公開 `GET /ping` を呼び、2xx を healthy として応答本文を標準出力へ出力。既定 port は 5001。reverse proxy 用の追加 header は `--http-headers` で指定でき、`--api-key` は受け付けない |
| `health check --backend ollama` | Ollama の `GET /` を呼び、HTTP 成功と本文 `Ollama is running` を検証して出力。`--http-method HEAD` は空本文の HEAD request を実行し、HTTP 成功を検証する。指定可能な method は GET/HEAD。`--http-headers` で reverse proxy 用の追加 header を送信できる。既定 port は `11434` |
| `health check --backend vllm` | vLLM `GET /health` liveness probe を呼び、2xx 応答を成功として body を標準出力へ出力。reverse proxy 等の追加 header は `--http-headers` で指定できる |
| `health ready --backend vllm [--vllm-server-health-timeout-seconds <seconds>]` | vLLM `GET /health_generate` generation-readiness probe を呼ぶ。`timeout_s` は各 engine rank の probe 応答待ち時間で、正の有限秒数を指定できる。省略時は server default 20 s。endpoint は sleeping/paused、engine dead、probe timeout/failure 等で503となり得るため、liveness 判定には `health check` (`/health`) を使う。これは HTTP client deadline ではない。client 側は別途 `--network-request-timeout` の制約を受け、小さい値が先に満了すると server probe 完了前に接続を終了する場合がある。`--http-headers` で追加 header を指定でき、readiness endpoint は API-key 認証対象外。2xx 応答を成功、HTTP 503 等を失敗として扱う |
| `server version --backend vllm` | vLLM `GET /version` を呼び、`version` が空でない文字列の JSON object を検証 |
| `server load --backend vllm` | vLLM `GET /load` を呼び、非負整数 `server_load` を含む JSON object を検証 |
| `server metrics --backend vllm` | vLLM `GET /metrics` を呼び、Prometheus HELP/TYPE records を含む body を標準出力へ出力 |
| `server tokenizer-info --backend vllm` | vLLM `GET /tokenizer_info` を呼び、tokenizer configuration JSON object を標準出力へ出力。endpoint は既定で無効なため server 起動時に `--enable-tokenizer-info-endpoint` が必要。tokenizer/chat template 情報を公開するため、必要な環境に限って有効化する。vLLM の現行 Rust frontend は route を未実装として501を返すため、Python frontend を使用する |
| `server info --backend vllm` | vLLM `GET /server_info?config_format=json` を呼び、設定・環境情報を含む JSON object を検証して出力。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server pause --backend vllm` | vLLM `POST /pause?mode=<abort\|wait\|keep>` で generation を pause。`--vllm-server-pause-mode` の既定 `abort` は実行中 request を中断する。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server checkpoint-prepare\|checkpoint-status\|checkpoint-restore --backend vllm` | vLLM process checkpoint lifecycle を実行・照会する。prepare は POST で `--vllm-server-checkpoint-mode` (`abort`/`wait`/`keep`、既定 `wait`) を渡し、status は GET で200/503/500の state response を返し、restore は POST で復帰する。server 起動時に `--enable-sleep-mode` が必要 |
| `server ping --backend vllm` / `server invocations --backend vllm` | SageMaker health check は GET (任意 `--http-method POST`) で空応答、invocations は JSON `--request-json` を POST し model task に応じた inference response をそのまま返す。どちらも `--api-key` で保護されない |
| `server scale-elastic-ep --backend vllm` / `is-scaling-elastic-ep` | `--vllm-server-elastic-ep-options` の JSON body を POST `/scale_elastic_ep` へ送り、POST `/is_scaling_elastic_ep` で scaling status を取得する。必要な server configuration は `enable_expert_parallel`、`enable_elastic_ep`、`enable_eplb`、Ray data-parallel backend、および目標以上の `elastic_ep_max_dp_size`。scale route は `--api-key` の認証対象外で、Rust frontend では HTTP 501。 |
| `server resume --backend vllm` | vLLM `POST /resume` で generation を再開。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server is-paused --backend vllm` | vLLM `GET /is_paused` から pause 状態の boolean を取得。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server weight-info --backend vllm` | vLLM `GET /weight_info` から最新の確定済み weight version JSON object を取得。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server world-size --backend vllm` | vLLM `GET /get_world_size?include_dp=true` から data parallelism を含む positive integer `world_size` を取得。`include_dp=true` は TP × PP × DP、`--vllm-server-world-size-include-data-parallelism false` は TP × PP を返す。server は `VLLM_SERVER_DEV_MODE=1` が必要で、この endpoint は API-key 認証対象外 |
| `server is-sleeping --backend vllm` | vLLM `GET /is_sleeping` から boolean `is_sleeping` を取得。server 起動時の `VLLM_SERVER_DEV_MODE=1` と `--enable-sleep-mode` が必要 |
| `server sleep --backend vllm` | vLLM `POST /sleep` で level 0〜2 の sleep と既存 request の処理 mode を指定 |
| `server wake-up --backend vllm` | vLLM `POST /wake_up` で engine を復帰。`--vllm-server-wake-up-tags` により weights、KV cache、scheduling を選択可能 |
| `server omni-sleep --backend vllm --request-json <json>` | vLLM-Omni `POST /v1/omni/sleep` へ `stage_ids` と level 1 または 2 を送り、OmniACK fields を検証する。`--http-headers` で追加 header を指定可能 |
| `server omni-wake-up --backend vllm --request-json <json>` | vLLM-Omni `POST /v1/omni/wakeup` へ `stage_ids` を送り、OmniACK fields を検証する。`--http-headers` で追加 header を指定可能 |
| `server run --backend vllm --request-json <json>` | vLLM-Omni experimental `POST /v1/run` へ object `stage_input` と任意の非負整数 `replica_id` を送る。`--http-headers` で追加 header を渡す。request JSON と response body は stage 間転送用に保持する。server 側で `VLLM_OMNI_ENABLE_RUN_ENDPOINT=1` が必要で、stage 0 の入力構築と final output の decode は caller が行う。信頼できる caller のみに公開し、長時間推論用 timeout を指定する |
| `server release-kv-cache --backend vllm` | level 0 pause 完了後に vLLM `POST /release_kv_cache_memory` で KV cache の物理 GPU memory を解放 |
| `server reset-prefix-cache --backend vllm` | vLLM `POST /reset_prefix_cache` で prefix cache を reset。`--vllm-server-reset-running-requests` と `--vllm-server-reset-external-cache` で実行中 request と external connector cache の扱いを指定 |
| `server reset-mm-cache --backend vllm` | vLLM `POST /reset_mm_cache` で multimodal processor cache を reset。`VLLM_SERVER_DEV_MODE=1` が必要 |
| `server reset-encoder-cache --backend vllm` | vLLM `POST /reset_encoder_cache` で encoder output cache を reset。weight update 後の stale encoder output invalidation に使う。`VLLM_SERVER_DEV_MODE=1` が必要 |
| `server kv-event-sources --backend vllm` | vLLM `GET /kv_event_sources` から DP rank ごとの KV event publisher 設定 object を取得する。engine core のない render-only server では空 object を返す。internal endpoint の情報を含む場合があり、API key 保護対象外 |
| `server fault-tolerance-apply --backend vllm` / `fault-tolerance-status` | vLLM `POST /v1/fault_tolerance/apply` で retry/scale_down を各 engine に指示し、`GET /v1/fault_tolerance/status` で `schema_version`、engine count、rank status を取得する。apply body は `--request-json` で渡し、`--http-headers` で追加 header を指定できる。両 operation は `--enable-fault-tolerance`、`--enable-expert-parallel`、FT 対応 all2all backend が必要で、scale_down は EPLB/redundant experts と checkpoint へのアクセスも必要 |
| `server start-profile --backend vllm` / `stop-profile` | vLLM `POST /start_profile` / `POST /stop_profile` で profiler を開始・停止する。開始には server 起動時の profiler configuration が必要で、trace は server 側に保存される。用途は local development/profiling で、推論に大きな overhead が加わる。開始時の任意 JSON body は `--vllm-server-profile-options` で渡す |
| `server init-weight-transfer\|start-weight-update\|start-draft-weight-update\|update-weights\|finish-weight-update\|set-weight-version\|shutdown-weight-transfer --backend vllm` | vLLM の weight-transfer control-plane lifecycle。`--vllm-server-weight-transfer-options` は JSON object を各 action の body として送る。init は `init_info` object、update は `update_info` object、finish は任意の `weight_version` non-empty string、set-version は必須の `new_version` non-empty string。その他の lifecycle action は空 body を既定とする |
| `server abort-requests --backend vllm` | vLLM `POST /abort_requests` で in-flight request を中断。`--vllm-server-abort-request-ids` を省略すると全件を対象とする。開発 endpoint は `VLLM_SERVER_DEV_MODE=1` が必要で、API key 認証対象外 |
| `server abort-token-requests --backend vllm` | vLLM `POST /inference/v1/abort_requests` で token-generation request を非同期中断。server が返す `request_id`（`generate-tokens-` prefix 付き）を `--vllm-server-abort-request-ids` で1件以上指定する。`/inference` の API-key 認証を適用する。`--tokens-only` server では `--http-path /abort_requests` で alias を明示できるが、この alias は API-key を受け付けない |
| `server collective-rpc --backend vllm` | vLLM `POST /collective_rpc` を実行し、all worker の result array を受け取る。CLI/INI は `VLLM_SERVER_DEV_MODE=1` の開発 endpoint が必要。任意 worker method を実行できるため信頼できる server に限定する。upstream は data-plane data ではなく control message のみを送ることを推奨する。 |
| `server weight-checker --backend vllm` | vLLM `POST /weight_checker` に `action=checksum\|reset\|compare` を送り、checksum map、reset status、または baseline 比較結果を検証する。`reset` は checker 対象の model parameter をゼロ化する（buffer、draft model、LoRA adapter は対象外）。操作中は inference を pause し、weight restore と compare 完了まで resume しない |
| `token-generation create --backend vllm` | token ID prompt と `sampling_params` を vLLM `POST /inference/v1/generate` へ渡す。`output_mode` に応じ token IDs、text、または `parse_context` を使った assistant message/delta を検証する。`stream:true` では SSE choices、usage chunk、`[DONE]` を検証し、raw bytes を逐次出力する。route は `--enable-scale-out` または `--tokens-only` で利用可能 |
| `generation stop --backend text-generation-webui` | Text Generation Web UI `POST /v1/internal/stop-generation` を呼び、JSON string `"OK"` を受け取る |
| `logits get --backend text-generation-webui` | Text Generation Web UI `POST /v1/internal/logits` へ prompt/options を送り、logits JSON を出力 |
| `chat-prompt create --backend text-generation-webui` | Text Generation Web UI `POST /v1/internal/chat-prompt` へ messages/options を送り、整形済み prompt JSON を出力 |
| `loras list --backend text-generation-webui` | Text Generation Web UI の admin API `GET /v1/internal/lora/list` から LoRA 名一覧を取得 |
| `loras load --backend text-generation-webui` | admin API `POST /v1/internal/lora/load` に `lora_names` 配列を送り、`"OK"` を受け取る |
| `loras unload --backend text-generation-webui` | admin API `POST /v1/internal/lora/unload` を呼び、`"OK"` を受け取る |
| `loras list --backend vllm` | `GET /v1/models` を呼び、served model とロード済み LoRA adapter を確認できるモデル一覧を検証して出力 |
| `loras load --backend vllm` | `POST /v1/load_lora_adapter` に `lora_name` / `lora_path` と任意 dynamic load option を送り、成功 body を出力 |
| `loras unload --backend vllm` | `POST /v1/unload_lora_adapter` に `lora_name` を送り、成功 body を出力 |
| `loras sagemaker-load --backend vllm` | `POST /adapters` に 
ame` / `src` と任意 dynamic load option を送り、成功 body を出力。入力 options は `lora_name` / `lora_path` を受け付ける |
| `loras sagemaker-unload --backend vllm` | `DELETE /adapters/{adapter_name}` を呼ぶ。入力 options の `lora_name` を path segment として URL encode する |
| `backend-api request\|stream --backend <text-generation-webui\|koboldcpp\|style-bert-vits2\|lm-studio\|llama-cpp\|vllm\|ollama>` | 任意 backend HTTP route へ method/path と JSON または raw body、Content-Type、追加 header を送る。`request` は応答全体、`stream` は受信 chunk を標準出力へ逐次出力。Style-Bert-VITS2 も共通の `--backend-host` / `--backend-port` を使用し、既定 port は 5001 とし、FastAPI OpenAPI/docs/custom routes にもアクセスできる。KoboldCpp は websearch、multiplayer、server-side data API、llama.cpp は conditional `/tools/tasks` JSON/SSE management API もこの経路で利用できる |
| `backend-api mcp --backend koboldcpp` | JSON-RPC 2.0 `initialize`、`tools/list`、`tools/call` を KoboldCpp `/mcp` へ POST し、request params、response ID、success/error envelope、および method-specific result を検証する。JSON-RPC error と tool content はそのまま出力 |
| `backend-api request\|stream --backend <text-generation-webui\|koboldcpp\|style-bert-vits2\|lm-studio\|llama-cpp\|vllm\|ollama>` | 任意 backend HTTP route へ method/path と JSON または raw body、Content-Type、追加 header を送る。`request` は応答全体、`stream` は受信 chunk を標準出力へ逐次出力。Style-Bert-VITS2 も共通の `--backend-host` / `--backend-port` を使用し、既定 port は 5001 とし、FastAPI OpenAPI/docs/custom routes にもアクセスできる。KoboldCpp は websearch、multiplayer、server-side data API、llama.cpp は conditional `/tools/tasks` JSON/SSE management API もこの経路で利用できる |
| `backend-api handshake --backend <text-generation-webui\|koboldcpp\|style-bert-vits2\|lm-studio\|llama-cpp\|vllm\|ollama>` | 指定 route へ WebSocket Upgrade handshake を送り、成功後に normal close する。request body と Content-Type は使わず、application frame の送受信はしない。 |
| `backend-api websocket --backend <text-generation-webui\|koboldcpp\|style-bert-vits2\|lm-studio\|llama-cpp\|vllm\|ollama>` | 指定 route で JSON object text frames と file-backed binary frames を送受信する。binary frames は text frames の後に指定順で送る。送信は `--websocket-send` / `--websocket-send-binary-file`、受信上限は `--websocket-receive-count` で指定する。peer が上限より前に close した場合は受信を終え、`style-bert-vits2` でも共通の `--backend-host` / `--backend-port` を使う。 |
| `embeddings create --backend text-generation-webui\|koboldcpp\|lm-studio\|llama-cpp\|vllm\|ollama` | 指定した LLM server の embeddings API を呼び出し、応答 JSON を標準出力へ出力 |
| `tokenize encode --backend llama-cpp` | llama.cpp の既定 `/tokenize` へテキストと tokenizer option を送り、token JSON を標準出力へ出力。`--http-headers` で追加 HTTP header を指定可能 |
| `tokenize decode --backend llama-cpp` | llama.cpp の既定 `/detokenize` へ token ID を送り、テキスト JSON を標準出力へ出力 |
| `tokenize encode --backend text-generation-webui` | Text Generation Web UI の `/v1/internal/encode` へ text を送り、token ID と長さの JSON を標準出力へ出力。`--http-headers` で追加 HTTP header を指定可能 |
| `tokenize decode --backend text-generation-webui` | Text Generation Web UI の `/v1/internal/decode` へ token ID を送り、text の JSON を標準出力へ出力 |
| `tokenize encode\|decode --backend koboldcpp` | KoboldCpp の `/api/extra/tokencount` または `/api/extra/detokenize` へ prompt / token ID を送り、応答 JSON を出力。`--http-headers` で追加 HTTP header を指定可能 |
| `tokenize encode --backend vllm` | vLLM `POST /tokenize` へ text prompt または `--tokenize-json` の chat messages/template/media fields を送り、token/count/model-length response schema を検証。`--http-headers` で追加 HTTP header を指定可能。route は API-key middleware 対象外のため `--api-key` は指定不可 |
| `tokenize decode --backend vllm` | vLLM `POST /detokenize` へ token ID を送り、`prompt` string response を検証。route は API-key middleware 対象外のため `--api-key` は指定不可 |
| `grammar convert --backend koboldcpp` | `schema` object を KoboldCpp `/api/extra/json_to_grammar` へ送り、生成 grammar を JSON で出力 | `--http-headers` で追加 header を指定可能
| `generation stream --backend koboldcpp` | generation JSON を `/api/extra/generate/stream` へ送り、SSE event を逐次標準出力へ出力 |
| `generation check\|abort\|logprobs --backend koboldcpp` | generation check/abort または `/api/extra/last_logprobs` を呼び出す。`check` / `logprobs` は `--request-json` に空でない string `genkey` を指定すると POST で対象 request を選択し、省略時は GET。`abort` は `--request-json` を省略可能で、指定する場合は JSON object とし `genkey` は空でない string。`logprobs` は object envelope と optional nullable `logprobs` object を検証し、詳細値を保持して JSON を出力する |
| `server start` | サーバープロセスを起動し、指定 TCP ポートへの接続を待機。`--backend` は指定しない。 |
| `server stop` | 実行ファイル名またはフルパスに一致するプロセスを終了。`--backend` は指定しない。 |
| `server shutdown --backend koboldcpp` | KoboldCpp `/api/extra/shutdown` を呼び出す。対象 server は `--singleinstance` で起動し、Hermit は localhost から接続する必要がある。公開 route のため `--api-key` は受け付けない。 |
| `png extract` | PNG ファイルから生成パラメーターを抽出して標準出力へ出力 |

vLLM の route 登録は対応 task、`VLLM_SERVER_DEV_MODE`、sleep/fault-tolerance flags、FastAPI docs flags で変わる。endpoint plugin は `VLLM_PLUGINS` の明示 allowlist と task 条件を満たすと core route を追加または同じ method/path で置換でき、`--middleware` も認証挙動を変更できる。標準 `--api-key` middleware が保護する path prefix は `/v1`、`/v2`、`/inference`、`/cohere` に限られる。管理 route は専用 command を使う前に接続先の frontend、task、feature flags、plugin/middleware、外部認証を確認する。

テキスト生成バックエンドでは `--generation-mode completions`（既定）または `chat-Completions` を選べます。Completions はプロンプト文字列を API に送り、トークン数を確認しながら複数回に分けて生成を継続できます。 backend が context length を公開しない場合、prompt truncation は入力を保持し、各 request に backend の max-token 値を使います。Text Generation Web UI は `/v1/internal/token-count` に `{text}` を送り、`length` を読みます。OpenAI-compatible backends は標準 Completions/chat request JSON を使い、token count を `usage.prompt_tokens` から読みます。Ollama は native generate/chat JSON を使い、token count は `prompt_eval_count` から読みます。Chat Completions は会話 JSON を保存します。画像入力は既存の chat message 形式で送信します。専用 adapter のない HTTP operation は `backend-api request` で呼び出せます。SSE 等の HTTP streaming response は `backend-api stream` で raw chunk を逐次転送します。Text Generation Web UI の typed `generate --text-generation-webui-stream` は completions SSE を検証し、`choices[0].text` を生成結果へ集約します。Text Generation Web UI、KoboldCpp、vLLM、Ollama、LM Studio、llama.cpp の OpenAI-compatible Completions/chat streams は request mode、SSE choice/usage fields、`[DONE]` 終端を検証します。LM Studio は OpenAI-compatible `/v1/*` に加え、旧 REST v0 の `/api/v0/completions` と `/api/v0/chat/completions` を同じ validator で扱います。llama.cpp の `/completions` と `/chat/completions` unversioned aliases も同じ validator を使い、query string と元の response chunks を保持します。llama.cpp router `/models/sse` は `model` / `event` と optional `data` envelope を検証します。KoboldCpp stream が `finish_reason: "error"` または error object を返した場合、Hermit は raw chunk を転送した後に command failure を返します。`backend-api handshake` は WebSocket Upgrade と normal close を実行し、application frame は処理しません。`backend-api websocket` は JSON object text frame と raw binary file frame を送信し、text/binary の受信 frame を出力します。binary file frames は JSON text frames の後に指定順で送ります。WebSocket connect、handshake、frame 操作、close はそれぞれ設定した network connect/request timeout を TCP stream の期限として適用します。対応 route と request field は [バックエンド API 対応台帳](BACKEND_WEB_API_COVERAGE.md) を参照してください。

KoboldCpp の `completions create --http-path` は `/v1/completions` に加え、公式 alias `/v1/completion` と `/completions` を受け付けます。CLI loopback の根拠は [KC-009](BACKEND_WEB_API_COVERAGE.md) を参照してください。

### 共通オプション

| オプション | 実装上の既定値・動作 |
| --- | --- |
| `--help`, `-h` | ヘルプを表示して終了 |
| `generate --backend` | `text-generation-webui`, `koboldcpp`, `lm-studio`, `llama-cpp`, `vllm`, `ollama`, `stable-diffusion-webui`, `style-bert-vits2`, `comfyui` のいずれか。生成コマンドで必須 |
| `--path-base` | `.`。相対パスの基準 |
| `--logging-level` | `info`。`trace`, `debug`, `info`, `warning`, `error`, `fatal` |
| `--logging-file` | `log`。空文字ならファイルログなし |
| `--config` | `config.ini` |
| `--logging-console` | 既定 `false`。true はログを標準エラーへ追加する。生成結果の標準出力には影響しない。generic/API command は各出力契約を維持する。 |
| `--iteration-count` | `1`。`-1` は無限反復。それ以外は1以上 |
| `--variable` | `key=value` 形式のマクロ変数を複数指定 |
| `--random-seed` | `-1` は1..999999から反復ごとに seed を決定 |
| `--network-connect-timeout` | backend API の接続確立上限秒数。既定 `10`、許容範囲は1..2147483秒。0、負値、上限超過は拒否する。上限は Windows WinHTTP の signed millisecond timeout に合わせる。ローカル process の `server start\|stop` では使用できない。 |
| `--network-request-timeout` | backend HTTP/TCP request と WebSocket operation に渡す timeout 秒数。既定 `300`、許容範囲1..2147483秒。0、負値、上限超過は拒否する。vLLM `speech duplex` と `robot-policy session` は省略時600秒。実際の適用単位は transport 実装に従い、共通の wall-clock 応答完了期限は保証しない。ローカル process の `server start\|stop` では使用できない。 |

設定ファイルは INI 形式で、`--config` の既定値は `config.ini` です。空文字列を指定すると読み込みを無効化します。初回は CLI または既定の `--config` と `--path-base` で INI を読み、backend selector を取得します。その後、選択した command/backend の strict option schema で CLI と INI を再解析し、適用外の option/key はエラーにします。CLI の明示値が同じ INI key より優先されます。ファイルを開けない場合は読み込みを省略します。初回に読んだ INI の `config` / `path-base` 値は strict schema の再読込先にも使うため、1段階の config path redirect が可能です。起動後に `--variable` の値をマクロ変数として登録します。

### 実装済みコマンドラインオプション一覧

以下の表は `Hermit/cli/command_line.cpp` の `command_line::make_options_description()` が option schema TU 群から登録するオプションに基づき作成しています。短縮形の `—` は短縮形がありません。共通オプション表は実装上の既定値を記載し、バックエンド別の表は送信する API フィールドとその用途を示します。全項目の現在の既定値は `Hermit --help` でも確認できます。

#### 共通・制御

| オプション名 | 省略形 | デフォルト値 | 機能 |
| --- | --- | --- | --- |
| `--help` | `-h` | — | ヘルプを表示する。 |
| `--backend` | — | — | `generate`、`models`、`cohere-chat create\|stream`、
ative-chat create`、
ative-generate create`、`responses create\|count-tokens`、`completions create`、`chat-completions create\|count-tokens`、`decisions create`、`messages create`、`systemone create`、`batch-chat create`、`rerank create`、`pooling create`、`classify create`、`score create`、`cohere-embed create`、`moderations create`、`images generate`、`health check\|ready`、`server version\|load\|metrics\|kv-event-sources\|tokenizer-info\|info\|pause\|resume\|is-paused\|weight-info\|world-size\|is-sleeping\|sleep\|wake-up\|release-kv-cache\|reset-prefix-cache\|reset-mm-cache\|reset-encoder-cache\|start-profile\|stop-profile\|init-weight-transfer\|start-weight-update\|start-draft-weight-update\|update-weights\|finish-weight-update\|set-weight-version\|shutdown-weight-transfer\|abort-requests\|collective-rpc`、`embeddings create`、`tokenize` の backend を選択する。
ative-chat` は LM Studio/Ollama/KoboldCpp、
ative-generate` は Ollama/KoboldCpp に対応する。`completions create` と `chat-completions create` は6つの OpenAI-compatible backend に対応し、`count-tokens` は llama.cpp のみ対応する。`decisions create` は LM Studio と vLLM をサポートし、backend 別の request validation を行う。 |
| `--vllm-server-collective-rpc-options` | `""` | `server collective-rpc --backend vllm` 専用で、空 default。必須の非空 `method` string、任意の JSON value array `args`、任意の JSON value object `kwargs`、任意の非負数 seconds `timeout` を含む JSON object。`args`/`kwargs` の値は scalar、array、object、null を許可する。`timeout` の null または省略は server default（無期限待機）を使う。未知の field も body に保持して upstream へ送る。 |
| `--vllm-server-health-timeout-seconds` | — | vLLM `health ready` の `/health_generate?timeout_s=...` query を指定する正の有限秒数。各 engine rank の probe wait に適用し、省略時は server default 20 s。HTTP client の `--network-request-timeout` とは別であり、client timeout が短い場合は server の probe timeout より前に接続が切れる。`health check` では使用できない。 |
| `--vllm-server-weight-checker-options` | — | vLLM weight checker の action と baseline を JSON object で指定する。`checksum`/`reset`/`compare` を受け付け、compare baseline は tensor name から64桁 SHA-256 hex への object。reset は checker 対象 parameter をゼロ化する破壊的操作で、buffer/draft model/LoRA adapter は対象外。pause 中に実行し、weight restore と compare 完了まで resume しない。checksum は weights を CPU へコピーするため高 latency path で実行しない。HTTP endpoint は `VLLM_SERVER_DEV_MODE=1` が必要で API-key 保護外。 |
| `--path-base` | — | `.` | 相対パスの基準ディレクトリを指定する。 |
| `--logging-level` | — | `info` | `trace`、`debug`、`info`、`warning`、`error`、`fatal` から記録する最低ログレベルを指定する。 |
| `--logging-file` | — | `log` | ログ出力先を指定する。空文字は file sink を無効にする。拡張子がなければ `.txt` を補い、相対 path は `--path-base` から解決して親 directory を作成する。 |
| `--config` | — | `config.ini` | 設定ファイルを指定する。 |
| `--logging-console` | — | `false` | ログを標準エラーへ追加する。生成結果の標準出力には影響しない（[UDEC-032](USER_DECISIONS.md)）。 |
| `--security-allow-process-exec` | — | `false` | `exec(...)` マクロから子プロセスを起動する機能を明示的に許可する。 |
| `--iteration-count` | — | `1` | `generate` の反復回数を指定する。`-1` または1以上を指定する。 |
| `--variable` | — | — | マクロ変数を key=value 形式で定義する。 |
| `--random-seed` | — | `-1` | `generate` の反復 seed を指定する。`-1` は反復ごとに1..999999から決定し、明示値は1..999999。 |
| `--network-connect-timeout` | — | `10` | backend API 接続確立のタイムアウト秒数を指定する (1..2147483)。`server start\|stop` では受け付けない。 |
| `--network-request-timeout` | — | `300`（vLLM `speech duplex` / `robot-policy session` は省略時600秒） | backend HTTP/TCP request と WebSocket operation に渡す timeout 秒数を指定する (1..2147483)。0、負値、上限超過を拒否する。適用単位は transport 実装に従い、共通の wall-clock 応答完了期限は保証しない。`server start\|stop` では受け付けない。 |

#### 共通テキスト生成値と sampler

`--max-tokens`、`--temperature`、`--top-p` は6 text backend の `generate` と OpenAI-compatible completions/chat create、KoboldCpp/LM Studio/llama.cpp/Ollama の Responses create、LM Studio/Ollama/KoboldCpp の native-chat create、Ollama/KoboldCpp の native-generate create で使用する。同じ task meaning を backend adapter ごとに API field へ変換する。`--max-tokens` は1以上、`--temperature` と `--top-p` は有限値0..1。`generate` の既定値は max tokens 512、temperature/top-p 1.0。API create では未指定値を JSON に追加せず、明示値のみ対応 field を上書きする。vLLM chat-completions の token limit は `max_completion_tokens`、OpenAI-compatible/Responses/native の各 field 差は option inventory に示す。Anthropic Messages create は `--max-tokens` のみ受け付け、sampling option は受け付けない。これらの option は上記 operation scope 外の command と画像・音声・workflow backend では受け付けない。`--stop-sequence` は `generate` の6 backendで共通化する。明示値は Text Generation Web UI/LM Studio/llama.cpp/vLLM の `stop`、KoboldCpp の `stop_sequence`、Ollama の `options.stop` に反映する。省略時の各backend既定値は維持し、Text Generation Web UI は従来の `\n\n`、`:`、`***` を使う。KoboldCpp の stop sequence の trim behavior と seed は provider option のままとする。`--presence-penalty` は有限値 -2..2、未指定時0とする。`generate` と OpenAI-compatible create の6 text backend、および Ollama/KoboldCpp native-compatible chat/generate create で使え、明示時は各 `presence_penalty` field へ変換する。未指定の generate は0 fieldを省き、raw request create は既存 field を保持して値を追加しない。Responses、Messages、LM Studio native-chat には登録しない。`--frequency-penalty` は意味とAPI fieldが一致する Text Generation Web UI、LM Studio、llama.cpp、vLLM、Ollamaに限定し、text `generate`、OpenAI-compatible completion/chat create、および Ollama native-compatible chat/generate create で明示時のみ反映する。範囲は有限値 -2..2。Ollama native APIでは `options.frequency_penalty` を使う。KoboldCpp native-compatible API は同名 field を `presence_penalty` の alias として扱うため、`--frequency-penalty` は KoboldCpp のどの operation にも登録しない。省略時は request JSON に値を追加しない。

KoboldCpp completion と chat serializer は `KcCommonParameters` を JSON に変換して request body に含める。completion は `prompt` と実効 `max_length` を確定し、`KcCompletionsParameters` の memory と instruct-placeholder 設定を加える。chat は `frequency_penalty` を除去し、`max_tokens`、sampler seed、stop、messages を chat API 形式で設定する。chat の画像 option は user message content に変換する。Ollama backend は別分岐で sampling field を `options` object に配置する。Config の field 名だけでは wire 上の field と同一とは限らないため、適用範囲と変換は CLI option inventory の consumer map に記録する。

`generate --backend text-generation-webui|koboldcpp|ollama` では、Typical-P の意味と0から1の範囲が一致するため `--typical-p` を共有する。Text Generation Web UI と KoboldCpp は1.0を既定値として request に送り、Ollama は省略時に `options.typical_p` を送らず model/server default を保つ。明示値は Text Generation Web UI の `typical_p`、KoboldCpp の `typical`、Ollama native route の `options.typical_p` へ変換する。Ollama の current schema は per-request `typical_p` を受け付けるが deprecated として request 時に warning を記録する。Ollama OpenAI-compatible route と token-count preflight では使わない。以前のbackend別名は受け付けない。

| オプション名 | デフォルト値 | 機能 |
| --- | --- | --- |
| `--max-tokens` | `generate`: `512`; request create: なし | 生成 token 数。1以上。generate では Text Generation Web UI/LM Studio/llama.cpp/vLLM は `max_tokens`、KoboldCpp は `max_length`、Ollama は 
um_predict` に変換する。Responses create では KoboldCpp は `max_tokens`、他3 backend は `max_output_tokens` に変換する。Messages create では `max_tokens` に変換する。 |
| `--temperature` | `generate`: `1.0`; request create: なし | sampling temperature。共通 option では0から1までの有限値。 |
| `--top-p` | `generate`: `1.0`; request create: なし | nucleus sampling 値。0から1の有限値。 |
| `--presence-penalty` | なし（`generate` のゼロは request へ出力しない） | Presence penalty を有限値 -2..2 で指定する。6 text backend の `generate` と OpenAI-compatible create、および Ollama/KoboldCpp native-compatible chat/generate create に対応する。Responses、Messages、LM Studio native-chat には登録しない。 |
| `--frequency-penalty` | なし（`generate` のゼロは request へ出力しない） | Frequency penalty を有限値 -2..2 で指定する。5 text backend (Text Generation Web UI、LM Studio、llama.cpp、vLLM、Ollama) の `generate` と OpenAI-compatible create、および Ollama native-compatible chat/generate create に対応する。KoboldCpp native-compatible API は同名 field が presence penalty の alias なので typed option を登録しない。 |
| `--tail-free-sampling` | `generate`: `1` | Text Generation Web UI / KoboldCpp の Tail-Free Sampling 値。有限値0..1を受け付け、1でsamplingを無効化する。両backendの `tfs` fieldへ対応する。 |
| `--top-a` | TG `0`, KoboldCpp `1` | Top-A cutoff係数。0以上の有限値。両backendのAPI field `top_a` に対応する。 |
| `--top-n-sigma` | `generate`: `0` | 平均log probabilityからの標準偏差数に基づき候補tokenを制限する。0以上の有限値。0は無効。TG `top_n_sigma`、KoboldCpp 
sigma` に対応する。 |
| `--repetition-penalty` | `generate`: `1.0` | 反復抑制の倍率。1.0は無効。Text Generation Web UIは0より大きい有限値を受け付け、1未満は反復を促す。KoboldCppはAPI下限に合わせ1以上の有限値を受け付ける。API field `repetition_penalty` / `rep_pen` に対応する。 |
| `--seed` | `generate`: 未指定時は `--random-seed` による反復 seed、request create: なし | 6つのテキスト backend の `generate` と OpenAI-compatible completions/chat create、および Stable Diffusion WebUI の `generate` で使う。整数1..999999。TG/Ollama OpenAI-compatible と他 text backend は `seed`、KoboldCpp generate は `sampler_seed`、Ollama native generate は `options.seed`、Stable Diffusion は `seed` に変換する。明示値は generate の per-iteration seed より優先し、`--random-seed` と同時指定は generate で拒否する。OpenAI-compatible create では明示時のみ request JSON の `seed` を上書きする。Ollama/KoboldCpp native-compatible chat/generate API create には登録しない。 |
| `--smoothing-factor` | `generate`: `0` | Text Generation Web UI / KoboldCppでQuadratic/Smoothing samplingを指定する。0以上の有限値。0で無効。API field `smoothing_factor` に対応する。 |
| `--xtc-threshold` | `generate`: `0.1` | Text Generation Web UI / KoboldCppのExclude Top Choices (XTC)で候補tokenを除外する確率threshold。0から1の有限値。API field `xtc_threshold` に対応する。 |
| `--xtc-probability` | `generate`: `0` | threshold成立時にXTCを適用する確率。0から1の有限値。API field `xtc_probability` に対応する。 |
| `--dry-multiplier` | `generate`: `0` | Text Generation Web UI / KoboldCppでDRY repetition penaltyの強度を指定する。0以上の有限値。0で無効。両backendの completions/chat request field `dry_multiplier` に対応する。 |
| `--dry-allowed-length` | `generate`: `2` | DRYでpenaltyを適用せず繰り返せる最長sequence長。0以上の整数。API field `dry_allowed_length` に対応する。 |
| `--dry-base` | `generate`: `1.75` | Text Generation Web UI / KoboldCppでDRY penalty増加率のbaseを指定する。0以上の有限値。両backendの completions/chat request field `dry_base` に対応する。 |
| `--dry-sequence-breakers` | Text Generation Web UI: newline, colon, quote, asterisk; KoboldCpp: empty array | DRY matchingを区切る文字列列を複数指定する。CLIでは複数値、INIでは同じ key を各 breaker に1回ずつ記述する。既定列はbackendごとに異なる。TextGenにはJSON配列表記の文字列、KoboldCppには文字列配列を送る。 |
| `--mirostat-tau` | TG `5`, KoboldCpp `0` | Mirostatのtarget perplexity。0以上の有限値。API field `mirostat_tau` に対応し、各backendの既定値は維持する。 |
| `--mirostat-eta` | TG `0.1`, KoboldCpp `0` | Mirostatのlearning rate。0以上の有限値。API field `mirostat_eta` に対応し、各backendの既定値は維持する。 |
| `--mirostat-mode` | `generate`: `0` | Text Generation Web UI / KoboldCpp のMirostat mode。0で無効、1/2でversionを指定する。整数0..2。API field `mirostat_mode` / `mirostat` に対応する。 |
| `--top-k` | `generate` (Text Generation Web UI / KoboldCpp: omitted default 0; Ollama: server default 40) | 候補に残す最大token数を指定する。0以上の整数。TG/KoboldCppでは0がtop-k filteringを無効にする。3 backendで共有し、TG/KoboldCppは `top_k`、Ollama native routeは `options.top_k` に送る。Ollamaで明示した0の効果はserver/modelに依存する。未指定時はOllamaへfieldを送らずserver/model defaultを維持し、Ollama OpenAI-compatible routeでは拒否する。 |
| `--min-p` | Text Generation Web UI / KoboldCpp `generate`: 未指定時は `0` を送信。Ollama native `generate`: 未指定時は省略 | 3 backend で最有力 token に対する相対確率閾値を指定する。0から1の有限値で、明示した0は cutoff を無効にする。Text Generation Web UI / KoboldCpp は `min_p`、Ollama native は `options.min_p` へ写す。Ollama で未指定なら model/server の値を維持する。Ollama の OpenAI-compatible route では登録しない。 |
| `--typical-p` | TG/KoboldCpp `1.0` を送信; Ollama は省略 | Text Generation Web UI / KoboldCpp / Ollama native generate の Typical-P sampling 値。0から1の有限値。Ollama では明示値を `options.typical_p` に送り、deprecated request option warning の対象になる。 |
| `--stop-sequence` | backend 既定値 | `generate` と text API create で停止文字列を指定する。Text Generation Web UI/LM Studio/llama.cpp/vLLM は `stop`、KoboldCpp generate は `stop_sequence`、Ollama generate/native create は `options.stop`、Anthropic Messages create は `stop_sequences` に変換する。OpenAI-compatible completions/chat create は最大4件、Messages/native create は件数無制限。省略時は backend の既定動作を保つ。Text Generation Web UI generate は省略時に従来の既定値 `\n\n`、`:`、`***` を使う。現状 `generate` では CLI escape (`\n` 等) を unescape し、API create では入力文字列をそのまま送る。KoboldCpp の `--koboldcpp-trim-stop` は停止文字列を出力へ含めるかを個別に制御する。
| `--ban-end-of-sequence-token` | `false` | `generate --backend text-generation-webui\|koboldcpp` でEOS/end-of-text token の出力を抑止する。Text Generation Web UI は `ban_eos_token`、KoboldCpp は `use_default_badwordsids` に対応する。true/falseを指定でき、省略時も Config 既定の false を送る。他の stop condition と最大 token 数は引き続き適用される。 |
| `--repetition-penalty-range` | `generate`: `0` | `generate --backend text-generation-webui\|koboldcpp` で反復ペナルティ対象の直近 token 数を指定する。0 は全contextを対象とし、1以上は最近のtoken数を制限する。 |

OpenAI-compatible Chat Completions ではvLLM adapterのみ `max_completion_tokens` を使用する。これはvLLMの現行ChatCompletionRequestがOpenAIの推奨fieldを提供するためである。Completions APIと他の5つのChat Completions backendは `max_tokens` を使用する。

#### PNG / サーバープロセス

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--png-file` | — | パラメーター抽出対象の PNG ファイルを指定する。 |
| `--executable` | — | `server start\|stop` で起動・終了する実行ファイルまたは実行名を指定する。directory component を持つ相対 path は `--path-base` を基準に解決し、単独の実行名は process/PATH lookup 用にそのまま扱う。 |
| `--arguments` | — | `server start` 時に実行ファイルへ渡す引数文字列を指定する。 |
| `--ready-host` | — | `server start` 後の接続確認先 host を指定する。 |
| `--ready-port` | — | `server start` 後の接続確認先 port を指定する。 |
| `--ready-retry-count` | — | 接続確認を試行する最大回数を指定する。 |
| `--ready-retry-delay-ms` | — | 接続確認の試行間隔をミリ秒で指定する。 |

#### バックエンド接続 / 認証

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--backend-host` | — | 選択した backend API の host を指定する。Ollama hosted API では `https://` scheme も指定できる。ローカル process を扱う `server start\|stop` と、専用 `--style-bert-vits2-host/--style-bert-vits2-port` を使う `generate --backend style-bert-vits2` は対象外。 |
| `--backend-port` | — | 選択した backend API の port を指定する。明示値は CLI/INI とも ASCII 十進数字だけの1〜65535に限定し、service 名、0、範囲外・不正値を拒否する。INI parser は値の前後空白を除去してから検証する。明示値がない場合は command/backend の標準 port を使用する。ローカル process を扱う `server start\|stop` と、専用 `--style-bert-vits2-host/--style-bert-vits2-port` を使う `generate --backend style-bert-vits2` は対象外。 |
| `--api-key` | — | 認証を適用する backend operation へ credential を送る。provider adapter が認証 header を構成する。通常は Bearer Authorization を使い、Anthropic Messages は Text Generation Web UI / LM Studio で `x-api-key`、KoboldCpp / vLLM / llama.cpp / Ollama で Bearer を使う。vLLM-Omni OpenPI `robot-policy session` は `Api-Key` scheme を使う。ローカル process 操作の `server start\|stop` では backend connection option 群を受け付けない。vLLM `server` actions は upstream middleware の guarded prefix (`/v1`, `/v2`, `/inference`, `/cohere`) にある route のみ `--api-key` を受け付ける。root-level server actions、vLLM health/tokenize、KoboldCpp `health check`、`images` と公開 model/info operations（`models openai-list\|info\|max-length\|max-context-length\|soft-prompt\|soft-prompts-list\|version\|true-max-context-length\|performance\|preloadstory\|show\|running\|ollama-version`、`server properties\|shutdown`）、公開 image catalog、typed Style-Bert-VITS2 operation、Ollama `health check`、`account show\|signout\|disconnect`、`cloud status`、ローカル API の `blobs exists\|create` では受け付けない。KoboldCpp `models model` は部分保護された `/api/v1/model` に key を送る。KoboldCpp reverse proxy header は `--http-headers` を使う。Ollama web の `--ollama-web-target local` と同時指定した場合もエラーにする。 |

#### LLM task 設定

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--prompt` | — | 空既定の共通 text option。CLI/INI の `\n` などの escape を unescape する。6 text backend の `generate`、6 embedding backend の `embeddings create`、Text Generation Web UI/KoboldCpp/llama.cpp/vLLM の `tokenize encode`、vLLM `speech stream`、Style-Bert-VITS2 editor の g2p/normalize で使う。wire field は operation/backend ごとに異なる。embeddings で `--embedding-input` も指定した場合はそちらが優先し、tokenize の vLLM `messages` 形式とは併用できない。speech stream は `--prompt-file` とちょうど一方を指定する。 |
| `--prompt-file` | `prompt` | Text Generation Web UI / KoboldCpp / LM Studio / llama.cpp / vLLM / Ollama の `generate`、vLLM `speech stream`、Style-Bert-VITS2 editor の g2p/normalize で使うテキスト入力元。`--prompt` が非空ならファイルを読まず、その文字列を優先する。空ならこのファイルを読み、拡張子のない path には `.txt` を補完するため既定 path は `prompt.txt` になる。相対 path は `--path-base` 基準で解決し、file path と base path の runtime macro を展開する。vLLM `speech stream` では inline text と明示された file のちょうど一方が必要。embeddings と tokenize には登録しない。 |
| `--output-file` | — | `generate` (text-generation-webui, koboldcpp, lm-studio, llama-cpp, vllm, ollama)、画像 generate (KoboldCpp/vLLM)、edit (KoboldCpp/vLLM)、upscale/upscale-batch (KoboldCpp)、vLLM videos create-sync/stream-output/content/depth/bodies、speech create/batch/stream、vLLM audio generate、KoboldCpp music generate の結果出力先を指定する。Text Generation Web UI `images generate` の JSON-only response は標準出力へ出し、画像 file output はサポートしない。read-only command や JSON-only response の操作では受理しない。binary audio/image/video は response format に合わせた拡張子を補う。`videos stream-output` は fragmented MP4 binary chunks を受信順に `.mp4` へ追記する。`videos depth` は `.mp4` と、要求時の `.npz` を同じ basename へ保存し、`videos bodies` は要求時の vertices `.npz` を保存する。`speech batch` は basename を基に `-0001` 形式の番号と各 result の拡張子を付ける。vLLM-Omni WebSocket は複数 segment の場合に `.0001` 形式の番号を拡張子前へ付ける。 |
| `--chat-file` | — | `generate --generation-mode chat-completions` の会話履歴 JSON 入出力先を指定する。相対 path は `--path-base` 基準で解決する。extensionless path は read/write の両方で `.txt` を補完し、指定済み拡張子は保持する。既存の JSON message array を読み、missing/empty file では新規 history から開始し、応答後に user/assistant turn を含む history を同じ path へ保存する。省略時は入力 history なしで日時・UUID付き JSON file を生成する。completions mode では CLI/INI とも受け付けない。 |
| `--generation-prefix` | — | `generate --generation-mode completions` で、入力 prompt の後ろに追加する文字列を指定する。runtime macro を展開し、追加後の prompt を token count と backend request に使う。chat-completions mode では CLI/INI とも受け付けない。 |
| `--generation-suffix` | — | `generate --generation-mode completions` で、生成結果の後ろに追加する文字列を指定する。backend request/token count に含まず、runtime macro を展開しない。chat-completions mode では CLI/INI とも受け付けない。 |
| `--input-image` | — | `generate` では `--generation-mode chat-completions` を指定して LLM に送る画像ファイル。画像操作では操作の主画像。 |
| `--input-images` | — | `images edit --backend koboldcpp\|vllm` に追加画像を指定する。`images upscale-batch --backend koboldcpp` では batch 対象を指定し、任意の `--input-image` と併用する場合は1件以上、単独では2件以上が必要。 |
| `--input-mask` | — | `images edit --backend koboldcpp\|vllm` に使う mask image を指定する。 |
| `--input-audio` | — | `generate --backend koboldcpp\|llama-cpp\|ollama\|vllm` では `--generation-mode chat-completions` の multimodal request に追加する。KoboldCpp と llama.cpp は base64 `input_audio.data`、Ollama は OpenAI-compatible route の base64 `input_audio.data`、vLLM は base64 data とファイル拡張子由来の `input_audio.format` を使う。Ollama は `/v1/chat/completions` へ自動 routing し、native `/api/chat` を明示した場合は拒否する。speech `transcribe` は Text Generation Web UI、KoboldCpp、vLLM、Ollama、`translate` は vLLM/Ollama、`realtime-transcribe` は llama.cpp/vLLM、vLLM-Omni `voices upload` の sample にも使う。llama.cpp の通常 transcription は caller が multipart body 全体を `--request-body-file` で渡す。 |
| `--llama-cpp-realtime-sample-rate` | `0` | `speech realtime-transcribe --backend llama-cpp` の PCM16 mono input rate (Hz)。llama.cpp では必須で 8000〜192000。vLLM scope には登録せず、CLI/INI で指定すると拒否する。0 は内部 Config default/sentinel であり、llama.cpp CLI の有効な実行値ではない。 |
| `--input-video` | `""` | `generate --backend llama-cpp\|vllm --generation-mode chat-completions` で user message に追加する動画 file。path は macro と `--path-base` で解決する。llama.cpp は binary を Base64 化して `input_video.data` に入れ、vLLM は拡張子を小文字化して `.avi` / `.m4v` / `.mkv` / `.mov` / `.mp4` / `.webm` を MIME-bearing `video_url` data URL にする（その他は拒否）。`videos segment\|depth\|bodies --backend vllm` では必須 multipart `video` file として送信し、空 file または512 MiB超は拒否する。`videos create\|create-sync` の job upload は `--video-upload` を使う。モデルと video decoder の availability は server/runtime に依存する。 |
| `--video-id` | `""` | vLLM-Omni `videos show\|content\|delete` の job ID。 |
| `--video-variant` | `video` | vLLM-Omni `videos content` のみ。`video` は既定 MP4 route を使って query を省略し、`lidar` は `variant=lidar` を指定する。他の値は拒否する。LiDAR が個別 job で利用可能かは server-side descriptor に依存する。受信 content の MIME/signature を検証し、extensionless output に `.mp4` / `.npz` を補う。 |
| `--video-upload` | — | vLLM-Omni `videos create\|create-sync` 専用。`field=path` を繰り返し、最初の `=` で file role と path を分ける。role は `input_reference`、`input_references`、`guide_files`、`control_reference`、`source_reference`、`mask_reference`、`source_video`、`source_audio`、`video_noise_mask`、`audio_noise_mask` に限定する。path は macro 展開と `--path-base` で解決し、binary read 後に multipart file として送る。empty file、未対応 role、malformed syntax、`--request-json` との role 重複は拒否する。filename を安全な文字に正規化し、拡張子から Content-Type を設定する。CLI/INI で複数指定可能。 |
| `--video-frames-file` | `""` | vLLM-Omni `videos bodies` 専用。必須 `frames` JSON を multipart `frames` file part として送る。非空の有効 JSON に限り最大32 MiB。inline `request-json.frames` とは併用できず、file path は macro 展開と `--path-base` で解決する。option 未指定時は `request-json.frames` が必要で、その inline JSON は1 MiB以下。 |
| `--video-intrinsics-file` | `""` | `videos bodies` の任意 camera intrinsics JSON を multipart `intrinsics` file part として送る。inline `request-json.intrinsics` と排他的。JSON は全 frame 共通の3×3行列、frame index 順の行列配列、または frame index 文字列を key とする行列 object。要求対象 frame ごとに行列を持ち、`fx == fy`、焦点距離は1..10^7、主点の絶対値は10^7以下。file は非空・有効 JSON で最大32 MiB、path は macro 展開と `--path-base` で解決する。省略時は vLLM-Omni の画像対角線由来 default intrinsics を使う。 |
| `--video-output-controls-file` | `""` | `videos stream-output` の 任意 JSON array（空配列可）。各項目は finite・非負かつ非減少の `at` 秒と object `event` を持つ。playback は非負 finite の `position_seconds`、interaction は object の `interaction.event`、ping/stop は `type` のみ。stop は末尾に限り、pacing 有効なら playback を含める。 |
| `--video-stream-events-file` | `""`（`videos stream` では必須） | 非空 JSON array file。入力 order の `video.frame` と `video.query` を各1件以上含め、`video.query` より前に frame が必要。`audio.chunk` は任意。frame/audio の `data` は非空 Base64 形式を検証するが、frame が JPEG/PNG、audio が PCM16 16 kHz mono であることはローカル decode せず、server 側の検証に委ねる。event は `session.config` の後、記載順に送信し、末尾に `video.done` を送る。file path は macro 展開と `--path-base` で解決する。 |
| `--voice-name` | `""`（upload/delete では必須） | vLLM-Omni `voices upload\|delete` の registry voice 名。ASCII letter/digit/underscore/hyphen/dot のみを許可し `.` / `..` は拒否する。upload は multipart `name` field、delete は validated name を URL path に使う。upload/delete 前に registry を取得し、built-in voice の上書き・削除を拒否する。同名 uploaded voice の upload は upstream default で置換する。 |
| `--consent-record-id` | `""` | vLLM-Omni `voices upload` で必須の non-empty consent record ID。multipart string field `consent` に値を変更せず渡す。upstream schema は string を要求するが format / length は定義せず、Hermit も空値以外を制約しない。 |
| `--voice-reference-text` | `""` | vLLM-Omni `voices upload` の音声 sample transcript。任意の文字列を multipart `ref_text` に変更せず渡し、空なら field を省略する。upstream は指定時に in-context voice cloning（higher quality）を有効にする。 |
| `--voice-description` | `""` | vLLM-Omni `voices upload` に付ける任意の free-form metadata。文字列は multipart `speaker_description` に変更せず渡し、空なら field を省略する。upstream は metadata として保存し、voices list の uploaded voice record で返す。 |
| `--ollama-usage-range` | `7d` | `usage show --backend ollama` の期間。`24h`、`7d`、`30d` を指定する。 |
| `--text-generation-webui-usage-start-date` | `""` | `usage show --backend text-generation-webui` の `start_date` query 値。指定時は実在する暦日を `YYYY-MM-DD` で指定する。 |
| `--text-generation-webui-usage-end-date` | `""` | `usage show --backend text-generation-webui` の `end_date` query 値。指定時は実在する暦日を `YYYY-MM-DD` で指定する。 |
| `--ollama-usage-scope` | `self` | `usage show --backend ollama` の対象。`self` または team admin 用 `team` を指定する。 |
| `--ollama-usage-group-by` | `""` | `usage show --backend ollama` の grouping。省略または明示的な空値では grouping query を省略する。`model` のみ指定でき、totals と各 bucket の model groups を要求する。 |
| `--query` | `""` | Web search の検索語。 |
| `--ollama-web-max-results` | `5` | Ollama web search の検索結果数。hosted API と local server target の両方で1～10を指定する。 |
| `--ollama-web-url` | — | Ollama web fetch の取得先に渡す absolute HTTP または HTTPS URL。hosted API と local server target の両方で使う。 |
| `--ollama-web-target` | `hosted` | Ollama hosted web API または `local` experimental route を選ぶ。local route は server v0.18.0 以降、server sign-in、cloud enabled が必要で、`--api-key` は併用できない。 |
| `--ollama-blob-digest` | — | Ollama `blobs exists\|create` の必須 SHA-256 digest。`sha256:` と64桁の小文字16進数で指定する。省略時は空文字列の既定値を使うが、両 action の CLI validation が拒否する。 |
| `--ollama-account-encoded-key` | `""` | `account disconnect --backend ollama` で切断する encoded key。省略できない。 |
| `--text-generation-webui-admin-key` | — | Text Generation Web UI の `models list\|load\|unload` と `loras list\|load\|unload` の admin route 認証に使う key を指定する。これらの操作では未指定時に `--api-key` を使う。その他の operation では受理しない。 |
| `--http-method` | `GET` | 大文字の operation-specific allowlist 値のみ受理し、大小文字は正規化しない。`backend-api request\|stream` は GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS、vLLM server ping は GET/POST、Ollama health check は GET/HEAD。handshake/WebSocket は GET 固定で登録せず、MCP は POST 固定。 |
| `--http-path` | `/` | `backend-api request\|stream\|handshake\|websocket` と、documented endpoint alias を持つ typed operation のみで登録する。fixed route 操作と `mcp` では受け付けない。authority、fragment、traversal、空白を含められない。 |
| `--request-json` | — | `backend-api request\|stream\|mcp`、admin-state save/load、shared-story set と任意 status body、server-saves load/save、対応 typed request と vLLM server invocations/run/fault-tolerance-apply の operation-specific JSON body/input。vLLM-Omni server sleep は `{"stage_ids":[0],"level":1}` または level 2、wake-up は `{"stage_ids":[0]}`、run は object `stage_input` と任意の非負整数 `replica_id` を指定する。run は experimental endpoint 用で upstream flag と trusted caller が必要。vLLM-Omni `videos create\|create-sync\|segment\|depth\|bodies` は multipart の JSON fields として送信し、`videos stream` は session.config、`videos stream-output` は `prompt` を含む session.start の設定を指定する。bodies では frames/intrinsics JSON を inline 指定できる。KoboldCpp `images cached-result` は `genkey` のみを受け付ける。固定 body/status-only operation では受け付けない。Ollama の OpenAI-compatible `generate` target では限定された追加 generation fields を指定できる。 |
| `--llama-cpp-conversation-id` | `""` | llama.cpp native completion stream の再接続 ID。`stream:true` の開始時に `X-Conversation-Id` として送信する。`stream-session resume\|cancel` では `conv_id` query に使う。lookup は `--request-json` の `conversation_ids` を使う。control character と non-streaming completion との併用は拒否する。ID は session capability として秘匿する。信頼できない利用者が同じ server を共有する場合は server 側認証と利用者間の session 分離を構成する。client-side restriction は upstream semantics を変えるため設けない。 |
| `--llama-cpp-stream-offset` | `0` | `stream-session resume` の `from` query に送る `uint64_t` SSE byte offset。範囲外・保持済み buffer より古い位置の可否は server が判断する。 |
| `--llama-cpp-slot-id` | `-1` | llama.cpp `slot-cache save\|restore\|erase` の対象 slot ID。0以上を指定する。slot の存在と実際の上限は接続先 server が判断する。 |
| `--llama-cpp-slot-cache-file` | `""` | 既定は空。llama.cpp `slot-cache save\|restore` では非空必須の server-side filename string を JSON `filename` field へそのまま送る。ローカル file path として展開・読み書きせず、接続先 server が `--slot-save-path` を基準に解決する。この server setting は upstream で既定無効。`erase` の strict schema では受け付けない。 |
| `--llama-cpp-fail-on-no-slot` | `false` | `server slots --backend llama-cpp` で `GET /slots?fail_on_no_slot=1` を要求し、空き slot がない場合に upstream の HTTP 503 を返す。 |
| `--request-body-file` | — | Ollama blobs create と `backend-api request\|stream` は raw file bytes、llama.cpp speech create/transcribe は multipart bytes、KoboldCpp music generate は JSON plan file を受け取る。各 file は `--path-base` を基準に解決する。KoboldCpp music と backend-api では `--request-json` と併用できない。 |
| `--request-content-type` | — | llama.cpp speech create の `/tts` multipart mode と speech transcribe は multipart Content-Type と非空 boundary が必須。Vertex AI predict は省略時 `application/json`、明示値は `application/json` または `+json` media type。`backend-api request\|stream` は任意 Content-Type を受け取り、未指定なら POST/PUT/PATCH は HTTP adapter が `application/json` を付ける。MCP はこの option を受け付けず `application/json` 固定。 |
| `--websocket-send` | — | `backend-api websocket` で送る JSON object text frame。複数指定できる。 |
| `--websocket-send-binary-file` | — | `backend-api websocket` で raw binary frame として送る file。複数指定可能で、相対 path は `--path-base` 基準で解決し、全 text frames の後に指定順で送る。vLLM `speech duplex` は event protocol が送信内容を管理するためこの option を受け付けない。 |
| `--websocket-receive-count` | `1` | `backend-api websocket` で受信する message 数の上限。正の `int` が必要で、0以下は parse 時に拒否する。peer が上限より前に close した場合は早期終了する。 |
| `--http-headers` | `""` | `generate`（全6 text backend）、llama.cpp `completion create`、`infill complete`、`chat-control reasoning-end`、`stream-session resume\|lookup\|cancel`、KoboldCpp `generation stream\|check\|abort\|logprobs` と `grammar convert`、web search（KoboldCpp、Ollama）と web fetch（Ollama）、Text Generation Web UI の `usage show`、`moderations create`、`images generate`、`models info\|load\|unload`、`generation stop`、`logits get`、`chat-prompt create`、`loras list\|load\|unload`、`models list`（全6 text backend）と `models openai-list`（Text Generation Web UI、KoboldCpp、LM Studio、Ollama）、`models recommendations`（Ollama）、`cloud status`（Ollama）、`responses create`（KoboldCpp、LM Studio、llama.cpp、Ollama）、native-chat create（LM Studio、Ollama）、native-generate create（Ollama）、`embeddings create`（Text Generation Web UI、KoboldCpp、LM Studio、llama.cpp、vLLM、Ollama）、typed speech `transcribe`（Text Generation Web UI、KoboldCpp、llama.cpp、vLLM、Ollama）と `translate`（vLLM、Ollama）、KoboldCpp `music prepare\|generate\|transcribe`、llama.cpp `vertex-ai predict`、`backend-api mcp`（KoboldCpp）と Ollama `blobs exists\|create`、vLLM task API `batch-chat\|rerank\|pooling\|classify\|score\|generative-score\|token-generation\|render\|derender\|cohere-embed\|decisions\|systemone`、llama.cpp `rerank`、LLM HTTP操作（KoboldCpp Anthropic `messages create`、`server properties`、画像操作・画像/LoRA catalog、vLLM と llama.cpp の LoRA 操作、vLLM-Omni `images generate\|segment\|edit`、`videos create\|create-sync\|list\|show\|content\|delete\|segment\|depth\|bodies\|stream\|stream-output`、`robot-policy session` を含む）、Ollama `responses compact` と cloud `usage show` / `balance show`、HTTP API の vLLM `server` action（process `start\|stop` を除く）、`backend-api handshake\|websocket`、llama.cpp/vLLM realtime speech、すべての `stable-diffusion-api` HTTP/WebSocket operation と対応するGradio typed operations、ComfyUI の全 typed/generic HTTP・WebSocket operation と `generate --backend comfyui`、LM Studio/Ollama/KoboldCpp/llama.cpp の対応モデル詳細・管理操作の追加headerをJSON string mapで指定する。対象操作だけで利用可能。Cookie等の認証headerを渡せる。Host、Content-Length、Transfer-Encoding、Connection、Content-Type とWebSocket transport-owned handshake headersは指定できない。 |
| `--model` | — | モデルを選択する操作で model ID/name を指定する。6 text backend の `generate`、対応する Responses/Completions/Chat Completions/Messages/native-chat/native-generate/Decisions/System One、vLLM task/batch-chat/render と llama.cpp rerank、vLLM `tokenize encode\|decode`、speech create (llama.cpp JSON request/Ollama/vLLM)、vLLM の speech batch/stream/duplex、llama.cpp/vLLM の realtime-transcribe (llama.cpp は model query、vLLM は session.update)、Text Generation Web UI/vLLM/Ollama speech transcribe、vLLM/Ollama speech translate、vLLM audio generate と images generate/segment/edit、videos create/create-sync/segment/depth/bodies/stream/stream-output に登録する。model management は Text Generation Web UI/Ollama `openai-show`、LM Studio/KoboldCpp/Ollama `show`、llama.cpp `load\|unload\|delete` に限る。Embeddings は Text Generation Web UI を除く KoboldCpp/LM Studio/llama.cpp/vLLM/Ollama が対象。llama.cpp router の slot-cache/LoRA/metrics/properties も対象とし、`chat-control reasoning-end` では `model` query parameter に設定する。各 request create では明示値が JSON `model` field を上書きし、他の field は保持する。KoboldCpp reload-config の server-side filename は `--koboldcpp-config-filename` を使う。 |
| `--koboldcpp-config-filename` | — | `models reload-config --backend koboldcpp` で切り替える Admin-directory server-side model/config name、または KoboldCpp special target `initial_model` / `unload_model`。server が選択肢を管理する。 |
| `--completions-target` | — | `generate` で使う Completions API のパスを指定する。LM Studio 0.3.6+ は `/api/v0/completions` に override できる。 |
| `--token-count-target` | — | `generate` の token count に使う API path を指定する。 |
| `--chat-completions-target` | — | `generate` で使う Chat Completions API のパスを指定する。 |
| `--models-target` | — | `models list` で呼び出すモデル一覧 API のパスを指定する。llama.cpp router の `/models?reload=1` は model source を再読込して一覧を返す。vLLM の canonical `/v1/models`（query 付きも含む）は OpenAI-compatible `object: "list"`、`data` array、各 record の string `id` を検証する。custom route は成功応答 body をそのまま返す。 |
| `--embedding-target` | — | 6 backend の `embeddings create` で呼び出す API path を指定する。既定値は Text Generation Web UI/LM Studio/llama.cpp/vLLM が `/v1/embeddings`、Ollama/KoboldCpp が `/api/embed`。登録済み endpoint path では backend 固有の body と response contract を使う。未登録の custom path は target だけを置き換え、共通 `input`/`model`/`encoding_format` body を送り、HTTP 成功 response body を schema 検証せず出力する。API key の Bearer auth と追加 HTTP headers は適用されるが、custom endpoint の schema 互換性は保証しない。LM Studio REST v0 は `/api/v0/embeddings`、llama.cpp は `/embedding`・`/embeddings`、Ollama は deprecated `/api/embeddings`、KoboldCpp は `/api/extra/embeddings` を明示指定できる。 |
| `--embedding-input` | — | `embeddings create` の6対応 backend で1個以上のテキストを指定する。複数入力を受け付ける target では `input` string array として batch 化する。LM Studio REST v0、llama.cpp `/embedding`、Ollama `/api/embeddings`、KoboldCpp `/api/extra/embeddings` は単一入力だけを受け付け、2個以上は送信前に拒否する。省略時は単一入力として `--prompt` を使う。両 option が指定された場合は `--embedding-input` が優先される。Text 入力は `--embedding-token-ids` と併用できない。 |
| `--embedding-token-ids` | Text Generation Web UI、vLLM | `embeddings create` の Text Generation Web UI または vLLM `/v1/embeddings` で、非負 JSON integer の非空 token-ID array、または非空 array を要素とする非空 batch を指定する。値は `input` field にそのまま設定し、負数、浮動小数点、空配列、文字列混在、空 batch を送信前に拒否する。`--prompt` / `--embedding-input` と併用しない。vLLM では `--model` が必要。Text Generation Web UI は起動済み embedding model を使うため model option を登録しない。 |
| `--embedding-options` | — | `embeddings create` の6 backend で追加 request fields を JSON object で指定する（既定は空、object parse は request 作成時）。`model` は常に予約され、`input`/`content` override は専用の text/token input と併用できず、target 固有に制限される。Ollama `/api/embed` は string または text/image/audio item 配列、llama.cpp `/embedding` は native `content`、llama.cpp `/embeddings`・`/v1/embeddings` と Ollama/KoboldCpp `/v1/embeddings` は multimodal content-part array の override を受け付ける。KoboldCpp `/api/extra/embeddings`、vLLM `/v1/embeddings`、Text Generation Web UI、LM Studio、Ollama legacy `/api/embeddings` は `input` override を受け付けない。既定 `encoding_format:float` は追加 fields で変更できるが、LM Studio REST v0 は `input`、`model`、`encoding_format` を拒否する。vLLM multimodal `messages` は対応範囲のユーザー判断待ち（[UDEC-005](USER_DECISIONS.md)）。 |
| `--tokenize-target` | — | `tokenize encode` の path override。省略時は KoboldCpp `/api/extra/tokencount`、llama.cpp/vLLM `/tokenize` を使い、指定値は request target へそのまま設定する。request body schema は backend ごとに異なる。Text Generation Web UI は固定 `/v1/internal/encode` route の専用 adapter を使うため受け付けない。 |
| `--detokenize-target` | — | `tokenize decode` の path override。省略時は KoboldCpp `/api/extra/detokenize`、llama.cpp/vLLM `/detokenize` を使い、指定値は request target へそのまま設定する。token ID body は KoboldCpp `{ids}`、llama.cpp/vLLM `{tokens}` で、vLLM では任意の `--model` も送る。Text Generation Web UI は固定 `/v1/internal/decode` route の専用 adapter を使うため CLI/strict INI の両方で受け付けない。 |
| `--tokenize-json` | `""` | KoboldCpp/llama.cpp/vLLM の tokenize request に backend-specific fields を追加する JSON object を指定する。base `prompt` (KoboldCpp/vLLM) または `content` (llama.cpp) は予約済みで上書き不可。llama.cpp は `add_special` / `parse_special` / `with_pieces`、vLLM completion は boolean `add_special_tokens` / `return_token_strs`、chat は `messages` array (非空、各要素に string `role`) と boolean `add_special_tokens` / `return_token_strs` を受け付ける。vLLM の `model` は `--model` が設定するため予約済み。chat 形式では JSON `prompt` および CLI `--prompt` を併用しない。他の vLLM fields は server/model の対応に依存する。Text Generation Web UI の fixed-schema encode adapter は追加 fields を消費しないため、CLI と strict INI の両方でこの option を受け付けない。 |
| `--token-ids` | — | `tokenize decode` に渡す CLI `int` 型で表現可能な0以上の整数 token ID を1件以上指定する。全 backend の公開入力値域を共通化し、負値は parse 時に拒否する。adapter は KoboldCpp の `{ids}`、他3 backend の `{tokens}` へ変換し、vLLM では任意の `--model` を加える。 |
| `--koboldcpp-json-to-grammar` | — | KoboldCpp `grammar convert` に渡す `schema` object を含む JSON request body を指定する。 |
| `--ollama-running-models-target` | `/api/ps` | `models running --backend ollama` 専用の GET path override。上書き後も Ollama running-model response schema を検証する。 |
| `--ollama-model-info-target` | — | `models show --backend ollama` の POST target を上書きする。既定 `/api/show`。custom target も Ollama model-info response schema 検証を受けるため、同等の応答を返す proxy route に使う。request body、API-key、追加 HTTP headers の契約は変更しない。 |
| `--ollama-model-info-json` | `""` | 空なら追加 field なし。指定値は JSON object に限り、必須 `model` field を含む request body に shallow merge する。`model` key は予約済みで上書き不可。他の field は backend へ転送する。Ollama response は既知 metadata field の型を検証する。`{"verbose":true}` は詳細情報、`{"all_manifests":true}` は対応する Ollama server の全 manifest 情報を要求する。 |
| `--ollama-model-action-target` | pull: `/api/pull`; push: `/api/push` | `models pull` / `models push --backend ollama` 専用の POST path override。空値なら action ごとの既定 path を使い、指定値は正規化せず request target に設定する。body は共通 `--model-action-json`、API key/追加 headers、action 別 success・NDJSON progress response validation は維持する。create/copy/delete では受け付けない。 |
| `--model-action-json` | — | Ollama `models create\|copy\|delete\|pull\|push`、LM Studio `models load\|unload\|download\|download-status`、Text Generation Web UI `models load` / `loras load`、vLLM `loras load\|unload\|sagemaker-load\|sagemaker-unload`、llama.cpp router `models download` の必須 JSON body と `models delete` の任意 JSON body、および任意の KoboldCpp `models reload-config` JSON body を指定する。KoboldCpp `reload-config` は `baseconfig` string だけを受け付ける。llama.cpp `models delete` では任意の `sidecar` string だけを指定する。LM Studio `download-status` は `job_id` のみを指定する。 |
| `--vllm-server-pause-mode` | `abort` | `server pause --backend vllm` 専用。`abort` は実行中 request を中断、`wait` は実行中 request の完了を待機、`keep` は request を queue に保持して resume 後に再開する。`POST /pause?mode=...` の query に設定する。vLLM server で開発用 endpoint が有効 (`VLLM_SERVER_DEV_MODE=1`) である必要がある。mode の意味は [vLLM pause API](https://docs.vllm.ai/en/latest/api/vllm/entrypoints/rl/online/api_router/) を参照。 |
| `--vllm-server-checkpoint-mode` | `wait` | `server checkpoint-prepare --backend vllm` のみ。`abort` は進行中の request を中断し、`wait` は完了まで処理して drain、`keep` は処理を凍結し restore 後に再開する。値は `abort`/`wait`/`keep` に制限し、`POST /checkpoint/prepare?mode=...` に送る。利用には vLLM server の sleep mode が必要。 |
| `--vllm-server-elastic-ep-options` | — | `server scale-elastic-ep --backend vllm` 専用で必須。JSON object の `new_data_parallel_size` は正整数の DP target、任意 `drain_timeout` は正整数の秒数。省略時、現行 upstream Python route は120秒を使う。Hermit は target 上限や追加 key を検証せず、server が runtime config と target capacity を確認する。詳細な前提は vLLM [Elastic Expert Parallel Deployment](https://docs.vllm.ai/en/stable/serving/expert_parallel_deployment/) を参照。 |
| `--vllm-server-sleep-level` | `1` | `server sleep --backend vllm` 専用の整数（0–2）。`POST /sleep?level=...` に設定する。level 0 は scheduling を停止するが GPU memory を解放しない。level 1 は weights を CPU に退避して KV cache を破棄する。level 2 は model parameters と KV cache を破棄し、残りの GPU state を CPU に退避する。server 側で `VLLM_SERVER_DEV_MODE=1` が必要。詳細は [vLLM Sleep Mode](https://docs.vllm.ai/en/latest/features/sleep_mode/) を参照。 |
| `--vllm-server-sleep-mode` | `abort` | `server sleep --backend vllm` 専用。`abort` は in-flight request を中断し、`wait` は完了を待ち、`keep` は queue に保持して wake-up 後に処理する。`POST /sleep?mode=...` に設定する。server 側で `VLLM_SERVER_DEV_MODE=1` が必要。mode の意味は [vLLM sleep API](https://docs.vllm.ai/en/latest/api/vllm/entrypoints/llm/) を参照。 |
| `--vllm-server-sleep-reset-connector` | `true` | `server sleep` と `server release-kv-cache` 専用。`reset_connector` query に反映し、true では KV connector cache（CPU offload または外部 store 上の block cache など）も破棄する。false は保持した cache を再利用するが、weight が変わる可能性がある場合は古い weight で計算した block の再利用を避けるため true のままにする。sleep level 0 では無視される。`release-kv-cache` は `sleep(level=0)` 完了後、executor memory が resident の場合に使う。その他 action では CLI/INI に登録しない。詳細は [vLLM Sleep Mode](https://docs.vllm.ai/en/latest/features/sleep_mode/) を参照。 |
| `--vllm-server-wake-up-tags` | 無指定 | vLLM wake-up で再確保する `weights`、`kv_cache`、`scheduling` tag を複数指定し、反復 query parameter として送る。省略時はすべての memory allocation を復帰する。部分 wake は scheduling を自動再開せず、推論前に必要な全 tag を復帰させる。level 0 pause の再開には `scheduling` を指定する。server は `VLLM_SERVER_DEV_MODE=1` と `--enable-sleep-mode` が必要。 |
| `--vllm-server-abort-request-ids` | `—` | vLLM `server abort-requests` または `abort-token-requests` 用の複数 request ID。開発用 abort は省略時に全件を対象とする。token-generation abort は server が返す `generate-tokens-` prefix 付き request ID が1件以上必須で、標準 `/inference` route は API-key を適用する。 |
| `--vllm-server-reset-running-requests` | `false` | `server reset-prefix-cache --backend vllm` 専用。`reset_running_requests` query に設定する。true の場合は実行中 request を preempt して待機 queue に戻し、KV prefix cache を reset する。false の場合は KV cache を使用中の request がないときだけ reset し、稼働中 request がある場合は reset できないことがある。既定 false は稼働中 request を中断しない。詳細は [vLLM reset_prefix_cache API](https://docs.vllm.ai/en/latest/api/vllm/v1/core/sched/scheduler/) を参照。 |
| `--vllm-server-reset-external-cache` | `false` | `server reset-prefix-cache --backend vllm` 専用。`reset_external` query に設定する。true なら local KV prefix cache と共に external connector が管理する prefix cache も reset する。false は external cache を変更せず、local cache だけを対象にする。`--vllm-server-reset-running-requests` とは独立して指定できる。connector 実装によっては in-flight KV block が残ると reset が失敗し、API の `success` が false になる。詳細は [vLLM reset_prefix_cache endpoint](https://docs.vllm.ai/en/v0.34.0/api/vllm/entrypoints/serve/dev/cache/api_router/) を参照。 |
| `--vllm-server-profile-options` | — | vLLM `server start-profile` 専用。空の既定値は body を省略し、server 側 profiler configuration を使う。明示値は JSON object でなければならず、object 全体を `POST /start_profile` body として転送する。現行 upstream の session fields は `profile_prefix`、`delay_iterations`、`max_iterations`、`profiler_kwargs`。`profile_prefix`/iteration bounds の妥当性や profiler 固有 kwargs は server が検証し、trace は server 側へ出力する。endpoint は profiling が server 起動時に有効な場合だけ利用できる。 |
| `--vllm-server-weight-transfer-options` | — | weight-transfer action 専用の JSON object request body。init は `init_info` object、update は `update_info` object、finish は任意の `weight_version` non-empty string、set-version は必須の `new_version` non-empty string。backend 固有 schema の検証・tensor transfer は vLLM 側が担当し、HTTP control endpoint は `VLLM_SERVER_DEV_MODE=1` で有効になる |
| `--vllm-omni-duplex-response-count` | `speech duplex --backend vllm` | 1回の CLI 実行内で数える terminal `response.done` event 数。既定 `1`、範囲は1..`INT_MAX`。event の `response.status` にかかわらず数え、指定数の event を ACK した後に Hermit が `session.close` を送る。request field ではなく client-side の終了条件。CLI/INI は当該 command/backend scope のみで受理する。 |
| `--vllm-omni-duplex-session-id` | `speech duplex --backend vllm` | `session.created` / `session.resumed` が返した server-assigned session ID。resume は session ID、resume token、受信 cursor の3 option をすべて指定する。 |
| `--vllm-omni-duplex-resume-token` | `speech duplex --backend vllm` | `session.created` または最新 `session.resumed` event の `resume_token`。再接続 capability を持つ secret として扱い、保護する。resume 成功時に server が token を rotation し、その event に新 token を出力する。 |
| `--vllm-omni-duplex-last-server-event-seq` | `speech duplex --backend vllm` | 切断前に最後まで受信した `server_event_seq` を示す0以上の符号なし整数（既定値なし）。resume handshake の replay cursor として送り、上流はこれより大きい sequence の event を再送する。session ID と最新 resume token とともに指定する。CLI/INI の両方で使える。 |
| `--websocket-send` | `backend-api websocket`、`speech duplex --backend vllm` | JSON object event を複数回指定し、入力順に text frame として送る。JSON 内の escape (`\\n`、`\\"` 等) は変更せず保持する。Generic WebSocket は object であることだけを検証する。vLLM-Omni duplex は新規 session で `session.created` 後に送信し、各 event type と session lifecycle を検証・管理する。duplex の `session.close` 等は Hermit が生成する。 |
| `--vllm-server-world-size-include-data-parallelism` | `true` | vLLM `server world-size` 専用の `include_dp` query。true は TP × PP × DP、false は TP × PP の world size を返す。Development endpoint は `VLLM_SERVER_DEV_MODE=1` が必要で API-key 保護外。 |
| `--min-completion-tokens` | — | completions mode 専用。継続生成を終了する最小追加トークン数を指定する。0以上。 |
| `--max-completion-iterations` | — | completions mode 専用。Completions の最大継続 request 数を指定する。0以上。 |
| `--reasoning-prefix` | — | 6 text backend の `generate` で、response cleanup に使う reasoning 区間の開始文字列を指定する。 |
| `--reasoning-suffix` | — | 6 text backend の `generate` で、response cleanup に使う reasoning 区間の終了文字列を指定する。 |
| `--code-block-extract` | — | 6 text backend の `generate` で、response 中の名前付き fenced code block を個別出力する。元の Markdown は通常の生成出力にも残る。 |
| `--generation-mode` | — | Completions または Chat Completions を選択する。 |

#### Text-Generation-webui (`text-generation-webui`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--text-generation-webui-echo` | `generate --backend text-generation-webui --generation-mode completions` | 既定 false。true で completion request の `echo` を有効にし、上流が対応する場合は応答に prompt を含める。chat-completions mode では拒否する。token-count request の `echo: true` は独立した内部設定。 |
| `--dynamic-temperature-exponent` | `generate`: `1.0` | Dynamic temperature の曲線指数を有限値で指定する。Text Generation Web UI と KoboldCpp で共通し、両 API の `dynatemp_exponent` に対応する。 |
| `--text-generation-webui-logprobs` | `generate --backend text-generation-webui --generation-mode completions` | 既定 `0`。上流 completion schema の integer field に値をそのまま送る。小数は受け付けない。上流 server の値域・実際の log probability availability は runtime/version/model に依存する。chat-completions mode では拒否する。 |
| `--text-generation-webui-response-count` | `generate --backend text-generation-webui --generation-mode completions` | 既定1。completion request の `n` に整数を送る。chat-completions mode と `n > 1` を拒否する。stream と `n=1` は併用可能。 |
| `--text-generation-webui-stream` | `generate --backend text-generation-webui --generation-mode completions` | 既定 false。true は request に `stream: true` を設定して SSE executor を使い、`choices[0].text` の断片を連結する。`text/event-stream` content type と `[DONE]` terminator を検証してから最終文字列を返すため、CLI は chunk ごとには出力しない。chat-completions mode と `n > 1` は拒否する。stream と既定 `n=1` は併用できる。 |
| `--text-generation-webui-suffix` | `generate --backend text-generation-webui --generation-mode completions` | Text Generation Web UI completion request の `suffix` field に値を送る。参照した upstream revision `c93f8871239550de2ccfe1e95d469aa82616f07e` では生成後に各 completion 文字列へ連結される。Hermit の共通 `--generation-suffix` は最終出力へ追加する別機能。chat-completions mode では拒否する。 |
| `--text-generation-webui-dynamic-temperature-low` | `0.75` | completions/chat 共通の `dynatemp_low` float 値。native request に常時含めるため、未指定でも server preset の値ではなく `0.75` を送る。Dynamic temperature を有効にするには `--text-generation-webui-dynamic-temperature` も指定する。Text Generation Web UI の guide に従い、Mirostat mode が0以外のとき dynamic temperature との併用を CLI/INI parser が拒否する。CLI は finite/range/high 値との順序を検証せず、上流 schema も float 型以外の制約を宣言しない。 |
| `--text-generation-webui-dynamic-temperature-high` | `1.25` | completions/chat 共通の `dynatemp_high` float 値。native request に常時含めるため、未指定でも server preset の値ではなく `1.25` を送る。Dynamic temperature を有効にするには `--text-generation-webui-dynamic-temperature` も指定する。CLI は finite/range/low 値との順序を検証せず、上流 schema も float 型以外の制約を宣言しない。 |

| `--text-generation-webui-smoothing-curve` | `1.0` | completions/chat 共通の `smoothing_curve` float 値。native request に常時含めるため未指定でも server preset 値ではなく `1.0` を送る。上流では Quadratic Sampling の dropoff curve を調整し、`--smoothing-factor` が設定された場合だけ作用する。CLI は finite/range を検証せず、upstream schema も float 型以外の制約を宣言しない。 |
| `--text-generation-webui-epsilon-cutoff` | `0` | completions/chat 共通の `epsilon_cutoff` float 値。値は `1e-4` 単位（上流ガイドの目安は3）で native request に常時送られ、未指定時も server preset 値ではなく0を設定する。上流ガイドは利用時に `top_p`、`top_k`、`eta_cutoff` を0にするよう案内する。CLI は値域を検証せず、backend/model による利用可否は実行環境に依存する。 |
| `--text-generation-webui-eta-cutoff` | `0` | completions/chat 共通の `eta_cutoff` float 値。値は `1e-4` 単位（上流ガイドの目安は3）で native request に常時送られ、未指定時も server preset 値ではなく0を設定する。上流ガイドは利用時に `top_p`、`top_k`、`epsilon_cutoff` を0にするよう案内する。CLI は値域を検証せず、backend/model による利用可否は実行環境に依存する。 |
| `--text-generation-webui-encoder-repetition-penalty` | `1.0` | completions/chat 共通の `encoder_repetition_penalty` float 値。native request に常時含めるため、未指定でも server preset 値ではなく `1.0` を送る。Hugging Face の encoder repetition processor では1.0が中立で、1超は prompt の token を選びやすくする。処理の適用可否は Text Generation Web UI の loader/model に依存し、CLI は値域を検証しない。 |
| `--text-generation-webui-no-repeat-ngram-size` | `0` | completions/chat 共通の integer `no_repeat_ngram_size`。0は反復禁止を無効化し、正数NはN token の n-gram 再出現を禁止する。native request に常時含まれるため未指定でも server preset 値を0で上書きする。CLI は負値を拒否しないが、その値の upstream 動作は保証しない。 |

| `--text-generation-webui-penalty-alpha` | `0.9` | completions/chat 共通の `penalty_alpha` float 値。request に常時含める。上流ガイドでは Contrastive Search を使うには alphaを正数にし、samplingを無効化して低い `top_k`（例4）を設定する。Hermit の既定は `--text-generation-webui-sampling-enabled=true` なので alpha optionだけでは Contrastive Search は有効にならない。CLI は値域を検証せず、loader/model の対応は server に依存する。 |
| `--guidance-scale` | Text Generation Web UIは`1.0`、Stable Diffusion WebUIは`7.0`。 | finite な double を受け付け、値域 clamp はしない。Text Generation Web UI では native request の `guidance_scale`、Stable Diffusion WebUI では txt2img/img2img の `cfg_scale` に設定する。TextGen の negative prompt はscaleが1以外の場合のみ使われ、CFGの実効性はloader/modelに依存する。一部loaderはserver側の `--cfg-cache` を必要とする。Stable Diffusion WebUI の UI slider は1〜30だが、Hermitはその範囲を強制しない。img2img の `image_cfg_scale` は別 option `--stable-diffusion-webui-image-guidance-scale` で指定する。 |
| `--text-generation-webui-prompt-lookup-token-count` | `0` | completions/chat 共通の integer `prompt_lookup_num_tokens`。0は Prompt Lookup Decoding を無効化し、正数は speculative decoding が prompt 内で照合する token 数を指定する。native request に常時送る。Text Generation Web UI のガイドでは Transformers loader 対応の機能とされ、他 loader の利用可否は未保証。 |
| `--text-generation-webui-max-tokens-per-second` | `0` | integer `max_tokens_second`。上流実装は streaming output の間隔だけを制限するため、Hermit は completions streaming 時だけ明示指定を受理し、それ以外は CLI・INI とも拒否する。 |
| `--text-generation-webui-sampling-enabled` | `true` | completions/chat 共通の bool `do_sample`。既定 true で native request に常時含む。false は通常 greedy decoding になり、Contrastive Search を使う場合は正の `--text-generation-webui-penalty-alpha` と低い `--top-k` を併用する。flag 単体は true、明示 `true`/`false` も受理する。 |
| `--text-generation-webui-dynamic-temperature` | `false` | completions/chat 共通の bool `dynamic_temperature`。native request に常時含み、true は entropy-based scaling で temperature を `dynatemp_low`〜`dynatemp_high` に変化させ、曲線を `dynatemp_exponent` で調整する。TextGen の guide に従い、`--mirostat-mode` が0以外なら CLI/INI parser は併用を拒否する。 |
| `--text-generation-webui-temperature-last` | `false` | completions/chat 共通の bool `temperature_last`。native request に常時含み、server default を上書きする。true は temperature、dynamic-temperature、quadratic-sampling sampler を priority stack の末尾へ移す。この動作は `--text-generation-webui-sampler-priority` より優先し、sampling disabled 時は効果がない。 |
| `--text-generation-webui-auto-max-new-tokens` | `false` | completions/chat 共通の bool `auto_max_new_tokens`。native request に常時含む。true は生成上限を利用可能な context 長まで拡張する。上限は server の `truncation_length` と model/server 設定に依存し、指定した `--max-tokens` を超えることがある。 |
| `--text-generation-webui-add-bos-token` | `true` | completions/chat 共通の bool `add_bos_token`。native request に常時含み、flag 単体で true、明示 true/false を指定できる。通常の tokenizer 経路では true の場合 prompt 冒頭に BOS token がなければ追加し、二重 BOS を除く。false は明示的な追加を止めるが、tokenizer 自身が `add_special_tokens` で加える BOS は残り得る。llama.cpp は専用 tokenizer 引数で処理するが、ExllamaV3/TensorRTLLM 経路では上流がこの値を参照しない。 |
| `--text-generation-webui-skip-special-tokens` | `true` | completions/chat 共通の bool `skip_special_tokens`。native request に常時含み、生成 token の text decode 時に BOS/EOS/UNK/PAD など tokenizer が special token と定義した token を表示するか制御する。true は省略、false は表示を許可する。prompt tokenization と生成時の token 選択は変更しない。flag 単体は true、明示 true/false を指定できる。実際の token 表現は loader/tokenizer に依存する。 |
| `--text-generation-webui-static-cache` | `false` | completions/chat 共通の bool `static_cache`。native request に常時含む。true は TextGen の Transformers loader に `cache_implementation="static"` を渡し、固定長 KV cache を要求する。対応 model では decode compilation による高速化が期待できる一方、非対応 model があり、固定長 cache は memory と attention 計算の負担を増やす。Transformers 以外の loader では設定を使わない。 |
| `--text-generation-webui-truncation-length` | `4096` | completions/chat 共通の integer `truncation_length`。native request に常時含み、prompt と生成を合わせた context 上限として使われる。TextGen は通常 prompt を `truncation_length - max_new_tokens` token までに切り詰め、`auto_max_new_tokens` が有効なら残り枠を生成上限へ回す。auto-max 無効時は `--max-tokens` を1以上にし、truncation length をその値より大きくする。auto-max 時は truncation length を2以上にし、prompt に正の token budget を残す。model の context 長は自動検出しない。CLI/INI の境界 regression は `validates_text_generation_webui_truncation_budget_in_cli_and_ini`。 |
| `--text-generation-webui-sampler-priority` | TextGen `default_preset_values` sampler order | completions/chat 共通の ordered string array。先頭の sampler から順に適用される。native request に常時含む。個別 loader が扱える sampler は異なり、llama.cpp では upstream の whitelist mapping が適用される。`temperature_last` は本順序より優先する。既定順序は TextGen upstream の default と一致する。 |
| `--text-generation-webui-custom-token-bans` | `""` | completions/chat 共通の string `custom_token_bans`。native request に常時含み、空でなければ comma-separated の model tokenizer token ID を TextGen に送り、生成候補から抑制する。TextGen の標準 generation handler は `suppress_tokens` に追加し、llama.cpp は `logit_bias` として適用する。Hermit は ID を検証せず、loader/backend で解釈される。 |
| `--text-generation-webui-negative-prompt` | `""` | `generate --backend text-generation-webui --generation-mode chat-completions` 専用の string `negative_prompt`。native request に常時含む。TextGen の Transformers generation が `negative_prompt_ids` として token 化し、上流は `guidance_scale != 1` の場合だけ使う。既定 `guidance_scale=1` では prompt 単独で効果がない。macro 展開せず文字列を送る。TextGen llama.cpp route では処理されない。completions mode は拒否する。 |
| `--text-generation-webui-grammar-string` | `""` | completions/chat 共通の string `grammar_string`。空でなければ GBNF grammar text を native request に送り、生成 token を制約する。Transformers generation は upstream grammar parser/logits processor、llama.cpp route は server の `grammar` field を使う。他 loader は実装依存。Hermit は grammar を parse/validate せず、macro 展開もしない。 |

#### KoboldCpp (`koboldcpp`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--koboldcpp-max-context-length` | なし | 明示値は1以上とし、request と local prompt budget に使う。省略時は generation 前に `GET /api/v1/config/max_context_length` を呼び、`{"value": integer}` の値を両方に使う。取得失敗、HTTP error、schema 不正、8未満、int 範囲外では fallback せず generation を中止する。 |

| `--koboldcpp-sampler-order` | — | `generate --backend koboldcpp` の native completions/chat で sampler 適用順を指定する。省略時は request field を省略して KoboldCpp の既定順に委ねる。明示時は6要素以上の0から N-1 までの整数の順列を送る。 |
| `--koboldcpp-dynamic-temperature-range` | `0.0` | native completions/chat の `dynatemp_range`。0で Dynamic temperature を無効化し、非0では model certainty に応じて基準 temperature の周囲を変化させる。有限値 -5..5。実際の適用は upstream/model の対応に従う。 |

| `--koboldcpp-genkey` | `""` | KoboldCpp native completions/chat request の generation 識別 key。既定の空文字では field を省略する。値は呼び出し側が指定し、Hermit は生成・一意性検査をしない。shared server で特定 generation の progress check/abort を行うときは一意値を設定し、その値を後続 `generation check` / `generation abort --request-json` に含める。 |
| `--koboldcpp-grammar` | `""` | native completions/chat request の `grammar` string。既定の空文字も request に含める。非空値は変更せず送り、Hermit は GBNF syntax validation と macro expansion をしない。現行 KoboldCpp は文字列の JSON parse と JSON Schema→GBNF 変換を試み、変換できない場合は GBNF text として使う。別途 `POST /api/extra/json_to_grammar` で JSON Schema を変換できる。 |
| `--koboldcpp-grammar-retain-state` | `false` | native completions/chat の `grammar_retain_state`。true は前回 generation の grammar state を維持するよう指示する。current KoboldCpp は true の request を continuous batching 対象外にする。 |
| `--koboldcpp-memory` | `""` | native `generate --generation-mode completions` の `/api/v1/generate` request に literal memory string を渡す。KoboldCpp が prompt の先頭へ挿入し、context を超える場合は元 prompt の先頭を削って memory を保持する。Hermit の事前 prompt truncation は memory token 数を考慮せず、macro 展開もしない。chat-completions mode では CLI/INI とも受け付けない。 |
| `--koboldcpp-images` | — | `generate --generation-mode chat-completions` 専用。base64 文字列の JSON 配列を指定し、KoboldCpp chat-Completions の最後の user message に画像を追加する。OpenAI 互換では対応画像の signature を判別して data URL にし、Ollama 互換では message の `images` 配列へ raw base64 を追加する。画像がない user message の場合は新しい user message を作る。completions mode では受け付けない。KoboldCpp は1 request 最大64画像を使い、超過分では最後の64枚を採用する。Hermit は枚数を検証しない。vision-capable model と一致する mmproj が必要で、Hermit は server の vision modality を事前確認しない。 |
| `--koboldcpp-trim-stop` | `true` | native completions/chat request の `trim_stop` に boolean 値を送る。true は検出した stop sequence を応答から除き、その後の文字列を切り詰める。false は stop sequence とその後の追加文字が応答に含まれる場合がある。stop sequence 自体による生成停止と、応答からの除去を区別する。 |
| `--koboldcpp-render-special` | `false` | native completions/chat request の `render_special` に boolean 値を送る。true は GGUF model の special token を返却テキストに表示する。token の生成可否を制御する `--koboldcpp-bypass-eos` とは別の出力設定。 |
| `--koboldcpp-bypass-eos` | `false` | native completions/chat request の `bypass_eos` に boolean 値を送る。true は EOS token を出力可能にするが、その token で生成を停止しない。stop sequence や最大生成長など他の終了条件は別に適用されるため、EOS 後も出力が続く場合がある。 |
| `--koboldcpp-banned-tokens` | `[]` | 1個以上の文字列を指定し、native completions/chat request の `banned_tokens` array に送る。各要素は出力を禁止する word/phrase で、KoboldCpp は vocabulary を調整するか、出力後に phrase を検出した場合に backtracking/regeneration を使う。Hermit は要素の tokenizer 化や ban 可能性を事前検証せず、CLI escape を unescape して渡す。結果は model/tokenizer と KoboldCpp の実装に依存する。 |
| `--koboldcpp-dry-penalty-last-n` | `0` | native completions/chat request の `dry_penalty_last_n` に0以上の整数を送る。DRY が repetition を調べる直近 token 数を示し、0はscan/penaltyを無効化する。default 0は upstream の暗黙 default ではなく、Hermit が明示的に送る値。DRY multiplier 等が非0でも window 0 なら penalty は働かない。正数の最大値は Hermit で制限しない。 |
| `--koboldcpp-logprobs` | `false` | native completions/chat request の `logprobs` に boolean 値を送る。true は生成 token の log probability を要求し、現行 KoboldCpp schema は token ごとに最大10候補を案内する。`generate` の stdout と output file は本文だけを保持し、確率情報は `generation logprobs --backend koboldcpp` の別操作で JSON として取得する。multiuser mode で対象 generation を選ぶ場合は、その generation の `genkey` を `--request-json` に指定する。 |
| `--koboldcpp-replace-instruct-placeholders` | `false` | native `generate --generation-mode completions` の `/api/v1/generate` request に boolean 値を送る。true は prompt 中の `{{[INPUT]}}` / `{{[OUTPUT]}}` を KoboldCpp server が選択した instruct template の tags に置換するよう指示する。Hermit はこの upstream placeholder を展開しない。chat-completions mode では CLI/INI とも受け付けない。 |

#### Text Generation Web UI / LM Studio / llama.cpp / vLLM / Ollama

##### Ollama native generate option mappings

| Option | Scope | Mapping and constraints |
| --- | --- | --- |
| `--ollama-num-ctx` | `generate --backend ollama` native route | Integer ≥1 in `options.num_ctx`; sent to generation and token-count preflight requests. When omitted, Hermit leaves the field out so Ollama applies its server/model default. OpenAI-compatible generate routes reject this native-only option. |
| `--ollama-num-batch` | `generate --backend ollama` native route | `options.num_batch`; positive integer. Omitted values are not serialized, allowing Ollama to choose a batch size using the model and available hardware/memory. Sent to generation and token-count requests. |
| `--ollama-num-gpu` | `generate --backend ollama` native route | `options.num_gpu`; integer ≥−1. −1 delegates GPU layer selection to Ollama, 0 requests CPU-only execution, and a positive value requests that many GPU-offloaded layers. Omitted values are not serialized. Sent to generation and token-count requests. |
| `--ollama-main-gpu` | `generate --backend ollama` native route | `options.main_gpu`; integer ≥0. Omitted values are not serialized. When set, the current Ollama llama-server runner uses `--split-mode none --main-gpu N`. Sent to generation and token-count requests. |
| `--ollama-use-mmap` | `generate --backend ollama` native route | Optional `options.use_mmap`; omitted values are not serialized, a bare flag is true, and explicit false is accepted. False disables memory mapping in the current Ollama llama-server runner (`--load-mode none`). Sent to generation and token-count requests. |
| `--ollama-num-thread` | `generate --backend ollama` native route | `options.num_thread`; integer ≥0. Omitted values are not serialized. Explicit 0 is sent, while the current Ollama llama-server runner does not pass `-t` for zero and auto-detects the thread count; positive values are passed as `-t N`. Sent to generation and token-count requests. |
| `--ollama-num-keep` | `generate --backend ollama` native route | `options.num_keep`; integer ≥−1. During context shift/truncation, −1 retains the full prompt, 0 retains no prefix tokens, and a positive value retains that many leading prompt tokens. Omitted values are not serialized. Generation request only; token-count preflight removes this prediction option. |
| `--ollama-draft-num-predict` | `generate --backend ollama` native route | `options.draft_num_predict`; integer ≥0. Zero disables speculative drafting; a positive value sets the draft-token limit when the model/runner has a draft model or speculative decoding mode. The option does not provide a draft model. Generation request only; token-count preflight removes it. |
| `--ollama-repeat-last-n` | `generate --backend ollama` native route | `options.repeat_last_n`; integer ≥−1. −1 uses the context window, 0 disables repetition lookback, and a positive integer sets its token window. Omitted values are not serialized so Ollama/model defaults apply (current Modelfile documentation lists 64). Generation only; token-count preflight removes this prediction option. |
| `--ollama-repeat-penalty` | `generate --backend ollama` native route | `options.repeat_penalty`; positive finite value. Omitted values are not serialized, leaving Ollama/model configuration in effect. Modelfile documentation lists 1.0 as the default; 1.0 is neutral, values above 1.0 strengthen repetition penalty, and values between 0 and 1.0 weaken it. Generation only; token-count preflight removes this prediction option. |
Ollama upstream schema cross-check (2026-12-09): `api.Options` / `api.Runner` currently define the shared fields and the context/resource, `top_k`, `min_p`, `repeat_last_n`, and `repeat_penalty` options above. The `mirostat` family and `penalize_newline` are absent from the current typed schema, so their typed CLI flags were removed; raw 
ative-generate create --request-json` remains available. `penalize_newline` remains in an older API example and the Modelfile parser lists it as deprecated; native endpoint behavior is unverified. `typical_p` remains in `api.Options` and per-request input reaches the runner, but upstream marks it deprecated and emits a warning. The typed `generate --backend ollama` option `--typical-p` maps explicit values to `options.typical_p`; omission leaves the field unset. Runtime compatibility can vary by Ollama version.

Text Generation Web UI (`text-generation-webui`) は既定 port 5000 の OpenAI-compatible API を使います。生成時は既定 stop sequence `\n\n`、`:`、`***` を使い、共通の `--stop-sequence` を明示すると置き換えます。token count は `/v1/completions` に `max_tokens: 0` と `echo: true` を付けて問い合わせ、`usage.prompt_tokens` を読みます。Text Generation Web UI の `embeddings create` は `/v1/embeddings` に入力と `encoding_format` を送り、文字列入力には `--prompt` / `--embedding-input`、token ID 入力には `--embedding-token-ids` の JSON 配列または配列 batch を使います。vLLM の `/v1/embeddings` も同じ option で token ID を受け付けます。これら入力方法は併用できません。Text Generation Web UI のモデルはサーバー起動時の `OPENEDAI_EMBEDDING_MODEL` / `OPENEDAI_EMBEDDING_DEVICE` で選択するため `--model` は不要ですが、vLLM は `--model` を指定します。Text Generation Web UI の embedding handler は 
umpy` / `transformers` を必要とし、実行時に `sentence-transformers` package と選択 model weights を読み込みます。model loading は遅延されるため、route が登録されていても依存 package / model / device が利用可能とは限りません。

LM Studio (`lm-studio`)、llama.cpp server (`llama-cpp`)、vLLM (`vllm`) は OpenAI 互換 Completions / Chat Completions / Embeddings API を利用できます。既定 port はそれぞれ 1234 / 9931 / 8000 です。`--model` にサーバーが返す model ID を指定してください。LM Studio 0.3.6+ の legacy REST v0 Completions、Chat Completions、Embeddings は、それぞれ `--completions-target /api/v0/completions`、`--chat-completions-target /api/v0/chat/completions`、`--embedding-target /api/v0/embeddings` で選択できます。REST v0 embeddings は単一のテキスト入力を送り、OpenAI 専用の `encoding_format` は送信しません。Text Generation Web UI の生成時は `--stop-sequence` の明示値、または省略時の既定 stop sequence `\n\n`、`:`、`***` を送ります。token count は `/v1/completions` に `max_tokens: 0` と `echo: true` を付けて問い合わせ、`usage.prompt_tokens` を読みます。OpenAI-compatible `embeddings create` は `/v1/embeddings` に `--embedding-input` のテキスト配列（省略時は `--prompt`）を送り、返された JSON を標準出力へ出します。 llama.cpp では `--embedding-target` で native `/embedding`（`content` / `embd_normalize`。`content` は native `prompt_string` / `multimodal_data` object も可）、全 token pooling の `/embeddings`、multimodal object input を受け付ける `/v1/embeddings` を選択できます。`--embedding-options` は encoding format や server 固有 field を JSON object で指定します。対象サーバーで embedding 対応モデルを読み込んでください。`rerank create --backend vllm` は `/v1/rerank` へ query/documents を送り、各結果の index と relevance score を検証します。llama.cpp は `--rerank`/`--reranking` 起動時に `/reranking` と3 aliasを使え、Jina `documents` / object response と TEI `texts` / array response を検証します。

Ollama (`ollama`) は native `/api/generate`、`/api/chat`、`/api/embed` を使い、既定 port は 11434 です。`--model` に model name/tag を指定します。token count は `/api/generate` を `stream: false` と 
um_predict: 0` で呼び、`prompt_eval_count` を読みます。`embeddings create` は `/api/embed` に入力テキスト配列を送り、native route 専用の `--embedding-options` input override では text/image/audio object を混ぜた配列も受け付けます。画像・音声は Base64 raw bytes で指定し、返却 JSON は入力数と一致する同一次元の numeric vector を検証します。`--embedding-options` で `truncate`、`dimensions`、`keep_alive`、`options` などの native field を指定できます。各 backend の request/response schema は `test/test_llm_backend.cpp` の固定 JSON 契約で検証します。vLLM Responses API は現行実装では未対応です。llama.cpp OpenAI Responses create は `responses create --backend llama-cpp` で既定 port 9931 の `/v1/responses` を呼び出し、JSON と `stream:true` の SSE を扱います。追加の llama.cpp 生成 field は `extra_params` object で指定できます。Ollama OpenAI Responses API は `responses create --backend ollama` で `/v1/responses` を呼び出せます（v0.13.3 以降）。JSON response と `stream:true` の SSE を扱い、stateful continuation field は拒否します。Ollama native tool-calling chat は 
ative-chat create --backend ollama` で `/api/chat` を呼び、`stream:false` の JSON response と `stream:true` の schema 検証付き NDJSON を扱います。typed `generate --backend ollama` は既定で `/api/generate` を使い、下表の provider option を `options` object に写します。runner/resource option は token-count preflight にも送り、
um_keep`、`draft_num_predict` と sampling option は preflight から除外します。provider option は OpenAI-compatible target では拒否します。別 command の native generation は 
ative-generate create --backend ollama` で `/api/generate` を呼び、endpoint 固有 request fields を転送して JSON または既定/`stream:true` の schema 検証付き NDJSON を扱います。 `--http-headers` は追加 proxy header を両 transport に転送します。Anthropic Messages compatibility は `messages create --backend ollama` で `/v1/messages` の JSON/SSE を扱い、既定 `anthropic-version: 2023-06-01` を付与します。Ollama Cloud 向け Bearer key を送り、`tool_choice`、`metadata`、prompt cache fields を拒否します。Ollama には count-tokens route がないため、`messages count-tokens` は vLLM/llama.cpp のみ対応します。各 stream record は検証後に原文で出力し、Bearer API key を転送します。応答内の tool execution は呼び出し側で行い、結果を次の messages に含めます。Ollama の一部管理 API 等の endpoint 状況は [対応台帳](BACKEND_WEB_API_COVERAGE.md) を参照してください。Anthropic Messages compatibility の他 backend と vLLM/llama.cpp の `messages count-tokens` は共通 operation を使います。Jev System One は `systemone create --backend lm-studio` で question ID 対応 JSON を送信します。

vLLM `pooling create` は model の pooling task を `/pooling` へ送り、任意の入れ子構造を持つ `data` を保ちます。`classify create` は `/classify` へ input を送り、各結果の index、label、probability vector、class 数を検証します。pooling/classification model と task の組み合わせは vLLM の版と model config に依存します。

#### Stable Diffusion (`stable-diffusion-webui`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--stable-diffusion-webui-host` | `localhost` | Stable Diffusion WebUI の接続先 host。`generate --backend stable-diffusion-webui` の txt2img/img2img request と `stable-diffusion-api` の HTTP/WebSocket operation に使う。port は別 option `--stable-diffusion-webui-port` で設定する。 |
| `--stable-diffusion-webui-port` | `7860` | Stable Diffusion WebUI の接続先 port/service name。`generate --backend stable-diffusion-webui` と `stable-diffusion-api` の接続に使い、string のまま HTTP/TCP transport に渡す。CLI 側では数値形式・1〜65535の範囲を検証せず、接続時に transport/resolver が解決する。 |
| `--stable-diffusion-api-options` | `""` | `stable-diffusion-api` の JSON input を指定する。許可 action と型は consumer ごとに異なる。汎用 `request/stream` は JSON object/array body を受け、`--stable-diffusion-api-body-file` とは排他。`progress` は `skip_current_image` query 用 object、`internal-progress` は JSON object body。`gradio` / `gradio-call` は component 入力順 JSON array、`gradio-info` は optional `serialize` boolean、`gradio-reset` は `session_hash` と非負 `fn_index` の object。画像/interrogate、settings、embedding/hypernetwork 作成・学習 action は action 別 object schema を検証する。固定 route action と WebSocket では受け付けない。全 action の schema/registration は [CLI option inventory](CLI_OPTION_INVENTORY.md#stable-diffusion-webui-api-option-consumer-map) を参照。 |
| `--stable-diffusion-api-method` | `GET` | `stable-diffusion-api request\|stream` 専用の HTTP method。大文字で GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS のいずれかを完全一致で指定する。小文字や TRACE など未許可 method は CLI/INI で拒否する。WebSocket は GET 固定で、この option は受け付けない。typed action も endpoint 固有 method を使う。 |
| `--stable-diffusion-api-path` | `/openapi.json` | `stable-diffusion-api request\|stream\|websocket` 用の absolute local path。`/` で始まり、authority (`//`)、fragment、backslash、traversal segment、空白、制御文字を含められない。query は許可する。percent decode 後にも traversal と authority を検査する。Gradio `/file=` payload path 内の encoded separator は許可する。 |
| `--stable-diffusion-api-body-file` | `""` | `stable-diffusion-api request\|stream` 専用の任意 raw/binary body file。空 default は file body なしを表し、指定時は path macro を展開してから相対 path を設定 base path 基準で解決し、binary mode で全 byte を読み込む。`--stable-diffusion-api-options` と併用できず、`websocket` と typed action では登録されない。Content-Type は別 option `--stable-diffusion-api-content-type` で指定する。 |
| `--stable-diffusion-api-content-type` | `""` | `stable-diffusion-api request\|stream` 専用の Content-Type override。空 default は明示 header なしを表し、非空値は request field にそのまま設定する。CR、LF、NUL を含む全 control character (U+0000–001F, U+007F) は request 構築時に拒否する。media-type syntax や multipart boundary は解析・補完せず、caller が正しい値を指定する。 |
| `--stable-diffusion-api-show-response-headers` | `false` | `stable-diffusion-api request` 専用。HTTP status が成功した場合だけ、response header pair を `name: value` 形式で各1行 stderr へ出し、body は stdout に出す。HTTP error status では success check が先に例外となるため headers は表示しない。header は filter/redact されず、`Set-Cookie` 等の認証情報を含み得るので必要な場合だけ指定する。 |
| `--stable-diffusion-api-websocket-send` | `[]` | `stable-diffusion-api websocket` 専用の JSON object text frame。複数回または複数値を指定でき、JSON escape を unescape せず raw JSON text のまま保持する。各値は transport を起動する前に object として parse し、array/scalar/不正 JSON は送信前に拒否する。text frame は binary-file frame より先に送る。 |
| `--stable-diffusion-api-websocket-send-binary-file` | `[]` | `stable-diffusion-api websocket` 専用の raw binary frame file path。複数値を指定でき、各 path macro を展開してから相対 path を設定 base path 基準で解決し、全 file を binary mode で読み取る。読み取った binary frame は全 JSON text frame の後に入力順で送る。全 file の read と text JSON validation を transport 起動前に済ませる。 |
| `--stable-diffusion-api-websocket-receive-count` | `0` | `stable-diffusion-api websocket` 専用の最大受信 message 数。1〜`INT_MAX` の正整数が必要。peer が上限前に WebSocket を close した場合は残りを待たず正常終了する。指定値まで受信したら client が connection を close する。 |
| `--stable-diffusion-api-gradio-function-index` | `-1` | `stable-diffusion-api gradio` 専用の `/config` `dependencies` array index。`-1` は未指定 sentinel、それ以外は0以上の signed int に限る。API 名 selector とちょうど一方だけ指定し、index を使う場合は server dependency の範囲内にあり、`backend_fn: true` で API exposure を明示的に無効化していないことを runtime が確認する。server configuration が変われば index の指す関数も変わる。 |
| `--stable-diffusion-api-gradio-api-name` | `""` | `gradio` / `gradio-call` 専用の必須 selector。legacy `gradio` は文字列を `/config` dependency の `api_name` と完全一致で検索し、複数一致・未一致は失敗する。legacy 名は `/predict` のような leading `/` を含められる。modern `gradio-call` は空でない unprefixed name を要求し、`/call/{api_name}` route に path-safe encoding を施して使う。`gradio` では function index と排他、`gradio-call` では function index を使えない。 |
| `--stable-diffusion-api-gradio-files` | `""` | `gradio` / `gradio-call` 専用の optional JSON object。key は Gradio input data index、value は local path string または非空 path string array。path macro を展開し、relative path は設定 base path 基準で解決する。legacy `gradio` は `/config` dependency input と component serializer を照合し、file/upload は `/upload` multipart、image/video/JSON は component 形式へ serialize、Gallery は `captions.json` directory を読む。single-file-only serializer に path array は使えない。modern `gradio-call` は local path を `/gradio_api/upload` へ multipart upload し、server path に置換して `data` array に渡す。既存 URL file value は local upload 対象にしない。input index bounds、path/string 型、空値、serializer が受け付けない複数 path は runtime で拒否する。 |
| `--stable-diffusion-api-gradio-output-dir` | `""` | `gradio` / `gradio-call` 専用の optional local output directory prefix。空なら出力 file を取得・decode せず response data を保持する。非空なら path macro を展開し、relative path は `--path-base` 基準で解決して binary file を書き、response JSON/SSE completion data の file 値を相対保存 path に置き換える。default filename は `gradio-output-{index}.{extension}` で、同じ directory への再実行は同名 file を上書きする。legacy `gradio` は image/file/video/gallery/標準 JSON serializer に従い、Gallery は画像と `captions.json` を持つ directory にする。server-side file は設定 host の `/file=` route、streaming FileData は `/stream/{session_hash}/{run}/{component_id}` から取得する。modern `gradio-call` は standard `gradio.FileData` の file URL route を設定 host に対して取得し、URL origin は使わない。 |
| `--stable-diffusion-api-gradio-session-hash` | `""` | `gradio` / `gradio-call` 専用の optional session ID。非空値は ASCII letter/digit/hyphen/underscore のみを許可し、長さは Hermit 側で制限しない。legacy `gradio` は指定値を payload と queue messages に使い、省略時は呼び出しごとに `std::random_device` を使って32桁の lowercase hex ID を生成する。modern `gradio-call` は指定時に request JSON の `session_hash` として送り、省略時は field を送らない。`gradio-reset` には適用せず、reset body 内で別途 hash を指定する。 |
| `--stable-diffusion-api-gradio-path-prefix` | — | `gradio`, `gradio-call`, `gradio-info`, `gradio-queue-status`, `gradio-startup-events`, `gradio-reset` の route に付ける任意の mount prefix。空または `/` は prefix なし。設定値は `/` 始まりの local absolute path とし、`//`、query/fragment、backslash、ASCII whitespace/control を拒否する。末尾 slash は除去する。 |
| `--stable-diffusion-webui-generation-options` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img request に merge する任意の JSON object。空なら追加 field はない。request 構築時に JSON parse し、object 以外は拒否する。標準 fields、mode-specific fields、ADetailer・generic script・Refiner fields の後に top-level update するため同名 key は置換され、nested object は deep merge しない。必須 field を含む既存 field も上書きできる。独自 field の処理は WebUI の extension/fork に依存する。標準 AUTOMATIC1111 API は処理 constructor fields と明示 API fields から request model を作るため、Hermit が送信しただけでは未知 field の作用を保証しない ([API model construction](https://github.com/AUTOMATIC1111/stable-diffusion-webui/blob/master/modules/api/models.py), [generation request handling](https://github.com/AUTOMATIC1111/stable-diffusion-webui/blob/master/modules/api/api.py))。 |
| `--stable-diffusion-webui-prompt-file` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 prompt file。inline prompt が空の場合だけ読み込む。option default は `prompt` で text reader が `.txt` を補う。path macro 展開後、relative path は `--path-base` に相当する config base path から解決し、読み込んだ text の macro を展開する。 |
| `--stable-diffusion-webui-negative-prompt-file` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 negative prompt file。inline negative prompt が空の場合だけ読み込む。option default は `negative_prompt` で text reader が `.txt` を補う。path macro 展開後、relative path は `--path-base` に相当する config base path から解決し、読み込んだ text の macro を展開する。 |
| `--stable-diffusion-webui-output-file` | — | `generate --backend stable-diffusion-webui` で返された `images[0]` の base64 image を decode して保存する binary destination。既定は `{{datetime}}.png`。path macro を展開し、relative path は `--path-base` 相当の config base path 基準で解決する。binary write のため拡張子は補完せず、親 directory を作成し、既存 file は truncate/overwrite する。複数 response image のうち先頭のみ保存する。 |
| `--stable-diffusion-webui-prompt` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 inline prompt。既定は空で、empty は prompt file に fallback する。CLI/INI 値の backslash escape を展開した後、生成処理で `{{...}}` macro を展開し、request `prompt` field に設定する。 |
| `--stable-diffusion-webui-negative-prompt` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 inline negative prompt。既定は空で、empty は negative prompt file に fallback する。CLI/INI 値の backslash escape を展開した後、生成処理で `{{...}}` macro を展開し、request `negative_prompt` field に設定する。 |
| `--stable-diffusion-webui-styles` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 style 名。option を繰り返し指定すると同じ順序の文字列 array として `styles` request field に送る。既定は空 array で、style 名の存在確認・重複除去はせず WebUI に委ねる。 |
| `--stable-diffusion-webui-subseed` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 variation seed。整数で、既定 `-1` も省略せず request の `subseed` field に送る。`-1` は WebUI にランダムな variation seed を選ばせる。 |
| `--stable-diffusion-webui-subseed-strength` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 variation strength。`double` で、既定 `0` も省略せず `subseed_strength` field に送る。AUTOMATIC1111 UI slider は0〜1だが、Hermit は値域・有限性を追加検証せず値を渡す。 |
| `--stable-diffusion-webui-seed-resize-from-height` | `-1` | txt2img/img2img 共通の sampling noise source height を pixel 単位の整数で指定する。img2img 専用の `--stable-diffusion-webui-img2img-seed-resize-from-height` が `-1` の場合は共通値を使い、他の値なら上書きする。AUTOMATIC1111 は有効な height/width が両方正数の場合だけ noise を指定 latent size（各寸法 `// 8`）で生成して中央 crop/pad し、main seed noise に適用する。variation seed blending 時は subseed noise にも適用する。Hermit は値域・step・寸法 pair を検証しない。 |
| `--stable-diffusion-webui-seed-resize-from-width` | `-1` | txt2img/img2img 共通の sampling noise source width を pixel 単位の整数で指定する。img2img 専用の `--stable-diffusion-webui-img2img-seed-resize-from-width` が `-1` の場合は共通値を使い、他の値なら上書きする。AUTOMATIC1111 は height/width が両方正数の場合だけ resize し、各寸法を8で整数除算して latent size に変換する。Hermit は値域・step・寸法 pair を検証しない。 |
| `--stable-diffusion-webui-sampler-name` | — | `generate --backend stable-diffusion-webui` の sampler selector。既定 `Euler a` は name が未指定の場合に request の `sampler_name` へ送る。sampler-index を明示した場合は既定 name を省き、2つの selector を同時に明示すると拒否する。 |
| `--stable-diffusion-webui-scheduler` | — | txt2img/img2img 共通で scheduler 名を request の `scheduler` field に送る。既定 `Automatic` も送られ、WebUI は選択した sampler の既定 scheduler を使う。Hermit は名前の妥当性確認や sampler 別 scheduler の推測を行わない。 |
| `--stable-diffusion-webui-batch-size` | — | txt2img/img2img 共通の1 batch あたり生成画像数を整数で指定し、`batch_size` request field に送る。既定は `1`、0以下は CLI/INI で拒否し、正数の上限は設けない。WebUI UI slider は1〜8だが、dynamic API model は整数型で上限を検証しない。`--stable-diffusion-webui-iteration-count` が指定する batch 反復回数とは別で、生成数は両方の値に依存する。API response には複数画像が含まれ得るが、Hermit は現行契約どおり `images[0]` だけを `--stable-diffusion-webui-output-file` に保存する。 |
| `--stable-diffusion-webui-iteration-count` | — | txt2img/img2img 共通の batch 反復回数を整数で指定し、request の `n_iter` field に送る。既定は `1`。`batch-size` は各 batch 内の画像数を表すため別の設定であり、総画像数は両方の値に依存する。Hermit は正数・上限を検証せず、server に委ねる。 |
| `--stable-diffusion-webui-steps` | — | txt2img/img2img 共通の sampling step 数を整数で指定し、request の `steps` field に送る。既定は `30`。1画像あたりの denoising step を表し、batch-size や iteration-count とは別の設定。Hermit は正数・上限を検証せず、server に委ねる。 |
| `--stable-diffusion-webui-width` | — | txt2img/img2img 共通の画像幅を pixel 単位の整数で指定し、request の `width` field に送る。既定は `1024`。Hermit は正数・server 固有の倍数条件・上限を検証せず、server に委ねる。 |
| `--stable-diffusion-webui-height` | — | txt2img/img2img 共通の画像高さを pixel 単位の整数で指定し、request の `height` field に送る。既定は `1024`。Hermit は正数・server 固有の倍数条件・上限を検証せず、server に委ねる。 |
| `--stable-diffusion-webui-restore-faces` | — | txt2img/img2img 共通の face restoration flag。指定すると request の `restore_faces` を `true` にする。既定 `false` も request に送る。復元処理の有効性・実装は WebUI 側に委ねる。 |
| `--stable-diffusion-webui-tiling` | — | txt2img/img2img 共通の tileable image generation flag。指定すると request の `tiling` を `true` にし、画像を継ぎ目なく反復可能にする処理を WebUI に要求する。既定 `false` も request に送る。|
| `--stable-diffusion-webui-eta` | — | sampler の eta/noise multiplier を浮動小数点で指定し、共通 request の `eta` field に送る。既定 `0` も送信する。効果は sampler に依存し、AUTOMATIC1111 は DDIM と k-diffusion sampler 用の別 eta 設定を案内する。WebUI UI の値域0〜1は Hermit では検証せず server に委ねる。 |
| `--stable-diffusion-webui-denoising-strength` | — | 浮動小数点の denoising strength を共通 request field `denoising_strength` に送る。既定は `0.75`。img2img では入力画像に対する denoise 量、txt2img では `--stable-diffusion-webui-enable-high-resolution` を指定した場合の second-pass strength として使われる。high-resolution 無効の txt2img では通常の生成効果がない。AUTOMATIC1111 UI の範囲は0〜1だが、Hermit は範囲検証をせず server に委ねる。 |
| `--stable-diffusion-webui-negative-guidance-minimum-sigma` | — | 浮動小数点の最小 sigma 閾値を共通 request field `s_min_uncond` に送る（既定 `0`）。AUTOMATIC1111 の sampler が負の guidance を省略し始める sigma を指定する。効果は対応 sampler に依存し、Hermit は範囲を検証しない。 |
| `--stable-diffusion-webui-sigma-churn` | — | 浮動小数点の stochasticity 量を common request field `s_churn` に送る（既定 `0`）。AUTOMATIC1111 の現行説明では Euler、Heun、DPM2 sampler のみで作用し、UI 値域は0〜100だが Hermit は検証しない。 |
| `--stable-diffusion-webui-sigma-maximum` | — | 浮動小数点の stochasticity を適用する sigma の上限を common request field `s_tmax` に送る（既定 `0` は無限大として扱う）。AUTOMATIC1111 では Euler、Heun、DPM2 sampler のみで作用し、UI 値域は0〜999だが Hermit は検証しない。 |
| `--stable-diffusion-webui-sigma-minimum` | — | 浮動小数点の stochasticity 開始 sigma を common request field `s_tmin` に送る（既定 `0`）。AUTOMATIC1111 では Euler、Heun、DPM2 sampler のみで作用し、UI 値域は0〜10だが Hermit は検証しない。 |
| `--stable-diffusion-webui-sigma-noise` | — | 浮動小数点の追加 noise multiplier を共通 request field `s_noise` に送る（既定 `1`）。AUTOMATIC1111 は sampling 中の detail loss を補う追加 noise と説明する。UI 値域は0〜1.1だが Hermit は検証せず、実際の作用は sampler に依存する。 |
| `--stable-diffusion-webui-override-settings` | — | Stable Diffusion WebUI generation API の `override_settings` に渡す JSON object。設定名と値は WebUI の API が解釈し、1回の generation request に適用する。Hermit は JSON object であることを検証するが、key・value の設定固有の型や対応可否は検証しない。未指定時は空の object ではなく nullable field を送る。 |
| `--stable-diffusion-webui-override-settings-restore-afterwards` | — | `override_settings` で変更した WebUI 設定を generation 後に復元するか boolean で指定する。既定 `true`。`false` の場合は request 後も WebUI process 内に変更を残す。 |
| `--stable-diffusion-webui-refiner-checkpoint` | — | WebUI が認識する refiner checkpoint 名を指定する。既定の空文字列は refiner を無効にする。非空の場合は `alwayson_scripts.Refiner.args` を有効化して checkpoint 名と switch fraction を渡す。checkpoint の解決と互換性確認は server が行い、一致しない名前は generation error になる。 |
| `--stable-diffusion-webui-refiner-switch-fraction` | — | Refiner script の切り替え閾値を浮動小数点で指定する（既定 `0.8`）。checkpoint が選択されている場合だけ作用し、`1` は切り替えなしを表す。AUTOMATIC1111 UI の範囲は0.01〜1.0だが Hermit は範囲検証をせず、step ratio と model-timestep ratio のどちらで解釈するかは WebUI の `refiner_switch_by_sample_steps` 設定に従う。 |
| `--stable-diffusion-webui-disable-extra-networks` | — | true の場合、generation 時に解析済み prompt の extra network を activate する処理を skip する。既定 `false` は通常どおり activation する。prompt parse、sampling、他の script callback は無効化しない。 |
| `--stable-diffusion-webui-force-task-id` | — | 任意の task ID を txt2img/img2img request body の `force_task_id` に指定する。既定の空文字列では上流がそれぞれ `txt2img` / `img2img` 用 ID を生成する ([AUTOMATIC1111 API implementation](https://github.com/AUTOMATIC1111/stable-diffusion-webui/blob/master/modules/api/api.py))。 |
| `--stable-diffusion-webui-sampler-index` | — | 任意の sampler index を request の `sampler_index` に送る。明示時は既定 sampler-name を省略する。sampler-name と同時指定すると拒否する。AUTOMATIC1111 は `sampler_name or sampler_index` を使う。 |
| `--stable-diffusion-webui-script-name` | — | WebUI の selectable script 名を txt2img/img2img request body の `script_name` に指定する。既定の空文字列は script を選択しない。選択可能な名前は mode・導入済み script に依存し、未知の名前は WebUI が request error にする。引数は `--stable-diffusion-webui-script-args` で渡す。ABG Remover 専用 option とは併用できない。 |
| `--stable-diffusion-webui-script-args` | — | 選択した WebUI script 用の positional arguments を JSON として txt2img/img2img request body の `script_args` に指定する。AUTOMATIC1111 API は array を要求し、`script-name` がない場合は selectable script に適用しない。Hermit は現在 JSON shape を事前検証しない。ABG Remover 専用 option とは併用できない。 |
| `--stable-diffusion-webui-send-images` | — | 既定 `true`。txt2img/img2img API の `send_images` に送り、false は返却画像を必要とする Hermit の契約に合わないため request 前に拒否する (UDEC-018)。 |
| `--stable-diffusion-webui-save-images` | — | 既定 `false`。txt2img/img2img API の `save_images` に送り、AUTOMATIC1111 はその否定値で `do_not_save_samples` と `do_not_save_grid` を上書きする。true は WebUI 側の生成 sample/grid 保存を有効にし、false は無効にする。これは response の先頭画像を `--stable-diffusion-webui-output-file` へ保存する Hermit 側の動作とは別である。 |
| `--stable-diffusion-webui-adetailer-enable` | — | 既定 `false`。true の場合に `alwayson_scripts.ADetailer.args` を `[true, false, {"ad_model": ...}]` として txt2img/img2img request に追加する。第2引数 `skip_img2img` は false なので img2img でも skip しない。model の既定値は `face_yolov8n.pt`。空の `ad_prompt` / `ad_negative_prompt` は送らず、extension に通常 generation prompt を使わせる。WebUI 側に互換性のある ADetailer extension と detector model が必要で、Hermit は導入・model availability を検査しない。Refiner の always-on script 設定とは同じ object に併存するが、最後に適用する `--stable-diffusion-webui-generation-options` は `alwayson_scripts` を置換できる。 |
| `--stable-diffusion-webui-adetailer-model` | — | 既定は `face_yolov8n.pt`。`--stable-diffusion-webui-adetailer-enable` が true の場合に限り、値を変更せず `alwayson_scripts.ADetailer.args[2].ad_model` へ渡す。enable=false では無視する。値の形式・detector model の導入確認はせず、WebUI 側 extension が解決する。 |
| `--stable-diffusion-webui-adetailer-prompt` | — | 既定は空文字列。空なら `ad_prompt` を request から省き、ADetailer extension に通常の generation prompt を使わせる。非空時は値を macro 展開せず `alwayson_scripts.ADetailer.args[2].ad_prompt` へ渡す。ADetailer が無効なら値は request に使われない。 |
| `--stable-diffusion-webui-adetailer-negative-prompt` | — | 既定は空文字列。空なら `ad_negative_prompt` を request から省き、ADetailer extension に通常の generation negative prompt を使わせる。非空時は値を macro 展開せず `alwayson_scripts.ADetailer.args[2].ad_negative_prompt` へ渡す。ADetailer が無効なら値は request に使われない。 |
| `--stable-diffusion-webui-infotext` | — | 既定は空文字列。txt2img/img2img API の `infotext` に文字列を送り、AUTOMATIC1111 が generation parameter text として解析して、request で明示されていない field や script parameter を補う。Hermit は多くの common field を既定値も含めて request に明示するため、それらは infotext で上書きされない。これは生成画像の出力 metadata ではなく server-side request population 用の入力である。 |
| `--stable-diffusion-webui-mode` | — | 既定 `txt2img`。大文字小文字を区別し、`txt2img` または `img2img` のみ受け付けて request builder/target を選択する。選択していない mode 専用 option を CLI または INI で明示した場合は parse error とする。共通 option から mode は推定しない。 |
| `--stable-diffusion-webui-txt2img-target` | — | 既定 `/sdapi/v1/txt2img`。設定済み host/port に対する txt2img POST の HTTP request target（path/query）を変更する。値は transport に渡し、Hermit は endpoint 形式や WebUI での有効性を事前検証しない。txt2img mode 専用で、img2img 時に明示すると parse error とする。 |
| `--stable-diffusion-webui-enable-high-resolution` | — | 既定 `false`、txt2img 専用。true で AUTOMATIC1111 Highres. fix を有効にし、初回 image を upscale した後の second sampling pass を行う。関連する `hr_*` field は flag の状態にかかわらず request に含まれるが、false 時には WebUI は high-resolution pass を行わない。upscaler 名や model 互換性は Hermit では検証しない。img2img mode で明示すると parse error。 |
| `--stable-diffusion-webui-high-resolution-scale` | `2.0` | txt2img request の `hr_scale` に常時送る。Highres. fix が有効で resize width/height が両方0なら、AUTOMATIC1111 は base width/height にこの倍率を掛けて target dimensions を計算する。Hermit は upstream API default の2.0を採用し、明示値は有限の正数に限定する ([UDEC-021](USER_DECISIONS.md))。 |
| `--stable-diffusion-webui-high-resolution-upscaler` | なし | 未指定時は省略し、server の選択を維持する。明示名だけ送信する ([UDEC-022](USER_DECISIONS.md))。 |
| `--stable-diffusion-webui-high-resolution-second-pass-steps` | `0` | txt2img request に `hr_second_pass_steps` として常時送る。Highres. fix が無効なら effect はない。有効時の `0` は first-pass の `steps` と同数を second pass に使い、正数はその値を使う。Hermit は CLI/INI の負値を拒否する。API field は整数で、WebUI UI の slider 範囲は0〜150だが、この UI 専用上限は強制しない。 |
| `--stable-diffusion-webui-high-resolution-resize-width` | `0` | txt2img request に `hr_resize_x` として常時送る。width/height とも0なら `hr_scale` を使う。width のみ正数なら first-pass aspect ratio から height を決め、両方が正数なら指定 box に fit して exact dimensions へ truncate/crop する。Hermit は負値を拒否するが、API processing field が unconstrained integer のため UI 範囲0〜2048・step 8は強制しない。 |
| `--stable-diffusion-webui-high-resolution-resize-height` | `0` | txt2img request に `hr_resize_y` として常時送る。width/height とも0なら `hr_scale` を使う。height のみ正数なら first-pass aspect ratio から width を決め、両方が正数なら指定 box に fit して exact dimensions へ truncate/crop する。Hermit は負値を拒否するが、API processing field が unconstrained integer のため UI 範囲0〜2048・step 8は強制しない。 |
| `--stable-diffusion-webui-img2img-target` | `/sdapi/v1/img2img` | img2img の POST route path を指定する。request body の `target` field には含めず、img2img mode 専用。 |
| `--stable-diffusion-webui-initial-images` | — | img2img mode 専用。入力画像の local path を1つ以上指定し、順番を保って読み込み Base64 化し、`init_images` array に送る。空なら request 前にエラーとする。relative path は `--path-base` 基準。 |
| `--stable-diffusion-webui-img2img-seed-resize-from-height` | `-1` | img2img mode 専用の sampling noise source height を指定する。`-1` は共通オプション `--stable-diffusion-webui-seed-resize-from-height` を継承し、他の値は height のみ上書きする。effective width も正数の場合にだけ resize が働く。 |
| `--stable-diffusion-webui-img2img-seed-resize-from-width` | — | img2img mode 専用の元画像幅。`-1` の場合は共通オプション `--stable-diffusion-webui-seed-resize-from-width` の値を使う。 |
| `--stable-diffusion-webui-resize-mode` | `0` | img2img mode 専用。`0` は指定寸法へ直接 resize、`1` は aspect ratio を保って target を満たしてから中央 crop、`2` は aspect ratio を保って target 内に収めて余白を埋める、`3` は画像を pixel resize せず VAE latent を target 寸法へ補間する。AUTOMATIC1111 UI の選択肢は0〜3。Hermit は整数値を検証せず、上流では0/1/3以外は mode 2 の fill branch として扱われる。 |
| `--stable-diffusion-webui-image-guidance-scale` | なし | img2img mode の `image_cfg_scale` を明示指定する。未指定時は field を省略し、AUTOMATIC1111 API default の `None` を維持する。明示値は finite double のみ受理し、範囲は server に委ねる。 |
| `--stable-diffusion-webui-mask` | `""` | img2img 専用。`--path-base` を基準に local file を読み、binary bytes を Base64 化して JSON `mask` に設定する。空 default は request から `mask` field を省略し、API default `None` に委ねる。明示時は API が値を画像として decode し、mask conditioning に使う。Hermit は file の存在・読込以外に画像 format、mask 寸法、色・channel を検証しない。loopback は明示値の Base64 転送を確認するが、実 server での mask 効果は未検証。
| `--stable-diffusion-webui-mask-blur-x` | なし | img2img mask の horizontal Gaussian blur sigma (`mask_blur_x`) を明示指定する。未指定時は field を省略する。 |
| `--stable-diffusion-webui-mask-blur-y` | なし | img2img mask の vertical Gaussian blur sigma (`mask_blur_y`) を明示指定する。未指定時は field を省略する。 |
| `--stable-diffusion-webui-mask-blur` | なし | img2img request に scalar `mask_blur` を明示指定する。axis blur option と同時指定した場合は request 前に拒否する。axis 値と競合しないよう未指定時は field を省略する。 |
| `--stable-diffusion-webui-mask-round` | `true` | `mask_round` boolean を img2img request に送る。AUTOMATIC1111 processing が消費し、true は非不透明 RGBA mask alpha を `>128` で二値化し、false は grayscale alpha を保持する。API default もtrue。loopback は値の転送を確認するが処理画像までは検証しない。 |
| `--stable-diffusion-webui-inpainting-fill` | `0` | integer の `inpainting_fill` を img2img request に送る。現行 AUTOMATIC1111 processing/API field は0〜3を消費し、0=`fill`、1=`original`、2=`latent noise`、3=`latent nothing`。API/processing default 0 に準拠する。UI default `original` (1) とは異なる。 |
| `--stable-diffusion-webui-inpaint-full-resolution` | `true` | `inpaint_full_res` boolean を img2img request に送る。true は mask bounding region を padding 付きで crop して target dimensions に resize し、生成後に元画像へ貼り戻す。API default true に準拠する。UI default `Whole picture` (false) とは異なる。 |
| `--stable-diffusion-webui-inpaint-full-resolution-padding` | `0` | integer の `inpaint_full_res_padding` を img2img request に送る。full-resolution inpainting が有効な場合に mask bounding box を各辺へこの pixel 数だけ広げてから crop する。API/processing default 0 に準拠する。UI の slider range/step/default は API contract に適用しない。 |
| `--stable-diffusion-webui-inpainting-mask-invert` | `0` | integer の `inpainting_mask_invert` を img2img request に送る。0 は mask をそのまま使う「Inpaint masked」、非0は grayscale mask を反転する「Inpaint not masked」。API と UI の既定はともに0。Hermit は0/1に限定せず、非0を受け付ける。 |
| `--stable-diffusion-webui-initial-noise-multiplier` | なし | img2img request の `initial_noise_multiplier` を finite double で明示指定する。未指定時は field を省略し、server 設定を継承する。 |
| `--stable-diffusion-webui-abg-remover-enable` | — | 既定は `false`。有効時は txt2img/img2img request の `script_name` を `abg remover`、`script_args` を `[false, false, false, "#000000", false]` に固定して送る。WebUI 側に互換性のある ABG Remover extension が導入・有効化されている必要があり、Hermit はその有無や extension の引数構成を検出しない。`--stable-diffusion-webui-script-name` / `--stable-diffusion-webui-script-args` とは併用できない。 |

txt2img 専用 option は txt2img target と high-resolution pass 群、img2img 専用 option は img2img target・input image・seed resize・mask/inpainting 群である。反対 mode の option は CLI および INI の parse 時に拒否する。共通 generation fields と `--stable-diffusion-webui-generation-options` は両 mode で利用できる。

#### Style-Bert-VITS2 (`style-bert-vits2`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--style-bert-vits2-host` | — | 音声生成 API の host を指定する。既定値は `localhost`。`generate --backend style-bert-vits2` 専用。 |
| `--style-bert-vits2-port` | — | 音声生成 API の port を指定する。既定値は `5001`。`generate --backend style-bert-vits2` 専用。 |
| `--style-bert-vits2-target` | — | 音声生成 API の route target を指定する。既定値は `/voice`。custom path に query parameters を含められ、同じ key は生成時の voice parameters で置き換える。`generate --backend style-bert-vits2` 専用。 |
| `--style-bert-vits2-audio-target` | — | server-side WAV 取得 route を指定する。既定値は `/tools/get_audio`。custom path に query parameters を含められ、`path` は要求する音声 path に設定される。`generate --backend style-bert-vits2` 専用。 |
| `--style-bert-vits2-audio-path` | — | 空でなければ音声合成を行わず、値を `path` query として server-side WAV を取得する。値は接続先 server 上の path であり、Hermit のローカル file input には使わない。取得後の WAV は `--style-bert-vits2-output-file` へ保存する。空の場合は通常の音声合成を行う。 |
| `--style-bert-vits2-text-file` | `text` | 直接入力 `--style-bert-vits2-text` が空の場合に読み込む text file を指定する。拡張子がなければ `.txt` を補い、相対 path は `--path-base` を基準にする。 |
| `--style-bert-vits2-output-file` | `{{datetime}}.wav` | `generate --backend style-bert-vits2` と `editor synthesis\|multi-synthesis` の WAV 保存先を指定する。動的 `datetime` macro を展開した後に相対 path を `--path-base` へ解決し、binary write のため拡張子補完はしない。親 directory は自動作成する。response の `audio/wav` content type と RIFF/WAVE-compatible body を検証してから保存する。 |
| `--style-bert-vits2-editor-word-id` | — | `editor dictionary-update\|dictionary-delete` の対象 word ID を指定する。送信前に36文字の小文字 UUID 形式を検証し、他の Editor action では受け付けない。 |
| `--style-bert-vits2-text` | `""` | 直接 text を指定する。非空なら `--style-bert-vits2-text-file` より優先し、空の場合は file input を使う。選択した text に macro を展開して `/voice` の URL-encoded `text` query として送る。 |
| `--style-bert-vits2-encoding` | `""` | 空なら省略する。指定時は encoding 名を `/voice` query に送り、上流は通常の URL query decode 後の `text` に `unquote(text, encoding=...)` を追加適用する。percent-encoded text を別 encoding として復号する用途であり、encoding 名は server 側の Python codec registry で解決される。 |
| `--style-bert-vits2-model-name` | — | バックエンド設定の「model name」に対応する値を指定する。 |
| `--style-bert-vits2-model-id` | — | バックエンド設定の「model id」に対応する値を指定する。 |
| `--style-bert-vits2-speaker-name` | — | バックエンド設定の「speaker name」に対応する値を指定する。 |
| `--style-bert-vits2-speaker-id` | — | バックエンド設定の「speaker id」に対応する値を指定する。 |
| `--style-bert-vits2-stochastic-duration-predictor-ratio` | `0.2` | `/voice` の `sdp_ratio` query。0はDuration Predictorのみ、1はStochastic Duration Predictorのみを使い、値を上げるほどテンポの変動が大きくなる。FastAPI query に範囲制約はなく、Hermit は clamp しない。 |
| `--style-bert-vits2-noise` | `0.6` | `/voice` の `noise` query。Duration Predictor に与えるノイズで、値を上げるほどランダム性が高まる。FastAPI query に範囲制約はなく、Hermit は clamp しない。 |
| `--style-bert-vits2-stochastic-duration-predictor-noise-scale` | `0.8` | `/voice` の `noisew` query。Stochastic Duration Predictor に与えるノイズで、値を上げるほど発音間隔の変動が大きくなりやすい。FastAPI query に範囲制約はなく、Hermit は clamp しない。 |
| `--style-bert-vits2-length` | `1` | `/voice` の `length` query として送信し、上流推論の `length_scale` として合成時間を調整する。API に数値範囲の制約はなく、Hermit は clamp しない。 |
| `--style-bert-vits2-language` | `""` | 非空の場合だけ `/voice` の `language` query として送信する。CLI/INI は上流 `Languages` enum の `JP` / `EN` / `ZH` のみ受け付け、他の値を request 前に拒否する。省略時は query を省き、上流 server の `config.yml` 設定言語を使う。選択 model の対応言語に従う。 |
| `--style-bert-vits2-auto-split` | `true` | `/voice` の `auto_split` query として分割動作を指定する。既定 true は改行単位（空行を除く）に分けて推論し、分割間へ `--style-bert-vits2-split-interval` 秒の無音を挿入する。false は全文を1回の推論に渡す。 |
| `--style-bert-vits2-split-interval` | `0.5` | `/voice` の `split_interval` query として秒数を送信する。CLI/INI は有限の0以上を受け付け、0は無音を挿入しない。上流 API schema は数値 range を制約しないため、Hermitにも上限を設けない。`auto-split=false` の場合は上流で使用しないが値は送信される。上流実装は分割間へ `int(44100 * interval)` 個の zero sample を足すため、出力 sample rate が44.1 kHz でないモデルでは実時間と指定秒数が一致しない可能性がある。 |
| `--style-bert-vits2-assist-text` | `""` | 空でない場合に `/voice` の `assist_text` query として送信し、BERT特徴量生成の補助テキストにする。上流はその文章に似た声音・感情へ寄せる一方、抑揚やテンポを犠牲にする傾向を説明している。通常の `--style-bert-vits2-text` と異なりfile fallback・macro展開は行わず、URL query encoding のみ行う。 |
| `--style-bert-vits2-assist-text-weight` | `1` | assist text が空でない場合に `assist_text_weight` query として送信する。主テキストと補助テキストのBERT特徴を `(1-weight)` / `weight` で線形混合する係数。上流GUIのsliderは0..1/0.1刻みだが、HTTP APIは範囲制約のないfloatとして受け、CLI/INIもその値域を保持する。 |
| `--style-bert-vits2-style` | `""` | 非空の場合に `/voice` の `style` query として送信する。省略時は上流 API の既定 `Neutral` を使う。値は選択モデルの `style2id` に存在する必要がある。参照音声指定時も上流 API は style 名を検証する。 |
| `--style-bert-vits2-style-weight` | `1` | style または参照音声から得る style vector の重みとして `/voice` の `style_weight` query に送信する。上流は `mean + (vector - mean) * weight` で適用し、0 は mean、1 は元 vector、1超は mean からの外挿となる。API に範囲制約はなく、Hermit は clamp しない。style または参照音声のいずれかを指定した場合に送信する。 |
| `--style-bert-vits2-reference-audio-path` | `""` | 非空の場合に `/voice` の `reference_audio_path` query として送信する値は接続先サーバー上の読み込み可能な音声 file path。音声 file 自体を upload せず、`--path-base` によるローカル path 解決も行わない。上流は `pyannote.audio` と speaker embedding model を使って音声から style vector を推論する。handler は参照音声指定中も style 名を検証する。 |

#### ComfyUI (`comfyui`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--comfyui-host` | `localhost` | ComfyUI generation と `comfyui` command の接続 host を指定する。値の先頭に付けた lowercase `http://` / `https://` scheme は transport を選択し、HTTPS は secure HTTP、WebSocket では WSS に対応する。port は host から解析せず `--comfyui-port` で別に指定する。scheme による port 推定はなく、既定値は HTTPS を含む全 scheme で `8188`。 |
| `--comfyui-port` | `8188` | ComfyUI generation と `comfyui` command の HTTP/HTTPS/WebSocket 接続 port を指定する。CLI/INI とも ASCII 数字のみの1〜65535を受け付ける。 |
| `--comfyui-prompt-target` | `/prompt` | `generate --backend comfyui` 専用。workflow の POST submission route を指定し、後続の history / output routes は変更しない。先頭 `/` がない値には補い、全 OS で origin-form request target に揃える。 |
| `--comfyui-prompt` | `""` | `generate --backend comfyui` 専用の inline workflow JSON。JSON escape は CLI/INI からそのまま保持し、generic text `--prompt` のような unescape はしない。空なら `--comfyui-prompt-file`（既定 `prompt.json`）を読む。選択した workflow に runtime macro を展開して JSON parse し、その値を request body の `prompt` field に入れる。 |
| `--comfyui-prompt-file` | `prompt.json` | `generate --backend comfyui` 専用。inline `--comfyui-prompt` が空の場合に読む workflow file。相対 path は `--path-base` で解決し、file の内容を runtime macro 展開後に JSON parse する。明示的な拡張子は保持し、拡張子を省略すると共通 text reader により `.txt` が補われる。 |
| `--comfyui-output-directory` | `output` | `generate --backend comfyui` 専用のローカル出力先 directory。生成された各画像の basename の前に指定し、既定では server subdirectory を保存先に含めない。relative path は `--path-base` に対して解決し、path macro を展開する。binary output のため拡張子補完はしない。 |
| `--comfyui-upload-images` | なし | `generate --backend comfyui` 専用。`macro_name=local_path` mapping を1回の option occurrence に複数渡せる。各 local path は macro 展開後に `--path-base` 基準で読み、generation 前に multipart upload する。response の `name` を同名 macro variable に設定し、workflow 内の `{{macro_name}}` を server path に展開する。値は最初の `=` で分割するため path に `=` を含められる。区切りなしの値は warning を出して無視し、macro name が空の値は無視する。 |
| `--comfyui-preserve-subdirectories` | `false` | `generate --backend comfyui` 専用。既定では各画像を output directory 直下に保存する。有効時は ComfyUI が返す server-side subfolder を保存 path に含める。subfolder を lexical normalization し、absolute/rooted path と、正規化後も残る `..` component は file download request 前に拒否する。 |
| `--comfyui-upload-image-target` | `/upload/image` | `generate --backend comfyui` の画像 macro upload と `comfyui upload-image` 専用。先頭 `/` がない値には補い、全 OS で origin-form request target に揃える。`upload-mask` を含む他 action は固定 route を使う。 |
| `--comfyui-api-prefix` | `legacy` | route を選択する `generate --backend comfyui` と ComfyUI HTTP action で受理し、HTTP target の prefix (`legacy` または `api`) を選ぶ。`api` は既に `/api` で始まる target と generic `/internal/...` を除いて `/api` を加える。`comfyui events` は `/ws` または `/api/ws` に接続する。固定 route の `upload-image`/`upload-mask` と利用者が absolute path を指定する raw `comfyui websocket` では route selection に使われないため CLI/INI とも受理しない。 |
| `--comfyui-api-options` | `""` | 対応する typed `comfyui` API action では valid JSON として parse し、`settings-set` の setting ID 指定時を除いて object を要求したうえで action 固有の fields を検証する。generic `comfyui request` では JSON parse せず文字列全体を raw body として送り、`--comfyui-api-body-file` とは併用できない。登録 action は user-create、settings-set、userdata-list/list-v2/put/move、jobs/jobs-cancel、view/view-metadata、asset-upload、asset-create-from-hash、asset-list、asset-content、asset-update、asset-tags、asset-tags-refine、asset-tags-add、asset-tags-remove、asset-seed、asset-export、history/history-update、queue-update、interrupt、upload-mask。`interrupt` の任意 `prompt_id` は `{"prompt_id":"..."}` で渡す。`upload-mask` は `original_ref.filename` と任意の安全な `original_ref.subfolder` を受け付ける。`settings-set` は setting ID 指定時には JSON scalar/array も許可し、ID なしでは object を要求する。 |
| `--comfyui-api-method` | `GET` | `comfyui request` 専用の HTTP method。大文字の `GET`/`POST`/`PUT`/`PATCH`/`DELETE`/`HEAD`/`OPTIONS` を指定する。小文字と他の method token は拒否する。 |
| `--comfyui-api-path` | `""` | `comfyui request\|websocket` 専用。`/` から始まるローカル absolute path を指定し、空値・`//` 始まり・fragment・backslash・空白/control character・percent decode 後の `.`/`..` path segment は拒否する。query は許可する。generic HTTP request は API prefix 適用後の target を送信し、raw WebSocket は指定 path をそのまま handshake target に使う（API prefix は適用しない）。 |
| `--comfyui-api-body-file` | `""` | `comfyui request` 専用の raw HTTP body file。相対 path は `--path-base` を基準に解決し、binary mode で byte 列を変更せず送信する。`--comfyui-api-options` と併用できず、`comfyui websocket` では拒否する。 |
| `--comfyui-api-content-type` | `""` | `comfyui request` 専用の送信 `Content-Type` header override。空でない場合は method/body の有無にかかわらず指定文字列を送信する。未指定なら POST/PUT/PATCH は `application/json`、他の method は自動設定しない。CR/LF を含む control character は実行時に拒否し、`--http-headers` からの `Content-Type` 指定も予約 header として拒否する。 |
| `--comfyui-api-raw-response` | `false` | `comfyui request` 専用。成功した HTTP response body を標準出力へ byte 列のまま書き、末尾改行を追加しない。空 body なら出力は空。非 2xx は通常の HTTP error 判定となり body を raw 出力しない。未指定時は response body をテキスト出力し末尾に改行を追加する。 |
| `--comfyui-prompt-id` | `""` | `comfyui history-item`、`job`、`job-cancel` 専用の resource ID。history route は `/history/{id}`、job route は `/api/jobs/{id}`、cancel は `/api/jobs/{id}/cancel` に使う。3 action で必須。path segment として URL encode する。ID 形式自体は検証しない。 |
| `--comfyui-user-id` | `""` | `comfyui` command の optional user ID。空なら header を送らず、非空なら ASCII letters/digits、`-`、`_` のみを受け付け、`comfy-user` header に設定する。HTTP action（upload-image/mask を含む）と `events` / `websocket` handshake に適用する。`generate --backend comfyui` には登録しない。 |
| `--comfyui-setting-id` | `""` | `comfyui settings-get` / `settings-set` 専用の任意 selector。非空なら `/settings/{id}` の単一 URL path segment として encode する。空の `settings-get` は `/settings` で全設定を取得し、空の `settings-set` は object JSON を `/settings` に POST して merge する。ID 指定時の `settings-set` は `--comfyui-api-options` の任意 JSON 値を `/settings/{id}` に POST する。ID の形式検証はしない。 |
| `--comfyui-subgraph-id` | `""` | `comfyui subgraph` 専用で必須の global subgraph ID。値の形式検証はせず、`/global_subgraphs/{id}` の単一 URL path segment として encode する。 |
| `--comfyui-userdata-path` | `""` | `userdata-get` / `userdata-put` / `userdata-delete` / `userdata-move` 専用で必須の remote path。`--path-base` を使うローカルファイル path ではない。slash 区切りの相対 path を受け付け、空 segment、`.` / `..` segment、先頭 slash/backslash、backslash、colon、percent を拒否する。階層全体を1つの URL segment として encode する。`userdata-put` のローカル入力は別 option `--comfyui-upload-file` で指定する。 |
| `--comfyui-userdata-destination` | `""` | `comfyui userdata-move` 専用で必須。source と同じ remote 相対 path 規則を使い、空 segment、`.` / `..` segment、先頭 slash/backslash、backslash、colon、percent を拒否する。階層は1つの URL segment として encode する。ローカル path 解決には使わない。 |
| `--comfyui-template-path` | `""` | `comfyui template-file` 専用で必須の ComfyUI server 上の `module/relative-file` selector。ローカル file ではなく `--path-base` も使わない。slash 区切りの相対 path を受け付け、空値、先頭 slash/backslash、backslash、colon、percent、空/`.`/`..` segment を request 前に拒否する。各 segment を URL encode して `GET /api/workflow_templates/{module}/{relative-file}` に使い、response body を text として stdout に出力して改行する。 |
| `--comfyui-node-class` | `""` | `comfyui object-info` 専用の optional selector。未指定または空の場合は全 node class を取得する。非空値は format validation せず単一 URL path segment として encode する。 |
| `--comfyui-model-folder` | `""` | `comfyui models-folder`、`models-experimental-folder`、`model-preview` で必須。`models-folder` は slash を含む値を1つの route segment として encode し、nested folder を扱う。experimental folder と preview は単一安全 segment のみ許し、`.`、`..`、slash、backslash、U+0000–U+001F / U+007F を拒否する。`models-folder` 以外の action には登録しない。 |
| `--comfyui-model-path-index` | `""` | `comfyui model-preview` 専用で必須。ASCII digits のみからなる非負の10進文字列を受け付け、そのまま route segment に使う。整数へ変換しないため先頭ゼロを保持し、数値上限は設けない。 |
| `--comfyui-model-file` | `""` | `comfyui model-preview` 専用で必須。ComfyUI server 上の相対 model file path を slash 区切りで指定する。empty、absolute、backslash、ASCII control、empty/`.`/`..` segment を拒否し、各 path segment を URL encode する。local file や `--path-base` は参照しない。 |
| `--comfyui-metadata-folder` | `""` | `comfyui view-metadata` 専用で必須。値は `/view_metadata/{folder}` の1 route segment として URL encode する。empty、`..` を含む値、slash、backslash は request 前に拒否する。`--comfyui-api-options` では非空文字列の `filename` だけを指定できる。 |
| `--comfyui-asset-id` | `comfyui asset-get`, `asset-content`, `asset-update`, `asset-delete`, `asset-tags-add`, `asset-tags-remove` | 6 action で必須。Asset API の36文字、ハイフン区切り、16進 UUID 形式を指定する。文字の大小は許容し、route 構築前に形式を検証する。UUID version/variant bit は検証しない。 |
| `--comfyui-asset-hash` | `comfyui asset-hash-exists` | この action で必須。空 default。入力の前後 whitespace を除去し、大文字小文字を無視して `blake3:` と64桁 hexadecimal digest を検証した後、小文字化した値を `HEAD /api/assets/hash/{hash}` に使う。HTTP 200 は exists=true、空の404は exists=false に変換し、それ以外の status または404 bodyは error にする。 |
| `--comfyui-task-id` | `comfyui asset-export-status` | この action 専用で必須の Asset Export task ID。36文字のハイフン区切り hexadecimal UUID を受け付け、大文字小文字を許容する。version/variant bit は検証せず、値を正規化せず `/api/tasks/{id}` の route に使う。runtime adapter は request 前に形式を検証する。 |
| `--comfyui-export-name` | `comfyui asset-export-url`, `asset-export-download` | 両 action で必須の server-side export filename。basename 部分は ASCII 英数字、`_`、`-` の1文字以上で、extension は小文字の `.zip` 固定。slash、percent、空白、`.` のみの basename、別 extension は runtime adapter が送信前に拒否する。`asset-export-url` は `/api/assets/exports/{name}` から viewer URL JSON を取得し、`asset-export-download` は `/api/view?filename={name}&type=temp&subfolder=exports` から ZIP bytes を取得する。ローカル path や `--path-base` には使わない。 |
| `--comfyui-upload-file` | `""` | `comfyui upload-image` / `upload-mask` / `asset-upload` / `userdata-put` 専用のローカルファイル。相対 path は `--path-base` で解決し、binary mode で読む。`upload-image`、`upload-mask`、`userdata-put` では必須。`asset-upload` では file と `--comfyui-api-options hash` の少なくとも一方が必要で、hash-only はローカルファイルを読まない。image/mask と asset upload は multipart、userdata-put は raw binary body (`application/octet-stream`) を送信する。 |
| `--comfyui-client-id` | `""` | `comfyui events` 専用の optional WebSocket client ID。空なら `clientId` query を付けない。非空は形式検証・正規化せず、URL-encode して `/ws` または `/api/ws` の `clientId` query value にする。route prefix は `--comfyui-api-prefix` に従う。 |
| `--comfyui-event-count` | `0` | `comfyui events` 専用の WebSocket message 上限。0 は無制限、正の signed int は最大件数で、text/binary message を各1件として数え、到達時に接続を終了する。負値と `int` 範囲外は拒否する。 |
| `--comfyui-api-websocket-send` | — | `comfyui websocket` handshake 後に送る JSON object text frame。1回の指定で複数 frame を渡せ、各値は実行時に JSON object として検証する。JSON text は unescape せずそのまま保持・送信する。 |
| `--comfyui-api-websocket-send-binary-file` | — | `comfyui websocket` 専用。複数 file を指定でき、相対 path は `--path-base` 基準で解決する。各 file を binary mode で全読込し、byte を変更せず binary frame として送る。全 text frames の後に指定順で送信する。読み込み失敗時は handshake を開始せずエラーにする。 |
| `--comfyui-api-websocket-receive-count` | `0` | `comfyui websocket` 専用の受信 frame 上限。未指定の `0`、負数、signed `int` に収まらない値は拒否し、正数を必須とする。上限に達すると正常終了し、peer が先に close した場合も受信を終了して正常終了する。 |
| `--comfyui-api-websocket-token` | `""` | `comfyui websocket` 専用。空値なら `token` query parameter を追加・置換しない。非空値は URL encode して `token` query parameter に設定し、他の既存 query を保持する。既存の `token` parameter がある場合は指定値に置き換える。 |
| `--comfyui-prompt` | — | `generate --backend comfyui` に渡す inline workflow JSON。既定・escape の扱い・file fallback は上記 ComfyUI option table を参照。 |
| `--comfyui-prompt-file` | — | inline prompt が空の場合に読む ComfyUI workflow JSON file。path 解決と既定値は上記 ComfyUI option table を参照。 |
| `--comfyui-output-directory` | — | ComfyUI 生成物の出力先 directory。既定値、相対 path、macro、保存 filename の扱いは上記 ComfyUI option table を参照。 |
| `--comfyui-upload-images` | — | ComfyUI workflow 用画像を `macro_name=local_path` mapping で指定する。複数指定、path 解決、upload と workflow macro 展開の順序は上記 ComfyUI option table を参照。 |
| `--comfyui-preserve-subdirectories` | — | ComfyUI が返す server-side subfolder を local output path に保持する boolean option。既定値と安全性検証は上記 ComfyUI option table を参照。 |

`--stable-diffusion-webui-seed-resize-from-height/w` は txt2img と img2img の sampling noise source dimensions です。両方の effective value が正数の場合に AUTOMATIC1111 は各寸法を8で整数除算した latent noise を中央 crop/pad して適用します。これは main seed noise と、variation seed blending 時の subseed noise に作用します。img2img だけに異なる寸法を使う場合は専用 height/width option を指定し、専用値 `-1` は対応する共通値を引き継ぎます。Hermit は pair・値域・8刻みを検証しません。画像生成のステップ数オプション名は `--stable-diffusion-webui-steps` です。
パス区切りは `/` を使用します。相対パスは `--path-base` を基準にします。テキストファイルを指定する箇所では拡張子を省略でき、その場合 `.txt` が補われます。出力先の親ディレクトリは自動作成されます。バイナリ出力は拡張子補完の対象外です。

### テキスト生成オプション

共通の task option と Text Generation Web UI / KoboldCpp で共有する sampler option は次の通りです。backend固有の追加samplerや停止文字列の出力制御は `--text-generation-webui-*` / `--koboldcpp-*` に残ります。

OpenAI-compatible `completions create` / `chat-completions create` で `--stop-sequence` を使う場合、指定できるのは最大4件です。`request-json` 内の `stop` field や Messages/native API の停止文字列にはこのCLI optionの件数制限を適用しません。

| オプション | 実装上の既定値・動作 |
| --- | --- |
| `--prompt` | 空。CLI/INI の escape sequence を unescape する。非空なら `--prompt-file` より優先する |
| `--prompt-file` | `prompt`。inline `--prompt` が空のとき読む。extensionless の既定 path は `prompt.txt` に解決する |
| `--output-file` | `output`。`generate` のテキスト結果は追記する。images generate/edit/upscale、videos create-sync/stream-output/content/depth/bodies、speech create/batch/stream、vLLM audio generate、KoboldCpp music generate は結果を保存する。binary output の suffix 処理は operation ごとに異なる。`ComplementExtension` を使う通常の単一 output は format extension を extensionless path に補完し、明示 suffix を保持する。vLLM multi-image/ZIP、KoboldCpp upscale、vLLM speech batch は response format に合わせ suffix を置換する。batch/複数 segment は出力名へ連番を付ける。`videos stream-output` は最初の byte-length 整合済み binary chunk を受信してから出力を truncate し、その後 fMP4 chunk を逐次追記する。 |
| `--video-output-controls-file` | 空。省略時は session.start のみを送る。指定時は event type ごとの schema を検証し、`video.start` からの `at` 秒で送信する。予定時刻は実際の player 状態に追従しない。 |
| `--chat-file` | 空。空の場合は日時と UUID を含むチャット JSON ファイル名を自動生成 |
| `--generation-prefix`, `--generation-suffix` | 空 |
| `--input-image` | 空。Chat Completions で画像を送信 |
| `--input-audio`, `--input-video` | どちらも空。`--input-audio` は `generate --backend koboldcpp\|llama-cpp\|ollama\|vllm`、`--input-video` は llama.cpp / vLLM の Chat Completions と vLLM `videos segment\|depth\|bodies` で使う。各 backend の wire schema に変換し、vLLM video analysis は file を multipart 送信する。 |
| `--backend-host`, `--backend-port` | Host は `localhost`。port の option schema default は `5000` だが、未指定時は command/backend の標準 port に置き換える。CLI/INI で明示した port が優先される。標準 port は README の表を参照。 |
| `--api-key` | 空。Text Generation Web UI token count など API key 対応 route で Bearer Authorization を付ける |
| `--text-generation-webui-admin-key` | 空。Text Generation Web UI の `models list\|load\|unload` と `loras list\|load\|unload` では `--api-key` に fallback |
| `--completions-target` | `text-generation-webui` / LM Studio / llama.cpp / vLLM: `/v1/completions`; `koboldcpp`: `/api/v1/generate`; Ollama: `/api/generate` default, `/v1/completions` for OpenAI-compatible completion requests |
| `--token-count-target` | `text-generation-webui`: `/v1/internal/token-count`; `koboldcpp`: `/api/extra/tokencount`; OpenAI-compatible: `/v1/completions`; Ollama: `/api/generate` |
| `--chat-completions-target` | `text-generation-webui` / `koboldcpp` / LM Studio / llama.cpp / vLLM: `/v1/chat/completions`; LM Studio 0.3.6+ REST v0: `/api/v0/chat/completions` に override 可; Ollama: `/api/chat` default, `/v1/chat/completions` for OpenAI-compatible chat |
| `--generation-mode` | `generate` の6 text backend で有効。既定 `completions`。`completions` は completion pipeline、`chat-completions` は chat message pipeline を選ぶ。値そのものは共通 request field として送信せず、各 backend adapter が対応する route と body schema を構成する。typed create command は command 自体が operation を選ぶため本 option を使わない。 |
| `--min-completion-tokens` | `256`。初期 prompt と generation prefix の token 数からの追加量を backend に照会し、閾値到達後は次の request 前に終了。明示値は0以上。 |
| `--max-completion-iterations` | `5`。1回の CLI 実行内で送る completion generation request 数の上限。明示値は0以上。0では generation request を送らず、token-count preflight のみ行う。chat-completions での明示指定と負数は拒否。 |
| `--reasoning-prefix`, `--reasoning-suffix` | 各空文字。両方が非空の場合、response の各 prefix からその直後にある suffix まで（marker 自身を含む）を除去する。最初の未対応 prefix が現れた場合はそこで走査を止め、それ以後は変更しない。Completions/chat-completions の表示結果と chat history に適用する。 |
| `--code-block-extract` | false。true の場合、名前付き fenced code block を抽出して個別出力し、元の Markdown は通常の結果に残す。`stdout` という block 名だけはファイルにせず標準出力へ書く。 |

Completions のプロンプトは、テンプレート展開と generation prefix の追加後にトークン数を問い合わせます。残りコンテキストと backend の最大生成数を考慮して生成し、応答を次の要求の末尾に加えて継続します。`Completions()` が generation suffix を追加し、ファイル出力側では追加しません。通常の `text-generation-webui` / `koboldcpp` 出力と `generated()` などのマクロで suffix は一度だけ付加されます。

Chat Completions はプロンプトを user message として追加し、必要に応じて画像、音声、動画を typed content part として含めます。KoboldCpp、llama.cpp、Ollama は base64 `input_audio.data`、vLLM は `input_audio` に format を設定します。Ollama は audio input に OpenAI-compatible `/v1/chat/completions` を選びます。video は llama.cpp の `input_video.data` と vLLM の MIME type 付き `video_url.url` に変換します。応答後に assistant message を追加し、messages JSON をチャットファイルに保存します。既存チャットファイルが読めない場合は空の会話から開始します。プロンプトにはサーバー側のチャットテンプレートを使うための本文を渡します。

### 画像・音声・ComfyUI

- `stable-diffusion-webui` は `--stable-diffusion-webui-*` で指定した txt2img または img2img パラメーターを JSON API に送り、画像をバイナリ保存します。主な設定は host `localhost`、port `7860`、mode `txt2img`、output `{{datetime}}.png` です。
- `style-bert-vits2` は `--style-bert-vits2-*` で指定したテキスト、モデル、話者、言語等を Style-Bert-VITS2 API に送り、音声をバイナリ保存します。既定の port は `5001`、voice target は `/voice`、audio retrieval target は `/tools/get_audio`、出力名は `{{datetime}}.wav` です。モデル名は非空なら model ID より優先し、話者名も非空なら speaker ID より優先します。name が空の場合は既定 ID `0` を使用します。ID は0以上に限定され、負数はCLI/INIで拒否します。`--style-bert-vits2-audio-path` を指定すると、音声合成を行わず server-side WAV を取得します。Editor synthesis は出力 path を解決する直前に date/time builtin を設定し、既定 filename の datetime macro を展開します。`generate`、typed Editor 操作、`models editor-list` は `--http-headers` で追加 header を指定できます。
- `comfyui` は `--comfyui-*` で指定した ComfyUI prompt JSON を送信します。`--http-headers` で追加した header は prompt、history、画像 upload/download と ComfyUI HTTP/WebSocket API operation に送信されます。`--comfyui-user-id` は `comfy-user` header として HTTP および WebSocket session に送ります。既定 host は `localhost`、port は `8188`、target は `/prompt`。画像のアップロード指定、サーバー側サブディレクトリ保持も設定できます。
- 各 mode の prompt/text の直接指定が空の場合、対応するファイルから読み込みます。`stable-diffusion-webui` の正負 prompt と `style-bert-vits2` の text は送信前にマクロ展開されます。

## マクロ言語

マクロは `{{...}}` で囲みます。文字列中に変数 `{{name}}`、関数 `{{function(arg, ...)}}` を記述できます。各ファイル内容とファイルパス等、コード上で展開を呼び出す箇所で評価されます。式は Boost.Spirit Qi の AST と visitor で解析・評価され、最大再帰深度は 32 です。placeholder は式のみを受け付けます。制御構文と statement parser の実験経路は廃止され、再有効化可能な AST・rule・visitor は残していません。

### サポート範囲

| 機能 | 状態 | 記法・備考 |
| --- | --- | --- |
| マクロ展開 | 対応 | `{{ expression }}`。通常のテキスト中に複数記述可能 |
| マクロ変数参照 | 対応 | `{{name}}` |
| 組み込み関数呼び出し | 対応 | `{{function(arg1, arg2)}}` |
| リテラル | 対応 | bool、整数、浮動小数点数、文字、文字列 |
| 代入・複合代入・前置/後置増減 | 無効 | 公開placeholder式では使用不可。内部実装コードは保持 |
| 比較・算術・論理式 | 対応 | 比較、シフト、四則演算、ビット演算、論理演算、条件式 |
| 式の連結 | 対応 | カンマ区切りの式列。評価結果は最後の式 |
| 式 | 対応 | 評価結果を文字列化して placeholder の展開結果にする |
| ステートメント | 廃止 | parser、AST、evaluator の実験経路を削除 |
| `if`／`else`／`while`／`for` 等の制御構文 | 廃止 | macro grammar では解析・評価されない。式内 `?:` 条件演算子は維持 |
| ポインター・参照 | 未対応 | マクロ言語の値型に含まれない |

公開placeholderは式だけを受け付け、式の結果を文字列展開します。statement syntax、制御構文、代入演算子、前置/後置の増減演算子はparseできません。`if`、`else`、`while` は予約語ではなく識別子として利用できます。

### 基本構文

```ebnf
placeholder          = "{{", expression, "}}" ;
expression           = conditional-expression, { ",", conditional-expression } ;
conditional-expression = logical-or-expression
                       | logical-or-expression, "?", expression, ":", conditional-expression ;
logical-or-expression = logical-and-expression, { "||", logical-and-expression } ;
logical-and-expression = bitwise-or-expression, { "&&", bitwise-or-expression } ;
bitwise-or-expression = bitwise-xor-expression, { "|", bitwise-xor-expression } ;
bitwise-xor-expression = bitwise-and-expression, { "^", bitwise-and-expression } ;
bitwise-and-expression = equality-expression, { "&", equality-expression } ;
equality-expression = relational-expression, { ("==" | "!="), relational-expression } ;
relational-expression = shift-expression, { ("<" | ">" | "<=" | ">="), shift-expression } ;
shift-expression      = additive-expression, { ("<<" | ">>"), additive-expression } ;
additive-expression   = multiplicative-expression, { ("+" | "-"), multiplicative-expression } ;
multiplicative-expression = unary-expression, { ("*" | "/" | "%"), unary-expression } ;
unary-expression      = ("+" | "-" | "!" | "~"), unary-expression
                      | primary-expression ;
primary-expression    = literal | name, [ "(", [ argument-list ], ")" ]
                      | "(", expression, ")" ;
argument-list         = conditional-expression, { ",", conditional-expression } ;
literal               = boolean | integer | floating-point | character | string ;
name                  = identifier ;
```

この EBNF は公開式構文を示します。引数リスト内のカンマは引数を区切り、placeholder 本文や括弧内の式にあるカンマは式列として評価します。statement grammar はありません。

空白は構文上の区切りとして扱われます。文字列リテラルは `"..."`、文字リテラルは `'...'` で記述し、エスケープを使用できます。式の評価結果は文字列化して展開します。制御構文と statement syntax は parser 実装から削除されています。`if`、`else`、`while` は通常の識別子ですが、`true`、`false` は boolean literal です。

変数の値は bool, int, char, double, string です。`context::erase` は現在のスコープの値を消去し、親スコープに同名値があればそれを再び参照します。公開placeholderからの変数代入は無効です。`--variable` で起動時に `key=value` を渡せます。分割は最初の `=` で行い、後続定義は同じ key の値を置き換えます。`=` を含まない定義は警告して無視し、空の key は無視します。CLI/INI の定義は runtime context に登録され、shared macro expander を使う入力 consumer（設定対象 path、対応する生成入力など）で参照できます。ただし `--logging-file` は user variable 登録前に初期化されるため、この path からは参照できません。runtime builtin は、その実行経路が値を設定するときだけ同名の user variable を上書きします。`generate` の反復 loop は `stdin` を開始前に、`N` と date/time を反復ごとに設定します。loop 前に終了する one-shot API command は原則これらの runtime 値を設定しませんが、Style-Bert-VITS2 Editor synthesis は出力 filename の解決直前に date/time を設定します。マクロ評価でエラーが発生した場合、そのマクロ全体を空文字にし警告を記録します。

組み込み `file` は設定に基づいてテキストファイルを読み込みます。内部の reader callable は macro 引数、設定を受け取る形で差し替え可能で、通常経路は従来の filesystem 実装を使用します。注入境界のテストでは実ファイルを必要とせず、read error の伝播も確認できます。

使用可能な演算子:

- 比較: `==`, `!=`, `<`, `>`, `<=`, `>=`
- 二項: `<<`, `>>`, `+`, `-`, `*`, `/`, `%`, `|`, `^`, `&`
- 前置: `+`, `-`, `!`, `~`

ポインターや参照は提供しません。

### 組み込み変数

| 変数 | 内容 |
| --- | --- |
| `{{N}}` | 1 から始まる現在の反復番号 |
| `{{date}}` | ローカル日付 `yyyyMMdd` |
| `{{time}}` | ローカル時刻 `HHmmss` |
| `{{datetime}}` | ローカル日時 `yyyyMMddHHmmss` |
| `{{stdin}}` | 非対話入力時の標準入力全体。対話端末では空 |

### 組み込み関数

| 関数 | 仕様 |
| --- | --- |
| `file(path)` | テキストファイル全体を読む |
| `head(text, max_tokens)` / `tail(text, max_tokens)` | トークナイザーで数えた先頭 / 末尾トークン数に切り詰める |
| `head_tail(text, head_tokens, tail_tokens)` | 先頭と末尾を残し、中間を `...` にする |
| `json_literal(text)` | JSON 文字列の内容として使えるようエスケープ |
| `getenv(key)` | 環境変数。未設定なら空文字 |
| `setenv(key, value)` | 環境変数を設定し、空文字を返す |
| `generated(prompt)` | Completions API でサブプロンプトを実行 |
| `summary(prompt, target, max_tokens)` | `target` と `max_tokens` 変数をサブプロンプトに設定し生成。結果を max_tokens 以下に切り詰める |
| `random(min?, max?)` | 整数乱数。既定範囲は 0 から UINT32_MAX |
| `choice(value, ...)` | 引数からランダムに一つ選ぶ |
| `exec(exe, arg, ...)` | `--security-allow-process-exec` が有効な場合に子プロセスを実行し標準出力を返す。既定では拒否し、許可時は終了コードを `{{exit_code}}` に設定 |
| `code_block(markdown, name)` | Markdown から指定名のコードブロック本文を返す。なければ空 |
| `root(path)`, `parent(path)`, `stem(path)`, `extension(path)` | パスのルート、親、拡張子を除く名前、拡張子を返す |

`head` / `tail` と prompt の切り詰めには LLM backend の token count API を利用します。トークン数キャッシュの容量は 1000 件で、テキスト生成モード間の実行中に利用し、ファイルへ読み書きして再利用します。


## コードブロック抽出とファイル名のパストラバーサル防止

`--code-block-extract` は completions/chat-completions に共通し、6 text backend の `generate` で登録されます。Markdown response の fenced code block を追加で保存しますが、既定の output file や assistant history から block を除去しません。block 名は filename に使い、空白を `_` に置換し、path separator と `:*?"<>|#` を除去します。単独の `.`／`..` は空名にして、出力先 directory 外へ書き込めないようにします。既知 language tag は対応する extension にし、未知 tag に extension がない場合は `.txt` を補完します。block 名が `stdout` の場合は file にせず標準出力へ出します。 |

## ファイルとログ

ログは `--logging-level` 以上の severity を記録します。`--logging-console` が有効ならログをコンソールへ出力し、`--logging-file` が空でなければファイルにも追記します。ログファイルのパスは `--variable` 登録前に初期化時の macro context で展開され、その後は同じファイルに書き続けます。

テキスト生成結果は出力ファイルに追記し、親ディレクトリがなければ作成します。バイナリ画像・音声結果は対応する出力ファイルへ書き込みます。標準出力は text generation result を出力するほか、PNG パラメーター抽出や `stdout` コードブロックで使用します。

## サーバープロセス制御

`server start` は `--executable` と `--arguments` で実行ファイルを非同期起動します。directory component を持つ相対 executable path は `--path-base` を基準に解決し、単独の実行名は process/PATH lookup に渡します。起動後、`--ready-host` (`localhost`)、`--ready-port` (`5000`) に TCP 接続できるまで、`--ready-retry-count` (`60`) 回、`--ready-retry-delay-ms` (`1000`) 間隔で待機します。起動自体に成功して readiness timeout になった場合は warning を記録して正常終了します。process 起動が失敗した場合は command failure です。

`server stop` は `--executable` に指定したフルパスまたはファイル名に一致するプロセスを終了します。Windows、Linux、macOS 用 adapter を実装しています。Linux/macOS の動作検証は ISS-040 により無期限保留です。

## 関連資料

資料ごとの責任範囲は [`README.md`](README.md) が案内します。本仕様書に関連する設計・一覧資料として [`CLI_DESIGN.md`](CLI_DESIGN.md)、[`CLI_OPTION_INVENTORY.md`](CLI_OPTION_INVENTORY.md)、[`CODE_STYLE.md`](CODE_STYLE.md)、[`TESTING.md`](TESTING.md)、[`DEPENDENCIES.md`](DEPENDENCIES.md)、[`MACRO_STRATEGY.md`](MACRO_STRATEGY.md)、[`MACRO_PARSER_REDEVELOPMENT.md`](MACRO_PARSER_REDEVELOPMENT.md) を参照できます。
