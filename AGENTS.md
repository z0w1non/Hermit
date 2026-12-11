# AGENTS.md

この文書は、Hermit の作業を行うエージェント向けの変更・検証・資料管理規範です。資料の全体案内は [`docs/README.md`](docs/README.md)、現行実装の技術事実は [`docs/SPECIFICATION.md`](docs/SPECIFICATION.md)、C++ の書式は [`docs/CODE_STYLE.md`](docs/CODE_STYLE.md) を正本とします。

## 作業の進め方

- 依頼の範囲に必要な実装、要求、課題、関連資料を確認し、目的に必要な変更だけを行います。複数段階や依存関係がある作業では計画に前回の試行結果と未解決 blocker を反映します。独立した小変更には形式的な計画や無関係な全体調査を課しません。
- 要求の目的・受け入れ条件、外部操作の意味を変える判断は、明示的なユーザー指示なしに行いません。通常の可逆な実装判断、資料更新、検証範囲の選択は自律して進めます。
- 変更完了前に差分全体をレビューし、依頼との一致、設計と責務、不要な複雑さ、回帰、必要な資料同期を確認します。検証は要件とリスクに応じて選び、実施結果と未実施項目を区別して報告します。実行していない検証を成功扱いしません。
- toolchain や権限のため検証できない場合は、事実と影響を記録し、独立して進められる静的レビューや資料整合を続けます。過去に承認経由でのみ成功した操作は、次回から必要権限を最初の実行に含め、制限状態で失敗させてから昇格して同じ操作をやり直す手順にしません。作業の再開方法は環境と platform の実行判断に従います。

## 実装上の制約

- C++ の命名・初期化・include・Windows API・JSON 規則は [`docs/CODE_STYLE.md`](docs/CODE_STYLE.md) に従います。公開 command/backend/option の意味、名前、適用範囲は [`docs/CLI_DESIGN.md`](docs/CLI_DESIGN.md) に従います。
- 機能は既存の責務境界に合わせます。分割・依存整理では疎結合、高凝集、情報隠蔽、循環依存の回避を優先し、変更理由とコンパイル単位を対応させます。`Hermit/Hermit.hpp` は互換・集約用入口とし、新しい production source は担当機能の header を使います。依存整理 skill を使う場合は単一ファイルで完了扱いにせず、利点がなくなるか未解決の阻害を記録するまで再走査します。
- コード変更では人間向けの読みやすさより Codex の変更局所性と差分ビルド時間を優先します。前方宣言、opaque type、Pimpl、型消去、機能別 header、実装 TU の分割、明示的 template instantiation 等を積極的に使い、重い・推移的な include と header 内 template 定義を必要な境界へ閉じ込めます。公開互換入口は維持しつつ production source は最小の担当 header を直接 include します。実行時契約・ABI・必要な診断情報を損なわず、compile-time の効果がある設計を選びます。具体的な規則は [`docs/CODE_STYLE.md`](docs/CODE_STYLE.md) に従います。
- 外部依存を追加・更新する場合は `vcpkg.json` と関連設定、および [`docs/DEPENDENCIES.md`](docs/DEPENDENCIES.md) を確認します。
- 公開 macro は式 placeholder grammar と既存 runtime context の価値を保ちます。制御構文と statement parser は廃止済みで、再導入しません。その他の公開機能の非推奨化・削除は、必要性・利用状況・移行経路・失われる価値を示す計画とユーザーの明示判断を要します。詳細は [`docs/MACRO_STRATEGY.md`](docs/MACRO_STRATEGY.md) を参照します。無断 telemetry は導入しません。
- CLI の既定値・wire effect・併用制約は対象 backend の公式 API/guide を基準にし、Hermit 独自の挙動が異なる場合は上流契約へ合わせます。backend 間で仕様が異なる場合は、情報損失や意図しない副作用を防ぐ安全側の共通動作を選び、適用外・競合入力を明示的に拒否します。根拠不足や安全な選択肢が複数ある場合だけ [`docs/USER_DECISIONS.md`](docs/USER_DECISIONS.md) で確認します。詳細は [`docs/CLI_DESIGN.md`](docs/CLI_DESIGN.md) を参照します。
- [`docs/USER_DECISIONS.md`](docs/USER_DECISIONS.md) の「採択済み判断」は継続適用する製品方針です。製品動作、CLI/backend option、API request、またはその test・資料を調査/変更する作業では、計画前に同資料を開き、対象範囲に関係する採択済み判断を特定します。表の状態は実装・test・資料への反映状況だけを示し、判断の適用を保留・任意化しません。実装、レビュー、test、資料更新では特定した判断を一貫して適用し、所管する正本と回帰根拠へ反映します。既決判断を再確認待ちに戻したり独自に再解釈したりせず、ユーザーが明示的に方針変更を指示した場合だけ更新します。特に、上流が定義する未指定時の server default/inheritance は field を省略し、効果がない・結果を捨てる・競合する指定は可能なら処理前に拒否し、生成データは stdout、diagnostic/logging は stderr に分離します。test のために OS trust store など外部状態を変更しません。
- `third_party/` と `vcpkg_installed/` は閲覧・検索・検証・編集・移動・削除の対象外です。生成物やローカル環境設定を依頼なくコミット対象に含めません。
- ユーザー名、ホームディレクトリ、メールアドレス、マシン名、ローカル SDK/tool 配置、認証情報など開発者の個人情報をソース・資料・ログ・生成物・コミットメッセージへ記録しません。診断ログは Git 管理外へ置くか、個人情報を置換します。新しいローカル生成物は `.gitignore` で管理し、commit 前には `git diff --check` と個人 path・email の検索を行います。

## 要求・計画・課題

- 宣言的要求の正本は [`docs/REQUIREMENTS.md`](docs/REQUIREMENTS.md) です。ユーザーが明示的に追加・変更・削除を指示しない限り、要求本文を新設・改変・削除・再解釈しません。観測された課題や改善案は要求へ加えず、課題・計画・技術資料へ記録します。
- 開発継続・要求実現・課題解決では、関連要求と [`docs/ISSUES.md`](docs/ISSUES.md) の依存・状態・直近検証を確認し、変更範囲、完了条件、必要資料、検証を決めます。全課題の再棚卸しは全体監査の依頼時または変更影響が全体へ及ぶ場合に限ります。要求、課題、実装が食い違う場合は矛盾を記録し、要求を勝手に変えず、安全に独立して進められる作業を継続します。
- 課題ごとの状態・優先度・根拠・次 action・検証結果・解決記録は [`docs/ISSUES.md`](docs/ISSUES.md)、要求横断の進捗と順序は [`docs/DEVELOPMENT_PLAN.md`](docs/DEVELOPMENT_PLAN.md) のみを正本にします。詳細を他資料へ重複させません。
- 固定 ID の形式と参照規則は [`docs/IDENTIFIERS.md`](docs/IDENTIFIERS.md) に従います。表の並べ替えを理由に既存 ID を変更・再利用しません。
- 新しいユーザー判断が必要な事項は [`docs/USER_DECISIONS.md`](docs/USER_DECISIONS.md) に集約します。同資料の採択済み判断は上記の作業開始時確認に従って適用します。既に明示された判断や再開指示待ちの保留と、新規の確認待ちを区別し、回答後は同資料と所管する正本を更新します。

## 技術資料の同期

- 公開 CLI option、設定、実行方法、入出力の変更では `README.md` と `docs/SPECIFICATION.md` を実装に同期します。CLI の設計判断は `docs/CLI_DESIGN.md`、登録・binding の一覧は `docs/CLI_OPTION_INVENTORY.md` を更新します。
- ファイル構成、公開 API、型や関数の責務、header dependency、build configuration の変更では `docs/SPECIFICATION.md` を更新します。依存関係・復元方法・前提条件の変更では manifest、`docs/DEPENDENCIES.md`、README、仕様書も同期します。
- build/test 手順や検証方法の変更では [`docs/TESTING.md`](docs/TESTING.md) と関連する `.agents/skills/` を同期します。build profiling は [`build-profile/README.md`](build-profile/README.md) を正本にします。
- 技術資料の正本・役割の案内は `docs/README.md`、日付・単位・状態・検証記録の表記は [`docs/DOCUMENTATION_CONVENTIONS.md`](docs/DOCUMENTATION_CONVENTIONS.md) に従います。見出しを変更した場合は文書全体の階層と章順を再点検します。
- 資料を変更した後は、変更箇所だけでなく対象記述を実装・test・project configuration と照合し、古い説明や矛盾を残しません。
- 方針、対象範囲、実装・資料・検証手順に関するエージェント規範を変更した場合は、本 `AGENTS.md` も同じ変更で同期します。

## Build と test

- 現在の開発・検証対象は Windows x64/MSYS2/GCC です。Linux/macOS 向けの source、bootstrap、CI 定義は保持しますが、ユーザー指示により非 Windows 環境の用意と実測を無期限保留とします。明示的な再開指示があるまで非 Windows toolchain を導入せず、POSIX build/runtime を現行の対応済み範囲として扱いません。所管は [`docs/DEVELOPMENT_PLAN.md`](docs/DEVELOPMENT_PLAN.md) と [`docs/ISSUES.md`](docs/ISSUES.md) です。
- `CMakeLists.txt` が build configuration の正本です。Make/CMake/CTest/compiler を起動する操作は常に project launcher 経由にし、host PATH の tool を使いません。各 launcher invocation が toolchain を選択するため、作業開始・再開時の単独 `toolchain-info` は不要です。導入・更新後、または path/version の診断時に限り実行します。POSIX bootstrap は必須 package の不足時だけ package manager の更新・導入を行います。手順と target の選び方は [`docs/TESTING.md`](docs/TESTING.md) を参照します。
- `check-cli-option-inventory` は現行 CLI option・直接 Config binding・認識済み test 参照に加え、backend API operation ID の一意性、退役重複行を除いた現行 operation 数、DEVELOPMENT_PLAN の作業単位集計を照合します。option/API 台帳または作業見積もりを変更した場合はこの gate を実行します。
- `ExceptionSafeMain` の HTTP command dispatch condition または handler を変更した場合は、launcher の `check-runtime-dispatch` gate を実行し、全 HTTP handler mode が dispatch condition に含まれることを確認します。
- Windows の build/test/check launcher は bootstrap で MSYS2 を起動する可能性があるため、対象と操作を確定し、必要権限を分類してから最初の invocation を行います。launcher は `require_escalated` で開始し、MSYS2 起動と project workdir 配下の生成 directory 作成・書き込み権限を含めます。test/smoke の対象が loopback を使う場合は、同じ最初の要求と理由に `127.0.0.1` bind/connect を含めます。standalone CLI smoke も loopback や project-local runtime/file access を初回要求へ反映します。Windows で build directory 内の executable を直接起動する場合は、child process の PATH に project-local `.tools/msys64/ucrt64/bin` と `.tools/msys64/usr/bin` を含め、GCC runtime DLL を解決します。runtime DLL を build output にコピーしません。必要権限を初回 invocation に含められない場合は操作を開始しません。通常権限の probe や、権限不足を見込んだ失敗前提の実行を挟みません。初回要求が拒否された場合、または初回実行が権限不足で失敗した場合は停止して報告します。承認 review が拒否した場合も実行経路を変えず停止します。loopback は `127.0.0.1` に限定します。詳細は [`docs/TESTING.md`](docs/TESTING.md)、恒久許可 command の範囲は [`docs/APPROVED_COMMANDS.md`](docs/APPROVED_COMMANDS.md) に従います。
- Makefile の build/test 並列数は検出論理 thread 数の整数半分から1を引いた値を上限にし、最低1 job とします。`BUILD_JOBS` 明示値も同じ上限へ clamp します。例: 16 threads なら最大7 jobs。
- compile-time の確認は同一 build tree の差分 build を反復し、依存範囲と所要時間を記録します。数回の差分 build ごとに clean full build を挟み、累積した変更を統合状態で確認します。変更規模と既存計測を基準に頻度を決め、毎回 full build は行いません。
- MSYS2 bootstrap の起動障害は `docs/TESTING.md` の診断手順に従い、確認した終了状態と影響を `docs/ISSUES.md` または専門資料へ記録します。
- 長時間または並列の処理は console/PTY session を保持し、終了コードと最新出力を確認します。切断された非表示 process を放置しません。未検証の Linux/macOS matrix を対応済みと記載しません。
- skill から build/test を起動するときは、chat に紐づく PTY/console session で実行し、進捗を見られる状態にします。切断された非表示 process として起動しません。

## 会話中の参照 ID

goal が設定されている間は、作業案・質問・回答候補を含め、対話用の参照 ID（`PLAN-NNN`、`Q-NNN`、`A-NNN`）を付けません。goal が設定されていない場合に限り、選択肢を提示するときはこれらの ID を任意で付けられます。同じ応答内で接頭辞ごとに `001` から振り直し、永続的な資料 ID として登録しません。単純な質問や報告には、goal の有無にかかわらず形式的な選択肢や ID を付けません。
