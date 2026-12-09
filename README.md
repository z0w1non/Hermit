# Hermit

言語: 日本語 | [English](docs/README/en/README.md)

Hermit は、ローカルまたはネットワーク上の生成 AI サーバーを使う C++20 製 CLI です。テキスト・画像・音声・動画の生成、ComfyUI workflow の実行、プロンプトの反復処理をコマンドラインから行えます。

## まず使う

Hermit と利用する backend を用意し、その API server を起動します。たとえば Ollama でテキストを生成する場合:

```powershell
Hermit.exe generate --backend ollama --model llama3.2 --prompt "短い自己紹介を書いてください" --output-file answer.txt
```

Ollama native `/api/generate` の sampling 値も指定できます。これらの provider 専用 option は native route に限られます。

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
| ComfyUI workflow | `generate --backend comfyui` |
| backend API を直接呼び出す | `backend-api request` |
| Ollama Web 検索・取得 | `web search --backend ollama` / `web fetch --backend ollama` |
| embeddings を作成する | `embeddings create --backend vllm --model <model> --embedding-input "text"` |

Text Generation Web UI と vLLM の `/v1/embeddings` では、`--embedding-token-ids '[[11,12],[21,22,23]]'` で token ID の batch を指定できます。vLLM では `--model` も指定してください。

llama.cpp の realtime transcription では `--model <id>` を任意指定すると router の model を選択できます。省略時は server 側で選択した model を使います。PCM16 mono file と sample rate も必要です。

Ollama の Web search/fetch は hosted target が既定で、API key を使います。`--ollama-web-target local` は Ollama v0.18.0 以降の experimental route を選びます。Ollama server 自身の sign-in と cloud access が必要で、client の `--api-key` は併用できません。

まずは上の Ollama 例を試してください。他の backend では `--backend` と必要な option が異なります。個別 command の設定は `Hermit.exe <command> --help` で確認できます。
全 option の既定値・適用範囲は[技術仕様書](docs/SPECIFICATION.md)、登録状況は[CLI option 台帳](docs/CLI_OPTION_INVENTORY.md)を参照してください。

### プロンプトと設定

`--prompt` で文章を直接渡すか、`--prompt-file` でファイルを指定します。`--output-file` は生成結果の保存先です。INI 設定を使う場合は同名 option を `config.ini` に記述できます。コマンドラインの値が優先されます。

`--network-connect-timeout` は backend への接続 timeout 秒数で、既定値は10秒です (1..2147483)。`--network-request-timeout` は backend request の timeout 秒数で、通常は `0`（無制限）です。vLLM `speech duplex` と `robot-policy session` は省略時600秒です。request timeout の適用単位は HTTP/WebSocket transport によって異なり、共通の応答完了時間を保証しません。

```ini
backend = ollama
model = llama3.2
prompt-file = prompt.txt
output-file = answer.txt
```

複数回の生成、phase、prompt 内の `{{...}}` macro によるファイル・日時・乱数の利用にも対応します。子 process を起動する `exec(...)` macro は既定で無効です。詳細は[macro 仕様](docs/SPECIFICATION.md#マクロ言語)を参照してください。

### API を直接呼び出す

専用 command がない endpoint は、対応 backend で `backend-api request` を使って呼び出せます。HTTP stream と WebSocket にも対応します。汎用 transport で接続できることは、その endpoint 専用の schema 検証や workflow に対応していることを意味しません。詳しくは[API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md)を参照してください。

## ビルドと開発

Windows では `./build.ps1`、Debian/Ubuntu と macOS では `bash ./bootstrap-posix-toolchain.sh` を使います。

```powershell
./build.ps1 build
./build.ps1 test
```

toolchain、test、platform ごとの条件は[ビルドとテストの手順](docs/TESTING.md)、依存関係と license は[依存関係一覧](docs/DEPENDENCIES.md)を参照してください。Linux/macOS の build・runtime matrix は未検証です。

## 資料

- [技術仕様書](docs/SPECIFICATION.md): CLI、設定、macro、ファイル処理など現行実装の説明
- [バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md): upstream API ごとの対応・未対応範囲
- [CLI option 台帳](docs/CLI_OPTION_INVENTORY.md): option の登録、適用範囲、consumer
- [ビルドとテスト](docs/TESTING.md): toolchain と test の実行手順
- [課題一覧](docs/ISSUES.md): 既知課題と次の作業
- [資料ガイド](docs/README.md): 資料の役割と正本

## ライセンス

本プロジェクトは [MIT License](LICENSE) の下で提供されています。
第三者依存のライセンス・通知は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) を参照してください。
