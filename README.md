# Hermit

Language: 日本語 | [English](docs/README/en/README.md)

![Hermit workflow: prompt through connected AI backends to generated outputs](assets/branding/hermit-workflow-hero.png)

Hermit は、ローカルまたはリモートの生成 AI server を command line から使う C++20 ツールです。1つの CLI から複数の backend に接続し、テキスト・画像・音声の生成や、対応する API 操作を実行できます。

## まず使う

Hermit と利用する backend を用意し、backend の API server を起動します。Ollama でテキストを生成する例:

```powershell
Hermit.exe generate --backend ollama --model llama3.2 --prompt "短い自己紹介を書いてください。"
```

生成結果をファイルに保存する場合は `--output-file` を指定します。

```powershell
Hermit.exe generate --backend ollama --model llama3.2 --prompt "短い自己紹介を書いてください。" --output-file answer.txt
```

長い prompt は `--prompt-file` に置けます。よく使う設定は `config.ini` に保存でき、command line から指定した値が優先されます。反復生成の番号は prompt 内で `{{iteration}}` と書いて使えます。macro 展開は既定で有効です。停止する場合は `--macros-enabled false` または INI の `macros-enabled = false` を指定します。

```ini
backend = ollama
model = llama3.2
prompt-file = prompt.txt
output-file = answer.txt
```

## 対応する backend と操作

Hermit は Ollama、LM Studio、llama.cpp、vLLM、Text Generation Web UI、KoboldCpp、AUTOMATIC1111、Style-Bert-VITS2、ComfyUI などに対応します。利用できる操作や各 backend の条件は[バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md)を参照してください。

```powershell
# 画像生成
Hermit.exe generate --backend stable-diffusion-webui

# 音声合成
Hermit.exe generate --backend style-bert-vits2

# ComfyUI workflow
Hermit.exe generate --backend comfyui

# command の使い方を表示
Hermit.exe generate --help
```

backend 接続先や各 command の option は `Hermit.exe <command> --help` で確認できます。すべての backend が同じ機能や option を持つわけではありません。共通 CLI と backend 固有の設定については[技術仕様書](docs/SPECIFICATION.md)を参照してください。

## ビルドと開発

現在の開発・検証対象は Windows x64 です。ビルドとテストは project launcher から実行します。

```powershell
./build.ps1 build
./build.ps1 test
```

Linux/macOS の環境準備と実行検証は無期限保留です。詳細は[ビルドとテスト](docs/TESTING.md)を参照してください。

## 資料

- [はじめての Hermit](docs/TUTORIAL.md): Ollama への接続、生成、prompt file、反復、INI 設定を試すチュートリアル
- [技術仕様書](docs/SPECIFICATION.md): CLI と現行実装の詳細
- [バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md): backend ごとの操作と対応状況
- [CLI option 台帳](docs/CLI_OPTION_INVENTORY.md): option の登録と適用範囲
- [資料ガイド](docs/README.md): 資料の役割と正本

## ライセンス

Hermit は [MIT License](LICENSE) の下で提供されています。第三者依存のライセンスと通知は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) を参照してください。
