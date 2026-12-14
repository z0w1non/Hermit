# 開発計画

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

同じ事実が複数資料に必要な場合は、正本以外では短い要約とリンクだけを置きます。食い違いを見つけた場合は正本を基準に修正し、要求本文の解釈が変わる場合はユーザーの指示を待ちます。

## 段階計画の立案と実行

複数段階、依存関係、複数の検証ゲートを持つ作業では、着手前に本書へ計画を立て、実行中はその現行段階から次の作業を選びます。単独で完結する小変更に計画表を作る必要はありません。

計画には目的と期待する成果、対象範囲、完了条件を記録します。段階ごとに成果物、前提・依存関係、完了を判定する検証ゲート、状態を記載します。状態は `未着手`、`進行中`、`保留`、`完了` を使います。段階は独立して検証可能なまとまりにし、編集単位ごとの細かな task list は作りません。前回の試行結果と外部 blocker は該当段階へ記録します。

各段階の検証ゲートを満たしたら完了にし、依存関係を確認して次段階へ進みます。課題の優先度は計画を自動的に並べ替えません。新たに見つかった issue は現行段階を阻害するか、成果の受け入れに必須かを判定し、該当する場合だけ現在段階へ取り込みます。それ以外の issue は [`ISSUES.md`](ISSUES.md) へ記録し、計画の順序は維持します。課題表に登録されていない計画上の実装作業も実行できます。

新しい根拠、解消不能な依存、ユーザーの明示的な範囲変更で計画変更が必要になった場合は、本書の段階・順序・完了条件を更新し、理由と影響を記します。ユーザー承認済み要求の完了条件や製品方針を、計画変更だけで改変しません。段階ごとの進捗は節目で更新し、詳細な作業履歴は [`ISSUE_HISTORY.md`](ISSUE_HISTORY.md) など所管資料へ記録します。

計画の記録は目的・成果・範囲・完了条件を冒頭に置き、段階表には少なくとも「段階」「成果物」「依存・開始条件」「検証ゲート」「状態」を含めます。現行段階と次の作業を明示し、計画を課題一覧や作業履歴へ複製しません。

## 現在の platform 対象

現在の開発・検証対象は Windows x64/MSYS2/GCC です。Linux/macOS の adapter、bootstrap、CI 定義は repository に保持しますが、非 Windows 環境を用意する見込みがないというユーザー指示により、実機 build/runtime 検証を無期限保留とします。非 Windows toolchain の導入や検証再開は明示的な再開指示を待ち、未実施の platform を対応済みと扱いません。詳細な状態は [`ISS-040`](ISSUES.md#未解決課題) に記録します。

## 要求別の進捗

| 要求 | 状態 | 参照先 |
| --- | --- | --- |
| REQ-001 | 開発手順へ反映済み | 要求の権限・開発規則はルート [`AGENTS.md`](../AGENTS.md)。 |
| REQ-002 | 継続 | [`ISS-027`](ISSUES.md)、[`PARSER_TEMPLATE_BOUNDARY.md`](PARSER_TEMPLATE_BOUNDARY.md)（移行前計測の履歴）、[`build-profile/`](../build-profile/)。 |
| REQ-003 | 継続 | 変更した再利用可能な処理・注入境界の回帰検証を続けます。REQ-005 の operation ごとの regression 対応は [`ISS-030`](ISSUES.md) と API 台帳を参照し、実行方法は [`TESTING.md`](TESTING.md) に従います。 |
| REQ-004 | 継続 | `ISS-027` と `build-profile/` の比較記録。 |
| REQ-005 | 進行中 | ユーザー指示による保留 operation と、上流版・起動条件・モデル・拡張に依存する live availability/互換性が未完了です。[`ISS-030`](ISSUES.md) と [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) を参照。 |
| REQ-006 | 完了 | 現行 option の意味・consumer・scope・CLI/INI mapping の監査を完了しました。[CLI_OPTION_INVENTORY.md](CLI_OPTION_INVENTORY.md) と [CLI_DESIGN.md](CLI_DESIGN.md) を参照します。backend の live compatibility は REQ-005 / [ISS-030](ISSUES.md) で追跡します。 |
| REQ-007 | 完了 | `png extract` を削除し、`--macros-enabled` による macro 展開の全体切替を実装・検証しました。 |

REQ-002〜004 は個別の完了 task ではなく、変更や観測に応じて適用する継続要件です。REQ-003 は変更した再利用可能な処理・注入境界ごとに回帰検証へ適用します。測定可能な改善対象や具体的な検証不足が見つかった場合だけ `ISSUES.md` に作業を起票し、通常変更に伴う適用や改善結果は所管資料へ記録します。

## 総作業見積もりと進捗

2026-12-13 時点の数量ベースです。REQ-005 は `BACKEND_WEB_API_COVERAGE.md` の独立した現行 API operation 1件、REQ-006 は現行ソースの公開 CLI option 1件を作業単位とします。coverage 台帳の operation 表には固定 ID を持つ行が545件あり、KC-040、LCP-028、LCP-046 の3行は各 KC-019、LCP-003、LCP-038 と重複する退役行です。表末尾にはさらに LCP-050 と LCP-051 の退役 ID を再利用防止の参照として記録しますが、これらの operation 行はありません。したがって計上対象は現行 API operation 542件と現行 option 340件の合計 **882単位**です。人日換算はせず、各単位の契約調査・実装・回帰根拠を台帳で追跡します。

| 作業領域 | 対象 | 現在の根拠・監査済み | 残り | 進捗 |
| --- | ---: | ---: | ---: | ---: |
| REQ-005 backend API operation の test/evidence 記載 | 542 | 539 | 3 | 99.4 % |
| REQ-006 CLI option の意味・consumer・scope 監査 | 340 | 340 | 0 | 100.0 % |
| 計上作業合計 | 882 | 879 | 3 | 99.7 % |

launcher inventory gate は source option 数、direct Config binding、recognized GTest reference、API ID の一意性、退役重複の除外、および計画集計を照合します。gate の通過だけでは option の意味監査、個別回帰の十分性、backend の live compatibility を保証しません。

未完了事項には、指示により保留中の vLLM Responses API、UDEC-033 の trusted WSS test fixture、backend/API 版・起動条件・model・extension による可変 availability と未確認 live compatibility があります。これらは単純な option/API 数だけでは完了判定できません。operation の証拠は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md)、課題の直近 action は [`ISSUES.md`](ISSUES.md)、option ごとの根拠は [`CLI_OPTION_INVENTORY.md`](CLI_OPTION_INVENTORY.md)、採択済み方針は [`USER_DECISIONS.md`](USER_DECISIONS.md) を正本とします。

## CLI option 意味監査

REQ-006 の意味監査は consumer、command/backend scope、CLI/INI の受理・拒否境界、default、wire effect を対象とします。option inventory gate と意味監査は別の指標です。採択済み判断は確認待ちに戻さず適用し、判断の正本は [`USER_DECISIONS.md`](USER_DECISIONS.md) とします。backend の live compatibility は [`ISS-030`](ISSUES.md) で追跡します。option ごとの根拠は [`CLI_OPTION_INVENTORY.md`](CLI_OPTION_INVENTORY.md) に記録し、本計画に実装ログを複製しません。

## 方針

- リファクタリングや命名変更では、Hermit の機能の維持・縮小・削除を backend 統合への寄与、利用価値、保守負荷、移行影響から判断します。backend API の網羅性は REQ-005 に従います。製品価値の判断は [`MACRO_STRATEGY.md`](MACRO_STRATEGY.md) と [`CURL_POSITIONING.md`](CURL_POSITIONING.md) を参照してください。
- backend API は公式 route/schema/availability を確認し、共通 option は意味・範囲・既定値が一致する場合だけ導入します。operation coverage の正本は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) です。
- 反復buildはMakefileの差分compileとcacheを活用し、検出論理 thread 数の整数半分−1（最低1 job）の並列上限を守ります。性能測定は `ISS-027` と [`build-profile/README.md`](../build-profile/README.md) を参照します。

## 履歴の扱い

詳細な日付付き実装ログは本計画書から削除し、課題単位の進捗・解決履歴は [`ISSUE_HISTORY.md`](ISSUE_HISTORY.md) へ移しました。課題ごとの状態と次アクションは [`ISSUES.md`](ISSUES.md)、backend operation の対応は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md)、再利用する技術的根拠は [`DEVELOPMENT_KNOWLEDGE.md`](DEVELOPMENT_KNOWLEDGE.md) を参照してください。過去の実装経緯がこれらの正本に記録されていない場合は、必要な判断材料に限って該当する正本へ追記し、時系列ログを復元しません。

## 現行計画: 資料品質改善

**目的:** repository の Markdown 資料を所管する正本と新しい AGENTS.md 規範に照らして監査し、利用者・保守者が目的の情報へ到達でき、正本間の記述が矛盾せず、Markdown 構造と参照が壊れていない状態にする。

**完了条件:** 全ての repository 管理下 Markdown を対象に、責務・正本・重複、現行実装との整合、利用者と開発者の読み順、内部リンク、見出し・表・コード fence を確認する。根拠のある改善点を所管資料へ反映し、変更した正本と直接参照文書を再監査する。検証可能な静的 gate が通り、残る非対応環境・外部 server・upstream 可変性などは所管資料に未確認範囲として正確に記載され、追加の資料変更を要する既知事項がないこと。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 資料構成と読者導線 | 資料一覧、各資料の正本・読者・リンクを整合 | 現在の AGENTS.md、USER_DECISIONS.md、既存資料ガイド | 全資料を一覧化し、内部リンク・役割重複・README/TUTORIAL の規範適合を確認 | 完了（32 Markdown の local link、table/fence 構造を監査） |
| 2. 利用者向け資料 | README、TUTORIAL、SPECIFICATION の読み順・情報粒度・現行挙動 | 段階1の責務境界 | 現行 CLI/source と照合し、代表操作から完全な仕様へ迷わず進めること | 完了 |
| 3. 開発・管理資料 | plan、issues/history、decisions、development reference と専門資料の責務・状態整合 | 段階1の正本一覧 | 採択済み判断を維持し、現行状態・履歴・次作業の二重管理や矛盾を除く | 完了 |
| 4. API/option 台帳と全体再監査 | coverage/option inventory、残る専門資料、全 Markdown の構造・参照 | 段階2・3の責務確定 | 各台帳を source/test に照合し、ローカルリンク、表列数、コード fence、正本間参照を再検査 | 完了 |

現行計画の全段階が完了しました。repository 管理下 Markdown 32件について、local link、見出し anchor、Markdown table の列数、code fence の対を確認し、欠落リンク・表構造・fence の不整合はありませんでした。日本語版・英語版 README は導入、代表例、利用者向け参照に範囲を揃え、TUTORIAL の Ollama 接続・設定・出力説明を source/test と照合しました。SPECIFICATION の長大な説明を話題単位に分け、option/API の適用範囲と wire mapping を利用者向けに記述し、内部実装・inventory への参照を除去して `chat-Completions` の誤記を修正しました。開発・管理資料では正本と履歴の役割を確認し、ISS-042 の更新日を状態メモの直近調査日に合わせました。API 台帳は545 ID 行のうち退役重複3件を分離し、542 operation（対応証拠539、保留3）を確認しました。option 台帳の現行数は340件です。変更資料全体と静的構造を再確認しました。

## 既存計画: Windows 検証

**目的:** Windows x64/MSYS2/GCC で例外・logging の安全性を固め、実環境を用意できる範囲で backend と WSS の代表経路を検証します。

**完了条件:** ISS-048 は回帰 test と資料同期を終えて完了。ISS-030 は server/version/model が利用できる場合に代表 live smoke の条件・結果を coverage 台帳へ記録します。ISS-042 は chain-valid fixture が利用できる場合に Windows の trusted WSS handshake を確認します。fixture や server を用意できない部分は未検証のまま記録し、通常 CI を外部 server や trust store 変更へ依存させません。POSIX 実測は ISS-040 の無期限保留、vLLM Responses API 3 operation は再開指示待ちを維持します。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. Exception/logging 安全性 | 例外分類、固定診断、安全な logging と回帰 | なし | CLI/runtime/backend 回帰、仕様・開発資料同期 | 完了（[ISS-048](ISSUES.md#iss-048)） |
| 2. Backend live smoke | 主要 task を代表する経路の実環境記録 | 対象 server、version、対応 model が利用可能 | route、起動条件、結果を秘匿情報なしで coverage 台帳へ記録 | 保留（2026-12-14 に server process を確認できず） |
| 3. Windows WSS trusted handshake | 既定 trust path での TLS/WSS 成功確認 | chain-valid fixture が既に利用可能 | WinHTTP handshake 成功を確認し、OS trust store を変更しない | 保留（workspace に fixture を確認できず） |
| 4. POSIX build/runtime | Linux/macOS 実機検証 | ユーザーの明示的な再開指示と環境 | build、test、runtime の実測を記録 | 保留（[ISS-040](ISSUES.md#iss-040)） |

段階2と3は相互に依存しないため、必要条件が揃った方から実行できます。現在はいずれも環境条件がなく、開始可能な次段階はありません。条件が変わった場合は該当段階から再開します。

## 継続的な実行規則

- **API inventory を保守する:** 作業量と対応付けの現在値は「総作業見積もりと進捗」と coverage 台帳を参照します。既知 operation を再度列挙せず、upstream 資料・版・実 server route などに新しい根拠が生じた範囲だけ coverage 台帳を更新します。
- **新たな operation gap を解決する:** 調査で未実装 operation または operation 固有 regression の不足を見つけたら、まず現行段階の受け入れに必須か、段階を阻害するかを判定します。必須の作業は計画へ取り込み、独立した欠陥は `ISS-030` で追跡します。generic request forwarding だけでは operation 固有の対応済みとしません。保留中の vLLM Responses API は再開指示まで実装対象に戻しません。
- **各段階を検証・同期する:** Windows x64 launcher で Makefile/CMake 差分 build と影響範囲に対応する module/case test を実施し、影響範囲を限定できない場合は全 test target を選びます。公開 CLI・設定・backend 動作は `SPECIFICATION.md` と所管の CLI 台帳へ、内部責務は `DEVELOPMENT_REFERENCE.md` へ同期します。README は導入手順・代表例・利用機能の入口に影響するときに更新します。検証する platform は ISS-040 に従います。
- **可変 API を確認する:** 適切な server/version/model/extension が利用できる場合に限り、起動 flag、custom route、streaming、WebSocket などの availability と互換性を確認します。実 server smoke と loopback contract test を区別し、利用できない環境に作業を仮定しません。
- **要求を完了判定する:** REQ-005 の対象 operation 全件に公式根拠・契約・実装・専用回帰 test があり、可変条件を説明できることを確認します。保留中の operation を含め未対応・未検証が残る間は要求を完了にしません。

## 更新ルール

- 要求本文・受け入れ条件を変更せず、計画の成果・段階・根拠・進捗を本書で更新します。
- issue の状態と一つの直近アクションは `ISSUES.md`、API operation の次の棚卸しと個別対応は coverage 台帳で更新します。
- macro/parser の判断・詳細は各専門資料、技術上の観測は `DEVELOPMENT_KNOWLEDGE.md`、現行実装仕様は `SPECIFICATION.md` に記録します。
- 資料を更新した後は、他資料の要約が正本と矛盾していないこと、同じ履歴や作業キューを複製していないことを確認します。
