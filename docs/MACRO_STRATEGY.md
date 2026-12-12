# マクロ機能の価値評価と差別化戦略

## 目的

Hermit のマクロは、生成・反復処理に密着したプロンプト展開という価値と、個々の機能の利用価値・保守負荷・安全性を見直して維持、改善、統合、縮小、削除を判断する。複数コマンドの編成など汎用処理は PowerShell や Python 等との連携も比較する。

Hermit の優位性は独自構文の機能数ではなく、Hermit の実行時コンテキストをプロンプトへ直接差し込めること、生成処理と一体で使えること、外部プロセスやネットワークへ処理を渡さなくても済む小さな式を提供することに置く。

## 現状と境界

- 公開 placeholder grammar は式のみです。制御構文、statement parser、statement AST/evaluator の実験経路は廃止済みです。
- macro 展開は既定で有効。`--macros-enabled false` または同名の INI 設定で全体を無効化でき、無効時はテンプレート文字列をそのまま保持する。
- 任意の子プロセスを起動する macro は、ユーザーの明示指示により廃止した。
- 組み込みには日時・反復・入力等の実行時値、変換・文字列・パス操作、file/environment、LLM 呼び出しが混在している。機能ごとの実利用頻度や外部 script との比較データは未収集であり、個別の変更判断時に根拠と移行影響を確認する。

現在の日本語・英語 README と日本語 tutorial には、`{{iteration}}` の例があります。`datetime` は仕様書の既定出力 path に使われていますが、README の prompt 例にはありません。`file`、token-count macro、環境操作、LLM 呼び出し、path helper の README 利用例もありません。これらは仕様・実装上の機能根拠であり、利用者の実利用頻度を示すものではありません。

コード走査では、展開境界は `filesystem.cpp` の入力/出力 path、`iteration.cpp` の SD/SB/ComfyUI prompt、`llm.cpp` の completion prompt/prefix と chat request にある。ComfyUI 画像 upload は返されたサーバー側 path を context 変数へ登録し、workflow 展開から参照する。マクロは Hermit の path・会話/生成 context に結び付いている。

| 現行 API / 値 | 主な実装・first-party 根拠 | 戦略上の配置 |
| --- | --- | --- |
| 式言語: `int`、`double`、`char`、`string`、四則/比較/論理/条件式 | `builtin.cpp`、公開 parser。個々の関数例は少ない | 小さな prompt 式の基盤として維持。一般制御構文は追加しない。 |
| `iteration`、`date`、`time`、`datetime` | `iteration.cpp`、`runtime_support.cpp` | Hermit の実行時状態を表す名前を直接使う。 |
| `stdin`、`--variable`、ComfyUI upload 変数 | `Hermit/runtime_support.cpp`、`Hermit/cli/command_line.cpp`、`Hermit/cu.cpp`。upload path 変数の利用例は README にない。 | 外部入力を Hermit context に渡す境界。`--variable` は現在 key と value を info log に書くため、secret を渡す移行例に使わない。 |
| `file(path)` | filesystem reader、base path と拡張子解決。prompt file 自体とは別の macro API | README に利用例はない。prompt 内での動的読込の価値と安全な外部移行を比較する。 |
| `head`、`tail`、`head_and_tail` | token-count callback / backend API。README に利用例はない | backend tokenizer と prompt の近接連携。テキスト LLM backend が有効な場合だけ使える。 |
| `generate`、`summarize` | 現在の LLM backend、context 継承、section marker 除去、token 切り詰めを利用 | テキスト LLM backend が有効な場合だけ追加 request を行う。非 LLM backend では評価エラーとなり placeholder を空文字にする。 |
| `get_env`、`set_env` | environment boundary。 | 動詞と対象を分けた綴りに統一。 |
| `root_path`、`parent_path`、`file_stem`、`file_extension` | `std::filesystem::path` helper | path の構成要素だと分かる名前に統一。 |
| `random`、`choice` | 整数乱数源の注入可能 helper | 汎用機能だが、Hermit の反復ごとの評価タイミングを外へ移すと意味が変わる。用途確認後に判定。 |
| `json_escape` | JSON escaping | 変換動作を動詞で表す。 |

展開呼び出し箇所は `filesystem.cpp` の入出力 path、`iteration.cpp` の SD/SB/ComfyUI prompt、`llm.cpp` の completion prompt/prefix と chat request。展開に必要な値の生成箇所は `iteration.cpp` の反復番号、`runtime_support.cpp` の日時/標準入力、`cu.cpp` の upload path。公開 C++ API `expand_macro(input, cfg, ctx)` は存在するが、CLI から prompt を pre-expand して安全に渡すための境界ではない。

### 名前付けの監査方針

- 複合名は小文字 snake_case にそろえ、動作は動詞、対象は明示的な名詞で表します。`get_env` / `set_env`、`file_stem` / `file_extension` のように語の境界を統一します。
- 一文字・略称だけで意味が分からない runtime 変数は用途を表す名前を使います。反復番号は `iteration` です。
- 既存の短く一般的な語 (`file`, `head`, `tail`, `random`, `choice`) と型変換名 (`int`, `double`, `char`, `string`) は維持します。名称変更が実益より移行負担を増やす箇所は変更しません。
- 旧名 alias は設けません。名前を変更した prompt は新しい正規名へ移行する必要があります。

## 機能配置の原則

| 機能領域 | 基本方針 | 判断理由 |
| --- | --- | --- |
| `{{iteration}}`、日時、入力など Hermit 実行時値の参照 | 維持候補 | CLI や外部 script から同じタイミング・スコープの値を再現しにくい。 |
| リテラル、変数参照、型変換、単純な式、条件式、文字列展開 | 維持候補 | プロンプト本文の局所的な差し込みを直接簡潔に表せる。 |
| 汎用制御フロー、代入 statement、複数段の workflow | macro grammar には導入しない | 制御構文と statement parser は廃止済み。複数段の workflow は外部 script と CLI の組合せで扱う。 |
| 環境参照・変更、ファイルの任意操作、HTTP/LLM 呼び出し | 寄与と負担を比較 | 副作用・権限・失敗処理、利用価値、保守コストを見て扱いを判断する。 |
| Hermit 内部状態を使う高水準 helper（例: `generate`、`summarize`） | 差別化の寄与を評価 | context 継承や反復履歴との統合が製品価値に見合うかを判断する。 |
| path・random・JSON・単純な collection/string helper | 維持・統合・削除を比較 | prompt 展開の簡潔さと runtime 連携の価値を保守コストと比べる。 |

ここで示す配置は調査・改善の候補であり、維持を前提とする分類ではない。用途の証拠が不足する場合は未確認とし、利用価値、保守負荷、外部代替、移行影響を比較して次の扱いを決める。外部処理との連携も既存機能との比較対象に含める。

## 段階計画

### 段階 1: 拡張凍結と機能棚卸し

- 公開 grammar は式のみのまま維持する。statement 構文を通常ビルドへ接続せず、新しい制御構文・一般 workflow 機能を追加しない。
- 組み込み macro、動的変数、各展開呼び出し位置、CLI/INI 設定、副作用、first-party の README・test・sample 利用を一覧化する。
- 使用根拠のない機能を「使われていない」と断定しない。利用者の実利用データが必要なら、プライバシーを損なわない方法を別途決め、無断 telemetry は導入しない。

**完了:** 現行19関数 macro、5 built-in context variables（`iteration`、`date`、`time`、`datetime`、`stdin`）、`--variable`、ComfyUI upload variables、全コード上の展開境界を registry/source と仕様書で照合した。`summarize` はサブプロンプトに `target` と `max_tokens` を追加し、`generate` は現在の context を継承する。公開 grammar は式限定のまま。利用者個人の実利用頻度は収集しておらず、first-party 文書例と実装上の依存のみを根拠にする。

### 段階 2: 外部 script との移行経路を整える

- 一連の処理や副作用は、通常の shell/Python script が Hermit CLI を呼び、既存の prompt/file/variable 入出力を使う形を推奨する。
- 組み込みごとに「現行の使い方」「外部化する場合の例」「外部化で失われる Hermit runtime context」を記録する。
- 外部化で runtime 値の受け渡しが煩雑になる場合は、マクロを残すか、広い script 機能でなく最小の安定した CLI/context 境界を用意するかを比較する。

**移行時の制約と確認結果:** `--variable` は値を info log に出力するため、secret の移送手段として扱わない。環境変数値の直接展開には、Hermit 内の `get_env` または値を漏らさず context へ渡す方法がある。`expand_macro` は `parser::evaluate_recursive` を呼び、置換結果に `{{...}}` が残る場合は再評価し、最大深度は 32 である。よって外部 script が作った任意テキストに macro 記法が含まれると、Hermit 内で意図せず評価され得る。公開 C++ API はあるが、CLI 利用者向けの raw/pre-expanded prompt 境界は確認できていない。移行境界の未確認は削除判断の材料として記録するが、維持を自動的に正当化しない。

段階 2 の初回評価では、既存の CLI/INI だけで安全な移行経路を作れるか確認できませんでした。現状と次の調査は、本書末尾の「進捗記録」に集約します。

### 段階 3: Hermit 固有の価値を強化する

- Hermit の反復・会話 context と結び付く prompt helper、利用可能な context の受け渡し、テスト可能性と実行時の明快さを改善する。
- 外部 script 連携は既存機能と同じ利用目的で比較し、保守負荷・安全性・移行影響を評価する。既存の security boundary を維持する。
- リファクタリングでは公開機能の変更は明示されたユーザー判断と正本同期に従う。

### 段階 4: 追加・変更の価値を検証する

- 追加や変更は Hermit の実行時 context との連携、プロンプトでの局所性、利用者の作業負担への効果を確認する。
- macro 機能の非推奨化・削除も本戦略の評価対象とする。必要性、利用状況、移行経路、失われる Hermit 固有価値、保守負荷を示し、ユーザー判断を得てから実施する。
- 公開構文・CLI の互換性を変える場合は、仕様書、所管する CLI 台帳、テスト、`ISSUES.md` を同期する。README は導入手順・代表例・利用機能の入口に影響するときだけ更新する。要求の意味や受け入れ条件を変える場合は、要求資料を勝手に変更せず、ユーザーの指示を得る。

## 判定ゲート

機能ごとに次を確認して、維持・改善・統合・非推奨化・削除を決める。

1. **Hermit 固有性:** 反復番号、会話 context、生成中の値など、外部 script が自然に取得できない状態を直接参照するか。
2. **局所展開の利点:** プロンプト内の小さな置換として読め、workflow を別言語で書くより認知負荷が小さいか。
3. **外部代替:** 標準 shell/Python と既存 Hermit CLI の組み合わせで、同じ処理を短く・明瞭に・安全に行えるか。
4. **リスクと保守:** 副作用、権限、エラー伝播、依存性注入、テスト、独自構文の保守コストに見合う利点があるか。
5. **移行可能性:** 設定・context・入出力を外部へ渡す移行例があり、利用者が必要な振る舞いを失わず移行できるか。

強い Hermit 固有性と明快な局所展開は維持・改善の根拠になる。利用価値、保守負荷、安全性、移行影響を比較し、変更範囲に応じたユーザー判断を得る。

## 進捗記録

- 現在地: 初回の機能・利用箇所棚卸しと公開名の監査を完了。19 builtin operation に用途の分かる正規名を定めた。2026-12-12 の指示で旧 macro 名の互換 alias を廃止し、既存 prompt は正規名への移行が必要。公開 parser は式限定とする。公開機能は一律に維持せず、利用価値・保守負荷・移行影響を基に縮小も評価する。
- 次: Hermit の実行時 context との連携価値と各機能の保守負荷を見直し、安全性、テスト可能性、利用者向け文書を改善する。外部連携も比較する。
- 未決事項: 個々の組み込みに関する利用者報告、secret を含まない外部変数注入と再展開を避ける最小境界、`--variable` の値ログ方針。
- 要求との関係: これは開発戦略であり、`docs/REQUIREMENTS.md` の要求本文や公開済み機能をこの記録だけで変更しない。

## 方針変更記録

- 2026-12-02: ユーザーから、縮小を先に置く方針ではプロジェクト固有の価値が失われる懸念が示された。マクロの縮小・外部化を開発目標にせず、既存機能を維持しながら Hermit の実行時 context と生成処理の連携価値を高める方針に変更。公開機能の非推奨化・削除はこの戦略から自動実行せず、必要性・移行経路・失われる価値を示してユーザーが明示判断する別計画に限定する。
- 2026-12-10: ユーザーの明示指示により、未公開だった制御構文・statement parser の実験実装も削除。式 placeholder、式内条件演算子、既存 builtin/context 機能は維持する。

- 2026-12-11: ユーザーの明示指示により、backend 統合に直接関わらない任意の子プロセス起動 macro を廃止。式 placeholder と残る macro/context 機能は維持する。
- 2026-12-11: macro 展開を `--macros-enabled` / INI で一括切替可能にする。既定有効、無効時は文字列を未展開のまま保持する。
- 2026-12-11: ユーザー指示により、Markdown fenced code block を抽出する `code_block(markdown, name)` builtin を削除。汎用的な Markdown 抽出は backend 統合に直接関わらず、外部 script 等で実施できるため公開 macro から除いた。

- 2026-12-11: ユーザー方針により公開機能の一律維持を廃止。backend 統合への寄与、利用価値、保守負荷、移行影響に基づき個別機能の縮小・削除も行う。
- 2026-12-11: 公開 macro 名を監査し、複合名の snake_case と語の明確さをそろえた。正規名を `iteration`, `head_and_tail`, `json_escape`, `get_env`, `set_env`, `generate`, `summarize`, `root_path`, `parent_path`, `file_stem`, `file_extension` に改めた。`int`, `double`, `char`, `string`, `file`, `head`, `tail`, `random`, `choice` は短く標準的なため変更しない。
- 2026-12-12: ユーザー指示により改名前の macro 名と `N` の互換 alias を削除。以後は正規名だけを受理し、既存 prompt は移行が必要。
