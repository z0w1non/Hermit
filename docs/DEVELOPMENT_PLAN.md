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

## 完了計画: ログと障害処理の強化

**目的:** REQ-004 に沿い、障害の原因と処理段階を安全に診断でき、通信・出力・取消時の失敗を一貫して扱えるようにする。

**範囲:** CLI、DLL、HTTP/WebSocket、stream、file logging と出力の内部境界を対象とする。UDEC-032/036 の出力・機密保護、終了状態、送信済み操作の再送禁止を維持する。公開契約を変える候補は既存仕様と影響を確認して採否を記録する。Windows x64/MSYS2/GCC を検証対象とする。

**完了条件:** 障害分類、ログ fallback、取消と例外、資源上限、処理段階、入力診断を回帰で確認する。DNS・送信失敗・出力保護・ログ容量管理は既存契約と実装を調査して安全な改善を検証し、見送る場合は根拠を記録する。機密値を出さず stdout/stderr を分離し、Windows 全回帰と資料同期を完了する。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 境界監査 | 例外・ログ・取消・通信・出力の責務と既存契約の確認 | なし | UDEC と実装・既存回帰の照合 | 完了 |
| 2. 分類と logging | backend 応答・資源上限の分類、stderr fallback、機密保護と診断 | 1 | 正常・失敗・機密値の回帰 | 完了 |
| 3. 通信と取消 | DNS/送信後の寿命、WebSocket の失敗順序と取消境界の検証・改善 | 1、2 | loopback の成功・取消、callback 例外、接続期限の回帰と並行例外経路の静的確認 | 完了 |
| 4. 診断と出力 | 処理段階、JSON 位置、部分出力・ファイル保護・ログ容量の採否 | 1〜3 | 機密保護、既存出力契約、I/O 失敗の回帰 | 完了 |
| 5. 検証と同期 | Windows 全回帰、gate、仕様・開発資料と採否記録 | 2〜4 | 全回帰、資料と差分検査 | 完了 |

共通 JSON 応答検証と vLLM-Omni speech の応答検証に backend 起点を付け、既存の例外型を維持した。stream 上限、ログ flush 失敗、明示的取消、TCP 接続期限と送信失敗後の終了を個別に扱う。Windows WebSocket は最初に観測した例外を保持する。source location は名前空間と属性型を修正し、source path は basename のみとした。

TCP の request 連番と時間は process 内で生成し、外部送信せず、ログ設定に従って記録する。出力の一律 atomic 置換は追記・既存権限・symlink の契約に影響するため見送る。ログ rotation は保持期間・容量の利用者方針が未定のため自動削除を導入しない。部分出力は巻き戻さず、取消後に再送しない。DNS の期限は非同期 resolver の取消を使い、OS 内部の名前解決処理の停止までは保証しない。

Windows x64/MSYS2/GCC Release の全 CTest は 17/17 成功した。CLI build と隔離 smoke、option inventory と runtime dispatch gate も成功した。ログ障害、機密を含まない JSON 診断、backend 応答分類、接続期限を追加回帰で確認した。既存 loopback で WebSocket 成功・取消と callback 例外を確認した。並行例外の発生順序を強制する試験、実 backend、非 Windows 環境は未検証である。

## 完了計画: テスト実行の効率化

**目的:** REQ-004 に沿い、変更時の検証待ち時間と再実行の手戻りを減らす。回帰検出の範囲と公開動作を維持する。

**範囲:** Windows x64/MSYS2/GCC の launcher、CTest、影響選択 script、loopback fixture、検証資料を対象とする。実 backend と POSIX 実測は対象外とする。

**完了条件:** build と test の時間を区別して記録でき、選択漏れ・空 filter を検出する。競合を確認した test のみ並列化し、package 検証を明示的に選択できる状態で全回帰を維持する。loopback の不安定要因を調査し、再現可能な問題を修正する。同条件の前後比較と Windows 全回帰、資料同期を終える。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 基準測定 | module 時間、build/test 分離、共有資源と失敗履歴の監査 | なし | Windows 全回帰の条件・時間・終了結果を記録 | 完了 |
| 2. 選択と診断 | 既存影響選択の改善、未知範囲の全回帰案内、空選択の失敗検出 | 1 | 正常・未知・空 filter の反例検証 | 完了 |
| 3. 安定性と並列化 | loopback 同期と一時パスの競合対策、資源制約付き CTest 並列実行 | 1 | 反復実行と直列比較、競合・失敗の検出 | 完了 |
| 4. 配布検証の選択 | package 検証の独立実行経路と全回帰への包含 | 1、2 | package 単独と全回帰で実行を確認 | 完了 |
| 5. 効果と同期 | 同条件の時間比較、TESTING と関連手順の更新 | 2〜4 | Windows 全回帰、必要な gate、差分・資料検査 | 完了 |

Windows x64/MSYS2/GCC Release の基準全回帰は17/17成功、CTest 43.87 s。変更後は同じ build tree で直列33.34 s、4並列24.13 sとなった。単回比較のため揺らぎを含む。最終計測は build launcher 4.23 s、test launcher 28.58 s、CTest 24.16 s。全回帰17/17、package 単独、inventory/dispatch gate、選択 script 自己テストは成功した。空 filter は意図どおり失敗し、stream 2ケースは各20回成功した。実 backend と POSIX は未検証。module 単位の並列化のため runtime module が依然として最長である。

## 完了計画: C/C++ SDK サンプルの充実と検証

**目的:** 外部開発者が用途に近い実行可能な例から、Hermit の公開 API を使い始め、backend 固有の入力、結果、失敗処理を理解できる状態にする。

**範囲:** `library/examples`、install package consumer、DLL 利用資料と検証基盤を対象とします。公開 ABI と backend 動作は維持します。Windows x64/MSYS2/GCC で検証し、実 backend やモデルの常設を要求しません。利用者が必要な場合は各例の実 backend 実行条件を明示します。

**完了条件:** 公開 operation/backend 一覧を用途別に分類し、各組合せを実行例または共有例と入力例へ対応付けます。C ABI と C++ の導入、生成・会話・埋め込み・token、stream・取消・WebSocket、音声・画像・動画、管理・汎用 HTTP、認証・障害処理の例を独立 consumer として build し、代表経路を loopback で実行します。全例の使用法・入力・出力・必要な server 条件を利用資料から追跡でき、全 Windows 回帰と資料検査が成功した時点で完了とします。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 利用場面の監査 | 公開 operation/backend と既存例の対応表、代表例の選定 | DLL operation と公開 header | 公開 operation 一覧を索引生成元とし、未分類を検出 | 完了 |
| 2. 基本と通信 | C ABI の動的読込・解放、C++ 生成・chat・embedding・token、HTTP・認証、stream・WebSocket・取消・例外の例 | 段階1 | install package から C/C++ を独立 build、成功・入力失敗・取消を loopback 実行 | 完了 |
| 3. メディアと管理 | 音声合成・転写、画像生成・編集、ComfyUI workflow、動画・管理 action の代表例と backend 別入力 | 段階1、2 | 音声 multipart、画像 bytes と出力保存、ComfyUI 状態取得を fixture で検証 | 完了 |
| 4. 用途の網羅 | operation/backend と管理 action を共有例の入力ファイルと利用索引へ対応付け。版・起動条件と非対応条件を記載 | 段階2、3 | 一覧との機械照合で未分類・生成差分を検出。重複サンプルは共通化 | 完了 |
| 5. 配布と回帰 | サンプルごとの build/run 手順、入力 fixture、loopback runner、資料導線 | 段階2〜4 | install 後に全例を build、代表例を実行、資料検査と Windows 全 CTest を通過 | 完了 |

Windows x64/MSYS2/GCC で install consumer と全 17 CTest が成功しました。C ABI、生成、chat、埋め込み、token、音声転写、画像 bytes、認証、stream 取消、WebSocket、ComfyUI 状態取得を loopback で確認しました。実 backend でのみ確認できるモデル・版別の動作と非 Windows 実行は未検証です。索引は入力テンプレートであり、全管理 action の live 実行は行いません。サンプルは利用者が指定した接続先・出力先を使用し、秘密値を fixture に含めません。

## 完了計画: C++ ライブラリの標準的な利用ドキュメントの完成

**目的:** 外部の C/C++ 開発者が公開資料だけで導入、API 選択、実装、障害診断、更新を行える状態にする。一般的な C++ SDK が提供する導入ガイド、API リファレンス、操作仕様、実行例、互換性と移行の説明を揃える。

**範囲:** C ABI、C++ wrapper、全 backend/operation の Hermit 固有契約、配布と利用例を対象とする。上流が定義する schema は版と公式仕様への参照を明示し、Hermit が変更・検証する項目を完全に記述する。公開 ABI と動作は維持する。

**完了条件:** 下表の検証をすべて通し、公開宣言と全 operation/backend の契約に未記載項目がないことを照合する。代表例の成功・失敗・取消を独立 consumer と loopback で実行し、実 backend が必要な検証は区別して報告する。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 現状監査 | SDK 利用資料の不足と全公開 symbol・operation/backend の対応表 | 現行 header、dispatch、資料 | 宣言と実装の双方向照合、欠落一覧 | 完了 |
| 2. 導入と API | install、CMake、runtime 依存、全型・関数・field・所有権・例外・並行性の説明と Doxygen | 段階1 | HTML 生成、公開 symbol 網羅、独立 C/C++ consumer build | 完了 |
| 3. 操作契約 | operation/backend、共通 field・既定値、管理 action、出力、失敗・取消と上流契約の参照 | 段階1 | dispatch・公開 field と生成資料、管理 action の照合 | 完了 |
| 4. 実践ガイド | 初回利用、認証、HTTP、stream、WebSocket、メディア、管理、障害診断の例 | 段階2、3 | サンプルをコンパイルし代表成功・失敗・取消を loopback で実行 | 完了 |
| 5. 保守と配布 | ABI/API 保証範囲、版変更・廃止・移行方針、生成手順、資料導線と自動整合検査 | 段階2〜4 | install 後の consumer、資料生成・リンク・schema 検査、Windows 全 CTest | 完了 |

現行の [API リファレンス](DLL_API_REFERENCE.md)、[操作リファレンス](DLL_OPERATION_REFERENCE.md)、[利用ガイド](CPP_LIBRARY.md) を基礎とし、説明の重複を避けます。Doxygen と検査 script は開発時に利用し、利用者の DLL 実行に要求しません。

検証結果は Windows x64/MSYS2 の install consumer build・loopback、C ABI/C++/stream/WebSocket 例のコンパイル、DLL の成功・入力失敗・取消・callback 例外の loopback、Doxygen HTML 生成、資料検査と全 16 CTest の成功です。実 backend の版別互換性と非 Windows 実行は未検証です。上流 schema は可変のため参照先と版・起動条件を [backend 契約](DLL_BACKEND_CONTRACTS.md) に示しています。

## 完了計画: DLL 操作リファレンスの詳細化

全公開 operation と parameters の入力・既定値・出力・取消を実装と照合し、利用資料を継続検証できる形にします。

| 段階 | 成果物 | 依存 | 検証 | 状態 |
| --- | --- | --- | --- | --- |
| 1. 監査 | 134 operation と parameters の対応 | 公開 dispatch | 実装名と対応表の照合 | 完了 |
| 2. 仕様 | [操作リファレンス](DLL_OPERATION_REFERENCE.md)と利用ガイド | 段階1 | field、既定値、制約と実装の照合 | 完了 |
| 3. 例と生成 | C/C++、stream、WebSocket の例と Doxygen | 段階2 | HTML 生成と独立 consumer build | 完了 |
| 4. 維持 | 生成・リンク・JSON・公開名の検査 | 段階2、3 | node tools/check_dll_documentation.cjs --check と Windows 全 CTest | 完了 |

実 backend を必要とする実行は loopback と分けて扱います。

## 完了計画: DLL ドキュメントの改善

**目的:** 外部 C/C++ 開発者が公開契約を資料だけで理解し、導入から操作・障害対応まで進められるようにする。

**範囲:** DLL の C ABI、C++ wrapper、operation、利用例、配布資料を対象とする。公開 ABI と backend の動作は維持する。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 監査 | header、dispatch、既存資料の対応と不足を整理 | 現行公開 API | 公開 symbol と既存 operation 一覧を照合 | 完了 |
| 2. API リファレンス | 公開 header に Doxygen コメント、生成設定、ABI/API 互換性方針を整備 | 段階1 | HTML 生成と公開宣言・所有権・例外の照合 | 完了 |
| 3. 操作仕様 | operation 別の必須・任意 field、既定値、出力、制約、取消を整理 | 段階1 | 既存の全操作一覧と代表 schema・エラー例を照合 | 完了（代表入力） |
| 4. 実践ガイド | 認証、streaming、WebSocket、メディア、障害診断、配布の例 | 段階2、3 | C/C++ 例のコンパイルと既存 loopback を確認 | 完了 |
| 5. 維持と回帰 | 資料導線と同期手順を整備し、例の検証を既存 test に接続 | 段階2〜4 | Windows 全 CTest、独立 consumer、資料リンク・差分確認 | 完了 |

生成資料の扱いと Doxygen の導入条件を記録する。実 backend が必要な動作は未検証範囲を明示する。

公開 header の Doxygen、[API リファレンス](DLL_API_REFERENCE.md)、[操作ガイド](DLL_OPERATION_GUIDE.md)を整備した。HTML 生成と C の例のコンパイル、Windows 全 CTest 16/16 を確認した。実 backend は未検証。

## 完了計画: DLL 公開関数の利用ドキュメント整備

**目的:** DLL 利用者が C ABI と C++ Boost.DLL wrapper の公開関数を、実装を読まずに安全に利用できる資料を整備する。

**範囲:** [abi.h](../library/include/hermit/abi.h)、[library.hpp](../library/include/hermit/library.hpp)、公開 operation、[CPP_LIBRARY.md](CPP_LIBRARY.md) と [consumer 例](../library/examples) を対象とする。既存の公開動作と ABI は維持する。

**完了条件:** 全公開関数と operation の入力・戻り値・失敗・所有権・寿命・callback・適用条件を追跡できる。代表的な利用例が Windows の独立 consumer で確認でき、資料と実装が一致する。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 公開面の棚卸し | C ABI の alias/table、execute/release、C++ Library/Request/Result、operation の対応一覧 | 現行 header と dispatch | 宣言・実装・資料の対応漏れを確認 | 完了 |
| 2. ABI リファレンス | version/size、buffer、UTF-8・binary、解放、例外境界、並行性、load/unload の説明 | 段階1 | 各 field と関数 pointer の契約を実装・test と照合 | 完了 |
| 3. C++ リファレンス | constructor、Execute overload、全 request/result field、callback と取消・例 | 段階1、2 | 既定値、JSON と構造体の差、失敗例を consumer で確認 | 完了 |
| 4. 操作ガイド | backend/operation 対応、body・parameters・media、stream/WS、出力形式と制約を用途別に整理 | 段階1、3 | 既存の操作一覧と dispatch、loopback を照合 | 完了（代表操作を実行） |
| 5. 配布と回帰 | install/find_package、runtime DLL、C ABI/C++ 利用例、資料への導線 | 段階2〜4 | Windows consumer・全 CTest、リンク・表・差分確認 | 完了 |

関数リファレンスと operation 一覧は利用資料に置き、内部 dispatch や開発判断は開発資料に分離する。実 backend が必要な例は loopback 検証との違いを明記する。

公開関数と field を [DLL_API_REFERENCE.md](DLL_API_REFERENCE.md) に整理した。Windows 全 CTest 16/16 が成功し、独立 package consumer と DLL loopback を確認した。実 backend と非 Windows は未検証。

## 現行計画: 実行速度と実行ファイルサイズの改善

**目的:** CLI と共有 DLL の実行時性能を改善し、配布する hermit.exe のサイズを削減する。公開 API、通信・出力・例外契約と安全性を維持する。

**範囲:** Windows x64/MSYS2/GCC の Release を基準とする。実 backend を必要としない合成入力、注入 executor、loopback を使い、通信待ちと CPU 処理を分けて測る。非 Windows の実測は保留する。build 時間は副作用として記録する。

**完了条件:** 同一条件の変更前後で起動・代表処理時間、ピークメモリ、exe/DLL の byte 数を比較し、測定揺らぎと改善の有無を示す。利益が確認できない変更は採用しない。Windows 全 CTest と両 gate が成功し、測定方法と採否を記録する。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 基準測定 | compiler/linker 設定、section サイズ、起動と JSON 処理を測定 | 現行 Release | 入力サイズ、反復数、warmup、中央値・範囲、byte 数と環境を記録 | 完了（代表測定） |
| 2. ボトルネック分析 | JSON escape と symbol table の寄与を確認 | 段階1 | 測定根拠で候補を評価 | 完了（代表候補） |
| 3. 実行速度 | escape 不要の文字列を直接コピーし境界 test を追加 | 段階2 | 同条件の前後比較と出力回帰 | 完了 |
| 4. サイズ | MinGW Release の strip を採用。LTO 等の既定変更は保留 | 段階2 | exe/DLL サイズと外部 consumer を確認 | 完了（strip） |
| 5. 採用と回帰 | 速度とサイズの両立を評価し、採用設定・見送り理由・測定結果を記録 | 段階3、4 | Windows 全 CTest、両 gate、独立 consumer、差分・資料確認 | 完了 |

測定は複数回実施し、実行環境と条件を揃える。速度とサイズが競合する場合は両方の変化を示し、重大な退行を生む設定を既定にしない。結果は [build-profile/README.md](../build-profile/README.md) と公開設定の所管資料へ記録する。

Windows 全 CTest 16/16 と両 gate が成功した。詳細は build-profile に記録する。全体 CPU profiling、信頼できるピークメモリ、LTO・section GC の比較は未実施で、追加改善の候補として残す。

## 現行計画: llama.cpp backend 対応の拡充

**目的:** llama.cpp server の公開 API と Hermit の対応を照合し、利用価値のある不足を CLI と C++ ライブラリへ反映する。既存の llama-cpp 対応を土台に、上流契約と router/single-model の差を明確にする。

**範囲:** [公式 server guide](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md) と handler を基準に、[API 台帳](BACKEND_WEB_API_COVERAGE.md) の LCP 項目を照合する。既存の汎用 request/stream で十分な操作は専用化の利益を評価する。Windows x64/MSYS2/GCC と固定 fixture・注入 executor・loopback を基本とし、実 server は必須にしない。非 Windows 実測は保留を維持する。

**完了条件:** 各操作の対応・条件付き対応・汎用経路・見送りを根拠付きで分類し、採用した操作の wire 契約、入力制約、応答・取消を回帰検証する。CLI と DLL の対応差を明示し、資料と Windows 全回帰・inventory/dispatch gate を確認する。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 契約監査 | 上流版・起動条件を固定し、生成、token、model、音声、管理、tools の route と CLI/DLL 対応を棚卸し | 既存 LCP 台帳と公開 API | route・alias・制約を公式 guide と照合し、未対応と対象外を分類 | 完了（既存台帳と guide を照合） |
| 2. model/router | model 一覧・load/unload/download/delete、sidecar、SSE の差分を評価し、必要な操作と進捗取消を実装 | 段階1 | query encoding、single/router、非同期イベント、破壊的操作の入力拒否を fixture で確認 | 完了（既存管理操作を再利用し DLL に一覧再読込・SSE を追加） |
| 3. 推論と音声 | completion/chat/responses、embedding、rerank、token、realtime の option と省略時動作を照合し不足を補う | 段階1 | JSON/SSE/WS、モデル選択、入力競合、部分応答・取消を loopback で確認 | 完了（既存 LCP の専用 handler と回帰を確認） |
| 4. 管理と tools | slots、props、LoRA、stream 制御、tools/task API の専用化要否を判断。実験的機能と proxy は権限・副作用を評価 | 段階1、2 | 空操作の専用化を避け、管理操作の送信前検証と認証・失敗応答を確認 | 完了（既存管理 handler と汎用 tools 経路を採用） |
| 5. 公開と回帰 | 採用操作を CLI/DLL・仕様・台帳へ同期し、独立 consumer で代表操作を確認 | 段階2〜4 | Windows 全 CTest と両 gate、資料整合を確認。実 server 未検証を記録 | 完了 |

各段階の見積もりは監査後に操作数・固有 option 数・検証経路数から更新する。上流の権限依存機能や安全に公開できない操作は条件と見送り理由を台帳へ残す。

2026-12-19 の照合では LCP 台帳の52行を起点に、生成・音声・管理の既存専用操作を維持した。router 一覧は CLI の models target と DLL の router-models、イベントは CLI の backend-api stream と DLL の router-model-events を使用する。tools/task は server 側の有効化と権限に依存し、ファイル操作やコマンド実行を伴い得るため、専用の自動実行は追加せず、明示的な HTTP/stream 経路を維持する。proxy も汎用経路を使用する。実 server と非 Windows は未検証。Windows 全 CTest 16/16 と inventory/dispatch gate が成功した。

## C++ ライブラリ公開範囲の拡張

既存 CLI の実用操作を C++ consumer から利用可能にします。汎用 HTTP と専用 handler の対応を操作単位で整理し、既存の検証・応答処理を再利用します。CLI 固有のファイル保存や対話 UI はメモリ入出力と callback に置き換えます。Windows x64/MSYS2/GCC を検証対象とし、実 backend と非 Windows の検証は保留します。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 監査 | CLI と DLL の操作対応表、制約と優先順 | 既存 handler と公開 ABI | 対応漏れと汎用 route の範囲を確認 | 完了 |
| 2. HTTP | 生成、管理、評価などの専用操作 | 段階1 | 代表操作の loopback と入力拒否試験 | 完了 |
| 3. メディア | 画像、音声、動画、ComfyUI、SD のメモリ入出力 | 段階2 | バイナリと失敗時の回帰 | 完了 |
| 4. streaming | HTTP stream と WebSocket セッションの公開 | 段階2 | 取消、例外、切断の loopback | 完了 |
| 5. 配布検証 | API 資料、独立 consumer、全回帰 | 段階3・4 | Windows 全 CTest、資料照合 | 完了 |

2026-12-19 に Windows の全 CTest 16/16 が成功しました。操作対応は [CPP_LIBRARY.md](CPP_LIBRARY.md) に記載します。実 backend と非 Windows の実行検証は未実施です。CLI の対話 UI、ローカルファイル管理、macro 展開は consumer 側で扱います。

## C++ 共有ライブラリ提供

CLI と backend 実装を共有し、C++20 の利用者が Boost.DLL から呼び出せるようにします。版付き C ABI、C++ wrapper、CMake package と利用例を提供します。検証対象は Windows x64/MSYS2/GCC です。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 境界設計 | C ABI、所有権、例外と callback の契約 | なし | 公開 header と backend 境界のレビュー | 完了 |
| 2. 実装 | 共有 DLL、Boost.DLL wrapper、既存 backend 接続、install/export | 段階1 | DLL build と外部ロード | 完了 |
| 3. 検証 | loopback 回帰、独立 package consumer、利用資料 | 段階2 | Windows 全 CTest 16/16 成功、資料同期 | 完了 |

2026-12-19 に Windows の全 CTest が成功しました。実 backend と非 Windows の実行検証は未実施です。公開契約は [CPP_LIBRARY.md](CPP_LIBRARY.md) を参照します。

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

`scripts/measure-backend-change.ps1 -Base HEAD` は作業ツリー全体の変更ファイル数を分類する。2026-12-16 の測定は production 11、test 6、script 5、資料 3 件だった。既存未コミット変更を含むため、本計画単独の削減量は確定できない。仮想追加比較と再コンパイルの実測は下記に記録する。共有 header は標準ライブラリと `app_types.hpp` のみに依存し、POSIX adapter、CMake の platform 分岐、bootstrap は変更していない。非 Windows 実測と実 server 互換性は未確認。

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

資料品質改善計画の全段階が完了しました。repository 管理下 Markdown 32件について、local link、見出し anchor、Markdown table の列数、code fence の対を確認し、欠落リンク・表構造・fence の不整合はありませんでした。日本語版・英語版 README は導入、代表例、利用者向け参照に範囲を揃え、TUTORIAL の Ollama 接続・設定・出力説明を source/test と照合しました。SPECIFICATION の長大な説明を話題単位に分け、option/API の適用範囲と wire mapping を利用者向けに記述し、内部実装・inventory への参照を除去して `chat-Completions` の誤記を修正しました。開発・管理資料では正本と履歴の役割を確認し、ISS-042 の更新日を状態メモの直近調査日に合わせました。API 台帳は545 ID 行のうち退役重複3件を分離し、542 operation（対応証拠539、保留3）を確認しました。変更資料全体と静的構造を再確認しました。

## 現行計画: backend 統合の拡張と互換性検証

**目的:** backend の追加・更新・切替時に、設定と応答の意味を保ち、開発者が上流固有の契約に集中できるようにする。共通化の利益を実測し、失われる情報と副作用を送信前に検出する。

**範囲:** Windows x64/MSYS2/GCC、固定 fixture、注入 executor、loopback を基本とする。実 backend・model・credential は必須にしない。POSIX の source と分岐は維持し、実測は ISS-040 の保留に従う。信頼済み WSS と vLLM Responses の保留判断は維持する。新しい公開 CLI や要求変更は自動的に追加せず、既存内部境界で効果を確認してから必要性を判断する。

**完了条件:** 代表的な生成・埋め込み・管理・画像・音声操作で、設定の意味、入力制約、応答の情報保持、副作用と寿命を検証できる。変更影響と検証対象を既存台帳から追跡でき、未知の条件は手動確認へ送る。代表操作の変更箇所、再コンパイル TU、build/test 時間を同条件で比較し、利益のない抽象化は採用しない。Windows 回帰と inventory/dispatch gate を通し、未確認範囲を明示する。

### 段階と検証

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 基準と責務 | 既存 catalog、CLI/API 台帳、wire inspection、注入 executor、比較 script を棚卸しし、共通処理と固有処理の境界、重複登録、依存 TU を代表操作で測る | 完了済み backend 統合計画、採択済み判断 | 共通化候補ごとに意味・適用範囲・既定値・変更箇所を照合。仮想追加・削除の基準を記録 | 完了 |
| 2. 操作契約と設定 | 生成・tokenize・model 管理へ型付き契約を段階適用。CLI/INI/JSON の優先、単位、未知 field、組合せ、設定の有効性を整理 | 1 で重複と固有制約を確認 | 省略・明示・境界・競合・適用外・未使用 option の反例。既定値と単位を wire で確認 | 完了（代表契約と固有制約の回帰） |
| 3. 切替と入力 | 設定変換を復元可能・近似・変換不能に分類。複合 text/画像/音声/動画と backend/model 条件を送信前に検証。設定プロファイルと不変性を検査 | 2 の意味と scope | 等価入力の wire 比較、変換不能の明示、round-trip が成立する範囲と反例を検証。backend 切替で未使用設定を黙って捨てない | 完了（共通設定の対応範囲と代表複合入力。固有設定の完全変換は対象外） |
| 4. 応答と実行 | reasoning/tool call/usage/添付の保持、stdout/stderr/binary の分離を検証。送受信・取消・保存の責務と副作用を分類し、共通化可能な lifecycle だけ抽出 | 2、3 の契約。既存 transport を再利用 | JSON/SSE/NDJSON/WS の分割、破損、重複終端、切断、遅延、取消競合を注入。binary のコピー数・メモリを測り、書込み・再試行・終了の副作用を確認 | 完了（Windows 合成・loopback、代表 buffer 所有権と working set。通信全体の allocation 数は未測定） |
| 5. 診断と互換性 | 対応条件と版の根拠を記録。接続・認証・API・model 制約の診断を分類。利用可能な場合の機能検出を設計し、旧新 route の互換性と deprecated 項目を比較 | 2〜4 の契約と既存上流根拠 | 版不明・拡張・権限不足を区別。合成応答で互換・条件付き・破壊的変更を判定。検出不能時は不明を維持 | 完了（保存 schema と合成応答による候補分類。live 検出は見送り） |
| 6. 開発・回帰支援 | 旧新実装の差分再生、代表 wire inspection、共通 schema 参照追跡、変更影響の逆引き、fixture 共有と組合せテストを整備 | 2〜5 の契約が安定 | 意図的な field 削除・条件反転で検出。既存台帳を再利用し未知の参照は手動確認へ。秘密値を出力しない | 完了（代表 mutation と影響選択の自己テスト） |
| 7. 追加・廃止の検証 | 公開登録前の adapter 試作と単独テスト、登録・CLI・仕様・test の完成度確認、廃止時の残存参照検出。依存更新の検証選択を拡張 | 6 の影響追跡と既存 launcher | 仮想追加・削除の模擬差分で登録漏れと残存参照を検出。未知の変更は全回帰へ案内。公開 CLI に試作機能を混ぜない | 完了（隔離 gate と単独 prototype を検証） |
| 8. 効果と整理 | operation/option 単位で追加作業、再生成 TU、時間、失敗検出を比較。互換性表示と変更理由を既存資料から生成できる範囲を評価 | 1 と 2〜7 の測定 | 同条件の HEAD 比較、Windows 全回帰、両 gate、資料同期。採用・見送りと未検証を記録 | 完了（代表測定。実開発工数と全体高速化は立証せず） |

### 提案の具体化と採否

- **契約と登録** は `text_backend_catalog.hpp`、`backend_operation_contract.hpp`、CLI/API 台帳を起点にする。生成・tokenize・model 管理は route と option の意味が一致する操作から着手する。単位は境界で変換し、秒/ミリ秒、byte/MiB、確率/百分率を境界値で検査する。登録・validation・wire の重複削減を測り、固有制約は adapter に残す。
- **設定と意味** は共通タスクに対する等価性、可逆性、未知 field の保持、option の組合せを検証する。比較は同じ意味を持つ入力に限定し、失われる設定と近似の理由を値を含めず示す。profile は既存 CLI/INI 優先規則を維持し、追加の永続形式は必要性が確認できる場合に評価する。代表の反例を手書きし、組合せ生成は実際の制約から絞る。
- **応答と通信** は reasoning、tool call、usage、添付の保持と、生成・保存・取消の所有者を追跡する。読み取り、生成、状態変更、削除を分類し、送信済み操作の自動再送を導入しない。同期 consumer と大容量応答のメモリを測り、時刻・乱数・順序を固定して障害を再現する。
- **診断と版** は既存の失敗分類と schema 比較を拡張する。版、起動 flag、model、拡張に依存する能力は確認根拠と結び付ける。機能検出は明示的な接続が可能な場合の候補として評価し、接続不能を非対応と断定しない。deprecated route/option と新旧 API の差は移行候補として表示する。
- **開発支援** は wire inspection、固定 fixture、変更パス選択、依存比較を再利用する。共通 schema の参照元、共通関数から利用操作への逆引き、台帳の option/test 候補を検証する。旧新の合成 request/response を差分再生し、互換性分類に人の確認が必要な条件を残す。
- **追加と廃止** は公開登録前の試作を注入 executor で検証する。実装・CLI・資料・回帰の欠落と削除時の残存参照を模擬操作で検出する。共通 fixture と固有応答を分離し、adapter 単独の検証が全体 build より有益な場合だけ target を追加する。
- **効果と履歴** は既存台帳の operation/option を重複なく数え、変更箇所・再compile・検証時間を測る。上流根拠の更新日と commit、変更理由を所管資料へ記録する。互換性表示は台帳から生成できる場合に限り導入し、別の対応表を手動管理しない。

### 追加の統合改善

既存の段階2〜8を補う。外部 backend を用意せず、合成 fixture と注入 executor で検証できる範囲から進める。公開 CLI と要求本文の変更は前提にしない。

| 順序 | 改善案と成果物 | 完了条件 |
| --- | --- | --- |
| 9. 契約の変異テスト | 固定 request/response の field 削除、型変更、終端重複、適用条件反転を少数の代表例で生成し、既存検証の検出力を確認する。段階6の fixture を再利用する | 各変異を検出したテストと未検出理由を記録。正常例は成功し、秘密値を出力しない |
| 10. 失敗注入と資源解放 | 注入 executor で送信前後の切断、取消と完了の競合、保存失敗を再現し、呼出回数・書込み・後始末を検証する。段階4の寿命検証を拡張する | 送信済み処理を再送せず、取消後の追加出力と失敗後の不正な保存がない。再現できない競合は明示する |
| 11. 上流根拠の更新差分 | API 台帳の版・確認日・参照元と保存 schema の差分を対応付け、deprecated、route 変更、未確認の拡張をレビュー候補として出す | 固定 schema の追加・削除・非推奨化を識別し、根拠が不足する場合は要確認と表示する。互換性を自動断定しない |
| 12. 認証とヘッダー境界 | HTTP・WS の認証方式、予約ヘッダー、転送先変更時の credential 扱いを代表経路で比較し、合成 credential による回帰を追加する | 予約 field の競合と不正文字を拒否し、診断・wire inspection に値が出ない。異なる接続先への credential 転送を検査する |
| 13. 変更影響の精度 | 段階6のテスト選択を header 依存・共通変換・台帳参照に照合し、誤って省かれた target を検出する。未知の依存は全回帰候補にする | 既知変更の選択結果と実行結果を比較し、選択漏れの反例を自己テストで検出する |
| 14. 操作単位の効果確認 | 生成・埋め込み・管理の代表操作で、追加時の変更箇所、依存 TU、テスト時間を段階8の基準と比較する | 同条件の結果と測定限界を記録し、利益のない共通化は見送る。保留中の実 server 検証は既存計画で管理する |

段階9〜14は一部実施済み。embedding 応答の index 重複・範囲外を合成反例で検証し、HTTP header の重複・認証競合を拒否する。既存の失敗分類と注入 executor で再送しない経路を確認した。変更影響選択には GCC 依存記録を利用できる。全操作の mutation 検出力、schema 差分の網羅、接続先変更時の認証、操作単位の効果測定は残る。

### 追加の運用契約と改善案

一覧取得、非同期処理、通信量の多い操作を代表に選ぶ。各 backend の公開契約に存在する機能だけを対象とし、暗黙の追加リクエストや自動再試行は導入しない。

| 順序 | 改善案と成果物 | 完了条件 |
| --- | --- | --- |
| 15. ページ取得の契約 | cursor、offset、limit、終端の意味を一覧 API ごとに整理する。自動巡回の必要性を評価し、必要な経路だけ注入 executor で検証する | 空ページ、重複 cursor、順序変化、上限到達、途中失敗を検出する。既存の単一ページ取得と整合し、無限巡回を防ぐ |
| 16. 非同期 job の寿命 | download、生成、取消の job ID と状態遷移を既存操作から抽出し、polling・取消・完了の責任範囲を整理する | 合成状態列で完了・失敗・不明状態・取消競合を検証。状態照会と開始操作を区別し、重複開始や無期限 polling を防ぐ |
| 17. 時間と負荷の予算 | connect/request timeout と streaming の待機、429・Retry-After・同時実行制約を transport と操作ごとに整理する。必要な範囲で時計を注入する | 仮想時計で期限境界と待機上限を検証。送信済み操作の自動再送を行わず、制限情報がない場合も安全に終了する |
| 18. 大容量転送 | multipart、base64、binary 保存のコピー・所有権・サイズ上限を代表画像・音声・動画で測る。逐次処理は効果が確認できた箇所で評価する | サイズ境界、途中切断、保存失敗でメモリと一時ファイルの後始末を確認。既存の binary 内容と出力形式を維持する |
| 19. 実行の再現性 | seed、model 識別子、backend 版、明示設定の有無が再現性へ与える影響を整理し、合成実行記録の比較を拡張する | 同一 seed でも版・model・実行条件が異なる場合は再現保証を示さない。prompt、credential、利用者 path を記録せず差の根拠を提示する |
| 20. batch と部分失敗 | embedding、複数入力、画像生成の入力順・出力対応・部分失敗を整理し、共通化可能な検査を選ぶ | 空・単一・複数・件数不一致・順序変更の fixture を検証。上流が順序を保証しない場合は ID 等の根拠を使い、対応不明を明示する |

段階15〜20は一部実施済み。ComfyUI asset list は cursor を指定しても1ページのみ取得し、非対応の sort と cursor の組合せを送信前に拒否することを検証した。OpenAI 互換 embedding は入力数と index の一意性・範囲を検証し、応答順序は保持する。画像を含む他の batch 操作と、job・時間・転送・再現性の検証は残る。追加の公開機能が必要な場合は別途判断する。

### 追加の生成品質・相互運用性改善

生成結果を後続処理へ渡す境界と model の選択を対象にする。既存の応答保持・設定比較を土台とし、上流が保証する意味を確認できる場合に共通化する。

| 順序 | 改善案と成果物 | 完了条件 |
| --- | --- | --- |
| 21. 構造化出力 | JSON mode、JSON Schema、tool 選択の対応範囲と制約を backend 別に整理し、代表 request/response の合成例を追加する | schema 非対応、拒否、切断、不正 JSON、余分な field を区別する。上流が保証しない厳密性を Hermit が保証した扱いにしない |
| 22. tool call の対応付け | tool call ID、引数の分割、結果メッセージの対応と並列呼出しを整理し、会話履歴の往復検証を追加する | 複数 call、分割 JSON、欠落 ID、重複 ID、未知 tool を代表例で検査。tool の実行は自動化せず、保持できない情報を明示する |
| 23. model 識別と選択 | model 名、alias、loaded instance、量子化・能力情報の違いを管理 API と生成 API の間で整理する。固定一覧応答で選択条件を検証する | 同名別 instance、alias 変更、未ロード、能力不明を区別する。推測で別 model に切り替えず、識別子を無断で正規化しない |
| 24. 文字と境界 | UTF-8、結合文字、絵文字、改行、JSON escape の扱いを prompt・tokenize・stream にまたがって確認し、合成 fixture を共有する | 多 byte 文字の途中分割と不正 UTF-8 を検証。文字数・byte 数・token 数を区別し、利用者入力を暗黙に正規化しない |
| 25. 会話履歴の移植 | role、system 指示、tool 結果、添付を含む履歴の backend 間移行を調査し、保持・近似・変換不能を分類する | 代表履歴の round-trip と損失例を検証。role や添付を表現できない場合は黙って削除せず、移行可否を示す |

段階21〜25は一部実施済み。Responses SSE で日本語・結合文字・絵文字・改行を含む JSON の全 byte 分割と不正 UTF-8 の拒否を検証した。構造化応答の拒否・未完了状態の保持と、並行 tool 引数の byte 分割・転送順を検証した。vLLM tokenize の Unicode 保持と送信前の不正 UTF-8 拒否を追加し、OpenAI/Ollama 履歴の role・tool ID・引数・添付の移行検査を追加した。LM Studio の複数 instance、明示的な生成 model ID、状態変更後の再取得と照会失敗を注入 executor で検証した。履歴の共通 text subset の JSON 往復と非対応形式の検出を自己テストした。backend 応答を含む往復、全 backend の prompt と model 選択は残る。既存の公開動作を変える必要がある場合は採択済み判断との整合を確認する。

### 追加のデータ整合性改善

backend を切り替えて既存データを再利用する場面を重点にする。上流の根拠がない同等性は unknown として扱い、既存データの自動変換や再生成は行わない。

| 順序 | 改善案と成果物 | 完了条件 |
| --- | --- | --- |
| 26. context 予算 | model の context 上限、入力 token、生成予約、chat template の付加分を区別し、既存の token 計算・切り詰め処理を代表 backend で照合する | 上限直前・超過・上限不明・計数不能を検証。backend が数えた値と推定値を区別し、利用者の指定なしに履歴を削除しない |
| 27. embedding 空間の互換性 | model・revision・次元・正規化・入力用途の違いを整理し、保存済みベクトルを比較可能か判定する開発用検査を評価する | 次元一致だけで互換と判定しない。既知の不一致と情報不足を固定例で区別し、再 embedding が必要な条件を示す |
| 28. 添付参照の寿命 | server-side file ID、URL、local file の有効範囲と所有者を整理し、upload・利用・削除の対応を代表 API で検証する。Gradio の upload 成功後の生成失敗と、応答 path・event ID の検証を代表例に加える | 別 backend・別接続先の ID、期限切れ、削除済み参照を区別。失敗時に利用者所有の file を削除せず、作成した資源の扱いを明示する |
| 29. 時刻と単位の整合 | usage、生成速度、duration、timestamp の単位・起点・欠測を整理し、既存の metric 比較で誤比較を検出する | 秒・ミリ秒、経過時間・絶対時刻、ゼロ・欠測を合成例で検証。根拠のない換算や推定値の実測扱いを防ぐ |
| 30. URL と経路の解釈 | backend base path、query、path segment の encoding を HTTP・WS・動的 ID 経路で照合し、境界値 fixture を共有する | 空 segment、予約文字、二重 encoding、dot segment、query 混入を検証。上流が許す ID を保持し、意図しない route 変更を拒否する |

段階26〜30は一部実施済み。HTTP backend-api と ComfyUI WebSocket の経路で不正な percent encoding と decode 後の制御文字を拒否する反例を追加した。token budget の境界値・加算 overflow・負の計数を検証し、token count 応答の整数範囲と macro の負予算を検査する。embedding の申告メタデータ比較を追加し、次元一致と revision 不一致、欠測を区別した。duration は入力元ごとの単位を明示して換算し、欠測を保持する比較を検証した。動的 ID を含む経路比較、資源所有、context 全体の上限は残る。

### 追加の運用・保守改善

複数 backend を継続運用する際の設定変更と運用判断を対象にする。既存の互換性検証を再利用し、実 server が必要な確認は環境が得られるまで保留する。

| 順序 | 改善案と成果物 | 完了条件 |
| --- | --- | --- |
| 31. 設定の版移行 | CLI・INI・JSON の変更履歴から旧設定の影響を調べ、移行可能・手動修正・廃止を示す開発用検査を評価する | 旧名、既定値変更、適用範囲変更を固定例で検出する。自動書換えや旧名の互換復活は行わず、秘密値を表示しない |
| 32. model 状態の鮮度 | model load・unload・download 後の一覧と能力情報の有効性を整理し、状態変更と再取得の関係を注入 executor で検証する | 外部変更、古い一覧、照会失敗を区別する。状態不明時に成功や利用可能を断定せず、暗黙の状態変更を行わない |
| 33. 利用量と費用の見積もり | token・画像・音声などの報告単位と料金表の対応を調べ、必要ならローカルの明示的な料金入力による参考見積もりを評価する | 実測 usage、未報告、推定、料金の適用期間を区別する。根拠不足時は金額を算出せず、実請求額と同一視しない |
| 34. 拡張 field の隔離 | 上流固有の JSON 拡張を共通設定へ混ぜた際の衝突を整理し、明示設定と拡張 field の優先・拒否規則を代表 adapter で検証する | 同名 field、予約 field、未知 field を合成例で確認する。既存の透過転送を維持し、黙った上書きや意図しない送信を検出する |
| 35. 配置構成の検証 | 同一 backend の複数接続先、reverse proxy、TLS 終端などの構成を整理し、loopback で経路と接続設定の分離を確認する | 接続先ごとの port・path・認証・timeout が混線しない。TLS の実証は既存の trusted WSS 保留条件に従い、外部 trust store を変更しない |

段階31〜35は一部実施済み。二つの loopback 接続先への embedding 要求で port・認証の分離を確認し、注入 executor で timeout と path の分離を検証した。Ollama model copy は一覧を暗黙に再取得せず、失敗時にも再送しないことを検証した。LM Studio の load・unload・download 後も一覧の再取得は明示操作とし、古い結果と照会失敗を区別する。option 契約 snapshot の比較で旧名・既定値・適用範囲の差を検出し、embedding 拡張の未知 field 保持と予約 field の拒否を検証した。実履歴からの移行判定、他の adapter の field 衝突、外部変更を含む他の状態検証は残る。33は利用量の根拠と料金入力の保守負担を評価し、利益が確認できた場合に限り実装する。

段階33ではローカル料金表と実測 usage の参考額を比較する検査を追加した。単位の重複、期間外・重複料金、通貨混在、推定値では金額を出さない。backend 固有の請求単位と料金表の対応は実環境での確認が残る。

### 追加の検証設計と分離

検証手段の独立性と複数操作の干渉を重点にする。既存の fixture、注入 executor、Windows launcher を利用し、検証専用の仕組みは効果を確認して採用する。

| 順序 | 改善案と成果物 | 完了条件 |
| --- | --- | --- |
| 36. 独立した期待値 | 代表操作の期待 wire を公式例や固定 schema から独立に作成し、実装と同じ変換処理から期待値を生成していないか点検する | 根拠と版を追跡できる。実装と期待値が同じ誤りを共有する反例を独立 fixture で検出する |
| 37. 性質に基づく検証 | JSON field 順序、等価な明示入力、stream 分割位置など、意味を保つ変形を既存テストに適用する | 成立条件を限定し、変形後の同等性と成立しない反例を検証する。失敗時は合成入力と再現 seed を示す |
| 38. セッションの分離 | 複数の要求・会話を並行に扱う内部境界で、設定、認証、stream 状態、出力先の共有有無を調べる | 注入 executor で処理を交互に進め、取消・例外が別要求へ波及しないことを確認する。現行の単一実行範囲も明示する |
| 39. 配布環境での起動 | Windows の配布物に必要な runtime DLL、設定探索、作業ディレクトリ依存を整理し、隔離した project-local 配置で smoke を行う | 開発用 PATH に依存しない起動と代表操作を検証。欠落依存は診断でき、外部環境や OS 設定を変更しない |

段階36〜39は一部実施済み。SSE の分割位置を変える検証に加え、並行 embedding 要求で model と認証の分離を注入 executor で確認した。並行 Responses stream の取消と別要求の transport 例外を同期させ、互いの結果が独立することを確認した。Windows 配布 smoke は PE import を再帰確認し、4 binary の隔離配置で help と CLI エラーの終了状態・出力分離を確認した。動的 load と配布 license、独立期待値の網羅、他の stream・出力先は残る。既存テストで充足する項目は根拠を記録し、重複実装を避ける。

### 追加の CLI 境界と検証環境

backend の統合結果をパイプや自動化から利用する場合の契約を確認する。既存の終了状態と出力分離の方針を維持し、外部状態を変更しない合成試験から着手する。

| 順序 | 改善案と成果物 | 完了条件 |
| --- | --- | --- |
| 40. 出力先の早期終了 | JSON、binary、stream の stdout を途中で閉じた場合の書込み失敗と backend 取消の境界を整理し、子プロセス試験で確認する | 出力先切断時に追加送信・再送・不正な保存を行わず、終了状態と stderr を確認する。Windows の実測結果と未検証 platform を区別する |
| 41. 検証環境の分離 | CLI/INI の探索、環境変数、作業ディレクトリ、proxy 設定が loopback と合成試験に与える影響を調べ、子プロセス単位で条件を固定する | 利用者設定を変えずに代表試験を再現し、意図しない設定混入を検出する。認証値や個人 path を記録せず、実環境確認が必要な条件を明示する |
| 42. JSON 入力の曖昧さ | request JSON と backend 固有の JSON option で重複キー、escape 表記、入れ子の処理差を調べ、既存の検証境界を整理する | 同一 object 内の重複と別 object の同名キーを区別する固定例を追加する。透過転送や既存契約への影響を確認し、拒否する範囲を決めてから実装する |
| 43. HTTP 応答情報の保持 | HTTP・stream・TCP 変換を通じて status と response header が失われる箇所を確認し、binary body の不要な複製を削減する | 重複 header、Retry-After、binary 内容を注入回帰で確認し、Windows 全回帰と隔離 smoke を通す。実 allocation 数は別途測定する |
| 44. ストリーム蓄積の上限 | LLM と Gradio の未完了行・event、および複数行 SSE の蓄積経路を点検する | 16 MiB を超える未完了データを拒否し、通常の分割入力と上限超過を回帰確認する。binary 出力全体には event 上限を適用しない |
| 45. ストリーム取消の伝播 | 検証付き chat・音声・token 生成の取消後に終端検証が走る経路を整理する | transport の取消を確認した場合は未受信の終端を要求せず、通常完了時の検証を維持する |
| 46. Backend テストの差分ビルド | 大きな LLM backend テスト TU を backend 別に分割し、既存 target と GTest 名を維持する | 全ケース本文の一致と全回帰を確認し、単一 TU 変更時の再compile 範囲を測る |
| 47. JSON 応答と検査の境界 | tokenize の整数境界と構造化出力検査の JSON キー照合を確認する | 負数・最大 unsigned 値・大文字小文字の違いを反例で検証する |
| 48. 設定比較と fixture 縮小 | 数値表記の等価性、backend 固有の値型、JSON キーの大小文字と配列形状を検査する | 異なる数値表記の等価例と不正型を区別し、縮小後も入れ子配列を保持する |
| 49. 埋め込み応答の数値境界 | OpenAI 互換の token usage と Ollama の duration・計数の符号と範囲を確認する | signed 64 bit の上限と範囲外を区別し、正常応答の保持を回帰確認する |
| 50. LM Studio 埋め込みの対応付け | REST v0 の応答 index と入力件数を照合する | 空・範囲外の index とベクトルを拒否し、正常応答を保持する |
| 51. Tokenize 要求の構築境界 | tokenize/detokenize の要求構築と通信・応答検証を分離する | 各 backend の route・field と executor への引渡しを照合し、競合入力を通信前に拒否する |
| 52. Model 操作の構築境界 | Ollama と LM Studio の model action 要求を通信前に構築できるようにする | 削除 method、認証・timeout、動的 ID の encoding と不正入力の拒否を検証する |
| 53. llama.cpp model 操作 | load/unload/download/delete の要求構築を共通の内部入口へ集約する | model query の特殊文字、sidecar、操作固有の入力制約と executor への引渡しを検証する |
| 54. LM Studio native chat | streaming と通常送信の要求構築・入力検証を共有する | model/input/stream の不正値を送信前に拒否し、認証と request body を両経路で照合する |
| 55. 応答計数の整数境界 | Ollama の duration・計数と OpenAI 互換 input token count の符号付き変換を点検する | signed 上限・unsigned 超過・負数・小数を操作ごとの契約に従い検証する |
| 56. Ollama 会話の通信構築 | chat/generate の通常・streaming で認証、timeout、header の構築を共有する | 出力形式と stream 指定の違いを維持し、Windows 全回帰を通す |
| 57. 設定比較の入力 field | OpenAI の入力 field と未知 field の照合で JSON キーの大小文字を区別する | 大文字で始まる未知 field が消えず、両入力の未変換として報告されることを自己テストする |
| 58. 音声 stream の計数 | vLLM transcription の usage 合計を安全な token parser で検査する | unsigned 境界での加算 overflow と不一致を拒否し、正常な usage を保持する |
| 59. 画像 batch のコピー削減 | KoboldCpp upscale の各画像を JSON へ再直列化せず、検証済み Base64 から直接復号する | 画像形式・件数・不正入力の既存回帰を維持する |
| 60. 画像 batch のメモリ測定 | 大容量の合成 PNG payload を2件復号し、プロセスの peak working set を測る | 内容一致を検証し、測定条件と allocation 数を測れない制約を記録する |
| 61. 会話移行の添付構造 | OpenAI Chat の multipart 入力について role と必須 field の検査を追加する | text、画像、音声、file、refusal の正常例と欠落・未知型・role 不一致を自己テストし、内容を出力しない |
| 62. Vertex AI 予測契約 | llama.cpp の予測 handler に合わせて instances と件数上限を検査し、無効な直接入力・streaming を送信前に拒否する | 正常な envelope と不正入力を注入 executor で検証し、Windows 全回帰と両 gate を通す |
| 63. 音声 batch の計数境界 | vLLM-Omni の音声 batch 応答で入力内訳と合計の加算 overflow を拒否する | 両加算の unsigned 上限超過と通常応答を回帰確認する |
| 64. Vertex AI 部分失敗 | llama.cpp の predictions 内の error を検出し、全結果を保持して失敗終了する | 成功と失敗が混在する loopback 応答で stdout と終了状態を確認する |
| 65. 非 streaming 出力失敗 | CLI の HTTP・管理・音声結果の stdout 書込みを共通検査へ移す | text・binary・stream の閉じた pipe で失敗終了し、再送しないことを隔離 smoke で確認する |
| 66. SSE media type | LLM adapter の SSE 判定を HTTP media type の大小文字を区別しない完全一致へ揃える | パラメータ付き正常値と類似した別形式を検証し、Windows 回帰を通す |
| 67. ComfyUI 履歴状態 | 履歴に明示された status の型と状態値を検査し、不正状態で保存へ進まないようにする | 上流の success/error と未知値・型違いを注入し、追加照会なしで失敗することを確認する |
| 68. 埋め込み Base64 応答 | OpenAI 互換の Base64 指定時に文字列の形式を検査し、既存の Base64 判定を再利用する | 正常応答と不正文字・padding・長さ・空文字を注入し、Windows 全回帰を通す |
| 69. 埋め込み次元の対応 | 次元指定を受け付ける backend の上流契約を確認し、指定次元と数値ベクトルの長さ、同一 batch 内の次元一致を検証する範囲を評価する | 次元指定の省略・一致・不一致を固定応答で検証する。Base64 の内部表現や backend の保証が不明な場合は推測で次元を決めない |
| 70. 埋め込み応答の複製 | Ollama 互換の大容量ベクトルを応答 JSON から直接参照し、欠落時の検証を先に行う | 正常応答と null・field 欠落を検証し、Windows 全回帰を通す |
| 71. Chat stream の nullable field | OpenAI の stream chunk と tool call delta の nullable field を上流型に合わせる | null と欠落を許容し、非 null の不正型と usage 欠落は引き続き検出する |
| 72. Chat stream の最終 usage | 最終 usage chunk の後に生成データが続く不正な順序を検出する | usage 後の追加 chunk を拒否し、正常な終端を Windows 全回帰で確認する |
| 73. 並列 tool 結果の対応 | Ollama の履歴検査で tool_call_id と tool_name の矛盾を検出する | 逆順の正常結果、名前不一致、重複結果と未完了 call を自己テストする |
| 74. 変更影響の依存欠落 | GCC の build rule に対応する依存ファイルの欠落を検出し、部分 build による検証漏れを防ぐ | 欠落・完全な合成 build tree を自己テストし、不完全な場合は全回帰を推奨する |
| 75. 変更影響の依存鮮度 | GCC の依存記録を解析し、記録対象の project file の欠落・更新を検出する | escaped path、時刻境界、削除を自己テストし、古い記録では全回帰を推奨する |
| 76. 変更影響の実 build 検証 | 新規 Windows build tree で依存選択の共有・test 専用経路を確認する | 全13 module の回帰と、共有 header の全回帰推奨・test header の対象選択を確認する |
| 77. C++ source の依存選択 | GCC 依存記録から直接 include された source の利用先も調べる | translation unit 自身と include 元を区別し、既存の静的対応と合成反例を検証する |
| 78. 生成 JSON の重複検査 | 生成 adapter の直接呼出しでも CLI と同様に重複キーを拒否する | llama.cpp、KoboldCpp、Anthropic の代表入口で transport 前の拒否を確認し、Windows 全回帰と両 gate を通す |
| 79. 汎用 API JSON の重複検査 | backend-api の直接呼出しでも重複キーを拒否する | 入れ子と escape 表記の重複を送信前に拒否し、別 object の同名キーを保持する |
| 80. Gradio の送信前検証 | modern call の API 名と出力保存依存を upload 前に検証する | 不正な経路と保存先 executor の欠落で file read・HTTP が発生しないことを確認する |
| 81. Gradio mount prefix | percent decode 後の traversal・制御文字・backslash と不正 encoding を拒否する | legacy と modern の共通入口で送信前に拒否し、Windows 全回帰を通す |
| 82. 画像・音声・decision JSON | 対象 adapter の直接呼出しでも request JSON の重複を拒否する | vLLM 画像・decision の反例と Windows 全回帰を確認する |
| 83. 会話 JSON の検証 | OpenAI Responses、LM Studio・Ollama native chat、Text Generation Web UI の直接入口に重複検査を適用する | 重複キーが transport に到達しないことと Windows 全回帰を確認する |
| 84. adapter JSON の検証範囲 | 動画・音声・vLLM 管理・ComfyUI・Stable Diffusion の構造化入力にも重複検査を適用する | 代表入口の拒否と Windows 全回帰を確認する。raw body は保持する |
| 85. 専用 JSON option の検証 | vLLM 管理と KoboldCpp grammar の専用 option に重複検査を適用する | 代表入力の送信前拒否と Windows 全回帰を確認する |
| 86. Gradio file map | legacy・modern 共通入口で重複 file index を通信前に拒否する | escape で同一になるキーの反例と Windows 全回帰を確認する |
| 87. Context 予算の証拠検査 | 合成記録の field 名と計数元の型を厳密に照合する | 大小文字違い・配列の計数元・境界値の自己テストで誤判定を防ぐ |
| 88. 会話移行の field 照合 | content と tool_calls の大小文字違いを正しい field として扱わない | 欠落の自己テストと既存の履歴移行検査を通す |
| 89. 使用量の計測元照合 | cost 推定で source の大小文字と型を確認する | 誤った field を実測と扱わず、料金推定の自己テストを通す |
| 90. model 選択の根拠照合 | model 一覧と instance・能力 field を大小文字区別で取得する | 不正な field を一致や能力ありと扱わず、選択検査の自己テストを通す |
| 91. stream 入力の重複キー | OpenAI 互換 stream の検証時に raw JSON の重複キーを拒否する | file 入力の escape 重複が transport に到達しないことと Windows 全回帰を確認する |
| 92. JSON media type | JSON の Content-Type を完全な media type として検査し、大小文字と parameter を扱う | 部分一致、不正 subtype、正常な JSON と +json の境界と Windows 全回帰を確認する |
| 93. 音声転写の JSON 応答 | llama.cpp 転写で共通の JSON media type 判定を使用する | +json の不正な転写応答を検出し、Windows 全回帰を通す |
| 94. SSE 応答の重複キー | OpenAI 互換 completion と Responses の event JSON を厳密に検査する | 分割入力と escape 表記の重複を回帰確認し、Windows 全回帰を通す |
| 95. Ollama NDJSON の終端 | generation stream の record の重複キーを拒否する | done の escape 重複を回帰確認し、Windows 全回帰を通す |
| 96. native SSE の event | LM Studio chat と llama.cpp router の event JSON の重複キーを拒否する | escape 重複の回帰と Windows 全回帰を通す |
| 97. stream JSON の共通検査 | Anthropic、vLLM の音声・画像・token・Cohere、Ollama 転写に重複キー検査を適用する | 共通 parser の重複・深さ境界と Windows 全回帰を確認する |
| 98. 状態と保存の JSON 境界 | Ollama model status と Gradio 完了応答の重複キーを拒否する | 単一・複数 record と保存前の反例、vLLM 転写の反例を Windows 全回帰で確認する |
| 99. Gradio の応答境界 | 設定・upload・送信結果・WebSocket event の JSON を厳密に検査する | event ID と message type の重複を後続処理前に拒否し、Windows 全回帰を通す |
| 100. 音声と動画の入力境界 | 転写の専用入口と Omni WebSocket の設定・入力 event を重複キー検査に通す | 音声読み込み・接続前の拒否を回帰確認し、Windows 全回帰を通す |
| 101. Realtime 転写の event | llama.cpp と vLLM の WebSocket event の重複キーを拒否する | 両 backend の session type 重複を回帰確認し、Windows 全回帰を通す |
| 102. 生成結果の比較 | 指標と duration の型・範囲・field 名を厳密に扱う | 大文字小文字の違い、非数値、変換時の overflow を自己テストする |
| 103. TCP stream の例外解放 | consumer 例外時に保持中の接続を閉じ、元の例外を伝播する | loopback で transport の破棄前に切断を確認し、Windows 全回帰を通す |
| 104. 画像・動画の復号コピー | JSON 内の base64 を参照で渡し、復号前の文字列複製を除く | 画像編集・mask の既存回帰と Windows 全回帰を確認する |
| 105. バイナリ保存境界の検証 | 保存先解決後も入力のバイト列を複製せず writer へ渡すことを確認する | 1 MiB の合成入力で pointer・長さ・書込み失敗の伝播を検証する |
| 106. TCP stream の途中切断 | 送受信エラー時にも保持中の接続を閉じる | 半閉鎖 loopback で受信例外と接続解放を確認し、Windows 全回帰を通す |
| 107. 動画 segmentation の ID | JSON の非負整数 ID を符号なしのまま照合する | 最大値と異なる ID の反例を検証し、Windows 全回帰を通す |
| 108. 大容量転送の測定 | 合成 base64 と画像 batch の working set を比較する | 同一 fixture の測定限界を記録し、効果が確認できない変更を見送る |
| 109. Ollama usage の整数境界 | 非負 JSON 整数を符号付きへ縮小せず検査する | 大きな整数の usage と System One の回帰、Windows 全回帰を通す |
| 110. System One と cloud の応答 | 重複 JSON キーを共通 parser で拒否する | usage と answer の重複を検証し、Windows 全回帰を通す |
| 111. adapter 単独試作 | 仮想 embedding adapter を production core と独立した test target で実行する | 注入 HTTP の成功・失敗、入力検証、出力 index と次元を確認。公開登録を増やさず Windows 全回帰を通す |
| 112. 新規 test target の発見 | 既存 build tree にない指定 target で CMake を再構成する | 一時 test source の追加から単独実行まで確認し、試験用 source を除去する |
| 113. embedding JSON 境界 | 応答と token ID 入力の重複キーを拒否する | escape された重複キーを含む応答の反例と Windows 全回帰を確認する |
| 114. 生成設定の上書き | typed CLI option を適用する前に request JSON の重複キーを拒否する | native、Responses、Messages の反例と Windows 全回帰を確認する |
| 115. 生成設定比較の数値精度 | OpenAI と Ollama の設定比較で極小値と整数を丸めずに比較する | 等価な表記、極小値、異なる大整数の PowerShell self-test を確認する |
| 116. 設定移行候補の分類 | option 契約の削除を移行候補・廃止・手動確認に分類する | 移行先の存在と型・既定値・範囲の一致、null と欠落、field 名の大小文字を自己テストで確認する |
| 117. 生成設定の wire 比較 | CLI の共通生成設定を vLLM と Ollama の実 request で照合する | completions と chat、ゼロと非ゼロの温度で token 上限・top-p・停止列の対応を回帰確認する |
| 118. seed と penalty の wire 比較 | 共通生成設定の比較を seed と frequency/presence penalty に広げる | 明示したゼロと非ゼロ、Ollama の省略時の field 不在を CLI 回帰で確認する |
| 119. 料金期間と計数の検証 | ローカル費用推定で field 名・時刻 offset・期間・token 整数を検査する | offset の等価境界、大小文字違い、空期間、端数 token の自己テストを確認する |
| 120. model 一覧の再取得比較 | 保存済み LM Studio 一覧と再取得結果の観測状態を比較する | 並び替え、能力変更、unload、重複、照会失敗、未再取得を自己テストする |
| 121. model 再照会の失敗境界 | 状態変更後の一覧照会失敗と外部変更を注入 executor で確認する | 過去の観測を保持し、失敗を伝播し、自動再照会・再送しないことを検証する |
| 122. download 状態列の検査 | LM Studio の download 応答列から job ID と終端の整合を検査する | 完了・失敗・未知状態・別 job・終端後の応答を自己テストし、暗黙に polling しない |
| 123. 生成設定の優先順位 | CLI と INI の明示設定を実際の生成 request で照合する | vLLM と Ollama で CLI 優先、INI の継承、ゼロ値、出所の記録を検証する |
| 124. 動画と音声の応答所有権 | 動画取得と音声応答の不要な body コピーを除く | 1 MiB の注入応答でバッファの移動と内容の長さを確認する |
| 125. native chat 応答の変異 | 独立 fixture の LM Studio 応答を変異させて adapter に注入する | 必須 field 欠落、型違い、負値、未知出力を拒否し、再送しないことを確認する |
| 126. embedding 指定次元 | vLLM と Ollama native の指定次元を応答と照合する | 2件の入力で一致と片方の次元欠落を注入し、失敗時に再送しないことを確認する |
| 127. schema 能力根拠の型 | 保存 OpenAPI の path と operation の型を検査する | 不正 schema と未記載を区別し、field 名と HTTP method の扱いを自己テストする |
| 128. HTTP header の送信境界 | 認証 option と直接設定した header を送信前に検証する | 制御文字、不正な field 名、大小文字の異なる認証重複を拒否し、executor 未呼出しを確認する |
| 129. 認証有無の表示 | wire inspection の認証有無を API key header にも対応させる | Authorization、X-API-Key、API-Key と非認証 header を値を出さずに識別する |
| 130. stream 受信数の整合 | Windows・POSIX HTTPS の直接 stream executor で callback へ渡した byte 数を記録する | 取消を含む受信数、空 handler 拒否、取消後の callback 抑止を検証する |
| 131. Content-Type の転送整合 | TCP から型消去 request への変換と WinHTTP で Content-Type の重複送信を防ぐ | 固有 media type を一度だけ保持し、Windows 全回帰を通す |
| 132. 音声 batch の復号回避 | vLLM-Omni batch 応答の検証では Base64 の形式だけを検査する | 不正・空の音声を拒否し、大容量の有効な音声を保持する |
| 133. segmentation mask の部分復号 | 画像 PNG と動画 MP4 の検証で Base64 全体の復号を避ける | 全体の形式と先頭 signature を確認し、大容量と破損入力を回帰検証する |
| 134. WinHTTP timeout の整数境界 | HTTP と WebSocket の signed millisecond 変換を共通化する | 0、最大値、最大値超過を検査し、負の timeout への変換を防ぐ |
| 135. 動画応答の検証共通化 | depth と bodies の Base64・MP4・NPZ 検証を共有する | 正常な binary と形式不一致・破損を回帰検証する |
| 136. Base64 の文字集合 | ロケールに依存する文字分類を ASCII の Base64 alphabet に限定する | 非 ASCII、NUL、途中 padding を拒否し、正常な境界を検証する |
| 137. HTTPS stream の直接呼出し | platform executor も空 handler を接続前に拒否する | wrapper を経由しない呼出しと Windows 全回帰を確認する |
| 138. tokenizer 応答の一意性 | KoboldCpp・vLLM の tokenize/detokenize 応答で重複キーと過剰な入れ子を拒否する | 両 backend の重複キー回帰と Windows 全14 module、両 gate を確認する |
| 139. 共通生成設定の往復 | 開発用比較 script で OpenAI・Ollama の共通設定を双方向に変換して照合する | 両方向の明示値・停止列と変換不能 field を自己テストする |
| 140. stream 並行利用 | 同じ HTTP stream executor の取消と consumer 例外の分離を確認する | 同期した二要求で callback 抑止と例外伝播、受信数を検証する |
| 141. 会話履歴の入力境界 | chat history の重複キーと非配列を送信前に拒否する | 不正履歴で HTTP と保存が呼ばれないことを回帰確認する |
| 142. 変更影響の保守的な選択 | production TU の実行時依存を include 記録だけで限定しない | production 変更で全回帰を提示し、選択 script の自己テストを確認する |
| 143. 大容量 body の所有権 | request 構築と vLLM-Omni 画像 file 応答でバッファ移動を検証する | 4 MiB request と 1 MiB 画像でポインタと内容境界を確認する |
| 144. multipart の再割り当て | 音声・動画の最初の大容量 part に必要な領域を先に確保する | 既存 multipart の内容と Windows 全回帰を確認する |
| 145. 操作別の効果測定 | 生成・埋め込み・管理の代表 source と共有 header の依存数を分類する | 同じ build tree と target で再コンパイル・回帰時間を測り、測定限界を記録する |
| 146. 生成条件と一括取消の検証 | 生成条件の型を比較し、ComfyUI 一括取消の入力を上流 schema に合わせる | 不正な条件の自己テスト、UUID・件数・追加 field の回帰、Windows 全回帰と両 gate を確認する |
| 147. 共通生成設定の値域 | OpenAI・Ollama の往復を Hermit の共通 CLI 値域に限定する | 全7 field の両方向と範囲外・停止列境界を自己テストする |
| 148. TCP stream の同時終了 | 取消と consumer 例外を別々の実 loopback 接続で同時に発生させる | 両接続の切断と例外伝播を確認し、Windows 全回帰を実行する |
| 149. TCP adapter の binary 応答 | HTTP executor から Beast response への body 移動を確認する | 4 MiB のバッファ同一性と内容を回帰検証する |
| 150. tokenizer 拡張 field | 全 tokenizer adapter で未知 field の保持と入力衝突の拒否を検証する | 予約入力と messages の競合が transport に到達しないことを確認する |
| 151. 音声 multipart の衝突 | timestamp の配列名と直接指定名の衝突を拒否する | 不正な field 名・予約名・配列要素と競合が送信されないことを検証する |
| 152. 画像・音声応答の重複キー | JSON 応答を共通の一意キー検証へ移す | 重複した data・text を拒否する回帰と Windows 全回帰を確認する |
| 153. llama.cpp 生成応答の重複キー | native completion・管理・予測の JSON 応答を共通 parser で検証する | 重複 content の拒否と Windows 全回帰を確認する |
| 154. 会話応答の重複キー | Anthropic・LM Studio・Ollama の JSON 応答と Ollama NDJSON を共通 parser で検証する | 重複キーの拒否と Windows 全回帰を確認する |
| 155. Responses と診断応答の重複キー | OpenAI 互換 Responses・token count・Text Generation Web UI の診断 JSON を共通 parser で検証する | 重複 ID・計数の拒否と Windows 全回帰を確認する |
| 156. option 契約の構造比較 | JSON object の field 順序に依存しない設定契約比較を行う | object の並べ替え、配列順序の変更、null を自己テストする |
| 157. schema pointer の解決 | URI fragment を復号してから JSON pointer を分割し、配列 index と escape を検証する | percent encoding、~0/~1、無効 index、循環参照を自己テストする |
| 158. schema 変更の影響範囲 | 文書ルート参照と直接変更 route の間接利用元を候補へ含める | 循環、直接・間接候補、入力型と Unicode の差分を自己テストする |
| 159. ComfyUI asset 応答 | 一覧・作成・状態変更の JSON 重複キーを共通検査し、単体 record の再解析を除く | 重複キーと単体 record の正常・異常例、Windows 全回帰と両 gate を確認する |
| 160. ComfyUI 生成履歴 | 生成受付と履歴の重複 JSON キーを拒否し、誤った ID による polling を防ぐ | 重複 ID・状態の反例で追加照会が発生せず、Windows 全回帰と両 gate が成功する |
| 161. ComfyUI 管理応答 | model、settings、subgraph、node catalog の重複キーを検査する | 正常応答と重複キーの反例、Windows 全回帰と両 gate を確認する |
| 162. ComfyUI upload と WebSocket | upload 応答と送信 text frame の重複キーを拒否する | 重複 frame が接続前に拒否され、Windows 全回帰と両 gate が成功する |
| 163. Windows 配布の確認 | 静的 import の実測から GCC runtime 通知を整理し、隔離 wire inspection を追加する | 現行 binary の隔離起動と通知原文の一致を確認し、動的 load と配布条件の確認範囲を明示する |
| 164. JSON 編集の適用順 | Merge Patch と順序付き JSON Pointer 編集の境界を確認する | escape、null、配列、無効な編集と部分変更の非確定を回帰検証する |
| 165. 画像生成 CLI の JSON | script 引数と override settings の重複キーを入力時に拒否する | CLI の usage error と Windows 全回帰、両 gate を確認する |
| 166. Gradio ファイル入力 | JSON と gallery captions の重複キーを拒否し、gallery の入力順を保持する | 生成前の拒否と既存 gallery 順序の回帰、Windows 全回帰を確認する |
| 167. 画像生成 JSON の適用順 | txt2img/img2img の追加 JSON が既存 field を置換し、nested object と null をそのまま渡す契約を検証する | typed 設定との競合、script の置換、Windows 全回帰と両 gate を確認する |
| 168. 差分比較の入力形状 | Windows PowerShell が展開する JSON の最上位配列を保持し、scalar・null と区別する | 空・単一・入れ子配列と不正な入力を比較 script の自己テストで確認する |
| 169. llama.cpp tokenizer の独立契約 | 公式の tokenize/detokenize 例を固定 fixture として追加し、catalog から独立して通信内容を確認する | 両 route の method・JSON と応答保持を注入 executor で検証し、Windows 全回帰と両 gate を通す |
| 170. llama.cpp tokenizer の応答契約 | tokenize の ID/piece と detokenize の content を検証し、不正な option を送信前に拒否する | 文字列・byte piece、型不一致・重複キー・不正 byte の回帰と Windows 全回帰を確認する |
| 171. 実装の差分再生 | 固定入力から生成・埋め込み・管理・tokenizer の実装出力を採取し、二つの build を比較する | 同じシナリオの採取と比較 script、Windows 全回帰と両 gate を確認する |
| 172. revision 間の差分再生 | 同じ採取コードを Git revision と現行へ適用し、executor 境界で比較する | HEAD の隔離 build と現行 build を実行し、比較件数と変更 path を確認する |
| 173. 応答と失敗の差分再生 | 会話生成とモデル管理の成功・不正応答・HTTP 失敗を注入し、呼出回数と結果を比較する | 合成応答で期待分類を検証し、同一 build 比較と比較器の自己テストを通す |
| 174. 画像・音声の差分再生 | Stable Diffusion と Style-Bert-VITS2 の合成応答から binary 出力と失敗を比較する | 成功時の byte 列、空画像・不正 WAV の拒否と呼出回数を検証し、HEAD と現行を比較する |
| 175. 比較 JSON の厳密化 | キーの大小文字、重複キー、数値精度による誤一致を防ぐ | 厳密な JSON 読み取りの自己テストと既存の再生比較を実行する |
| 176. 差分検出の自動判定 | 再生比較で差分がある場合に任意で失敗を返す | 異なる数値で失敗し、除外指定では成功することを確認する |
| 177. 埋め込みと Responses の差分再生 | 埋め込みの重複 index と Responses の拡張 field・不正応答を比較する | 合成応答の期待分類と HEAD の隔離 build を検証する |
| 178. 通信設定の差分再生 | 認証有無、timeout、header、TLS、受理 status を比較する | 固定入力で期待値と HEAD の隔離 build 比較を確認する |
| 179. TCP request 構築の共有 | 通常送信と streaming の HTTP request 構築を共通化する | 全 method と content type、認証、追加 header、binary body の一致を Windows 全回帰で確認する |
| 180. 画像 multipart の入力衝突 | vLLM segmentation の JSON 拡張と画像 file の重複を拒否する | 重複入力で file 読込みと送信が起きず、Windows 全回帰が成功する |
| 181. 画像編集の入力衝突 | URL 指定時も vLLM 画像編集の JSON 内 image field を拒否する | URL と image・image[] の競合を回帰検証し、仕様を同期する |
| 182. schema と option 比較の厳密化 | 重複キーと数値精度による誤判定、未解決 path 参照の欠落判定を防ぐ | schema と契約比較の自己テストで反例を確認する |
| 183. 生成設定の入力精度 | JSON 変換で失われる値や重複キーを検出する | 高精度数値と重複キーの拒否、既存の往復自己テストを確認する |
| 184. モデル応答の一意キー | OpenAI 互換モデル一覧・詳細と llama.cpp health の重複キーを拒否する | 入れ子と状態 field の反例、Windows 全回帰と両 gate を確認する |
| 185. マルチメディア応答の一意キー | vLLM-Omni 画像・音声・動画の構造化応答を共通 parser で検証する | 重複した寸法 field の反例と Windows 全回帰を確認する |
| 186. 管理応答の一意キー | Ollama・llama.cpp の model 操作と LoRA の構造化応答に一意キー検証を適用する | version の重複を拒否し、Windows 全回帰と両 gate を確認する |
| 187. 音声・render 応答の一意キー | KoboldCpp・vLLM-Omni の音声管理と vLLM render/derender の JSON 応答を検証する | 音声一覧と render の重複キーを拒否し、Windows 全回帰と両 gate を確認する |
| 188. 画像カタログ応答の一意キー | KoboldCpp の画像 options・model・関連一覧の JSON 応答を検証する | 入れ子と一覧の重複キーを拒否し、Windows 全回帰と両 gate を確認する |
| 189. Decisions 応答の一意キー | LM Studio と vLLM の Decisions 応答を共通 parser で検証する | answers の重複を拒否し、Windows 全回帰と両 gate を確認する |
| 190. Text Generation Web UI 応答 | 構造化応答の一意キー検証と moderation の不正な単一結果の扱いを確認する | 不正な結果と重複キーを契約エラーとして拒否し、Windows 全回帰と両 gate を確認する |
| 191. llama.cpp runtime 応答 | slot・properties・template の構造化応答を共通 parser で検証する | slot と prompt の重複を拒否し、Windows 全回帰と両 gate を確認する |
| 192. Cohere 応答 | vLLM の Cohere chat/embed の JSON 応答を共通 parser で検証する | 入れ子の重複キーを拒否し、Windows 全回帰と両 gate を確認する |
| 193. 検索・画像・管理応答 | rerank、KoboldCpp 画像・管理、model 操作、音楽準備の JSON 応答を検証する | score と grammar の重複を拒否し、Windows 全回帰と両 gate を確認する |
| 194. vLLM server 応答 | server action の JSON 応答検証を共通 parser に統一する | version の重複を拒否し、Windows 全回帰と両 gate を確認する |
| 195. readiness エラーの秘匿 | vLLM readiness の HTTP 503 で server 本文を公開例外へ含めない | 503 と固定の診断文を検証し、Windows 全回帰と両 gate を確認する |
| 196. HTTP エラーの判定 | 重複キーを含む 501 応答から frontend を誤判定しない | 通常の HTTP status 例外に戻ることを確認する |
| 197. WebSocket 取消競合 | Windows の受信停止・例外後に送信 source を再呼出ししない | callback 停止後の呼出しと接続解放を loopback で確認する |
| 198. 設定往復の境界 | 共通生成設定の整数上限、Unicode 停止列、null options を検証する | 変換不能と文字列差異の自己テストを実行する |
| 199. TCP 応答の移動 | TCP の応答返却で const による string body のコピーを防ぐ | Windows 全回帰と両 gate を確認する。通信内部の allocation 総数は別途測定する |
| 200. 変更影響選択の入力境界 | 相対パスの正規化と header 変更時の保守的な選択を検証する | 親 directory 参照・未知パス・依存記録のない header で全回帰を推奨する |
| 201. TCP stream の失敗時解放 | HTTP エラーの未読 body を破棄し接続を閉じる | loopback で body 未受渡し・status/header 保持・接続解放を確認する |
| 202. 複合メディアの送信 | 画像・音声・動画の組合せを対応 backend ごとに確認する | loopback で順序・形式・base64 を確認し、Windows 全回帰と両 gate を実行する |
| 203. 統合効果の実測 | 代表 TU と fresh build の HEAD 比較を記録する | 同一 flags の交互 compile、差分再生成数、全回帰の結果と測定限界を確認する |
| 204. 大容量 multipart 入力 | 複数画像と mask の binary upload を検証する | 注入 executor で順序・内容・終端を確認し、合成プロセスの peak working set を測る |
| 205. batch 保存の途中失敗 | 音声 batch の保存先が途中で書込み不能になった場合を検証する | 成功済みファイルを保持し、失敗後の保存と summary 出力を停止することを loopback で確認する |
| 206. Gradio 添付の保存時点 | complete event 後も stream が失敗する場合の出力副作用を防ぐ | upload・submit・HTTP status・終端・切断の失敗で、保存と追加 file 要求が発生しないことを注入試験する |
| 207. Gradio 複数添付の事前検証 | 後続の不正な FileData による先行添付の部分保存を防ぐ | traversal・未知 route・欠落 URL を含む一覧で取得と保存が始まらないことを確認する |
| 208. Gradio 保存失敗の停止 | 複数添付の書込み失敗後に後続取得を停止する | 2件目の保存失敗を注入し、3件目の取得・保存と summary 出力がないことを確認する |
| 209. Gradio ローカル添付の入力境界 | 空 path と NUL を含む path を upload 前に拒否する | 複数添付の後半が不正な場合も file read・通信が始まらないことを確認する |
| 210. context 予算の入力精度 | 予算 JSON の重複キーと変換による値の変化を拒否する | escape された重複キー、非整数、最大整数境界の自己テストを確認する |
| 211. 構造化出力検査の入力精度 | request JSON の重複キーと変換損失を拒否する | 入れ子の escape 重複キーと非 object の自己テストを確認する |
| 212. download 観測列の入力精度 | 状態の重複キーと変換損失を拒否する | 単一要素の配列保持と重複キーの自己テストを確認する |
| 213. model snapshot の入力精度 | model 一覧と再取得結果の重複キーと変換損失を拒否する | 入れ子の重複キー、空一覧、精度損失の自己テストを確認する |
| 214. 料金見積もりの入力精度 | usage と料金表の重複キーと変換損失を拒否する | 重複キー、高精度数値、料金表の配列形状の自己テストを確認する |
| 215. OpenAPI 比較の入力精度 | schema の重複キーと変換損失を拒否する | escape 重複キー、高精度数値、paths の型を自己テストする |
| 216. 埋め込み比較の入力精度 | model metadata の重複キーと変換損失を拒否する | 重複キーと非 object の自己テストを確認する |
| 217. 生成結果比較の入力精度 | metrics の重複キーと変換損失を拒否する | 高精度数値と正常値の自己テストを確認する |
| 218. 会話移行の入力精度 | 履歴と tool 引数 JSON の重複キーと変換損失を拒否する | escape 重複キー、精度損失、既存往復の自己テストを確認する |
| 219. 展開後の context 予算 | macro と generation prefix を展開してから切り詰める | 展開で増えた行の除外と prefix の出力保持を Windows 回帰で確認する |
| 220. 全文 token 予算 | completions の候補全文を再計数し、改行を保持して末尾行を除く | 非加算的 tokenizer、負の計数、予約境界を検証する |
| 221. Gradio 添付名の事前検証 | 全添付の filename を読み取り前に検証する | 後半の不正 filename で先行 file read・通信が発生しないことを確認する |
| 222. ComfyUI userdata 経路 | remote path の ASCII 制御文字を送信前に拒否する | source と destination の制御文字で通信が発生しないことを Windows 回帰で確認する |
| 223. ComfyUI node class 経路 | dot segment、backslash、制御文字を送信前に拒否する | slash を含む class 名の encode と不正 selector の通信抑止を Windows 回帰で確認する |
| 224. ComfyUI model folder 経路 | models-folder の dot segment、backslash、制御文字を送信前に拒否する | nested folder の encode と不正 selector の通信抑止を Windows 回帰で確認する |
| 225. ComfyUI HTTP・WS 経路 | 両経路で percent encoding と decode 後の経路を同じ規則で検証する | 不正経路で file read と送信が始まらず、Windows 全回帰が成功することを確認する |
| 226. context 予算の backend 境界 | backend 未設定時に prompt truncation を拒否する | 注入計数の有無にかかわらず例外を返すことを Windows 回帰で確認する |
| 227. Gradio upload 参照の寿命 | upload 応答にも server file path 検証を適用する | traversal・外部 URL・network path を生成要求前に拒否し、Windows 回帰を確認する |
| 228. 利用量の単位境界 | 生成結果比較で token・byte の端数を拒否する | 時間の小数を保持し、token・byte の端数を PowerShell 自己テストで拒否する |
| 229. 配布 smoke の出力分離 | subprocess の stdout・stderr を並行して読み取る | Windows 隔離起動と失敗時の終了状態を確認する |
| 230. 生成速度の単位 | 明示された評価 token 数と評価 duration から毎秒速度を比較する | 異なる時間単位、ゼロ時間、欠測を自己テストする |
| 231. history polling の残時間 | ComfyUI history の接続・要求 timeout を残り予算以内に設定する | 仮想時計による残時間と Windows 全回帰を確認する |
| 232. history timeout の端数 | 接続待機が要求予算を超えないことを仮想時計で検証する | 250 ms 残存時の両 timeout と polling 終了を確認する |
| 233. 絶対時刻の比較 | Unix 秒を明示した場合だけ生成結果の作成時刻を比較する | epoch、欠測、不正型・範囲の自己テストを確認する |
| 234. JSON 時刻文字列 | PowerShell の日時自動変換を抑えて元の JSON 文字列を保持する | ISO 時刻の読み取りと JSON 往復の自己テストを確認する |
| 235. 料金・schema の JSON 文字列 | 料金見積もりと OpenAPI 比較でも日時文字列を保持する | 両自己テストと空料金配列の検証を確認する |
| 236. legacy embedding の拡張競合 | Ollama legacy の prompt を拡張 JSON で上書きできないようにする | 競合拒否と未知 field の保持を Windows 回帰で確認する |
| 237. embedding 入力 field の競合 | input と content の混在を選択 route に応じて拒否する | Ollama と llama.cpp の反例を Windows 回帰で確認する |
| 238. llama.cpp embedding 応答 | OpenAI-compatible route に共通の record・usage・index 検証を適用する | 正常応答と欠落・不正値を Windows 回帰で確認する |
| 239. Base64 embedding 長 | float32 の byte 長と record 間の次元を照合する | 不正長・次元不一致を Windows 回帰で確認する |
| 240. HTTP 経路検証の共有 | ComfyUI と backend-api の local target 検査を共通化する | encoded traversal・制御文字・不正 query と正常な encoded ID を Windows 回帰で確認する |
| 241. 添付参照の観測検査 | 接続先・所有者・削除・鮮度を含む観測列を開発用に検査する | 別接続先、期限切れ、削除済み、利用者所有資源の削除を自己テストする |
| 242. Windows runtime notice | 配布 smoke の DLL を MSYS2 package metadata と照合する | 所有 package・版・license・notice の有無と未解決 DLL を確認する |
| 243. llama.cpp embedding 独立契約 | 上流の応答構築を根拠とする固定 fixture を追加する | request と応答および index 重複の反例を回帰で確認する |
| 244. Ollama 並行 stream | native generate の応答断片と失敗を要求ごとに分離する | 同時進行する正常要求と transport 失敗を Windows 回帰で確認する |
| 245. NDJSON chunk 境界 | Ollama の複数 record を含む大きな受信 chunk を順次処理する | 個別 record の上限と複数 record の合計を区別して Windows 回帰で確認する |
| 246. SSE chunk 境界 | 各 SSE adapter の受信 chunk を分割して pending event を制限する | 大きな複数イベントと既存の分割・終端検証を Windows 回帰で確認する |
| 247. 動画 binary 保存 | vLLM-Omni の最初の binary frame を直接書き込み、空の先行書込みを除く | writer の呼出回数・buffer 所有・不正な終端件数と保存失敗を Windows 回帰で確認する |
| 248. Anthropic token count | 非負 token 数の検証で unsigned 値を保持する | count と usage の整数境界、負数・小数を Windows 回帰で確認する |
| 249. WebSocket と音楽 JSON | WebSocket の送信 event と KoboldCpp 音楽 plan の重複キーを送信前に拒否する | escape で一致するキーと file 入力を注入境界で検証する |
| 250. 動画補助 JSON | vLLM-Omni の frames・intrinsics file に重複キー検査を適用する | 重複を含む file 入力が通信前に拒否されることを確認する |
| 251. token limit 競合 | vLLM Chat Completions の二種類の limit field の競合を検査する | JSON の競合拒否と明示 CLI 上書きを検証する |
| 252. 生成設定の limit 比較 | Chat の reasoning token を含み得る上限を比較時に区別する | 異なる値と条件付き一致、両 field の競合を自己テストする |
| 253. 生成設定の往復変換 | 条件付きの token 上限を損失のない変換から除外する | 未変換の報告を自己テストする |
| 254. 会話履歴の比較 | JSON 配列の空・単一要素と Unicode の比較を保持する | 会話移行の自己テストを確認する |
| 255. stream choice の対応 | 同一 chunk 内の choice index 重複を拒否する | 分割された正常な choice と重複入力を Windows 回帰で確認する |
| 256. stream tool の対応 | 同一 delta 内の tool index 重複を拒否する | 並列 tool の分割と重複入力を Windows 回帰で確認する |
| 257. WinHTTP 長さ変換 | HTTP と WebSocket の長さを Windows API の型へ安全に変換する | int と DWORD の境界と超過拒否を Windows 回帰で確認する |
| 258. ComfyUI timeout の伝達 | TCP 経路でも history polling の残時間を要求へ渡す | 要求単位の timeout と Windows 回帰を確認する |
| 259. TCP deadline の実効性 | Beast の非同期操作で接続・送受信の deadline を適用する | 応答停止時の通常・stream 読取りを loopback で検証する |
| 260. DNS 失敗の分類 | 名前解決の失敗を DNS 専用例外へ統一する | 無効な service の回帰と Windows 全回帰を確認する |
| 261. HEAD 応答 | HTTP HEAD の Content-Length を受信 body として待たない | 通常・stream の loopback 回帰で確認する |
| 262. stream timeout の伝達 | TCP stream へ要求単位の timeout を渡し、未指定時は CLI 設定を適用する | 注入 executor の timeout・取消回帰と Windows 全回帰で確認する |
| 263. 統合 gate の検出力 | 隔離コピーで CLI 登録漏れと dispatch 不整合を模擬する | baseline の成功と両 mutation の拒否を launcher 経由で確認する |
| 264. HTTP informational response | TCP で途中の 1xx を読み進め、最終応答を返す | 通常・stream の loopback で 100・103 と最終応答を検証する |
| 265. Responses stream の差分再生 | 分割・未完了・重複終端・取消を合成 replay に含める | 期待分類と呼出回数を検査し HEAD と現行を比較する |
| 266. Windows 接続 port | WinHTTP と WebSocket の port 変換で切り詰めと部分解釈を拒否する | 1・65535 と範囲外・非数値の境界回帰を確認する |
| 267. Ollama NDJSON 差分再生 | 成功・未完了・重複終端・取消を replay に追加する | HEAD 比較で取消後の終端検証の差を分類する |
| 268. HTTP header の競合 | 注入 request の header 名を大小文字を区別せず検査する | 重複 header を transport 呼出し前に拒否する回帰を確認する |
| 269. SD query option の適用 | progress と Gradio info の未知 field を拒否する | 未使用 field の送信前拒否と Windows 全回帰を確認する |
| 270. 差分レビューと binary 所有権 | replay の変更 path をレビュー対象別に分類し、音声応答の buffer 移動を検査する | 比較器の自己テスト、Windows 全回帰と両 gate を確認する |

各項目は既存 runtime・配布試験の再利用を先に評価する。公開 option の追加や OS 設定変更は前提にしない。Windows の閉じた stdout pipe を subprocess と loopback で検証し、書込み失敗を runtime error に分類した。INI の読み込み、CLI 優先、設定無効化を隔離 subprocess で確認した。動画 binary 保存失敗後の停止は注入試験で確認した。各 backend の WebSocket と proxy を必要とする実環境は未検証。

代表操作の差分測定では、Windows x64/MSYS2/GCC の同じ build tree で各 source の更新時刻を一時変更した。生成・埋め込み・model 管理は各1 TU が再compileされ、対象3 module の build/test は順に46.66 s、44.87 s、44.53 s で成功した。CTest 部分は30.58 s、29.90 s、30.01 s。更新時刻は復元した。

同じ GCC flags で HEAD と現行の代表 TU を交互に2回 compile した。生成は HEAD 7.60 / 7.28 s、現行 6.38 / 6.40 s、埋め込みは HEAD 6.07 / 5.37 s、現行 5.49 / 5.46 s、model 管理は HEAD 11.55 / 8.86 s、現行 9.32 / 7.89 s だった。少数回の測定であり、環境負荷による変動を含む。

ccache を無効にした fresh build と全 test の比較は HEAD 273.54 s（13 module）、現行 286.98 s（14 module）で成功した。HEAD を先に実行した1組の比較であり、テスト構成も異なるため全体高速化は確認できない。新規 backend 全体の開発工数はこれらの測定から確定できない。
### 再点検と実行順

段階1〜8の代表契約、合成検証、測定と採否の整理を完了した。実環境を必要とする確認は既存の Windows 検証計画と保留条件に従う。要求本文は変更しない。

### 実施結果

- 追加の Windows x64/MSYS2/GCC 回帰で全13 module が成功した。CLI inventory と runtime dispatch gate も成功した。embedding index の重複・範囲外、HTTP header の競合、HTTP path の不正 encoding と制御文字、並行 embedding の設定分離を合成テストで確認した。実 backend の互換性検証は未実施。

- tokenize/detokenize の route・field と model action の route・副作用を内部契約に集約した。backend 固有の入力・応答検証は handler に残した。生成の音声・動画対応を CLI と test で共有した。明示ゼロと未指定の Ollama 設定、非テキスト Responses の保持、text・画像・音声・動画の同時送信を検証した。SSE は全分割位置と重複終端を検証した。
- schema のローカル参照追跡、合成応答の差分比較、共通生成設定の比較、保存 schema の能力根拠確認、廃止名の残存検索を追加した。各 script の自己テストが成功した。live 能力検出は外部状態と認証に依存するため採用せず、未確認を unknown とする。
- 登録模擬は baseline と現行で各2ファイルを検出した。全追加工数の測定ではない。GCC 依存ファイルでは catalog 9/130、config 126/130 TU が参照する。単独 TU の交互測定は embedding が baseline 5.83/5.44秒、現行 5.82/5.47秒、token が baseline 5.15/5.02秒、現行 5.08/5.03秒だった。改善効果は判定できない。
- Windows x64/MSYS2/GCC、Release `-O1`、並列7、ccache 無効の fresh build と全テストは HEAD 296.20秒、現行 274.95秒で各13/13成功した。順序と OS cache の影響があり、速度改善の根拠にはしない。CLI inventory と runtime dispatch gate は成功した。固定 stream buffer テストの sampled peak working set は 2,760,704 byte だった。実通信のメモリやコピー数を表す値ではない。
- 残る検証は設定の完全な可逆変換、全 backend の未知 field と複合入力、stream 取消競合と binary コピー数、版別の live 互換性、adapter 単独の追加工数。共通設定の比較は対応する field に限定し、未知の設定は値を表示せず報告する。実 backend の能力と版を確認できる環境が得られた際に live 互換性を検証する。コピー数と adapter 単独 build は代表操作で測定可能な場合に再評価する。新規公開変換機能や lifecycle 抽象化の導入は効果を確認できるまで見送る。POSIX、trusted WSS、vLLM Responses の保留は維持する。

- 追加の単独 TU 比較では embedding が baseline 5.83/5.18秒、現行 5.30/5.30秒、token が baseline 5.15/4.85秒、現行 4.94/4.85秒だった。交互に各2回測定した値で、差分の高速化や adapter 追加工数を立証するには不足する。
- 動画・音楽・音声の応答返却で、const により移動できない場合の binary body の複製を避ける。実 allocation 数と通信時 peak は未測定。
- 段階43は Windows で完了した。streaming の各 adapter が HTTP status 例外へ response header を渡し、Retry-After の秒数を共通分類へ引き継ぐ。Stable Diffusion と音声 stream の失敗時の保持、TCP 変換での重複 response header の保持を回帰検証した。Windows 全13 module、両 gate、隔離 CLI・配布 smoke、開発支援 script の自己テスト18件が成功した。
- 段階25の履歴検査は Ollama の上流型にある tool ID を保持し、ID または tool_name と結果の対応を検査する。段階3の設定比較では Ollama の options 外の think・format 等を未変換として報告する。両 script の自己テストが成功した。
- 段階25では ID 付き tool call と文字列履歴の双方向往復を検査し、引数 JSON の順序差を正規化した。段階3では共通設定の型と options の大小文字を検査する。Ollama generate の NDJSON に共通の未完了行上限と取消処理を適用し、Windows 全13 module と両 gate が成功した。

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

段階30では、動的 ID のドット成分・backslash・制御文字の送信前拒否を OpenAI 互換モデル、LM Studio、Ollama account、vLLM-Omni video、SageMaker LoRA、ComfyUI の該当経路へ適用しました。予約文字を含む通常の ID は segment builder で保持します。Windows 全13 test module と inventory・dispatch gate は成功しました。その他の URL 経路の網羅性は継続確認します。

段階28の Gradio 添付では upload 応答の空 path・制御文字と、不正な modern event ID を後続通信前に拒否する回帰を追加しました。upload 後の資源削除は server の所有権を推定できないため行いません。Windows 全13 module と両 gate は成功しました。backend 全体の資源寿命は継続確認します。

段階26では context 上限・入力・生成予約・template 付加分を明示した合成記録の検査を追加しました。計数元と重複の有無が確認できない場合は判定を unknown とします。実 backend の template 計数が取得できない経路は引き続き未検証です。

段階20の vLLM-Omni 画像生成では ZIP 応答のディレクトリ構造、重複名、形式別の画像数を照合します。独立生成した ZIP と件数・形式不一致を検証しました。画像内容と CRC は検証対象外です。Windows 全13 module と両 gate は成功しました。

段階20の vLLM batch chat と rerank では入力 index の範囲・一意性を検査します。batch chat の assistant role と beam search 非対応は [vLLM の契約](https://docs.vllm.ai/en/latest/api/vllm/entrypoints/openai/chat_completion/protocol/) に合わせました。実 server の検証は未実施です。

vLLM score と generative scoring も結果 index の範囲・一意性を照合する回帰を追加しました。入力の broadcast と pairwise の件数計算は既存の動作を維持します。

vLLM classify は文字列 batch と token ID 列を区別し、結果件数と index を照合します。上流 schema の nullable label を保持します。[vLLM classification](https://docs.vllm.ai/en/latest/models/pooling_models/classify/)

段階16の ComfyUI history polling は request timeout を待機と HTTP 処理を含む期限として扱います。失敗・空の完了・期限到達で停止し、時計・待機・executor の注入で照会回数を検証します。HTTP timeout は秒単位に切り上げるため、実際の接続終了は期限を超える場合があります。

段階18の binary 保存は path 解決側で macro を展開することを確認し、保存側の未使用の展開を除去した。既存の path 注入回帰を含む Windows 全13 module、CLI inventory、runtime dispatch gate が成功した。段階25では共通 text 履歴の JSON 往復と、欠落内容・不正な添付・tool field の検出を自己テストした。実 backend を経由する往復と大容量転送の測定は未実施。

段階18では Base64 decode 前の形式検証と padding 除去後の復号を共通化し、encode 時の入力全体の複製を除去した。0〜259 byte の binary 往復、padding 境界、破損入力を単体テストした。8 MiB + 1 byte の合成 payload の往復では Windows の sampled process peak working set は 45,842,432 byte だった。test process 全体の値であり、個別の allocation や実画像・音声・動画の通信時 peak は未測定。Windows 全13 module と両 gate が成功した。

段階34では WebUI generation options の `send_images` が非 boolean の場合も画像取得契約に反するため拒否する。未知拡張と既存 field の top-level 置換は維持した。Windows 全13 module と両 gate が成功した。並行 build/test が同じ一時 path を使用して失敗したため、既存 process 終了後に再検証した。

段階21では [構造化出力の検査](BACKEND_INTEGRATION_WORKFLOW.md) を追加し、Responses・Chat Completions・Ollama の request 形式を合成例で確認した。schema の全制約と model の実行能力はこの検査では判定しない。

段階17では HTTP 429/503 の Retry-After の秒数を内部例外情報に保持し、stream transport でも header を渡す。重複・不正・範囲外・HTTP-date は秒数不明とし、自動再送しない。非成功 status の本文は生成 consumer に渡さず、TCP loopback で header の保持を確認した。Windows の全13 module、両 gate は成功した。POSIX curl の status line は reason phrase のない形式も静的に考慮した。HTTP-date の解釈と実サービスの負荷制限は未検証。

段階23では LM Studio の一覧 key、loaded instance ID、生成応答の instance ID を照合する開発用検査を追加した。未ロード、複数 instance、識別子衝突、一覧不備と能力不明を区別する。別名の解決と一覧取得後の状態変更は実 server での確認が必要で、選択やロードは自動化しない。段階36の独立 fixture に native chat の要求・応答を追加し、注入 executor で照合した。Windows 全13 module と両 gate は成功した。

段階12の追加検証では、HTTP と WebSocket の loopback origin が別 port へ redirect した場合、接続を追跡せず合成 credential を転送しないことを確認した。Windows 全13 module と両 gate は成功した。HTTPS の実証は既存の trust 条件に従う。

段階40では WebSocket の出力も共通の書込み失敗検査を通す。隔離 subprocess の stdout を閉じ、HTTP binary、stream、WebSocket の失敗終了・再送なしを Windows loopback で確認した。POSIX と実 backend は未検証。

段階38では同時画像生成の片方だけに保存失敗を注入し、要求回数、保存先、内容が呼出しごとに独立することを確認した。Windows 全13 module と両 gate が成功した。

段階42では request JSON の重複検査を内部処理へ整理し、`--embedding-options`、`--tokenize-json`、`--model-action-json` に適用した。別 object の同名キーを許容し、escape で同一になるキーと深さ超過を送信前に拒否する。Ollama model-info も同じ検査を適用した。Windows 全13 module と両 gate は成功した。その他の透過 JSON option は既存契約を確認して適用範囲を判断する。

Stable Diffusion と ComfyUI の HTTP header は共通検証を使用し、大文字小文字や JSON escape による重複を送信前に拒否する。ComfyUI の予約 header を維持し、履歴照会での二重適用を解消した。Windows 全13 module と両 gate が成功した。

段階13では GCC 依存記録から共有 production header の利用が判明した場合と、依存記録がない場合に全回帰を推奨する。実 build の依存記録と未知 header、自己テストで確認した。記録の鮮度は別途確認する。

段階12の CLI 診断では未知 command・operation・backend の入力値を表示せず、未知 option は安全な名前部分だけを表示する。代入値と未知 command の非表示を回帰確認した。段階42の JSON 検査と model 操作解析は専用 TU に移し、例外処理 header の依存を利用側から除いた。Windows 全13 module と両 gate は成功した。

段階44では LLM と Gradio の未処理 buffer に共通上限を適用し、Gradio と vLLM-Omni の複数行 SSE data にも累積上限を適用した。Ollama の取消と超過、Gradio と vLLM-Omni の複数行超過を回帰確認した。Windows 全13 module と両 gate、実行ファイル build、隔離 CLI・配布 smoke は成功した。binary 出力全体のメモリ使用量はこの上限の対象外とする。

段階45では LM Studio native chat、vLLM Cohere・token 生成・音声転写、Ollama 音声転写、Anthropic Messages の transport 取消後の終端検証を省略する。LM Studio と vLLM 転写の途中取消を注入し、Windows 全13 module と両 gate が成功した。実 server の取消時の処理停止は未検証。

段階46では349ケースを7 TU に分割し、既存の target と case 名を維持した。分割前後の本文を照合し、Windows 全13 module と両 gate が成功した。LM Studio TU の更新時は対象 TU のみが再compileされ、関連する既存 production TU の再buildと filtered test を含め8.69秒だった。単一測定のため速度比は算出しない。

段階47では vLLM tokenize 応答の非負整数検査で unsigned 値を符号付きへ変換しない。構造化出力の開発用検査は JSON キーを大文字小文字を区別して照合する。Windows 全13 module、両 gate、検査 script の自己テストが成功した。

段階48では生成設定比較で数値表記を正規化し、Ollama の stop は配列として検査する。fixture 縮小ではキーを大小文字区別で選び、空配列・入れ子配列・null の形状を維持する。両 script の自己テストが成功した。

段階49では埋め込み応答の符号付き変換を確認し、Ollama の上流 [EmbedResponse](https://github.com/ollama/ollama/blob/main/api/types.go) の duration・計数の範囲外を拒否する。Windows 全13 module と両 gate が成功した。OpenAI 互換の非負整数は unsigned 値を符号付きへ変換せず検査する。

段階50では [LM Studio REST v0](https://beta.lmstudio.ai/docs/developer/rest/endpoints) の埋め込み応答の件数・index・空ベクトルを検査する。Windows 全13 module と両 gate が成功した。

段階51では tokenize/detokenize の要求構築を内部関数へ分離した。4 backend の契約と executor に渡る内容、vLLM の競合入力と負の token ID の拒否を検証した。公開 CLI は変更していない。Windows 全13 module と両 gate が成功した。

段階52では Ollama と LM Studio の model action の要求構築を内部関数へ分離した。LM Studio の JSON 初期化で object が配列に包まれる回帰を検出し、値代入へ修正した。削除 method、認証・timeout、download-status の ID encoding と拒否を検証し、Windows 全13 module と両 gate が成功した。

段階53では llama.cpp の4 model 操作を通信しない要求構築関数へ集約した。削除 query の特殊文字と sidecar、download の入力制約を検証し、Windows 全13 module と両 gate が成功した。実 server は未接続。

段階54では LM Studio native chat の streaming と通常送信で要求構築を共有した。llama.cpp model action の sidecar 許容値と transport 設定も重複を解消した。Windows 全13 module と両 gate が成功した。

段階55では Ollama chat/generate/embedding の signed 64 bit 計数・duration 検証を揃えた。OpenAI 互換 input token count は unsigned 値を符号付きへ変換せず検査する。Windows 全13 module と両 gate が成功した。

段階56では Ollama chat/generate の通常・streaming で通信構築を共有した。Windows 全13 module と両 gate が成功した。

段階57では設定比較で `Model` 等の未知 field が既知の入力 field として無視される問題を修正した。PowerShell の自己テストが成功した。

段階58では vLLM 音声 stream の usage 加算を共通 parser に移し、整数 overflow を拒否する。Windows 全13 module と両 gate が成功した。

段階59では KoboldCpp 画像 batch の JSON 再構築と再解析を除去し、画像文字列を直接復号した。vLLM と KoboldCpp の Base64 入力も参照で渡す。Windows 全13 module と両 gate が成功した。allocation 数と peak の改善量は未測定。

段階60では 4 MiB + 1 byte の合成 PNG payload 2件の復号と内容一致を検証した。Windows の sampled process peak working set は 67,756,032 byte。fixture とテスト自身のメモリを含み、変更前との差や個別 allocation 数は未測定。全13 module と両 gate が成功した。

段階61では OpenAI Chat の multipart の構造検査を追加し、PowerShell の自己テストが成功した。URL・Base64 の実体、任意 field の全制約、実 model の対応能力は未検証。添付の backend 間変換は行わない。

段階62では [llama.cpp の予測 handler](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/server-http.cpp#L960-L1050) が instances を要求し、stream を無効化することを確認した。直接入力・streaming・128件超過を送信前に拒否する。Windows 全13 module と両 gate は成功した。実 server は未検証。

段階63では音声 batch の token 内訳と合計を unsigned 64 bit の加算前に検査する。overflow の反例と正常応答を含む Windows 全13 module と両 gate が成功した。検証・保存時の Base64 文字列の複製を除き、summary 出力に共通の書込み失敗検査を適用した。

段階64では llama.cpp が HTTP 200 の predictions に返す項目別 error を終了状態1へ反映する。成功・失敗混在時も応答全体を出力する。Windows 全13 module の回帰が成功した。

段階65では非 streaming の stdout も共通の書込み・flush 失敗検査を通す。Windows 全13 module、CLI build、text・binary・stream・WebSocket の隔離 smoke、両 gate が成功した。

段階66では [RFC 9110](https://www.rfc-editor.org/rfc/rfc9110.html#section-8.3.1) に従い、LLM の SSE media type を完全一致で判定する。大小文字、空白、parameter、類似する別形式の境界を検証し、Windows 全13 module が成功した。

段階67では [ComfyUI の履歴 status](https://github.com/comfyanonymous/ComfyUI/blob/master/execution.py#L1353-L1375) の明示的な型・状態値を検査する。status が省略または null の旧形式は維持する。Windows 全13 module が成功した。

段階68では [OpenAI の埋め込み応答契約](https://developers.openai.com/api/reference/resources/embeddings/methods/create) に沿って Base64 指定時の形式を検査する。KoboldCpp の互換 route で正常例と不正例を検証した。ベクトルの内容や次元の妥当性はこの検査では判定しない。Windows 全13 module が成功した。

段階69では [Ollama の EmbedRequest](https://github.com/ollama/ollama/blob/main/api/types.go#L3435-L3477) と [vLLM の埋め込み API](https://docs.vllm.ai/en/latest/models/pooling_models/embed/) を根拠に、正の整数で指定された次元と数値ベクトルの長さを照合する。vLLM の数値 batch は指定省略時も次元一致を検査する。Base64 は内部表現を推測せず、未指定・null・非正値の解釈は server に委ねる。正常・不一致の Windows 全13 module が成功した。

段階70では条件式が Ollama 互換の embeddings 配列を値として複製する経路を除去した。欠落・null と正常応答を含む Windows 全13 module が成功した。allocation 数と peak memory の差は未測定。

段階71では [OpenAI SDK の chunk 定義](https://github.com/openai/openai-python/blob/main/src/openai/types/chat/chat_completion_chunk.py) に合わせ、途中の usage と tool call delta の任意 field の null を許容した。最終 usage の要求と非 null の型検証は維持し、Windows 全13 module が成功した。

段階72では最終 usage chunk 後の追加データを拒否する。連続 usage の通常 chunk は最終 usage と区別し、Windows 全13 module が成功した。

段階73では [Ollama の Message 型](https://github.com/ollama/ollama/blob/main/api/types.go#L2464-L2483) にある tool_call_id と tool_name を照合する。並列結果の逆順、名前不一致、重複と未完了の自己テストが成功した。履歴の自動変換は行わない。

段階74では GCC build rule と依存ファイルを照合し、欠落時は全回帰を推奨する。合成 tree の自己テストと現行 build tree の header 選択を確認した。既存依存ファイルの鮮度は引き続き手動確認する。

段階75では GCC 依存記録の project file の欠落・更新時刻を検査する。現行 tree には削除済み source の記録があり、全回帰推奨となった。escaped path と時刻境界の自己テストは成功した。時刻が保持された変更や新しい include 解決は検出できない。

段階76では新規 Windows MSYS2/GCC build tree の全13 module が成功した。共有 `llm_api.hpp` は全回帰、test 専用 `loopback_http_server.hpp` は core CLI/runtime を選択した。検証用 tree は確認後に削除した。

段階77では C++ source の依存記録も選択に利用する。translation unit 自身の対応は既存の静的 mapping を使い、直接 include された source は依存元 target を追加する。自己テストと Windows build tree の test source 選択を確認した。古い依存記録は全回帰へ切り替える。

段階78では生成 JSON を重複キー検査付き parser に統一した。直接呼出しの代表入口で escape 表記の重複が送信前に拒否され、Windows 全13 module と両 gate が成功した。

段階79では backend-api の JSON request も直接呼出し時に重複と過剰な入れ子を拒否する。raw body file はそのまま送信する。Windows 全13 module と両 gate が成功した。

段階80では Gradio modern call の API 名と保存依存を upload 前に検証する。制御文字と traversal を拒否し、無効入力で file read・HTTP が起きない回帰を追加した。Windows 全13 module と両 gate が成功した。

段階81では Gradio mount prefix の decode 後の経路と encoding を検査する。不正 prefix の送信前拒否を検証し、Windows 全13 module と両 gate が成功した。

段階82では画像・音声・decision・template の request JSON に共通の重複検査を適用した。代表入口の送信前拒否と Windows 全13 module、両 gate が成功した。

段階83では Responses と native 会話の request JSON を同じ検査へ移した。代表入口の送信前拒否と Windows 全13 module、両 gate が成功した。

段階84では動画・音声・vLLM 管理等の構造化入力と ComfyUI・Stable Diffusion の JSON 構築経路に重複検査を適用した。汎用 ComfyUI request の raw body は透過転送を維持する。代表反例と Windows 全13 module、両 gate が成功した。

段階85では vLLM の profile・weight transfer・RPC 等と KoboldCpp grammar の専用 JSON option に重複検査を適用した。代表反例と Windows 全13 module、両 gate が成功した。

段階86では Gradio file map の重複キーを `/config` 取得前に拒否する。数値として等しい異なる表記の index も従来どおり拒否する。Windows 全13 module と両 gate が成功した。

段階87では context 予算の検査 script で field 名を大小文字区別で読み取り、計数元が文字列でない記録を unknown とする。合成記録の自己テストで境界値と誤った field・型を確認する。実 backend の計数精度はこの検査では保証しない。

段階88では会話移行検査の content と tool_calls を大小文字区別で確認する。誤った表記を含む欠落例と既存の履歴移行の自己テストが成功した。

段階89では cost 推定の計測元を厳密に照合する。大小文字違いを実測として採用しない自己テストと既存の料金推定検査が成功した。

段階90では model 選択検査で一覧・識別子・能力の field 名を厳密に照合する。大小文字違いを有効な識別子や能力と扱わない自己テストが成功した。

段階91では OpenAI 互換 stream の JSON 検証で重複キーを拒否する。raw file の escape 重複が送信されない回帰を追加し、Windows 全13 module と両 gate が成功した。正常な raw body の byte 列は維持する。

段階92では JSON media type の token と subtype を検査し、OpenAI 互換 stream の Content-Type 判定にも適用した。大小文字・parameter・不正な部分一致の回帰と Windows 全13 module、両 gate が成功した。

段階93では llama.cpp 転写応答の JSON 判定を共通化した。problem+json の不正な text field の回帰、Windows 全13 module、両 gate が成功した。

段階94では OpenAI 互換 completion と Responses の SSE event で JSON の重複キーと過剰な入れ子を拒否する。分割入力と escape 重複の回帰、Windows 全13 module、両 gate が成功した。

段階95では Ollama generation の NDJSON record で done の重複を拒否する。escape 重複の回帰、Windows 全13 module と両 gate が成功した。

段階96では LM Studio native chat と llama.cpp router の SSE event JSON で重複キーを拒否する。両経路の escape 重複の回帰、Windows 全13 module と両 gate が成功した。

段階97では Anthropic、vLLM の音声・画像・token・Cohere、Ollama 転写の event に共通の重複キー検査を適用した。共通 parser の境界回帰、Windows 全13 module と両 gate が成功した。個別の実 server は未検証。

段階98では Ollama model status の JSON/NDJSON と Gradio modern SSE の完了データを重複キー検査に通した。Ollama、Gradio、vLLM 転写の反例を追加し、Windows 全13 module と両 gate が成功した。

段階99では Gradio の設定・upload・送信結果・WebSocket event の重複キーを拒否する。event ID と message type の反例を追加し、Windows 全13 module と両 gate が成功した。

段階100では音声転写の JSON option と vLLM-Omni の WebSocket 設定・入力を厳密に検査する。重複入力が file read・接続に到達しない回帰、Windows 全13 module と両 gate が成功した。

段階101では llama.cpp と vLLM の realtime 転写 event に重複キー検査を適用した。音声出力形式の runtime 読み取りも共通 parser に統一した。両 backend の反例、Windows 全13 module と両 gate が成功した。

段階102では生成結果比較の field 名を大文字小文字区別で読み、duration の非数値と overflow を拒否する。Windows PowerShell で自己テストが成功した。

段階103では TCP stream の consumer 例外時にも接続を閉じる。transport を保持した loopback test で切断と元の例外を確認し、Windows 全13 module と両 gate が成功した。

段階104では vLLM-Omni の画像編集と画像・動画 mask の復号前に行っていた base64 文字列の複製3か所を除いた。Windows 全13 module と両 gate が成功した。実通信の peak memory は未測定。

段階105ではバイナリ保存の入力と writer が同じバッファを使うことを合成テストで確認した。書込み失敗の伝播と Windows 全13 module、両 gate が成功した。通信・復号を含む総コピー数は未測定。

段階106では TCP stream の送受信エラー時に接続を閉じ、元のエラー情報を保持する。途中切断の loopback と Windows 全13 module、両 gate が成功した。

段階107では動画 segmentation の ID を符号なし整数で照合する。最大値と不一致の回帰、Windows 全13 module、両 gate が成功した。

段階108では Windows の合成 stream-buffer、8 MiB base64、4 MiB×2画像 batch を測定した。変更前の sampled peak working set は順に 2,756,608、41,734,144、63,787,008 bytes。復号出力の事前確保案では 2,756,608、46,866,432、67,313,664 bytes だった。単回のプロセス全体の測定で改善を示せず、事前確保案は戻した。短時間のピークと実通信のコピー数は測定できない。

管理 TU の HEAD は 5.66/5.09秒、現行は 5.04/5.07秒、画像 TU の HEAD は 6.23/5.92秒、現行は 5.91/5.84秒だった。各2回の交互測定で、追加工数や高速化の証明には不足する。

段階109では Ollama usage と System One の非負整数検査を修正した。大きな整数の回帰、Windows 全13 module と両 gate が成功した。

段階110では System One と Ollama cloud の応答に重複キー検査を適用した。usage・answer の重複回帰、Windows 全13 module と両 gate が成功した。

段階111では仮想 embedding adapter を `hermit_test_adapter_prototype` に分離した。production core を link せず、共有契約と注入 HTTP を検証する。JSON の単一要素 initializer が配列を作る誤りを試作 test で検出して修正した。CMake 再構成後、単独 test、Windows 全14 module と両 gate が成功した。実 backend の追加工数はこの試作からは算出できない。

段階112では新規 test target が既存 build tree にない場合の再構成を `test-affected` に追加した。一時 source で再構成と単独実行を確認し、試験用 source を除去した。

段階113では embedding 応答の重複キーを拒否し、Text Generation Web UI の応答本文を保持した。token ID 入力にも深さ制限付き parser を適用した。対象回帰、Windows 全14 module と両 gate が成功した。

段階114では生成設定の CLI 上書き時に重複キーを失わないよう、共通 JSON 検査を適用した。対象 CLI 回帰、Windows 全14 module と両 gate が成功した。

段階115では生成設定比較の数値正規化で Decimal による丸めを避け、JSON 数値の桁と指数を比較するようにした。極小値と大整数の反例を含む自己テスト、Windows 全14 module と両 gate が成功した。

段階116では option 契約比較に移行候補の分類を追加した。明示された候補の契約一致を確認し、廃止と根拠不足を区別する。null と欠落の識別、大小文字の反例を含む自己テストで確認した。実履歴からの自動判定は未実施。

段階117では vLLM と Ollama の CLI から生成した completions/chat request を比較した。温度のゼロと非ゼロ、top-p、token 上限、停止列の対応を対象 CLI 回帰で確認した。Windows 全14 module と両 gate が成功した。

段階118では wire 比較に seed と両 penalty を追加し、Ollama の未指定時の省略を確認した。対象 CLI 回帰、Windows 全14 module と両 gate が成功した。

段階119では料金期間の offset と順序、field 名の大小文字、token の整数を検査する。期間境界と不正入力の自己テストが成功した。実請求単位との対応は引き続き backend ごとの確認が必要。

段階120では LM Studio の一覧再取得比較を追加した。観測した key・instance・能力の変化と照会失敗を区別し、合成例で確認した。照会後の外部変更は保証できない。

段階121では LM Studio の外部変更と unload 後の一覧照会失敗を注入した。明示照会だけが新状態を取得し、503 では再送せず過去の観測を保持することを対象 test で確認した。Windows 全14 module と両 gate が成功した。

段階122では LM Studio の download 観測列を検査する開発用 script を追加した。job ID 不一致、未知状態、終端後の応答を自己テストで確認した。実際の取消・polling は行わない。

段階123では vLLM と Ollama の CLI/INI 優先順位を wire と option 出所で検証した。明示的なゼロ値と INI の継承を対象 CLI 回帰で確認し、Windows 全14 module と両 gate が成功した。

段階124では動画取得と音声応答の body を移動可能にした。1 MiB の注入応答でバッファの保持を対象 backend test で確認した。Windows 全14 module と両 gate が成功した。通信全体の allocation 数と peak は未測定。

段階125では LM Studio native chat の独立 fixture に7種類の応答変異を適用した。正常例と各拒否、および executor の単一呼出しを対象 test で確認した。Windows 全14 module と両 gate が成功した。

段階126では vLLM と Ollama native の embedding 次元指定を検証した。2件の応答で片方の次元を減らす反例を対象 test で確認した。Windows 全14 module と両 gate が成功した。

段階128では HTTP header の送信前検証を追加した。認証の重複と不正な制御文字を executor 呼出し前に拒否する test、および Windows 全14 module と両 gate が成功した。POSIX 側の検証呼出しは実装済みで、実行検証は保留する。

段階129では wire inspection の認証有無に API key header を含めた。Content-Type の直接設定にも制御文字検証を適用し、認証 header の大小文字と非認証の反例を回帰確認した。Windows 全14 module と両 gate が成功した。

TCP の直接送信経路にも同じ header 値の検証を適用した。通常送信と stream の双方で不正値を socket 書込み前に拒否する回帰を追加し、Windows 全14 module と両 gate が成功した。

段階130では HTTPS stream の直接 executor に受信 byte 数を記録した。共通 wrapper の空 handler 拒否と取消後の callback 抑止を回帰確認し、Windows 全14 module と両 gate が成功した。POSIX 実行検証は保留する。

段階131では TCP 変換時の Content-Type 二重保持と WinHTTP の重複 header を解消した。変換回帰と Windows 全14 module、両 gate が成功した。

同じ TCP 互換変換の response version に本文サイズを渡していた不具合を修正した。要求の HTTP version を保持する回帰と Windows 全14 module、両 gate が成功した。

段階132では音声 batch の検証時に破棄していた復号バッファをなくした。段階133では画像・動画 mask の形式を全体で検査し、signature に必要な先頭だけを復号する。各大容量入力と破損入力を検証し、Windows 全14 module と両 gate が成功した。実通信の peak は未測定。

段階134では WinHTTP の timeout を signed int の上限で制限した。境界値と Windows 全14 module、両 gate が成功した。

段階135では動画 depth と bodies の media 復号・署名検証を共通化した。形式不一致・破損と正常 binary の回帰、Windows 全14 module と両 gate が成功した。

段階136では Base64 判定の文字集合を ASCII に限定した。非 ASCII、NUL、padding の境界と Windows 全14 module、両 gate が成功した。

段階137では HTTPS stream の直接呼出しでも空 handler を接続前に拒否する。Windows の直接呼出し回帰と全14 module、両 gate が成功した。POSIX 実行検証は保留する。

段階138では KoboldCpp と vLLM の tokenize・detokenize 応答で重複 JSON キーと過剰な入れ子を拒否する。両 backend の重複キー回帰、Windows 全14 module と両 gate が成功した。実 server 互換性は未検証。

段階139では共通生成設定の往復比較を追加した。OpenAI・Ollama の双方向と変換不能設定の PowerShell 自己テストが成功した。本文・固有 field と JSON 表記の完全復元は対象外。

段階140では共有 HTTP stream executor の並行取消と consumer 例外を注入し、要求ごとの状態分離を確認した。Windows 全14 module と両 gate が成功した。実 HTTPS server での競合は未検証。

段階141では chat history の重複キーと非配列を送信前に拒否する。保存未実行の回帰と Windows 全14 module、両 gate が成功した。

段階142では production TU の変更時に全回帰を提示する。GCC include 記録だけでは共有 library の runtime consumer を特定できないため、対象の依存解析を省く。自己テストと実 build tree を使った代表入力を確認した。

共通 test main の依存も全回帰として扱い、CMake の runtime test source に該当しない未知の core test source は全回帰へ案内する。既知の CLI・runtime・public API の分類を確認した。

段階143では request 構築と画像 file 応答のバッファ移動をポインタで確認した。Windows 全14 module と両 gate が成功した。HTTP の TCP adapter は Beast request へ body をコピーする。通信全体の allocation 数と peak は未測定。

段階144では音声・動画 multipart の最初の大容量 part で領域を事前確保し、逐次拡張を抑える。Windows 全14 module と両 gate が成功した。追加 field が予約量を超える場合は再割り当てがあり得る。TCP adapter の body コピーと通信全体の allocation 数は残る。

段階145では生成・埋め込み・管理の代表 source を比較した。GCC 記録133 TU 中 catalog は9、operation contract は5 TU が参照した。同一 Windows build tree、並列7、runtime test で各1 TU を再コンパイルした際の build/test は順に31.98、31.76、31.89秒で、各1 object の再生成と test 成功を確認した。各1回の測定で、実際の adapter 追加工数や高速化は判断できない。登録模擬は HEAD・現行とも2ファイルだった。

段階146では生成条件の不正な型・空文字列を不明として扱い、[ComfyUI OpenAPI](https://github.com/Comfy-Org/ComfyUI/blob/master/openapi.yaml) の一括取消入力に合わせて UUID 1〜100件と field を検証する。実サーバーとの通信は未検証。

段階147では共通 CLI の値域に合わせて生成設定の変換可否を判定する。OpenAI と Ollama の7 field の往復、範囲外と停止列の境界を自己テストする。provider 固有設定の完全な可逆変換は対象外とする。

段階148では二つの TCP loopback 接続を同期し、取消と consumer 例外で双方が切断されることを検証する。HTTPS の実 handshake と POSIX runtime は対象環境の保留を維持する。

段階147の自己テストと段階148の対象回帰、Windows 全14 module、CLI inventory・runtime dispatch gate が成功した。並行 TCP の検証では実 backend の処理停止までは確認できない。

段階149では TCP adapter の応答 body が4 MiB の同一バッファを保持することを対象回帰で確認した。HTTP request 側と socket 内部のコピー数・allocation 総数は未測定。

段階150では全4 tokenizer 契約の未知 field 保持と prompt・messages の競合拒否を対象回帰で確認した。各上流の未知 field の実際の受理可否は server に依存する。

段階151では音声 multipart の timestamp field の二重指定を拒否する。段階152では vLLM-Omni 画像、音声 JSON 検証、llama.cpp 音声転写の重複キーを共通 parser で拒否する。

段階151〜152の対象回帰、Windows 全14 module、CLI inventory・runtime dispatch gate が成功した。音声の予約名・不正な field 名・timestamp 競合は送信前に拒否する。

段階153では llama.cpp 生成・管理・予測応答の重複キー検査を統一した。重複 content の回帰、Windows 全14 module と両 gate が成功した。

段階154では会話 JSON と Ollama NDJSON の重複キー検査を統一した。重複応答の回帰、Windows 全14 module と両 gate が成功した。

段階155では対応済み OpenAI 互換 Responses と token count、Text Generation Web UI の診断応答を共通 parser に移した。重複 ID・計数の回帰、Windows 全14 module と両 gate が成功した。保留中の vLLM Responses は対象外。

段階156では option 契約比較の object キーを整列し、配列順序と null を保持する。並べ替えによる誤検出と実際の配列変更を自己テストした。

段階157では schema 参照の URI fragment と JSON pointer の復号順を修正した。配列の先頭ゼロ・範囲外・不正 escape を未解決とし、percent encoding と循環の自己テストが成功した。

段階158では文書ルートへの schema 参照と、直接変更された route を参照する他の route の候補を追跡する。paths の型と大小文字、Unicode の異なる表現も含む自己テストが成功した。

段階159では ComfyUI asset 応答の重複キーを拒否し、単体応答の record 検証で body の複製と再解析を省いた。対象回帰、Windows 全14モジュール、両 gate が成功した。

段階160では ComfyUI 生成受付と履歴の重複キーを拒否した。重複 ID・状態で追加照会しない回帰と Windows 全14モジュール、両 gate が成功した。

段階161では ComfyUI 管理応答の重複キーを拒否した。settings、node、model の回帰と Windows 全14モジュール、両 gate が成功した。

段階162では画像 upload 応答と WebSocket 送信 JSON の一意キー検査を統一した。重複 frame の拒否と Windows 全14モジュール、両 gate が成功した。

段階163では現行 Windows binary の静的 import から runtime DLL 3件を確認し、対応する GCC・winpthreads 通知を整理した。隔離 wire inspection と配布 smoke は成功した。動的 load と実際の再配布条件は別途確認が必要となる。

段階164〜165では JSON 編集の順序と失敗時の非確定を回帰検証し、Stable Diffusion の script 引数と override settings の重複キーを CLI で拒否した。Windows 全14モジュールと両 gate が成功した。

段階166では Gradio の JSON ファイルと gallery captions を一意キー検査に通し、gallery の挿入順を維持した。GCC の依存名指定を修正後、Windows 全14モジュールと両 gate が成功した。

段階167では Stable Diffusion の両 mode で prompt・steps・script の上書きと null の保持を回帰検証した。Windows 全14モジュールと両 gate が成功した。

段階168では差分比較 script が最上位の配列形状を保持するよう修正した。Windows PowerShell の自己テストが成功した。比較は PowerShell の JSON parser が保持する値に限られ、重複キーや数値表記の厳密な比較は保証しない。

段階169では llama.cpp の公式例を基に両 tokenizer route の独立 fixture を追加した。テストの JSON 初期化を修正後、Windows 全14モジュールと両 gate が成功した。実 model による token ID の一致は未検証。

段階170では llama.cpp の tokenizer 応答を検証した。旧 CLI fixture の piece 形式を修正後、Windows 全14モジュールと両 gate が成功した。

段階171では通信なしの replay target と二つの executable の比較 script を追加した。同一 build の比較、Windows 全14モジュールと両 gate が成功した。過去 revision との比較には同じシナリオを互換 API に対して build する必要がある。全 operation の網羅と異なる revision 間の実測は残る。

段階172では HEAD を隔離 build し、現行と同じ executor 境界の採取コードで8 record を比較した。初回は旧版の未設定 tokenizer target が差として検出されたため、CLI と同じ target を明示した。再比較は変更 path 0件。対象外の operation と旧 API に互換性のない revision は別途対応が必要となる。

段階173では Ollama chat と LM Studio download-status の応答を再生し、成功・契約違反・HTTP 失敗の分類と呼出回数を確認した。Windows の HEAD 隔離 build と現行の13 record は変更 path 0件だった。比較器の自己テストも成功した。

段階174では画像と WAV の合成応答を追加した。Windows の HEAD と現行の17 record は変更 path 0件だった。実メディア生成や全形式の検証は未実施。

段階175では比較用 JSON を ordinal なキーと正確な十進数値で比較するよう変更した。重複キー、不正な Unicode、過大な深さと指数を拒否し、除外した部分も構文を検証する。Windows の自己テストと17 record の同一実行ファイル比較、HEAD の隔離 build と現行の比較が成功した。revision 間の変更 path は0件だった。

段階176では比較 script に `-FailOnDifference` を追加した。Windows で精度境界を超える整数の差分が失敗になり、除外した場合は成功することを確認した。

段階177では vLLM 埋め込みと llama.cpp Responses の成功・不正応答を追加した。Windows の期待分類を確認し、HEAD と現行の21 record が一致した。実 server の互換性は未確認。

段階178では再生 request に TLS、認証の有無、timeout、header、受理 status を追加した。認証値は採取しない。Windows で期待値を確認し、HEAD と現行の21 record が一致した。

段階179では TCP の通常送信と streaming の request 構築を共有した。全 method、既定・明示 content type、認証、追加 header、NUL を含む body を比較した。Windows 全14 module と CLI inventory・runtime dispatch gate が成功した。TCP body のコピー数削減は今回の変更範囲に含まない。

段階180では vLLM segmentation の `image` と `image[]` の重複指定を読み込み前に拒否した。読込み・送信回数0の回帰、Windows 全14 module と両 gate が成功した。

段階181では vLLM 画像編集の URL 指定時にも JSON の `image` と `image[]` を拒否する。Windows 全14 module と両 gate が成功した。

段階182では schema と option 契約比較に厳密な JSON 読み取りを適用した。未解決の path 参照は完全 schema 指定時も unknown とする。Windows の比較・能力確認・再生の自己テストが成功した。

段階183では生成設定のファイル入力で重複キーと JSON 変換による値の変化を検出する。Windows の往復・精度境界の自己テストが成功した。

段階184では OpenAI 互換モデル一覧・詳細と llama.cpp health に一意キー検証を適用した。Windows 全14 module と両 gate が成功した。

段階185では vLLM-Omni 画像・音声・動画の JSON 応答に一意キー検証を適用した。画像・動画の重複寸法の反例と Windows 全14 module、両 gate が成功した。実 server の応答は未検証。

段階186では Ollama・llama.cpp の model 管理と LoRA の JSON 応答に一意キー検証を適用した。Ollama version の重複キー反例と Windows 全14 module、両 gate が成功した。

段階187では音声一覧・音声管理と render/derender の構造化応答に一意キー検証を適用した。音声一覧と render の重複キー反例、Windows 全14 module、両 gate が成功した。

段階188では KoboldCpp の画像 options・model・関連一覧に一意キー検証を適用した。入れ子と model 一覧の重複キー反例、Windows 全14 module、両 gate が成功した。

段階189では LM Studio・vLLM の Decisions 応答に一意キー検証を適用した。answers の重複キー反例、Windows 全14 module、両 gate が成功した。

段階190では Text Generation Web UI の構造化応答に一意キー検証を適用し、moderation の不正な単一結果を安全に拒否した。段階191では llama.cpp の slot・properties・template 応答を検証した。両段階とも Windows 全14 module と両 gate が成功した。

段階192では vLLM Cohere chat/embed の JSON 応答に一意キー検証を適用した。入れ子の重複キー反例、Windows 全14 module、両 gate が成功した。

段階193では検索・画像・管理・音楽準備の JSON 応答を共通 parser に揃えた。score と grammar の重複キー反例、Windows 全14 module、両 gate が成功した。

段階194では vLLM server action の JSON 応答を共通 parser に揃え、構文不正も内容を表示しない runtime error に分類した。CLI の終了状態・秘匿表示の回帰と version 重複の反例を確認し、Windows 全14 module と両 gate が成功した。

段階195では vLLM readiness の HTTP 503 に含まれる server 本文を例外表示から除外した。HTTP status と固定診断の回帰、Windows 全14 module、両 gate が成功した。

段階196では HTTP 501 の frontend 判定に一意キー検証を適用した。重複キーを含む本文では通常の HTTP status 例外を維持する回帰と Windows 全14 module、両 gate が成功した。

段階197では Windows WebSocket の受信停止・例外を callback ロック内で送信側へ通知し、停止後の source 再呼出しを防いだ。loopback と Windows 全14 module、両 gate が成功した。POSIX 実測は保留中。

段階198では設定比較の token 上限を CLI の整数範囲に合わせ、停止列の比較を ordinal に変更した。明示 null の options を拒否し、境界値の自己テストが成功した。

段階199では TCP 応答の返却時に string body の暗黙コピーを生じさせる const を除去した。Windows 全14 module と両 gate が成功した。socket 内部のコピー数と allocation 総数は未測定。

段階201では TCP stream の HTTP エラー時に未読 body を handler へ渡さず接続を閉じる。loopback で 503 と Retry-After の保持、接続解放を確認し、Windows 全14 module と両 gate が成功した。

段階202では llama-cpp、vllm、koboldcpp、ollama の複合 chat 入力を loopback で検証した。画像・音声と対応する動画の順序、base64、backend 別の形式を確認した。vLLM の拡張子の大小文字と未対応メディアを併用した CLI の拒否も検証し、Windows 全14 module と両 gate が成功した。

段階203では生成・埋め込み・model 管理の TU と差分 build、HEAD と現行の fresh build を測定した。双方の全 test が成功した。条件と時間は本計画の代表操作測定に記録した。

段階204では KoboldCpp の画像 multipart に 4 MiB + 1 byte、1 MiB + 3 byte と binary mask を渡し、順序・内容・終端を検証した。Windows の合成プロセス peak working set は 28,131,328 byte だった。測定時は request を保持して50 ms 待機する。入力生成と fixture を含む値で、個別 allocation や実通信の peak は未測定。全14 module と両 gate が成功した。

段階205では vLLM 音声 batch の2件目の保存先を directory にして書込み失敗を再現した。1件目の保持、3件目の未作成、summary 未出力と終了状態1を確認した。Windows 全14 module と両 gate が成功した。

段階206では Gradio の complete event 受信後、stream が正常終了してから添付を取得・保存するよう変更した。upload 件数不一致、submit 503、stream 503、complete 後の event と切断で保存・追加 file 要求がないことを確認した。Windows 全14 module と両 gate が成功した。既に server に upload した資源は削除しない。

段階207では Gradio の全 FileData 参照を取得・保存前に検証する。後半の traversal、未知 route、URL 欠落で取得・保存・出力が始まらないことを確認した。取得や書込み自体の途中失敗による部分保存は残る。Windows 全14 module と両 gate が成功した。

段階208では2件目の Gradio 添付保存を失敗させ、3件目を取得せず出力も通知しないことを確認した。先行保存は保持される。Windows 全14 module と両 gate が成功した。

段階209では Gradio の空・NUL 含有 local path を収集時に拒否する。先行する正常 path も読まず、HTTP・stream 呼出しがないことを確認した。Windows 全14 module と両 gate が成功した。

段階210では context 予算検査に既存の厳密 JSON reader と変換往復の照合を適用した。重複キー、非整数、最大 signed 64 bit の自己テストが成功した。backend の実計数を取得する機能は追加していない。

段階211では構造化出力検査にも厳密 JSON reader と変換往復照合を適用した。入れ子の escape 重複キーと非 object の自己テストが成功した。

段階212〜213では download 観測列と model snapshot に厳密 JSON reader と変換往復照合を適用した。重複キー、精度損失、配列形状の自己テストが Windows PowerShell で成功した。

段階214では料金見積もりの usage と料金表にも同じ入力検査を適用した。重複キー、精度損失、空・単一要素の料金表を自己テストで確認した。

段階215〜217では OpenAPI、埋め込み metadata、生成結果の比較入力を厳密に読み取る。各比較の Windows PowerShell 自己テストが成功した。変換で表現できない数値や深さは比較を中止する。

段階218では会話履歴と文字列内の tool 引数も厳密に検査する。Windows PowerShell で重複キー・精度損失の拒否と既存の往復テストが成功した。

段階219では completions の prompt と prefix を一度展開してから行単位で切り詰める。生成結果には残った prefix を含める。行単位計数と全文計数の差や server 側 template の付加分は引き続き未確定となる。

段階220では completions の切り詰めに候補全文の計数を適用し、元の改行を保持する。非加算的な tokenizer の合成例と Windows 全14 module、両 gate が成功した。server 側 template の付加分は取得できず、context 全体の保証は引き続きできない。多数の行が超過する場合、候補ごとに計数要求が発生する。

段階221では Gradio の全 local filename を file read 前に検証する。後半の制御文字を含む名前でも読み取り・通信が始まらないことを確認し、Windows 全14 module と両 gate が成功した。

段階222では ComfyUI userdata の source と destination に ASCII 制御文字を含む場合を送信前に拒否する。注入 executor の回帰と Windows 全14 module、両 gate が成功した。

段階223では ComfyUI node class に既存の識別子検証を適用した。slash を含む正常名と不正 selector の回帰、Windows 全14 module、両 gate が成功した。

段階224では models-folder にも識別子検証を適用した。中断で空になった object を再生成し、直列 build で Windows 全14 module と両 gate が成功した。

段階225では ComfyUI HTTP・WS の経路検証を共有した。encoded traversal と制御文字の反例を確認し、Windows 全14 module と両 gate が成功した。

段階226では prompt truncation の backend 未設定を例外として扱う。計数注入の有無を含む回帰、Windows 全14 module と両 gate が成功した。

段階227では Gradio upload 応答を取得用 path と同じ規則で検証した。生成失敗時に upload 済み資源を削除・再送しない既存動作を維持し、Windows 全14 module と両 gate が成功した。

段階228では生成結果比較の token・byte 数を整数に限定した。経過時間の小数を維持し、自己テストが成功した。

段階229では配布 smoke の出力読み取りを並行化し、Windows 隔離起動と依存確認が成功した。

段階230では評価 token 数と duration の単位を指定して生成速度を比較する。異なる単位と欠測・ゼロの自己テストが成功した。

段階231では history polling の残時間を millisecond 精度で要求 timeout に渡し、接続 timeout も残時間以内に制限した。仮想時計の回帰と Windows 全14 module、両 gate が成功した。transport 固有の timeout は厳密な全体 deadline の保証を伴わない。

段階232では残り250 ms の polling を仮想時計で検証した。Windows 全14 module と両 gate が成功した。

段階233では Unix 秒の作成時刻を明示指定で比較する。経過時間と区別し、epoch・欠測・不正値の自己テストが成功した。

段階234では PowerShell の DateKind が利用可能な場合に文字列保持を指定し、ISO 時刻の往復自己テストが成功した。旧版で変換が起きた場合は既存の往復照合で拒否する。

段階235では料金見積もりと OpenAPI 比較にも日時文字列の保持を適用した。両自己テストと空料金配列の検証が成功した。

段階236では Ollama legacy embedding の prompt 上書きを拒否した。必須 model を含む fixture へ修正後、Windows 全14 module と両 gate が成功した。

段階237では選択した入力 field と異なる input/content の混在を拒否した。Windows 全14 module と両 gate が成功した。

段階238では llama.cpp `/v1/embeddings` の応答に共通検証を適用した。上流形式に fixture を更新し、Windows 全14 module と両 gate が成功した。

段階239では Base64 vector の float32 長と次元を検証した。Windows 全14 module と両 gate が成功した。

段階240では ComfyUI と backend-api の local target 検査を共有した。path と query の境界値、Windows 全14 module と両 gate を確認した。

段階241では添付参照の観測検査を追加し、Windows PowerShell の自己テストが成功した。外部資源の鮮度は観測入力に依存し、実照会は行わない。

段階242では Windows 配布 smoke が同梱 DLL の package metadata を照合した。3 DLL の notice metadata を確認し、隔離起動が成功した。notice 内容の法的確認は配布時に必要となる。

段階243では llama.cpp の上流応答構築を根拠に独立 fixture を追加した。正常な batch と重複 index の拒否を Windows 全14 module と両 gate で確認した。

段階244では Ollama native generate の並行 stream を同期させ、一方の失敗が他方の生成結果へ波及しないことを Windows 全14 module と両 gate で確認した。

段階245では Ollama の NDJSON を record 単位で排出し、複数の正常 record を含む大きな chunk を受理する。未完了 record の上限超過と Windows 全14 module、両 gate を確認した。

段階246では SSE adapter の受信処理にも bounded feed を適用し、pending event の上限を維持しながら複数イベントを順次処理する。大容量 Responses イベントと NDJSON の取消を含む Windows 全14 module、両 gate が成功した。

段階247では vLLM-Omni 動画の最初の binary frame を trunc で直接保存し、以降は append する。終端の unsigned 件数は符号付き整数へ変換せず比較する。buffer の受渡し、保存失敗、終端件数を含む Windows 全14 module と両 gate が成功した。

段階248では Anthropic の count と usage の非負整数検査で unsigned 値を符号付きへ変換せず扱う。最大 unsigned 値、負数、小数を含む Windows 全14 module と両 gate が成功した。

段階249では汎用 WebSocket event と KoboldCpp 音楽生成 plan に重複キー検査を適用した。escape で一致するキーと音楽 plan の inline/file 入力の送信前拒否を確認し、Windows 全14 module と両 gate が成功した。

段階250では vLLM-Omni 動画の frames・intrinsics file を共通 JSON 検査へ通した。重複キーの拒否と正常な multipart を含む Windows 全14 module、両 gate が成功した。

段階251では vLLM Chat Completions の limit field 競合を拒否し、明示した CLI limit は両 field を解決する。Windows 全14 module と両 gate が成功した。

段階252では生成設定比較で `max_completion_tokens` の一致を条件付きとして扱い、二重指定を未変換とする。PowerShell 自己テストが成功した。

段階253では reasoning token を含み得る上限を往復変換から除外し、`conditional-unconverted` として報告する。PowerShell 自己テストで確認する。

段階254では会話履歴の空・単一要素の配列を保持し、往復比較を Unicode の ordinal 比較に統一した。会話移行と生成設定の自己テスト、Windows 全14 module と両 gate が成功した。CTest は29.09秒だった。

段階255では OpenAI 互換 stream の同一 chunk 内の choice index 重複を拒否する。chunk をまたぐ同一 index は保持する。Windows 全14 module と両 gate が成功し、CTest は32.53秒だった。

段階256では同一 delta 内の tool index 重複を拒否する。分割された並列 tool の回帰を含め、Windows 全14 module と両 gate が成功した。CTest は32.13秒だった。

段階257では WinHTTP の body・header 長と文字列変換長の切り詰めを防止した。境界値の回帰、Windows 全14 module と両 gate が成功した。CTest は32.94秒だった。

段階258〜259では ComfyUI の要求単位 timeout を TCP に伝え、Beast の非同期 I/O を同期 API の内部で完了まで実行して deadline を有効にした。停止した loopback 応答を通常・stream の header 待機と body 途中で検証した。同期 DNS 解決は deadline の対象外。Windows 全14 module、実行ファイル build と両 gate が成功した。最終 CTest は29.74秒だった。

段階260では DNS 解決失敗を専用例外へ分類した。Asio の取消は OS の実行中の名前解決を即時停止する保証がなく、DNS の厳密な期限は未実装。Windows 全14 module と両 gate が成功し、CTest は31.98秒だった。

段階261では HEAD 応答の body 読取りを省略した。Content-Length があっても通常・stream の両経路で完了することを確認した。Windows 全14 module、両 gate、開発支援 script の自己テスト22件が成功した。

段階262では TCP stream に要求単位の timeout を伝達する。未指定の HTTP timeout は runtime の CLI 設定を用いる。注入 executor の回帰、Windows 全14 module と両 gate が成功した。CTest は33.04秒だった。

binary 処理の Windows 合成 test を `measure-stream-test-memory.ps1` で測定した。sampled peak working set は stream-buffer 3,596,288 byte、base64-payload 46,759,936 byte、image-batch 64,446,464 byte、image-multipart 29,028,352 byte だった。各1回のプロセス全体の値で、入力生成・test runtime を含む。個別 allocation 数と実通信時の peak は未測定。Windows 実行ファイル build と廃止参照検査の自己テストも成功した。

段階263では隔離コピーの登録漏れと dispatch 不整合を両 gate が拒否することを確認した。HEAD と現行を Windows で build し、合成 replay 21 record の差分は0件だった。比較対象外の operation と実 server の互換性は未検証。

試作 adapter の fresh 単独 build/test は compiler cache 無効で13.82秒だった。prototype object 1件、production core object 0件、CTest 1/1成功。設定・launcher 時間を含む単発測定で、実 backend 追加工数は推定できない。

段階264では TCP が途中の informational response を読み進める。101 は upgrade 応答として返し、途中応答が16件を超えた場合は接続を閉じて失敗する。100・103・200 の連続応答を通常・stream で検証し、Windows 全14 module と両 gate が成功した。CTest は33.97秒だった。17件の途中応答の拒否も対象 test で確認した。

操作別の現行 GCC 依存記録は catalog 9/134 TU、操作契約 header 5/134 TU だった。変更ファイル数は HEAD との差分を含むため、追加工数の直接測定には使わない。

段階265では Responses stream の成功・未完了・重複終端・取消を replay に追加した。各1回の呼出しを確認し、HEAD と現行の25 record は差分0件だった。

段階267では29 record の HEAD 比較で1 path の差を検出した。Ollama generate の取消後、HEAD は未受信の終端を要求して失敗し、現行は取消を正常に返す。HEAD の実装と期待分類を照合した。差分は意図した取消契約の修正として残し、`-FailOnDifference` は差分があるため失敗する。

段階268では HTTP header 名の大小文字違いによる重複を送信前に拒否する。Ollama 取消の専用回帰、Windows 全14 module、実行ファイル build と両 gate が成功した。CTest は33.25秒だった。

段階269では SD progress と Gradio info の未知 query option を送信前に拒否する。Windows 全14 module と両 gate が成功し、CTest は32.95秒だった。

段階270では replay の変更 path を request、outcome、output、call-count、manual-review に分類し、既知の outcome 遷移に破壊的変更候補または条件付きレビューの表示を追加した。互換性の最終判断は手動で行う。1 MiB の音声応答で executor の buffer が返却まで移動されることを確認した。通信全体の allocation 数は未測定。比較器の自己テスト、Windows 全14 module と両 gate が成功し、CTest は30.64秒だった。

代表3操作の差分 build を再測定した。並列4、既存 build tree、各 source の更新時刻を一時変更して復元した。生成33.14秒、埋め込み33.48秒、model 管理33.32秒で、各1 core TU の再生成と対象 CTest 1/1 を確認した。時間には launcher と約25秒の test を含む。単発測定であり追加開発工数は示さない。

段階266では Windows の HTTP・WebSocket port を10進数1..65535に限定した。境界回帰、Windows 全14 module と両 gate が成功し、CTest は33.05秒だった。

段階200では変更影響選択で親 directory 参照と絶対 path を拒否し、依存記録のない test header も全回帰へ案内する。自己テストと実パスの選択を確認した。

段階198では設定比較の token 上限を CLI の整数範囲に合わせ、停止列の比較を ordinal に変更した。明示 null の options を拒否し、境界値の自己テストが成功した。


## アルゴリズムの最適化

公開動作を維持したまま、production code の計算量、割り当て、データ移動を調査して改善します。入力順、例外、出力、通信契約を維持し、利益を説明できる変更を対象にします。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 調査 | production source の探索と候補選定 | なし | 既存変更を確認し、採否の根拠を整理 | 完了 |
| 2. 実装 | 安全な改善と境界回帰 test | 段階1の候補 | Windows 差分 build と関連 test | 完了 |
| 3. 再確認 | 全差分と残候補のレビュー | 段階2 | 全 test、差分確認、資料同期 | 完了 |

ストリームの先頭削除・改行変換、区間除去、ファイル名変換、トークン予算の行分割、thinking 値と ComfyUI tag の重複検査を改善しました。小さな固定長 option 集合の探索と外部 I/O は、追加の索引や並列化による利益が確認できないため維持します。Windows の並列 build で生成アーカイブの破損を観測し、該当アーカイブを再生成しました。最終の GCC Release 直列 build と全13 test module は成功しました。

## 現行計画: 既存依存ライブラリの活用

**目的:** 既存の Boost、nlohmann JSON、Google Test を適切に活用し、重複処理、不要なコピー、手書きの形式変換を減らす。公開契約と既存の安全性を維持する。

**範囲:** `Hermit/`、`library/`、関連 test と資料を対象とする。Boost の既存 toolchain package を使用し、新規の外部 package は追加しない。公開 C++ header の依存増加、URL の受理範囲、出力形式などに影響する候補は互換性を検証する。製品方針は [USER_DECISIONS.md](USER_DECISIONS.md) に従う。既存の backend 拡張計画の段階順は変更しない。

**完了条件:** 下記候補を実装または根拠付きで見送り、採用箇所の境界回帰と必要な性能比較を完了する。関連責務を再走査し、同条件で有益かつ互換な置換が残っていないことを確認する。Windows x64/MSYS2/GCC の全 CTest、必要な gate、SDK consumer と資料検査を通過し、未検証条件を記録する。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 基準と契約の確認 | 候補ごとの現行動作、依存・ABI・割当・性能の基準、採否条件を整理 | なし | 既存 test、採択済み判断、公開 header と build 設定を照合 | 完了 |
| 2. URL と文字入出力 | scheme 判定、Gradio URL、vLLM query、CLI 設定と SDK 例の Unicode I/O を整理。既存の URL hex 判定・Windows 変換も評価 | 1 | 大小文字、特殊文字、異常 URL、Unicode path、不正 UTF-8 の回帰。接続先を変更しないことを確認 | 完了 |
| 3. JSON と SDK 例 | SDK 例の Base64・JSON escape・置換・CLI を既存ライブラリへ整理。JSON 検証の文字列参照と単一検索を ComfyUI、Anthropic、tool call、model 操作へ適用。公開 wrapper の escape は依存増加と不正 UTF-8 を評価 | 1 | Base64 末尾・JSON 制御文字・不正入力、SDK install consumer と CLI 例を検証 | 完了 |
| 4. 形式処理と stream | ZIP・MessagePack の endian 読取、SSE/NDJSON 行分割、CLI 数値走査の SAX 化、token truncation の改行除去を評価・適用 | 1、3 | 切り詰め・境界・入れ子・分割 chunk・取消・例外順序を回帰。SAX は整数範囲と重複キーを維持 | 完了 |
| 5. 計測と試験整理 | 固定集合・MIME/route 表の flat_set/flat_map、option 出所索引、時刻整形、Google Test parameterization を評価。利益のある変更を採用 | 1〜4 | 同条件の時間・割当を比較し、変更 TU の再 build を確認。試験名と filter、出所の CLI 優先順位を維持 | 完了 |
| 6. 最終監査と同期 | 隣接責務の再走査、採否と残候補の根拠、資料・依存設定の同期 | 2〜5 | Windows 全 CTest、SDK consumer、inventory/dispatch gate、資料リンク・表・差分検査 | 完了 |

段階2では `http.hpp` の `scheme_id()`、`sd_gradio_api_call.cpp` の URI 解釈、`llm_vllm_server_api.cpp` の wake-up tags を優先する。query の符号化は上流の受理形式を確認する。URL の authority は外部接続先として使用せず、既存の安全な経路を維持する。 `http_target_internal.cpp` の部分的な入れ子 escape は不正な残余文字を保持する契約を確認する。Windows 変換は Nowide が不正入力を置換する場合、厳格な拒否を維持できる範囲に限定する。

段階3では `library/examples/execute.cpp` の Base64・JSON 文字列・marker 置換・option 解析を対象とする。公開 wrapper への JSON 導入は consumer の依存と ABI に影響するため、内部共有または現状維持も評価する。JSON の参照は所有元の寿命を確認する。 `GenerateUuidV4` の末尾桁数は Boost.UUID と照合し、形式の修正が必要な場合は影響と回帰を記録する。`GenerateBoundary` の 16進整形は既存の乱数生成と境界長を維持する。

段階4では `image_archive_internal.hpp` と `llm_openpi_messagepack_internal.cpp` の境界検査を残して Boost.Endian の適用範囲を判断する。SSE の空行、CRLF、末尾、`[DONE]` と NDJSON の順序を保つ。SAX の数値 callback で整数の元表記を検査できるか評価し、再解析や診断位置の退行があれば現行方式を維持する。

段階5の `flat_set` / `flat_map` は `llm_video_contract_internal.cpp`、`llm_kc_admin_api.cpp`、`llm_chat_output.cpp` の固定表で比較する。CLI 出所索引は `cli/command_line.cpp` の重複探索を測り、順序と優先順位を維持する。時刻整形、改行除去、試験 parameterization は可読性と既存 filter の互換性を優先する。各候補の結果は該当段階へ要約し、独立した欠陥は課題台帳で追跡する。

**実施結果:** `http.hpp` は Boost.URL の scheme ID を使い、一時文字列を除去した。Gradio は既存の percent encoding とローカル接続制約を維持した。vLLM tags の query 再符号化は wire を変えるため見送った。入れ子 escape の部分復号と Windows の不正文字拒否も既存処理を維持した。Nowide の置換動作へ一律移行すると厳格な入力判定を維持できない。

JSON の空文字判定は `get_ref` を使い、所有元の寿命内でコピーを除去した。SDK 例の Base64 は Boost の iterator を使用し、3種類の末尾を loopback で検証した。JSON escape は不正 UTF-8 の byte 保持を優先し、nlohmann の厳格な dump への置換と公開 wrapper の依存追加を見送った。marker 置換と CLI の専用処理は既存のエラー順序を保つ。UUID の末尾は最小幅指定で既存出力が可変長になり得るため、Boost.UUID への変更は互換性判断を要する。boundary の乱数と幅も維持した。

ZIP と MessagePack の endian 読取に Boost.Endian を使用した。SSE の重複した data 行抽出を共通化し、JSON escape の制御 byte 整形から `snprintf` を除去した。NDJSON と SSE は区切りの契約が異なるため分離した。SAX の整数 callback は元表記を渡さず、CLI の範囲検査と重複キー診断を保つため事前走査を維持した。token truncation の改行処理は既存の区間処理を維持した。

Windows Release の合成 benchmark では route の tree/flat が中央値 0.947/0.921 ms、field が 0.734/0.669 ms、構築割当はそれぞれ 10/1 回と 6/1 回だった。対象を `llm_kc_admin_api.cpp` と video option の固定表に限定した。CLI 出所の線形/索引は8件で 3.69/12.33 ms、100件で 181.44/178.97 ms となり、通常の小規模入力を優先して線形探索を維持した。MIME 表は小さく、別の計測根拠がないため変更しなかった。時刻整形は既存の locale と出力を維持した。Google Test の一括 parameterization は既存の test 名と filter を変えるため見送った。

Windows x64/MSYS2/GCC の `.\build.ps1 test` は全17 CTest 成功。install consumer と Node.js の SDK loopback を含む。`check-cli-option-inventory` と `check-runtime-dispatch` は成功した。`.\build.ps1 benchmark` は成功し、control byte escape の baseline/current は中央値 585.79/68.46 ms だった。変更した production TU の incremental build を確認した。非 Windows と実 backend は未検証である。依存 package と公開要求の変更はない。

**現行段階:** 全段階完了。隣接する URL、JSON、stream、固定表と依存関係を再走査し、追加候補は上記の互換性・計測結果により見送った。

## 現行計画: コピー・ムーブ・参照の最適化

**目的:** 画像・音声・動画・JSON・通信の処理で不要な所有バッファの複製を減らし、読み取り専用データの参照と所有権移動を適切に使う。公開動作、例外順序、通信内容、出力、ABI を維持する。

**範囲:** `Hermit/`、`library/`、SDK 例、関連 test と benchmark を対象にする。production header と実装の呼び出し元も再走査する。採択済みの [USER_DECISIONS.md](USER_DECISIONS.md) を適用し、既存の backend 拡張計画の順序と要求本文を維持する。

**完了条件:** 下記候補を実装または根拠付きで見送り、隣接する責務を再走査する。採用箇所の寿命・境界・出力を検証し、大容量経路は同条件の時間と割当を比較する。Windows x64/MSYS2/GCC の全 CTest、SDK install consumer、必要な gate、資料・差分検査を完了する。非 Windows は保留方針に従う。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 基準確認 | 所有元・寿命・呼出方向と候補の採否条件を確認 | なし | 現行 test、公開契約、baseline 計測方法を確認 | 完了 |
| 2. 大容量データ | 画像・音声・動画・SDK の参照取得と不要な複製を削減 | 1 | byte 一致、空・不正入力、媒体境界、SDK loopback | 完了 |
| 3. JSON 所有権 | JSON 構築・更新・引数渡し・parser 入力のコピーを整理 | 1、2 | shape、キー順、重複キー、例外、元データ寿命を検証 | 完了 |
| 4. 通信と stream | request/response body、chunk、callback の所有権を確認 | 1、3 | loopback、取消、分割 chunk、失敗時の順序と寿命 | 完了 |
| 5. 全体再走査 | 参照、値渡し、const、ループ、view の残候補を評価 | 2〜4 | 公開 API・ABI、参照無効化、差分 build と性能比較 | 完了 |
| 6. 最終検証 | 採否の根拠、資料同期、残候補の再確認 | 2〜5 | Windows 全 CTest、SDK consumer、inventory/dispatch gate、資料検査 | 完了 |

### 大容量データと SDK の候補

| 対象 | 具体的な作業 | 確認事項 |
| --- | --- | --- |
| `sd_tcp_api.cpp`、`stable_diffusion_webui.cpp` | 応答 images の Base64 を `get_ref` で decode に渡す | JSON 所有元が decode 完了まで生存すること。空・不正 Base64 を回帰 |
| `library/hermit_library.cpp` | data_base64、media、WebSocket binary の文字列コピーを除去 | 型検査・例外分類を維持し、decode の入力を const 参照にする |
| `llm_chat_output.cpp` | audio/video/image URL の JSON initializer 内のコピーを調べ、消費専用値は要素への move 代入で構築 | initializer list の const 要素による深いコピーを計測。元の JSON shape を保持 |
| `llm.cpp` | multimodal の audio/video Base64 と生成済み stream text の JSON 構築を調べる | 参照元を再利用しない場合のみ移動。部分 stream と chat の shape を維持 |
| `llm_koboldcpp_image_api.cpp`、`llm_vllm_omni_image_api.cpp` | 画像 list、multipart、JSON payload の中間所有文字列を追跡 | 再利用する画像と消費できる一時値を区別。順序・binary 内容を比較 |
| `llm_video_api.cpp`、`llm_video_contract_internal.cpp` | 動画 decode、検証、multipart のバッファ寿命とコピーを追跡 | 検証に必要な所有バッファは保持。サイズ上限と ZIP/MP4 検査を維持 |
| `llm_realtime_transcription_api.cpp`、`llm_audio_transcription_api.cpp` | 音声 chunk の view を活用し、multipart field の string 分岐で一時コピーを削減 | callback 後に view を保存しない。境界、取消、field 順序を検証 |
| `llm_openpi_api.cpp` | data_base64 の JSON 代入を move 化し、binary/文字列間の重複バッファを調べる | 再符号化による canonical 検査を維持。JSON initializer のコピーを確認 |
| `library/hermit_library.cpp` | parameters と media_name の値コピーを精査し、read-only JSON と文字列を参照化 | Config に保存する値は所有を維持。入力 JSON の変更と無効化を避ける |

### JSON と文字列の候補

| 対象 | 具体的な作業 | 確認事項 |
| --- | --- | --- |
| `cu_manage_api.cpp` | original_ref の filename/subfolder と userdata path の反復取得を参照化 | 型検査と path traversal 判定の評価順を保持 |
| `llm_anthropic_api.cpp`、`llm_vllm_cohere_api.cpp` | type、role、delta の判定用文字列を const 参照化 | JSON を変更する箇所では参照を取り直す |
| `sd_gradio_api.cpp`、`sd_gradio_api_call.cpp` | component_type、event_id の読み取りを参照化 | 所有 JSON の寿命と callback への持ち出しを確認 |
| `public_http_adapter.cpp` | header 値の検証は参照を使い、保存先へのコピーを必要な一回に限定 | 検証失敗時に既存 request を部分更新しない |
| `json_object_keys_internal.cpp` | parser callback のキー取得を参照化できるか調査 | set が保持するキーには所有が必要。重複検出と深さ制限を維持 |
| `json_object_keys_internal.hpp/.cpp`、SDK、NDJSON 呼び出し元 | 入力 iterator 範囲または `string_view` の内部 parser を検討し、全入力・行のコピーを削減 | 同じ callback、UTF-8、NUL、末尾入力、重複キーの挙動を確認。公開 ABI は変更しない |
| `string_extra.cpp` | content を配列へ置換する前に必要なら文字列を move し、JSON 要素へ直接代入 | 移動元を上書きする前に所有を確保。空文字列時の shape を保持 |
| `llm_embedding_api.cpp`、`llm.cpp` | `std::move` を含む initializer list を調べ、必要なら JSON 要素への move 代入へ変更 | 構築結果と例外順序を維持。小さな値の一律変更は避ける |
| `llm_audio_transcription_api.cpp` | string field と dump 結果の分岐を分け、string の一時コピーを除去 | `AppendAudioField` が呼び出し中だけ参照することを確認 |
| `cu_asset_api.cpp` | 固定 key ループの文字列生成を調べ、可能なら string_view を使用 | JSON key API が要求する所有型・変換コストを確認 |
| `library/hermit_library.cpp`、`llm_model_api.cpp` | 分岐判定用の operation/job_id を参照化 | Config への保存、戻り値、別スコープでの利用には所有を維持 |

### 通信・寿命・全体の候補

| 対象 | 具体的な作業 | 確認事項 |
| --- | --- | --- |
| `llm.cpp`、`llm_kc_admin_api.cpp` | 最終使用後の body を値受け HTTP factory へ move | 後続の参照・ログ・再試行で body を使わないこと |
| `public_http_adapter.cpp`、`public_types.hpp` | response body、headers、options の移動と予約容量を確認 | const executor 契約や公開型を維持。複数利用する値を消費しない |
| `llm_http_stream_api.cpp`、`stream_buffer_internal.hpp` | frame/chunk view の有効期間と buffer erase/reallocation を確認 | callback が view を保持しないこと。分割、CRLF、取消を回帰 |
| `llm_ollama_model_api.cpp` | NDJSON 行を parser の範囲入力で直接処理できるか評価 | 行の所有元を保持し、行番号と末尾処理を維持 |
| `sd_gradio_api_call.cpp`、`sd_gradio_api.cpp` | URL・path・MIME の substring を所有文字列と view に分類 | 一時 `std::string`、path.string()、変更される buffer から view を返さない |
| `llm_vllm_omni_speech_api.cpp`、`llm_vllm_task_api.cpp` | SSE 行と payload の view が buffer 更新を跨がないか確認 | callback 保存・非同期境界では所有コピーを保持 |
| `filesystem.cpp`、`string_utils.cpp` | 入出力の一時バッファと substring を追跡 | OS/API に所有・終端文字列が必要な箇所は維持 |
| `library/include/hermit/library.hpp` | DLL callback と戻り値の data 所有・解放境界を監査 | ABI、callback 同期契約、DLL の allocator を維持。view の返却は導入しない |
| `Hermit/` と `library/` の全 production source | 値渡し引数、range-for の値コピー、const 値への move、返却時の不要な move を再走査 | 小さな値、NRVO、共有される所有物は個別判断。機械的な一括置換を避ける |
| 同領域の JSON 操作 | `value()`、`get()`、initializer list、配列追加の深いコピーを再走査 | 型変換、既定値、例外、alias、iterator 無効化を維持 |
| 同領域の view と callback | 戻り view、lambda capture、コンテナ再配置、非同期利用を監査 | dangling を導入しない。所有が必要な境界では string を保持 |

### 検証と採否

大容量候補は同じ入力と Release 設定で時間、割当回数、ピークメモリを比較する。代表的な小入力と大入力を分け、測定環境と条件を記録する。測定器自体の影響と未測定項目を明記する。

既存の Windows launcher を使用し、変更範囲の回帰後に全 test と SDK consumer を実行する。JSON の不正型・重複キー・深さ・UTF-8・埋め込み NUL、空入力、境界サイズ、例外分類、stdout/stderr、CLI/INI 優先順位を確認する。必要な場合は lifetime を検出できる検証を追加する。

公開型や callback の寿命を変える案、効果を確認できない案は現状を維持し、理由を本節へ記録する。内部依存の変更は [DEVELOPMENT_REFERENCE.md](DEVELOPMENT_REFERENCE.md) と同期する。独立した欠陥は [ISSUES.md](ISSUES.md) へ記録する。

### 完了結果

全6段階を完了した。JSON parser は同期的な入力範囲を受け取り、SDK 入力全体と NDJSON 行の一時文字列を削減した。媒体 decode、HTTP header、backend の判定では所有 JSON の文字列を参照し、最終使用する request body と JSON の媒体データは移動した。音声 chunk は元バッファの範囲を使い、符号化結果を JSON へ直接代入した。公開 DLL の型、解放方法、callback 契約は維持した。

所有が必要な Config、map/set のキー、戻り値、非同期境界のデータ、OS に渡す終端文字列は保持した。stream buffer の更新を跨ぐ view と公開 API から返す view は採用しなかった。固定キーの変換や小さな値、NRVO 対象の戻り値は一律に変更せず、寿命と変換コストを確認した。媒体の canonical 検証と再利用するバッファは維持した。

Windows x64/MSYS2/GCC Release の benchmark では、4 MiB JSON の入力コピーと view の解析が各10.5381 ms、6.8318 ms だった。4回実行の中央値で、warmup 2組の後に5組を比較した。JSON の文字列値コピーと移動は各7.6459 ms、2.8419 ms だった。計測用文字列 allocator の割当は2回から1回、ピークの文字列領域は8,388,610 bytes から4,194,305 bytes へ減った。64 bytes 入力でも2回から1回だった。allocator は文字列領域のみを計測し、JSON ノードやプロセス全体のメモリは含まない。実 backend の応答時間は未測定である。

Windows 全 CTest は17/17成功し、SDK install consumer、`check-cli-option-inventory`、`check-runtime-dispatch` も成功した。空入力と非終端部分範囲の parser 回帰を追加した。差分 build は no-op 3.39 s、parser TU の再コンパイルと exe/DLL の再リンクが5.59 s だった。launcher を含む単発の経過時間で、変更前との build 速度比較は行っていない。非 Windows は保留方針に従い未検証である。

**現行段階と次の作業:** 全6段階完了。残候補は上記の所有権・寿命上の理由により見送りとし、追加作業は必要な根拠が得られた際に判断する。

## 現行計画: 低リスクの C++20 近代化

**目的:** 既存の C++20 機能を内部実装へ局所的に適用し、一時割当と重複記述を減らす。ユーザーが承認した低リスク候補を対象にする。

**範囲:** `Context` の検索、固定表、内部の範囲アルゴリズム、検証関数と局所宣言を対象とする。公開 API・ABI、CLI、wire format、例外分類と評価順、既定値を維持する。採択済みの [USER_DECISIONS.md](USER_DECISIONS.md) を適用し、完了済み計画の順序と要求本文を維持する。

**完了条件:** 下表の候補を適用または根拠付きで見送る。変更範囲の回帰、Windows 全 CTest、SDK consumer、必要な gate と資料検査を完了する。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 透過検索 | `core.cpp` の `Context::get` は既存の透過 hash で `string_view` を直接検索する。 `erase` は検索後に iterator を削除し、所有キーの生成を省く。保存時のキー所有は維持する | なし | 親 context の探索順、空・存在しないキー、埋め込み NUL、削除と再設定を回帰 | 完了 |
| 2. 固定表 | `cu_asset_api.cpp`、`cu_manage_api.cpp`、`cu_manage_asset_api.cpp` の固定許可 field・root と `llm_vllm_cohere_api.cpp` の event_types を `constexpr std::array<std::string_view, N>` にできる箇所で置換する | 1 | 許可・拒否 field、比較、順序、view の静的寿命を確認。変換で挙動が変わる表は維持 | 完了 |
| 3. 範囲と検証 | `cu_manage_api.cpp`、`cu_asset_api.cpp`、`cu_manage_asset_api.cpp` の検索・判定を `std::ranges::find`、`any_of`、`all_of` の候補とする。`cu_websocket.cpp`、`llm_websocket_api.cpp`、`llm_omni_speech_stream_api.cpp` の固定 header 検索と `llm_http_request.cpp`、`public_http_adapter.cpp` の比較には `ranges::find`、`ranges::equal` を検討する | 2 | 比較型、長さ、短絡評価、例外順序を維持。可読性の利益がない置換は見送る | 完了 |
| 4. 局所宣言と検証 | `FindEmbeddingContract`、`IsSafeUserdataPath` を起点に内部検索・検証関数の `[[nodiscard]]` を監査する。`cu_manage_validation.cpp` の prefix 判定を `starts_with`、`sd_gradio_api_call.cpp` の JSON キー検索を `contains` の候補とする | 3 | 呼び出し元の意図的な結果破棄、JSON 型と prefix の境界を確認。警告・失敗時動作を維持 | 完了 |
| 5. 宣言の整理 | 固定表の型推論と `std::to_array`、同期処理内の `string_view`、if 初期化文、構造化束縛、局所 `const`・`constexpr` を同領域で調査し、寿命と参照・値の区別が明確な箇所だけ適用する | 2〜4 | 一時値の寿命、暗黙変換、move、コピー、変更可能性を確認。宣言変更だけの利益がない箇所は維持 | 完了 |
| 6. 最終検証 | 採否の根拠と必要な内部構成資料を同期する | 1〜5 | `.\build.ps1 test`、SDK consumer、`check-cli-option-inventory`、`check-runtime-dispatch`、`git diff --check` と資料リンク・表検査 | 完了 |

### 採用範囲の制限

検索用 view は呼び出し中だけ使い、保存するキーは所有する。C++20 の `unordered_map` は透過検索後に iterator で削除する。公開 header の型変更、非同期 callback の寿命変更、WebSocket のスレッド・取消方式の変更、`boost::variant` の移行、C++23 への要件引き上げは本計画の対象外とする。バイナリ範囲の `span` 化も既存の境界検査や型変換に影響するため、独立した評価まで保留する。

### 完了結果

Context の検索と削除に透過検索を使用し、親 scope、空キー、埋め込み NUL、部分範囲、削除と再設定を回帰確認した。ComfyUI の固定許可表と Cohere の event 表を静的配列にし、対象の検索・HTTP 比較を ranges へ移した。内部契約検索と userdata path 検証に nodiscard を付け、prefix と JSON キー判定を整理した。

局所宣言では固定表の型推論、同期処理の view、条件初期化と構造化束縛を適用箇所で確認した。既存の短絡評価・所有権を変える置換と、可読性の利益がない一括置換は見送った。公開型と非同期処理は変更していない。

Windows x64/MSYS2/GCC Release の全 CTest は17/17成功。SDK install consumer、CLI inventory と runtime dispatch gate も成功した。非 Windows は保留方針に従い未検証である。

**現行段階と次の作業:** 全6段階完了。次は例外管理と noexcept の改善を開始する。

## 現行計画: 例外管理と noexcept の改善

**目的:** 例外分類、機密保護、資源解放と C ABI 境界を監査し、非送出性を確認できる内部関数へ `noexcept` を適用する。

**範囲:** CLI/runtime、SDK/DLL、HTTP/WebSocket、stream、logging、内部の例外生成・RAII を対象とする。採択済みの [USER_DECISIONS.md](USER_DECISIONS.md) の UDEC-032/036 を適用する。先行する C++20 近代化計画の順序、公開 ABI、CLI・wire format・取消契約、要求本文を維持する。

**完了条件:** 下表の候補を実装または根拠付きで見送る。例外・取消・解放の異常系と機密保護を回帰で確認し、Windows 全 CTest、SDK consumer、必要な gate と資料検査を完了する。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 境界監査 | `runtime_main.cpp` の `PublicErrorMessage` と catch 節、`cu.cpp` の直接 throw、`errors.hpp` の例外生成・nested 情報を調査する。CLI、DLL、backend、callback の分類とメタデータを確認する | 先行する C++20 近代化計画 | UDEC-036 の終了状態0・1・2・70、stderr 一度、入力値・例外本文の非記録を照合。漏えい・誤分類は再現の有無を区別 | 完了 |
| 2. 分類と伝播 | 直接 throw と広い catch を調べ、想定した JSON・Base64・CLI 変換失敗だけを再分類する。元例外は必要に応じて `throw;` または nested 情報で保持する。内部の `bad_alloc`、logic error、backend 起因、取消の区別と CLI/DLL の共有可能な分類を整理する | 1 | 例外型・origin・終了状態と境界固有の戻り値を維持。任意の `what()`・Description・path・HTTP body を公開診断や log に流さず、未分類例外は内部障害へ分類 | 完了 |
| 3. 非送出性 | `Result`、`ClassifyFailure`、固定契約の検索・検証、単純な値 accessor・enum 比較を監査する。解放関数、move、template は実装と member の条件を確認し、保証できる箇所だけ `noexcept` または条件付き指定を適用する | 1、2 | `RunCommand`、`ExceptionSafeMain`、DLL `Execute` の catch 内と結果生成も確認。型特性の `static_assert` と override・公開署名の互換性を検証 | 完了 |
| 4. RAII と取消 | `Tcp::Close`、WinHTTP/curl 解放、`LocationScopeGuard` の部分初期化と destructor、move 後の状態を監査する。Windows WebSocket の sender join、最初の例外保持、SDK/curl callback の例外退避と解放後の再送出、logging fallback を確認する | 1〜3 | 解放時の二重処理・追加例外、callback の false と例外、送受信同時失敗を検証。blocking I/O と取消契約を維持し、thread 方式の変更は必要性を確認 | 完了 |
| 5. 異常系回帰 | CLI/DLL の入力不正・backend 不正応答・内部障害、stream 分割中の取消・切断・例外、資源取得途中の失敗、logging 無効・file 初期化失敗を検証する。割当失敗は安全に模擬できる内部境界で検討する | 2〜4 | stdout/stderr 分離、秘密情報を含む例外の非出力、診断回数、SDK callback 例外の解放後再送出、終了状態を確認 | 完了 |
| 6. 最終検証 | 採否の根拠と内部構成・検証資料を同期する | 1〜5 | `.\build.ps1 test` の全 CTest と SDK consumer、`check-cli-option-inventory`、`check-runtime-dispatch`、`git diff --check` と資料リンク・表検査 | 完了 |

### 適用条件

文字列・JSON・コンテナの生成変更、ファイル・通信・logging、利用者 callback、mutex 取得、変換・例外情報構築には一律に `noexcept` を追加しない。公開 virtual 関数と DLL ABI の署名は維持する。失敗通知が必要な終了処理は明示的な終了関数で扱い、destructor は巻き戻し中に例外を送出しない。C callback は例外を境界外へ出さず、既存契約に従って呼び出し元へ戻す。

### 完了結果

直接 throw を既存の例外生成経由に統一し、KoboldCpp の server feature 失敗で server の error 本文を診断へ渡さないよう変更した。sentinel を含む応答で回帰確認した。画像 Base64 の捕捉を入力例外へ限定し、CLI・OpenPI・音声の割当失敗を再送出する。純粋な契約検索・分類と DLL 結果生成に `noexcept` を適用した。

Windows 全 CTest は17/17成功し、両 gate も成功した。logging 属性の部分初期化時に取得済み属性だけを解放し、既存属性を保持するよう修正した。source-location 有効の Windows build と再度の全17 CTest が成功した。SDK callback 例外と取消の既存回帰を確認した。

**現行段階と次の作業:** 全6段階完了。資源解放・取消と既存異常系回帰を確認し、公開 ABI と thread 方式を維持した。

## 現行計画: 保守性と検証の低リスク改善

**目的:** テスト資源の分離、等価な内部処理の重複削減、静的検査と開発時の再現性を改善する。

**範囲:** production の局所 helper、test、既存の build・検証 script と関連資料を対象とする。先行する C++20 近代化と例外管理の計画順序を維持し、既に扱った候補は重複実装しない。公開 API・ABI、backend の仕様・既定値、wire format、locale 規則、要求本文を維持する。

**完了条件:** 下表の候補を実施または根拠付きで見送る。変更範囲の回帰、差分 build、Windows 全 CTest、SDK consumer、必要な gate と資料検査を完了する。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. テスト資源 | 固定一時 path を使う test を調べ、作成成功した一意なディレクトリだけを所有・解放する。環境変数・作業ディレクトリ・乱数状態の変更と loopback fixture の setup/teardown を整理する | 先行する例外管理計画 | 並列実行、途中失敗、既存 path が存在する場合を検証。所有外の path を削除せず、変更した状態を復元する | 完了 |
| 2. 内部重複 | 動画 API の `IsSafeVideoFieldName`、`VideoFilename` など、同一と確認できた処理を局所共通化する。HTTP header・Content-Type・小文字変換・固定値・JSON 型判定は規則が一致する場合に限り整理する | 1 | 許可文字、locale、空白、大小文字、欠損・不正型、失敗順序と backend 固有の差を回帰で確認する | 完了 |
| 3. 局所品質 | 直接 include、未使用変数、初期化、整数幅・符号の変換、定数の単位、条件式、内部 accessor と命名・コメントを整理する。長い関数は同一 TU 内の純粋な検証に限定して分割する | 2 | 条件付き compile、Windows 専用コード、template、短絡評価、既存の JSON 初期化規則を確認。変更に伴う差分 build を検証 | 完了 |
| 4. 境界回帰 | 固定 seed とケース番号で再現可能な文字列・JSON 試験を補完する。stream の分割・CRLF・UTF-8・終端、binary の空・切断・上限、Base64、HTTP header・Content-Type、URL、数値境界、CLI/INI を既存 test と照合する | 1〜3 | 不足ケースのみ追加。既存 test 名・filter を保ち、parameterization は互換性を確認できる fixture に限定。診断に機密値を含めない | 完了 |
| 5. 検証ツール | 内部 header 単独 compile、enum switch と固定契約の `static_assert`、既存警告の差分を検討する。affected-test の古い依存情報、timing ログの空・失敗・locale、launcher 終了コード、CMake target/test、生成資料・SDK inventory・Markdown 検査を補完する | 3、4 | 既存の既定動作を維持。compile database の静的検査は任意とし、benchmark の条件・checksum・測定範囲と Windows 配布 DLL を確認。新たな必須依存を加えない | 完了 |
| 6. 最終検証 | 採否と根拠を記録し、内部構成・test 手順・関連資料を同期する | 1〜5 | Windows の `.\build.ps1 test`、SDK consumer、`check-cli-option-inventory`、`check-runtime-dispatch`、`git diff --check`、資料リンク・表検査 | 完了 |

### 適用条件

共有 fixture と parameterization は test 名・filter・通信順序を維持できる範囲に限定する。固定契約の検証は既存契約に基づき、未定義の制約を追加しない。未使用 include の削除は条件付き compile と header 単独利用を確認する。

公開 API・ABI、backend の既定値、locale の文字分類、一括 formatter、新規依存、全 target の `-Werror`、非同期・所有権モデルの刷新、大規模な未計測の分割は対象外とする。

### 完了結果

システム一時領域の固定 path を削除していた filesystem、builtin、画像、media テストを、作成成功した一意なディレクトリの RAII 管理へ移した。二つの同時所有と片方の解放を回帰確認した。CTest のモジュール別作業領域と既存の注入環境を維持し、既存の loopback fixture の通信順序は変更していない。

動画 multipart の field と filename の検証を共通化した。許可文字、空名、改行、引用符、path 区切りと filename fallback を回帰確認した。Content-Type の backend 固有差、locale を使う文字分類、JSON の型検査順序は維持した。局所 include と関数の依存を確認し、利益のない関数分割と一括命名変更は見送った。

既存の全 byte 分割、CRLF の組合せ、UTF-8、Base64、数値・CLI/INI 境界の回帰を確認した。timing parser に空入力と失敗を含む合成ログの自己検査を追加した。affected-test の古い依存情報の拒否と自己検査を確認した。内部固定契約の既存 static_assert を維持した。全 header の単独 compile と compile database の必須化は build 構成を広げるため見送った。

Windows Release の差分 build、全 CTest 17/17、SDK consumer、両 gate、script 自己検査が成功した。

**現行段階と次の作業:** 全6段階完了。次はメモリ使用量と割当の計測基準を取得する。



## 現行計画: メモリ使用量と割当の改善

**目的:** 画像・音声・動画、JSON、通信と stream のピーク使用量・割当・保持容量を測定し、既存契約を維持できる大容量経路の重複を減らす。

**範囲:** `Hermit/`、SDK、既存メモリ計測 script と benchmark を対象とする。先行する保守性・検証計画の後に実施する。既存の入力上限、公開 API・ABI、CLI、wire format、取消・例外分類と採択済みの [USER_DECISIONS.md](USER_DECISIONS.md) を維持する。

**完了条件:** 候補ごとに変更前後を同条件で比較し、利益と互換性を確認した変更を採用する。実施しない候補は理由を記録する。Windows 全 CTest、SDK consumer、必要な gate と資料検査を完了する。

| 段階 | 成果物 | 依存・開始条件 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 計測基準 | `scripts/measure-stream-test-memory.ps1` と既存 benchmark を基に、stream、Base64、画像 batch・multipart、SDK JSON、動画、OpenPI を小・大入力と反復処理で比較する。成功・取消・失敗後の保持量も調べる | 先行する保守性・検証計画 | Windows Release の条件・checksum・時間・peak working set を記録。割当回数・領域別ピークは安全な局所計測で区別し、fixture と process 全体の影響、未測定項目を明記 | 完了 |
| 2. サイズと容量 | `llm_video_api.cpp` 等の読込後の 512 MiB 検査を確認し、`filesystem.cpp` の上限付き読込を検討する。multipart、Base64、JSON の容量計算と `reserve` の過不足・加算乗算 overflow を監査する | 1 | 既存上限の直前・一致・超過、読込中の増大、空入力、注入 reader、失敗順序を確認。事前ファイルサイズだけに依存せず、公開上限は変更しない | 完了 |
| 3. 大容量の寿命 | `tcp.cpp` と HTTP adapter の request body 複製、動画・画像・音声 multipart の元データと構築先、SDK の JSON・Base64・binary、OpenPI の MessagePack 正規化と変換を追跡する。不要な中間領域と JSON の保持期間を削減する | 1、2 | byte 一致、形・順序・canonical 検査、所有元の寿命、取消と失敗を回帰。HTTP body の所有権や注入 executor の契約を維持 | 完了 |
| 4. stream と通信 | `stream_buffer_internal.hpp` の使用量・容量・先頭削除量と SSE の単一・複数 data 行を測る。必要ならカーソル・長寿命 buffer の容量解放を評価する。WinHTTP/TCP の応答蓄積と即時転送を比較する | 1〜3 | CRLF・UTF-8・分割・終端・上限・取消を回帰。view の寿命を守り、頻繁な `shrink_to_fit` や再割当を避ける | 完了 |
| 5. 段階処理の評価 | 画像 batch の順次処理、音声 chunk の段階的読込、動画 multipart 構築、HTTP streaming 送信、逐次 decode、JSON SAX、`std::pmr`、byte 単位の LRU 制限を個別評価する。固定表と cache の保持 byte も確認する | 1〜4 | 現行 reader・callback・順序・再試行・cache 契約への影響と実測利益を記録。公開動作や上限を変える案は判断を分離し、承認なしに導入しない | 完了 |
| 6. 最終検証 | 採否・計測条件・結果を記録し、内部構成と test 手順を同期する | 1〜5 | `.\build.ps1 test` の全 CTest、SDK consumer、`check-cli-option-inventory`、`check-runtime-dispatch`、`git diff --check` と資料リンク・表検査 | 完了 |

### 適用条件

容量予約はサイズが確定し overflow を検査できる箇所に限定する。単発の working set は割当回数を示さない。計測用 allocator の対象領域を明示し、プロセス全体のピークと区別する。実 backend が未測定の場合は結果に明記する。

逐次処理は既存の注入 reader と同期 callback で同等性を確認できる経路から検討する。公開 API・既定の上限・出力順序・失敗時の部分出力を変える変更は本計画で自動採用しない。

### 完了結果

Windows x64/MSYS2/GCC Release で同一 benchmark を変更前後に各3回実行した。64 bytes と 4 MiB の合成入力を用い、各操作4回を1組として2組の warmup 後に5組の中央値を出した。プロセス全体の peak working set の中央値は 40,620,032 bytes から 36,380,672 bytes になった。benchmark 自身の入力、他の測定、ランタイムも含む。文字列 allocator の割当回数と peak は文字列領域だけを対象とする。

4 MiB の3回の実行中央値では、OpenPI MessagePack decode が 17.2394 ms から 10.9233 ms、動画 bodies multipart が 15.8102 ms から 10.0245 ms だった。動画は注入 reader と executor を使い、構築した body に元の bytes が存在することを確認する。UUID によって body 長と checksum が数 bytes 変動する。OpenPI の encode と SDK と共通の JSON parser も計測した。実 backend、SDK 全体の JSON 処理時間、個別処理終了後の allocator 保持量は測定していない。

実ファイルの動画読込は既存の 512 MiB 上限を適用し、事前サイズと逐次読込の両方を確認する。注入 reader の呼出順と上限検査は維持した。動画 multipart は容量を安全に予約し、構築後に元の動画領域を解放する。 OpenPI Base64 の旧処理を再現した比較と直接 decode の比較では、4 MiB の中央値が 278.858 ms から 121.584 ms になった。両方式で復号内容を照合した。OpenPI はバイナリ map key が存在する場合だけ MessagePack 正規化領域を作成する。ndarray は直接 binary 領域へ decode し、末尾 quartet で canonical padding を確認する。

stream、Base64、画像 batch・multipart、取消・失敗、動画、OpenPI の既存テストを測定した。単発の peak working set はプロセス全体の値であり、短いテストでは sampling の精度に制約がある。stream は既存の上限・cursor・消費時の削除を維持した。TCP の const request と注入 executor は所有権を移せず、WinHTTP は既存 body を直接送信するため、共有境界の変更は見送った。

画像 batch の逐次送信と音声 chunk の逐次読込、動画・HTTP の streaming 送信は失敗時の部分出力、再試行、callback または reader 契約に影響するため見送った。JSON SAX と PMR は既存の DOM 契約と allocator の寿命を変える範囲が広く、利益を実証できず見送った。固定表と LRU の byte 制限は既存の個数・退避契約を維持した。頻繁な容量縮小も再割当を増やすため見送った。

上限一致・超過・空・欠損ファイル、途中の binary map key と切断、OpenPI canonical 入力の既存回帰を確認した。Windows 全 CTest 17/17、SDK consumer、両 gate が成功した。非 Windows は保留方針に従い未検証である。

**現行段階と次の作業:** 全6段階完了。先行する3計画を含め、全段階の実装・採否記録と検証を完了した。


## 現行計画: 実装の追加改善

**目的** 直前の提案を責務、計算量、所有権、障害処理、通信、型、build、検証の観点から評価し、公開契約を維持できる改善を実施する。

**範囲** `Hermit/`、SDK、既存の benchmark・test・検証 script と所管資料を対象とする。既決の [USER_DECISIONS.md](USER_DECISIONS.md) を適用する。要求本文、CLI/API/ABI、wire format、取消と失敗時の意味、locale、既定値を維持する。非 Windows の実測は ISS-040 に従い保留する。

**完了条件** 各段階の候補を実装または根拠付きで見送る。性能を理由に採用する変更は同条件の Windows Release 比較で確認する。全 CTest、SDK install consumer、CLI inventory・runtime dispatch gate、資料検査を完了する。

| 段階 | 成果物と評価範囲 | 依存 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 契約と境界 | 固定契約の ID・route 重複、enum switch、JSON・Base64・MessagePack の境界、stream 分割・UTF-8、SDK callback、資源の並列利用を監査する。既存回帰に不足するケースを補う | 先行計画完了 | 固定 seed、既存 filter、異常系と秘密情報非出力 | 完了 |
| 2. 責務と重複 | runtime dispatch、CLI binding、動画 bodies、Gradio、model、vLLM task、音声 multipart、HTTP method/header、OpenPI session の重複を照合し、等価な内部処理を局所整理する | 1 | 評価順、JSON shape、wire bytes、dispatch gate | 完了 |
| 3. 型と依存 | 固定表、検索、数値変換、所有権、accessor、enum、header 単独利用、重い include と大規模 TU を調査する。SDK header、警告、差分 build を確認する | 2 | 型・ABI 互換、同一 build tree の差分計測 | 完了 |
| 4. 性能と保持量 | CLI・契約検索、LRU、URL・MIME、JSON、動画・音声・画像・SDK・OpenPI のコピーと stream 保持容量を比較する。benchmark の checksum と条件を揃える | 2、3 | 小・大入力、反復、時間、process peak と計測範囲を記録 | 完了 |
| 5. 障害と通信 | catch・機密保護・logging fallback、再試行、WebSocket 同時失敗・取消・timeout、TCP 再利用、WinHTTP chunk と複数 session を監査・回帰する | 1〜4 | loopback、callback 例外、送信済み状態、ISS-042 の制約を維持 | 完了 |
| 6. 最終検証 | affected-test と timing script、依存情報、資料を照合し、採否を記録する | 1〜5 | Windows Release 全 CTest、SDK consumer、両 gate、差分・リンク・表検査 | 完了 |

### 採否の条件

固定表の配列化・二分探索、JSON 検索の統合、移動・参照への変更は比較型、寿命、失敗順序を確認する。大規模 TU は compile と差分 build の利益を測ってから分割する。重複が backend 固有契約を表す場合は維持する。

HTTP streaming 送信、JSON SAX、広範な PMR、WebSocket thread モデル、cache 退避規則、公開 API・ABI、backend option の意味と既定値の変更は独立した契約評価を要するため本計画で自動採用しない。信頼済み WSS と実 backend は利用可能な検証環境が必要で、未検証を成功扱いしない。

### 完了結果

固定契約の token・model action・送信済み failure 分類を compile 時に確認した。OpenPI の Base64 は 0〜256 bytes の全長、MessagePack は深さの境界と不正・切断入力を追加検証した。既存の stream 分割・UTF-8・SDK callback・並列 isolation の回帰を維持した。

vLLM task の共通 JSON request 構築を局所化し、rerank の field 検索を統合した。動画 bodies の field 検証を分離し、固定 field と動画 MIME を小さな配列で検索する。HTTP method 変換を一箇所にまとめ、全 method の往復を compile 時と adapter test で確認した。OpenPI の要求準備を session から分離し、所有する JSON と送信用に取り出した MessagePack 領域の重複保持を削減した。音声 multipart の構築後は元の音声領域を解放する。

runtime dispatch は既存の handler 分離と gate の対応を維持した。CLI binding は既に機能別に分かれ、共通化は Boost の通知・既定値・適用範囲の評価順を広げるため見送った。Gradio・model・backend 固有の request は wire 条件が異なる箇所を維持した。大規模 TU の分割、全 header の単独 compile、全 target の警告強制は利益を確認できず見送った。既存 SDK install consumer と固定契約の検査を利用した。

Windows Release の比較では、6 field の tree 検索が 0.7445 ms、配列が 0.2640 ms、JSON の contains と at が 0.8459 ms、find が 0.6054 ms だった。checksum は一致した。LRU は容量内 100 keys と退避を伴う 1200 keys の反復で結果と callback 回数を確認した。退避規則、CLI 検索の構造、locale の文字分類、公開 API・ABI は維持した。

4 MiB の要求 JSON の合成比較では copy が 10.9185 ms、move が 6.1814 ms で checksum が一致した。文字列領域の割当は 2 回から 1 回、peak は 8,388,610 bytes から 4,194,305 bytes になった。時間は 4 回実行した round の中央値であり、allocator は文字列領域だけを計測する。媒体 benchmark 全体の process peak は 3 回で 42,029,056、42,061,824、41,529,344 bytes だった。実 backend の処理時間や音声・OpenPI session 全体の peak は未測定である。単一 TU の差分 build は 6.155 秒、無変更は 3.778 秒だった。変更前の build 比較は実施していない。

対象の広い catch で bad_alloc を再送出し、既存の予期しない例外分類へ伝える。既存の logging fallback、送信済み request の再試行禁止、WebSocket の callback 例外・送信側失敗、stream 取消と並列 isolation の回帰を確認した。WebSocket thread・HTTP streaming・PMR・SAX は取消、寿命、wire 契約への影響が広いため見送った。信頼済み WSS と実 backend は環境が必要で、ISS-042 の保留を維持する。

Windows Release 全 CTest 17/17、SDK install consumer、CLI inventory と runtime dispatch gate、timing・affected-test・backend replay script の自己検査が成功した。資料の直接 include 一覧を同期した。非 Windows は ISS-040 に従い未検証である。

**現行段階と次の作業** 全6段階完了。未検証の環境と独立した契約変更は既存の保留方針に従う。

## 現行計画: Codex 利用量と検証効率

**目的** Codex に渡す出力と重複調査を減らし、必要な検証の品質と開発速度を維持する。

**完了条件** 候補を実装または理由付きで見送る。Windows Release で要約の成功・失敗・終了コード、関連 test 選択、全 CTest、SDK consumer、両 gate を確認する。出力削減と時間を測定し、実際の Codex 利用枠への効果は取得できる範囲で区別する。

| 段階 | 成果物と候補 | 依存 | 検証 | 状態 |
| --- | --- | --- | --- | --- |
| 1. 出力 | build/test 要約、失敗分類、限定再実行、機密情報を含まない記録 | なし | 成功・失敗の合成入力、終了コード | 完了 |
| 2. 選択 | 既存の関連 test 選択、複数 module、gate、全体への昇格理由を連携 | 1 | 未知・共有変更・古い依存情報の安全側選択 | 完了 |
| 3. 再利用 | 検証記録と入力 fingerprint、重複実行の検出、build/cache の評価 | 1、2 | 変更・構成差・失敗時の失効 | 完了 |
| 4. 作業文脈 | 差分と対象節の取得、検索上限、資料の役割、短い再開記録を規範へ反映 | 1 | 必須資料・最終レビューの維持 | 完了 |
| 5. 実行効率 | 並列、fixture、分割、benchmark/replay 選択、bootstrap、PCH 等を評価 | 2、3 | 既存契約と測定可能な利益 | 完了 |
| 6. 最終検証 | 要約出力量と時間の比較、全体 gate、資料と最終レビュー | 1〜5 | Windows Release 全 CTest、SDK consumer、両 gate、資料検査 | 完了 |

### 候補の評価範囲

出力と失敗抽出、関連 test 選択、段階的検証、重複 build/test 検出、実行記録、差分・部分読取、生成物除外、検索上限、文脈と履歴の再利用、報告の簡潔化を扱う。build cache、構成判定、並列数、遅い test、fixture、TU、SDK、gate、benchmark、replay、bootstrap を評価する。

実行計画表示、失敗分類、ログ保護、結果比較、script 自己検査、資料検査、依存グラフ、PCH、unity build、incremental link、開発構成、profiling、利用量測定も評価する。全体検証の既存条件を維持し、記録のみで実行済みと判定しない。

### 完了結果と採否

- build.ps1 の Compact は成功時の出力を集約し、失敗時は test 名・位置・分類と詳細取得方法を返す。任意のログ本文は保持しない。既存 launcher の限定 target/filter と詳細出力を維持し、複数 module を一括指定する。
- plan-validation.ps1 は既存の関連 test 選択を利用し、編集時の候補、最終の全体検証、gate、資料検査を表示する。未知の変更は全体検証へ昇格する。変更文書の表と local link は check-markdown.ps1 で検査する。
- Record と check-validation-record.ps1 は入力・構成・toolchain の fingerprint と成功・失敗を照合する。変更中や取得不能の記録は一致しない。外部状態や ignored 入力は網羅できないため、自動 skip は採用しない。重複 build/test の判断材料として使い、要求された検証は実行する。
- AGENTS.md と build/test skill に差分・対象節・検索上限、短い再開情報と報告、既存資料の責務、compact 出力と検証選択を反映した。生成物と vendored source は通常検索の対象から外し、必要な調査では参照する。独立した履歴・検索 cache は更新漏れを防ぐ仕組みの維持費が大きいため見送った。
- benchmark は media・escape・lookup を選択可能にした。SDK consumer と gate は既存の選択と全体 CTest を維持した。replay は既存の比較 script を使用する。scenario 単位の捕捉変更は比較対象の一致確認が必要なため見送った。
- compiler cache は既存の自動検出を維持した。計測時の累積統計は cacheable 14,168 件、hit 2,420 件だった。今回の変更だけの hit 率は未測定である。並列数・構成再利用は既存設定を維持し、bootstrap の検査省略は package 更新の検出を弱めるため見送った。
- fixture 共有、test TU 分割、PCH、unity build、incremental link、別開発構成は個別の利益を実証できず、隔離・再 build・診断への影響があるため見送った。遅い test の調査には既存 timing script を使用する。巨大 fixture の削減や並列順序の変更は境界・競合検出を維持する計測が必要である。profiling は必要時に既存 script を使う。
- 検証の構造化記録、失敗分類、計画表示、script 自己検査を追加した。依存情報の完全性を前提にした既存選択を維持し、可視化専用の依存グラフは追加しない。Codex の実利用枠と不具合見逃し率は取得できず、文字数を代理指標とする。

Windows Release の全 test 出力は 3,392 文字から 76 文字に要約された。要約行自体と計測表示は比較の対象外である。compact は 32.6 秒、通常出力は 29.09 秒だった。各1回の計測で実行時間には変動があり、速度向上は確認できない。関連2 module の出力は 1,246 文字から 61 文字だった。token 数や Codex 利用枠への削減率は未測定である。

Windows Release 全 CTest 17/17、SDK install consumer、CLI inventory・runtime dispatch gate が成功した。関連 test、失敗 target の終了コード、記録照合、script 自己検査、3 benchmark 群を確認した。非 Windows は ISS-040 に従い未検証である。

**現行段階と次の作業** 全6段階完了。利用量と検出品質の長期比較は実測情報が得られた場合に再評価する。
## 現行計画: 実行速度とリスク評価

**目的** 開発・テスト・製品実行の速度改善候補をリスクで分類し、低リスクの計測と既存機能の活用を進める。実装契約と検証品質を維持する。

**完了条件** 推奨・判断保留・見送りを分離し、保留には評価条件を記録する。推奨する低リスクの計測・手順を検証し、Windows Release 全 CTest、SDK consumer、両 gate と資料検査を完了する。

| 段階 | 成果物 | 依存 | 検証 | 状態 |
| --- | --- | --- | --- | --- |
| 1. 分類 | 推奨、評価待ち、見送りの一覧と判断条件 | なし | 既存契約と採択済み判断の確認 | 完了 |
| 2. 計測 | build・link・cache・test の時間と変動の取得 | 1 | 合成入力と Windows Release 計測 | 完了 |
| 3. 手順 | 関連 test、SDK、gate、benchmark、Codex の作業手順 | 1、2 | 既存 launcher と選択結果の確認 | 完了 |
| 4. 最終検証 | 計測結果、資料同期、採否と最終レビュー | 2、3 | 全 CTest、SDK consumer、両 gate、資料検査 | 完了 |

### 推奨事項

TU・link の時間、ccache の hit/miss 差分、test 時間履歴と最長ケース、build/test の壁時計時間を測る。対象 module の一括 build、編集時の関連 test、失敗 filter、SDK の段階検証、変更に応じた gate、benchmark 群選択を既存 launcher で行う。Compact、検証記録照合、対象節・差分の取得を活用する。生成物が内容不変なら timestamp を維持できる箇所を確認する。

### 判断保留事項

| 候補 | リスク | 判断に必要な評価 |
| --- | --- | --- |
| runtime shard、並列数、resource lock | 競合・重複・欠落 | 全ケース一致、負荷別時間と失敗率 |
| sleep、timeout、fake clock・transport、subprocess、fixture | 順序・隔離・実通信の検出低下 | 正常・取消・障害・実環境の回帰 |
| TU 分割・統合、header、explicit instantiation | 再 build・型・link の変化 | fresh と差分の時間、SDK・link |
| PCH、unity、Ninja、incremental link、開発構成、LTO、最適化 level | build・診断・実行契約への影響 | 同条件の時間、メモリ、成果物、全回帰 |
| cache 容量・path、bootstrap、並列数自動調整 | 誤 hit・依存欠落・メモリ圧迫 | 構成変更、欠落、失効、負荷比較 |
| test data、parameterization、replay 選択 | 境界・filter・比較対象の欠落 | ケースと出力の一致 |
| JSON・MIME・固定表・URL・header・logging | 型、例外、出力の変化 | 同一入力と失敗順序の比較 |
| 大容量コピー、Base64、MessagePack、multipart、stream、allocator | 寿命・byte・取消の変化 | 境界、全分割、peak RAM、例外 |
| HTTP 接続再利用、LRU、CPU 並列化 | 認証・退避・順序・競合 | backend 別障害、hit 率、並列回帰 |

### 見送り事項

timeout 一律短縮、無制限並列、全 TU の unity/PCH 強制、実通信 test の全面 mock 化、記録による全 test 自動省略、無条件再試行、全処理並列化、根拠のない大規模再編は見送る。保留候補は評価完了後に個別判断する。

### 完了結果

- `measure-validation-speed.ps1` で launcher の壁時計時間、ccache の差分、任意の直列 build の compile/link 出力区間を測定できる。出力区間は scheduling と出力の遅延を含む概算で、並列時の TU 時間には使わない。
- `report-test-timings.ps1` に snapshot 保存・比較を追加した。増減した case と時間差を表示する。部分実行の snapshot は全体比較に使わない。
- 関連 module の一括実行、失敗 filter、SDK の段階検証、gate と benchmark の選択、Compact、記録照合、差分・対象節の調査は既存手順を維持する。生成物は既存の CMake `configure_file` が内容不変時の更新を避けるため、生成処理の変更は不要だった。
- Windows Release の無変更 build は2回で 3.62 秒と 3.14 秒。単一 TU の timestamp を一時更新した直列 build は 7.42 秒で、cache direct hit 1件、compile 出力区間 0.32 秒、link 3区間は 0.89〜1.29 秒だった。source 内容は変更していない。
- 関連2 module の launcher は 15.21 秒と 12.38 秒だった。全 CTest の最長 module は 24.61 秒、最長 case は 1.121 秒だった。前回 snapshot と case の追加・欠落は0件。実行時間の変動を含み、速度向上率は確定していない。
- Windows Release 全 CTest 17/17、SDK install consumer、両 gate、計測 script の自己検査が成功した。既定の並列数・最適化・通信・timeout は変更していない。非 Windows と実 backend は未検証である。

**現行段階と次の作業** 全4段階完了。判断保留事項は個別評価後に採否を決める。

## 現行計画: 実行ファイルの棚卸しと配布サイズ

**目的** 実行ファイル削減の低リスク推奨事項を実施し、配布物・開発生成物の数と容量を追跡する。

**完了条件** 配布一覧、古い生成物の検出、target・section・依存 DLL・サイズ履歴の計測を整備する。既存の除外設定、strip、選択 build、SDK 隔離検証を確認する。Windows Release 全 CTest、SDK consumer、配布 smoke、両 gate と資料検査を完了する。

| 段階 | 成果物 | 依存 | 検証 | 状態 |
| --- | --- | --- | --- | --- |
| 1. 棚卸し | CMake target と実ファイルを照合し、旧生成物を識別 | なし | 未 build target と旧生成物の区別 | 完了 |
| 2. 配布一覧 | application・SDK の一覧を明示し、既存 staging と照合 | 1 | 依存 DLL の再帰確認と隔離 smoke | 完了 |
| 3. サイズ | target・section・DLL の集計と任意の履歴保存・比較 | 1、2 | Windows PE と履歴比較の自己検査 | 完了 |
| 4. 手順と検証 | strip、選択 build、SDK consumer を確認し資料同期 | 2、3 | Windows Release 全 CTest、両 gate、資料検査 | 完了 |

### 推奨事項

配布物の明示的な一覧、`EXCLUDE_FROM_ALL` の維持、古い exe の検出、配布サイズ集計、PE section 計測、DLL 依存の棚卸し、Release strip の維持を行う。test の必要時 build、benchmark・replay の選択実行、配布 staging の allowlist、SDK consumer の隔離、target 別サイズ履歴を維持・整備する。

### 評価後の判断

| 対象 | 判断 | 根拠と影響 |
| --- | --- | --- |
| test exe の統合 | 見送り | 15件の選択 build と CTest の独立性を維持する。統合すると変更範囲ごとの link と失敗の切り分けが広がる。削減容量は未測定。 |
| static core の DLL 化、CLI と SDK の実装共有 | 見送り | 内部 C++ symbol の公開、起動時依存、配布構成と ABI の管理が増える。現行の C ABI と独立起動を維持する。共有 core の試作は未実施。 |
| section GC | 見送り | function/data section と `--gc-sections` で配布総量が9,728 bytes増え、SDK consumer は成功した。 |
| LTO | 見送り | `-flto` の CLI・SDK link が GCC 16.2.0 の `lto1` 内部エラーで失敗した。 |
| `-Os` | 見送り | CLI・SDK link で `std::string` の未定義参照が発生した。 |
| `-O2`、`-O3` | `-O1` を維持 | `-O2` は配布総量が1,565,184 bytes増えた。合成 benchmark の改善と悪化が混在した。`-O3` は未測定で、サイズ削減の根拠がないため採用しない。 |
| Boost の static/dynamic 切替 | static を維持 | shared は CLI・SDK 単体を縮小したが、依存 DLL 込みで912,550 bytes増えた。SDK consumer と隔離 smoke は成功した。 |
| GCC runtime の静的化 | 見送り | 配布総量が35,453 bytes増え、CLI・SDK の重複容量も増加した。SDK consumer と smoke は成功した。 |
| backend 別 build | 見送り | runtime dispatch が全 backend を参照するため、単純な link 除外では成立しない。構成別の公開機能・test・配布契約が増える。 |
| 公開 API・backend の削除、全 test の省略 | 見送り | 公開機能と回帰検出を維持する。 |
| UPX の既定化、無条件の依存 DLL・生成物削除 | 見送り | 起動・配布検査と必要な依存の可用性を損なう可能性がある。未登録物は棚卸しで確認する。 |

隔離 build の条件と配布容量は [`build-profile/README.md`](../build-profile/README.md) に記録した。既定の CMake 設定と公開動作は変更していない。

### 完了結果

Windows x64/MSYS2/GCC Release の登録済み実行物は19件だった。test 15件と tool 2件は既定 build から除外され、未登録の `hermit_test_discovery_probe.exe` を1件検出した。未登録ファイルは削除していない。Release strip は有効だった。

CLI と SDK は合計16,137,216 bytes、toolchain DLL を含む配布対象は19,019,776 bytesだった。PE 5件に未解決の静的 import はなかった。test の合計は167,648,747 bytesだった。計測履歴の target 比較19件と配布サイズ比較を確認した。容量の追加削減は行っていない。

Release build、全 CTest 17件、SDK package consumer、選択 test、replay build、両整合 gate、隔離配布 smoke、計測自己検査が成功した。サイズと検証範囲の詳細は [`TESTING.md`](TESTING.md) と [`build-profile/README.md`](../build-profile/README.md) を参照する。

保留事項の隔離評価と採否を上表で確定した。現行設定で Release build、全 CTest 17件、SDK consumer、配布 smoke、両 gate と資料検査を再実行し、すべて成功した。失敗した LTO と `-Os` の build は評価結果として記録し、既定設定へ反映していない。

## 現行計画: プロジェクト全体の改善

**目的** CI、SDK、テスト、検証手順、実装の保守性を改善し、既存の公開契約を維持する。

**完了条件** 推奨事項を下表の依存順に実施または根拠付きで採否判断する。Windows Release の全 CTest、SDK consumer、配布 smoke、整合 gate、資料検査を完了する。評価候補は通常 build の既定を変更せず扱う。

| 段階 | 成果物 | 依存 | 検証 | 状態 |
| --- | --- | --- | --- | --- |
| 1. CI・配布・SDK | Windows gate、配布検査、SDK 文書と ABI 検査 | なし | CI 相当の local gate | 完了 |
| 2. テスト構成 | 巨大 TU 分割、差分 build 計測、fixture 整理 | 1 | test 名・結果・再 build 範囲比較 | 完了 |
| 3. 契約と境界 | streaming・入力境界、runtime dispatch、backend 横断検査 | 2 | 決定的な正常・失敗回帰 | 完了 |
| 4. 保守手順 | CLI 登録責務、検証計画、配布履歴、資料参照、診断集約 | 1、3 | script 自己検査と資料検査 | 完了 |
| 5. 評価と完了 | 並列・待機・PCH・通信・メモリ等の採否と結果 | 2〜4 | Windows Release 全検証 | 完了 |

### 推奨事項

Windows runtime dispatch gate、配布 smoke・依存 DLL・サイズ検査、SDK 文書生成物検査を CI に加える。巨大 test TU を操作別に分割し差分 build と再コンパイル数を比較する。
変更別の検証計画、CLI 登録の責務分離、runtime dispatch の実行回帰、SSE・WebSocket・MessagePack の分割境界、JSON・multipart・URL の入力境界、ABI と export、loopback fixture を確認する。
配布サイズ履歴、backend の timeout・認証・取消・出力の横断契約、資料参照の整合、build・test・配布診断の集約を整備する。

### 評価候補と見送り

並列化と loopback 待機は競合・timeout、PCH・unity は差分 build、HTTP 再利用は認証・障害・寿命、大容量処理は byte と peak RAM、test parameterization は名前と診断を評価する。live backend と trusted WSS は利用環境を得た場合に検証する。
全 TU 統合、全 test 省略、timeout 一律短縮、既定の LTO・最適化 flag 変更、公開 ABI・backend 削除、OS trust store 変更、非 Windows 環境の再開指示なしの実測は見送る。

### 評価後の判断

| 候補 | 判断と根拠 |
| --- | --- |
| test 並列数 | 1・4・8で全 CTest が成功した。単回の warm 時間は40.72・29.26・30.99秒で、既定の並列数を維持する。負荷別の失敗率は未確定。 |
| loopback 待機 | 期限付き accept の重複を共通化した。1〜5 ms の待機は既存の停止・timeout 契約を維持し、非同期化は見送る。 |
| PCH・unity | 分割で差分 compile を局所化した。過去の評価で個別利益が確認できず、全 TU の強制は診断と再 build の範囲を広げるため見送る。今回の比較 build は未実施。 |
| HTTP 接続再利用 | WinHTTP は要求経路で session と connection を作る。共有時の認証・timeout・障害分離への影響を考慮し、実 workload の根拠がないため新たな pool は導入しない。 |
| 大容量処理 | media benchmark を3回実行し process peak は約42 MB。byte 契約を維持し、追加の所有権変更は見送る。実 backend の peak は未測定。 |
| test parameterization | backend 横断検査に case ごとの trace を追加した。既存 case の改名や一括変換は失敗追跡を変えるため見送る。 |
| live backend | 認識対象の server process は0件。live 互換性は未検証で、ISS-030 の保留を維持する。 |
| trusted WSS | repository の証明書 fixture は確認できなかった。UDEC-033 と ISS-042 の条件を維持し、trust store は変更しない。 |

### 実施結果

Windows CI に runtime gate、SDK 文書・export・ABI layout、配布 smoke とサイズ artifact、資料リンク検査を追加した。CI の hosted runner は未実行で、同等の local 検査を実施する。検証計画に配布・SDK・診断の選択を追加し、結果の集約と保存済み配布 report の比較を整備した。

vLLM test を5 TU、CLI runtime test を3 TU に分割し、分割前後の366件と459件の case 名が一致した。共通 CLI network option を分離し、loopback accept を共通化した。SSE・WebSocket の分割、MessagePack の切断、JSON・URL 境界、backend の timeout・失敗、実 runtime dispatch の回帰を追加した。

差分 build と benchmark の条件・時間は [`build-profile/README.md`](../build-profile/README.md) に記録した。

Windows Release build と全 CTest 17/17 が成功し、GTest 1,541 case を確認した。SDK consumer、export・layout、配布 smoke、依存 DLL、CLI inventory・runtime dispatch、SDK 文書、Markdown 38件、検証 script の自己検査が成功した。配布 report の保存と比較も成功した。Windows hosted CI 自体は未実行である。既定の公開動作と並列設定は維持した。

## 現行計画: JSON オプションの入力と診断の改善

**目的:** JSON オプションの入力経路、編集、検証、診断を整え、機密保護と backend の公開契約を維持する。

**範囲:** inline・file・stdin、専用 JSON option、Merge Patch・Pointer 編集、inspect、typed option と wire の境界、関連 test と資料を対象とする。raw body の透過送信と公開 ABI は維持する。

**完了条件:** 推奨事項を実装・検証し、互換性に影響する候補は根拠付きで採否を記録する。入力境界と機密保護の回帰、Windows Release 全回帰と関連 gate、資料同期を完了する。

| 段階 | 成果物 | 依存 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 入力と契約の監査 | 入力経路、数値・サイズ・深さ・重複キー、専用 option の適用範囲を照合 | なし | 採択済み判断と実装を照合 | 完了 |
| 2. 検証と編集 | 共通検証、編集の失敗診断と原子性、入力元の追跡を整備 | 1 | 境界・不正入力・機密保護・優先順位の回帰 | 完了 |
| 3. inspect と wire | 入力確認と wire 確認の範囲、値を含まない診断、typed option 適用を検証 | 2 | オフライン・wire・CLI/INI の回帰 | 完了 |
| 4. 性能と互換性 | 重複解析・コピー、巨大入力、backend 固有 schema と公開変更候補を評価 | 2、3 | 効果と寿命を確認し、変更しない候補の根拠を記録 | 完了 |
| 5. 検証と同期 | Windows 全回帰、関連 gate、仕様・開発資料同期 | 2〜4 | 全 CTest、資料・差分検査 | 完了 |

### 推奨事項

入力のサイズ・整数範囲・深さ・重複キーの検証方針を照合し、専用 JSON option と共通入力の差を整理する。解析位置と編集段階を値なしで診断し、失敗時に元入力を保持する。Pointer のエスケープ、配列境界、Merge Patch の削除と置換、編集順序を回帰で確認する。

入力元と編集の由来を区別し、CLI/INI と明示 typed option の優先順位を確認する。inspect の入力検証と wire 検証の範囲を明記し、機密値・任意キーを診断へ流さない。schema/template は観測入力の説明として扱う。

専用 option の型・操作固有制約は既存 adapter に従い、解析の重複と大容量コピーを調査する。実測や寿命の根拠がある局所改善を選び、backend 固有制約の一律適用や raw body の再解釈は見送る。公開契約を変える追加機能は影響を評価して記録する。

### 実施と採否

| 対象 | 判断と根拠 |
| --- | --- |
| 入力検証 | 専用 option を共通の16 MiB・64 bit 整数検証へ統一した。生の NUL は末尾入力の見落としを防ぐため拒否し、エスケープした NUL は許可する。重複キーと深さの既存検証を維持する。 |
| 編集 | 失敗段階と set 番号を診断し、入力値と Pointer は表示しない。編集は一時 document に適用し、成功時だけ反映する。配列境界・キーのエスケープ・削除・順序を回帰で確認する。 |
| 入力元と inspect | file・stdin・inline・編集のみを区別する。通常 inspect は入力確認、wire は対応操作の request 構築を確認する。schema と template は観測入力を使い、backend の完全な schema を保証しない。 |
| typed option と backend | 既存 adapter の予約 field、型、競合、明示値の優先を維持する。未知 field を一律拒否すると拡張を失うため、操作別検証を維持する。 |
| メモリ | inline 入力の全体コピーと set 値の JSON コピーを除いた。専用 option の CLI 検証と adapter 解析は SDK 等の直接利用経路があるため、共有キャッシュの導入は寿命と無効化の複雑さを考慮して見送る。速度・ピークメモリの実測は行っていない。 |
| 互換性 | raw body は任意 bytes の契約を維持する。backend 共通 schema の強制、wire 本文の表示、全操作への wire 拡張は契約差と機密情報の露出を考慮して見送る。 |

Windows x64/MSYS2/GCC Release の全 CTest 17/17、CLI build、option inventory と runtime dispatch gate が成功した。JSON の境界、編集失敗時の入力保持、入力元、機密を含まない診断を追加回帰で確認した。

**現行段階と次の作業** 全5段階完了。追加の backend 固有検証と性能測定は上記の採否に従い、必要な根拠が得られた際に再評価する。

## 現行計画: 比較調査に基づく生成・接続・評価の改善

**目的:** 公開資料から抽出した差異を基に、既存の backend 統合と生成 workflow の手作業を減らす。

**範囲:** CLI の実行前説明、生成結果と成果物、評価手順、非同期追跡、接続条件、使用量と実行上限を対象とする。既存機能で満たせる項目は資料・回帰の整備を優先する。要求本文と公開契約は判断手順に従う。

**完了条件:** 各候補を既存実装と照合し、採用した改善の成果物と検証ゲートを満たす。見送る変更は根拠を記録し、Windows の関連回帰と資料同期を完了する。実 backend を必要とする確認は実施範囲を区別する。

| 段階 | 成果物 | 依存 | 検証ゲート | 状態 |
| --- | --- | --- | --- | --- |
| 1. 現状照合 | inspect、出力、反復、状態取得の対応と不足の整理 | なし | 現行仕様・API 台帳・採択済み判断との照合 | 完了 |
| 2. 入出力の説明 | 実行前説明、生成状態と成果物の任意要約 | 1 | CLI/INI、機密保護、stdout、成功・部分失敗・取消・保存失敗の回帰 | 完了 |
| 3. 評価手順 | 入力 fixture、固定設定、期待条件、比較手順 | 1、2 | 実行失敗と評価不一致の区別、決定的検査と実 backend 評価の分離 | 完了 |
| 4. 生成追跡と前提条件 | 非同期状態・成果物の対応、読み取り専用の条件確認 | 1 | 期限・取消・不明状態・権限失敗、送信済み操作の再実行禁止 | 完了 |
| 5. 使用量と上限 | 取得元を明示した任意の要約、実行上限の採否 | 2〜4 | 未提供値、時間、上限到達、未実行項目の検証 | 完了 |
| 6. 検証と同期 | 採否記録、仕様・資料同期、Windows 回帰 | 2〜5 | 関連 test、必要な全回帰、資料・差分検査 | 完了 |

### 目的と調査範囲

生成 AI の API 操作、CLI、生成工程、評価、接続管理に関する公開資料を比較し、本製品の開発候補を整理する。比較先の名称は本文に記載しない。根拠は末尾の参照先から確認できる。

調査日は 2026-12-21。公開資料で確認できる機能と、本製品への適用案を区別する。実機による性能比較、利用者数、機能の完全な有無は調査していない。未記載の機能が存在しないとは判断しない。

### 差異の総合

| 観点 | 公開資料で確認した傾向 | 本製品で検討する価値 |
| --- | --- | --- |
| API 入力 | 型付き指定、構造化入力、実行前確認を区別する例がある。[A] [B] | 既存の JSON 編集と inspect を活かし、実際に適用される設定の説明を改善する。 |
| 出力 | 構造化応答と逐次応答では、終端や部分結果の扱いが異なる。[C] [D] | 完了・不完全・失敗を区別し、後続処理が安全に判定できるようにする。 |
| 評価 | 入力集合、期待値、複数条件の組合せ、集計と比較を再利用できる例がある。[E] [F] | 既存の反復生成を評価用の記録と結び、手作業の比較を減らす。 |
| 生成工程 | 実行 ID、キュー、履歴を使って生成処理を追跡する例がある。[G] | 既存 backend の状態取得とローカル成果物の対応を分かりやすくする。 |
| 接続管理 | 経路選択、障害分類、待機、予算管理を扱うサービスがある。[H] [I] | CLI の単発実行に必要な制限を明確化する。複数利用者向け管理は別の責務として評価する。 |
| 転送制御 | 転送ごとの期限、再試行の期限、結果メタデータの出力を個別に指定できる例がある。[K] | 既存の timeout と診断の測定範囲を整理する。再試行は操作の副作用を考慮する。 |
| 診断 | 時間・使用量・終了理由を記録し、内容の収集を選択制とする設計例がある。[J] | 現行の機密保護を維持し、内容を含まない実行結果を比較可能にする。 |

本製品には JSON 入力・編集、inspect、backend 固有の操作、生成の反復、成果物保存、式による展開がある。導入前に [現行仕様](SPECIFICATION.md) と [API 対応台帳](BACKEND_WEB_API_COVERAGE.md) を照合し、既存経路で満たせる候補は資料と回帰の改善に限定する。

### 推奨する開発案

以下を本計画の評価・実施候補とする。要求本文や公開 CLI の変更は各段階で既存契約と照合して判断する。優先度は既存機能との距離、利用価値、保守負荷を基準とする。

| 優先度 | 開発案と成果物 | 完了判定 | リスクと対策 |
| --- | --- | --- | --- |
| 高 | 実行前の説明を充実する。対応操作の inspect で、入力元、明示設定の由来、未指定による server 委譲、競合の分類を固定項目で示す。 | 通信なしで CLI/INI 優先順位と typed option の適用を回帰確認する。任意値と秘密情報を出力しない。 | wire 全体の開示につながり得る。固定項目だけを許可し、未確認の backend 制約は未確認と表示する。 |
| 高 | 生成結果の状態と成果物の対応を整理する。既存の終了状態・保存処理を調査し、必要なら任意のローカル要約へ反復番号、完了状態、出力先の識別、時間を記録する。 | 成功、部分失敗、取消、保存失敗を loopback と一時ディレクトリで確認する。stdout の生成データを維持する。 | パスや内容の漏えい、既存出力への混入を避ける。要約は明示指定し、上書き方針を決める。 |
| 高 | 再現可能な評価手順を作る。まず既存 CLI を使う資料と小さな fixture で入力集合、固定設定、期待する JSON 型・文字列条件、比較表を定義する。 | 同一 fixture で設定差を比較でき、実行失敗と評価不一致を区別できる。追加費用を伴う実行は明示する。 | 生成の非決定性がある。seed の対応条件を記録し、品質評価と決定的検査を分離する。 |
| 中 | 非同期生成の追跡を整理する。既存の状態取得・履歴操作から、ID と成果物の対応、待機期限、取消結果を確認する例を作り、不足時だけ薄い連携を検討する。 | 待機成功、期限切れ、失敗、取消、ID 不正を検証する。送信済み生成を暗黙に再実行しない。 | backend ごとに状態と取消の意味が異なる。共通化は同じ意味の状態に限る。 |
| 中 | 使用量と遅延の要約を整える。取得できる場合に限り、処理時間、初回出力までの時間、使用量、終了理由を任意のローカル結果へ記録する。 | 未提供値をゼロと混同せず、stream・非 stream・取消で整合する。内容や認証情報を記録しない。 | 測定点と server 報告値が異なる。定義・単位・取得元を明記する。 |
| 中 | 接続前の条件確認を補助する。既存のモデル一覧・機能取得と操作の前提条件を対応付け、読み取り専用の確認手順を整える。 | 対応、不明、取得失敗を区別し、必要な権限と追加通信を明示する。確認だけで生成や管理操作を実行しない。 | server 情報は版と起動条件で変わる。推測で拒否せず、実行時検証を維持する。 |
| 低 | 明示的な実行上限を検討する。既存 timeout と反復上限を優先利用し、必要なら件数・同時実行数・総時間の上限を設計する。 | 上限到達時の未実行項目と終了状態を検証する。費用は料金情報がない場合に推定しない。 | 並列化で順序、資源消費、backend 負荷が変わる。逐次を既定とし、送信後の自動再試行は導入しない。 |

### 段階別の実施内容

#### 1. 現状照合

- inspect の各 mode、生成反復、出力先、非同期状態取得、timeout の実装と test を調べる。対象 command、backend、入力、出力、制限、根拠の source を対応表に整理する。
- 各候補を既存機能で充足、資料不足、実装不足、契約判断が必要に分類する。CLI/INI の優先順位、未指定時の server 委譲、既決判断を照合する。
- 成果物は対応表と候補ごとの採否理由とする。すべての候補に次段階または見送り理由が対応したら完了とする。要求本文は変更しない。

#### 2. 入出力の説明と結果

- 実行前説明は既存 inspect の対応範囲から調べる。入力元、明示値の由来、server 委譲、競合分類を安全に表現できる固定項目を設計し、未検証と検証済みを区別する。通信を必要とする確認は段階4へ分ける。
- 生成結果は反復番号、完了・不完全・失敗・取消、成果物との対応を調査する。既存の終了状態で不足する場合だけ明示指定のローカル要約を検討する。保存先の識別方法、上書き・部分保存・書込失敗時の扱いを先に決める。
- stdout の生成データと stderr の診断を維持する。任意値、本文、認証情報、利用者指定 path を既定の診断へ出さない。CLI/INI の優先順位、競合、未指定、部分失敗、取消、保存失敗を loopback と一時ディレクトリで検証する。
- 公開 option の追加が必要な場合は名前・適用 command・既定値・終了状態を設計資料へ反映し、契約判断が必要な変更を切り分ける。

#### 3. 評価手順

- 小さな入力 fixture、設定、期待する JSON 型・必須 field・文字列条件を用意する。入力 ID と設定 ID を対応させ、同じ入力を複数設定で比較する手順を記載する。
- 実行失敗、形式不一致、期待条件不一致、成功を区別する。件数と各結果を集計し、欠測や未実行を成功として数えない。まず外部スクリプトと既存 CLI の組合せで成立するか確認する。
- seed、backend、model、明示設定と取得可能な版情報を比較条件として記録する。生成結果の一致を保証せず、品質の主観評価と決定的な条件検査を分ける。
- fixture の正常・不正・空集合・欠測を決定的に検証する。実 backend の品質評価は明示実行とし、費用と未検証条件を記録する。

#### 4. 生成追跡と前提条件

- 既存の状態取得・履歴・取消操作を backend ごとに照合する。ID の寿命、完了判定、成果物の取得方法、取消の副作用を確認し、待機手順を例示する。
- 待機が必要な場合は期限と照会間隔を既存 timeout と照合する。期限切れで送信済み操作を再送しない。取消は明示操作として扱い、状態不明と取消成功を区別する。
- モデル一覧・機能取得など読み取り専用の確認を整理する。対応、不明、取得失敗を区別し、権限や追加通信を明記する。情報不足だけで生成を拒否しない。
- loopback で状態遷移、期限切れ、失敗、取消、無効 ID、認証失敗を確認する。実 server の版・起動条件に依存する結果は別に記録する。

#### 5. 使用量と実行上限

- 処理時間、初回出力までの時間、終了理由、token 使用量の取得点と単位を定義する。client 測定値と server 報告値を区別し、未提供値は未提供として扱う。
- 任意の要約が段階2の成果物と重複しないよう出力先と項目を整理する。stream・非 stream・取消・途中失敗を検証し、本文や認証情報を含めない。
- 既存の反復数と timeout で制御できる範囲を確認する。件数・同時実行数・総時間の追加上限は利用価値と順序への影響を評価し、必要な場合に限り設計する。
- 上限到達時の実行済み・未実行件数、終了状態、残存処理を検証する。逐次実行を既定とし、料金情報がない場合は費用を推定しない。送信後の自動再試行は導入しない。

#### 6. 検証と同期

- 各候補の採用、既存機能で充足、見送りを根拠とともに記録する。追加した公開動作は仕様・CLI 設計・必要な SDK 資料と回帰へ同期する。
- Windows x64/MSYS2/GCC で変更範囲の test と必要な全回帰を実行する。option 台帳変更時は option inventory gate、runtime dispatch 変更時は dispatch gate を実行する。
- 資料のリンク・表・差分を検査する。実 backend、性能、費用の検証は実施条件と未実施範囲を区別して記録する。全段階の検証ゲートと採否記録を確認して完了とする。

各段階で既存機能との重複と公開契約への影響を確認する。要求本文と公開仕様の変更は既存の判断手順に従う。

### 実施結果と採否

| 対象 | 結果と判断 |
| --- | --- |
| 現状照合 | inspect は入力確認と対応操作の wire 構築、反復は `iteration.cpp`、保存は操作ごとの writer、非同期追跡は履歴・job 操作と期限付き照会を使う。CLI/INI と server 委譲は既決判断を維持した。 |
| 実行前説明 | wire に固定 field の型と編集 option の由来を追加した。値や未知キーは出さない。対応していない操作や未取得の server 設定を検証済みと表示しない。競合は既存の操作別検証で拒否し、異なる backend の例外を一律に分類しない。 |
| 生成結果 | 既存の保存・終了状態と失敗伝播の回帰を維持した。汎用の自動要約ファイルは保存契約と上書きへの影響があるため見送り、比較用の明示的な結果記録と集計を採用した。 |
| 評価 | [比較手順](GENERATION_EVALUATION.md)と合成 fixture、オフライン比較 tool を追加した。成功・不一致・失敗・欠測を区別し、重複と不正入力を拒否する。実生成は自動実行しない。 |
| 生成追跡・条件 | 既存の履歴・job・モデル一覧の読み取り手順を資料化した。履歴照会の GET、期限、権限失敗、不正 ID の回帰を確認した。取消と再送は自動実行しない。server が情報を返さない場合は対応不明とする。 |
| 使用量 | 比較 tool は任意入力の client 時間、server token 数、終了理由を集計する。未提供値は欠測とする。全 backend への自動計測は取得点と応答形式が異なるため見送り、測定値の由来を利用者が指定する。 |
| 上限 | 既存の反復数・request timeout を利用する。比較 tool は入力16 MiB、組合せ100,000件を制限する。総実行時間と並列実行の新しい共通 option は、既存逐次処理と順序への影響を考慮して見送る。 |

Windows x64/MSYS2/GCC の全 CTest 17/17、CLI build、option inventory・runtime dispatch gate、隔離 CLI/loopback smoke が成功した。比較 tool の Node.js test では判定、欠測、測定値、終了状態を検証した。実 backend による品質・費用・性能比較は未実施である。

**現行段階と次の作業** 全6段階完了。実 backend の確認と見送り候補は、利用環境または新しい根拠が得られた際に再評価する。

### 見送りと再評価

| 候補 | 判断 |
| --- | --- |
| 常駐の共用接続管理と利用者別課金 | 配備、認証、永続化、運用責任が増える。複数利用者の要件が確認された場合に再評価する。 |
| 汎用の制御構文と任意コード実行 | 式マクロと既存 CLI の境界を維持する。必要な工程は外部スクリプトとの連携を先に評価する。 |
| 全 backend への自動切替・再送 | 生成済み結果の重複、送信先変更、機密情報の移動が起こり得る。明示的な選択と操作の安全性を確認できる場合だけ再評価する。 |
| 内容の自動収集と外部送信 | 既存の機密保護と無断 telemetry 禁止を維持する。利用者が明示したローカル診断を優先する。 |
| 全機能を統一した schema と画面 | backend 固有の意味と版差を失う可能性がある。共通化の根拠がある項目と既存 CLI の使い勝手を優先する。 |

### 公開資料

参照先は各機能の公開資料を示す。アクセス日はいずれも 2026-12-21。

| 参照 | 確認した内容 |
| --- | --- |
| [A] | 通常入力と構造化入力の区別、競合、実行前確認 |
| [B] | CLI からの構造化出力指定 |
| [C] | 応答の JSON schema 指定と提供環境の制約 |
| [D] | 逐次応答の部分 field と履歴への集約 |
| [E] | 入力集合、組合せ、設定の再利用 |
| [F] | オフライン評価、回帰、比較、集計 |
| [G] | 生成要求、キュー、履歴、イベント |
| [H] | 障害分類、再試行、待機 |
| [I] | 予算と rate limit の適用範囲 |
| [J] | 時間・使用量・内容の記録に関する観測例 |
| [K] | 転送期限、再試行期限、結果メタデータ出力 |

[A]: https://github.com/openai/openai-cli/blob/main/docs/cli-reference.md
[B]: https://developers.openai.com/api/docs/libraries/openai-cli
[C]: https://docs.ollama.com/capabilities/structured-outputs
[D]: https://docs.ollama.com/capabilities/streaming
[E]: https://www.promptfoo.dev/docs/configuration/guide/
[F]: https://docs.langchain.com/langsmith/evaluation-types
[G]: https://docs.comfy.org/development/comfyui-server/comms_routes
[H]: https://docs.litellm.ai/docs/router/learn/reliability
[I]: https://docs.litellm.ai/docs/proxy/fail_closed_budgets
[J]: https://opentelemetry.io/blog/2026/genai-observability/
[K]: https://curl.se/docs/manpage.html


## 競合との差異を縮小する追加計画

### 目的と完了条件

Hermit の CLI、backend 固有契約、ローカル実行、機密保護を維持し、生成評価と操作確認の手作業を減らす。比較先の機能を網羅的に複製することは目的としない。既存機能で満たす項目と責務上見送る項目も明記する。

完了条件は、以下の採用項目の実装、対象回帰、必要な資料同期、Windows 検証、採否と残差の記録が揃うこと。実 backend の品質・費用・速度は明示的な実測がある場合だけ評価する。

### 維持する契約

- CLI/INI の優先順位、未指定 field の server 委譲、既存の終了状態と stdout/stderr の分離を維持する。
- 生成の自動再送、送信先の自動変更、内容の外部送信を導入しない。新しい保存・通信は明示指定を要する。
- backend 固有の意味を保ち、取得できない情報を推測しない。診断に本文、認証情報、利用者指定 path を含めない。
- 既定の逐次処理と式マクロを維持する。公開要求と採択済み判断は変更しない。

### 段階と検証

| 段階 | 成果物と依存 | 完了条件 |
| --- | --- | --- |
| 1. 対応確認 | 現行 inspect、生成・保存、評価 tool、backend 応答の取得点を照合する。対象操作と不足を整理する。 | 各候補に採用・既存機能・見送りの理由があり、後続の対象と契約が定まる。 |
| 2. 評価連携 | 段階1を基に、既存 CLI の結果を評価用 JSONL に変換する明示実行のローカル連携を検討・実装する。入力と設定 ID、終了状態、欠測を保持する。 | 合成結果と失敗・取消・保存失敗を検証し、再送なしで既存比較 tool と接続できる。生成を行う場合は通信・費用を明示する。 |
| 3. 計測 | 段階2に、対応 backend で取得できる時間・token 数・終了理由を由来と単位付きで接続する。非対応値は省略する。 | stream、非 stream、途中失敗で測定点と欠測を回帰確認し、既存出力へ混入しない。 |
| 4. 操作確認 | 段階1で不足が確認できた inspect 操作に固定項目の説明を追加する。既存の操作別検証を再利用する。 | CLI/INI 優先順位、未指定、競合、秘密情報の非表示を通信なしで確認する。 |
| 5. 生成追跡 | 既存の job・履歴操作を使う明示的な追跡手順を改善する。追加連携は不足が実証された範囲に限る。 | 完了、期限切れ、失敗、取消、権限失敗を区別し、期限切れでも生成を再送しない。 |
| 6. 検証と同期 | 前段の実装・資料・回帰を照合し、残差を再評価する。 | 対象 test、必要な Windows gate、資料のリンク・表・差分検査を完了し、未実測条件と採否を記録する。 |

### 見送りと再評価

共用 gateway、利用者別課金、自動経路切替、汎用転送機能、任意コード実行、無断 telemetry は現行の責務と安全性を損なうため対象外とする。全 backend 共通の強制 schema と並列化も、利用要件と互換性の根拠が得られるまで見送る。

### 工程別作業手順

#### 1. 対応確認

1. `tools/evaluate_results.cjs` と `tools/test_evaluate_results.cjs` の入力・終了状態を確認する。
2. `Hermit/runtime_main.cpp` の inspect 分岐、`Hermit/cu_generation.cpp` の履歴照会、各 backend の使用量取得を照合する。
3. `docs/USER_DECISIONS.md` の優先順位、出力分離、秘密保護の判断を適用する。新しい共通 schema が必要な箇所と既存操作で足りる箇所を記録する。

#### 2. 評価連携

1. `tools/collect_evaluation.cjs` に明示指定した実行ファイルと引数配列の逐次実行を実装する。入力 ID と設定 ID の重複を開始前に拒否する。
2. stdout の text/JSON を JSONL に変換し、失敗は error とする。stderr と引数は結果に記録せず、既存ファイルを上書きしない。
3. 合成 subprocess を使う `tools/test_collect_evaluation.cjs` で成功、異常終了、不正 JSON、重複、出力先衝突を検証する。生成の再試行は行わない。
4. `docs/GENERATION_EVALUATION.md` に manifest 形式、実行例、通信・費用・保存内容の注意を追加する。

#### 3. 計測

1. 収集 tool でプロセス開始から終了までと最初の stdout 到着までを ms で記録する。出力がない場合は初回時間を省略する。
2. server 使用量・終了理由は応答形式を確認できる場合だけ取り出す。未取得値を推定せず、既存評価 tool の形式に合わせる。
3. 合成応答で値あり・欠測・失敗を検証する。Hermit の通常 stdout/stderr と backend request は変更しない。

#### 4. 操作確認

1. `Hermit/runtime_main.cpp` の wire inspect 対応範囲と固定 field を確認する。
2. 追加が必要な操作を特定し、安全な固定項目だけを追加する。未知キー、任意値、秘密情報は出力しない。
3. CLI/INI 優先順位、未指定、競合を `scripts/test-cli-isolation.ps1` と対象 unit test で確認する。公開動作変更時は仕様・設計資料を同期する。

#### 5. 生成追跡

1. `Hermit/cu_generation.cpp` の期限、照会失敗、完了判定を確認する。
2. `docs/GENERATION_EVALUATION.md` に履歴・job の状態と期限切れ後の操作を記載する。必要な実装不足があれば `test/test_cu.cpp` の loopback 回帰とともに修正する。
3. 取消は明示操作とし、照会失敗や期限切れで生成を再送しない。

#### 6. 検証と同期

1. Node.js の収集・比較 test を実行する。C++ または CLI を変更した場合は hermit-build-test の launcher 手順で対象 test と必要な gate を実行する。
2. `scripts/plan-validation.ps1 -Phase Final` を確認し、実行結果と未実施項目を記録する。
3. 資料のリンク・表・差分を確認し、各工程の採否と残差を本節に記録する。実 backend の品質・費用・速度は実測時だけ判定する。

### 現行段階と次の作業

### 実施結果

| 工程 | 結果 |
| --- | --- |
| 1 | 既存の比較 tool、wire inspect、履歴待機を照合した。CLI 契約と機密保護を維持し、収集は外部 tool に配置した。 |
| 2 | `tools/collect_evaluation.cjs` を追加した。明示指定の逐次実行、新規 JSONL、失敗と欠測の区別、再送なしを実装した。合成子プロセスで成功、異常終了、終了中断、出力先衝突を検査した。 |
| 3 | 同 tool で client 時間と初回 stdout 時間を測定する。明示した Chat/Responses の JSON・SSE から取得可能な token 数と Chat 終了理由を抽出する。全 backend の自動計測は取得点が異なるため見送った。 |
| 4 | `Hermit/runtime_main.cpp` の JSON wire inspect に固定 field の型を追加した。CLI 隔離 smoke で型と未知キー・値の非表示を確認した。 |
| 5 | `docs/GENERATION_EVALUATION.md` に job・履歴の照会、明示取消、期限切れ後の再照会を記載した。既存の `test/test_cu.cpp` で GET のみの期限・権限・不正 ID 処理を確認した。 |
| 6 | Windows x64/MSYS2/GCC の全 CTest 17/17、CLI build、option inventory、runtime dispatch、隔離 CLI smoke が成功した。Node.js の収集・比較 test と Markdown 検査を実施した。実 backend の品質・費用・速度は未測定。 |

**現行段階と次の作業** 採用範囲の全6工程を完了した。共通 gateway、自動切替、全 backend の自動計測は前述の理由で見送った。実環境の結果が得られた場合に残差を再評価する。

## 差異最小化の再評価と完了判定の是正

### 前回の判定の問題

前節の全6工程は実施項目の完了を示す。競合との差異を最小化した証拠としては不足していた。前回の goal 完了判定をこの範囲に訂正し、残差の評価を再開する。

| 原因 | 確認できる根拠 | 是正 |
| --- | --- | --- |
| 目的を作業一覧の完了へ置き換えた | 前節の完了条件は実装・回帰・資料同期で、比較先の利用手順をどこまで代替できるかを要求していない。 | 利用シナリオごとに改善前後の操作と残差を比較する。 |
| 機能名の一致を成果とみなした | 収集 tool は引数配列を手動で用意する。比較 tool の期待条件は型・必須キー・部分文字列に限られる。 | 入力集合と設定からの実行準備、複合条件などの不足を個別に評価する。 |
| 回帰の成功を比較結果に拡張した | CTest と CLI smoke は既存動作を検証する。競合と同じ入力による操作・品質・費用の比較は未実施。 | 合成シナリオの再現結果と実 backend の未測定事項を区別する。 |
| 見送りの根拠が広すぎた | 共用 gateway の責務増加は、ローカルの読み取り専用追跡や設定再利用を見送る理由にならない。 | 候補ごとに影響、代替案、採否、再評価条件を記録する。 |

### 再評価の対象

公開資料の参照 [A]〜[K] と再評価開始時の実装を照合する。比較先の名称は本文に記載しない。比較結果は操作範囲を限定し、未調査の機能を不存在と扱わない。

| 利用シナリオ | 現行の差 | 次の作業と判定根拠 |
| --- | --- | --- |
| 入力と設定を変えて生成比較 [E] [F] | manifest に各引数を列挙する必要がある。複合期待条件と設定の再利用が弱い。 | `tools/collect_evaluation.cjs` と `tools/evaluate_results.cjs` で入力・設定の組合せと複合条件を評価する。既存形式を保持し、重複・欠測・不正入力を test する。 |
| 応答形式と適用設定の確認 [A] [B] [C] [D] | wire inspect は対応操作と固定 field に限られる。 | 操作ごとに不足と機密開示リスクを照合し、安全な固定項目を追加できる場合だけ実施する。CLI/INI と非表示を検証する。 |
| 非同期処理の追跡 [G] | job・履歴の照会はある。期限付きの読み取り専用追跡は利用手順に依存する。 | 既存の期限付き照会を調べ、必要なら ID 指定の読み取り専用追跡を追加する。完了・失敗・期限切れ・権限失敗を loopback で確認する。取消と再送は自動化しない。 |
| 使用量と遅延の比較 [J] | stdout 時間と一部応答の token 数を取得する。変換済み応答や他 backend の測定範囲は限られる。 | backend の既存 usage 取得点を照合し、取得元を区別できる項目を追加する。stream・非 stream・欠測を検証する。 |
| 障害と転送 [H] [I] [K] | request timeout と明示的な backend 選択がある。共用予算・自動切替・汎用転送は対象外。 | 二重生成や送信先変更を避ける契約を維持する。ローカルで安全に提供できる障害説明・期限の不足を確認し、共用運用の代替は外部 gateway とする。 |

### 工程と完了判定

1. 各行の現行手順、改善後の期待手順、対象ファイル、リスクを確定する。
2. 評価連携、計測、追跡、inspect の順に採否を判断し、採用した変更を実装して対応する回帰を追加する。採用しない場合は具体的な影響と代替手段を記録する。
3. 合成入力と loopback で改善前後の手順を確認する。実 backend が必要な品質・費用・速度の比較は未測定と明示し、利用可能な環境で再評価する。
4. 各シナリオの残差を再評価し、利点を維持して実行可能な改善が残る場合は工程2へ戻る。資料・回帰・Windows gate を同期する。
5. 全行の根拠と残差を確認してから goal を完了する。試験成功だけ、または見送りの記録だけでは最小化を証明しない。

### 再評価の進捗

| シナリオ | 改善と検証 | 残差 |
| --- | --- | --- |
| 生成比較 | 複合条件、JSON Pointer、内包 JSON、基準設定との比較、任意の人手採点を追加した。収集 manifest で入力と設定を再利用する。実 CLI の loopback を評価まで通した。 | 実モデルの品質比較は未測定。外部評価を使う場合は費用と内容送信を明示する。 |
| 使用量 | native の JSON・NDJSON の完了時 token 数と時間、対応する Chat/Responses の token 内訳を取得する。合成応答と欠測を検査した。 | 変換済み stdout からは server 値を復元できない。各 backend の取得点は追加照合が必要。 |
| 非同期追跡 | `tools/track_comfy_history.cjs` が同じ ID の履歴を期限付きで照会する。合成時計で期限切れを、実 CLI の loopback で完了・権限失敗と GET のみの送信を検査する。 | 取得失敗は権限失敗を含む unavailable とする。 |
| 操作確認 | wire inspect を対応 backend の tokenize encode/decode と models 管理へ拡張した。既存 builder を使い、CLI smoke で型と非表示を確認した。 | その他は専用 builder と副作用を照合して判断する。任意 field の値は公開しない。 |
| 障害と転送 | 収集結果と比較 report に固定の失敗分類を追加した。CLI 終了状態、起動失敗、出力制限を検査する。 | 共用運用は外部 gateway を利用する。送信済み生成の自動再送は重複の危険があるため行わない。 |

### 公開資料ごとの再照合

参照先は用途の異なる製品を含む。比較できる操作だけを対象とする。参照 [I] は予算制限を直接説明する資料へ変更した。実サービスの性能や全機能の同等性はこの照合から判定できない。

| 参照 | 確認した利用と Hermit の対応 | 判断と残差 |
| --- | --- | --- |
| [A] | 出力形式と stderr 形式の選択。Hermit は生成 stdout と診断 stderr を分離し、対応操作で JSON を返す。 | 全出力の一律変換はバイナリ出力を壊し得る。追加した `tools/select_json.cjs` で JSON/JSONL の Pointer 値を選ぶ。欠測・不正入力の回帰を確認した。 |
| [B] | 構造化応答を shell で抽出し JSONL にする。Hermit は明示収集と Pointer・JSON 内包文字列の評価に対応する。 | 収集結果はローカルに保存する。実 CLI loopback と合成応答で確認する。 |
| [C] | 応答 schema の指定。対応 backend の JSON 入力で指定できる。 | 対応可否は backend と model に依存する。強制共通化は上流の差を失うため見送る。 |
| [D] | 逐次応答の部分 field と履歴の蓄積。既存 backend の stream 処理を利用する。 | 履歴再構築は応答形式ごとに確認する。任意の stream を一律に合成しない。 |
| [E] | 入力と設定を組み合わせた評価。収集 manifest の cases・variants を再利用できる。 | 実行順と引数を明示し、重複・不正を test する。外部の意味評価は含めない。 |
| [F] | 基準との回帰比較。baseline と同じ入力の改善・退行・判定不能を集計する。 | 決定的な条件評価を対象とする。主観評価と運用中の継続監視は別途必要。 |
| [G] | ID を使った履歴・キュー照会。対応する履歴を期限付きで読み取る。 | CLI loopback で GET と権限失敗を確認する。取消は明示操作を維持する。 |
| [H] | 障害別の再試行・切替。収集は終了分類を示し、送信を繰り返さない。 | 自動切替は送信先変更と重複生成を招く。必要なら利用者が選んだ外部 gateway を使う。 |
| [I] | key・利用者単位の予算と rate limit。Hermit は単発 CLI として接続先を指定する。 | 共用制限には永続状態と認証が必要。管理を外部 gateway に委ねる。 |
| [J] | 時間、token、終了理由の観測。取得可能な応答をローカルで集計する。 | 自動外部送信は行わない。client 時間と server 値を区別し、欠測を保持する。 |
| [K] | 転送期限と再試行期限。Hermit は request timeout と履歴追跡期限を持つ。 | 汎用転送と自動再試行は対象外。転送専用 tool を利用し、生成の再送は明示判断とする。 |

### 残差の実行確認と判断

インストール済みの比較 CLI と Hermit を同じ loopback server に接続した。`tools/test_cli_comparison.cjs` でモデル一覧の名前と HTTP 応答を確認し、要求が読み取り専用であることを検査した。比較 CLI の表示は表、Hermit は JSON、転送 tool は応答本文である。表示形式の差は残る。実モデルの品質・速度・費用は測定していない。

| 残差 | 判断と代替 |
| --- | --- |
| 任意操作の wire inspect | embeddings、tokenize、backend-api と対応する models 管理に既存 builder を再利用した。管理 builder は送信せず固定 field 型のみを返す。その他の操作の共通化は入力検証と副作用の境界を複雑にするため、既存 JSON 確認を使い、具体例があれば追加を評価する。 |
| 出力形式 | バイナリと逐次応答の既存契約を維持する。構造化 JSON の抽出は明示的なローカル tool を使う。任意の応答を自動変換するとストリーム境界とバイト列を失う。 |
| 品質と計測 | 人手採点と対応応答の使用量を比較できる。実モデルの優劣は未測定。自動採点には追加の通信・費用や評価者の偏りがあるため、明示的に採点結果を入力する。 |
| 共用制御 | 予算・rate limit・経路切替は永続状態、認証、送信先の管理を要する。外部 gateway を明示指定する。ローカルの生成要求を自動再送しない。 |
| 転送と監視 | 任意プロトコル転送は専用 tool、継続監視は利用者が選ぶ外部基盤を利用する。常駐処理や内容の外部送信を既定に加えない。 |

Windows の CLI build、CTest 17/17、option inventory、runtime dispatch、隔離 smoke が成功した。Node.js 25/25 は収集・評価、履歴追跡、比較 CLI の実行を含む。Markdown と差分を検査した。

### 完了監査

| 判定対象 | 根拠と制約 |
| --- | --- |
| 利点と既決方針 | 通常 CLI の出力分離、未指定値の委譲、逐次実行、機密保護を維持した。隔離 smoke と全 CTest、両 gate を実施した。 |
| 利用シナリオの差 | [A]〜[K] の公開手順を上表で照合した。比較 CLI と HTTP 転送 tool の実行はモデル一覧の loopback に限定する。評価連携は実 CLI から比較 report まで検査した。 |
| 採用と見送り | 評価、計測、履歴、inspect、障害分類の改善を回帰確認した。共用運用、任意転送、継続監視は責務と外部送信への影響を上表で評価した。 |
| 再発防止 | 前回の誤判定原因と是正を本節に記録し、`AGENTS.md` に残差再評価と根拠の確認を追加した。 |

**現行段階** 比較対象の公開手順に対する実装と残差評価を完了した。実モデルの品質・費用・速度は未測定であり、同等性は主張しない。利用環境や新しい具体例が得られた場合に再評価する。

## 更新ルール

- 要求本文・受け入れ条件を変更せず、計画の成果・段階・根拠・進捗を本書で更新します。
- issue の状態と一つの直近アクションは `ISSUES.md`、API operation の次の棚卸しと個別対応は coverage 台帳で更新します。
- macro/parser の判断・詳細は各専門資料、技術上の観測は `DEVELOPMENT_KNOWLEDGE.md`、現行実装仕様は `SPECIFICATION.md` に記録します。
- 資料を更新した後は、他資料の要約が正本と矛盾していないこと、同じ履歴や作業キューを複製していないことを確認します。
