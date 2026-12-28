# 開発計画

## 優先計画と次の作業

利用シナリオに基づく製品価値の評価と改善を優先します。既存計画は後述の低優先度の開発候補として保持します。既存の要求、公開契約、採択済み判断、変更時の必須検証は維持します。既決の保留事項は再開指示を待ちます。

目的は、複数 backend の切り替え、テキスト・画像・音声の連携、直接 API 実装との比較を通じ、利用者の作業削減と追加負担を確認することです。評価結果から効果のある改善を選びます。新しい公開機能や要求の追加は前提にしません。

生成結果の収集に任意の run・variant 別 timeout を追加し、期限超過を分類して後続の実行を継続できるようにしました。部分出力の非保存と境界値を回帰で確認し、Windows 全体27/27が成功しました。

NDJSON の不正行を収集成功として扱う問題を修正しました。収集・評価の回帰を package gate に組み込み、Windows 全体27/27を確認しました。

JSON・NDJSON・SSE の不正 UTF-8 を収集時に拒否する回帰を追加し、Windows 全体27/27が成功しました。

収集の出力上限超過時に、継承された stdout を閉じて子プロセスを終了するよう修正しました。継承 stdout の回帰と Windows 全体27/27が成功しました。

制作工程の実モデル比較を warmup 1回・交互順序の測定3回に変更しました。音声入力上限を両方式で揃え、PowerShell の UTF-8 読取りと Unicode 境界の回帰を追加しました。測定条件と結果は [比較評価](SCENARIO_EVALUATION.md) に記録します。

| 段階 | 成果物 | 依存・開始条件 | 完了条件・検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 比較設計 | 代表シナリオ、直接 API と Hermit の比較条件、測定手順 | 現行 CLI・DLL・SDK の利用例を確認 | 入出力、backend・モデル・版、環境、成功・失敗条件を揃え、測定できない項目を明記 | 比較条件を記録済み |
| 2. backend 切り替え | 同一テキスト入力を複数 backend で実行する例と比較結果 | 1、利用可能な対応 server | 設定変更箇所、追加 backend の実装量・時間、誤指定時の挙動を比較。固有設定と共通設定を区別 | Ollama・llama.cpp 実測済み。実装時間は未測定 |
| 3. 制作工程の連携 | テキストから画像用説明を作り、画像・音声を保存する実行例と復旧手順 | 1、対応する生成・合成 server。2 と独立して実施可 | 中間成果物、操作回数、変換コード量、完了率を記録。途中失敗を再現し、成功済み工程を再利用できるか確認 | loopback で連携と復旧を確認 |
| 4. 実装・障害対応の比較 | CLI・SDK と直接 API の比較結果 | 1、2・3 の代表操作 | 生成、streaming、画像・音声の取得、モデル一覧、通信・不正応答を同じ範囲で比較。実装時間・行数・依存数・障害調査と復旧の手間を記録 | loopback・SDK 反復を確認。実装時間・保守負担は未測定 |
| 5. 改善と再測定 | 改善候補の採否、必要な変更と回帰結果 | 2～4 の測定結果 | 効果、保守・配布負担、移行影響を比較し、採用した変更を再測定。効果が不明な案は再評価条件を残す | help と SDK 例を検証。暗黙入力の変更は公開契約への影響を評価して見送り |
| 6. 利用資料 | 再現手順、制約、失敗時の対処 | 各段階の確認結果 | README・チュートリアル・該当仕様を必要に応じ同期し、配布物から手順を再現できることを確認 | 教材と Windows package を確認済み |

### 製品戦略と優先順位

利用者の操作、実装、障害対応の負担を基準に改善を選びます。REQ-005・REQ-006 の要求と採択済みの公開契約を維持し、利用価値と継続的な保守負担を照合します。

| 優先度 | 戦略 | 判断の観点 |
| --- | --- | --- |
| 高 | 利用シナリオによる価値評価 | 複数モデルの比較、文章・画像・音声の連携、バッチ処理、途中失敗からの復旧、C++ 組み込みを代表候補とします。先の段階表に従い、利用可能な環境で作業削減と追加負担を確認します。 |
| 高 | 公開インターフェースの使いやすさ | 意味が一致する操作を共通化し、backend 固有機能の所在を明確にします。option 追加時は用途、適用範囲、保守負担を確認します。周辺機能の縮小は利用価値と移行影響を評価し、公開契約の変更には必要なユーザー判断を得ます。 |
| 中 | 配布・導入・障害対応 | 配布物だけでの初回生成、CLI・SDK の代表例、診断と復旧、更新時の互換性を確認します。既存の package 検証と利用資料を活用します。 |
| 中 | 具体的な不具合に基づく検証強化 | 追加検証には検出対象の不具合を明示します。変更時の必須 gate を維持し、実環境検証は既決の保留条件に従います。 |
| 低 | 効果が未確認の内部最適化・周辺機能拡張 | 測定可能な効果と保守・配布負担を比較し、具体的な利用需要や改善根拠が得られた場合に再評価します。 |

利用価値の改善には後述の30分制限を適用します。優先度は要求の受け入れ条件や変更時の必須検証を緩和しません。


### 競合調査に基づく CLI 設計改善

公開仕様の静的調査を出発点に、help と代表コマンドの使いやすさを優先評価します。実行時間や操作削減効果は未測定です。競合にはモデル実行・server 起動も含まれるため、Hermit の API 利用操作と責務を分けて比較します。

| 製品・公式資料 | 確認した特徴 | Hermit での採否・再評価 |
| --- | --- | --- |
| [Ollama CLI](https://docs.ollama.com/cli) | run、create、list、ps など目的別の操作 | 目的別の簡潔さを参考にし、既存 command の発見性を評価。新しい alias は操作削減が確認できた場合に再評価 |
| [llama.cpp CLI](https://github.com/ggml-org/llama.cpp/blob/master/tools/cli/README.md) | 長短の option、環境変数、system prompt file | file 入力と設定の見つけやすさを評価。短縮名・環境変数の全面導入は競合・優先順位の保守負担から見送る |
| [vLLM CLI](https://docs.vllm.ai/en/latest/cli/)・[設定](https://docs.vllm.ai/en/latest/configuration/engine_args/) | chat、complete、serve、bench の用途分離、server 設定 | 操作と server 起動設定の責務分離を維持。engine 設定の一括公開は API 利用の範囲外として見送る |
| [LM Studio chat](https://lmstudio.ai/docs/cli/local-models/chat) | 対話、標準入力、単発出力 | 自動化時の入出力と help を評価。対話 UI は具体的な利用需要が確認できた場合に再評価 |

| 段階 | 作業と成果 | 完了条件 |
| --- | --- | --- |
| 1. 利用評価 | 文章・画像・音声生成、モデル一覧、backend 切り替えで help と CLI/INI を調査 | 必要な指定、探索手順、変更箇所を現行版で記録 |
| 2. 改善選定 | 共通 option、backend 固有 option、help、設定例の候補を比較 | 利用効果、上流の意味、移行影響、保守負担と採否を記録 |
| 3. 実装・検証 | 効果を確認できた候補を局所的に変更 | CLI/INI の省略・明示・競合、request mapping、stdout・stderr・終了状態を該当回帰と必須 gate で確認 |
| 4. 資料同期 | [CLI_DESIGN.md](CLI_DESIGN.md)、[SPECIFICATION.md](SPECIFICATION.md)、option inventory、README の該当箇所を同期 | 実装・help と資料の一致を確認し、採否と残課題を記録 |

REQ-005・REQ-006 と採択済み判断を維持します。意味の異なる設定は共通化せず、省略時の上流既定値の継承を保ちます。改善ごとに後述の30分制限を適用します。


### 既定ファイルと暗黙アクセスの評価

CLI 設計改善の一部として、未指定時のファイル参照・保存・設定読込を評価します。以下は静的調査に基づく候補です。公開動作の変更は採択済み判断と利用影響を確認し、必要なユーザー判断を得てから実施します。

| 対象 | 現行の既定・評価候補 | 推奨する検討 |
| --- | --- | --- |
| `--prompt-file`、`--stable-diffusion-webui-prompt-file` | inline が空なら `prompt.txt` | 明示指定時だけ読み、必須入力がなければ usage error とする案 |
| `--stable-diffusion-webui-negative-prompt-file` | inline が空なら `negative_prompt.txt` | 最優先。未指定時は空として上流へ渡す案 |
| `--style-bert-vits2-text-file` | inline が空なら `text.txt` | 明示指定と必須入力の検証を検討 |
| `--comfyui-prompt-file` | inline が空なら `prompt.json` | workflow の明示入力と未指定時の診断を検討 |
| `--chat-file`、`--request-json-file` | 空が既定 | 現状維持を基本とし、他の入力と競合する場合を確認 |
| 出力 file・directory | `output`、日時付き PNG/WAV、`output` directory など | 操作別に stdout、保存、追記・上書きと名前衝突を評価 |
| `--config`、`--logging-file`、`--path-base` | `config.ini`、`log`、`.` | 設定読込とログの副作用を別々に評価。基準 directory は現状維持を基本とする |

1. 入力・出力・設定・ログの実際のアクセス条件を実装と照合し、CLI/INI の指定有無と省略時の動作を整理します。
2. 必須入力と任意入力を分け、inline と file の優先規則、空文字列、明示ファイル不存在の扱いを比較します。INI の明示指定も対象とします。
3. 利便性、予測可能性、既存利用への影響を記録し、変更案の採否を判断します。公開契約の変更には必要なユーザー判断を得ます。
4. 採用時は未指定・明示・空・競合・不存在を回帰検証し、CLI/INI、送信内容、終了状態を確認します。
5. [CLI_DESIGN.md](CLI_DESIGN.md)、[SPECIFICATION.md](SPECIFICATION.md)、option inventory、README・チュートリアルの該当箇所を同期します。

各改善項目に既定の30分制限を適用します。


### CLI の学習コスト削減

基本操作から使い始め、必要に応じて backend 固有設定へ進める構成を優先します。既存の CLI 設計改善と既定ファイル評価の結果を共有し、重複作業を避けます。

| 優先度 | 改善候補 |
| --- | --- |
| 高 | `--backend`、`--model`、`--prompt`、`--output-file` を使う基本例を明確にする。help は最小実行例、必須、頻用、backend 固有、詳細の順で探せるか評価する |
| 高 | 入力不足・誤指定の診断に有効な指定方法と help の案内を検討する。暗黙入力の解消は既定ファイル評価の採否に従う |
| 中 | backend 切り替え例と CLI・INI の対応例を揃え、詳細設定は段階的に紹介する |
| 低 | 短縮名の追加は覚える名前と保守負担を増やすため、操作削減の根拠が得られるまで見送る |

1. help と代表実行例、入力不足時の診断を先に評価します。
2. 初回成功までの時間、最小指定数、help の探索回数、誤指定からの復旧操作数、backend 切り替え時の変更箇所を記録します。実測と推定を区別します。
3. 効果のある改善を選び、CLI・INI・診断・出力の回帰を確認します。診断に入力内容や認証情報を含めません。
4. README、チュートリアル、CLI 設計と仕様の該当箇所を同期し、配布物と help から代表操作を再確認します。

公開動作の変更は採択済み判断を確認し、必要なユーザー判断を得てから進めます。各改善項目に既定の30分制限を適用します。

### CLI オプション案内の改善

既存の公開名、値の意味、優先順位、暗黙ファイル動作を維持し、利用者が適用範囲と入力元を判断できるようにします。REQ-006 と採択済み判断を維持します。

| 段階 | 成果 | 完了条件 |
| --- | --- | --- |
| 1 | command・backend 別 help | 選択済み scope の基本例と option を優先表示し、全体 help を維持 |
| 2 | 入力不足・競合の案内 | 固定の修正案内を出し、既存の拒否条件と終了状態を維持 |
| 3 | 設定元・暗黙ファイルの可視化 | 既存の offline inspection を活用し、値や path を出さず入力元を確認 |
| 4 | 共通 option 対応案内 | 実際の登録 scope と対応する help を照合 |
| 5 | 再測定と資料同期 | 代表操作の探索量・呼出し数と回帰結果を記録し、残課題を評価 |

CLI/INI、未指定・明示・競合、機密情報の非表示を回帰検証し、Windows 全体と CLI inventory・runtime dispatch gate を実行します。公開動作の意味を変える案は判断を得てから進めます。

第1～5段階を実施しました。選択操作の help、登録 scope による共通 option 対応表、適用外 option の案内、generate の入力元と wire の既知 field の出所表示を追加しました。暗黙 file の選択規則は維持します。Windows 全体26/26、CLI isolation、inventory・runtime dispatch gate が成功しました。測定値と次の評価条件は [利用シナリオの比較評価](SCENARIO_EVALUATION.md) を参照してください。


### 学習用資料の拡充

初回生成から backend 切り替え、画像・音声の連携まで、利用者が手順を順に実行して学べる教材を優先します。既存資料から必要な箇所を参照し、教材作成に必要な範囲で仕様を確認します。

| 段階 | 教材と成果 | 完了条件 |
| --- | --- | --- |
| 1. 基本操作 | README と既存チュートリアルから生成、保存、INI の手順へ案内 | 前提、最小コマンド、期待結果、失敗時の対処から初回生成を再現できる |
| 2. backend 切り替え | Ollama、llama.cpp、vLLM で同じ文章生成を試す教材 | 共通指定と変更するモデル名・接続先を示し、利用可能な環境で確認 |
| 3. 画像・音声 | Stable Diffusion、ComfyUI、Style-Bert-VITS2 の代表操作 | workflow・入力・保存先を示し、結果の確認方法を説明 |
| 4. 連携処理 | 文章・画像・音声を PowerShell から順に生成する例 | 途中失敗を扱い、成功済み成果物を利用して再開する手順を確認 |
| 5. 障害対応・組み込み | 接続失敗、入力不足、保存失敗の対処と C++ SDK quickstart への案内 | 症状から修正手順へ進め、組み込み例の実行条件を示す |

教材は目的、前提、最小実行例、期待結果、変更例、失敗時の対処、次の教材への案内を必要に応じて揃えます。詳細な option 仕様は [SPECIFICATION.md](SPECIFICATION.md) を参照し、README は入口、[TUTORIAL.md](TUTORIAL.md) は順序立てた手順を担います。日本語・英語 README の案内の粒度を揃えます。

実行例は既存の検証基盤を活用し、実 server と模擬応答を区別します。必要に応じて初回成功までの時間や修正操作数を確認し、測定できない値は推定と区別します。各教材の改善には既定の30分制限を適用します。


### 即効性を重視した着手順

既存の CLI 設計改善、既定ファイル評価、教材拡充から、利用者への効果が早く得られる候補を以下の順で選びます。時間は概算で、検証を含む実績は未測定です。

| 順位 | 候補 | 期待効果 | 作業目安 |
| --- | --- | --- | --- |
| 1 | negative prompt の暗黙参照解消 | 画像生成時の不要なファイル準備を減らす | 15〜30分 |
| 2 | 入力不足時の診断改善 | 有効な指定方法へ案内する | 15〜30分 |
| 3 | help の最小実行例 | 初回操作を覚えやすくする | 15〜30分 |
| 4 | prompt ファイルの明示指定化 | 意図しない入力参照を防ぐ | 20〜30分 |
| 5 | backend 切り替え例 | 共通指定と変更箇所を学べる | 15〜30分 |
| 6 | 画像・音声の最小チュートリアル | 生成と保存を試しやすくする | 各15〜30分 |
| 7 | 保存先・終了状態の案内 | 自動化時の診断を容易にする | 15〜30分 |

各候補は該当する既存段階で追跡します。公開動作を変える候補は採択済み判断と利用影響を確認し、必要なユーザー判断を得ます。診断と help は既存の案内を活用し、重複を避けます。30分制限、必須回帰検証、未完了時の記録方針を適用します。


### 標準入力・標準出力・標準エラーの改善

パイプと自動化で生成結果を安全に受け渡せるようにします。UDEC-032・UDEC-036 の出力分離と終了状態を維持します。新しい公開動作は採否判断を経て実施します。

| 優先度 | 候補 | 評価・完了条件 |
| --- | --- | --- |
| 高 | `--prompt-file -` による stdin 入力 | 既存の `{{stdin}}` と JSON の `-` 指定を参照し、明示指定時の EOF、空入力、UTF-8、読み込み上限を検討 |
| 高 | stdin・inline・file の競合 | CLI/INI の指定有無を区別し、複数の stdin 消費と競合時の扱いを決める。未指定時に stdin を待たない |
| 高 | stdout・stderr 分離とパイプ失敗 | 生成本文・API 応答・stream の出力と診断の分離、書込み・flush 失敗時の中断と終了状態を回帰確認 |
| 中 | パイプの実行例 | 文章入力、ファイル保存、終了状態の確認を教材に追加 |
| 中 | 進捗・構造化診断 | 長時間処理での必要性を確認し、採用時は有効時のみ stderr に出す。入力内容・認証情報を含めない |
| 中 | バイナリ出力 | Windows のリダイレクトで byte が保持される条件と shell 側の制約を確認 |
| 低 | JSON Lines バッチ・対話入力 | 既存 CLI・SDK・外部 script での代替を試し、必要性が確認できた場合に再評価 |

1. stdin の仕様候補と既存 macro・JSON 入力との競合を整理します。
2. stdout の改行・文字コード・binary・flush と stderr の診断、パイプ切断時の終了状態を確認します。
3. 採用した変更を CLI/INI と loopback の回帰で確認し、代表パイプ例を利用資料へ同期します。実 server の確認範囲は区別します。

既存の30分制限と必須検証を適用します。診断には prompt、HTTP body、認証情報を含めません。


macro 無効時に `stdin` builtin のためだけに入力を待つ処理を除去しました。入力を開いたままの CLI smoke で無効時の非待機と有効時の EOF 待機を確認し、Windows 全体26/26が成功しました。CLI smoke は test target だけでは更新されない実行ファイルを使うため、先に `build` を実行します。

### 例外・構造化エラー・スタックトレース

利用者向けの修正案内、プログラム向けの原因分類、開発時の調査情報を整理します。既存の例外生成時の Boost.Stacktrace と CLI・DLL の分類を活用し、UDEC-032・UDEC-036 の診断分離・終了状態・機密情報保護を維持します。

| 優先度 | 候補 | 評価・完了条件 |
| --- | --- | --- |
| 高 | 原因分類と修正案内 | 入力、設定、通信、backend 応答、内部不具合を代表例で区別し、安全な固定文で対処を案内できる |
| 高 | 構造化エラー | 安定した code、category、operation、取得可能な HTTP status を検討。再試行可否は根拠がある場合だけ示す。CLI の明示的な JSON 診断と DLL の取得方法・ABI 互換性を評価 |
| 高 | 機密情報保護 | prompt、HTTP body、認証情報、利用者指定の値・path が診断やログに混入しないことを確認 |
| 中 | スタックトレース | 通常表示を抑え、開発時の明示的な診断方法と取得・シンボル解決の負担を評価。絶対 path や環境固有情報の保護を確認 |
| 中 | 例外連鎖・HTTP | 操作、失敗段階、原因、HTTP status の関係を本文なしで追跡できるか確認 |

1. 代表的な失敗で既存の分類と案内を確認し、不足する修正案内を優先します。
2. 構造化情報の形式と CLI・DLL の互換性を評価し、公開動作の変更には必要なユーザー判断を得ます。既存 ABI の構造体を直接変更しません。
3. スタック取得の負担と診断上の効果を測り、採用する場合は安全な表示範囲を定義します。
4. CLI の stdout・stderr・終了状態、DLL の status・http_status と例外境界、機密情報の非混入を回帰検証し、資料を同期します。

実行履歴の追加は具体的な障害調査の不足が確認された場合に再評価します。各改善項目に既定の30分制限を適用します。

例外生成時の Boost スタック取得は製品の診断経路で参照されていなかったため除去しました。例外の分類・終了状態は維持し、Windows 全体26/26を確認しました。取得コストの差は未測定です。開発用スタック診断は具体的な調査需要がある場合に再評価します。


### AI エージェント連携の効率化

最優先事項として AI エージェント連携を進めます。本節で個別に指定する第1～7項目と開発エージェントの効率化は、一般の30分制限を適用せず、延長許可を要しません。完了条件と既決の保留条件は維持します。

AI エージェントが Hermit の操作を選択し、安全に実行して失敗から復旧できるようにします。既存 CLI・DLL・SDK を活用し、追加機能は不足が確認された場合に評価します。

| 優先順 | 開発項目 | 完了条件 |
| --- | --- | --- |
| 1 | 操作の発見 | SDK 契約から対応 backend・操作・必須入力・出力形式を取得する代表例を用意 |
| 2 | 事前検証 | 既存 validator で不正入力を通信前に検出し、修正後に実行できる |
| 3 | 構造化エラー | 例外・診断計画と連携し、原因分類と取得可能な HTTP status から対処を判断できる範囲を確認 |
| 4 | 標準入出力 | 標準入出力計画と連携し、パイプで入力・生成結果・診断を分離できる |
| 5 | 長時間処理 | timeout・取消・部分結果・再実行可否の扱いを代表例で確認 |
| 6 | 実践教材 | 操作選択から結果取得まで短い手順で再現できる |
| 7 | MCP 連携 | CLI・SDK で不足する利用場面と保守負担を確認して採否を判断 |

最初に既存 SDK 契約の取得、リクエスト検証、DLL 実行、結果またはエラーの判定、次の処理への受け渡しを一つの代表例で確認します。不足が判明した機能を優先し、例外・標準入出力・教材の既存計画と重複する作業は統合します。


#### 開発エージェントの効率化

- 対象の要求・判断・実装へ直接到達できる案内を活用します。
- 成功時は検証結果を要約し、失敗時は必要な診断を取得します。変更範囲に応じた検証選択と必須 gate を維持します。
- 再開時は現行段階・阻害要因・次の作業を確認し、条件が一致する検証証拠を再利用します。

#### 効果の測定と進め方

同じ代表タスクを改善前後で比較し、成功までの呼び出し数、入力修正回数、資料読み込み量、復旧操作数、成功率、実装時間を記録します。トークン消費は取得できる場合に実測します。

既存 SDK を使う代表例から着手し、例外・標準入出力・教材の既存計画と重複する作業は統合します。自動再試行は副作用と重複生成の可能性を確認し、診断に入力内容や認証情報を含めません。無断の telemetry は導入しません。本計画の個別指定項目は30分制限の対象外とし、完了条件まで継続できます。必須検証を維持し、公開契約の変更には必要なユーザー判断を得ます。

第1～7項目を確認済みです。操作・action の発見、固定の入力修正ヒント、SDK 実行と失敗分類を配布例で確認しました。標準入出力は CLI isolation、timeout・取消・部分出力は SDK package 回帰で確認しました。開発エージェントの案内は AGENTS.md に整理しました。MCP は具体的な不足が確認できず見送りました。

比較と反復の結果は [利用シナリオの比較評価](SCENARIO_EVALUATION.md) に記録しました。既知操作で重複する発見を省き、tool 呼出しを5回から4回に減らしました。SDK 直呼びは3回で、事前検証には追加負担があります。実エージェントの時間・トークン削減は未測定です。次の評価条件は同資料に記録します。

### 測定と判断

vLLM duplex の SDK 完全 stream 検査で、音声 delta の Base64 と応答の completed status を確認します。失敗 status、壊れた音声、応答開始前の delta の拒否を回帰に追加し、SDK 契約検査と Windows package 1/1 が成功しました。

Style-Bert-VITS2 の voice query と SDK 契約を取得済み OpenAPI に照合する検査を追加しました。4 backend の保存 schema 照合と比較器の回帰36件が成功しました。

Style-Bert-VITS2 の CLI 合成を上流推奨の POST に統一し、DLL と同じ query を送るようにしました。CLI loopback の method 検査、Windows 全体26/26、package 1/1、隔離モデルによる WAV 生成が成功しました。

比較条件と Ollama・llama.cpp の一覧・chat・streaming、制作工程、SDK の loopback 結果は [利用シナリオの比較評価](SCENARIO_EVALUATION.md) を参照します。次は実装・保守負担の比較と実環境で測定可能な範囲を評価します。実モデルの品質・費用は測定条件が揃った場合に評価します。

CLI・制作工程・SDK の比較回帰を Windows package gate に組み込みました。全体26/26と package 1/1が成功し、比較 test 4件は skip なしで成功しました。SDK 生成参照の同期漏れは再生成後に全体 gate で確認しました。

制作工程の直接 HTTP と Hermit PowerShell の独立実行例を追加し、音声失敗後に画像を再生成せず再開できることを loopback で確認しました。実装行数の再集計方法と比較条件は [利用シナリオの比較評価](SCENARIO_EVALUATION.md) に記録しました。Windows package 1/1 が成功しました。実装時間・保守費用は未測定です。

生成文の `{{...}}` が後続の画像・音声入力で展開されないよう、制作例と教材で macro を無効化しました。直接 HTTP と Hermit の送信内容を照合する回帰と Windows package 1/1 が成功しました。

backend 切り替えの直接 HTTP 実行例を追加しました。Ollama・llama.cpp のモデル一覧と chat の経路差、同一入力、モデル不在時の停止を loopback で確認しました。Windows package 1/1 が成功しました。

一覧確認から chat までの Hermit PowerShell 例も追加し、直接 HTTP と同じ入力・呼出し順序・モデル不在時の停止を確認しました。生成文の macro 誤展開を防ぐ指定も検証しました。Windows package 1/1 が成功しました。

制作工程の受信要求数と音声復旧時間を実測し、Windows text mode の改行変換を含む保存済み文章の再送を検証しました。PowerShell 例で削られていた前後空白を保持するよう修正し、複数行の package 回帰が成功しました。

切り替え例は空の chat 応答を両方式で拒否します。応答検査を含む実装量は PowerShell 29行、直接 HTTP 30行でした。制作工程の復旧時間と要求数は [比較評価](SCENARIO_EVALUATION.md) に記録し、Windows package 1/1 が成功しました。

llama.cpp の内部 tools catalog の field と SSE 終端を検査し、隔離 server の DLL stream を SDK 契約と照合しました。実測3/3、Windows 全体26/26、package 1/1 が成功しました。

llama.cpp と Ollama の実モデル streaming を同一入力で比較し、本文と終端を確認しました。Ollama は reasoning を無効化して本文を比較します。測定値と条件は [比較評価](SCENARIO_EVALUATION.md) に記録し、stream 終端の異常系と loopback 回帰を package gate で確認しました。

streaming 比較に初回本文到着時間を追加しました。分割 UTF-8 と role のみの frame を回帰検証し、llama.cpp と Ollama の実測を [比較評価](SCENARIO_EVALUATION.md) に記録しました。

- 初回準備時間、設定・コードの変更箇所、手動操作数、実装行数、復旧時間を記録します。実装と運用の時間を分け、Hermit の導入・配布負担も含めます。
- 比較では機能範囲と入力を揃え、生成品質・モデル速度の差を作業削減効果に含めません。反復測定できる項目は条件と回数を残し、推定値と実測値を区別します。
- loopback と実 server の結果を区別します。環境不足の経路は未測定とし、ISS-030・ISS-040 の既決条件を維持します。認証情報や利用者の入力内容は記録しません。
- 実装変更時は [TESTING.md](TESTING.md) に従い、影響範囲の test と必須 gate を実施します。利用例で不足が確認された場合に公開機能の変更要否を評価します。要求の変更には明示的な指示が必要です。

### 改善作業の時間制限

- 利用価値の評価・改善は、1改善項目あたり原則30分以内とします。AI エージェント連携計画で個別指定した項目は適用除外とし、同計画の指定を優先します。比較設計から検証までの経過時間を対象とし、同じ項目を細分化して制限を回避しません。
- 30分に達した時点で成果、残作業、期待効果を確認します。継続する場合は理由と必要時間を示し、ユーザーの明示的な許可を得ます。
- 許可が得られていない場合は安全な状態で切り上げ、次の実装項目へ移ります。未完了部分は成果・阻害要因・再開条件を簡潔に記録します。
- 変更の安全な終了と必須の回帰検証は省略しません。30分を超えた場合も、これらに必要な作業を終え、新たな改善には着手しません。
## 低優先度の開発候補

以下は既存計画の状態・検証根拠を保持するための記録です。完了済み作業は再実施せず、未完了の候補は利用価値の優先計画を妨げない範囲で、開始条件と依存を確認して選びます。各記録内の「現行」「次」の記述は当時の段階を指します。

### 既存計画の段階と直近結果

vLLM token-generation の入力型と SSE を上流契約に照合しました。通常チャンクの `usage: null` と、derender の reasoning 非表示時の `token_ids:null`・`reasoning:null` を DLL・SDK で許容します。Windows 全体26/26、隔離 vLLM の scale-out 5/5 と derender 4/4 が成功しました。操作別証拠は [実測一覧](LIVE_OPERATION_EVIDENCE.json) に反映しています。

利用シナリオの loopback 比較、SDK 反復呼出しと隔離 llama.cpp・Ollama の warmup 後の chat 比較を実施しました。Windows 全体26/26、package 1/1、比較回帰4/4が成功しました。既定の negative prompt file 不存在時の診断を回帰で確認し、help と教材、SDK の操作事前検証例を整備しました。配布例の正常・拒否・不正 JSON は package test で確認しました。測定条件と採否は [比較評価](SCENARIO_EVALUATION.md) に記録しました。実装時間・保守負担と実モデル品質の比較は未測定です。

vLLM count-tokens の system role と tool 設定を上流契約に照合し、DLL・SDK・OpenAPI 検査を更新しました。隔離 vLLM の実測1/1、OpenAPI 回帰33件、Windows 全体26/26、package 1/1、実測証拠1335件の監査が成功しました。

vLLM Messages の custom tool、tool change、thinking と出力設定を上流モデルに照合し、DLL と SDK の入力検査を追加しました。Windows 全体26/26、package 1/1が成功しました。隔離 vLLM で指定 tool の名前と入力 object、system role と streaming を実測しました。次は残る backend の契約を確認します。

vLLM Messages の cache salt を上流 ChatCompletion の検証条件に合わせ、DLL・SDK の境界回帰を追加しました。Windows 全体26/26、package 1/1、vLLM Messages の実測2/2、実測証拠1335件の監査が成功しました。WSL 検証では GPU 利用枠を指定できるようにしました。残る認証・分散・学習済みモデルの条件は ISS-030 に従います。

Messages の SDK 契約で token count の対応 backend と Ollama の禁止 field を明確化しました。再帰的な JSON Schema と SDK の型配列検査を同期し、独立 Draft 2020-12 検査144,305件で不一致0件、配布テストが成功しました。

TextGen、Ollama、llama.cpp、vLLM、LM Studio、KoboldCpp の Messages SSE を DLL・SDK で検査し、実環境の JSON・stream 経路を確認しました。Windows 全体26/26、package 1/1、実測証拠1335件の厳格監査が成功しました。次は既決の環境制約を維持し、未確認の操作別経路を検証します。

Ollama Messages の SSE で上流が省略する stop field を許容し、DLL・SDK の順序検査と JSON の stop_sequence を同期しました。実 JSON・stream・取消3/3、Windows 全体26/26が成功しました。TextGen の同経路は追加3回成功しました。

TextGen Messages の SSE 順序・block・終端を SDK でも検査し、実 DLL の JSON・stream・取消3経路を確認しました。SDK 配布テスト1/1、実測証拠1329件の厳格監査が成功しました。

TextGen Messages の block・tool 定義を配布 JSON Schema にも定義しました。独立 Draft 2020-12 検証143,844件で不一致0件、SDK 配布テスト1/1が成功しました。

TextGen Messages の system・message・tool 定義を上流変換と照合し、処理できない block を DLL・SDK で拒否する回帰を追加しました。Windows 全体26/26、隔離 Messages 1/1が成功しました。

TextGen Anthropic Messages の公開入力型を DLL・SDK に反映し、上流 OpenAPI と照合しました。Windows 全体26/26、隔離 TextGen Messages 1/1が成功しました。

TextGen の model/LoRA load の本文型と unload の本文禁止を DLL・SDK で照合し、上流 OpenAPI の変更検出を追加しました。Windows 全体26/26、隔離 TextGen の lifecycle 2/2が成功しました。

TextGen の tokenize/detokenize は DLL・SDK で入力競合、token ID の整数範囲、encode 応答の length を検査します。実 TextGen の往復1/1と Windows 全体26/26が成功しました。埋め込み option の型も上流 OpenAPI と照合しました。

TextGen 埋め込みの件数・索引・次元・encoding・metadata を DLL と SDK で照合しました。隔離 4.9 の float/base64 実測2/2、Windows 全体26/26が成功しました。残る環境依存の検証条件は第3・13段階の記載を維持します。

TextGen chat prompt の role・content・画像 URL の入力条件を DLL・SDK に反映しました。Windows 全体26/26、package 1/1、隔離 TextGen の DLL chat prompt 1/1が成功しました。

TextGen logits の prompt と sampler 入力型を DLL・SDK に反映し、保存 OpenAPI と照合しました。Windows 全体26/26、package 1/1、隔離 TextGen の DLL core 3/3が成功しました。

TextGen 画像生成の入力 field と範囲を DLL・SDK で検査し、OpenAPI の入力型と照合しました。Windows 全体26/26、package 1/1、隔離 TextGen 4.9 の DLL 実生成1/1が成功しました。

TextGen の DLL・SDK で画像応答の形式と枚数を要求に照合し、空配列や非 PNG データを拒否します。Windows 全体26/26、package 1/1、隔離 TextGen 4.9 の DLL 画像生成1/1が成功しました。

TextGen 4.9 の変換済み SDXL による DLL 画像生成が Windows CPU で成功しました。OpenAPI の embedding item と実際の list 応答の SDK 契約を分けて照合し、配列要素型の回帰も追加しました。OpenAPI 回帰31件と保存 schema 4種の照合が成功しました。

TextGen の画像・内部操作・モデル一覧などの応答を保存 OpenAPI と追加照合しました。logits は上流の wrapped object と既存の数値 map の両形式を区別します。回帰30件と保存 OpenAPI 4種の照合が成功しました。

vLLM の token count 応答で `context_management` が object の場合、`original_input_tokens` を必須にしました。上流 OpenAPI、DLL・SDK 回帰、隔離 vLLM の DLL 実測を照合し、Windows 全体26/26と package 1/1 が成功しました。SDK 互換性比較の複合 JSON 値の扱いも修正しました。

Stable Diffusion のカタログ・操作応答と vLLM の選択肢応答を OpenAPI の入れ子 field・必須指定まで照合します。回帰29件と保存 OpenAPI 4種の照合が成功しました。Windows 全体26/26はカタログ照合追加後に成功しました。

画像編集 SSE の上流 serializer が段階失敗を通知する経路を追加検証しました。DLL と SDK はエラーを拒否し、正常時と取消の回帰も成功しました。SDK の JSON 値比較と boolean propertyNames を修正し、独立 schema 検査137179件と package 1/1 が成功しました。実モデルの複数段階推論は未検証です。

DLL と SDK の実測・契約検査を継続しています。Windows 全体26/26、package 1/1、実測証拠1324件の厳格監査、544専用 DLL ID の台帳照合が成功しました。Haru の取消なし自然終了は未確認です。認証済み Comfy 操作、実 GPU recovery、学習済み SAM 3・Stable Audio の検証には既決の環境制約が残ります。再開条件は [実 backend 検証](LIVE_BACKEND_GUIDE.md) と [ISS-030](ISSUES.md#iss-030) に従います。

未補正 vLLM-Omni 0.35.0rc1 と学習済み Haru-4B で DLL duplex を実測しました。VLLM-063 の音声 delta・応答完了・session close が成功し、DLL 実サーバー成功は519、条件付き成功は24 ID になりました。証拠監査1324件、分類回帰19件、台帳再生成の照合が成功しました。


vLLM の task・render・derender・token 生成 stream の不正応答を backend 応答エラーに分類しました。入力エラーとの出所の区別を回帰で確認し、Windows 全体26/26と package 1/1 が成功しました。

vLLM pooling の DLL 応答で入力件数と index の範囲・一意性を検証するよう修正しました。token ID 配列と複数入力の回帰を追加し、Windows 全体26/26と package 1/1 が成功しました。

llama.cpp rerank の SDK 契約で documents・texts の排他と要素型を検査し、texts 指定時も応答 index を照合します。SDK 回帰と DLL 境界を含む package テストが成功しました。

vLLM render・derender の SDK に経路別の入力と token context の制約を追加し、DLL の通信前拒否を package テストで確認しました。

vLLM batch-chat の SDK schema に会話配列と非対応オプションの制約を追加しました。SDK と DLL の拒否境界、生成契約の再生成一致、package テストを確認しました。

vLLM 動画ストリームの SDK 検証にイベント順序、制御時刻、再生位置と session 設定の制約を追加しました。無効な入力を DLL が送信前に拒否する package 回帰も成功しました。

SDK の媒体参照検査を DLL と揃え、動画ストリームの events・controls と ComfyUI の upload も media 内の存在を確認します。動画 bodies の frames・intrinsics と併せて回帰を追加しました。

TextGen 4.9 の静的 API 宣言25件を台帳と照合し、欠落0件を確認しました。抽出器の回帰を CTest に追加し、Windows 全体26/26が成功しました。

動画 bodies の SDK 検証で、frames・intrinsics の JSON file に含まれる不正 UTF-8 と 32 MiB 超過を拒否するよう修正しました。応答照合にも同じ解析を適用し、回帰と Windows 全体25/25を確認しました。

Style-Bert-VITS2 の server と Editor の静的 route 17件を台帳と照合し、欠落0件を確認しました。抽出器の回帰を CTest に追加し、Windows 全体25/25が成功しました。動的 route と実応答は別途検証します。

SDK クイックスタートの失敗例を status と HTTP status の表示に統一しました。配布検証では導入ガイドとクイックスタートを別々にビルドし、成功・HTTP 500・DLL 読み込み失敗を確認します。Windows 全体24/24、package 1/1 が成功しました。

llama.cpp、KoboldCpp、Ollama、LM Studio、Stable Diffusion、vLLM と Omni の対象経路を隔離環境で再実測しました。Comfy Agent の拒否経路は送信する SDK 要求を共通定義に結び付けました。実測1324件の厳格監査は定義指紋の欠落・不一致ともに0件です。DLL 専用544 ID と追跡台帳の分類も一致しました。環境条件による未検証は [ISS-030](ISSUES.md#iss-030) に残します。

Windows 全体24/24、package 1/1、CLI inventory・統合 gate、独立 schema 136507件と応答343 schema の照合が成功しました。開発履歴の契約比較は差分を検出し、旧入力例459件中6件に認証入力の移行が必要でした。公開配布物との実比較は初回 release 後の確認です。

実測ギャップ集計で DLL 操作を CLI・転送と分離しました。現行548 ID のうち DLL の実サーバー成功518、条件付き25、恒久非対応確認1、期待エラーのみ4です。ID 単位の成功は全派生経路の保証を意味しません。動画削除の空応答を SDK でも受理するよう修正しました。

vLLM-Omni の動画ジョブ取得・削除で応答 ID を要求 ID と照合し、作成・一覧・取得・削除と同期動画の不正応答を backend error に分類しました。DLL・SDK の ID 不一致回帰、Windows 全体24/24、package 1/1 が成功しました。

動画 bodies の SDK 入力でフレーム・ID・RLE とカメラ行列の制約を DLL と照合し、埋め込み JSON と提供された frames・intrinsics ファイルの境界回帰を追加しました。SDK 検査、Windows 全体24/24、package 1/1 が成功しました。実 backend の未確認条件は維持します。

動画 bodies の SDK 応答検査に要求フレームの重複、box と RLE の寸法・画素数の照合を追加しました。depth の stride 境界も検査し、Windows 全体24/24が成功しました。

独立 schema 比較を応答343 schema の入れ子にも拡張し、136507件で不一致0件でした。動画応答の不正形式を backend error に分類し、Windows 全体24/24、package 1/1 が成功しました。

公開入力 schema の入れ子制約を独立 Draft 2020-12 検査に追加し、base64 の不正長を schema でも拒否するよう修正しました。83287構造ケースと応答343 schema の検査で不一致は0件です。操作固有の意味と実環境の確認は別途必要です。

実測台帳の再生成で fixture・補正済み server の環境分類が失われる箇所を修正しました。専用 DLL 544 ID と証拠分類1252件の照合、Windows 全体24/24、package 1/1 が成功しました。旧記録103件の定義指紋は未確認です。

SDK 互換性比較で選択肢の順序と否定・条件式の変更を区別しました。比較の回帰と Windows package 1/1 が成功しました。公開配布物との実比較は引き続き未実施です。

Ollama の会話・モデル管理・音声文字起こし、llama.cpp の runtime・音声、KoboldCpp の画像で、不正な backend 応答の例外分類を修正しました。入力不正との区別を維持し、Windows 全体24/24、package 1/1 が成功しました。認証・分散環境などの既決保留は継続します。

vLLM-Omni の画像・動画 segmentation、depth、bodies、音声生成・batch の不正応答を backend error として分類します。DLL loopback で HTTP 200 の不正応答を検査し、Windows 全体24/24が成功しました。入力不正は引き続き入力エラーです。

Ollama pprof 5経路を強化した形式検査で DLL 実測しました。配布版の 404 と補正済みソースの結果は区別します。Stable Diffusion の kill・restart はプロセス終了と restart marker を確認してから成功証拠に計上します。実測台帳の再生成で専用 DLL 544 ID、分類1252件が一致しました。

SDK 互換性比較で、開いた入力 object への型制約追加と数値型の包含関係を検査しました。配布資料を再生成し、Windows 全体22/22、package 1/1 が成功しました。公開済み配布物との比較は未実施です。次は既決の保留条件を維持し、利用可能な環境で未確認の操作別経路を照合します。

Ollama と KoboldCpp の native chat で無視される prompt と競合 model を DLL・SDK で拒否し、メッセージと tool call の入力境界を照合しました。OpenAI 互換 chat の競合入力も SDK と DLL で検査しました。Windows 全体22/22、package 1/1が成功しました。

OpenAPI の入れ子 field と配列要素をローカル参照・nullable union を通して照合します。複数の object 分岐では共通必須 field を比較します。明示 enum と値域の縮小も検出し、既決の cache salt 上限を区別します。vLLM の speculative metrics の必須 field を SDK 応答契約に反映し、package 1/1、Windows 全体22/22が成功しました。分岐固有の制約と参照循環は個別検証が残ります。

保存 OpenAPI と SDK の照合を拡張し、vLLM decision の質問・回答分岐と生成応答の必須 field、比較可能な型を検査します。整数と数値の包含関係とローカル参照の型も照合します。4 backend の保存 schema と回帰21件を確認しました。循環・未解決参照と複合型の全制約は引き続き個別確認が必要です。

実測監査は1324件を照合し、不一致は0件でした。指紋のない旧記録103件は厳格検査で未確認として扱います。LM Studio の download job は未取得の量子化版で job ID と status を確認し、モデル lifecycle と messages も実測しました。Windows 全体22/22、package 1/1 が成功しました。次は既存環境で実行できる未検証の意味・派生経路を優先し、認証・GPU・公開旧版が必要な範囲は保留条件を維持します。

vLLM LoRA の load/unload は要求した adapter 名を成功テキストと照合します。DLL・SDK の不一致拒否を回帰検査し、隔離 vLLM の DLL 状態遷移、Windows 全体22/22、package 1/1 が成功しました。

vLLM-Omni 音声生成で MIME と実データの形式を照合するようにしました。異常形式の回帰、Windows 全体22/22、package 1/1、未学習モデルの DLL 4形式が成功しました。

48 kHz 補正済み vLLM-Omni の Opus を DLL 経由で実測しました。Ogg/Opus ヘッダーの検査が成功しました。未変更 server の 44.1 kHz 制約は残ります。

補正済み SAM3 tracker の画像 RLE と複数フレーム動画を DLL で実測し、2/2成功しました。未学習モデルと補正済み server の条件を証拠に記録しました。

vLLM-Omni の音声 DLL 実測を WAV、MP3、FLAC、PCM に拡張しました。未学習モデルで4/4成功しました。学習済み Stable Audio の互換性は未確認です。

LM Studio REST v0 の SDK 応答検査を DLL に合わせ、単一の数値ベクトルを要求します。文字列形式と複数レコードの拒否を回帰検査し、Windows package 1/1 が成功しました。

LM Studio REST v0 embedding は `user` field を含む要求で DLL と SDK 応答検査を実測しました。専用検証で無関係な decision モデルを読み込まないようにしました。field 自体の効果は未確認です。

ComfyUI chat の SDK 応答検査で作成・入力・初期化の識別子を要求と照合しました。履歴の正常・不正応答の回帰と隔離 ComfyUI の DLL chat を確認しました。Windows 全体22/22、package 1/1が成功しました。定向 interrupt による待機解除は確認できていません。

実測監査と集計で probe の index 解決を共通化しました。重複 ID・seed・backend 別 index を回帰検査し、専用 DLL の544 ID が台帳と一致しました。定義指紋のない旧記録229件は対応未確認のまま扱います。

SDK 応答 schema の選択を診断ツールと共通化しました。動的な Editor 辞書 UUID 経路の診断と実 server の8件を再確認しました。

Style-Bert-VITS2 Editor の DLL 実測に SDK の経路別 JSON 応答検査を接続しました。隔離 server で8件が成功し、辞書作成・一覧・更新・削除後の消去を確認しました。

Style-Bert-VITS2 Editor の JSON 応答を SDK の経路別 schema に追加しました。辞書の UUID・アクセント値の整合を検査し、DLL の応答整数比較を範囲安全にしました。

Style-Bert-VITS2 Editor の固定経路に対する SDK の入力検証を DLL と照合し、本文・method・辞書 UUID の境界回帰を追加しました。辞書数値の整数変換前に範囲を検査します。

Style-Bert-VITS2 の model_id・speaker_id の CLI 制約を DLL・SDK・schema にも適用し、負数・整数範囲外・小数の回帰を追加しました。

Style-Bert-VITS2 の合成・音素変換の空テキストと音声取得の空 path を DLL・SDK・schema で処理前に拒否するようにしました。上流の必須入力と取得操作の意味に合わせ、境界回帰を追加しました。

Style-Bert-VITS2 の DLL が言語省略時に JP を送信していた問題を修正し、server 設定を継承するようにしました。言語と分割間隔の検証を CLI、DLL、SDK、schema で揃えました。

Style-Bert-VITS2 の実 DLL 合成で補助テキストと重みの HTTP query を観測し、WAV 全フレームを読み取りました。隔離 CPU モデルの検証が成功しました。

Style-Bert-VITS2 の専用操作で無視されていた body を DLL・SDK・生成 schema で拒否し、送信前の境界検査を追加しました。Windows 全体22/22、package 1/1が成功しました。

Style-Bert-VITS2 の合成設定と音声取得 path の適用範囲を DLL・SDK で統一し、適用外指定の拒否と合成 query を回帰検査しました。Windows 全体22/22、package 1/1が成功しました。

Stable Diffusion WebUI の保存 OpenAPI と SDK を照合し、img2img の入力 field・画像 binding と管理 action 10件の応答 field を検査対象に追加しました。型を直接判定できる範囲で欠落は0件、Windows 全体22/22が成功しました。

ComfyUI の定向 interrupt を HTTP で送信し、2秒以内に待機が解除されないことを確認しました。隔離ノードは chat input で解放し、後続処理と reset を確認しました。取消成功には計上しません。

Ollama の Gin route 宣言41件を台帳と照合し、欠落は0件でした。抽出器の回帰を CTest に追加しました。認証と応答の動作は実環境検証の対象です。

ComfyUI の実 registry 227件を照合し、chat API 6操作を台帳へ追加しました。隔離待機ノードで入力返信から出力履歴まで SDK 経由で確認し、重複返信の拒否も検査しました。定向 interrupt の待機解除は未確認です。

ComfyUI 0.49.0 の Python route 宣言59件を台帳と照合し、欠落は0件でした。OpenAPI の parameter 参照解決と ComfyUI 宣言抽出の回帰を CTest に追加し、Windows 全体21/21が成功しました。動的 route と実行時の意味は別途検証が必要です。

旧 C/C++ header の consumer で現行 DLL の成功応答・stream 取消・結果解放を確認しました。KoboldCpp の不正管理応答の error 分類も回帰 test に追加しました。認証付き管理例は4 action の送信内容を loopback で確認し、Ollama の例から実行時に重複する鍵を除きました。Windows package test は成功しました。

全327応答 schema の定義を独立検証し、SDK package 1/1 が成功しました。開発履歴の入力459例を現行 validator に照合したところ6例を拒否しました。Ollama の hosted 認証と KoboldCpp の管理認証を省略した旧例です。公開版の互換性判定には使用しません。

配布 SDK の入力・応答 schema を独立した Draft 2020-12 実装と比較し、25,240件で差異は0件でした。互換性比較では説明文の変更を構造変更と区別し、条件の並び替えによる誤検出を抑えました。過去の repository 契約との比較では入力制約の変更が検出されます。公開配布物との互換性は引き続き未確認です。

vLLM-Omni の画像編集 SSE を上流 serializer の合成 stage 出力から生成し、DLL・SDK で確認しました。モデル・時刻の一貫性と出力形式を検査し、Windows 全体19/19、package 1/1 が成功しました。実モデルの複数段階推論は未検証です。

Ollama cloud の schema 不一致と vLLM Cohere の不正 JSON 応答を DLL の backend error として分類し、HTTP 200 の不正応答と入力拒否を loopback で区別しました。Windows 全体19/19、package 1/1 が成功しました。

Windows 全体19/19、package 1/1 が成功しました。実測証拠1316件の監査で問題は0件でした。うち229件は旧記録で probe 定義との対応が未確認です。専用 DLL の画像編集 stream で入力・応答エラーと取消を区別し、配布 SDK のイベント検査を追加しました。Windows の信頼済み WSS は公開 echo endpoint で初期フレームと応答を確認しました。

配布 SDK に vLLM-Omni の音声 SSE の形式・usage・終端検査を追加しました。実 Qwen3 TTS で DLL の SSE 合成と WAV の有効なフレームを確認しました。実測集計では通信到達だけの記録を操作成功に含めないようにしました。現在の542操作は局所成功517、条件付き成功22、非対応確認1、期待エラーのみ2です。各 ID の一経路の集計であり、全派生経路の完了率ではありません。

実 Qwen3 TTS の PCM SSE、vLLM の sleep・cache 解放・wake と pause・resume、score・rerank alias と plugin、KoboldCpp の音声 alias、Style-Bert-VITS2 の editor 合成と runtime を専用 DLL で再確認しました。状態遷移は実測集計で DLL 操作として分類します。

Qwen3 TTS の raw WAV・PCM、Stable Diffusion の旧 Gradio・画像拡張・作成、KoboldCpp の MCP 初期化・一覧・echo も専用 DLL で再確認しました。

実 vLLM Cohere の message-end 後の `[DONE]` 処理を修正し、stream と取消を確認しました。Cohere と llama.cpp router SSE の SDK 検査を追加し、router の状態遷移も DLL で再確認しました。

専用 DLL の成功操作証拠は538/542 ID です。KC-024 は SD WebUI の batch endpoint に対する KoboldCpp DLL client の PNG 2枚を確認しました。実 KoboldCpp の route は 404 です。OLL-008・OLL-022 は無効な合成キーで実 hosted API の HTTP 401 を DLL 経由で確認しました。認証済み成功には利用可能なキーまたは信頼済み HTTPS fixture が必要です。CU-049・CU-050 は DLL の認証拒否を確認し、認証済み成功には所有権環境を要します。ローカル cloud の fixture 成功は実アカウントの認証成功を意味しません。

**第3段階を進行中**。project-local の実 backend 環境で全9 backend の代表経路と追加操作を検証しています。操作別証拠と再現条件は [実 backend 検証](LIVE_BACKEND_GUIDE.md) に記録します。

埋め込み SDK の入力制約、ネイティブベクトルの数・次元・metadata の検査を追加しました。Ollama 実測と Windows package 1/1 が成功しました。既存の `--embedding-input` 優先規則を維持しています。

LM Studio の埋め込み応答に経路別 SDK schema を適用し、DLL の5経路と生成結果・会話履歴の保存を確認しました。TextGen の4経路、llama.cpp の埋め込み2経路、vLLM LoRA の状態遷移と数値・base64 埋め込みも実測しました。SDK のベクトル次元、token ID 入力件数、経路別の入力競合と単一入力制約を検査します。KoboldCpp の転送5経路を再確認し、専用操作との証拠分類を修正しました。Windows 全体19/19、package 1/1、証拠再集計1243分類の一致を確認しました。残る認証・分散環境と派生経路は第3・13段階の保留条件に従います。

SDK package の異常入力検証を全操作・管理 action に拡張しました。2374件で SDK と DLL の拒否と loopback 未到達を確認し、メタデータを backend と誤認する validator の問題を修正しました。配布検証では Node.js 不在を失敗として扱います。汎用 stream・WebSocket の17例を通常完了と取消で検証しました。C ABI の取消と解放を反復し、vLLM Responses の状態遷移と不正応答を SDK loopback で確認しました。Windows 全テスト19/19、package 1/1 が成功しました。

応答互換性比較で保証強化を破壊的変更と判定する問題を修正しました。生成済み request schema のキーワードと参照解決を package gate に追加し、比較の両方向を含む package 検証が成功しました。

vLLM LoRA の load/unload の応答形式を上流 0.35.0 の実装と照合し、配布契約と操作資料に反映しました。未使用の Ollama 検証コードを LoRA 実装から除去し、Windows 全テスト19/19が成功しました。

隔離 vLLM で LoRA の通常・SageMaker 操作を再実測しました。成功テキストとモデル一覧の追加・削除を確認し、失敗時の後始末も状態確認に基づくよう変更しました。

実測 probe が経路別応答 schema を見落とす問題を修正しました。llama.cpp の埋め込み2経路を実測し、検証器の回帰8件と隔離サーバーの検証が成功しました。

実測結果に probe 定義の SHA-256 を付与し、定義変更時の古い証拠を監査・集計で検出します。System One を含む多数の経路を再実測しました。ローカル監査は1302件を照合し、問題0件、定義との対応が未確認の旧記録249件を報告しました。重複する実測を含むため、操作の完了数とは異なります。旧記録は厳格監査の成功証拠に含めません。

公開証拠の分類1243件を再集計と照合しました。Windows 全テスト19/19、SDK package 1/1、SDK の463入力例と197 action の契約検査が成功しました。vLLM の追加 GET 再実測は GPU を使用する既存プロセスがある環境で起動に失敗し、今回の成功証拠には加えていません。既存プロセスは停止していません。

vLLM の Responses、生成、chat にも cache salt の上流制約を適用しました。CLI と DLL の検証、SDK schema を同期しました。汎用 HTTP 転送は上流の応答を取得する用途を維持します。

vLLM System One の選択肢・確率キー・スコア凡例を要求と照合します。対応モデルの起動条件を検証 launcher に反映し、3質問型を実 DLL と SDK validator で確認しました。

vLLM の cache salt の上流制約を Decisions、System One、generative scoring に反映しました。System One の入力 field と直接比較可能な型の OpenAPI 照合を追加しました。Windows 全テスト19/19、実 Decisions 2/2、SDK と OpenAPI の検査が成功しました。

vLLM decision の回答種別・確率・usage を上流 protocol と照合しました。選択肢とスコアの確率配列の順序・値・ラベル、選択結果の所属を C++ と SDK で検査します。隔離した実 backend の DLL 経路は 2/2、Windows 全体テストは 19/19 成功しました。

decision の質問上限を上流の200件に合わせ、cache salt と safety identifier の境界を C++ と SDK で検査します。実 backend では predicate・choice・score を同一要求で確認しました。

vLLM System One の model 省略、media、優先度などの入力と応答 diagnostics を上流実装に照合しました。モデル依存の質問数・選択肢上限は server に委ねます。3質問型の DLL 実測は 2/2、Windows 全体テストは 19/19 成功しました。

System One の質問・選択肢の順序を CLI と DLL で保持し、回答種別・確率・usage・diagnostics の検査を追加しました。順序の単体・loopback 回帰、vLLM 実測 2/2、Windows 全体 19/19 を確認しました。

vLLM decision の入力の重複選択肢・未対応 field と、回答型・名前・token usage の検査を上流 protocol に合わせました。実 DLL 2/2 と Windows 全体 19/19 が成功しました。

DLL の操作台帳、配布用 schema、例と資料の照合を進めています。第3段階の実環境の証拠は第13段階で照合します。残る実測条件と契約の不足は各段階のゲートで判定します。

第1段階で運用規則と資料更新条件を集約し、完了した計画と当時の検証記録を [履歴](DEVELOPMENT_PLAN_HISTORY.md) に移しました。既存のログ・例外処理、SDK、backend 統合、性能改善の成果を引き継ぎます。実環境の確認範囲は第3段階で追跡します。実モデルの品質・費用・速度は未測定です。

### 運用負担の削減と製品改善

目的は、回帰検出と既決の製品契約を維持しながら、調査・記録・検証の重複を減らし、実際の利用環境での互換性と使いやすさを改善することです。各段階で採用した変更の検証と資料同期を終え、未確認事項には再開条件を残します。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 運用整理 | AGENTS.md の短縮、資料の更新条件、現行計画と履歴の分離 | 承認済みの運用変更 | 規則の照合、履歴の移行確認、リンク・表・集計検査 | 完了 |
| 2. 検証効率 | 検証候補の精度と差分 build の計測、重複実行・成功ログ・手動検査の削減 | 1 | 代表変更で必須 gate、失敗診断、終了状態を維持し、時間と出力量を比較 | 完了 |
| 3. 実環境互換性 | ISS-030 の操作別実測と不一致の回帰テスト | 2、対応 server と model | 版・起動条件・経路別の結果を API 台帳に記録し、未検証範囲を区別 | 進行中 |
| 4. CLI と API | 重複指定、共通 option の意味、既定値、競合、診断、JSON・設定入力の不整合を修正 | 2、3 の知見が必要な項目はその結果 | 採択済み判断と公式契約を照合し、CLI/INI、送信内容、拒否時の回帰と該当 gate を確認 | 完了 |
| 5. 性能 | 起動、大容量 JSON、メディア転送、streaming、配布サイズ、差分 compile のボトルネック改善 | 4、再現可能な基準値 | 同条件で時間・ピークメモリ・サイズを比較し、回帰と保守負担を評価 | 完了 |
| 6. 利用体験と SDK | 初回操作、複数 backend の利用例、C/C++ サンプル、DLL エラー処理の改善 | 5、再現できる利用手順 | 操作数・記述量を比較し、Windows で例のビルドと利用手順を確認 | 完了 |
| 7. 機能拡張 | 新機能・backend 候補ごとの採否と再評価条件 | 6、具体的な利用需要 | 既存機能での代替、利用価値、保守費、移行影響を比較。採用時は契約と回帰を確認 | 完了 |

#### 段階ごとの結果

Windows x64/MSYS2/GCC で full test 18/18、SDK package test 1/1、CLI inventory と runtime dispatch gate、資料の表・リンク検査、検証選択の自己テストが成功しました。SDK 生成資料の照合も成功しました。

- 2　変更対象が対応付け済み test のみなら最終確認でも対象 module を選択し、production の変更や未知の範囲は full gate を維持します。選択規則の自己テストと Windows の full/affected を確認しました。測定条件と限界は [build 計測](../build-profile/README.md) に記録しました。
- 3　全9 backend の実環境を構築し、専用モデル・起動条件ごとの操作を検証しました。応答形式と経路の不一致を修正し、回帰テストを追加しました。操作別の証拠と残条件は [実 backend 検証](LIVE_BACKEND_GUIDE.md) と [ISS-030](ISSUES.md) を参照します。vLLM Responses と SAM 3D Body は実測済みです。Hermit 自体の非 Windows 全体検証は既定の保留条件を維持します。
- 4　SDK の llama.cpp router events で明示 GET が拒否される不整合を修正しました。省略・GET の成功と POST の拒否を loopback で確認しました。CLI/INI の option presence、既定値省略、競合、timeout 境界、wire mapping は既存の契約 test と inventory gate を確認します。実 server の仕様差は段階3で追跡します。
- 5　JSON escape の出力領域を事前確保し、制御文字の多い入力で約 80 ms から 53 ms に短縮しました。通常文字のみでは測定上約 3 ms 増えたため、通常経路の全体影響は未測定として残します。メディア・streaming は既存の転送方式と回帰を維持します。現行 CLI の help 起動は21回の中央値 27.95 ms でした。現行 production の cache 無効 clean build は153.31秒で成功しました。実モデル速度は別条件で評価します。サイズ、差分 build、測定条件は [build 計測](../build-profile/README.md) を参照します。
- 6　C/C++ サンプルの失敗表示を status と HTTP status に統一しました。入力索引から共通実行例を選べます。C ABI と C++ の個別例を維持し、Windows の package/loopback gate と代表経路の実 server で確認しました。
- 7　追加 backend は具体的な利用先と検証環境が得られた時点で再評価します。raw route は既存 `backend-api` で利用でき、専用化には schema と回帰の保守が必要です。workflow の結果比較は既存の収集・比較 tool を使用します。専用評価機能の追加は実利用で不足が示された場合に再評価します。新しい公開契約や移行は今回追加しません。

#### 効率化の評価

第1段階の目標は AGENTS.md の分量を約 50～60 %、現行計画の閲覧量を 80 % 以上削減することです。ファイル容量と実際の閲覧量は別に扱います。第2段階では同種の変更で、資料調査量と重複記録を各 50 % 以上、小変更の検証時間を 30 % 以上、Codex 消費量を 30～50 % 削減することを目指します。いずれも目標値です。取得できない消費量は未測定とし、出力文字数で代用しません。回帰の見落としや診断の劣化があれば削減方法を見直します。

#### 実環境の確認順と保留条件

利用可能な環境から代表経路を選びます。llama.cpp は生成・streaming・埋め込み、Ollama はモデル管理・生成、LM Studio は互換 API・モデル操作、KoboldCpp は生成条件・context、Text Generation Web UI は sampler、ComfyUI は非同期 workflow と成果物、Stable Diffusion WebUI は画像入出力、Style-Bert-VITS2 は音声出力、vLLM は生成・埋め込みを優先します。

環境がない場合は第3段階の未検証項目を残し、第4段階以降の独立した作業を進めます。loopback の成功で実環境の確認を代替しません。新しい版・route・実測の根拠がある範囲で台帳を更新し、汎用転送だけで操作固有の対応済みとしません。代表経路の成功だけで REQ-005 を完了にしません。

非 Windows の Hermit 全体実測は再開指示を待ちます。ISS-042 の Windows trusted WSS は公開 endpoint で確認済みです。UDEC-033 に従い、OS trust store は変更しません。全面的な再設計、廃止した macro 制御構文の再導入、網羅率だけを目的とするテスト追加、根拠のない競合追従は対象外です。

### DLL と SDK の全操作契約と品質保証

Windows の公開 WSS endpoint で DLL の TLS upgrade、初期フレーム、送信した JSON の echo を確認しました。画像編集 stream の順序・欠落・画像数・取消を package 回帰に追加し、異常応答の終了状態を修正しました。Windows 全体19/19と package 1/1 が成功しました。CLI 起動の実測は [build 計測](../build-profile/README.md#cli-startup-measurement) に記録しました。

配布 SDK と公開資料だけで、利用者が全操作を選択・実行し、結果を解釈して失敗から復旧できることを目指します。操作の意味、入出力、利用例、テスト、互換性の根拠を同じ操作から追跡できるようにします。操作台帳と配布用契約、入力例の照合は実装済みです。操作別応答・上流 schema・実測の網羅は引き続き検証が必要です。

#### 成果物と実行順

| 段階 | 開始条件 | 成果物と検証ゲート |
| --- | --- | --- |
| 8. 棚卸し | 現行の公開 header・実装・資料 | 操作台帳を作成し、公開一覧と実装を双方向に照合。未登録・重複・実装のない記載を解消します。 |
| 9. 契約定義 | 8 の対象確定 | 共通定義と backend 別 JSON Schema、意味・副作用の補足情報を整備。参照、制約、対象版の公式契約との一致を確認します。 |
| 10. 資料生成 | 9 の定義 | 操作別リファレンスと索引を生成。全 field、管理 action、応答形式の欠落と再生成差分を検出します。 |
| 11. 利用例 | 9・10 | 各経路の最小入力・応用・異常・適用可能な取消の例と期待結果を作成。掲載内容と実行入力の一致を確認します。 |
| 12. 契約テスト | 11 の例と独立した期待値 | 公開 DLL で掲載例と境界条件を自動実行。送受信、状態、資源解放を検証し、C/C++ の配布サンプルをビルド・実行します。 |
| 13. 意味と実環境 | 12、対象版・モデル・起動条件 | 第3段階の証拠と DLL 実測を照合。各操作の効果を確認し、不一致の修正後に回帰テストと再測定を行います。 |
| 14. 互換性と廃止 | 9 の定義と過去の公開物。13 と並行可 | 保証範囲・移行手順を明文化。旧 consumer の実行、再ビルド、既知の破壊的変更を使って差分検査を確認します。 |
| 15. 資料単独での利用 | 10～14 の対象別成果 | 配布物と公開資料だけで導入から更新まで再現。説明不足を修正し、同じ手順で再試験します。 |
| 16. 継続検査 | 8～15 の検査が利用可能 | 通常変更・SDK 配布・リリース時の検査を launcher に統合。意図的な欠落や不一致で失敗し、復元後に成功することを確認します。 |

第8段階で全体を棚卸しした後、先行8操作で第9～15段階を一巡します。`models` で取得、`generate` で通常生成と streaming、`embeddings` で配列、`router-model-events` で SSE と取消、`websocket` で双方向通信、`image` で binary と JSON、`server-action` で管理操作、`comfy` で動的 workflow を検証します。先行結果から定義形式と検査方法を見直し、残る全組み合わせに同じ手順を適用します。環境待ちの経路は未検証のまま残し、独立した経路を進めます。

#### 操作台帳と契約の粒度

[操作リファレンス](DLL_OPERATION_REFERENCE.md) と [配布契約索引](../library/contracts/index.json) は9 backend、243 operation/backend 組を扱います。全 backend 指定を展開した組数で、管理 action などの分岐は含みません。 [操作一覧](CPP_LIBRARY.md)、[DLL 実装](../library/hermit_library.cpp)、[dispatch](../library/operation_dispatch.cpp)、各 adapter、[API 台帳](BACKEND_WEB_API_COVERAGE.md)、既存テストを照合します。対象数は変更ごとに再集計します。

operation × backend を基本単位とし、action、method、通信方式、streaming、入出力形式で契約が分かれる経路を個別に識別します。各経路に前提条件、公式仕様の版と参照先、資料・例・テスト・実測の対応を持たせます。`contracts/` 配下に共通定義、backend 別定義、例、互換性比較用の公開版、索引を置く構成を先行検証します。

- 入力は入れ子の field まで、意味、型、単位、必須・任意・条件付き・禁止、値域、列挙、長さ、件数、排他・依存・優先順位、送信時の変換と拒否条件を記述します。省略、null、空値、0、false を区別し、Hermit の既定値、上流への継承、動的決定の条件を示します。
- 応答は成功・部分成功・異常ごとに構造、型、意味、必須性、null、配列、binary 形式、HTTP と Hermit の状態の対応を定義します。イベントの順序・終端、callback の条件とデータ寿命、取消後の部分結果と server 側の状態、所有権・解放方法も記載します。
- 操作ごとに目的、認証・権限、モデル・拡張・起動条件、副作用、再試行の可否、冪等性を示します。任意 path や custom node は Hermit が検証・転送する範囲と利用者定義部分を明示し、対応版で確定できる schema を記載します。

#### 正しさと利用可能性の検証

[既存の生成処理](../tools/generate_dll_operation_reference.cjs) と [SDK 例の検査](../tools/test_sdk_examples.cjs) を拡張します。契約から生成した資料・例・テストの相互照合に加え、要求、採択済み判断、対象版の公式仕様から独立に期待値を作成します。実装との矛盾は [課題台帳](ISSUES.md) に記録します。

1. 外部 server を使わず、schema と掲載例、必須欠落、型・境界値、競合、適用外指定、既定値の省略を検査します。loopback で実際の method・送信内容、拒否時の未送信、timeout・切断・不正応答、イベント順、取消後の通知停止、反復実行と解放を確認します。取消非対応時は理由と利用可能な停止手段の有無を示します。
2. [実測一覧](LIVE_OPERATION_EVIDENCE.json) の通信到達・CLI 成功と、DLL 経由の実測・意味の確認を分けます。埋め込みは入力との件数・順序・次元、モデル管理は操作前後の状態、保存は内容と上書き条件を検証します。非決定的な生成は指定条件の反映と観測可能な制約を確認します。副作用のある実測は隔離環境で行い、既決の[保留条件](#実環境の確認順と保留条件)を維持します。
3. [API](DLL_API_REFERENCE.md)、[操作ガイド](DLL_OPERATION_GUIDE.md)、[backend 契約](DLL_BACKEND_CONTRACTS.md)、[利用例](DLL_EXAMPLES.md)、Doxygen と導入資料を同期します。新規の利用環境でソースや内部テストを参照せず、C/C++ のビルド、接続、最小実行、任意指定、応答解析、取消、障害復旧、更新を再現します。

#### 互換性と完了判定

配布 package test は SDK guide の最初の C++ 例をそのまま取り出し、独立した CMake project でビルドして loopback のモデル一覧取得まで確認します。公開版の実行互換性は過去の配布物を取得できた場合に別途判定します。

配布クイックスタートの C++ 例も独立ビルドと loopback 実行を行います。API リファレンスの C/C++ 例は必要な include と呼出し文脈を補ってコンパイルします。例のコンパイルと実 backend の動作確認は別の検証です。

[互換性と移行](DLL_COMPATIBILITY.md) に C ABI、C++ ソース、入出力 schema、既定値・エラー・副作用、イベント、対象 backend 版の保証範囲を分けて記載します。公開版との差分で field の削除・改名・必須化、値域縮小、型・既定値・ABI の変更を検出し、意味の変更は回帰テストとレビューで確認します。

廃止は理由・影響の登録、代替手段と移行例の提供、非推奨の告知、移行中の旧契約検証、削除判断、必要な新版の提供、リリース資料更新の順に定めます。保証期間、旧 ABI の併存期間、破壊的変更を許す版など新たな判断は [ユーザー確認事項](USER_DECISIONS.md) に集約し、決定前に保証や削除を確定しません。

通常変更では契約・生成資料・掲載例・loopback、SDK 配布時にはサンプル・公開 symbol・互換性、リリース前には対象環境の実測と資料単独試験を含めます。検査の実装時に [検証手順](TESTING.md) と関連スキルを同期します。

段階ごとに対象総数、成功、失敗、未検証、保留、理由付き対象外を集計します。適用対象の契約・field・応答・例の記載率、掲載例と意味のテスト成功率、保証対象環境の実測成功率をそれぞれ 100 % とします。未検証・保留を成功に含めず、適用対象に残る間は完了としません。資料と実装の未解決不一致、未承認の破壊的変更、内部ソースの参照を要する利用手順がすべて 0 件であることを確認します。

設定済み live プローブの指紋照合は [検証ガイド](LIVE_BACKEND_GUIDE.md) の集計を使用します。1,353件中1,352件成功、失敗・未検証0件、Haru 自然終了1件保留です。拒否確認や fixture を含み、未定義の派生経路や保証対象環境の全成功を示しません。

プローブ集計の回帰を通常 gate に追加し、Windows 全体27/27 が成功しました。

#### 現在の検証範囲

共通入力とファイル入力の変換後の型を保存済み OpenAPI と照合しました。不一致の回帰を追加し、4 backend の照合と Windows 全体27/27が成功しました。LM Studio、OpenPI、Ollama・llama.cpp の音声、Style-Bert-VITS2 の不正応答を backend error に分類し、入力拒否との区別を回帰で確認しました。Style-Bert-VITS2 の応答エラーは server の値を診断に含めないよう固定文に統一し、DLL の loopback と Windows 全体27/27で確認しました。

OpenPI 入力の endpoint、sampling count、ndarray の dtype・shape・Base64 を SDK validator で照合し、speech-stream の入力制約も追加しました。拒否時の未送信を package で検査し、Windows 全体26/26が成功しました。

vLLM speech-stream の配布 schema と validator に非空 Base64 音声配列の制約を追加し、duplex の新規・再接続入力を検査します。SDK 契約検査、配布テストと全体回帰を確認しました。

SDK validator に vLLM の duplex、OpenPI、動画入力・出力の連続応答検査を追加しました。実装の event と binary 境界に合わせて順序、配列、byte 数、終了条件を回帰検証します。SDK 契約検査と Windows package が成功しました。

SDK の入力・応答 validator に JSON 深さと循環参照の検査を追加しました。JSON 文字列と object の境界を契約回帰で確認し、Windows package 1/1 が成功しました。

SDK validator は孤立 surrogate、非有限数、非 JSON object、疎な配列を拒否します。SDK 契約検査と Windows package 1/1 が成功しました。独立 Draft 2020-12 構造比較は152150件、不一致0件でした。

duplex の完全記録で応答開始前の完了と進行中の終了を拒否し、再接続時の進行中応答を考慮しました。SDK 契約検査と Windows package 1/1、Markdown 検査が成功しました。Haru の自然終了の実測は引き続き未確認です。

Ollama web search の `results: null` と web fetch の `links: null` を実装・SDK で許容し、web fetch の必須 field 欠落を拒否する回帰を追加しました。SDK 契約検査、Windows 全体26/26、package 1/1、Markdown 検査が成功しました。hosted の認証済み実応答はこの回帰の対象外です。

web 操作専用の query、url、web_target、max_results の適用範囲を SDK と DLL で揃え、他操作での黙った無視を拒否します。境界回帰と Windows 全体26/26、package 1/1 が成功しました。

Ollama blob digest と disconnect の key に対する既存の DLL 制約を SDK 契約に反映し、操作外の digest・account・usage 指定を拒否します。境界回帰、Windows 全体26/26、package 1/1 が成功しました。

blob 作成に必要な bytes の欠落を SDK・DLL とも送信前に拒否するようにしました。契約回帰と Windows 全体26/26、package 1/1 が成功しました。

隔離した実 Ollama の中継で balance・usage・web search・fetch の DLL 操作4件が成功しました。web 応答の null と必須項目を API 台帳にも反映しました。

Stable Diffusion 画像生成の HTTP/TCP で画像応答解析を共通化し、不正 JSON・画像欠落・不正 Base64 を backend 応答エラーに分類しました。両 transport と DLL 状態の回帰、Windows 全体26/26、package 1/1 が成功しました。

OpenAPI 応答比較に参照・配列内の null 許容検査を追加しました。比較器38テストと取得済み4 backend の照合が成功しました。

Haru の自然終了を cancel 経路と区別する DLL probe を追加しました。上流の commit と completed status を基準に判定します。判定回帰20件、Windows 全体26/26、package 1/1、integration gate は成功しました。GPU の空き容量不足のため自然終了の実測は未実施です。

GPU 容量回復後に Haru を再試験しました。WSL launcher の改行を LF に直して起動し、音声 delta を受信しましたが、240秒以内に応答完了は届きませんでした。任意環境 probe の timeout は成功証拠に算入せず、監査で保留として数えます。

vLLM の token-generation、batch-chat、rerank、pooling、classify、score、generative-score、cohere-embed、cohere-chat とその stream で、SDK の独立した model と body.model の競合を送信前に拒否します。DLL・SDK validator の回帰、Windows 全体26/26、package 1/1、CLI inventory・runtime dispatch・integration gate を確認しました。

Stable Diffusion WebUI の11種類の一覧応答について、保存 OpenAPI の配列要素と SDK の field・型を照合しました。欠落と型不一致の検出を回帰検査に追加しました。参照先の全制約は検証対象に含みません。

ComfyUI の deploy summary と bundle を専用 CLI・DLL action に追加しました。summary の件数と bundle 応答を検証し、隔離 builder で認証ヘッダーと workflow の転送を確認しました。実 cloud への送信は未実施です。

ComfyUI の chat extension の6経路を CLI・DLL の専用 action に追加しました。隔離 server で作成、履歴、待機、返信、初期化を検証し、応答形式と識別子の一致を DLL で検査します。Windows 全体22/22が成功しました。上流の定向 interrupt は待機中の node を解除しないため、返信による後片付けを行い、取消成功には数えません。

音声 multipart の入力境界と Ollama transcript の終端を SDK に追加し、実モデルの通常・stream・取消を5/5経路で確認しました。 vLLM 音声 stream の usage 必須指定と、Ollama・vLLM の error field の拒否を DLL と SDK で照合しました。Windows 全体19/19、package 1/1 が成功しました。 KoboldCpp native SSE の終端・エラー・取消を DLL と SDK で実測しました。 KoboldCpp の OpenAI モデル一覧を専用 DLL 操作と SDK 契約で実測しました。 Ollama 互換 generate/chat の JSON 応答も専用 DLL 操作で確認しました。 OpenAI completion の JSON・stream・取消を専用 DLL 経路で実測しました。 LM Studio の旧 REST と既定生成 stream の終了順序と取消も実測しました。vLLM Whisper の文字起こし・翻訳 stream と取消を SDK で実測しました。話者分離は回帰検査のみです。 LM Studio REST v0 の埋め込み応答でモデル名と token 数の妥当性を検査し、Windows 全体19/19と package 1/1を確認しました。

実測証拠の再生成と公開台帳の操作種別別集計を照合しました。専用 DLL 操作538 ID です。残る4 ID は汎用転送、期待エラー、認証条件を含みます。vLLM Responses の取得・取消を型付き CLI・DLL に追加し、実 server で作成から取消後の取得と streaming 再取得まで確認しました。KoboldCpp の MCP・停止・Responses alias、Ollama の隔離アカウント操作、vLLM の fault router を DLL で確認しました。全体回帰19/19、package 1/1、台帳参照374テストが成功しました。認証済み hosted、所有権移譲、分散 GPU、公開済み旧版との比較は引き続き未完了です。

vLLM の生成・chat・tokenize・Responses、TextGen の生成・chat、Stable Diffusion の画像生成について、取得した OpenAPI の field と SDK 契約を照合しました。直接判定できる非 null の JSON 型も比較します。画像入力の競合、tool choice の構造、Responses の出力項目と stream の整合を検査し、実 server の生成・画像入出力を確認しました。現行ビルドに登録された台帳参照374テストも実行しました。OpenAPI の照合は参照先や入れ子の全制約、明示 null、全派生経路の保証を含みません。

配布 validator は応答の構造に加えて埋め込み件数・次元、順位とバッチの索引、音声バッチの件数を検査します。SDK 実測では native completion、SSE、NDJSON、LM Studio のイベント終端を区別して取消も確認しました。応答 schema の互換性検査は必須 field の緩和と値域拡大も検出します。クイックスタートと実行例を SDK に同梱し、インストール先の参照リンクを検査します。

vLLM の chat と generate の応答選択肢、chat message の field を OpenAPI と照合し、tool call と音声の構造を検査します。vLLM と TextGen の生成結果は選択肢の index、要求した件数、usage の合計を検査します。両 backend の実生成を確認し、Windows 全テスト19/19が成功しました。

vLLM・TextGen の SSE は各選択肢の終了理由と終了後の追加出力を検査します。両 backend の実 streaming と callback 取消を確認しました。

vLLM-Omni の画像生成を DLL から PNG/JPEG/WebP と複数画像 ZIP で確認しました。画像編集は未学習 Qwen と学習済み FLUX.2 Klein の通常経路を確認し、単一段階 pipeline の streaming は上流の HTTP 400 を確認しました。複数段階の実 streaming は未検証です。

第8段階の現行240組と管理 action の台帳を照合し、第9～11段階の共通・backend schema、配布用参照資料、463件の入力例を整備しました。schema は Hermit の入力と一部の操作制約を検査します。上流 body と応答の全 field、全操作の再試行条件は未網羅です。第12段階では package、loopback、入力検査と互換性比較の自己テストを確認しました。第13段階では9 backend の代表操作を SDK 経由で実測しました。全操作・取消・失敗・派生経路の意味検証は残っています。第14～16段階では構造差分検査、配布物の独立 consumer、生成差分 gate を整備しました。package の loopback 到達検査は実 backend の成功を保証しません。公開済み旧版との実比較と全経路の検証は未完了です。

SDK の chat streaming と callback 取消を Ollama、llama.cpp、KoboldCpp、TextGen、LM Studio、vLLM で確認しました。OpenAI 互換 streaming の Content-Type 設定を修正し、loopback 回帰を追加しました。Ollama と llama.cpp の SDK 埋め込みは2入力の件数・次元・索引を実測しました。vLLM scoring・decisions、Anthropic Messages、音声文字起こし、動画・音声管理など156組の成功 JSON 応答 schema を追加しました。chat、モデル一覧、埋め込み、tokenize と detokenize、Messages の実測でも照合しました。LM Studio の embedding モデルの load・利用・unload を確認しました。Ollama の一時モデル名のコピー、詳細取得、削除、一覧からの消去を SDK 経由で確認しました。llama.cpp と vLLM の token count、6 backend の非 streaming 生成を実測しました。TextGen の SDK tokenize dispatch を修正し、loopback と実環境で確認しました。Ollama と vLLM の System One も SDK 経由で確認しました。画像カタログと Style-Bert-VITS2 の音素・状態も実測し、GPU メモリの小数値を拒否する問題を修正しました。サーバー情報と LoRA 一覧も SDK 経由で確認しました。ComfyUI の asset 一覧・タグ・scan 状態・subgraph、model、extension と queue catalogと一時 asset の作成・更新・削除・ZIP exportも SDK で確認しました。vLLM の読み取り専用管理操作9件は開発モードで確認しました。llama.cpp の SDK stream lookup・offset 再生・取消を確認しました。llama.cpp の router load・unload の SDK 経由実測を追加しました。llama.cpp の slot 一覧・保存・復元・消去、専用 rerank、vLLM の batch chat・derender も SDK 経由で確認しました。KoboldCpp の状態保存・復元・消去と共有ストーリー・保存データの往復を SDK で確認しました。Stable Diffusion WebUI の16カタログ操作を SDK で確認しました。ComfyUI の system・ユーザー・job・設定も SDK で確認しました。管理 action の応答を schema と形式に分類し、全197 action の副作用分類とサンプル網羅を gate で検査します。配布 SDK に入力・JSON 応答 validator を追加し、ComfyUI の一部の入力制約を構造化・JSON 文字列の両形式で検証します。TextGen のモデル unload・load を SDK で確認しました。TextGen の空 LoRA 一覧による load・unload を SDK で確認しました。SDK の実測証拠は処理途中の183 ID にあります。KoboldCpp の先頭特殊トークンは個別復号と連結結果を確認します。メディアの bytes・base64 応答形式と管理 action の副作用を索引で区別し、C ABI 宣言の差分検査を追加しました。Ollama の cloud usage・balance・account・web・blob の応答形式は静的に検査し、認証済み実測は未実施です。応答 schema は binary・stream・汎用転送を含む全237組の JSON 応答を一律には定義しません。公開済み旧版の互換性比較には比較対象の配布物が必要です。

残る実環境条件には Comfy Agent の認証済み所有権移譲・購読、vLLM の複数 GPU rank recovery、利用権限が必要なモデル、POSIX runtime があります。ユーザーが用意できないと回答した環境と UDEC-033 の制約を維持します。既存環境で検証できる操作は引き続き独立して進めます。

LM Studio の旧 API と OpenAI 互換モデル一覧を DLL の経路指定で利用可能にし、5経路を実測し、chat と completion の streaming・取消も確認しました。LM Studio の Responses、Decision、System One も SDK 実測を追加しました。TextGen のモデル一覧、課金、音声認識、埋め込み、画像生成、llama.cpp の metrics、LoRA、infill、Vertex prediction を SDK で確認しました。配布 validator は JSON 文字列入力の正規化、base64 の形式、入力の競合、WebSocket のフレーム順序を検査します。応答検証では action ごとの形式を優先し、JSON 以外の結果を検証済みと扱いません。Windows の全 test 18/18 と package 1/1、SDK の正例427件と境界検査が成功しました。

LM Studio、TextGen、llama.cpp に加え、vLLM の pooling、score、generative score、decision、System One、Cohere chat・render・embed、Whisper の文字起こし・翻訳を SDK 経由で実測しました。Whisper の callback 指定を送信時の stream に反映し、vLLM の translation.chunk を検証するよう修正しました。通常応答、stream、取消の回帰を確認しました。この時点では SDK の実測証拠は193 ID でした。

llama.cpp の SDK で音声認識、speech・native TTS の WAV、native embedding の2経路を実測しました。native embedding の配列応答を SDK 契約に追加しました。llama.cpp と vLLM の realtime 文字起こしと取消を実測し、取消状態の伝達を修正しました。llama.cpp のモデル取得・削除、TextGen の停止、LM Studio の OpenAI 互換 chat と stream も実測しました。この時点では SDK の実測証拠は205 ID でした。LM Studio の download は既取得時に job ID がなく、SDK の download-status 成功は未確認です。

SDK 索引に操作・action ごとの再試行指針と callback の要否を追加しました。streaming 入力例を追加し、459件の例と全197 action の分類を照合しました。Windows package の loopback 到達検査が成功しました。個別 backend の実推論と取消を全例で確認したことは意味しません。

配布 validator に完全な chat・Responses stream の検査を追加しました。Ollama の NDJSON、OpenAI 互換 chat の delta・usage、LM Studio native chat のイベント順序と終了結果を検査します。SDK loopback で実際に受信した bytes を validator に渡し、取消と異常終了の回帰も確認しました。全 backend 固有の Responses イベント内容と実環境での全経路検証は引き続き対象です。

Responses の出力 item・usage・エラーの型を配布 schema に追加し、LM Studio と vLLM で通常応答と stream 終了結果を再検証しました。vLLM の logprobs は null を許容します。vLLM の store 有効環境では SDK 作成、汎用転送による取得・取消・取消後確認も成功しました。成功した経路の種類を区別して証拠に記録します。

Ollama の生成・chat・Responses・Messages・compaction と KoboldCpp の画像カタログ・生成・編集・拡大を SDK 経由で確認しました。生成・編集は native と A1111 の経路で PNG の寸法を確認しました。ComfyUI の生成画像取得を `/view` に修正し、実画像の寸法を確認しました。llama.cpp の props・tool 転送と router SSE の状態遷移、TextGen の token count 転送も確認しました。SDK の操作別実測証拠は454 ID です。ComfyUI の資産・job・WebSocket・内部経路・モデル参照、KoboldCpp の生成状態・埋め込み・音声、vLLM の基本管理を追加しました。vLLM Responses の取得・取消は汎用転送として別に記録します。ComfyUI custom node の HTTP と WebSocket、Ollama の一時モデル作成・取得・削除も確認しました。llama.cpp の task・proxy、Style-Bert-VITS2 Editor の辞書操作、Ollama の cloud 状態と旧 embedding も確認しました。Stable Diffusion の管理操作、KoboldCpp の配信・互換経路、TextGen の OPTIONS も確認しました。ComfyUI の静的配信と HEAD、Ollama の OpenAI 互換モデル一覧・生成・chat も確認しました。ComfyUI の画像・マスク取得、設定の更新と再取得、ノード定義とモデル一覧も確認しました。Ollama の音声と ComfyUI のユーザーデータ・キュー操作も SDK 経由で確認しました。vLLM の scale-out と collective RPC も検証しました。vLLM の weight checksum と LM Studio の新規 download job/status を実測しました。vLLM の LoRA と render の4形式、score／rerank の alias を確認しました。vLLM の sleep・KV cache 解放・wake-up と pause・resume の状態遷移を SDK 経由で確認しました。生成中の各 pause mode の挙動は CLI 実測で確認しています。Stable Diffusion の単一・一括画像拡大は出力 PNG の寸法も確認しました。ComfyUI の資産操作と export、KoboldCpp の保存・管理・画像、Stable Diffusion の生成とカタログ、Style-Bert-VITS2 の WAV を検証しました。vLLM の重み転送、Style-Bert-VITS2 の編集合成、Stable Diffusion の Gradio、KoboldCpp の互換経路、ComfyUI Agent と deploy の一部、Ollama の source build の pprof を追加検証しました。操作ごとの版と条件は [実測証拠](LIVE_OPERATION_EVIDENCE.json) を参照します。

Ollama の web-search・web-fetch の SDK 入力契約に、既定の hosted の HTTPS・認証条件、local の認証禁止、検索件数の範囲と fetch の HTTP(S) URL 条件を反映しました。契約の正常・拒否例、459件の掲載例、生成差分、Windows package 1/1 を確認しました。URL の完全な構文判定は実装側でも行います。llama.cpp の stream-control・lookup の入力制約と、lookup の要求 ID と応答 ID の対応を検査します。slot 応答の ID とファイル名も要求と照合し、隔離 server で stream の取得・再開・取消と slot の保存・復元・消去を再確認しました。全体回帰18/18が成功しました。

取得済み OpenAPI の method/path と台帳を照合する検査を `-CaptureOpenApi` に接続しました。Stable Diffusion、Style-Bert-VITS2、TextGen、vLLM で未記載経路は0件でした。公開 query のレビュー一覧も照合し、新規 query を検出します。vLLM pause の `clear_cache` を CLI・DLL に追加し、Responses の background streaming 再取得を CLI・DLL の実 server で確認しました。台帳の Google Test 参照639件を実行バイナリの登録名と照合し、対応する374件の実行成功を確認しました。操作ごとの検証内容の十分性は別途確認が必要です。

Style-Bert-VITS2 の DLL 合成に model_name と encoding を追加し、loopback の query と実モデルの WAV 生成を確認しました。vLLM tokenize の SDK 応答検査に count と token_strs の長さの照合を追加しました。Windows 全体回帰18/18、package 1/1、SDK 契約検査が成功しました。

vLLM Responses、chat tokenize、generate、chat の SDK 入力 field を取得済み OpenAPI と照合する検査を追加しました。生成条件と入れ子の設定を契約に反映し、tokenize の文字列トークン返却、Responses の取得・取消、chat と generate を実 server で確認しました。chat の reasoning が null になる応答を許容し、再検証しました。field 名の照合に加え、型と動作の個別検証を継続します。

chat・generate の応答 field と metrics、usage、logprobs の型を追加し、OpenAPI との応答 field 照合を実装しました。vLLM の生成 stream と Responses のイベント順序・終端を SDK で検査し、実 server の Responses 8/8 と生成 stream を確認しました。

TextGen の generate・chat の sampler 入力と応答を SDK 契約に追加し、OpenAPI の field 名と照合しました。実モデルで chat・generate・生成 stream を確認しました。

Stable Diffusion の生成入力を txt2img・img2img の OpenAPI と照合し、画像を返さない send_images 指定を DLL で拒否します。実モデルの両経路で画像生成を確認しました。

vLLM-Omni の画像 PNG・RLE と動画のマスク応答について、SDK で形式、寸法、座標、ID、フレーム数、RLE の画素数を検査します。未学習 SAM3 の隔離環境で画像・動画を DLL 経由で各2件確認しました。音声バッチの索引、base64、利用 token 数の整合も回帰検査に追加しました。Windows 全体テスト19/19が成功しました。

動画深度と body 推定の SDK 応答に metadata、行列、rig 配列、ID、MP4・NPZ の検査を追加しました。学習済み DA3 の深度2条件と SAM 3D Body の通常・vertices 出力を DLL 経由で確認しました。

動画生成の同期 MP4 と非同期 job の作成・一覧・取得・ダウンロード・削除・削除後 404 を DLL で確認しました。未学習 Wan と学習済み Wan 2.1 の両環境で成功しました。SDK は job ID の応答一致と動画入力制約を検査します。

vLLM-Omni realtime の `response.output_audio.delta` が `delta` を使うことを上流実装で確認し、SDK の stream 検査に追加しました。取消・不完全終了と失敗の境界を回帰検証しました。Windows 全体26/26、package 1/1 が成功しました。Haru の自然終了は引き続き未検証です。

動画入力 stream の音声とフレーム通知を SDK で検査し、実環境 duplex probe は `delta`・`data`・`audio` の Base64 を検証します。重複した応答終了を成功証拠に含めない回帰を追加しました。Windows 全体26/26が成功しました。Haru の自然終了の実測結果は更新していません。

Responses の SDK 入力検証で、DLL が要求する非空 model と string/array input を共通検査し、top-level の代替指定と競合を5 backend で回帰確認しました。Windows 全体26/26、package 1/1 が成功しました。

保存済み OpenAPI の必須入力と SDK の照合に、vLLM・Text Generation Web UI の選択経路を追加しました。代替入力と新規必須 field の回帰37件、4 backend の保存済み schema 照合が成功しました。

SDK 互換性比較で allOf などの schema 制約の追加を検出するようにし、基準版の制約を除いた比較 fixture で回帰確認しました。Windows package 1/1 が成功しました。

Responses stream の終端イベントと応答 status の一致を SDK で検査します。完了・不完全終了・矛盾する応答の回帰と Windows package 1/1 が成功しました。

SDK の JSON 配列検査で欠番と追加 property が相殺される場合を拒否し、疎な配列の回帰を追加しました。SDK 契約検査と Windows package 1/1 が成功しました。

承認済み π0 学習済みモデルで DLL の推論・reset を再実測し、VLLM-064 が成功しました。SDK の OpenPI ストリーム契約も実出力に適用し、バイナリ stdout の回帰を追加しました。厳格な証拠監査は1340件、環境保留1件、問題0件で、専用 DLL ID 544件の台帳照合も成功しました。

Ollama・llama.cpp の直接 HTTP と CLI の比較に不正 JSON・SSE を追加しました。HTTP 成功と出力の妥当性を区別し、再送がないことを36実行の比較で確認しました。非 streaming chat は原文出力のため、呼出し側で内容の検査が必要です。比較回帰と Windows package 1/1 が成功しました。

配布された backend 切り替え例を Ollama・llama.cpp の隔離 server で実測しました。モデル一覧と chat の両方を直接 HTTP と比較し、Windows 全体26/26が成功しました。測定条件と結果は [比較評価](SCENARIO_EVALUATION.md) に記録しました。実装時間と保守費用は未測定です。

CLI と利用チュートリアル・仕様を CMake install に追加しました。配布先の CLI で Ollama 一覧と反復生成を loopback 検証し、手順書の内部リンクも確認しました。Windows 全体26/26が成功しました。実 backend の起動と runtime DLL の配置は利用環境で必要です。

Windows package test に install 済み CLI・SDK・C consumer の隔離 PE 依存検査を追加しました。開発 PATH を除去した状態で SDK をロード・解放し、6 binary と外部 runtime 3 DLL の metadata を確認しました。動的ロードと再配布の法的条件は別途確認が必要です。

vLLM Responses の取得ストリームで、再開位置以前のイベントと sequence number の欠落を SDK が拒否するようにしました。上流の再開処理と照合し、直接指定と `body_json` の回帰を追加しました。

旧 SDK 入力の移行候補が既存の Ollama hosted URL を含む場合に欠落する問題を修正しました。履歴470例のうち認証変更で拒否された6例に候補を生成し、local proxy の宛先を変更しない回帰を配布ゲートへ追加しました。Windows 全体26/26が成功しました。公開版の実行互換性は別途比較が必要です。

llama.cpp の設定保存 API を台帳に追加しました。b13603 の 404 と b13735 の隔離ファイルへの保存・再取得を確認し、CLI と注入 transport の回帰を追加しました。Windows 全体26/26、証拠監査1344件が成功しました。認証を要する Comfy の成功経路は引き続き未確認です。

Ollama usage の model grouping を公式契約と照合し、totals と bucket のモデル順・重複・未知モデルの検査を CLI と SDK に追加しました。Windows 全体26/26、package 1/1 が成功しました。認証済み hosted 応答の実測は引き続き未確認です。

Ollama usage・balance の UTC timestamp を CLI と SDK で暦日まで検査します。閏日、時刻範囲、秒の小数部、末尾文字の回帰を追加し、Windows 全体26/26と package 1/1 が成功しました。

llama.cpp の設定取得・置換を専用 CLI・DLL 操作に移し、SDK 入出力契約を追加しました。b13735 の隔離ファイルで往復を確認し、Windows 全体26/26、package 1/1 が成功しました。証拠監査1344件、問題0件です。操作台帳の記載は550件ですが、認証・分散環境などの保留条件は引き続き第3・13段階で追跡します。

Ollama usage の期間内 bucket の順序・重複と balance の期間境界を CLI・SDK で検証します。llama.cpp の専用 tool 呼出しを CLI・DLL・SDK に追加し、隔離サーバーで結果を確認しました。背景 task 移動・イベント購読・出力取得・停止と tool catalog を専用 CLI・DLL に追加しました。b13735 で実行中 task の移動、snapshot、更新イベント、callback 取消、tool 一覧を確認しました。モデル別 session ID の lookup・byte 単位再開・取消も実測しました。Windows 全体26/26が成功しました。

vLLM fault status の engine ID の重複・負数・件数不一致を DLL と SDK で拒否します。上流 0.35.0 の状態生成と照合し、HTTP router fixture の DLL 2/2、Windows 全体26/26、package 1/1 が成功しました。GPU recovery 自体は未検証です。

llama.cpp の background task 出力・停止を専用 CLI・DLL 操作に追加しました。隔離した b13735 の固定出力と停止状態を確認し、Windows 全体26/26、package 1/1 が成功しました。

llama.cpp の tool 呼出し・背景 task・stream 操作を隔離実測し、tool catalog と SDK の MCP server 名・conversation ID の境界検査を揃えました。Ollama の期間境界と KoboldCpp の web search 応答も回帰検証しました。Windows 全体26/26と実測証拠1353件の監査が成功しました。Haru は音声 delta の受信後に timeout となり、自然終了は未確認です。認証・分散環境の残条件は [ISS-030](ISSUES.md) を参照してください。

共通 result schema の互換性比較を応答方向に修正し、KoboldCpp の music-prepare 応答の既知 field 型を上流 OpenAPI に照合しました。SDK 契約・互換性回帰と Windows package 1/1 が成功しました。

KoboldCpp music-prepare の既知入力 field の型・列挙値を CLI・DLL・SDK で検査し、実モデルの準備経路を再確認しました。生成資料の不一致を修正後、Windows 全体26/26と証拠監査が成功しました。

KoboldCpp music の準備応答の field 型と生成音声の media type・先頭 signature を検査するようにしました。異常応答の回帰を追加し、Windows 全体26/26と実モデルの DLL 生成を確認しました。

配布 SDK に KoboldCpp music の byte 検査を追加し、実 DLL の準備応答と生成音声にも SDK 契約を適用しました。package 1/1 と実モデルの検証が成功しました。

vLLM-Omni の speech と audio-generate に共通の音声形式検査を適用し、SDK と実測 probe を同期しました。Windows 全体26/26、音声生成の WAV・MP3・FLAC・PCM 4/4 と補正環境の Opus 1/1 が成功しました。既存の GPU 利用プロセスは変更していません。

GPU 容量回復後に vLLM-Omni speech を再実測し、DLL の通常生成・stream・batch を含む 8/8 が成功しました。

配布 SDK ガイドの PowerShell 手順を取り出し、独立した loopback で成功・HTTP 503 の終了状態まで実行する package gate を追加しました。Windows の native pipeline で discovery JSON の日本語が破損したため、CLI の JSON 出力を ASCII escape に統一しました。package 1/1 が成功しました。

配布 API リファレンスの C 例を原文のまま harness に組み込み、ABI 不一致時の未実行と成功・失敗時の解放を検査します。package 1/1 が成功しました。

同リファレンスの C++ 例を実行可能な関数に整理し、配布 header・DLL と loopback でモデル一覧、stream、HTTP 503 を検証します。package 1/1 が成功しました。

C 例の成功データと失敗診断を stdout・stderr に分離し、package で両方の出力と解放を確認しました。実 vLLM-Omni speech の再実測も 8/8 成功し、証拠再集計は専用 DLL 546 ID と一致しました。

llama.cpp native TTS の応答で media type の完全一致と WAV signature・PCM byte 長を検査し、SDK の byte 検査にも反映しました。異常応答の回帰、SDK 契約検査、Windows 全体26/26、隔離 Kokoro の DLL WAV 3/3 が成功しました。承認済みの π0 学習済み推論・reset も DLL で再確認しました。証拠監査は1353件、環境保留1件、問題0件で、専用 DLL 546 ID が台帳と一致しました。

native TTS の専用 DLL 入力に JSON・multipart の SDK schema を追加しました。排他的数値境界の validator と回帰を追加し、生成契約・操作リファレンスの照合と Windows package 1/1 が成功しました。

llama.cpp native TTS の DLL streaming callback を adapter へ接続し、取消と JSON の stream 指定の整合を検査します。DLL loopback の成功・取消・指定不一致、Windows 全体26/26、隔離 Kokoro の WAV 3/3 が成功しました。

Ollama・llama.cpp・vLLM-Omni speech の DLL callback を接続し、指定不一致と取消を loopback で検証しました。Windows 全体26/26 と隔離 vLLM-Omni の音声 8/8 が成功しました。SSE と最終音声を分離して検査します。

Ollama・llama.cpp speech の WAV signature と PCM 長を adapter・SDK で検査し、streaming の配布例と経路検査を同期しました。Windows 全体26/26、隔離 Ollama 5/5、llama.cpp 3/3 が成功しました。

Ollama・llama.cpp・vLLM speech の配布入力 schema に必須 input、形式、速度、stream 条件を反映しました。JSON text と構造化入力の境界検査、SDK package 1/1 が成功しました。

vLLM speech SSE の音声 delta 間で sample rate と channel 数が変わる応答を DLL・SDK で拒否します。境界回帰と Windows 全体26/26が成功しました。

SDK の vLLM speech SSE 検査に、復元した WAV signature と PCM の偶数 byte 長を追加しました。異常応答の契約回帰が成功しました。

配布 execute 例の音声保存で callback と最終結果が重複しない手順を明記し、Ollama・llama.cpp・vLLM の保存と取消を package loopback で確認しました。Windows package 1/1 が成功しました。

TextGen・KoboldCpp・llama.cpp・vLLM の DLL detokenize を package loopback で確認しました。整数として表現可能な JSON 数値の正規化、送信 field、vLLM の model 指定を検査します。一時ファイルの後始末を修正し、Windows 全体27/27が成功しました。上流契約と実環境の未検証範囲は第9・13段階で追跡します。

OpenAPI 照合で辞書型の値 schema を再帰検査し、値の型・必須 field と閉じた辞書の不一致を検出します。応答の辞書値の null も検査します。OpenAPI 回帰41件と取得済み4 backend の照合が成功しました。DLL token 往復は vLLM を含む4 backend の実環境で成功しました。

SDK 互換性検査で、辞書の既存値制約と新しい名前付き field の関係を入力・応答の両方向で比較します。自己テストと配布契約の回帰を追加し、生成参照資料を同期しました。Windows 全体27/27が成功しました。

全 SDK 掲載例の拒否 loopback で HTTP 400 と SDK status を検査し、WebSocket upgrade 拒否が内部エラーになる問題を修正しました。Windows 全体27/27が成功しました。POSIX は実測保留です。

HTTPS と WebSocket のプラットフォーム通信失敗を SDK の backend error に分類し、HTTPS 接続切断の loopback 回帰を追加しました。Windows 全体27/27が成功しました。POSIX の実測は保留です。

受信済み WebSocket frame の後に peer が切断する場合の終了処理を修正し、loopback 回帰を追加しました。SDK 掲載例の route 検証では入力の接続先を loopback に正規化し、Ollama usage/balance はローカル proxy 経路を明示しました。全484例の HTTP 拒否と SDK status を確認し、Windows 全体27/27が成功しました。cloud 認証成功経路は既存の実環境検証範囲に従います。

SDK package の generic HTTP・stream・WebSocket 掲載例では、loopback が受け取った method、target、upgrade の有無も入力と照合します。Windows package 1/1 が成功しました。

generic HTTP と stream の全7 method を対応 backend で追加検証し、query・percent escape・追加 header・JSON と binary body の送信内容を loopback で照合しました。ComfyUI の generic stream は非対応として拒否を検証します。WebSocket は text・binary frame の順序と payload、受信 envelope を照合しました。Windows 全体27/27が成功しました。

WebSocket の frame 検証を全9 backend に広げました。Stable Diffusion WebUI は text のみ、他は binary も送信する契約を確認し、Windows package 1/1 が成功しました。

WebSocket binary frame の125・126・65535・65536 byte 境界を loopback で復号し、payload の一致を確認しました。Windows package 1/1 が成功しました。


### Boost 依存と処理効率の改善

Git 基準版と現行版の翻訳単位を同条件で交互に3回測定しました。結果と限界は [build 計測](../build-profile/README.md) に記録しました。C ABI の入力長・結果解放、HTTP エラーの秘密値非表示、取消後の callback 停止、C++ 構造化入力の回帰を Windows で確認しました。

REQ-002・REQ-004 に沿って、既存 Boost の依存境界を評価します。公開 API・ABI、CLI/INI、backend の送受信、診断とログの契約を維持します。第3段階と第8～16段階の順序を維持し、以下を独立して進めます。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート |
| --- | --- | --- | --- |
| A. 基準測定 | `log.hpp`、`lru.hpp`、`parser_*` の include 波及、翻訳単位ごとの compile 時間・peak RAM、代表差分 build の記録 | Windows x64/MSYS2/GCC の現行 build。既存 [build 計測](../build-profile/README.md) を参照 | 同一条件と cache 状態を記録し、旧 MSVC 計測を GCC の基準値に使わない |
| B. Log の依存局所化 | `log.hpp` の Boost.Log 型と macro の利用箇所を調査し、可能な部分を `log.cpp` または private header へ移す | A。既存ログ呼び出しと公開型の利用を確認 | 再コンパイル範囲・時間を比較。source location、入れ子、例外時 cleanup、stderr とログの分離を回帰検証 |
| C. MultiIndex の依存局所化 | `lru.hpp` の hashed/sequenced index を必要な利用境界へ隔離できるか評価。template 容量と公開型を維持できる案だけ実施 | A。容量 template と型の利用箇所を確認 | cache hit/miss、順序、追い出し、容量境界を検証し、差分 build と実行時コストを比較 |
| D. Spirit の依存整理 | 既存の grammar/visitor 分離を基準に `parser_*` の残る依存波及を調査し、効果のある境界のみ整理 | A。既存 [parser 境界](PARSER_TEMPLATE_BOUNDARY.md) を維持 | parser の正常・異常・副作用・macro 無効時を回帰検証。変更前後の翻訳単位と時間を比較 |
| E. URL と stream の評価 | percent decode の多重処理と stream の buffer 移動量を調査し、再現入力と測定結果を残す | B～D と独立。既存の安全性と stream 契約を基準とする | 不正 escape、traversal、制御文字、深度上限、分割 delimiter、16 MiB 上限、取消・例外を検証。利益がなければ現状維持 |
| F. コンテナと JSON の比較 | 密な result index、JSON key 検査、一時配列、large JSON について限定 benchmark を作り、Boost.Unordered / Container / DynamicBitset / JSON の採否を記録 | A の環境と E の入力条件。実際の要素数・サイズ分布を確認 | 時間・peak RAM・allocation を比較。重複 key 拒否、整数範囲、nesting、順序、参照寿命を維持できる案のみ採用 |

B～D は測定で利益が確認でき、ABI・保守性を維持できる変更だけを採用します。差分 build の改善が確認できない場合は理由を記録し、不要な抽象化を追加しません。E・F は比較結果に基づく条件付き作業です。大規模な JSON、parser、transport の置換は別途評価し、Boost.Beast/Asio は WinHTTP の証明書・proxy・redirect・timeout 契約と配布依存への影響を確認できる具体的な必要性が生じた場合に再検討します。Boost.Scope は既存 RAII で表現しにくい cleanup がある場合に限ります。

#### 評価結果

Windows x64/GCC の依存ファイル136件では lru.hpp 110件、log.hpp 25件、parser.hpp 24件、grammar と visitor の実装 header は各1件でした。LRU の MultiIndex を実装へ移し、log の source location 属性を実装へ局所化しました。source location 有効構成の build と log test、通常構成の全 test を確認しました。依存整理前の Git 基準版との同条件比較と working set は [測定資料](../build-profile/README.md#git-基準版との翻訳単位比較) に記録しました。代表翻訳単位の時間差は一定せず、全体 build の高速化率は確定していません。

parser の grammar と visitor は既に各1翻訳単位に隔離されており、追加分割は採用しません。URL の多重 decode は traversal 拒否に必要です。stream は消費ごとに移動せず、まとまった処理後に先頭を削除します。検証 benchmark では chunk 1/64/4096 bytes の中央値は 0.852/0.085/0.062 ms でした。入力分割と安全性の回帰 test を維持します。

lookup benchmark では route tree/flat が 0.944/0.962 ms、固定 field tree/flat/array が 0.735/0.683/0.259 ms、JSON contains+at/find が 0.838/0.599 ms でした。少数要素での全面的なコンテナ置換は採用しません。大量 option の索引は100件で linear 170 ms、indexed 143 ms、8件で 3.96/11.9 ms でした。結果はこの測定環境の値です。重複 key と nesting の拒否を維持し、実際の呼出し箇所で効果が確認できた場合のみ局所的に変更します。

変更時は [依存整理スキル](../.agents/skills/hermit-dependency-organization/SKILL.md)、[検証手順](TESTING.md)、[依存とライセンス](DEPENDENCIES.md) に従います。関連 test と必須 gate、SDK の公開境界、CMake・bootstrap・notice の変更影響を確認します。非 Windows 実測は既存の保留条件を維持します。計測結果は build-profile、採否の根拠は [開発知識](DEVELOPMENT_KNOWLEDGE.md)、具体的な欠陥は [課題台帳](ISSUES.md) に記録し、本書には段階の状態と次の作業を反映します。

制作工程の画像失敗時に、保存済み文章から画像だけを再開する CLI・PowerShell・直接 HTTP の手順を整備しました。失敗後の再実行と出力保護を Windows package 1/1 で確認しました。実モデルを用いた制作工程の比較も実施し、結果を [比較評価](SCENARIO_EVALUATION.md) に記録しました。

隔離した llama.cpp・Stable Diffusion・Style-Bert-VITS2 で制作工程を実測し、両方式で文章・画像・音声を取得しました。画像条件と測定限界は [比較評価](SCENARIO_EVALUATION.md) に記録しました。

制作例を履歴保存なしの chat API に変更し、生成文を新規ファイルへ保存するようにしました。直接 HTTP の切断・不正 JSON・画像と音声の署名不一致を回帰検証しました。実環境の音声入力制限に合わせて比較用 prompt を短縮し、再実測に成功しました。Windows 全体26/26、package 1/1 が成功しました。

vLLM Responses の SDK stream 検査で sequence number の欠落・飛び番を拒否します。上流の連番生成と照合し、実 vLLM の作成・取得・取消・stream 8検証と Windows 全体26/26が成功しました。

配布 execute 例の vLLM 生音声・SSE を loopback で実行し、最終音声の一致と取消を確認しました。Windows package 1/1 が成功しました。

SDK 契約の Schema keyword 検査を SDK 資料 gate に統合し、索引から対象 backend を列挙して未対応 keyword の異常例も確認しました。Windows 全体27/27が成功しました。

保存済み OpenAPI 4件の契約照合が成功しました。SDK 応答の allOf 比較を順序に依存しない形へ修正し、制約削除・弱化の回帰を追加しました。配布資料を再生成し、Windows 全体27/27が成功しました。

配布された制作工程チュートリアルの PowerShell 例を実行し、画像保存後の音声失敗と各工程の再開を package test で確認しました。生成文の保持も照合し、Windows package 1/1 が成功しました。

配布 backend 切替教材の掲載コマンドを Windows で実行し、3 backend の一覧と生成結果を loopback で照合しました。package 1/1 が成功しました。

SDK 管理 action の未知値を16組の配布 DLL で実行し、HTTP 送信前の拒否を確認しました。package gate と検証選択に追加し、Windows 全体27/27が成功しました。

SDK 実行例の出力を排他的な新規作成に変更し、同じ出力先を競合する2プロセスの一方だけが成功することを確認しました。Windows package 1/1 が成功しました。

Style-Bert-VITS2 Editor の10経路の入力例を配布契約に追加し、DLL の method・path・body と応答を loopback で照合しました。SDK の WAV 検査を同 adapter の対応コンテナに揃え、Windows 全体27/27が成功しました。実 Editor の検証証拠は実測台帳で別途管理します。

Editor の合成・辞書入力を path 別 SDK schema に記載し、上流 Pydantic 宣言の field・型・必須指定とネストを source から照合しました。入力制約の強化を互換性検査で検出する回帰を追加しました。

SDK 操作案内に任意の schema 表示を追加し、path 別の入出力と選択 action の応答契約を取得できるようにしました。新規 path 制約の互換性検出と検証選択の回帰を確認しました。

Style-Bert-VITS2 Editor の音素・モデル一覧・辞書応答を上流モデル宣言と照合する静的検査を追加しました。上流照合と検査器の異常例5件が成功しました。

Style-Bert-VITS2 Editor の合成実測で WAV のフレーム完全性と非無音を検査し、隔離モデルの単一・複数行合成 2/2 が成功しました。実測証拠の指紋監査も成功しました。

合成判定の版をプローブ定義指紋に含め、強化前の証拠を再利用しないよう更新しました。新しい指紋で再実測し、証拠監査を確認しました。

Editor の複数行プローブを2行入力へ変更し、指定した無音区間の前後に音声があることを検査しました。隔離実環境の単一・複数行 2/2 と証拠指紋監査が成功しました。

Editor の読み取り専用経路で本文を送信できる問題を修正しました。DLL と SDK の拒否および未送信の回帰を追加し、Windows 全体27/27が成功しました。

Editor の複数行合成で上流が無視する speaker 指定を拒否し、単一行との違いを配布 schema と仕様へ反映しました。上流の推論引数照合、Windows 全体27/27、隔離合成2/2が成功しました。

Editor の SDK 操作案内に method/path 別の副作用を追加し、読み取りと辞書変更の再試行案内を区別しました。未知の経路は操作全体の案内を使用します。配布契約の互換性回帰と Windows 全体27/27が成功しました。

Ollama の汎用転送でも version、モデル一覧、実行中モデル、cloud status の読み取り経路を SDK 案内に追加しました。POST や未知の経路は従来の案内を維持します。

残る7 backend の固定 GET 経路を SDK の副作用案内に追加しました。query、想定外の本文、未知の経路では慎重な操作全体の案内を維持します。SDK 契約検査と Windows 全体27/27が成功しました。

## 計画の運用

セッションをまたぐ作業や依存関係の管理が必要な場合に、目的・範囲・成果物・依存順・完了条件・検証ゲートを記載します。利用価値の優先計画の依存順と受け入れに必須の課題を優先し、低優先度候補は開始条件を確認して選びます。課題の優先度だけで順序を変えません。節目で直近結果、阻害要因、次の作業を更新し、順序の変更時は理由と影響を残します。完了後は成果・残課題・再評価条件を要約し、詳細は必要な場合だけ履歴へ移します。要求や採択済み判断の変更にはユーザーの明示指示が必要です。

## 現在の platform 対象

現在の開発・検証対象は Windows x64/MSYS2/GCC です。Linux/macOS の adapter、bootstrap、CI 定義は repository に保持しますが、非 Windows 環境を用意する見込みがないというユーザー指示により、実機 build/runtime 検証を無期限保留とします。非 Windows toolchain の導入や検証再開は明示的な再開指示を待ち、未実施の platform を対応済みと扱いません。詳細な状態は [`ISS-040`](ISSUES.md#未解決課題) に記録します。

## 要求別の進捗

| 要求 | 状態 | 参照先 |
| --- | --- | --- |
| REQ-001 | 開発手順へ反映済み | 要求の権限・開発規則はルート [`AGENTS.md`](../AGENTS.md)。 |
| REQ-002 | 継続 | [`ISS-027`](ISSUES.md)、[`PARSER_TEMPLATE_BOUNDARY.md`](PARSER_TEMPLATE_BOUNDARY.md)（移行前計測の履歴）、[`build-profile/`](../build-profile/)。 |
| REQ-003 | 継続 | 変更した再利用可能な処理・注入境界の回帰検証を続けます。REQ-005 の operation ごとの regression 対応は [`ISS-030`](ISSUES.md) と API 台帳を参照し、実行方法は [`TESTING.md`](TESTING.md) に従います。 |
| REQ-004 | 継続 | `ISS-027` と `build-profile/` の比較記録。 |
| REQ-005 | 進行中 | 認証・分散環境を要する操作と、上流版・起動条件・モデル・拡張に依存する live availability/互換性が未完了です。[`ISS-030`](ISSUES.md) と [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) を参照。 |
| REQ-006 | 完了 | 現行 option の意味・consumer・scope・CLI/INI mapping の監査を完了しました。[CLI_OPTION_INVENTORY.md](CLI_OPTION_INVENTORY.md) と [CLI_DESIGN.md](CLI_DESIGN.md) を参照します。backend の live compatibility は REQ-005 / [ISS-030](ISSUES.md) で追跡します。 |
| REQ-007 | 完了 | `png extract` を削除し、`--macros-enabled` による macro 展開の全体切替を実装・検証しました。 |

REQ-002〜004 は個別の完了 task ではなく、変更や観測に応じて適用する継続要件です。REQ-003 は変更した再利用可能な処理・注入境界ごとに回帰検証へ適用します。測定可能な改善対象や具体的な検証不足が見つかった場合だけ `ISSUES.md` に作業を起票し、通常変更に伴う適用や改善結果は所管資料へ記録します。

## 総作業見積もりと進捗

以下の集計は REQ-005・006 の台帳記載と監査に限ります。第8～16段階は DLL の組み合わせと派生経路を単位に[別途集計](#互換性と完了判定)します。

2026-12-26 時点の数量ベースです。REQ-005 は `BACKEND_WEB_API_COVERAGE.md` の独立した現行 API operation 1件、REQ-006 は現行ソースの公開 CLI option 1件を作業単位とします。coverage 台帳の operation 表には固定 ID を持つ行が553件あり、KC-040、LCP-028、LCP-046 の3行は各 KC-019、LCP-003、LCP-038 と重複する退役行です。表末尾にはさらに LCP-050 と LCP-051 の退役 ID を再利用防止の参照として記録しますが、これらの operation 行はありません。したがって計上対象は現行 API operation 550件と現行 option 346件の合計 **896単位**です。人日換算はせず、各単位の契約調査・実装・回帰根拠を台帳で追跡します。

| 作業領域 | 対象 | 現在の根拠・監査済み | 残り | 進捗 |
| --- | ---: | ---: | ---: | ---: |
| REQ-005 backend API operation の test/evidence 記載 | 550 | 548 | 2 | 99.6 % |
| REQ-006 CLI option の意味・consumer・scope 監査 | 346 | 346 | 0 | 100.0 % |
| 計上作業合計 | 896 | 894 | 2 | 99.8 % |

launcher inventory gate は source option 数、direct Config binding、recognized GTest reference、API ID の一意性、退役重複の除外、および計画集計を照合します。gate の通過だけでは option の意味監査、個別回帰の十分性、backend の live compatibility を保証しません。

未完了事項には、認証・分散環境を要する操作、POSIX runtime、backend/API 版・起動条件・model・extension による可変 availability と未確認 live compatibility があります。これらは単純な option/API 数だけでは完了判定できません。operation の証拠は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md)、課題の直近 action は [`ISSUES.md`](ISSUES.md)、option ごとの根拠は [`CLI_OPTION_INVENTORY.md`](CLI_OPTION_INVENTORY.md)、採択済み方針は [`USER_DECISIONS.md`](USER_DECISIONS.md) を正本とします。

## CLI option 意味監査

REQ-006 の意味監査は consumer、command/backend scope、CLI/INI の受理・拒否境界、default、wire effect を対象とします。option inventory gate と意味監査は別の指標です。採択済み判断は確認待ちに戻さず適用し、判断の正本は [`USER_DECISIONS.md`](USER_DECISIONS.md) とします。backend の live compatibility は [`ISS-030`](ISSUES.md) で追跡します。option ごとの根拠は [`CLI_OPTION_INVENTORY.md`](CLI_OPTION_INVENTORY.md) に記録し、本計画に実装ログを複製しません。


## 役割

本書は要求別の進捗と複数段階の計画を管理し、開発作業の順序を決める正本です。課題ごとの状態・根拠・次アクションは [`ISSUES.md`](ISSUES.md)、REQ-005 の operation ごとの調査・実装状態は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) を正本とします。計画から課題や operation を参照しますが、詳細を複製せず、計画の順序・成果物・exit criteria を示します。

| 情報 | 正本 |
| --- | --- |
| 要求の目的・規範的要件・受け入れ条件 | [`REQUIREMENTS.md`](REQUIREMENTS.md) |
| 要求別の進捗、段階計画、現行段階、計画の実行順 | 本書 |
| 欠陥・リスクの優先度・状態・根拠・次アクション・課題単位の検証 | [`ISSUES.md`](ISSUES.md) |
| ユーザー判断待ちと既決保留の一覧 | [`USER_DECISIONS.md`](USER_DECISIONS.md) |
| REQ-005 の API route/operation、版・availability、実装/専用テスト対応 | [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) |
| マクロの製品方針・判定ゲート・現在段階 | [`MACRO_STRATEGY.md`](MACRO_STRATEGY.md) |
| 退役した parser 実験の履歴 | [`MACRO_PARSER_REDEVELOPMENT.md`](MACRO_PARSER_REDEVELOPMENT.md) |
| 実装・調査で再利用する観測、根拠、採否 | [`DEVELOPMENT_KNOWLEDGE.md`](DEVELOPMENT_KNOWLEDGE.md) |
| 現行の実装仕様、CLI、設定、構成 | [`SPECIFICATION.md`](SPECIFICATION.md) |
| CLI の将来 command/option 設計 | [CLI_DESIGN.md](CLI_DESIGN.md) |
| build 性能測定方法と比較結果 | [`../build-profile/README.md`](../build-profile/README.md) |
| curl との製品境界・差別化方針 | [`CURL_POSITIONING.md`](CURL_POSITIONING.md) |
