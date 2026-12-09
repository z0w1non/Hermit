# 資料ガイド

Hermit の資料を目的別に案内します。内容の正本がある資料は、他の文書へ詳細を重複して記載せず、相互リンクで参照します。`AGENTS.md` はエージェント向け作業規範、`CODE_STYLE.md` は C++ の実装規約、`SPECIFICATION.md` は現行実装の技術事実を扱います。

各資料の正本範囲は下表のとおりです。REQ-005 の upstream operation inventory と Hermit の対応・未対応状態は coverage 台帳だけで管理します。README は利用方法と例、SPECIFICATION は現行 CLI と実装の技術仕様、CLI option 資料は option の登録・意味・適用範囲を扱い、API operation の状態表を複製しません。

## 開発方針・要求・課題

| 資料 | 役割 |
| --- | --- |
| [DEVELOPMENT_PLAN.md](DEVELOPMENT_PLAN.md) | 要求ごとの進捗と横断的な工程順。個別課題の次作業は管理しません。 |
| [REQUIREMENTS.md](REQUIREMENTS.md) | ユーザー承認済み要求の規範的本文のみ。状態は開発計画で管理します。 |
| [ISSUES.md](ISSUES.md) | 課題ごとの優先度、状態、根拠、直近の一手、課題単位の最新検証。API operation の schema/status や実装履歴は複製せず、coverage 台帳を参照します。 |
| [SPECIFICATION.md](SPECIFICATION.md) | 現行 CLI と実装の技術仕様、ファイル構成、依存関係。backend API の網羅性・operation 状態は管理しません。 |
| [CLI_DESIGN.md](CLI_DESIGN.md) | 全 backend の command/option を統合する規範、共有範囲、命名、移行方針。API option の意味・適用範囲を扱い、upstream operation inventory は管理しません。 |
| [CODE_STYLE.md](CODE_STYLE.md) | C++ naming、初期化、include、Windows API、JSON の実装規約。エージェント向け適用指示はルート `AGENTS.md` にあります。 |
| [DEPENDENCIES.md](DEPENDENCIES.md) | Hermit's MIT license reference and build/runtime dependency inventory. |
| [../THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md) | Bundled third-party source notices and notices required when redistributing external runtime dependencies. |
| [TESTING.md](TESTING.md) | Makefile/CTest test targets and change-impact selection guide. |
| [APPROVED_COMMANDS.md](APPROVED_COMMANDS.md) | 恒久的に許可するコマンド prefix、その目的と実行範囲。単発許可・阻害履歴は記録しません。 |
| [DOCUMENTATION_CONVENTIONS.md](DOCUMENTATION_CONVENTIONS.md) | 資料の日付・単位・状態・検証結果をそろえる共通規約。 |
| [CLI_OPTION_INVENTORY.md](CLI_OPTION_INVENTORY.md) | 現行 option 登録宣言、source group、config binding、option consumer の照合表。option の意味・scope は CLI_DESIGN、登録網羅の監査課題は ISS-038 を参照します。 |
| [../README.md](../README.md) | 利用者向けの導入、command の使い方と実行例。API operation の対応状態は要約しません。 |
| [README/en/README.md](README/en/README.md) | 英語版の利用者向け導入と基本的な使い方。日本語版と公開 CLI の説明を同期します。 |
| [../AGENTS.md](../AGENTS.md) | エージェント向けの作業・検証・資料同期規範と各正本への案内。製品仕様、要求本文、詳細な C++ 規約は管理しません。 |

## 専門台帳・方針・知見

| 資料 | 役割 |
| --- | --- |
| [BACKEND_WEB_API_COVERAGE.md](BACKEND_WEB_API_COVERAGE.md) | REQ-005 の唯一の operation inventory。upstream 根拠、method/path、入出力、version/availability、Hermit 実装・専用 test と各 operation の状態を管理します。総合進捗や要求横断の優先順位は管理しません。 |
| [MACRO_STRATEGY.md](MACRO_STRATEGY.md) | 公開マクロの製品方針、判定ゲート、マクロ戦略内の現在地・次の判断。parser 実験の履歴は管理しません。 |
| [MACRO_PARSER_REDEVELOPMENT.md](MACRO_PARSER_REDEVELOPMENT.md) | parser stage の仕様・状態と公開/実験 grammar の境界。試行ごとの技術根拠は開発知見台帳を参照します。 |
| [PARSER_TEMPLATE_BOUNDARY.md](PARSER_TEMPLATE_BOUNDARY.md) | parser/visitor のテンプレート境界分割と計測結果。 |
| [DEVELOPMENT_KNOWLEDGE.md](DEVELOPMENT_KNOWLEDGE.md) | 再利用可能な技術上の観測・根拠・採否。課題の状態や次作業は管理しません。 |
| [IDENTIFIERS.md](IDENTIFIERS.md) | 資料間で参照する固定 ID の規則と台帳。 |
| [../build-profile/README.md](../build-profile/README.md) | ビルド計測の手順、比較結果、関連ログの案内。 |
| [../.agents/skills/hermit-build-test/SKILL.md](../.agents/skills/hermit-build-test/SKILL.md) | CMake/Makefile のビルドと、依頼された場合の Google Test 実行手順。 |

## 更新の流れ

- 要求への追加・変更は、ユーザーの明示的な指示に基づいて [REQUIREMENTS.md](REQUIREMENTS.md) を更新します。
- 要求横断の進捗・工程は [DEVELOPMENT_PLAN.md](DEVELOPMENT_PLAN.md)、各課題の状態・直近作業は [ISSUES.md](ISSUES.md) に記録します。実装記録を更新する際は、両方に同じ作業履歴を書かず、各々の役割に必要な情報だけを記載します。
- 公開 CLI、設定、入出力の変更時は [../README.md](../README.md) と [SPECIFICATION.md](SPECIFICATION.md) を実装に合わせて更新します。
- C++ naming、formatting、initialization、include、JSON 規約の変更は [CODE_STYLE.md](CODE_STYLE.md) を更新し、適用規範を [../AGENTS.md](../AGENTS.md) に同期します。
- API の operation inventory・対応状態は [BACKEND_WEB_API_COVERAGE.md](BACKEND_WEB_API_COVERAGE.md) を唯一の正本とし、README・SPECIFICATION・ISSUES では必要な利用説明・実装仕様・課題状態だけを記し、operation 表や進捗履歴を複製しません。計測の再現可能な結果は `build-profile/` の資料を正本として維持します。
