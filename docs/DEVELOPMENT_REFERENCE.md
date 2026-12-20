# Hermit 開発構成リファレンス

この文書は Hermit の内部構成を保守する開発者向け資料です。利用者が Hermit を使うための CLI、設定、backend、macro、入出力の仕様は [`SPECIFICATION.md`](SPECIFICATION.md) を参照してください。ビルドと検証の手順は [`TESTING.md`](TESTING.md)、依存とライセンスは [`DEPENDENCIES.md`](DEPENDENCIES.md)、C++ 規約は [`CODE_STYLE.md`](CODE_STYLE.md) が正本です。

## ビルド構成

Windows の `hermit` 実行ファイルは `Hermit/platform/windows/hermit.rc` から `assets/branding/hermit-app.ico` をリソースに組み込みます。元画像は `assets/branding/hermit-app-icon.png` です。

`hermit_shared` は `hermit_core` を利用する共有ライブラリです。`library/hermit_library.cpp` が C ABI と既存 backend handler の境界を担い、`library/include/hermit` が C ABI と Boost.DLL を使う C++ wrapper を公開します。CMake の install/export は `hermit::cpp` と `hermit::library` を提供します。公開契約は [CPP_LIBRARY.md](CPP_LIBRARY.md) を参照してください。

`CMakeLists.txt` が build configuration の正本です。CMake 3.20 以降、C++20 と GCC/Clang で `hermit_core`、`hermit`、module ごとの test executable を構成します。Boost (`program_options`, `url`, `nowide`, `stacktrace`, `log`, `filesystem`) は CMake package discovery を使います。Linux/macOS target は libcurl 7.86 以降を使い、Windows system libraries は Windows target にだけ link します。Windows の package は MSYS2、POSIX の package は各 OS package manager で導入し、CMake が toolchain の package search path から検出します。

`Makefile` は app と test を同じ CMake build tree に構成し、test executable を通常の app build から除外して `hermit_core` を共有します。CTest の module ごとに作業・一時ディレクトリを分離し、並列実行時の固定ファイル名の競合を防ぎます。package consumer は `test-package` から単独検証でき、全回帰にも含まれます。Windows toolchain は `bootstrap-toolchain.ps1` が管理します。Debian/Ubuntu と macOS 用 `bootstrap-posix-toolchain.sh` および OS ごとの adapter は source に保持しますが、実行環境の用意と検証は無期限保留です。Windows adapter は `Hermit/platform/windows/`、将来の POSIX adapter は `Hermit/platform/posix/` にあります。POSIX WebSocket/WSS は libcurl を使う設計です。macOS build workflow は Homebrew curl の link 確認を定義していますが、POSIX 実行は現在の検証対象外です。

Visual Studio solution、MSVC project files、`.vsconfig`、および MSVC project 専用の旧 source wrapper は削除済みです。CMake は MSVC を拒否します。Windows x64/MSYS2/GCC の build/test が現行の検証経路です。POSIX の compiler/build/runtime matrix は無期限保留です。依存と license は [`DEPENDENCIES.md`](DEPENDENCIES.md)、build/test の実行方法は [`TESTING.md`](TESTING.md)、性能計測の方法と結果は [`../build-profile/README.md`](../build-profile/README.md) を参照してください。


## ソースファイル構成

`hermit_test_core` は共通 context/utility、`hermit_test_core_cli` は CLI/INI、`hermit_test_core_runtime` は backend API dispatch と runtime orchestration の CTest module です。元の Google Test suite/case 名と filter は維持します。各 module の実行方法は [`TESTING.md`](TESTING.md) を参照してください。

| ファイル | 概要 |
| --- | --- |
| `Hermit/Hermit.hpp` | `public.hpp` と `legacy.hpp` を取り込む互換用 aggregate header。新しい production source は必要な機能 header を直接 include する。 |
| `Hermit/errors.hpp` | PascalCase の Hermit 例外階層、`ThrowException` / `ThrowNestedException` と Boost error_info 型別名。生成 helper は例外に runtime/internal の終了状態 tag を付ける。HTTP 実装の Boost.Beast 型は公開せず、Boost.System のエラーコードと整数ステータスを使用。 |
| `Hermit/value.hpp` | 透過コンテナ別名、`StringHash`、`StringMap` / `StringViewMap` / unordered 版の文字列キー用コンテナ。 |
| `Hermit/platform.hpp` | `BOOST_OS_*` platform 判定 macro のみを提供し、Windows SDK header は含めない。 |
| `Hermit/platform/windows/windows_api.hpp` | Windows 専用翻訳単位で使う Windows SDK header と macro の隔離。 |
| `Hermit/context.hpp` | 値型、マクロ値参照、実行コンテキスト（MakePushed）、GetOrThrow / GetOptional template helper、トークン数結果型。 |
| `Hermit/llm_types.hpp` | LLM バックエンド共通インターフェース（GetRequestForCompletions / ParseResponseForCompletions / GetRequestForTokenCount / ParseResponseForTokenCount / GetRequestForChatCompletions / ParseResponseForChatCompletions / GetMaxTokens / GetTruncationLength）と生成モード。 |
| `Hermit/command_line.hpp` | CLI 解析 API と `ParseResult` の軽量宣言。Boost.Program_options/Describe は実装境界へ限定。 |
| `Hermit/cli/command_line_api_options_internal.hpp` | model option の適用と画像 command の設定を担う CLI 内部 helper 宣言。 |
| `Hermit/cli/request_json_input_internal.hpp` / `request_json_input.cpp` | JSON 入力と専用 option のサイズ・重複キー・数値の検証、Merge Patch と JSON Pointer の適用、入力元の識別、オフライン概要・schema・template の生成。操作固有の検証と wire 変換は adapter が担当する。 |
| `Hermit/json_object_keys_internal.hpp` / `json_object_keys_internal.cpp` | 入力範囲を同期解析し、JSON の object 内重複キーと入れ子深さを検査する。 |
| `Hermit/model_action_json_internal.hpp` / `model_action_json_internal.cpp` | model 操作 JSON の重複検査と option 診断を担当する。 |
| `Hermit/cli/command_line_backend_api_internal.hpp` | 汎用 backend API command の設定 helper 宣言。 |
| `Hermit/cli/command_line_backend_management_internal.hpp` | backend 管理 command の設定 helper 宣言。 |
| `Hermit/cli/command_line_comfyui_internal.hpp` | ComfyUI command 設定 helper 宣言。 |
| `Hermit/cli/command_line_llm_task_internal.hpp` | LLM task command の設定 helper 宣言。 |
| `Hermit/cli/command_line_media_internal.hpp` | media command の設定 helper 宣言。 |
| `Hermit/cli/command_line_models_internal.hpp` | 複数 backend の models command と KoboldCpp Admin state command configuration helper の private 宣言。 |
| `Hermit/cli/command_line_ollama_service_internal.hpp` | Ollama cloud/account/blob/web command parser helper の private 宣言。 |
| `Hermit/cli/command_line_sb_editor_internal.hpp` | Style-Bert-VITS2 Editor parser helper の private 宣言。 |
| `Hermit/cli/command_line_server_internal.hpp` | server action parser helper の private 宣言。 |
| `Hermit/cli/command_line_stable_diffusion_api_internal.hpp` | Stable Diffusion API command parser helper の private 宣言。 |
| `Hermit/cli/command_line_text_api_internal.hpp` | text API command の設定 helper 宣言。 |
| `Hermit/cli/command_line_text_generation_internal.hpp` | text generation option 検証・設定 helper の private 宣言。 |
| `Hermit/app_types.hpp` | 実行モード `CommandMode` を定義する。command/action と公開 option の対応は本書の CLI 仕様を参照する。 |
| `Hermit/text_backend_catalog.hpp` | テキスト backend の名前、生成モード、既定 port、embedding と tokenize の既定 route を共有する。空の tokenize route は未対応を示す。重複した名前とモードはコンパイル時に拒否し、固有の wire 契約は各 handler が検証する。 |
| `Hermit/backend_operation_contract.hpp` | embedding の入力条件、tokenize/detokenize の route と field、model action の route と副作用を共有し、重複宣言をコンパイル時に検出する。 |
| `Hermit/chat_media_contract_internal.hpp` | chat 入力の音声・動画について backend 別の CLI 適用範囲を定義する。model の実行時能力は server 側に依存する。 |
| `Hermit/backend_failure_internal.hpp` | HTTP 失敗分類と再試行可否の内部情報を定義する。送信済み request の自動再送は行わない。 |
| `Hermit/http_target_internal.hpp` | ComfyUI と backend-api の local HTTP/WebSocket target の共通検証を宣言する。 |
| `Hermit/token_usage_internal.hpp` / `token_usage.cpp` | backend ごとの token 使用量を欠測とゼロを区別して解析する。Ollama の整数計数と duration の signed 64 bit 境界を検査する。 |
| `Hermit/stream_buffer_internal.hpp` | SSE/NDJSON の未処理 event buffer に16 MiBの上限を適用し、受信 chunk を分割して行・event の順序を保ちながら消費と改行正規化を行う。 |
| `Hermit/stream_limit_internal.hpp` | stream event 上限超過を識別し、CLI と DLL の runtime failure に分類する例外型。 |
| `Hermit/thinking_descriptor_internal.hpp` | Ollama thinking descriptor の値の型・重複・既定値の所属を検証する。 |
| `Hermit/path_segment_internal.hpp` | 動的 URL 識別子の空値・ドット成分・backslash・制御文字を検証する。URL encoding は各 request の segment builder が担当する。 |
| `Hermit/image_archive_internal.hpp` | vLLM-Omni 画像 ZIP の中央ディレクトリとローカルヘッダーを照合し、指定形式の画像数を検査する。展開と画像内容の検証は行わない。 |
| `Hermit/result_index_internal.hpp` | rerank と batch chat の応答 index の重複と入力範囲外を検出する。結果の順序は変更しない。 |
| `Hermit/uuid_internal.hpp` | Boost.UUID でハイフン付き UUID を検証し、必要な呼び出し元では小文字表記に限定する。 |
| `Hermit/string_utils.hpp` | `Base64Encode` / `UnescapeString` など文字列、Base64、エスケープ、トークン処理 API。prompt truncation は token-count callback を受け取れる。 |
| `Hermit/filesystem.hpp` | `ReadFileToString` / `WriteFile` などのファイル入出力、パス解決、画像 MIME 変換 API。`FileReader` / `FileWriter` callback で読み書きの最終パスと mode を受け取る。 |
| `Hermit/tcp.hpp` | `Tcp` transport 型と HTTP request/response/callback alias、TCP 接続、HTTP リクエスト、タイムアウト API。注入 transport を含む HTTP response status の検証境界。応答 body は最大128 MiBに制限する。 |
| `Hermit/types.hpp` | 共通型ヘッダー。例外、値型、コンテキストを束ねる安定した入口。 |
| `Hermit/llm_config.hpp` | 共通 LLM backend 名、生成/会話/task 設定と model/API target、および `OllamaParameters`、`VllmServerParameters`、`VllmOmniVideoParameters`（video job・stream event/control file）、`VllmOmniDuplexParameters`（response count と session resume credentials/cursor）、`LlamaCppParameters` の provider-owned operation 設定型。 |
| `Hermit/media_config.hpp` | Style-Bert-VITS2 `SbParameters` は server/editor 接続、音声設定、output と editor dictionary word UUID を保持する。ComfyUI `CuParameters` と画像情報型 `ImageInfo` は ComfyUI 設定、filesystem `FileReader` による画像/userdata/API body 読込注入境界、generic HTTP/WebSocket/API path 設定、asset UUID/BLAKE3 hash を保持する。 |
| `Hermit/stable_diffusion_config.hpp` | Stable Diffusion WebUI の mode、共通、text-to-image、image-to-image 設定型、生成 request の追加 JSON fields、API action/options/response header 表示、Gradio API info/queue status/reset/dependency index/API name/file input/output directory/session/path prefix。image-to-image 専用 seed resize 値は `-1` を既定値とし、未指定時は共通値を使う。 |
| `Hermit/tg_kc_config.hpp` | Text Generation Web UI / KoboldCpp / OpenAI 互換 LLM server の設定型（`TgParameters`、`KcParameters`、`AdetailerParameters`、`AlwaysOnScripts` など）・要求応答 adapter。provider 固有の管理 credential、billing query、生成設定は各 provider 型が所有する。 |
| `Hermit/config.hpp` | 全バックエンド設定を束ねる実行時構成型 `Config`。共通 HTTP 接続先/credential は `BackendConnectionParameters`、portable text generation overrides は `TextGenerationOptions`、Ollama/vLLM/llama.cpp 固有設定は各 provider parameters が所有する。明示した `--random-seed` の状態を保持し、省略時に backend seed default を維持する。vLLM-Omni duplex は `vllm_omni_duplex` に応答数と再接続設定を保持する。ログレベルは Boost.Log 非依存の `log::SeverityLevel` で保持する。 |
| `Hermit/builtin.hpp` | PascalCase の組み込み macro callback、macro context、file reader / environment / generate・summarize LLM HTTP executor の注入 API。登録される macro key は外部文法として小文字を維持する。 |
| `Hermit/http.hpp` | URL パラメーター設定テンプレート `UrlParamsSetter`。 |
| `Hermit/llm.hpp` | 互換集約用入口（`llm_api.hpp`、`llm_json_api.hpp`、`llm_tcp_api.hpp` を含む）。 `Completions` / `ChatCompletions`、`ListModels`、OpenAI-compatible `ListOpenaiModels` / `GetOpenaiModel`、llama.cpp / Ollama OpenAI-compatible speech、TG audio transcription、Ollama and KoboldCpp native-compatible chat/generate JSON/NDJSON streaming and System One、Ollama account/cloud-status/model-recommendation/health/blob/web-search/web-fetch operations、llama.cpp chat-template application / completion control / LoRA management / rerank / audio transcription and Realtime transcription, Ollama と vLLM の audio transcription/translation multipart API・Realtime transcription / rerank / pooling / classification / score / generative scoring / renderer / derenderer / LoRA management / Cohere Chat / Embed API、vLLM-Omni full-duplex session、OpenPI binary MessagePack policy session と video streaming input/output、segmentation/depth/bodies result and job lifecycle、embedding・model lifecycle・汎用 HTTP streaming（file reader 注入 overload を含む）・WebSocket handshake/frame/session API。 |
| `Hermit/llm_api.hpp` | backend API declarations。`Config`、`Context`、`LlmBackendParameters` と JSON-heavy API declarations を分離し、TCP executor / Boost.Beast/Asio への依存を含めない。 |
| `Hermit/llm_json_api.hpp` | JSON 型を引数・戻り値に持つ chat completion API 宣言。nlohmann JSON を必要とする利用側だけが include する。 |
| `Hermit/llm_video_types.hpp` | JSON metadata を値保持する vLLM-Omni video result types。video API 実装と互換 aggregate header だけが完全定義を必要とする。 |
| `Hermit/llm_tcp_api.hpp` | 互換 TCP executor overloads。`llm_api.hpp` と `tcp.hpp` に依存する。 |
| `Hermit/generation.hpp` | ComfyUI、Style-Bert-VITS2、Stable Diffusion API の機能別 header をまとめた旧 aggregate 互換入口。 |
| `Hermit/cu_generation_api.hpp` | TCP/HTTP executor 境界を介した ComfyUI prompt 送信と生成 file polling の宣言。 |
| `Hermit/cu_output_api.hpp` | ComfyUI 生成 file の metadata、wait callback、output writer API の宣言。 |
| `Hermit/cu_runtime_api.hpp` | runtime 型を前方宣言した ComfyUI 管理、upload orchestration、binary output mode の宣言。 |
| `Hermit/sb_api.hpp` | JSON 依存の重い宣言と軽量な生成宣言をまとめる Style-Bert-VITS2 API aggregate。 |
| `Hermit/sb_runtime_api.hpp` | runtime dispatch が JSON response 宣言を読み込まずに使う Style-Bert-VITS2 generation/audio executor 宣言。 |
| `Hermit/sd_runtime_api.hpp` | 型消去した HTTP/stream/WebSocket executor を使う Stable Diffusion CLI runtime operation の宣言。 |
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
| `Hermit/lru.hpp` | トークン数のプロセス内 LRU キャッシュ型 `LruCache` と `GetTokens` API。 |
| `Hermit/lru_impl.hpp` | LRU のインメモリテンプレート実装。 |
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
| `Hermit/parser.cpp` | 公開 Parse/Evaluate API と式 placeholder を含む入力の解析・評価入口。 |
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
| `Hermit/public_http_adapter.hpp` / `.cpp` | 既存 Tcp executor と型消去 HTTP 境界の互換 adapter。`public_http_api.hpp` を含み、TCP overloads はこの入口に残す。EnsureSuccess / MakeHttpRequestData / AddHttpHeaders / MakeHttpRequest / MakeHttpExecutor / MakeTimedHttpExecutor / MakeHttpStreamExecutor / MakeTimedHttpStreamExecutor / MakeTcpExecutor が応答と request を変換し、HTTP 追加 header を共通検証して型消去 request または Beast request へ適用し、2xx HTTP status を検証し、逐次 response chunks を伝達する。vLLM の構造化 501 response が未対応の Rust frontend を明示する場合、Python frontend への切替案内を付ける。`http://` / `https://` scheme を接続先から解釈し、HTTPS は secure executor へ振り分ける。 |
| `Hermit/platform/platform_http_adapter.hpp` | 汎用 HTTP 層と OS ごとの HTTPS executor を結ぶ内部 interface。 |
| `Hermit/platform/windows/public_winhttp_adapter.cpp` | WinHTTP による Windows HTTPS request / streaming transport。OS の既定証明書検証を使い、redirect を自動追跡しない。 |
| `Hermit/platform/windows/public_websocket_adapter.cpp` | WinHTTP による Windows `ws://` / `wss://` upgrade、text/binary frame、duplex session transport。secure request は Windows の既定証明書検証を使い、redirect を自動追跡しない。 |
| `Hermit/platform/posix/public_curl_adapter.cpp` | libcurl による Linux/macOS HTTPS request / response streaming。証明書と hostname の検証は libcurl TLS backend が行い、redirect を自動追跡しない。 |
| `Hermit/platform/posix/public_curl_websocket_adapter.cpp` | libcurl 7.86 以降による Linux/macOS `ws://` / `wss://` handshake、text/binary frame、duplex session transport。TLS certificate verification は選択された libcurl TLS backend が行い、redirect を自動追跡しない。 |
| `Hermit/platform/posix/curl_runtime.hpp` | POSIX HTTP と WebSocket adapter が共有する libcurl global initialization。 |
| `Hermit/public_websocket_adapter.hpp` | Beast 型を公開せず、handshake-only executor、bounded text-frame executor、text/binary duplex session executor の共通契約を提供する。CMake はWindowsで WinHTTP platform adapter、POSIXでlibcurl adapterを選択する。 |
| `Hermit/builtin.cpp` | 型変換、ファイル読み込み、token-count による文字列切り出し、JSON escaping、random/choice の組み込み macro 実装。 |
| `Hermit/builtin_expand.cpp` | parser による macro 展開境界。 |
| `Hermit/builtin_registry.cpp` | builtin マクロ登録と引数数検証。 |
| `Hermit/builtin_path.cpp` | `root_path`、`parent_path`、`file_stem`、`file_extension` のパス操作 macro。 |
| `Hermit/builtin_environment.cpp` | `get_env` / `set_env` と環境アクセサー境界。 |
| `Hermit/builtin_input.cpp` | 日時マクロ、対話入力判定、標準入力読み取り。 |
| `Hermit/builtin_llm.cpp` | `generate`／`summarize` の LLM 呼び出し macro。 |
| `Hermit/tcp.cpp` | HTTP 用 TCP 接続と request/response transport。 |
| `Hermit/filesystem.cpp` | ファイル読み書き、パス解決、プロンプトファイル処理。WriteFileContents は close 時の失敗も検出し、動画 stream の保存にも使用する。 |
| `Hermit/llm.cpp` | Completions request、token count、通常 completion output。 |
| `Hermit/llm_chat_output.cpp` | Chat Completions の multimodal message 構築、会話履歴 file read/write、chat output と UUID/file-name generation。 |
| `Hermit/llm_text_processing.cpp` | response の区間 marker 除去。 |
| `Hermit/llm_model_api.cpp` | backend model list/detail、served-model list・dynamic LoRA list/load/unload、KoboldCpp properties、Ollama model detail、LM Studio model lifecycle API。LM Studio の要求構築は通信と分離する。 |
| `Hermit/llm_llamacpp_model_api.cpp` | llama.cpp router の model load/unload/download/delete の要求構築と action ごとの成功応答検証。要求構築は通信と分離する。 |
| `Hermit/llm_ollama_model_api.cpp` | Ollama の version/cloud status、blob の存在確認・作成、experimental model recommendation、model lifecycle 操作。model action の要求構築は通信と分離する。 |
| `Hermit/llm_kc_admin_api.cpp` | KoboldCpp model info/properties、config reload、Admin option 一覧、state の保存・読込・確認・消去。 |
| `Hermit/llm_llamacpp_runtime_api.cpp` | llama.cpp slots 一覧と cache 保存・復元・消去、Prometheus metrics/properties、apply-template endpoint 契約。 |
| `Hermit/llm_lora_api.cpp` | vLLM LoRA list/load/unload と SageMaker adapter 管理、llama.cpp LoRA 一覧・scale 設定の契約。 |
| `Hermit/llm_openai_model_api.cpp` | 対応 backend の OpenAI-compatible model list/detail endpoint と record 検証。 |
| `Hermit/llm_vllm_server_api.cpp` | vLLM server request/action の構築、option 正規化、API key 方針、HTTP 実行。action path 解決は `GetVllmServerActionTarget` に分離し、response 検証は validation TU に委譲する。 |
| `Hermit/llm_vllm_server_validation_internal.hpp` | vLLM server/Omni request-response contract validation private boundary。Config は forward declaration。 |
| `Hermit/llm_vllm_server_validation.cpp` | vLLM server action の response schema/status と Omni stage ID/ACK 契約の検証。 |
| `Hermit/llm_health_api.cpp` | vLLM liveness/readiness、llama.cpp health、Ollama root health、KoboldCpp `/ping` の request/response 契約。 |
| `Hermit/llm_server_internal.hpp` | Config と HTTP request 型を前方宣言する server health/action request header 検証の宣言。 |
| `Hermit/llm_server_internal.cpp` | server request header の共通検証と、不正な header 宣言を command-line error に変換する処理。 |
| `Hermit/llm_ollama_cloud_api.cpp` | Ollama local account profile の取得/signout/encoded key による disconnect、cloud usage/balance、hosted direct または local server proxy 経由の web search/fetch に関する request、authentication、query、response の契約検証。 |
| `Hermit/llm_native_conversation_api.cpp` | LM Studio native chat の通常・streaming 要求構築と入力検証を共有し、応答契約を検証する。 |
| `Hermit/llm_ollama_native_conversation_api.cpp` | Ollama native chat/generate request の構築、NDJSON streaming、request/response 契約の検証。 |
| `Hermit/llm_decisions_api.cpp` | LM Studio と vLLM Decisions の request/response 契約検証。 |
| `Hermit/llm_openai_responses_api.cpp` | OpenAI Responses の create/stream/compact、SSE event/lifecycle 検証、llama.cpp Responses/Chat Completions の input token 数計測、Ollama Responses compatibility。 |
| `Hermit/llm_anthropic_api.cpp` | Anthropic Messages request/response validation、共有 API と SSE streaming、Text Generation Web UI/Ollama compatibility、message token count。 |
| `Hermit/llm_system_one_api.cpp` | LM Studio、Ollama、vLLM の System One request validation、HTTP request construction と response contract validation。 |
| `Hermit/llm_task_api.cpp` | llama.cpp rerank と KoboldCpp JSON-to-grammar conversion。vLLM batch chat/rerank/pooling/classification/scoring/token generation は `llm_vllm_task_api.cpp` に分離。 |
| `Hermit/llm_vllm_task_api.cpp` | vLLM batch chat、rerank、pooling/classification/scoring、structured token-generation API の request/stream operation。 |
| `Hermit/llm_vllm_cohere_api.cpp` | vLLM Cohere Chat/Embed の request/response 検証と Cohere SSE streaming。 |
| `Hermit/llm_render_api.cpp` | vLLM OpenAI/Anthropic renderer・derenderer の request/response 契約。 |
| `Hermit/llm_embedding_api.cpp` | native、OpenAI-compatible、multimodal embedding API ごとの request/response 検証。 |
| `Hermit/llm_image_api.cpp` | vLLM-Omni OpenAI-compatible multi-image generation と file/ZIP response。segmentation/edit は `llm_vllm_omni_image_api.cpp`、KoboldCpp image operation は `llm_koboldcpp_image_api.cpp` に分離。 |
| `Hermit/llm_koboldcpp_image_api.cpp` | KoboldCpp OpenAI-compatible image generation/edit、interrogation/progress/result、Extras upscale/batch、response 検証と base64 image decode。 |
| `Hermit/llm_vllm_omni_image_api.cpp` | vLLM-Omni image segmentation/edit operation と JSON/multipart 検証、SSE streaming、image response decode。 |
| `Hermit/llm_image_multipart_internal.cpp` | image multipart の共通 field/file serialization と field name 検証。 |
| `Hermit/llm_image_multipart_internal.hpp` | KoboldCpp image multipart の field/file serialization helper 宣言。 |
| `Hermit/llm_image_catalog_api.cpp` | KoboldCpp A1111-compatible image option と upscaler/latent mode/model/LoRA/sampler/scheduler catalog の request/response 検証。 |
| `Hermit/llm_video_api.cpp` | vLLM-Omni video の async/sync generation、job list/status/delete、MP4 content、multipart upload、response decode。segmentation/depth 契約は `llm_video_contract_internal.cpp` に分離。 |
| `Hermit/file_read_limit_internal.hpp` | 動画入力の上限付き binary file reader 宣言。 |
| `Hermit/llm_video_contract_internal.cpp` | vLLM-Omni video segmentation/depth option と response 契約の検証。 |
| `Hermit/llm_video_contract_internal.hpp` | 動画 API の内部契約と multipart 検証の宣言。 |
| `Hermit/llm_video_bodies_api.cpp` | vLLM-Omni video bodies 推定、frame/intrinsics request 検証、body/keypoint/camera/rig response 検証、vertex NPZ decode、bodies multipart upload。 |
| `Hermit/llm_websocket_api.cpp` | 汎用 backend-api WebSocket の handshake、frame、session forwarding。 |
| `Hermit/llm_realtime_transcription_api.cpp` | llama.cpp/vLLM Realtime transcription の session 設定、PCM16 分割、event 順序、出力検証。 |
| `Hermit/llm_omni_speech_stream_api.cpp` | vLLM-Omni full-duplex speech の session 順序制御と segmented speech stream client。 |
| `Hermit/llm_video_stream_api.cpp` | vLLM-Omni video input streaming、video output session lifecycle、fragmented MP4 chunk framing と保存。 |
| `Hermit/llm_openpi_api.cpp` | vLLM-Omni OpenPI policy session、要求の検証・MessagePack 準備、NumPy ndarray/scalar marker 変換、深さ制限付き JSON response 正規化、handshake/infer/reset 順序、action capability/output shape 検証。 |
| `Hermit/llm_openpi_messagepack_internal.cpp` | OpenPI MessagePack serialization と、string のみの map key 正規化・64 MiB frame 上限を持つ深さ制限付き parse。 |
| `Hermit/llm_openpi_messagepack_internal.hpp` | OpenPI MessagePack encode/decode operation の内部宣言。 |
| `Hermit/llm_token_api.cpp` | Text Generation Web UI/llama.cpp/KoboldCpp/vLLM の tokenize/detokenize 要求構築と応答検証。内部の構築関数は通信せず request を返し、実行時は同じ関数を使用する。 |
| `Hermit/llm_tg_api.cpp` | Text Generation Web UI の billing usage/moderation/health/model admin/chat prompt/LoRA/token encode/decode API。 |
| `Hermit/llm_http_api.cpp` | 汎用 HTTP request/response execution と TG audio/billing response validation。Style-Bert-VITS2 Editor の検証は `sb_editor_api.cpp` へ委譲する。 |
| `Hermit/sb_editor_api.cpp` | Style-Bert-VITS2 Editor の JSON request schemas、version/G2P/normalize/model-list/user-dictionary response schemas、synthesis WAV、user dictionary mutation response validation。 |
| `Hermit/sb.cpp` | Style-Bert-VITS2 の音声生成 request、WAV response、G2P・model metadata・status response validation。 |
| `Hermit/llm_kc_mcp_api.cpp` | KoboldCpp MCP JSON-RPC `initialize`/`tools/list`/`tools/call` の request/response 検証。 |
| `Hermit/llm_generation_api.cpp` | llama.cpp Vertex AI prediction・completion/infill/chat control/resumable streams と KoboldCpp generation operations. |
| `Hermit/llm_http_request.cpp` | 汎用 HTTP request data construction、method/path/header/body validation、auth・timeout 設定。 |
| `Hermit/llm_http_stream_api.cpp` | 汎用 HTTP stream forwarding と TG/vLLM/Ollama OpenAI-compatible completion、llama.cpp versioned/unversioned OpenAI-compatible completion aliases、multipart typed requests 用 OpenAI Chat Completions SSE validation executor、llama.cpp router model SSE、vLLM diarized transcription SSE の契約検証。completion stream の `continuous_usage_stats` は vLLM で検証し、公式 schema が `include_usage` のみを定義する Text Generation Web UI/LM Studio/Ollama では request transport 前に拒否、KoboldCpp/llama.cpp では caller extension として転送する（per-frame usage は保証しない）。`stream_options` の usage boolean は `null` を `false` として扱う。 |
| `Hermit/public_http_adapter.hpp` | TCP executor と型消去 HTTP/stream executor を相互変換する internal adapter の宣言。実装は `public_http_adapter.cpp`。 |
| `Hermit/public_http_adapter.cpp` | TCP executor と型消去 HTTP API の互換変換、header/request 検証、status 処理と stream forwarding の実装。 |
| `Hermit/http_headers_internal.hpp` | HTTP と WebSocket の送信前に field 名、制御文字、認証 field の重複を検証する共通処理。 |
| `Hermit/transport_timeout_internal.hpp` | WinHTTP の timeout、buffer 長、Windows 文字列変換長の範囲処理。 |
| `Hermit/websocket_message_limit_internal.hpp` | WebSocket の受信蓄積前に上限と加算の安全性を検証する。 |
| `Hermit/public_websocket_message.cpp` | WebSocket message を stdout 用テキストまたは binary JSON 表現へ整形する。 |
| `Hermit/llm_speech_api.cpp` | llama.cpp/Ollama/KoboldCpp speech synthesis と KoboldCpp TTS create。llama.cpp native TTS は `llm_llamacpp_tts_api.cpp`、KoboldCpp/vLLM-Omni voice API は `llm_speech_voice_api.cpp`、vLLM-Omni synthesis/generation/batch は `llm_vllm_omni_speech_api.cpp` に委譲する。 |
| `Hermit/llm_speech_voice_api.cpp` | KoboldCpp speaker list と vLLM-Omni built-in/uploaded voice list、upload/delete contracts。 |
| `Hermit/llm_vllm_omni_speech_api.cpp` | SSE event 検証を含む vLLM-Omni speech create/stream、audio generation、batch の request/response 契約。 |
| `Hermit/llm_llamacpp_tts_api.cpp` | llama.cpp native TTS の JSON/multipart request validation、streaming と binary audio response validation。 |
| `Hermit/llm_music_api.cpp` | KoboldCpp music prepare/generate の JSON plan request と binary audio response validation。 |
| `Hermit/llm_audio_transcription_api.cpp` | TG/vLLM/KoboldCpp audio transcription/translation、KoboldCpp music transcription、llama.cpp native transcription、multipart/JSON/SSE audio response 検証。共通 audio JSON と vLLM transcription event validator を保持。 |
| `Hermit/llm_ollama_audio_transcription_api.cpp` | Ollama audio transcription/translation の HTTP/SSE request/response 契約。 |
| `Hermit/sd_gradio_api.hpp` | Gradio operation の typed executor API。Config、file、HTTP/WebSocket transport の完全定義を公開せず宣言する。 |
| `Hermit/sd_gradio_api.cpp` | Legacy Gradio `/config` schema、file serializers、multipart/queue WebSocket execution。共有 request builder と path/session validation も管理し、modern call は専用 TU へ委譲する。 |
| `Hermit/sd_gradio_api_internal.hpp` | Gradio modern/legacy transport をつなぐ private request builder、path/session helper、modern call 宣言。 |
| `Hermit/sd_gradio_api_call.cpp` | Gradio modern `/call` の input/file upload、SSE 完了通知、FileData output download。 |
| `Hermit/sd_api_request_internal.hpp` | Stable Diffusion generic request builder と Gradio path normalization の非公開翻訳単位境界。 |
| `Hermit/sd_api_request.cpp` | Generic request header/path/body validation と `HttpRequestData` 構築。 |
| `Hermit/stable_diffusion_webui.cpp` | Stable Diffusion WebUI の生成・API 操作と response validation。Gradio 操作は専用 `sd_gradio_api.cpp` に委譲する。 |
| `Hermit/cu_api.hpp` | ComfyUI HTTP request と reader 注入型管理 API の宣言。runtime 専用の管理 API は `cu_runtime_api.hpp` に置く。 |
| `Hermit/cu_upload_api.hpp` | ComfyUI image/file upload request の宣言。runtime orchestration の宣言は `cu_runtime_api.hpp` に置く。 |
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
| `Hermit/cli/command_line_text_generation.cpp` | Native/OpenAI-compatible/Responses/Anthropic generation options の CLI validation と request JSON への merge、OpenAI-compatible backend route/date 判定。 |
| `Hermit/cli/command_line_comfyui.cpp` | ComfyUI API action 群の CLI validation と Config dispatch。 |
| `Hermit/cli/command_line_comfyui_options_internal.hpp` | ComfyUI option schema と action registration の軽量 private boundary。Config と Boost.Program_options options_description は forward declaration。 |
| `Hermit/cli/command_line_comfyui_options.cpp` | ComfyUI prompt、HTTP/WebSocket、asset、model、userdata option schema と action-specific group registration。 |
| `Hermit/cli/command_line_network_options_internal.hpp` | 共通ネットワーク timeout option 登録の private boundary。 |
| `Hermit/cli/command_line_network_options.cpp` | HTTP/WebSocket の接続・要求 timeout option と値域 validation。 |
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
| `Hermit/cli/command_line_media.cpp` | images/videos command option の検証と Config dispatch。 |
| `Hermit/cli/command_line_request_options.cpp` | API create command が共有する request JSON model override。 |
| `Hermit/cli/command_line_models.cpp` | Text Generation Web UI、KoboldCpp、LM Studio、llama.cpp、vLLM、Ollama、Style-Bert-VITS2 の model list/show/lifecycle CLI validation と Config dispatch。 KoboldCpp Admin state actions も構成する。 |
| `Hermit/cli/command_line_ollama_service.cpp` | Ollama usage/balance、cloud status、account、blob、hosted/local web operation の CLI 検証と Config dispatch。 |
| `Hermit/cli/command_line_sb_editor.cpp` | Style-Bert-VITS2 Editor の version、text、synthesis、dictionary 操作を HTTP request 設定へ変換する private parser helper。 |
| `Hermit/cli/command_line_server.cpp` | KoboldCpp server shutdown API/properties、llama.cpp slots/metrics/properties、vLLM server operations の validation と Config dispatch。 |
| `Hermit/cli/command_line_stable_diffusion_api.cpp` | Stable Diffusion WebUI API action 群の CLI validation と Config dispatch。全 action と method/path/body rules を保持する。 |
| `Hermit/cli/command_line_options.cpp` | Boost.Program_options の共通 CLI/INI option schema と command-specific option group の選択。Text Generation Web UI/KoboldCpp generation・vLLM server/readiness・vLLM-Omni video・llama.cpp slot/stream/realtime speech・Ollama native generation・Stable Diffusion/Style-Bert-VITS2 generation・Stable Diffusion API・ComfyUI schema は専用 TU へ委譲する。vLLM-Omni full-duplex は `speech duplex` leaf に WebSocket events と response count を登録し、OpenPI policy session は `robot-policy session` leaf で request JSON と connection headers/auth を受け取る。ComfyUI generic request は `comfyui-api-method/path/options/body-file/content-type/headers/raw-response`、route prefix は `comfyui-api-prefix`。Style-Bert-VITS2 Editor dictionary update/delete は `style-bert-vits2-editor-word-id` を使う。SD の `stable-diffusion-api-show-response-headers` は generic request の応答 header を stderr へ表示する。 |
| `Hermit/cli/command_line_help_internal.hpp` | CLI usage/help renderer の private declaration。Boost.Program_options options_description は forward declaration。 |
| `Hermit/cli/command_line_help.cpp` | CLI の static usage guide と dynamic options_description を Nowide stdout へ描画する。 |
| `Hermit/string_utils.cpp` | 文字列変換・分割・URL 関連の共通処理。 |
| `Hermit/string_extra.cpp` | 追加の文字列整形・エンコード処理。 |
| `Hermit/log.cpp` | ログ出力とログレベル制御。console sink は error 未満を stderr に出し、error severity は file sink に送る。file sink 初期化失敗時は command-line 層が stderr sink へ切り替える。書込み・flush 失敗時は file stream が stderr へ切り替える。 |
| `Hermit/runtime_support.cpp` | 標準入力・日時 context の設定、filename sanitization、language identifier の拡張子変換。 |
| `Hermit/runtime_output_internal.hpp` | stream 出力の書込み・flush を検査し、失敗を IoException に分類する。stdout の最終 flush は CLI の例外境界で確認する。 |
| `Hermit/iteration.cpp` | seed 設定、generation/output、generation iteration を担当する。CLI command dispatch は `runtime_main.cpp` へ分離する。 |
| `Hermit/runtime_main.cpp` | CLI parse、backend handler 選択、HTTP/WebSocket executor の構成、wire inspect の固定 field 型要約と error boundary。parse 中の変換失敗を usage status 2、parse 内部 logic error と予期しない例外を70、runtime error を1に分類する。例外は安全な固定説明で stderr へ一度表示し、任意の `what()` や server/user-provided body は表示・記録しない。CLI parser は識別用の unknown-option 名だけを例外表示の限定例外として出力する。image/video handler 本体は delegated TU に委譲する。 |
| `Hermit/runtime_kc_image_dispatch.cpp` | KoboldCpp image upscale/batch、interrogation、progress/result/options、sampler/upscaler/model/scheduler 一覧の dispatch。image output filename も処理する。 |
| `Hermit/runtime_llm_image_dispatch.cpp` | KoboldCpp/vLLM-Omni image generation/edit/segmentation の dispatch と生成画像の保存。 |
| `Hermit/runtime_vllm_omni_video_dispatch.cpp` | vLLM-Omni video command dispatch、streaming output、depth/body result と video file の保存。video result 型と Nowide file stream 実装を runtime coordinator から分離する。 |
| `Hermit/main.cpp` | Windows エントリーポイント。 |
| `test/test_main.cpp` | Google Test runner の entry point。 |
| `test/test_adapter_prototype.cpp` | 公開登録前の仮想 embedding adapter を共有契約と注入 HTTP で検証する。production core は link しない。 |
| `test/test_core.cpp` | `hermit_test_core` executable に対する CMake module anchor。 |
| `test/core/foundation_cache.cpp` | `hermit_test_core` 内のプロセス内 LRU cache 契約。 |
| `test/core/foundation_cli.cpp` | `hermit_test_core` 内の CLI parser 契約。 |
| `test/core/foundation_context.cpp` | context ownership/inheritance と型付き value の `hermit_test_core` 契約。 |
| `test/core/foundation_media.cpp` | image loading と log severity mapping の `hermit_test_core` 契約。 |
| `test/core/foundation_modes.cpp` | 公開 command/backend mode と request target 変換の `hermit_test_core` 契約。 |
| `test/core/foundation_utilities.cpp` | string/value utility の `hermit_test_core` 契約。 |
| `test/core/config.cpp` | CLI/INI 設定 parse、scope 別 schema、設定優先順位の契約。 |
| `test/core/runtime.cpp` | generation/output orchestration、注入した transport/storage 境界、loopback runtime integration の契約。 |
| `test/core/cli.cpp` | CLI の一般的な parse/help 動作と backend 横断の command-line 設定契約。 |
| `test/core/cli_ollama.cpp` | Ollama model、cloud、account、blob、web command の CLI 契約。 |
| `test/core/cli_model_management.cpp` | LM Studio、llama.cpp、Text Generation Web UI、KoboldCpp の model 管理・metadata command 契約。 |
| `test/core/cli_generation_api.cpp` | backend text-generation、response、image、editor command の CLI request 設定契約。 |
| `test/core/cli_sampler_options.cpp` | backend 共通 sampler/generation option の値域、既定値、適用範囲の契約。 |
| `test/core/cli_multimodal.cpp` | backend health、audio、realtime、multimodal command の CLI 契約。 |
| `test/core/cli_vllm_server.cpp` | vLLM server action と server option の command-line 契約。 |
| `test/core/cli_stable_diffusion_api.cpp` | Stable Diffusion API と Gradio の CLI 契約。 |
| `test/core/cli_backend_api.cpp` | 汎用 backend HTTP、streaming、WebSocket、MCP の CLI 契約。 |
| `test/core/cli_comfyui.cpp` | ComfyUI typed command と option scope の契約。 |
| `test/core/cli_embeddings.cpp` | embedding、tokenize、detokenize、および関連する local LLM option の契約。 |
| `test/core/cli_option_contracts.cpp` | backend 共通 option 名と backend 間 option compatibility の契約。 |
| `test/core/cli_backend_contract.cpp` | CLI/INI の指定状態、wire field、移行時の差異と接続設定を検証する。 |
| `test/core/backend_contract_api.cpp` | 固定契約に基づく text・image・voice の変換、stream 終了、失敗を検証する。 |
| `test/core/fixtures/backend-contracts.json` | 上流資料への参照と代表操作の合成 request/response を保持する。live 互換性の証明には使わない。 |
| `test/core/text_api.cpp` | text backend API と request/response dispatch の integration 契約。 |
| `test/core/text_media.cpp` | text backend media、streaming、generation dispatch の integration 契約。 |
| `test/core/sd_vllm_api.cpp` | Stable Diffusion と vLLM API dispatch の integration 契約。 |
| `test/core/omni_comfyui_api.cpp` | vLLM-Omni と ComfyUI API dispatch の integration 契約。 |
| `test/core/comfyui_media_api.cpp` | ComfyUI media API dispatch の integration 契約。 |
| `test/core/loopback_http_server.hpp` | core dispatch integration test で共有する loopback HTTP test server。 |
| `test/core/loopback_accept.hpp` | public API と SDK の WebSocket loopback test が共有する期限付き accept。 |
| `test/core/dispatch_api.cpp` | CLI から HTTP dispatch と loopback 応答までの backend 横断回帰。 |
| `test/abi_layout.c` | C11 の静的検査で v1 の status、64-bit 構造体サイズと field offset を確認する。 |
| `test/core/websocket_test_support.hpp` | WebSocket frame parse、close-handshake response、client operation の待機時間制限 helper。 |
| `test/core/cli_test_support.hpp` | CLI parser test 翻訳単位が共有する最小限の引数・出力リダイレクト helper。 |
| `test/test_support.hpp` | テスト共通ヘルパー、出力リダイレクタ、Mock 型。 |
| `test/test_builtin.cpp` | builtin の依存性注入、公開 macro 名の登録と旧名拒否、引数数エラーの副作用前拒否、および LLM 専用 macro が backend 不在時に token counter / HTTP request を呼ばない契約のテスト。 |
| `test/test_parser.cpp` | parser の AST 構造、公開式評価、演算子優先順位と重複token境界、制御構文を含む非式構文の拒否、再帰展開・停止条件テスト。 |
| `test/test_filesystem.cpp` | filesystem のパス、拡張子、MIME 変換テスト。 |
| `test/test_llm.cpp` | LLM の純粋な Markdown・項目リスト変換テスト。 |
| `test/test_cu.cpp` | ComfyUI multipart 要求生成、Asset API CRUD/tag/hash/scanner/export request と response contract、queue/control/history/object-info/models/embeddings/extensions/features/upload-image/upload-mask/view/metadata、WebSocket event stream、mounted/static frontend route family と custom-node arbitrary route の method/path/raw body/Content-Type forwarding、および共通 session request 構築 contract tests。 |
| `test/test_sb.cpp` | Style-Bert-VITS2 の URL・transport・WAV/G2P/model/status response schema contract tests。 |
| `test/test_stable_diffusion_webui.cpp` | Stable Diffusion WebUI の要求生成・PNG パラメーター・HTTP method/path/header/raw body・binary response・generic response streaming/WebSocket message・Gradio `/info` schema、`/reset` response、built-in route family forwarding、caller-serialized custom component values、file upload/HTTP/queue 契約テスト。 |
| `test/test_tcp.cpp` | TCP transport 注入・Content-Type からの text/binary response 判定テスト。 |
| `test/test_public_api.cpp` | 型消去 HTTP/stream/WebSocket transport adapter と公開 API executor の契約テスト。 |
| `test/test_llm_backend.cpp`、`test/llm_backend/*.cpp` | `hermit_test_llm_backend` の anchor と backend 別の要求・応答、streaming、音声・画像、管理操作および共通モック契約のテスト。GTest の suite・case 名は分割後も維持する。 |
| `CMakeLists.txt` | C++20 library/application target と個別 test module target を定義するビルド構成。 |
| `scripts/check_cli_option_inventory.cmake` | source option 名と `CLI_OPTION_INVENTORY.md`、source 宣言と inventory の重複名、直接 Config binding、認識済み test reference を検査し、backend API 台帳と DEVELOPMENT_PLAN の件数 gate を読み込む launcher 用 CMake script。 |
| `scripts/check_backend_api_inventory.cmake` | backend API operation ID の重複を拒否し、退役重複行を除いた現行 operation 数・保留数と、API/CLI別・合計の作業 unit 数が DEVELOPMENT_PLAN と一致するか検査する。 |
| `scripts/check_runtime_dispatch_coverage.cmake` | HTTP dispatch 条件と runtime main・委譲先の handler 参照にある command mode を双方向に照合する launcher 用 CMake script。構文上の参照を検査し、実行時の到達性は回帰テストで確認する。 |
| `scripts/suggest-affected-tests.ps1` | 変更パスから Windows の対象テストと gate の実行候補を表示する。未知のパスでは全体テストを推奨する。 |
| `scripts/compare-backend-schema.ps1` | ローカルの OpenAPI JSON を比較し、追加・削除・変更された JSON path を表示する。上流資料の差分調査に使う。 |
| `scripts/measure-backend-change.ps1` | 指定 revision と作業ツリーの差分を production、test、script、資料に分けて集計する。 |
| `scripts/measure-backend-dependencies.ps1` | GCC の生成済み依存ファイルから header ごとの production 翻訳単位数を集計する。 |
| `scripts/compare-backend-registration.ps1` | 指定 revision と現行の登録箇所を仮想追加用の anchor で比較する。実ファイルは変更しない。 |
| `scripts/minimize-contract-json.ps1` | 障害例から指定した JSON field だけを抽出する。出力は共有前に機密情報がないか確認する。 |
| `tools/evaluate_results.cjs` / `tools/test_evaluate_results.cjs` | 保存済み結果の型・条件・状態と任意の測定値を比較する。Node.js の決定的 test は CLI の終了状態も検証する。fixture は `tools/fixtures/` に置く。 |
| `Makefile` | Unix Makefiles または MinGW Makefiles generator を指定する入口。検出論理 thread 数の整数半分−1（最低1 job）を上限に並列化し、ccache launcher と既存 CMake build tree の差分依存判定を利用する。MSYS2 の launcher path は CMake cache と同じ形式に正規化し、設定不一致による不要な再configureを避ける。 |
| `bootstrap-toolchain.ps1` / `bootstrap-posix-toolchain.sh` | Windows またはPOSIXのpackage managerからbuild toolchainと依存を取得し、Makefile targetを呼び出すbootstrap入口。Windows は `pacman -Q` で必要 package の不足を確認してから system update を行い、照会エラーは不足と区別して終了する。POSIXでは `bash` から実行する。 |

## ヘッダー依存関係

CMake target は toolchain の既定設定を使用します。compiler 固有の intermediate file、debug information、link settings は CMake generator と toolchain file が管理します。

ヘッダーは、共通型、設定型、機能 API の順に依存する構成です。実装 `.cpp` は原則として担当機能の API ヘッダーを起点に参照します。公開 aggregate header は互換入口として残し、production source は必要な機能 header を直接 include します。完全型が不要な境界では前方宣言・opaque type を使い、重い include と template 定義を最小の header/TU に隔離して差分 compile の波及を抑えます。方針の詳細は [`CODE_STYLE.md`](CODE_STYLE.md) を参照してください。

依存関係は Make 記法の `ターゲット: 依存先` で表記します。

```make
types.hpp: errors.hpp value.hpp context.hpp
context.hpp: errors.hpp value.hpp boost/variant.hpp
errors.hpp: <filesystem> <exception> <string> boost/system/error_code.hpp boost/current_function.hpp boost/exception/all.hpp boost/stacktrace.hpp
lru.hpp: context.hpp <string> <string_view> boost/multi_index_container.hpp boost/multi_index/hashed_index.hpp boost/multi_index/sequenced_index.hpp
lru_impl.hpp: lru.hpp <string> <string_view>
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
image_archive_internal.hpp: <cstddef> <cstdint> <string_view> <unordered_set> boost/endian/conversion.hpp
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

各 C++ source の直接 `#include` を1行ずつ列挙します。推移依存とは区別し、include の追加・削除・移動時にこの一覧を同期します。依存関係は Make 記法の `ターゲット: 依存先` で表記します。

```make
builtin_environment.cpp: builtin.hpp templates.hpp boost/nowide/cstdlib.hpp
builtin_expand.cpp: builtin.hpp config.hpp parser.hpp
builtin_input.cpp: builtin.hpp boost/date_time/posix_time/posix_time.hpp boost/nowide/iostream.hpp boost/predef.h <iterator> <locale> <sstream> <io.h> <unistd.h>
builtin_llm.cpp: builtin.hpp errors.hpp llm_api.hpp config.hpp string_utils.hpp templates.hpp
builtin_path.cpp: builtin.hpp templates.hpp <filesystem> <functional> <string>
builtin_registry.cpp: builtin.hpp errors.hpp
builtin.cpp: <cstdint> <filesystem> <iterator> <limits> <locale> <sstream> <string> boost/lexical_cast.hpp builtin.hpp config.hpp errors.hpp filesystem.hpp string_utils.hpp templates.hpp
cli/command_line_backend_api.cpp: <string> boost/nowide/iostream.hpp command_line_backend_api_internal.hpp config.hpp text_backend_catalog.hpp
cli/command_line_backend_management.cpp: <optional> <string> boost/nowide/iostream.hpp boost/program_options/variables_map.hpp command_line_backend_management_internal.hpp config.hpp text_backend_catalog.hpp
cli/command_line_comfyui_options.cpp: <charconv> <string> <string_view> <vector> boost/program_options.hpp command_line_comfyui_options_internal.hpp config.hpp string_utils.hpp
cli/command_line_comfyui.cpp: <string> boost/nowide/iostream.hpp nlohmann/json.hpp command_line_comfyui_internal.hpp config.hpp
cli/command_line_generation_backend_options.cpp: <cmath> <string> <string_view> <vector> boost/program_options.hpp nlohmann/json.hpp command_line_generation_backend_options_internal.hpp config.hpp string_utils.hpp
cli/command_line_generation.cpp: <array> <cmath> <exception> <string> <string_view> <vector> boost/nowide/iostream.hpp boost/program_options.hpp command_line_generation_internal.hpp config.hpp string_utils.hpp text_backend_catalog.hpp
cli/command_line_help.cpp: boost/nowide/iostream.hpp boost/program_options.hpp command_line_help_internal.hpp
cli/command_line_legacy_generation_options.cpp: <string> <string_view> <vector> boost/program_options.hpp boost/algorithm/string.hpp command_line_legacy_generation_options_internal.hpp config.hpp string_utils.hpp
cli/command_line_llamacpp_session_options.cpp: <cstdint> <limits> <string> <string_view> <vector> boost/any.hpp boost/program_options.hpp command_line_llamacpp_session_options_internal.hpp config.hpp
cli/command_line_llm_task.cpp: <optional> <string> boost/nowide/iostream.hpp boost/program_options/variables_map.hpp nlohmann/json.hpp command_line_llm_task_internal.hpp command_line_api_options_internal.hpp config.hpp text_backend_catalog.hpp
cli/command_line_media_routes.cpp: <optional> <string> <string_view> boost/nowide/iostream.hpp boost/program_options/variables_map.hpp nlohmann/json.hpp command_line_media_internal.hpp command_line_api_options_internal.hpp config.hpp
cli/command_line_media.cpp: <string> <string_view> boost/nowide/iostream.hpp boost/program_options/variables_map.hpp nlohmann/json.hpp cli/command_line_api_options_internal.hpp config.hpp
cli/command_line_models.cpp: command_line_models_internal.hpp <string> boost/nowide/iostream.hpp boost/program_options/variables_map.hpp config.hpp text_backend_catalog.hpp
cli/command_line_ollama_generation_options.cpp: <cmath> <string> boost/program_options.hpp config.hpp command_line_ollama_generation_options_internal.hpp
cli/command_line_ollama_service.cpp: <algorithm> <string> <string_view> boost/nowide/iostream.hpp boost/program_options.hpp command_line_ollama_service_internal.hpp config.hpp http.hpp
cli/command_line_options.cpp: <charconv> <cmath> <string> <string_view> <vector> boost/program_options.hpp nlohmann/json.hpp command_line.hpp command_line_network_options_internal.hpp command_line_legacy_generation_options_internal.hpp command_line_comfyui_options_internal.hpp command_line_generation_backend_options_internal.hpp command_line_llamacpp_session_options_internal.hpp command_line_ollama_generation_options_internal.hpp command_line_stable_diffusion_api_options_internal.hpp command_line_vllm_server_options_internal.hpp command_line_vllm_video_options_internal.hpp config.hpp log.hpp string_utils.hpp
cli/command_line_network_options.cpp: <limits> <string> boost/program_options.hpp command_line_network_options_internal.hpp config.hpp
cli/command_line_request_options.cpp: <string_view> boost/nowide/iostream.hpp boost/program_options/variables_map.hpp nlohmann/json.hpp cli/command_line_api_options_internal.hpp config.hpp
cli/command_line_sb_editor.cpp: <string> boost/nowide/iostream.hpp boost/program_options.hpp nlohmann/json.hpp command_line_sb_editor_internal.hpp config.hpp filesystem.hpp
cli/command_line_server.cpp: <algorithm> <cstdint> <limits> <string> <string_view> boost/nowide/iostream.hpp boost/program_options.hpp nlohmann/json.hpp command_line_server_internal.hpp config.hpp
cli/command_line_stable_diffusion_api_options.cpp: <string> <string_view> <vector> boost/program_options.hpp config.hpp command_line_stable_diffusion_api_options_internal.hpp
cli/command_line_stable_diffusion_api.cpp: <exception> <new> <stdexcept> <string> boost/nowide/iostream.hpp boost/program_options/variables_map.hpp nlohmann/json.hpp config.hpp command_line_stable_diffusion_api_internal.hpp
cli/command_line_text_api.cpp: <optional> <string> boost/nowide/iostream.hpp boost/program_options/variables_map.hpp command_line_text_api_internal.hpp command_line_api_options_internal.hpp command_line_text_generation_internal.hpp config.hpp
cli/command_line_text_generation.cpp: <chrono> <cstddef> <string> <string_view> <vector> boost/nowide/iostream.hpp boost/program_options.hpp nlohmann/json.hpp command_line.hpp config.hpp text_backend_catalog.hpp
cli/command_line_vllm_server_options.cpp: <cmath> <string> <string_view> <vector> boost/program_options.hpp config.hpp command_line_vllm_server_options_internal.hpp
cli/command_line_vllm_video_options.cpp: <string> <string_view> <vector> boost/program_options.hpp config.hpp command_line_vllm_video_options_internal.hpp
cli/command_line.cpp: <algorithm> <charconv> <cmath> <filesystem> <fstream> <memory> <optional> <string> <string_view> <utility> <vector> boost/nowide/iostream.hpp boost/program_options.hpp nlohmann/json.hpp command_line.hpp command_line_help_internal.hpp cli/command_line_api_options_internal.hpp cli/command_line_generation_internal.hpp cli/command_line_backend_api_internal.hpp cli/command_line_backend_management_internal.hpp cli/command_line_comfyui_internal.hpp cli/command_line_llm_task_internal.hpp cli/command_line_media_internal.hpp cli/command_line_models_internal.hpp cli/command_line_ollama_service_internal.hpp cli/command_line_sb_editor_internal.hpp cli/command_line_server_internal.hpp cli/command_line_stable_diffusion_api_internal.hpp cli/command_line_text_api_internal.hpp cli/command_line_text_generation_internal.hpp config.hpp filesystem.hpp log.hpp string_utils.hpp text_backend_catalog.hpp
cli/request_json_input.cpp: <algorithm> <array> <charconv> <cstdint> <filesystem> <fstream> <istream> <new> <stdexcept> <string> <string_view> <utility> <vector> boost/nowide/iostream.hpp boost/nowide/fstream.hpp nlohmann/json.hpp config.hpp filesystem.hpp json_object_keys_internal.hpp cli/request_json_input_internal.hpp
core.cpp: <algorithm> <string> core.hpp templates.hpp lru_impl.hpp text_backend_catalog.hpp
cu_asset_api.cpp: <algorithm> <cctype> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp cu_asset_api_internal.hpp cu_manage_validation_internal.hpp
cu_generation.cpp: <chrono> <string> <string_view> <thread> <vector> boost/url.hpp nlohmann/json.hpp errors.hpp config.hpp cu_generation_api.hpp cu_websocket_api.hpp log.hpp public_http_adapter.hpp tcp.hpp
cu_manage_api_response.cpp: <stdexcept> <string> nlohmann/json.hpp config.hpp cu_asset_api_internal.hpp cu_manage_api_internal.hpp public_http_api.hpp
cu_manage_api.cpp: <algorithm> <cctype> <filesystem> <stdexcept> <string> <string_view> <utility> <vector> boost/url.hpp nlohmann/json.hpp errors.hpp filesystem.hpp cu_api.hpp cu_asset_api_internal.hpp cu_manage_api_internal.hpp cu_manage_asset_api_internal.hpp cu_manage_validation_internal.hpp http.hpp log.hpp public_http_adapter.hpp string_utils.hpp
cu_manage_asset_api.cpp: <algorithm> <cctype> <filesystem> <ios> <stdexcept> <string> <string_view> <utility> <vector> boost/url.hpp config.hpp cu_api.hpp cu_asset_api_internal.hpp cu_manage_asset_api_internal.hpp http.hpp cu_manage_validation_internal.hpp
cu_manage_validation.cpp: <algorithm> <cctype> <stdexcept> <string> <string_view> boost/url.hpp cu_manage_validation_internal.hpp
cu_output.cpp: <algorithm> <chrono> <filesystem> <ios> <string> <vector> boost/url.hpp errors.hpp filesystem.hpp config.hpp cu_output_api.hpp cu_websocket_api.hpp http.hpp public_http_adapter.hpp runtime.hpp tcp.hpp
cu_websocket.cpp: <algorithm> <cctype> <chrono> <iterator> <stdexcept> <string> <string_view> <vector> boost/nowide/iostream.hpp boost/url.hpp nlohmann/json.hpp config.hpp cu_websocket_api.hpp filesystem.hpp http.hpp public_http_api.hpp public_websocket_adapter.hpp string_utils.hpp
cu.cpp: <algorithm> <chrono> <cctype> <cstdint> <filesystem> <iomanip> <ios> <random> <sstream> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp errors.hpp cu_manage_validation_internal.hpp filesystem.hpp cu_upload_api.hpp http.hpp log.hpp public_http_adapter.hpp string_utils.hpp tcp.hpp
file_read_limit_internal.hpp: <cstddef> <filesystem> <optional> <string>
filesystem.cpp: filesystem.hpp file_read_limit_internal.hpp config.hpp builtin.hpp string_utils.hpp errors.hpp log.hpp runtime.hpp boost/nowide/fstream.hpp boost/range/algorithm.hpp <iterator> <array>
iteration.cpp: <chrono> <iostream> <random> <filesystem> <stdexcept> <string> <string_view> <vector> boost/nowide/args.hpp builtin.hpp config.hpp filesystem.hpp cu_generation_api.hpp sb_runtime_api.hpp sd_runtime_api.hpp sd_tcp_api.hpp llm_tcp_api.hpp log.hpp lru.hpp public_http_adapter.hpp runtime.hpp text_backend_catalog.hpp
llm_anthropic_api.cpp: <algorithm> <cctype> <chrono> <cstddef> <cstdint> <stdexcept> <string> <string_view> <utility> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_audio_transcription_api.cpp: <algorithm> <cctype> <chrono> <cstddef> <cstdint> <filesystem> <ios> <new> <stdexcept> <string> <string_view> <utility> nlohmann/json.hpp config.hpp generation_json_internal.hpp errors.hpp filesystem.hpp llm_audio_internal.hpp llm_api.hpp llm_http_api_internal.hpp stream_buffer_internal.hpp token_usage_internal.hpp public_http_api.hpp string_utils.hpp
llm_chat_output.cpp: <algorithm> <array> <cctype> <cstdint> <filesystem> <iomanip> <ios> <locale> <ostream> <sstream> <stdexcept> <string_view> <string> <utility> boost/date_time/posix_time/posix_time.hpp boost/nowide/iostream.hpp nlohmann/json.hpp builtin.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_json_api.hpp llm_tcp_api.hpp json_object_keys_internal.hpp log.hpp string_utils.hpp templates.hpp
llm_decisions_api.cpp: <algorithm> <chrono> <string> <utility> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_embedding_api.cpp: <algorithm> <chrono> <cstddef> <cstdint> <string> <string_view> <utility> <vector> nlohmann/json.hpp json_object_keys_internal.hpp config.hpp backend_operation_contract.hpp result_index_internal.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp token_usage_internal.hpp public_http_api.hpp
llm_generation_api.cpp: <algorithm> <cctype> <chrono> <cstddef> <stdexcept> <string> <string_view> <utility> boost/url.hpp nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_health_api.cpp: <chrono> <cmath> <stdexcept> <string> <string_view> <utility> boost/url.hpp nlohmann/json.hpp config.hpp errors.hpp http.hpp llm_api.hpp llm_server_internal.hpp public_http_api.hpp
llm_http_api.cpp: <filesystem> <ios> <stdexcept> <string> <string_view> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_http_request.cpp: <algorithm> <cctype> <chrono> <cstddef> <filesystem> <ios> <stdexcept> <string> <string_view> <utility> boost/url.hpp nlohmann/json.hpp config.hpp filesystem.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_http_stream_api.cpp: <algorithm> <cctype> <cstddef> <cstdint> <filesystem> <ios> <limits> <stdexcept> <string> <string_view> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_image_api.cpp: <algorithm> <chrono> <cctype> <cmath> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp string_utils.hpp
llm_image_catalog_api.cpp: <algorithm> <chrono> <stdexcept> <string> <utility> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_image_multipart_internal.cpp: <algorithm> <cctype> <filesystem> <string> <string_view> errors.hpp llm_image_multipart_internal.hpp
llm_kc_admin_api.cpp: <algorithm> <chrono> <cstdint> <limits> <new> <stdexcept> <string_view> <string> <utility> boost/container/flat_map.hpp nlohmann/json.hpp model_action_json_internal.hpp config.hpp generation_json_internal.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_kc_mcp_api.cpp: <chrono> <filesystem> <ios> <stdexcept> <string> <string_view> <utility> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_koboldcpp_image_api.cpp: <algorithm> <chrono> <cctype> <cmath> <filesystem> <stdexcept> <string> <string_view> <utility> <vector> boost/url/url.hpp nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp llm_image_multipart_internal.hpp public_http_api.hpp string_utils.hpp
llm_llamacpp_model_api.cpp: <algorithm> <array> <chrono> <string> <string_view> <utility> boost/url.hpp nlohmann/json.hpp backend_operation_contract.hpp model_action_json_internal.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_llamacpp_runtime_api.cpp: <algorithm> <chrono> <cstdint> <stdexcept> <string> <string_view> <utility> <vector> boost/url.hpp nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_llamacpp_tts_api.cpp: <algorithm> <cctype> <chrono> <cstdint> <filesystem> <ios> <stdexcept> <string> <string_view> <utility> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_lora_api.cpp: <algorithm> <chrono> <cstdint> <new> <stdexcept> <string_view> <string> <utility> boost/url.hpp nlohmann/json.hpp model_action_json_internal.hpp config.hpp generation_json_internal.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp path_segment_internal.hpp
llm_model_api.cpp: <algorithm> <chrono> <cstdint> <string> <string_view> <utility> <vector> boost/url.hpp nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_music_api.cpp: <algorithm> <cctype> <chrono> <filesystem> <ios> <stdexcept> <string> <utility> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_native_conversation_api.cpp: <chrono> <cstddef> <stdexcept> <string> <string_view> <utility> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_ollama_audio_transcription_api.cpp: <algorithm> <cctype> <cstddef> <stdexcept> <string> <string_view> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_audio_internal.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_ollama_cloud_api.cpp: <algorithm> <chrono> <cstddef> <cstdint> <string> <string_view> <utility> boost/url.hpp nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp http.hpp public_http_api.hpp
llm_ollama_model_api.cpp: <algorithm> <chrono> <cstddef> <cstdint> <filesystem> <ios> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_ollama_native_conversation_api.cpp: <algorithm> <cctype> <chrono> <cstddef> <cstdint> <stdexcept> <string> <string_view> <utility> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_omni_speech_stream_api.cpp: <algorithm> <cctype> <chrono> <cstddef> <cstdint> <iterator> <mutex> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp string_utils.hpp
llm_openai_model_api.cpp: <algorithm> <chrono> <string> <utility> boost/url.hpp nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_openai_responses_api.cpp: <chrono> <cstdint> <stdexcept> <string> <string_view> <utility> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_openpi_api.cpp: <cstddef> <cstdint> <limits> <new> <set> <stdexcept> <string_view> <string> <utility> <vector> nlohmann/json.hpp config.hpp generation_json_internal.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp llm_openpi_messagepack_internal.hpp string_utils.hpp
llm_openpi_messagepack_internal.cpp: <cstddef> <cstdint> <stdexcept> <string_view> <vector> boost/endian/conversion.hpp boost/archive/iterators/binary_from_base64.hpp boost/archive/iterators/transform_width.hpp nlohmann/json.hpp llm_openpi_messagepack_internal.hpp
llm_realtime_transcription_api.cpp: <algorithm> <cstddef> <filesystem> <ios> <stdexcept> <string> <string_view> boost/url.hpp nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp string_utils.hpp
llm_render_api.cpp: <algorithm> <chrono> <cstddef> <string> <utility> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_server_internal.cpp: <stdexcept> config.hpp errors.hpp llm_server_internal.hpp public_http_api.hpp
llm_speech_api.cpp: <algorithm> <cctype> <chrono> <cmath> <cstddef> <filesystem> <ios> <stdexcept> <string> <string_view> <utility> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_audio_internal.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp string_utils.hpp
llm_speech_voice_api.cpp: <algorithm> <cctype> <chrono> <cstddef> <filesystem> <ios> <stdexcept> <string> <string_view> <utility> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_audio_internal.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_system_one_api.cpp: <algorithm> <chrono> <cstdint> <string> <utility> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_task_api.cpp: <algorithm> <cctype> <chrono> <cstddef> <cstdint> <string> <string_view> <utility> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_text_processing.cpp: <string> <string_view> llm_api.hpp log.hpp
llm_tg_api.cpp: <algorithm> <chrono> <cmath> <cstddef> <string> <string_view> <utility> boost/url.hpp nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_token_api.cpp: <algorithm> <chrono> <cstdint> <string> <string_view> <utility> nlohmann/json.hpp json_object_keys_internal.hpp backend_operation_contract.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_video_api.cpp: <algorithm> <cctype> <chrono> <filesystem> <ios> <stdexcept> <string> <string_view> <utility> <vector> boost/url/url.hpp nlohmann/json.hpp config.hpp generation_json_internal.hpp errors.hpp filesystem.hpp llm_api.hpp llm_video_contract_internal.hpp llm_video_types.hpp llm_http_api_internal.hpp public_http_api.hpp path_segment_internal.hpp string_utils.hpp
llm_video_bodies_api.cpp: <algorithm> <array> <cctype> <chrono> <cmath> <cstdint> <filesystem> <ios> <limits> <map> <set> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp config.hpp generation_json_internal.hpp errors.hpp filesystem.hpp llm_api.hpp llm_video_types.hpp llm_video_contract_internal.hpp llm_http_api_internal.hpp public_http_api.hpp string_utils.hpp
llm_video_contract_internal.cpp: <algorithm> <cctype> <filesystem> <cmath> <cstdint> <limits> <set> <string> <string_view> <vector> boost/container/flat_set.hpp nlohmann/json.hpp config.hpp generation_json_internal.hpp errors.hpp llm_video_contract_internal.hpp string_utils.hpp
llm_video_stream_api.cpp: <algorithm> <chrono> <cmath> <cstdint> <filesystem> <ios> <limits> <optional> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp string_utils.hpp
llm_vllm_cohere_api.cpp: <algorithm> <cctype> <chrono> <cstddef> <cstdint> <string> <string_view> <utility> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm_vllm_omni_image_api.cpp: <algorithm> <chrono> <cctype> <cmath> <cstdint> <filesystem> <ios> <limits> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp llm_image_multipart_internal.hpp public_http_api.hpp string_utils.hpp
llm_vllm_omni_speech_api.cpp: <algorithm> <cctype> <chrono> <cmath> <cstddef> <cstdint> <exception> <limits> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp string_utils.hpp
llm_vllm_server_api.cpp: <algorithm> <array> <chrono> <cstdint> <limits> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp config.hpp errors.hpp llm_api.hpp llm_server_internal.hpp llm_vllm_server_validation_internal.hpp public_http_api.hpp
llm_vllm_server_validation.cpp: <algorithm> <cstdint> <limits> <stdexcept> <string> <string_view> <vector> nlohmann/json.hpp config.hpp errors.hpp llm_vllm_server_validation_internal.hpp public_http_api.hpp
llm_vllm_task_api.cpp: <algorithm> <cctype> <chrono> <cstddef> <cstdint> <string> <string_view> <utility> nlohmann/json.hpp config.hpp generation_json_internal.hpp errors.hpp llm_api.hpp llm_http_api_internal.hpp stream_buffer_internal.hpp public_http_api.hpp result_index_internal.hpp
llm_websocket_api.cpp: <algorithm> <cctype> <chrono> <cstddef> <filesystem> <ios> <iterator> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp llm_api.hpp llm_http_api_internal.hpp public_http_api.hpp
llm.cpp: <algorithm> <chrono> <ios> <stdexcept> <string> <string_view> <utility> <vector> boost/beast/http.hpp boost/nowide/iostream.hpp nlohmann/json.hpp builtin.hpp config.hpp filesystem.hpp llm_http_api_internal.hpp llm_tcp_api.hpp log.hpp public_http_adapter.hpp runtime.hpp string_utils.hpp tcp.hpp
log.cpp: log.hpp errors.hpp filesystem.hpp value.hpp boost/log/core.hpp boost/log/attributes.hpp boost/log/expressions.hpp boost/log/sinks.hpp boost/log/sinks/text_file_backend.hpp boost/log/sources/severity_logger.hpp boost/log/support/date_time.hpp boost/log/utility/setup/console.hpp boost/log/utility/setup/file.hpp boost/shared_ptr.hpp boost/make_shared.hpp boost/nowide/fstream.hpp <iostream>
main.cpp: runtime.hpp
parser_expression_operators.cpp: <limits> <vector> parser_visitor_impl.hpp parser_evaluation_internal.hpp
parser_visitors.cpp: <optional> <string> parser_visitor_types.hpp parser_evaluation_internal.hpp builtin.hpp log.hpp
parser.cpp: <memory> <sstream> <string> <string_view> parser.hpp parser_internal.hpp parser_grammar_impl.hpp parser_evaluation_internal.hpp builtin.hpp errors.hpp log.hpp
platform/posix/public_curl_adapter.cpp: public_http_adapter.hpp platform/platform_http_adapter.hpp <algorithm> <charconv> <cctype> <chrono> <cstdint> <exception> <limits> <memory> <stdexcept> <string> <string_view> <type_traits> <utility> <vector> curl/curl.h platform/posix/curl_runtime.hpp
platform/posix/public_curl_websocket_adapter.cpp: <algorithm> <array> <charconv> <cctype> <cerrno> <chrono> <cstdint> <functional> <limits> <memory> <new> <optional> <poll.h> <stdexcept> <string> <string_view> <utility> <vector> curl/curl.h curl/websockets.h public_websocket_adapter.hpp platform/posix/curl_runtime.hpp tcp.hpp
platform/windows/public_websocket_adapter.cpp: <algorithm> <array> <atomic> <chrono> <cstdint> <exception> <memory> <mutex> <stdexcept> <string> <thread> <utility> <vector> public_websocket_adapter.hpp platform/windows/windows_api.hpp <winhttp.h>
platform/windows/public_winhttp_adapter.cpp: <algorithm> <array> <cctype> <chrono> <cstdint> <memory> <stdexcept> <string> <string_view> <utility> <vector> public_http_adapter.hpp platform/platform_http_adapter.hpp <Windows.h> <winhttp.h>
public_http_adapter.cpp: <algorithm> <array> <cctype> <charconv> <cstdint> <limits> <map> <optional> <set> <stdexcept> <string> <utility> <vector> boost/beast/version.hpp nlohmann/json.hpp public_http_adapter.hpp http_headers_internal.hpp platform/platform_http_adapter.hpp errors.hpp backend_failure_internal.hpp json_object_keys_internal.hpp
public_websocket_message.cpp: <string> nlohmann/json.hpp public_websocket_adapter.hpp string_utils.hpp
runtime_kc_image_dispatch.cpp: <filesystem> <ios> <string> <string_view> <vector> boost/nowide/iostream.hpp config.hpp filesystem.hpp llm_api.hpp runtime_kc_image_dispatch.hpp
runtime_llm_image_dispatch.cpp: <filesystem> <ios> <string> <string_view> <vector> boost/nowide/iostream.hpp config.hpp filesystem.hpp llm_api.hpp runtime_llm_image_dispatch.hpp
runtime_main.cpp: <exception> <iostream> <stdexcept> boost/exception/diagnostic_information.hpp boost/nowide/iostream.hpp builtin.hpp command_line.hpp config.hpp filesystem.hpp cu_generation_api.hpp cu_runtime_api.hpp cu_websocket_api.hpp sb_runtime_api.hpp sd_runtime_api.hpp sd_gradio_api.hpp sd_tcp_api.hpp llm_tcp_api.hpp log.hpp lru.hpp public_http_adapter.hpp public_websocket_adapter.hpp runtime.hpp runtime_kc_image_dispatch.hpp runtime_llm_image_dispatch.hpp runtime_vllm_omni_video_dispatch.hpp string_utils.hpp
runtime_support.cpp: <algorithm> <regex> <string> <string_view> boost/algorithm/string.hpp builtin.hpp runtime.hpp value.hpp
runtime_vllm_omni_video_dispatch.cpp: <filesystem> <ios> <stdexcept> <string> <string_view> <utility> <vector> boost/nowide/fstream.hpp boost/nowide/iostream.hpp config.hpp filesystem.hpp file_read_limit_internal.hpp llm_api.hpp llm_video_contract_internal.hpp llm_video_types.hpp public_websocket_adapter.hpp runtime_vllm_omni_video_dispatch.hpp runtime_output_internal.hpp
sb_editor_api.cpp: <array> <cmath> <stdexcept> <string> <string_view> nlohmann/json.hpp config.hpp llm_http_api_internal.hpp public_http_api.hpp
sb.cpp: <algorithm> <cctype> <chrono> <cstdint> <stdexcept> <string> <string_view> <utility> nlohmann/json.hpp filesystem.hpp config.hpp sb_api.hpp http.hpp public_http_adapter.hpp tcp.hpp
sd_api_request.cpp: <algorithm> <cctype> <chrono> <filesystem> <map> <stdexcept> <string> <string_view> <utility> boost/url.hpp nlohmann/json.hpp config.hpp filesystem.hpp public_http_api.hpp sd_api_request_internal.hpp
sd_gradio_api_call.cpp: <algorithm> <charconv> <cctype> <filesystem> <iterator> <optional> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp config.hpp filesystem.hpp public_http_api.hpp sd_gradio_api_internal.hpp string_utils.hpp
sd_gradio_api.cpp: <algorithm> <charconv> <cctype> <chrono> <filesystem> <iterator> <optional> <random> <stdexcept> <string> <string_view> <utility> <vector> nlohmann/json.hpp config.hpp filesystem.hpp public_http_api.hpp sd_api_request_internal.hpp sd_gradio_api.hpp sd_gradio_api_internal.hpp string_utils.hpp
sd_tcp_api.cpp: <chrono> <filesystem> <ios> <string> <string_view> nlohmann/json.hpp config.hpp errors.hpp filesystem.hpp log.hpp public_http_adapter.hpp sd_api.hpp sd_tcp_api.hpp string_utils.hpp
stable_diffusion_webui.cpp: <algorithm> <cctype> <chrono> <filesystem> <ios> <iterator> <sstream> <stdexcept> <string> <string_view> <utility> boost/url.hpp nlohmann/json.hpp config.hpp sd_api.hpp filesystem.hpp log.hpp errors.hpp string_utils.hpp public_http_api.hpp sd_api_request_internal.hpp
string_extra.cpp: llm_tcp_api.hpp config.hpp filesystem.hpp tcp.hpp public_http_adapter.hpp media_config.hpp string_utils.hpp value.hpp errors.hpp log.hpp <chrono> <stdexcept>
string_utils.cpp: <algorithm> <array> <cstddef> <stdexcept> boost/archive/iterators/binary_from_base64.hpp boost/archive/iterators/base64_from_binary.hpp boost/archive/iterators/transform_width.hpp string_utils.hpp config.hpp platform.hpp platform/windows/windows_api.hpp
tcp.cpp: tcp.hpp errors.hpp log.hpp <array> <stdexcept> boost/beast/version.hpp
```

### 残存する集約責務と依存

| 実装 | 現状 | 追加分割を保留する理由 |
| --- | --- | --- |
| `builtin.cpp` | 組み込み macro の型変換、ファイル読み込み、token-count による文字列切り出し、JSON escaping、random/choice helper | path・environment・input・LLM macro は専用 TU へ分離済み。残る helper に追加分割を要する計測根拠はない。 |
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
| `core.cpp` | `core.hpp`, `templates.hpp`, `lru_impl.hpp` | 基盤 API、コンテキスト、値変換、モード変換を実装。LRU のインメモリテンプレート実体を参照する。 |
| `parser.cpp` | 標準ヘッダー + `parser.hpp` + `parser_internal.hpp` + `parser_grammar_impl.hpp` + `parser_evaluation_internal.hpp` + builtin/errors/log API | Spirit grammar 構築と非テンプレート AST 評価境界を参照する。評価 visitor 実装は別翻訳単位へ分離。 |
| `parser_visitors.cpp` | `parser_visitor_types.hpp`, `parser_evaluation_internal.hpp`, `builtin.hpp`, `log.hpp` | AST node・placeholder・macro evaluation visitor。演算子 template 実装を include せず、真偽評価と operator dispatch は専用 TU に委譲する。`templates_core.hpp` は visitor type header の内部依存。 |
| `parser_expression_operators.cpp` | `parser_visitor_impl.hpp`, `parser_evaluation_internal.hpp`, `<limits>`, `<vector>` | 代入・論理・比較・算術・prefix/suffix operator の式評価と Boost.Variant visitor instantiation、および visitor が共有する operator implementation を所有する。 |
| `llm.cpp` | `llm_http_api_internal.hpp`, `llm_tcp_api.hpp`, `public_http_adapter.hpp`, `config.hpp`, `filesystem.hpp`, `builtin.hpp`, `string_utils.hpp`, `tcp.hpp`, `log.hpp`, `runtime.hpp`, Boost.Beast, Boost.Nowide, nlohmann/json | completion request、token count、TCP 互換 executor。 |
| `llm_chat_output.cpp` | `llm_api.hpp`, `llm_json_api.hpp`, `llm_tcp_api.hpp`, `config.hpp`, `filesystem.hpp`, `builtin.hpp`, `string_utils.hpp`, `log.hpp`, `errors.hpp`, `templates.hpp`, Boost.DateTime/Nowide, nlohmann/json | multimodal chat message の構築、会話履歴の保存、chat output。 |
| `llm_text_processing.cpp` | `llm_api.hpp`, `log.hpp`, `<string>`, `<string_view>` | response の区間 marker 除去。 |
| `stable-diffusion-webui.cpp` | `config.hpp`, `sd_api.hpp`, `filesystem.hpp`, `log.hpp`, `errors.hpp`, `string_utils.hpp`, `public_http_api.hpp`, Boost.URL | Stable Diffusion request composition と typed/raw HTTP execution を担当する。Generic API request builder、Gradio execution、従来 TCP compatibility overload は各専用 TU へ分け、aggregate `generation.hpp` と Beast/TCP transport adapter を実装依存から除外する。 |
| `sd_tcp_api.cpp` | `config.hpp`, `filesystem.hpp`, `sd_api.hpp`, `sd_tcp_api.hpp`, `tcp.hpp`, `log.hpp`, `errors.hpp`, `string_utils.hpp`, nlohmann/json | Stable Diffusion の旧 TCP request executor overload と既定 TCP transport adapter を担当する。 |

上記は責務と依存が現時点で凝集している。さらなる分割は内部 API 再設計を伴うため、差分ビルド計測で効果が確認できる場合に行う。

依存方向は、原則として `共通型 → 設定型 → 機能 API → 実装` とし、機能ヘッダーから実装 `.cpp` をインクルードしません。

すべての分割ヘッダーは専用の include guard を持ちます。Windows 固有 API は `platform/windows/` に隔離し、共通 `platform.hpp` は OS 検出だけを提供します。CLI の実装と private helper は `Hermit/cli/` にまとめ、公開の `command_line.hpp` は共通 include root に残します。
