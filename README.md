<h1><img src="assets/branding/hermit-mark.svg" alt="" width="44"> Hermit</h1>

言語: 日本語 | [English](docs/README/en/README.md)

![Hermit workflow: prompt through connected AI backends to generated outputs](assets/branding/hermit-workflow-hero.png)

Hermit は、ローカルまたはネットワーク上の生成 AI サーバーを使う C++20 製 CLI です。テキスト・画像・音声・動画の生成、ComfyUI workflow の実行、プロンプトの反復処理をコマンドラインから行えます。

## まず使う

Hermit と利用する backend を用意し、その API server を起動します。たとえば Ollama でテキストを生成する場合:

```powershell
Hermit.exe generate --backend ollama --model llama3.2 --prompt "短い自己紹介を書いてください" --output-file answer.txt
```

Ollama native `/api/generate` では sampling と context window の option も指定できます。`--ollama-num-ctx` を省略すると Ollama の server/model default が使われます。これらの provider 専用 option は native route に限られ、OpenAI-compatible route では受け付けません。

```powershell
Hermit.exe generate --backend ollama --model llama3.2 --prompt "短い自己紹介を書いてください" --ollama-num-ctx 8192 --ollama-num-gpu -1 --top-k 40 --min-p 0.05
```

KoboldCpp は Ollama 互換 `/api/chat` と `/api/generate` も提供します。native request JSON を渡して利用できます。`health check --backend koboldcpp` は v1.97 以降の公開 `/ping` を確認します。既定ポートは 5001 です。

```powershell
Hermit.exe native-chat create --backend koboldcpp --request-json '{"model":"model-name","messages":[{"role":"user","content":"こんにちは"}]}' --api-key "<server-password>"
```

モデル指定が必要な backend では、server にロード済みのモデル名を使います。標準ポートは下表のとおりです。server 側で変更した場合は、そのポートを指定してください。

| Backend | 用途 | 標準ポート |
| --- | --- | ---: |
| Ollama (`ollama`) | テキスト生成、対応する音声・web 操作 | 11434 |
| LM Studio (`lm-studio`) | OpenAI 互換 API によるテキスト生成 | 1234 |
| llama.cpp (`llama-cpp`) | OpenAI 互換 API によるテキスト・マルチモーダル処理 | 9931 |
| vLLM (`vllm`) | OpenAI 互換 API と vLLM-Omni 機能 | 8000 |
| Text Generation Web UI (`text-generation-webui`) | テキスト生成と対応 API 操作 | 5000 |
| KoboldCpp (`koboldcpp`) | テキスト生成と対応 API 操作 | 5001 |
| AUTOMATIC1111 (`stable-diffusion-webui`) | 画像生成と WebUI 操作 | 7860 |
| Style-Bert-VITS2 (`style-bert-vits2`) | 音声合成 | 5001 |
| ComfyUI (`comfyui`) | workflow 実行と成果物取得 | 8188 |

backend port は明示値がない場合に選択した command/backend の標準値を使います。Style-Bert-VITS2 の `generate` は専用 host/port option を使い、Editor API は共有 host/port option と既定 port 8000 を使います。ComfyUI と Stable Diffusion WebUI もそれぞれの backend 専用 host/port option を使います。

Hermit が各 backend の全 API に対応しているわけではありません。操作ごとの対応状況と制約は[バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md)を参照してください。

## よく使う操作

| 用途 | command |
| --- | --- |
| テキスト生成 | `generate` |
| 画像生成 | `generate --backend stable-diffusion-webui` |
| 音声合成 | `generate --backend style-bert-vits2` |
| 音声をリアルタイム文字起こし | `speech realtime-transcribe --backend llama-cpp` |
| llama.cpp slot prompt cache | `slot-cache <save|restore|erase> --backend llama-cpp --llama-cpp-slot-id <id>` |
| ComfyUI workflow | `generate --backend comfyui` |
| backend API を直接呼び出す | `backend-api request` |
| Ollama Web 検索・取得 | `web search --backend ollama` / `web fetch --backend ollama` |
| Ollama 稼働中モデル一覧 | `models running --backend ollama`（既定 `/api/ps`、path override は `--ollama-running-models-target`） |
| Ollama モデルの pull/push | `models pull|push --backend ollama --model-action-json <json>`（既定 `/api/pull` / `/api/push`、path override は `--ollama-model-action-target`） |
| embeddings を作成する | `embeddings create --backend vllm --model <model> --embedding-input "text"` |
| token ID をテキストへ戻す | `tokenize decode --backend llama-cpp --token-ids 101 102` |

Style-Bert-VITS2 で既存の server-side WAV を取得する場合は `generate --backend style-bert-vits2 --style-bert-vits2-audio-path <server-path>` を指定します。値は接続先 server 上の path で、取得した WAV は `--style-bert-vits2-output-file` に保存します。空の場合は通常の音声合成です。

ComfyUI の TLS endpoint を使う場合は、generate と `comfyui` command の `--comfyui-host` に `https://` scheme を付け、port は `--comfyui-port` で指定します。WebSocket actions も同じ設定で WSS を使います。`generate --backend comfyui` では inline workflow JSON の `--comfyui-prompt`、または `--comfyui-prompt-file`（既定 `prompt.json`）を使います。`--comfyui-upload-images reference=images/ref.png` のようにローカル画像を upload して workflow macro に割り当てられます。取得した生成画像は `--comfyui-output-directory`（既定 `output`）に保存します。相対 path は `--path-base` を基準にします。既定では server subfolder を保存先に含めず、`--comfyui-preserve-subdirectories` を有効にすると安全な相対階層を保持します。`comfyui template-file --comfyui-template-path module/relative-file` は server 上の custom node template を取得して stdout に出力します。この値はローカル file path ではありません。`comfyui` command の `--comfyui-user-id` は有効な値を `comfy-user` header として HTTP action と WebSocket handshake に送ります。

`server collective-rpc --backend vllm --vllm-server-collective-rpc-options '{"method":"get_cache_block_count","args":[],"kwargs":{},"timeout":5}'` は指定した worker method を全 worker で実行します。`args` は JSON array、`kwargs` は JSON object とし、値には JSON 型を指定できます。`timeout` は秒数で、省略または `null` は server の無期限待機です。この開発 endpoint は `VLLM_SERVER_DEV_MODE=1` が必要で、upstream は control message のみを送るよう推奨しています。

Text Generation Web UI と vLLM の `/v1/embeddings` では、`--embedding-token-ids '[[11,12],[21,22,23]]'` で非負整数 token ID の batch を指定できます。単一入力は `'[11,12]'` と書けます。空配列や負数は拒否され、`--prompt` / `--embedding-input` とは併用できません。vLLM では `--model` も指定してください。
`tokenize decode` は Text Generation Web UI、KoboldCpp、llama.cpp、vLLM に対応し、`--token-ids` には0以上の整数を1件以上指定します。

vLLM の開発用 server endpoint を使う場合は `server pause --backend vllm --vllm-server-pause-mode <abort|wait|keep>` で generation を一時停止できます。既定の `abort` は実行中 request を中断し、`wait` は完了を待ち、`keep` は request を queue に保持して再開時に処理します。`server sleep --backend vllm --vllm-server-sleep-level <0|1|2>` では sleep の深さを選べます。level 0 は GPU memory を解放せず scheduling を止め、level 1 は weights を CPU に退避して KV cache を破棄し、level 2 は model parameters と KV cache を破棄して weights の再ロードを前提にします。sleep 時も `--vllm-server-sleep-mode <abort|wait|keep>` で in-flight request の扱いを指定でき、既定値は `abort` です。`--vllm-server-sleep-reset-connector` は既定 true で KV connector cache も破棄します。false にすると cache を保持できますが、weights が変わる場合は以前の weights による cache を再利用しないよう true を保ちます。level 0 ではこの option は無視されます。`server reset-prefix-cache --backend vllm` は prefix cache を clear します。既定では実行中 request を preempt せず、request が cache を使っている間は reset できないことがあります。`--vllm-server-reset-running-requests` を付けると実行中 request を待機 queue に戻して reset します。`--vllm-server-reset-external-cache` を付けると external connector-managed cache も対象にします。server 側で `VLLM_SERVER_DEV_MODE=1` が必要です。

llama.cpp の realtime transcription では `--llama-cpp-realtime-sample-rate <Hz>` が必須です（8000〜192000 Hz）。入力はその rate の PCM16 mono raw file（WAV header なし）を指定します。`--model <id>` は任意で、router の model を選択し、省略時は server 側で選択済みの model を使います。vLLM は PCM16 mono 16 kHz 固定で、この sample-rate option は省略可能（明示する場合は16000）です。`slot-cache` は server-side prompt cache を操作します。slot ID は0以上で、save/restore には filename と server 起動時の `--slot-save-path` が必要です。filename は remote server 側で解決し、Hermit がローカル file を読み書きするものではありません。

Ollama の Web search/fetch は hosted target が既定で、API key を使います。`--ollama-web-target local` は Ollama v0.18.0 以降の experimental route を選びます。Ollama server 自身の sign-in と cloud access が必要で、client の `--api-key` は併用できません。

まずは上の Ollama 例を試してください。他の backend では `--backend` と必要な option が異なります。個別 command の設定は `Hermit.exe <command> --help` で確認できます。
全 option の既定値・適用範囲は[技術仕様書](docs/SPECIFICATION.md)、登録状況は[CLI option 台帳](docs/CLI_OPTION_INVENTORY.md)を参照してください。

### プロンプトと設定

`--prompt` で文章を直接渡すか、`--prompt-file` でファイルを指定します。`--output-file` は生成結果の保存先です。INI 設定を使う場合は同名 option を `config.ini` に記述できます。コマンドラインの値が優先されます。

`--network-connect-timeout` は backend への接続 timeout 秒数で、既定値は10秒です (1..2147483)。`--network-request-timeout` は backend request の timeout 秒数で、既定値は300秒、指定可能範囲は1..2147483秒です。vLLM `speech duplex` と `robot-policy session` は省略時600秒です。0はCLI/INIで拒否します。request timeout の適用単位は HTTP/WebSocket transport によって異なり、共通の応答完了時間を保証しません。vLLM `health ready --backend vllm --vllm-server-health-timeout-seconds 45` は各 engine rank の probe wait を server に指定します（server default 20秒）。これは client request timeout と別なので、client timeout が先に満了すると probe 結果を待てません。

```ini
backend = ollama
model = llama3.2
prompt-file = prompt.txt
output-file = answer.txt
```

生成の反復、phase、prompt 内の `{{...}}` macro によるファイル・日時・乱数の利用にも対応します。反復ペナルティは `--repetition-penalty` で指定でき、`1.0` は無効です。Text Generation Web UI は0より大きい有限値を受け付け、1未満は反復を促します。KoboldCpp は1以上を受け付けます。子 process を起動する `exec(...)` macro は既定で無効です。詳細は[macro 仕様](docs/SPECIFICATION.md#マクロ言語)を参照してください。

### API を直接呼び出す

専用 command がない endpoint は、対応 backend で `backend-api request` を使って呼び出せます。HTTP stream と WebSocket にも対応します。汎用 transport で接続できることは、その endpoint 専用の schema 検証や workflow に対応していることを意味しません。詳しくは[API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md)を参照してください。

対応 route の credentials は `--api-key` で指定します。通常は Bearer authorization ですが、Anthropic Messages は backend に応じて `x-api-key` または Bearer、vLLM-Omni の OpenPI session は `Api-Key` scheme を使います。option の登録は command/backend/route ごとに異なり、公開 endpoint や未認証 alias の一部では拒否されます。個々の scope と例外は [CLI option 台帳](docs/CLI_OPTION_INVENTORY.md#api-key-の-credential-consumer)を参照してください。その他の認証 header は `--http-headers` で指定します。

## ビルドと開発

Windows では `./build.ps1`、Debian/Ubuntu と macOS では `bash ./bootstrap-posix-toolchain.sh` を使います。

```powershell
./build.ps1 build
./build.ps1 test
```

toolchain、test、platform ごとの条件は[ビルドとテストの手順](docs/TESTING.md)、依存関係と license は[依存関係一覧](docs/DEPENDENCIES.md)を参照してください。Linux/macOS の build・runtime matrix は未検証です。

## 資料

- [はじめての Hermit](docs/TUTORIAL.md): Ollama を使った接続確認から、生成・反復・INI 設定までのチュートリアル
- [技術仕様書](docs/SPECIFICATION.md): CLI、設定、macro、ファイル処理など現行実装の説明
- [バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md): upstream API ごとの対応・未対応範囲
- [CLI option 台帳](docs/CLI_OPTION_INVENTORY.md): option の登録、適用範囲、consumer
- [ビルドとテスト](docs/TESTING.md): toolchain と test の実行手順
- [課題一覧](docs/ISSUES.md): 既知課題と次の作業
- [資料ガイド](docs/README.md): 資料の役割と正本

## ライセンス

本プロジェクトは [MIT License](LICENSE) の下で提供されています。
第三者依存のライセンス・通知は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) を参照してください。
