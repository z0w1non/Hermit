# 開発計画

## 役割

本書は要求別の進捗と横断的な作業順を管理します。個別課題の次アクションは [`ISSUES.md`](ISSUES.md)、REQ-005 の operation ごとの調査・実装状態は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) を正本とします。以下は両台帳の詳細を複製せず、作業の進行順と完了判定を示します。

| 情報 | 正本 |
| --- | --- |
| 要求の目的・規範的要件・受け入れ条件 | [`REQUIREMENTS.md`](REQUIREMENTS.md) |
| 要求別の進捗と要求横断の作業順 | 本書 |
| 課題の優先度・状態・証拠・直近の次アクション・課題単位の検証 | [`ISSUES.md`](ISSUES.md) |
| REQ-005 の API route/operation、版・availability、実装/専用テスト対応 | [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) |
| マクロの製品方針・判定ゲート・現在段階 | [`MACRO_STRATEGY.md`](MACRO_STRATEGY.md) |
| parser grammar 段階と公開/実験境界 | [`MACRO_PARSER_REDEVELOPMENT.md`](MACRO_PARSER_REDEVELOPMENT.md) |
| 実装・調査で再利用する観測、根拠、採否 | [`DEVELOPMENT_KNOWLEDGE.md`](DEVELOPMENT_KNOWLEDGE.md) |
| 現行の実装仕様、CLI、設定、構成 | [`SPECIFICATION.md`](SPECIFICATION.md) |
| CLI の将来 command/option 設計 | [CLI_DESIGN.md](CLI_DESIGN.md) |
| build 性能測定方法と比較結果 | [`../build-profile/README.md`](../build-profile/README.md) |
| curl との製品境界・差別化方針 | [`CURL_POSITIONING.md`](CURL_POSITIONING.md) |

同じ事実が複数資料に必要な場合は、正本以外では短い要約とリンクだけを置きます。食い違いを見つけた場合は正本を基準に修正し、要求本文の解釈が変わる場合はユーザーの指示を待ちます。

## 要求別の進捗

| 要求 | 状態 | 参照先 |
| --- | --- | --- |
| REQ-001 | 開発手順へ反映済み | 要求の権限・開発規則はルート [`AGENTS.md`](../AGENTS.md)。 |
| REQ-002 | 継続 | [`ISS-027`](ISSUES.md)、[`PARSER_TEMPLATE_BOUNDARY.md`](PARSER_TEMPLATE_BOUNDARY.md)（移行前計測の履歴）、[`build-profile/`](../build-profile/)。 |
| REQ-003 | 継続 | `ISS-030` のtest coverage課題と [`TESTING.md`](TESTING.md) の影響module選択。 |
| REQ-004 | 継続 | `ISS-027` と `build-profile/` の比較記録。 |
| REQ-005 | 進行中 | [`ISS-030`](ISSUES.md) を参照。vLLM Responses API はユーザー指示により保留中。保留中も対象範囲として記録し、再開指示まで実装しない。 |
| REQ-006 | 進行中 | [ISS-038](ISSUES.md) と [CLI_DESIGN.md](CLI_DESIGN.md) に従って全 option を監査・再編します。現行構文の互換 alias は設けません。 |

## 総作業見積もりと進捗

2026-12-09 時点の数量ベースです。作業単位は、REQ-005 の backend API operation 1件、REQ-006 の公開 CLI option 1件とします。API 台帳は9 backend の operation ごとに根拠・実装・test を追跡し、CLI inventory gate は登録 option・台帳・仕様・test source の対応を機械照合します。

| Backend | API operation | operation に test 根拠を記載 | test 根拠の記載なし |
| --- | ---: | ---: | ---: |
| Text Generation Web UI | 25 | 25 | 0 |
| KoboldCpp | 105 | 105 | 0 |
| Stable Diffusion WebUI | 67 | 67 | 0 |
| Style-Bert-VITS2 | 20 | 20 | 0 |
| ComfyUI | 92 | 87 | 5 |
| LM Studio | 19 | 19 | 0 |
| llama.cpp | 52 | 52 | 0 |
| vLLM（vLLM-Omniを含む） | 114 | 112 | 2 |
| Ollama | 50 | 50 | 0 |
| **合計** | **544** | **537** | **7** |

| CLI option 指標 | 件数 | 判定 |
| --- | ---: | --- |
| source に登録された公開 option | 359 | inventory と仕様の option 名集合が gate で一致 |
| source option の direct Config binding | 288 | 残りは notifier または後段 consumer が読む |
| inventory/API 台帳で認識された GTest 参照 | 597 | option の存在参照だけでは意味上の検証完了を保証しない |

feature-level の進捗率は「API operation の test/evidence 記載537件 + option inventory gate で照合された359件」を、「API operation 544件 + option 359件」で割り、**896 / 903 = 99.2%** とします。KoboldCpp の KC-040 は KC-019 と重複する退役参照なので集計から除外します。coverage 行の source test path または suite-qualified test symbol を数え、escaped table pipe で列位置がずれる行も含めます。これは実装完了率ではなく、数えられる option/feature 単位に対する test/evidence 索引の進捗です。API operation の7件には test symbol/path の記載がなく、残りのリンク有り行も dedicated test の十分性・live server 互換性をこの比率だけでは証明しません。全359 option の意味・consumer・scope 監査と可変 runtime 条件も継続対象です。vLLM Responses API の3 operation はユーザー指示により保留中で、未完了として残します。したがって99.2%を要求合格率や完成率として扱いません。

次の数量上の作業は、7 API operation の test/evidence symbol/path gap を台帳の依存順に解消し、option 359件を consumer/scope/回帰契約の意味監査へ分解して確認状態を付けることです。別の工数単位へ換算する場合も経験的な人日比率は置かず、対象となる option/operation 件数、分類別の実績、追加で確認された runtime 条件を根拠として更新します。詳細な実施順と証拠は [`ISSUES.md`](ISSUES.md) と coverage 台帳に置きます。

## 方針

- リファクタリングや命名変更では、Hermitの既存操作・runtime context連携・利用価値を保ちます。option数やコード量の削減を目的にしません。製品価値の判断は [`MACRO_STRATEGY.md`](MACRO_STRATEGY.md) と [`CURL_POSITIONING.md`](CURL_POSITIONING.md) を参照してください。
- backend APIは公式route/schema/availabilityを確認し、共通optionは意味・範囲・既定値が一致する場合だけ導入します。operation coverage の正本は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) です。
- Windows、Linux、macOS向けにCMake/MakefileとOSS compilerで開発できる構成を維持します。未検証platformの対応完了は主張せず、gapは `ISS-040` で追跡します。
- 反復buildはMakefileの差分compileとcacheを活用し、検出論理 thread 数の整数半分−1（最低1 job）の並列上限を守ります。性能測定は `ISS-027` と [`build-profile/README.md`](../build-profile/README.md) を参照します。

## 履歴の扱い

詳細な日付付き実装ログは本計画書から削除しました。現行の要求状態・直近の次アクションは [`ISSUES.md`](ISSUES.md)、backend operation の対応は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md)、再利用する技術的根拠は [`DEVELOPMENT_KNOWLEDGE.md`](DEVELOPMENT_KNOWLEDGE.md) を参照してください。過去の実装経緯がこれらの正本に記録されていない場合は、必要な判断材料に限って該当する正本へ追記し、時系列ログを復元しません。

## 実行順

1. **直近の作業を選ぶ:** ユーザーの最新の指示を優先し、`ISS-038` のCLI監査または `ISS-030` とcoverage台帳のbackend API gapから、依存関係に沿って次の作業を選ぶ。結果は対応する正本へ記録する。
2. **inventory を進める:** 次の backend・operation 群は coverage 台帳の operation 行から選び、優先順と一つの直近 action は ISS-030 に記録する。各行に公式根拠、版、method/path、入力・出力、availability を記録する。
3. **不足 operation を実装する:** coverage 台帳で専用 regression test が不足する operation と、版・起動設定・拡張で未確認の範囲を一群ずつ選び、`ISS-030` の次アクションを更新する。汎用 request forwarding のみでは operation 固有の対応済みとしない。
4. **各変更を検証・同期する:** Makefile/CMake差分buildと、影響範囲に対応するmodule・caseのtestを実施する。影響範囲を限定できない場合は全test targetを選ぶ。公開CLIや責務が変わるときは README と仕様書も同期する。
5. **可変 API を閉じる:** 上流版、起動 flag、モデル、extension/custom route、streaming、WebSocket ごとに提供条件と未検証範囲を記録する。実 server smoke test と loopback contract test の結果を区別する。
6. **完了を判定する:** REQ-005 の対象 operation 全件に公式根拠・契約・実装・専用回帰 test があり、可変条件を説明できることを確認する。保留中の operation を含め未対応・未検証が残る間は要求を完了にしない。

この順序は要求の優先度や受け入れ条件を変更しません。直近の一作業は課題台帳、operation ごとの詳細作業は API 台帳から選び、計画と台帳に同じ作業リストを二重管理しないでください。

## 更新ルール

- 要求本文を変更せず、進捗のみを本書で更新します。
- issue の状態と一つの直近アクションは `ISSUES.md`、API operation の次の棚卸しと個別対応は coverage 台帳で更新します。
- macro/parser の判断・詳細は各専門資料、技術上の観測は `DEVELOPMENT_KNOWLEDGE.md`、現行実装仕様は `SPECIFICATION.md` に記録します。
- 資料を更新した後は、他資料の要約が正本と矛盾していないこと、同じ履歴や作業キューを複製していないことを確認します。
