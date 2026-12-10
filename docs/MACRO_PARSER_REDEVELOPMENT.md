# 退役した statement parser 実験の記録

## 現行仕様

Hermit の macro placeholder は式 grammar のみをサポートします。statement grammar、`if`／`else`／`while` などの制御構文、対応する AST・evaluator・内部 parse API は削除済みです。再導入しません。式内の `?:` 条件演算子と既存の式・builtin・runtime context は維持します。

現行の製品方針は [`MACRO_STRATEGY.md`](MACRO_STRATEGY.md)、parser の実装構成は [`SPECIFICATION.md`](SPECIFICATION.md) を参照してください。

## 歴史的記録

MPR-STG-001〜008 は 2026-11 の実験段階を示す固定参照 ID です。実験構文の検討順と当時の検証結果を示す履歴であり、現行ロードマップや再導入計画ではありません。Qi 属性伝播など再利用可能な技術観測は [`DEVELOPMENT_KNOWLEDGE.md`](DEVELOPMENT_KNOWLEDGE.md) に残します。

2026-12-10、ユーザーの明示指示により実験 parser の製品外経路も削除しました。従って過去に記録された build/test 件数は当時の実験状態を表し、現行実装の証拠として扱いません。
