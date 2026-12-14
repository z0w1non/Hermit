# 課題台帳

現行実装で確認されている課題を優先度順・依存順に管理します。本書は個別課題の影響、根拠、状態、完了条件、最新検証、一件の直近アクションの正本です。要求横断の順序は [DEVELOPMENT_PLAN.md](DEVELOPMENT_PLAN.md)、API 操作ごとの調査・対応状況は [BACKEND_WEB_API_COVERAGE.md](BACKEND_WEB_API_COVERAGE.md)、仕様確定のユーザー確認事項は [USER_DECISIONS.md](USER_DECISIONS.md) を参照します。課題の詳細な進捗・解決履歴は [ISSUE_HISTORY.md](ISSUE_HISTORY.md) に残します。

## 課題表の運用

未解決・完了課題の一覧表は ID・優先度・状態・短い要約だけを示し、各課題の詳細は直下の固定 ID 見出しに分けて記録します。各課題には固定 ID `ISS-NNN` を割り当て、参照用として維持します。優先度順に並べ替えても ID は変更せず、欠番を再利用しません。新しい課題には最大番号の次を割り当てます。未収集と判明した情報は「未収集」とします。`状態` は規定の状態値だけを置き、進捗は `状態メモ` に記録します。`次アクション` は直近の一手だけを示し、要求横断の工程や API 個別の作業一覧は複製しません。`直近検証` はその課題に関する最新の確認事実であり、全体の最新テスト数を示す欄ではありません。優先度の高い順、同じ優先度内では依存する前提境界から解決順に並べます。依存性注入ができず単体 test を実装できない課題は、通常の test 不足より優先して「高」とします。履歴は状態・根拠・実装・検証・次 action に影響する節目だけを記録し、各小変更を時系列で重ねません。更新時はまず課題詳細の現在状態・検証結果・次 action を改訂し、状態遷移や後続判断に残す価値がある場合だけ履歴を追記します。API contract は coverage 台帳、再利用可能な技術観測は知見台帳に記録します。

## 未解決課題

作業中または着手予定の課題だけを記載します。状態値は [DOCUMENTATION_CONVENTIONS.md](DOCUMENTATION_CONVENTIONS.md) の定義を使い、状態と進捗説明はそれぞれ `状態` と `状態メモ` に分けます。優先度順・依存順に並べます。

| ID | 優先度 | 状態 | 課題の要約 |
| --- | --- | --- | --- |
| [ISS-030](#iss-030) | 高 | 進行中 | REQ-005 の operation 回帰対応は完了。3 operation は指示により保留中。live availability・互換性は未確認。 |
| [ISS-040](#iss-040) | 高 | 保留 | 非 Windows 環境の build/runtime 実測は、環境準備の見込みがないため無期限保留。 |
| [ISS-048](#iss-048) | 中 | 未着手 | 例外表示・終了状態・ログ機微情報・初期化 fallback の残存リスクを監査し、回帰で固定する。 |
| [ISS-042](#iss-042) | 中 | 保留 | Windows WSS の信頼済み証明書 handshake と一部 protocol 境界、POSIX runtime は未検証。 |

### ISS-030

- **課題・影響:** REQ-005 対象9 backendの現行 API operation と回帰 test の対応付けは完了している。ユーザー指示で保留中の3 operation と、上流版・起動条件・モデル・拡張に依存する live availability/互換性は未確認である。
- **状態メモ:** 9 backend の現行 operation は台帳化され、539件は実装・loopback 回帰 contract に対応し、3件（VLLM-003/094/095）は指示により保留中。loopback evidence は実 server/version/model での互換性を証明しない。次段階は全 operation の live test ではなく、主要タスクを代表する経路に絞った実環境確認と、意味が共通する backend 動作の横断回帰である。
- **対応方針・完了条件:** 対象9 backend の現行 operation を公式根拠・実装・専用回帰 test に対応付け、未対応・未確認の操作と版・起動条件・model・extension による可変範囲を説明できる状態にする。backend ごとに主要タスクを代表する live smoke 経路を選び、server/version、起動条件、model、route、実行結果を秘匿情報なしで記録する。実 server が使えない場合は未検証のまま明記し、通常の CI を外部 server に依存させない。意味が共通するタスクの request mapping、timeout、認証、streaming、出力、失敗時動作を backend 横断回帰で確認し、異なる意味を無理に共通化しない。保留中の vLLM Responses API 3 operation は、再開指示後に実装・検証する。
- **根拠・依存:** 9 backend の route/operation と loopback 回帰対応を [BACKEND_WEB_API_COVERAGE.md](BACKEND_WEB_API_COVERAGE.md) に記録。公式 route registry と feature availability は版・起動 flag・model・extension で可変。REQ-005、Windows x64/MSYS2/GCC、対象 server/model が利用できる場合の実環境。
- **次アクション:** 主要タスク（text/image/audio など）から backend ごとの代表 smoke 経路を選定し、必要な server/version/model/起動条件と記録形式を定める。実環境が使える経路から opt-in smoke を行い、結果を既存 coverage 台帳に反映する。Responses API 3 operation は再開指示まで保留する。
- **直近検証:** 2026-12-13: `check-cli-option-inventory` passed; 542 active API operations (539 non-held, 3 held), 340 source options, 266 direct Config bindings, 680 recognized GTest references, and 882 planned units reconcile. The gate does not verify live server availability.
- **更新日:** 2026-12-14

### ISS-040

- **課題・影響:** Linux/macOS 向けの compiler/build/runtime 実測と対応判断。Windows x64 では build/test が通る一方、非 Windows 環境を用意する見込みがないため、ユーザー指示により POSIX 作業を無期限保留とする。
- **状態メモ:** Windows x64/MSYS2/GCC の app build、全13 test module、162-mode dispatch gate、CLI 起動を確認済み。POSIX source/bootstrap/CI 定義は保持する。非 Windows toolchain の導入・CI 実測・runtime 検証は、明示的な再開指示があるまで行わない。
- **対応方針・完了条件:** Windows x64 build/test 経路と source integration は維持する。POSIX matrix を実測するには Linux/macOS environment が必要。再開後に process/HTTPS/WebSocket adapter、runtime linkage、TLS backend、license notice を検証し、未検証 platform を対応済みとしない。
- **根拠・依存:** ユーザー指示（2026-12-11）：非 Windows 環境の用意の見込みがないため無期限保留。現行の Windows 検証結果は記録済み。
- **次アクション:** POSIX 環境準備と検証を無期限保留し、Windows x64 の実装・資料整備を継続する。POSIX は明示的な再開指示後に着手する。
- **直近検証:** 2026-12-12: Windows x64/MSYS2/GCC full CTest passed 13/13 modules (29.31 s). POSIX build/runtime verification remains unperformed and indefinitely on hold.
- **更新日:** 2026-12-12

### ISS-048

- **課題・影響:** 例外・logging の基本設計と回帰は導入済みだが、stderr に表示する例外 description の情報安全性、全 logging call site の機微情報非記録、未分類例外と終了状態の境界、logger 初期化前後の fallback と stdout/stderr 分離を横断して固定する回帰が不足している。
- **状態メモ:** ユーザーが改善計画を承認。作業は未着手。現在の実装では例外 description を制御文字除去・長さ制限後に stderr へ表示し、例外本文自体は log sink に送らない。既存の回帰は CLI/runtime exit status、file logging fallback、user variable の値非記録を確認するが、HTTP payload と例外 description の sentinel を使う end-to-end redaction coverage はない。
- **対応方針・完了条件:** 例外表示に渡る値の由来を監査し、利用者に見せる診断と機微情報を分類する。標準・Boost・Hermit exception の終了状態分類を明確にし、0/1/2/70 の境界を回帰で固定する。logger の全 call site を監査し、prompt、生成結果、request/response body、credential、利用者指定値・path の非記録を request/response fixture と sentinel で検証する。logger 未初期化、file sink 失敗、console 有効時の fallback と重複有無を確認し、生成データ stdout と診断 stderr の分離を検証する。製品仕様・開発資料・AGENTS・test 対応表を結果へ同期し、未確認の動作を完了扱いしない。
- **根拠・依存:** ユーザー承認済み改善計画（2026-12-14）。既存方針 UDEC-036、実装 `Hermit/runtime_main.cpp` / `Hermit/errors.hpp` / `Hermit/log.cpp`、関連 logging call site と `hermit_test_core_cli` / `hermit_test_core_runtime`。依存する外部 environment はない。
- **次アクション:** `PublicErrorMessage` に届く全 Description の生成元と直接例外表示の情報を監査し、安全に表示できる内容・一般化すべき内容を分類して代表回帰ケースを定める。
- **直近検証:** 2026-12-14: 既存の影響9 module（core、core_cli、core_runtime、llm、llm_backend、cu、stable_diffusion_webui、tcp、parser）は Windows x64/MSYS2/GCC launcher 経由で各々成功。既存回帰は file fallback、変数値 redaction、runtime status を含む。payload/exception description に対する包括監査は未実施。
- **更新日:** 2026-12-14

### ISS-042

- **課題・影響:** Windows WinHTTP の `wss://` 接続は実装済みで、未信頼証明書の拒否を確認した。信頼済み証明書チェーンで接続成功する fixture がなく、既定 trust path は未検証。POSIX は実行環境が無期限保留のため未実測。
- **状態メモ:** Windows は WinHTTP を使い、`secure_transport` を `WINHTTP_FLAG_SECURE` に反映する。POSIX は libcurl 7.86 以降の WebSocket API を使う。Windows の smoke test は SAN が一致する自己署名証明書を HTTP Upgrade 前に拒否した。信頼済み証明書での handshake 成功、POSIX 実行時検証、fragment/control frame、timeout は未確認。Microsoft の WinHTTP option には証明書取得と証明書エラー無視はあるが、request 単位の trust anchor 設定はない。証明書エラーを無視すると既定の検証経路を試せない ([option flags](https://learn.microsoft.com/en-us/windows/win32/winhttp/option-flags)、[SSL in WinHTTP](https://learn.microsoft.com/en-us/windows/win32/winhttp/ssl-in-winhttp))。
- **対応方針・完了条件:** Windows は WinHTTP、POSIX は libcurl 7.86 以降を使い、OS の証明書 trust store と TLS backend による検証を維持する。追加 TLS library は導入しない。全対応 OS で `ws://` / `wss://` に接続でき、無効・未信頼証明書を拒否する。HTTP/WS の message、認証、timeout、および session lifecycle の契約を回帰検証する。
- **根拠・依存:** [WinHTTP secure WebSocket upgrade](https://learn.microsoft.com/en-us/windows/win32/api/winhttp/nf-winhttpwebsocketcompleteupgrade)、[libcurl WebSocket/WSS API](https://curl.se/docs/websocket.html)、[libcurl 7.86.0 minimum](https://curl.se/libcurl/c/CURLOPT_CONNECT_ONLY.html)。WinHTTP は Windows system component、POSIX は libcurl 7.86 以降と OS ごとの証明書設定に依存する。
- **次アクション:** UDEC-033 に従いテスト用証明書ストアは変更しない。OS trust path で検証できる証明書 fixture が得られた場合に Windows の handshake 成功を確認する。POSIX runtime は ISS-040 の再開後に検証する。
- **直近検証:** 2026-12-07: HTTPS transport の注入テスト4件が成功。WinHTTP は SAN が一致する自己署名 WSS 証明書を HTTP Upgrade 前に拒否（error 12175）。Windows CTest は11/11 suites すべて成功。信頼済みチェーンでの handshake 成功と POSIX runtime は未検証。詳細は [UDEC-033](USER_DECISIONS.md) と [ISSUE_HISTORY.md](ISSUE_HISTORY.md) を参照。
- **更新日:** 2026-12-12

## 完了済み課題

| ID | 優先度 | 状態 | 課題の要約 |
| --- | --- | --- | --- |
| [ISS-047](#iss-047) | 高 | 解決済み | ComfyUI file path traversal 防止。 |
| [ISS-046](#iss-046) | 高 | 解決済み | HTTP redirect による header・credential 転送防止。 |
| [ISS-044](#iss-044) | 低 | 解決済み | 廃止済み macro statement parser の残存実装を削除。 |
| [ISS-045](#iss-045) | 低 | 解決済み | loopback / WebSocket test の不定停止を解消。 |
| [ISS-038](#iss-038) | 高 | 解決済み | CLI option の意味・backend scope・consumer を監査。 |
| [ISS-027](#iss-027) | 低 | 解決済み | GCC/Makefile build 性能の基準値を計測。 |
| [ISS-025](#iss-025) | 低 | 解決済み | generation suffix の二重出力を修正。 |
| [ISS-026](#iss-026) | 低 | 解決済み | production source の aggregate header 依存を削減。 |
| [ISS-041](#iss-041) | 高 | 解決済み | test module の選択実行を導入。 |

### ISS-047

- **課題・影響:** ComfyUI server response の subfolder と filename をローカル保存 path に使う際、path traversal や macro delimiter により設定出力 directory 外へ書き込む危険がある。
- **状態メモ:** 現行 scope は ComfyUI の server-generated file のみ。保存前に subfolder の macro delimiter、rooted path、traversal を拒否し、filename は basename 化・sanitization する。旧 LLM fenced-code extraction は機能削除済みで、過去の検証記録だけを [ISSUE_HISTORY.md](ISSUE_HISTORY.md) に保持する。
- **対応方針・完了条件:** ComfyUI の server path を macro として評価せず、traversal/rooted path を拒否する。無効 subfolder が request 前に拒否され、filename が安全な basename として保存されることを回帰検証する。
- **根拠・依存:** `cu_output.cpp` は subfolder の delimiter と正規化後 path component を検証し、filename を basename 化・sanitization した後に `BinaryStorage` へ渡す。
- **次アクション:** なし
- **直近検証:** 2026-12-11: `test/test_cu.cpp` の `generated_file_subfolder_traversal_is_rejected_before_request` が traversal、rooted path、`{{escape}}` を request 前に拒否することを確認。ComfyUI と当時の LLM extraction の選択ケースは CTest 2/2 passed。LLM extraction 側は後に削除され、現行課題には含めない。
- **更新日:** 2026-12-13

### ISS-046

- **課題・影響:** HTTPS / WebSocket transport が HTTP redirect を自動追跡すると、追加 request header や認証情報が別 origin に転送され、秘密情報漏えいと意図しない接続先への request につながる。
- **状態メモ:** WinHTTP は既定で redirect を追跡する。WinHTTP request 単位で追跡を無効化し、libcurl HTTP/WebSocket にも `CURLOPT_FOLLOWLOCATION=0` を設定。adapter 共通仕様に明記した。
- **対応方針・完了条件:** redirect を自動追跡せず、redirect 先へ request/header/credential を送らない。redirect status 自体の扱いは呼び出し側の HTTP status 契約に従う。回帰 test で別 origin への WebSocket 第2接続が起きないことを確認する。
- **根拠・依存:** Microsoft は WinHTTP redirect policy の既定動作と disable option を公開し、redirect 時の user-defined header に注意を促す。libcurl も custom headers が redirect request に送信され得ると記載。
- **次アクション:** なし
- **直近検証:** 2026-12-11: Windows loopback regression confirmed WebSocket redirect is not followed and authorization is not forwarded; `hermit_test_public_api` passed CTest 1/1 (0.60 s). HTTPS redirect integration and POSIX runtime remain unverified.
- **更新日:** 2026-12-11

### ISS-044

- **課題・影響:** 廃止済み macro statement parser に `if`／`else`／`while` 制御構文の AST・evaluator・実験経路が残存し、後から再有効化できる状態だった。
- **状態メモ:** ユーザー明示指示に基づき制御構文と statement parser 実験実装を削除。式 placeholder と式内 `?:` は維持。
- **対応方針・完了条件:** control-flow macro の構文・AST・評価・内部 parser API・専用実験テストを除去し、資料を現行実装へ同期する。制御語は通常識別子として使え、control statement の入力は parse error になる。
- **根拠・依存:** `parser_types.hpp`、`parser_assignment_document_rules.hpp`、`parser_internal.hpp`、`parser_grammar_impl.hpp`、`parser_visitors.cpp` と parser tests。ユーザーの 2026-12-10 指示。
- **次アクション:** なし。今後 macro の製品方針は `MACRO_STRATEGY.md` に従う。
- **直近検証:** 2026-12-10: `hermit_test_core` の parser suite を Windows project launcher で再ビルド・実行し CTest 1/1 passed (0.03 s)。廃止済み statement parser の test-only Boost attribute adapter も除去済み。前回の全629 tests は 628 passed、WebSocket handshake を使う1件が失敗しており、全 suite の成功は未確認。
- **更新日:** 2026-12-10

### ISS-045

- **課題・影響:** `hermit_test_core_runtime` の全体実行で loopback / WebSocket 通信が不定に停止・失敗し、一括検証の信頼性を損なう。
- **状態メモ:** 共通 loopback HTTP fixture の同期 read/write に期限がなく停止を最長化し、複数の WinHTTP WebSocket fixture は Beast の close 応答直後に server socket を破棄して close handshake と競合していた。
- **対応方針・完了条件:** loopback HTTP fixture の read/write に5 s deadlineを設定。WinHTTP WebSocket close fixture は masked close frame に raw TCP で応答し、client operation 完了後に server socket を破棄する。共通 helper を使い該当 fixture を統一する。
- **根拠・依存:** `test/core/loopback_http_server.hpp`、`test/core/websocket_test_support.hpp` と runtime loopback regressions。
- **次アクション:** なし
- **直近検証:** 2026-12-12: 影響を受けた3 WebSocket casesを各25回実行して成功。`hermit_test_core_runtime` の356 casesを3反復で全件成功。続く Windows x64/MSYS2/GCC `build.ps1 test` は全13/13 module passed (27.66 s)。HTTP loopback helper に5 s deadline を追加した状態でも通過。
- **更新日:** 2026-12-12

### ISS-038

- **課題・影響:** CLI option の意味共有と backend namespace が統一されていない。共通 task/API の入力が `--llm-*`、`--text-generation-webui-*`、`--koboldcpp-*` 等へ分散し、適用外 option も一括 schema で受理されるため、誤設定・重複・backend 統合の障害となる。
- **状態メモ:** 現行公開 option 340件の意味・owner・command/backend applicability 監査を完了し、台帳・source・SPECIFICATION の option 名と 266 direct Config binding を照合。scoped CLI/INI schema、consumer map、test evidence を記録した。backend live compatibility と version/feature availability は REQ-005 / ISS-030 で追跡する。
- **対応方針・完了条件:** 340 option 全件について名前、default、scope、binding/notifier/consumer、CLI/INI 受理境界、回帰根拠を台帳化し、旧45件の `--llm-*` を廃止。common/provider operation と適用外拒否を実装し、README・help・tutorial・SPECIFICATION を各資料の役割に沿って同期する。option 名・binding・認識対象 test 参照を gate で照合する。
- **根拠・依存:** 旧45件の `--llm-*` option name は廃止済み。HTTP/task/provider の意味へ改名し、tokenization と provider group を分離。command/backend schema で CLI と INI を再解析する。REQ-006、Boost.Program_options、backend adapter/config mapping、INI parser。
- **次アクション:** なし。公開 option の追加・変更時は所管資料、回帰 test、inventory gate を同じ変更で更新する。
- **直近検証:** 2026-12-13: `check-cli-option-inventory` passed: all 340 source options match CLI_OPTION_INVENTORY and SPECIFICATION; 266 direct Config bindings and 680 recognized GTest references matched; 542 active API operations (539 non-held, 3 held) reconciled to 882 planned units. Full Windows x64/MSYS2/GCC CTest passed 13/13 modules (29.31 s). The option ledger records all 340 options and their default, scope, binding/consumer, CLI/INI behavior, and regression evidence.
- **更新日:** 2026-12-13

### ISS-027

- **課題・影響:** GCC/Makefile の clean・incremental build 時間を継続計測する。 開発中に繰り返すビルドで待ち時間が長くなる。
- **状態メモ:** 専用 Release tree と既存 build tree の測定が揃い、所定の clean/no-op/single-TU/incremental build 条件を記録した。計測条件・比較上の注意は build-profile に集約。
- **対応方針・完了条件:** Makefile は検出論理 thread 数の整数半分−1（最低1）を CMake build 並列数の上限とし、`BUILD_JOBS` 明示値も同じ上限へ clamp する。同じ build tree の incremental compile を再利用する。test runner を共通 object にし、test entrypoint の重複 compile を減らす。translation unit を独立して保つ。 同一 OSS toolchain で clean build、no-op build、単一 translation unit 変更後の build を計測し、再現可能な条件と所要時間を記録する。
- **根拠・依存:** 旧約300 sの測定は Visual Studio/MSBuild 時代で、現行 OSS Makefile の速度を示さない。 CMake, GNU Make, GCC/Clang, build tree の filesystem/cache。
- **次アクション:** なし。性能変化を測る必要が生じた場合は build-profile に追記する。
- **直近検証:** 2026-12-11: clean Release build (161.86 s), same-tree single-TU rebuild (10.56 s), existing-tree incremental build (38.43 s), and no-op build (3.50 s) succeeded; launcher/bootstrap time is included. `hermit_test_core` CTest 1/1 passed. Conditions and comparison limits are recorded in [build-profile/README.md](../build-profile/README.md).
- **更新日:** 2026-12-11

### ISS-025

- **課題・影響:** 通常の `text-generation-webui` / `koboldcpp` 出力では generation suffix が二度付加される。 出力末尾に意図しない重複文字列が入る。
- **状態メモ:** —
- **対応方針・完了条件:** `Completions()` がsuffixを付けるため、ファイル出力側の重複追加を削除する。 `text-generation-webui` / `koboldcpp` の保存・標準出力でsuffixが一度だけ付く回帰検証。
- **根拠・依存:** `Hermit/llm.cpp`: `completions_impl()` が generation suffix を付加し、出力ラッパーは同値を再付加しない。保存・標準出力の回帰テストを `test/test_llm.cpp` に追加。 LLM Completions と出力処理
- **次アクション:** 完了。
- **直近検証:** VS18 Release x64 solution Build 成功（警告0・エラー0、36.35 s）。sandbox 外 PTY で追加した suffix test 成功、全335/335 tests（29 suites）成功、test.exe exit 0（3.406 s）。`git diff --check` 成功。
- **更新日:** 2026-11-30

### ISS-026

- **課題・影響:** `Hermit.hpp` は互換性・テスト用の集約入口として残っている。 新規実装が集約ヘッダーへ依存すると差分ビルド範囲が拡大する。
- **状態メモ:** 互換集約入口は維持、内部依存なし
- **対応方針・完了条件:** 新規 `.cpp` は責務別ヘッダーを直接参照する。集約入口の利用箇所を定期的に走査し、互換性・テスト用途以外の依存を削減する。 新規実装に不要な集約ヘッダー依存がなく、分割の利点が維持される。
- **根拠・依存:** `rg` で Hermit/ と test/ の include を走査し、集約 entrypoint の内部利用は検出されなかった。`Hermit/Hermit.hpp` のみが互換性のため `legacy.hpp` を include する。 未収集
- **次アクション:** なし
- **直近検証:** 2026-11-30: `rg` で Hermit/ と test/ の `Hermit.hpp` / `legacy.hpp` 依存を確認し、内部実装・テストからの include はない（`Hermit/Hermit.hpp` の互換 entrypoint が `legacy.hpp` を include するのみ）。責務を分けた LLM 4 API units、ComfyUI WebSocket/generation/output/upload units、CLI option schema unit を追加。VS18 Release x64 solution Build 成功（exit code 0、MSB8028 共有中間ディレクトリ警告3件）。全339/339 tests（29 suites）成功、test.exe exit code 0。
- **更新日:** 2026-11-30

### ISS-041

- **課題・影響:** test suite を Makefile に統合し、影響 module だけを実行できるようにする。単一 test executable では局所変更後も無関係な suite を再実行することになる。
- **状態メモ:** test source ごとの CTest target、`test-affected`、filter を導入。2026-12-10 に20 TU を共通 utility/process/context、CLI/INI、runtime/API dispatch の3 moduleへ分離し、選択実行範囲を狭めた。CTest は13 module target となり、core の3責務群を `test-affected` で個別選択できる。
- **対応方針・完了条件:** なし。新しい変更は影響範囲に応じて選択実行し、構成・共通基盤の広い変更では `build.ps1 test` を使う。変更時は影響 module のみを `test-affected` で選択でき、full suite は launcher の `test` target で実行できる。
- **根拠・依存:** `test/test_core.cpp`、`test/core/cli*.cpp` / `config.cpp`、`test/core/*_api.cpp` / `text_media.cpp` / `runtime.cpp` を責務別 CTest target に配置。CMake 3.20、GTest、GNU Make、affected source→test module の判断。
- **次アクション:** なし。
- **直近検証:** 2026-12-11: Windows project launcher `build.ps1 test` built all targets and CTest passed 13/13 modules.
- **更新日:** 2026-12-11

## アーカイブ済み課題

以下は過去に解決した課題の ID と最終状態の索引です。詳細な経緯・根拠・検証は [ISSUE_HISTORY.md](ISSUE_HISTORY.md) を参照してください。これらは現行の作業キューではありません。

| ID | 最終状態 | 完了・移行の要約 | 詳細履歴 |
| --- | --- | --- | --- |
| ISS-028 | 解決済み | MSVC shared PDB の test build 競合は、MSVC を対応 toolchain から除外したため現行 workflow の対象外。 | [履歴](ISSUE_HISTORY.md) |
| ISS-031 | 解決済み | CLI help と利用資料の誤記、および Stable Diffusion seed resize option の重複を修正。後続の option 意味監査は ISS-038 で管理。 | [履歴](ISSUE_HISTORY.md) |
| ISS-032 | 解決済み | loopback test の process 残留と再 link 阻害を解消し、終了確認・process 回収を整備。 | [履歴](ISSUE_HISTORY.md) |
| ISS-033 | 解決済み | CLI を command/backend selector へ移行。後続の option 命名・scope 監査は ISS-038 で管理。 | [履歴](ISSUE_HISTORY.md) |
| ISS-034 | 解決済み | HTTP response body 上限を128 MiBに設定し、上限超過を拒否。 | [履歴](ISSUE_HISTORY.md) |
| ISS-035 | 解決済み | 任意の子 process を実行する `exec(...)` macro と関連経路を削除。 | [履歴](ISSUE_HISTORY.md) |
| ISS-037 | 解決済み | loopback test を許可された実行環境で完了し、検証先を loopback に限定。 | [履歴](ISSUE_HISTORY.md) |
| ISS-039 | 解決済み | Visual Studio の重複 vcpkg import 警告を解消。その後 MSVC/vcpkg build path は現行構成から削除。 | [履歴](ISSUE_HISTORY.md) |
| ISS-043 | 解決済み | MSYS2 起動時の Windows object namespace access denial を特定し、必要権限を初回 launcher invocation に含める手順を確立。 | [履歴](ISSUE_HISTORY.md) |

## 追跡を統合した課題

下記は作業が解決したことを意味せず、重複する課題管理を統合した項目です。機能上の残作業は統合先で追跡します。

統合前の経緯は [ISSUE_HISTORY.md](ISSUE_HISTORY.md) に移しました。現在の作業は統合先の課題で追跡します。


| ID | 状態 | 状態メモ | 統合先 | 継続作業の正本 |
| --- | --- | --- | --- | --- |
| ISS-036 | 統合済み | 機能上の未解決事項は ISS-030 へ統合して追跡する。 | [`ISS-030`](ISSUES.md) | [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) の LLM backend operation 行と `ISS-030`。 |
