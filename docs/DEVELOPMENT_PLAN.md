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

2026-12-17 時点の数量ベースです。REQ-005 は `BACKEND_WEB_API_COVERAGE.md` の独立した現行 API operation 1件、REQ-006 は現行ソースの公開 CLI option 1件を作業単位とします。coverage 台帳の operation 表には固定 ID を持つ行が545件あり、KC-040、LCP-028、LCP-046 の3行は各 KC-019、LCP-003、LCP-038 と重複する退役行です。表末尾にはさらに LCP-050 と LCP-051 の退役 ID を再利用防止の参照として記録しますが、これらの operation 行はありません。したがって計上対象は現行 API operation 542件と現行 option 344件の合計 **886単位**です。人日換算はせず、各単位の契約調査・実装・回帰根拠を台帳で追跡します。

| 作業領域 | 対象 | 現在の根拠・監査済み | 残り | 進捗 |
| --- | ---: | ---: | ---: | ---: |
| REQ-005 backend API operation の test/evidence 記載 | 542 | 539 | 3 | 99.4 % |
| REQ-006 CLI option の意味・consumer・scope 監査 | 344 | 344 | 0 | 100.0 % |
| 計上作業合計 | 886 | 883 | 3 | 99.7 % |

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

## 完了計画: backend 統合と保守の効率化

**目的:** backend の追加・更新・移行に必要な調査、登録、実装、検証の重複を減らす。上流契約の理解と固有処理の実装に開発者が集中できる状態を目指す。

**範囲:** Windows x64/MSYS2/GCC で実装と検証を進める。公開 API 資料、既存 source、固定応答、注入 executor、loopback を使用する。実 backend・model・credential の準備は不要。Linux/macOS の adapter、CMake、bootstrap、CI 定義を維持し、共有境界への影響を静的に確認する。非 Windows 実測は [ISS-040](ISSUES.md#iss-040) の再開条件に従う。

**完了条件:** 代表操作で登録から送信・応答・検証までの経路を追跡でき、変更漏れを検出できる。共通化は意味が一致する範囲に限定し、Windows 回帰と既存 gate を通す。段階1と同条件で変更箇所数、対象 build/test 時間を比較し、未測定事項と採用しなかった案を記録する。公開動作の変更が必要な場合は採択済み判断を確認する。

### 段階と検証

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 基準測定 | テキスト生成、画像、音声の経路を追跡し、仮想登録と差分 build/test を測定 | 現行実装と台帳 | 同条件の測定方法と固有作業を記録 | 完了 |
| 2. 登録と dispatch | catalog に名前・port・route を集約し、dispatch gate を双方向化 | 段階1の重複確認 | CLI/INI、inventory、dispatch 回帰と catalog の反例が成功 | 完了 |
| 3. 設定と契約 | 省略・明示値・INI/CLI 優先、接続設定、移行時の欠落を検証 | 段階2の操作境界 | 固定入力から wire と拒否条件を確認 | 完了 |
| 4. 契約テスト | 出典付き fixture と注入 executor、JSON 差分、stream 終了・失敗の回帰を整備 | 段階3の契約 | 既存の SSE/NDJSON/WebSocket、401/429、timeout、切断検証を全 Windows test と照合 | 完了 |
| 5. 更新と障害調査 | schema 比較、台帳候補の表示、再現入力の field 抽出と開発手順を整備 | 段階3・4の契約 | 模擬変更・縮小の自己テストと出典確認が成功。共通 schema の参照元は手動確認 | 完了 |
| 6. 依存と検証選択 | GCC 依存範囲と差分 build を測定し、変更パスから対象 test と gate を提示 | 段階1と段階2〜5 | 未知の変更で全体検証を提示し、Windows 全13 module と POSIX 境界の静的確認を実施 | 完了 |
| 7. 効果確認 | 同じ代表登録と TU の変更を HEAD と現行で比較 | 段階1〜6 | 登録候補、依存数、実測時間と限界を記録。高速化の根拠がない箇所は維持判断を明記 | 完了 |

### 実施順と判断

段階2〜4は操作契約ごとに小さく反復できる。変更のたびに登録経路とテストの不足を確認し、上流の意味が異なる項目は専用処理に残す。既存の inventory、dispatch gate、注入境界を再利用し、追加の台帳は既存資料で表せない根拠に限る。障害記録は利用者データを含まない再現例を使う。検証時間と変更箇所数は実測値を記録し、実 server 依存の挙動は未確認として扱う。

### 各段階の具体化と見直し

- **基準測定:** 仮想 operation をテスト用に追加し、公開登録を模した変更箇所と実際に変更した箇所を区別する。実際の追加工数は推定せず、ファイル数、登録箇所数、同じ build tree での差分 build・test の時間を記録する。比較条件を固定できない場合は理由を残す。
- **登録と能力:** 名前や port の共有定義を起点に、操作ごとの対応、HTTP dispatch の到達性、CLI/INI の適用を確認する。既存の dispatch gate が検出できない余分な登録も調べ、handler のない宣言と宣言のない handler の反例を用意する。画像・音声の固有操作も代表に含める。
- **設定と移行:** 省略、明示値、INI、CLI の優先規則を境界値で検証する。同名 option の意味が異なる例を用意し、backend を変更したときに表現できない設定を比較結果に示す。設定の出所は検証用に追跡し、値や credential をログに残さない。公開 CLI の追加は製品価値を確認してから判断する。
- **契約と障害:** schema からの型生成は対象資料の信頼性と生成差分の保守負荷を評価する。固定応答は上流版・出典と対応させ、HTTP field 順序を無視した差分と欠落 field を確認する。既存の timeout・切断テストを再利用し、必要な不足だけ追加する。request と response の非対称な情報は往復可能と仮定しない。障害例は匿名化して最小の再現入力へ縮小する。
- **更新と依存:** 上流の endpoint・field の変更を既存の coverage 台帳と照合し、関連する実装・テスト・変更理由へ案内する。記録済みの版・起動条件を確認し、実測していない互換性は保留する。共通層の backend 固有 include と再コンパイル範囲を比較し、改善が見込める境界だけ整理する。
- **検証と追加手順:** 変更パスの提案スクリプトが共有コード・未知の変更で検証を取りこぼさないか確認する。追加手順は既存の CLI/API 台帳、注入テスト、launcher、資料同期へリンクする。意図的な field 削除や条件反転でテストの検出力を確かめ、変異は作業差分へ残さない。

各反復の終わりに、既存機能で満たす項目、追加した成果、見送る理由を段階表へ反映する。共通化の維持費が削減効果を上回る場合は対象を絞り、次の代表操作で再評価する。

### 検証結果と残る測定

代表契約は [`backend-contracts.json`](../test/core/fixtures/backend-contracts.json) の Text Generation Web UI、Ollama、Stable Diffusion Web UI、Style-Bert-VITS2 を使用する。CLI/INI と wire の省略・優先規則、接続設定、移行時に失われる KoboldCpp 固有設定は `cli_backend_contract.cpp` で検証する。画像・音声の応答と NDJSON の途中終了は `backend_contract_api.cpp` で検証する。出典は fixture 内に記載する。

Windows x64/MSYS2/GCC の `hermit_test_core_cli`、`hermit_test_core_runtime`、`hermit_test_core`、`hermit_test_public_api` は 27.12 s で成功した。CLI inventory と dispatch の双方向 gate、schema 比較、入力縮小、テスト選択の自己テストも成功した。dispatch gate は構文上の参照を検査し、実際の到達性は runtime test で確認する。

`scripts/measure-backend-change.ps1 -Base HEAD` は作業ツリー全体の変更ファイル数を分類する。2026-12-16 の測定は production 11、test 6、script 5、資料 3 件だった。既存未コミット変更を含むため、本計画単独の削減量は確定できない。段階1・7の同条件の仮想追加比較と再コンパイル時間の測定は未完了。共有 header は標準ライブラリと `app_types.hpp` のみに依存し、POSIX adapter、CMake の platform 分岐、bootstrap は変更していない。非 Windows 実測と実 server 互換性は未確認。

同 script が比較する9 source の backend 名文字列参照は HEAD の207件から現行142件へ減少した。新 catalog の参照と固有分岐の意味はこの数に含まれないため、工数削減率としては扱わない。関連4 module の差分 build/test は45.75 s（test 27.30 s）で、catalog header の変更による9 TU の再compileを含む。

差分なしの同じ target・build tree・並列数7での再実行は35.65 s（test 26.85 s）だった。Windows 全13 CTest module は29.28 s で成功した。手順は [Backend 統合の開発手順](BACKEND_INTEGRATION_WORKFLOW.md) を参照する。

仮想登録 anchor 比較は HEAD 4ファイル、現行2ファイルだった。操作固有の実装・test・資料を除いた構文上の候補数である。GCC 依存ファイル128 TU のうち catalog は9、`app_types.hpp` は108、`tg_kc_config.hpp` は107、`config.hpp` は125 TU に含まれた。共有 catalog は標準ライブラリと軽量な `app_types.hpp` に依存する。比較は現行依存範囲を示し、変更前の compiler time は示さない。

隔離した HEAD を同じ MSYS2/GCC、Release `-O1`、並列7、ccache 無効で構築し、同じ `command_line_generation.cpp` の更新時刻だけを変更して `hermit_test_core_cli` を実行した。build/test は HEAD 12.22 s、現行15.37 s。単発測定であり、差分 build の高速化は確認できない。隔離 tree は測定後に削除した。

## 完了計画: backend 統合契約と検証の改善

**目的:** backend の追加・変更で発生する重複作業を減らし、共通契約の逸脱、情報損失、障害時の資源解放漏れを早期に検出する。

**範囲:** Windows x64/MSYS2/GCC の既存環境で、固定 fixture、注入 executor、必要な loopback を利用する。実 backend・model・credential は必須にしない。POSIX の実測は ISS-040 の再開条件に従い、共通境界と platform 分岐への影響を静的に確認する。公開動作の変更は採択済み判断と上流契約に従う。

**完了条件:** 下表の各成果について既存実装との差分を確認し、必要な実装・反例テスト・資料同期を完了する。費用や意味の不一致により採用しない項目は判断根拠を所管資料へ記録する。実測を要する項目は模擬検証と分け、環境不足を合格として扱わない。

### 段階と依存

| 段階 | 成果物と対象 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 現状と契約 | 代表操作の登録・構築・送受信・設定の出所を追跡。capability、版、根拠、制約と既存検証の対応を整理 | 現行 catalog、CLI/API 台帳、採択済み判断 | 宣言と handler の不一致、未使用設定、根拠不明を反例で識別できる | 完了（代表操作。公開ガイドの版未固定範囲を記録） |
| 2. 操作契約 | 重複が確認できた route、入力形式、必須項目、能力条件を型で共有。固有制約は adapter に保持 | 1 の重複・変更頻度の確認 | CLI/INI の適用外・競合・省略、dispatch の双方向 gate が成功 | 完了（embedding route と既存 catalog） |
| 3. 構築と由来 | request 構築を通信から分離し、CLI/INI/JSON/既定値の由来と上書き順を値の開示なしで検査。既存 JSON inspection の拡張範囲を評価 | 2 の契約、注入 executor | typed option 適用後の送信内容を外部 server なしで比較。秘密情報を出力しない | 完了（wire inspection は embedding と汎用 HTTP に限定） |
| 4. 契約検証 | 共通 task の adapter 適合、情報損失、未使用設定を検査。必須項目・範囲外・競合の契約テスト生成を評価し、有効な部分だけ導入 | 2、3 | 型・順序・精度・省略を保持し、変異で失敗を検出。異なる意味の option は個別検証 | 完了（固定契約と手書きの固有制約を採用） |
| 5. 応答と資源 | JSON/SSE/NDJSON/binary の終端・失敗、生成 lifecycle、cancel、背圧、エラー分類と再試行可否を整理 | 3 の通信境界と既存 transport | 分割・遅延・切断・破損・重複終端・取消競合で資源解放と副作用を確認 | 完了（Windows HTTP/WS loopback と注入境界。信頼済み WSS は ISS-042 で保留） |
| 6. 使用量と比較 | token 使用量の表現、設定セットの切替・不変性、生成結果比較、転送量・メモリ測定を整備 | 3〜5 の契約。live 比較は利用環境がある場合 | 固定応答で欠測とゼロを区別。比較条件と測定限界を記録 | 完了（固定 buffer テストの working set をサンプリング。実生成は未測定） |
| 7. 更新と再現 | 上流 schema 差分から adapter・option・test・資料の候補を特定。最小 fixture、秘匿実行記録、依存更新の影響を検証 | 1 の版と根拠、4 の fixture | 模擬変更と機密情報の反例で検出範囲を確認。共通 schema の参照は手動確認を残す | 完了（合成更新の影響候補を検証。実パッケージ更新は未実施） |
| 8. 開発導線と効果 | API 差異の表示、変更影響からのテスト選択、変更箇所・再compile・検証時間を比較し資料を同期 | 1〜7 の結果 | 同条件の基準比較、未知パスの全体検証、Windows 回帰と inventory/dispatch gate | 完了（代表 TU の HEAD 比較。全体 build の改善量は未確定） |

### 詳細化と再点検

1. **契約の粒度:** 既存 `text_backend_catalog.hpp`、API/option 台帳、dispatch gate を起点にする。対応・条件付き・非対応と根拠版を表現し、実行時に不明な能力は不明として扱う。全 backend を単一の巨大な schema に移さない。代表操作で重複が減ることを確かめてから範囲を広げる。
2. **構築と設定:** request builder の純粋部分を抽出できる操作から着手する。値の由来は明示・省略・上書き元のみを記録し、prompt、認証情報、path、body は記録しない。backend 切替と反復実行で設定が変化しないことを検証する。完全な wire preview は認証 header と本文を出力せず、未対応操作は明示する。
3. **適合テスト:** 共通 task の意味が一致する場合に同じ入力と期待条件を適用する。必須項目欠落、競合、範囲外、未対応 option、未使用設定、精度・順序・未知 field の欠落を検査する。生成テストは既存 fixture と重複せず、手書きの固有契約を補完する範囲に限る。
4. **通信と生成:** 開始・生成中・完了・中断・失敗を操作ごとの状態へ対応付ける。HTTP、stream、WebSocket の取消と解放を注入境界で検査し、遅い consumer の buffering 上限と backpressure を測る。失敗分類は既存の終了状態を維持する。再試行は副作用と送信済み状態を考慮し、生成の自動再送を導入しない。
5. **使用量と比較:** input/output/cache/reasoning token は報告の有無と意味を保持し、推定値を実測値と混ぜない。固定応答比較は決定的にし、live 比較は model・版・設定・時間条件を記録できる場合に分離する。転送 bytes と peak memory の測定範囲を明示する。
6. **更新と再現:** 既存 schema 比較、fixture 縮小、変更影響スクリプトを拡張できるか確認する。route から実装・option・test・資料への対応は候補として表示し、共有参照や未登録の影響は手動確認へ送る。匿名化は field 抽出だけで保証せず、合成値への置換と秘密情報検査を検証する。依存更新は対象 version と再検証範囲を記録する。
7. **測定と判断:** 登録変更数、再compile TU、build/test 時間を同条件で比較する。API 差異一覧は既存台帳から生成可能か評価し、手動の二重管理を避ける。実装・検証・資料同期の実作業量を operation と option の重複を除いて数える。

各段階の終了時に代表操作で再点検し、根拠不足・依存循環・検出漏れ・重複・保守費を見直す。改善が判断や検証結果を変えなくなった時点で詳細化を終了する。既存機能で満たす項目は検証根拠を付け、未実装の項目を完了にしない。

### 実施結果と検証範囲

embedding の route・入力・batch 条件を型で共有し、構築を通信から分離しました。CLI/INI の由来と JSON 入力元を確認する wire inspection は embedding と汎用 HTTP が対象です。固定契約で省略・優先順位・移行時の欠落・不正応答を検証します。stream は未処理 event を16 MiBに制限し、取消を伝達します。HTTP status 例外に失敗分類を付け、自動再送は追加していません。token 使用量は OpenAI、Responses、Ollama の欠測とゼロを区別します。

Windows 全13モジュール、CLI inventory、dispatch gate、fixture/schema/比較/テスト選択の自己テストを確認します。登録の仮想比較は baseline 4 ファイル、現行2ファイルでした。現行 GCC dependency の130 TU中、catalog は9、config は126 TUから参照されます。作業ツリー全体は production 30、test 7、script 9、資料8ファイルで、既存差分を含むため本計画だけの削減量には使えません。

Windows の最終 fresh 全回帰は33.30秒でした。既存 build tree で CLI/runtime/public API の3モジュールを再実行した計測は launcher 込み34.49秒、core 再生成0 TUでした。代表 fixture の Text Generation Web UI、Style-Bert-VITS2、Stable Diffusion Web UI は Git commit または wiki snapshot を記録しました。Ollama の公開ガイドは版未固定です。

固定 stream buffer 境界テストのプロセス working set はサンプリング値 2,760,704 bytes でした。短いピークを取り逃す可能性があり、実生成時の測定値ではありません。Windows loopback で取消による接続終了を確認しました。複数の取消競合の計測は引き続き未確認です。

Windows WebSocket は consumer 例外と送信 source 例外の loopback 解放を確認しました。送信側失敗時は WinHTTP の送信側 shutdown を行い、受信例外が元の source 例外を覆わないようにしました。POSIX の poll は source 待機中にも定期的に処理を戻すよう変更し、実測は保留します。合成 Boost 版変更は現行依存ファイルから185 TUの影響候補を検出しました。embedding TU の再生成1件と対象3モジュールの検証は launcher 込み42.38秒でした。実パッケージ更新は実施していません。

同一 GCC・flags で HEAD と現行の embedding TU を交互に2回コンパイルし、HEAD は 5.98 / 5.64秒、現行は 5.70 / 5.66秒でした。単独 TU の差は小さく、高速化の根拠にはしません。catalog header の更新を模擬すると core 9 TU が再生成され、対象3モジュール込み46.14秒でした。WebSocket の Windows loopback は10回反復成功しました。

同じ Windows GCC、Release flags、並列7、ccache 無効の fresh build と全 test は HEAD 326.70秒、現行 326.32秒で、ともに13/13成功しました。各1回、HEAD を先に実行したため file cache と負荷の影響が残り、全体の高速化は確認できません。実装の主な効果は登録箇所の集約と検出可能な契約の増加です。

`delivered_bytes` は consumer に渡した量を示し、ネットワーク上の圧縮 bytes や peak memory は測りません。信頼済み WSS の確認は ISS-042、実 backend は ISS-030、非 Windows の実測は ISS-040 に従います。

## 完了計画: JSON 入力設計の改善

**目的:** JSON を使う操作の入力経路を整理し、CLI 利用と backend 固有契約の保守を容易にする。

**範囲:** JSON request、追加 fields、session 設定を対象とする。raw binary/multipart と WebSocket event は各操作の契約を維持する。実 backend と非 Windows の環境構築は完了条件に含めない。

| 段階 | 成果物 | 依存 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 契約整理 | 入力用途、優先順位、競合、JSON 数値・重複キーの扱いを定義 | 採択済み判断と既存 adapter | CLI/INI と wire effect の対応確認 | 完了 |
| 2. 入力経路 | inline/file/stdin の共通読み込みと安全な検証 | 1 | 同一入力の等価性、排他、失敗、サイズ境界 | 完了 |
| 3. 合成 | typed fields の優先順位と予約 field を維持し、Merge Patch と JSON Pointer の順序を定義 | 2 | null、配列、競合、上流既定値の回帰 | 完了 |
| 4. 開発支援 | オフライン検証、秘匿した preview、入力構造に基づくテンプレートと schema 出力 | 2、3 | network 不使用、値の非表示、契約の検証 | 完了 |
| 5. 統合 | 仕様・開発資料・option 台帳を同期し Windows 回帰を実行 | 1〜4 | 対象 test、inventory gate、差分レビュー | 完了 |

既存の追加 JSON option は予約 field の検証を維持する。schema と template は入力から生成し、上流 API schema の保証には使用しない。preview は値を出力しない概要とする。backend 固有の完全な wire preview と version 別 schema は、上流 schema の確実な取得と秘密情報の分類が整うまで対象外とする。

Windows x64/MSYS2/GCC の CLI 全回帰、inventory gate、実行ファイル build と通信なし inspection smoke が成功した。入力元は inline/file/stdin/empty を識別する。backend 固有 wire と live schema は既存 adapter の契約を維持し、live 検証は未実施。

## 完了計画: backend 統合の開発負担削減

**目的:** backend の追加・仕様変更時に繰り返す登録、変換、検証、資料同期を減らし、上流 API の理解と固有処理の実装に集中できるようにする。

**範囲:** Windows x64/MSYS2/GCC で実装と実行検証を進める。対象 backend の server、model、credential は用意せず、公開 API 資料、既存 source、固定 request/response、注入した executor と loopback の模擬応答を使う。外部接続を伴う live 検証は本計画の開始・完了条件に含めない。Linux/macOS の platform adapter、CMake 分岐、bootstrap、CI 定義は維持する。非 Windows の環境構築と実測は [ISS-040](ISSUES.md#iss-040) の無期限保留に従う。共通コードの変更では platform 固有型を境界の外へ出さず、非 Windows 側への影響を静的に確認する。

**完了条件:** backend 追加時の変更箇所と重複を測定し、効果が確認できた共通化を実装する。対応機能の意味、既定値、上流固有の制約を維持し、Windows の対象回帰と共通境界の静的確認を通す。削減できなかった作業、実 server との互換性および非 Windows の未検証範囲を記録する。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 現状測定 | 性質の異なる既存 backend を選び、CLI/INI から Config、request/response、dispatch、test、資料への経路を追跡する。開発専用の仮想 backend を既存の注入境界で追加し、変更箇所を測る方法も評価 | 現行実装、inventory・dispatch gate、option/API 台帳、公開 API 資料 | 共通作業と固有作業、登録漏れ、依存、変更箇所数、対象テスト時間を比較可能にする。仮想 backend は公開 CLI に追加しない | 完了 |
| 2. 登録と検証の整理 | 意味・適用範囲・既定値が一致する option の定義と検証を集約し、CLI/INI/help の重複を削減。省略状態と値の型を表現し、固有制約は専用 validation に残す。対応機能の宣言を CLI・dispatch・test で共有できる範囲を評価 | 段階1で重複と効果を確認 | CLI/INI 回帰と option inventory gate が通り、未指定値の省略と競合拒否が維持される。登録漏れを検出できる | 完了 |
| 3. 操作契約の整理 | 対応機能、request/response 変換、dispatch を操作単位で整理し、重複する変換を共有。公開 schema と応答例を根拠に固定データを用意し、変更前後の request・response・終了状態を比較。固有型の依存と再コンパイル範囲を縮小 | 段階1の契約比較、段階2の影響確認 | 対応・非対応、wire field、streaming と失敗時の対象回帰および runtime dispatch gate を確認。backend 固有の差異を説明できる | 完了 |
| 4. 契約テストと platform 境界 | 固定 request/response と注入した executor で共通契約を検証し、401・429・timeout・不正 JSON・stream 中断の検証を共有。通信境界は必要に応じ loopback 模擬 server を使用。変更ファイルから対象 test・gate を選ぶ方法と既存 launcher の活用を整理 | 段階2・3の対象契約が確定 | Windows の対象 test と共有 transport の回帰が外部 backend なしで通り、選択した検証の根拠、POSIX source/CMake/bootstrap への影響と未検証事項を記録 | 完了 |
| 5. 効果確認 | 段階1と同じ対象で変更箇所、重複、差分 build・対象 test 時間を比較し、開発資料を更新 | 段階2〜4の結果 | 削減効果と維持した固有処理を説明できる。効果のない抽象化は採用しない | 完了 |

全5段階を完了しました。テキスト backend の名前・生成モード・既定 port を共有し、models の port 代入箇所を26から3へ削減しました。残る2箇所は KoboldCpp 専用操作です。共通設定は既存の optional 型を維持し、操作固有の route・制約は各 handler に残しました。仮想 backend と固定応答による契約 test、HTTP status の失敗 test、変更パスから検証候補を表示するスクリプトを追加しました。

Windows x64/MSYS2/GCC の対象5 module はすべて成功し、最終実行は27.79秒でした。option inventory と runtime dispatch gate も成功しました。仮想 backend は共通契約の検証に使用し、公開 CLI へは追加していません。変更前後の同条件での差分 build 時間と backend 新規追加全体の工数は測定できていません。共有 header は platform API に依存せず、Windows/POSIX の transport、CMake 分岐、bootstrap、CI 定義は維持しました。実 server の互換性と非 Windows 実測は未確認です。非 Windows 実測は再開時に ISS-040 で検証します。

## 完了計画: 資料品質改善

**目的:** repository の Markdown 資料を所管する正本と新しい AGENTS.md 規範に照らして監査し、利用者・保守者が目的の情報へ到達でき、正本間の記述が矛盾せず、Markdown 構造と参照が壊れていない状態にする。

**完了条件:** 全ての repository 管理下 Markdown を対象に、責務・正本・重複、現行実装との整合、利用者と開発者の読み順、内部リンク、見出し・表・コード fence を確認する。根拠のある改善点を所管資料へ反映し、変更した正本と直接参照文書を再監査する。検証可能な静的 gate が通り、残る非対応環境・外部 server・upstream 可変性などは所管資料に未確認範囲として正確に記載され、追加の資料変更を要する既知事項がないこと。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 資料構成と読者導線 | 資料一覧、各資料の正本・読者・リンクを整合 | 現在の AGENTS.md、USER_DECISIONS.md、既存資料ガイド | 全資料を一覧化し、内部リンク・役割重複・README/TUTORIAL の規範適合を確認 | 完了（32 Markdown の local link、table/fence 構造を監査） |
| 2. 利用者向け資料 | README、TUTORIAL、SPECIFICATION の読み順・情報粒度・現行挙動 | 段階1の責務境界 | 現行 CLI/source と照合し、代表操作から完全な仕様へ迷わず進めること | 完了 |
| 3. 開発・管理資料 | plan、issues/history、decisions、development reference と専門資料の責務・状態整合 | 段階1の正本一覧 | 採択済み判断を維持し、現行状態・履歴・次作業の二重管理や矛盾を除く | 完了 |
| 4. API/option 台帳と全体再監査 | coverage/option inventory、残る専門資料、全 Markdown の構造・参照 | 段階2・3の責務確定 | 各台帳を source/test に照合し、ローカルリンク、表列数、コード fence、正本間参照を再検査 | 完了 |

資料品質改善計画の全段階が完了しました。repository 管理下 Markdown 32件について、local link、見出し anchor、Markdown table の列数、code fence の対を確認し、欠落リンク・表構造・fence の不整合はありませんでした。日本語版・英語版 README は導入、代表例、利用者向け参照に範囲を揃え、TUTORIAL の Ollama 接続・設定・出力説明を source/test と照合しました。SPECIFICATION の長大な説明を話題単位に分け、option/API の適用範囲と wire mapping を利用者向けに記述し、内部実装・inventory への参照を除去して `chat-Completions` の誤記を修正しました。開発・管理資料では正本と履歴の役割を確認し、ISS-042 の更新日を状態メモの直近調査日に合わせました。API 台帳は545 ID 行のうち退役重複3件を分離し、542 operation（対応証拠539、保留3）を確認しました。option 台帳の現行数は340件です。変更資料全体と静的構造を再確認しました。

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
