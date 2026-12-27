# はじめての Hermit

このチュートリアルでは、Hermit から Ollama の API server に接続してテキストを生成します。基本の生成を確認した後、prompt file、反復実行、INI 設定を使います。

## 前提

- Hermit の実行ファイルが使えること。
- Ollama がインストールされ、API server が起動していること。
- Ollama に生成に使うモデルが用意されていること。以下の例では `llama3.2` を使います。別のモデルを使う場合は、コマンドの model 名を読み替えてください。
- 以下のコマンドは PowerShell で実行します。`hermit.exe` が PATH にない場合は、実行ファイルの場所へ移動するか、フルパスを指定してください。

CMake install で配置した場合、CLI は install prefix の `bin` にあります。Windows では対応する MSYS2/GCC runtime DLL を実行ファイルからロードできる場所に配置してください。配布手順書は `share/Hermit/docs/` にあります。

作業用ディレクトリを作り、そこへ移動します。

```powershell
New-Item -ItemType Directory -Force hermit-tutorial
Set-Location hermit-tutorial
```

## 1. Ollama への接続とモデルを確認する

まず、Ollama server が応答することを確認します。

```powershell
hermit.exe health check --backend ollama
```

成功すると `Ollama is running` が表示されます。接続できない場合は、Ollama server が起動しているか確認してください。Ollama の既定接続先は `localhost:11434` です。

利用可能なモデルは次のように一覧できます。

```powershell
hermit.exe models list --backend ollama
```

一覧に `llama3.2` がなければ、Ollama 側にモデルを用意し、以降のコマンドでは一覧に表示された model 名を指定してください。

## 2. 最初のテキストを生成する

`generate` に backend、model、prompt を指定します。

```powershell
hermit.exe generate --backend ollama --model llama3.2 --prompt "雨の日に読む短い物語を、3文で書いてください。" --output-file story.txt
```

生成結果は `story.txt` に保存されます。テキスト生成の `--output-file` は結果を追記するため、同じファイルへ再実行すると内容が追加されます。新しく生成し直したい場合は、別の出力ファイル名を指定するか、既存ファイルを自分で退避・削除してください。

## 3. prompt をファイルで管理する

長い prompt は `--prompt-file` に分けておくと編集しやすくなります。
以下では PowerShell の版によらず、prompt file を UTF-8（BOM なし）で保存します。

```powershell
$prompt = @'
あなたは簡潔な文章を書く編集者です。
次の題材について、読みやすい短い紹介文を書いてください。
題材: 小さな町の図書館
'@
[System.IO.File]::WriteAllText('prompt.txt', $prompt, [System.Text.UTF8Encoding]::new($false))
```

prompt file を指定して生成します。

```powershell
hermit.exe generate --backend ollama --model llama3.2 --prompt-file prompt.txt --output-file library-intro.txt
```

`--prompt` と `--prompt-file` の両方を指定し、`--prompt` が空でなければ、inline の値が優先されて file は読み込まれません。`--prompt` が空なら `--prompt-file` を読み込みます。通常はどちらか一方を指定してください。

## 4. 反復実行して結果を比べる

`--iteration-count` で同じ生成処理を繰り返せます。`{{iteration}}` は1から始まる反復番号に展開されます。

```powershell
$prompt = @'
反復番号 {{iteration}}。小さな町の図書館を紹介する文章を、2文で書いてください。
'@
[System.IO.File]::WriteAllText('prompt.txt', $prompt, [System.Text.UTF8Encoding]::new($false))

hermit.exe generate --backend ollama --model llama3.2 --prompt-file prompt.txt --iteration-count 3 --output-file library-variants.txt
```

この例では3回生成し、各結果を `library-variants.txt` に追記します。モデルの応答は実行ごとに異なる場合があります。比較をやり直すときは、別の出力ファイル名を使ってください。

## 5. よく使う設定を INI に置く

毎回指定する値は `config.ini` に書けます。

```ini
backend = ollama
model = llama3.2
prompt-file = prompt.txt
output-file = from-config.txt
iteration-count = 2
```

設定ファイルを読み込んで実行します。

```powershell
hermit.exe generate
```

Hermit は既定で作業ディレクトリの `config.ini` を読み込みます。別のファイルを使う場合は `--config` で指定します。command line で同じ option を指定した値は INI の値より優先されます。たとえば出力先だけ変える場合:

```powershell
hermit.exe generate --output-file another-run.txt
```

## 次に試す

- [backend を切り替えて生成する](WORKFLOW_TUTORIAL.md)
- [文章から画像と音声を作る](MEDIA_WORKFLOW_TUTORIAL.md)

- 他の backend、画像・音声生成、ComfyUI workflow の操作は [技術仕様書](SPECIFICATION.md) を参照してください。
- command ごとの option は `hermit.exe <command> --help` で確認できます。
- backend ごとの操作、利用条件、option の既定値と適用範囲は[技術仕様書](SPECIFICATION.md)を参照してください。
