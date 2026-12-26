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

backend の操作定義は operation 名で照合するため、定義順の変更や新しい操作の追加は互換性違反になりません。検査自体の回帰は `node tools/test_sdk_compatibility.cjs` で確認できます。

`abi-v1.json` は C header の型、field 順、status、callback と getter の宣言を記録します。比較は同じ ABI version の宣言差分を検出します。platform ごとの構造体サイズや呼出し規約の実測は別途 consumer test で確認してください。header を変更した場合は `node tools/sdk_abi_contract.cjs` で再生成します。

repository 履歴の C/C++ header が利用できる場合、package test はその header で consumer をビルドし、現行 DLL の getter、無効入力、結果解放を確認します。履歴がない環境では対応する検査を省略します。履歴上の比較は公開済み配布物との互換性保証を意味しません。

2026-12-25 の公開 GitHub release 一覧は0件でした。公開配布物を用いた比較は未実施です。初回 release 後は保存した配布契約と consumer を比較に使用します。

応答 schema の比較では必須 field の緩和、列挙値の追加、値域や件数の拡大も検出します。利用側が受理できる応答の範囲を確認し、変更の影響をレビューしてください。
