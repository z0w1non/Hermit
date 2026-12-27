# 資料ガイド

Hermit の資料を目的別に案内します。内容の正本がある資料は、他の文書へ詳細を重複して記載せず、相互リンクで参照します。README は導入と最初の操作に必要な代表例・案内に限り、網羅的な option 仕様や backend 固有の技術詳細を載せません。`SPECIFICATION.md` は Hermit を利用するための完全な製品仕様、`DEVELOPMENT_REFERENCE.md` は内部構成を保守する開発者向け資料です。`AGENTS.md` はエージェント向け作業規範、`CODE_STYLE.md` は C++ の実装規約を扱います。

各資料の正本範囲は下表のとおりです。REQ-005 の upstream operation inventory と Hermit の対応・未対応状態は coverage 台帳だけで管理します。README は利用方法と例、SPECIFICATION は CLI から利用するための製品仕様、DEVELOPMENT_REFERENCE はソース構成・内部責務・依存関係を扱います。CLI option 資料は option の登録・意味・適用範囲を扱い、API operation の状態表を複製しません。

## 利用者向け情報と現行仕様

| 資料 | 役割 |
| --- | --- |
| [../README.md](../README.md) | 利用者向けの導入、最初の操作、代表的な command 例と資料への案内。option reference や API 契約は掲載しません。 |
| [README/en/README.md](README/en/README.md) | 英語版の導入と基本的な使い方。日本語版と用途・情報の粒度を同期します。 |
| [TUTORIAL.md](TUTORIAL.md) | Ollama を使った最初の接続確認、テキスト生成、prompt file、反復、INI 設定の手順。 |
| [WORKFLOW_TUTORIAL.md](WORKFLOW_TUTORIAL.md) | 同じ入力を使った backend の切り替えと失敗時の確認。 |
| [MEDIA_WORKFLOW_TUTORIAL.md](MEDIA_WORKFLOW_TUTORIAL.md) | 文章から画像・音声を生成し、失敗した工程だけ再開する手順。 |
| [GENERATION_EVALUATION.md](GENERATION_EVALUATION.md) | 保存済み生成結果の比較と非同期生成の追跡手順。 |
| [SPECIFICATION.md](SPECIFICATION.md) | Hermit の利用に必要な command、option、設定、backend、macro、入出力、エラーの完全な現行仕様。 |
| [CPP_LIBRARY.md](CPP_LIBRARY.md) | C++ から共有ライブラリを読み込み、backend を利用するための API 仕様。 |
| [DLL_API_REFERENCE.md](DLL_API_REFERENCE.md) | C ABI と C++ wrapper の関数、field、所有権、callback の利用契約。 |
| [DLL_OPERATION_GUIDE.md](DLL_OPERATION_GUIDE.md) | DLL の生成、streaming、メディア、管理操作と障害診断。 |
| [DLL_EXAMPLES.md](DLL_EXAMPLES.md) | C/C++ 実行例の build、入力集、loopback 検証。 |
| [DLL_EXAMPLE_INDEX.md](DLL_EXAMPLE_INDEX.md) | operation、backend、管理 action のサンプル索引。 |
| [DLL_OPERATION_REFERENCE.md](DLL_OPERATION_REFERENCE.md) | DLL operation の backend 対応と入出力の生成リファレンス。 |
| [DLL_ACTION_REFERENCE.md](DLL_ACTION_REFERENCE.md) | ComfyUI と Stable Diffusion の管理 action 契約。 |
| [DLL_MODEL_ACTIONS.md](DLL_MODEL_ACTIONS.md) | モデル、LoRA、server 管理の action 入力。 |
| [DLL_BACKEND_CONTRACTS.md](DLL_BACKEND_CONTRACTS.md) | backend の公式 schema と版・起動条件の参照先。 |
| [DLL_COMPATIBILITY.md](DLL_COMPATIBILITY.md) | ABI の検査、保証範囲、DLL 更新と移行手順。 |
| [DLL_QUICKSTART.md](DLL_QUICKSTART.md) | C++ consumer の導入、CMake 設定、最初の呼出し。 |
| [DEPENDENCIES.md](DEPENDENCIES.md) | build・実行時依存とライセンスの一覧。 |
| [../THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md) | 同梱ソースの表示と、外部 runtime 依存を再配布するときに必要な notice。 |

## 要求・開発管理

| 資料 | 役割 |
| --- | --- |
| [REQUIREMENTS.md](REQUIREMENTS.md) | ユーザー承認済み要求の規範的本文。 |
| [DEVELOPMENT_PLAN.md](DEVELOPMENT_PLAN.md) | 現行段階、次の作業、依存順、検証ゲート、要求別の進捗の正本。 |
| [SCENARIO_EVALUATION.md](SCENARIO_EVALUATION.md) | CLI・SDK と直接 HTTP の利用シナリオ比較条件、再現手順、測定範囲。 |
| [LIVE_BACKEND_GUIDE.md](LIVE_BACKEND_GUIDE.md) | project-local の実 backend 環境の保存場所、再利用、検証手順と結果。 |
| [DEVELOPMENT_PLAN_HISTORY.md](DEVELOPMENT_PLAN_HISTORY.md) | 過去の計画、採否の根拠、当時の検証結果。 |
| [ISSUES.md](ISSUES.md) | 欠陥・リスク・阻害要因の優先度、状態、根拠、次アクション、最新検証。 |
| [ISSUE_HISTORY.md](ISSUE_HISTORY.md) | 課題単位の詳細な進捗・解決履歴。現在の状態は `ISSUES.md` を参照します。 |
| [USER_DECISIONS.md](USER_DECISIONS.md) | 仕様・要求の確定にユーザー判断が必要な項目と、既決保留の再開条件。 |
| [DEVELOPMENT_KNOWLEDGE.md](DEVELOPMENT_KNOWLEDGE.md) | 再利用可能な技術上の観測、根拠、採否。 |
| [MACRO_STRATEGY.md](MACRO_STRATEGY.md) | 公開マクロの製品方針と現行の機能境界。 |
| [CURL_POSITIONING.md](CURL_POSITIONING.md) | curl と Hermit の製品境界・差別化方針。 |

## API・CLI 設計と台帳

| 資料 | 役割 |
| --- | --- |
| [CLI_DESIGN.md](CLI_DESIGN.md) | command/option の共有範囲、命名、適用範囲、移行方針。 |
| [BACKEND_INTEGRATION_WORKFLOW.md](BACKEND_INTEGRATION_WORKFLOW.md) | backend 操作の追加・更新、上流差分、障害再現と効果測定の開発手順。 |
| [BACKEND_WEB_API_COVERAGE.md](BACKEND_WEB_API_COVERAGE.md) | REQ-005 の唯一の upstream operation inventory と、Hermit の実装・test 対応状況。 |
| [CLI_OPTION_INVENTORY.md](CLI_OPTION_INVENTORY.md) | option の登録、source group、config binding、consumer の照合表。設計上の意味と scope は `CLI_DESIGN.md` にあります。 |
| [IDENTIFIERS.md](IDENTIFIERS.md) | 資料間で使う固定 ID の形式と参照規則。 |

## 開発・検証手順

| 資料 | 役割 |
| --- | --- |
| [../AGENTS.md](../AGENTS.md) | エージェント向けの変更、検証、資料同期規範と正本への案内。 |
| [DEVELOPMENT_REFERENCE.md](DEVELOPMENT_REFERENCE.md) | 内部ファイル構成、実装責務、header dependency、build target の開発者向け構成資料。 |
| [CODE_STYLE.md](CODE_STYLE.md) | C++ の命名、初期化、include、Windows API、JSON 規約。 |
| [TESTING.md](TESTING.md) | Toolchain launcher、test target、変更影響に応じた検証方法。 |
| [APPROVED_COMMANDS.md](APPROVED_COMMANDS.md) | 恒久許可コマンドの prefix、目的、実行範囲。 |
| [DOCUMENTATION_CONVENTIONS.md](DOCUMENTATION_CONVENTIONS.md) | 日付、単位、状態、検証記録の共通表記。 |
| [../.agents/skills/hermit-build-test/SKILL.md](../.agents/skills/hermit-build-test/SKILL.md) | Build/test の実行案内。細部は `TESTING.md` を参照します。 |
| [../.agents/skills/hermit-dependency-organization/SKILL.md](../.agents/skills/hermit-dependency-organization/SKILL.md) | C++ の責務分割と依存整理の手順。 |
| [../.agents/skills/hermit-unit-test-expansion/SKILL.md](../.agents/skills/hermit-unit-test-expansion/SKILL.md) | Google Test の追加と更新の手順。 |
| [../.agents/skills/hermit-issue-resolution/SKILL.md](../.agents/skills/hermit-issue-resolution/SKILL.md) | 課題の調査・解決と、段階計画との連携方法。 |

## 専門資料・計測

| 資料 | 役割 |
| --- | --- |
| [MACRO_PARSER_REDEVELOPMENT.md](MACRO_PARSER_REDEVELOPMENT.md) | 廃止した statement grammar 実験の記録と現行式 grammar との境界。 |
| [PARSER_TEMPLATE_BOUNDARY.md](PARSER_TEMPLATE_BOUNDARY.md) | parser/visitor のテンプレート境界分割と計測結果。 |
| [../build-profile/README.md](../build-profile/README.md) | ビルド計測の手順、比較結果、関連ログの案内。 |

## 更新の流れ

- 要求への追加・変更は、ユーザーの明示的な指示に基づいて [REQUIREMENTS.md](REQUIREMENTS.md) を更新します。
- セッションをまたぐ作業や依存関係の管理が必要な作業の順序と現行段階は [DEVELOPMENT_PLAN.md](DEVELOPMENT_PLAN.md)、個別の欠陥・リスク・阻害要因は [ISSUES.md](ISSUES.md) に記録します。計画の順序は課題優先度だけでは変えず、実装記録を両資料に重複させません。
- 公開 CLI、設定、backend の動作、macro、入出力の変更時は [SPECIFICATION.md](SPECIFICATION.md) を実装に合わせて更新し、利用者が使うための情報をそこで完結させます。内部ファイル構成、実装責務、header dependency、build target の変更は [DEVELOPMENT_REFERENCE.md](DEVELOPMENT_REFERENCE.md) を更新します。導入手順・代表例・利用機能の入口が変わる場合に README を更新します。個別 option の仕様詳細は所管する正本に記載し、README には説明を複製せずリンクします。
- C++ naming、formatting、initialization、include、JSON 規約の変更は [CODE_STYLE.md](CODE_STYLE.md) を更新し、適用規範を [../AGENTS.md](../AGENTS.md) に同期します。
- API の operation inventory・対応状態は [BACKEND_WEB_API_COVERAGE.md](BACKEND_WEB_API_COVERAGE.md) を唯一の正本とし、README・SPECIFICATION・ISSUES では必要な利用説明・実装仕様・課題状態だけを記し、operation 表や進捗履歴を複製しません。計測の再現可能な結果は `build-profile/` の資料を正本として維持します。
