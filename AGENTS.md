# AGENTS.md

この文書は、Hermit の作業を行うエージェント向けの変更・検証・資料管理規範です。資料の全体案内は [`docs/README.md`](docs/README.md)、利用に必要な製品仕様は [`docs/SPECIFICATION.md`](docs/SPECIFICATION.md)、内部構成は [`docs/DEVELOPMENT_REFERENCE.md`](docs/DEVELOPMENT_REFERENCE.md)、C++ の書式は [`docs/CODE_STYLE.md`](docs/CODE_STYLE.md) を正本とします。

## 作業の進め方

- 依頼の範囲に必要な実装、要求、課題、関連資料を確認し、目的に必要な変更だけを行います。複数段階や依存関係がある作業では `docs/DEVELOPMENT_PLAN.md` に目的・完了条件・段階・依存・検証ゲートを定め、計画の現行段階から実行対象を選びます。前回の試行結果と未解決 blocker を計画へ反映します。独立した小変更には形式的な計画や無関係な全体調査を課しません。
- 要求の目的・受け入れ条件、外部操作の意味を変える判断は、明示的なユーザー指示なしに行いません。通常の可逆な実装判断、資料更新、検証範囲の選択は自律して進めます。
- 変更完了前に差分全体をレビューし、依頼との一致、設計と責務、不要な複雑さ、回帰、必要な資料同期を確認します。検証は要件とリスクに応じて選び、実施結果と未実施項目を区別して報告します。実行していない検証を成功扱いしません。
- toolchain や権限のため検証できない場合は、事実と影響を記録し、独立して進められる静的レビューや資料整合を続けます。過去に承認経由でのみ成功した操作は、次回から必要権限を最初の実行に含めます。作業の再開方法は環境と platform の実行判断に従います。

- 対象 path の差分と検索結果から調査し、巨大な資料は必要な節を取得します。通常検索では build tree・生成物・vendored source を除外します。全文が必要なレビューは維持し、再開時は現行段階、差分、検証結果、残作業を短く確認します。
- 大量の build/test 出力には `-Compact` を使えます。失敗時は必要な診断を取得し、出力を抑えて原因を見失わないようにします。検証記録の一致は参考情報で、必要な検証を省略する根拠にしません。
## 実装上の制約

- C++ の命名・初期化・include・Windows API・JSON 規則は [`docs/CODE_STYLE.md`](docs/CODE_STYLE.md) に従います。公開 command/backend/option の意味、名前、適用範囲は [`docs/CLI_DESIGN.md`](docs/CLI_DESIGN.md) に従います。
- 機能は既存の責務境界に合わせ、疎結合、高凝集、情報隠蔽、循環依存の回避を優先します。`Hermit/Hermit.hpp` は互換・集約用入口とし、新しい production source は担当機能の header を直接 include します。依存整理を行う場合は [`hermit-dependency-organization`](.agents/skills/hermit-dependency-organization/SKILL.md) を使い、対象領域と隣接する責務を一度再走査します。追加変更の利益が確認できなくなった時点で止め、別領域の改善候補は独立して優先度を判断します。
- include 削減、opaque type、Pimpl、型消去、template の明示的 instantiation、実装 TU 分割は、依存範囲や差分 build の改善が見込め、ABI・runtime 契約を維持できる箇所で選択します。手法の採用自体を目標にせず、不要な抽象化や分割は行いません。具体的な規則は [`docs/CODE_STYLE.md`](docs/CODE_STYLE.md) に従います。
- 外部依存を追加・更新する場合は [`CMakeLists.txt`](CMakeLists.txt)、[`bootstrap-toolchain.ps1`](bootstrap-toolchain.ps1)、[`bootstrap-posix-toolchain.sh`](bootstrap-posix-toolchain.sh) の package 検出・導入設定、および [`docs/DEPENDENCIES.md`](docs/DEPENDENCIES.md) を確認します。
- 公開 macro は式 placeholder grammar と既存 runtime context を中心に扱います。制御構文と statement parser は廃止済みで、再導入しません。公開機能の構成は固定せず、backend 統合への寄与、利用価値、保守負荷、移行影響を見直します。個別機能の削除は目的と影響を所管資料へ記録し、ユーザーの判断に従います。詳細は [`docs/MACRO_STRATEGY.md`](docs/MACRO_STRATEGY.md) を参照します。無断 telemetry は導入しません。
- macro 展開は既定で有効とし、`--macros-enabled false` または同名 INI option で全体を無効化できます。無効時は placeholder を含む文字列を保持し、式や macro 関数を評価しません。
- CLI の既定値・wire effect・併用制約は対象 backend の公式 API/guide を基準にし、Hermit 独自の挙動が異なる場合は上流契約へ合わせます。backend 間で仕様が異なる場合は、情報損失や意図しない副作用を防ぐ安全側の共通動作を選び、適用外・競合入力を明示的に拒否します。根拠不足や安全な選択肢が複数ある場合だけ [`docs/USER_DECISIONS.md`](docs/USER_DECISIONS.md) で確認します。詳細は [`docs/CLI_DESIGN.md`](docs/CLI_DESIGN.md) を参照します。
- [`docs/USER_DECISIONS.md`](docs/USER_DECISIONS.md) の「採択済み判断」は継続適用する製品方針です。製品動作、CLI/backend option、API request、またはその test・資料を調査/変更する作業では、計画前に同資料を開き、対象範囲に関係する採択済み判断を特定します。表の状態は実装・test・資料への反映状況だけを示し、判断の適用を保留・任意化しません。実装、レビュー、test、資料更新では特定した判断を一貫して適用し、所管する正本と回帰根拠へ反映します。既決判断を再確認待ちに戻したり独自に再解釈したりせず、ユーザーが明示的に方針変更を指示した場合だけ更新します。特に、上流が定義する未指定時の server default/inheritance は field を省略し、効果がない・結果を捨てる・競合する指定は可能なら処理前に拒否し、生成データは stdout、diagnostic/logging は stderr に分離します。test のために OS trust store など外部状態を変更しません。
- 例外境界では CLI usage/configuration error を終了状態2、既知の runtime error を1、予期しない例外と内部 logic error を70、成功を0に分類します。CLI parse 中の変換例外は usage error として2へ分類し、内部 logic error は70を維持します。最終例外表示は logger 初期化状態によらず分類付きで stderr に一度出し、任意の `what()`、server error body、未解析入力、利用者指定値をそのまま表示しません。未知 option は診断に必要な option 名だけ表示できます。file log や診断ログへ例外本文、prompt、生成内容、HTTP body、credential、利用者指定の変数名・値・path を記録しません。log file 初期化失敗時は警告し、stderr logging へ fallback します。公開動作は UDEC-036 と [`docs/SPECIFICATION.md`](docs/SPECIFICATION.md)、実装責務は [`docs/DEVELOPMENT_REFERENCE.md`](docs/DEVELOPMENT_REFERENCE.md) を参照します。
- 生成物やローカル環境設定を依頼なくコミット対象に含めません。
- ユーザー名、ホームディレクトリ、メールアドレス、マシン名、ローカル SDK/tool 配置、認証情報など開発者の個人情報をソース・資料・ログ・生成物・コミットメッセージへ記録しません。診断ログは Git 管理外へ置くか、個人情報を置換します。新しいローカル生成物は `.gitignore` で管理し、commit 前には `git diff --check` と個人 path・email の検索を行います。

## 要求・計画・課題

- 宣言的要求の正本は [`docs/REQUIREMENTS.md`](docs/REQUIREMENTS.md) です。ユーザーが明示的に追加・変更・削除を指示しない限り、要求本文を新設・改変・削除・再解釈しません。観測された課題や改善案は要求へ加えず、課題・計画・技術資料へ記録します。
- 複数段階の開発継続・要求実現では、関連要求と `docs/DEVELOPMENT_PLAN.md` の現行段階・依存・直近結果を確認し、その段階の成果物と完了条件に沿って作業します。`docs/ISSUES.md` は個別の欠陥・リスク・阻害要因を追跡する台帳であり、課題の優先度や新規 issue の発見だけを理由に計画の順序を変えません。現在段階を阻害する課題または受け入れ条件に必要な課題は解決し、その他は計画の順序を保って記録します。課題解決を直接依頼された場合は対象 issue の状態・根拠・直近検証を確認します。全課題の再棚卸しは全体監査の依頼時または変更影響が全体へ及ぶ場合に限ります。要求、計画、課題、実装が食い違う場合は矛盾を記録し、要求を勝手に変えず、安全に独立して進められる作業を継続します。
- 段階計画の目的・順序・成果物・依存・完了条件・現行段階は [`docs/DEVELOPMENT_PLAN.md`](docs/DEVELOPMENT_PLAN.md)、課題ごとの状態・優先度・根拠・次 action・最新検証は [`docs/ISSUES.md`](docs/ISSUES.md)、課題単位の詳細履歴は [`docs/ISSUE_HISTORY.md`](docs/ISSUE_HISTORY.md) を正本にします。計画項目から issue を参照しても、同じ作業一覧や履歴を二重管理しません。
- 競合との差異縮小では、比較先の利用シナリオごとに現状、差、Hermit の利点への影響、採否、代替手段、検証根拠を計画へ記録します。実装項目の完了や回帰 test の成功だけで差異最小化の達成を判定しません。見送りは具体的な不利益と再評価条件を示し、安全な代替案も検討します。
- 差異最小化の goal を完了する前に、残差を再調査し、有益で実現可能な改善が未処理でないことを確認します。実測・公開資料・静的確認を区別し、未確認を解消済みにしません。根拠不足の項目は未検証として残し、必要な検証または独立して進められる改善を続けます。
- 固定 ID の形式と参照規則は [`docs/IDENTIFIERS.md`](docs/IDENTIFIERS.md) に従います。表の並べ替えを理由に既存 ID を変更・再利用しません。
- 新しいユーザー判断が必要な事項は [`docs/USER_DECISIONS.md`](docs/USER_DECISIONS.md) に集約します。同資料の採択済み判断は上記の作業開始時確認に従って適用します。既に明示された判断や再開指示待ちの保留と、新規の確認待ちを区別し、回答後は同資料と所管する正本を更新します。

## 技術資料の同期

- DLL 公開 header・operation の変更では `docs/DLL_API_REFERENCE.md`、`docs/DLL_OPERATION_GUIDE.md`、`docs/CPP_LIBRARY.md` と Doxygen コメントを同期します。利用例の変更は Windows test でコンパイルし、生成設定は `library/Doxyfile` を正本とします。
- DLL operation の変更では `tools/generate_dll_operation_reference.cjs` の契約説明と `docs/CPP_LIBRARY.md` の対応表を更新し、生成後に `node tools/generate_dll_operation_reference.cjs --check` を実行します。
- DLL 管理 action は `tools/generate_dll_actions.cjs` と `docs/DLL_ACTION_REFERENCE.md` を同期し、`node tools/check_dll_documentation.cjs` で生成物、リンク、表、JSON を検査します。backend の schema 参照と互換性の変更はそれぞれ `docs/DLL_BACKEND_CONTRACTS.md`、`docs/DLL_COMPATIBILITY.md` を更新します。

- 公開 CLI、設定、backend の動作、macro、入出力の変更では `docs/SPECIFICATION.md` を実装に同期し、Hermit の利用に必要な現行情報を同資料内で完結させます。README は利用者が導入して最初の操作へ進むための案内に限定し、短い代表例と次に参照する資料を示します。変更が導入手順・代表的な利用例・利用可能機能の入口へ影響する場合に限り README を更新します。個別 option の全一覧、既定値・値域、併用制約、backend API の wire effect、細かな例外や技術的根拠は README に追記せず、`docs/SPECIFICATION.md`、`docs/CLI_DESIGN.md`、`docs/CLI_OPTION_INVENTORY.md`、`docs/BACKEND_WEB_API_COVERAGE.md` の各正本へ記載して README からリンクします。README は option ごとの仕様同期に使いません。日本語版と英語版は同じ利用目的・情報の粒度に保ちます。利用者向け README/TUTORIAL は操作や適用条件を `docs/SPECIFICATION.md` へ案内し、開発用の option/API inventory を利用資料の参照先にしません。CLI の設計判断は `docs/CLI_DESIGN.md`、登録・binding の一覧は `docs/CLI_OPTION_INVENTORY.md` を更新します。
- 内部ファイル構成、実装責務、公開 C++ API の構造、header dependency、build target/configuration の変更では `docs/DEVELOPMENT_REFERENCE.md` を更新します。依存関係・復元方法・前提条件の変更では CMake と toolchain bootstrap の package 設定および `docs/DEPENDENCIES.md` を更新し、利用者の導入条件や操作が変わる場合は `docs/SPECIFICATION.md` と README も同期します。
- build/test 手順や検証方法の変更では [`docs/TESTING.md`](docs/TESTING.md) と関連する `.agents/skills/` を同期します。build profiling は [`build-profile/README.md`](build-profile/README.md) を正本にします。raw artifact は ignored `build-profile-output/` に置き、最新の計測結果を記録した後は最新版を構成する出力だけを残して古い生成 tree/log を可能な限り削除します。計測中の出力と最後に完了した結果は新しい計測が完了・記録されるまで保持し、履歴の根拠は README の条件・結果に残します。
- 技術資料の正本・役割の案内は `docs/README.md`、日付・単位・状態・検証記録・見出し・表・文章の表記は [`docs/DOCUMENTATION_CONVENTIONS.md`](docs/DOCUMENTATION_CONVENTIONS.md) に従います。
- 資料を変更した後は差分だけで済ませず、変更対象文書全体と直接影響する参照先を読み直し、見出し階層、目次、用語・文体、内容の重複・矛盾、内部リンクを照合します。Markdown table は見出し・区切り・各データ行の列数が一致することを確認し、セル中の `|`（inline code 内を含む）は `\|` として escape します。各データ行を物理1行に収め、同じ表の行間に空行を挟まず、単独 `|` や次行へはみ出したセルを残しません。表の列構成を変更した場合は、全行の意味と列対応を読み直します。
- 資料変更の静的確認では `git diff --check` と対象文書の Markdown table 列数・ローカルリンクを確認します。対象の正本と関連資料の記述を実装・test・project configuration と照合し、実行していない検証を成功扱いしません。
- 方針、対象範囲、実装・資料・検証手順に関するエージェント規範を変更した場合は、本 `AGENTS.md` も同じ変更で同期します。

## Build と test

- 関連 test の候補は `scripts/plan-validation.ps1 -Phase Edit` で取得できます。実際の変更と照合し、必要な gate を実行します。完了時は `-Phase Final` も参照します。


- 現在の開発・検証対象は Windows x64/MSYS2/GCC です。非 Windows 環境の用意と実測は無期限保留とし、再開指示まで POSIX toolchain を導入せず、未検証の build/runtime を対応済みと扱いません。状態は [`docs/DEVELOPMENT_PLAN.md`](docs/DEVELOPMENT_PLAN.md) と [`docs/ISSUES.md`](docs/ISSUES.md) を参照します。
- `CMakeLists.txt` が build configuration の正本です。Make/CMake/CTest/compiler は project launcher 経由で起動します。launcher が invocation ごとに toolchain を選ぶため、session 開始時の `toolchain-info` は不要です。toolchain の導入・更新後または path/version の診断時だけ実行します。target 選択と復旧手順は [`docs/TESTING.md`](docs/TESTING.md) を参照します。
- option/API 台帳または作業見積もりを変更した場合は `check-cli-option-inventory` を実行します。`ExceptionSafeMain` の HTTP dispatch condition または handler を変更した場合は `check-runtime-dispatch` を実行します。現行 launcher と gate の詳細は [`docs/TESTING.md`](docs/TESTING.md) にあります。
- Windows build/test/check/smoke を始める前に、必要な MSYS2、project-local write、loopback、runtime file access 権限を特定し、許可を初回 invocation に含めます。platform の承認判断と失敗時の再開方法は実行環境に従い、確認できた blocker と影響を報告します。詳細は [`docs/TESTING.md`](docs/TESTING.md)、恒久許可の範囲は [`docs/APPROVED_COMMANDS.md`](docs/APPROVED_COMMANDS.md) を参照します。
- build の並列数、差分 build の計測と clean build の選択、Windows runtime DLL の扱い、MSYS2 起動失敗の診断は [`docs/TESTING.md`](docs/TESTING.md) に集約します。失敗が発生した場合は終了状態と確認できた原因・影響だけを課題または専門資料へ記録します。
- 長時間・並列の build/test は chat に紐づく console/PTY session で実行し、終了コードと最新出力を確認します。切断された非表示 process を放置しません。

## 会話中の参照 ID

goal が設定されている間は、作業案・質問・回答候補を含め、対話用の参照 ID（`PLAN-NNN`、`Q-NNN`、`A-NNN`）を付けません。goal が設定されていない場合に限り、選択肢を提示するときはこれらの ID を任意で付けられます。同じ応答内で接頭辞ごとに `001` から振り直し、永続的な資料 ID として登録しません。単純な質問や報告には、goal の有無にかかわらず形式的な選択肢や ID を付けません。
