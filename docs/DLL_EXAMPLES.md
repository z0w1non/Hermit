# C/C++ SDK 実行サンプル

公開 API の導入は [クイックスタート](DLL_QUICKSTART.md)、型と所有権は [API リファレンス](DLL_API_REFERENCE.md) を参照してください。用途別の入力は [サンプル索引](DLL_EXAMPLE_INDEX.md) から選べます。

## build

Windows x64/MSYS2/GCC で `.\build.ps1 build-library` を実行します。生成した共有ライブラリと runtime DLL を読み込める状態にしてください。CMake で build tree を install した後、[独立 consumer](../library/examples/CMakeLists.txt) を構成します。以下は対応する toolchain と Boost を検出できる shell で実行します。

```powershell
cmake --install build-network --prefix "$PWD/build-network/sdk-install" --config Release
cmake -S library/examples -B build-network/sdk-consumer "-DCMAKE_PREFIX_PATH=$PWD/build-network/sdk-install"
cmake --build build-network/sdk-consumer --config Release
```

利用側 CMake には C/C++20 compiler、Boost filesystem の検出と対応する generator が必要です。MSYS2 toolchain を project launcher で使用する場合、実際の compiler、generator、make program と Boost の指定は [package test](../library/test_package.cmake.in) と [検証手順](TESTING.md) を参照してください。非 Windows の実行は未検証です。

## C と C++

`hermit_c_example <dll> --check` は C ABI の版、入力失敗、結果解放を確認します。引数を DLL path だけにすると Ollama のモデル一覧を取得します。第2引数には UTF-8 JSON を渡すこともできます。C の例は [abi_example.c](../library/examples/abi_example.c) にあります。

`hermit_consumer <dll> --check` は C++ wrapper と loopback の自己検証です。DLL path だけなら Ollama のモデル一覧を取得します。[stream.cpp](../library/examples/stream.cpp) は同期 callback と取消、[websocket.cpp](../library/examples/websocket.cpp) は受信 envelope を示します。両例は DLL path、host、port を受け取ります。stream 例の末尾に `--cancel` を指定すると最初の chunk で取消します。モデル名は利用可能なものへ変更してください。

## 共有実行例

`hermit_execute_example <dll> <requests.jsonl> <行番号>` は [入力集](../library/examples/requests.jsonl) の1行を実行します。行番号は索引と同じ1始まりです。必要な値を変更する場合は入力集を作業用ファイルへコピーしてください。行の追加・削除時は索引の番号が変わります。

```powershell
$dll = "$PWD/build-network/sdk-install/bin/hermit_library.dll"
$exe = "$PWD/build-network/sdk-consumer/hermit_execute_example.exe"
& $exe $dll library/examples/requests.jsonl 1 --host localhost --port 5000
```

接続先は実際の backend に合わせます。行1は text-generation-webui のモデル一覧です。指定しない場合は backend の既定接続先を使います。入力に既に host、port、api_key がある場合は重複を避けてください。`--key-env NAME` は環境変数から API key を取得します。秘密値を入力集や command line に保存しないでください。

| オプション | 動作 |
| --- | --- |
| `--stream` | callback を渡し、受信 bytes を順次出力します。対象 operation の stream 設定も必要です。 |
| `--cancel` | 最初の callback で取消します。取消成功時は終了コード 0 です。server 側の停止は保証されません。 |
| `--output FILE` | 結果を binary file に保存します。既存 file は拒否します。親 directory は作成しません。失敗時は空または部分 file が残る場合があります。 |
| `--file NAME=PATH` | JSON 内の文字列 `@file:NAME` を指定 file の base64 に置換します。複数回指定できます。 |

音声転写の `@file:audio` には WAV 等を指定します。realtime 転写の `@file:pcm` は WAV header のない PCM16 mono を指定します。llama-cpp の転写は boundary と一致する完全な multipart bytes を `multipart` に指定し、content_type も合わせます。画像の `image`、動画の `video`、intrinsics やイベントの JSON も backend の形式に合わせて指定します。base64 はメモリ上に展開されます。

通常の成功は終了コード 0、Hermit の失敗は 1、サンプルの引数・file エラーは 2 です。失敗時は status と取得できた HTTP status を stderr に出します。stream の chunk は JSON 行の境界を保証しません。binary 出力には `--output` を使ってください。

C/C++ の例は失敗時に status のみを stderr に出し、診断本文や例外本文を出力しません。stream では失敗までに受信した bytes が出力される場合があります。

## 実行条件

索引は公開 operation/backend と管理 action の入力テンプレートです。MODEL、VOICE、ID、server path、workflow、media は実環境の値に置き換えます。stream、WebSocket、gradio、realtime、video-stream 系では callback が必要なため `--stream` を指定してください。WebSocket の path と messages は server protocol に合わせます。生成結果には JSON、raw bytes、callback event があり、形式は [操作リファレンス](DLL_OPERATION_REFERENCE.md) に従います。

管理、削除、停止、upload、モデル取得などは server の状態を変更します。実行前に対象と権限を確認してください。ComfyUI の workflow は server に存在する node と model を含む完全な API workflow に置き換えます。backend の版、起動 option、拡張 API の条件は [backend 契約](DLL_BACKEND_CONTRACTS.md) と [管理 action](DLL_ACTION_REFERENCE.md) を確認してください。全テンプレートの実 server 動作は保証されません。

## 検証

[repeated_models.cpp](../library/examples/repeated_models.cpp) は DLL path と Ollama port を受け取り、同じ Library instance でモデル一覧を4回取得します。各呼出しの経過時間を ms で出力します。CLI・直接 HTTP との比較手順は [利用シナリオの比較評価](SCENARIO_EVALUATION.md) を参照してください。

Windows の `.\build.ps1 test` は install consumer の build、C ABI、代表的な HTTP・binary・stream・取消・WebSocket の loopback を実行します。Node.js が検出された場合に SDK 入力索引の整合と追加 loopback を実行します。実 backend とモデルは不要です。入力集の生成元は [generate_sdk_examples.cjs](../tools/generate_sdk_examples.cjs) です。変更後は `node tools/generate_sdk_examples.cjs` で生成し、`node tools/generate_sdk_examples.cjs --check` で照合します。
