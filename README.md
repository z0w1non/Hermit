# Hermit

言語: 日本語 | [English](docs/README/en/README.md)

資料を目的別に探すには [資料ガイド](docs/README.md) を参照してください。

Hermit は C++20 の CLI アプリケーションです。Windows、Linux、macOS 用の process/HTTPS adapter を備えています。Linux/macOS の build・runtime matrix は検証中です。テキスト・画像・音声・動画の生成バックエンドをコマンドラインから利用し、プロンプトのテンプレート展開、反復実行、生成結果の保存を行います。

Hermit は AI backend の task command と汎用 HTTP API 呼び出しの両方を提供し、prompt 展開・反復・複数 modality の生成・成果物保存を一つの CLI から行えます。curl と同様に raw API request/stream にも対応し、さらに backend 固有の操作と生成 workflow を組み合わせます。Hermit の API/workflow 機能を広げながら curl と併用できる方針は [差別化・拡張戦略](docs/CURL_POSITIONING.md) にまとめています。

対象バックエンドは [text-generation-webui](https://github.com/oobabooga/text-generation-webui)、[KoboldCpp](https://github.com/LostRuins/koboldcpp)、[AUTOMATIC1111 Stable Diffusion WebUI](https://github.com/AUTOMATIC1111/stable-diffusion-webui)、[Style-Bert-VITS2](https://github.com/litagin02/Style-Bert-VITS2)、[ComfyUI](https://github.com/Comfy-Org/ComfyUI)、[LM Studio](https://lmstudio.ai/)、[llama.cpp server](https://github.com/ggml-org/llama.cpp/tree/master/tools/server)、[vLLM](https://github.com/vllm-project/vllm)、[Ollama](https://ollama.com/) です。Hermit が各バックエンドの全 API を扱えるわけではありません。対応操作と未対応範囲は [バックエンド API 対応表](docs/BACKEND_WEB_API_COVERAGE.md) で管理しています。

## 主な機能

- `text-generation-webui` / `koboldcpp`、OpenAI 互換 API を持つ `lm-studio` / `llama-cpp` / `vllm`、Ollama 独自 API の `ollama` でテキストを生成し、Completions または Chat Completions の処理を選択できます。Text Generation Web UI のモデルも `generate --backend text-generation-webui --model <model>` で選択します。
- `stable-diffusion-webui` モードで Stable Diffusion WebUI に txt2img / img2img リクエストを送り、画像を保存できます。
- `stable-diffusion-api` コマンドで Stable Diffusion WebUI の progress、interrogate、Extras、options、モデル一覧・更新、embedding/hypernetwork 作成・学習、memory/script/extension 情報、checkpoint 管理、任意 server control API と runtime OpenAPI route inventory を呼び出せます。`stable-diffusion-api request` は method/path、JSON または file body、Content-Type、追加 header を指定でき、`stable-diffusion-api stream` は HTTP 応答 chunk を逐次転送し、`stable-diffusion-api websocket` は任意 route の WebSocket text/binary frame を扱います。Gradio では `stable-diffusion-api gradio-call` が modern HTTP/SSE API を、`stable-diffusion-api gradio` が A1111 の pinned Gradio 3.41.2 queue/HTTP API を使います。`gradio-info`、`gradio-queue-status`、`gradio-startup-events` は legacy WebUI の route/status 取得に対応します。
- `backend-api request|stream|handshake|websocket` で `text-generation-webui`、`koboldcpp`、`style-bert-vits2`、`lm-studio`、`llama-cpp`、`vllm`、`ollama` の HTTP route と WebSocket を直接呼び出せます。method/path と JSON/raw body を指定でき、`stream` は SSE 等の応答 chunk を受信順に標準出力へ転送します。OpenAI-compatible completion stream の `stream_options.continuous_usage_stats` は vLLM 拡張です。Text Generation Web UI、LM Studio、Ollama では未対応 field として送信前に拒否し、KoboldCpp と llama.cpp では caller extension として転送します（per-frame usage は保証しません）。`handshake` と `websocket` は `--http-headers` で Cookie 等の追加 handshake header を送信できます（transport 所有の予約 header は変更できません）。接続先は backend 共通の `--backend-host` / `--backend-port` で指定し、Style-Bert-VITS2 の既定 port は 5001 です。`/openapi.json`、`/docs`、`/redoc` や独自 route を利用できます。vLLM endpoint plugin の route はサーバー側で `VLLM_PLUGINS` により明示許可された場合に汎用転送できます。plugin の認証・安全性は plugin 側の設定に依存します。例: `Hermit.exe backend-api request --backend style-bert-vits2 --http-path /openapi.json`。Text Generation Web UI の `speech transcribe --backend text-generation-webui --input-audio <audio-file>` は multipart request を自動生成し、language と optional Whisper model を指定できます。汎用 `backend-api request --backend text-generation-webui --http-path /v1/audio/transcriptions` は引き続き multipart body file と `multipart/form-data` Content-Type を受け付け、成功応答の `text` が文字列であることを検証します。`/v1/billing/usage` は応答に数値の `total_usage` を要求します。
- llama.cpp の OpenAI-compatible `/completions` と `/chat/completions` unversioned aliases も `backend-api stream` の SSE choice・usage・`[DONE]` 検証を利用できます。path の query string は保持されます。
- `style-bert-vits2` モードで Style-Bert-VITS2 に音声生成リクエストを送り、音声を保存できます。
- `comfyui` モードで ComfyUI の workflow を送信し、画像をアップロードして生成結果を保存できます。
- vLLM-Omni `videos` command で動画生成 job の作成・一覧・状態確認・content download・削除を行えます。
- `{{...}}` 形式の式をプロンプトや対応するファイルパスで評価できます。ファイル読み込み、テキスト切り詰め、日時、乱数、環境変数、サブプロンプトなどの組み込み機能を利用できます。
- 複数回の反復、phase ごとの生成、名前付き Markdown コードブロックのファイル出力に対応します。
- 補助モードで PNG の生成パラメーターを抽出し、Windows 上でサーバープロセスを起動・終了できます。

公開マクロ言語は式を評価する機能です。代入文、`if` / `while` などの statement 構文は現在無効です。詳細な構文・組み込み関数・制約は [技術仕様書](docs/SPECIFICATION.md#マクロ言語) を参照してください。

## ビルド環境

Windows x64 では `./build.ps1 build` などの launcher target で作業します。launcher は固定版 MSYS2 base archive をネットワークから取得して SHA-256 を照合し、作業ツリー内の `.tools/` に展開します。その環境の pacman で GNU Make、CMake、MinGW-w64 GCC、Boost を取得し、取得した実行ファイルを絶対 path で指定して Makefile 経由でビルドします。`toolchain-info` は toolchain の導入・更新後、または選択された path/version の診断に使います。各 launcher invocation が toolchain を選択するため、通常作業の前に別途実行する必要はありません。新しいシェルや作業再開後も、build/test/check/clean、compiler の版確認、build profiling などビルドツールを起動する操作はすべて launcher 経由にします。launcher が失敗したときは終了コードと理由を記録し、PATH 上の別 toolchain へ切り替えません。テスト時の生成 directory と MSYS2 の platform approval、起動障害の診断は [テスト手順](docs/TESTING.md) に従います。必要な診断が launcher に未対応なら、同じ project toolchain を使う launcher target/parameter を追加します。

取得済み Make/CMake/compiler の path と version は `./build.ps1 toolchain-info` で確認できます。POSIX では `bash ./bootstrap-posix-toolchain.sh toolchain-info` を使います。

Makefile は nproc/getconf/sysctl または Windows の `NUMBER_OF_PROCESSORS` から論理 CPU 数を検出し、その数から1を引いた値（最低1）を上限にコンパイルを並列実行します。通常の再ビルドでは既存 CMake build tree の依存関係を使います。`BUILD_JOBS` を指定した場合もこの上限を超えません（例: 16論理 CPU の環境で `BUILD_JOBS=16` としても15並列）。PowerShell では `./build.ps1 build` の前に `$env:BUILD_JOBS = '8'` を設定できます。

Release は既定で `-O1 -DNDEBUG -pipe` を使い、反復コンパイル時間を抑えます。Windows bootstrap は ccache も導入し、未変更 translation unit の compile 結果を再利用します。分割された `.cpp` translation unit と CMake の依存判定により、変更された unit だけを再コンパイルします。

```powershell
./build.ps1 build
```

`./build.ps1 test` は Google Test/Google Mock も取得して全 test module を実行します。影響範囲を限定する場合:

```powershell
./build.ps1 test-affected -TestTargets hermit_test_core -TestFilter 'ParseCommandLine.*'
```

Debian/Ubuntu Linux と macOS は `bash ./bootstrap-posix-toolchain.sh build` で GNU Make、GCC/Clang、CMake、Boost、libcurl を apt/Homebrew 経由で取得して build できます。POSIX ではツールは OS の package manager が管理し、bootstrap が絶対 path で選択します。全テストを含む build は `bash ./bootstrap-posix-toolchain.sh verify`、テストだけなら `bash ./bootstrap-posix-toolchain.sh test` を使います。共有 CMake tree はテストを含めて構成するため、Google Test も bootstrap で取得します。その他のLinux distributionは対応するパッケージを用意してから実行してください。CMake option は `CMakeLists.txt` を正本とします。Visual Studio/MSBuild は不要です。

MSYS2 の署名検証済みパッケージの版を `build-toolchain/packages.txt` に記録します。Make と GCC は build 時だけ使い、bootstrap はツールや GCC runtime DLL をアプリ出力へコピーしません。実行時ライブラリを配布する場合は個別のライセンス確認が必要です。詳細は [ライセンスと依存関係](docs/DEPENDENCIES.md) を参照してください。

Windows は WinHTTP と Windows process adapter、Linux/macOS は libcurl と POSIX process adapter を使います。Windows のWebSocketはWinHTTP、Linux/macOS はlibcurlを使用し、hostに`https://`を指定するとsecure WebSocketへ接続します。TLS証明書は各platformのtrust configurationで検証します。Linux/macOS の build・runtime matrix はまだ未検証です。

## テスト

`./build.ps1 test` は全 test module をビルドして実行します。影響範囲を限定するには `./build.ps1 test-affected -TestTargets hermit_test_core -TestFilter 'ParseCommandLine.*'` を使います。通常作業では Makefile、CMake、CTest を直接呼ばず launcher 経由で選択済み toolchain を使います。POSIX のコマンド例は [テスト選択ガイド](docs/TESTING.md) を参照してください。

```powershell
./build.ps1 check-cli-option-inventory
```

test source ごとに executable を分け、CTest は選択 target だけを実行します。`TEST_FILTER` は Google Test suite/case pattern です。共通機能の変更で影響範囲を限定できない場合は `./build.ps1 test` または `bash ./bootstrap-posix-toolchain.sh test` を使います。対象 module の対応表は [テスト選択ガイド](docs/TESTING.md) を参照してください。
## コマンドライン

オプションの完全な一覧は `Hermit.exe --help` で表示できます。コマンドを先に指定して実行します。

vLLM の Chat Completions で明示した `--max-tokens` は、現行APIの推奨に合わせて `max_completion_tokens` に変換します。request JSON の `max_tokens` はこの指定で置き換えます。vLLM Completions と他の5つのChat Completions backendでは `max_tokens` を使います。OpenAI-compatible `completions create` / `chat-completions create` の `--stop-sequence` は最大4件までです。 `--presence-penalty` (-2..2) は6 text backendの `generate` と OpenAI-compatible create、および Ollama native chat/generate create で使えます。Ollama native では `options.presence_penalty` に反映します。`--frequency-penalty` (-2..2) は Text Generation Web UI、LM Studio、llama.cpp、vLLM、Ollamaで利用でき、KoboldCppは同名fieldをpresence penaltyのaliasとして使うため対象外です。Ollama native createでは `options.frequency_penalty` に反映します。

```powershell
Hermit.exe generate --backend text-generation-webui --backend-host localhost --backend-port 5000 --prompt-file prompt --max-tokens 256 --temperature 0.7 --top-p 0.9
```

HTTP 接続先を `https://` 付きで指定すると、公開 HTTP API と backend HTTP API は platform HTTPS adapter を使います。Windows では WinHTTP、Linux/macOS では libcurl がTLS certificate verificationを行います。例: `--backend-host https://ollama.com --backend-port 443`。WebSocketもhostに`https://`を指定すると、WindowsではWinHTTP、Linux/macOSではlibcurlを使ってTLS upgradeを行います。例: `Hermit.exe backend-api websocket --backend vllm --backend-host https://server.example --backend-port 443 --http-path /v1/realtime --websocket-receive-count 1`。TLS接続とcertificate rejectionのplatform runtime確認はISS-042で追跡しています。

主な実行モードは次の通りです。

| モード | 用途 |
| --- | --- |
| `text-generation-webui` | text-generation-webui でテキスト生成 |
| `koboldcpp` | KoboldCpp でテキスト生成 |
| `lm-studio` | LM Studio の OpenAI 互換 API でテキスト生成 |
| `llama-cpp` | llama.cpp server の OpenAI 互換 API でテキスト生成 |
| `vllm` | vLLM の OpenAI 互換 API でテキスト生成 |
| `ollama` | Ollama のネイティブ API でテキスト生成 |
| `stable-diffusion-webui` | AUTOMATIC1111 Stable Diffusion WebUI で画像生成 |
| `style-bert-vits2` | Style-Bert-VITS2 で音声生成 |
| `comfyui` | ComfyUI workflow の実行 |
| `extract-png-parameters` | PNG から生成パラメーターを抽出 |
| `server start` / `server stop` | バックエンド API を使わないサーバープロセスの起動・終了（`--backend` は指定不可） |

コマンドには `generate`、`backend-api request`、`models`、`responses`、`vertex-ai predict`、`decisions`、`rerank`、`pooling`、`classify`、`score`、`generative-score`、`cohere-chat`、`cohere-embed`、`embeddings`、`tokenize`、`server`、`png` などがあります。テキスト生成では `generate`、OpenAI-compatible `completions create` / `chat-completions create`、対応4 backendの `responses create`、LM Studio/Ollama の `native-chat create` と Ollama の `native-generate create`、Ollama の `native-generate create` で `--max-tokens`、`--temperature`、`--top-p` を共有し、request JSON を使う `responses`、`completions`、`chat-completions`、`messages`、`native-chat`、`native-generate`、`decisions`、`systemone`、vLLM の batch-chat/rerank/pooling/classify/score/generative-score/cohere-chat/cohere-embed/render、llama.cpp rerank の対応 create 操作では `--model` を使って model field を上書きでき、それぞれの API field に変換します。llama.cpp の `chat-control reasoning-end` は同じ option を `model` query parameter に使います。request JSON を使う操作では明示した option のみ対応 field を上書きし、未指定 field は補いません。その他の task/API option は実際に利用できる command/backend にだけ登録されます。Stable Diffusion 固有の生成設定は `generate --backend stable-diffusion-webui` 専用で、`stable-diffusion-api` には接続設定と API 操作オプションだけが登録されます。追加 HTTP header は LM Studio/Ollama の `native-chat create` と Ollama の `native-generate create`、`embeddings create`（対応する6 backend）、`backend-api request|stream`、対応 backend の `messages create`、KoboldCpp/Ollama の `web search` と Ollama の `web fetch`、vLLM の `batch-chat|rerank|pooling|classify|score|generative-score|token-generation|render|derender|cohere-embed`、LM Studio/vLLM の `decisions`、LM Studio/Ollama/vLLM の `systemone`、llama.cpp `rerank`、vLLM `server` HTTP API actions (excluding process start|stop)、KoboldCpp の画像操作で `--http-headers` を使えます。INI では同じ小文字 kebab-case key を使います。短縮形は `-h` のみです。詳しくは [CLI オプション一覧](docs/SPECIFICATION.md#実装済みコマンドラインオプション一覧) を参照してください。

Text Generation Web UI と KoboldCpp の `generate` では、意味・範囲が共通する `--top-a` と `--top-n-sigma` も共有し、API field名の差をbackend adapterで吸収します。省略時の既定値は各backendで保持します。

テキスト生成6 backend と Stable Diffusion WebUI の `generate` では `--seed` を共有します。値は1..999999で、各 backend の seed field へ変換します。`generate` では明示値を反復ごとに固定し、`--random-seed` と同時指定した場合は拒否します。`--random-seed` は `-1` または1..999999を受け付け、`-1` は反復ごとに共通範囲の乱数を選びます。OpenAI-compatible `completions create` / `chat-completions create` でも6つのテキスト backend で `--seed` を使えます。request JSON では明示時だけ `seed` を上書きし、省略時は body と backend の既定動作を保ちます。

モデル詳細・管理操作では LM Studio の `models show|load|unload|download|download-status`、Ollama の `models show|running|ollama-version|create|copy|delete|pull|push`、KoboldCpp の `models show|running|ollama-version|admin-list|reload-config` と `admin-state check|save|load|clear`、llama.cpp の `models load|unload|download|delete` が `--http-headers` による reverse-proxy header を受け付けます。INI の `http-headers` も同じ scope です。

OpenAI Responses API は `responses create --backend koboldcpp|lm-studio|llama-cpp|ollama` で呼び出せます。`--request-json` に `model` と `input` を含む request JSON を渡します。reverse proxy 等の追加 request header は `--http-headers` で指定でき、`stream:true` の request にも転送されます。`--max-tokens`、`--temperature`、`--top-p` は明示時のみ対応 field (`max_output_tokens`、KoboldCpp では `max_tokens`、`temperature`、`top_p`) を上書きし、その他のJSON fieldは保持します。通常は応答 JSON object を受け取り、`stream:true` の場合は受信した SSE bytes を標準出力へ逐次出力します。KoboldCpp は既定 port 5001 の `/v1/responses` を使い、`--http-path /responses` で documented alias を選べます。llama.cpp では `responses count-tokens --backend llama-cpp` で Responses input、`chat-completions count-tokens --backend llama-cpp` で Chat Completions messages の生成前 token 数を取得できます。後者は `/v1/chat/completions/input_tokens` を使い、`--http-path /chat/completions/input_tokens` で unversioned alias を選べます。llama.cpp の既定 versioned route は `--http-path /responses` または `/responses/input_tokens` で非 versioned alias へ変更できます。llama.cpp は Responses input を Chat Completions request に変換するため、server-side response retrieval は提供しません。Ollama 対応は v0.13.3 以降の stateless API で、tools と reasoning を含む入力を渡せます。`previous_response_id` と `conversation` による stateful continuation は Ollama ではサポートされません。

LM Studio の Responses では `tools` に function または Remote MCP tool を指定できます。Remote MCP を使う場合は LM Studio の Developer settings で有効にしてください。Hermit は MCP call/result を含む応答 JSON をそのまま返します。function tool の実行は呼び出し側が行います。

Ollama v0.34.0 以降の `responses compact` は `/v1/responses/compact` に会話 input を送り、summary と保持する履歴を含む `compaction` item を受け取ります。proxy 用の追加 HTTP header は `--http-headers` で指定できます。返された `encrypted_content` は後続の Responses input に含めて Ollama へ渡します。Ollama 固有の compaction payload は CLI では解釈・再構成せず、そのまま標準出力へ返します。

```powershell
Hermit.exe responses create --backend koboldcpp --request-json '{"model":"koboldcpp/model","input":"Hello"}'
Hermit.exe responses create --backend lm-studio --request-json '{"model":"openai/gpt-oss-20b","input":"Hello"}' --max-tokens 256 --temperature 0.7 --top-p 0.9
Hermit.exe responses create --backend llama-cpp --request-json '{"model":"local-model","input":"Hello","extra_params":{"min_p":0.05}}'
Hermit.exe responses create --backend ollama --request-json '{"model":"qwen3:8b","input":"Hello","tools":[{"type":"function","name":"lookup","parameters":{"type":"object","properties":{}}}]}'
Hermit.exe responses compact --backend ollama --request-json '{"model":"qwen3:8b","input":[{"type":"message","role":"user","content":"Hello"}]}' --http-headers '{"X-Proxy-Token":"secret"}'
Hermit.exe responses count-tokens --backend llama-cpp --request-json '{"model":"local-model","input":"Hello"}'
Hermit.exe chat-completions count-tokens --backend llama-cpp --request-json '{"model":"local-model","messages":[{"role":"user","content":"Hello"}]}'
```

streaming の場合は次のように `stream:true` を指定します。

```powershell
Hermit.exe responses create --backend koboldcpp --request-json '{"model":"koboldcpp/model","input":"Hello","stream":true}'
Hermit.exe responses create --backend lm-studio --request-json '{"model":"openai/gpt-oss-20b","input":"Hello","stream":true}'
Hermit.exe responses create --backend llama-cpp --request-json '{"model":"local-model","input":"Hello","stream":true}'
Hermit.exe responses create --backend ollama --request-json '{"model":"qwen3:8b","input":"Hello","stream":true}'
```

SSE bytes を加工せず標準出力へ逐次書き込みます。tool 実行および response lifecycle は [バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md) に記載の通り未対応です。

LM Studio の native stateful chat API は `native-chat create` で呼び出せます。追加の generation、MCP integration、stateful follow-up 等の公式 field を `--request-json` で指定できます。`stream:true` は native named SSE events を byte 単位で標準出力へ逐次出力し、イベント名と JSON type、`chat.start` から `chat.end` までの stream 完了、最終 result を検証します。stream 中の `error` event は出力後に command failure として扱います。非 streaming / streaming の両方で reverse proxy 用 header を `--http-headers` から追加できます。

```powershell
Hermit.exe native-chat create --backend lm-studio --request-json '{"model":"ibm/granite-4-micro","input":"Hello"}'
Hermit.exe native-chat create --backend lm-studio --request-json '{"model":"ibm/granite-4-micro","input":"Hello","stream":true}'
Hermit.exe native-chat create --backend lm-studio --request-json '{"model":"ibm/granite-4-micro","input":"Continue","previous_response_id":"resp_..."}'
```

Ollama native chat は `native-chat create` で tool definitions と tool-call history を含む `/api/chat` request を送り、assistant message と function arguments を保持した JSON response または NDJSON stream を返します。複数の `--stop-sequence` は `options.stop` 配列へ変換します。`stream:true` を含めると NDJSON records の schema と終端 chunk を検証しながら各 record をそのまま標準出力へ転送します。API key は Bearer authorization として送ります。アプリケーション側で tool を実行し、その結果を `role: "tool"` message として次の会話に渡せます。

```powershell
Hermit.exe native-chat create --backend ollama --request-json '{"model":"qwen3","messages":[{"role":"user","content":"weather in Tokyo"}],"tools":[{"type":"function","function":{"name":"get_weather","parameters":{"type":"object","properties":{"city":{"type":"string"}},"required":["city"]}}}]}'
```

Ollama Cloud の利用履歴と残高は `usage show` / `balance show` で確認できます。既定接続先は `https://ollama.com:443` で、API key が必要です。usage は `range` (`24h`、`7d`、`30d`)、`scope` (`self`、`team`)、`group_by=model` を指定できます。Team usage は team admin の API key が必要です。応答 JSON を検証してから標準出力へ返します。

Text Generation Web UI の billing usage stub は `usage show --backend text-generation-webui` で取得できます。既定接続先は `http://localhost:5000` で、API key が設定されていれば Bearer authorization として送ります。調査対象の upstream handler は `total_usage: 0` を返し、`start_date` / `end_date` query を無視します。日付を渡す場合は `--text-generation-webui-usage-start-date` と `--text-generation-webui-usage-end-date` を指定します。usage、moderations、images、models、generation stop、logits、chat-prompt、LoRA の typed HTTP 操作では reverse proxy 用 header を `--http-headers '{"X-Proxy-Token":"..."}'` で追加できます。

ローカル Ollama server に記録された account は `account show --backend ollama` で確認できます。署名済み状態では profile JSON、未署名では Ollama Connect 用 `signin_url` を含む JSON を返します。`account signout --backend ollama` はローカル server の認証済み account を Ollama Cloud から切断します。`account disconnect --backend ollama --ollama-account-encoded-key <key>` は指定した encoded key の接続を切ります。これらの操作は server の credential を使うため、`--api-key` は送信しません。

Ollama blob は小文字16進数64桁の `sha256:<digest>` を使います。ローカル Ollama API は [`--api-key` 認証を使わず](https://docs.ollama.com/api/authentication)、reverse proxy 認証 header は `--http-headers` で指定します。GGUF や safetensors からモデルを作るときは、各ファイルを `blobs create` で登録し、そのファイル名と digest の対応を `/api/create` の `files` object に含めます。以下は GGUF 1ファイルの例です。

```powershell
Hermit.exe account show --backend ollama
Hermit.exe account signout --backend ollama
Hermit.exe account disconnect --backend ollama --ollama-account-encoded-key "<encoded-key>"
$blobFile = ".\model.gguf"
$digest = (Get-FileHash $blobFile -Algorithm SHA256).Hash.ToLowerInvariant()
$fileName = Split-Path -Leaf $blobFile
Hermit.exe blobs create --backend ollama --ollama-blob-digest "sha256:$digest" --request-body-file $blobFile
$files = @{}
$files[$fileName] = "sha256:$digest"
$createOptions = @{ model = "my-gguf-model"; files = $files; stream = $false } | ConvertTo-Json -Compress
Hermit.exe models create --backend ollama --model-action-json $createOptions
```

分割 GGUF や safetensors では各ファイルを同様に登録し、元のファイル名と digest の組をすべて `files` に含めます。blob の存在確認だけを行う場合は `blobs exists --backend ollama --ollama-blob-digest sha256:<digest>` を使えます。

Ollama web API は `web search` と `web fetch` で使用できます。既定の `--ollama-web-target hosted` は API key と HTTPS を使って Ollama cloud を直接呼び出します。`--ollama-web-target local` は Ollama local server のサインイン済みアカウントを使い、API key を送らず experimental route (`/api/experimental/web_search`、`/api/experimental/web_fetch`) を呼び出します。local の接続先は既定で `http://localhost:11434`、`--backend-host` / `--backend-port` で変更できます。search は共通の `--query` と 1～10 の `--ollama-web-max-results` (default 5)、fetch は `--ollama-web-url` を受け取り、結果 schema を検証して JSON を返します。

Ollama の OpenAI-compatible embeddings route は `embeddings create --backend ollama --embedding-target /v1/embeddings` で選べます。既定の native `/api/embed` と別の response schema を検証します。KoboldCpp の embeddings model は `embeddings create --backend koboldcpp --model <model> --embedding-input <text...>` から利用できます。既定 route `/api/embed` は Ollama schema、`--embedding-target /v1/embeddings` は OpenAI schema を検証します。native `/api/extra/embeddings` も `--embedding-target` で選べ、単一の入力文字列と任意の boolean `truncate` を受け付けます。既定 port は 5001 で、サーバーに embeddings model のロードが必要です。

```powershell
Hermit.exe web search --backend ollama --api-key "$env:OLLAMA_API_KEY" --query "latest Ollama release" --ollama-web-max-results 5

Hermit.exe web search --backend koboldcpp --api-key "$env:KOBOLDCPP_API_KEY" --query "latest KoboldCpp release"
Hermit.exe web fetch --backend ollama --api-key "$env:OLLAMA_API_KEY" --ollama-web-url "https://ollama.com"
Hermit.exe web search --backend ollama --ollama-web-target local --query "latest Ollama release"
Hermit.exe web fetch --backend ollama --ollama-web-target local --ollama-web-url "https://ollama.com"
```

KoboldCpp の shared multiplayer story と server-side save slot は `shared-story <status|get|set>`、`server-saves <list|load|save>` から利用できます。入力 body が必要な操作には `--request-json`、サーバーに password を設定している場合は `--api-key` を指定してください。

```powershell
Hermit.exe shared-story status --backend koboldcpp --api-key "$env:KOBOLDCPP_API_KEY"
Hermit.exe server-saves list --backend koboldcpp --api-key "$env:KOBOLDCPP_API_KEY"
Hermit.exe server-saves load --backend koboldcpp --api-key "$env:KOBOLDCPP_API_KEY" --request-json '{"slot":"1"}'
```

```powershell
Hermit.exe usage show --backend ollama --api-key "$env:OLLAMA_API_KEY" --ollama-usage-range 30d --ollama-usage-group-by model
Hermit.exe usage show --backend text-generation-webui --text-generation-webui-usage-start-date 2026-11-01 --text-generation-webui-usage-end-date 2026-11-28 --api-key "$env:TEXTGEN_API_KEY"
Hermit.exe balance show --backend ollama --api-key "$env:OLLAMA_API_KEY"
```

公式仕様: [usage](https://docs.ollama.com/api/cloud-usage)、[balance](https://docs.ollama.com/api/balance)、[API key](https://docs.ollama.com/cloud/api)。

Anthropic Messages API は `messages create --backend lm-studio|text-generation-webui|koboldcpp|vllm|llama-cpp|ollama` で利用できます。全6 backend で `--max-tokens` は `max_tokens` を上書きし、`--stop-sequence` は複数指定した文字列を `stop_sequences` 配列として設定します。sampling option は共通化せず、必要な場合は `--request-json` と各 API/model の対応状況を確認してください。既定 port は Text Generation Web UI が 5000、KoboldCpp が 5001、LM Studio が 1234、vLLM が 8000、llama.cpp が 9931、Ollama が 11434 です。Text Generation Web UI は `model` を省略するとロード中の model を使い、他の backend は model を必須とします。Text Generation Web UI と LM Studio は `x-api-key`、KoboldCpp、vLLM、llama.cpp、Ollama は `Authorization: Bearer` で API key を送信します。追加 HTTP header が必要な場合は JSON map の `--http-headers` を指定できます。Ollama では `anthropic-version: 2023-06-01` を既定で付け、`--http-headers` で指定した同名 header はその値を使います。Ollama のローカル server は API key を無視し、Ollama Cloud は Bearer 認証を使います。Ollama は Anthropic Messages API の一部を実装しており、未対応の `tool_choice`、`metadata`、prompt cache fields は拒否します。Text Generation Web UI の JSON 応答では `stop_reason`、`stop_sequence`、非負の token usage と text/thinking/tool-use content block を検証します。token count route はありません。`stream:true` の場合は Anthropic SSE event をそのまま逐次出力し、Text Generation Web UI では event envelope、block lifecycle、message terminal event を検証します。vLLM と llama.cpp の prompt token count は `messages count-tokens --backend vllm|llama-cpp` で取得できます。

```powershell
Hermit.exe messages create --backend lm-studio --request-json '{"model":"ibm/granite-4-micro","max_tokens":128,"messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe messages create --backend lm-studio --request-json '{"model":"ibm/granite-4-micro","max_tokens":128,"messages":[{"role":"user","content":"Hello"}],"stream":true}'
Hermit.exe messages create --backend text-generation-webui --api-key "api-token" --request-json '{"max_tokens":128,"messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe messages create --backend vllm --api-key "api-token" --request-json '{"model":"Qwen/Qwen3-8B","max_tokens":128,"messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe messages count-tokens --backend vllm --api-key "api-token" --request-json '{"model":"Qwen/Qwen3-8B","messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe messages count-tokens --backend llama-cpp --api-key "api-token" --request-json '{"model":"local-model","messages":[{"role":"user","content":"Hello"}]}'
```

OpenAI 互換 Chat Completions API は `chat-completions create` から Text Generation Web UI、KoboldCpp、LM Studio、llama.cpp、vLLM、Ollama へ同じ構文で送信できます。`messages` を含む JSON request を転送します。`--max-tokens`、`--temperature`、`--top-p` は明示した値で対応する JSON field を上書きし、`--stop-sequence` は複数値を `stop` 配列に設定します。それ以外の field は保持します。省略した option は JSON に値を追加しません。`stream:true` は SSE を標準出力へ逐次出力します。`tools`、`tool_choice`、返された `tool_calls` は保持されますが、tool の実行と結果を含めた次の会話は呼び出し側が行います。既定 route は `/v1/chat/completions` で、KoboldCpp/llama.cpp は `/chat/completions`、LM Studio は `/api/v0/chat/completions` を `--http-path` で選べます。

```powershell
Hermit.exe chat-completions create --backend vllm --api-key "api-token" --request-json '{"model":"Qwen/Qwen3-8B","messages":[{"role":"user","content":"Hello"}],"tools":[{"type":"function","function":{"name":"lookup","parameters":{"type":"object"}}}],"tool_choice":"auto"}'
Hermit.exe chat-completions create --backend koboldcpp --api-key "server-password" --request-json '{"model":"koboldcpp/model.gguf","messages":[{"role":"user","content":"Hello"}],"stream":true}'
```

OpenAI 互換 Completions は `completions create` から同じ6 backend に送信できます。`prompt` (string または array) を含む request JSON を転送します。`--max-tokens`、`--temperature`、`--top-p` は指定時に対応する JSON field を上書きし、`--stop-sequence` は複数値を `stop` 配列に設定します。他の field は保持します。省略した option は JSON に値を追加しません。`stream:true` は response SSE の choice、usage、`[DONE]` を検証します。既定 route は `/v1/completions`、llama.cpp は `/completions`、LM Studio は `/api/v0/completions` を `--http-path` で選択できます。

```powershell
Hermit.exe completions create --backend vllm --api-key "api-token" --request-json '{"model":"Qwen/Qwen3-8B","prompt":"Hello","user":"cli-example"}' --max-tokens 128 --temperature 0.2 --top-p 0.9
Hermit.exe completions create --backend koboldcpp --api-key "server-password" --request-json '{"model":"koboldcpp/model.gguf","prompt":"Hello","stream":true}'
```

Jev (TypeSafe AI) System One endpoint は decision model ID と `state`、ID付き `questions` を JSON で指定します。

```powershell
Hermit.exe systemone create --backend lm-studio --request-json '{"model":"decision-model","state":"I was charged twice.","questions":{"angry":{"type":"noul","instructions":"Is the customer angry?"}}}'
```

vLLM は同じ route path で独自の `state`/question-ID keyed contract を提供します。`systemone create --backend vllm` は choice、noul、score questions、任意の multimodal fields、joint reads を指定できます。対応する read strategy を持つ vLLM model が必要です。

vLLM の batch chat endpoint は複数 conversation を一度に送信します。streaming、tools は対象外です。

vLLM の Decisions API は `decisions create --backend vllm` から利用できます。`--request-json` に model、文字列または text-only message input、predicate/choice/score の質問配列を JSON で渡すと、質問ごとの判定結果と確率を含む response を出力します。実行には Decisions 対応モデルが必要です。LM Studio の同名 API は既存の `--backend lm-studio` で利用できます。

```powershell
Hermit.exe decisions create --backend vllm --request-json '{"model":"Qwen/Qwen3-0.6B","input":"The package arrived damaged.","questions":[{"type":"predicate","name":"damaged","instructions":"Is the item damaged?"}]}'
```

```powershell
Hermit.exe batch-chat create --backend vllm --request-json '{"model":"Qwen/Qwen2.5-1.5B-Instruct","messages":[[{"role":"user","content":"Capital of France?"}],[{"role":"user","content":"Capital of Japan?"}]]}'
```

vLLM の rerank endpoint は query に対する候補文書の relevance score と順位を返します。`results` の `index` は入力順の位置、`relevance_score` は順位付け score です。text または API が受け付ける multimodal `query` / `documents` を `--request-json` で指定できます。Hermit は `--http-path` に `/rerank`、`/v1/rerank`、`/v2/rerank` のいずれかを指定して route を選びます（既定は `/v1/rerank`）、request fields を保持して response schema を検証します。

```powershell
Hermit.exe rerank create --backend vllm --request-json '{"model":"BAAI/bge-reranker-base","query":"capital of France","documents":["Brasilia is the capital of Brazil.","Paris is the capital of France."],"top_n":2}'
Hermit.exe rerank create --backend vllm --http-path /v2/rerank --request-json '{"model":"BAAI/bge-reranker-base","query":"capital of France","documents":["Brasilia is the capital of Brazil.","Paris is the capital of France."],"top_n":2}'
```

llama.cpp の rerank operation は `--rerank` または `--reranking` を有効にしたサーバーで利用できます。Jina 形式の `documents` と TEI 形式の `texts` を受け付け、JSON object/配列それぞれの結果形式を検証します。既定 route は `/reranking` で、`/rerank`、`/v1/rerank`、`/v1/reranking` も選択できます。multimodal query/document は対応 reranker model と server 設定が必要です。

```powershell
Hermit.exe rerank create --backend llama-cpp --request-json '{"model":"BAAI/bge-reranker-v2-m3","query":"capital of France","documents":["Brasilia is the capital of Brazil.","Paris is the capital of France."],"top_n":2}'
Hermit.exe rerank create --backend llama-cpp --request-json '{"query":"capital of France","texts":["Brasilia is the capital of Brazil.","Paris is the capital of France."],"return_text":true}'
```

vLLM の `/pooling` は model の task に応じた sequence または token 単位の出力を返します。出力の `data` は任意の入れ子 JSON なので、Hermit は形を変えずに返します。`/classify` は各入力の label、確率ベクトル、class 数を返します。どちらも model/task の対応はロードした model と vLLM の版に依存します。

```powershell
Hermit.exe pooling create --backend vllm --request-json '{"model":"intfloat/e5-small","input":["first text","second text"],"task":"token_embed"}'
Hermit.exe classify create --backend vllm --request-json '{"model":"jason9693/Qwen2.5-1.5B-apeach","input":["Loved the new café","This update broke everything"]}'
```

vLLM score は `/score` と `/v1/score` の両方を利用でき、`queries`/`documents` の各組に対する score と index を検証します。Cohere Embed v2 形式の `/v2/embed` は texts、base64 image URI、または混在 `inputs` と float/binary/ubinary/base64 出力を扱います。可用な task と出力形式は vLLM の版・ロードした model に依存します。

vLLM の任意 Cohere Chat v2 API は `cohere-chat create --backend vllm --request-json <json>` で呼び出せます。model と messages を必須とし、Cohere response envelope を検証します。任意の追加 HTTP header は `--http-headers '{"X-Client-Name":"Hermit"}'` のように指定できます。server 側で Cohere SDK を導入し `VLLM_ENABLE_COHERE_API=1` を設定してください。Streaming は `cohere-chat stream --backend vllm --request-json '<Cohere chat v2 JSON with "stream":true>'` で Cohere の `message-start` から `message-end` までの SSE event lifecycle を検証し、受信 event をそのまま標準出力へ転送します。Cohere Chat v2 の token render は `render create --backend vllm --http-path /cohere/v2/chat/render --request-json '<Cohere chat v2 JSON>'` で利用できます（`--enable-scale-out` または `--tokens-only` が必要です）。

```powershell
Hermit.exe score create --backend vllm --request-json '{"model":"BAAI/bge-reranker-v2-m3","queries":"capital of France","documents":["Brasilia","Paris"]}'
Hermit.exe score create --backend vllm --http-path /v1/score --request-json '{"model":"BAAI/bge-reranker-v2-m3","queries":"capital of France","documents":["Brasilia","Paris"]}'
Hermit.exe generative-score create --backend vllm --request-json '{"model":"Qwen/Qwen3-0.6B","query":"Is this city the capital of France?","items":["Paris","London"],"label_token_ids":[9454,2753]}'
Hermit.exe render create --backend vllm --http-path /v1/chat/completions/render --request-json '{"model":"Qwen/Qwen3-32B","messages":[{"role":"user","content":"Describe this image."}],"max_tokens":32}'
Hermit.exe derender create --backend vllm --http-path /v1/chat/completions/derender --request-json '{"generate_response":{"outputs":[{"token_ids":[123,456]}],"output_mode":"tokens"},"prompt_tokens":12,"prompt_token_ids":[11,12],"chat_request":{"messages":[{"role":"user","content":"hello"}]}}'
Hermit.exe cohere-embed create --backend vllm --request-json '{"model":"Snowflake/snowflake-arctic-embed-m-v1.5","input_type":"query","texts":["hello","world"],"embedding_types":["float","binary"]}'
Hermit.exe cohere-chat create --backend vllm --request-json '{"model":"command-a","messages":[{"role":"user","content":[{"type":"text","text":"hello"}]}]}'
```

`generative-score create` は vLLM の CausalLM で各 item の後続 label token 確率を比べます。token ID は利用モデルの tokenizer で取得して `label_token_ids` に指定してください。応答の各得点と item 数を検証します。

`render create` は `--http-path` で completion、chat completion、Anthropic Messages、stateless Responses render を選び、生成前処理を token-in request にします。Messages render は `parse_context` を含む追加 fields を保持し、後続の derender で使えます。`derender create` は token 出力と元 request context を OpenAI 互換 response に戻します。multimodal payload を含む render response の追加 fields はそのまま保持します。vLLM の標準 server では `--enable-scale-out` が必要で、render と generation server は同じ model/tokenizer/template/preprocessing 設定を使ってください。現行 Rust frontend では Messages/Responses render と chat/completion derender が未実装 (501) です。derender は現在非 streaming 専用です。streaming は chunk ごとの `stream_state` を要するため、汎用 raw endpoint に渡すだけでは同等の処理になりません。

llama.cpp server の `server slots --backend llama-cpp` は `GET /slots` から slot ごとの処理状態を取得します。応答の `id` と `is_processing` を検証し、追加の runtime fields は保持して JSON 出力します。`--llama-cpp-fail-on-no-slot` を付けると空き slot がないときに upstream が HTTP 503 を返します。endpoint は通常有効で、server の `--no-slots` で無効化できます。`--api-key` があれば Bearer token を送信します。

`slot-cache save|restore|erase --backend llama-cpp` は server 側の `--slot-save-path` 内に slot prompt cache を保存・復元・消去します。`--llama-cpp-slot-id` で slot を選び、save/restore では `--llama-cpp-slot-cache-file` を指定します。router mode では `--model` で対象モデルを選択してください。モデルが同じ `--slot-save-path` を共有する場合は、重複しないファイル名を使用してください。

```powershell
Hermit.exe slot-cache save --backend llama-cpp --llama-cpp-slot-id 0 --llama-cpp-slot-cache-file "task-a.bin"
Hermit.exe slot-cache restore --backend llama-cpp --llama-cpp-slot-id 0 --llama-cpp-slot-cache-file "task-a.bin" --model "catalog/model"
Hermit.exe slot-cache erase --backend llama-cpp --llama-cpp-slot-id 0
```

llama.cpp の native `POST /completion` は `completion create --backend llama-cpp --request-json <json>` で呼び出します。上流の同一 handler alias `/completions` は `--http-path /completions` で選択できます。`/v1/completions` と異なり、文字列・token 列・複数 prompt・multimodal prompt と llama.cpp 固有の生成 options を受け取ります。JSON に `"stream":true` を含めると SSE を逐次出力します。server が multimodal をサポートするか、対応するモデル・起動設定かは環境により異なります。

```powershell
Hermit.exe completion create --backend llama-cpp --request-json '{"prompt":"Write a short greeting.","n_predict":64}'
Hermit.exe completion create --backend llama-cpp --request-json '{"prompt":"Write one line.","n_predict":32,"stream":true}' --llama-cpp-conversation-id "task-123"
```

`--llama-cpp-conversation-id` を付けた native streaming completion は、開始時に `X-Conversation-Id` を送信し、後から `stream-session resume` で `/v1/stream` に再接続できます。`--llama-cpp-stream-offset` は SSE 応答の byte offset です。保持済みデータの範囲外や期限切れ ID は server がエラーを返すことがあります。`stream-session lookup` は `conversation_ids` 配列を `--request-json` で指定して状態を照会し、`stream-session cancel` は指定 ID を停止・破棄します。

```powershell
Hermit.exe stream-session resume --backend llama-cpp --llama-cpp-conversation-id "task-123" --llama-cpp-stream-offset 128
Hermit.exe stream-session lookup --backend llama-cpp --request-json '{"conversation_ids":["task-123"]}'
Hermit.exe stream-session cancel --backend llama-cpp --llama-cpp-conversation-id "task-123"
```

llama.cpp の native `POST /infill` は `infill complete --backend llama-cpp --request-json <json>` で呼び出します。`input_prefix` と `input_suffix` の間にコードを補完し、任意で `prompt`、`input_extra`（ファイル名と追加コード文脈）、通常の generation options を指定できます。`stream:true` は SSE を逐次出力します。モデルが FIM prefix/suffix/middle token を持つ必要があり、対応しないモデルでは server が unsupported error を返します。router mode は body の `model` field で対象モデルを選択できます。

```powershell
Hermit.exe infill complete --backend llama-cpp --request-json '{"model":"code-model","input_prefix":"int add(int a, int b) { return ","input_suffix":"; }","n_predict":24}'
Hermit.exe infill complete --backend llama-cpp --request-json '{"input_prefix":"let value = ","input_suffix":";","stream":true}'
```

llama.cpp と Ollama の OpenAI-compatible speech synthesis は `speech create --backend llama-cpp|ollama --request-json <json>` で使えます。KoboldCpp の native/XTTS/OpenAI-compatible speech も `speech create --backend koboldcpp` で利用できます。これらの typed speech request では `--http-headers '{"X-Proxy-Token":"..."}'` で追加 header を指定できます。vLLM では `speech create`、`speech batch`、`audio generate` も同じ option を受け付けます。llama.cpp は既定の `POST /v1/audio/speech` に加え、`--http-path /audio/speech` で unversioned alias を選べます。`input` は必須です。Ollama では `model` または `--model` が必要で、入力は4096文字まで、`voice` は文字列、`speed` は `1` のみです。llama.cpp の `voice` は文字列または `{"id":"..."}` です。両 backend は `response_format` の `wav`（既定）/`pcm` と `stream_format:audio` を受け付けます。Ollama の `instructions` と `mp3`/`opus`/`aac`/`flac` は現行 server handler で拒否されます。WAV/PCM の binary response を `--output-file` に保存し、拡張子を省略した場合は `.wav` / `.pcm` を補います。stream_format を指定するとサーバー側で逐次生成しますが、Hermit は HTTP 応答完了後にファイルへ保存します。Ollama endpoint は 0.40.8 で追加され、音声は16-bit 24 kHz mono、speed は1固定です。

llama.cpp native `POST /tts` は `--http-path /tts` で選択できます。JSON の `input`/`prompt`、speaker reference、`lang`、raw prompt、sampling/generation fields、`wav`/`pcm`/`pcm16` を指定でき、PCM file upload を含む multipart request は `--request-body-file` と `--request-content-type` で渡します。audio response は `--output-file` に保存します。

llama.cpp の Vertex AI predict compatibility は `vertex-ai predict --backend llama-cpp --request-json <json>` で呼び出します。標準 route は `/predict`、port は 9931 です。`instances` array では各要素に `@requestFormat`（例 `chatCompletions`、`responses` または登録済み API path）を指定し、応答の `predictions` 数を検証します。直接の chat request は OpenAI chat response を返します。単一 instance の `stream:true` は SSE を逐次出力します。llama-server 側で `AIP_MODE=PREDICTION` が必要です。route は `AIP_PREDICT_ROUTE` で変更でき、Hermit では同じ path を `--http-path` に指定します。Vertex AI が設定する `AIP_HTTP_PORT` と一致する場合は `--backend-port` も指定してください。

KoboldCpp native `POST /api/extra/tts` は `speech create --backend koboldcpp --request-json <json>` から利用できます。JSON には必須の `input` と任意の `voice`、`speaker_wav`、`speaker_json`、`instructions`、`language`、`seed`、`reference_text` を指定できます。既定は WAV、`response_format:mp3` または `use_mp3:true` で MP3 を選び、バイナリ応答を `--output-file` に保存します（拡張子省略時は形式に応じて補完）。既定 port は 5001 です。

OpenAI 互換 `POST /v1/audio/speech` は `speech create --backend koboldcpp --http-path /v1/audio/speech --request-json <json>` で選び、`/audio/speech` alias も指定できます。`input` を含む JSON body、Bearer password、WAV/MP3 binary response を扱います。`voice` や対応する KoboldCpp の音声 field はそのまま送信できます。

XTTS 互換 `POST /tts_to_audio` も `speech create --backend koboldcpp --http-path /tts_to_audio --request-json <json>` から利用できます。JSON は必須の `text` と任意の `speaker_wav`、`language` を含み、`response_format:mp3` で MP3 を指定します。既定は WAV です。応答をバイナリ音声として検証し、`--output-file` へ保存します。XTTS route は KoboldCpp の password を要求せず、`--api-key` を拒否します。reverse proxy 認証には `--http-headers` を使います。

利用可能な KoboldCpp TTS voice は `speech speakers --backend koboldcpp` で取得できます。既定では `GET /api/extra/speakers_list` の JSON string array を返します。`--http-path /v1/audio/voices` または `/audio/voices` で OpenAI 互換 route、`--http-path /speakers_list` または `/speakers` で XTTS 互換 route を選べます。OpenAI 互換応答は `{"status":"ok","voices":[...]}`、XTTS `/speakers` は speaker object の JSON array です。各 endpoint は公開され、API password は不要なため `--api-key` を拒否します。reverse proxy 認証には `--http-headers` を使えます。

vLLM-Omni の音声 voice は `voices list|upload|delete --backend vllm` で管理できます。upload には `--input-audio`、`--voice-name`、`--consent-record-id` が必要で、任意で `--voice-reference-text` と `--voice-description` を指定できます。voice 名の衝突や誤削除を避けるため registry を事前確認し、既存の upload を上書きするには `--replace-voice` が必要です。対応音声は最大10 MiBです。認証が必要なサーバーでは `--api-key` を指定します。

KoboldCpp の music API は `music prepare|generate|transcribe --backend koboldcpp` で利用できます。prepare は caption / lyrics / duration と generation options を JSON で渡し、生成プランを標準出力へ返します。そのプランは `music generate` の `--request-body-file` から読み込めます。inline JSON を使う場合は `--request-json` に指定します。生成された WAV（既定）または `response_format:mp3` / `use_mp3:true` の MP3 は `--output-file` に保存します。`music transcribe` は `--input-audio` で multipart upload、または `--request-json` の `audio_data` に base64/data URL 音声を渡し、`text` と `abc` を含む JSON を出力します。両方の入力方式は同時に指定できません。reverse proxy の追加 header は `--http-headers` に指定できます。KoboldCpp MCP と Ollama blob の typed operation でも同 option を使えます。いずれも既定 port は 5001 です。

```text
Hermit.exe music prepare --backend koboldcpp --request-json '{"caption":"A calm piano piece","duration":30}' > plan.json
Hermit.exe music generate --backend koboldcpp --request-body-file plan.json --output-file music
Hermit.exe music transcribe --backend koboldcpp --input-audio music.wav
Hermit.exe music transcribe --backend koboldcpp --request-json '{"audio_data":"<base64-or-data-url>","langcode":"en"}'
```

```powershell
Hermit.exe speech create --backend ollama --request-json '{"model":"tts-model","input":"Hello there.","voice":"af_heart"}' --output-file greeting
Hermit.exe speech create --backend llama-cpp --request-json '{"model":"tts-model","input":"Hello there.","voice":"female"}' --output-file greeting
Hermit.exe speech create --backend llama-cpp --request-json '{"input":"Hello","response_format":"pcm","stream_format":"audio"}' --output-file greeting.pcm
Hermit.exe speech create --backend llama-cpp --http-path /tts --request-json '{"prompt":"Hello","response_format":"pcm16","seed":42}' --output-file greeting.pcm
Hermit.exe speech create --backend llama-cpp --http-path /audio/speech --request-json '{"input":"Hello"}' --output-file greeting.wav
Hermit.exe speech create --backend koboldcpp --request-json '{"input":"Hello","voice":"kobo","response_format":"mp3"}' --output-file greeting
Hermit.exe speech create --backend koboldcpp --http-path /v1/audio/speech --request-json '{"input":"Hello","voice":"alloy"}' --output-file openai-greeting.wav
Hermit.exe speech create --backend koboldcpp --http-path /tts_to_audio --request-json '{"text":"Hello","speaker_wav":"kobo","language":"en"}' --output-file xtts-greeting.wav
```

llama.cpp の OpenAI-compatible `POST /v1/audio/transcriptions` は `speech transcribe --backend llama-cpp` で実行できます。音声ファイル単体ではなく、`file` と任意の `model` / `language` / `prompt` / `response_format` field を含む multipart body 全体を `--request-body-file` に指定してください。`--request-content-type` には同じ body の boundary を含めます。標準 route に加えて `--http-path /audio/transcriptions` で route alias を選べます。JSON 応答は `text` field を検証し、他の応答形式は内容をそのまま標準出力へ出します。

KoboldCpp の native `POST /api/extra/transcribe` は `speech transcribe --backend koboldcpp` で利用できます。音声を `--input-audio <wav|mp3|flac>` で multipart upload するか、native route で `--request-json` の `audio_data` に base64/data URL を指定します。JSON mode は任意の `language`、`langcode`、`prompt` string と `suppress_non_speech` boolean を受け付けます。`--http-path /v1/audio/transcriptions` または `/audio/transcriptions` で OpenAI 互換 route/alias を選ぶ場合は `--input-audio` が必要です。音声入力方式は同時に指定できません。応答は JSON の string `text` field と optional word timestamps を検証します。password を設定したサーバーでは Bearer 認証を送ります。既定 port は 5001 です。

```powershell
Hermit.exe speech transcribe --backend llama-cpp --request-body-file transcription-form.bin --request-content-type 'multipart/form-data; boundary=HermitBoundary'
Hermit.exe speech transcribe --backend koboldcpp --request-json '{"audio_data":"<base64-or-data-url>","language":"ja"}'
```

同じ Realtime transcription API は `speech realtime-transcribe` で PCM16 mono 音声ファイルから利用できます。`--input-audio` に little-endian PCM raw bytes、`--llama-cpp-realtime-sample-rate` に 8000〜192000 Hz を指定します。Hermit は session の作成・format 設定を確認してから約100 ms単位で音声を送り、受信した transcript delta を標準出力へ逐次表示します。入力音声は WAV header なしの PCM16 mono で、サンプルレートは指定値と一致させてください。接続先で選択済みの音声対応モデルを使い、この command は `--model` を受け付けません。

```powershell
Hermit.exe speech realtime-transcribe --backend llama-cpp --input-audio speech.pcm --llama-cpp-realtime-sample-rate 16000
```

vLLM の Realtime transcription は `speech realtime-transcribe --backend vllm` で利用できます。`--model` に Realtime 対応 ASR model、`--input-audio` に WAV header を含まない little-endian PCM16 mono 16 kHz 音声を指定します。Hermit は WebSocket `/v1/realtime` へ接続し、`session.created` 後に model を設定し、音声を chunk 単位で送り、受信した `transcription.delta` を標準出力へ逐次表示します。`--llama-cpp-realtime-sample-rate` は省略でき、指定する場合は `16000` 固定です。利用には `vllm[audio]` と Realtime 対応 model が必要です。

```powershell
Hermit.exe speech realtime-transcribe --backend vllm --model mistralai/Voxtral-Mini-4B-Realtime-2602 --input-audio speech-16khz.pcm --api-key "api-token"
```

reasoning control を有効にして開始した llama.cpp の chat completion は、SSE 応答の `id` を指定して `reasoning_end` を送ると reasoning block を終了できます。completion がすでに終了した場合も server は成功または理由を含む JSON を返すため、その結果を標準出力へ出します。

```powershell
Hermit.exe chat-control reasoning-end --backend llama-cpp --request-json '{"id":"chatcmpl-123","action":"reasoning_end"}'
```

`apply-template create --backend llama-cpp --request-json <json>` は chat の `messages` を読み込まれたモデルの chat template で単一の prompt 文字列へ変換します。推論は実行しないため、生成前に prompt を確認・加工してから native `/completion` へ渡せます。router mode では request JSON の `model` で対象モデルを選べます。

```powershell
Hermit.exe apply-template create --backend llama-cpp --request-json '{"model":"catalog/model","messages":[{"role":"user","content":"Hello"}]}'
```

llama.cpp server の `loras list --backend llama-cpp` は読み込み済み LoRA adapter と ID、path、global scale を取得します。router mode では `--model` で対象モデルを指定してください。`loras set` は ID ごとの global scale を更新し、scale `0` またはリストからの除外で adapter を無効化できます。追加の proxy header は `list` と `set` の両方で `--http-headers` に指定できます。`set` は single-model server で使用してください。router の共通 POST proxy は JSON body の `model` で転送先を選ぶ一方、LoRA endpoint は配列 body を要求するため、router 経由では契約が両立しません。server 起動時に adapters を `--lora` で読み込んでください。生成 request に `lora` field がある場合は、その request 内の設定が global scale より優先されます。

```powershell
Hermit.exe loras list --backend llama-cpp
Hermit.exe loras list --backend llama-cpp --model "catalog/model"
Hermit.exe loras set --backend llama-cpp --request-json '[{"id":0,"scale":0.35},{"id":1,"scale":0}]'
```

llama.cpp の Prometheus metrics は `server metrics --backend llama-cpp` で標準出力へ取得できます。server 起動時に `--metrics` が必要です。router mode ではモデル ID を `--model` で指定してください。single-model server では `--model` は省略できます。

llama.cpp server の実行特性は `server properties --backend llama-cpp` で確認できます。生成時の既定値、slot 数、対応 modality、sleep 状態などを含む `/props` JSON を検証して出力し、追加 metadata も保持します。router mode では `--model` を指定してください。GET は通常 read-only で、`--props` の起動設定は変更操作を有効化するときにだけ必要です。応答には model path や chat template も含まれることがあるため、共有ログへ出力する前に内容を確認してください。

```powershell
Hermit.exe server metrics --backend llama-cpp
Hermit.exe server metrics --backend llama-cpp --model "catalog/model"
Hermit.exe server properties --backend llama-cpp --model "catalog/model"
```

llama.cpp server の任意 tools と MCP を有効にした構成では、`backend-api` を使って tool 一覧・呼び出しと background task を扱えます。task は `exec_shell_command` の `background` request または `/tools/tasks` で開始し、events SSE で進捗を購読し、output route から offset 指定で取得、DELETE route で停止できます。これらは Llama Chat 内部向けの条件付き API で、上流が将来変更・削除する可能性があります。Hermit は request/response を汎用 transport で転送します。

```powershell
Hermit.exe backend-api request --backend llama-cpp --http-method GET --http-path /tools
Hermit.exe backend-api request --backend llama-cpp --http-method POST --http-path /tools/tasks --request-json '{"conv_id":"chat-1","from_exec_id":3}'
Hermit.exe backend-api stream --backend llama-cpp --http-method GET --http-path '/tools/tasks/events?conv_ids=chat-1'
Hermit.exe backend-api request --backend llama-cpp --http-method GET --http-path '/tools/tasks/output?conv_id=chat-1&id=3&from=0'
Hermit.exe backend-api request --backend llama-cpp --http-method DELETE --http-path '/tools/tasks?conv_id=chat-1&id=3'
```

vLLM の `loras list` は `/v1/models` の一覧を返し、ロード済み adapter を確認できます。`loras load` と `loras unload` は `/v1/load_lora_adapter` と `/v1/unload_lora_adapter`、`loras sagemaker-load` と `loras sagemaker-unload` は SageMaker 互換の `/adapters` route を使います。alias 用 JSON は既存の `lora_name` / `lora_path` field を指定し、Hermit が `name` / `src` へ変換します。追加の proxy header は各 LoRA 操作で `--http-headers` に指定できます。サーバー側で `--enable-lora` と `VLLM_ALLOW_RUNTIME_LORA_UPDATING=True` が必要です。動的ロードは信頼された環境に限定してください。`/adapters` は vLLM の API key 保護対象外なので、API key だけでは保護されません。外部の認証・アクセス制御を併用してください。

`server weight-checker --backend vllm --vllm-server-weight-checker-options <json>` は `checksum`、`reset`、`compare` を実行します。checksum の結果を保存し、weight transfer 後に `compare` へ `baseline` を渡すと rank ごとの weight 一致を確認できます。`reset` はモデルの全 weight をゼロにする破壊的な操作です。実行前に generation を pause し、完了後に確実に weight を復元してください。`/weight_checker` は開発 mode のみで、vLLM `--api-key` の保護対象外です。API key 以外のアクセス制御を併用し、レイテンシーに敏感なサーバーでは checksum を実行しないでください。

```powershell
Hermit.exe server weight-checker --backend vllm --vllm-server-weight-checker-options '{"action":"checksum"}'
Hermit.exe server weight-checker --backend vllm --vllm-server-weight-checker-options '{"action":"compare","baseline":{"dp0:pp0:pcp0:tp0:layer.weight":"0000000000000000000000000000000000000000000000000000000000000000"}}'
```

Text Generation Web UI、llama.cpp、Ollama、vLLM の `health check` と vLLM の `health ready` は、reverse proxy 等の追加 header を `--http-headers` で指定できます。`health check --backend vllm` は liveness (`GET /health`)、`health ready --backend vllm` は generation readiness (`GET /health_generate`) を確認します。reverse proxy 等の追加 header は `--http-headers` で指定できます。readiness の待ち時間は `--vllm-server-health-timeout-seconds <seconds>` で指定でき、0より大きい有限値を受け付けます。省略時は vLLM の20 s既定値を使います。readiness は GPU probe を実行する場合があり、失敗時は HTTP 503 を返します。これらは vLLM の API key が保護しない route です。Hermit は 2xx を成功、非 2xx を失敗として扱います。readiness の詳細な JSON body が必要な場合は `backend-api request` で route を直接呼び出してください。

vLLM の expert-parallel fault recovery は `server fault-tolerance-apply --backend vllm --request-json '{"instruction":"retry","request_id":"round-001"}'` で各 participating engine に同一の新しい request ID を送って開始し、`server fault-tolerance-status --backend vllm` を各 engine で polling します。status が全 engine `healthy` になるまで traffic を戻さないでください。両操作は `--enable-fault-tolerance`、`--enable-expert-parallel`、`--all2all-backend nixl_ep|deepep_low_latency` が必要です。`scale_down` は `params.removed_dp_ranks` を指定し、`--enable-eplb`、十分な redundant expert slots と checkpoint access も必要です。`params.abort` は boolean です。 `server version --backend vllm` は実行中 server の `/version` JSON を検証して返し、`server load --backend vllm` は `/load` から現在の `server_load` を取得します。`server metrics --backend vllm` は Prometheus 形式の `/metrics` を取得します。`server kv-event-sources --backend vllm` は `/kv_event_sources` から DP rank ごとの KV event publisher 設定を返します。engine core のない render-only server では空 object です。この route は内部 endpoint/topic を含む可能性があり、vLLM `--api-key` の保護対象外なので、外部 access control で制限してください。`server tokenizer-info --backend vllm` は `/tokenizer_info` の tokenizer configuration JSON を返します。後者の route は server 起動時に `--enable-tokenizer-info-endpoint` が必要で、chat template や tokenizer 設定を含む機微情報を公開する可能性があります。`server info --backend vllm` は `/server_info?config_format=json` から vLLM 設定と実行環境情報を取得します。この route は `VLLM_SERVER_DEV_MODE=1` の場合だけ利用でき、設定や environment value に秘密情報が含まれる可能性があるため、共有ログへ出力する前に内容を確認してください。`server pause|resume|is-paused|weight-info|world-size|is-sleeping|sleep|wake-up|release-kv-cache|reset-prefix-cache|reset-mm-cache|reset-encoder-cache|start-profile|stop-profile|init-weight-transfer|start-weight-update|start-draft-weight-update|update-weights|finish-weight-update|set-weight-version|shutdown-weight-transfer|abort-requests --backend vllm` は開発モードの control/introspection API を呼び出します。`is-sleeping` は `/is_sleeping` から engine の sleep 状態を取得し、server 起動時に `--enable-sleep-mode` が必要です。`weight-info` は `/weight_info` から最新の確定済み weight version の JSON object を取得し、`world-size` は `/get_world_size?include_dp=true` から data parallelism を含む worker 数を取得します。`--vllm-server-world-size-include-data-parallelism false` を指定すると `include_dp=false` で data parallelism を除いた値を取得します。これらの route は `--api-key` が保護するパス prefix の外にあり、API key だけではアクセス制御されません。`pause` の既定 mode は upstream と同じ `abort` で、実行中 request を中断します。`--vllm-server-pause-mode wait` は実行中 request の完了を待ち、`keep` は pause 中も request を queue し resume 後に継続します。`server sleep` は `POST /sleep?level=1&mode=abort&reset_connector=true` を呼び、`--vllm-server-sleep-level` (0〜2) と `--vllm-server-sleep-mode` (abort/wait/keep) で sleep 動作を指定します。level 1 は weights を CPU へ退避し KV cache を破棄します。`server wake-up` は既定ですべての memory tag を復帰し、`--vllm-server-wake-up-tags` で weights、kv_cache、scheduling の一部だけを復帰できます。`server release-kv-cache` は level 0 sleep 完了後に KV cache の物理 memory を解放します。`server reset-prefix-cache` は `POST /reset_prefix_cache` で prefix cache を reset し、`--vllm-server-reset-running-requests` で running request の preempt、`--vllm-server-reset-external-cache` で external connector cache の reset を指定します。blocks が保持されている間は `success:false` を返すことがあります。`server reset-mm-cache` と `server reset-encoder-cache` はそれぞれ `/reset_mm_cache` と `/reset_encoder_cache` を POST し、multimodal processor cache と encoder output cache を無効化します。encoder cache は weight 更新後の stale embedding 再利用を防ぐ用途です。両 route は `VLLM_SERVER_DEV_MODE=1` 専用で、API key の保護対象外です。`server checkpoint-prepare|checkpoint-status|checkpoint-restore --backend vllm` は process checkpoint lifecycle の POST/GET routes を呼び出します。prepare の drain mode は `--vllm-server-checkpoint-mode` (`wait`、`abort`、`keep`) で指定し、status は準備中503・prepared 200・failure 500 の state JSON を返します。server 起動時に `--enable-sleep-mode` が必要で、prepare 後は restore まで新規推論が retryable error になります。 `server ping --backend vllm` は SageMaker health check を GET し、`--http-method POST` で POST に切り替えられます。`server invocations --backend vllm --request-json <json>` は JSON inference request を `/invocations` へ POST し、model task に応じた vLLM response をそのまま返します。 SageMaker session/custom attributes や adapter routing 用の header は `--http-headers` で渡せます。`server scale-elastic-ep --backend vllm --vllm-server-elastic-ep-options <json>` で正の `new_data_parallel_size` と任意の正の `drain_timeout` (既定120 s) を渡し、`server is-scaling-elastic-ep --backend vllm` で進捗 metadata を取得できます。SageMaker および Elastic EP routes は `--api-key` で保護されないため、外部の認証と route 制限が必要です。scale は vLLM の Elastic EP/EPLB 構成が有効なモデルで利用してください。`server start-profile` / `stop-profile` は vLLM profiler を開始・停止します。開始時の任意の `profiler_kwargs` などは `--vllm-server-profile-options` に JSON object で渡します。これらは server 起動時に profiler が有効な場合だけ利用できます。`server init-weight-transfer`、`start-weight-update`、`start-draft-weight-update`、`update-weights`、`finish-weight-update`、`set-weight-version`、`shutdown-weight-transfer` は vLLM の weight-transfer HTTP lifecycle を呼びます。`start-draft-weight-update` はserver に configured speculative draft model がある場合、次の `update-weights` をその draft model に向けます。init/update の `init_info` / `update_info`、finish の任意 `weight_version` と `set-weight-version` の必須 `new_version` は `--vllm-server-weight-transfer-options` に API body 形式の JSON object で指定します。version label は generation を pause した状態で更新してください。weight tensor 自体は HTTP JSON body ではなく、設定された NCCL/IPC 等の transport と trainer の並行処理で転送するため、これらの操作単独では重みを送信しません。`update-weights` の途中で失敗した場合、server は更新途中の状態になり得ます。すべて `VLLM_SERVER_DEV_MODE=1` が必要で、信頼できる trainer/server 間だけで使ってください。`server abort-requests` は既定で `{}` を送り全 in-flight request を中断し、`--vllm-server-abort-request-ids` を指定すると対象を限定します。この control route は開発モード専用で、API key の path prefix 保護外です。これらの sleep/control routes は `VLLM_SERVER_DEV_MODE=1` と `--enable-sleep-mode` が必要で、共有環境へ公開しないでください。metrics は upstream が公開する観測データをそのまま標準出力へ出すため、Prometheus scrape や保存へパイプできます。vLLM Rust frontend では tokenizer-info endpoint が未実装の場合があり、その HTTP error はそのまま失敗として報告します。

vLLM-Omni の stage memory 制御は `server omni-sleep --backend vllm --request-json '{"stage_ids":[0],"level":1}'` と `server omni-wake-up --backend vllm --request-json '{"stage_ids":[0]}'` で実行します。`/v1/omni/sleep` と `/v1/omni/wakeup` の各 stage acknowledgement を検証します。対象 stage で sleep mode が有効な必要があり、vLLM core の `server sleep` / `server wake-up` とは異なる操作です。vLLM `server` の HTTP API actions は追加 HTTP header を `--http-headers` で指定できます。process `start|stop` では利用できません。

vLLM-Omni の experimental 独立 stage 実行は `server run --backend vllm --request-json '{"stage_input":{"prompt_token_ids":[1,2]},"replica_id":1}'` で `POST /v1/run` を呼び出します。`stage_input` object と任意の非負 `replica_id` を検証し、JSON body と応答 body を加工せず返すため、前 stage の応答を次の呼出しに渡せます。追加 HTTP header は `--http-headers` で渡せます。server で `VLLM_OMNI_ENABLE_RUN_ENDPOINT=1` が必要です。stage 0 の入力構築と最終 `output` の decode は呼出し側で行い、下流 stage の入力変更で crash する可能性があるため信頼できる caller のみを許可してください。長時間推論では `--network-request-timeout` を適切に設定してください。

```powershell
Hermit.exe health check --backend vllm
Hermit.exe health ready --backend vllm
```

```powershell
Hermit.exe loras list --backend vllm --api-key "api-token"
Hermit.exe loras load --backend vllm --model-action-json '{"lora_name":"sql-adapter","lora_path":"/models/sql-adapter"}' --api-key "api-token"
Hermit.exe loras unload --backend vllm --model-action-json '{"lora_name":"sql-adapter"}' --api-key "api-token"
Hermit.exe loras sagemaker-load --backend vllm --model-action-json '{"lora_name":"sql-adapter","lora_path":"/models/sql-adapter"}'
Hermit.exe loras sagemaker-unload --backend vllm --model-action-json '{"lora_name":"sql-adapter"}'
```

Text Generation Web UI の moderations endpoint は `moderations create` で使えます。`input` に文字列または文字列配列を指定してください。

```powershell
Hermit.exe moderations create --backend text-generation-webui --request-json '{"input":"Example text to classify"}'
```

Text Generation Web UI の画像生成は `images generate` で利用できます。endpoint は `/v1/images/generations` 固定で、`--http-path` による変更はできません。`prompt` は必須です。API の任意パラメーターは JSON のまま渡せます。応答の `created` と `data`、各画像の `b64_json` または `url` を検証して JSON を標準出力へ出します。この operation は画像ファイルを直接保存しないため、`--output-file` は受け付けません。

```powershell
Hermit.exe images generate --backend text-generation-webui --request-json '{"prompt":"A blue square","size":"512x512","steps":20,"response_format":"b64_json"}'
```

KoboldCpp の OpenAI-compatible `POST /v1/images/generations` は同じ `images generate` command で利用できます。`prompt` は必須で、`response_format` は `b64_json` のみです。KoboldCpp は `n` の値によらず画像を1枚返すため、Hermit は base64 PNG を検証して `--output-file` へ保存します。拡張子を省略した場合は `.png` を補完します。認証 password はこの endpoint では使われませんが、reverse proxy 等で必要な追加 HTTP header は `--http-headers` で渡せます。既定 port は 5001 です。

A1111 互換の `POST /sdapi/v1/txt2img` は `images generate --backend koboldcpp --http-path /sdapi/v1/txt2img` から利用できます。任意の A1111/KoboldCpp JSON fields を `--request-json` で送り、1枚の PNG を検証して保存します。animated/video output は全 response を保持する `backend-api request` を使ってください。

```powershell
Hermit.exe images generate --backend koboldcpp --request-json '{"prompt":"A blue square","size":"512x512","n":1}' --output-file image
```

KoboldCpp の A1111 互換 `GET /sdapi/v1/options` は `images options --backend koboldcpp` で取得できます。応答は拡張 field を含む JSON object として出力します。reverse proxy 用の追加 header は `--http-headers` で指定できます。

```powershell
Hermit.exe images options --backend koboldcpp --http-headers '{"X-Proxy-Token":"secret"}'
```

KoboldCpp は latent upscale mode を提供しないため、公式 route `GET /sdapi/v1/latent-upscale-modes` は常に空 array を返します。Hermit からは `images latent-upscale-modes --backend koboldcpp` で route を呼び出し、空応答を確認できます。

```powershell
Hermit.exe images latent-upscale-modes --backend koboldcpp
```

A1111 互換の `POST /sdapi/v1/img2img` は `images edit --backend koboldcpp --http-path /sdapi/v1/img2img` で選べます。`--input-image` と任意の `--input-images` / `--input-mask` は JSON の base64 `init_images` / `mask` に変換され、他の A1111/KoboldCpp fields はそのまま転送されます。

Text Generation Web UI の API 稼働状態は `health check` で確認できます。API key を指定した場合は Bearer token で送信します。

```powershell
Hermit.exe health check --backend text-generation-webui
Hermit.exe health check --backend llama-cpp
Hermit.exe health check --backend ollama
```

llama.cpp server の `health check --backend llama-cpp` は public な `GET /health` を呼び出します。`--http-path /v1/health` で同じ handler の versioned alias を選択できます。モデル準備中は HTTP 503 を失敗として扱い、準備完了時は `status: ok` の JSON を出力します。この route には API key を送りません。

Ollama の `health check --backend ollama` は `GET /` を呼び出し、HTTP 成功と本文 `Ollama is running` を確認します。`--http-method HEAD` を指定すると同じ route を本文なしで確認できます。この command は GET または HEAD のみ受け付けます。reverse proxy の追加 header は `--http-headers` で指定できます。既定 port は `11434` です。

Text Generation Web UI の生成を停止する API は `generation stop`、次 token の logits 取得は `logits get`、chat request の整形済み prompt 取得は `chat-prompt create` で呼び出せます。後者2つは公式 request JSON を `--request-json` に指定します。

Text Generation Web UI では `--text-generation-webui-response-count` と `--text-generation-webui-prompt-lookup-token-count` で生成数と参照 token 数を指定します。upstream completions API の `best_of` は未使用のため typed option として公開しません。`echo`、`logprobs`、response count、`suffix`、`stream` は completions mode 専用で、`negative-prompt` は chat-completions mode 専用です。選択した mode で使われない option は CLI/INI の両方で拒否します。`--text-generation-webui-stream` を指定すると completions の SSE を検証し、`choices[0].text` を結合して生成結果として出力します。streaming 時は API が `n` をサポートしないため response-count を指定できません。

```powershell
Hermit.exe generation stop --backend text-generation-webui
Hermit.exe logits get --backend text-generation-webui --request-json '{"prompt":"Hello","top_logits":10}'
Hermit.exe chat-prompt create --backend text-generation-webui --request-json '{"messages":[{"role":"user","content":"Hello"}]}'
```

現在ロードされている Text Generation Web UI モデルと LoRA 名は `models info` で取得できます。

```powershell
Hermit.exe models info --backend text-generation-webui
```

Text Generation Web UI のモデルを admin API からロード・アンロードできます。load は `model_name` が必要です。`--text-generation-webui-admin-key` を優先し、未指定なら `--api-key` を送ります。

```powershell
Hermit.exe models load --backend text-generation-webui --model-action-json '{"model_name":"ExampleModel","args":{"n_gpu_layers":8}}' --text-generation-webui-admin-key "admin-token"
Hermit.exe models unload --backend text-generation-webui --text-generation-webui-admin-key "admin-token"
```

Text Generation Web UI の LoRA も admin API から一覧取得、ロード、アンロードできます。load は `lora_names` 配列を指定します。

```powershell
Hermit.exe loras list --backend text-generation-webui --text-generation-webui-admin-key "admin-token"
Hermit.exe loras load --backend text-generation-webui --model-action-json '{"lora_names":["style-a"]}' --text-generation-webui-admin-key "admin-token"
Hermit.exe loras unload --backend text-generation-webui --text-generation-webui-admin-key "admin-token"
```

未対応の HTTP API route は `backend-api request` で呼び出せます。例えば LM Studio Responses API は次のように実行します。

```powershell
Hermit.exe backend-api request --backend lm-studio --http-method POST --http-path /v1/responses --request-json '{"model":"openai/gpt-oss-20b","input":"Hello"}'
Hermit.exe backend-api stream --backend text-generation-webui --http-method POST --http-path /v1/chat/completions --request-json '{"model":"loaded-model","messages":[{"role":"user","content":"Hello"}],"stream":true}' --api-key "api-token"
Hermit.exe backend-api stream --backend vllm --http-method POST --http-path /v1/chat/completions --request-json '{"model":"Qwen/Qwen3-8B","messages":[{"role":"user","content":"Hello"}],"stream":true,"stream_options":{"include_usage":true,"continuous_usage_stats":true}}' --api-key "api-token"
Hermit.exe backend-api request --backend ollama --http-method GET --http-path "/debug/pprof/goroutine?debug=1"
Hermit.exe backend-api handshake --backend koboldcpp --http-path /ws
Hermit.exe backend-api websocket --backend vllm --http-path /v1/realtime --websocket-send '{"type":"session.update","model":"asr-model"}' '{"type":"input_audio_buffer.append","audio":"<base64-pcm16-16khz-mono>"}' '{"type":"input_audio_buffer.commit","final":true}' --websocket-send-binary-file frame.bin --websocket-receive-count 4
```

Stable Diffusion WebUI の `stable-diffusion-api` typed HTTP/WebSocket operations はすべて `--http-headers` で追加 header を受け付けます。

Ollama server は Go runtime の pprof も HTTP server に登録します。利用可能な profile 一覧や goroutine stack は `GET /debug/pprof/` と `/debug/pprof/goroutine?debug=1` から取得でき、profile/trace は binary response として標準出力へ出ます。

`--request-body-file` で raw/multipart body、`--request-content-type` で Content-Type、`--http-headers` で追加 header を指定できます。`request` は応答全体を出力し、`stream` は SSE 等の response chunk を受信順に出力します。Text Generation Web UI、KoboldCpp、vLLM、Ollama、LM Studio、llama.cpp の OpenAI-compatible `/v1/completions` と `/v1/chat/completions` は JSON POST の `stream:true` を確認し、choice/usage SSE schema と `[DONE]` 終端を検証します。Chat Completions では `tool_calls` と legacy `function_call` の delta index、function 名、部分 arguments の型も検証し、分割された引数を含めて元 bytes をそのまま出力します。tool 実行と会話履歴への反映は caller が行います。KoboldCpp が stream 内で `finish_reason: "error"` または error object を返した場合は、その chunk を出力してから command を失敗終了します。`stream_options.include_usage` を指定した場合は終端前の usage-only frame を必須にします。`continuous_usage_stats` は vLLM でのみ各 chunk の usage を検証します。Text Generation Web UI、LM Studio、Ollama では未対応 field として拒否し、KoboldCpp と llama.cpp では caller extension として転送しますが各 chunk の usage は保証しません。usage boolean の `null` は `false` と同様に扱います。元の event bytes はそのまま出力します。他の streamed events は raw のまま転送し、生成テキストや会話履歴へ変換しません。`handshake` は WebSocket Upgrade のみを確認し、normal close を送って終了します。`websocket` は JSON object の text frame を複数送信し、`--websocket-send-binary-file` で raw binary frame を追加送信します。binary file frame は text frame の後に指定順で送信します。`--websocket-receive-count` で指定した数の frame を順に出力します。受信 binary frame は `{"type":"binary","data":"<base64>"}` として出力します。Realtime の音声は 16 kHz mono PCM16 を Base64 化し、`session.update`、`input_audio_buffer.append`、`input_audio_buffer.commit` を送ります。PCM 音声の取得・再標本化・エンコードは外部で行ってください。operation inventory は [バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md) を参照してください。

Text Generation Web UI の音声 transcription は multipart body に `file` field と音声ファイルを含め、必要なら `language` と Whisper `model` fields を加えます。画像生成には `/v1/images/generations` へ prompt や size 等の JSON body を送ります。

Text Generation Web UI の transcription は `speech transcribe --backend text-generation-webui` で実行できます。音声ファイルを指定すると Hermit が multipart `file` を作り、`--model` を省略した場合は Whisper `model` に `tiny` を指定します。`--request-json` は optional form fields（例: `language`）を JSON object で渡します。route は `/v1/audio/transcriptions` 固定で `--http-path` は指定できません。応答は `{ "text": "..." }` JSON として検証します。

typed な `speech transcribe`（Text Generation Web UI、KoboldCpp、llama.cpp、vLLM、Ollama）と `speech translate`（vLLM、Ollama）は、reverse proxy 等の追加 HTTP header を `--http-headers '{"X-Proxy-Token":"token"}'` で指定できます。

```powershell
Hermit.exe backend-api request --backend text-generation-webui --http-method POST --http-path /v1/audio/transcriptions --request-body-file transcription-form.bin --request-content-type 'multipart/form-data; boundary=hermit-boundary' --api-key "api-token"
Hermit.exe speech transcribe --backend text-generation-webui --input-audio speech.wav --request-json '{"language":"ja"}' --api-key "api-token"
Hermit.exe backend-api request --backend text-generation-webui --http-method POST --http-path /v1/images/generations --request-content-type application/json --request-json '{"prompt":"blue square","size":"512x512","steps":4}' --api-key "api-token"
```

vLLM の音声 transcription と translation は `speech transcribe|translate --backend vllm` から実行できます。`--input-audio` で音声ファイル、`--model` で server にロードされた model を指定します。`--request-json` は `language`、`prompt`、`response_format`、`temperature`、`to_language` などの追加 form fields を JSON object で渡します。`file` と `model` は Hermit が multipart に追加します。`timestamp_granularities` 配列は multipart field を複数生成します。JSON 応答は `text` と optional な `language`、`task`、`duration` を検証し、verbose JSON の segment/word 情報を保持します。text response もそのまま出力します。文字起こしで `stream:true` を指定すると、通常の `json` response format は `transcription.chunk` の SSE choice/delta/usage、`[DONE]` を検証しながら受信 bytes を逐次出力します。`response_format:diarized_json` では segment delta、speaker metadata、final event、`[DONE]` を検証します。翻訳も `stream:true` で Chat Completions 形式の SSE chunks と `[DONE]` を検証しながら逐次出力でき、`stream_include_usage` と `stream_continuous_usage_stats` を multipart form fields で指定できます。音声形式、翻訳先言語、sampling option の対応は model により異なり、vLLM audio extra が必要です。

Ollama の OpenAI-compatible 音声 transcription と translation は `speech transcribe|translate --backend ollama` で実行します。音声ファイルと `--model` を指定すると multipart `file` / `model` を作り、`--request-json` の `language`、`prompt`、`response_format`、`temperature` などを追加します。translation は `to_language` を指定できます。`json` / `verbose_json` 応答では `text` と任意の segment/word metadata を検証し、`text` 応答はそのまま出力します。`timestamp_granularities` と `srt` / `vtt` response format は Ollama で未対応のため型付き操作で拒否します。transcription と translation の両方で `stream:true` を指定すると、SSE の `transcript.text.delta` と `transcript.text.done` を検証しながら受信 chunk を逐次標準出力へ流します。translation endpoint は Ollama v0.40.12 以降です。

```powershell
Hermit.exe speech transcribe --backend ollama --input-audio speech.wav --model gemma3n --request-json '{"language":"ja","response_format":"verbose_json"}'
Hermit.exe speech transcribe --backend ollama --input-audio speech.wav --model gemma3n --request-json '{"stream":true}'
Hermit.exe speech translate --backend ollama --input-audio speech.wav --model gemma3n --request-json '{"to_language":"ja"}'
```

```powershell
Hermit.exe speech transcribe --backend vllm --input-audio speech.wav --model openai/whisper-large-v3-turbo --request-json '{"language":"ja","response_format":"verbose_json"}' --api-key "api-token"
Hermit.exe speech transcribe --backend vllm --input-audio speech.wav --model openai/whisper-large-v3-turbo --request-json '{"stream":true}' --api-key "api-token"
Hermit.exe speech transcribe --backend vllm --input-audio meeting.wav --model OpenMOSS-Team/MOSS-Transcribe-Diarize --request-json '{"response_format":"diarized_json","stream":true}' --api-key "api-token"
Hermit.exe speech translate --backend vllm --input-audio speech.wav --model openai/whisper-large-v3 --request-json '{"language":"it","stream":true}' --api-key "api-token"
Hermit.exe speech translate --backend vllm --input-audio speech.wav --model nvidia/canary-1b-v2 --request-json '{"language":"ja","to_language":"en"}' --api-key "api-token"
Hermit.exe backend-api request --backend vllm --http-method POST --http-path /v1/audio/transcriptions --request-body-file transcription-form.bin --request-content-type 'multipart/form-data; boundary=vllm-boundary' --api-key "api-token"
```

KoboldCpp の docs・metadata・UI GET route（例 `/api`、`/props`、`/.well-known/serviceinfo`、`/manifest.json`）も `backend-api request --backend koboldcpp --http-method GET --http-path <path>` で取得できます。`/ws` は次の WebSocket handshake command で接続し、frame を送受信せずに切断します。

`server properties --backend koboldcpp` は `/props` の llama.cpp 互換 JSON を取得します。公開 route のため `--api-key` は使わず、reverse proxy の追加 header は `--http-headers` で指定できます。

```powershell
Hermit.exe backend-api handshake --backend koboldcpp --http-path /ws
```

KoboldCpp の legacy `/request` は `{text,max}` を Bearer password 付き POST で送ります。A1111 の schedulers・LoRA・upscaler list は GET で取得できます。

KoboldCpp が公開する route alias も path をそのまま指定できます。例として `/api/latest/generate`、`/completions`、`/chat/completions`、`/responses`、`/messages`、`/api/history` があります。各 alias は対応する canonical route と同じ body・認証条件を使います。

KoboldCpp の A1111 progress/last-result と ComfyUI metadata/model-list GET route も呼び出せます。`/sdapi/v1/progress` は `?skip_current_image=true`、`/sdapi/v1/get_last.json` は必要に応じて `?genkey=<key>` を付けます。ComfyUI-compatible `/system_stats` は upstream が placeholder 値を返す route です。

```powershell
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /request --request-json '{"text":"Hello","max":32}' --api-key "<server-password>"
Hermit.exe backend-api request --backend koboldcpp --http-method GET --http-path /sdapi/v1/schedulers
```

HTTP API から受け取る応答 body は 128 MiB を上限とし、上限を超える応答は受信エラーになります。

`exec(...)` マクロによる子プロセス起動は既定で無効です。信頼できるプロンプトだけを使う場合に限り、`--security-allow-process-exec` または INI の `security-allow-process-exec = true` で明示的に有効化してください。未信頼のプロンプトやテンプレートを使う場合は有効化しないでください。

### 設定ファイル

既定では `config.ini` を読み込みます。設定ファイルは INI 形式で、コマンドラインと設定ファイルの両方に同じオプションがある場合はコマンドラインの値を優先します。相対パスは `--path-base` を基準に解決されます。

```ini
backend = text-generation-webui
backend-host = localhost
backend-port = 5000
prompt-file = prompt
output-file = output
logging-console = false
```

設定ファイルを使わず、コマンドラインだけで指定することもできます。

```powershell
Hermit.exe generate --backend koboldcpp --backend-host localhost --backend-port 5000 --prompt-file prompt
```

ファイル名を受け取るオプションでは、相対パスを `--path-base` から解決します。パス区切りには `/` を使ってください。テキストファイルの拡張子は省略でき、省略時は `.txt` が補われます。パスの詳細と例外は [技術仕様書](docs/SPECIFICATION.md#起動コマンドと設定) を参照してください。

## バックエンドの準備と実行例

まず、利用するサーバーを起動し、モデルと接続先を指定して `generate` を実行します。下表から使うバックエンドの例へ進んでください。ポートはサーバー側の設定を変更した場合、その値に置き換えます。

| バックエンド | サーバーの準備 | 標準ポート | 最小の実行例 |
| --- | --- | ---: | --- |
| text-generation-webui (`text-generation-webui`) | 起動設定で API を有効化 | 5000 | `Hermit.exe generate --backend text-generation-webui --backend-host localhost --backend-port 5000 --prompt-file prompt` |
| KoboldCpp (`koboldcpp`) | API サーバーとして起動 | 5001 | `Hermit.exe generate --backend koboldcpp --backend-host localhost --backend-port 5001 --prompt-file prompt` |
| LM Studio | Local Server を起動し、モデルをロード | 1234 | `Hermit.exe generate --backend lm-studio --model "model-id" --generation-mode chat-completions --prompt-file prompt` |
| llama.cpp server | server を起動し、モデルをロード | 9931 | `Hermit.exe generate --backend llama-cpp --model "model-id" --generation-mode chat-completions --prompt-file prompt` |
| vLLM | OpenAI 互換 API server を起動 | 8000 | `Hermit.exe generate --backend vllm --model "model-id" --generation-mode chat-completions --prompt-file prompt` |
| Ollama | Ollama を起動し、モデルを取得 | 11434 | `Hermit.exe generate --backend ollama --model "llama3.2:latest" --generation-mode chat-completions --prompt-file prompt` |
| Stable Diffusion WebUI (`stable-diffusion-webui`) | 起動引数で API を有効化 | 7860 | `Hermit.exe generate --backend stable-diffusion-webui --stable-diffusion-webui-prompt "sky" --stable-diffusion-webui-output-file image.png` |
| Style-Bert-VITS2 (`style-bert-vits2`) | API server を起動 | 5001 | `Hermit.exe generate --backend style-bert-vits2 --style-bert-vits2-model-name "amitaro" --style-bert-vits2-speaker-id 0 --style-bert-vits2-language JP --style-bert-vits2-text "こんにちは" --style-bert-vits2-output-file speech.wav` |
| ComfyUI (`comfyui`) | API workflow を JSON に保存して起動 | 8188 | `Hermit.exe generate --backend comfyui --comfyui-prompt-file workflow.json --comfyui-output-directory output` |

テキスト生成では `--prompt-file prompt` の代わりに `--prompt "質問"` を使えます。ファイルを使う場合は作業ディレクトリに `prompt.txt` を用意してください。以降では、起動コマンドや埋め込み・管理操作などの追加例をバックエンドごとに説明します。

### text-generation-webui (`text-generation-webui`)

text-generation-webui の起動設定で API を有効にし、サーバーを起動します。

```powershell
Hermit.exe generate --backend text-generation-webui --backend-host localhost --backend-port 5001 --prompt-file prompt --output-file output
```

### KoboldCpp (`koboldcpp`)

KoboldCpp を API サーバーとして起動します。以下は既定ポート 5001 を使う Windows バッチの例です。

```bat
koboldcpp.exe --model models/model.gguf --usecuda --port 5001
```

Hermit から利用します。

```powershell
Hermit.exe generate --backend koboldcpp --backend-host localhost --backend-port 5001 --prompt-file prompt --output-file output
```

画像入力を使う場合は KoboldCpp の vision 対応設定とモデルを用意し、`--generation-mode chat-completions` と `--input-image` を指定します。

音声入力には KoboldCpp の audio 対応モデルを使い、Chat Completions の `input_audio` content part として送ります。音声は base64 化します。動画入力は KoboldCpp Chat Completions の公開 schema にないため、llama.cpp と vLLM でのみ指定できます。

```powershell
Hermit.exe generate --backend koboldcpp --generation-mode chat-completions --prompt "この音声を要約してください" --input-audio speech.wav --output-file summary.txt
```

`--koboldcpp-images` は chat-completions mode で base64 文字列の JSON 配列を指定し、KoboldCpp chat-completions の最後の user message に追加画像として送ります。OpenAI 互換 chat では画像形式を PNG/JPEG/GIF/WebP/BMP/TIFF/ICO/AVIF から判別し data URL に変換します。Ollama 互換 chat では raw base64 を message の `images` に追加します。completions mode では指定できません。`--koboldcpp-memory` と `--koboldcpp-replace-instruct-placeholders` は native completions 専用で、`--generation-mode chat-completions` では指定できません。

`generate` の共通 `--stop-sequence` は、Text Generation Web UI/LM Studio/llama.cpp/vLLM では `stop`、KoboldCpp では `stop_sequence`、Ollama では `options.stop` に変換します。省略時は各 backend の既定動作を保ち、Text Generation Web UI は既定の停止文字列を使います。KoboldCpp の `--koboldcpp-trim-stop` は停止文字列の出力への包含を引き続き制御します。

Text Generation Web UI と KoboldCpp の Min-P は同じ相対確率閾値のため、`generate` で共通の `--min-p` を使います。値域は0から1、既定値は0（無効）です。両 API の `min_p` field へ変換します。

Smoothing Factorは `--smoothing-factor` で指定します。Text Generation Web UIではQuadratic Sampling、KoboldCppではSmoothing Factorとして各APIへ渡し、既定値0で無効です。

Exclude Top Choices (XTC) samplingの候補token thresholdと適用確率は、Text Generation Web UI/KoboldCppで共通の `--xtc-threshold` / `--xtc-probability` を使います。thresholdを超える確率を持つ候補が複数ある場合に、最有力tokenを除外する処理とその適用確率を設定します。既定値は0.1/0です。

DRY samplingのMultiplier、Allowed Length、Base、Sequence Breakersは両backendで共有し、`generate` で `--dry-multiplier`、`--dry-allowed-length`、`--dry-base`、`--dry-sequence-breakers` を使います。Sequence Breakersは複数の文字列を指定でき、省略時はText Generation Web UIの改行・コロン・引用符・アスタリスク、KoboldCppの空配列を保ちます。値は各APIの表現へ変換します。既定値はMultiplier 0、Allowed Length 2、Base 1.75です。

Text Generation Web UI と KoboldCpp の Mirostat mode は `--mirostat-mode` に統一しました。0は無効、1と2はversionを選びます。値域は整数0..2で、API field `mirostat_mode` / `mirostat` に変換します。`--mirostat-tau` / `--mirostat-eta` も共有名で指定できます。省略時はTGの5/0.1、KoboldCppの0/0という既定値を保ちます。

Text Generation Web UI と KoboldCpp で共通する Top-K は `--top-k` で指定します。0は無効、正の整数は残す候補数です。両APIの `top_k` に対応し、既定値は0です。

Text Generation Web UI と KoboldCpp で共通する Typical-P sampling は `--typical-p` で指定します。例: `Hermit.exe generate --backend koboldcpp --typical-p 0.9`。Dynamic temperature の幅は `--koboldcpp-dynamic-temperature-range`、曲線指数はTG/KoboldCpp共通の `--dynamic-temperature-exponent` で指定します。例: `Hermit.exe generate --backend koboldcpp --koboldcpp-dynamic-temperature-range 0.5 --dynamic-temperature-exponent 1.2`。

Text Generation Web UI と KoboldCpp では、EOS tokenの生成抑止を共通の `--ban-end-of-sequence-token true|false` で指定します。optionを省略した場合はbackendの既定動作を使います。

繰り返し抑制の対象範囲は `--repetition-penalty-range` で指定します。Text Generation Web UI と KoboldCpp の `generate` で共通して使え、0 は全context、正数は対象にする直近 token 数です。各 API field `repetition_penalty_range` / `rep_pen_range` へ adapter が対応付けます。係数は `--repetition-penalty` で共有し、KoboldCppではAPI制約に合わせて1未満を拒否します。

### OpenAI 互換のローカル LLM server

LM Studio、llama.cpp server、vLLM は OpenAI 互換の `/v1/completions` と `/v1/chat/completions` を使います。既定ポートはそれぞれ 1234、9931、8000 です。`--model` でサーバーが認識するモデル ID を指定し、API key が必要な場合は `--api-key` を設定します。token count は completions API の `usage.prompt_tokens` を使います。LM Studio 0.3.6 以降では旧 REST v0 の `POST /api/v0/completions` と `POST /api/v0/chat/completions` も使用できます。それぞれ `--completions-target` と `--chat-completions-target` で route を選択し、completion または assistant の本文を取り出します。旧 REST v0 の streaming は `backend-api stream --backend lm-studio --http-path <route> --request-json <json>` で利用でき、OpenAI SSE choice と `[DONE]` を検証しつつ元の chunk を出力します。


`server collective-rpc --backend vllm` は `POST /collective_rpc` に JSON を送り、指定 method を全 worker で実行します。
```powershell
Hermit.exe server collective-rpc --backend vllm --vllm-server-collective-rpc-options '{"method":"<worker_method>","args":[],"kwargs":{},"timeout":10}'
```body は `method` と、任意の文字列配列 `args`、文字列値だけの `kwargs`、任意の非負 `timeout` です。任意の worker method を実行できる開発用 API で、開発モードでのみ登録され、API key の prefix 認証対象外です。信頼できる管理ネットワークでのみ使用してください。

`token-generation create --backend vllm` は `POST /inference/v1/generate` に `token_ids` と `sampling_params` を送信します。`output_mode` は `tokens`、`text`、`derender` を受け付け、選択した形式の結果を検証します。`derender` は Anthropic Messages render の `parse_context` を同じ request に含めると、tool/reasoning parser 向け assistant message を返します。`stream:true` では SSE の choice/token IDs、output mode、usage、`[DONE]` を検証して、受信 bytes を保持したまま逐次出力します。standard serve では `--enable-scale-out` または `--tokens-only` が必要です。text/derender の出力は tokenizer や parser 設定に依存します。

```powershell
Hermit.exe token-generation create --backend vllm --request-json '{"token_ids":[151644,872,198],"sampling_params":{"max_tokens":32},"output_mode":"tokens","stream":true}' --api-key "api-token"
```

llama.cpp と vLLM の multimodal chat は `--generation-mode chat-completions` に加え、対応する media file を `--input-image`、`--input-audio`、`--input-video` で指定できます。KoboldCpp と Ollama は音声入力に対応し、`input_audio.data` に base64 data を送ります。Ollama は OpenAI-compatible `/v1/chat/completions` に自動 routing します。video file input は llama.cpp / vLLM のみです。vLLM は音声にファイル拡張子由来の `format`、動画に MIME type 付き `video_url` data URL を使います。model/media 条件は各 server によります。Ollama の `input_audio` parser は[公式 upstream](https://github.com/ollama/ollama/blob/main/openai/openai.go)、KoboldCpp の schema は[公式 OpenAPI](https://github.com/LostRuins/lite.koboldai.net/blob/main/koboldcpp_api.json)、llama.cpp の契約は [multimodal guide](https://github.com/ggml-org/llama.cpp/blob/master/docs/multimodal.md)、vLLM は [multimodal input guide](https://docs.vllm.ai/en/latest/features/multimodal_inputs/) を参照してください。

```powershell
Hermit.exe generate --backend llama-cpp --generation-mode chat-completions --prompt "Describe this recording and video." --input-audio speech.wav --input-video clip.mp4 --output-file answer.txt
Hermit.exe generate --backend ollama --generation-mode chat-completions --prompt "Summarize this audio" --input-audio speech.wav --output-file answer.txt
```

```powershell
Hermit.exe generate --backend lm-studio --model "model-id" --generation-mode chat-completions --prompt-file prompt
Hermit.exe generate --backend lm-studio --model "model-id" --generation-mode chat-completions --prompt-file prompt --chat-completions-target /api/v0/chat/completions
Hermit.exe generate --backend lm-studio --model "model-id" --generation-mode completions --prompt-file prompt --completions-target /api/v0/completions
Hermit.exe generate --backend llama-cpp --model "model-id" --generation-mode chat-completions --prompt-file prompt
Hermit.exe generate --backend vllm --model "model-id" --generation-mode chat-completions --prompt-file prompt --api-key "token"
```

llama.cpp は `embeddings create` から OpenAI 互換 `POST /v1/embeddings` と native `POST /embedding`、`POST /embeddings` を選べます。`/v1/embeddings` は通常のテキスト batch に加え、画像・音声・動画 content part を持つ multimodal `input` array を `--embedding-options` で指定できます。`/embedding` は `content` と `embd_normalize` を使い、`content` は native `prompt_string` / `multimodal_data` 形式にもできます。`/embeddings` は全 token pooling を含む独自 response を返します。モデルと projector の modality 対応が必要です。

```powershell
Hermit.exe embeddings create --backend lm-studio --model "embedding-model" --embedding-input "first text" "second text"
Hermit.exe embeddings create --backend lm-studio --model "embedding-model" --prompt "text to embed" --embedding-target /api/v0/embeddings
Hermit.exe embeddings create --backend llama-cpp --model "embedding-model" --prompt "text to embed"
Hermit.exe embeddings create --backend llama-cpp --model "vision-model" --embedding-options '{"input":[{"content":[{"type":"image_url","image_url":{"url":"data:image/png;base64,..."}},{"type":"text","text":"Describe this image"}]}]}'
Hermit.exe embeddings create --backend llama-cpp --model "embedding-model" --prompt "text to embed" --embedding-target /embedding --embedding-options '{"embd_normalize":2}'
Hermit.exe embeddings create --backend llama-cpp --model "embedding-model" --embedding-input "first" "second" --embedding-target /embeddings
Hermit.exe embeddings create --backend vllm --model "embedding-model" --prompt "text to embed" --api-key "token"
```

### Ollama (`ollama`)

Native `/api/generate` は `native-generate create` で利用できます。`--request-json` の JSON body は model を検証したうえで API 固有 field を保持して転送します。`stream:false` は response JSON、`stream:true` または省略時は NDJSON records を検証しながら逐次出力します。

```powershell
Hermit.exe native-generate create --backend ollama --request-json '{"model":"qwen3","prompt":"hello","stream":true}'
```

Ollama は `/api/generate` と `/api/chat` を使います。既定ポートは 11434 です。`--model` にローカルのモデル名と tag を指定します。

```powershell
Hermit.exe generate --backend ollama --model "llama3.2:latest" --generation-mode chat-completions --prompt-file prompt
```

Ollama の埋め込み API は `POST /api/embed` です。複数テキストは `--embedding-input` に並べ、API 固有の追加 field は JSON object の `--embedding-options` で指定します。native route に限り `--embedding-options` の `input` で文字列と `text` / `image` / `audio` object を混在させた配列を渡せます。media 値は raw bytes の Base64 文字列です。ほかの backend/route では `input` と `model` は予約 field です。応答 JSON は model 名、入力数と一致する同一次元の数値 vector 群、任意の処理 metric を検証してから出力します。画像・音声の処理には該当 modality に対応する model が必要です。旧 `POST /api/embeddings` を使う場合は `--embedding-target /api/embeddings` を指定し、`--prompt` に1件の入力を渡します。この deprecated route は `prompt` と旧単数形 `embedding` 応答を使い、追加 options では `prompt` と `model` を予約します。

```powershell
Hermit.exe embeddings create --backend ollama --model "embeddinggemma" --embedding-options '{"input":[{"text":"describe this","image":"<base64-raw-image-bytes>"}]}'
```

Ollama の OpenAI-compatible completions/chat completions は endpoint target を指定して選べます。どちらかを指定すると、未指定側も OpenAI-compatible endpoint に切り替わります。typed `generate` は既定で `stream:false` を送り、`--request-json` で completion の `suffix`、`best_of`、`echo`、`logit_bias`、`user`、`n:1` と、chat の `response_format`、`reasoning_effort`、`reasoning` を追加できます。Hermit が組み立てる `model`、`prompt` / `messages`、`max_tokens`、sampling fields、`stream` は上書きできません。`n` は typed 生成が単一結果を返すため `1` のみです。任意の request/response fields や tool-call response が必要な場合は `backend-api request` を使ってください。streaming は `backend-api stream --backend ollama --http-path /v1/completions|/v1/chat/completions --request-json <json>` で利用でき、`stream:true` の SSE choices、`stream_options.include_usage` の最終 usage、`[DONE]` を検証してから受信 chunk を逐次出力します。

```powershell
Hermit.exe generate --backend ollama --model "llama3.2" --completions-target /v1/completions --prompt "hello" --request-json '{"suffix":"<end>","best_of":2,"echo":false,"n":1}'
Hermit.exe generate --backend ollama --model "llama3.2" --generation-mode chat-completions --chat-completions-target /v1/chat/completions --prompt "hello" --request-json '{"response_format":{"type":"json_object"},"reasoning_effort":"high"}'
```

System One の分類、yes/no 判定、採点は `systemone create --backend ollama` で `/v1/systemone` を利用します。state/questions、画像、keep-alive を JSON で渡し、question ID ごとの answers と token usage を検証します。Ollama v0.35.0 以降が必要です。クラウド model は v0.40.5 以降のサインイン済みローカル Ollama 経由で利用できます。API key を使った direct cloud HTTPS 接続も利用できます。

```powershell
Hermit.exe systemone create --backend ollama --request-json '{"model":"nimble","state":"charged twice","questions":{"refund":{"type":"noul","instructions":"Is a refund requested?","criteria":{"true":"yes","false":"no"}}}}'
```

```powershell
Hermit.exe embeddings create --backend ollama --model "embeddinggemma" --embedding-input "first text" "second text" --embedding-options '{"truncate":false,"dimensions":256}'
Hermit.exe embeddings create --backend ollama --model "multimodal-embedding-model" --embedding-options '{"input":[{"text":"describe","image":"<base64-image-bytes>"},{"audio":"<base64-audio-bytes>"}]}'
```

#### モデル一覧と状態確認

llama.cpp を router mode で起動している場合、`models load --backend llama-cpp --model <model>` と `models unload --backend llama-cpp --model <model>` でモデルを切り替えられます。`/models/load` と `/models/unload` へ model ID を送り、`success: true` を確認します。`--api-key` があれば Bearer 認証を付けます。

同じ router mode では `models download` が Hugging Face model と任意の `sidecars` を非同期取得し、`models delete` がキャッシュ済み model または停止中 model の sidecar を削除します。download body は公式 JSON fields を `--model-action-json` で渡します。削除対象は `--model` に指定し、sidecar だけを削除する場合は `--model-action-json '{"sidecar":"mmproj"}'` を指定します。削除はキャッシュファイルを消すため、指定した model を確認して実行してください。

```powershell
Hermit.exe models download --backend llama-cpp --model-action-json '{"model":"ggml-org/gemma-3-4b-it-GGUF:Q4_K_M","sidecars":["mmproj","mtp"]}' --api-key "token"
Hermit.exe models delete --backend llama-cpp --model "ggml-org/gemma-3-4b-it-GGUF:Q4_K_M" --api-key "token"
Hermit.exe models delete --backend llama-cpp --model "ggml-org/gemma-3-4b-it-GGUF:Q4_K_M" --model-action-json '{"sidecar":"mmproj"}' --api-key "token"
```

ローカル LLM server のモデル一覧は `models list` で取得できます。llama.cpp は既定の `/v1/models` で OpenAI-compatible list と model ID を検証します。router の `/models` は `--models-target /models?reload=1` により model source を再読込しながら一覧を取得し、応答の `data` 配列と model ID を検証します。router event は `backend-api stream --backend llama-cpp --http-method GET --http-path /models/sse` で SSE のまま受信でき、各 event の `model` / `event` と任意の `data` object を検証します。上流 SSE event に再接続 ID は定義されていません。LM Studio はネイティブ REST [`/api/v1/models`](https://lmstudio.ai/docs/developer/rest/list)、llama.cpp と vLLM は OpenAI 互換 [`/v1/models`](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md)、Ollama は [`/api/tags`](https://docs.ollama.com/api/tags)、Text Generation Web UI は admin route `/v1/internal/model/list` を使用します。LM Studio 0.3.6+ の旧 REST v0 [`/api/v0/models`](https://lmstudio.ai/docs/developer/rest/endpoints) も `--models-target` で選択でき、応答内のモデル情報を検証します。`models show --backend lm-studio --model <model>` は旧 REST v0 から指定モデルの詳細を取得します。Ollama の OpenAI 互換モデル一覧/詳細は `models openai-list|openai-show --backend ollama` を使い、model metadata を検証します。Text Generation Web UI の OpenAI 互換 list/detail は `models openai-list|openai-show --backend text-generation-webui` を使い、detail では `id` / `object` / `created` / `owned_by` を検証します。vLLM の model endpoint は [公式 vLLM server utilities](https://docs.vllm.ai/en/stable/api/vllm/benchmarks/serve/) でも使われています。OpenAI 互換 endpoint は `models openai-list --backend text-generation-webui|lm-studio` でも呼び出せます。これは一覧 envelope と model ID を検証します。`--api-key` が設定されていれば Bearer token で認証します。応答 JSON を標準出力へそのまま出力し、host/port、認証 key、`--models-target` で接続先を上書きできます。Text Generation Web UI の `models list` では `--text-generation-webui-admin-key` が admin API key を指定します。省略すると `--api-key` を使います。

`generate`（6 text backend）、llama.cpp の `completion create` / `infill complete` / `chat-control reasoning-end` / `stream-session resume|lookup|cancel` と KoboldCpp の `generation stream|check|abort|logprobs`、`models list`（6 backend）、`models openai-list`（Text Generation Web UI、KoboldCpp、LM Studio、Ollama）は `--http-headers` で reverse proxy 用の追加 header を送信できます。`generate` では通常・streaming の Completions/Chat Completions request に転送します。INI の `http-headers` も同じ operation scope で使えます。

`web search` は KoboldCpp と Ollama、`web fetch` は Ollama で `--http-headers` を受け付け、hosted/local の各 Ollama web API request に追加 header を転送します。INI の `http-headers` も同じ scope で使えます。

Ollama native generation の `native-generate create` も `--http-headers` を受け付け、通常・streaming の `/api/generate` request に追加 header を転送します。

```powershell
Hermit.exe models admin-list --backend koboldcpp --api-key "admin-password"
Hermit.exe models reload-config --backend koboldcpp --koboldcpp-config-filename "chat.kcpps" --api-key "admin-password"
Hermit.exe models reload-config --backend koboldcpp --koboldcpp-config-filename "chat.kcpps" --model-action-json '{"baseconfig":"base.kcpps"}' --api-key "admin-password"
Hermit.exe admin-state check --backend koboldcpp --api-key "admin-password"
Hermit.exe admin-state save --backend koboldcpp --request-json '{"slot":0}' --api-key "admin-password"
Hermit.exe admin-state load --backend koboldcpp --request-json '{"slot":0}' --api-key "admin-password"
Hermit.exe admin-state clear --backend koboldcpp --api-key "admin-password"
Hermit.exe models list --backend lm-studio
Hermit.exe models list --backend lm-studio --models-target /api/v0/models
Hermit.exe models show --backend lm-studio --model "publisher/model"
Hermit.exe models list --backend llama-cpp
Hermit.exe models load --backend llama-cpp --model "ggml-org/gemma-3-4b-it-GGUF:Q4_K_M" --api-key "token"
Hermit.exe models unload --backend llama-cpp --model "ggml-org/gemma-3-4b-it-GGUF:Q4_K_M" --api-key "token"
Hermit.exe models list --backend vllm --api-key "token"
Hermit.exe models list --backend ollama
Hermit.exe models list --backend text-generation-webui --text-generation-webui-admin-key "admin-token"
Hermit.exe models openai-list --backend text-generation-webui --api-key "api-token"
Hermit.exe models openai-list --backend koboldcpp
Hermit.exe models openai-show --backend text-generation-webui --model "loaded-model" --api-key "api-token"
Hermit.exe models openai-list --backend lm-studio --api-key "api-token"
Hermit.exe models openai-list --backend ollama
Hermit.exe models openai-show --backend ollama --model "publisher/model"
Hermit.exe embeddings create --backend text-generation-webui --prompt "text to embed" --api-key "api-token"
```

KoboldCpp の Admin mode では `models admin-list --backend koboldcpp` が `/api/admin/list_options` から切替可能な config/model filename を取得します。Admin password を `--api-key` に指定します。`models reload-config` は `/api/admin/reload_config` を呼び、`--koboldcpp-config-filename` で一覧から選んだ filename、または特別名 `initial_model` / `unload_model` に切り替えます。`--model-action-json` は省略可能で、指定時は `{"baseconfig":"..."}` のみ受け付けます。reload は稼働モデルを切り替える操作です。Router mode の候補一覧は従来どおり `models openai-list --backend koboldcpp` からも確認できます。

`admin-state check|save|load|clear --backend koboldcpp` は Admin API の KV cache 操作です。`save` / `load` は `--request-json '{"slot":0}'` で slot を指定し、save は既存 slot の内容を上書きします。`check` は保存済み状態と現在の推定サイズを返し、`clear` は全 slot の保存状態を解放します。これらの操作には Admin password が必要です。

KoboldCpp の OpenAI-compatible `GET /v1/models` は `models openai-list --backend koboldcpp` から利用できます。標準 port は `5001` で、model discovery は password 保護の対象外です。応答は OpenAI list envelope と string model ID を検証します。Ollama-compatible API の model discovery/show/running/version は `models list|show|running --backend koboldcpp` と `models ollama-version --backend koboldcpp` から利用できます。各操作は `/api/tags`、`/api/show`、`/api/ps`、`/api/version` を呼び、list は `models` object array、show は object、version は非空の `version` string を検証します。KoboldCpp の公開 model/info 操作では `--api-key` を受け付けず、部分保護された `models model` のみ key を利用できます。`models list` の既定 `/api/tags` でも key は拒否され、認証対象の別 route を `--models-target` で明示した場合にのみ送信します。native KoboldCpp `models version` は既存どおり `/api/v1/info/version` を呼びます。

Text Generation Web UI embeddings はサーバー起動時の `OPENEDAI_EMBEDDING_MODEL` / `OPENEDAI_EMBEDDING_DEVICE` でモデルを選ぶため、`--model` は不要です。`--embedding-input` でテキストを複数入力でき、`--embedding-token-ids '[1,2,3]'` で token ID 配列、`--embedding-token-ids '[[1,2],[3,4]]'` で token ID batch を送れます。token ID 入力とテキスト入力は併用できません。

Ollama のモデル詳細、稼働状況、サーバーバージョンは `models show`、`models running`、`models version` で確認できます。 `/api/create`・`/api/pull`・`/api/push` の JSON/NDJSON status records と終端 success、`/api/copy` の success、`/api/delete` の空 successful response を検証し、応答 body はそのまま出力します。 Ollama の `/api/tags` と `/api/ps` はモデル record、`/api/version` は version string、`/api/show` は既知の metadata field 型を検証してから出力します。Ollama v0.40.0 以降の all-manifests 結果は `--ollama-model-info-json '{"all_manifests":true}'` を指定し、`manifests` 配列と各 manifest の既知 field 型を検証します。`/api/show` は thinking descriptor、template message、tensor shape、manifest summary の既知 field も確認します。

Local Ollama の cloud 機能が無効かどうかは experimental な `cloud status --backend ollama` で確認できます。応答の `cloud.disabled` と設定元 (`none`、`env`、`config`、`both`) を検証します。この route は Ollama v0.16.2 以降で利用できます。

Ollama experimental `GET /api/experimental/model-recommendations` は `models recommendations --backend ollama` で取得できます。model 名、説明、context/output 上限、VRAM、required plan、thinking controls、app-specific model mapping を検証し、response JSON をそのまま出力します。この operation は Ollama v0.22.1 以降で利用できます。`mappings` は v0.33.1 以降、`thinking` は v0.34.0 以降の response field です。

KoboldCpp のモデル名、最大生成長、最大 context 長、バージョンは専用の `models` 操作で確認できます。これらの情報取得操作では reverse proxy の追加 header に `--http-headers` を使えます。既定ポートは `5001` です。

```powershell
Hermit.exe models model --backend koboldcpp
Hermit.exe models max-length --backend koboldcpp
Hermit.exe models max-context-length --backend koboldcpp
Hermit.exe models soft-prompt --backend koboldcpp
Hermit.exe models soft-prompts-list --backend koboldcpp
Hermit.exe models version --backend koboldcpp
Hermit.exe models true-max-context-length --backend koboldcpp
Hermit.exe models performance --backend koboldcpp
Hermit.exe models preloadstory --backend koboldcpp
```

```powershell
Hermit.exe models show --backend ollama --model "gemma4" --ollama-model-info-json '{"verbose":true}'
Hermit.exe models show --backend ollama --model "gemma4" --ollama-model-info-json '{"all_manifests":true}'
Hermit.exe models running --backend ollama
Hermit.exe models version --backend ollama
Hermit.exe cloud status --backend ollama
Hermit.exe models recommendations --backend ollama
```

Ollama model lifecycle 操作は request body を JSON object で指定します。応答はサーバーの JSON/NDJSON をそのまま出力します。create、pull、push の進捗配信は `stream` field で制御できます。Modelfile からモデルを作成する前に blob が必要な場合は、`backend-api request` で `HEAD /api/blobs/<sha256-digest>` による存在確認と `POST /api/blobs/<sha256-digest>` による raw upload を行えます。upload body は `--request-body-file`、Content-Type は `application/octet-stream` を指定します。その他の Ollama native route も `backend-api request` から method/path/body を指定できます。

LM Studio native REST のモデル load/unload/download と download job status は `models` command から呼び出せます。`--model-action-json` に公式 API の JSON fields を渡します。例:

```powershell
Hermit.exe models load --backend lm-studio --model-action-json '{"model":"openai/gpt-oss-20b","context_length":16384,"flash_attention":true}'
Hermit.exe models unload --backend lm-studio --model-action-json '{"instance_id":"instance-id"}'
Hermit.exe models download --backend lm-studio --model-action-json '{"model":"openai/gpt-oss-20b","quantization":"Q4_K_M"}'
Hermit.exe models download-status --backend lm-studio --model-action-json '{"job_id":"job-id"}'
```

各操作の schema とバージョン差は [バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md) を参照してください。

```powershell
Hermit.exe models pull --backend ollama --model-action-json '{"model":"llama3.2","stream":false}'
Hermit.exe models copy --backend ollama --model-action-json '{"source":"llama3.2","destination":"llama3.2-backup"}'
Hermit.exe models create --backend ollama --model-action-json '{"model":"custom-assistant","from":"llama3.2","system":"You are helpful.","stream":false}'
Hermit.exe models push --backend ollama --model-action-json '{"model":"account/custom-assistant","stream":false}'
Hermit.exe models delete --backend ollama --model-action-json '{"model":"custom-assistant"}'
```

#### Tokenization と生成制御

Text Generation Web UI の token count は `/v1/internal/token-count` を使います。`--api-key` を指定すると Bearer token を送ります。llama.cpp server、Text Generation Web UI、KoboldCpp、vLLM の tokenization API は `tokenize encode` と `tokenize decode` で呼び出せます。llama.cpp は `/tokenize`・`/detokenize`、Text Generation Web UI は `/v1/internal/encode`・`/v1/internal/decode`、KoboldCpp は `/api/extra/tokencount`・`/api/extra/detokenize`、vLLM は `/tokenize`・`/detokenize` を使用します。いずれも `--http-headers` で reverse proxy 用 header を追加できます。`--tokenize-json` は backend-specific fields を指定し、vLLM では `messages` と chat template、tools、media options を使った chat 形式の tokenization にも使えます。chat 形式では `--prompt` を併用しません。Text Generation Web UI は text/token ID の応答を、vLLM は token IDs/count/model length と detokenized `prompt` を返します。

```powershell
Hermit.exe tokenize encode --backend llama-cpp --prompt "Hello world" --tokenize-json '{"with_pieces":true}'
Hermit.exe tokenize decode --backend llama-cpp --token-ids 123 456
Hermit.exe tokenize encode --backend text-generation-webui --prompt "Hello world"
Hermit.exe tokenize decode --backend text-generation-webui --token-ids 123 456
Hermit.exe tokenize encode --backend koboldcpp --prompt "Hello world"
Hermit.exe tokenize decode --backend koboldcpp --token-ids 123 456
Hermit.exe tokenize encode --backend vllm --model "Qwen/Qwen3-0.6B" --prompt "Hello world" --tokenize-json '{"return_token_strs":true}'
Hermit.exe tokenize encode --backend vllm --model "Qwen/Qwen3-0.6B" --tokenize-json '{"messages":[{"role":"user","content":"Hello world"}],"add_generation_prompt":false}'
Hermit.exe tokenize decode --backend vllm --model "Qwen/Qwen3-0.6B" --token-ids 123 456
```

KoboldCpp は `/api/extra/tokencount`（alias `/api/extra/tokenize`）、`/api/extra/detokenize` を使います。JSON Schema を GBNF grammar に変換するには、schema object を `--koboldcpp-json-to-grammar` で渡します。

```powershell
Hermit.exe grammar convert --backend koboldcpp --koboldcpp-json-to-grammar '{"schema":{"type":"object","properties":{"answer":{"type":"string"}}}}'
```

KoboldCpp の generation を SSE で受け取る場合は、通常生成と同じ request fields を `--request-json` に指定します。共有 server では `genkey` を含めると check/abort を自分の generation に限定できます。

```powershell
Hermit.exe generation stream --backend koboldcpp --request-json '{"prompt":"Hello","max_length":64,"genkey":"request-1"}'
Hermit.exe generation check --backend koboldcpp --request-json '{"genkey":"request-1"}'
Hermit.exe generation abort --backend koboldcpp --request-json '{"genkey":"request-1"}'
Hermit.exe generation logprobs --backend koboldcpp --request-json '{"genkey":"request-1"}'
```

`generation logprobs` は `/api/extra/last_logprobs` を読み出します。`genkey` を省略すると最新の generation を、指定するとその request の結果を取得します。generation request 側で `"logprobs": true` を有効にしてください。

#### KoboldCpp の追加 API

KoboldCpp optional API は汎用 `backend-api request` から呼び出せます。以下の route は各機能を有効にした server で利用できます。request JSON は API の field 名をそのまま指定します。

```powershell
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /api/extra/websearch --request-json '{"q":"local inference"}'
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /api/extra/multiplayer/status --request-json '{"senderbusy":false,"sender":"client-1"}'
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /api/extra/multiplayer/getstory --request-json '{}'
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /api/extra/data/list --request-json '{}'
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /api/extra/data/load --request-json '{"slot":1}'
```

`websearch` には `--websearch`、multiplayer routes には `--multiplayer`、data routes には `--savedatafile` の設定が必要です。Server-side save は共有 server から接続できる利用者が load/overwrite でき、12 slots・各最大10 MBです。

KoboldCpp の音声認識 `/api/extra/transcribe` は `audio_data` に base64 音声を入れた JSON、または multipart の `file` upload を受け付けます。TTS `/api/extra/tts`、embeddings、music の prepare/generate も汎用 request で呼び出せます。raw/multipart body は `--request-body-file` と `--request-content-type` を指定します。TTS/music の WAV・MP3 応答は binary として標準出力へ書かれるので、保存する場合は redirect を使います。speaker list はネイティブまたは OpenAI 互換 route を選んで `speech speakers --backend koboldcpp` で取得でき、汎用 GET request も引き続き利用できます。

XTTS の `/get_tts_settings`、`/set_tts_settings` と legacy `/voice/check`、`/voice/speakers`、`/voice/vits` routes も同じ汎用 request から呼び出せます。設定 route は upstream の stub で、`set_tts_settings` は値を適用しません。

KoboldCpp admin API は汎用 request で呼び出せます。admin API は `--admin` と admin password が必要です。MCP の `initialize`、`tools/list`、`tools/call` は専用の `backend-api mcp` が JSON-RPC request/response を検証します。MCP サーバーを設定した `--mcpfile` と、password 有効時は通常 password が必要です。通常 password または admin password は `--api-key` で Bearer 認証として送ります。admin password は通常 password の代わりにも使えます。

```powershell
Hermit.exe backend-api request --backend koboldcpp --http-method GET --http-path /api/admin/list_options --api-key "<admin-password>"
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /api/admin/reload_config --request-json '{"filename":"unload_model"}' --api-key "<admin-password>"
Hermit.exe backend-api mcp --backend koboldcpp --request-json '{"jsonrpc":"2.0","id":1,"method":"tools/list","params":{}}' --api-key "<server-password>"
```

admin の KV state 操作は `check_state`、`save_state`、`load_state`、`clear_state` です。これらの API は呼び出し・応答を汎用転送します。MCP 専用操作は JSON-RPC 2.0 の request ID と method-specific な params/result schema を検証し、server error response と tool content を保持して出力します。

```powershell
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /api/extra/transcribe --request-json '{"audio_data":"<base64 audio>","language":"en"}'
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /api/extra/tts --request-json '{"text":"Hello","response_format":"mp3"}' > speech.mp3
Hermit.exe backend-api request --backend koboldcpp --http-method GET --http-path /api/extra/speakers_list
```

使用可能な field とモデル条件は KoboldCpp の版・ロード済み機能で異なります。実行中 server の `/api` docs と公式 [speech-to-text](https://koboldcpp.net/docs/features/speech-to-text/)、[TTS](https://koboldcpp.net/docs/features/text-to-speech/)、[embeddings](https://koboldcpp.net/docs/features/embeddings/)、[music](https://koboldcpp.net/docs/features/music/) を確認してください。

OpenAI 互換 API と A1111 互換画像 API も利用できます。`/v1/audio/*` は audio/TTS model が必要で password 対象です。画像生成は `images generate --backend koboldcpp`、画像編集は `images edit --backend koboldcpp` で PNG として保存できます。A1111 の `txt2img` / `img2img` を使う場合は `--http-path /sdapi/v1/txt2img` または `/sdapi/v1/img2img` を選びます。checkpoint は `images models --backend koboldcpp`、実行中の設定は `images options --backend koboldcpp`、latent upscale modes は `images latent-upscale-modes --backend koboldcpp`、LoRA は `loras list --backend koboldcpp`、sampler は `images samplers --backend koboldcpp`、scheduler は `images schedulers --backend koboldcpp` で確認できます。KoboldCpp の `images` operation と公開 catalog では `--api-key` を受け付けません。reverse proxy の追加認証 header には `--http-headers` を使え、画像 catalog と `loras list` でも指定できます。`images upscale --backend koboldcpp` は1枚の画像を指定した upscaler で拡大し、PNG/JPEG/WebP の形式を保って保存します。`images upscale-batch --backend koboldcpp` は `--input-image` と1件以上の `--input-images`、または2件以上の `--input-images` を指定して複数画像を一度に処理し、指定した出力名を基に `-1`、`-2` の連番を付けて個別保存します。利用可能な upscaler 名は `images upscalers --backend koboldcpp` で確認できます。`images interrogate --backend koboldcpp` は画像ファイルから CLIP または DeepDanbooru の caption を取得します。`images cached-result --backend koboldcpp` は `--request-json` の `genkey` に一致する直近の生成結果を取得します。image endpoints は image model が必要で password 認証されません。

画像操作の `--http-path` override は generation、edit、single-image upscale の route 選択に使えます。KoboldCpp の catalog、interrogate、progress、cached-result、batch upscale は公式の固定 path を使用します。

```powershell
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /v1/audio/speech --request-json '{"model":"tts","input":"Hello","response_format":"mp3"}' > speech.mp3
Hermit.exe images edit --backend koboldcpp --input-image input.png --input-images reference.jpg --input-mask mask.png --request-json '{"prompt":"Make it blue"}' --output-file edited.png
Hermit.exe images interrogate --backend koboldcpp --input-image input.png --request-json '{"model":"clip"}'
Hermit.exe images progress --backend koboldcpp --request-json '{"genkey":"job-42","skip_current_image":true}'
Hermit.exe images cached-result --backend koboldcpp --request-json '{"genkey":"job-42"}'
Hermit.exe images samplers --backend koboldcpp
Hermit.exe images models --backend koboldcpp
Hermit.exe loras list --backend koboldcpp
Hermit.exe images schedulers --backend koboldcpp
Hermit.exe images upscalers --backend koboldcpp
Hermit.exe images upscale-batch --backend koboldcpp --input-image input.png --input-images second.png third.jpg --request-json '{"upscaler_1":"Lanczos","upscaling_resize":2}' --output-file upscaled
Hermit.exe images upscale --backend koboldcpp --input-image input.png --request-json '{"upscaler_1":"Lanczos","upscaling_resize":2}' --output-file upscaled
Hermit.exe backend-api request --backend koboldcpp --http-method GET --http-path /v1/audio/voices
```

対応 path・auth・モデル条件は KoboldCpp の [endpoint 一覧](https://koboldcpp.net/docs/api/endpoints/) と [image generation](https://koboldcpp.net/docs/features/image-generation/) を参照してください。typed image commands は documented request/response schema と PNG signature を検証します。その他の route は JSON field をそのまま server へ転送します。
KoboldCpp は Anthropic Messages と Ollama API も提供します。Anthropic SDK の `x-api-key` は受け付けないため、password を設定した server では generic request の Bearer 認証を使ってください。Ollama emulation を使う場合は KoboldCpp を port `11434` で起動します。Ollama の `generate`/`chat` は既定で NDJSON streaming なので、汎用 request は応答を全受信してから表示し、逐次出力しません。

```powershell
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /v1/messages --request-json '{"model":"koboldcpp/model","max_tokens":128,"messages":[{"role":"user","content":"Hello"}]}' --http-headers '{"anthropic-version":"2023-06-01"}'
Hermit.exe backend-api request --backend koboldcpp --backend-port 11434 --http-method POST --http-path /api/chat --request-json '{"model":"llama3.2","messages":[{"role":"user","content":"Hello"}],"stream":false}'
```

既存の `--backend ollama` は Hermit の native Ollama operation を使い、KoboldCpp-specific route を選ぶ場合は `--backend koboldcpp` と汎用 request を使います。詳しくは KoboldCpp の [API routes](https://koboldcpp.net/docs/api/endpoints/)、[password/auth](https://koboldcpp.net/docs/api/passwords-and-security/)、[streaming](https://koboldcpp.net/docs/api/streaming/) を参照してください。
KoboldCpp の A1111/Forge・ComfyUI・XTTS 互換 route も `backend-api request --backend koboldcpp` から呼び出せます。これらの image route と XTTS `/tts_to_audio` は通常 password では保護されません。`/view` や XTTS の音声応答は binary bytes のため redirect で保存してください。Hermit の `stable-diffusion-api` と `comfyui` 専用 command はそれぞれ別の Stable Diffusion WebUI/ComfyUI server に接続します。

```powershell
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /sdapi/v1/txt2img --request-json '{"prompt":"blue square","steps":2}'
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /prompt --request-json '{"prompt":{"1":{"class_type":"EmptyLatentImage","inputs":{"width":512,"height":512}}}}'
Hermit.exe backend-api request --backend koboldcpp --http-method POST --http-path /tts_to_audio --request-json '{"text":"Hello","speaker_wav":"speaker-1","language":"en"}' > voice.wav
Hermit.exe backend-api request --backend koboldcpp --http-method GET --http-path '/view?filename=image.png&type=output' > image.png
```

### AUTOMATIC1111 Stable Diffusion WebUI (`stable-diffusion-webui`)

`--stable-diffusion-webui-generation-options` は txt2img/img2img request に任意の JSON object fields を追加します。使用中の WebUI に固有の field、script/extension fields を指定でき、同じキーが既存設定にもある場合は JSON object 側が優先されます。生成枚数は `--stable-diffusion-webui-batch-size`、生成 iteration 数は `--stable-diffusion-webui-iteration-count` で指定します（既定値: 各1）。旧 underscore 表記は受け付けません。

```powershell
Hermit.exe generate --backend stable-diffusion-webui --stable-diffusion-webui-generation-options '{"hr_prompt":"high detail","custom_extension_field":{"enabled":true}}'
```

#### 画像生成と画像操作

txt2img / img2img の追加 API fields は `--stable-diffusion-webui-generation-options` で指定します。同じ key が通常オプションにもある場合、JSON 側が優先されます。画像を入力する操作では、画像を Base64 にして `--stable-diffusion-api-options` の JSON object に含めます。

```powershell
Hermit.exe stable-diffusion-api progress
Hermit.exe stable-diffusion-api interrogate --stable-diffusion-api-options '{"image":"<base64>","model":"clip"}'
Hermit.exe stable-diffusion-api extra-single-image --stable-diffusion-api-options '{"image":"<base64>","upscaler_1":"R-ESRGAN 4x+","upscaling_resize":2}'
Hermit.exe stable-diffusion-api png-info --stable-diffusion-api-options '{"image":"<base64-png>"}'
```

`interrogate` の `model` は `clip` または `deepdanbooru` です。`extra-batch-images` は複数画像をまとめて処理します。生成設定の例:

```powershell
Hermit.exe generate --backend stable-diffusion-webui --stable-diffusion-webui-generation-options '{"hr_prompt":"high detail","custom_extension_field":{"enabled":true}}'
```

#### 設定・モデル・拡張機能

`options` / `options-set` は WebUI 設定の取得・更新、`samplers` / `stable-diffusion-webui-models` / `extensions` などはサーバーが提供する一覧の取得に使います。`refresh-checkpoints`、`refresh-vae`、`refresh-embeddings` は対応する一覧を再読み込みします。embedding / hypernetwork の作成・学習には、WebUI の版に合った JSON fields が必要です。

```powershell
Hermit.exe stable-diffusion-api options
Hermit.exe stable-diffusion-api options-set --stable-diffusion-api-options '{"samples_save":false}'
Hermit.exe stable-diffusion-api samplers
Hermit.exe stable-diffusion-api stable-diffusion-webui-models
Hermit.exe stable-diffusion-api extensions
Hermit.exe stable-diffusion-api refresh-checkpoints
Hermit.exe stable-diffusion-api create-embedding --stable-diffusion-api-options '{"<server-specific fields>":"<value>"}'
```

#### 状態確認と HTTP API

`memory` は RAM / VRAM 使用量、`scripts` / `script-info` は script 情報を返します。`unload-checkpoint` / `reload-checkpoint` は現在の checkpoint を解放・再ロードします。`pending-tasks`、`internal-progress`、`quicksettings-hint`、`ping`、`profile-startup`、`sysinfo` 系は A1111 UI 内部 API です。利用可能な route は `stable-diffusion-api routes` で確認できます。

```powershell
Hermit.exe stable-diffusion-api memory
Hermit.exe stable-diffusion-api scripts
Hermit.exe stable-diffusion-api unload-checkpoint
Hermit.exe stable-diffusion-api reload-checkpoint
Hermit.exe stable-diffusion-api routes
Hermit.exe stable-diffusion-api request --stable-diffusion-api-method GET --stable-diffusion-api-path /internal/ping
Hermit.exe stable-diffusion-api websocket --stable-diffusion-api-path /queue/join --stable-diffusion-api-websocket-send '{"fn_index":0,"session_hash":"<session>"}' --stable-diffusion-api-websocket-send-binary-file frame.bin --stable-diffusion-api-websocket-receive-count 5
Hermit.exe stable-diffusion-api gradio --stable-diffusion-api-gradio-api-name /predict --stable-diffusion-api-options '["prompt text"]'
Hermit.exe stable-diffusion-api gradio-call --stable-diffusion-api-gradio-api-name predict --stable-diffusion-api-options '["prompt text"]'
Hermit.exe stable-diffusion-api gradio --stable-diffusion-api-gradio-function-index 0 --stable-diffusion-api-options '["prompt text"]'
Hermit.exe stable-diffusion-api gradio-info --stable-diffusion-api-gradio-path-prefix /webui --stable-diffusion-api-options '{"serialize":false}'
Hermit.exe stable-diffusion-api gradio-queue-status --stable-diffusion-api-gradio-path-prefix /webui
Hermit.exe stable-diffusion-api gradio-startup-events --stable-diffusion-api-gradio-path-prefix /webui
Hermit.exe stable-diffusion-api request --stable-diffusion-api-method POST --stable-diffusion-api-path /login --stable-diffusion-api-body-file gradio-login-form.txt --stable-diffusion-api-content-type application/x-www-form-urlencoded --stable-diffusion-api-show-response-headers
Hermit.exe stable-diffusion-api gradio --stable-diffusion-api-gradio-api-name /predict --stable-diffusion-api-options '["prompt"]' --http-headers '{"Cookie":"access-token-unsecure=<cookie>"}'
Hermit.exe stable-diffusion-api gradio-reset --stable-diffusion-api-gradio-path-prefix /webui --stable-diffusion-api-options '{"session_hash":"shared-session","fn_index":0}'
Hermit.exe stable-diffusion-api gradio --stable-diffusion-api-gradio-function-index 1 --stable-diffusion-api-options '[null]' --stable-diffusion-api-gradio-files '{"0":"input.png"}'
Hermit.exe stable-diffusion-api gradio --stable-diffusion-api-gradio-function-index 2 --stable-diffusion-api-options '["prompt"]' --stable-diffusion-api-gradio-output-dir output
```

汎用 `request` と `stream` では method・path・body・header を指定できます。JSON は `--stable-diffusion-api-options`、raw / multipart body は `--stable-diffusion-api-body-file` と `--stable-diffusion-api-content-type`、追加 header は `--http-headers` に渡します。応答は text / JSON / XML ならテキスト、それ以外は標準出力へ bytes で出力します。`stream` は受信 chunk を逐次転送します。`websocket` は任意 path に接続し、JSON object を `--stable-diffusion-api-websocket-send` で送り、`--stable-diffusion-api-websocket-receive-count` 件を受信します。binary frame は base64 JSON envelope として出力します。`stable-diffusion-api request --stable-diffusion-api-show-response-headers` は応答 header を stderr に表示します。Gradio `/login` の application/x-www-form-urlencoded body file を `request` で送信し、表示された `Set-Cookie` pair を `--http-headers '{"Cookie":"..."}'` で Gradio 操作へ渡せます。Cookie を含む可能性があるため、response header 出力は必要時だけ有効にし、表示内容は秘密として扱ってください。`server-kill`、`server-restart`、`server-stop` の使用には、WebUI 起動時の `--api-server-stop` が必要です。

`gradio-info` は Gradio `/info` の名前付き・番号付き API endpoint schema を取得し、`gradio-queue-status` は queue 件数と推定待ち時間を取得します。`gradio`、`gradio-info`、`gradio-queue-status`、`gradio-reset` は `--http-headers` で Cookie header を受け取ります。`gradio-reset` は指定 session の function iterator を停止し、`session_hash` と `fn_index` を `--stable-diffusion-api-options` に指定します。同じ session hash は `gradio` 呼び出しの `--stable-diffusion-api-gradio-session-hash` に指定してください。`--stable-diffusion-api-options '{"serialize":false}'` は未変換 schema を選びます。`--stable-diffusion-api-gradio-path-prefix` は reverse proxy 下の mount path に使えます。`gradio` は Gradio `/config` の dependency を `--stable-diffusion-api-gradio-function-index` または `--stable-diffusion-api-gradio-api-name` で選びます。API 名は dependency の `api_name` と照合され、どちらか一方を指定します。対応する入力順の JSON array を `--stable-diffusion-api-options` に渡します。Gradio 3.2 以降で queue が有効なら queue WebSocket、そうでなければ `/api/predict/` HTTP API を使います。`--stable-diffusion-api-gradio-files` は input index と local path の JSON object です。`file` / `uploadbutton` は `/upload` へ multipart upload し、`image` は data URI、`audio` / `video` / `model3d` は Gradio FileData、標準 JSON serializer の component はファイル内容を JSON として変換します。Gallery input には画像ファイル群と `captions.json` を含む directory を指定します。複数ファイル input には serializer が受け付ける path array を指定できます。`--stable-diffusion-api-gradio-output-dir` を指定すると、image/file/video/gallery と標準 JSON serializer の出力を保存し、返却 JSON 内の値を保存パスに置き換えます。サーバー側ファイルは `/file=` route から取得し、streaming FileData は `/stream/{session_hash}/{run}/{component_id}` から最後まで読み込んで保存します。Gallery は画像群と `captions.json` を含む directory として保存します。対応する serializer と変換方式は実行中 `/config` に基づきます。必要なら共有 state 用 session hash と reverse proxy の path prefix を `--stable-diffusion-api-gradio-session-hash`、`--stable-diffusion-api-gradio-path-prefix` で指定できます。これら以外の値や custom serializer の入力は、component が受け取る serialized JSON 値を `--stable-diffusion-api-options` に直接渡せます。Hermit はその値を変更せず送信し、未知の serializer の出力も JSON のまま返します。output-dir による custom file の自動変換は行いません。
`gradio-startup-events` は GET `/startup-events` を呼び、startup callback を今回起動した場合は `true`、既に実行済みなら `false` を返します。未実行の場合に Gradio の startup callback を起動する route です。Cookie header と reverse proxy path prefix を指定できます。

API 操作は [バックエンド API 対応表](docs/BACKEND_WEB_API_COVERAGE.md) に記録しています。

modern Gradio の HTTP/SSE 呼び出しは `stable-diffusion-api gradio-call` を使います。submission response の `event_id` で result stream を取得し、完了した出力 JSON array を返します。入力 JSON array 内の `{"path":"<local-path>"}` は `/gradio_api/upload` へ自動 upload され、返された server path で置き換えます。URL file value はそのまま渡せます。`--stable-diffusion-api-gradio-output-dir` を指定すると、標準 `gradio.FileData` 出力を設定済み Gradio host の `/gradio_api/file=`、`/file=`、または `/c/file=` route から取得して保存し、JSON の該当値を保存先 path に置き換えます。出力 URL の origin は使わず、認識した route だけを設定済み host に要求します。`--http-headers` は upload、submission、result、file request へ転送します。詳細は [Gradio HTTP query guide](https://gradio.app/guides/querying-gradio-apps-with-curl) と [API coverage](docs/BACKEND_WEB_API_COVERAGE.md#sd-015--stable-diffusion-webui--modern-gradio) を参照してください。

`--stable-diffusion-api-gradio-files '{"0":"input.png","2":["front.png","back.png"]}'` で modern call の data index に1件または複数の local file を割り当てられます。各 file は `/gradio_api/upload` へ送られ、返却 path を submission data に設定します。

WebUI 起動引数で API を有効にします。ポートは WebUI の設定に合わせてください。

```powershell
Hermit.exe generate --backend stable-diffusion-webui --stable-diffusion-webui-host localhost --stable-diffusion-webui-port 7860 --stable-diffusion-webui-steps 30 --stable-diffusion-webui-prompt "sky" --stable-diffusion-webui-output-file "{{datetime}}.png"
```

`--stable-diffusion-webui-seed-resize-from-height` と `--stable-diffusion-webui-seed-resize-from-width` は両モード共通です。img2img だけに別の値を指定するには `--stable-diffusion-webui-img2img-seed-resize-from-height` と `--stable-diffusion-webui-img2img-seed-resize-from-width` を使います。専用値が `-1` の場合は共通値を引き継ぎます。

### Style-Bert-VITS2 (`style-bert-vits2`)

Style-Bert-VITS2 の設定で API サーバーを起動します。

```powershell
Hermit.exe generate --backend style-bert-vits2 --style-bert-vits2-host localhost --style-bert-vits2-port 5001 --style-bert-vits2-model-name "amitaro" --style-bert-vits2-speaker-id 0 --style-bert-vits2-language JP --style-bert-vits2-text "こんにちは" --style-bert-vits2-output-file "{{datetime}}.wav"
Hermit.exe generate --backend style-bert-vits2 --style-bert-vits2-audio-path "models/amitaro/output.wav" --style-bert-vits2-output-file retrieved.wav
```

`--style-bert-vits2-audio-path` を指定すると音声合成の代わりに、サーバー上の WAV を既定の `GET /tools/get_audio?path=...` から取得します。古いサーバーが大文字 route を使う場合は `--style-bert-vits2-audio-target /tools/GetAudio` で切り替えられます。

音声生成と取得では、応答の `Content-Type: audio/wav` と RIFF/WAVE 形式の header を検証してから保存します。

Style-Bert-VITS2 の `/voice` が `text` query を再デコードする文字 encoding を受け付ける構成では、`--style-bert-vits2-encoding utf-8` のように指定できます。省略すると `encoding` は送信しません。

Style-Bert-VITS2 Editor API は汎用 `backend-api request --backend style-bert-vits2` から呼び出せます。Editor の既定 port は 8000 なので `--backend-port 8000` を指定し、`/api/version`、`/api/synthesis`、`/api/user_dict` などを選びます。JSON body を送る場合は `--request-json <json>` と `--request-content-type application/json` を指定してください。
Editor のモデル一覧は `models editor-list --backend style-bert-vits2` から取得できます。既定 port は 8000 で、既知の `TTSModelInfo` response schema を検証します。`--backend-host` と `--backend-port` で接続先を変更できます。
Editor の version は `editor version --backend style-bert-vits2` で取得できます。GET `/api/version` に固定し、共有 API pipeline が JSON string response を検証します。既定 port は 8000 です。
Editor の G2P は `editor g2p --backend style-bert-vits2 --prompt <text>`、テキスト正規化は `editor normalize --backend style-bert-vits2 --prompt <text>` で実行できます。`--prompt` が空なら `--prompt-file` を入力として読み、JSON request と既知の応答 schema を共有 API pipeline で検証します。既定 port は 8000 です。
Editor の音声合成は `editor synthesis --backend style-bert-vits2 --request-json <json> --style-bert-vits2-output-file <file>` で実行できます。JSON body には Editor の `SynthesisRequest` を指定します。複数行は `editor multi-synthesis` と `{"lines":[...]}` を使います。両 route は request schema と WAV response を検証してからファイルへ保存します。既定 port は 8000 です。
Editor の辞書一覧・追加・更新・削除にはそれぞれ `editor dictionary-list`、`editor dictionary-add`、`editor dictionary-update`、`editor dictionary-delete` を使います。追加・更新には `--request-json` の `surface`、`pronunciation`、`accent_type` と任意の `priority` を含む JSON が必要です。更新・削除には `--style-bert-vits2-editor-word-id <uuid>` が必要です。応答の UUID と status code、辞書 schema を検証します。既定 port は 8000 です。

Editor の `/api/version`、`/api/g2p`、`/api/normalize`、`/api/models_info`、`/api/user_dict` は既知の応答 schema を検証してから出力します。辞書は UUID を key に各 word record を value とする object です。`/api/synthesis` と `/api/multi_synthesis` は WAV の media type と RIFF/WAVE signature を検証し、user dictionary の作成・更新・削除は status code と UUID 応答を検証します。
JSON body を使う G2P/normalize、synthesis/multi-synthesis、辞書書込み routes は既知の必須 field と型を request 送信前に検証します。合成数値は有限値に限定し、`speed` は正数、mora tone は0または1を要求します。`silenceAfter` は複数行合成の最終行以外で使われ、その値だけ非負に制限します。複数行合成は1行以上必要です。合成言語は `JP`、`EN`、`ZH` を受け付け、辞書 priority は `0`〜`10` に制限します。辞書 UUID は canonical lowercase form を使います。

### ComfyUI (`comfyui`)

ComfyUI を起動し、API 用 workflow JSON をファイルに保存します。`--comfyui-prompt-file` にそのファイルを指定します。

```powershell
Hermit.exe generate --backend comfyui --comfyui-host localhost --comfyui-port 8188 --comfyui-prompt-file workflow.json --comfyui-output-directory output
```

workflow の入力画像は `--comfyui-upload-images name=path` 形式で登録できます。アップロード後のサーバー側ファイル名はマクロ変数 `name` として workflow の展開に使えます。複数の画像を指定する場合は値を複数渡します。

```powershell
Hermit.exe generate --backend comfyui --comfyui-prompt-file workflow.json --comfyui-upload-images source=images/source.png mask=images/mask.png
```

ComfyUI が返す生成ファイルは `--comfyui-output-directory` に保存されます。`--comfyui-preserve-subdirectories` を有効にするとサーバー側のサブディレクトリ構成を保ちます。

#### Queue と job

`queue` / `history` で実行待ち・完了済み workflow を確認し、`interrupt` / `free` で実行を制御します。`jobs`、`job`、`job-cancel`、`jobs-cancel` は job 状態の検索・取得・取消に使います。検索条件は `--comfyui-api-options` に渡します。

```powershell
Hermit.exe comfyui queue
Hermit.exe comfyui history --comfyui-api-options '{"max_items":100,"offset":0}'
Hermit.exe comfyui interrupt --comfyui-api-options '{"prompt_id":"prompt-id"}'
Hermit.exe comfyui jobs --comfyui-api-options '{"status":"pending,in_progress","limit":50}'
Hermit.exe comfyui job --comfyui-prompt-id "job-uuid"
Hermit.exe comfyui job-cancel --comfyui-prompt-id "job-uuid"
```

ComfyUI が標準 route に登録する `/api/` 別名を使う場合は `--comfyui-api-prefix api` を指定します。既定値 `legacy` は従来の route を使います。`comfyui events` も `/api/ws` へ接続します。`/api/jobs` や `/api/workflow_templates/...` のように元から `/api/` を含む HTTP 操作には prefix を重ねません。

```powershell
Hermit.exe comfyui history --comfyui-api-prefix api --comfyui-api-options '{"max_items":100,"offset":0}'
```

#### Workflow と node

`object-info` は node schema、`workflow-templates` は template 一覧を取得します。template JSON は `template-file` で保存できます。`default-workflow`、`prompt-status`、`i18n`、`web-ui` はそれぞれ既定 workflow、queue 状態、翻訳データ、UI を取得します。

```powershell
Hermit.exe comfyui object-info --comfyui-node-class "KSampler"
Hermit.exe comfyui workflow-templates
Hermit.exe comfyui template-file --comfyui-template-path "ExampleNode/example_workflows/sample.json" > sample.json
Hermit.exe comfyui default-workflow
Hermit.exe comfyui prompt-status
```

`subgraphs` は組み込み blueprint と custom-node の global subgraph index を取得し、`subgraph` は指定 ID の内容を取得します。`node-replacements` は旧 node ID から置換先 node への mapping を出力します。

```powershell
Hermit.exe comfyui subgraphs
Hermit.exe comfyui subgraph --comfyui-subgraph-id 0123456789abcdef
Hermit.exe comfyui node-replacements
```

#### Model と画像

`models`、`models-folder`、`embeddings`、`extensions`、`features`、`system-stats` はサーバー情報を取得します。実験的モデル API は `models-experimental`、`models-experimental-folder` で一覧を取得し、`model-preview` で WebP preview を保存できます。folder 名は単一 segment、preview filename は相対 slash-separated path とし、`.`、`..`、空 segment、backslash は拒否します。ComfyUI 側の preview route は v0.28.0 より前に path traversal 脆弱性があるため、修正済み server を使用してください。binary 応答は shell redirect で保存します。

```powershell
Hermit.exe comfyui models
Hermit.exe comfyui models-folder --comfyui-model-folder checkpoints
Hermit.exe comfyui models-experimental
Hermit.exe comfyui models-experimental-folder --comfyui-model-folder checkpoints
Hermit.exe comfyui model-preview --comfyui-model-folder checkpoints --comfyui-model-path-index 0 --comfyui-model-file model.safetensors > preview.webp
Hermit.exe comfyui system-stats
Hermit.exe comfyui upload-image --comfyui-upload-file images/input.png --comfyui-api-options '{"type":"input","subfolder":"references"}'
Hermit.exe comfyui view --comfyui-api-options '{"filename":"image.png","type":"output","subfolder":""}' > image.png
Hermit.exe comfyui view-metadata --comfyui-metadata-folder checkpoints --comfyui-api-options '{"filename":"model.safetensors"}'
```

`comfyui request` は標準 API、`--enable-assets` で有効化された Asset API、custom-node の HTTP route を method/path 指定で呼び出します。custom-node が登録する任意 route も呼び出せます。JSON body は `--comfyui-api-options`、multipart/form-data など任意 bytes は caller が body 全体を作って `--comfyui-api-body-file` と `--comfyui-api-content-type` で渡します。route の schema と動作は導入 node に依存します。追加 header は JSON map の `--http-headers` に指定し、binary response は `--comfyui-api-raw-response` で改行を付けず標準出力へ書きます。`--comfyui-api-prefix api` は未 prefix の request path に `/api` を付け、既に `/api/` で始まる route は二重 prefix にしません。`/user.css`、`/extensions/{name}/...`、`/templates/...`、`/docs/...`、frontend の static fallback など、`/api/` alias を持たない static/mounted path には既定の `legacy` を使い、入力 path をそのまま指定します。ComfyUI frontend-internal `/internal/...` sub-app routes も `/api/` alias を持たないため、`api` を選択していても `/internal/...` のまま送信します。これらは upstream が frontend 専用・非安定 API としているため、CLI の一般用途向け契約ではありません。

`/api/deploy/summary` と `/api/deploy/bundle` も呼び出せます。bundle 操作はインストール snapshot と model inventory を Comfy builder へ送信し、Bearer または `X-API-Key` 認証が必要です。ComfyUI の offline mode では利用できません。

`settings-get` は user settings 全体または `--comfyui-setting-id` の値を取得します。`settings-set` は setting 全体へ JSON object を merge するか、指定 key の JSON value を置換します。必要に応じて `--comfyui-user-id` を指定してください。

```powershell
Hermit.exe comfyui settings-get --comfyui-user-id example_user_id
Hermit.exe comfyui settings-get --comfyui-setting-id theme
Hermit.exe comfyui settings-set --comfyui-setting-id theme --comfyui-api-options '"dark"'
Hermit.exe comfyui settings-set --comfyui-api-options '{"theme":"dark"}'
```

```powershell
Hermit.exe comfyui request --comfyui-api-method GET --comfyui-api-path '/api/assets?tags_all=output&limit=20'
Hermit.exe comfyui request --comfyui-api-method POST --comfyui-api-path /api/assets/from-hash --comfyui-api-content-type application/json --comfyui-api-options '{"hash":"blake3:...","tags":["output"]}'
Hermit.exe comfyui request --comfyui-api-method GET --comfyui-api-path /api/assets/01234567-89ab-cdef-0123-456789abcdef/content --comfyui-api-raw-response > asset.bin
Hermit.exe comfyui asset-upload --comfyui-upload-file renders/image.png --comfyui-api-options '{"name":"image","tags":["output"],"user_metadata":{"workflow":"demo"}}'
Hermit.exe comfyui asset-list --comfyui-api-options '{"tags_all":["output"],"limit":50,"sort":"created_at","order":"desc"}'
Hermit.exe comfyui asset-get --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef
Hermit.exe comfyui asset-hash-exists --comfyui-asset-hash blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
Hermit.exe comfyui asset-content --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef > model.safetensors
Hermit.exe comfyui asset-content --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef --comfyui-api-options '{"disposition":"inline"}' > model.safetensors
Hermit.exe comfyui asset-tags --comfyui-api-options '{"prefix":"model_type","order":"name_asc","limit":50}'
Hermit.exe comfyui asset-tags-refine --comfyui-api-options '{"tags_all":["output"],"tags_any":["model_type:checkpoints","model_type:loras"],"name_contains":"model","limit":40}'
Hermit.exe comfyui asset-upload --comfyui-api-options '{"hash":"blake3:<existing-64-hex-hash>","tags":["output"]}'
Hermit.exe comfyui asset-create-from-hash --comfyui-api-options '{"hash":"blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","tags":["output"],"user_metadata":{"source":"hermit"}}'
Hermit.exe comfyui asset-update --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef --comfyui-api-options '{"name":"renamed-model","user_metadata":{"source":"hermit"}}'
Hermit.exe comfyui asset-tags-add --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef --comfyui-api-options '{"tags":["favorite"]}'
Hermit.exe comfyui asset-tags-remove --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef --comfyui-api-options '{"tags":["favorite"]}'
Hermit.exe comfyui asset-delete --comfyui-asset-id 01234567-89ab-cdef-0123-456789abcdef
Hermit.exe comfyui asset-seed --comfyui-api-options '{"roots":["output"],"wait":true}'
Hermit.exe comfyui asset-seed-status
Hermit.exe comfyui asset-seed-cancel
Hermit.exe comfyui asset-prune
Hermit.exe comfyui request --comfyui-api-method POST --comfyui-api-path /settings/theme --comfyui-api-prefix api --comfyui-user-id example_user_id --comfyui-api-content-type application/json --comfyui-api-options '"dark"'
```

Asset Export は非同期 API です。`--enable-assets` と認証済み ComfyUI user session が必要です。`asset-export` が task を作り、`asset-export-status` が状態と完了結果を検証します。result の `export_name` を使って URL を確認し、`asset-export-download` の ZIP bytes を shell redirect で保存します。Cookie などの認証情報は `--http-headers` で渡してください。

```powershell
Hermit.exe comfyui asset-export --comfyui-api-options '{"asset_ids":["01234567-89ab-cdef-0123-456789abcdef"],"naming_strategy":"preserve"}' --http-headers '{"Cookie":"session=..."}'
Hermit.exe comfyui asset-export-status --comfyui-task-id 4f1f3c6a-0d64-4ee5-86b0-5e558a4bf011 --http-headers '{"Cookie":"session=..."}'
Hermit.exe comfyui asset-export-url --comfyui-export-name comfy-export-2026-12-04-abcdef12.zip --http-headers '{"Cookie":"session=..."}'
Hermit.exe comfyui asset-export-download --comfyui-export-name comfy-export-2026-12-04-abcdef12.zip --http-headers '{"Cookie":"session=..."}' > assets.zip
```

`asset-hash-exists` は `--comfyui-asset-hash` に指定した `blake3:<64桁hex>` の存在を確認し、`{"exists":true}` または `{"exists":false}` を返します。`asset-get` は `--comfyui-asset-id` で UUID を指定して asset metadata を取得します。`asset-content` は同じ UUID で content bytes を標準出力へ出し、shell redirect で保存できます。content は既定で attachment disposition です。`--comfyui-api-options '{"disposition":"inline"}'` を指定すると inline disposition を要求します。`asset-tags` は任意の `prefix`、`limit`、`offset`、`order`、`include_zero` で tag 一覧を取得します。`asset-tags-refine` は `include_tags`、`exclude_tags`、`tags_all`、`tags_any`、`tags_none`、`name_contains`、`limit` で tag histogram を絞り込みます。新旧 alias の同時指定は拒否します。`asset-list` は `--enable-assets` で有効化された Asset API からタグ・名前・cursor/offset で絞り込みます。`asset-upload` も同じ Asset API を使います。既存 content hash が分かる場合は、例の hash placeholder を実在する値へ置き換えて file を省略できます。`tags` には `input`、`models`、`output` のいずれか1つを含め、`models` では `model_type:<folder>` も指定します。呼び出しごとに asset reference が作成されるため、再試行前に応答を確認してください。

`asset-create-from-hash` は ComfyUI に既に存在する content hash を参照して asset record を作ります。`--comfyui-api-options` には必須の `hash` と任意の `name`、`tags`、`user_metadata`、`mime_type`、`preview_id` を指定できます。

`asset-update` は `name`、`user_metadata`、`preview_id` を更新します。`asset-tags-add` / `asset-tags-remove` は `tags` 配列を使って tag を変更し、system-managed の `missing` と `preview` は指定できません。`asset-delete` は asset record を削除しますが、対応する content row とファイルは残ります。ほかの record が参照しない `preview` record は ComfyUI が削除する場合があります。

`asset-seed` は指定した storage root (`input` / `models` / `output`) の filesystem scan を開始します。`wait:true` を指定すると完了まで待ち、`asset-seed-status` は進捗を返し、`asset-seed-cancel` は実行中の scan を取り消します。`asset-prune` は root の外にある asset content を missing としてマークします。asset record やファイルを削除する操作ではありません。これらの操作にも ComfyUI の `--enable-assets` が必要です。

#### Users と userdata

`users` はユーザー情報を返します（応答は ComfyUI の multi-user 設定により異なります）。`user-create` は `username` を使った作成操作です。`userdata-list` は legacy file listing、`userdata-list-v2` は file / directory listing を返します。`userdata-get` / `put` / `move` / `delete` はファイル操作です。remote path は slash 区切りの相対パスで、path traversal は拒否されます。multi-user server では必要に応じて `--comfyui-user-id` を指定します。

```powershell
Hermit.exe comfyui users
Hermit.exe comfyui user-create --comfyui-api-options '{"username":"Example User"}'
Hermit.exe comfyui userdata-list-v2 --comfyui-api-options '{"path":"settings"}'
Hermit.exe comfyui userdata-get --comfyui-userdata-path settings/config.json --comfyui-user-id example_user_id > config.json
Hermit.exe comfyui userdata-put --comfyui-userdata-path settings/config.json --comfyui-upload-file config.json --comfyui-api-options '{"overwrite":true}'
```

`comfyui events` は WebSocket の text frame を JSON、binary frame を Base64 JSON として出力します。`--comfyui-event-count` の既定値 `0` は、接続を中断するまで受信を続けます。

```powershell
Hermit.exe comfyui events --comfyui-client-id "hermit-client" --comfyui-event-count 20
```

Agent package などの WebSocket route には `comfyui websocket` を使います。path は接続先 package の版に合わせて指定し、JSON object の text frame を送り、必要に応じて `--comfyui-api-websocket-send-binary-file` で raw binary frame をその後に送信して、指定数の frame を受信します。`--http-headers` と `--comfyui-user-id` は handshake header に使われます。Agent frontend の local self-hosted 接続で使う query token は `--comfyui-api-websocket-token` で渡せます。既存 query は保持され、token は URL query としてエンコードされます。既存の `comfyui events` と `/ws` の動作はそのままです。
ComfyUI Agent が有効な環境では、HTTP identity と saved-workflow index を `comfyui request` から、Agent event/CRDT socket を `comfyui websocket` から利用できます。local Agent の `POST /api/agent/owner` はアカウント切替時に前アカウント credential を扱う handoff endpoint です。接続先 package の版を確認し、credential をコマンド履歴へ直接記載しないでください。

```powershell
Hermit.exe comfyui request --comfyui-api-method GET --comfyui-api-path /api/agent/identity
Hermit.exe comfyui request --comfyui-api-method GET --comfyui-api-path /api/workflows
Hermit.exe comfyui websocket --comfyui-api-path /api/agent/events --comfyui-api-websocket-token '<local-agent-token>' --comfyui-api-websocket-send-binary-file frame.bin --comfyui-api-websocket-receive-count 5
```

```powershell
Hermit.exe comfyui websocket --comfyui-api-path /api/agent/events --comfyui-api-websocket-token '<local-agent-token>' --comfyui-api-websocket-send-binary-file frame.bin --comfyui-api-websocket-receive-count 5
```

## プロンプト、反復、マクロ

`text-generation-webui` / `koboldcpp` モードでは、既定で `--prompt-file prompt` の内容を読み、展開後のテキストを送信します。`--prompt` に値を直接渡すと、プロンプトファイルより直接指定した文字列が使われます。生成結果は `--output-file output` に追記されます。

マクロは `{{...}}` で囲みます。たとえば過去の出力から末尾 1024 トークンを取り込むには、prompt ファイルに次のように書きます。

```text
これまでの内容:
{{tail(file("output"), 1024)}}
```

`head` / `tail` などのトークン数指定関数は、`text-generation-webui` / `koboldcpp` の token-count API を使います。

たとえば、phase ごとの指示を prompt に埋め込み、複数回の生成を一つの実行で繰り返せます。出力ファイル名には反復番号を展開できます。

```text
検討段階: {{phase}}
これまでの生成結果:
{{tail(file("chapter.md"), 1024)}}
前の結果を踏まえ、この段階の観点から内容を発展させてください。
```

```powershell
New-Item -ItemType File -Force chapter.md | Out-Null
Hermit.exe generate --backend text-generation-webui --iteration-count 2 --iteration-phases outline draft revise --prompt-file prompt --output-file chapter.md
```

空の `chapter.md` を用意してから実行すると、各 phase の生成を同じファイルに追記し、次の phase は直近の最大1024 tokenを prompt に取り込みます。2回の反復で3 phaseずつを連続実行し、その履歴をファイルに残します。これにより shell loop や生成の都度の手動貼り付けなしで、段階的な生成を行えます。

日時や反復番号をファイル名に使うこともできます。

```powershell
Hermit.exe generate --backend text-generation-webui --iteration-count 3 --output-file "chapter-{{N}}-{{datetime}}"
```

式の構文、利用可能な変数と関数、ファイル処理上の注意は [マクロ言語仕様](docs/SPECIFICATION.md#マクロ言語) を参照してください。

`--iteration-phases` に複数の値を渡すと、各反復で phase ごとに処理します。`--paragraphs-file` を指定すると、段落ファイルのリストから phase を読み込みます。現在・前・次の phase は `{{phase}}`、`{{prev_phase}}`、`{{next_phase}}` で参照できます。

`--code-block-extract` を有効にすると、生成 Markdown 内の名前付きコードブロックを個別ファイルへ出力できます。コードブロック名 `stdout` の内容はファイルに保存せず標準出力へ出します。

## サーバープロセス制御

`server start` は実行ファイルを非同期に起動し、指定したhost/portへの接続で起動完了を確認します。接続確認の既定値は host `localhost`、port `5000`、最大60回、試行間隔1000 msです。

```powershell
Hermit.exe server start --executable koboldcpp.exe --arguments="--model models/model.gguf --port 5000" --ready-port 5000
```

`server stop` は `--executable` に指定した実行ファイル名またはフルパスに一致するプロセスを終了します。Windows、Linux、macOS に platform adapter を実装しています。Linux/macOS の動作確認は未完了です。

```powershell
Hermit.exe server stop --executable koboldcpp.exe
```

KoboldCpp の `/api/extra/shutdown` を呼び出して server を終了するには、対象 server の起動時に `--singleinstance` を指定し、Hermit を localhost から実行してください。この API は実際に server process を終了します。

```powershell
Hermit.exe server shutdown --backend koboldcpp
```

この公開 shutdown route は `--api-key` を受け付けません。

vLLM の token-in/token-out generation request を停止するには、応答または `X-Request-Id` から得た ID を指定します。endpoint は非同期で中断し、対象 ID の指定が必要です。

```powershell
Hermit.exe server abort-token-requests --backend vllm --vllm-server-abort-request-ids generate-tokens-42
```

この操作は `POST /inference/v1/abort_requests` を呼びます。token generation と同じ scale-out endpoint 設定が必要で、vLLM API key を設定している場合は Bearer 認証を使います。`--tokens-only` 起動時に限り、`--http-path /abort_requests` で API key 認証のない alias を明示的に選べます。この alias と `--api-key` は併用できません。既存の `server abort-requests` は開発用 endpoint で全 request または指定 ID を停止します。

## vLLM-Omni 画像生成

vLLM-Omni の `POST /v1/images/generations` は `images generate --backend vllm --request-json <json>` から呼び出せます。`prompt` は必須です。`n` は1〜10枚、`response_format` は `b64_json`（既定）または `file`、`output_format` は `png`（既定）/`jpeg`/`jpg`/`webp` を指定できます。`output_compression` は0〜100です。JSON 応答は選択した形式の base64 を検証して復号し、`--output-file` を基に形式に合う拡張子で保存します。複数画像には `-1`、`-2` などの連番を付けます。file 応答は1枚なら選択形式の画像、複数枚なら ZIP として保存します。`model`、`size`、`negative_prompt`、`num_inference_steps`、`guidance_scale`、`true_cfg_scale`、`seed` などの拡張 field は JSON のまま渡されます。モデルによって利用できる形式や parameter は異なります。既定 port は8000で、認証が必要な場合は `--api-key` を指定してください。reverse proxy の追加 header は `--http-headers` で渡せます。

```powershell
Hermit.exe images generate --backend vllm --model Qwen/Qwen-Image --request-json '{"prompt":"A small robot reading beside a window","n":2,"size":"1024x1024","seed":42}' --output-file robot.png
Hermit.exe images generate --backend vllm --request-json '{"prompt":"A blue square","response_format":"file"}' --output-file square.png
```

画像の concept segmentation は `images segment --backend vllm --input-image <file>` で実行できます。`--http-headers` で reverse proxy 用の追加 header を指定できます。`--request-json` には `prompt` または最大64件の `boxes`、対応する `box_labels`、0〜1の `score_threshold` / `mask_threshold`、`mask_format` (`png`/`rle`) を指定できます。応答の寸法・score・box・mask を検証した JSON を標準出力へ返します。PNG mask は base64 と PNG signature、RLE mask は size/counts 配列を検証します。SAM 3/3.1 など segmentation 対応モデルが必要です。既定 port は8000です。

画像編集は `images edit --backend vllm --request-json <json>` で実行できます。`prompt` は必須で、`--input-image` と任意の `--input-images` / `--input-mask`、または JSON の `url` を指定します。`--http-headers` で reverse proxy 用などの追加 header も指定できます。この option は vLLM の `images generate`、`segment`、`edit` で利用できます。`n` は1〜10、`output_format` は `png` (既定)/`jpg`/`jpeg`/`webp`、`output_compression` は0〜100です。JSON応答の画像数、base64、形式署名を検証し、`--output-file` を基に保存します。対応する multi-stage pipeline では `stream:true` を指定でき、AR text delta を標準出力へ出してから最終画像を保存します。SSE の最終画像と `[DONE]` も検証します。既定 port は8000です。

```powershell
Hermit.exe images segment --backend vllm --model facebook/sam3.1 --input-image taxi.png --request-json '{"prompt":"yellow taxi","mask_format":"rle"}'
```

## vLLM-Omni TTS と音声生成

音声生成（効果音・音楽・環境音など）は TTS と別の `audio generate --backend vllm` で実行できます。`--request-json` に必須 `input` と任意の `response_format`（wav/mp3/flac/pcm/opus）、`speed`（0.25〜4）、音声長・開始位置・negative prompt・guidance scale・推論 step 数・seed を指定します。応答の形式と非空バイナリ音声を検証して `--output-file` に保存します。利用可能な形式や追加パラメーターはモデルに依存します。

```powershell
Hermit.exe audio generate --backend vllm --model <model-id> --request-json '{"input":"A short rain ambience","response_format":"wav","audio_length":5}' --output-file rain.wav
```

vLLM-Omni の `POST /v1/audio/speech` は `speech create --backend vllm --request-json <json>` で利用できます。`input` は必須で、`--model` は任意です。`voice`、`task_type`、`language`、`instructions`、`ref_audio`、`ref_text`、`extra_params` などの JSON fields は vLLM-Omni にそのまま渡します。`response_format` は `wav`（既定）、`mp3`、`flac`、`pcm`、`opus` を受け付け、バイナリ音声応答を検証して `--output-file` に保存します。`stream_format:"audio"` は WAV/PCM raw audio stream を受け取り、ファイルに保存します。SSE (`stream:true` または `stream_format:"sse"`) は `speech.audio.delta` の Base64 音声を検証・復号し、`speech.audio.done` の usage と終端を確認して音声ファイルへ保存します。失敗 event や不正な Base64、token usage も検証します。既定 port は 8000 です。vLLM-Omni で TTS model を起動し、`--omni` を設定する必要があります。

vLLM-Omni Videos API は `videos create|create-sync|stream|stream-output|list|show|content|delete --backend vllm` で利用できます。job 操作と `videos segment|depth|bodies` は `--http-headers` で追加 HTTP header を指定できます。create は非同期 job JSON を返し、create-sync は MP4 を `--output-file` に保存します。`--request-json` には prompt などの通常 field を指定し、追加 file role は `--video-upload field=path` を繰り返して multipart upload します。list/show は job metadata を出力し、content は `--video-variant video` (既定、MP4) または `lidar` (NPZ) を保存します。show/content/delete は `--video-id` が必要です。job 実行・model capability は server/model に依存します。

動画内の概念を追跡するには `videos segment --backend vllm --input-video <file>` を使います。`--request-json` に `prompt`、最大16 distinct concept の `prompts` 配列、任意の `mask_video:true` と model-dependent `model` を指定します。Hermit は multipart upload と per-frame object ID、score、box、COCO uncompressed RLE mask、および要求した base64 MP4 mask video を検証して JSON を返します。入力は最大512 MiB/2048 frames です。vLLM-Omni と video segmentation 対応 model が必要です（公式資料では Transformers-format `facebook/sam3` を案内）。

動画の depth 推定は `videos depth --backend vllm --input-video <file> [--request-json <json>] [--model <id>] [--output-file <base>]` で実行します。`input_size`（14の倍数、14–1022）、`max_res`（正数または`-1`）、`frame_stride`（正数）、`colormap`（`grayscale` / `inferno`）、`return_depth` を JSON で指定できます。返却 MP4 は `<base>.mp4`、`return_depth:true` の raw depth NPZ は `<base>.npz` へ保存し、metadata と出力ファイル名を JSON で表示します。frame index、camera行列、MP4/NPZ signature を検証します。入力は最大512 MiB/2048 frames。Video Depth Anything と Depth Anything 3 で指定可能な項目やframe数の制約が異なるため、利用可能なmodelとruntime動作はserver側に依存します。

vLLM-Omni のライブ動画入力は `videos stream --backend vllm --video-stream-events-file <json>` で `/v1/video/chat/stream` を使います。イベントファイルは `video.frame`（JPEG/PNG の Base64 data、任意の `frame_id`）、任意の `audio.chunk`（16 kHz mono PCM16 の Base64 data）、`video.query`（質問 text）を含む JSON array です。複数 frame/query を順序通りに送れます。`--request-json` は `session.config` の設定 object、`--model` は任意の model 名です。`video.done` は Hermit が末尾に送り、応答 event は JSON Lines として標準出力に出します。Hermit は動画 file を frame 列へ decode しないため、JPEG/PNG の frame 列と任意 audio chunk は事前に event file へ用意してください。対象 model/deployment に依存します。

動画内の人物 body を推定するには `videos bodies --backend vllm --input-video <file> --video-frames-file <json> [--video-intrinsics-file <json>] [--model facebook/sam-3d-body-dinov3] [--output-file <base>]` を使います。frames JSON は各 `frame_index` と人物 `instances`（一意な整数 `id`、`box`、任意の COCO uncompressed RLE `mask`）を指定します。小さい JSON は `--request-json` の `frames` / `intrinsics` に直接渡せます。Hermit は multipart、frame/instance 上限、camera intrinsics、70 keypoint と MHR rig shape、必要時の vertices NPZ を検証します。`return_vertices:true` は `<base>.npz` へ保存し、basename の既定値は `output` です。API は利用者が渡した人物 box を処理し、人を自動検出しません。対応 checkpoint の SAM License は非 OSS で利用・配布条件を別途確認してください。入力動画は最大512 MiB/2048 framesです。

vLLM-Omni の動画生成ストリームは `videos stream-output --backend vllm --request-json <session-start> --output-file <file> [--video-output-controls-file <json>]` で `/v1/realtime/video` を使います。JSON は `prompt` を含む session 設定で、`--model` があれば model 名を上書きします。Hermit は `format: m4s` を指定し、`video.chunk_metadata` の直後の binary frame を byte length と照合して順番通り `.mp4` へ追記します。`error` event は JSON Lines として標準出力へ出した後、失敗理由を標準エラーへ表示して終了します。出力は連続した fragmented MP4 で、通常の progressive MP4 が必要な場合は外部 remux が必要です。イベント metadata は JSON Lines として標準出力へ出ます。control file は `video.start` 後の経過秒を示す `at` と、送信する `event` の array です。`session.playback`、model 依存の `session.interaction`、`session.ping`、最後の `session.stop` を指定でき、pacing 有効時は少なくとも1つの playback event が必要です。schedule は固定され、player の pause や実際の再生遅延には追従しません。対応 model と streaming output が有効な vLLM-Omni deployment が必要です。

```powershell
Hermit.exe videos stream --backend vllm --video-stream-events-file events.json --request-json '{"modalities":["text"]}' --model Qwen/Qwen3-Omni
Hermit.exe videos stream-output --backend vllm --request-json '{"prompt":"A serene lakeside sunrise","width":640,"height":384,"fps":16,"num_frames":99}' --model BestWishYsh/Helios-Distilled --output-file output.mp4
Hermit.exe videos create --backend vllm --request-json '{"prompt":"A red kite over a beach","seconds":4}' --video-upload input_reference=reference.png
Hermit.exe videos segment --backend vllm --input-video walk.mp4 --model facebook/sam3 --request-json '{"prompt":"person","prompts":["bicycle"],"mask_video":true}'
Hermit.exe videos depth --backend vllm --input-video walk.mp4 --model depth-anything/DA3-LARGE-1.1 --request-json '{"colormap":"inferno","frame_stride":2,"return_depth":true}' --output-file walk-depth
Hermit.exe videos bodies --backend vllm --input-video walk.mp4 --model facebook/sam-3d-body-dinov3 --video-frames-file people.json --output-file walk-bodies
Hermit.exe videos show --backend vllm --video-id <video-id>
Hermit.exe videos content --backend vllm --video-id <video-id> --output-file result.mp4
```

複数の文は `speech batch --backend vllm --request-json <json>` で一度に合成できます。1〜32件を `items` 配列に指定し、各項目で voice や形式を上書きできます。成功した音声は `--output-file` を基に `-0001.wav` のような連番ファイルへ保存し、JSON summary に各出力先と項目エラーを返します。部分失敗時も成功項目は保存し、終了コード1を返します。

```powershell
Hermit.exe speech create --backend vllm --model Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice --request-json '{"input":"Hello there.","voice":"vivian","language":"English"}' --output-file greeting.wav
Hermit.exe speech batch --backend vllm --model Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice --request-json '{"items":[{"input":"Hello there.","voice":"vivian"},{"input":"Goodbye."}],"language":"English"}' --output-file greeting
```

テキスト入力 WebSocket `/v1/audio/speech/stream` は `speech stream --backend vllm --prompt <text>` または `--prompt-file <file>` で利用できます。`--request-json` には `session.config` に渡す REST speech parameters を指定し、buffered/commitment 入力、sentence/clause 分割、PCM/WAV、binary `stream_audio` の設定を渡せます。`input.text` を UTF-8 code point boundary で送信し、`input.done` 後の `audio.start` / binary / `audio.done` lifecycle と `session.done` を検証します。音声 segment ごとにファイルへ保存し、複数 segment は連番を付けます。既定 port は8000で、vLLM-Omni と互換 TTS model が必要です。

```powershell
Hermit.exe speech stream --backend vllm --model Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice --prompt "Hello there." --request-json '{"voice":"vivian","language":"English","response_format":"wav"}' --output-file greeting.wav
```

vLLM-Omni の full-duplex Realtime session は `speech duplex --backend vllm` で利用できます。新規 session は `--model`、`--request-json` の session config object と `--websocket-send` の JSON events で開始します。server event は JSON Lines で出力され、各受信 sequence を `session.event_ack` で確認します。切断後は出力済みの `session_id`、最新 `resume_token`、最後に受信した `server_event_seq` を指定して `speech duplex --backend vllm --vllm-omni-duplex-session-id <id> --vllm-omni-duplex-resume-token <token> --vllm-omni-duplex-last-server-event-seq <n>` で再接続し、未受信 event の replay を受け取れます。再接続時は新しい session config や scripted client event を送りません。resume 成功時は更新された token も JSON Lines に出力されます。resume token は再接続資格情報なので、ログや共有出力では秘密情報として保護してください。`--vllm-omni-duplex-response-count` で `session.close` までの応答数を変更でき、既定 request timeout は600秒です。利用には vLLM-Omni duplex plugin と `session_mode: duplex` deployment、対応する Realtime model が必要です。実 audio device の入出力は行いません。

```powershell
Hermit.exe speech duplex --backend vllm --model Qwen/Qwen3-Omni --request-json '{"modalities":["text"]}' --websocket-send '{"type":"response.create","response":{"instructions":"Say hello."}}'
```

vLLM-Omni OpenPI robot-policy WebSocket は `robot-policy session --backend vllm` から利用できます。`--request-json` の `requests` 配列へモデル固有の observation を複数記載し、必要なら `{"endpoint":"reset"}` を挟みます。各 infer request には任意で `session_id`、`seed`、モデルが対応する場合は `sampling_params.n` も指定できます。`n` が2以上なら、応答 action array の先頭 batch 軸が要求数と一致することを検証します。接続時の `policy_server_config` と各 inference/reset response を JSON Lines で出力します。inference の action array は `[H,D]` / `[B,H,D]` として検証し、named action の各 component は同じ leading dimensions を持つ必要があります。handshake が通知する `action_horizon`、`max_action_horizon`、`action_dim`、`action_keys` と照合します。`action_space` は非空ラベルとして検証・出力しますが、response に対応 metadata がないため action と比較しません。shape capability がない場合のみ旧形式の1次元 vector を受け入れ、`default_action_horizon` は情報として扱います。数値 array は JSON 内で `{"__ndarray__":true,"dtype":"<f4","shape":[1],"data_base64":"AAAAAA=="}` の形にして、wire 上では NumPy marker mapping を含む binary MessagePack として送ります。official OpenPI client が ndarray field name を byte map key で符号化する形式も受信できます。reverse proxy 用の追加 header は `--http-headers` で指定できます。実際の observation key・shape・dtype はロードした policy に合わせてください。policy server 側の `policy_server_config` が必要で、各 binary payload は64 MiB以下です。

```powershell
Hermit.exe robot-policy session --backend vllm --request-json '{"requests":[{"prompt":"pick up the cup","state":{"__ndarray__":true,"dtype":"<f4","shape":[1],"data_base64":"AAAAAA=="}},{"endpoint":"reset"}]}' --api-key "api-token"
```

## 詳細資料

- [開発計画](docs/DEVELOPMENT_PLAN.md): 要求ごとの進捗、作業順、保留事項
- [技術仕様書](docs/SPECIFICATION.md): 実装済み CLI オプション、既定値、マクロ構文、ファイル処理、依存関係
- [バックエンド Web API 対応表](docs/BACKEND_WEB_API_COVERAGE.md): 対象 API の棚卸しと実装・テスト状況
- [課題一覧](docs/ISSUES.md): 既知課題の優先順位、状態、次アクション
- [ビルドとテストの手順](.agents/skills/hermit-build-test/SKILL.md)

## ライセンス

本プロジェクトは [MIT License](LICENSE) の下で提供されています。
