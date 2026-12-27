# Hermit の作業規則

## 基本方針

- 依頼に必要な変更だけを行い、ユーザーの既存変更を保護します。通常の可逆な実装判断、資料同期、検証範囲の選択は自律して進めます。
- 宣言的要求の正本は [REQUIREMENTS.md](docs/REQUIREMENTS.md) です。ユーザーの明示指示なしに要求の追加・変更・削除・再解釈、受け入れ条件や公開契約、外部操作の意味の変更を行いません。要求と実装・資料の矛盾は記録し、安全に独立して進められる作業を続けます。
- 製品動作やその test・資料を扱う前に [USER_DECISIONS.md](docs/USER_DECISIONS.md) で共通原則と対象機能に関係する採択済み判断を検索し、適用します。反映状態によらず既決判断を維持し、新たな判断が必要な事項だけを同資料へ集約します。回答後は所管資料も同期します。既決の保留は再開指示を待ちます。
- 無断の telemetry を導入しません。個人情報、ローカル環境固有の path、認証情報をソース・資料・ログ・生成物・コミットメッセージに残しません。診断には例外本文、HTTP body、prompt、生成内容、利用者指定の変数名・値・path を記録しません。ローカル生成物は `.gitignore` で管理し、依頼のない生成物や環境設定をコミットしません。

## 作業手順

1. 差分と対象箇所から調べ、関連要求、課題、実装を照合します。通常の検索では build tree、生成物、vendored source を除外します。
2. セッションをまたぐ作業や依存関係の管理が必要な作業は [DEVELOPMENT_PLAN.md](docs/DEVELOPMENT_PLAN.md) に目的・成果・依存順・完了条件・検証ゲートを定めます。再開時は現行段階、直近結果、阻害要因から次の作業を選びます。単独で完結する変更に計画表は不要です。
3. 現行段階の阻害要因と受け入れに必要な課題を解決します。その他は [ISSUES.md](docs/ISSUES.md) に記録し、優先度だけで計画を並べ替えません。課題解決の依頼では対象の状態・根拠・直近検証を確認します。全体監査は依頼または変更影響が全体に及ぶ場合に限ります。
4. 実装と所管資料を同期して検証し、最後に差分全体をレビューします。依頼との一致、責務、複雑さ、回帰、資料の整合を確認します。

## 実装規則

- [CODE_STYLE.md](docs/CODE_STYLE.md) に従い、既存の責務境界と公開 ABI を保ちます。新しい production source は集約用の `Hermit/Hermit.hpp` を経由せず担当 header を直接 include します。依存整理には [hermit-dependency-organization](.agents/skills/hermit-dependency-organization/SKILL.md) を使います。
- [CLI_DESIGN.md](docs/CLI_DESIGN.md) と対象 backend の公式契約に従います。上流の未指定時の継承・既定値は field 省略で保ち、適用外・無効・結果を捨てる指定や競合は可能な限り処理前に拒否します。生成データは stdout、診断は stderr に分離し、終了状態と例外表示は UDEC-036 に従います。
- macro の範囲と廃止済み構文は [MACRO_STRATEGY.md](docs/MACRO_STRATEGY.md)、有効・無効時の動作は [SPECIFICATION.md](docs/SPECIFICATION.md) に従います。機能削除は影響を記録してユーザー判断に従います。
- 競合比較の依頼では、利用シナリオ別に差、利点への影響、代替案、採否、検証根拠を計画へ記録します。完了前に残差を再調査し、見送り理由と再評価条件を示します。実測・公開資料・静的確認・未検証を区別します。

## 資料管理

[資料案内](docs/README.md)、[表記規則](docs/DOCUMENTATION_CONVENTIONS.md)、[固定 ID](docs/IDENTIFIERS.md) に従います。事実は所管資料に一度記録し、他では要約とリンクを使います。課題の状態・根拠・次の一手・最新検証は課題台帳、節目の詳細は [ISSUE_HISTORY.md](docs/ISSUE_HISTORY.md) に置きます。

| 変更対象 | 同期先・確認事項 |
| --- | --- |
| 公開動作、CLI、設定、backend、macro、入出力 | 利用に必要な情報を [SPECIFICATION.md](docs/SPECIFICATION.md) に集約。設計は CLI_DESIGN、登録は CLI_OPTION_INVENTORY、API 対応は BACKEND_WEB_API_COVERAGE に反映 |
| 導入手順・代表例・機能の入口 | 日英 README の粒度を揃え、README・TUTORIAL から利用条件は仕様書へ案内 |
| 内部構成、責務、header、build 設定 | [DEVELOPMENT_REFERENCE.md](docs/DEVELOPMENT_REFERENCE.md)。外部依存変更時は CMakeLists.txt、両 platform の bootstrap、DEPENDENCIES.md、導入条件を照合 |
| DLL 公開 header・操作・管理 action | [CPP_LIBRARY.md](docs/CPP_LIBRARY.md)、DLL_API_REFERENCE、DLL_OPERATION_GUIDE、Doxygen、該当する生成元と参照表を同期。schema は DLL_BACKEND_CONTRACTS、互換性は DLL_COMPATIBILITY に反映 |
| 検証手順、計測、エージェント規範 | [TESTING.md](docs/TESTING.md) と関連スキル、build 計測は [専用資料](build-profile/README.md)、規範変更は本書も同期 |

資料変更後は変更節と直接影響する参照先を実装・test・設定に照らし、用語、重複、矛盾、リンクを確認します。構成変更時は対象文書全体と目次・見出し階層を、表の列変更時は全行の対応を確認します。

## Build・test

- 現行対象は Windows x64/MSYS2/GCC です。非 Windows の環境準備・実測は ISS-040 の再開指示まで行いません。CMakeLists.txt を正本とし、Make/CMake/CTest/compiler は project launcher 経由で起動します。
- [hermit-build-test](.agents/skills/hermit-build-test/SKILL.md) と [TESTING.md](docs/TESTING.md) に従い、変更の影響から関連 test と必須 gate を選びます。範囲を絞れないコード変更は全体検証へ広げます。検証記録は参考情報です。
- 初回実行から必要な権限を含め、[承認範囲](docs/APPROVED_COMMANDS.md) と環境の判断に従います。長時間・並列処理は会話に紐づく session で終了状態まで確認します。
- 資料は `scripts/check-markdown.ps1` で表とローカルリンクを検査し、見出しリンクも確認します。完了前に `git diff --check`、コミット前に個人 path・メールアドレスの混入確認を行います。

## 作業再開と検証結果の確認

- 計画の再開時は [開発計画](docs/DEVELOPMENT_PLAN.md) の対象段階と [課題台帳](docs/ISSUES.md) の次アクションを確認します。対象機能の判断は [採択済み判断](docs/USER_DECISIONS.md) から検索します。
- 変更範囲の検証候補は `scripts/plan-validation.ps1 -Phase Edit` と `-Phase Final` で確認します。検証記録の対象・条件が一致する場合に証拠を参照し、今回必要な gate を実行します。
- SDK の操作調査には [SDK ガイド](library/SDK_GUIDE.md) と配布契約を使います。操作選択と通信前検証の例は `library/examples/discover_operations.cjs` と `library/examples/validate_request.cjs` にあります。
- SDK の入力検証は `library/validate.cjs`、DLL の要求処理は `library/hermit_library.cpp` と `library/operation_dispatch.cpp` を起点に調べます。CLI と backend の実装対応は [開発リファレンス](docs/DEVELOPMENT_REFERENCE.md) を参照します。

## 報告

成果、実施した検証と結果、未実施範囲、残課題を簡潔に報告します。検証が阻害された場合は確認できた原因と影響を記録し、独立した確認を続けます。未実施の検証を成功扱いしません。
