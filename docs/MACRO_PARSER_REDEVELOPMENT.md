# 退役した statement parser 実験の記録

## 現行仕様

Hermit の macro placeholder は式 grammar のみをサポートします。statement grammar、`if`／`else`／`while` などの制御構文、対応する AST・evaluator・内部 parse API は削除済みです。再導入しません。式内の `?:` 条件演算子と既存の式・builtin・runtime context は維持します。

現行の製品方針は [`MACRO_STRATEGY.md`](MACRO_STRATEGY.md)、parser の実装構成は [`SPECIFICATION.md`](SPECIFICATION.md) を参照してください。

## 歴史的記録

MPR-STG-001〜008 は 2026-11 の実験段階に割り当てた固定参照 ID です。段階ごとの仕様・計画は廃止済みであり、現行ロードマップや再導入計画ではありません。parser の技術観測は [`DEVELOPMENT_KNOWLEDGE.md`](DEVELOPMENT_KNOWLEDGE.md) を参照してください。各記録には、現行実装へ再利用できる範囲と実験構文に限定される範囲を明記します。

2026-12-10、ユーザーの明示指示により実験 parser の製品外経路も削除しました。従って過去に記録された build/test 件数は当時の実験状態を表し、現行実装の証拠として扱いません。
