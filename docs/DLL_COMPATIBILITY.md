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
