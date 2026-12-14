# 開発計画

## 役割

本書は要求別の進捗と横断的な作業順を管理します。個別課題の次アクションは [`ISSUES.md`](ISSUES.md)、REQ-005 の operation ごとの調査・実装状態は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) を正本とします。以下は両台帳の詳細を複製せず、作業の進行順と完了判定を示します。

| 情報 | 正本 |
| --- | --- |
| 要求の目的・規範的要件・受け入れ条件 | [`REQUIREMENTS.md`](REQUIREMENTS.md) |
| 要求別の進捗と要求横断の作業順 | 本書 |
| 課題の優先度・状態・証拠・直近の次アクション・課題単位の検証 | [`ISSUES.md`](ISSUES.md) |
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

詳細な日付付き実装ログは本計画書から削除し、課題単位の進捗・解決履歴は [`ISSUE_HISTORY.md`](ISSUE_HISTORY.md) へ移しました。現行の要求状態・直近の次アクションは [`ISSUES.md`](ISSUES.md)、backend operation の対応は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md)、再利用する技術的根拠は [`DEVELOPMENT_KNOWLEDGE.md`](DEVELOPMENT_KNOWLEDGE.md) を参照してください。過去の実装経緯がこれらの正本に記録されていない場合は、必要な判断材料に限って該当する正本へ追記し、時系列ログを復元しません。

## 実行順

1. **Windows で解消可能な課題から進める:** [`ISS-048`](ISSUES.md#iss-048) の例外・logging 横断改善は完了。続いて [`ISS-030`](ISSUES.md#iss-030) に従い、主要タスクを代表する backend live smoke を、対象 server/version/model が利用できる経路に限って実施する。2026-12-14 の作業環境では対応 backend server process を確認できなかったため live smoke は未実施。適切な chain-valid fixture が利用できる場合は [`ISS-042`](ISSUES.md#iss-042) の Windows WSS trusted-handshake を検証する。workspace scan で fixture を確認できなかったため現時点では未実施。server、model、fixture が用意できない範囲は未検証として残し、通常の CI を外部 server や OS trust store の変更に依存させない。非 Windows の実機検証は [`ISS-040`](ISSUES.md#iss-040) に従い無期限保留とし、ユーザーの明示的な再開指示まで開始しない。REQ-005 の作業結果は coverage 台帳へ記録する。それ以外はユーザーの最新指示、または `ISSUES.md` の最優先・保留中でない次アクションに従う。
2. **API inventory を保守する:** 作業量と対応付けの現在値は「総作業見積もりと進捗」と coverage 台帳を参照します。既知 operation を再度列挙する作業は作らず、upstream 資料・版・実 server route などに新しい根拠が生じた範囲だけ coverage 台帳を更新します。
3. **新たな operation gap を解決する:** 以後の調査で未実装 operation または operation 固有 regression の不足が見つかった場合は、`ISS-030` の一件の次アクションを更新して対応します。generic request forwarding だけでは operation 固有の対応済みとしません。保留中の vLLM Responses API は再開指示まで実装対象に戻しません。
4. **各変更を検証・同期する:** Windows x64 launcher で Makefile/CMake差分buildと、影響範囲に対応する module/case test を実施する。影響範囲を限定できない場合は全 test target を選ぶ。公開 CLI・設定・backend 動作は `SPECIFICATION.md` と所管の CLI 台帳へ同期し、内部責務の変更は `DEVELOPMENT_REFERENCE.md` へ反映する。README は導入手順・代表例・利用機能の入口に影響するときに更新する。検証する platform は「現在の platform 対象」と ISS-040 に従います。
5. **可変 API を確認する:** 適切な server/version/model/extension 環境が利用できる場合に限り、起動 flag、custom route、streaming、WebSocket などの availability と互換性を確認します。実 server smoke test と loopback contract test を区別し、利用できない環境の確認を架空の作業キューにせず、未確認範囲として記録します。
6. **完了を判定する:** REQ-005 の対象 operation 全件に公式根拠・契約・実装・専用回帰 test があり、可変条件を説明できることを確認する。保留中の operation を含め未対応・未検証が残る間は要求を完了にしない。

この順序は要求の優先度や受け入れ条件を変更しません。直近の一作業は課題台帳、operation ごとの詳細作業は API 台帳から選び、計画と台帳に同じ作業リストを二重管理しないでください。

## 更新ルール

- 要求本文を変更せず、進捗のみを本書で更新します。
- issue の状態と一つの直近アクションは `ISSUES.md`、API operation の次の棚卸しと個別対応は coverage 台帳で更新します。
- macro/parser の判断・詳細は各専門資料、技術上の観測は `DEVELOPMENT_KNOWLEDGE.md`、現行実装仕様は `SPECIFICATION.md` に記録します。
- 資料を更新した後は、他資料の要約が正本と矛盾していないこと、同じ履歴や作業キューを複製していないことを確認します。
