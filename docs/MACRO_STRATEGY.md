# マクロ機能の縮小と差別化戦略

## 目的

Hermit のマクロを一般用途のスクリプト言語へ発展させず、Hermit の生成・反復処理に密着した軽量なプロンプト展開機能へ絞る。複数コマンドの編成、ファイル変換、環境操作、条件分岐を含む汎用処理には、利用者が既に使える PowerShell や Python 等を選べるようにする。

Hermit の優位性は独自構文の機能数ではなく、Hermit の実行時コンテキストをプロンプトへ直接差し込めること、生成処理と一体で使えること、外部プロセスやネットワークへ処理を渡さなくても済む小さな式を提供することに置く。

## 現状と境界

- 公開 placeholder grammar は式のみで、代入、statement、`if`／`else`／`while` は通常構成で無効になっている。
- statement AST、visitor、MPR-STG-001〜008 の実験結果は残っているが、公開構文へ接続する約束ではない。
- `exec` は既定で拒否され、`--security-allow-process-exec` の明示 opt-in が必要。
- 組み込みには日時・反復・phase・入力等の実行時値、変換・文字列・パス操作、file/environment/process、LLM 呼び出しが混在している。機能ごとの実利用頻度や外部 script との比較データは未収集であり、直ちに削除対象を決めない。

初回の first-party 文書検索では、反復番号・日時・phase の例と `{{tail(file("output"), 1024)}}` の例が日本語/英語 README に見つかった。これは文書化された用途の証拠であり、実利用頻度を示すものではない。`setenv`、`exec`、`generated`、`summary`、path helper などの説明は仕様書にあるが、first-party README の利用例では未確認。

コード走査では、展開境界は `filesystem.cpp` の入力/出力 path、`iteration.cpp` の SD/SB/ComfyUI prompt、`llm.cpp` の completion prompt/prefix と chat request にある。ComfyUI 画像 upload は返されたサーバー側 path を context 変数へ登録し、workflow 展開から参照する。マクロは Hermit の path・phase・会話/生成 context に結び付いている。

| 現行 API / 値 | 主な実装・first-party 根拠 | 戦略上の配置 |
| --- | --- | --- |
| 式言語: `int`、`double`、`char`、`string`、四則/比較/論理/条件式 | `builtin.cpp`、公開 parser。個々の関数例は少ない | 小さな prompt 式の基盤として維持。一般制御構文は追加しない。 |
| `N`、`date`、`time`、`datetime`、`phase`、`prev_phase`、`next_phase` | `iteration.cpp`、`process.cpp`。README は反復出力名と phase の例を示す | Hermit の実行時状態。維持の中心的な差別化。 |
| `stdin`、`--variable`、ComfyUI upload 変数 | `process.cpp`、`command_line.cpp`、`cu.cpp`。README は upload path 変数の利用を示す | 外部入力を Hermit context に渡す境界。維持する。`--variable` は現在 key と value を info log に書くため、secret を渡す移行例に使わない。 |
| `file(path)` | filesystem reader、base path と拡張子解決。README の `tail(file("output"), 1024)` 例 | first-party 文書で用途を確認。prompt 内の動的読込と安全な外部移行を比較するまで維持。 |
| `head`、`tail`、`head_tail` | token-count callback / backend API。README に `tail(file(...))` 例 | backend tokenizer と prompt の近接連携。Hermit 内に残す価値が高い。 |
| `generated`、`summary` | 現在の LLM backend、context 継承、reasoning 除去、token 切り詰めを利用 | 一般関数としては独自だが、反復中の再帰生成に固有性がある。workflow 全体を置き換えず、context 継承を保持できる外部案ができるまで維持。 |
| `getenv`、`setenv`、`exec` | environment/process boundary。`exec` は opt-in で終了コードを `exit_code` に設定 | 汎用副作用なので外部化候補。ただし現在の `--variable` log と per-expansion/per-iteration timing を解決する移行方法が先。 |
| `root`、`parent`、`stem`、`extension` | `std::filesystem::path` helper | 汎用 path 操作。外部 script で明快に置き換えられる候補。 |
| `random`、`choice` | 整数乱数源の注入可能 helper | 汎用機能だが、Hermit の反復ごとの評価タイミングを外へ移すと意味が変わる。用途確認後に判定。 |
| `json_literal`、`code_block` | JSON escaping、Markdown code block 抽出 | 一般的な変換/抽出。first-party README の利用例は未確認。移行例の簡潔さを比較する候補。 |

展開呼び出し箇所は `filesystem.cpp` の入出力 path、`iteration.cpp` の SD/SB/ComfyUI prompt、`llm.cpp` の completion prompt/prefix と chat request。展開に必要な値の生成箇所は `iteration.cpp` の反復番号、`process.cpp` の日時/標準入力/phase、`cu.cpp` の upload path、`builtin_process.cpp` の `exit_code`。公開 C++ API `expand_macro(input, cfg, ctx)` は存在するが、CLI から prompt を pre-expand して安全に渡すための境界ではない。

## 機能配置の原則

| 機能領域 | 基本方針 | 判断理由 |
| --- | --- | --- |
| `{{N}}`、phase、日時、入力など Hermit 実行時値の参照 | 維持候補 | CLI や外部 script から同じタイミング・スコープの値を再現しにくい。 |
| リテラル、変数参照、型変換、単純な式、条件式、文字列展開 | 維持候補 | プロンプト本文の局所的な差し込みを直接簡潔に表せる。 |
| 汎用制御フロー、代入 statement、複数段の workflow | 公開拡張しない | 汎用 script が得意な領域であり、独自言語の学習・保守負担を増やす。 |
| process、環境変更、ファイルの任意操作、HTTP/LLM 呼び出し | 外部化を優先して評価 | 副作用・権限・失敗処理を伴い、外部 script の標準機能で代替しやすい。現行利用例を確認するまで削除しない。 |
| Hermit 内部状態を使う高水準 helper（例: `generated`、`summary`） | 個別評価 | context 継承や反復履歴の扱いが外部から再現困難か、通常の Hermit command で同等にできるかを比較する。 |
| path・random・JSON・単純な collection/string helper | 個別評価 | prompt 展開の短さと外部 script への移動コストを、first-party example と報告された workflow で判断する。 |

「維持候補」は無期限の互換保証を意味しない。用途が確認されず、外部処理へ移す方が利用者にとって明確に簡単なら、非推奨化の候補にする。

## 段階計画

### 段階 1: 拡張凍結と機能棚卸し

- 公開 grammar は式のみのまま維持する。statement 構文を通常ビルドへ接続せず、新しい制御構文・一般 workflow 機能を追加しない。
- 組み込み macro、動的変数、各展開呼び出し位置、CLI/INI 設定、副作用、first-party の README・test・sample 利用を一覧化する。
- 使用根拠のない機能を「使われていない」と断定しない。利用者の実利用データが必要なら、プライバシーを損なわない方法を別途決め、無断 telemetry は導入しない。

**完了:** 21 関数 macro、8 built-in context values、`--variable`、ComfyUI upload variables、`exec` の `exit_code`、全コード上の展開境界を registry/source と日本語/英語 README で照合した。公開 grammar は式限定のまま。利用者個人の実利用頻度は収集しておらず、first-party 文書例と実装上の依存のみを根拠にする。

### 段階 2: 外部 script との移行経路を整える

- 一連の処理や副作用は、通常の shell/Python script が Hermit CLI を呼び、既存の prompt/file/variable 入出力を使う形を推奨する。
- 組み込みごとに「現行の使い方」「外部化する場合の例」「外部化で失われる Hermit runtime context」を記録する。
- 外部化で runtime 値の受け渡しが煩雑になる場合は、マクロを残すか、広い script 機能でなく最小の安定した CLI/context 境界を用意するかを比較する。

**移行時の制約と確認結果:** `--variable` は値を info log に出力するため、secret の移送手段として扱わない。環境変数値の直接展開には、Hermit 内の `getenv` を残すか、値を漏らさず context へ渡す方法が必要。`expand_macro` は `parser::evaluate_recursive` を呼び、置換結果に `{{...}}` が残る場合は再評価し、最大深度は 32 である。よって外部 script が作った任意テキストに macro 記法が含まれると、Hermit 内で意図せず評価され得る。公開 C++ API はあるが、CLI 利用者向けの raw/pre-expanded prompt 境界は確認できていない。これらの境界を定め、安全な移行方法を示すまでは、`file` や LLM helper を削除・非推奨化しない。

段階 2 の初回評価では、既存の CLI/INI だけで安全な移行経路を作れるか確認できませんでした。現状と次の調査は、本書末尾の「進捗記録」に集約します。

### 段階 3: 候補機能を小分けに非推奨化する

- 先に利用者向け資料へ代替手段と移行例を追加する。
- 任意の副作用 helper から候補化し、既定動作や security boundary を弱めない。`exec` の既定拒否は維持する。
- 非推奨化は一つの機能群ずつ行い、次の判定ゲートを満たすまでコード削除へ進まない。

### 段階 4: 根拠に基づき削除または維持を決定する

- 既存テストを機能の利用実態の根拠とは扱わず、first-party 使用箇所、文書化例、利用者からの移行報告、runtime context 依存性を確認する。
- 削除前に少なくとも一度の明示的な非推奨期間を設け、CLI/INI・テンプレートの移行方法と削除対象を告知する。
- 公開構文・CLI の互換性を変える実施段階では、`README.md`、仕様書、テスト、`ISSUES.md` を同期する。要求の意味や受け入れ条件を変える必要が出た場合は、要求資料を勝手に変更せず、ユーザーの指示を得る。

## 判定ゲート

機能ごとに次を確認して、維持・非推奨化・削除のいずれかを決める。

1. **Hermit 固有性:** 反復番号、phase、会話 context、生成中の値など、外部 script が自然に取得できない状態を直接参照するか。
2. **局所展開の利点:** プロンプト内の小さな置換として読め、workflow を別言語で書くより認知負荷が小さいか。
3. **外部代替:** 標準 shell/Python と既存 Hermit CLI の組み合わせで、同じ処理を短く・明瞭に・安全に行えるか。
4. **リスクと保守:** 副作用、権限、エラー伝播、依存性注入、テスト、独自構文の保守コストに見合う利点があるか。
5. **移行可能性:** 設定・context・入出力を外部へ渡す移行例があり、利用者が必要な振る舞いを失わず移行できるか。

少なくとも一つの強い Hermit 固有性があり、局所展開が明快なら維持する。外部代替が明確に簡潔で、利用根拠・runtime 依存性が確認できない場合は非推奨化を検討する。証拠が不足する場合は削除せず、棚卸しを続ける。

## 進捗記録

- 現在地: 段階 1 完了、段階 2 を実行中。公開 parser は式限定で固定。段階 2 の制約と確認結果は本書の「移行時の制約と確認結果」に記録する。
- 次: まず値ログの必要性と安全な context 注入/一度限り評価の最小境界を調べる。これらが明確になるまでは外部化例の作成と段階 3 の非推奨化へ進まない。境界が整った後、path helper など小さい候補で実行タイミングと出力同等性を比較する。
- 未決事項: 個々の組み込みに関する利用者報告、secret を含まない外部変数注入と再展開を避ける最小境界、`--variable` の値ログ方針、非推奨期間に対応するリリース方針。
- 要求との関係: これは開発戦略であり、`docs/REQUIREMENTS.md` の要求本文や公開済み機能をこの記録だけで変更しない。
