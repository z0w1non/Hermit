# Hermit

Language: 日本語 | [English](docs/README/en/README.md)

![Hermit workflow: prompt through connected AI backends to generated outputs](assets/branding/hermit-workflow-hero-v2.png)

Hermit は、ローカルまたはリモートの生成 AI server を command line から使う C++20 ツールです。1つの CLI から複数の backend に接続し、テキスト・画像・音声の生成や、対応する API 操作を実行できます。

現在 build と実行を確認している環境は Windows x64 です。他 platform の状況は[技術仕様書](docs/SPECIFICATION.md#対応環境)を参照してください。

## ソースから build

Windows x64 では、repository root で PowerShell から build できます。

```powershell
.\build.ps1 build
```

launcher が project-local toolchain を準備し、`build-network\hermit.exe` を生成します。toolchain の詳細は[依存関係資料](docs/DEPENDENCIES.md)を参照してください。実行ファイルが PATH にない場合は、この生成先を指定して起動します。

## まず使う

Hermit の実行ファイルと利用する backend を用意し、backend の API server を起動します。ソースから build する場合は上記の手順を使います。Ollama でテキストを生成する例:

```powershell
hermit.exe generate --backend ollama --model llama3.2 --prompt "短い自己紹介を書いてください。"
```

生成結果をファイルに保存する場合は `--output-file` を指定します。

```powershell
hermit.exe generate --backend ollama --model llama3.2 --prompt "短い自己紹介を書いてください。" --output-file answer.txt
```

長い prompt は `--prompt-file` に置けます。よく使う設定は `config.ini` に保存でき、command line から指定した値が優先されます。反復生成では prompt 内の `{{iteration}}` を1から始まる反復番号として使えます。macro 展開は既定で有効です。停止する場合は `--macros-enabled false` または INI の `macros-enabled = false` を指定します。

```ini
backend = ollama
model = llama3.2
prompt-file = prompt.txt
output-file = answer.txt
```

## 対応する backend と操作

Hermit は Ollama、LM Studio、llama.cpp、vLLM、Text Generation Web UI、KoboldCpp、AUTOMATIC1111、Style-Bert-VITS2、ComfyUI などに対応します。各 backend で利用できる操作や条件は[技術仕様書](docs/SPECIFICATION.md)を参照してください。

```powershell
# 画像生成
hermit.exe generate --backend stable-diffusion-webui --stable-diffusion-webui-prompt "夕焼けの風景"

# 音声合成
hermit.exe generate --backend style-bert-vits2 --style-bert-vits2-text "こんにちは"

# ComfyUI API 形式の workflow file
hermit.exe generate --backend comfyui --comfyui-prompt-file workflow.json

# command の使い方を表示
hermit.exe generate --help
```

backend 接続先や各 command の option は `hermit.exe <command> --help` で確認できます。すべての backend が同じ機能や option を持つわけではありません。共通 CLI と backend 固有の設定については[技術仕様書](docs/SPECIFICATION.md)を参照してください。

## 資料

- [はじめての Hermit](docs/TUTORIAL.md): Ollama への接続、生成、prompt file、反復、INI 設定を試すチュートリアル
- [技術仕様書](docs/SPECIFICATION.md): CLI と現行の製品仕様
- [C++ ライブラリ](docs/CPP_LIBRARY.md): Boost.DLL を使った組み込み方法
- [資料ガイド](docs/README.md): 資料の役割と正本

## ライセンス

Hermit は [MIT License](LICENSE) の下で提供されています。第三者依存のライセンスと通知は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) を参照してください。
