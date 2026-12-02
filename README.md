# Hermit

言語: 日本語 | [English](docs/README/en/README.md)

Hermit は、Windows 上で動作する C++20 の CLI アプリケーションです。テキスト・画像・音声の生成バックエンドをコマンドラインから利用し、プロンプトのテンプレート展開、反復実行、生成結果の保存を行います。

Hermit は AI backend の task command と汎用 HTTP API 呼び出しの両方を提供し、prompt 展開・反復・複数 modality の生成・成果物保存を一つの CLI から行えます。curl と同様に raw API request/stream にも対応し、さらに backend 固有の操作と生成 workflow を組み合わせます。Hermit の API/workflow 機能を広げながら curl と併用できる方針は [差別化・拡張戦略](docs/CURL_POSITIONING.md) にまとめています。

対象バックエンドは [text-generation-webui](https://github.com/oobabooga/text-generation-webui)、[KoboldCpp](https://github.com/LostRuins/koboldcpp)、[AUTOMATIC1111 Stable Diffusion WebUI](https://github.com/AUTOMATIC1111/stable-diffusion-webui)、[Style-Bert-VITS2](https://github.com/litagin02/Style-Bert-VITS2)、[ComfyUI](https://github.com/Comfy-Org/ComfyUI)、[LM Studio](https://lmstudio.ai/)、[llama.cpp server](https://github.com/ggml-org/llama.cpp/tree/master/tools/server)、[vLLM](https://github.com/vllm-project/vllm)、[Ollama](https://ollama.com/) です。Hermit が各バックエンドの全 API を扱えるわけではありません。対応操作と未対応範囲は [バックエンド API 対応表](docs/BACKEND_WEB_API_COVERAGE.md) で管理しています。

## 主な機能

- `tg` / `kc`、OpenAI 互換 API を持つ `lmstudio` / `llama-cpp` / `vllm`、Ollama 独自 API の `ollama` でテキストを生成し、Completions または Chat Completions の処理を選択できます。
- `sd` モードで Stable Diffusion WebUI に txt2img / img2img リクエストを送り、画像を保存できます。
- `sd-api` コマンドで Stable Diffusion WebUI の progress、interrogate、Extras、options、モデル一覧・更新、embedding/hypernetwork 作成・学習、memory/script/extension 情報、checkpoint 管理、任意 server control API と runtime OpenAPI route inventory を呼び出せます。`sd-api request` は method/path、JSON または file body、Content-Type、追加 header を指定でき、`sd-api stream` は HTTP 応答 chunk を逐次転送し、`sd-api websocket` は任意 route の WebSocket text/binary frame を扱います。Gradio では `sd-api gradio-info` で名前付き・番号付き endpoint schema を、`sd-api gradio-queue-status` で queue 状態を確認し、`sd-api gradio-startup-events` で startup callback の起動結果を取得し、`sd-api gradio` で dependency index または `api_name` と JSON 入力配列を指定して function を呼び出せます。
- `backend-api request|stream|handshake|websocket` で `tg`、`kc`、`sb`、`lmstudio`、`llama-cpp`、`vllm`、`ollama` の HTTP route と WebSocket を直接呼び出せます。method/path と JSON/raw body を指定でき、`stream` は SSE 等の応答 chunk を受信順に標準出力へ転送します。Style-Bert-VITS2 では `--sb-host` / `--sb-port` が既定接続先になり、`/openapi.json`、`/docs`、`/redoc` や独自 route を利用できます。例: `Hermit.exe backend-api request --backend sb --llm-api-path /openapi.json`。Text Generation Web UI の `speech transcribe --backend tg --llm-audio-file <audio-file>` は multipart request を自動生成し、language と optional Whisper model を指定できます。汎用 `backend-api request --backend tg --llm-api-path /v1/audio/transcriptions` は引き続き multipart body file と `multipart/form-data` Content-Type を受け付け、成功応答の `text` が文字列であることを検証します。`/v1/billing/usage` は応答に数値の `total_usage` を要求します。
- llama.cpp の OpenAI-compatible `/completions` と `/chat/completions` unversioned aliases も `backend-api stream` の SSE choice・usage・`[DONE]` 検証を利用できます。path の query string は保持されます。
- `sb` モードで Style-Bert-VITS2 に音声生成リクエストを送り、音声を保存できます。
- `cu` モードで ComfyUI の workflow を送信し、画像をアップロードして生成結果を保存できます。
- `{{...}}` 形式の式をプロンプトや対応するファイルパスで評価できます。ファイル読み込み、テキスト切り詰め、日時、乱数、環境変数、サブプロンプトなどの組み込み機能を利用できます。
- 複数回の反復、phase ごとの生成、名前付き Markdown コードブロックのファイル出力に対応します。
- 補助モードで PNG の生成パラメーターを抽出し、Windows 上でサーバープロセスを起動・終了できます。

公開マクロ言語は式を評価する機能です。代入文、`if` / `while` などの statement 構文は現在無効です。詳細な構文・組み込み関数・制約は [技術仕様書](docs/SPECIFICATION.md#マクロ言語) を参照してください。

## 必要な環境

- Windows x64
- Visual Studio の MSVC C++20 ビルド環境
- vcpkg と Visual Studio の MSBuild 連携
- vcpkg manifest が復元する Boost。テストをビルドする場合は Google Test も必要です。

Visual Studio の構成にはリポジトリ直下の `.vsconfig` を利用できます。vcpkg が利用可能で MSBuild 連携が済んでいれば、プロジェクトの manifest 設定に基づきビルド時に依存ライブラリが復元されます。必要な場合は vcpkg コマンドから一度連携を有効にします。

```powershell
vcpkg integrate install
```

Release x64 の差分ビルド例です。Visual Studio 18 を `vswhere.exe` で検索し、同一のコンソール内で開発環境を初期化して MSBuild を実行します。

```powershell
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$install = & $vswhere -products * -property installationPath | Where-Object { $_ -match '\\18\\' } | Select-Object -First 1
$devcmd = Join-Path $install 'Common7\Tools\VsDevCmd.bat'
$buildCommand = 'call "{0}" -arch=x64 -host_arch=x64 && where msbuild && msbuild .\Hermit.sln /m:1 /t:Build /p:VisualStudioVersion=18.0 /p:Configuration=Release /p:Platform=x64 /v:normal' -f $devcmd
cmd.exe /d /c $buildCommand
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
```

`Hermit.sln` にはアプリケーションとテストのプロジェクトが含まれます。通常は `/t:Build` を使い、クリーン状態が必要な場合に限って `/t:Rebuild` を使います。ビルド・テスト手順の詳細は [技術仕様書](docs/SPECIFICATION.md) と [Hermit build/test 手順](.agents/skills/hermit-build-test/SKILL.md) を参照してください。

## コマンドライン

オプションの完全な一覧は `Hermit.exe --help` で表示できます。コマンドを先に指定して実行します。

```powershell
Hermit.exe generate --backend tg --llm-host localhost --llm-port 5000 --llm-prompt-file prompt
```

HTTP 接続先を `https://` 付きで指定すると、公開 HTTP API と backend HTTP API は Windows の WinHTTP を使って HTTPS 接続します。例: `--llm-host https://ollama.com --llm-port 443`。証明書は Windows の通常の証明書検証に従います。WebSocket 接続先はこの HTTP transport の対象外です。

主な実行モードは次の通りです。

| モード | 用途 |
| --- | --- |
| `tg` | text-generation-webui でテキスト生成 |
| `kc` | KoboldCpp でテキスト生成 |
| `lmstudio` | LM Studio の OpenAI 互換 API でテキスト生成 |
| `llama-cpp` | llama.cpp server の OpenAI 互換 API でテキスト生成 |
| `vllm` | vLLM の OpenAI 互換 API でテキスト生成 |
| `ollama` | Ollama のネイティブ API でテキスト生成 |
| `sd` | AUTOMATIC1111 Stable Diffusion WebUI で画像生成 |
| `sb` | Style-Bert-VITS2 で音声生成 |
| `cu` | ComfyUI workflow の実行 |
| `extract-png-parameters` | PNG から生成パラメーターを抽出 |
| `create-process` / `terminate-process` | サーバープロセスの起動・終了 |

コマンドには `generate`、`backend-api request`、`models`、`responses`、`vertex-ai predict`、`decisions`、`rerank`、`pooling`、`classify`、`score`、`generative-score`、`cohere-embed`、`embeddings`、`tokenize`、`server`、`png` などがあります。オプション名は `--llm-api-options` のように小文字の kebab-case で統一し、INI では `llm-api-options = ...` の形式で同じ名前を使います。短縮形は `-h` のみです。旧 `--mode` とドット区切りオプションは受け付けません。詳しくは [CLI オプション一覧](docs/SPECIFICATION.md#実装済みコマンドラインオプション一覧) を参照してください。

OpenAI Responses API は `responses create --backend kc|lmstudio|llama-cpp|ollama` で呼び出せます。`--llm-api-options` に `model` と `input` を含む request JSON を渡します。通常は応答 JSON object を受け取り、`stream:true` の場合は受信した SSE bytes を標準出力へ逐次出力します。KoboldCpp は既定 port 5001 の `/v1/responses` を使い、`--llm-api-path /responses` で documented alias を選べます。llama.cpp では `responses count-tokens --backend llama-cpp` で Responses input、`chat-completions count-tokens --backend llama-cpp` で Chat Completions messages の生成前 token 数を取得できます。後者は `/v1/chat/completions/input_tokens` を使い、`--llm-api-path /chat/completions/input_tokens` で unversioned alias を選べます。llama.cpp の既定 versioned route は `--llm-api-path /responses` または `/responses/input_tokens` で非 versioned alias へ変更できます。llama.cpp は Responses input を Chat Completions request に変換するため、server-side response retrieval は提供しません。Ollama 対応は v0.13.3 以降の stateless API で、tools と reasoning を含む入力を渡せます。`previous_response_id` と `conversation` による stateful continuation は Ollama ではサポートされません。

LM Studio の Responses では `tools` に function または Remote MCP tool を指定できます。Remote MCP を使う場合は LM Studio の Developer settings で有効にしてください。Hermit は MCP call/result を含む応答 JSON をそのまま返します。function tool の実行は呼び出し側が行います。

Ollama の `responses compact` は `/v1/responses/compact` に会話 input を送り、summary と保持する履歴を含む `compaction` item を受け取ります。返された `encrypted_content` は後続の Responses input に含めて Ollama へ渡します。Ollama 固有の compaction payload は CLI では解釈・再構成せず、そのまま標準出力へ返します。

```powershell
Hermit.exe responses create --backend kc --llm-api-options '{"model":"koboldcpp/model","input":"Hello"}'
Hermit.exe responses create --backend lmstudio --llm-api-options '{"model":"openai/gpt-oss-20b","input":"Hello"}'
Hermit.exe responses create --backend llama-cpp --llm-api-options '{"model":"local-model","input":"Hello","extra_params":{"min_p":0.05}}'
Hermit.exe responses create --backend ollama --llm-api-options '{"model":"qwen3:8b","input":"Hello","tools":[{"type":"function","name":"lookup","parameters":{"type":"object","properties":{}}}]}'
Hermit.exe responses compact --backend ollama --llm-api-options '{"model":"qwen3:8b","input":[{"type":"message","role":"user","content":"Hello"}]}'
Hermit.exe responses count-tokens --backend llama-cpp --llm-api-options '{"model":"local-model","input":"Hello"}'
Hermit.exe chat-completions count-tokens --backend llama-cpp --llm-api-options '{"model":"local-model","messages":[{"role":"user","content":"Hello"}]}'
```

streaming の場合は次のように `stream:true` を指定します。

```powershell
Hermit.exe responses create --backend kc --llm-api-options '{"model":"koboldcpp/model","input":"Hello","stream":true}'
Hermit.exe responses create --backend lmstudio --llm-api-options '{"model":"openai/gpt-oss-20b","input":"Hello","stream":true}'
Hermit.exe responses create --backend llama-cpp --llm-api-options '{"model":"local-model","input":"Hello","stream":true}'
Hermit.exe responses create --backend ollama --llm-api-options '{"model":"qwen3:8b","input":"Hello","stream":true}'
```

SSE bytes を加工せず標準出力へ逐次書き込みます。tool 実行および response lifecycle は [バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md) に記載の通り未対応です。

LM Studio の native stateful chat API は `lmstudio-chat create` で呼び出せます。追加の generation、MCP integration、stateful follow-up 等の公式 field を `--llm-api-options` で指定できます。`stream:true` は native named SSE events を byte 単位で標準出力へ逐次出力し、イベント名と JSON type、`chat.start` から `chat.end` までの stream 完了、最終 result を検証します。stream 中の `error` event は出力後に command failure として扱います。

```powershell
Hermit.exe lmstudio-chat create --backend lmstudio --llm-api-options '{"model":"ibm/granite-4-micro","input":"Hello"}'
Hermit.exe lmstudio-chat create --backend lmstudio --llm-api-options '{"model":"ibm/granite-4-micro","input":"Hello","stream":true}'
Hermit.exe lmstudio-chat create --backend lmstudio --llm-api-options '{"model":"ibm/granite-4-micro","input":"Continue","previous_response_id":"resp_..."}'
```

Ollama native chat は `ollama-chat create` で tool definitions と tool-call history を含む `/api/chat` request を送り、assistant message と function arguments を保持した JSON response または NDJSON stream を返します。`stream:true` を含めると NDJSON records の schema と終端 chunk を検証しながら各 record をそのまま標準出力へ転送します。API key は Bearer authorization として送ります。アプリケーション側で tool を実行し、その結果を `role: "tool"` message として次の会話に渡せます。

```powershell
Hermit.exe ollama-chat create --backend ollama --llm-api-options '{"model":"qwen3","messages":[{"role":"user","content":"weather in Tokyo"}],"tools":[{"type":"function","function":{"name":"get_weather","parameters":{"type":"object","properties":{"city":{"type":"string"}},"required":["city"]}}}]}'
```

Ollama Cloud の利用履歴と残高は `usage show` / `balance show` で確認できます。既定接続先は `https://ollama.com:443` で、API key が必要です。usage は `range` (`24h`、`7d`、`30d`)、`scope` (`self`、`team`)、`group_by=model` を指定できます。Team usage は team admin の API key が必要です。応答 JSON を検証してから標準出力へ返します。

ローカル Ollama server に記録された account は `account show --backend ollama` で確認できます。署名済み状態では profile JSON、未署名では Ollama Connect 用 `signin_url` を含む JSON を返します。`account signout --backend ollama` はローカル server の認証済み account を Ollama Cloud から切断します。この2操作は server の credential を使うため、`--llm-api-key` は送信しません。

Ollama blob は小文字16進数64桁の `sha256:<digest>` を使います。GGUF や safetensors からモデルを作るときは、各ファイルを `blobs create` で登録し、そのファイル名と digest の対応を `/api/create` の `files` object に含めます。以下は GGUF 1ファイルの例です。

```powershell
Hermit.exe account show --backend ollama
Hermit.exe account signout --backend ollama
$blobFile = ".\model.gguf"
$digest = (Get-FileHash $blobFile -Algorithm SHA256).Hash.ToLowerInvariant()
$fileName = Split-Path -Leaf $blobFile
Hermit.exe blobs create --backend ollama --ollama-blob-digest "sha256:$digest" --llm-api-body-file $blobFile
$files = @{}
$files[$fileName] = "sha256:$digest"
$createOptions = @{ model = "my-gguf-model"; files = $files; stream = $false } | ConvertTo-Json -Compress
Hermit.exe models create --backend ollama --llm-model-action-options $createOptions
```

分割 GGUF や safetensors では各ファイルを同様に登録し、元のファイル名と digest の組をすべて `files` に含めます。blob の存在確認だけを行う場合は `blobs exists --backend ollama --ollama-blob-digest sha256:<digest>` を使えます。

Ollama web API は `web search` と `web fetch` で使用できます。既定の `--ollama-web-target hosted` は API key と HTTPS を使って Ollama cloud を直接呼び出します。`--ollama-web-target local` は Ollama local server のサインイン済みアカウントを使い、API key を送らず experimental route (`/api/experimental/web_search`、`/api/experimental/web_fetch`) を呼び出します。local の接続先は既定で `http://localhost:11434`、`--llm-host` / `--llm-port` で変更できます。search は `--ollama-web-query` と 1～10 の `--ollama-web-max-results` (default 5)、fetch は `--ollama-web-url` を受け取り、結果 schema を検証して JSON を返します。

Ollama の OpenAI-compatible embeddings route は `embeddings create --backend ollama --llm-embedding-target /v1/embeddings` で選べます。既定の native `/api/embed` と別の response schema を検証します。KoboldCpp の embeddings model は `embeddings create --backend kc --llm-model <model> --llm-embedding-input <text...>` から利用できます。既定 route `/api/embed` は Ollama schema、`--llm-embedding-target /v1/embeddings` は OpenAI schema を検証します。native `/api/extra/embeddings` も `--llm-embedding-target` で選べ、単一の入力文字列と任意の boolean `truncate` を受け付けます。既定 port は 5001 で、サーバーに embeddings model のロードが必要です。

```powershell
Hermit.exe web search --backend ollama --llm-api-key "$env:OLLAMA_API_KEY" --ollama-web-query "latest Ollama release" --ollama-web-max-results 5
Hermit.exe web fetch --backend ollama --llm-api-key "$env:OLLAMA_API_KEY" --ollama-web-url "https://ollama.com"
Hermit.exe web search --backend ollama --ollama-web-target local --ollama-web-query "latest Ollama release"
Hermit.exe web fetch --backend ollama --ollama-web-target local --ollama-web-url "https://ollama.com"
```

```powershell
Hermit.exe usage show --backend ollama --llm-api-key "$env:OLLAMA_API_KEY" --ollama-usage-range 30d --ollama-usage-group-by model
Hermit.exe balance show --backend ollama --llm-api-key "$env:OLLAMA_API_KEY"
```

公式仕様: [usage](https://docs.ollama.com/api/cloud-usage)、[balance](https://docs.ollama.com/api/balance)、[API key](https://docs.ollama.com/cloud/api)。

Anthropic Messages API は `messages create --backend lmstudio|tg|vllm|llama-cpp|ollama` で利用できます。既定 port は TG が 5000、LM Studio が 1234、vLLM が 8000、llama.cpp が 9931、Ollama が 11434 です。TG は `model` を省略するとロード中の model を使い、LM Studio、vLLM、llama.cpp、Ollama は model を必須とします。TG と LM Studio は `x-api-key`、vLLM、llama.cpp、Ollama は `Authorization: Bearer` で API key を送信します。Ollama では `anthropic-version: 2023-06-01` を既定で付け、`--llm-api-headers` で指定した同名 header はその値を使います。Ollama のローカル server は API key を無視し、Ollama Cloud は Bearer 認証を使います。Ollama は Anthropic Messages API の一部を実装しており、未対応の `tool_choice`、`metadata`、prompt cache fields は拒否します。TG の JSON 応答では `stop_reason`、`stop_sequence`、非負の token usage と text/thinking/tool-use content block を検証します。token count route はありません。`stream:true` の場合は Anthropic SSE event をそのまま逐次出力し、TG では event envelope、block lifecycle、message terminal event を検証します。vLLM と llama.cpp の prompt token count は `messages count-tokens --backend vllm|llama-cpp` で取得できます。

```powershell
Hermit.exe messages create --backend lmstudio --llm-api-options '{"model":"ibm/granite-4-micro","max_tokens":128,"messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe messages create --backend lmstudio --llm-api-options '{"model":"ibm/granite-4-micro","max_tokens":128,"messages":[{"role":"user","content":"Hello"}],"stream":true}'
Hermit.exe messages create --backend tg --llm-api-key "api-token" --llm-api-options '{"max_tokens":128,"messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe messages create --backend vllm --llm-api-key "api-token" --llm-api-options '{"model":"Qwen/Qwen3-8B","max_tokens":128,"messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe messages count-tokens --backend vllm --llm-api-key "api-token" --llm-api-options '{"model":"Qwen/Qwen3-8B","messages":[{"role":"user","content":"Hello"}]}'
Hermit.exe messages count-tokens --backend llama-cpp --llm-api-key "api-token" --llm-api-options '{"model":"local-model","messages":[{"role":"user","content":"Hello"}]}'
```

Jev (TypeSafe AI) System One endpoint は decision model ID と `state`、ID付き `questions` を JSON で指定します。

```powershell
Hermit.exe systemone create --backend lmstudio --llm-api-options '{"model":"decision-model","state":"I was charged twice.","questions":{"angry":{"type":"noul","instructions":"Is the customer angry?"}}}'
```

vLLM は同じ route path で独自の `state`/question-ID keyed contract を提供します。`systemone create --backend vllm` は choice、noul、score questions、任意の multimodal fields、joint reads を指定できます。対応する read strategy を持つ vLLM model が必要です。

vLLM の batch chat endpoint は複数 conversation を一度に送信します。streaming、tools は対象外です。

vLLM の Decisions API は `decisions create --backend vllm` から利用できます。`--llm-api-options` に model、文字列または text-only message input、predicate/choice/score の質問配列を JSON で渡すと、質問ごとの判定結果と確率を含む response を出力します。実行には Decisions 対応モデルが必要です。LM Studio の同名 API は既存の `--backend lmstudio` で利用できます。

```powershell
Hermit.exe decisions create --backend vllm --llm-api-options '{"model":"Qwen/Qwen3-0.6B","input":"The package arrived damaged.","questions":[{"type":"predicate","name":"damaged","instructions":"Is the item damaged?"}]}'
```

```powershell
Hermit.exe batch-chat create --backend vllm --llm-api-options '{"model":"Qwen/Qwen2.5-1.5B-Instruct","messages":[[{"role":"user","content":"Capital of France?"}],[{"role":"user","content":"Capital of Japan?"}]]}'
```

vLLM の rerank endpoint は query に対する候補文書の relevance score と順位を返します。`results` の `index` は入力順の位置、`relevance_score` は順位付け score です。text または API が受け付ける multimodal `query` / `documents` を `--llm-api-options` で指定できます。Hermit は `--llm-api-path` に `/rerank`、`/v1/rerank`、`/v2/rerank` のいずれかを指定して route を選びます（既定は `/v1/rerank`）、request fields を保持して response schema を検証します。

```powershell
Hermit.exe rerank create --backend vllm --llm-api-options '{"model":"BAAI/bge-reranker-base","query":"capital of France","documents":["Brasilia is the capital of Brazil.","Paris is the capital of France."],"top_n":2}'
Hermit.exe rerank create --backend vllm --llm-api-path /v2/rerank --llm-api-options '{"model":"BAAI/bge-reranker-base","query":"capital of France","documents":["Brasilia is the capital of Brazil.","Paris is the capital of France."],"top_n":2}'
```

llama.cpp の rerank operation は `--rerank` または `--reranking` を有効にしたサーバーで利用できます。Jina 形式の `documents` と TEI 形式の `texts` を受け付け、JSON object/配列それぞれの結果形式を検証します。既定 route は `/reranking` で、`/rerank`、`/v1/rerank`、`/v1/reranking` も選択できます。multimodal query/document は対応 reranker model と server 設定が必要です。

```powershell
Hermit.exe rerank create --backend llama-cpp --llm-api-options '{"model":"BAAI/bge-reranker-v2-m3","query":"capital of France","documents":["Brasilia is the capital of Brazil.","Paris is the capital of France."],"top_n":2}'
Hermit.exe rerank create --backend llama-cpp --llm-api-options '{"query":"capital of France","texts":["Brasilia is the capital of Brazil.","Paris is the capital of France."],"return_text":true}'
```

vLLM の `/pooling` は model の task に応じた sequence または token 単位の出力を返します。出力の `data` は任意の入れ子 JSON なので、Hermit は形を変えずに返します。`/classify` は各入力の label、確率ベクトル、class 数を返します。どちらも model/task の対応はロードした model と vLLM の版に依存します。

```powershell
Hermit.exe pooling create --backend vllm --llm-api-options '{"model":"intfloat/e5-small","input":["first text","second text"],"task":"token_embed"}'
Hermit.exe classify create --backend vllm --llm-api-options '{"model":"jason9693/Qwen2.5-1.5B-apeach","input":["Loved the new café","This update broke everything"]}'
```

vLLM score は `/score` と `/v1/score` の両方を利用でき、`queries`/`documents` の各組に対する score と index を検証します。Cohere Embed v2 形式の `/v2/embed` は texts、base64 image URI、または混在 `inputs` と float/binary/ubinary/base64 出力を扱います。可用な task と出力形式は vLLM の版・ロードした model に依存します。

```powershell
Hermit.exe score create --backend vllm --llm-api-options '{"model":"BAAI/bge-reranker-v2-m3","queries":"capital of France","documents":["Brasilia","Paris"]}'
Hermit.exe score create --backend vllm --llm-api-path /v1/score --llm-api-options '{"model":"BAAI/bge-reranker-v2-m3","queries":"capital of France","documents":["Brasilia","Paris"]}'
Hermit.exe generative-score create --backend vllm --llm-api-options '{"model":"Qwen/Qwen3-0.6B","query":"Is this city the capital of France?","items":["Paris","London"],"label_token_ids":[9454,2753]}'
Hermit.exe render create --backend vllm --llm-api-path /v1/chat/completions/render --llm-api-options '{"model":"Qwen/Qwen3-32B","messages":[{"role":"user","content":"Describe this image."}],"max_tokens":32}'
Hermit.exe derender create --backend vllm --llm-api-path /v1/chat/completions/derender --llm-api-options '{"generate_response":{"outputs":[{"token_ids":[123,456]}],"output_mode":"tokens"},"prompt_tokens":12,"prompt_token_ids":[11,12],"chat_request":{"messages":[{"role":"user","content":"hello"}]}}'
Hermit.exe cohere-embed create --backend vllm --llm-api-options '{"model":"Snowflake/snowflake-arctic-embed-m-v1.5","input_type":"query","texts":["hello","world"],"embedding_types":["float","binary"]}'
```

`generative-score create` は vLLM の CausalLM で各 item の後続 label token 確率を比べます。token ID は利用モデルの tokenizer で取得して `label_token_ids` に指定してください。応答の各得点と item 数を検証します。

`render create` は `--llm-api-path` で completion、chat completion、Anthropic Messages、stateless Responses render を選び、生成前処理を token-in request にします。Messages render は `parse_context` を含む追加 fields を保持し、後続の derender で使えます。`derender create` は token 出力と元 request context を OpenAI 互換 response に戻します。multimodal payload を含む render response の追加 fields はそのまま保持します。vLLM の標準 server では `--enable-scale-out` が必要で、render と generation server は同じ model/tokenizer/template/preprocessing 設定を使ってください。現行 Rust frontend では Messages/Responses render と chat/completion derender が未実装 (501) です。derender は現在非 streaming 専用です。streaming は chunk ごとの `stream_state` を要するため、汎用 raw endpoint に渡すだけでは同等の処理になりません。

llama.cpp server の `server slots --backend llama-cpp` は `GET /slots` から slot ごとの処理状態を取得します。応答の `id` と `is_processing` を検証し、追加の runtime fields は保持して JSON 出力します。endpoint は通常有効で、server の `--no-slots` で無効化できます。`--llm-api-key` があれば Bearer token を送信します。

`slot-cache save|restore|erase --backend llama-cpp` は server 側の `--slot-save-path` 内に slot prompt cache を保存・復元・消去します。`--llm-slot-id` で slot を選び、save/restore では `--llm-slot-cache-file` を指定します。router mode では `--llm-model` で対象モデルを選択してください。モデルが同じ `--slot-save-path` を共有する場合は、重複しないファイル名を使用してください。

```powershell
Hermit.exe slot-cache save --backend llama-cpp --llm-slot-id 0 --llm-slot-cache-file "task-a.bin"
Hermit.exe slot-cache restore --backend llama-cpp --llm-slot-id 0 --llm-slot-cache-file "task-a.bin" --llm-model "catalog/model"
Hermit.exe slot-cache erase --backend llama-cpp --llm-slot-id 0
```

llama.cpp の native `POST /completion` は `completion create --backend llama-cpp --llm-api-options <json>` で呼び出します。上流の同一 handler alias `/completions` は `--llm-api-path /completions` で選択できます。`/v1/completions` と異なり、文字列・token 列・複数 prompt・multimodal prompt と llama.cpp 固有の生成 options を受け取ります。JSON に `"stream":true` を含めると SSE を逐次出力します。server が multimodal をサポートするか、対応するモデル・起動設定かは環境により異なります。

```powershell
Hermit.exe completion create --backend llama-cpp --llm-api-options '{"prompt":"Write a short greeting.","n_predict":64}'
Hermit.exe completion create --backend llama-cpp --llm-api-options '{"prompt":"Write one line.","n_predict":32,"stream":true}' --llm-conversation-id "task-123"
```

`--llm-conversation-id` を付けた native streaming completion は、開始時に `X-Conversation-Id` を送信し、後から `stream-session resume` で `/v1/stream` に再接続できます。`--llm-stream-offset` は SSE 応答の byte offset です。保持済みデータの範囲外や期限切れ ID は server がエラーを返すことがあります。`stream-session lookup` は `conversation_ids` 配列を `--llm-api-options` で指定して状態を照会し、`stream-session cancel` は指定 ID を停止・破棄します。

```powershell
Hermit.exe stream-session resume --backend llama-cpp --llm-conversation-id "task-123" --llm-stream-offset 128
Hermit.exe stream-session lookup --backend llama-cpp --llm-api-options '{"conversation_ids":["task-123"]}'
Hermit.exe stream-session cancel --backend llama-cpp --llm-conversation-id "task-123"
```

llama.cpp の native `POST /infill` は `infill complete --backend llama-cpp --llm-api-options <json>` で呼び出します。`input_prefix` と `input_suffix` の間にコードを補完し、任意で `prompt`、`input_extra`（ファイル名と追加コード文脈）、通常の generation options を指定できます。`stream:true` は SSE を逐次出力します。モデルが FIM prefix/suffix/middle token を持つ必要があり、対応しないモデルでは server が unsupported error を返します。router mode は body の `model` field で対象モデルを選択できます。

```powershell
Hermit.exe infill complete --backend llama-cpp --llm-api-options '{"model":"code-model","input_prefix":"int add(int a, int b) { return ","input_suffix":"; }","n_predict":24}'
Hermit.exe infill complete --backend llama-cpp --llm-api-options '{"input_prefix":"let value = ","input_suffix":";","stream":true}'
```

llama.cpp と Ollama の OpenAI-compatible speech synthesis は `speech create --backend llama-cpp|ollama --llm-api-options <json>` で使えます。llama.cpp は既定の `POST /v1/audio/speech` に加え、`--llm-api-path /audio/speech` で unversioned alias を選べます。`input` は必須です。Ollama では `model` または `--llm-model` が必要で、入力は4096文字まで、`voice` は文字列、`speed` は `1` のみです。llama.cpp の `voice` は文字列または `{"id":"..."}` です。両 backend は `response_format` の `wav`（既定）/`pcm` と `stream_format:audio` を受け付けます。Ollama の `instructions` と `mp3`/`opus`/`aac`/`flac` は現行 server handler で拒否されます。WAV/PCM の binary response を `--llm-output-file` に保存し、拡張子を省略した場合は `.wav` / `.pcm` を補います。stream_format を指定するとサーバー側で逐次生成しますが、Hermit は HTTP 応答完了後にファイルへ保存します。Ollama endpoint は 0.40.8 で追加され、音声は16-bit 24 kHz mono、speed は1固定です。

llama.cpp native `POST /tts` は `--llm-api-path /tts` で選択できます。JSON の `input`/`prompt`、speaker reference、`lang`、raw prompt、sampling/generation fields、`wav`/`pcm`/`pcm16` を指定でき、PCM file upload を含む multipart request は `--llm-api-body-file` と `--llm-api-content-type` で渡します。audio response は `--llm-output-file` に保存します。

llama.cpp の Vertex AI predict compatibility は `vertex-ai predict --backend llama-cpp --llm-api-options <json>` で呼び出します。標準 route は `/predict`、port は 9931 です。`instances` array では各要素に `@requestFormat`（例 `chatCompletions`、`responses` または登録済み API path）を指定し、応答の `predictions` 数を検証します。直接の chat request は OpenAI chat response を返します。単一 instance の `stream:true` は SSE を逐次出力します。llama-server 側で `AIP_MODE=PREDICTION` が必要です。route は `AIP_PREDICT_ROUTE` で変更でき、Hermit では同じ path を `--llm-api-path` に指定します。Vertex AI が設定する `AIP_HTTP_PORT` と一致する場合は `--llm-port` も指定してください。

KoboldCpp native `POST /api/extra/tts` は `speech create --backend kc --llm-api-options <json>` から利用できます。JSON には必須の `input` と任意の `voice`、`speaker_wav`、`speaker_json`、`instructions`、`language`、`seed`、`reference_text` を指定できます。既定は WAV、`response_format:mp3` または `use_mp3:true` で MP3 を選び、バイナリ応答を `--llm-output-file` に保存します（拡張子省略時は形式に応じて補完）。既定 port は 5001 です。

XTTS 互換 `POST /tts_to_audio` も `speech create --backend kc --llm-api-path /tts_to_audio --llm-api-options <json>` から利用できます。JSON は必須の `text` と任意の `speaker_wav`、`language` を含み、`response_format:mp3` で MP3 を指定します。既定は WAV です。応答をバイナリ音声として検証し、`--llm-output-file` へ保存します。XTTS route は KoboldCpp の password を要求しません。

利用可能な KoboldCpp TTS voice は `speech speakers --backend kc` で取得できます。既定では `GET /api/extra/speakers_list` の JSON string array を返します。`--llm-api-path /v1/audio/voices` または `/audio/voices` で OpenAI 互換 route、`--llm-api-path /speakers_list` または `/speakers` で XTTS 互換 route を選べます。OpenAI 互換応答は `{"status":"ok","voices":[...]}`、XTTS `/speakers` は speaker object の JSON array です。各 endpoint の公開 response JSON をそのまま返し、API password は不要です。

KoboldCpp の music API は `music prepare|generate|transcribe --backend kc` で利用できます。prepare は caption / lyrics / duration と generation options を JSON で渡し、生成プランを標準出力へ返します。そのプランは `music generate` の `--llm-api-body-file` から読み込めます。inline JSON を使う場合は `--llm-api-options` に指定します。生成された WAV（既定）または `response_format:mp3` / `use_mp3:true` の MP3 は `--llm-output-file` に保存します。`music transcribe` は `--llm-audio-file` を multipart upload し、`text` と `abc` を含む JSON を出力します。いずれも既定 port は 5001 です。

```text
Hermit.exe music prepare --backend kc --llm-api-options '{"caption":"A calm piano piece","duration":30}' > plan.json
Hermit.exe music generate --backend kc --llm-api-body-file plan.json --llm-output-file music
Hermit.exe music transcribe --backend kc --llm-audio-file music.wav
```

```powershell
Hermit.exe speech create --backend ollama --llm-api-options '{"model":"tts-model","input":"Hello there.","voice":"af_heart"}' --llm-output-file greeting
Hermit.exe speech create --backend llama-cpp --llm-api-options '{"model":"tts-model","input":"Hello there.","voice":"female"}' --llm-output-file greeting
Hermit.exe speech create --backend llama-cpp --llm-api-options '{"input":"Hello","response_format":"pcm","stream_format":"audio"}' --llm-output-file greeting.pcm
Hermit.exe speech create --backend llama-cpp --llm-api-path /tts --llm-api-options '{"prompt":"Hello","response_format":"pcm16","seed":42}' --llm-output-file greeting.pcm
Hermit.exe speech create --backend llama-cpp --llm-api-path /audio/speech --llm-api-options '{"input":"Hello"}' --llm-output-file greeting.wav
Hermit.exe speech create --backend kc --llm-api-options '{"input":"Hello","voice":"kobo","response_format":"mp3"}' --llm-output-file greeting
Hermit.exe speech create --backend kc --llm-api-path /tts_to_audio --llm-api-options '{"text":"Hello","speaker_wav":"kobo","language":"en"}' --llm-output-file xtts-greeting.wav
```

llama.cpp の OpenAI-compatible `POST /v1/audio/transcriptions` は `speech transcribe --backend llama-cpp` で実行できます。音声ファイル単体ではなく、`file` と任意の `model` / `language` / `prompt` / `response_format` field を含む multipart body 全体を `--llm-api-body-file` に指定してください。`--llm-api-content-type` には同じ body の boundary を含めます。標準 route に加えて `--llm-api-path /audio/transcriptions` で route alias を選べます。JSON 応答は `text` field を検証し、他の応答形式は内容をそのまま標準出力へ出します。

KoboldCpp の native `POST /api/extra/transcribe` は `speech transcribe --backend kc --llm-audio-file <wav|mp3|flac>` で利用できます。Hermit が multipart `file` upload を生成し、`--llm-api-options` には任意の `language` と `prompt` string を指定できます。応答は JSON の string `text` field を検証します。既定 port は 5001 です。

```powershell
Hermit.exe speech transcribe --backend llama-cpp --llm-api-body-file transcription-form.bin --llm-api-content-type 'multipart/form-data; boundary=HermitBoundary'
```

同じ Realtime transcription API は `speech realtime-transcribe` で PCM16 mono 音声ファイルから利用できます。`--llm-audio-file` に little-endian PCM raw bytes、`--llm-realtime-sample-rate` に 8000〜192000 Hz を指定します。Hermit は session の作成・format 設定を確認してから約100 ms単位で音声を送り、受信した transcript delta を標準出力へ逐次表示します。入力音声は WAV header なしの PCM16 mono で、サンプルレートは指定値と一致させてください。利用には llama.cpp Realtime transcription と音声対応モデルが必要です。

```powershell
Hermit.exe speech realtime-transcribe --backend llama-cpp --llm-audio-file speech.pcm --llm-realtime-sample-rate 16000
```

vLLM の Realtime transcription は `speech realtime-transcribe --backend vllm` で利用できます。`--llm-model` に Realtime 対応 ASR model、`--llm-audio-file` に WAV header を含まない little-endian PCM16 mono 16 kHz 音声を指定します。Hermit は WebSocket `/v1/realtime` へ接続し、`session.created` 後に model を設定し、音声を chunk 単位で送り、受信した `transcription.delta` を標準出力へ逐次表示します。`--llm-realtime-sample-rate` は省略でき、指定する場合は `16000` 固定です。利用には `vllm[audio]` と Realtime 対応 model が必要です。

```powershell
Hermit.exe speech realtime-transcribe --backend vllm --llm-model mistralai/Voxtral-Mini-4B-Realtime-2602 --llm-audio-file speech-16khz.pcm --llm-api-key "api-token"
```

reasoning control を有効にして開始した llama.cpp の chat completion は、SSE 応答の `id` を指定して `reasoning_end` を送ると reasoning block を終了できます。completion がすでに終了した場合も server は成功または理由を含む JSON を返すため、その結果を標準出力へ出します。

```powershell
Hermit.exe chat-control reasoning-end --backend llama-cpp --llm-api-options '{"id":"chatcmpl-123","action":"reasoning_end"}'
```

`apply-template create --backend llama-cpp --llm-api-options <json>` は chat の `messages` を読み込まれたモデルの chat template で単一の prompt 文字列へ変換します。推論は実行しないため、生成前に prompt を確認・加工してから native `/completion` へ渡せます。router mode では request JSON の `model` で対象モデルを選べます。

```powershell
Hermit.exe apply-template create --backend llama-cpp --llm-api-options '{"model":"catalog/model","messages":[{"role":"user","content":"Hello"}]}'
```

llama.cpp server の `loras list --backend llama-cpp` は読み込み済み LoRA adapter と ID、path、global scale を取得します。router mode では `--llm-model` で対象モデルを指定してください。`loras set` は ID ごとの global scale を更新し、scale `0` またはリストからの除外で adapter を無効化できます。`set` は single-model server で使用してください。router の共通 POST proxy は JSON body の `model` で転送先を選ぶ一方、LoRA endpoint は配列 body を要求するため、router 経由では契約が両立しません。server 起動時に adapters を `--lora` で読み込んでください。生成 request に `lora` field がある場合は、その request 内の設定が global scale より優先されます。

```powershell
Hermit.exe loras list --backend llama-cpp
Hermit.exe loras list --backend llama-cpp --llm-model "catalog/model"
Hermit.exe loras set --backend llama-cpp --llm-api-options '[{"id":0,"scale":0.35},{"id":1,"scale":0}]'
```

llama.cpp の Prometheus metrics は `server metrics --backend llama-cpp` で標準出力へ取得できます。server 起動時に `--metrics` が必要です。router mode ではモデル ID を `--llm-model` で指定してください。single-model server では `--llm-model` は省略できます。

llama.cpp server の実行特性は `server properties --backend llama-cpp` で確認できます。生成時の既定値、slot 数、対応 modality、sleep 状態などを含む `/props` JSON を検証して出力し、追加 metadata も保持します。router mode では `--llm-model` を指定してください。GET は通常 read-only で、`--props` の起動設定は変更操作を有効化するときにだけ必要です。応答には model path や chat template も含まれることがあるため、共有ログへ出力する前に内容を確認してください。

```powershell
Hermit.exe server metrics --backend llama-cpp
Hermit.exe server metrics --backend llama-cpp --llm-model "catalog/model"
Hermit.exe server properties --backend llama-cpp --llm-model "catalog/model"
```

llama.cpp server の任意 tools と MCP を有効にした構成では、`backend-api` を使って tool 一覧・呼び出しと background task を扱えます。task は `exec_shell_command` の `background` request または `/tools/tasks` で開始し、events SSE で進捗を購読し、output route から offset 指定で取得、DELETE route で停止できます。これらは Llama Chat 内部向けの条件付き API で、上流が将来変更・削除する可能性があります。Hermit は request/response を汎用 transport で転送します。

```powershell
Hermit.exe backend-api request --backend llama-cpp --llm-api-method GET --llm-api-path /tools
Hermit.exe backend-api request --backend llama-cpp --llm-api-method POST --llm-api-path /tools/tasks --llm-api-options '{"conv_id":"chat-1","from_exec_id":3}'
Hermit.exe backend-api stream --backend llama-cpp --llm-api-method GET --llm-api-path '/tools/tasks/events?conv_ids=chat-1'
Hermit.exe backend-api request --backend llama-cpp --llm-api-method GET --llm-api-path '/tools/tasks/output?conv_id=chat-1&id=3&from=0'
Hermit.exe backend-api request --backend llama-cpp --llm-api-method DELETE --llm-api-path '/tools/tasks?conv_id=chat-1&id=3'
```

vLLM の `loras list` は `/v1/models` の一覧を返し、ロード済み adapter を確認できます。`loras load` と `loras unload` は `/v1/load_lora_adapter` と `/v1/unload_lora_adapter`、`loras sagemaker-load` と `loras sagemaker-unload` は SageMaker 互換の `/adapters` route を使います。alias 用 JSON は既存の `lora_name` / `lora_path` field を指定し、Hermit が `name` / `src` へ変換します。サーバー側で `--enable-lora` と `VLLM_ALLOW_RUNTIME_LORA_UPDATING=True` が必要です。動的ロードは信頼された環境に限定してください。`/adapters` は vLLM の API key 保護対象外なので、API key だけでは保護されません。外部の認証・アクセス制御を併用してください。

`server weight-checker --backend vllm --llm-server-weight-checker-options <json>` は `checksum`、`reset`、`compare` を実行します。checksum の結果を保存し、weight transfer 後に `compare` へ `baseline` を渡すと rank ごとの weight 一致を確認できます。`reset` はモデルの全 weight をゼロにする破壊的な操作です。実行前に generation を pause し、完了後に確実に weight を復元してください。`/weight_checker` は開発 mode のみで、vLLM `--api-key` の保護対象外です。API key 以外のアクセス制御を併用し、レイテンシーに敏感なサーバーでは checksum を実行しないでください。

```powershell
Hermit.exe server weight-checker --backend vllm --llm-server-weight-checker-options '{"action":"checksum"}'
Hermit.exe server weight-checker --backend vllm --llm-server-weight-checker-options '{"action":"compare","baseline":{"dp0:pp0:pcp0:tp0:layer.weight":"0000000000000000000000000000000000000000000000000000000000000000"}}'
```

`health check --backend vllm` は liveness (`GET /health`)、`health ready --backend vllm` は generation readiness (`GET /health_generate`) を確認します。readiness は GPU probe を実行する場合があり、失敗時は HTTP 503 を返します。これらは vLLM の API key が保護しない route です。Hermit は 2xx を成功、非 2xx を失敗として扱います。readiness の詳細な JSON body が必要な場合は `backend-api request` で route を直接呼び出してください。

vLLM の expert-parallel fault recovery は `server fault-tolerance-apply --backend vllm --llm-api-options '{"instruction":"retry","request_id":"round-001"}'` で各 participating engine に同一の新しい request ID を送って開始し、`server fault-tolerance-status --backend vllm` を各 engine で polling します。status が全 engine `healthy` になるまで traffic を戻さないでください。両操作は `--enable-fault-tolerance`、`--enable-expert-parallel`、`--all2all-backend nixl_ep|deepep_low_latency` が必要です。`scale_down` は `params.removed_dp_ranks` を指定し、`--enable-eplb`、十分な redundant expert slots と checkpoint access も必要です。`params.abort` は boolean です。 `server version --backend vllm` は実行中 server の `/version` JSON を検証して返し、`server load --backend vllm` は `/load` から現在の `server_load` を取得します。`server metrics --backend vllm` は Prometheus 形式の `/metrics` を取得します。`server kv-event-sources --backend vllm` は `/kv_event_sources` から DP rank ごとの KV event publisher 設定を返します。engine core のない render-only server では空 object です。この route は内部 endpoint/topic を含む可能性があり、vLLM `--api-key` の保護対象外なので、外部 access control で制限してください。`server tokenizer-info --backend vllm` は `/tokenizer_info` の tokenizer configuration JSON を返します。後者の route は server 起動時に `--enable-tokenizer-info-endpoint` が必要で、chat template や tokenizer 設定を含む機微情報を公開する可能性があります。`server info --backend vllm` は `/server_info?config_format=json` から vLLM 設定と実行環境情報を取得します。この route は `VLLM_SERVER_DEV_MODE=1` の場合だけ利用でき、設定や environment value に秘密情報が含まれる可能性があるため、共有ログへ出力する前に内容を確認してください。`server pause|resume|is-paused|weight-info|world-size|is-sleeping|sleep|wake-up|release-kv-cache|reset-prefix-cache|reset-mm-cache|reset-encoder-cache|start-profile|stop-profile|init-weight-transfer|start-weight-update|start-draft-weight-update|update-weights|finish-weight-update|set-weight-version|shutdown-weight-transfer|abort-requests --backend vllm` は開発モードの control/introspection API を呼び出します。`is-sleeping` は `/is_sleeping` から engine の sleep 状態を取得し、server 起動時に `--enable-sleep-mode` が必要です。`weight-info` は `/weight_info` から最新の確定済み weight version の JSON object を取得し、`world-size` は `/get_world_size?include_dp=true` から data parallelism を含む worker 数を取得します。`--llm-server-world-size-include-dp false` を指定すると `include_dp=false` で data parallelism を除いた値を取得します。これらの route は `--api-key` が保護するパス prefix の外にあり、API key だけではアクセス制御されません。`pause` の既定 mode は upstream と同じ `abort` で、実行中 request を中断します。`--llm-server-pause-mode wait` は実行中 request の完了を待ち、`keep` は pause 中も request を queue し resume 後に継続します。`server sleep` は `POST /sleep?level=1&mode=abort&reset_connector=true` を呼び、`--llm-server-sleep-level` (0〜2) と `--llm-server-sleep-mode` (abort/wait/keep) で sleep 動作を指定します。level 1 は weights を CPU へ退避し KV cache を破棄します。`server wake-up` は既定ですべての memory tag を復帰し、`--llm-server-wake-up-tags` で weights、kv_cache、scheduling の一部だけを復帰できます。`server release-kv-cache` は level 0 sleep 完了後に KV cache の物理 memory を解放します。`server reset-prefix-cache` は `POST /reset_prefix_cache` で prefix cache を reset し、`--llm-server-reset-running-requests` で running request の preempt、`--llm-server-reset-external-cache` で external connector cache の reset を指定します。blocks が保持されている間は `success:false` を返すことがあります。`server reset-mm-cache` と `server reset-encoder-cache` はそれぞれ `/reset_mm_cache` と `/reset_encoder_cache` を POST し、multimodal processor cache と encoder output cache を無効化します。encoder cache は weight 更新後の stale embedding 再利用を防ぐ用途です。両 route は `VLLM_SERVER_DEV_MODE=1` 専用で、API key の保護対象外です。`server checkpoint-prepare|checkpoint-status|checkpoint-restore --backend vllm` は process checkpoint lifecycle の POST/GET routes を呼び出します。prepare の drain mode は `--llm-server-checkpoint-mode` (`wait`、`abort`、`keep`) で指定し、status は準備中503・prepared 200・failure 500 の state JSON を返します。server 起動時に `--enable-sleep-mode` が必要で、prepare 後は restore まで新規推論が retryable error になります。 `server ping --backend vllm` は SageMaker health check を GET し、`--llm-api-method POST` で POST に切り替えられます。`server invocations --backend vllm --llm-api-options <json>` は JSON inference request を `/invocations` へ POST し、model task に応じた vLLM response をそのまま返します。 SageMaker session/custom attributes や adapter routing 用の header は `--llm-api-headers` で渡せます。`server scale-elastic-ep --backend vllm --llm-server-elastic-ep-options <json>` で正の `new_data_parallel_size` と任意の正の `drain_timeout` (既定120秒) を渡し、`server is-scaling-elastic-ep --backend vllm` で進捗 metadata を取得できます。SageMaker および Elastic EP routes は `--api-key` で保護されないため、外部の認証と route 制限が必要です。scale は vLLM の Elastic EP/EPLB 構成が有効なモデルで利用してください。`server start-profile` / `stop-profile` は vLLM profiler を開始・停止します。開始時の任意の `profiler_kwargs` などは `--llm-server-profile-options` に JSON object で渡します。これらは server 起動時に profiler が有効な場合だけ利用できます。`server init-weight-transfer`、`start-weight-update`、`start-draft-weight-update`、`update-weights`、`finish-weight-update`、`set-weight-version`、`shutdown-weight-transfer` は vLLM の weight-transfer HTTP lifecycle を呼びます。`start-draft-weight-update` はserver に configured speculative draft model がある場合、次の `update-weights` をその draft model に向けます。init/update の `init_info` / `update_info`、finish の任意 `weight_version` と `set-weight-version` の必須 `new_version` は `--llm-server-weight-transfer-options` に API body 形式の JSON object で指定します。version label は generation を pause した状態で更新してください。weight tensor 自体は HTTP JSON body ではなく、設定された NCCL/IPC 等の transport と trainer の並行処理で転送するため、これらの操作単独では重みを送信しません。`update-weights` の途中で失敗した場合、server は更新途中の状態になり得ます。すべて `VLLM_SERVER_DEV_MODE=1` が必要で、信頼できる trainer/server 間だけで使ってください。`server abort-requests` は既定で `{}` を送り全 in-flight request を中断し、`--llm-server-abort-request-ids` を指定すると対象を限定します。この control route は開発モード専用で、API key の path prefix 保護外です。これらの sleep/control routes は `VLLM_SERVER_DEV_MODE=1` と `--enable-sleep-mode` が必要で、共有環境へ公開しないでください。metrics は upstream が公開する観測データをそのまま標準出力へ出すため、Prometheus scrape や保存へパイプできます。vLLM Rust frontend では tokenizer-info endpoint が未実装の場合があり、その HTTP error はそのまま失敗として報告します。

```powershell
Hermit.exe health check --backend vllm
Hermit.exe health ready --backend vllm
```

```powershell
Hermit.exe loras list --backend vllm --llm-api-key "api-token"
Hermit.exe loras load --backend vllm --llm-model-action-options '{"lora_name":"sql-adapter","lora_path":"/models/sql-adapter"}' --llm-api-key "api-token"
Hermit.exe loras unload --backend vllm --llm-model-action-options '{"lora_name":"sql-adapter"}' --llm-api-key "api-token"
Hermit.exe loras sagemaker-load --backend vllm --llm-model-action-options '{"lora_name":"sql-adapter","lora_path":"/models/sql-adapter"}' --llm-api-key "api-token"
Hermit.exe loras sagemaker-unload --backend vllm --llm-model-action-options '{"lora_name":"sql-adapter"}' --llm-api-key "api-token"
```

Text Generation Web UI の moderations endpoint は `moderations create` で使えます。`input` に文字列または文字列配列を指定してください。

```powershell
Hermit.exe moderations create --backend tg --llm-api-options '{"input":"Example text to classify"}'
```

Text Generation Web UI の画像生成は `images generate` で利用できます。`prompt` は必須です。API の任意パラメーターは JSON のまま渡せます。応答の `created` と `data`、各画像の `b64_json` または `url` を検証して JSON を出力します。

```powershell
Hermit.exe images generate --backend tg --llm-api-options '{"prompt":"A blue square","size":"512x512","steps":20,"response_format":"b64_json"}'
```

KoboldCpp の OpenAI-compatible `POST /v1/images/generations` は同じ `images generate` command で利用できます。`prompt` は必須で、`response_format` は `b64_json` のみです。KoboldCpp は `n` の値によらず画像を1枚返すため、Hermit は base64 PNG を検証して `--llm-output-file` へ保存します。拡張子を省略した場合は `.png` を補完します。認証 password はこの endpoint では使われません。既定 port は 5001 です。

```powershell
Hermit.exe images generate --backend kc --llm-api-options '{"prompt":"A blue square","size":"512x512","n":1}' --llm-output-file image
```

Text Generation Web UI の API 稼働状態は `health check` で確認できます。API key を指定した場合は Bearer token で送信します。

```powershell
Hermit.exe health check --backend tg
Hermit.exe health check --backend llama-cpp
Hermit.exe health check --backend ollama
```

llama.cpp server の `health check --backend llama-cpp` は public な `GET /health` を呼び出します。`--llm-api-path /v1/health` で同じ handler の versioned alias を選択できます。モデル準備中は HTTP 503 を失敗として扱い、準備完了時は `status: ok` の JSON を出力します。この route には API key を送りません。

Ollama の `health check --backend ollama` は `GET /` を呼び出し、HTTP 成功と本文 `Ollama is running` を確認します。既定 port は `11434` です。

Text Generation Web UI の生成を停止する API は `generation stop`、次 token の logits 取得は `logits get`、chat request の整形済み prompt 取得は `chat-prompt create` で呼び出せます。後者2つは公式 request JSON を `--llm-api-options` に指定します。

```powershell
Hermit.exe generation stop --backend tg
Hermit.exe logits get --backend tg --llm-api-options '{"prompt":"Hello","top_logits":10}'
Hermit.exe chat-prompt create --backend tg --llm-api-options '{"messages":[{"role":"user","content":"Hello"}]}'
```

現在ロードされている Text Generation Web UI モデルと LoRA 名は `models info` で取得できます。

```powershell
Hermit.exe models info --backend tg
```

Text Generation Web UI のモデルを admin API からロード・アンロードできます。load は `model_name` が必要です。`--llm-admin-key` を優先し、未指定なら `--llm-api-key` を送ります。

```powershell
Hermit.exe models load --backend tg --llm-model-action-options '{"model_name":"ExampleModel","args":{"n_gpu_layers":8}}' --llm-admin-key "admin-token"
Hermit.exe models unload --backend tg --llm-admin-key "admin-token"
```

Text Generation Web UI の LoRA も admin API から一覧取得、ロード、アンロードできます。load は `lora_names` 配列を指定します。

```powershell
Hermit.exe loras list --backend tg --llm-admin-key "admin-token"
Hermit.exe loras load --backend tg --llm-model-action-options '{"lora_names":["style-a"]}' --llm-admin-key "admin-token"
Hermit.exe loras unload --backend tg --llm-admin-key "admin-token"
```

未対応の HTTP API route は `backend-api request` で呼び出せます。例えば LM Studio Responses API は次のように実行します。

```powershell
Hermit.exe backend-api request --backend lmstudio --llm-api-method POST --llm-api-path /v1/responses --llm-api-options '{"model":"openai/gpt-oss-20b","input":"Hello"}'
Hermit.exe backend-api stream --backend tg --llm-api-method POST --llm-api-path /v1/chat/completions --llm-api-options '{"model":"loaded-model","messages":[{"role":"user","content":"Hello"}],"stream":true}' --llm-api-key "api-token"
Hermit.exe backend-api stream --backend vllm --llm-api-method POST --llm-api-path /v1/chat/completions --llm-api-options '{"model":"Qwen/Qwen3-8B","messages":[{"role":"user","content":"Hello"}],"stream":true,"stream_options":{"include_usage":true,"continuous_usage_stats":true}}' --llm-api-key "api-token"
Hermit.exe backend-api request --backend ollama --llm-api-method GET --llm-api-path "/debug/pprof/goroutine?debug=1"
Hermit.exe backend-api handshake --backend kc --llm-api-path /ws
Hermit.exe backend-api websocket --backend vllm --llm-api-path /v1/realtime --llm-api-ws-send '{"type":"session.update","model":"asr-model"}' '{"type":"input_audio_buffer.append","audio":"<base64-pcm16-16khz-mono>"}' '{"type":"input_audio_buffer.commit","final":true}' --llm-api-ws-receive-count 4
```

Ollama server は Go runtime の pprof も HTTP server に登録します。利用可能な profile 一覧や goroutine stack は `GET /debug/pprof/` と `/debug/pprof/goroutine?debug=1` から取得でき、profile/trace は binary response として標準出力へ出ます。

`--llm-api-body-file` で raw/multipart body、`--llm-api-content-type` で Content-Type、`--llm-api-headers` で追加 header を指定できます。`request` は応答全体を出力し、`stream` は SSE 等の response chunk を受信順に出力します。Text Generation Web UI、KoboldCpp、vLLM、Ollama、LM Studio、llama.cpp の OpenAI-compatible `/v1/completions` と `/v1/chat/completions` は JSON POST の `stream:true` を確認し、choice/usage SSE schema と `[DONE]` 終端を検証します。Chat Completions では `tool_calls` と legacy `function_call` の delta index、function 名、部分 arguments の型も検証し、分割された引数を含めて元 bytes をそのまま出力します。tool 実行と会話履歴への反映は caller が行います。KoboldCpp が stream 内で `finish_reason: "error"` または error object を返した場合は、その chunk を出力してから command を失敗終了します。`stream_options.include_usage` を指定した場合は終端前の usage-only frame を必須にし、`continuous_usage_stats` は include_usage が true のとき各 chunk の usage を確認します。元の event bytes はそのまま出力します。他の streamed events は raw のまま転送し、生成テキストや会話履歴へ変換しません。`handshake` は WebSocket Upgrade のみを確認し、normal close を送って終了します。`websocket` は JSON object を表す text frame を複数送信し、`--llm-api-ws-receive-count` で指定した数の frame を順に出力します。受信 binary frame は `{"type":"binary","data":"<base64>"}` として出力します。Realtime の音声は 16 kHz mono PCM16 を Base64 化し、`session.update`、`input_audio_buffer.append`、`input_audio_buffer.commit` を送ります。PCM 音声の取得・再標本化・エンコードは外部で行ってください。operation inventory は [バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md) を参照してください。

Text Generation Web UI の音声 transcription は multipart body に `file` field と音声ファイルを含め、必要なら `language` と Whisper `model` fields を加えます。画像生成には `/v1/images/generations` へ prompt や size 等の JSON body を送ります。

Text Generation Web UI の transcription は `speech transcribe --backend tg` で実行できます。音声ファイルを指定すると Hermit が multipart `file` を作り、`--llm-model` を省略した場合は Whisper `model` に `tiny` を指定します。`--llm-api-options` は optional form fields（例: `language`）を JSON object で渡します。応答は `{ "text": "..." }` JSON として検証します。

```powershell
Hermit.exe backend-api request --backend tg --llm-api-method POST --llm-api-path /v1/audio/transcriptions --llm-api-body-file transcription-form.bin --llm-api-content-type 'multipart/form-data; boundary=hermit-boundary' --llm-api-key "api-token"
Hermit.exe speech transcribe --backend tg --llm-audio-file speech.wav --llm-api-options '{"language":"ja"}' --llm-api-key "api-token"
Hermit.exe backend-api request --backend tg --llm-api-method POST --llm-api-path /v1/images/generations --llm-api-content-type application/json --llm-api-options '{"prompt":"blue square","size":"512x512","steps":4}' --llm-api-key "api-token"
```

vLLM の音声 transcription と translation は `speech transcribe|translate --backend vllm` から実行できます。`--llm-audio-file` で音声ファイル、`--llm-model` で server にロードされた model を指定します。`--llm-api-options` は `language`、`prompt`、`response_format`、`temperature`、`to_language` などの追加 form fields を JSON object で渡します。`file` と `model` は Hermit が multipart に追加します。`timestamp_granularities` 配列は multipart field を複数生成します。JSON 応答は `text` と optional な `language`、`task`、`duration` を検証し、verbose JSON の segment/word 情報を保持します。text response もそのまま出力します。文字起こしで `stream:true` を指定すると、通常の `json` response format は `transcription.chunk` の SSE choice/delta/usage、`[DONE]` を検証しながら受信 bytes を逐次出力します。`response_format:diarized_json` では segment delta、speaker metadata、final event、`[DONE]` を検証します。翻訳も `stream:true` で Chat Completions 形式の SSE chunks と `[DONE]` を検証しながら逐次出力でき、`stream_include_usage` と `stream_continuous_usage_stats` を multipart form fields で指定できます。音声形式、翻訳先言語、sampling option の対応は model により異なり、vLLM audio extra が必要です。

Ollama の OpenAI-compatible 音声 transcription と translation は `speech transcribe|translate --backend ollama` で実行します。音声ファイルと `--llm-model` を指定すると multipart `file` / `model` を作り、`--llm-api-options` の `language`、`prompt`、`response_format`、`temperature`、`timestamp_granularities` などを追加します。translation は `to_language` を指定できます。`json` / `verbose_json` 応答では `text` と任意の segment/word metadata を検証し、`text` / `srt` / `vtt` 応答はそのまま出力します。transcription と translation の両方で `stream:true` を指定すると、SSE の `transcript.text.delta` と `transcript.text.done` を検証しながら受信 chunk を逐次標準出力へ流します。translation endpoint は Ollama v0.40.12 以降です。

```powershell
Hermit.exe speech transcribe --backend ollama --llm-audio-file speech.wav --llm-model gemma3n --llm-api-options '{"language":"ja","response_format":"verbose_json"}'
Hermit.exe speech transcribe --backend ollama --llm-audio-file speech.wav --llm-model gemma3n --llm-api-options '{"stream":true}'
Hermit.exe speech translate --backend ollama --llm-audio-file speech.wav --llm-model gemma3n --llm-api-options '{"to_language":"ja"}'
```

```powershell
Hermit.exe speech transcribe --backend vllm --llm-audio-file speech.wav --llm-model openai/whisper-large-v3-turbo --llm-api-options '{"language":"ja","response_format":"verbose_json"}' --llm-api-key "api-token"
Hermit.exe speech transcribe --backend vllm --llm-audio-file speech.wav --llm-model openai/whisper-large-v3-turbo --llm-api-options '{"stream":true}' --llm-api-key "api-token"
Hermit.exe speech transcribe --backend vllm --llm-audio-file meeting.wav --llm-model OpenMOSS-Team/MOSS-Transcribe-Diarize --llm-api-options '{"response_format":"diarized_json","stream":true}' --llm-api-key "api-token"
Hermit.exe speech translate --backend vllm --llm-audio-file speech.wav --llm-model openai/whisper-large-v3 --llm-api-options '{"language":"it","stream":true}' --llm-api-key "api-token"
Hermit.exe speech translate --backend vllm --llm-audio-file speech.wav --llm-model nvidia/canary-1b-v2 --llm-api-options '{"language":"ja","to_language":"en"}' --llm-api-key "api-token"
Hermit.exe backend-api request --backend vllm --llm-api-method POST --llm-api-path /v1/audio/transcriptions --llm-api-body-file transcription-form.bin --llm-api-content-type 'multipart/form-data; boundary=vllm-boundary' --llm-api-key "api-token"
```

KoboldCpp の docs・metadata・UI GET route（例 `/api`、`/props`、`/.well-known/serviceinfo`、`/manifest.json`）も `backend-api request --backend kc --llm-api-method GET --llm-api-path <path>` で取得できます。`/ws` は次の WebSocket handshake command で接続し、frame を送受信せずに切断します。

```powershell
Hermit.exe backend-api handshake --backend kc --llm-api-path /ws
```

KoboldCpp の legacy `/request` は `{text,max}` を Bearer password 付き POST で送ります。A1111 の schedulers・LoRA・upscaler list は GET で取得できます。

KoboldCpp が公開する route alias も path をそのまま指定できます。例として `/api/latest/generate`、`/completions`、`/chat/completions`、`/responses`、`/messages`、`/api/history` があります。各 alias は対応する canonical route と同じ body・認証条件を使います。

KoboldCpp の A1111 progress/last-result と ComfyUI metadata/model-list GET route も呼び出せます。`/sdapi/v1/progress` は `?skip_current_image=true`、`/sdapi/v1/get_last.json` は必要に応じて `?genkey=<key>` を付けます。ComfyUI-compatible `/system_stats` は upstream が placeholder 値を返す route です。

```powershell
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /request --llm-api-options '{"text":"Hello","max":32}' --llm-api-key "<server-password>"
Hermit.exe backend-api request --backend kc --llm-api-method GET --llm-api-path /sdapi/v1/schedulers
```

HTTP API から受け取る応答 body は 128 MiB を上限とし、上限を超える応答は受信エラーになります。

`exec(...)` マクロによる子プロセス起動は既定で無効です。信頼できるプロンプトだけを使う場合に限り、`--security-allow-process-exec` または INI の `security-allow-process-exec = true` で明示的に有効化してください。未信頼のプロンプトやテンプレートを使う場合は有効化しないでください。

### 設定ファイル

既定では `config.ini` を読み込みます。設定ファイルは INI 形式で、コマンドラインと設定ファイルの両方に同じオプションがある場合はコマンドラインの値を優先します。相対パスは `--path-base` を基準に解決されます。

```ini
backend = tg
llm-host = localhost
llm-port = 5000
llm-prompt-file = prompt
llm-output-file = output
logging-console = false
```

設定ファイルを使わず、コマンドラインだけで指定することもできます。

```powershell
Hermit.exe generate --backend kc --llm-host localhost --llm-port 5000 --llm-prompt-file prompt
```

ファイル名を受け取るオプションでは、相対パスを `--path-base` から解決します。パス区切りには `/` を使ってください。テキストファイルの拡張子は省略でき、省略時は `.txt` が補われます。パスの詳細と例外は [技術仕様書](docs/SPECIFICATION.md#起動コマンドと設定) を参照してください。

## バックエンドの準備と実行例

まず、利用するサーバーを起動し、モデルと接続先を指定して `generate` を実行します。下表から使うバックエンドの例へ進んでください。ポートはサーバー側の設定を変更した場合、その値に置き換えます。

| バックエンド | サーバーの準備 | 標準ポート | 最小の実行例 |
| --- | --- | ---: | --- |
| text-generation-webui (`tg`) | 起動設定で API を有効化 | 5000 | `Hermit.exe generate --backend tg --llm-host localhost --llm-port 5000 --llm-prompt-file prompt` |
| KoboldCpp (`kc`) | API サーバーとして起動 | 5001 | `Hermit.exe generate --backend kc --llm-host localhost --llm-port 5001 --llm-prompt-file prompt` |
| LM Studio | Local Server を起動し、モデルをロード | 1234 | `Hermit.exe generate --backend lmstudio --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt` |
| llama.cpp server | server を起動し、モデルをロード | 9931 | `Hermit.exe generate --backend llama-cpp --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt` |
| vLLM | OpenAI 互換 API server を起動 | 8000 | `Hermit.exe generate --backend vllm --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt` |
| Ollama | Ollama を起動し、モデルを取得 | 11434 | `Hermit.exe generate --backend ollama --llm-model "llama3.2:latest" --llm-mode chat-completions --llm-prompt-file prompt` |
| Stable Diffusion WebUI (`sd`) | 起動引数で API を有効化 | 7860 | `Hermit.exe generate --backend sd --sd-prompt "sky" --sd-output-file image.png` |
| Style-Bert-VITS2 (`sb`) | API server を起動 | 5001 | `Hermit.exe generate --backend sb --sb-model-name "amitaro" --sb-speaker-id 0 --sb-language JP --sb-text "こんにちは" --sb-output-file speech.wav` |
| ComfyUI (`cu`) | API workflow を JSON に保存して起動 | 8188 | `Hermit.exe generate --backend cu --cu-prompt-file workflow.json --cu-output-directory output` |

テキスト生成では `--llm-prompt-file prompt` の代わりに `--llm-prompt "質問"` を使えます。ファイルを使う場合は作業ディレクトリに `prompt.txt` を用意してください。以降では、起動コマンドや埋め込み・管理操作などの追加例をバックエンドごとに説明します。

### text-generation-webui (`tg`)

text-generation-webui の起動設定で API を有効にし、サーバーを起動します。

```powershell
Hermit.exe generate --backend tg --llm-host localhost --llm-port 5001 --llm-prompt-file prompt --llm-output-file output
```

### KoboldCpp (`kc`)

KoboldCpp を API サーバーとして起動します。以下は既定ポート 5001 を使う Windows バッチの例です。

```bat
koboldcpp.exe --model models/model.gguf --usecuda --port 5001
```

Hermit から利用します。

```powershell
Hermit.exe generate --backend kc --llm-host localhost --llm-port 5001 --llm-prompt-file prompt --llm-output-file output
```

画像入力を使う場合は KoboldCpp の vision 対応設定とモデルを用意し、`--llm-mode chat-completions` と `--llm-image-file` を指定します。

`--kc-images` は base64 文字列の JSON 配列を指定し、KoboldCpp chat-completions の最後の user message に追加画像として送ります。OpenAI 互換 chat では画像形式を PNG/JPEG/GIF/WebP/BMP/TIFF/ICO/AVIF から判別し data URL に変換します。Ollama 互換 chat では raw base64 を message の `images` に追加します。

OpenAI 互換 chat では `--kc-sampler-seed` を `seed` として、`--kc-stop-sequence` と Hermit の chat 境界 stop token を `stop` として送ります。KoboldCpp 固有の `sampler_seed` / `stop_sequence` も同じ値で保持します。

Dynamic temperature の幅は `--kc-dynatemp-range` で指定します。例: `Hermit.exe generate --backend kc --kc-dynatemp-range 0.5`。旧 underscore 表記は受け付けません。

### OpenAI 互換のローカル LLM server

LM Studio、llama.cpp server、vLLM は OpenAI 互換の `/v1/completions` と `/v1/chat/completions` を使います。既定ポートはそれぞれ 1234、9931、8000 です。`--llm-model` でサーバーが認識するモデル ID を指定し、API key が必要な場合は `--llm-api-key` を設定します。token count は completions API の `usage.prompt_tokens` を使います。LM Studio 0.3.6 以降では旧 REST v0 の `POST /api/v0/completions` と `POST /api/v0/chat/completions` も使用できます。それぞれ `--llm-completions-target` と `--llm-chat-completions-target` で route を選択し、completion または assistant の本文を取り出します。旧 REST v0 の streaming は `backend-api stream --backend lmstudio --llm-api-path <route> --llm-api-options <json>` で利用でき、OpenAI SSE choice と `[DONE]` を検証しつつ元の chunk を出力します。


`server collective-rpc --backend vllm` は `POST /collective_rpc` に JSON を送り、指定 method を全 worker で実行します。
```powershell
Hermit.exe server collective-rpc --backend vllm --llm-server-collective-rpc-options '{"method":"<worker_method>","args":[],"kwargs":{},"timeout":10}' --llm-api-key "api-token"
```body は `method` と、任意の文字列配列 `args`、文字列値だけの `kwargs`、任意の非負 `timeout` です。任意の worker method を実行できる開発用 API で、開発モードでのみ登録され、API key の prefix 認証対象外です。信頼できる管理ネットワークでのみ使用してください。

`token-generation create --backend vllm` は `POST /inference/v1/generate` に `token_ids` と `sampling_params` を送信します。`output_mode` は `tokens`、`text`、`derender` を受け付け、選択した形式の結果を検証します。`derender` は Anthropic Messages render の `parse_context` を同じ request に含めると、tool/reasoning parser 向け assistant message を返します。`stream:true` では SSE の choice/token IDs、output mode、usage、`[DONE]` を検証して、受信 bytes を保持したまま逐次出力します。standard serve では `--enable-scale-out` または `--tokens-only` が必要です。text/derender の出力は tokenizer や parser 設定に依存します。

```powershell
Hermit.exe token-generation create --backend vllm --llm-api-options '{"token_ids":[151644,872,198],"sampling_params":{"max_tokens":32},"output_mode":"tokens","stream":true}' --llm-api-key "api-token"
```

llama.cpp の multimodal chat は `--llm-mode chat-completions` に加え、必要な media file を `--llm-image-file`、`--llm-audio-file`、`--llm-video-file` で指定できます。audio/video bytes は base64 化して `input_audio` / `input_video` content part として同じ user message に追加します。audio は PCM/WAV/MP3/FLAC 等の server 対応形式、video は server の FFmpeg 対応形式が必要です。server は multimodal projector と対応モデルで起動してください。形式・モデル対応は llama.cpp の [multimodal guide](https://github.com/ggml-org/llama.cpp/blob/master/docs/multimodal.md) と [Chat Completions API](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md#post-v1chatcompletions-openai-compatible-chat-completions-api) を参照してください。

```powershell
Hermit.exe generate --backend llama-cpp --llm-mode chat-completions --llm-prompt "Describe this recording and video." --llm-audio-file speech.wav --llm-video-file clip.mp4 --llm-output-file answer.txt
```

```powershell
Hermit.exe generate --backend lmstudio --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt
Hermit.exe generate --backend lmstudio --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt --llm-chat-completions-target /api/v0/chat/completions
Hermit.exe generate --backend lmstudio --llm-model "model-id" --llm-mode completions --llm-prompt-file prompt --llm-completions-target /api/v0/completions
Hermit.exe generate --backend llama-cpp --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt
Hermit.exe generate --backend vllm --llm-model "model-id" --llm-mode chat-completions --llm-prompt-file prompt --llm-api-key "token"
```

llama.cpp は `embeddings create` から OpenAI 互換 `POST /v1/embeddings` と native `POST /embedding`、`POST /embeddings` を選べます。`/v1/embeddings` は通常のテキスト batch に加え、画像・音声・動画 content part を持つ multimodal `input` array を `--llm-embedding-options` で指定できます。`/embedding` は `content` と `embd_normalize` を使い、`content` は native `prompt_string` / `multimodal_data` 形式にもできます。`/embeddings` は全 token pooling を含む独自 response を返します。モデルと projector の modality 対応が必要です。

```powershell
Hermit.exe embeddings create --backend lmstudio --llm-model "embedding-model" --llm-embedding-input "first text" "second text"
Hermit.exe embeddings create --backend lmstudio --llm-model "embedding-model" --llm-prompt "text to embed" --llm-embedding-target /api/v0/embeddings
Hermit.exe embeddings create --backend llama-cpp --llm-model "embedding-model" --llm-prompt "text to embed"
Hermit.exe embeddings create --backend llama-cpp --llm-model "vision-model" --llm-embedding-options '{"input":[{"content":[{"type":"image_url","image_url":{"url":"data:image/png;base64,..."}},{"type":"text","text":"Describe this image"}]}]}'
Hermit.exe embeddings create --backend llama-cpp --llm-model "embedding-model" --llm-prompt "text to embed" --llm-embedding-target /embedding --llm-embedding-options '{"embd_normalize":2}'
Hermit.exe embeddings create --backend llama-cpp --llm-model "embedding-model" --llm-embedding-input "first" "second" --llm-embedding-target /embeddings
Hermit.exe embeddings create --backend vllm --llm-model "embedding-model" --llm-prompt "text to embed" --llm-api-key "token"
```

### Ollama (`ollama`)

Native `/api/generate` は `ollama-generate create` で利用できます。`--llm-api-options` の JSON body は model を検証したうえで API 固有 field を保持して転送します。`stream:false` は response JSON、`stream:true` または省略時は NDJSON records を検証しながら逐次出力します。

```powershell
Hermit.exe ollama-generate create --backend ollama --llm-api-options '{"model":"qwen3","prompt":"hello","stream":true}'
```

Ollama は `/api/generate` と `/api/chat` を使います。既定ポートは 11434 です。`--llm-model` にローカルのモデル名と tag を指定します。

```powershell
Hermit.exe generate --backend ollama --llm-model "llama3.2:latest" --llm-mode chat-completions --llm-prompt-file prompt
```

Ollama の埋め込み API は `POST /api/embed` です。複数テキストは `--llm-embedding-input` に並べ、API 固有の追加 field は JSON object の `--llm-embedding-options` で指定します。`input` と `model` は予約 field です。応答 JSON は model 名、入力数と一致する同一次元の数値 vector 群、任意の処理 metric を検証してから出力します。旧 `POST /api/embeddings` を使う場合は `--llm-embedding-target /api/embeddings` を指定し、`--llm-prompt` に1件の入力を渡します。この deprecated route は `prompt` と旧単数形 `embedding` 応答を使い、追加 options では `prompt` と `model` を予約します。

Ollama の OpenAI-compatible completions/chat completions は endpoint target を指定して選べます。どちらかを指定すると、未指定側も OpenAI-compatible endpoint に切り替わります。typed `generate` は既定で `stream:false` を送り、`--llm-api-options` で completion の `suffix`、`best_of`、`echo`、`logit_bias`、`user`、`n:1` と、chat の `response_format`、`reasoning_effort`、`reasoning` を追加できます。Hermit が組み立てる `model`、`prompt` / `messages`、`max_tokens`、sampling fields、`stream` は上書きできません。`n` は typed 生成が単一結果を返すため `1` のみです。任意の request/response fields や tool-call response が必要な場合は `backend-api request` を使ってください。streaming は `backend-api stream --backend ollama --llm-api-path /v1/completions|/v1/chat/completions --llm-api-options <json>` で利用でき、`stream:true` の SSE choices、`stream_options.include_usage` の最終 usage、`[DONE]` を検証してから受信 chunk を逐次出力します。

```powershell
Hermit.exe generate --backend ollama --llm-model "llama3.2" --llm-completions-target /v1/completions --llm-prompt "hello" --llm-api-options '{"suffix":"<end>","best_of":2,"echo":false,"n":1}'
Hermit.exe generate --backend ollama --llm-model "llama3.2" --llm-mode chat-completions --llm-chat-completions-target /v1/chat/completions --llm-prompt "hello" --llm-api-options '{"response_format":{"type":"json_object"},"reasoning_effort":"high"}'
```

System One の分類、yes/no 判定、採点は `systemone create --backend ollama` で `/v1/systemone` を利用します。state/questions、画像、keep-alive を JSON で渡し、question ID ごとの answers と token usage を検証します。Ollama v0.35.0 以降が必要です。クラウド model は v0.40.5 以降のサインイン済みローカル Ollama 経由で利用できます。API key を使った direct cloud HTTPS 接続も利用できます。

```powershell
Hermit.exe systemone create --backend ollama --llm-api-options '{"model":"nimble","state":"charged twice","questions":{"refund":{"type":"noul","instructions":"Is a refund requested?","criteria":{"true":"yes","false":"no"}}}}'
```

```powershell
Hermit.exe embeddings create --backend ollama --llm-model "embeddinggemma" --llm-embedding-input "first text" "second text" --llm-embedding-options '{"truncate":false,"dimensions":256}'
```

#### モデル一覧と状態確認

llama.cpp を router mode で起動している場合、`models load --backend llama-cpp --llm-model <model>` と `models unload --backend llama-cpp --llm-model <model>` でモデルを切り替えられます。`/models/load` と `/models/unload` へ model ID を送り、`success: true` を確認します。`--llm-api-key` があれば Bearer 認証を付けます。

同じ router mode では `models download` が Hugging Face model と任意の `sidecars` を非同期取得し、`models delete` がキャッシュ済み model または停止中 model の sidecar を削除します。download body は公式 JSON fields を `--llm-model-action-options` で渡します。削除対象は `--llm-model` に指定し、sidecar だけを削除する場合は `--llm-model-action-options '{"sidecar":"mmproj"}'` を指定します。削除はキャッシュファイルを消すため、指定した model を確認して実行してください。

```powershell
Hermit.exe models download --backend llama-cpp --llm-model-action-options '{"model":"ggml-org/gemma-3-4b-it-GGUF:Q4_K_M","sidecars":["mmproj","mtp"]}' --llm-api-key "token"
Hermit.exe models delete --backend llama-cpp --llm-model "ggml-org/gemma-3-4b-it-GGUF:Q4_K_M" --llm-api-key "token"
Hermit.exe models delete --backend llama-cpp --llm-model "ggml-org/gemma-3-4b-it-GGUF:Q4_K_M" --llm-model-action-options '{"sidecar":"mmproj"}' --llm-api-key "token"
```

ローカル LLM server のモデル一覧は `models list` で取得できます。llama.cpp は既定の `/v1/models` で OpenAI-compatible list と model ID を検証します。router の `/models` は `--llm-models-target /models?reload=1` により model source を再読込しながら一覧を取得し、応答の `data` 配列と model ID を検証します。router event は `backend-api stream --backend llama-cpp --llm-api-method GET --llm-api-path /models/sse` で SSE のまま受信でき、各 event の `model` / `event` と任意の `data` object を検証します。上流 SSE event に再接続 ID は定義されていません。LM Studio はネイティブ REST [`/api/v1/models`](https://lmstudio.ai/docs/developer/rest/list)、llama.cpp と vLLM は OpenAI 互換 [`/v1/models`](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md)、Ollama は [`/api/tags`](https://docs.ollama.com/api/tags)、Text Generation Web UI は admin route `/v1/internal/model/list` を使用します。LM Studio 0.3.6+ の旧 REST v0 [`/api/v0/models`](https://lmstudio.ai/docs/developer/rest/endpoints) も `--llm-models-target` で選択でき、応答内のモデル情報を検証します。`models show --backend lmstudio --llm-model <model>` は旧 REST v0 から指定モデルの詳細を取得します。Ollama の OpenAI 互換モデル一覧/詳細は `models openai-list|openai-show --backend ollama` を使い、model metadata を検証します。TG の OpenAI 互換 list/detail は `models openai-list|openai-show --backend tg` を使い、detail では `id` / `object` / `created` / `owned_by` を検証します。vLLM の model endpoint は [公式 vLLM server utilities](https://docs.vllm.ai/en/stable/api/vllm/benchmarks/serve/) でも使われています。OpenAI 互換 endpoint は `models openai-list --backend tg|lmstudio` でも呼び出せます。これは一覧 envelope と model ID を検証します。`--llm-api-key` が設定されていれば Bearer token で認証します。応答 JSON を標準出力へそのまま出力し、host/port、認証 key、`--llm-models-target` で接続先を上書きできます。TG の `models list` では `--llm-admin-key` が admin API key を指定します。省略すると `--llm-api-key` を使います。

```powershell
Hermit.exe models admin-list --backend kc --llm-api-key "admin-password"
Hermit.exe models reload-config --backend kc --llm-model "chat.kcpps" --llm-api-key "admin-password"
Hermit.exe models reload-config --backend kc --llm-model "chat.kcpps" --llm-model-action-options '{"baseconfig":"base.kcpps"}' --llm-api-key "admin-password"
Hermit.exe admin-state check --backend kc --llm-api-key "admin-password"
Hermit.exe admin-state save --backend kc --llm-api-options '{"slot":0}' --llm-api-key "admin-password"
Hermit.exe admin-state load --backend kc --llm-api-options '{"slot":0}' --llm-api-key "admin-password"
Hermit.exe admin-state clear --backend kc --llm-api-key "admin-password"
Hermit.exe models list --backend lmstudio
Hermit.exe models list --backend lmstudio --llm-models-target /api/v0/models
Hermit.exe models show --backend lmstudio --llm-model "publisher/model"
Hermit.exe models list --backend llama-cpp
Hermit.exe models load --backend llama-cpp --llm-model "ggml-org/gemma-3-4b-it-GGUF:Q4_K_M" --llm-api-key "token"
Hermit.exe models unload --backend llama-cpp --llm-model "ggml-org/gemma-3-4b-it-GGUF:Q4_K_M" --llm-api-key "token"
Hermit.exe models list --backend vllm --llm-api-key "token"
Hermit.exe models list --backend ollama
Hermit.exe models list --backend tg --llm-admin-key "admin-token"
Hermit.exe models openai-list --backend tg --llm-api-key "api-token"
Hermit.exe models openai-list --backend kc
Hermit.exe models openai-show --backend tg --llm-model "loaded-model" --llm-api-key "api-token"
Hermit.exe models openai-list --backend lmstudio --llm-api-key "api-token"
Hermit.exe models openai-list --backend ollama
Hermit.exe models openai-show --backend ollama --llm-model "publisher/model"
Hermit.exe embeddings create --backend tg --llm-prompt "text to embed" --llm-api-key "api-token"
```

KoboldCpp の Admin mode では `models admin-list --backend kc` が `/api/admin/list_options` から切替可能な config/model filename を取得します。Admin password を `--llm-api-key` に指定します。`models reload-config` は `/api/admin/reload_config` を呼び、一覧から選んだ filename、または特別名 `initial_model` / `unload_model` に切り替えます。`--llm-model-action-options` は省略可能で、指定時は `{"baseconfig":"..."}` のみ受け付けます。reload は稼働モデルを切り替える操作です。Router mode の候補一覧は従来どおり `models openai-list --backend kc` からも確認できます。

`admin-state check|save|load|clear --backend kc` は Admin API の KV cache 操作です。`save` / `load` は `--llm-api-options '{"slot":0}'` で slot を指定し、save は既存 slot の内容を上書きします。`check` は保存済み状態と現在の推定サイズを返し、`clear` は全 slot の保存状態を解放します。これらの操作には Admin password が必要です。

KoboldCpp の OpenAI-compatible `GET /v1/models` は `models openai-list --backend kc` から利用できます。標準 port は `5001` で、model discovery は password 保護の対象外です。応答は OpenAI list envelope と string model ID を検証します。Ollama-compatible API の model discovery/show/running/version は `models list|show|running --backend kc` と `models ollama-version --backend kc` から利用できます。各操作は `/api/tags`、`/api/show`、`/api/ps`、`/api/version` を呼び、list は `models` object array、show は object、version は非空の `version` string を検証します。native KoboldCpp `models version` は既存どおり `/api/v1/info/version` を呼びます。

TG embeddings はサーバー起動時の `OPENEDAI_EMBEDDING_MODEL` / `OPENEDAI_EMBEDDING_DEVICE` でモデルを選ぶため、`--llm-model` は不要です。`--llm-embedding-input` で複数入力を渡せます。

Ollama のモデル詳細、稼働状況、サーバーバージョンは `models show`、`models running`、`models version` で確認できます。 `/api/create`・`/api/pull`・`/api/push` の JSON/NDJSON status records と終端 success、`/api/copy` の success、`/api/delete` の空 successful response を検証し、応答 body はそのまま出力します。 Ollama の `/api/tags` と `/api/ps` はモデル record、`/api/version` は version string、`/api/show` は既知の metadata field 型を検証してから出力します。

Local Ollama の cloud 機能が無効かどうかは experimental な `cloud status --backend ollama` で確認できます。応答の `cloud.disabled` と設定元 (`none`、`env`、`config`、`both`) を検証します。この route は Ollama v0.16.2 以降で利用できます。

Ollama experimental `GET /api/experimental/model-recommendations` は `models recommendations --backend ollama` で取得できます。model 名、説明、context/output 上限、VRAM、required plan、thinking controls、app-specific model mapping を検証し、response JSON をそのまま出力します。この operation は Ollama v0.22.1 以降で利用できます。`mappings` は v0.33.1 以降、`thinking` は v0.34.0 以降の response field です。

KoboldCpp のモデル名、最大生成長、最大 context 長、バージョンは専用の `models` 操作で確認できます。既定ポートは `5001` です。

```powershell
Hermit.exe models model --backend kc
Hermit.exe models max-length --backend kc
Hermit.exe models max-context-length --backend kc
Hermit.exe models soft-prompt --backend kc
Hermit.exe models soft-prompts-list --backend kc
Hermit.exe models version --backend kc
Hermit.exe models true-max-context-length --backend kc
Hermit.exe models performance --backend kc
Hermit.exe models preloadstory --backend kc
```

```powershell
Hermit.exe models show --backend ollama --llm-model "gemma4" --llm-model-info-options '{"verbose":true}'
Hermit.exe models running --backend ollama
Hermit.exe models version --backend ollama
Hermit.exe cloud status --backend ollama
Hermit.exe models recommendations --backend ollama
```

Ollama model lifecycle 操作は request body を JSON object で指定します。応答はサーバーの JSON/NDJSON をそのまま出力します。create、pull、push の進捗配信は `stream` field で制御できます。Modelfile からモデルを作成する前に blob が必要な場合は、`backend-api request` で `HEAD /api/blobs/<sha256-digest>` による存在確認と `POST /api/blobs/<sha256-digest>` による raw upload を行えます。upload body は `--llm-api-body-file`、Content-Type は `application/octet-stream` を指定します。その他の Ollama native route も `backend-api request` から method/path/body を指定できます。

LM Studio native REST のモデル load/unload/download と download job status は `models` command から呼び出せます。`--llm-model-action-options` に公式 API の JSON fields を渡します。例:

```powershell
Hermit.exe models load --backend lmstudio --llm-model-action-options '{"model":"openai/gpt-oss-20b","context_length":16384,"flash_attention":true}'
Hermit.exe models unload --backend lmstudio --llm-model-action-options '{"instance_id":"instance-id"}'
Hermit.exe models download --backend lmstudio --llm-model-action-options '{"model":"openai/gpt-oss-20b","quantization":"Q4_K_M"}'
Hermit.exe models download-status --backend lmstudio --llm-model-action-options '{"job_id":"job-id"}'
```

各操作の schema とバージョン差は [バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md) を参照してください。

```powershell
Hermit.exe models pull --backend ollama --llm-model-action-options '{"model":"llama3.2","stream":false}'
Hermit.exe models copy --backend ollama --llm-model-action-options '{"source":"llama3.2","destination":"llama3.2-backup"}'
Hermit.exe models create --backend ollama --llm-model-action-options '{"model":"custom-assistant","from":"llama3.2","system":"You are helpful.","stream":false}'
Hermit.exe models push --backend ollama --llm-model-action-options '{"model":"account/custom-assistant","stream":false}'
Hermit.exe models delete --backend ollama --llm-model-action-options '{"model":"custom-assistant"}'
```

#### Tokenization と生成制御

Text Generation Web UI の token count は `/v1/internal/token-count` を使います。`--llm-api-key` を指定すると Bearer token を送ります。llama.cpp server、Text Generation Web UI、KoboldCpp、vLLM の tokenization API は `tokenize encode` と `tokenize decode` で呼び出せます。llama.cpp は `/tokenize`・`/detokenize`、TG は `/v1/internal/encode`・`/v1/internal/decode`、KoboldCpp は `/api/extra/Tokenize`・`/api/extra/Detokenize`、vLLM は `/tokenize`・`/detokenize` を使用します。`--llm-tokenize-options` は backend-specific fields を指定します。TG は text/token ID の応答を、vLLM は token IDs/count/model length と detokenized `prompt` を返します。

```powershell
Hermit.exe tokenize encode --backend llama-cpp --llm-prompt "Hello world" --llm-tokenize-options '{"with_pieces":true}'
Hermit.exe tokenize decode --backend llama-cpp --llm-token-ids 123 456
Hermit.exe tokenize encode --backend tg --llm-prompt "Hello world"
Hermit.exe tokenize decode --backend tg --llm-token-ids 123 456
Hermit.exe tokenize encode --backend kc --llm-prompt "Hello world"
Hermit.exe tokenize decode --backend kc --llm-token-ids 123 456
Hermit.exe Tokenize encode --backend vllm --llm-model "Qwen/Qwen3-0.6B" --llm-prompt "Hello world" --llm-tokenize-options '{"return_token_strs":true}'
Hermit.exe Tokenize decode --backend vllm --llm-model "Qwen/Qwen3-0.6B" --llm-token-ids 123 456
```

KoboldCpp は `/api/extra/tokenize`、`/api/extra/detokenize` を使います。JSON Schema を GBNF grammar に変換するには、schema object を `--llm-json-to-grammar-options` で渡します。

```powershell
Hermit.exe grammar convert --backend kc --llm-json-to-grammar-options '{"schema":{"type":"object","properties":{"answer":{"type":"string"}}}}'
```

KoboldCpp の generation を SSE で受け取る場合は、通常生成と同じ request fields を `--llm-api-options` に指定します。共有 server では `genkey` を含めると check/abort を自分の generation に限定できます。

```powershell
Hermit.exe generation stream --backend kc --llm-api-options '{"prompt":"Hello","max_length":64,"genkey":"request-1"}'
Hermit.exe generation check --backend kc --llm-api-options '{"genkey":"request-1"}'
Hermit.exe generation abort --backend kc --llm-api-options '{"genkey":"request-1"}'
Hermit.exe generation logprobs --backend kc --llm-api-options '{"genkey":"request-1"}'
```

`generation logprobs` は `/api/extra/last_logprobs` を読み出します。`genkey` を省略すると最新の generation を、指定するとその request の結果を取得します。generation request 側で `"logprobs": true` を有効にしてください。

#### KoboldCpp の追加 API

KoboldCpp optional API は汎用 `backend-api request` から呼び出せます。以下の route は各機能を有効にした server で利用できます。request JSON は API の field 名をそのまま指定します。

```powershell
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /api/extra/websearch --llm-api-options '{"q":"local inference"}'
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /api/extra/multiplayer/status --llm-api-options '{"senderbusy":false,"sender":"client-1"}'
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /api/extra/multiplayer/getstory --llm-api-options '{}'
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /api/extra/data/list --llm-api-options '{}'
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /api/extra/data/load --llm-api-options '{"slot":1}'
```

`websearch` には `--websearch`、multiplayer routes には `--multiplayer`、data routes には `--savedatafile` の設定が必要です。Server-side save は共有 server から接続できる利用者が load/overwrite でき、12 slots・各最大10 MBです。

KC の音声認識 `/api/extra/transcribe` は `audio_data` に base64 音声を入れた JSON、または multipart の `file` upload を受け付けます。TTS `/api/extra/tts`、embeddings、music の prepare/generate も汎用 request で呼び出せます。raw/multipart body は `--llm-api-body-file` と `--llm-api-content-type` を指定します。TTS/music の WAV・MP3 応答は binary として標準出力へ書かれるので、保存する場合は redirect を使います。speaker list はネイティブまたは OpenAI 互換 route を選んで `speech speakers --backend kc` で取得でき、汎用 GET request も引き続き利用できます。

XTTS の `/get_tts_settings`、`/set_tts_settings` と legacy `/voice/check`、`/voice/speakers`、`/voice/vits` routes も同じ汎用 request から呼び出せます。設定 route は upstream の stub で、`set_tts_settings` は値を適用しません。

KoboldCpp admin API は汎用 request で呼び出せます。admin API は `--admin` と admin password が必要です。MCP の `initialize`、`tools/list`、`tools/call` は専用の `backend-api mcp` が JSON-RPC request/response を検証します。MCP サーバーを設定した `--mcpfile` と、password 有効時は通常 password が必要です。通常 password または admin password は `--llm-api-key` で Bearer 認証として送ります。admin password は通常 password の代わりにも使えます。

```powershell
Hermit.exe backend-api request --backend kc --llm-api-method GET --llm-api-path /api/admin/list_options --llm-api-key "<admin-password>"
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /api/admin/reload_config --llm-api-options '{"filename":"unload_model"}' --llm-api-key "<admin-password>"
Hermit.exe backend-api mcp --backend kc --llm-api-options '{"jsonrpc":"2.0","id":1,"method":"tools/list","params":{}}' --llm-api-key "<server-password>"
```

admin の KV state 操作は `check_state`、`save_state`、`load_state`、`clear_state` です。これらの API は呼び出し・応答を汎用転送します。MCP 専用操作は JSON-RPC 2.0 の request ID と method-specific な params/result schema を検証し、server error response と tool content を保持して出力します。

```powershell
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /api/extra/transcribe --llm-api-options '{"audio_data":"<base64 audio>","language":"en"}'
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /api/extra/tts --llm-api-options '{"text":"Hello","response_format":"mp3"}' > speech.mp3
Hermit.exe backend-api request --backend kc --llm-api-method GET --llm-api-path /api/extra/speakers_list
```

使用可能な field とモデル条件は KoboldCpp の版・ロード済み機能で異なります。実行中 server の `/api` docs と公式 [speech-to-text](https://koboldcpp.net/docs/features/speech-to-text/)、[TTS](https://koboldcpp.net/docs/features/text-to-speech/)、[embeddings](https://koboldcpp.net/docs/features/embeddings/)、[music](https://koboldcpp.net/docs/features/music/) を確認してください。

OpenAI 互換 API と A1111 互換画像 API も利用できます。`/v1/audio/*` は audio/TTS model が必要で password 対象です。画像生成は `images generate --backend kc`、画像編集は `images edit --backend kc` で PNG として保存できます。`images upscale --backend kc` は1枚の画像を指定した upscaler で拡大し、PNG/JPEG/WebP の形式を保って保存します。`images upscale-batch --backend kc` は複数画像を一度に処理し、指定した出力名を基に `-1`、`-2` の連番を付けて個別保存します。利用可能な名前は `images upscalers --backend kc` で確認できます。`images interrogate --backend kc` は画像ファイルから CLIP または DeepDanbooru の caption を取得します。image endpoints は image model が必要で password 認証されません。

```powershell
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /v1/audio/speech --llm-api-options '{"model":"tts","input":"Hello","response_format":"mp3"}' > speech.mp3
Hermit.exe images edit --backend kc --llm-image-file input.png --llm-image-files reference.jpg --llm-image-mask-file mask.png --llm-api-options '{"prompt":"Make it blue"}' --llm-output-file edited.png
Hermit.exe images interrogate --backend kc --llm-image-file input.png --llm-api-options '{"model":"clip"}'
Hermit.exe images progress --backend kc --llm-api-options '{"genkey":"job-42","skip_current_image":true}'
Hermit.exe images upscalers --backend kc
Hermit.exe images upscale-batch --backend kc --llm-image-file input.png --llm-image-files second.png third.jpg --llm-api-options '{"upscaler_1":"Lanczos","upscaling_resize":2}' --llm-output-file upscaled
Hermit.exe images upscale --backend kc --llm-image-file input.png --llm-api-options '{"upscaler_1":"Lanczos","upscaling_resize":2}' --llm-output-file upscaled
Hermit.exe backend-api request --backend kc --llm-api-method GET --llm-api-path /v1/audio/voices
```

対応 path・auth・モデル条件は KoboldCpp の [endpoint 一覧](https://koboldcpp.net/docs/api/endpoints/) と [image generation](https://koboldcpp.net/docs/features/image-generation/) を参照してください。typed image commands は documented request/response schema と PNG signature を検証します。その他の route は JSON field をそのまま server へ転送します。
KoboldCpp は Anthropic Messages と Ollama API も提供します。Anthropic SDK の `x-api-key` は受け付けないため、password を設定した server では generic request の Bearer 認証を使ってください。Ollama emulation を使う場合は KoboldCpp を port `11434` で起動します。Ollama の `generate`/`chat` は既定で NDJSON streaming なので、汎用 request は応答を全受信してから表示し、逐次出力しません。

```powershell
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /v1/messages --llm-api-options '{"model":"koboldcpp/model","max_tokens":128,"messages":[{"role":"user","content":"Hello"}]}' --llm-api-headers '{"anthropic-version":"2023-06-01"}'
Hermit.exe backend-api request --backend kc --llm-port 11434 --llm-api-method POST --llm-api-path /api/chat --llm-api-options '{"model":"llama3.2","messages":[{"role":"user","content":"Hello"}],"stream":false}'
```

既存の `--backend ollama` は Hermit の native Ollama operation を使い、KoboldCpp-specific route を選ぶ場合は `--backend kc` と汎用 request を使います。詳しくは KoboldCpp の [API routes](https://koboldcpp.net/docs/api/endpoints/)、[password/auth](https://koboldcpp.net/docs/api/passwords-and-security/)、[streaming](https://koboldcpp.net/docs/api/streaming/) を参照してください。
KoboldCpp の A1111/Forge・ComfyUI・XTTS 互換 route も `backend-api request --backend kc` から呼び出せます。これらの image route と XTTS `/tts_to_audio` は通常 password では保護されません。`/view` や XTTS の音声応答は binary bytes のため redirect で保存してください。Hermit の `sd-api` と `comfy` 専用 command はそれぞれ別の SD/ComfyUI server に接続します。

```powershell
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /sdapi/v1/txt2img --llm-api-options '{"prompt":"blue square","steps":2}'
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /prompt --llm-api-options '{"prompt":{"1":{"class_type":"EmptyLatentImage","inputs":{"width":512,"height":512}}}}'
Hermit.exe backend-api request --backend kc --llm-api-method POST --llm-api-path /tts_to_audio --llm-api-options '{"text":"Hello","speaker_wav":"speaker-1","language":"en"}' > voice.wav
Hermit.exe backend-api request --backend kc --llm-api-method GET --llm-api-path '/view?filename=image.png&type=output' > image.png
```

### AUTOMATIC1111 Stable Diffusion WebUI (`sd`)

`--sd-generation-options` は txt2img/img2img request に任意の JSON object fields を追加します。使用中の WebUI に固有の field、script/extension fields を指定でき、同じキーが既存設定にもある場合は JSON object 側が優先されます。生成枚数は `--sd-batch-size` で指定します（既定値: 1）。旧 underscore 表記は受け付けません。

```powershell
Hermit.exe generate --backend sd --sd-generation-options '{"hr_prompt":"high detail","custom_extension_field":{"enabled":true}}'
```

#### 画像生成と画像操作

txt2img / img2img の追加 API fields は `--sd-generation-options` で指定します。同じ key が通常オプションにもある場合、JSON 側が優先されます。画像を入力する操作では、画像を Base64 にして `--sd-api-options` の JSON object に含めます。

```powershell
Hermit.exe sd-api progress
Hermit.exe sd-api interrogate --sd-api-options '{"image":"<base64>","model":"clip"}'
Hermit.exe sd-api extra-single-image --sd-api-options '{"image":"<base64>","upscaler_1":"R-ESRGAN 4x+","upscaling_resize":2}'
Hermit.exe sd-api png-info --sd-api-options '{"image":"<base64-png>"}'
```

`interrogate` の `model` は `clip` または `deepdanbooru` です。`extra-batch-images` は複数画像をまとめて処理します。生成設定の例:

```powershell
Hermit.exe generate --backend sd --sd-generation-options '{"hr_prompt":"high detail","custom_extension_field":{"enabled":true}}'
```

#### 設定・モデル・拡張機能

`options` / `options-set` は WebUI 設定の取得・更新、`samplers` / `sd-models` / `extensions` などはサーバーが提供する一覧の取得に使います。`refresh-checkpoints`、`refresh-vae`、`refresh-embeddings` は対応する一覧を再読み込みします。embedding / hypernetwork の作成・学習には、WebUI の版に合った JSON fields が必要です。

```powershell
Hermit.exe sd-api options
Hermit.exe sd-api options-set --sd-api-options '{"samples_save":false}'
Hermit.exe sd-api samplers
Hermit.exe sd-api sd-models
Hermit.exe sd-api extensions
Hermit.exe sd-api refresh-checkpoints
Hermit.exe sd-api create-embedding --sd-api-options '{"<server-specific fields>":"<value>"}'
```

#### 状態確認と HTTP API

`memory` は RAM / VRAM 使用量、`scripts` / `script-info` は script 情報を返します。`unload-checkpoint` / `reload-checkpoint` は現在の checkpoint を解放・再ロードします。`pending-tasks`、`internal-progress`、`quicksettings-hint`、`ping`、`profile-startup`、`sysinfo` 系は A1111 UI 内部 API です。利用可能な route は `sd-api routes` で確認できます。

```powershell
Hermit.exe sd-api memory
Hermit.exe sd-api scripts
Hermit.exe sd-api unload-checkpoint
Hermit.exe sd-api reload-checkpoint
Hermit.exe sd-api routes
Hermit.exe sd-api request --sd-api-method GET --sd-api-path /internal/ping
Hermit.exe sd-api websocket --sd-api-path /queue/join --sd-api-ws-send '{"fn_index":0,"session_hash":"<session>"}' --sd-api-ws-receive-count 5
Hermit.exe sd-api gradio --sd-api-gradio-api-name /predict --sd-api-options '["prompt text"]'
Hermit.exe sd-api gradio --sd-api-gradio-fn-index 0 --sd-api-options '["prompt text"]'
Hermit.exe sd-api gradio-info --sd-api-gradio-path-prefix /webui --sd-api-options '{"serialize":false}'
Hermit.exe sd-api gradio-queue-status --sd-api-gradio-path-prefix /webui
Hermit.exe sd-api gradio-startup-events --sd-api-gradio-path-prefix /webui
Hermit.exe sd-api request --sd-api-method POST --sd-api-path /login --sd-api-body-file gradio-login-form.txt --sd-api-content-type application/x-www-form-urlencoded --sd-api-show-response-headers
Hermit.exe sd-api gradio --sd-api-gradio-api-name /predict --sd-api-options '["prompt"]' --sd-api-headers '{"Cookie":"access-token-unsecure=<cookie>"}'
Hermit.exe sd-api gradio-reset --sd-api-gradio-path-prefix /webui --sd-api-options '{"session_hash":"shared-session","fn_index":0}'
Hermit.exe sd-api gradio --sd-api-gradio-fn-index 1 --sd-api-options '[null]' --sd-api-gradio-files '{"0":"input.png"}'
Hermit.exe sd-api gradio --sd-api-gradio-fn-index 2 --sd-api-options '["prompt"]' --sd-api-gradio-output-dir output
```

汎用 `request` と `stream` では method・path・body・header を指定できます。JSON は `--sd-api-options`、raw / multipart body は `--sd-api-body-file` と `--sd-api-content-type`、追加 header は `--sd-api-headers` に渡します。応答は text / JSON / XML ならテキスト、それ以外は標準出力へ bytes で出力します。`stream` は受信 chunk を逐次転送します。`websocket` は任意 path に接続し、JSON object を `--sd-api-ws-send` で送り、`--sd-api-ws-receive-count` 件を受信します。binary frame は base64 JSON envelope として出力します。`sd-api request --sd-api-show-response-headers` は応答 header を stderr に表示します。Gradio `/login` の application/x-www-form-urlencoded body file を `request` で送信し、表示された `Set-Cookie` pair を `--sd-api-headers '{"Cookie":"..."}'` で Gradio 操作へ渡せます。Cookie を含む可能性があるため、response header 出力は必要時だけ有効にし、表示内容は秘密として扱ってください。`server-kill`、`server-restart`、`server-stop` の使用には、WebUI 起動時の `--api-server-stop` が必要です。

`gradio-info` は Gradio `/info` の名前付き・番号付き API endpoint schema を取得し、`gradio-queue-status` は queue 件数と推定待ち時間を取得します。`gradio`、`gradio-info`、`gradio-queue-status`、`gradio-reset` は `--sd-api-headers` で Cookie header を受け取ります。`gradio-reset` は指定 session の function iterator を停止し、`session_hash` と `fn_index` を `--sd-api-options` に指定します。同じ session hash は `gradio` 呼び出しの `--sd-api-gradio-session-hash` に指定してください。`--sd-api-options '{"serialize":false}'` は未変換 schema を選びます。`--sd-api-gradio-path-prefix` は reverse proxy 下の mount path に使えます。`gradio` は Gradio `/config` の dependency を `--sd-api-gradio-fn-index` または `--sd-api-gradio-api-name` で選びます。API 名は dependency の `api_name` と照合され、どちらか一方を指定します。対応する入力順の JSON array を `--sd-api-options` に渡します。Gradio 3.2 以降で queue が有効なら queue WebSocket、そうでなければ `/api/predict/` HTTP API を使います。`--sd-api-gradio-files` は input index と local path の JSON object です。`file` / `uploadbutton` は `/upload` へ multipart upload し、`image` は data URI、`audio` / `video` / `model3d` は Gradio FileData、標準 JSON serializer の component はファイル内容を JSON として変換します。Gallery input には画像ファイル群と `captions.json` を含む directory を指定します。複数ファイル input には serializer が受け付ける path array を指定できます。`--sd-api-gradio-output-dir` を指定すると、image/file/video/gallery と標準 JSON serializer の出力を保存し、返却 JSON 内の値を保存パスに置き換えます。サーバー側ファイルは `/file=` route から取得し、streaming FileData は `/stream/{session_hash}/{run}/{component_id}` から最後まで読み込んで保存します。Gallery は画像群と `captions.json` を含む directory として保存します。対応する serializer と変換方式は実行中 `/config` に基づきます。必要なら共有 state 用 session hash と reverse proxy の path prefix を `--sd-api-gradio-session-hash`、`--sd-api-gradio-path-prefix` で指定できます。これら以外の値や custom serializer の入力は、component が受け取る serialized JSON 値を `--sd-api-options` に直接渡せます。Hermit はその値を変更せず送信し、未知の serializer の出力も JSON のまま返します。output-dir による custom file の自動変換は行いません。
`gradio-startup-events` は GET `/startup-events` を呼び、startup callback を今回起動した場合は `true`、既に実行済みなら `false` を返します。未実行の場合に Gradio の startup callback を起動する route です。Cookie header と reverse proxy path prefix を指定できます。

API 操作は [バックエンド API 対応表](docs/BACKEND_WEB_API_COVERAGE.md) に記録しています。

WebUI 起動引数で API を有効にします。ポートは WebUI の設定に合わせてください。

```powershell
Hermit.exe generate --backend sd --sd-host localhost --sd-port 7860 --sd-steps 30 --sd-prompt "sky" --sd-output-file "{{datetime}}.png"
```

`--sd-seed-resize-from-h/w` は両モード共通です。img2img だけに別の値を指定するには `--sd-img2img-seed-resize-from-h/w` を使います。専用値が `-1` の場合は共通値を引き継ぎます。

### Style-Bert-VITS2 (`sb`)

Style-Bert-VITS2 の設定で API サーバーを起動します。

```powershell
Hermit.exe generate --backend sb --sb-host localhost --sb-port 5001 --sb-model-name "amitaro" --sb-speaker-id 0 --sb-language JP --sb-text "こんにちは" --sb-output-file "{{datetime}}.wav"
Hermit.exe generate --backend sb --sb-audio-path "models/amitaro/output.wav" --sb-output-file retrieved.wav
```

`--sb-audio-path` を指定すると音声合成の代わりに、サーバー上の WAV を既定の `GET /tools/get_audio?path=...` から取得します。古いサーバーが大文字 route を使う場合は `--sb-audio-target /tools/GetAudio` で切り替えられます。

音声生成と取得では、応答の `Content-Type: audio/wav` と RIFF/WAVE 形式の header を検証してから保存します。

Style-Bert-VITS2 の `/voice` が `text` query を再デコードする文字 encoding を受け付ける構成では、`--sb-encoding utf-8` のように指定できます。省略すると `encoding` は送信しません。

Style-Bert-VITS2 Editor API は汎用 `backend-api request --backend sb` から呼び出せます。Editor の既定 port は 8000 なので `--llm-port 8000` を指定し、`/api/version`、`/api/synthesis`、`/api/user_dict` などを選びます。JSON body を送る場合は `--llm-api-options <json>` と `--llm-api-content-type application/json` を指定してください。
Editor のモデル一覧は `models editor-list --backend sb` から取得できます。既定 port は 8000 で、既知の `TTSModelInfo` response schema を検証します。`--llm-host` と `--llm-port` で接続先を変更できます。
Editor の version は `editor version --backend sb` で取得できます。GET `/api/version` に固定し、共有 API pipeline が JSON string response を検証します。既定 port は 8000 です。
Editor の G2P は `editor g2p --backend sb --llm-prompt <text>`、テキスト正規化は `editor normalize --backend sb --llm-prompt <text>` で実行できます。`--llm-prompt` が空なら `--llm-prompt-file` を入力として読み、JSON request と既知の応答 schema を共有 API pipeline で検証します。既定 port は 8000 です。
Editor の音声合成は `editor synthesis --backend sb --llm-api-options <json> --sb-output-file <file>` で実行できます。JSON body には Editor の `SynthesisRequest` を指定します。複数行は `editor multi-synthesis` と `{"lines":[...]}` を使います。両 route は request schema と WAV response を検証してからファイルへ保存します。既定 port は 8000 です。
Editor の辞書一覧・追加・更新・削除にはそれぞれ `editor dictionary-list`、`editor dictionary-add`、`editor dictionary-update`、`editor dictionary-delete` を使います。追加・更新には `--llm-api-options` の `surface`、`pronunciation`、`accent_type` と任意の `priority` を含む JSON が必要です。更新・削除には `--sb-editor-word-id <uuid>` が必要です。応答の UUID と status code、辞書 schema を検証します。既定 port は 8000 です。

Editor の `/api/version`、`/api/g2p`、`/api/normalize`、`/api/models_info`、`/api/user_dict` は既知の応答 schema を検証してから出力します。辞書は UUID を key に各 word record を value とする object です。`/api/synthesis` と `/api/multi_synthesis` は WAV の media type と RIFF/WAVE signature を検証し、user dictionary の作成・更新・削除は status code と UUID 応答を検証します。
JSON body を使う G2P/normalize、synthesis/multi-synthesis、辞書書込み routes は既知の必須 field と型を request 送信前に検証します。合成言語は `JP`、`EN`、`ZH` を受け付け、辞書 priority は `0`〜`10` に制限します。辞書 UUID は canonical lowercase form を使います。

### ComfyUI (`cu`)

ComfyUI を起動し、API 用 workflow JSON をファイルに保存します。`--cu-prompt-file` にそのファイルを指定します。

```powershell
Hermit.exe generate --backend cu --cu-host localhost --cu-port 8188 --cu-prompt-file workflow.json --cu-output-directory output
```

workflow の入力画像は `--cu-upload-images name=path` 形式で登録できます。アップロード後のサーバー側ファイル名はマクロ変数 `name` として workflow の展開に使えます。複数の画像を指定する場合は値を複数渡します。

```powershell
Hermit.exe generate --backend cu --cu-prompt-file workflow.json --cu-upload-images source=images/source.png mask=images/mask.png
```

ComfyUI が返す生成ファイルは `--cu-output-directory` に保存されます。`--cu-preserve-subdirectories` を有効にするとサーバー側のサブディレクトリ構成を保ちます。

#### Queue と job

`queue` / `history` で実行待ち・完了済み workflow を確認し、`interrupt` / `free` で実行を制御します。`jobs`、`job`、`job-cancel`、`jobs-cancel` は job 状態の検索・取得・取消に使います。検索条件は `--cu-api-options` に渡します。

```powershell
Hermit.exe comfy queue
Hermit.exe comfy history --cu-api-options '{"max_items":100,"offset":0}'
Hermit.exe comfy interrupt --cu-api-options '{"prompt_id":"prompt-id"}'
Hermit.exe comfy jobs --cu-api-options '{"status":"pending,in_progress","limit":50}'
Hermit.exe comfy job --cu-prompt-id "job-uuid"
Hermit.exe comfy job-cancel --cu-prompt-id "job-uuid"
```

ComfyUI が標準 route に登録する `/api/` 別名を使う場合は `--cu-api-prefix api` を指定します。既定値 `legacy` は従来の route を使います。`comfy events` も `/api/ws` へ接続します。`/api/jobs` や `/api/workflow_templates/...` のように元から `/api/` を含む HTTP 操作には prefix を重ねません。

```powershell
Hermit.exe comfy history --cu-api-prefix api --cu-api-options '{"max_items":100,"offset":0}'
```

#### Workflow と node

`object-info` は node schema、`workflow-templates` は template 一覧を取得します。template JSON は `template-file` で保存できます。`default-workflow`、`prompt-status`、`i18n`、`web-ui` はそれぞれ既定 workflow、queue 状態、翻訳データ、UI を取得します。

```powershell
Hermit.exe comfy object-info --cu-node-class "KSampler"
Hermit.exe comfy workflow-templates
Hermit.exe comfy template-file --cu-template-path "ExampleNode/example_workflows/sample.json" > sample.json
Hermit.exe comfy default-workflow
Hermit.exe comfy prompt-status
```

#### Model と画像

`models`、`models-folder`、`embeddings`、`extensions`、`features`、`system-stats` はサーバー情報を取得します。画像・mask の upload には `--cu-upload-file` を使い、multipart の追加 field は `--cu-api-options` で指定します。`view` や `userdata-get` の binary 応答を保存するときは shell redirect を使います。

```powershell
Hermit.exe comfy models
Hermit.exe comfy models-folder --cu-model-folder checkpoints
Hermit.exe comfy system-stats
Hermit.exe comfy upload-image --cu-upload-file images/input.png --cu-api-options '{"type":"input","subfolder":"references"}'
Hermit.exe comfy view --cu-api-options '{"filename":"image.png","type":"output","subfolder":""}' > image.png
Hermit.exe comfy view-metadata --cu-metadata-folder checkpoints --cu-api-options '{"filename":"model.safetensors"}'
```

`comfy request` は標準 API、`--enable-assets` で有効化された Asset API、custom-node の HTTP route を method/path 指定で呼び出します。JSON body は `--cu-api-options`、任意 bytes は `--cu-api-body-file` と `--cu-api-content-type` で渡せます。追加 header は JSON map の `--cu-api-headers` に指定し、binary response は `--cu-api-raw-response` で改行を付けず標準出力へ書きます。既に `/api/` で始まる route は `--cu-api-prefix api` を付けても二重 prefix になりません。ComfyUI frontend-internal `/internal/...` sub-app routes は `/api/` alias を持たないため、`api` を選択していても `/internal/...` のまま送信します。これらは upstream が frontend 専用・非安定 API としているため、CLI の一般用途向け契約ではありません。

`/api/deploy/summary` と `/api/deploy/bundle` も呼び出せます。bundle 操作はインストール snapshot と model inventory を Comfy builder へ送信し、Bearer または `X-API-Key` 認証が必要です。ComfyUI の offline mode では利用できません。

ユーザー設定 route も汎用 request から呼び出せます。multi-user server では `--cu-user-id` が `comfy-user` header に使われます。

```powershell
Hermit.exe comfy request --cu-api-method GET --cu-api-path '/api/assets?tags_all=output&limit=20'
Hermit.exe comfy request --cu-api-method POST --cu-api-path /api/assets/from-hash --cu-api-content-type application/json --cu-api-options '{"hash":"blake3:...","tags":["output"]}'
Hermit.exe comfy request --cu-api-method GET --cu-api-path /api/assets/01234567-89ab-cdef-0123-456789abcdef/content --cu-api-raw-response > asset.bin
Hermit.exe comfy asset-upload --cu-upload-file renders/image.png --cu-api-options '{"name":"image","tags":["output"],"user_metadata":{"workflow":"demo"}}'
Hermit.exe comfy asset-list --cu-api-options '{"tags_all":["output"],"limit":50,"sort":"created_at","order":"desc"}'
Hermit.exe comfy asset-upload --cu-api-options '{"hash":"blake3:<existing-64-hex-hash>","tags":["output"]}'
Hermit.exe comfy request --cu-api-method POST --cu-api-path /settings/theme --cu-api-prefix api --cu-user-id example_user_id --cu-api-content-type application/json --cu-api-options '"dark"'
```

`asset-list` は `--enable-assets` で有効化された Asset API からタグ・名前・cursor/offset で一覧を絞り込みます。`asset-upload` も同じ Asset API を使います。既存 content hash が分かる場合は、例の hash placeholder を実在する値へ置き換えて file を省略できます。`tags` には `input`、`models`、`output` のいずれか1つを含め、`models` では `model_type:<folder>` も指定します。呼び出しごとに asset reference が作成されるため、再試行前に応答を確認してください。

#### Users と userdata

`users` はユーザー情報を返します（応答は ComfyUI の multi-user 設定により異なります）。`user-create` は `username` を使った作成操作です。`userdata-list` は legacy file listing、`userdata-list-v2` は file / directory listing を返します。`userdata-get` / `put` / `move` / `delete` はファイル操作です。remote path は slash 区切りの相対パスで、path traversal は拒否されます。multi-user server では必要に応じて `--cu-user-id` を指定します。

```powershell
Hermit.exe comfy users
Hermit.exe comfy user-create --cu-api-options '{"username":"Example User"}'
Hermit.exe comfy userdata-list-v2 --cu-api-options '{"path":"settings"}'
Hermit.exe comfy userdata-get --cu-userdata-path settings/config.json --cu-user-id example_user_id > config.json
Hermit.exe comfy userdata-put --cu-userdata-path settings/config.json --cu-upload-file config.json --cu-api-options '{"overwrite":true}'
```

`comfy events` は WebSocket の text frame を JSON、binary frame を Base64 JSON として出力します。`--cu-event-count` の既定値 `0` は、接続を中断するまで受信を続けます。

```powershell
Hermit.exe comfy events --cu-client-id "hermit-client" --cu-event-count 20
```

Agent package などの WebSocket route には `comfy websocket` を使います。path は接続先 package の版に合わせて指定し、JSON object の text frame を任意に送信して、指定数の frame を受信します。`--cu-api-headers` と `--cu-user-id` は handshake header に使われます。Agent frontend の local self-hosted 接続で使う query token は `--cu-api-ws-token` で渡せます。既存 query は保持され、token は URL query としてエンコードされます。既存の `comfy events` と `/ws` の動作はそのままです。
ComfyUI Agent が有効な環境では、HTTP identity と saved-workflow index を `comfy request` から、Agent event/CRDT socket を `comfy websocket` から利用できます。local Agent の `POST /api/agent/owner` はアカウント切替時に前アカウント credential を扱う handoff endpoint です。接続先 package の版を確認し、credential をコマンド履歴へ直接記載しないでください。

```powershell
Hermit.exe comfy request --cu-api-method GET --cu-api-path /api/agent/identity
Hermit.exe comfy request --cu-api-method GET --cu-api-path /api/workflows
Hermit.exe comfy websocket --cu-api-path /api/agent/events --cu-api-ws-token '<local-agent-token>' --cu-api-ws-receive-count 5
```

```powershell
Hermit.exe comfy websocket --cu-api-path /api/agent/events --cu-api-ws-token '<local-agent-token>' --cu-api-ws-receive-count 5
```

## プロンプト、反復、マクロ

`tg` / `kc` モードでは、既定で `--llm-prompt-file prompt` の内容を読み、展開後のテキストを送信します。`--llm-prompt` に値を直接渡すと、プロンプトファイルより直接指定した文字列が使われます。生成結果は `--llm-output-file output` に追記されます。

マクロは `{{...}}` で囲みます。たとえば過去の出力から末尾 1024 トークンを取り込むには、prompt ファイルに次のように書きます。

```text
これまでの内容:
{{tail(file("output"), 1024)}}
```

`head` / `tail` などのトークン数指定関数は、`tg` / `kc` の token-count API を使います。

たとえば、phase ごとの指示を prompt に埋め込み、複数回の生成を一つの実行で繰り返せます。出力ファイル名には反復番号を展開できます。

```text
検討段階: {{phase}}
これまでの生成結果:
{{tail(file("chapter.md"), 1024)}}
前の結果を踏まえ、この段階の観点から内容を発展させてください。
```

```powershell
New-Item -ItemType File -Force chapter.md | Out-Null
Hermit.exe generate --backend tg --iteration-count 2 --iteration-phases outline draft revise --llm-prompt-file prompt --llm-output-file chapter.md
```

空の `chapter.md` を用意してから実行すると、各 phase の生成を同じファイルに追記し、次の phase は直近の最大1024 tokenを prompt に取り込みます。2回の反復で3 phaseずつを連続実行し、その履歴をファイルに残します。これにより shell loop や生成の都度の手動貼り付けなしで、段階的な生成を行えます。

日時や反復番号をファイル名に使うこともできます。

```powershell
Hermit.exe generate --backend tg --iteration-count 3 --llm-output-file "chapter-{{N}}-{{datetime}}"
```

式の構文、利用可能な変数と関数、ファイル処理上の注意は [マクロ言語仕様](docs/SPECIFICATION.md#マクロ言語) を参照してください。

`--iteration-phases` に複数の値を渡すと、各反復で phase ごとに処理します。`--llm-paragraphs-file` を指定すると、段落ファイルのリストから phase を読み込みます。現在・前・次の phase は `{{phase}}`、`{{prev_phase}}`、`{{next_phase}}` で参照できます。

`--llm-code-block-extract` を有効にすると、生成 Markdown 内の名前付きコードブロックを個別ファイルへ出力できます。コードブロック名 `stdout` の内容はファイルに保存せず標準出力へ出します。

## サーバープロセス制御

`create-process` モードはサーバーを非同期に起動し、指定したホストとポートに接続できるまで待機します。

```powershell
Hermit.exe server start --process-executable koboldcpp.exe --process-arguments "--model models/model.gguf --port 5000" --process-port 5000
```

`terminate-process` モードは実行ファイル名またはフルパスに一致するプロセスを終了します。プロセス列挙と終了は Windows で実装されています。

```powershell
Hermit.exe server stop --process-executable koboldcpp.exe
```

vLLM の token-in/token-out generation request を停止するには、応答または `X-Request-Id` から得た ID を指定します。endpoint は非同期で中断し、対象 ID の指定が必要です。

```powershell
Hermit.exe server abort-token-requests --backend vllm --llm-server-abort-request-ids generate-tokens-42
```

この操作は `POST /inference/v1/abort_requests` を呼びます。token generation と同じ scale-out endpoint 設定が必要で、vLLM API key を設定している場合は Bearer 認証を使います。`--tokens-only` 起動時に限り、`--llm-api-path /abort_requests` で API key 認証のない alias を明示的に選べます。既存の `server abort-requests` は開発用 endpoint で全 request または指定 ID を停止します。

## 詳細資料

- [開発計画](docs/DEVELOPMENT_PLAN.md): 要求ごとの進捗、作業順、保留事項
- [技術仕様書](docs/SPECIFICATION.md): 実装済み CLI オプション、既定値、マクロ構文、ファイル処理、依存関係
- [バックエンド Web API 対応表](docs/BACKEND_WEB_API_COVERAGE.md): 対象 API の棚卸しと実装・テスト状況
- [課題一覧](docs/ISSUES.md): 既知課題の優先順位、状態、次アクション
- [ビルドとテストの手順](.agents/skills/hermit-build-test/SKILL.md)

## ライセンス

本プロジェクトは [MIT License](LICENSE) の下で提供されています。