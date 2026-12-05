# マクロパーサー再開発方針

> **記録の鮮度:** 以下の段階別ビルド・テスト件数は2026-11時点の実験記録であり、現行のビルド手順・テスト件数を示さない。現在のビルドとテスト手順は [`TESTING.md`](TESTING.md) を参照する。

> **製品機能の方針:** 公開構文の拡張・縮小判断は [`MACRO_STRATEGY.md`](MACRO_STRATEGY.md) を正とする。以下の MPR-STG-001〜008 は statement grammar の調査・実験記録であり、製品構文へ段階導入するロードマップではない。ユーザーがマクロ機能の拡張方針を改めて指示するまで、statement 構文を公開経路へ接続しない。

## 方針

マクロ parser の実装方式は Boost.Spirit Qi を維持する。現在の `Hermit/parser_grammar_impl.hpp` と `Hermit/parser_*_rules.hpp` に分散した EBNF 相当の rule 定義は、移植中の旧文法として一時退避し、式 grammar の実験・再構成を段階的に行う。

旧実装を削除して一度に置き換えるのではなく、公開 API、評価処理、既存テストを維持したまま、文法と AST 属性の境界を再設計する。

## 旧実装の退避対象

- `Hermit/parser_grammar_impl.hpp` の document／expression／statement rule 定義
- `Hermit/parser_lexical_rules.hpp`、`Hermit/parser_primary_macro_rules.hpp`、`Hermit/parser_unary_postfix_rules.hpp`、`Hermit/parser_arithmetic_comparison_rules.hpp`、`Hermit/parser_assignment_document_rules.hpp`
- Qi rule への `BOOST_FUSION_ADAPT_STRUCT` による直接属性伝播
- 制御文移植のために追加した `statement_type`、`if_statement_type`、`while_statement_type` の未完成経路

退避中の旧 rule は比較・回帰確認用に保持し、新 grammar が対応する式機能の実験テストを満たすまで削除しない。

## 機能仕様から再構成する Qi grammar

新 grammar の実験順序は次のとおりとする。これは parser 実験の分類であり、公開機能をこの順に増やす計画ではない。

1. 通常文字列と `{{ ... }}` の文書ノード
2. bool、整数、浮動小数点数、文字、文字列のリテラル
3. 変数参照と組み込み関数呼び出し
4. 括弧、前置・後置、算術、比較、論理演算
5. 代入・複合代入
6. カンマ区切りの式列
7. 式と statement の分離。式は文字列展開し、statement は空文字列へ展開する

Qi の各 rule はこの順序と責務に合わせて構成し、rule の属性型は新しい syntax model に明示的に対応させる。文法候補が途中まで入力を消費して失敗しても、別候補を安全に試行できる構造にする。

Statement AST と `if`、`while`、複合文は過去の実験として保持する。式は評価結果を文字列展開し、statement 実験では副作用の後に空文字列を返す。statement 実験は式 statement (`expression;`)、単一代入、複合文、制御文を含む。末尾 `;` は式を式 statement として識別し、その評価値を捨てる。`;` のない placeholder 式は文字列へ展開する。製品としての追加判断は MPR 段階の完了から自動的に導かず、マクロ戦略の判定ゲートを通す。

## 調査知見の参照

Qiの属性伝播、AST alternative、失敗したrule構成、依存注入callbackの状態契約と再現条件は [開発知見台帳](DEVELOPMENT_KNOWLEDGE.md) に表形式で管理する。制御文の属性漏れと修正、placeholder全体の変換境界、単独代入のvariant制約、次に必要な検証を同台帳のIDから確認する。ここでは段階計画と現在の公開/実験境界を管理し、個別試行の詳細は重複して記載しない。

## 構文の実験段階

通常構成の公開 grammar は式 placeholder のみとする。各 parser 実験は専用の前処理フラグでビルドし、実験段階が完了しても既定構成の構文・動作へ影響させない。公開機能の変更は別途マクロ戦略の判定を通す。

段階番号は構文導入順を示し、`MPR-STG-NNN` は段階項目を外部参照する固定IDです。順序変更後もIDを維持します。
| 項目ID | 段階 | 追加する構文と意味 | 主な検証 | 状態 |
| --- | --- | --- | --- | --- |
| MPR-STG-001 | 1 | 式 statement (`expression;`)。statement の値を展開結果にせず、1つの `expression_statement_type` としてASTへ格納して評価する。 | 実placeholder parse、AST alternative、終端 `}}` の完全消費、値を捨てる評価、不正な後続文字の拒否。 | 実験フラグ `HERMIT_ENABLE_EXPERIMENTAL_EXPRESSION_STATEMENTS` で実装済み。2026-11-25 Release x64実験build成功、2 tests成功。 |
| MPR-STG-002 | 2 | 単独代入 (`=`)。左辺変数・右辺式をASTで区別し、型変換とコンテキスト更新を定義する。 | identifier以外の左辺拒否、未定義変数の初期化、既存値更新、型・評価エラー、placeholder内の隣接statement。 | 実験フラグ `HERMIT_ENABLE_EXPERIMENTAL_ASSIGNMENTS` で実装済み。単一statement variant rule、実験Rebuild、106/106 tests成功（2026-11-26）。 |
| MPR-STG-003 | 3 | 複合代入 (`+=`, `-=`, `*=`, `/=`, `%=`, `<<=`, `>>=`, `&=`, `^=`, `\|=`)。単独代入の型・演算境界を再利用する。 | 各演算子のASTと評価、識別子限定、完全入力、型不一致、ゼロ除算・剰余0、未定義左辺拒否、既定grammarでの拒否。 | `HERMIT_ENABLE_EXPERIMENTAL_COMPOUND_ASSIGNMENTS` で実装済み。`assignment_operator` をASTに保持し既存演算子visitorへ接続。実験Release x64 Rebuild、109/109 tests成功（2026-11-26）。 |
| MPR-STG-004 | 4 | 複合文 (`{ ... }`) と複数statement列。 | 空block、入れ子、隣接文、AST順序、実行順序、途中エラー。 | `HERMIT_ENABLE_EXPERIMENTAL_COMPOUND_STATEMENTS` で実装済み。単独代入と複合文の2 alternativeをproduction Qi grammarで構成。Release x64実験Rebuild、112/112 tests成功（2026-11-26）。 |
| MPR-STG-005 | 5 | `if`／`else`。 | 真偽両枝、未選択枝の副作用なし、nested if、dangling `else` の最近接if結合。 | `HERMIT_ENABLE_EXPERIMENTAL_IF_STATEMENTS` で実装済み。Stage 4までの実験grammarへ3つ目のstatement alternativeとして統合。Release x64実験Rebuild、115/115 tests成功（2026-11-26）。 |
| MPR-STG-006 | 6 | `while`。 | 条件再評価、0回/複数回実行、入れ子、実行予算到達時の明確なエラー、無限実行しないこと。 | `HERMIT_ENABLE_EXPERIMENTAL_WHILE_STATEMENTS` で実装済み。placeholder単位で合計10,000回を共有し、10,000回後に条件がfalseなら成功、10,001回目のbodyへ入る直前に停止する。副作用は完了済み反復分を保持する。Stage 2–6実験Release x64 Rebuild、119/119 tests成功（2026-11-26）。 |
| MPR-STG-007 | 7 | 前置/後置 `++`／`--`。 | prefixは更新後、postfixは更新前の整数値を返す。整数変数だけを対象にし、非識別子・未定義・非整数・overflow/underflow・複数postfixを拒否する。 | `HERMIT_ENABLE_EXPERIMENTAL_INCREMENT_DECREMENT` で実装済み。Stage 2–7実験構成124/124 tests成功（2026-11-26）。 |
| MPR-STG-008 | 8 | 全statement構文の統合grammar。式statement、単独/複合代入、複合文、if/else、while、増減演算子を一つのproduction grammarで結合し、全 alternative の属性伝播・優先順位・backtrackingを検証する。 | 全AST alternativeと再帰field、式statementと制御文・代入の相互作用、dangling else、完全入力、実行予算、通常構成での拒否、公開grammarへ接続する可否。 | 完了。式statementの末尾`;`を要求する正しい入力へ統合テストを修正。Stage 8実験Release x64で128/128 tests、通常構成で105/105 tests成功（2026-11-26）。通常のdocument grammarではstatement placeholderを候補から外し、公開構文は段階計画どおり式限定を維持する。 |

各実験段階は、専用テストと既定構成の回帰確認を行ってから完了とします。実験段階が完了しても statement syntax を公開経路へ接続せず、製品機能としての採否は [`MACRO_STRATEGY.md`](MACRO_STRATEGY.md) の判定に従います。

## 現在の進捗

MPR-STG-001〜008 は実験構成で完了していますが、通常構成の公開 grammar は式 placeholder のみです。公開/実験境界の規範は本書冒頭、stage ごとの状態と検証要約は上の段階表を参照してください。個々の AST/Qi 試行と採否根拠は [`DEVELOPMENT_KNOWLEDGE.md`](DEVELOPMENT_KNOWLEDGE.md) に記録し、ここへ再掲しません。製品側の拡張・縮小判断は [`MACRO_STRATEGY.md`](MACRO_STRATEGY.md) に従います。

## 移行境界

```text
公開 parse/evaluate API
        |
新 Qi grammar --- 新 syntax model --- 既存 evaluator/context/builtin
        |
旧 Qi grammar（退避・比較用）
```

- Qi の利用は parser 実装内部に限定する。
- `grammar_handle`、`parse`、`evaluate` の公開契約は維持する。
- `context`、`config`、builtin registry の仕様は変更しない。
- syntax model は Fusion の暗黙変換に依存せず、rule の属性型を明示する。
- 構文エラーには入力位置と期待 token を記録する。

## 検証順序

1. リテラルと通常の変数／関数マクロ
2. 式演算子と通常構成で公開する範囲
3. 組み込み関数と再帰展開
4. statement grammar 実験が必要な場合のみ、段階テストを行う（公開構文への接続は別途判定）

通常構成の公開仕様は式 placeholder のみとする。parser 実験を再開する場合は [マクロ機能の縮小と差別化戦略](MACRO_STRATEGY.md) の判定後、既定構成の回帰テストと実験構成の単体テストを分けて実行する。制御構文の調査では parse 成否に加えて AST alternative と値を検証する。
