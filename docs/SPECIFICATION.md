# Hermit 技術仕様書

この文書は、現行の `Hermit/Hermit.hpp`、機能別の `Hermit/*.cpp`、`README.md` から実装済みの振る舞いを整理したものです。コードと README に差がある場合は、実装を現行動作の根拠として記載し、差分を末尾にまとめています。バックエンド固有の全パラメーターは数が多いため、実行時の `--help` と実装中のオプション定義を詳細な一覧として扱います。

## 概要

Hermit は、ローカルまたはネットワーク上の生成 AI サーバーを CLI から利用する Windows 向けアプリケーションです。テキスト、画像、音声の生成、プロンプト内のマクロ評価、反復・段階生成、生成結果のファイル保存を行います。HTTP/HTTPS の JSON 通信、トークン数の問い合わせ、プロセス制御などを実装しています。

実装は名前空間と責務ごとの `.cpp` に分割されています。実装のコンパイルは `Hermit/HermitLib.vcxproj` に集約し、アプリケーションと test は同じ `HermitLib.lib` を参照します。ソリューションでも Hermit と test が HermitLib に依存する順序を明示しています。

`Hermit.vcxproj` はヘッダーを `<ClInclude>` として列挙せず、`$(MSBuildProjectDirectory)` を追加インクルードディレクトリとして使用します。ヘッダーは実装ソースから直接参照され、プロジェクト項目の重複管理を避けます。

Windows API を使用するファイルだけが `Windows.h` をインクルードします。インクルード前に `WIN32_LEAN_AND_MEAN`、`STRICT`、`NOMINMAX` を設定し、インクルード後に `IN`、`OUT`、`NEAR`、`FAR` を解除して、マクロ汚染を翻訳単位内に限定します。Windows API を使用しない分割ファイルには Windows ヘッダーや関連する前処理を置きません。

ビルド要件は Visual Studio 2026 Community の C++ ビルド環境、vcpkg の MSBuild 連携、C++20 です。必要な Installer コンポーネントはルートの `.vsconfig` からインポートします。依存ライブラリはルートの `vcpkg.json` に Boost と Google Test を宣言し、`Hermit/Hermit.vcxproj`、`Hermit/HermitLib.vcxproj`、`test/test.vcxproj` の各プロジェクトで manifest mode を有効にしています。各プロジェクトは `vcpkg.props` と `vcpkg.targets` を標準の MSBuild 拡張としてインポートするため、ビルド時に manifest の依存関係が自動復元され、Boost と Google Test のインクルードパス・リンク設定が反映されます。各プロジェクトの `VCPkgLocalAppDataDisabled` は Visual Studio の user-wide vcpkg import を抑止し、project-local import と重複しないようにします。この solution のビルドに `vcpkg integrate install` は必要ありません。初回の依存復元にはネットワーク接続が必要です。

Boost または Google Test の C1083 が発生した場合は、依存パッケージの内容を直接確認・編集せず、各 `.vcxproj` の `VcpkgRoot` 解決、`vcpkg.props`（`Microsoft.Cpp.props` 後）、`vcpkg.targets`（`Microsoft.Cpp.targets` 後）の条件付きインポートと、Visual Studio 18 Developer 環境の `where msbuild` 結果を確認します。インポート追加後、Release x64 の `/t:Rebuild` で3プロジェクトのヘッダー解決とリンク成功を確認済みです。

ビルド高速化のため、実装は機能単位の翻訳単位に分割し、両プロジェクトで MSVC のマルチプロセッサーコンパイル（`MultiProcessorCompilation`）を有効にしています。HermitLib は `/MP` と `/Z7`（翻訳単位へデバッグ情報を埋め込み）を使用し、並列 CL 実行時の共有 PDB マネージャー競合を避けつつ、リンク時の PDB 生成を維持します。MSBuild 実行時は `/m` を指定するとプロジェクト間の並列ビルドも利用できます。各プロジェクトの中間生成物は `$(SolutionDir)$(Platform)\$(Configuration)\obj\$(MSBuildProjectName)\`、リンク時 PDB はプロジェクト別の明示パスへ分離します。LTCG を有効にする `test` の Release x64 では `UseLibraryDependencyInputs=false` を明示し、HermitLib の静的ライブラリをリンク入力として使用します。

Hermit アプリと `test` の Release x64 は full LTCG（`/LTCG`）を使用します。Hermit アプリで incremental LTCG（`/LTCG:incremental`）を使うと、更新した HermitLib オブジェクトの差分リンクで LNK1103 が再現しました。`Hermit.vcxproj` に `UseLinkTimeCodeGeneration` を明示して非 incremental LTCG に統一し、PDB と LTCG を維持したまま、異なる翻訳単位の差分リンク2回で成功を確認しています。`test` の Release x64 では `UseLibraryDependencyInputs=false` を明示し、HermitLib の静的ライブラリをリンク入力として使用します。

通常のビルド・テスト検証は差分ビルド（`/t:Build`）を優先します。`/t:Rebuild` は、ツールチェーン・生成先の変更、依存関係の破損、またはクリーン状態の再現が必要な場合に限って実行します。

## コーディング規約

- C++20 と `.editorconfig` の書式を使用し、文字コードは UTF-8、改行は LF、インデントはスペース 4 個とします。
- C++ の型、関数、変数、メンバー、名前空間、列挙子、定数、マクロは Google C++ Style Guide の命名規則に従います。未適用コードは修正箇所で段階的に適用し、命名変更だけを目的に無関係な箇所へ変更を広げません。公開 CLI オプションと同じ INI key は小文字 kebab-case を使い、ドット・アンダースコア・大文字を区切りに用いません。名前を変更するときに旧名の互換 alias は設けず、旧表記を拒否します。C++ 命名規則の段階適用は [ISS-038](ISSUES.md) で追跡します。
- ローカル変数、定数、メンバー初期化は一様初期化 (`{}`) を優先します。単純な初期化宣言も、型推論や代入が必要な場合を除き、可能な限り `=` ではなく `{}` を使用します。
- `=` は再代入、コピー代入、ラムダのキャプチャ、既定引数、マクロ言語の代入など、宣言時の一様初期化が適さない場面に限定します。
- 狭窄変換をコンパイル時に検出できる一様初期化の利点を維持し、暗黙変換が必要な場合は意図を明示します。
- 新規コードだけでなく、既存コードを変更する範囲でも規約違反を増やさず、単純な宣言を変更する場合は `{}` へ統一します。
- Windows API を使用するソースだけが `Windows.h` を参照し、`WIN32_LEAN_AND_MEAN`、`STRICT`、`NOMINMAX` と汎用マクロの undef によって汚染範囲を局所化します。

Release x64 のフルビルド実測値は **5分02.94秒** です。測定条件は Visual Studio 18 Developer 環境、`Hermit.sln`、`/t:Rebuild /m:1`、`Configuration=Release`、`Platform=x64`、`_CL_=/Bt+` です。ログは[`build-profile/release-x64-parser-boundary-2026-11-26.log`](../build-profile/release-x64-parser-boundary-2026-11-26.log)に記録しています。依存関係復元状態、ツールセット、ホスト負荷が変わった場合は再測定します。

parser grammar と visitor のテンプレート境界は分割済みで、c1xx 合計は変更前54.34秒から32.31秒へ約40.6%短縮しました。残るビルド時間の課題は [`build-profile/README.md`](../build-profile/README.md) と [`ISSUES.md`](ISSUES.md) で追跡します。リンク設定やPDB生成は維持します。

## ファイル構成

| ファイル | 概要 |
| --- | --- |
| `Hermit/Hermit.hpp` | 公開型、設定、名前空間 API、テンプレート実装、共通マクロを定義するヘッダー。 |
| `Hermit/errors.hpp` | PascalCase の Hermit 例外階層、`ThrowException` / `ThrowNestedException` と Boost error_info 型別名。HTTP 実装の Boost.Beast 型は公開せず、Boost.System のエラーコードと整数ステータスを使用。 |
| `Hermit/value.hpp` | 透過コンテナ別名、`StringHash`、`StringMap` / `StringViewMap` / unordered 版の文字列キー用コンテナ。 |
| `Hermit/platform.hpp` | Windows API の最小インクルードと汎用マクロ隔離。 |
| `Hermit/context.hpp` | 値型、マクロ値参照、実行コンテキスト（MakePushed）、GetOrThrow / GetOptional template helper、トークン数結果型。 |
| `Hermit/llm_types.hpp` | LLM バックエンド共通インターフェース（GetRequestForCompletions / ParseResponseForCompletions / GetRequestForTokenCount / ParseResponseForTokenCount / GetRequestForChatCompletions / ParseResponseForChatCompletions / GetMaxTokens / GetTruncationLength）と生成モード。 |
| `Hermit/command_line.hpp` | CLI 解析 API と `ParseResult` の軽量宣言。Boost.Program_options/Describe は実装境界へ限定。 |
| `Hermit/command_line_models_internal.hpp` | 複数 backend の models command と KoboldCpp Admin state command configuration helper の private 宣言。 |
| `Hermit/command_line_ollama_service_internal.hpp` | Ollama cloud/account/blob/web command parser helper の private 宣言。 |
| `Hermit/command_line_sb_editor_internal.hpp` | Style-Bert-VITS2 Editor parser helper の private 宣言。 |
| `Hermit/command_line_server_internal.hpp` | server action parser helper の private 宣言。 |
| `Hermit/command_line_sd_api_internal.hpp` | Stable Diffusion API command parser helper の private 宣言。 |
| `Hermit/app_types.hpp` | 実行モードの列挙型 `CommandMode` と共通 `Item` を定義する。 |
| `Hermit/string_utils.hpp` | `Base64Encode` / `UnescapeString` など文字列、Base64、エスケープ、トークン処理 API。prompt truncation は token-count callback を受け取れる。 |
| `Hermit/filesystem.hpp` | `ReadFileToString` / `WriteFile` などのファイル入出力、パス解決、画像 MIME 変換 API。`FileReader` / `FileWriter` callback で読み書きの最終パスと mode を受け取る。 |
| `Hermit/tcp.hpp` | `Tcp` transport 型と HTTP request/response/callback alias、TCP 接続、HTTP リクエスト、タイムアウト API。注入 transport を含む HTTP response status の検証境界。応答 body は最大128 MiBに制限する。 |
| `Hermit/types.hpp` | 共通型ヘッダー。例外、値型、コンテキストを束ねる安定した入口。 |
| `Hermit/aux_config.hpp` | PNG パラメーターとサーバープロセス設定型。 |
| `Hermit/llm_config.hpp` | LLM 接続先、backend 名、生成、モデル一覧・embeddings API path、Ollama blob digest・hosted/local web API target、会話、推論設定、llama.cpp Realtime PCM sample rate、vLLM process checkpoint drain mode と Elastic EP request options。 |
| `Hermit/media_config.hpp` | Style-Bert-VITS2 `SbParameters` は server/editor 接続、音声設定、output と editor dictionary word UUID を保持する。ComfyUI `CuParameters` と画像情報型 `ImageInfo` は ComfyUI 設定、filesystem `FileReader` による画像/userdata/API body 読込注入境界、generic HTTP/WebSocket/API path 設定を保持する。 |
| `Hermit/sd_config.hpp` | Stable Diffusion のモード・共通・txt2img・img2img 設定型、生成 request の追加 JSON fields、API action/options/response header 表示、Gradio API info/queue status/reset/dependency index/API name/file input/output directory/session/path prefix。img2img 専用 seed resize 値は `-1` を既定値とし、未指定時は共通値を使う。 |
| `Hermit/tg_kc_config.hpp` | text-generation-webui、KoboldCpp、OpenAI 互換 LLM server、Ollama native API の設定型（`TgParameters`、`KcParameters`、`AdetailerParameters`、`AlwaysOnScripts` など）・要求応答 adapter。 |
| `Hermit/config.hpp` | 全バックエンド設定を束ねる実行時構成型 `Config`。ログレベルは Boost.Log 非依存の `log::SeverityLevel` で保持する。 |
| `Hermit/builtin.hpp` | PascalCase の組み込み macro callback、macro context、file reader / environment / process runner / generated・summary LLM HTTP executor の注入 API。登録される macro key は外部文法として小文字を維持する。 |
| `Hermit/http.hpp` | URL パラメーター設定テンプレート `UrlParamsSetter`。 |
| `Hermit/llm.hpp` | `Completions` / `ChatCompletions`、`ListModels`、OpenAI-compatible `ListOpenaiModels` / `GetOpenaiModel`、llama.cpp / Ollama OpenAI-compatible speech、TG audio transcription、Ollama native chat/generate JSON/NDJSON streaming and System One、Ollama account/cloud-status/model-recommendation/health/blob/web-search/web-fetch operations、llama.cpp chat-template application / completion control / LoRA management / rerank / audio transcription and Realtime transcription, Ollama と vLLM の audio transcription/translation multipart API・Realtime transcription / rerank / pooling / classification / score / generative scoring / renderer / derenderer / LoRA management / Cohere Embed API、embedding・model lifecycle・汎用 HTTP streaming（file reader 注入 overload を含む）・WebSocket handshake/frame/session API、段落、コードブロック処理 API。 |
| `Hermit/generation.hpp` | `Make*Request` / `SendRequest` 系の Stable Diffusion・Style-Bert-VITS2・ComfyUI 生成 API、progress/interrogate/control/generic HTTP・raw streaming・任意 route WebSocket・Gradio function API、モデル一覧・更新・状態・G2P・音声取得 API、ComfyUI queue/control/history/object-info/upload/WebSocket event API・`GeneratedFileInfo`・PascalCase WebSocket callback alias・HTTP/HTTP stream/file reader/binary storage 注入境界を公開。 |
| `Hermit/log.hpp` | `StringToSeverityLevel`、`CreateStream` / `InitLogCout` / `InitLogFile` / `InitLog`、ログマクロ、差し替え可能なログ stream factory。sink・書式実装ヘッダーは `.cpp` に限定。 |
| `Hermit/log_types.hpp` | Boost.Log に依存しない `SeverityLevel` 型と kPascalCase 列挙子。実行時設定が保持するログレベル境界。 |
| `Hermit/runtime.hpp` | `SetPhaseVariables` / `Iterate`、seed、process launch/termination、差し替え可能な port connector・process launcher・process terminator・生成物 writer・SD/SB HTTP executor と画像 reader、アプリケーション実行 API。 |
| `Hermit/core.hpp` | コマンド・モード変換、`ValueToString` / `ValueReferenceToString`、基盤処理の公開宣言。 |
| `Hermit/png.hpp` | `png_text` 名前空間の PNG tEXt `ExtractParameters` API。 |
| `Hermit/app_types.hpp` | 段落項目とアプリケーション実行モード（Anthropic Messages/count-tokens、Ollama account/cloud status/model recommendations/health check/Responses compaction/tool-calling chat、OpenAI-compatible model list/detail、model list/info、vLLM task/render/derender API commands、embeddings、Tokenize、汎用 HTTP request/stream/WebSocket handshake、Stable Diffusion の定型 API・汎用 request/stream/WebSocket、ComfyUI queue/control/history/object-info/WebSocket event command を含む）。 |
| `Hermit/lru.hpp` | トークン数 LRU キャッシュ型 `LruCache` と `GetTokens` / `ToFile` / `FromFile` API。 |
| `Hermit/lru_impl.hpp` | LRU のテンプレート実体と CBOR ファイル永続化。設定・filesystem・ログに依存する非公開実装境界。reader/writer callback で保存と復元を差し替え可能。 |
| `Hermit/templates.hpp` | 乱数、unwrap、値変換、variant 取得の共通テンプレート。 |
| `Hermit/templates_core.hpp` | parser など軽量な翻訳単位が利用する unwrap／型特性の最小テンプレート。重いログ・変換依存を持たない。 |
| `Hermit/parser_types.hpp` | Boost.Spirit parser の PascalCase AST 型と kPascalCase 演算子 enum、Fusion 適応定義。単独・複合代入ASTは演算子を保持し、実験用statement variant ruleで使用する。 |
| `Hermit/parser.hpp` | parser の文法記号、文法テンプレート、MakeGrammarHandle / Parse / EvaluateRecursive / Evaluate API、単独・複合代入で共用する非テンプレート演算子適用境界。`Config` は前方宣言で参照する。 |
| `Hermit/parser_grammar_impl.hpp` | Boost.Spirit の属性変換と document grammar 構築の実装定義。`parser.cpp` のみが参照する。 |
| `Hermit/parser_visitor_impl.hpp` | AST 評価 visitor と演算子テンプレートの実装定義。`parser_visitors.cpp` のみが参照する。 |
| `Hermit/parser_evaluation_internal.hpp` | parser と visitor の間の非テンプレート `evaluate_ast` 内部宣言。 |
| `Hermit/parser_internal.hpp` | Spirit grammar rule と symbol の内部宣言、および実験的 statement parser API。 |
| `Hermit/core.cpp` | 設定値、コンテキスト、LRU キャッシュ、マクロなどの基盤処理。 |
| `Hermit/parser.cpp` | プロンプト・フェーズ・マクロの解析処理。式演算子の評価、実験的prefix/postfix更新を含む。 |
| `Hermit/parser_visitors.cpp` | AST 評価 visitor と実験的 statement 評価の実装（通常ビルドの公開経路から切り離し）。 |
| `Hermit/parser_grammar_symbols.hpp` | Spirit 文法の symbol 型の完全定義。 |
| `Hermit/parser_lexical_rules.hpp` | 字句・基本値 rule の component。 |
| `Hermit/parser_primary_macro_rules.hpp` | primary／macro rule の component。lexical component を参照する。 |
| `Hermit/parser_unary_postfix_rules.hpp` | unary／postfix rule の component。primary／macro component を参照する。 |
| `Hermit/parser_arithmetic_comparison_rules.hpp` | 算術・比較・論理 rule の component。unary／postfix component を参照する。 |
| `Hermit/parser_assignment_document_rules.hpp` | conditional／document と実験的 statement rule の component。Stage 1式statement、Stage 2単独代入、Stage 3複合代入、Stage 4複合文、Stage 5 if/else、Stage 6 while、Stage 7増減式を専用実験flagで構築する。Stage 8は専用flagで全statement構文を統合し、実験構成128/128 testsで検証済み。通常構成ではstatement全体のruleを構築せず、公開grammarは式placeholderのみ。 |
| `Hermit/public.hpp` | `ExpandMacro` の軽量な公開 API 宣言。`Config` と `Context` は前方宣言し、重い実装ヘッダーに依存しない。 |
| `Hermit/legacy.hpp` | 既存 `Hermit.hpp` の互換用集約ヘッダー。 |
| `Hermit/llm_http_api_internal.hpp` | LLM HTTP translation units 用の内部 request builder と backend request validation 宣言。public API ではない。 |
| `Hermit/public_types.hpp` | Beast 型を公開しない LLM／HTTP 型消去境界。`HttpMethod`、`HttpRequestData`、`HttpResponseData`、`HttpExecutor`、`HttpStreamExecutor`、WebSocket handshake/message/session executor、message source/handler、`LlmBackend` などの公開型と GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS の HTTP method、Content-Type、binary response metadata、response header pairs、timeout、authorization、追加 request headers、secure transport、stream callback、wait/storage callback を定義する。 |
| `Hermit/public_http_adapter.hpp` / `.cpp` | 既存 Tcp executor と型消去 HTTP 境界の内部 adapter。EnsureSuccess / MakeHttpRequestData / MakeHttpRequest / MakeHttpExecutor / MakeHttpStreamExecutor / MakeTcpExecutor が応答と request を変換し、2xx HTTP status を検証し、headers と逐次 response chunks を伝達する。`http://` / `https://` scheme を接続先から解釈し、HTTPS は secure executor へ振り分ける。 |
| `Hermit/public_winhttp_adapter.cpp` | WinHTTP による HTTPS request / streaming transport。OS の既定証明書検証を使い、通常 HTTP の Beast/TCP adapter から分離する。 |
| `Hermit/public_websocket_adapter.hpp` / `.cpp` | Beast 型を公開せず、handshake-only executor、bounded text-frame executor、duplex session executor を提供する adapter。session executor は JSON event/audio frame の送信と受信を同時に進め、注入 source と handler を呼び出す。接続先・route・認証・追加 headers・timeout を適用し、handshake adapter の graceful close も request timeout 内に完了させる。 |
| `test/test_public_api.cpp` | 軽量公開 API と型消去契約、HTTP response header 保持、loopback WebSocket Upgrade/close adapter の互換性テスト。 |
| `docs/PARSER_TEMPLATE_BOUNDARY.md` | parser の内部 API、Spirit 文法、評価 visitor のテンプレート境界設計。 |
| `docs/DEVELOPMENT_KNOWLEDGE.md` | Qi属性伝播・AST実験・依存注入テストで得た観測、採否、根拠をID付き表形式で管理する知見台帳。 |
| `docs/DEVELOPMENT_PLAN.md` | 要求別の進捗、横断的な実行順、保留中の決定を管理する計画の正本。 |
| `docs/MACRO_STRATEGY.md` | 公開マクロ機能の拡張凍結、Hermit runtime context を軸にした価値判定、外部 script への段階移行方針。 |
| `docs/MACRO_PARSER_REDEVELOPMENT.md` | マクロ parser の実験段階と通常公開構文との境界。製品機能の方針は `MACRO_STRATEGY.md` を参照。 |
| `docs/REQUIREMENTS.md` | ユーザー承認済みの宣言的要求と受け入れ条件を記録する正本。 |
| `docs/BACKEND_WEB_API_COVERAGE.md` | REQ-005 の公式バックエンド API 操作、実装・テスト対応、版・拡張差分を追跡する台帳。 |
| `README.md` | 日本語の利用者向け導入・実行例。冒頭リンクから README の言語を切り替える。 |
| `docs/README/en/README.md` | 英語の利用者向け導入・実行例。 |
| `docs/IDENTIFIERS.md` | 要求、課題、parser段階、開発知見で使う固定IDの形式と採番規則。 |
| `build-profile/parser-template-boundary-2026-11-27.csv` / `.svg` | parser と visitor の `/Bt+` frontend/backend 比較値と図。 |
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
| `Hermit/llm.cpp` | Completions/Chat Completions、token count、段落・会話履歴、Markdown code block と reasoning 処理。 |
| `Hermit/llm_model_api.cpp` | backend model list/detail、OpenAI-compatible model list/detail、served-model/LoRA list・dynamic LoRA load/unload、KoboldCpp Admin config reload、llama.cpp model load/unload/download/delete・slot status/prompt-cache actions、Ollama version/cloud status/model recommendations/model lifecycle/blob API、LM Studio model lifecycle API。 |
| `Hermit/llm_server_api.cpp` | Ollama root health check、vLLM liveness/readiness/version/Prometheus metrics・SageMaker invocation/ping・Elastic EP scaling/status・development server controls/cache reset・process checkpoint lifecycle・token-generation request abort。vLLM server action path resolution is isolated in `GetVllmServerActionTarget`; response status and action-specific payload contracts are isolated in `ValidateVllmServerActionResponse`, preserving action contracts. |
| `Hermit/llm_ollama_cloud_api.cpp` | Ollama local account profile/signout、cloud usage/balance、hosted direct and local-server-proxied web search/fetch request, authentication, query, and response contract validation. |
| `Hermit/llm_conversation_api.cpp` | LM Studio native/OpenAI-compatible/REST v0 chat・Responses・Decisions・Jev System One、llama.cpp OpenAI Responses/Chat Completions input token counting、Ollama native generate/chat/System One、OpenAI Responses create/compact と共有 Anthropic Messages API（TG の JSON/SSE response contract と Ollama compatibility request/response validation を含む）、vLLM Decisions・System One と共有 Anthropic message token count。 |
| `Hermit/llm_task_api.cpp` | vLLM batch chat・rerank・pooling・classification・score・generative scoring・token generation・Cohere Embed API、llama.cpp rerank、および KoboldCpp JSON-to-grammar conversion. |
| `Hermit/llm_render_api.cpp` | vLLM OpenAI/Anthropic renderer and derenderer request/response contracts. |
| `Hermit/llm_embedding_api.cpp` | Backend-specific embedding request/response validation for native, OpenAI-compatible, and multimodal embedding APIs. |
| `Hermit/llm_image_api.cpp` | KoboldCpp OpenAI-compatible image generation and multipart image-edit request/response validation and base64 PNG decoding. |
| `Hermit/llm_token_api.cpp` | KoboldCpp/vLLM tokenization and detokenization request/response validation. |
| `Hermit/llm_tg_api.cpp` | Text Generation Web UI moderation/health/model admin/chat prompt/LoRA/token encode/decode API。 |
| `Hermit/llm_http_api.cpp` | 汎用 HTTP request/response execution、TG audio/billing response validation、Style-Bert-VITS2 Editor の JSON request schemas、version/G2P/normalize/model-list/user-dictionary read response schemas、synthesis WAV、user dictionary mutation response validation. |
| `Hermit/llm_kc_mcp_api.cpp` | KoboldCpp MCP JSON-RPC `initialize`/`tools/list`/`tools/call` request/response validation. |
| `Hermit/llm_generation_api.cpp` | llama.cpp Vertex AI prediction・completion/infill/chat control/resumable streams と KoboldCpp generation operations. |
| `Hermit/llm_http_request.cpp` | 汎用 HTTP request data construction、method/path/header/body validation、auth・timeout 設定。 |
| `Hermit/llm_http_stream_api.cpp` | 汎用 HTTP stream forwarding と TG/vLLM/Ollama OpenAI-compatible completion、llama.cpp versioned/unversioned OpenAI-compatible completion aliases、multipart typed requests 用 OpenAI Chat Completions SSE validation executor、llama.cpp router model SSE、vLLM diarized transcription SSE の契約検証。 |
| `Hermit/llm_speech_api.cpp` | llama.cpp/Ollama/KoboldCpp speech synthesis、KoboldCpp TTS voice list、TG/vLLM/Ollama/KoboldCpp audio transcription、KoboldCpp music prepare/generate/transcribe、llama.cpp native TTS/transcription、vLLM transcription/translation multipart と JSON response validation、vLLM transcription chunk/diarized・translation Chat Completions SSE と Ollama transcription/translation SSE contracts。 |
| `Hermit/llm_websocket_api.cpp` | 汎用 WebSocket handshake/frame/session API と llama.cpp/vLLM realtime transcription sessions。 |
| `Hermit/sd.cpp` | Stable Diffusion の画像生成要求、定型 API および汎用 JSON/raw HTTP request・response streaming・任意 route WebSocket・Gradio file upload、HTTP/queue 呼び出し、iterator reset。 |
| `Hermit/sb.cpp` | Style-Bert-VITS2 の音声生成要求、WAV response header、G2P mora/tone pair、model metadata と status response の schema validation。 |
| `Hermit/cu.cpp` | ComfyUI の画像・userdata upload と汎用 API request 作成。専用操作に加えて `comfy request` の任意 HTTP method/path/raw body/header/content type を転送する。`--cu-api-prefix` による legacy / `/api` duplicate route の選択と、既に `/api` で始まる target の二重 prefix 防止を行う。Generic `/internal/...` route は alias を持たない frontend sub-app のため `/api` prefix を付加しない。 |
| `Hermit/cu_generation.cpp` | ComfyUI prompt 送信と生成完了待機、generated-file metadata 取得。 |
| `Hermit/cu_output.cpp` | 生成画像の保存先検証と binary response storage。 |
| `Hermit/cu_websocket.cpp` | ComfyUI `/ws` / `/api/ws` event receive と arbitrary route の generic WebSocket text frame send/receive。汎用 route の method/path/header/timeout 構築も担当する。 |
| `Hermit/command_line.cpp` | CLI/INI の parsing、general command routing、設定後処理。models と Stable Diffusion API command groups は backend 別の private helper 翻訳単位へ委譲する。 |
| `Hermit/command_line_models.cpp` | Text Generation Web UI、KoboldCpp、LM Studio、llama.cpp、vLLM、Ollama、Style-Bert-VITS2 の model list/show/lifecycle CLI validation と Config dispatch。 KoboldCpp Admin state actions も構成する。 |
| `Hermit/command_line_ollama_service.cpp` | Ollama usage/balance, cloud status, account, blob, hosted/local web operations の CLI validation と Config dispatch。 |
| `Hermit/command_line_sb_editor.cpp` | Style-Bert-VITS2 Editor の version、text、synthesis、dictionary 操作を HTTP request 設定へ変換する private parser helper。 |
| `Hermit/command_line_server.cpp` | server start/stop、llama.cpp slots/metrics/properties、vLLM server operations の validation と Config dispatch。 |
| `Hermit/command_line_sd_api.cpp` | Stable Diffusion WebUI API action 群の CLI validation と Config dispatch。全 action と method/path/body rules を保持する。 |
| `Hermit/command_line_options.cpp` | Boost.Program_options の CLI/INI option schema と default/notifier 定義。ComfyUI generic request は `cu-api-method/path/options/body-file/content-type/headers/raw-response`、route prefix は `cu-api-prefix`。Style-Bert-VITS2 Editor dictionary update/delete は `sb-editor-word-id` を使う。SD の `sd-api-show-response-headers` は generic request の応答 header を stderr へ表示する。 |
| `Hermit/string_utils.cpp` | 文字列変換・分割・URL 関連の共通処理。 |
| `Hermit/string_extra.cpp` | 追加の文字列整形・エンコード処理。 |
| `Hermit/log.cpp` | ログ出力とログレベル制御。 |
| `Hermit/process.cpp` | サーバープロセスの起動・終了。 |
| `Hermit/iteration.cpp` | モード実行、seed、phase、反復制御、ComfyUI/Stable Diffusion WebSocket dispatch、Gradio function dispatch と汎用 backend handshake、汎用 API binary response と SD/ComfyUI raw response・API stream の stdout 出力、SD request response header の opt-in stderr 出力、llama.cpp speech WAV/PCM の binary file 保存と transcription response 出力、例外安全な main。 |
| `Hermit/main.cpp` | Windows エントリーポイント。 |
| `test/test.cpp` | Google Test のテストケース。 |
| `test/test_support.hpp` | テスト共通ヘルパー、出力リダイレクタ、Mock 型。 |
| `test/test_builtin.cpp` | builtin の依存性注入テスト。 |
| `test/test_parser.cpp` | parser の AST 構造、公開式評価、演算子優先順位と重複token境界、無効statement構文の拒否、再帰展開・停止条件テスト。実験的statementテストは機能フラグで隔離。 |
| `test/test_filesystem.cpp` | filesystem のパス、拡張子、MIME 変換テスト。 |
| `test/test_llm.cpp` | LLM の純粋な Markdown・項目リスト変換テスト。 |
| `test/test_cu.cpp` | ComfyUI multipart 要求生成、Asset API asset-upload、queue/control/history/object-info/models/embeddings/extensions/features/upload-image/upload-mask/view/metadata と WebSocket event stream 契約テスト。 |
| `test/test_sb.cpp` | Style-Bert-VITS2 の URL・transport・WAV/G2P/model/status response schema contract tests。 |
| `test/test_sd.cpp` | Stable Diffusion の要求生成・PNG パラメーター・HTTP method/path/header/raw body・binary response・generic response streaming/WebSocket message・Gradio `/info` schema、`/reset` response、built-in route family forwarding、caller-serialized custom component values、file upload/HTTP/queue 契約テスト。 |
| `test/test_tcp.cpp` | TCP transport 注入・Content-Type からの text/binary response 判定テスト。 |
| `test/test_llm_backend.cpp` | TG／Kobold backend と OpenAI-compatible API の要求・応答、Style-Bert-VITS2 Editor route forwarding/response schemas、Chat/tool-call delta 形式、音声 multipart / SSE、共通モック契約のテスト。 |
| `Hermit/HermitLib.vcxproj` | Hermit 実装を Static Library としてビルドする共通ライブラリプロジェクト。 |

### テスト記録の参照

上のファイル構成表は各テスト翻訳単位の責務を示し、可変な全件 test 数や最新実行結果は保持しません。課題単位の検証結果は [`ISSUES.md`](ISSUES.md)、REQ-005 の operation contract 対応は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md)、parser 実験の構成別結果は [`MACRO_PARSER_REDEVELOPMENT.md`](MACRO_PARSER_REDEVELOPMENT.md) と [`DEVELOPMENT_KNOWLEDGE.md`](DEVELOPMENT_KNOWLEDGE.md) を参照します。

## アプリケーション固有用語

| 用語 | 意味 | 関連実装・設定 |
| --- | --- | --- |
| command / backend | サブコマンドで操作を選択し、生成時は `--backend` で `tg`, `kc`, `lmstudio`, `llama-cpp`, `vllm`, `ollama`, `sd`, `sb`, `cu` を指定する。 | `generate --backend <...>`、`server start|stop`、`png extract` |
| tg / kc / lmstudio / llama-cpp / vllm / ollama | Text Generation Web UI、KoboldCpp、OpenAI 互換 LLM server 3種、Ollama native API のテキスト生成モード。 | `CommandMode`、`LlmBackendParameters` |
| sd / sb / cu | Stable Diffusion 画像生成・`sd-api` 操作 / Style-Bert-VITS2 / ComfyUI の連携モード。 | `command_mode` |
| LLM | 大規模言語モデル。テキスト生成の接続先。 | `--llm-*` |
| Completions | prompt 文字列を送る生成 API。 | `--llm-mode completions` |
| Chat Completions | messages 配列と会話履歴を使う生成 API。 | `--llm-mode chat-completions` |
| prompt | 生成要求としてバックエンドへ渡す入力文。 | `--llm-prompt`, `--sd-prompt` など |
| generation prefix / suffix | 生成前後に自動付加する文字列。 | `--llm-generation-prefix`, `--llm-generation-suffix` |
| phase | 反復ごとに順番に実行する入力段階。 | `--iteration-phases`, `context` |
| paragraph | 段落ファイルから読み込む phase 用の入力単位。 | `--llm-paragraphs-file` |
| macro | prompt 内で展開される変数記法。 | `--variable`, 組み込みマクロ |
| context | マクロ名と値を保持する実行時環境。 | `context`, `cfg.ctx` |
| N | 現在の反復番号（1 始まり）。 | 組み込み変数 `N` |
| token count | prompt のトークン数。上限超過時の分割・継続判定に使う。 | `--llm-token-count-target` |
| LRU cache | 生成済み入力・応答を保存して再利用するキャッシュ。 | `--llm-cache-file` |
| base path | 相対パスを解決する基準ディレクトリ。 | `--path-base` |
| server process mode | サーバー実行ファイルを起動・待機・終了する補助モード。 | `create-process`, `terminate-process` |
| tEXt parameters | PNG の tEXt チャンクに保存された生成パラメーター。 | `extract-png-parameters` |

## ヘッダー依存関係

Release x64 はデバッグ情報と PDB を生成します。プロジェクトごとの `IntDir` と明示的な PDB パスを分離し、並列コンパイル時の中間ファイル・PDB 共有競合を防止します。LNK1101/C1902 が発生した場合は、生成を無効化せず、共有パス・古い生成物・ツールセット不一致を調査します。
テストプロジェクトの Release x64 も同じ設定です。
Hermit アプリの Release x64 リンクは `/LTCG` を使い、更新オブジェクトの差分リンクで LNK1103 を再現した `/LTCG:incremental` を使いません。
ビルドは、Visual Studio 18 の `VsDevCmd.bat -arch=x64 -host_arch=x64` で初期化した環境から実行し、MSPDB DLL のバージョン混在を防ぎます。

ヘッダーは、共通型、設定型、機能 API の順に依存する構成です。実装 `.cpp` は原則として担当機能の API ヘッダーを起点に参照します。

依存関係を整理・変更する際は、実装変更と同じ変更単位で本節の依存先表および上記のファイル構成表を更新します。仕様書とコードの依存関係が一致しない場合は、実装を正として差分を修正します。

依存関係は Make 記法の `ターゲット: 依存先` で表記します。

```make
types.hpp: errors.hpp value.hpp context.hpp
context.hpp: errors.hpp value.hpp boost/variant.hpp
errors.hpp: <filesystem> <exception> <string> boost/system/error_code.hpp boost/current_function.hpp boost/exception/all.hpp boost/stacktrace.hpp
lru.hpp: context.hpp filesystem.hpp boost/multi_index_container.hpp boost/multi_index/hashed_index.hpp boost/multi_index/sequenced_index.hpp
lru_impl.hpp: lru.hpp config.hpp errors.hpp filesystem.hpp log.hpp nlohmann/json.hpp <cstdint> <filesystem> <ios> <vector>
templates.hpp: context.hpp templates_core.hpp errors.hpp log.hpp boost/lexical_cast.hpp boost/variant/get.hpp
llm_types.hpp: nlohmann/json.hpp boost/describe.hpp
llm_config.hpp: llm_types.hpp <string>
tg_kc_config.hpp: llm_types.hpp nlohmann/json.hpp boost/describe.hpp
sd_config.hpp: aux_config.hpp tg_kc_config.hpp nlohmann/json.hpp boost/describe.hpp
media_config.hpp: filesystem.hpp <string> <string_view> <vector>
aux_config.hpp: <string>
app_types.hpp: <string> <string_view> <vector>
config.hpp: context.hpp lru.hpp app_types.hpp llm_config.hpp tg_kc_config.hpp sd_config.hpp media_config.hpp aux_config.hpp log_types.hpp
command_line.hpp: context.hpp <istream> <string> <string_view> <vector>
command_line_models_internal.hpp: command_line.hpp <string_view> boost/program_options/variables_map forward declaration
command_line_ollama_service_internal.hpp: command_line.hpp <string_view> boost/program_options/options_description.hpp
command_line_sb_editor_internal.hpp: <string> boost/program_options/variables_map forward declaration
command_line_server_internal.hpp: command_line.hpp <string_view> boost/program_options/variables_map forward declaration
command_line_sd_api_internal.hpp: command_line.hpp <string_view> boost/program_options/variables_map forward declaration
string_utils.hpp: context.hpp <functional> <string> <string_view> <vector> nlohmann/json.hpp boost/archive/iterators/base64_from_binary.hpp boost/archive/iterators/binary_from_base64.hpp boost/archive/iterators/transform_width.hpp
filesystem.hpp: <filesystem> <functional> <ios> <string> <string_view> <vector>
parser_types.hpp: context.hpp boost/fusion/include/adapt_struct.hpp boost/optional.hpp boost/variant.hpp
core.hpp: config.hpp app_types.hpp context.hpp sd_config.hpp llm_types.hpp
parser.hpp: parser_types.hpp config.hpp templates.hpp boost/spirit/include/qi.hpp
parser_grammar_impl.hpp: parser_internal.hpp
parser_internal.hpp: parser_types.hpp parser_grammar_symbols.hpp parser_lexical_rules.hpp parser_primary_macro_rules.hpp parser_unary_postfix_rules.hpp parser_arithmetic_comparison_rules.hpp parser_assignment_document_rules.hpp
parser_visitor_impl.hpp: parser.hpp errors.hpp templates_core.hpp
parser_evaluation_internal.hpp: parser.hpp
parser.cpp: parser.hpp parser_internal.hpp parser_grammar_impl.hpp parser_evaluation_internal.hpp builtin.hpp errors.hpp log.hpp
parser_visitors.cpp: parser_visitor_impl.hpp parser_evaluation_internal.hpp builtin.hpp config.hpp log.hpp
tcp.hpp: <chrono> <cstdint> <functional> <optional> <string_view> boost/asio/io_context.hpp boost/asio/ip/tcp.hpp boost/beast/core.hpp boost/beast/http.hpp
http.hpp: boost/url.hpp
  public_types.hpp: <functional> <chrono> <map> <optional> <string> <string_view> <vector>
public_http_adapter.hpp: public_types.hpp tcp.hpp
  public_winhttp_adapter.cpp: public_http_adapter.hpp Windows.h winhttp.h <algorithm> <array> <cctype> <chrono> <cstdint> <memory> <stdexcept> <string> <string_view>
public_websocket_adapter.hpp: public_types.hpp
llm.hpp: config.hpp tcp.hpp public_types.hpp filesystem.hpp nlohmann/json.hpp
config.hpp filesystem.hpp media_config.hpp sd_config.hpp tcp.hpp public_http_adapter.hpp public_types.hpp nlohmann/json.hpp
builtin.hpp: context.hpp public_types.hpp
log_types.hpp: （標準 C++ のみ）
log.hpp: log_types.hpp <filesystem> <functional> <iosfwd> <memory> <optional> <string_view> boost/log/trivial.hpp（`HERMIT_LOGGING_SOURCE_LOCATION` 有効時のみ boost/log/core.hpp 等）
runtime.hpp: config.hpp filesystem.hpp public_http_adapter.hpp tcp.hpp <filesystem> <functional> <string> <string_view> <vector>
platform.hpp: boost/predef.h Windows.h tlhelp32.h
png.hpp: <string> <string_view>
Hermit.hpp: types.hpp llm_types.hpp command_line.hpp string_utils.hpp filesystem.hpp aux_config.hpp llm_config.hpp sd_config.hpp tg_kc_config.hpp config.hpp app_types.hpp media_config.hpp lru.hpp templates.hpp lru_impl.hpp builtin.hpp http.hpp llm.hpp generation.hpp log.hpp runtime.hpp tcp.hpp png.hpp core.hpp parser_types.hpp parser.hpp boost/spirit/include/qi.hpp
```

実装ファイルの直接依存も次の Make ルールで管理します。

```make
png.cpp: png.hpp errors.hpp
string_utils.cpp: string_utils.hpp config.hpp platform.hpp boost/algorithm/string.hpp
string_extra.cpp: llm.hpp filesystem.hpp tcp.hpp public_http_adapter.hpp media_config.hpp string_utils.hpp value.hpp errors.hpp log.hpp
log.cpp: log.hpp errors.hpp filesystem.hpp value.hpp
process.cpp: runtime.hpp app_types.hpp value.hpp log.hpp platform.hpp command_line.hpp builtin.hpp boost/algorithm/string.hpp boost/asio/io_context.hpp boost/asio/ip/tcp.hpp boost/scope/scope_exit.hpp boost/process/v2/*.hpp
tcp.cpp: tcp.hpp errors.hpp log.hpp boost/beast/version.hpp
sd.cpp: generation.hpp filesystem.hpp tcp.hpp log.hpp errors.hpp string_utils.hpp public_http_adapter.hpp <algorithm> <charconv> <cctype> <chrono> <filesystem> <iterator> <optional> <random> <stdexcept> <string> <string_view> <utility> <vector> boost/url.hpp nlohmann/json.hpp
  public_http_adapter.cpp: public_http_adapter.hpp errors.hpp <algorithm> <cctype> <limits> <string> <utility>
public_websocket_adapter.cpp: public_websocket_adapter.hpp <chrono> <exception> <string> <utility> <vector> boost/asio/connect.hpp boost/asio/ip/tcp.hpp boost/asio/steady_timer.hpp boost/beast/core.hpp boost/beast/websocket.hpp
sb.cpp: generation.hpp http.hpp tcp.hpp log.hpp public_http_adapter.hpp
cu.cpp: generation.hpp filesystem.hpp tcp.hpp http.hpp log.hpp errors.hpp public_http_adapter.hpp string_utils.hpp boost/beast/http.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <chrono> <cctype> <cstdint> <filesystem> <iomanip> <random> <sstream> <stdexcept> <string> <string_view> <utility> <vector>
cu_generation.cpp: generation.hpp tcp.hpp log.hpp errors.hpp public_http_adapter.hpp boost/url.hpp nlohmann/json.hpp <chrono> <string> <string_view> <thread> <vector>
cu_output.cpp: generation.hpp filesystem.hpp tcp.hpp http.hpp runtime.hpp public_http_adapter.hpp errors.hpp boost/url.hpp <algorithm> <chrono> <filesystem> <ios> <string> <vector>
cu_websocket.cpp: <algorithm> <cctype> <chrono> <iterator> <stdexcept> <string> <string_view> <vector> boost/asio/connect.hpp boost/beast/core.hpp boost/beast/websocket.hpp boost/nowide/iostream.hpp boost/system/system_error.hpp boost/url.hpp nlohmann/json.hpp generation.hpp http.hpp string_utils.hpp
command_line.cpp: command_line.hpp command_line_models_internal.hpp command_line_ollama_service_internal.hpp command_line_sb_editor_internal.hpp command_line_server_internal.hpp config.hpp filesystem.hpp string_utils.hpp log.hpp boost/program_options.hpp boost/tokenizer.hpp boost/nowide/iostream.hpp <exception> <filesystem> <fstream> <optional> <string> <string_view> <vector>
command_line_models.cpp: command_line_models_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options/variables_map.hpp <string>
command_line_sd_api.cpp: command_line_sd_api_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options/variables_map.hpp nlohmann/json.hpp <exception> <stdexcept> <string>
command_line_ollama_service.cpp: command_line_ollama_service_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options.hpp <algorithm> <string> <string_view>
command_line_sb_editor.cpp: command_line_sb_editor_internal.hpp config.hpp filesystem.hpp boost/program_options.hpp boost/nowide/iostream.hpp nlohmann/json.hpp <string>
command_line_server.cpp: command_line_server_internal.hpp config.hpp boost/nowide/iostream.hpp boost/program_options.hpp <algorithm> <string> <string_view>
command_line_options.cpp: command_line.hpp config.hpp log.hpp string_utils.hpp boost/describe.hpp boost/algorithm/string.hpp boost/program_options.hpp nlohmann/json.hpp <string> <vector>
filesystem.cpp: filesystem.hpp config.hpp builtin.hpp string_utils.hpp errors.hpp log.hpp runtime.hpp boost/nowide/fstream.hpp boost/range/algorithm.hpp
iteration.cpp: runtime.hpp config.hpp filesystem.hpp builtin.hpp llm.hpp generation.hpp public_http_adapter.hpp public_websocket_adapter.hpp command_line.hpp png.hpp log.hpp lru.hpp string_utils.hpp boost/exception/diagnostic_information.hpp boost/nowide/args.hpp boost/nowide/iostream.hpp <algorithm> <cctype> <chrono> <iostream> <random>
llm.cpp: llm.hpp public_http_adapter.hpp config.hpp filesystem.hpp builtin.hpp string_utils.hpp tcp.hpp log.hpp errors.hpp runtime.hpp templates.hpp boost/algorithm/string.hpp boost/beast/core.hpp boost/beast/http.hpp boost/date_time/posix_time/posix_time.hpp boost/nowide/iostream.hpp nlohmann/json.hpp <algorithm> <chrono> <cctype> <cstdint> <filesystem> <fstream> <iomanip> <iterator> <regex> <sstream> <utility>
llm_model_api.cpp: llm.hpp llm_http_api_internal.hpp filesystem.hpp public_http_adapter.hpp config.hpp errors.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <chrono> <cctype> <cstdint> <filesystem> <ios> <map> <string> <string_view> <utility> <vector>
llm_server_api.cpp: llm.hpp public_http_adapter.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <array> <chrono> <cctype> <cstdint> <string> <string_view> <utility>
llm_ollama_cloud_api.cpp: llm.hpp public_http_adapter.hpp config.hpp errors.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <chrono> <cstdint> <string> <string_view> <utility>
llm_conversation_api.cpp: llm.hpp llm_http_api_internal.hpp public_http_adapter.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <cstdint> <stdexcept> <string> <string_view> <utility>
llm_task_api.cpp: llm.hpp public_http_adapter.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cstddef> <cstdint> <string> <string_view> <utility>
llm_render_api.cpp: llm.hpp public_http_adapter.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cstddef> <string> <utility>
llm_tg_api.cpp: llm.hpp public_http_adapter.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cstddef> <string> <string_view> <utility>
llm_embedding_api.cpp: llm.hpp public_http_adapter.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cstddef> <cstdint> <string> <string_view> <utility>
llm_image_api.cpp: llm.hpp public_http_adapter.hpp string_utils.hpp config.hpp errors.hpp filesystem.hpp llm_http_api_internal.hpp nlohmann/json.hpp <algorithm> <chrono> <cctype> <filesystem> <stdexcept> <string> <string_view> <utility> <vector>
llm_token_api.cpp: llm.hpp public_http_adapter.hpp config.hpp errors.hpp nlohmann/json.hpp <algorithm> <chrono> <cstdint> <string> <string_view> <utility>
llm_http_api_internal.hpp: config.hpp filesystem.hpp public_types.hpp <string_view>
llm_http_api.cpp: llm.hpp llm_http_api_internal.hpp public_http_adapter.hpp config.hpp filesystem.hpp errors.hpp nlohmann/json.hpp <filesystem> <ios>
llm_kc_mcp_api.cpp: llm.hpp llm_http_api_internal.hpp public_http_adapter.hpp config.hpp filesystem.hpp errors.hpp nlohmann/json.hpp <filesystem> <ios> <stdexcept> <string> <string_view>
llm_generation_api.cpp: llm.hpp llm_http_api_internal.hpp public_http_adapter.hpp config.hpp errors.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <stdexcept> <string> <string_view> <utility>
llm_http_request.cpp: llm_http_api_internal.hpp public_http_adapter.hpp config.hpp filesystem.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <filesystem> <ios> <stdexcept> <string> <string_view> <utility>
llm_http_stream_api.cpp: llm.hpp llm_http_api_internal.hpp public_http_adapter.hpp config.hpp errors.hpp filesystem.hpp nlohmann/json.hpp <algorithm> <cstddef> <cstdint> <filesystem> <ios> <limits> <stdexcept> <string> <string_view>
llm_speech_api.cpp: llm.hpp llm_http_api_internal.hpp public_http_adapter.hpp config.hpp filesystem.hpp errors.hpp nlohmann/json.hpp <algorithm> <cctype> <chrono> <cstddef> <cstdint> <filesystem> <ios> <stdexcept> <string> <string_view> <utility>
llm_websocket_api.cpp: llm.hpp llm_http_api_internal.hpp config.hpp filesystem.hpp errors.hpp string_utils.hpp boost/url.hpp nlohmann/json.hpp <algorithm> <cctype> <filesystem> <ios> <iterator> <stdexcept> <string> <string_view>
builtin.cpp: builtin.hpp config.hpp filesystem.hpp string_utils.hpp llm.hpp parser.hpp templates.hpp errors.hpp boost/asio/error.hpp boost/asio/io_context.hpp boost/asio/read.hpp boost/asio/readable_pipe.hpp boost/date_time/posix_time/posix_time.hpp boost/lexical_cast.hpp boost/nowide/cstdlib.hpp boost/nowide/iostream.hpp boost/process/v2/environment.hpp boost/process/v2/process.hpp boost/process/v2/stdio.hpp
builtin_path.cpp: builtin.hpp templates.hpp
builtin_environment.cpp: builtin.hpp templates.hpp boost/nowide/cstdlib.hpp
builtin_process.cpp: builtin.hpp errors.hpp string_utils.hpp templates.hpp boost/asio/error.hpp boost/asio/io_context.hpp boost/asio/read.hpp boost/asio/readable_pipe.hpp boost/process/v2/environment.hpp boost/process/v2/process.hpp boost/process/v2/stdio.hpp
builtin_input.cpp: builtin.hpp boost/date_time/posix_time/posix_time.hpp boost/nowide/iostream.hpp boost/predef.hpp
builtin_llm.cpp: builtin.hpp llm.hpp string_utils.hpp templates.hpp
core.cpp: core.hpp templates.hpp lru_impl.hpp
main.cpp: runtime.hpp
```

### 残存する集約責務と依存

| 実装 | 現状 | 追加分割を保留する理由 |
| --- | --- | --- |
| `builtin.cpp` | 機能別ヘッダーと Boost の直接依存 | 組み込みマクロ、parser 評価、LLM 呼び出し、プロセス実行を直接参照し、`Hermit.hpp` 依存を除去済み。 |
| `command_line.cpp` | `command_line.hpp`, `command_line_ollama_service_internal.hpp`, `command_line_sb_editor_internal.hpp`, `command_line_server_internal.hpp`, `command_line_models_internal.hpp`, `command_line_sd_api_internal.hpp`, `config.hpp`, `filesystem.hpp`, `log.hpp`, `string_utils.hpp`, Boost.Program_options/tokenizer | parse、Config file merge、general command routing、validation は同じ variables_map と Config を共有する。option schema は `command_line_options.cpp` へ分離済み。server commands、Ollama service command groups、Style-Bert-VITS2 Editor request configuration、backend-specific models command configuration と Stable Diffusion API command group は private helper 翻訳単位へ分離した。models と sd-api は独立した backend 固有 validation/Config dispatch を持つため専用 helper へ抽出し、公開構文と全操作分岐を保持した。 |
| `command_line_models.cpp` | `command_line_models_internal.hpp`, `config.hpp`, Boost.Nowide, Boost.Program_options | backend ごとの models action validation、既定 port、route/mode dispatch を担当する。全既存 model 操作を保持する。 |
| `command_line_ollama_service.cpp` | `command_line_ollama_service_internal.hpp`, `config.hpp`, Boost.Program_options | Ollama usage/balance, cloud status, account, blobs, hosted/local web operation の option validation と接続先・command mode 設定を担当する。 |
| `command_line_sb_editor.cpp` | `command_line_sb_editor_internal.hpp`, `config.hpp`, `filesystem.hpp`, Boost.Program_options, nlohmann/json | Style-Bert-VITS2 Editor version/text/synthesis/dictionary operation を method・path・body・port 設定へ変換する。Editor 固有 request rules と汎用 CLI routing を分離する。 |
| `command_line_server.cpp` | `command_line_server_internal.hpp`, `config.hpp`, Boost.Program_options | server start/stop、llama.cpp server status、vLLM action の option validation と port・command mode 設定を担当する。 |
| `command_line_sd_api.cpp` | `command_line_sd_api_internal.hpp`, `config.hpp`, Boost.Nowide, Boost.Program_options, nlohmann/json | Stable Diffusion API action allowlist、option compatibility、request/body validation と command mode dispatch を担当する。 |
| `core.cpp` | `core.hpp`, `templates.hpp`, `lru_impl.hpp` | 基盤 API、コンテキスト、値変換、モード変換を実装。LRU のテンプレート実体と JSON/filesystem 永続化は専用実装ヘッダーへ分離済み。 |
| `parser.cpp` | 標準ヘッダー + `parser.hpp` + `parser_internal.hpp` + `parser_grammar_impl.hpp` + `parser_evaluation_internal.hpp` + builtin/errors/log API | Spirit grammar 構築と非テンプレート AST 評価境界を参照する。評価 visitor 実装は別翻訳単位へ分離。 |
| `iteration.cpp` | `runtime.hpp`, `config.hpp`, `filesystem.hpp`, `builtin.hpp`, `llm.hpp`, `generation.hpp`, HTTP/WebSocket adapter, command-line, png/log/lru API | CLI command mode を runtime service に結ぶ coordinator。Gradio は注入された HTTP/HTTP stream/WebSocket service と file reader/output storage を使い、backend の protocol 選択・serializer は `sd.cpp` に置く。 |
| `llm.cpp` | `llm.hpp`, `config.hpp`, `filesystem.hpp`, `builtin.hpp`, `string_utils.hpp`, `tcp.hpp`, `log.hpp`, `errors.hpp`, `runtime.hpp`, `templates.hpp`, `boost/algorithm/string.hpp`, `boost/beast/core.hpp`, `boost/beast/http.hpp`, `boost/date_time/posix_time/posix_time.hpp`, `boost/nowide/iostream.hpp`, `nlohmann/json.hpp` | Completion/chat request flow、token count、conversation history、markdown output を担当する。model/provider API は別翻訳単位へ分割済み。残る依存は同じ会話・出力処理で共有される。 |
| `sd.cpp` | `generation.hpp`, `filesystem.hpp`, `tcp.hpp`, `log.hpp`, `errors.hpp`, `string_utils.hpp`, HTTP adapter, Boost.URL | Stable Diffusion request composition と typed/raw HTTP execution を同じ backend operation flow で扱う。生成・設定・response processing をさらに分ける公開されない共有境界を作る利点が、現時点では直接依存の削減を上回らない。 |

上記は責務と依存が現時点で凝集している。さらなる分割は内部 API 再設計を伴うため、差分ビルド計測で効果が確認できる場合に行う。

依存方向は、原則として `共通型 → 設定型 → 機能 API → 実装` とし、機能ヘッダーから実装 `.cpp` をインクルードしません。`Hermit.hpp` は互換性・テスト用の集約入口であり、新規の実装では担当機能のヘッダーを優先します。

すべての分割ヘッダーは専用の include guard を持ち、多重インクルードによる再定義を防ぎます。Windows 固有 API は `platform.hpp` に限定し、他のヘッダーへ Windows SDK のマクロを漏らしません。

## 起動コマンドと設定

CLI は位置引数のサブコマンドで操作を選択し、生成・モデル一覧取得で `--backend` を指定します。

```text
Hermit generate --backend <tg|kc|lmstudio|llama-cpp|vllm|ollama|sd|sb|cu> [options]
Hermit server <start|stop> [options]
Hermit server slots --backend llama-cpp [options]
Hermit slot-cache <save|restore|erase> --backend llama-cpp --llm-slot-id <id> [--llm-slot-cache-file <name>] [options]
Hermit server metrics --backend llama-cpp [--llm-model <model-id>] [options]
Hermit server properties --backend llama-cpp [--llm-model <model-id>] [options]
Hermit apply-template create --backend llama-cpp --llm-api-options <json> [options]
Hermit infill complete --backend llama-cpp --llm-api-options <json> [options]
Hermit speech create --backend <kc|llama-cpp|ollama> [--llm-api-path </api/extra/tts|/v1/audio/speech|/audio/speech|/tts>] [--llm-api-options <json>|--llm-api-body-file <multipart-body>] [options]
Hermit speech speakers --backend kc [options]
Hermit music prepare --backend kc --llm-api-options <json> [options]
Hermit music generate --backend kc (--llm-api-options <json>|--llm-api-body-file <plan.json>) [options]
Hermit music transcribe --backend kc --llm-audio-file <audio-file> [--llm-api-options <json>] [options]
Hermit speech transcribe --backend llama-cpp --llm-api-body-file <multipart-body> --llm-api-content-type <multipart-content-type> [options]
Hermit speech transcribe --backend kc --llm-audio-file <wav|mp3|flac> [--llm-api-options <json>] [options]
Hermit speech transcribe --backend tg --llm-audio-file <audio-file> [--llm-model <whisper-model>] [--llm-api-options <json>] [options]
Hermit speech transcribe --backend vllm --llm-audio-file <audio-file> --llm-model <model> [--llm-api-options <json>] [options]
Hermit speech translate --backend vllm --llm-audio-file <audio-file> --llm-model <model> [--llm-api-options <json>] [options]
Hermit speech transcribe|translate --backend ollama --llm-audio-file <audio-file> --llm-model <model> [--llm-api-options <json>] [options]
Hermit speech transcribe|translate --backend ollama --llm-audio-file <audio-file> --llm-model <model> [--llm-api-options <json>] [options]
Hermit speech realtime-transcribe --backend <llama-cpp|vllm> --llm-audio-file <pcm16-mono> [--llm-realtime-sample-rate <rate>] [options]
Hermit chat-control reasoning-end --backend llama-cpp --llm-api-options <json> [options]
Hermit stream-session <resume|lookup|cancel> --backend llama-cpp [options]
Hermit server <version|load|metrics|kv-event-sources|tokenizer-info|info|fault-tolerance-apply|fault-tolerance-status|pause|resume|is-paused|weight-info|world-size|is-sleeping|sleep|wake-up|release-kv-cache|reset-prefix-cache|reset-mm-cache|reset-encoder-cache|start-profile|stop-profile|init-weight-transfer|start-weight-update|start-draft-weight-update|update-weights|finish-weight-update|set-weight-version|shutdown-weight-transfer|abort-requests|abort-token-requests|collective-rpc> --backend vllm [options]
Hermit server abort-token-requests --backend vllm --llm-server-abort-request-ids <request-id...> [options]
Hermit server abort-token-requests --backend vllm --llm-api-path /abort_requests --llm-server-abort-request-ids <request-id...> [options] # --tokens-only server only
Hermit token-generation create --backend vllm --llm-api-options <json> [options]
Hermit png extract [options]
Hermit models list --backend <lmstudio|llama-cpp|vllm|ollama|tg|kc> [options]
Hermit models <load|unload> --backend llama-cpp --llm-model <model> [options]
Hermit models download --backend llama-cpp --llm-model-action-options <json> [options]
Hermit models delete --backend llama-cpp --llm-model <model> [--llm-model-action-options <json>] [options]
Hermit models openai-list --backend <tg|kc|lmstudio|ollama> [options]
Hermit models admin-list --backend kc --llm-api-key <admin-password> [options]
Hermit models reload-config --backend kc --llm-model <filename> [--llm-model-action-options <json>] [options]
Hermit admin-state <check|save|load|clear> --backend kc --llm-api-key <admin-password> [--llm-api-options <json>] [options]
Hermit models openai-show --backend <tg|ollama> --llm-model <model> [options]
Hermit models show --backend <lmstudio|ollama|kc> --llm-model <model> [options]
Hermit models running --backend <ollama|kc> [options]
Hermit models version --backend ollama [options]
Hermit models ollama-version --backend kc [options]
Hermit models recommendations --backend ollama [options]
Hermit usage show --backend ollama [--ollama-usage-range <24h|7d|30d>] [--ollama-usage-scope <self|team>] [--ollama-usage-group-by model] [options]
Hermit balance show --backend ollama [options]
Hermit cloud status --backend ollama [options]
Hermit account <show|signout> --backend ollama [options]
Hermit web search --backend ollama --ollama-web-query <query> [--ollama-web-max-results <1-10>] [options]
Hermit web fetch --backend ollama --ollama-web-url <url> [options]
Hermit models <create|copy|delete|pull|push> --backend ollama --llm-model-action-options <json> [options]
Hermit models <load|unload|download|download-status> --backend lmstudio --llm-model-action-options <json> [options]
Hermit responses <create|compact|count-tokens> --backend <lmstudio|llama-cpp|ollama> --llm-api-options <json> [options]
Hermit lmstudio-chat create --backend lmstudio --llm-api-options <json> [options]
Hermit ollama-chat create --backend ollama --llm-api-options <json> [options]
Hermit ollama-generate create --backend ollama --llm-api-options <json> [options]
Hermit decisions create --backend <lmstudio|vllm> --llm-api-options <json> [options]
Hermit messages create --backend <tg|lmstudio|vllm|llama-cpp|ollama> --llm-api-options <json> [options]
Hermit messages count-tokens --backend <vllm|llama-cpp> --llm-api-options <json> [options]
Hermit vertex-ai predict --backend llama-cpp --llm-api-options <json> [--llm-api-path <path>] [options]
Hermit systemone create --backend <lmstudio|ollama|vllm> --llm-api-options <json> [options]
Hermit batch-chat create --backend vllm --llm-api-options <json> [options]
Hermit rerank create --backend <vllm|llama-cpp> --llm-api-options <json>
Hermit pooling|classify|score|generative-score create --backend vllm --llm-api-options <json> [options]
Hermit render|derender create --backend vllm --llm-api-path <path> --llm-api-options <json> [options]
Hermit cohere-embed create --backend vllm --llm-api-options <json> [options]
Hermit moderations create --backend tg --llm-api-options <json> [options]
Hermit images generate --backend <tg|kc> --llm-api-options <json> [--llm-output-file <file>] [options]
Hermit images edit --backend kc --llm-image-file <file> --llm-api-options <json> [--llm-image-files <files...>] [--llm-image-mask-file <file>] [--llm-output-file <file>] [options]
Hermit images interrogate --backend kc --llm-image-file <file> [--llm-api-options <json>] [options]
Hermit images progress --backend kc [--llm-api-options <json>] [options]
Hermit images upscalers --backend kc [options]
Hermit images upscale --backend kc --llm-image-file <file> [--llm-api-options <json>] [--llm-output-file <file>] [options]
Hermit images upscale-batch --backend kc [--llm-image-file <file>] --llm-image-files <files...> [--llm-api-options <json>] [--llm-output-file <prefix>] [options]
Hermit health check --backend tg [options]
Hermit health check --backend llama-cpp [options]
Hermit health check --backend ollama [options]
Hermit completion create --backend llama-cpp --llm-api-options <json> [options]
Hermit health <check|ready> --backend vllm [options]
Hermit generation stop --backend tg [options]
Hermit logits get --backend tg --llm-api-options <json> [options]
Hermit chat-prompt create --backend tg --llm-api-options <json> [options]
Hermit loras list --backend tg [options]
Hermit loras <load|unload> --backend tg [--llm-model-action-options <json>] [options]
Hermit loras <list|load|unload|sagemaker-load|sagemaker-unload> --backend vllm [--llm-model-action-options <json>] [options]
Hermit loras list --backend llama-cpp [options]
Hermit loras set --backend llama-cpp --llm-api-options <json-array> [options]
Hermit models info --backend tg [options]
Hermit models <info|model|max-length|max-context-length|soft-prompt|soft-prompts-list|version|true-max-context-length|performance|preloadstory> --backend kc [options]
Hermit models <load|unload> --backend tg [--llm-model-action-options <json>] [options]
Hermit comfy <queue|queue-update|history|history-item|history-update|interrupt|free|events|object-info|models|models-folder|embeddings|extensions|features|upload-image|upload-mask|asset-upload|asset-list|view|view-metadata|system-stats|default-workflow|prompt-status|workflow-templates|template-file|i18n|web-ui|users|user-create|userdata-list|userdata-list-v2|userdata-get|userdata-put|userdata-delete|userdata-move|jobs|job|job-cancel|jobs-cancel> [options]
Hermit sd-api <request|stream|websocket|gradio|routes|pending-tasks|internal-progress|quicksettings-hint|ping|profile-startup|sysinfo|sysinfo-download|progress|interrogate|interrupt|skip|extra-single-image|extra-batch-images|png-info|options|options-set|create-embedding|create-hypernetwork|train-embedding|train-hypernetwork|cmd-flags|samplers|schedulers|upscalers|latent-upscale-modes|sd-models|sd-vae|hypernetworks|face-restorers|realesrgan-models|prompt-styles|embeddings|refresh-embeddings|refresh-checkpoints|refresh-vae|memory|scripts|script-info|extensions|unload-checkpoint|reload-checkpoint|server-kill|server-restart|server-stop> [options]
Hermit embeddings create --backend <tg|kc|lmstudio|llama-cpp|vllm|ollama> --llm-model <model> [options]
Hermit Tokenize <encode|decode> --backend <llama-cpp|tg|kc|vllm> [options]
```

`--mode` とドット区切りの旧オプション名は廃止しました。設定オプションは `--llm-api-options value` のように小文字 kebab-case、INI キーは `llm-api-options = value` とし、両方で同じ名前を使います。短縮形は `-h`（`--help`）のみです。CLI 値は設定ファイルより優先されます。

| 値 | 動作 |
| --- | --- |
| `generate --backend tg` | text-generation-webui とのテキスト生成 |
| `generate --backend kc` | KoboldCpp とのテキスト生成 |
| `generate --backend lmstudio` | LM Studio の OpenAI 互換 Completions / Chat Completions。Completions / Chat Completions target を `/api/v0/completions` / `/api/v0/chat/completions` に上書きすると REST v0 を使用 |
| `models load|unload|download|download-status --backend lmstudio` | LM Studio native REST のモデル管理・download status |
| `generate --backend llama-cpp` | llama.cpp server の OpenAI 互換 Completions / Chat Completions |
| `models load|unload --backend llama-cpp` | llama.cpp router mode のモデル instance をロードまたは unload |
| `generate --backend vllm` | vLLM の OpenAI 互換 Completions / Chat Completions |
| `generate --backend ollama` | Ollama native `/api/generate` / `/api/chat` |
| `generate --backend sd` | AUTOMATIC1111 Stable Diffusion WebUI との画像生成 |
| `sd-api progress` | A1111 の `GET /sdapi/v1/progress`。`--sd-api-options` で `skip_current_image` query を指定 |
| `sd-api routes` | A1111 FastAPI の `GET /openapi.json` から実行中 API schema を取得 |
| `sd-api request` | 任意 A1111 route に HTTP method/path/body/header を指定。JSON object/array body は `--sd-api-options`、raw/binary body は `--sd-api-body-file`、Content-Type は `--sd-api-content-type`、追加 headers は JSON map の `--sd-api-headers`。非 text/JSON/XML 応答は bytes を stdout へ出力し、`--sd-api-show-response-headers` 指定時は response headers を stderr に出力 |
| `sd-api stream` | 同じ任意 HTTP request 設定を使用し、応答 body chunk を解析せず stdout へ逐次出力。SSE 等に対応 |
| `sd-api websocket` | 任意 path に WebSocket 接続し、`--sd-api-ws-send` の JSON object text frame を順次送信、`--sd-api-ws-receive-count` 件の text/binary frame を stdout へ出力 |
| `sd-api gradio-info` | Gradio `/info` の named/unnamed endpoint schema を取得し、`serialize` boolean を query option として指定できる。reverse proxy path prefix に対応 |
| `sd-api gradio-queue-status` | GET `/queue/status` の queue size、推定 wait time、任意 metrics を取得し schema を検証する。reverse proxy path prefix に対応 |
| `sd-api gradio-startup-events` | GET `/startup-events` を呼び、startup callback を今回実行したかを boolean で返す。未実行の場合は callback を起動する。reverse proxy path prefix に対応 |
| `sd-api gradio-reset` | POST `/reset` に指定 session hash と function index を送り iterator をリセットし、boolean success を検証する。reverse proxy path prefix に対応 |
| `sd-api gradio` | `/config` dependency index または `api_name` を指定して Gradio function を呼ぶ。file/uploadbutton multipart upload と標準 image/file/video/JSON component serializer に対応。Gradio 3.2+ の queue 有効時は WebSocket、その他は `/api/predict/` HTTP を使用 |
| `sd-api pending-tasks`, `internal-progress` | A1111 `GET /internal/pending-tasks` と `POST /internal/progress`。後者の request は `--sd-api-options` |
| `sd-api quicksettings-hint`, `ping`, `profile-startup`, `sysinfo`, `sysinfo-download` | A1111 の UI 内部 API。download は応答 bytes を stdout に出力 |
| `sd-api interrogate` | A1111 の `POST /sdapi/v1/interrogate`。`--sd-api-options` に Base64 `image` と `clip` / `deepdanbooru` の `model` を指定 |
| `sd-api interrupt` | A1111 の `POST /sdapi/v1/interrupt` で実行中処理を停止 |
| `sd-api skip` | A1111 の `POST /sdapi/v1/skip` で現在の処理を skip |
| `sd-api extra-single-image` | A1111 の `POST /sdapi/v1/extra-single-image` で画像を処理。`--sd-api-options` に Base64 `image` と任意の upscaler fields を指定 |
| `sd-api extra-batch-images` | A1111 の `POST /sdapi/v1/extra-batch-images` で画像一覧を処理。`--sd-api-options` に `{name,data}` 配列の `imageList` と任意の upscaler fields を指定 |
| `sd-api png-info` | A1111 の `POST /sdapi/v1/png-info` で PNG 情報を解析。`--sd-api-options` に Base64 `image` を指定 |
| `sd-api options` | A1111 の `GET /sdapi/v1/options` で WebUI 設定を取得 |
| `sd-api options-set` | A1111 の `POST /sdapi/v1/options` で設定を更新。`--sd-api-options` に非空 JSON object を指定 |
| `sd-api create-embedding`, `create-hypernetwork`, `train-embedding`, `train-hypernetwork` | A1111 の各 POST API へ `--sd-api-options` の非空 JSON object を転送。request fields はサーバー版・設定に依存 |
| `sd-api cmd-flags` | A1111 の command-line flags JSON を取得 |
| `sd-api samplers`, `schedulers`, `upscalers`, `latent-upscale-modes` | A1111 の sampler/scheduler/upscaler 選択肢を JSON で取得 |
| `sd-api sd-models`, `sd-vae`, `hypernetworks`, `face-restorers`, `realesrgan-models`, `prompt-styles`, `embeddings` | A1111 のモデル・VAE・hypernetwork・restorer・style・embedding 情報を JSON で取得 |
| `sd-api refresh-embeddings`, `refresh-checkpoints`, `refresh-vae` | A1111 の embedding/checkpoint/VAE 一覧を再読込。body は指定しない |
| `sd-api memory`, `scripts`, `script-info`, `extensions` | A1111 の memory、txt2img/img2img script 名、script API metadata、extension metadata を取得 |
| `sd-api unload-checkpoint`, `reload-checkpoint` | A1111 の現在の model weights を unload、または current model を device へ reload。body は指定しない |
| `sd-api server-kill`, `server-restart`, `server-stop` | A1111 の server control API。server 起動時に `--api-server-stop` が必要。body は指定しない |
| `generate --backend sb` | Style-Bert-VITS2 との音声生成 |
| `generate --backend cu` | ComfyUI の prompt API への送信、画像アップロード |
| `comfy queue` | ComfyUI の `GET /queue` で実行中・待機中の queue を取得 |
| `comfy queue-update` | ComfyUI の `POST /queue` で pending queue を clear または prompt ID 指定で削除 |
| `comfy history` | ComfyUI の `GET /history` で履歴を取得。`--cu-api-options` で `max_items` / `offset` query を指定 |
| `comfy history-item` | ComfyUI の `GET /history/{prompt_id}` で指定 prompt の履歴を取得 |
| `comfy history-update` | ComfyUI の `POST /history` で履歴全消去または prompt ID 指定削除 |
| `comfy interrupt` | ComfyUI の `POST /interrupt` で実行中処理を停止 |
| `comfy free` | ComfyUI の `POST /free` で指定モデルを unload、memory を解放 |
| `comfy events` | ComfyUI の WebSocket `/ws` からイベントを受信。text frame は JSON のまま、binary frame は Base64 JSON envelope で出力 |
| `comfy websocket` | `--cu-api-path` の WebSocket route へ JSON object の text frame を送り、指定数を受信。handshake header と binary frame envelope に対応 |
| `comfy object-info` | ComfyUI の `GET /object_info` または `GET /object_info/{node_class}` で node schema を取得 |
| `comfy models` | ComfyUI の `GET /models` で model folder type を取得 |
| `comfy models-folder` | ComfyUI の `GET /models/{folder}` で指定 folder の model list を取得 |
| `comfy embeddings` | ComfyUI の `GET /embeddings` で embedding 一覧を取得 |
| `comfy extensions` | ComfyUI の `GET /extensions` で web extension 一覧を取得 |
| `comfy features` | ComfyUI の `GET /features` で server capability を取得 |
| `comfy upload-image` | ComfyUI の `POST /upload/image` へ multipart で画像をアップロード |
| `comfy upload-mask` | ComfyUI の `POST /upload/mask` へ元画像参照付き multipart mask をアップロード |
| `comfy asset-list` | Optional Asset API の `GET /api/assets` へ repeated tag filters と name/cursor/offset pagination を query で送り、AssetsList と各 Asset record を検証 |
| `comfy asset-upload` | Optional Asset API の `POST /api/assets` へ file または既存 content hash、repeated tags、任意 metadata を multipart 送信し、AssetCreated response を検証 |
| `comfy view` | ComfyUI の `GET /view` から画像 bytes を取得して標準出力へ出力 |
| `comfy view-metadata` | ComfyUI の `GET /view_metadata/{folder_name}` から safetensors metadata を取得 |
| `comfy system-stats` | ComfyUI の `GET /system_stats` から system/device 状態を取得 |
| `comfy default-workflow` | ComfyUI の `GET /default_workflow` から既定 workflow JSON を取得 |
| `comfy prompt-status` | ComfyUI の `GET /prompt` から現在の queue status を取得 |
| `comfy workflow-templates` | ComfyUI の `GET /workflow_templates` から custom node workflow template 一覧を取得 |
| `comfy template-file` | ComfyUI の `/api/workflow_templates/{module}/...` から `--cu-template-path` の template file を取得 |
| `comfy i18n` | ComfyUI の `GET /i18n` から custom node 翻訳を取得 |
| `comfy web-ui` | ComfyUI の `GET /` から frontend HTML を標準出力へ出力 |
| `comfy users` | ComfyUI の `GET /users` で storage 状態・ユーザー情報を取得。response は multi-user 設定により異なる |
| `comfy user-create` | ComfyUI の `POST /users` で `--cu-api-options` の username を使って user を作成 |
| `comfy userdata-list` | ComfyUI の `GET /userdata` で `dir` 配下のファイル一覧を取得 |
| `comfy userdata-list-v2` | ComfyUI の `GET /v2/userdata` で directory/file の一覧を取得 |
| `comfy userdata-get` | ComfyUI の `GET /userdata/{file}` から raw file bytes を取得し標準出力へ出力 |
| `comfy userdata-put` | ComfyUI の `POST /userdata/{file}` へ `--cu-upload-file` の raw bytes を送信 |
| `comfy userdata-delete` | ComfyUI の `DELETE /userdata/{file}` でファイルを削除 |
| `comfy userdata-move` | ComfyUI の `POST /userdata/{file}/move/{dest}` でファイルを移動 |
| `comfy jobs` | ComfyUI の `GET /api/jobs` で job 一覧を取得。`--cu-api-options` に status/workflow_id/sort_by/sort_order/limit/offset を指定 |
| `comfy job` | ComfyUI の `GET /api/jobs/{job_id}` で `--cu-prompt-id` の job を取得 |
| `comfy job-cancel` | ComfyUI の `POST /api/jobs/{job_id}/cancel` で `--cu-prompt-id` の job を取消 |
| `comfy jobs-cancel` | ComfyUI の `POST /api/jobs/cancel` で `--cu-api-options` の `job_ids` 配列にある job を取消 |
| `models list --backend lmstudio|llama-cpp|vllm|ollama|tg|kc` | 指定した LLM server のモデル一覧 API を呼び出し、JSON を標準出力へ出力。llama.cpp は既定 `/v1/models` の list envelope/model ID と router `/models` の `data`/model ID を検証し、TG は admin key を使う |
| `models download --backend llama-cpp` | Router mode の `POST /models` で model と任意 sidecar の非同期取得を開始し、`success: true` を検証 |
| `models delete --backend llama-cpp` | Router mode の `DELETE /models` で指定 model または停止中 cache の sidecar を削除し、`success: true` を検証 |
| `models openai-list --backend tg|kc|lmstudio|ollama` | OpenAI 互換 `/v1/models` を取得する。list envelope と model ID を検証し、TG/Ollama は `object`/`created`/`owned_by` も検証して JSON を出力。KoboldCpp の既定 port は `5001`、model discovery は password 不要 |
| `models admin-list --backend kc` | KoboldCpp Admin `/api/admin/list_options` から切替可能な config/model filename 配列を取得する。非 router Admin mode を含み、既定 port は 5001、`--llm-api-key` の Admin password が必須 |
| `models reload-config --backend kc` | KoboldCpp Admin `/api/admin/reload_config` へ `--llm-model` の filename を送り、任意の `baseconfig` を加えたうえで `success: true` を検証する。既定 port は 5001、Bearer admin password は `--llm-api-key` で渡す |
| `admin-state check|save|load|clear --backend kc` | KoboldCpp Admin `/api/admin/{check_state,save_state,load_state,clear_state}` を Bearer 認証付きで呼び出す。save/load は `--llm-api-options` の非負整数 `slot`、check/clear は body なし。成功フラグと既知の数値 response fields を検証し JSON を出力。save は既存 slot を上書きし、clear は全保存 state を解放する |
| `models openai-show --backend tg|ollama` | OpenAI 互換 `/v1/models/{model}` から詳細を取得する。model ID を path segment として encode し、`id`/`object`/`created`/`owned_by` を検証して JSON を出力 |
| `models show --backend lmstudio` | LM Studio REST v0 `GET /api/v0/models/{model}` で指定モデルの詳細を取得し、モデル schema を検証して JSON を出力 |
| `models show --backend ollama|kc` | Ollama の `/api/show` で指定モデルの詳細を取得し、Ollama は既知 metadata field 型、KoboldCpp は固定 placeholder object を検証して JSON を出力 |
| `models running --backend ollama|kc` | Ollama/KoboldCpp の `/api/ps` で稼働中モデル一覧を取得。Ollama の model record schema、KoboldCpp の `models` object array を検証して JSON を出力 |
| `models version --backend ollama` / `models ollama-version --backend kc` | Ollama/KoboldCpp の `/api/version` で非空の version string を取得して JSON を出力。KoboldCpp の native `/api/v1/info/version` は `models version --backend kc` を維持 |
| `models info --backend tg` | Text Generation Web UI `/v1/internal/model/info` から現在のモデル名と LoRA 名を取得し、JSON を出力 |
| `models editor-list --backend sb` | Style-Bert-VITS2 Editor `/api/models_info` から TTS model metadata を取得する。既定 port は 8000、既知の response schema を検証する |
| `editor version --backend sb` | Style-Bert-VITS2 Editor `/api/version` から version string を取得し、JSON string response を検証する。method/path/body は固定し、既定 port は 8000 |
| `editor g2p|normalize --backend sb` | `--llm-prompt` または `--llm-prompt-file` のテキストを JSON request として Editor `/api/g2p` または `/api/normalize` へ送り、既知の response schema を検証する |
| `editor synthesis|multi-synthesis --backend sb` | `--llm-api-options` の `SynthesisRequest` または `lines` request を Editor へ POST し、WAV response を検証して `--sb-output-file` へ保存する |
| `editor dictionary-list|dictionary-add|dictionary-update|dictionary-delete --backend sb` | `/api/user_dict` の取得と `/api/user_dict_word` の CRUD を行う。update/delete は `--sb-editor-word-id` の canonical UUID を使用し、既存 request/response schema を検証する |
| `models info|model|max-length|max-context-length|soft-prompt|soft-prompts-list|version|true-max-context-length|performance|preloadstory --backend kc` | KoboldCpp のモデル・設定・バージョン・性能情報・preloaded story を取得して出力 |
| `models load --backend tg` | Text Generation Web UI `/v1/internal/model/load` へ `model_name` と任意の loader/template field を送り、`"OK"` を受け取る |
| `models unload --backend tg` | Text Generation Web UI `/v1/internal/model/unload` を呼び、`"OK"` を受け取る |
| `models create|copy|delete|pull|push --backend ollama` | Ollama の model lifecycle API を呼び、JSON/NDJSON 応答を標準出力へ出力 |
| `models load|unload|download|download-status --backend lmstudio` | LM Studio native REST のモデル管理・download status API を呼び、JSON 応答を標準出力へ出力 |
| `models load|unload --backend llama-cpp` | llama.cpp router mode の `/models/load`・`/models/unload` に `--llm-model` を送り、`success=true` を検証 |
| `server slots --backend llama-cpp` | llama.cpp `GET /slots` から slot state array を取得し、各 record の `id` と `is_processing` を検証して JSON を出力 |
| `slot-cache <save|restore|erase> --backend llama-cpp` | llama.cpp `POST /slots/{id_slot}?action=...` で prompt cache を保存・復元・消去する。router mode は body の `model` で選択し、成功応答の slot ID、cache filename、件数を検証 |
| `server metrics --backend llama-cpp` | llama.cpp `GET /metrics` の Prometheus text を標準出力へ出力し、`llamacpp:` metric records を検証。`--llm-model` があれば `model` query として URL encode する。server 起動時に `--metrics` が必要で、router mode では model が必須 |
| `server properties --backend llama-cpp` | llama.cpp `GET /props` から既定 generation settings、slot 数、modalities、sleep 状態などの JSON を取得・検証。runtime metadata を保持し、router mode では `--llm-model` を `model` query に encode する |
| `apply-template create --backend llama-cpp` | llama.cpp `POST /apply-template` に chat `messages` を送り、推論せず model chat template 適用後の `prompt` を取得・検証する |
| `speech transcribe --backend llama-cpp` | llama.cpp `POST /v1/audio/transcriptions` または `--llm-api-path /audio/transcriptions` で選ぶ alias へ multipart body file と Content-Type boundary を送り、JSON 応答の `text` field を検証する。他応答形式は body をそのまま出力する |
| `speech transcribe --backend tg` | TG `POST /v1/audio/transcriptions` へ `--llm-audio-file` から multipart `file` と optional `language` / Whisper `model` を送り、JSON response の string `text` を検証して出力する。model 省略時は `tiny` |
| `speech transcribe --backend kc` | KoboldCpp native `POST /api/extra/transcribe` へ `--llm-audio-file` から multipart `file` を送り、optional `language` / `prompt` を form fields として渡す。WAV/MP3/FLAC を受け付け、JSON response の string `text` を検証する。model field は送らない。既定 port は 5001 |
| `speech transcribe --backend vllm` | vLLM `POST /v1/audio/transcriptions` へ `--llm-audio-file` と `--llm-model` から multipart `file` / `model` を作り、`--llm-api-options` の追加 form fields を送る。JSON 応答の `text` と optional transcription metadata を検証する。`stream:true` は既定の `json` response format で `transcription.chunk` choice/delta/usage と `[DONE]` を検証する。`response_format:diarized_json` は SSE event と `transcript.text.done` / `[DONE]` 終端を検証する。どちらも受信 chunk を逐次出力する |
| `speech translate --backend vllm` | vLLM `POST /v1/audio/translations` へ `--llm-audio-file` と `--llm-model` から multipart `file` / `model` を作り、`--llm-api-options` の追加 form fields を送る。JSON 応答の `text` と optional translation metadata を検証する。`stream:true` は Chat Completions 形式の SSE choice/delta/usage と `[DONE]` を検証し、受信 chunk を逐次出力する |
| `speech transcribe|translate --backend ollama` | Ollama OpenAI-compatible transcription / translation routes へ multipart `file` / `model` と追加 form fields を送り、JSON `text` / segment / word metadata を検証する。両 operation の `stream:true` は SSE transcript delta/final event を検証しながら逐次出力。text / subtitle 応答は内容をそのまま出力する |
| `speech translate --backend ollama` | Ollama v0.40.12+ `POST /v1/audio/translations` へ multipart `file` / `model` と `to_language` などの追加 form fields を送り、JSON `text` / metadata を検証する。text / subtitle 応答は内容をそのまま出力する |
| `speech realtime-transcribe --backend llama-cpp` | llama.cpp WebSocket `/v1/realtime?intent=transcription` へ PCM16 mono 音声ファイルを約100 ms単位で送る。`session.created` 後に sample rate を設定し、`session.updated` の確認後に音声を開始する。transcript delta を標準出力へ逐次出力し completion event まで受信する |
| `speech realtime-transcribe --backend vllm` | vLLM WebSocket `/v1/realtime` へ Realtime 対応 model を設定し、PCM16 mono 16 kHz 音声 file を送る。`session.created` 後に session.update と初期 commit を送り、最後の commit の後に `transcription.done` を受信するまで transcript delta を標準出力へ逐次出力する |
| `chat-control reasoning-end --backend llama-cpp` | llama.cpp `POST /v1/chat/completions/control` に in-flight chat `id` と `reasoning_end` action、任意 router model を送り、`success` と optional `message` を検証する。対象 completion は開始時に `reasoning_control:true` を指定している必要がある |
| `stream-session resume|lookup|cancel --backend llama-cpp` | native streaming completion に `--llm-conversation-id` を付けて開始し、`X-Conversation-Id` で同じ ID を登録する。resume は `GET /v1/stream` へ `conv_id` と byte `from` offset を送り SSE を逐次出力。lookup は `POST /v1/streams/lookup`、cancel は `DELETE /v1/stream` を使う |
| `loras list|set --backend llama-cpp` | `GET /lora-adapters` から loaded adapter と global scale を取得し、`POST /lora-adapters` で adapter ID ごとの global scale を更新。POST 応答の `success:true` を検証する。router mode の list は `--llm-model` で対象を選択できる。set は router の POST body routing と endpoint の array body が両立しないため single-model server のみ対応 |
| `completion create --backend llama-cpp` | llama.cpp native `POST /completion` に prompt/options JSON を送り、completion object または複数 prompt の array を検証。`--llm-api-path /completions` で同一 handler alias を選択できる。`stream:true` は SSE を逐次出力 |
| `infill complete --backend llama-cpp` | llama.cpp native `POST /infill` に prefix/suffix、optional extra code context、generation options を送り、completion response または `stream:true` の SSE を出力。FIM token のある model が必要 |
| `speech create --backend llama-cpp|ollama` | OpenAI-compatible `POST /v1/audio/speech` の WAV/PCM binary response を `--llm-output-file` へ保存。llama.cpp は `--llm-api-path /audio/speech` で unversioned alias も選択可能。Ollama は v0.40.8+、model、voice string、speed 1 に対応し、既定 port は 11434。llama.cpp は任意で native `POST /tts` を選択でき、JSON/multipart speaker reference、WAV/PCM/PCM16、音声生成 response streaming に対応 |
| `speech create --backend kc` | 既定では KoboldCpp native `POST /api/extra/tts` へ JSON `input` と voice/language/seed options を送信する。`--llm-api-path /tts_to_audio` では XTTS `POST /tts_to_audio` へ JSON `text`、optional `speaker_wav`/`language` を送信する。両経路で WAV/MP3 content type の非空 binary response を検証し `--llm-output-file` へ保存。native 経路のみ `use_mp3` alias を受け付ける。既定 port は 5001 |
| `speech speakers --backend kc` | KoboldCpp `GET /api/extra/speakers_list` を既定で呼び出し、または `--llm-api-path /v1/audio/voices|/audio/voices|/speakers_list|/speakers` で OpenAI/XTTS 互換 route を選択する。ネイティブ/XTTS speaker-list JSON string array、OpenAI 互換 `{status:"ok",voices:string[]}`、XTTS `/speakers` JSON object array を検証し、応答 JSON を標準出力へ返す。endpoint は API password 不要。既定 port は 5001 |
| `music prepare|generate|transcribe --backend kc` | KoboldCpp native `/api/extra/music/prepare` は JSON options を送り plan object を出力。`/api/extra/music/generate` は `--llm-api-options` または JSON `--llm-api-body-file` から plan を読み、requested WAV/MP3 binary response を `--llm-output-file` に保存。`/api/extra/music/transcribe` は `--llm-audio-file` を multipart upload し、`text` と `abc` を含む JSON を出力する。JSON の generation options で MP3 を選べる。既定 port は 5001 |
| `--llm-realtime-sample-rate` | llama.cpp Realtime transcription の PCM16 mono sample rate。`speech realtime-transcribe --backend llama-cpp` では 8000〜192000 Hz を必須とする。vLLM は 16000 Hz 固定のため省略でき、指定する場合は 16000 のみ受け付ける。入力 file に WAV header は含めない |
| `responses create --backend kc|lmstudio|llama-cpp|ollama` | OpenAI Responses `POST /v1/responses` へ model/input を含む JSON を送り、通常は response object、`stream:true` では受信 SSE bytes を逐次標準出力へ出力。KoboldCpp は既定 port 5001 で `--llm-api-path /responses` により documented alias を選択可能。llama.cpp は既定 port 9931 で同 alias を選択可能、Responses input を Chat Completions request に変換する。Ollama は v0.13.3+ の stateless API のみ対応し、`previous_response_id` と `conversation` を拒否 |
| `responses compact --backend ollama` | Ollama `POST /v1/responses/compact` へ stateless `model`/`input` を送り、response envelope と compaction item / usage を検証して `encrypted_content` を保持した JSON を出力 |
| `responses count-tokens --backend llama-cpp` | `POST /v1/responses/input_tokens` へ Responses input を送り、`response.input_tokens` object と非負の `input_tokens` を検証して出力。`--llm-api-path /responses/input_tokens` で route alias を選択可能 |
| `chat-completions count-tokens --backend llama-cpp` | `POST /v1/chat/completions/input_tokens` へ model/messages を送り、`response.input_tokens` object と非負の `input_tokens` を検証して出力。`--llm-api-path /chat/completions/input_tokens` で unversioned alias を選択可能 |
| `lmstudio-chat create --backend lmstudio` | LM Studio native `POST /api/v1/chat` へ model/input を含む JSON を送り、通常は chat response object、`stream:true` では named SSE events を byte 単位で逐次標準出力へ出力。event 名と JSON type、`chat.start` / `chat.end` の完了、終端 result を検証し、`error` event は出力後に command failure とする |
| `ollama-chat create --backend ollama` | Ollama native `POST /api/chat` へ model/messages/tools を含む JSON を送り、非 streaming response JSON または `stream:true` の NDJSON records を出力。streaming records は assistant message、metrics、終端 chunk を検証し、原文を保持する。API key は Bearer authorization で送る。 |
| `ollama-generate create --backend ollama` | Ollama native `POST /api/generate` へ model/prompt と API 固有 JSON fields を送り、`stream:false` の JSON response または既定/`stream:true` の NDJSON records を出力。response field、metrics、終端 record、NDJSON media type を検証し、record bytes を保持する。 |
| `usage show --backend ollama` | `GET https://ollama.com/api/usage` に Bearer API key と `range`/`scope`/optional `group_by=model` を送り、totals、buckets、model groups の response contract を検証して JSON を出力。既定 range は7日。 |
| `balance show --backend ollama` | `GET https://ollama.com/api/balance` に Bearer API key を送り、current credits または legacy session/weekly limits を検証して JSON を出力。 |
| `cloud status --backend ollama` | Local Ollama の experimental `GET /api/status` を呼び出し、`cloud.disabled` と `cloud.source` (`none`/`env`/`config`/`both`) を検証して JSON を出力。v0.16.2 以降。 |
| `account show --backend ollama` | Local Ollama `POST /api/me` を呼び出す。signed-in 時は UUID/email/name と optional profile fields の JSON を検証し、signed-out の HTTP 401 は `error: unauthorized` と HTTPS `signin_url` を検証して JSON を出力。 |
| `account signout --backend ollama` | Local Ollama `POST /api/signout` を呼び出し、HTTP success と JSON `null` または空 body を検証。サーバーに保持された account を Ollama Cloud から切断する。 |
| `blobs exists --backend ollama --ollama-blob-digest sha256:<64-lowercase-hex>` | `HEAD /api/blobs/{digest}` を呼び出し、200/404 を `exists` JSON に変換。 |
| `blobs create --backend ollama --ollama-blob-digest sha256:<64-lowercase-hex> --llm-api-body-file <file>` | file reader 注入で raw bytes を読み、`application/octet-stream` の `POST /api/blobs/{digest}` を行い、新規作成の201または既存 blob の200を検証。 |
| `models recommendations --backend ollama` | Ollama の experimental `GET /api/experimental/model-recommendations` を呼び出し、model recommendation fields、thinking controls、app mapping の schema を検証して JSON を出力。v0.22.1 以降。 |
| `web search --backend ollama` | `POST https://ollama.com/api/web_search` に query と 1～10 の max_results を送信し、各 result の title/url/content 文字列を検証して JSON を出力。 |
| `web fetch --backend ollama` | `POST https://ollama.com/api/web_fetch` に URL を送り、title/content 文字列と links[] の string 要素を検証して JSON を出力。 |
| `embeddings create --backend ollama|kc` | Native `/api/embed` を既定で使い、入力数と一致する同一次元ベクトルを検証。KC は既定 port 5001、Ollama は 11434。KC は `--llm-embedding-target /v1/embeddings` で OpenAI-compatible route、`/api/extra/embeddings` で native route を選択できる。後者は単一の非空 `input` 文字列と任意の boolean `truncate` を送り、OpenAI-style records/model/usage response を検証する。`--llm-embedding-target /api/embeddings` では `--llm-prompt` に単一の非空入力を要求し、deprecated な旧形式の `embedding` vector を扱う。`/v1/embeddings` では OpenAI-compatible の data record/vector/index/model/usage schema を検証する。 |
| `generate --backend ollama` with OpenAI completion target override | `/v1/completions` または `/v1/chat/completions` を選択すると OpenAI-compatible request/response path を使う。片方だけを指定したときはもう片方も compatibility endpoint を既定にする。`--llm-api-options` で completion の suffix/best_of/echo/logit_bias/user/n:1 と chat の response_format/reasoning_effort/reasoning を追加できる。generated fields は override 不可。native `/api/generate` / `/api/chat` は default routes。 |
| `decisions create --backend lmstudio` | LM Studio `POST /v1/decisions` へ model/input/questions JSON を送り、answers を含む response JSON を標準出力へ出力 |
| `decisions create --backend vllm` | vLLM `POST /v1/decisions` へ text input と predicate/choice/score questions を送り、1質問ごとの answers と optional usage を検証して response JSON を出力 |
| `messages create --backend tg|lmstudio|vllm|llama-cpp|ollama` | Anthropic `POST /v1/messages` へ Messages JSON を送り、message JSON または `stream:true` の SSE events を標準出力へ出力。既定 port は TG 5000、LM Studio 1234、vLLM 8000、llama.cpp 9931、Ollama 11434。TG は model 省略時にロード中の model を使い、LM Studio/vLLM/llama.cpp/Ollama では model が必須。TG/LM Studio は `x-api-key`、vLLM/llama.cpp/Ollama は Bearer API key を使う。Ollama には既定 `anthropic-version: 2023-06-01` を付け、未対応の `tool_choice`、`metadata`、prompt cache fields を拒否する。Ollama の count-tokens は非対応で、count-tokens は vLLM/llama.cpp のみ |
| `messages count-tokens --backend vllm|llama-cpp` | Anthropic `POST /v1/messages/count_tokens` へ model/messages と optional token-count settings を送り、非負整数 `input_tokens` と任意の context-management summary を検証して出力。既定 port は vLLM 8000、llama.cpp 9931。 |
| `vertex-ai predict --backend llama-cpp` | llama.cpp `AIP_MODE=PREDICTION` の `POST /predict`（`AIP_PREDICT_ROUTE` により変更可能）へ Vertex AI JSON を送り、direct chat response、`instances` / `predictions` envelope、単一 instance の SSE を処理。`@requestFormat` で内部 route の alias/path を選択。既定 port は 9931。 |
| `systemone create --backend lmstudio` | LM Studio Jev-compatible `POST /v1/systemone` へ model/state/questions JSON を送り、question ID 対応の answers JSON を標準出力へ出力 |
| `systemone create --backend vllm` | vLLM `POST /v1/systemone` へ model/state/questions JSON を送り、各 question ID に対応する answers を検証して JSON を標準出力へ出力 |
| `systemone create --backend ollama` | Ollama `POST /v1/systemone` へ model/state/questions と任意 images/keep_alive を送り、各 question ID の answer と input/output token usage を検証して JSON を標準出力へ出力。Ollama v0.35.0+。クラウド model はサインイン済み local server 経由で v0.40.5+。 |
| `batch-chat create --backend vllm` | vLLM `POST /v1/chat/completions/batch` へ複数 conversation を送り、conversation ごとの choices JSON を標準出力へ出力 |
| `rerank create --backend vllm|llama-cpp` | vLLM の `/v1/rerank` または llama.cpp の `/reranking` へ request JSON を送り、結果形式別に index と score を検証して標準出力へ出力。llama.cpp は Jina `documents` / object response と TEI `texts` / array response に対応 |
| `pooling create --backend vllm` | vLLM `POST /pooling` へ model/input と任意 task を送り、任意の入れ子構造を保った pooling JSON を検証して標準出力へ出力 |
| `classify create --backend vllm` | vLLM `POST /classify` へ input を送り、各入力の label・probability vector・class 数を検証して標準出力へ出力 |
| `score create --backend vllm` | vLLM `POST /score` または `/v1/score` へ queries/documents を送り、各 score と input index を検証して出力。route は `--llm-api-path` で選択 |
| `cohere-embed create --backend vllm` | vLLM `POST /v2/embed` へ Cohere Embed v2 の texts/images/inputs と embedding options を送り、各 requested type の vector 数・値型を検証して出力 |
| `moderations create --backend tg` | Text Generation Web UI `POST /v1/moderations` へ input を送り、moderation results JSON を標準出力へ出力 |
| `images generate --backend tg` | Text Generation Web UI `POST /v1/images/generations` へ prompt と任意の画像生成 JSON fields を送り、`created` と `data[]` の画像 JSON 応答を検証して出力 |
| `images generate --backend kc` | KoboldCpp `POST /v1/images/generations` または `/images/generations` へ JSON body を送り、base64 PNG を検証・復号して `--llm-output-file` へ保存 |
| `images edit --backend kc` | KoboldCpp `POST /v1/images/edits` または `/images/edits` へ画像・任意 mask と JSON options を multipart で送り、単一 base64 PNG を検証・復号して保存 |
| `images interrogate --backend kc` | KoboldCpp の A1111互換 `POST /sdapi/v1/interrogate` へ1画像を Base64 JSON で送り、CLIP/DeepDanbooru caption を検証して出力 |
| `images progress --backend kc` | KoboldCpp の A1111互換 `GET /sdapi/v1/progress` から genkey/skip_current_image を指定して進捗 JSON を検証・取得 |
| `images upscalers --backend kc` | KoboldCpp の A1111互換 `GET /sdapi/v1/upscalers` を呼び、利用可能な upscaler 名と任意 metadata を検証・取得 |
| `images upscale --backend kc` | KoboldCpp の A1111互換 `POST /sdapi/v1/upscale` へ1画像と Extras options を送り、base64 PNG/JPEG/WebP を検証・復号して拡張子を合わせて保存 |
| `images upscale-batch --backend kc` | KoboldCpp の A1111互換 `POST /sdapi/v1/extra-batch-images` へ複数画像を一括送信し、結果数と各画像データを検証して `--llm-output-file` を基に連番・形式別ファイルへ保存 |
| `health check --backend tg` | Text Generation Web UI `GET /v1/internal/health` を呼び、health JSON を標準出力へ出力 |
| `health check --backend llama-cpp` | llama.cpp public `GET /health` を呼び、`status=ok` を含む JSON を検証して出力。`--llm-api-path /v1/health` で versioned alias を選択可能。モデル準備中の HTTP 503 は失敗、API key は送信しない |
| `health check --backend ollama` | Ollama の `GET /` を呼び、HTTP 成功と本文 `Ollama is running` を検証して出力。既定 port は `11434` |
| `health check --backend vllm` | vLLM `GET /health` liveness probe を呼び、2xx 応答を成功として body を標準出力へ出力 |
| `health ready --backend vllm` | vLLM `GET /health_generate` readiness probe を呼び、2xx 応答を成功、HTTP 503 等を失敗として扱う |
| `server version --backend vllm` | vLLM `GET /version` を呼び、`version` が空でない文字列の JSON object を検証 |
| `server load --backend vllm` | vLLM `GET /load` を呼び、非負整数 `server_load` を含む JSON object を検証 |
| `server metrics --backend vllm` | vLLM `GET /metrics` を呼び、Prometheus HELP/TYPE records を含む body を標準出力へ出力 |
| `server tokenizer-info --backend vllm` | vLLM `GET /tokenizer_info` を呼び、tokenizer configuration JSON object を標準出力へ出力。endpoint は server 起動時の `--enable-tokenizer-info-endpoint` が必要 |
| `server info --backend vllm` | vLLM `GET /server_info?config_format=json` を呼び、設定・環境情報を含む JSON object を検証して出力。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server pause --backend vllm` | vLLM `POST /pause?mode=<abort|wait|keep>` で generation を pause。`--llm-server-pause-mode` の既定 `abort` は実行中 request を中断する。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server checkpoint-prepare|checkpoint-status|checkpoint-restore --backend vllm` | vLLM process checkpoint lifecycle を実行・照会する。prepare は POST で `--llm-server-checkpoint-mode` (`abort`/`wait`/`keep`、既定 `wait`) を渡し、status は GET で200/503/500の state response を返し、restore は POST で復帰する。server 起動時に `--enable-sleep-mode` が必要 |
| `server ping --backend vllm` / `server invocations --backend vllm` | SageMaker health check は GET (任意 `--llm-api-method POST`) で空応答、invocations は JSON `--llm-api-options` を POST し model task に応じた inference response をそのまま返す。どちらも `--api-key` で保護されない |
| `server scale-elastic-ep --backend vllm` / `is-scaling-elastic-ep` | POST `/scale_elastic_ep` に `--llm-server-elastic-ep-options` (`new_data_parallel_size` 必須正整数、`drain_timeout` 任意正整数) を送り、POST `/is_scaling_elastic_ep` で status metadata を取得する。API key 保護外。Elastic EP/EPLB runtime configuration が必要 |
| `server resume --backend vllm` | vLLM `POST /resume` で generation を再開。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server is-paused --backend vllm` | vLLM `GET /is_paused` から pause 状態の boolean を取得。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server weight-info --backend vllm` | vLLM `GET /weight_info` から最新の確定済み weight version JSON object を取得。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server world-size --backend vllm` | vLLM `GET /get_world_size?include_dp=true` から data parallelism を含む positive integer `world_size` を取得。`--llm-server-world-size-include-dp false` で data parallelism を除外。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server is-sleeping --backend vllm` | vLLM `GET /is_sleeping` から boolean `is_sleeping` を取得。server 起動時の `VLLM_SERVER_DEV_MODE=1` と `--enable-sleep-mode` が必要 |
| `server sleep --backend vllm` | vLLM `POST /sleep` で level 0〜2 の sleep と既存 request の処理 mode を指定 |
| `server wake-up --backend vllm` | vLLM `POST /wake_up` で engine を復帰。`--llm-server-wake-up-tags` により weights、KV cache、scheduling を選択可能 |
| `server release-kv-cache --backend vllm` | level 0 pause 完了後に vLLM `POST /release_kv_cache_memory` で KV cache の物理 GPU memory を解放 |
| `server reset-prefix-cache --backend vllm` | vLLM `POST /reset_prefix_cache` で prefix cache を reset。`--llm-server-reset-running-requests` と `--llm-server-reset-external-cache` で実行中 request と external connector cache の扱いを指定 |
| `server reset-mm-cache --backend vllm` | vLLM `POST /reset_mm_cache` で multimodal processor cache を reset。`VLLM_SERVER_DEV_MODE=1` が必要 |
| `server reset-encoder-cache --backend vllm` | vLLM `POST /reset_encoder_cache` で encoder output cache を reset。weight update 後の stale encoder output invalidation に使う。`VLLM_SERVER_DEV_MODE=1` が必要 |
| `server kv-event-sources --backend vllm` | vLLM `GET /kv_event_sources` から DP rank ごとの KV event publisher 設定 object を取得する。engine core のない render-only server では空 object を返す。internal endpoint の情報を含む場合があり、API key 保護対象外 |
| `server fault-tolerance-apply --backend vllm` / `fault-tolerance-status` | vLLM `POST /v1/fault_tolerance/apply` で retry/scale_down を各 engine に指示し、`GET /v1/fault_tolerance/status` で `schema_version`、engine count、rank status を取得する。apply body は `--llm-api-options` で渡す。両 operation は `--enable-fault-tolerance`、`--enable-expert-parallel`、FT 対応 all2all backend が必要で、scale_down は EPLB/redundant experts と checkpoint へのアクセスも必要 |
| `server start-profile --backend vllm` / `stop-profile` | vLLM `POST /start_profile` / `POST /stop_profile` で profiler を開始・停止。開始時は `--llm-server-profile-options` に任意の JSON object を指定可能 |
| `server init-weight-transfer|start-weight-update|start-draft-weight-update|update-weights|finish-weight-update|set-weight-version|shutdown-weight-transfer --backend vllm` | vLLM `POST /init_weight_transfer_engine`、`/start_weight_update`、`/start_draft_weight_update`、`/update_weights`、`/finish_weight_update`、`/update_weight_version`、`/shutdown_weight_transfer_engine` の control plane lifecycle。init/update には `init_info` / `update_info`、set-version には `new_version` を `--llm-server-weight-transfer-options` で指定 |
| `server abort-requests --backend vllm` | vLLM `POST /abort_requests` で request を中断。`--llm-server-abort-request-ids` を省略すると全 in-flight request を対象とする |
| `server abort-token-requests --backend vllm` | vLLM `POST /inference/v1/abort_requests` で token-generation request ID を非同期中断。`--llm-server-abort-request-ids` は必須で、`/inference` の API-key 認証を適用する。`--tokens-only` server では `--llm-api-path /abort_requests` で非認証 alias を明示できる |
| `server collective-rpc --backend vllm` | vLLM `POST /collective_rpc` を実行。`--llm-server-collective-rpc-options` に method、文字列 args/kwargs、任意 timeout を指定し、worker result array を受け取る。任意 worker method 実行のため開発環境に限定する |
| `server weight-checker --backend vllm` | vLLM `POST /weight_checker` に `action=checksum|reset|compare` を送り、checksum map、reset status、または baseline 比較結果を検証する。`reset` は全 model weight をゼロにする |
| `token-generation create --backend vllm` | token ID prompt と `sampling_params` を vLLM `POST /inference/v1/generate` へ渡す。`output_mode` に応じ token IDs、text、または `parse_context` を使った assistant message/delta を検証する。`stream:true` では SSE choices、usage chunk、`[DONE]` を検証し、raw bytes を逐次出力する。route は `--enable-scale-out` または `--tokens-only` で利用可能 |
| `generation stop --backend tg` | Text Generation Web UI `POST /v1/internal/stop-generation` を呼び、JSON string `"OK"` を受け取る |
| `logits get --backend tg` | Text Generation Web UI `POST /v1/internal/logits` へ prompt/options を送り、logits JSON を出力 |
| `chat-prompt create --backend tg` | Text Generation Web UI `POST /v1/internal/chat-prompt` へ messages/options を送り、整形済み prompt JSON を出力 |
| `loras list --backend tg` | Text Generation Web UI の admin API `GET /v1/internal/lora/list` から LoRA 名一覧を取得 |
| `loras load --backend tg` | admin API `POST /v1/internal/lora/load` に `lora_names` 配列を送り、`"OK"` を受け取る |
| `loras unload --backend tg` | admin API `POST /v1/internal/lora/unload` を呼び、`"OK"` を受け取る |
| `loras list --backend vllm` | `GET /v1/models` を呼び、served model とロード済み LoRA adapter を確認できるモデル一覧を検証して出力 |
| `loras load --backend vllm` | `POST /v1/load_lora_adapter` に `lora_name` / `lora_path` と任意 dynamic load option を送り、成功 body を出力 |
| `loras unload --backend vllm` | `POST /v1/unload_lora_adapter` に `lora_name` を送り、成功 body を出力 |
| `loras sagemaker-load --backend vllm` | `POST /adapters` に `name` / `src` と任意 dynamic load option を送り、成功 body を出力。入力 options は `lora_name` / `lora_path` を受け付ける |
| `loras sagemaker-unload --backend vllm` | `DELETE /adapters/{adapter_name}` を呼ぶ。入力 options の `lora_name` を path segment として URL encode する |
| `backend-api request|stream --backend <tg|kc|sb|lmstudio|llama-cpp|vllm|ollama>` | 任意 backend HTTP route へ method/path と JSON または raw body、Content-Type、追加 header を送る。`request` は応答全体、`stream` は受信 chunk を標準出力へ逐次出力。SB は `--sb-host` / `--sb-port` を既定接続先とし、FastAPI OpenAPI/docs/custom routes にもアクセスできる。KC は websearch、multiplayer、server-side data API、llama.cpp は conditional `/tools/tasks` JSON/SSE management API もこの経路で利用できる |
| `backend-api mcp --backend kc` | JSON-RPC 2.0 `initialize`、`tools/list`、`tools/call` を KoboldCpp `/mcp` へ POST し、request params、response ID、success/error envelope、および method-specific result を検証する。JSON-RPC error と tool content はそのまま出力 |
| `backend-api request|stream --backend <tg|kc|sb|lmstudio|llama-cpp|vllm|ollama>` | 任意 backend HTTP route へ method/path と JSON または raw body、Content-Type、追加 header を送る。`request` は応答全体、`stream` は受信 chunk を標準出力へ逐次出力。SB は `--sb-host` / `--sb-port` を既定接続先とし、FastAPI OpenAPI/docs/custom routes にもアクセスできる。KC は websearch、multiplayer、server-side data API、llama.cpp は conditional `/tools/tasks` JSON/SSE management API もこの経路で利用できる |
| `backend-api handshake --backend <tg|kc|sb|lmstudio|llama-cpp|vllm|ollama>` | 指定 route へ WebSocket Upgrade handshake を送り、成功後に normal close する。request body と Content-Type は使わず、application frame の送受信はしない。 |
| `backend-api websocket --backend <tg|kc|sb|lmstudio|llama-cpp|vllm|ollama>` | 指定 route で JSON object text frames を送受信する。frame 数は `--llm-api-ws-receive-count`、送信 frame は `--llm-api-ws-send` で指定し、`sb` では `--sb-host` / `--sb-port` を既定接続先に使う。 |
| `embeddings create --backend tg|kc|lmstudio|llama-cpp|vllm|ollama` | 指定した LLM server の embeddings API を呼び出し、応答 JSON を標準出力へ出力 |
| `Tokenize encode --backend llama-cpp` | llama.cpp の既定 `/tokenize` へテキストと tokenizer option を送り、token JSON を標準出力へ出力 |
| `Tokenize decode --backend llama-cpp` | llama.cpp の既定 `/detokenize` へ token ID を送り、テキスト JSON を標準出力へ出力 |
| `Tokenize encode --backend tg` | Text Generation Web UI の `/v1/internal/encode` へ text を送り、token ID と長さの JSON を標準出力へ出力 |
| `Tokenize decode --backend tg` | Text Generation Web UI の `/v1/internal/decode` へ token ID を送り、text の JSON を標準出力へ出力 |
| `Tokenize encode|decode --backend kc` | KoboldCpp の `/api/extra/Tokenize` または `/api/extra/Detokenize` へ prompt / token ID を送り、応答 JSON を出力 |
| `Tokenize encode --backend vllm` | vLLM `POST /tokenize` へ prompt と任意 tokenizer fields を送り、token/count/model-length response schema を検証 |
| `Tokenize decode --backend vllm` | vLLM `POST /detokenize` へ token ID を送り、`prompt` string response を検証 |
| `grammar convert --backend kc` | `schema` object を KoboldCpp `/api/extra/json_to_grammar` へ送り、生成 grammar を JSON で出力 |
| `generation stream --backend kc` | generation JSON を `/api/extra/generate/stream` へ送り、SSE event を逐次標準出力へ出力 |
| `generation check|abort|logprobs --backend kc` | generation check/abort または `/api/extra/last_logprobs` を呼び出す。check/logprobs は `--llm-api-options` に `genkey` を指定すると対象 request を選択する |
| `server start` | サーバープロセスを起動し、指定 TCP ポートへの接続を待機 |
| `server stop` | 実行ファイル名またはフルパスに一致するプロセスを終了 |
| `png extract` | PNG ファイルから生成パラメーターを抽出して標準出力へ出力 |

vLLM の route 登録は対応 task、`VLLM_SERVER_DEV_MODE`、sleep/fault-tolerance flags、FastAPI docs flags で変わる。endpoint plugin は `VLLM_PLUGINS` の明示 allowlist と task 条件を満たすと core route を追加または同じ method/path で置換でき、`--middleware` も認証挙動を変更できる。標準 `--api-key` middleware が保護する path prefix は `/v1`、`/v2`、`/inference`、`/cohere` に限られる。管理 route は専用 command を使う前に接続先の frontend、task、feature flags、plugin/middleware、外部認証を確認する。

テキスト生成バックエンドでは `--llm-mode completions`（既定）または `chat-Completions` を選べます。Completions はプロンプト文字列を API に送り、トークン数を確認しながら複数回に分けて生成を継続できます。Text Generation Web UI は `/v1/internal/token-count` に `{text}` を送り、`length` を読みます。OpenAI-compatible backends は標準 Completions/chat request JSON を使い、token count を `usage.prompt_tokens` から読みます。Ollama は native generate/chat JSON を使い、token count は `prompt_eval_count` から読みます。Chat Completions は会話 JSON を保存します。画像入力は既存の chat message 形式で送信します。専用 adapter のない HTTP operation は `backend-api request` で呼び出せます。SSE 等の HTTP streaming response は `backend-api stream` で raw chunk を逐次転送します。Text Generation Web UI、KoboldCpp、vLLM、Ollama、LM Studio、llama.cpp の OpenAI-compatible Completions/chat streams は request mode、SSE choice/usage fields、`[DONE]` 終端を検証します。LM Studio は OpenAI-compatible `/v1/*` に加え、旧 REST v0 の `/api/v0/completions` と `/api/v0/chat/completions` を同じ validator で扱います。llama.cpp の `/completions` と `/chat/completions` unversioned aliases も同じ validator を使い、query string と元の response chunks を保持します。llama.cpp router `/models/sse` は `model` / `event` と optional `data` envelope を検証します。KoboldCpp stream が `finish_reason: "error"` または error object を返した場合、Hermit は raw chunk を転送した後に command failure を返します。`backend-api handshake` は WebSocket Upgrade と normal close を実行し、application frame は処理しません。`backend-api websocket` は text frame の送受信を行います。WebSocket connect、handshake、frame 操作、close はそれぞれ設定した network connect/request timeout を TCP stream の期限として適用します。対応 route と request field は [バックエンド API 対応台帳](BACKEND_WEB_API_COVERAGE.md) を参照してください。

### 共通オプション

| オプション | 実装上の既定値・動作 |
| --- | --- |
| `--help`, `-h` | ヘルプを表示して終了 |
| `generate --backend` | `tg`, `kc`, `lmstudio`, `llama-cpp`, `vllm`, `ollama`, `sd`, `sb`, `cu` のいずれか。生成コマンドで必須 |
| `--path-base` | `.`。相対パスの基準 |
| `--logging-level` | `info`。`trace`, `debug`, `info`, `warning`, `error`, `fatal` |
| `--logging-file` | `log`。空文字ならファイルログなし |
| `--config` | `config.ini` |
| `--logging-console` | 既定 `false`。true の場合はログをコンソールにも出力。false の場合、生成結果を標準出力へ出力 |
| `--iteration-count` | `1`。`-1` は無限反復 |
| `--variable` | `key=value` 形式のマクロ変数を複数指定 |
| `--iteration-phases` | 既定は空文字列 1 件。複数指定可 |
| `--random-seed` | `-1` は反復ごとに乱数で seed を決定 |
| `--network-connect-timeout` | 接続確立の上限秒数。既定 `10` |
| `--network-request-timeout` | 要求送信から応答受信完了までの上限秒数。既定 `0`（タイムアウトなし） |

設定ファイルは INI 形式です。コマンドラインで指定した値が設定ファイルの値より優先されます。起動後に `--variable` の値をマクロ変数として登録します。

### 実装済みコマンドラインオプション一覧

以下の表は `Hermit/command_line.cpp` の `command_line::make_options_description()` に登録されたオプションから作成しています。短縮形の `—` は短縮形がありません。共通オプション表は実装上の既定値を記載し、バックエンド別の表は送信する API フィールドとその用途を示します。全項目の現在の既定値は `Hermit --help` でも確認できます。

#### 共通・制御

| オプション名 | 省略形 | デフォルト値 | 機能 |
| --- | --- | --- | --- |
| `--help` | `-h` | — | ヘルプを表示する。 |
| `--backend` | — | — | `generate`、`models`、`lmstudio-chat create`、`ollama-chat create`、`ollama-generate create`、`responses create|count-tokens`、`chat-completions count-tokens`、`decisions create`、`messages create`、`systemone create`、`batch-chat create`、`rerank create`、`pooling create`、`classify create`、`score create`、`cohere-embed create`、`moderations create`、`images generate`、`health check|ready`、`server version|load|metrics|kv-event-sources|tokenizer-info|info|pause|resume|is-paused|weight-info|world-size|is-sleeping|sleep|wake-up|release-kv-cache|reset-prefix-cache|reset-mm-cache|reset-encoder-cache|start-profile|stop-profile|init-weight-transfer|start-weight-update|start-draft-weight-update|update-weights|finish-weight-update|set-weight-version|shutdown-weight-transfer|abort-requests|collective-rpc`、`embeddings create`、`Tokenize` の backend を選択する。両方の `count-tokens` は llama.cpp のみ対応する。 `decisions create` は LM Studio と vLLM をサポートし、backend 別の request validation を行う。 |
| `--llm-server-collective-rpc-options` | — | vLLM collective RPC の JSON object。必須 `method`、任意の string array `args`、string value の `kwargs`、非負 numeric または null `timeout`。 |
| `--llm-server-weight-checker-options` | — | vLLM weight checker の action と optional baseline を JSON object で指定する。compare baseline は tensor name から64桁 SHA-256 hex への object。reset は全 model weight をゼロにする破壊的操作。 |
| `--path-base` | — | `.` | 相対パスの基準ディレクトリを指定する。 |
| `--logging-level` | — | `info` | 記録する最低ログレベルを指定する。 |
| `--logging-file` | — | `log` | ログファイルを指定する。 |
| `--config` | — | `config.ini` | 設定ファイルを指定する。 |
| `--logging-console` | — | `false` | ログのコンソール出力を有効にする。 |
| `--security-allow-process-exec` | — | `false` | `exec(...)` マクロから子プロセスを起動する機能を明示的に許可する。 |
| `--iteration-count` | — | `1` | 処理の反復回数を指定する。 |
| `--variable` | — | — | マクロ変数を key=value 形式で定義する。 |
| `--iteration-phases` | — | 空文字列 1 件 | 実行する phase の値を指定する。 |
| `--random-seed` | — | `-1` | 乱数 seed を指定する。 |
| `--network-connect-timeout` | — | `10` | 接続確立のタイムアウト秒数を指定する。 |
| `--network-request-timeout` | — | `0` | 要求送信から応答完了までのタイムアウト秒数を指定する。 |

#### PNG / サーバープロセス

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--png-file` | — | パラメーター抽出対象の PNG ファイルを指定する。 |
| `--process-executable` | — | 起動・終了するサーバー実行ファイルを指定する。 |
| `--process-arguments` | — | サーバー起動時の引数を指定する。 |
| `--process-host` | — | 起動後の接続待機先ホストを指定する。 |
| `--process-port` | — | 起動後の接続待機先ポートを指定する。 |
| `--process-max-retries` | — | 接続待機の最大試行回数を指定する。 |
| `--process-wait-ms` | — | 接続試行間の待ち時間をミリ秒で指定する。 |

#### LLM 共通

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--llm-prompt` | — | LLM に渡すプロンプト文字列を指定する。 |
| `--llm-prompt-file` | — | プロンプトファイルを指定する。 |
| `--llm-output-file` | — | 生成結果の出力先を指定する。llama.cpp speech の binary response では WAV/PCM を保存し、拡張子がなければ response format に合わせて補う。 |
| `--llm-chat-file` | — | 会話履歴 JSON の入出力先を指定する。 |
| `--llm-generation-prefix` | — | 生成前にプロンプトへ加える接頭文字列を指定する。 |
| `--llm-generation-suffix` | — | 生成結果へ加える接尾文字列を指定する。 |
| `--llm-paragraphs-file` | — | phase を読み込む段落ファイルを指定する。 |
| `--llm-image-file` | — | LLM に送る画像ファイルを指定する。 |
| `--llm-audio-file` | — | multimodal Chat Completions の user message に base64 `input_audio` part として追加する音声ファイル。 |
| `--llm-video-file` | — | multimodal Chat Completions の user message に base64 `input_video` part として追加する動画ファイル。 |
| `--llm-host` | — | LLM サーバーのホストを指定する。 |
| `--llm-port` | — | LLM サーバーのポートを指定する。 |
| `--llm-api-key` | — | Bearer 認証に使う API key を指定する。 |
| `--ollama-usage-range` | `7d` | `usage show --backend ollama` の期間。`24h`、`7d`、`30d` を指定する。 |
| `--ollama-usage-scope` | `self` | `usage show --backend ollama` の対象。`self` または team admin 用 `team` を指定する。 |
| `--ollama-usage-group-by` | — | `usage show --backend ollama` の grouping。省略または `model` を指定する。 |
| `--ollama-web-query` | — | Ollama hosted web search の検索語。 |
| `--ollama-web-max-results` | `5` | Ollama hosted web search の検索結果数。1～10 を指定する。 |
| `--ollama-web-url` | — | Ollama hosted web fetch の取得 URL。 |
| `--llm-admin-key` | — | Text Generation Web UI の admin route 認証に使う key を指定する。TG の `models list` は未指定時に `--llm-api-key` を使う。 |
| `--llm-api-method` | `GET` | `backend-api request|stream` の HTTP method。GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS を指定する。`handshake` は GET 固定。 |
| `--llm-api-path` | `/` | `backend-api request|stream|handshake` の `/` 始まりの route path。また `score create --backend vllm` では `/score` と `/v1/score` を選択する。authority、fragment、traversal、空白を含められない。 |
| `--llm-api-options` | — | `backend-api request|stream` や endpoint 固有コマンドの JSON body。Ollama の OpenAI-compatible `generate` target では限定された追加 generation fields を指定できる。`handshake` では指定できない。 |
| `--llm-conversation-id` | `""` | llama.cpp native completion stream の再接続 ID。開始時に `X-Conversation-Id` として送信する。`stream-session resume|cancel` でも使用する。 |
| `--llm-stream-offset` | `0` | `stream-session resume` で再取得する SSE byte offset。 |
| `--llm-slot-id` | `-1` | llama.cpp `slot-cache save|restore|erase` の対象 slot ID。0以上を指定する。 |
| `--llm-slot-cache-file` | `""` | llama.cpp `slot-cache save|restore` の server-side cache filename。server の `--slot-save-path` 内で解決する。 |
| `--llm-api-body-file` | — | `backend-api request|stream` の raw/binary body file。`--llm-api-options` と併用できず、`handshake` では指定できない。 |
| `--llm-api-content-type` | — | `backend-api request|stream` の body Content-Type。multipart では boundary を含める。`handshake` では指定できない。 |
| `--llm-api-headers` | — | `backend-api request|stream|handshake` の追加 header を JSON string map で指定する。Host、Content-Length、Transfer-Encoding、Connection、Content-Type と WebSocket handshake 固有 headers は指定できない。 |
| `--llm-model` | — | OpenAI-compatible または Ollama backend の model ID/name を指定する。 |
| `--llm-completions-target` | — | Completions API のパスを指定する。LM Studio 0.3.6+ は `/api/v0/completions` に override できる。 |
| `--llm-token-count-target` | — | トークン数 API のパスを指定する。 |
| `--llm-chat-completions-target` | — | Chat Completions API のパスを指定する。 |
| `--llm-models-target` | — | `models list` で呼び出すモデル一覧 API のパスを指定する。llama.cpp router の `/models?reload=1` は model source を再読込して一覧を返す。 |
| `--llm-embedding-target` | — | `embeddings create` で呼び出す embeddings API のパスを指定する。LM Studio 0.3.6+ は `/api/v0/embeddings`、KoboldCpp は `/api/extra/embeddings` または `/v1/embeddings` に override できる。 |
| `--llm-embedding-input` | — | 埋め込み対象のテキストを複数指定する。省略時は `--llm-prompt` を使う。 |
| `--llm-embedding-options` | — | backend 固有の追加 request field を JSON object で指定する。通常 `input` と `model` は指定できない。llama.cpp の `/v1/embeddings`・`/embeddings` では multimodal `input`、`/embedding` では native `content` override を指定できる。 |
| `--llm-tokenize-target` | — | llama.cpp の既定 `/tokenize` 接続先 path を上書きする。 |
| `--llm-detokenize-target` | — | llama.cpp の既定 `/detokenize` 接続先 path を上書きする。 |
| `--llm-tokenize-options` | — | Tokenize request の backend-specific fields を JSON object で指定する。llama.cpp は `add_special` / `parse_special` / `with_pieces`、vLLM は boolean `add_special_tokens` / `return_token_strs` を受け付ける。 |
| `--llm-token-ids` | — | `Tokenize decode` に渡す整数 token ID を複数指定する。 |
| `--llm-json-to-grammar-options` | — | KoboldCpp `grammar convert` に渡す `schema` object を含む JSON request body を指定する。 |
| `--llm-running-models-target` | — | Ollama の稼働中モデル一覧 path を上書きする。 |
| `--llm-model-info-target` | — | Ollama のモデル詳細 API path を上書きする。 |
| `--llm-model-info-options` | — | `/api/show` の追加 field を JSON object で指定する。`model` は予約 field。 |
| `--llm-model-action-target` | — | Ollama pull/push API の path を上書きする。 |
| `--llm-model-action-options` | — | Ollama model lifecycle、LM Studio load/unload/download、TG model load、vLLM LoRA load/unload、および llama.cpp router model download の JSON body を指定する。llama.cpp `models delete` では任意の `sidecar` string だけを指定する。LM Studio download-status は `job_id` のみを指定する。 |
| `--llm-server-pause-mode` | `abort` | vLLM `server pause` の in-flight request 処理を `abort`、`wait`、`keep` から選択する。 |
| `--llm-server-checkpoint-mode` | `wait` | vLLM `server checkpoint-prepare` が checkpoint 前に request を drain する方法 (`abort`、`wait`、`keep`) を選択する。 |
| `--llm-server-elastic-ep-options` | — | vLLM `server scale-elastic-ep` request fields (`new_data_parallel_size` と任意 `drain_timeout`) を JSON object で指定する。 |
| `--llm-server-sleep-level` | `1` | vLLM sleep level (`0`、`1`、`2`) を指定する。 |
| `--llm-server-sleep-mode` | `abort` | vLLM sleep 中の in-flight request を `abort`、`wait`、`keep` から選択する。 |
| `--llm-server-sleep-reset-connector` | `true` | vLLM sleep と KV cache 解放時に KV connector cache を reset するかを指定する。 |
| `--llm-server-wake-up-tags` | すべて | vLLM wake-up で再確保する `weights`、`kv_cache`、`scheduling` tag を指定する。省略時はすべて復帰する。 |
| `--llm-server-abort-request-ids` | vLLM `server abort-requests` または `abort-token-requests` | 開発用 abort は省略時に全件を対象とし、token-generation abort は対象 ID が必須。 |
| `--llm-server-reset-running-requests` | `false` | vLLM `server reset-prefix-cache` で実行中 request を preempt して待機列へ戻す。 |
| `--llm-server-reset-external-cache` | `false` | vLLM `server reset-prefix-cache` で external connector-managed prefix cache も reset する。 |
| `--llm-server-profile-options` | — | vLLM `server start-profile` の optional request body を JSON object で指定する。`profiler_kwargs` を含む。 |
| `--llm-server-weight-transfer-options` | — | vLLM weight-transfer action の JSON request body。init は `init_info`、update は `update_info` object、set-version は `new_version` string を必須とし、finish は optional `weight_version` を受け付ける。 |
| `--llm-server-world-size-include-dp` | `true` | vLLM `server world-size` の `include_dp` query を指定し、false の場合 data parallelism を除外する。 |
| `--llm-min-completion-tokens` | — | 継続生成を終了する最小追加トークン数を指定する。 |
| `--llm-max-completion-iterations` | — | Completions の最大継続回数を指定する。 |
| `--llm-reasoning-prefix` | — | 除去対象 reasoning の開始文字列を指定する。 |
| `--llm-reasoning-suffix` | — | 除去対象 reasoning の終了文字列を指定する。 |
| `--llm-code-block-extract` | — | コードブロック抽出とファイル名のパストラバーサル防止を有効にする。 |
| `--llm-mode` | — | Completions または Chat Completions を選択する。 |

#### Text-Generation-webui (`tg`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--tg-model` | — | バックエンド設定の「model」に対応する値を指定する。 |
| `--tg-num-best-of` | — | バックエンド設定の「best of」に対応する値を指定する。 |
| `--tg-echo` | — | バックエンド設定の「echo」に対応する値を指定する。 |
| `--tg-frequency-penalty` | — | バックエンド設定の「frequency penalty」に対応する値を指定する。 |
| `--tg-logprobs` | — | API に送る log probabilities の設定値を指定する。 |
| `--tg-max-tokens` | — | バックエンド設定の「max tokens」に対応する値を指定する。 |
| `--tg-n` | — | バックエンド設定の「number of responses generated for the same prompt」に対応する値を指定する。 |
| `--tg-presence-penalty` | — | バックエンド設定の「presence penalty」に対応する値を指定する。 |
| `--tg-stop` | — | バックエンド設定の「stop sequences」に対応する値を指定する。 |
| `--tg-stream` | — | バックエンド設定の「stream」に対応する値を指定する。 |
| `--tg-suffix` | — | バックエンド設定の「suffix」に対応する値を指定する。 |
| `--tg-temperature` | — | バックエンド設定の「temperature」に対応する値を指定する。 |
| `--tg-top-p` | — | バックエンド設定の「top p」に対応する値を指定する。 |
| `--tg-dynatemp-low` | — | バックエンド設定の「dynatemp low」に対応する値を指定する。 |
| `--tg-dynatemp-high` | — | バックエンド設定の「dynatemp high」に対応する値を指定する。 |
| `--tg-dynatemp-exponent` | — | バックエンド設定の「dynatemp exponent」に対応する値を指定する。 |
| `--tg-smoothing-factor` | — | バックエンド設定の「smoothing factor」に対応する値を指定する。 |
| `--tg-smoothing-curve` | — | バックエンド設定の「smoothing curve」に対応する値を指定する。 |
| `--tg-min-p` | — | バックエンド設定の「min p」に対応する値を指定する。 |
| `--tg-top-k` | — | バックエンド設定の「top k」に対応する値を指定する。 |
| `--tg-typical-p` | — | バックエンド設定の「typical p」に対応する値を指定する。 |
| `--tg-xtc-threshold` | — | バックエンド設定の「Exclude Top Choices (XTC) threshold」に対応する値を指定する。 |
| `--tg-xtc-probability` | — | バックエンド設定の「Exclude Top Choices (XTC) probability」に対応する値を指定する。 |
| `--tg-epsilon-cutoff` | — | バックエンド設定の「epsilon cutoff」に対応する値を指定する。 |
| `--tg-eta-cutoff` | — | バックエンド設定の「eta cutoff」に対応する値を指定する。 |
| `--tg-tfs` | — | バックエンド設定の「tfs」に対応する値を指定する。 |
| `--tg-top-a` | — | バックエンド設定の「top a」に対応する値を指定する。 |
| `--tg-top-n-sigma` | — | バックエンド設定の「top n sigma」に対応する値を指定する。 |
| `--tg-dry-multiplier` | — | バックエンド設定の「DRY multiplier」に対応する値を指定する。 |
| `--tg-dry-allowed-length` | — | バックエンド設定の「DRY allowed length」に対応する値を指定する。 |
| `--tg-dry-base` | — | バックエンド設定の「DRY base」に対応する値を指定する。 |
| `--tg-repetition-penalty` | — | バックエンド設定の「repetition penalty」に対応する値を指定する。 |
| `--tg-encoder-repetition-penalty` | — | バックエンド設定の「encoder repetition penalty」に対応する値を指定する。 |
| `--tg-no-repeat-ngram-size` | — | バックエンド設定の「no repeat ngram size」に対応する値を指定する。 |
| `--tg-repetition-penalty-range` | — | バックエンド設定の「repetition penalty range」に対応する値を指定する。 |
| `--tg-penalty-alpha` | — | バックエンド設定の「penalty alpha」に対応する値を指定する。 |
| `--tg-guidance-scale` | — | バックエンド設定の「guidance scale」に対応する値を指定する。 |
| `--tg-mirostat-mode` | — | バックエンド設定の「mirostat mode」に対応する値を指定する。 |
| `--tg-mirostat-tau` | — | バックエンド設定の「mirostat tau」に対応する値を指定する。 |
| `--tg-mirostat-eta` | — | バックエンド設定の「mirostat eta」に対応する値を指定する。 |
| `--tg-prompt-lookup-num-tokens` | — | バックエンド設定の「prompt lookup num tokens」に対応する値を指定する。 |
| `--tg-max-tokens-second` | — | バックエンド設定の「max tokens second」に対応する値を指定する。 |
| `--tg-do-sample` | — | バックエンド設定の「do sample」に対応する値を指定する。 |
| `--tg-dynamic-temperature` | — | バックエンド設定の「dynamic temperature」に対応する値を指定する。 |
| `--tg-temperature-last` | — | バックエンド設定の「temperature last」に対応する値を指定する。 |
| `--tg-auto-max-new-tokens` | — | バックエンド設定の「auto max_new tokens」に対応する値を指定する。 |
| `--tg-ban-eos-token` | — | バックエンド設定の「ban eos token」に対応する値を指定する。 |
| `--tg-add-bos-token` | — | バックエンド設定の「add Beginning of Sequence Token (BOS) token」に対応する値を指定する。 |
| `--tg-skip-special-tokens` | — | バックエンド設定の「skip special tokens (bos_token, eos_token, unk_token, pad_token, etc.)」に対応する値を指定する。 |
| `--tg-static-cache` | — | バックエンド設定の「static cache」に対応する値を指定する。 |
| `--tg-truncation-length` | — | バックエンド設定の「truncation length」に対応する値を指定する。 |
| `--tg-sampler-priority` | — | バックエンド設定の「sampler priority」に対応する値を指定する。 |
| `--tg-custom-token-bans` | — | バックエンド設定の「custom token bans」に対応する値を指定する。 |
| `--tg-negative-prompt` | — | バックエンド設定の「negative prompt」に対応する値を指定する。 |
| `--tg-dry-sequence-breakers` | — | バックエンド設定の「dry sequence breakers」に対応する値を指定する。 |
| `--tg-grammar-string` | — | バックエンド設定の「grammar-string」に対応する値を指定する。 |

#### KoboldCpp (`kc`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--kc-max-context-length` | — | バックエンド設定の「Maximum number of tokens to send to the model. (minimum: 1)」に対応する値を指定する。 |
| `--kc-max-length` | — | バックエンド設定の「Number of tokens to generate. (minimum: 1)」に対応する値を指定する。 |
| `--kc-rep-pen` | — | バックエンド設定の「Base repetition penalty value. (minimum: 1.0)」に対応する値を指定する。 |
| `--kc-rep-pen-range` | — | バックエンド設定の「Repetition penalty range. (minimum: 0)」に対応する値を指定する。 |
| `--kc-sampler-order` | — | バックエンド設定の「Sampler order to be used. If N is the length of this array, then N must be greater than or equal to 6 and the array must be a permutation of the first N non-negative integers.」に対応する値を指定する。 |
| `--kc-sampler-seed` | — | バックエンド設定の「RNG seed to use for sampling. If not specified, the global RNG will be used. (minimum: 1, maximum: 999999)」に対応する値を指定する。OpenAI 互換 chat では `seed` にも反映する。 |
| `--kc-stop-sequence` | — | バックエンド設定の「An array of string sequences where the API will stop generating further tokens. The returned text WILL contain the stop sequence if trim_stop is false.」に対応する値を指定する。OpenAI 互換 chat では Hermit の chat 境界 stop token と合わせて `stop` にも反映する。 |
| `--kc-temperature` | — | バックエンド設定の「Temperature value.」に対応する値を指定する。 |
| `--kc-tfs` | — | バックエンド設定の「Tail free sampling value. (minimum: 0.0, maximum: 1.0)」に対応する値を指定する。 |
| `--kc-top-a` | — | バックエンド設定の「Top-a sampling value. (minimum: 0.0)」に対応する値を指定する。 |
| `--kc-top-k` | — | バックエンド設定の「Top-k sampling value. (minimum: 0.0)」に対応する値を指定する。 |
| `--kc-top-p` | — | バックエンド設定の「Top-p sampling value. (minimum: 0.0, maximum: 1.0)」に対応する値を指定する。 |
| `--kc-min-p` | — | バックエンド設定の「Min-p sampling value. (minimum: 0.0, maximum: 1.0)」に対応する値を指定する。 |
| `--kc-typical` | — | バックエンド設定の「Typical sampling value. (minimum: 0.0, maximum: 1.0)」に対応する値を指定する。 |
| `--kc-use-default-badwordsids` | — | バックエンド設定の「If true, prevents the EOS token from being generated (Ban EOS).」に対応する値を指定する。 |
| `--kc-dynatemp-range` | — | バックエンド設定の「If not equal to 0, uses dynamic temperature. Dynamic temperature range will be between Temp+Range and Temp-Range. If equal to 0 , uses static temperature. (default: 0, minimum: -5.0, maximum: 5.0)」に対応する値を指定する。 |
| `--kc-smoothing-factor` | — | バックエンド設定の「Modifies temperature behavior. If greater than 0 uses smoothing factor. (default: 0.0, minimum: 0.0)」に対応する値を指定する。 |
| `--kc-dynatemp-exponent` | — | バックエンド設定の「Exponent used in dynatemp. (default: 0.0)」に対応する値を指定する。 |
| `--kc-mirostat` | — | バックエンド設定の「KoboldCpp ONLY. Sets the mirostat mode, 0=disabled, 1=mirostat_v1, 2=mirostat_v2. (minimum: 0, maximum: 2)」に対応する値を指定する。 |
| `--kc-mirostat-tau` | — | バックエンド設定の「KoboldCpp ONLY. Mirostat tau value. (minimum: 0.0)」に対応する値を指定する。 |
| `--kc-mirostat-eta` | — | バックエンド設定の「KoboldCpp ONLY. Mirostat eta value. (minimum: 0.0)」に対応する値を指定する。 |
| `--kc-genkey` | — | バックエンド設定の「KoboldCpp ONLY. A unique genkey set by the user. When checking a polled-streaming request, use this key to be able to fetch pending text even if multiuser is enabled.」に対応する値を指定する。 |
| `--kc-grammar` | — | バックエンド設定の「KoboldCpp ONLY. A string containing the GBNF grammar to use.」に対応する値を指定する。 |
| `--kc-grammar-retain-state` | — | バックエンド設定の「KoboldCpp ONLY. If true, retains the previous generation's grammar state, otherwise it is reset on new generation.」に対応する値を指定する。 |
| `--kc-memory` | — | バックエンド設定の「KoboldCpp ONLY. If set, forcefully appends this string to the beginning of any submitted prompt text. If resulting context exceeds the limit, forcefully overwrites text from the beginning of the main prompt until it can fit. Useful to guarantee full memory insertion even when you cannot determine exact token count.」に対応する値を指定する。 |
| `--kc-images` | — | base64 文字列の JSON 配列を指定し、KoboldCpp chat-Completions の最後の user message に画像を追加する。OpenAI 互換では対応画像の MIME を判別して data URL にし、Ollama 互換では message の `images` 配列へ raw base64 を追加する。 |
| `--kc-trim-stop` | — | バックエンド設定の「KoboldCpp ONLY. If true, also removes detected stop_sequences from the output and truncates all text after them. If false, output will also include stop sequence and potentially a few additional characters.」に対応する値を指定する。 |
| `--kc-render-special` | — | バックエンド設定の「KoboldCpp ONLY. If true, prints special tokens as text for GGUF models」に対応する値を指定する。 |
| `--kc-bypass-eos` | — | バックエンド設定の「KoboldCpp ONLY. If true, allows EOS token to be generated, but does not stop generation. Not recommended unless you know what you are doing.」に対応する値を指定する。 |
| `--kc-banned-tokens` | — | バックエンド設定の「An array of string sequences, each entry represents a word or phrase prevented from being generated, either modifying model vocab or by backtracking and regenerating when they appear.」に対応する値を指定する。 |
| `--kc-dry-multiplier` | — | バックエンド設定の「KoboldCpp ONLY. DRY multiplier value, 0 to disable. (minimum: 0)」に対応する値を指定する。 |
| `--kc-dry-base` | — | バックエンド設定の「KoboldCpp ONLY. DRY base value. (minimum: 0)」に対応する値を指定する。 |
| `--kc-dry-allowed-length` | — | バックエンド設定の「KoboldCpp ONLY. DRY allowed length value. (minimum: 0)」に対応する値を指定する。 |
| `--kc-dry-penalty-last-n` | — | バックエンド設定の「KoboldCpp ONLY. DRY last n tokens penalized value. (minimum: 0)」に対応する値を指定する。 |
| `--kc-dry-sequence-breakers` | — | バックエンド設定の「An array of string sequence breakers for DRY.」に対応する値を指定する。 |
| `--kc-xtc-threshold` | — | バックエンド設定の「KoboldCpp ONLY. XTC threshold. (minimum: 0)」に対応する値を指定する。 |
| `--kc-xtc-probability` | — | バックエンド設定の「KoboldCpp ONLY. XTC probability. Set to above 0 to enable XTC. (minimum: 0)」に対応する値を指定する。 |
| `--kc-nsigma` | — | バックエンド設定の「KoboldCpp ONLY. Top N-Sigma value. Set to above 0 to enable nsigma. (minimum: 0)」に対応する値を指定する。 |
| `--kc-logprobs` | — | バックエンド設定の「If true, return up to 5 top logprobs for generated tokens. Incurs performance overhead.」に対応する値を指定する。 |
| `--kc-replace-instruct-placeholders` | — | バックエンド設定の「If true, replaces instruct placeholders {{[INPUT]}} and {{[OUTPUT]}} with backend selected instruct tags.」に対応する値を指定する。 |

#### Text Generation Web UI / LM Studio / llama.cpp / vLLM / Ollama

TG (`tg`) は既定 port 5000 の OpenAI-compatible API を使います。生成時は既定 stop sequence を送らず、`--tg-stop` が明示された場合だけ stop 値を送ります。token count は `/v1/completions` に `max_tokens: 0` と `echo: true` を付けて問い合わせ、`usage.prompt_tokens` を読みます。TG の `embeddings create` は `/v1/embeddings` に入力と `encoding_format` を送り、モデルはサーバー起動時の `OPENEDAI_EMBEDDING_MODEL` / `OPENEDAI_EMBEDDING_DEVICE` で選択するため `--llm-model` は不要です。

LM Studio (`lmstudio`)、llama.cpp server (`llama-cpp`)、vLLM (`vllm`) は OpenAI 互換 Completions / Chat Completions / Embeddings API を利用できます。既定 port はそれぞれ 1234 / 9931 / 8000 です。`--llm-model` にサーバーが返す model ID を指定してください。LM Studio 0.3.6+ の legacy REST v0 Completions、Chat Completions、Embeddings は、それぞれ `--llm-completions-target /api/v0/completions`、`--llm-chat-completions-target /api/v0/chat/completions`、`--llm-embedding-target /api/v0/embeddings` で選択できます。REST v0 embeddings は単一のテキスト入力を送り、OpenAI 専用の `encoding_format` は送信しません。TG の既定 stop sequence は送信せず、`--tg-stop` が明示された場合にだけ stop 値を送ります。token count は `/v1/completions` に `max_tokens: 0` と `echo: true` を付けて問い合わせ、`usage.prompt_tokens` を読みます。OpenAI-compatible `embeddings create` は `/v1/embeddings` に `--llm-embedding-input` のテキスト配列（省略時は `--llm-prompt`）を送り、返された JSON を標準出力へ出します。 llama.cpp では `--llm-embedding-target` で native `/embedding`（`content` / `embd_normalize`。`content` は native `prompt_string` / `multimodal_data` object も可）、全 token pooling の `/embeddings`、multimodal object input を受け付ける `/v1/embeddings` を選択できます。`--llm-embedding-options` は encoding format や server 固有 field を JSON object で指定します。対象サーバーで embedding 対応モデルを読み込んでください。`rerank create --backend vllm` は `/v1/rerank` へ query/documents を送り、各結果の index と relevance score を検証します。llama.cpp は `--rerank`/`--reranking` 起動時に `/reranking` と3 aliasを使え、Jina `documents` / object response と TEI `texts` / array response を検証します。

Ollama (`ollama`) は native `/api/generate`、`/api/chat`、`/api/embed` を使い、既定 port は 11434 です。`--llm-model` に model name/tag を指定します。token count は `/api/generate` を `stream: false` と `num_predict: 0` で呼び、`prompt_eval_count` を読みます。`embeddings create` は `/api/embed` に入力テキスト配列を送り、返された JSON を標準出力へ出します。`--llm-embedding-options` で `truncate`、`dimensions`、`keep_alive`、`options` などの native field を指定できます。各 backend の request/response schema は `test/test_llm_backend.cpp` の固定 JSON 契約で検証します。vLLM Responses lifecycle はユーザー指示により対応を保留しています。llama.cpp OpenAI Responses create は `responses create --backend llama-cpp` で既定 port 9931 の `/v1/responses` を呼び出し、JSON と `stream:true` の SSE を扱います。追加の llama.cpp 生成 field は `extra_params` object で指定できます。Ollama OpenAI Responses API は `responses create --backend ollama` で `/v1/responses` を呼び出せます（v0.13.3 以降）。JSON response と `stream:true` の SSE を扱い、stateful continuation field は拒否します。Ollama native tool-calling chat は `ollama-chat create --backend ollama` で `/api/chat` を呼び、`stream:false` の JSON response と `stream:true` の schema 検証付き NDJSON を扱います。native generation は `ollama-generate create --backend ollama` で `/api/generate` を呼び、endpoint 固有 request fields を転送して JSON または既定/`stream:true` の schema 検証付き NDJSON を扱います。Anthropic Messages compatibility は `messages create --backend ollama` で `/v1/messages` の JSON/SSE を扱い、既定 `anthropic-version: 2023-06-01` を付与します。Ollama Cloud 向け Bearer key を送り、`tool_choice`、`metadata`、prompt cache fields を拒否します。Ollama には count-tokens route がないため、`messages count-tokens` は vLLM/llama.cpp のみ対応します。各 stream record は検証後に原文で出力し、Bearer API key を転送します。応答内の tool execution は呼び出し側で行い、結果を次の messages に含めます。Ollama の一部管理 API 等の endpoint 状況は [対応台帳](BACKEND_WEB_API_COVERAGE.md) を参照してください。Anthropic Messages compatibility の他 backend と vLLM/llama.cpp の `messages count-tokens` は共通 operation を使います。Jev System One は `systemone create --backend lmstudio` で question ID 対応 JSON を送信します。

vLLM `pooling create` は model の pooling task を `/pooling` へ送り、任意の入れ子構造を持つ `data` を保ちます。`classify create` は `/classify` へ input を送り、各結果の index、label、probability vector、class 数を検証します。pooling/classification model と task の組み合わせは vLLM の版と model config に依存します。

#### Stable Diffusion (`sd`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--sd-host` | — | バックエンド設定の「host」に対応する値を指定する。 |
| `--sd-port` | — | バックエンド設定の「port」に対応する値を指定する。 |
| `--sd-api-options` | — | `sd-api progress` の query option、`internal-progress` の body、画像・interrogate・options・create/train request fields を JSON object で指定する。汎用 `request` は JSON object/array body、`gradio` は component 入力順 JSON array、`gradio-info` は `serialize` boolean query option、`gradio-queue-status` は options なしで queue metrics を取得し、`gradio-reset` は `session_hash` と非負 `fn_index` を JSON object で POST `/reset` に渡して boolean `success` を検証する。 |
| `--sd-api-method` | `GET` | `sd-api request|stream` の HTTP method。GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS を指定する。WebSocket は GET 固定。 |
| `--sd-api-path` | `/openapi.json` | `sd-api request|stream|websocket` の `/` 始まりの path。authority、fragment、traversal、空白および制御文字を含められない。 |
| `--sd-api-body-file` | — | `sd-api request|stream` の raw/binary body file。`--sd-api-options` とは併用できない。相対 path は設定 base path から解決する。 |
| `--sd-api-content-type` | — | `sd-api request|stream` body の Content-Type。multipart/form-data では boundary を含める。 |
| `--sd-api-headers` | — | `sd-api request|stream|websocket` と Gradio typed operations の追加 HTTP headers を JSON string map で指定する。Cookie は Gradio 認証に利用できる。Host、Content-Length、Transfer-Encoding、Connection、Content-Type と WebSocket handshake header は指定できない。 |
| `--sd-api-show-response-headers` | `false` | `sd-api request` の response headers を stderr に表示する。`Set-Cookie` 等の認証情報を含み得るため、必要な場合のみ指定する。 |
| `--sd-api-ws-send` | — | `sd-api websocket` から送る JSON object text frame。複数回または複数値を指定できる。 |
| `--sd-api-ws-receive-count` | `0` | `sd-api websocket` が受信する frame 数。websocket 操作では正数が必要。 |
| `--sd-api-gradio-fn-index` | `-1` | `sd-api gradio` が `/config` dependency から呼ぶ関数 index。API 名 selector と排他で、どちらか一方が必要。 |
| `--sd-api-gradio-api-name` | 空 | `/config` dependency の `api_name` で Gradio function を選ぶ。function index selector と排他。 |
| `--sd-api-gradio-files` | — | input index とローカル path または path array の JSON object。component type/serializer により file upload、data URI、FileData、JSON value へ変換する。Gallery は `captions.json` を含む画像 directory を1つ指定する。 |
| `--sd-api-gradio-output-dir` | — | image/file/video/gallery/標準 JSON serializer の出力を保存し、response JSON の値を保存 path に置換する。Gallery は画像と `captions.json` を持つ directory にする。server-side file は `/file=`、streaming FileData は `/stream/{session_hash}/{run}/{component_id}` から取得する。空なら response をそのまま返す。 |
| `--sd-api-gradio-session-hash` | — | `sd-api gradio` の共有 state session 識別子。省略時は実行ごとに生成する。 |
| `--sd-api-gradio-path-prefix` | — | reverse proxy 下の Gradio route (`gradio`, `gradio-info`, `gradio-queue-status`, `gradio-startup-events`, `gradio-reset`) に付ける絶対 path prefix。 |
| `--sd-generation-options` | — | `generate --backend sd` の txt2img/img2img request に追加する server-specific JSON object。既存 field を含む場合は設定値を上書きする。 |
| `--sd-prompt-file` | — | バックエンド設定の「prompt file」に対応する値を指定する。 |
| `--sd-negative-prompt-file` | — | バックエンド設定の「negative prompt file」に対応する値を指定する。 |
| `--sd-output-file` | — | バックエンド設定の「output PNG file」に対応する値を指定する。 |
| `--sd-prompt` | — | バックエンド設定の「prompt」に対応する値を指定する。 |
| `--sd-negative-prompt` | — | バックエンド設定の「negative prompt」に対応する値を指定する。 |
| `--sd-styles` | — | バックエンド設定の「styles」に対応する値を指定する。 |
| `--sd-seed` | — | バックエンド設定の「seed」に対応する値を指定する。 |
| `--sd-subseed` | — | バックエンド設定の「subseed」に対応する値を指定する。 |
| `--sd-subseed-strength` | — | バックエンド設定の「subseed strength」に対応する値を指定する。 |
| `--sd-seed-resize-from-h` | — | バックエンド設定の「seed resize from height」に対応する値を指定する。 |
| `--sd-seed-resize-from-w` | — | バックエンド設定の「seed resize from width」に対応する値を指定する。 |
| `--sd-sampler-name` | — | バックエンド設定の「sampler name」に対応する値を指定する。 |
| `--sd-scheduler` | — | バックエンド設定の「scheduler」に対応する値を指定する。 |
| `--sd-batch-size` | — | バックエンド設定の「batch size」に対応する値を指定する。 |
| `--sd-n-iter` | — | バックエンド設定の「n iter」に対応する値を指定する。 |
| `--sd-steps` | — | バックエンド設定の「steps」に対応する値を指定する。 |
| `--sd-cfg-scale` | — | バックエンド設定の「cfg scale」に対応する値を指定する。 |
| `--sd-width` | — | バックエンド設定の「image width」に対応する値を指定する。 |
| `--sd-height` | — | バックエンド設定の「image height」に対応する値を指定する。 |
| `--sd-restore-faces` | — | バックエンド設定の「restore faces」に対応する値を指定する。 |
| `--sd-tiling` | — | バックエンド設定の「tiling」に対応する値を指定する。 |
| `--sd-do-not-save-samples` | — | バックエンド設定の「do not save samples」に対応する値を指定する。 |
| `--sd-do-not-save-grid` | — | バックエンド設定の「do not save grid」に対応する値を指定する。 |
| `--sd-eta` | — | バックエンド設定の「eta」に対応する値を指定する。 |
| `--sd-denoising-strength` | — | バックエンド設定の「denoising strength」に対応する値を指定する。 |
| `--sd-s-min-uncond` | — | バックエンド設定の「s min uncond」に対応する値を指定する。 |
| `--sd-s-churn` | — | バックエンド設定の「s churn」に対応する値を指定する。 |
| `--sd-s-tmax` | — | バックエンド設定の「s tmax」に対応する値を指定する。 |
| `--sd-s-tmin` | — | バックエンド設定の「s tmin」に対応する値を指定する。 |
| `--sd-s-noise` | — | バックエンド設定の「s noise」に対応する値を指定する。 |
| `--sd-override-settings` | — | バックエンド設定の「override settings」に対応する値を指定する。 |
| `--sd-override-settings-restore-afterwards` | — | バックエンド設定の「override settings restore afterwards」に対応する値を指定する。 |
| `--sd-refiner-checkpoint` | — | バックエンド設定の「refiner checkpoint」に対応する値を指定する。 |
| `--sd-refiner-switch-at` | — | バックエンド設定の「refiner switch at」に対応する値を指定する。 |
| `--sd-disable-extra-networks` | — | バックエンド設定の「disable extra networks」に対応する値を指定する。 |
| `--sd-comments` | — | バックエンド設定の「comments」に対応する値を指定する。 |
| `--sd-force-task-id` | — | バックエンド設定の「force task id」に対応する値を指定する。 |
| `--sd-sampler-index` | — | バックエンド設定の「sampler index」に対応する値を指定する。 |
| `--sd-script-name` | — | バックエンド設定の「script name」に対応する値を指定する。 |
| `--sd-script-args` | — | バックエンド設定の「script_args」に対応する値を指定する。 |
| `--sd-send-images` | — | バックエンド設定の「send images」に対応する値を指定する。 |
| `--sd-save-images` | — | バックエンド設定の「save images」に対応する値を指定する。 |
| `--sd-ad-enable` | — | バックエンド設定の「ADetailer enable」に対応する値を指定する。 |
| `--sd-ad-model` | — | バックエンド設定の「ADetailer model」に対応する値を指定する。 |
| `--sd-ad-prompt` | — | バックエンド設定の「ADetailer prompt」に対応する値を指定する。 |
| `--sd-ad-negative-prompt` | — | バックエンド設定の「ADetailer negative prompt」に対応する値を指定する。 |
| `--sd-infotext` | — | バックエンド設定の「infotext」に対応する値を指定する。 |
| `--sd-mode` | — | バックエンド設定の「mode (txt2img \\| img2img)」に対応する値を指定する。 |
| `--sd-txt2img-target` | — | バックエンド設定の「txt2img target」に対応する値を指定する。 |
| `--sd-enable-hr` | — | バックエンド設定の「enable hr」に対応する値を指定する。 |
| `--sd-firstpass-image` | — | バックエンド設定の「firstpass image」に対応する値を指定する。 |
| `--sd-firstphase-width` | — | バックエンド設定の「firstphase width」に対応する値を指定する。 |
| `--sd-firstphase-height` | — | バックエンド設定の「firstphase height」に対応する値を指定する。 |
| `--sd-hr-scale` | — | バックエンド設定の「hr scale」に対応する値を指定する。 |
| `--sd-hr-upscaler` | — | バックエンド設定の「hr upscaler」に対応する値を指定する。 |
| `--sd-hr-second-pass-steps` | — | バックエンド設定の「hr second pass steps」に対応する値を指定する。 |
| `--sd-hr-resize-x` | — | バックエンド設定の「hr resize x」に対応する値を指定する。 |
| `--sd-hr-resize-y` | — | バックエンド設定の「hr resize y」に対応する値を指定する。 |
| `--sd-hr-checkpoint-name` | — | バックエンド設定の「hr checkpoint name」に対応する値を指定する。 |
| `--sd-img2img-target` | — | バックエンド設定の「img2img target」に対応する値を指定する。 |
| `--sd-init-images` | — | バックエンド設定の「img2img init_images (Base64 encoded images)」に対応する値を指定する。 |
| `--sd-img2img-seed-resize-from-h` | — | img2img 専用の元画像高さ。`-1` の場合は共通オプション `--sd-seed-resize-from-h` の値を使う。 |
| `--sd-img2img-seed-resize-from-w` | — | img2img 専用の元画像幅。`-1` の場合は共通オプション `--sd-seed-resize-from-w` の値を使う。 |
| `--sd-resize-mode` | — | バックエンド設定の「img2img resize_mode [0 - 3] (0: Just resize, 1: Crop and resize, 2: Resize and fill, 3: Just resize)」に対応する値を指定する。 |
| `--sd-image-cfg-scale` | — | バックエンド設定の「img2img image_cfg_scale」に対応する値を指定する。 |
| `--sd-mask` | — | バックエンド設定の「img2img mask (Base64 encoded image)」に対応する値を指定する。 |
| `--sd-mask-blur-x` | — | バックエンド設定の「img2img mask_blur_x」に対応する値を指定する。 |
| `--sd-mask-blur-y` | — | バックエンド設定の「img2img mask_blur_y」に対応する値を指定する。 |
| `--sd-mask-blur` | — | バックエンド設定の「img2img mask_blur」に対応する値を指定する。 |
| `--sd-mask-round` | — | バックエンド設定の「img2img mask_round」に対応する値を指定する。 |
| `--sd-inpainting-fill` | — | バックエンド設定の「img2img inpainting_fill」に対応する値を指定する。 |
| `--sd-inpaint-full-res` | — | バックエンド設定の「img2img inpaint_full_res」に対応する値を指定する。 |
| `--sd-inpaint-full-res-padding` | — | バックエンド設定の「img2img inpaint_full_res_padding」に対応する値を指定する。 |
| `--sd-inpainting-mask-invert` | — | バックエンド設定の「img2img inpainting_mask_invert」に対応する値を指定する。 |
| `--sd-initial-noise-multiplier` | — | バックエンド設定の「img2img initial_noise_multiplier」に対応する値を指定する。 |
| `--sd-latent-mask` | — | バックエンド設定の「img2img latent_mask (Base64 encoded image)」に対応する値を指定する。 |
| `--sd-abg-remover-enable` | — | バックエンド設定の「ABG Remover enable」に対応する値を指定する。 |

#### Style-Bert-VITS2 (`sb`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--sb-host` | — | バックエンド設定の「host」に対応する値を指定する。 |
| `--sb-port` | — | バックエンド設定の「port」に対応する値を指定する。 |
| `--sb-target` | — | バックエンド設定の「voice endpoint target」に対応する値を指定する。 |
| `--sb-audio-target` | — | サーバー上の音声を取得する route を指定する。既定値は `/tools/get_audio`。 |
| `--sb-audio-path` | — | 指定時は音声合成の代わりに、このサーバー側 WAV path を取得する。 |
| `--sb-text-file` | — | バックエンド設定の「text file」に対応する値を指定する。 |
| `--sb-output-file` | — | バックエンド設定の「output WAV」に対応する値を指定する。 |
| `--sb-text` | — | バックエンド設定の「text」に対応する値を指定する。 |
| `--sb-encoding` | — | `/voice` の `text` query をサーバー側で再デコードする encoding を指定する。省略時は送信しない。 |
| `--sb-model-name` | — | バックエンド設定の「model name」に対応する値を指定する。 |
| `--sb-model-id` | — | バックエンド設定の「model id」に対応する値を指定する。 |
| `--sb-speaker-name` | — | バックエンド設定の「speaker name」に対応する値を指定する。 |
| `--sb-speaker-id` | — | バックエンド設定の「speaker id」に対応する値を指定する。 |
| `--sb-sdp-ratio` | — | バックエンド設定の「sdp ratio」に対応する値を指定する。 |
| `--sb-noise` | — | バックエンド設定の「noise」に対応する値を指定する。 |
| `--sb-noisew` | — | バックエンド設定の「noisew」に対応する値を指定する。 |
| `--sb-length` | — | バックエンド設定の「length」に対応する値を指定する。 |
| `--sb-language` | — | バックエンド設定の「language」に対応する値を指定する。 |
| `--sb-auto-split` | — | バックエンド設定の「auto split」に対応する値を指定する。 |
| `--sb-split-interval` | — | バックエンド設定の「split interval」に対応する値を指定する。 |
| `--sb-assist-text` | — | バックエンド設定の「assist text」に対応する値を指定する。 |
| `--sb-assist-text-weight` | — | バックエンド設定の「assist text weight」に対応する値を指定する。 |
| `--sb-style` | — | バックエンド設定の「style」に対応する値を指定する。 |
| `--sb-style-weight` | — | バックエンド設定の「style weight」に対応する値を指定する。 |
| `--sb-reference-audio-path` | — | バックエンド設定の「reference audio path」に対応する値を指定する。 |

#### ComfyUI (`cu`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--cu-host` | — | バックエンド設定の「host」に対応する値を指定する。 |
| `--cu-port` | — | バックエンド設定の「port」に対応する値を指定する。 |
| `--cu-prompt-target` | — | バックエンド設定の「prompt target」に対応する値を指定する。 |
| `--cu-upload-image-target` | — | バックエンド設定の「upload image target」に対応する値を指定する。 |
| `--cu-api-options` | — | ComfyUI API の query または request fields を JSON object で指定する。 |
| `--cu-prompt-id` | — | `comfy history-item` の prompt ID、または `comfy job` / `job-cancel` の job ID を指定する。 |
| `--cu-user-id` | — | ComfyUI の `comfy-user` request header に設定する user ID を指定する。 |
| `--cu-userdata-path` | — | userdata 操作の relative remote path を指定する。slash で階層を区切り、絶対パスと traversal は拒否される。 |
| `--cu-userdata-destination` | — | `comfy userdata-move` の relative destination path を指定する。 |
| `--cu-template-path` | — | `comfy template-file` で取得する custom node template の `module/relative-file` path を指定する。path traversal は拒否される。 |
| `--cu-node-class` | — | `comfy object-info` で schema を取得する node class を指定する。未指定時は全 node class を取得する。 |
| `--cu-model-folder` | — | `comfy models-folder` で model list を取得する folder を指定する。 |
| `--cu-metadata-folder` | — | `comfy view-metadata` で metadata を取得する model folder を指定する。 |
| `--cu-upload-file` | — | `comfy upload-image` / `upload-mask` / `asset-upload` または `userdata-put` で送信するローカルファイルを指定する。`asset-upload` は既知 content hash の指定時に省略できる。 |
| `--cu-client-id` | — | ComfyUI WebSocket `/ws` 接続の clientId query を指定する。 |
| `--cu-event-count` | — | `comfy events` が終了するまでに受信する frame 数。0 は無制限。 |
| `--cu-api-ws-send` | — | `comfy websocket` handshake 後に送る JSON object text frame。複数指定可能。 |
| `--cu-api-ws-receive-count` | — | `comfy websocket` が受信してから正常終了する frame 数。正の整数が必要。 |
| `--cu-api-ws-token` | — | `comfy websocket` の URL query に `token` を追加する。既存 query を保持し、値を URL encode する。 |
| `--cu-prompt` | — | バックエンド設定の「prompt」に対応する値を指定する。 |
| `--cu-prompt-file` | — | バックエンド設定の「prompt file」に対応する値を指定する。 |
| `--cu-output-directory` | — | バックエンド設定の「output directory」に対応する値を指定する。 |
| `--cu-upload-images` | — | バックエンド設定の「upload images (macro_name=local_path)」に対応する値を指定する。 |
| `--cu-preserve-subdirectories` | — | バックエンド設定の「preserve server side sub-directories」に対応する値を指定する。 |

`--sd-seed-resize-from-h/w` は txt2img と img2img で共通の値です。img2img だけに異なる値を使う場合は `--sd-img2img-seed-resize-from-h/w` を指定します。img2img 専用値の既定値 `-1` は共通値を引き継ぎます。画像生成のステップ数オプション名は `--sd-steps` です。
パス区切りは `/` を使用します。相対パスは `--path-base` を基準にします。テキストファイルを指定する箇所では拡張子を省略でき、その場合 `.txt` が補われます。出力先の親ディレクトリは自動作成されます。バイナリ出力は拡張子補完の対象外です。

### テキスト生成オプション

主な共通 LLM オプションは次の通りです。詳細な sampler、停止文字列、生成長等の設定は `--tg-*` / `--kc-*` オプションです。

| オプション | 実装上の既定値・動作 |
| --- | --- |
| `--llm-prompt` | 空。値を設定すると prompt file の内容を使わない |
| `--llm-prompt-file` | `prompt` |
| `--llm-output-file` | `output`。通常の LLM テキスト生成結果は追記し、llama.cpp speech は binary response を保存（拡張子なしなら `.wav` / `.pcm` を補完） |
| `--llm-chat-file` | 空。空の場合は日時と UUID を含むチャット JSON ファイル名を自動生成 |
| `--llm-generation-prefix`, `--llm-generation-suffix` | 空 |
| `--llm-paragraphs-file` | 空。指定すると段落リストを phase に読み込む |
| `--llm-image-file` | 空。Chat Completions で画像を送信 |
| `--llm-audio-file`, `--llm-video-file` | 空。Chat Completions で音声・動画を base64 typed content として送信 |
| `--llm-host`, `--llm-port` | `localhost`, `5000` |
| `--llm-api-key` | 空。Text Generation Web UI token count など API key 対応 route で Bearer Authorization を付ける |
| `--llm-admin-key` | 空。TG `models list` では `--llm-api-key` に fallback |
| `--llm-completions-target` | `tg` / LM Studio / llama.cpp / vLLM: `/v1/completions`; `kc`: `/api/v1/generate`; Ollama: `/api/generate` default, `/v1/completions` for OpenAI-compatible completion requests |
| `--llm-token-count-target` | `tg`: `/v1/internal/token-count`; `kc`: `/api/extra/tokencount`; OpenAI-compatible: `/v1/completions`; Ollama: `/api/generate` |
| `--llm-chat-completions-target` | `tg` / `kc` / LM Studio / llama.cpp / vLLM: `/v1/chat/completions`; LM Studio 0.3.6+ REST v0: `/api/v0/chat/completions` に override 可; Ollama: `/api/chat` default, `/v1/chat/completions` for OpenAI-compatible chat |
| `--llm-mode` | `Completions`。`completions` または `chat-completions` |
| `--llm-min-completion-tokens` | `256`。この追加生成量に達するか、最大継続回数に達すると終了 |
| `--llm-max-completion-iterations` | `5` |
| `--llm-reasoning-prefix`, `--llm-reasoning-suffix` | 空。両方の間にある reasoning 部分を結果から除去 |
| `--llm-code-block-extract` | false。true の場合、応答の Markdown コードブロックを個別出力 |

Completions のプロンプトは、テンプレート展開と generation prefix の追加後にトークン数を問い合わせます。残りコンテキストと backend の最大生成数を考慮して生成し、応答を次の要求の末尾に加えて継続します。`Completions()` が generation suffix を追加し、ファイル出力側では追加しません。通常の `tg` / `kc` 出力と `generated()` などのマクロで suffix は一度だけ付加されます。

Chat Completions はプロンプトを user message として追加し、必要に応じて画像、音声、動画を typed content part として含めます。音声・動画ファイルは base64 にして `input_audio.data` / `input_video.data` へ設定します。応答後に assistant message を追加し、messages JSON をチャットファイルに保存します。既存チャットファイルが読めない場合は空の会話から開始します。プロンプトにはサーバー側のチャットテンプレートを使うための本文を渡します。

### 画像・音声・ComfyUI

- `sd` は `--sd-*` で指定した txt2img または img2img パラメーターを JSON API に送り、画像をバイナリ保存します。主な設定は host `localhost`、port `7860`、mode `txt2img`、output `{{datetime}}.png` です。
- `sb` は `--sb-*` で指定したテキスト、モデル、話者、言語等を Style-Bert-VITS2 API に送り、音声をバイナリ保存します。既定の port は `5001`、voice target は `/voice`、audio retrieval target は `/tools/get_audio`、出力名は `{{datetime}}.wav` です。`--sb-audio-path` を指定すると、音声合成を行わず server-side WAV を取得します。
- `cu` は `--cu-*` で指定した ComfyUI prompt JSON を送信します。既定 host は `localhost`、port は `8188`、target は `/prompt`。画像のアップロード指定、サーバー側サブディレクトリ保持も設定できます。
- 各 mode の prompt/text の直接指定が空の場合、対応するファイルから読み込みます。`sd` の正負 prompt と `sb` の text は送信前にマクロ展開されます。

## マクロ言語

マクロは `{{...}}` で囲みます。文字列中に変数 `{{name}}`、関数 `{{function(arg, ...)}}` を記述できます。各ファイル内容とファイルパス等、コード上で展開を呼び出す箇所で評価されます。式は Boost.Spirit Qi の AST と visitor で解析・評価され、最大再帰深度は 32 です。通常ビルドでは式placeholderだけを公開し、statement placeholder、単独代入、制御文、セミコロン付き式文は無効です。AST・rule・visitorのコードは将来の再開に備えて残しますが、公開parse経路から切り離し、内部statement parse APIも既定で失敗させます。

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
| ステートメント | 無効 | 公開placeholder grammarから除外。AST/rule/visitorはコードに保持 |
| `if`／`else`／`while`／複合文 | 無効 | 通常ビルドでは解析・評価されない |
| ポインター・参照 | 未対応 | マクロ言語の値型に含まれない |

公開placeholderは式だけを受け付け、式の結果を文字列展開します。statement syntax（単独代入、`;` 付き式、複合文、`if`／`else`、`while`）、代入演算子、前置/後置の増減演算子はparseできません。無効化した内部コードの再開状況は [`docs/ISSUES.md`](ISSUES.md) で管理します。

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

この EBNF は通常ビルドで公開する式構文を示します。引数リスト内のカンマは引数を区切り、placeholder 本文や括弧内の式にあるカンマは式列として評価します。代入・statement 用の内部 grammar は公開構文に含みません。

空白は構文上の区切りとして扱われます。文字列リテラルは `"..."`、文字リテラルは `'...'` で記述し、エスケープを使用できます。式の評価結果は文字列化して展開します。公開placeholderではstatement syntax、代入演算子、前置/後置増減演算子を無効化しています。予約語 `if`、`else`、`while`、`true`、`false` は識別子として使用できません。予約語で始まる長い識別子（例: `iffy`、`elsewhere`）は使用できます。実装状況と検証結果は [`docs/ISSUES.md`](ISSUES.md) を参照してください。

変数の値は bool, int, char, double, string です。`context::erase` は現在のスコープの値を消去し、親スコープに同名値があればそれを再び参照します。公開placeholderからの変数代入は無効です。`--variable` で起動時に変数を渡せます。マクロ評価でエラーが発生した場合、そのマクロ全体を空文字にし警告を記録します。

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
| `{{phase}}` | 現在の phase |
| `{{prev_phase}}` / `{{next_phase}}` | 前後の phase。存在しない側は設定されず、phase切替時に前回値を消去 |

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

## phase と段落ファイル

`--iteration-phases` に複数の値を渡すと、各反復で順番に各 phase の生成を行います。現在・前・次の値は上記の組み込み変数で参照します。`--llm-paragraphs-file` を指定すると `--iteration-phases` の値を段落リストから生成します。リスト項目の見出しと、直後にインデントされた子リストの説明を結合して phase にします。

段落ファイルを使わない場合の phase は `--iteration-phases` の値です。ソースには Chat Completions 用の phase と prefix の初期化関数がありますが、現在の起動処理からは呼び出されていません。そのため `{{user}}`, `{{char}}` や `{{phase}}: ` が自動設定されるとは限りません。

## コードブロック抽出とファイル名のパストラバーサル防止

`--llm-code-block-extract` が有効なとき、生成 Markdown の名前付きコードブロックをファイルとして出力します。ブロック名をファイル名にし、空白を `_` に置換し、パス区切り文字と `:*?"<>|#` を除去します。単独の `.`／`..` は空名にして、出力先ディレクトリ外へ書き込めないようにします。ファイル名の拡張子がなければ `.txt` を補完します。ブロック名が `stdout` の場合はファイルにせず標準出力へ出します。

## ファイルとログ

ログは `--logging-level` 以上の severity を記録します。`--logging-console` が有効ならログをコンソールへ出力し、`--logging-file` が空でなければファイルにも追記します。ログファイルのパスは初期化時にマクロ展開され、その後は同じファイルに書き続けます。

テキスト生成結果は出力ファイルに追記し、親ディレクトリがなければ作成します。バイナリ画像・音声結果は対応する出力ファイルへ書き込みます。標準出力は `--logging-console` が false の場合にテキスト生成結果を出力するほか、PNG パラメーター抽出や `stdout` コードブロックで使用します。

## サーバープロセス制御

`create-process` は `--process-executable` と `--process-arguments` で実行ファイルを非同期起動します。起動後、`--process-host` (`localhost`)、`--process-port` (`5000`) に TCP 接続できるまで、`--process-max-retries` (`60`) 回、`--process-wait-ms` (`1000`) 間隔で待機します。

`terminate-process` は `--process-executable` に指定したフルパスまたはファイル名に一致するプロセスを終了します。現在の実装でプロセス列挙・終了処理が実装されるのは Windows です。

## 課題と開発計画

要求別の進捗と横断的な実行順は [DEVELOPMENT_PLAN.md](DEVELOPMENT_PLAN.md) を参照してください。未解決課題の優先度、状態、根拠、次アクション、解決記録の正本は [ISSUES.md](ISSUES.md) です。REQ-005 の操作単位 API 状況は [BACKEND_WEB_API_COVERAGE.md](BACKEND_WEB_API_COVERAGE.md) で管理します。本仕様書へ課題一覧や実装計画を複製しません。

## README との役割分担

日本語 README はルートの `README.md`、英語 README は `docs/README/en/README.md` に置き、各 README 冒頭のリンクで言語を切り替えます。README は利用者向けの導入、実行例、バックエンド接続手順を扱います。実装の全オプション、既定値、マクロ言語、ファイル構成、依存関係、既知の注意点は本仕様書を正本とします。両言語の README を変更する場合は、実装の現在の挙動と照合して記述を同期します。

## 参照元

- 実装・CLI オプション・マクロ・バックエンド: [`Hermit/Hermit.hpp`](../Hermit/Hermit.hpp)
- 利用例・バックエンド設定例・概要: [`README.md`](../README.md)
- English guide: [`docs/README/en/README.md`](README/en/README.md)
- ビルド構成: [`Hermit.sln`](../Hermit.sln)、`Hermit/Hermit.vcxproj`、`test/test.vcxproj`
