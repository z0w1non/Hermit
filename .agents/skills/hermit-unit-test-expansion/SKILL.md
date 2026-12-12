---
name: hermit-unit-test-expansion
description: Hermit の公開 API と再利用可能な処理に対する Google Test を追加し、実装契約と資料の整合を確認する。
metadata:
  short-description: Hermit の単体テスト拡充
---

# Hermit 単体テスト拡充

実装と公開宣言を根拠に、`test/` の決定的な単体テストを拡充する。公開関数・クラス、設定型、parser の AST／評価 visitor、filesystem・文字列・ネットワーク補助、生成バックエンドの純粋な変換処理を対象にする。

## 手順

1. `AGENTS.md` と対象 API・実装、関連する既存テストを確認する。作業に関係する要求・課題・仕様資料も参照する。除外対象は `AGENTS.md` に従う。
2. 変更の契約に関係するテストの不足を特定し、正常系・境界値・失敗系のうち必要なケースを選ぶ。重複する既存テストは避ける。
3. 追加先は [`docs/DEVELOPMENT_REFERENCE.md`](../../../docs/DEVELOPMENT_REFERENCE.md) の test source map と [`CMakeLists.txt`](../../../CMakeLists.txt) の source discovery から選びます。通常の module は `test/test_<module>.cpp` が test source です。core は複数の責務別 TU に分かれており、`test/test_core.cpp` は `hermit_test_core` の CMake module anchor です。core test は対象 module と責務に合う `test/core/` の source group に追加します。共通 test main は `test/test_main.cpp` にあり、各 module は個別の `hermit_test_<module>` target として構成されます。
4. テストは決定的に保ち、可能なら外部 I/O をスタブや一時データで隔離する。runtime 経路が必要なら `hermit-build-test` の手順に従う。
5. テスト名と assertion が API の戻り値、例外、エラー伝播、副作用を表すようにする。回帰ケースは必要な範囲で修正前の失敗も確認する。
6. テスト target や内部検証構成の記載を変更した場合は `docs/DEVELOPMENT_REFERENCE.md` を更新し、実装・test 一覧と照合する。test で確認される利用者向け契約に変更があれば `docs/SPECIFICATION.md` も更新する。公開仕様変更に伴い導入手順や代表例も変わる場合は `README.md` を更新する。
7. 依頼または作業上必要な検証を行う場合は `hermit-build-test` に従い、影響を受ける `hermit_test_<module>` target とGoogle Test filterだけを実行する。影響範囲が限定できない場合に全 test targets を選ぶ。依頼または作業上の必要がない限り、検証を追加実行しない。

## 完了条件

- 追加したテストが実装の契約を検証し、重複を避けている。
- テストが決定的で、ユーザー環境や外部サービスに依存しない。必要な loopback 検証は指定手順に従う。
- テスト構成・対象範囲・資料が一致している。
- 実行したビルド・テストの結果、または未実行の理由を報告できる。
