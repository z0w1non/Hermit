# DLL API リファレンス

版変更と更新時の手順は [DLL 互換性と移行](DLL_COMPATIBILITY.md)を参照してください。

Hermit の共有ライブラリを C ABI または C++20 から利用するための契約です。操作名と backend の対応、JSON 入出力は [CPP_LIBRARY.md](CPP_LIBRARY.md) を参照してください。

## API の互換性

C ABI は table の version と size を検査して利用します。未知の version は使用しないでください。C++ wrapper は header でコンパイルされ、DLL 境界には C ABI を使用します。異なる DLL 間で result を解放できません。新しい ABI が追加された場合も対応する getter と table を選択してください。

## HTML リファレンスの生成

Doxygen が利用できる環境で repository root から生成先 `build-docs/doxygen` を作成し、`doxygen library/Doxyfile` を実行します。HTML は `build-docs/doxygen/html` に生成されます。Doxygen は DLL の build に必須ではありません。

## C ABI

[abi.h](../library/include/hermit/abi.h) を include し、Boost.DLL の alias `hermit_get_api_v1` を import します。alias は関数ポインタを返す getter です。

| 名前 | 契約 |
| --- | --- |
| `hermit_get_api_v1` | 引数なしで `const hermit_api_v1*` を返します。table は DLL が所有します。 |
| `hermit_api_v1.version` | 1 を確認します。 |
| `hermit_api_v1.size` | `sizeof(hermit_api_v1)` 以上であることを確認します。 |
| `execute(json, size, chunk, user)` | UTF-8 JSON の先頭 pointer と byte 数を渡します。末尾 NUL は不要です。入力は呼出し中有効に保ちます。streaming 時は callback を渡します。 |
| `release(result)` | execute が返した result の buffer を同じ DLL で解放します。成功・失敗ともに呼出し後の result を渡してください。 |
| `hermit_chunk_v1` | `user` と data pointer、byte 数を受け取ります。data は callback 中のみ有効です。0 を返すと取消します。 |

結果の `data` は `size` bytes です。バイナリを含むため NUL 終端を前提にしません。DLL を unload する前に全 result を解放し、実行中の呼出しを終了してください。callback から C++ 例外を ABI 境界へ送らないでください。

| status | 意味 |
| --- | --- |
| `HERMIT_OK` | 成功 |
| `HERMIT_INVALID_REQUEST` | 入力が不正 |
| `HERMIT_BACKEND_ERROR` | 通信または backend 応答の失敗 |
| `HERMIT_INTERNAL_ERROR` | 内部処理の失敗 |
| `HERMIT_CANCELLED` | callback による取消 |

`http_status` は取得できた HTTP status、取得できない場合は 0 です。失敗時の data は診断文です。複数呼出しで callback 状態を共有する場合、同期は利用側で行います。

共通 JSON 応答検証で検出した不正な応答や stream event 上限超過は `HERMIT_BACKEND_ERROR` を返します。callback による取消と独立して発生した障害は障害として報告します。

`execute` と callback は呼出し元の thread で同期実行されます。取消は進行中の通信を終了するための要求で、server 側の生成停止を保証しません。status は HTTP status と別に確認してください。

## C++ wrapper

[library.hpp](../library/include/hermit/library.hpp) は DLL の寿命と result 解放を管理します。

| 名前 | 契約 |
| --- | --- |
| `Library(path)` | DLL を読み込み、ABI version、size、関数 pointer を検査します。読み込みや互換性の失敗は例外になります。 |
| `Execute(string_view, handler)` | UTF-8 JSON を同期実行し `LibraryResult` を返します。handler は省略できます。 |
| `Execute(const LibraryRequest&, handler)` | 構造体を JSON に変換して同じ操作を実行します。空の任意文字列は省略します。 |
| `ChunkHandler` | `bool(string_view)`。true で継続、false で取消します。view は callback 中のみ有効です。例外は呼出し元で再送出されます。 |
| `LibraryResult` | status、http_status、data を保持します。data は byte 列として扱えます。 |
| `LibraryRequest` | backend と operation を指定します。その他の field と既定値は下表と操作仕様を参照してください。 |

| Request field | 内容・既定値 |
| --- | --- |
| backend、operation | 必須の名前。 |
| host、port | localhost、backend の既定 port。 |
| model、prompt、action | 対応操作の入力。空なら省略。 |
| method、path、content_type | HTTP の指定。空なら省略。 |
| body_json、headers_json | JSON 文を文字列で指定。 |
| inputs_json、tokens_json | JSON 配列を文字列で指定。 |
| data_base64、filename | 生データの base64 と安全なファイル名。 |
| parameters_json、media_json、messages_json | JSON 文を object または配列として埋め込みます。 |
| receive_count | WebSocket の受信数。既定 1。 |
| api_key | 任意の認証キー。 |
| connect_timeout、request_timeout | 秒単位。既定 10、300。 |

構造体では空文字列を明示値として送れません。空値や JSON の直接指定が必要なら JSON overload を使用してください。callback の引数は保存する前にコピーしてください。

## 使用例

C ABI では Boost.DLL などで取得した getter を次の関数に渡せます。

```c
#include <hermit/abi.h>
#include <stdio.h>
#include <string.h>

int list_models(hermit_get_api_v1* getter)
{
    const char request[] = "{\"backend\":\"ollama\",\"operation\":\"models\"}";
    const hermit_api_v1* api = getter ? getter() : NULL;
    if (!api || api->version != 1 || api->size < sizeof(*api)
        || !api->execute || !api->release) return 1;
    hermit_result_v1 result = api->execute(request, strlen(request), NULL, NULL);
    int success = result.status == HERMIT_OK;
    if (success && result.size && (!result.data || fwrite(result.data, 1, result.size, stdout) != result.size))
        success = 0;
    if (result.status != HERMIT_OK)
        fprintf(stderr, "Hermit status %d, HTTP %d\n", result.status, result.http_status);
    api->release(&result);
    return success ? 0 : 1;
}
```

次の C++ 例は、読み込み済みの `hermit::Library` と接続先 port を受け取ります。呼出し側は DLL path で `Library` を構築し、戻り値の status と HTTP status を確認します。

```cpp
hermit::LibraryResult list_models(const hermit::Library& library, const std::string& port)
{
    hermit::LibraryRequest request;
    request.backend = "ollama";
    request.operation = "models";
    request.host = "127.0.0.1";
    request.port = port;
    return library.Execute(request);
}
```

streaming の例では body に `stream:true` を指定します。

```cpp
hermit::LibraryResult stream_text(const hermit::Library& library, const std::string& port)
{
    hermit::LibraryRequest request;
    request.backend = "ollama";
    request.operation = "generate";
    request.host = "127.0.0.1";
    request.port = port;
    request.body_json = R"({"model":"llama3.2","prompt":"Hello","stream":true})";
    return library.Execute(request,
        [](std::string_view chunk) { std::cout << chunk; return true; });
}
```

実行には対象 backend が必要です。配布方法と独立 consumer の構成は [CPP_LIBRARY.md](CPP_LIBRARY.md) と [examples](../library/examples) を参照してください。
