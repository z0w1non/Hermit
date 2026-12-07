# Hermit

言語: 日本語 | [English](docs/README/en/README.md)

Hermit は、ローカルまたはネットワーク上の生成 AI サーバーを使う C++20 製 CLI です。テキスト・画像・音声・動画の生成、ComfyUI workflow の実行、プロンプトの反復処理をコマンドラインから行えます。

## まず使う

Hermit と利用する backend を用意し、その API server を起動します。たとえば Ollama でテキストを生成する場合:

```powershell
Hermit.exe generate --backend ollama --model llama3.2 --prompt "短い自己紹介を書いてください" --output-file answer.txt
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

Hermit が各 backend の全 API に対応しているわけではありません。操作ごとの対応状況と制約は[バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md)を参照してください。

## よく使う操作

| 用途 | command |
| --- | --- |
| テキスト生成 | `generate` |
| 画像生成 | `generate --backend stable-diffusion-webui` |
| 音声合成 | `generate --backend style-bert-vits2` |
| ComfyUI workflow | `generate --backend comfyui` |
| backend API を直接呼び出す | `backend-api request` |

まずは上の Ollama 例を試してください。他の backend では `--backend` と必要な option が異なります。個別 command の設定は `Hermit.exe <command> --help` で確認できます。
全 option の既定値・適用範囲は[技術仕様書](docs/SPECIFICATION.md)、登録状況は[CLI option 台帳](docs/CLI_OPTION_INVENTORY.md)を参照してください。

### プロンプトと設定

`--prompt` で文章を直接渡すか、`--prompt-file` でファイルを指定します。`--output-file` は生成結果の保存先です。INI 設定を使う場合は同名 option を `config.ini` に記述できます。コマンドラインの値が優先されます。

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
