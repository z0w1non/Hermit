---
name: hermit-dependency-organization
description: Hermit の C++ コードを責務単位に分割し、直接依存・プロジェクト設定・仕様資料を整合させる。
---

# Hermit 依存関係整理

Hermit のコードを疎結合・高凝集に整理する。巨大な統合ヘッダーを減らすこと自体ではなく、変更理由、責務、依存方向、コンパイル単位が一致する分割を目指す。

## 手順

1. `AGENTS.md` と変更に関係する要求・課題・技術資料を確認する。要求本文は明示指示なしに変更しない。
2. `rg --files` 等で対象コード、build 設定、テスト、関連資料を把握する。target discovery と source ownership の正本は CMake/Makefile とし、MSVC は非対応とする。除外対象は `AGENTS.md` に従う。
3. 対象 `.cpp` のシンボル使用と責務を調べ、必要な直接依存を特定する。include 規約は `docs/CODE_STYLE.md` を参照する。
4. 分割が責務・依存方向・compile-time を改善する場合に実施する。循環参照を避け、公開面を必要最小限にし、重い依存を実際の利用境界に置く。
5. 不足依存はコンパイラー診断とシンボル利用から補う。新規 `.cpp` が CMake の `hermit_core` に含まれ、legacy source と重複 compile されないことを確認する。
6. `docs/DEVELOPMENT_REFERENCE.md` のファイル構成表とヘッダー依存関係表を更新し、実装・プロジェクト設定・資料を照合する。
7. 一度、対象領域と隣接する責務の production source を再走査し、同じ変更理由で直せる高確度の依存整理が残っているか確認する。追加変更の compile-time/依存上の利益がなくなるか、独立した変更に分けるべき時点で今回の範囲を終える。別領域の候補は今回へ無制限に取り込まず、影響が大きいものに限り `docs/ISSUES.md` または `docs/DEVELOPMENT_PLAN.md` へ記録する。
8. 必要な build/test は `hermit-build-test` に従い、影響範囲に合う target を選ぶ。clean rebuild は必要な場合に限る。

## 完了条件

- 変更した実装が責務に対応する直接依存だけを持ち、循環依存がない。
- 分割が凝集性、情報隠蔽、依存方向を改善し、ファイル数だけを増やしていない。
- CMake target、`Makefile`、`docs/DEVELOPMENT_REFERENCE.md` と実装が一致している。
- 対象領域を一度再走査し、今回見送った高確度の候補があれば範囲を分けた理由を説明できる。
- 実行した検証の結果、または実行できなかった理由を報告できる。
