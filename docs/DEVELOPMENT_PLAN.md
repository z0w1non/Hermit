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

現在の開発・検証対象は Windows x64/MSYS2/GCC です。Linux/macOS の adapter、bootstrap、CI 定義は repository に保持しますが、非 Windows 環境を用意する見込みがないというユーザー指示により、実機 build/runtime 検証を無期限保留とします。非 Windows toolchain の導入や検証再開は明示的な再開指示を待ち、未実施の platform を対応済みと扱いません。詳細な状態は [`ISS-040`](ISSUES.md#iss-040) に記録します。

## 要求別の進捗

| 要求 | 状態 | 参照先 |
| --- | --- | --- |
| REQ-001 | 開発手順へ反映済み | 要求の権限・開発規則はルート [`AGENTS.md`](../AGENTS.md)。 |
| REQ-002 | 継続 | [`ISS-027`](ISSUES.md)、[`PARSER_TEMPLATE_BOUNDARY.md`](PARSER_TEMPLATE_BOUNDARY.md)（移行前計測の履歴）、[`build-profile/`](../build-profile/)。 |
| REQ-003 | 継続 | `ISS-030` のtest coverage課題と [`TESTING.md`](TESTING.md) の影響module選択。 |
| REQ-004 | 継続 | `ISS-027` と `build-profile/` の比較記録。 |
| REQ-005 | 進行中 | API operation 544件中541件を対応・test evidenceへ反映（99.4%）。vLLM Responses APIの3件は指示により保留。上流版・起動条件・モデル・拡張による live availability/互換性は未確認。[`ISS-030`](ISSUES.md) と [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) を参照。 |
| REQ-006 | 完了 | 現行公開 option 340件の意味・consumer・scope・CLI/INI mapping を監査・台帳化し、適用外 option の拒否と共通/provider operation の scope を同期済みです。[CLI_OPTION_INVENTORY.md](CLI_OPTION_INVENTORY.md) と [CLI_DESIGN.md](CLI_DESIGN.md) を参照します。backend の live compatibility は REQ-005 / [ISS-030](ISSUES.md) で追跡します。 |
| REQ-007 | 完了 | `png extract` を削除し、`--macros-enabled` による macro 展開の全体切替を実装・検証しました。 |

## 総作業見積もりと進捗

2026-12-12 時点の数量ベースです。REQ-005 は `BACKEND_WEB_API_COVERAGE.md` の独立した現行 API operation 1件、REQ-006 は現行ソースの公開 CLI option 1件を作業単位とします。coverage 台帳には固定 ID が545件ありますが、KC-040 は KC-019 の退役重複行として保持する履歴参照であり、独立機能ではないため計上から除外します。現行 API operation 544件と現行 option 340件の合計 **884単位**を対象にします。人日換算はせず、各単位の契約調査・実装・回帰根拠を台帳で追跡します。

| 作業領域 | 対象 | 現在の根拠・監査済み | 残り | 進捗 |
| --- | ---: | ---: | ---: | ---: |
| REQ-005 backend API operation の test/evidence 記載 | 544 | 541 | 3 | 99.4% |
| REQ-006 CLI option の意味・consumer・scope 監査 | 340 | 340 | 0 | 100.0% |
| 計上作業合計 | 884 | 881 | 3 | 99.7% |

単位ベースの進捗は881/884（99.7%）です。coverage 台帳には固定 ID が545件ありますが、退役済み重複の KC-040 を除いた現行 operation 544件のうち541件に実装/evidence があり、残り3件はユーザー指示で保留中の vLLM Responses API（VLLM-003/094/095）です。現行公開 option の意味監査340/340件（REQ-006 完了）を加算しています。launcher の inventory gate は現行ソース340 options、266 direct Config bindings、680 recognized GTest references、API ID 一意性、退役重複の除外、および backend API operation と CLI option の計画集計を照合します。gate 通過は意味監査、個別回帰の十分性、backend の live compatibility を保証しません。

未完了事項には、ユーザー指示で保留中の vLLM Responses API operation 3件、UDEC-033 の trusted WSS test fixture、backend/API 版・起動条件・model・extension による可変 availability と未確認 live compatibility が含まれます。現行 option の意味監査に未監査 option はありません。これらの未完了事項は単純な option 数だけでは完了判定できません。operation の証拠は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md)、option ごとの根拠と直近 action は [`ISSUES.md`](ISSUES.md) および [`CLI_OPTION_INVENTORY.md`](CLI_OPTION_INVENTORY.md)、採択済み方針は [`USER_DECISIONS.md`](USER_DECISIONS.md) を正本とします。

## CLI option 意味監査

REQ-006 は現行ソースの公開 option 340件を母数として consumer、command/backend scope、CLI/INI の受理・拒否境界、default、wire effect を監査します。現在の台帳集計は340件完了、未監査 option はありません。option inventory gate と意味監査は別の指標です。採択済み判断は確認待ちに戻さず適用し、判断の正本は [`USER_DECISIONS.md`](USER_DECISIONS.md) とします。backend の live compatibility は [`ISS-030`](ISSUES.md) で追跡します。option ごとの根拠は [`CLI_OPTION_INVENTORY.md`](CLI_OPTION_INVENTORY.md) に記録し、本計画に実装ログを複製しません。

## 方針

- リファクタリングや命名変更では、Hermit機能の維持・縮小・削除をbackend統合への寄与、利用価値、保守負荷、移行影響から判断します。backend APIの網羅性はREQ-005に従います。製品価値の判断は [`MACRO_STRATEGY.md`](MACRO_STRATEGY.md) と [`CURL_POSITIONING.md`](CURL_POSITIONING.md) を参照してください。
- backend APIは公式route/schema/availabilityを確認し、共通optionは意味・範囲・既定値が一致する場合だけ導入します。operation coverage の正本は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) です。
- Windows x64/MSYS2/GCC を現在の build/test 対象とします。Linux/macOS の source・CI は保持しますが、実行環境の用意と実測は無期限保留です。POSIX の再開条件と残る確認は `ISS-040` に記録し、未検証 platform の対応完了を主張しません。
- 反復buildはMakefileの差分compileとcacheを活用し、検出論理 thread 数の整数半分−1（最低1 job）の並列上限を守ります。性能測定は `ISS-027` と [`build-profile/README.md`](../build-profile/README.md) を参照します。

## 履歴の扱い

詳細な日付付き実装ログは本計画書から削除しました。現行の要求状態・直近の次アクションは [`ISSUES.md`](ISSUES.md)、backend operation の対応は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md)、再利用する技術的根拠は [`DEVELOPMENT_KNOWLEDGE.md`](DEVELOPMENT_KNOWLEDGE.md) を参照してください。過去の実装経緯がこれらの正本に記録されていない場合は、必要な判断材料に限って該当する正本へ追記し、時系列ログを復元しません。

## 実行順

1. **直近の作業を選ぶ:** ユーザーの最新の指示を優先し、`ISS-030` と coverage 台帳から backend API gap または runtime availability の作業を選ぶ。結果は対応する正本へ記録する。
2. **inventory を進める:** 次の backend・operation 群は coverage 台帳の operation 行から選び、優先順と一つの直近 action は ISS-030 に記録する。各行に公式根拠、版、method/path、入力・出力、availability を記録する。
3. **不足 operation を実装する:** coverage 台帳で専用 regression test が不足する operation と、版・起動設定・拡張で未確認の範囲を一群ずつ選び、`ISS-030` の次アクションを更新する。汎用 request forwarding のみでは operation 固有の対応済みとしない。
4. **各変更を検証・同期する:** Windows x64 launcher で Makefile/CMake差分buildと、影響範囲に対応する module/case test を実施する。影響範囲を限定できない場合は全 test target を選ぶ。公開 CLI や責務が変わるときは README と仕様書も同期する。POSIX 実行は ISS-040 の無期限保留を維持する。
5. **可変 API を閉じる:** 上流版、起動 flag、モデル、extension/custom route、streaming、WebSocket ごとに提供条件と未検証範囲を記録する。実 server smoke test と loopback contract test の結果を区別する。
6. **完了を判定する:** REQ-005 の対象 operation 全件に公式根拠・契約・実装・専用回帰 test があり、可変条件を説明できることを確認する。保留中の operation を含め未対応・未検証が残る間は要求を完了にしない。

この順序は要求の優先度や受け入れ条件を変更しません。直近の一作業は課題台帳、operation ごとの詳細作業は API 台帳から選び、計画と台帳に同じ作業リストを二重管理しないでください。

## 更新ルール

- 要求本文を変更せず、進捗のみを本書で更新します。
- issue の状態と一つの直近アクションは `ISSUES.md`、API operation の次の棚卸しと個別対応は coverage 台帳で更新します。
- macro/parser の判断・詳細は各専門資料、技術上の観測は `DEVELOPMENT_KNOWLEDGE.md`、現行実装仕様は `SPECIFICATION.md` に記録します。
- 資料を更新した後は、他資料の要約が正本と矛盾していないこと、同じ履歴や作業キューを複製していないことを確認します。
