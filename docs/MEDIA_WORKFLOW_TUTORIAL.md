# 文章から画像と音声を作る

## 準備

Windows PowerShell で Hermit を実行できる状態にします。llama.cpp、Stable Diffusion WebUI、Style-Bert-VITS2 の API server と各モデルを用意します。以下は各 server の既定接続先を使用します。接続先が異なる場合は、生成 command の backend 別 host・port を指定してください。非対話実行では標準入力を閉じるか、明示的に入力を渡してください。

## 生成する

新しい作業 directory で実行します。保存した文章を画像用説明と音声の入力に使います。生成文に含まれる `{{...}}` をそのまま渡すため macro 展開を無効にします。text の出力 file は追記され、Windows の text mode では改行が CRLF になります。再実行時は新しい名前を選んでください。音声 server の入力文字数制限を確認し、生成文が長い場合は音声用の短い文章を別途用意してください。

```powershell
hermit.exe generate --macros-enabled false --backend llama-cpp --model "local-model" --prompt "夕焼けの風景を短く説明してください。" --output-file description.txt
if ($LASTEXITCODE -ne 0) { throw "Text generation failed" }
$description = (Get-Content -Raw -Encoding utf8 description.txt).Trim()
hermit.exe generate --macros-enabled false --backend stable-diffusion-webui --stable-diffusion-webui-prompt $description --stable-diffusion-webui-negative-prompt "blur" --stable-diffusion-webui-output-file scene.png
if ($LASTEXITCODE -ne 0) { throw "Image generation failed" }
hermit.exe generate --macros-enabled false --backend style-bert-vits2 --style-bert-vits2-text $description --style-bert-vits2-output-file scene.wav
if ($LASTEXITCODE -ne 0) { throw "Audio generation failed" }
```

## 途中から再開する

画像生成で失敗した場合は、保存済みの文章を使って画像だけを再生成できます。失敗時の出力が存在する場合は内容を確認し、新しい保存先を指定してください。

```powershell
$description = (Get-Content -Raw -Encoding utf8 description.txt)
hermit.exe generate --macros-enabled false --backend stable-diffusion-webui --stable-diffusion-webui-prompt $description --stable-diffusion-webui-negative-prompt "blur" --stable-diffusion-webui-output-file scene-retry.png
if ($LASTEXITCODE -ne 0) { throw "Image generation failed" }
```

比較用の実行例では `media_workflow_direct.cjs image <diffusion-url> <text-file> <image-file>` または `media_workflow_hermit.ps1 -Command image -TextFile <text-file> -ImageFile <image-file>` を使用します。接続先が異なる場合は各例の接続設定を指定してください。

`description.txt` と `scene.png` が正常に保存された後に音声生成が失敗した場合は、server の状態を確認し、保存済みの文章を読み直して音声だけを実行します。失敗時に出力 file が存在する場合は内容を確認し、新しい名前を指定してください。

```powershell
$description = (Get-Content -Raw -Encoding utf8 description.txt).Trim()
hermit.exe generate --macros-enabled false --backend style-bert-vits2 --style-bert-vits2-text $description --style-bert-vits2-output-file scene-retry.wav
if ($LASTEXITCODE -ne 0) { throw "Audio generation failed" }
```

終了状態と接続設定の詳細は [技術仕様書](SPECIFICATION.md) を参照してください。
