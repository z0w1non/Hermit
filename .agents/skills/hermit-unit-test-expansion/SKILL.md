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
3. 追加先は [`docs/DEVELOPMENT_REFERENCE.md`](../../../docs/DEVELOPMENT_REFERENCE.md) の test source map と [`CMakeLists.txt`](../../../CMakeLists.txt) を参照して選びます。core test は責務に合う `test/core/` の source group に追加します。
4. テストは決定的に保ち、可能なら外部 I/O をスタブや一時データで隔離する。runtime 経路が必要なら `hermit-build-test` の手順に従う。
5. テスト名と assertion が API の戻り値、例外、エラー伝播、副作用を表すようにする。回帰ケースは必要な範囲で修正前の失敗も確認する。
6. テスト target や内部検証構成の記載を変更した場合は `docs/DEVELOPMENT_REFERENCE.md` を更新し、実装・test 一覧と照合する。test で確認される利用者向け契約に変更があれば `docs/SPECIFICATION.md` も更新する。公開仕様変更に伴い導入手順や代表例も変わる場合は `README.md` を更新する。
7. 必要な検証は `hermit-build-test` に従い、影響範囲に応じて case、module、全体から選びます。

## 完了条件

- 追加したテストが実装の契約を検証し、重複を避けている。
- テストが決定的で、ユーザー環境や外部サービスに依存しない。必要な loopback 検証は指定手順に従う。
- テスト構成・対象範囲・資料が一致している。
- 検証結果の報告は `hermit-build-test` に従う。
