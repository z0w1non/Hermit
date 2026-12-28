# DLL 互換性と移行

## バージョンの確認

C ABI の getter は `hermit_get_api_v1` です。取得した table の `version` が 1、`size` が `sizeof(hermit_api_v1)` 以上であり、execute と release が非 null であることを確認してください。C++ wrapper はこの検査を行います。検査に失敗した DLL は使用できません。

## 境界と保証

v1 の利用者は公開 header の field 順序、型、関数 pointer の呼出し契約に依存します。互換性を壊す ABI 変更には新しい version の getter と table が必要です。現在提供するのは v1 です。C++ wrapper は利用側でコンパイルされるため、C++ 標準ライブラリの object を DLL 境界に渡しません。異なる toolchain の任意の組合せでの動作は保証していません。

operation の対応は [操作リファレンス](DLL_OPERATION_REFERENCE.md)を参照してください。backend の版や起動設定によって利用可能な API は変わります。Hermit の ABI version は backend の API version を示しません。

## 更新手順

1. 新しい DLL と header、runtime 依存を同じ配布物から配置します。
2. getter の version と size を検査し、必要な operation の入力・出力を確認します。
3. C++ consumer を新しい header で再ビルドし、成功・失敗・取消を確認します。
4. 新 ABI に移行する際は対応 getter を明示的に選択します。旧 result は生成元 DLL で解放してから unload してください。

廃止や変更がある場合は公開契約と移行手順をリリース資料に記録します。現時点で複数 ABI の同時提供や過去の全 backend 版との互換性は保証していません。

公開済みの `contracts` directory を保存し、repository の `node tools/check_sdk_compatibility.cjs <公開版の契約 directory>` で現行版との差を検査できます。構造変更の検出はレビューの入口です。意味、既定値、wire mapping、ABI の変更は公開 header と回帰 test でも確認してください。

入力の `anyOf` 追加と応答の `anyOf` 削減は許容します。選択肢の順序は比較に影響しません。`oneOf` の追加・削除は選択肢の重複によって意味が変わるため、保守的に変更として報告します。否定と条件の判定式の変更、入力の `then`・`else` 分岐の追加も確認対象です。

backend の操作定義は operation 名で照合するため、定義順の変更や新しい操作の追加は互換性違反になりません。検査自体の回帰は `node tools/test_sdk_compatibility.cjs` で確認できます。

入力 object が未知の field を許していた場合、新しい field に型制約を付けると従来の入力を拒否し得ます。比較はこの変更と、整数から数値への型の拡張を区別します。応答では型の包含関係を逆方向に確認します。

入力 schema の `default` 注釈の追加・削除・変更もレビュー対象として報告します。注釈自体は値を送信しません。実行時の省略値と wire mapping は別途確認してください。

数値の包含・排他境界は同じ端点として比較します。入力で従来の境界値を拒否する変更と、応答で従来除外した境界値を許す変更を互換性違反として報告します。

開発履歴の入力例は `node tools/test_historical_sdk_examples.cjs <commit>` で現行 validator に照合できます。`@file:` は検査用の base64 に置換します。拒否された行は移行対象です。入力例の照合は旧 DLL の実行互換性を保証しません。

既知の認証変更には移行候補を出力します。Ollama の既存 hosted URL も対象にし、明示的な local proxy は hosted に変更しません。候補の鍵は置換用の文字列です。実行時に安全な方法で設定してください。

### 認証が必要になった入力の移行

Ollama の `usage` と `balance` を hosted API に送る場合は `host` を `https://ollama.com` にし、`api_key` を実行時に設定します。KoboldCpp の `admin-state` の `check`、`save`、`load`、`clear` にも `api_key` が必要です。Ollama のローカル cloud proxy を使う場合は `parameters.http_path` に `/api/usage` または `/api/balance` を指定し、`api_key` は省略します。server 側のアカウントを使用します。

`execute.cpp` の例では、入力に `api_key` を含めず、`--key-env NAME` で環境変数から渡します。既に同じ field がある入力へ追加すると重複するため、先に入力から除いてください。実際の鍵は repository や command line に記録しないでください。

`abi-v1.json` は C header の型、field 順、status、callback と getter の宣言を記録します。比較は同じ ABI version の宣言差分を検出します。platform ごとの構造体サイズや呼出し規約の実測は別途 consumer test で確認してください。header を変更した場合は `node tools/sdk_abi_contract.cjs` で再生成します。

repository 履歴の C/C++ header が利用できる場合、package test はその header で consumer をビルドし、現行 DLL の getter、無効入力、結果解放を確認します。Node.js が利用可能な場合は loopback で成功応答と stream 取消も確認します。履歴がない環境では対応する検査を省略します。履歴上の比較は公開済み配布物との互換性保証を意味しません。

2026-12-25 の公開 GitHub release 一覧は0件でした。公開配布物を用いた比較は未実施です。初回 release 後は保存した配布契約と consumer を比較に使用します。

開発履歴 `f640ced` の契約との構造比較では変更を検出しました。同履歴の入力例459件のうち6件は現行 validator が拒否し、認証入力を補う移行候補を確認しました。履歴は公開配布物の代替保証には使いません。

入力 schema の比較は制約の追加や既定値の変更を検出します。構造比較だけでは動作の同等性を保証しないため、実行時の意味は回帰テストでも確認します。

応答 schema の比較では必須 field の保証の削除、列挙値の追加、値域や件数の拡大を検出します。応答の保証強化は構造比較で許容します。閉じた object に新しい field を追加する場合は互換性違反として検出します。利用側が受理できる応答の範囲を確認し、変更の影響をレビューしてください。

共通の result schema も応答として比較します。status、HTTP status、data の保証が弱まる変更を検出します。

既存 action や path に専用の応答 schema を追加した場合、従来適用されていた既定 schema と比較します。専用 schema の追加によって既存の必須 field が失われる場合も報告します。

既存 path の専用入力 schema の削除や受理範囲の縮小も互換性検査の対象です。Style-Bert-VITS2 Editor の入力は path 別に比較します。

辞書の `additionalProperties` に型がある場合、新しい名前付き field も従来の値 schema と比較します。入力では受理範囲の縮小、応答では値の保証の弱化を検出します。

応答 schema の allOf は順序を無視して比較します。既存の制約の削除・弱化を検出し、追加の制約による応答範囲の縮小を許容します。
