# backend を切り替えて生成する

## 準備

Windows PowerShell で `hermit.exe` を実行できる状態にし、利用する backend の API server とモデルを用意します。以下は Ollama、llama.cpp、vLLM の例です。server の接続先とモデル名は環境に合わせて指定してください。非対話実行では標準入力を閉じるか、入力を明示的に渡してください。

## 同じ入力で比較する

モデル一覧で利用可能な ID を確認します。

```powershell
hermit.exe models list --backend ollama
hermit.exe models list --backend llama-cpp
hermit.exe models list --backend vllm
```

以下のモデル名を一覧の ID に置き換えます。各実行の結果を別ファイルへ保存します。テキスト出力ファイルは追記されるため、再実行時は新しい名前を使ってください。

```powershell
$prompt = "小さな図書館を2文で紹介してください。"
hermit.exe generate --backend ollama --model "llama3.2" --prompt $prompt --output-file ollama.txt
if ($LASTEXITCODE -ne 0) { throw "Ollama generation failed" }
hermit.exe generate --backend llama-cpp --model "local-model" --prompt $prompt --output-file llama.txt
if ($LASTEXITCODE -ne 0) { throw "llama.cpp generation failed" }
hermit.exe generate --backend vllm --model "served-model" --prompt $prompt --output-file vllm.txt
if ($LASTEXITCODE -ne 0) { throw "vLLM generation failed" }
```

既定以外の接続先は `--backend-host` と `--backend-port` で指定します。生成設定の意味や既定値は backend に依存します。品質を比較するときはモデル、生成設定、入力を記録し、結果が毎回変わり得ることを考慮してください。

## 失敗した操作を確認する

終了状態が非ゼロの場合は stderr の分類を確認します。接続失敗では server の起動状態と port、入力エラーでは `generate --help` とモデル ID を確認します。成功済みのファイルを確認し、失敗した操作だけを新しい出力名で実行します。

画像・音声の生成は [制作工程の手順](MEDIA_WORKFLOW_TUTORIAL.md) を、CLI の入力と出力の詳細は [技術仕様書](SPECIFICATION.md) を参照してください。
