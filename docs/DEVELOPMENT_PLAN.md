# 開発計画

## 現行段階と次の作業

**第3段階を進行中**。project-local の実 backend 環境で全9 backend の代表経路と追加操作を検証しています。操作別証拠と再現条件は [実 backend 検証](LIVE_BACKEND_TESTING.md) に記録します。

次の独立作業は[第8段階の DLL 操作の棚卸し](#dll-と-sdk-の全操作契約と品質保証)です。第6段階で整備した代表例を全操作へ広げるため、第8～16段階を追加しました。第3段階の完了を待たずに契約と例の整備を進め、実環境の証拠は第13段階で照合します。

第1段階で運用規則と資料更新条件を集約し、完了した計画と当時の検証記録を [履歴](DEVELOPMENT_PLAN_HISTORY.md) に移しました。既存のログ・例外処理、SDK、backend 統合、性能改善の成果を引き継ぎます。実環境の確認範囲は第3段階で追跡します。実モデルの品質・費用・速度は未測定です。

## 運用負担の削減と製品改善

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

### 段階ごとの結果

Windows x64/MSYS2/GCC で full test 17/17、SDK package test 1/1、CLI inventory と runtime dispatch gate、資料の表・リンク検査、検証選択の自己テストが成功しました。SDK 生成資料の照合も成功しました。

- 2　変更対象が対応付け済み test のみなら最終確認でも対象 module を選択し、production の変更や未知の範囲は full gate を維持します。選択規則の自己テストと Windows の full/affected を確認しました。測定条件と限界は [build 計測](../build-profile/README.md) に記録しました。
- 3　全9 backend の実環境を構築し、専用モデル・起動条件ごとの操作を検証しました。応答形式と経路の不一致を修正し、回帰テストを追加しました。操作別の証拠と残条件は [実 backend 検証](LIVE_BACKEND_TESTING.md) と [ISS-030](ISSUES.md) を参照します。vLLM Responses と SAM 3D Body は実測済みです。Hermit 自体の非 Windows 全体検証は既定の保留条件を維持します。
- 4　SDK の llama.cpp router events で明示 GET が拒否される不整合を修正しました。省略・GET の成功と POST の拒否を loopback で確認しました。CLI/INI の option presence、既定値省略、競合、timeout 境界、wire mapping は既存の契約 test と inventory gate を確認します。実 server の仕様差は段階3で追跡します。
- 5　JSON escape の出力領域を事前確保し、制御文字の多い入力で約 80 ms から 53 ms に短縮しました。通常文字のみでは測定上約 3 ms 増えたため、通常経路の全体影響は未測定として残します。メディア・streaming は既存の転送方式と回帰を維持します。起動単独と実モデル速度は未測定です。サイズ、差分 build、測定条件は [build 計測](../build-profile/README.md) を参照します。
- 6　C/C++ サンプルの失敗表示を status と HTTP status に統一しました。既存の入力索引では backend と operation を選び、共通実行例の行番号を指定する1回の実行で済みます。個別の HTTP request 組立ては不要です。C ABI と C++ の個別例も維持し、Windows の package/loopback gate で確認します。実 server の操作は未確認です。
- 7　追加 backend は具体的な利用先と検証環境が得られた時点で再評価します。raw route は既存 `backend-api` で利用でき、専用化には schema と回帰の保守が必要です。workflow の結果比較は既存の収集・比較 tool を使用します。専用評価機能の追加は実利用で不足が示された場合に再評価します。新しい公開契約や移行は今回追加しません。

### 効率化の評価

第1段階の目標は AGENTS.md の分量を約 50～60 %、現行計画の閲覧量を 80 % 以上削減することです。ファイル容量と実際の閲覧量は別に扱います。第2段階では同種の変更で、資料調査量と重複記録を各 50 % 以上、小変更の検証時間を 30 % 以上、Codex 消費量を 30～50 % 削減することを目指します。いずれも目標値です。取得できない消費量は未測定とし、出力文字数で代用しません。回帰の見落としや診断の劣化があれば削減方法を見直します。

### 実環境の確認順と保留条件

利用可能な環境から代表経路を選びます。llama.cpp は生成・streaming・埋め込み、Ollama はモデル管理・生成、LM Studio は互換 API・モデル操作、KoboldCpp は生成条件・context、Text Generation Web UI は sampler、ComfyUI は非同期 workflow と成果物、Stable Diffusion WebUI は画像入出力、Style-Bert-VITS2 は音声出力、vLLM は生成・埋め込みを優先します。

環境がない場合は第3段階の未検証項目を残し、第4段階以降の独立した作業を進めます。loopback の成功で実環境の確認を代替しません。新しい版・route・実測の根拠がある範囲で台帳を更新し、汎用転送だけで操作固有の対応済みとしません。代表経路の成功だけで REQ-005 を完了にしません。

非 Windows の Hermit 全体実測は再開指示を待ちます。ISS-042 の trusted WSS は UDEC-033 に従い、適切な証明書 fixture が利用できる場合に確認します。OS trust store は変更しません。全面的な再設計、廃止した macro 制御構文の再導入、網羅率だけを目的とするテスト追加、根拠のない競合追従は対象外です。

## DLL と SDK の全操作契約と品質保証

配布 SDK と公開資料だけで、利用者が全操作を選択・実行し、結果を解釈して失敗から復旧できることを目指します。操作の意味、入出力、利用例、テスト、互換性の根拠を同じ操作から追跡できるようにします。第8～16段階はすべて未着手です。

### 成果物と実行順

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

### 操作台帳と契約の粒度

[操作リファレンス](DLL_OPERATION_REFERENCE.md) の計画時点の集計は9 backend、134 operation、234組です。全 backend 指定を展開した組数で、管理 action などの分岐は含みません。まず [操作一覧](CPP_LIBRARY.md)、[DLL 実装](../library/hermit_library.cpp)、[dispatch](../library/operation_dispatch.cpp)、各 adapter、[API 台帳](BACKEND_WEB_API_COVERAGE.md)、既存テストを照合します。対象数は変更ごとに再集計します。

operation × backend を基本単位とし、action、method、通信方式、streaming、入出力形式で契約が分かれる経路を個別に識別します。各経路に前提条件、公式仕様の版と参照先、資料・例・テスト・実測の対応を持たせます。`contracts/` 配下に共通定義、backend 別定義、例、互換性比較用の公開版、索引を置く構成を先行検証します。

- 入力は入れ子の field まで、意味、型、単位、必須・任意・条件付き・禁止、値域、列挙、長さ、件数、排他・依存・優先順位、送信時の変換と拒否条件を記述します。省略、null、空値、0、false を区別し、Hermit の既定値、上流への継承、動的決定の条件を示します。
- 応答は成功・部分成功・異常ごとに構造、型、意味、必須性、null、配列、binary 形式、HTTP と Hermit の状態の対応を定義します。イベントの順序・終端、callback の条件とデータ寿命、取消後の部分結果と server 側の状態、所有権・解放方法も記載します。
- 操作ごとに目的、認証・権限、モデル・拡張・起動条件、副作用、再試行の可否、冪等性を示します。任意 path や custom node は Hermit が検証・転送する範囲と利用者定義部分を明示し、対応版で確定できる schema を記載します。

### 正しさと利用可能性の検証

[既存の生成処理](../tools/generate_dll_operation_reference.cjs) と [SDK 例の検査](../tools/test_sdk_examples.cjs) を拡張します。契約から生成した資料・例・テストの相互照合に加え、要求、採択済み判断、対象版の公式仕様から独立に期待値を作成します。実装との矛盾は [課題台帳](ISSUES.md) に記録します。

1. 外部 server を使わず、schema と掲載例、必須欠落、型・境界値、競合、適用外指定、既定値の省略を検査します。loopback で実際の method・送信内容、拒否時の未送信、timeout・切断・不正応答、イベント順、取消後の通知停止、反復実行と解放を確認します。取消非対応時は理由と利用可能な停止手段の有無を示します。
2. [実測一覧](LIVE_OPERATION_EVIDENCE.json) の通信到達・CLI 成功と、DLL 経由の実測・意味の確認を分けます。埋め込みは入力との件数・順序・次元、モデル管理は操作前後の状態、保存は内容と上書き条件を検証します。非決定的な生成は指定条件の反映と観測可能な制約を確認します。副作用のある実測は隔離環境で行い、既決の[保留条件](#実環境の確認順と保留条件)を維持します。
3. [API](DLL_API_REFERENCE.md)、[操作ガイド](DLL_OPERATION_GUIDE.md)、[backend 契約](DLL_BACKEND_CONTRACTS.md)、[利用例](DLL_EXAMPLES.md)、Doxygen と導入資料を同期します。新規の利用環境でソースや内部テストを参照せず、C/C++ のビルド、接続、最小実行、任意指定、応答解析、取消、障害復旧、更新を再現します。

### 互換性と完了判定

[互換性と移行](DLL_COMPATIBILITY.md) に C ABI、C++ ソース、入出力 schema、既定値・エラー・副作用、イベント、対象 backend 版の保証範囲を分けて記載します。公開版との差分で field の削除・改名・必須化、値域縮小、型・既定値・ABI の変更を検出し、意味の変更は回帰テストとレビューで確認します。

廃止は理由・影響の登録、代替手段と移行例の提供、非推奨の告知、移行中の旧契約検証、削除判断、必要な新版の提供、リリース資料更新の順に定めます。保証期間、旧 ABI の併存期間、破壊的変更を許す版など新たな判断は [ユーザー確認事項](USER_DECISIONS.md) に集約し、決定前に保証や削除を確定しません。

通常変更では契約・生成資料・掲載例・loopback、SDK 配布時にはサンプル・公開 symbol・互換性、リリース前には対象環境の実測と資料単独試験を含めます。検査の実装時に [検証手順](TESTING.md) と関連スキルを同期します。

段階ごとに対象総数、成功、失敗、未検証、保留、理由付き対象外を集計します。適用対象の契約・field・応答・例の記載率、掲載例と意味のテスト成功率、保証対象環境の実測成功率をそれぞれ 100 % とします。未検証・保留を成功に含めず、適用対象に残る間は完了としません。資料と実装の未解決不一致、未承認の破壊的変更、内部ソースの参照を要する利用手順がすべて 0 件であることを確認します。

## 計画の運用

セッションをまたぐ作業や依存関係の管理が必要な場合に、目的・範囲・成果物・依存順・完了条件・検証ゲートを記載します。現行段階の阻害要因と受け入れに必須の課題を優先し、課題の優先度だけで順序を変えません。節目で直近結果、阻害要因、次の作業を更新し、順序の変更時は理由と影響を残します。完了後は成果・残課題・再評価条件を要約し、詳細は必要な場合だけ履歴へ移します。要求や採択済み判断の変更にはユーザーの明示指示が必要です。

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

2026-12-17 時点の数量ベースです。REQ-005 は `BACKEND_WEB_API_COVERAGE.md` の独立した現行 API operation 1件、REQ-006 は現行ソースの公開 CLI option 1件を作業単位とします。coverage 台帳の operation 表には固定 ID を持つ行が545件あり、KC-040、LCP-028、LCP-046 の3行は各 KC-019、LCP-003、LCP-038 と重複する退役行です。表末尾にはさらに LCP-050 と LCP-051 の退役 ID を再利用防止の参照として記録しますが、これらの operation 行はありません。したがって計上対象は現行 API operation 542件と現行 option 344件の合計 **886単位**です。人日換算はせず、各単位の契約調査・実装・回帰根拠を台帳で追跡します。

| 作業領域 | 対象 | 現在の根拠・監査済み | 残り | 進捗 |
| --- | ---: | ---: | ---: | ---: |
| REQ-005 backend API operation の test/evidence 記載 | 542 | 539 | 3 | 99.4 % |
| REQ-006 CLI option の意味・consumer・scope 監査 | 344 | 344 | 0 | 100.0 % |
| 計上作業合計 | 886 | 883 | 3 | 99.7 % |

launcher inventory gate は source option 数、direct Config binding、recognized GTest reference、API ID の一意性、退役重複の除外、および計画集計を照合します。gate の通過だけでは option の意味監査、個別回帰の十分性、backend の live compatibility を保証しません。

未完了事項には、認証・分散環境を要する操作、UDEC-033 の trusted WSS test fixture、backend/API 版・起動条件・model・extension による可変 availability と未確認 live compatibility があります。これらは単純な option/API 数だけでは完了判定できません。operation の証拠は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md)、課題の直近 action は [`ISSUES.md`](ISSUES.md)、option ごとの根拠は [`CLI_OPTION_INVENTORY.md`](CLI_OPTION_INVENTORY.md)、採択済み方針は [`USER_DECISIONS.md`](USER_DECISIONS.md) を正本とします。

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
