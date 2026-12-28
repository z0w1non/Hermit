# Build and runtime profiling

## 翻訳単位の GCC 測定

`scripts/measure-translation-units.ps1` は既存 CMake の core flags を使い、ccache を経由せず隔離出力へコンパイルします。2026-12-24 の Windows x64/GCC Release 単回測定は次の結果でした。

| 翻訳単位 | 秒 | 子プロセスを含む単一プロセス最大 working set |
| --- | ---: | ---: |
| lru.cpp | 2.44 | 378,257,408 bytes |
| log.cpp | 6.37 | 1,072,705,536 bytes |
| parser.cpp | 11.56 | 1,583,529,984 bytes |

50 ms 間隔のプロセスツリー観測による値です。同時稼働プロセスの合計メモリや変更前後の比較を示しません。cache、並列 build、他の翻訳単位への一般化には追加測定が必要です。

## JSON escape と検証時間（2026-12-22）

Windows x64/MSYS2/GCC Release で 64 KiB 入力の escape benchmark を各3回実行した。出力長を事前計算して確保する変更により、制御文字のみの各回中央値は変更前 80.2～84.5 ms、変更後 51.1～55.7 ms となった。引用符のみは変更前 51.5～55.0 ms、変更後 45.6～52.6 ms。通常文字のみは変更前 10.4～11.1 ms、変更後 13.1～13.6 ms で、事前走査を通らない経路にも測定変動がある。実アプリ全体の高速化率は未測定。出力 checksum は一致した。

変更後 benchmark のプロセス peak working set は約 10.3 MB。全 benchmark の peak であり escape 単独の値ではない。配布サイズは変更前後で `hermit.exe` が 9,063,936 から 9,060,864 bytes、SDK DLL が 7,460,352 から 7,457,280 bytes。toolchain DLL を含む変更後配布は 19,400,704 bytes、未解決 import は0件だった。ビルド済み tree の `build` 2回は 6.05 s と 3.34 s。初回は再 compile を含み、2回目は変更なしのため同条件の高速化率は算出しない。

media benchmark 3回では大きな OpenPI base64 direct が 107.6～115.1 ms、reference が 265.5～284.3 ms、parse view が 5.5～7.0 ms、copy が 10.2～12.3 ms。プロセス peak は約 41 MB。既存実装同士の比較であり、今回の escape 変更による効果ではない。stream の実 server 転送速度は未測定。

検証選択の比較では full test が 17/17、30.26 s、入力 3392 文字に対し要約77文字だった。4 module の affected は 70.55 s、1784/85文字、単一 backend module は 3.85 s、1015/84文字だった。対象が異なり、affected は差分 build を含むため full より速いとは限らない。Codex 消費量は取得できていない。

## プロジェクト全体改善の検証

Windows x64/MSYS2/GCC Release の project launcher を使用した。
vLLM test の分割前後で366 case 名、CLI runtime test で459 case 名が一致した。
新規境界 test は分割後に追加した。

| 差分実行 | 時間 | compile / link |
| --- | ---: | --- |
| vLLM 元 TU | 6.51 s | 1 / 1 |
| vLLM 5 TU 初回 | 31.11 s | 5 / 1 |
| CLI runtime 元 TU | 27.59 s | 1 / 1 |
| CLI runtime 3 TU 初回 | 50.78 s | 3 / 1 |
| CLI runtime 分割後の単一 TU | 27.52 s | 1 / 1 |

時間は launcher と対象 test 実行を含む。cache と実行対象が異なるため、
分割による高速化率は確定できない。変更時に compile する TU の範囲は局所化した。

| CTest 並列数 | warm wall time | 結果 |
| ---: | ---: | --- |
| 1 | 40.72 s | 17/17 成功 |
| 4 | 29.26 s | 17/17 成功 |
| 8 | 30.99 s | 17/17 成功 |

各条件は単回で、直前の比較では GTest 1,540 case が一致した。
並列数の既定値を維持する。負荷別の失敗率はこの測定で確定できない。
media benchmark の3回の peak working set は41,504,768、42,037,248、
42,016,768 bytes だった。合成 workload の process 全体を含む。
採否と未検証範囲は [開発計画の履歴](../docs/DEVELOPMENT_PLAN_HISTORY.md#過去計画-プロジェクト全体の改善) を参照する。

## Windows Release の build・test 時間

既存 build tree の無変更 build は 2 回で 3.62 秒と 3.14 秒だった。
単一 TU の timestamp を一時更新し、`measure-validation-speed.ps1 -SerialSteps -CacheStats`
で測定した直列 build は 7.42 秒、ccache direct hit は 1 件だった。
compile の出力区間は 0.32 秒、link の 3 区間は 0.89〜1.29 秒だった。
区間は出力と scheduling の時間を含む概算で、並列実行時の TU 時間を表さない。
source 内容と既定設定は変更していない。

関連 2 module の launcher は 15.21 秒と 12.38 秒だった。
全 CTest の最長 module は `hermit_test_core_runtime` の 24.61 秒、
最長 case は 1.121 秒だった。前回の全体 snapshot との比較で
case の追加・欠落はなかった。単回の時間差から高速化率は判断できない。

## Release 実行性能とサイズ（2026-12-19）

Windows x64/MSYS2 GCC、Release `-O1 -DNDEBUG -pipe`。再現には `.\build.ps1 benchmark` を使用します。JSON escape の旧ループと現行実装を同一 process で比較します。64 KiB × 256回を1組とし、warmup 2組の後に10組の中央値と範囲を表示します。

| 入力 | 旧中央値 | 現行中央値 | 判断 |
| --- | ---: | ---: | --- |
| escape 不要の ASCII | 34.71 ms | 17.20 ms | 約50%短縮 |
| 全文字が引用符 | 64.35 ms | 53.52 ms | この測定では約17%短縮。変動が大きい |

未変更の Release の exe は14,810,463 bytes、DLL は12,733,946 bytes。MinGW Release link の `-s` を適用後は exe 8,555,008 bytes、DLL 7,354,880 bytes。既定で有効とし、デバッグ用には CMake の `HERMIT_STRIP_RELEASE=OFF` を指定できます。公開 DLL alias のロードを回帰で確認します。試験用コピーの `--help` 起動中央値は24.18 ms と23.47 ms で、範囲が重なるため速度改善の根拠にはしません。

section では `.text` と `.rdata` が大きく、strip は symbol table を削減しました。LTO、`-O3`、`-Os` は今回比較測定していないため既定の `-O1` を維持します。通信待ちを含む全体性能と実 backend の効果は未測定です。

## Windows Release 配布容量の棚卸し

Windows x64/MSYS2/GCC Release の既存 `build-network` を使用。
`scripts/report-executable-footprint.ps1 -RequireDistribution -SaveSnapshot`
で PE import と section を確認した。Release strip は ON。

| 対象 | 容量 |
| --- | ---: |
| CLI | 8,677,376 bytes |
| SDK DLL | 7,459,840 bytes |
| CLI・SDK 合計 | 16,137,216 bytes |
| toolchain DLL を含む配布対象 | 19,019,776 bytes |
| 登録済み test 15件 | 167,648,747 bytes |

PE 5件の静的 import に未解決はなかった。Windows system DLL、ライセンス、
archive と installer の容量は含まない。未登録 exe を1件検出し、削除はしていない。
履歴比較では登録済み19 target と配布容量の差分を確認した。
今回の変更による binary 容量削減は測定・主張していない。
再計測の条件と制約は [TESTING.md](../docs/TESTING.md#windows-executable-footprint) を参照する。

## Release 配布サイズの隔離評価

Windows x64/MSYS2 GCC 16.2.0、strip 有効、基準 `-O1 -DNDEBUG -pipe`。
各 variant は `build-footprint-*` の独立 tree で project launcher から build した。
配布総量は CLI、SDK、再帰的な toolchain DLL の実ファイルサイズを含む。
Windows system DLL、archive、notice は含まない。

| 設定 | CLI・SDK bytes | 配布 bytes | 検証 |
| --- | ---: | ---: | --- |
| 基準 | 16,137,216 | 19,019,776 | 全 CTest・smoke 成功 |
| section GC | 16,146,944 | 19,029,504 | SDK consumer 成功 |
| Boost shared | 14,813,696 | 19,932,326 | SDK consumer・smoke 成功 |
| GCC runtime static | 18,981,888 | 19,055,229 | SDK consumer・smoke 成功 |
| `-O2` | 17,702,400 | 20,584,960 | SDK consumer 成功 |
| `-Os` | 計測不可 | 計測不可 | `std::string` の未定義参照で link 失敗 |
| `-flto` | 計測不可 | 計測不可 | `lto1` の partition 内部エラーで link 失敗 |

GC は `CXXFLAGS=-ffunction-sections -fdata-sections`、
`LDFLAGS=-Wl,--gc-sections` を初回 configure に指定した。
LTO は compile と link に `-flto`、GCC runtime static は link に
`-static-libgcc -static-libstdc++` を指定した。Boost shared は
隔離 toolchain file で `Boost_USE_STATIC_LIBS=OFF` を指定した。
最適化 level は `CMAKE_RELEASE_FLAGS` で切り替えた。

基準と `-O2` の合成 benchmark を各1回実行した。JSON escape の
現行実装は plain が9.34 msから7.44 ms、escaped が54.70 msから33.13 msに
変化した。large request move は3.74 msから4.16 msだった。
各値は benchmark 内の中央値で、単一の実行比較から実運用の速度差は判断できない。
build 時間は ccache の状態が異なるため比較していない。
採否は [開発計画の履歴](../docs/DEVELOPMENT_PLAN_HISTORY.md#評価後の判断) に記録した。

## Current GCC compile profile（2026-12-11）

## Raw artifact の保持

計測中の tree/log は ignored `build-profile-output/` に置きます。計測を完了して結果を本書へ記録した後は、その最新版を構成する artifact だけを残し、それ以前の生成 tree/log を可能な限り削除します。次の計測が完了・記録されるまでは計測中の出力と最後に完了した結果を保持します。再現に必要な条件・結果・解釈は本書に記録し、古い raw artifact を履歴目的で保持しません。

## 計測条件

Windows x64 / MSYS2 GCC 16.2.0 / Release `-O1 -DNDEBUG -pipe -ftime-report`。ccache を無効にした fresh build tree で production 全体を build した後、対象 TU を1つずつ再コンパイルして compiler report を採取した。fresh build は `hermit.exe` まで成功。CLI helper の抽出時に成功戻り値の欠落を修正し、Gradio modern path 分割後に full CTest 13/13 suites passed（30.97 s）。build wall time は計測対象にしておらず、以下は GCC が報告した TU ごとの compiler time である。

## 対象 TU と結果

| 翻訳単位 | 変更前 | 変更後 | 所見 |
| --- | ---: | ---: | --- |
| `command_line.cpp` | 6.28 s | 4.99 s | parser 本体から generation validation/config mapping と tokenizer を分離。parser TU の report は 1.29 s 減った。 |
| `command_line_generation.cpp` | — | 3.07 s | 移動した generation validation/config mapping。該当処理の差分再ビルドをこの TU に限定できる。 |
| `command_line_tokenize.cpp` | — | 0.73 s | Boost.Tokenizer を parser 本体から隔離。 |
| `command_line_options.cpp` | 7.03 s | 6.94 s | 未使用 Boost.Describe と重複 include を除去。変化は 0.09 s で、計測揺らぎの範囲。 |
| `runtime_main.cpp` | 8.53 s | 8.42 s | 162 HTTP mode の dispatcher。image/video handler は専用 TU に分割済み。 |
| `sd_gradio_api.cpp`（分割前の combined TU） | 8.81 s | — | 分割前 baseline。legacy/modern Gradio flow が1関数に混在していた。 |
| `sd_gradio_api.cpp`（legacy） / `sd_gradio_api_call.cpp`（modern） | — | 未計測 | modern `/call`/SSE を専用 TU へ分離。post-split per-TU profile は未採取。 |

### 判断と次の候補

- generation validation を変更したときのコンパイル範囲は `command_line.cpp` から `command_line_generation.cpp` へ狭まる。一方、clean build の累積 compiler time が下がったとは言えない。新 TU の 3.07 s が加わり、差分コンパイル局所性の改善が主効果である。
- `command_line_options.cpp` は依然 6.94 s。共通 Boost.Program_options schema と command/backend group selection の構築が残るため、次は schema 構築を group 生成と共通 option assembly に分ける候補を検討する。既存の backend-specific schema TU も含め、既に分離された責務を重複分割しない。
- `runtime_main.cpp` は 8.42 s で、162 HTTP mode の dispatcher として依然重い。image/video handler は既に専用 TU へ委譲済み。さらに分割するなら dispatch condition と handler registry の対応を `check-runtime-dispatch` gate と一緒に設計する必要がある。
- Gradio modern `/call`/SSE は専用 TU へ分離し、request builder/path/session helpers は private boundary で共有した。分割後の per-TU compile time は未計測。
- TU report は変更前後で source content と実行状態が完全に同一でないため、秒未満の差を効果とみなさない。clean-build の wall-time 改善は別途反復計測が必要。

変更前後の fresh report と serial focused report は上記の計測条件で取得した。旧 raw log は整理済みで、比較結果は本書に保持する。再測定時は project launcher から専用 tree を作成する。

---

# Release x64 リビルド計測（2026-11-23）

> 移行前 toolchain の記録です。以下の Visual Studio/MSVC 測定値は歴史的基準であり、現在の supported build workflow ではありません。新しい CMake/GCC/Clang 計測は別の条件・ログとして記録してください。

Visual Studio 2026 18.12.1、MSVC 14.52.37025、MSBuild 18.12.3 を使用した。`VsDevCmd.bat -arch=x64 -host_arch=x64` で初期化した同一 PTY から、次の条件で計測した。

- 構成: `Release|x64`
- ターゲット: `Rebuild`
- 並列度: `/m:1`（翻訳単位の時間を分離するため）
- コンパイラ計測: `_CL_=/Bt+`
- 結果: 成功、警告 0、エラー 0、経過時間 202.44 s

## 集計

### 計測条件と結果

| 項目 | 値 |
| --- | --- |
| Visual Studio | 2026 18.12.1 |
| MSVC / MSBuild | 14.52.37025 / 18.12.3 |
| 構成・対象 | Release x64、`Hermit.sln` Rebuild |
| 並列度・計測 | `/m:1`、`_CL_=/Bt+` |
| 結果 | 成功、警告 0、エラー 0、202.44 s |

### 時間の内訳

| 区分 | 時間 | 全体比 |
|---|---:|---:|
| `ClCompile` | 157.92 s | 78.0 % |
| `Link` | 41.41 s | 20.5 % |
| その他 | 3.11 s | 1.5 % |

`/Bt+` でファイルに帰属できたコンパイラ時間は 151.41 sで、残りはコンパイラ起動・入出力などのタスク内オーバーヘッドである。上位 3 翻訳単位が帰属可能時間の 38.5 % を占める。

## 旧 MSVC 計測のボトルネック

1. `Hermit_parser.cpp`（28.84 s）
   - ほぼ全てがフロントエンド（28.63 s）。コード生成は 0.22 sにすぎない。
   - 642 行の本体に加え、Boost.Spirit.Qi 文法と大量の visitor/template を持つ 800 行超の `Hermit_parser_grammar_impl.hpp` を直接取り込む。テンプレート解析・実体化が主因と判断できる。
   - 最優先候補は、文法の明示的実体化を `.cpp` に閉じ込め、公開ヘッダーから Spirit の重い定義を隠すこと。次点は parser 実装を責務単位に分割すること。

2. `test/test.cpp`（17.19 s）
   - フロントエンド 13.30 s、バックエンド 3.89 sで、他の翻訳単位と異なりコード生成も重い。
   - 774 行・全テストを単一翻訳単位に集約し、Google Test/Mock、Boost.Program_options、Hermit の多数の公開ヘッダー、`Hermit_lru_impl.hpp` を一度に読み込む。
   - テストを機能別 `.cpp` に分割すると、変更時の差分ビルドを小さくできる。クリーンビルドは並列化で短縮できるが、総 CPU 時間自体は必ずしも減らない。

3. `Hermit_builtin.cpp`（12.20 s）
   - ほぼ全てがフロントエンド（12.16 s）。Boost.Asio/Process/DateTime、parser、LLM、config など異なる責務の重い依存を同時に含む。
   - 組み込み関数群を、プロセス・環境変数・日時・入出力などの責務別実装へ分割すると、直接依存と差分コンパイル範囲を狭められる。

4. リンク（合計 41.41 s）
   - Release の `/GL` + `/LTCG` により、Hermit の初回リンクで 53,529 関数が全再コンパイルされた。アプリとテストのプロジェクト所要時間はそれぞれ 24.57 s、40.48 sである。
   - 当時は `vcpkg` の全静的ライブラリをワイルドカードでリンク候補に含めて LTCG を実施していた。これは移行前の計測記録であり、vcpkg は現行 build 依存から削除済みのため、現在の調査候補ではない。

## 旧toolchain計測時点の候補（現行TODOではない）

以下は2026-11のVisual Studio移行前計測から得た候補一覧です。parser境界とtest sourceの分割は実施済みで、MSBuild固有の `/GL`・`/LTCG` 調査は現行GCC/Clang buildへ適用しません。今後の作業順は `docs/ISSUES.md` を参照してください。

1. parser のテンプレート境界を整理し、明示的実体化または非テンプレート境界で Spirit を隠す。
2. `Hermit_builtin.cpp` を責務別に分割し、parser/LLM/Boost.Process への直接依存を必要な実装だけに限定する。
3. `test.cpp` を機能別に分割し、クリーンビルドでは `/MP` を有効化する。ただし PDB の競合が起きない設定を維持する。
4. `/GL`・`/LTCG` は無効化せず、リンク入力の過剰さと incremental LTCG の再利用状況を先に調べる。

計測値の完全な一覧は `release-x64-rebuild-2026-11-23.csv`、グラフは `release-x64-rebuild-2026-11-23.svg` を参照する。

## 現行 toolchain での計測

計測も必ず project launcher から開始します。launcher が選択したツールの path/version は `toolchain-info` で確認できます。専用 build directory を指定し、通常 build tree と分けて計測してください。Windows GCC の例:

### Windows GCC production build baseline（2026-12-11）

同じ Windows x64 / MSYS2 GCC 16.2.0 / Release `-O1 -DNDEBUG -pipe` / 7 jobs で、専用 clean tree の初回 production build と単一 TU 差分 build を測定した。時間はすべて launcher/bootstrap を含む wall time。clean build は新規 configure を含むため、その時間を compiler/linker のみの所要時間とはみなさない。

| 操作 | Build tree / ccache | 対象と結果 | Wall time |
| --- | --- | --- | ---: |
| Clean production build | `build-profile-output/clean-production-2026-12-11` / 無効 | 全 production TU と `hermit.exe` の build 成功。新規 configure を含む。 | 161.86 s |
| 単一 TU 差分 build | 同上 / 無効 | `Hermit/main.cpp` だけ再 compile し、`hermit.exe` を再 link。成功。 | 10.56 s |
| Incremental production build | 既存 `build-network` / ccache 有効 | `Hermit/main.cpp` compile と app link。成功。 | 38.43 s |
| No-op production build | 既存 `build-network` | compile/link なし。成功。 | 3.50 s |

単一 TU の比較は同じ clean tree・同じ compiler 設定で実施し、source の内容は変更せず timestamp のみ更新した。既存 tree の incremental build は ccache 有効のため、ccache 無効の single-TU 値と直接比較しない。clean build と single-TU rebuild は今後の差分 build の基準値として利用し、変更量・依存再 compile 数も併記する。

### Windows GCC no-op build（2026-12-09）

header dependency split と対象 test build 後、Windows launcher の `build` target を既存 `build-network` に対して実行した。CMake は `hermit_core` と `hermit` を既存成果物として扱い、compile/link を行わず成功した。launcher/bootstrap を含む wall time は **3.41 s**。この値は no-op build の基準であり、変更後の compile 時間改善を示す比較値ではない。clean build と単一 TU rebuild の同条件計測は未実施。

### ComfyUI API incremental split（2026-12-09）

`cu_manage_api.cpp` から Asset API body/response validators を `cu_asset_api.cpp` へ分け、ComfyUI API / upload 宣言を機能別 header に局所化した。新 TU は CMake の source glob に検出され、最終差分 build は `cu_asset_api.cpp` と `cu_manage_api.cpp` の2 TU を再コンパイルした後 `hermit_test_cu` が CTest 1/1 suite passed。さらに generation aggregate header を変更した段階では依存 TU 群が再コンパイルされた。以前の `cu.cpp` 12.47 sという逐次 profile と同条件の再計測は未実施であり、compile-time 短縮量は未確定。

Stable Diffusion WebUI の依存をさらに局所化した。`stable_diffusion_webui.cpp` は aggregate `generation.hpp` と TCP/Beast transport を直接使わず、狭い `sd_api.hpp` を利用する。旧 TCP overload は `sd_tcp_api.cpp` へ移し、`generation.hpp` が互換宣言を再集約する。差分 test build では新 TCP TU に欠けていた adapter include を検出し修正した。続く build/test は Stable Diffusion と core の2 suite が通過。最初の CMake configure は source glob 変更を検出して既存 TU 群も再ビルドしたため、TU 単体の compile-time 比較値には使わない。前後の比較計測は未実施。

`llm_websocket_api.cpp` の vLLM-Omni video input/output session implementations を `llm_video_stream_api.cpp` へ分離した。公開 API 宣言は `llm_api.hpp` に維持し、`hermit_test_llm_backend` CTest 1/1 suite が成功した。新 TU を含む全 production TU と app の fresh Release build も Windows x64 / MSYS2 GCC 16.2.0 / ccache 無効 / `-O1 -DNDEBUG -pipe` / `--parallel 7` で成功した。差分 build は configure 時に新 TU を検出して既存 WebSocket TU と新 TU を再コンパイルした。個別 compile-time と clean build wall time の比較値は未採取。

続けて vLLM-Omni full-duplex speech session と segmented speech stream を `llm_omni_speech_stream_api.cpp` へ分離した。WebSocket TU から cstdint/mutex の直接依存も外れる。差分 build は新 speech TU と WebSocket TU の2件を再コンパイルし、`hermit_test_llm_backend` CTest 1/1 suite passed、production app の incremental link も成功した。TU 個別の比較時間は未採取。
`runtime_llm_image_dispatch.cpp` に KoboldCpp/vLLM-Omni の image generation/edit/segmentation command handlers と image output 処理を分割した。画像関連 `ExceptionSafeMain` tests が通り、runtime gate は全162 mode を確認、production app incremental link も成功。差分 build では `iteration.cpp` と新 dispatcher TU を再コンパイルし、個別 compile time は未測定。

この段階を fresh ignored tree `build-profile-output/gcc-refactor-full-20261209b` でも clean Release build した。Windows x64 / MSYS2 GCC 16.2.0 / ccache disabled / `-O1 -DNDEBUG -pipe`、要求 `BUILD_JOBS=99` は detected ceiling により `--parallel 7` となり、全 production TU と `hermit.exe` が成功。clean tree では CTest 未実施、wall time と TU profile は未採取。

`llm_speech_api.cpp` を synthesis/voice/music operations と `llm_audio_transcription_api.cpp` の transcription/translation operations に分け、共有 multipart helpers は専用 `llm_audio_internal.hpp` に置いた。初回差分 compile で境界を越えた helper 依存が検出され、audio MIME/filename/field helpers を共有 internal header 境界へ移して修正した。続く `hermit_test_llm_backend` は CTest 1/1 suite passed、production app incremental link も成功。新 TU 検出時に多数の既存 TU も再構成され、修正後は変更 audio TU の再コンパイルと link/test で確認した。compile-time 前後比較は未実施。

### vLLM-Omni video bodies 差分 build/test（2026-12-10）

`llm_video_api.cpp` の video bodies request option/frame/intrinsics validation、body response contract、vertices NPZ decode と multipart API operation を `llm_video_bodies_api.cpp` へ分割した。既存 `build-network` tree の差分 build では CMake source glob が新 TU を検出し、元 video TU と新 TU の2件を再compileした。`hermit_test_llm_backend` CTest 1/1 suite passed（0.47 s）、続く production app incremental link も成功。clean build は今回行わず、前後同条件の TU compile-time report も未採取。

### KoboldCpp image catalogs 差分 build/test（2026-12-10）

`llm_image_api.cpp` から options/upscaler/latent mode/model/LoRA/sampler/scheduler catalog operations を `llm_image_catalog_api.cpp` へ移した。既存 `build-network` tree で新 TU 検出後、元 image TU・新 catalog TU・未確認だった video bodies TU の3件を再compileし、`hermit_test_llm_backend` CTest 1/1 suite passed（0.52 s）、production app incremental link が成功。TU 別の前後比較値は未採取。

### KoboldCpp Admin 差分 build/test（2026-12-10）

`llm_model_api.cpp` から KoboldCpp info/properties/config reload/Admin option/state operations を `llm_kc_admin_api.cpp` へ分割した。新 TU 検出後に元 model TU と新 Admin TU を再compileし、`hermit_test_llm_backend` CTest 1/1 suite passed（0.44 s）、production app incremental link 成功。clean build と TU 別前後 profile は未実施。

### llama.cpp runtime model API 差分 build/test（2026-12-10）

Slots/cache・metrics・properties・apply-template endpoints を `llm_llamacpp_runtime_api.cpp` に分割した。差分 build で元 model TU と新 runtime TU を再compileし、`hermit_test_llm_backend` CTest 1/1 suite passed（0.51 s）、production app incremental link 成功。直前の fresh full build が新 TU 検出前の同じ source tree 全体を build 済みだが、この追加変更後の clean full は未実施。TU compile-time 比較値も未採取。

### 追加 API 分割後の fresh Release build（2026-12-10）

`build-profile-output/gcc-refactor-full-20261210` を fresh ignored tree として使用し、Windows x64 / MSYS2 GCC 16.2.0 / Release `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1` で全 production TU と app を clean build した。`BUILD_JOBS=99` は launcher により `--parallel 7` に clamp され、build は成功（launcher/bootstrap込み約92 s）。clean tree では CTest を実行していない。直前の差分 backend suite は1/1成功済み。

### ComfyUI response validation 差分 build/test（2026-12-10）

`cu_manage_api.cpp` から HTTP status、content type、JSON body、Asset contract validation を `cu_manage_api_response.cpp` へ移し、引数型を forward-declare する `cu_manage_api_internal.hpp` を追加した。既存 `build-network` tree で元 management TU と新 validator TU を再compileし、`hermit_test_cu` CTest 1/1 suite passed（0.26 s）、production app incremental link 成功。fresh full build はこの差分前に完了しており、この追加後は未実施。

### ComfyUI pure validator TU 差分 build/test（2026-12-10）

userdata/API path、user ID、UUID、export filename、Asset hash checks を `cu_manage_validation.cpp` へ移した。UUID validator は元々 Asset API TU に同じ定義があったため共通実装に統合。最初の link で重複定義が検出され、共有化後は `cu_asset_api.cpp`、`cu_manage_api.cpp`、validation TU のみ再compileした。`hermit_test_cu` CTest 1/1 suite passed（0.26 s）、production app incremental link 成功。

### ComfyUI management split 後の fresh Release build（2026-12-10）

`build-profile-output/gcc-comfy-validation-full-20261210` で Windows x64 / MSYS2 GCC 16.2.0 / Release `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1` の fresh full build を実施し、全 production TU と `hermit.exe` が成功した。要求 `BUILD_JOBS=99` は `--parallel 7` に clamp され、launcher/bootstrap込み約90 s。clean tree CTest は未実施。差分 `hermit_test_cu` は直前に1/1 passed。

### LLM LoRA API 差分 build/test（2026-12-10）

vLLM/SageMaker LoRA list/load/unload と llama.cpp LoRA list/scale operations を `llm_model_api.cpp` から `llm_lora_api.cpp` へ分割した。既存 `build-network` tree の差分 configure は新 TU を検出し、元 model TU と新 LoRA TU を再compileした。`hermit_test_llm_backend` CTest 1/1 suite passed（0.56 s）、production app incremental link 成功。直近の fresh full build はこの分割前。TU 別 compile-time 比較は未採取。

### OpenAI-compatible model API 差分 build/test（2026-12-10）

`ListOpenaiModels` と `GetOpenaiModel` を `llm_openai_model_api.cpp` に分けた。差分 build は元 model TU と新 OpenAI model TU を再compileし、`hermit_test_llm_backend` CTest 1/1 suite passed（0.45 s）、production app incremental link 成功。直近の fresh full build はこの変更前。TU compile-time 前後比較は未採取。

変更を複数回差分 build した後、fresh ignored tree `build-profile-output/gcc-comfy-split-20261209` で Release clean build を実施。Windows x64 / MSYS2 GCC 16.2.0 / ccache 無効 / `BUILD_JOBS=99` で launcher は `--parallel 7` に clamp し、全 production TU と `hermit` executable が成功した。CTest はこの clean tree では実行せず、直前の `build-network` 差分 build で `hermit_test_cu` 1/1 suite を確認済み。総 build wall time と TU 別 profile は採取していない。

### LLM output/text incremental split（2026-12-09）

`llm_chat_output.cpp` に multimodal chat/history output、`llm_text_processing.cpp` に regex item-list/Markdown/reasoning utilities を移し、`llm.cpp` からそれらの専用依存を除去。source glob が新 TU を検出し、`hermit_test_llm` と `hermit_test_llm_backend` を build して CTest 2/2 passed。分割後の TU-specific compile time は未計測。

fresh ignored tree `build-profile-output/gcc-llm-split-20261209` で Release clean build も実施。Windows x64 / MSYS2 GCC 16.2.0 / ccache 無効 / `BUILD_JOBS=99` で `--parallel 7` に clamp され、全 production TU と `hermit` executable が成功した。clean tree では CTest 未実施。wall time / TU report は採取していない。

### Parser visitor template boundary（2026-12-09）

`parser_visitors.cpp` が operator visitor template 実装を全て読む include を外し、AST visitor 型と必要な variant visitor を `parser_visitor_types.hpp` に分離した。真偽評価は `parser_evaluation_internal.hpp` の `EvaluateCondition` 境界を介して operator TU に委譲し、`Assign::operator()` も operator TU へ移動。parser visitors は operator functor/template 群を含む `parser_visitor_impl.hpp` を直接読まない。差分 build では `parser.cpp`、`parser_expression_operators.cpp`、`parser_visitors.cpp` が再コンパイルされ、`hermit_test_core` 628 tests が成功した。初回 suite で1件 loopback connection reset が発生したが、同じ full suite の再実行で全件成功。別の include cleanup 時に `Unwrap` 定義不足をコンパイラが検出し、`parser_visitor_types.hpp` に直接必要な `templates_core.hpp` を追加した。比較可能な `-ftime-report` は未取得で、compile time の短縮量は未確定。

後日、既存 Windows Release `build-network` で parser visitor TU の GCC `-ftime-report` を採取した（GCC 16.2.0、`-O1 -DNDEBUG -pipe`、ccache 無効）。現行 `parser_visitors.cpp` の total は **4.91 s**（parse 2.85 s、deferred 0.70 s、optimization/codegen 1.35 s、template instantiation 1.26 s）。以前の16.34 s profile は operator implementation を含む分割前 TU なので、同一 workload の前後比較ではない。測定用 CMake source option は取り除いた。CMake 再構成で既存 tree の production TU 群も再buildされ app まで成功したが、clean build / wall time は別途計測していない。operator TU の同条件 profile は未採取。

変更後に `build-profile-output/gcc-parser-visitors-20261209` で fresh Release app build を実施。Windows x64 / MSYS2 GCC 16.2.0 / `BUILD_JOBS=99` は launcher により `--parallel 7` へ clamp され、ccache 無効で全 production TU と `hermit.exe` が成功した。clean tree では CTest 未実施。wall time と TU report は未採取。

### vLLM-Omni video runtime dispatch split（2026-12-09）

vLLM-Omni video CLI dispatch と streaming/file output を `runtime_vllm_omni_video_dispatch.cpp` に移し、`iteration.cpp` から video result type / Nowide file-stream dependency を除去。`check_runtime_dispatch_coverage.cmake` は delegated source も handler scan に追加し、launcher gate が162 HTTP handler modes全ての到達可能性を確認した。差分 build は iteration と新 dispatcher を含む affected TUs、および `hermit_test_core` を再buildし、CTest 1/1 suite (628 cases) passed。compile-time 前後比較と TU report は未取得。

### KoboldCpp image service dispatch split（2026-12-09）

KoboldCpp image upscale/batch, interrogation, progress/result/options and catalog output handlers と output filename helper を `runtime_kc_image_dispatch.cpp` に分離。Dispatch gate checker now reads registered delegated handler sources; all 162 modes remained covered. The incremental launcher build recompiled `iteration.cpp` and the new TU, and `hermit_test_core` passed 1/1 suite (628 cases). No matched compile-time comparison or TU report has been collected.

Both runtime dispatcher splits were then checked in fresh Release tree `build-profile-output/gcc-runtime-dispatch-split-20261209`. Windows x64 / MSYS2 GCC 16.2.0 / `BUILD_JOBS=99` was clamped to `--parallel 7`; with `CCACHE_DISABLE=1`, all production TUs and `hermit.exe` built successfully. CTest was not run in the clean tree; affected `hermit_test_core` had passed immediately before this build. Wall time and per-TU profile were not collected.

```powershell
$env:CMAKE_RELEASE_FLAGS = '-O1 -DNDEBUG -pipe -ftime-report'
.\build.ps1 build -BuildDirectory build-profile-output/gcc-ftime-report
```

Clang の `-ftime-trace` は同じ要領で release flags に追加します。POSIX では `CMAKE_RELEASE_FLAGS` と `BUILD_DIR` を環境変数で指定して `bash ./bootstrap-posix-toolchain.sh build` を実行してください。比較時は compiler version、generator、build type、並列度、依存復元状態、ホスト負荷を記録し、profile artifact は `.gitignore` 対象の `build-profile-output/` に出します。計測結果の要約・比較表だけを `build-profile/` に保存します。

### Windows GCC `-ftime-report` clean build（2026-12-09）

Project launcher 経由の Release clean build が成功した。Windows x64、MSYS2 GCC 16.2.0、CMake、GNU Make、`-O1 -DNDEBUG -pipe -ftime-report`、ccache 無効、1 job で計測ログを翻訳単位ごとに対応付けた。65 TU の GCC report 合計は **417.61 s**（逐次実行で各コンパイラ処理の report total を合算）だった。これは clean build の実時間ではなく、旧 MSVC 計測や並列 build の wall time と直接比較できない。15-job の同条件 clean build も成功したが、report は interleave するため TU 帰属には逐次ログを用いた。

逐次 report の上位 TU は `parser_visitors.cpp` 16.34 s、`stable_diffusion_webui.cpp` 14.33 s、`llm.cpp` 13.12 s、`cu.cpp` 12.47 s、`cu_websocket.cpp` 12.07 s、`parser.cpp` 11.77 s、`llm_model_api.cpp` 9.55 s、`process.cpp` 9.43 s、`llm_websocket_api.cpp` 9.41 s、`cli/command_line_options.cpp` 9.40 s。これは後続の各 TU 分割前の baseline である。比較条件の一致する再計測がないため、各変更の短縮量は未確定。profile logs は ignored `build-profile-output/` 以下に置く。

同じ逐次ログを詳しく見ると、分割前の `parser_visitors.cpp` は parse 3.73 s（23 %）、deferred language 2.59 s（16 %）、optimization/code generation 10.02 s（61 %）で、template instantiation 3.65 s、callgraph IPA passes 4.93 sを含む。この結果を受け、assignment/logical/bitwise/comparison/arithmetic/prefix/suffix evaluation を `parser_expression_operators.cpp` に分離した。差分ビルドと core suite は成功したが、同じ計測条件での再計測と clean build は未実施。compiler optimization flags は維持する。

### Stable Diffusion 差分ビルド（2026-12-09）

`stable_diffusion_webui.cpp` から Gradio flow と汎用 API request builder を分割し、既存 `build-network` tree で `./build.ps1 test-affected -TestTargets hermit_test_stable_diffusion_webui` を実行した。新規 `.cpp` の検出で最初の configure 後は9 affected TUを並列 build し、suite 1/1 が成功した。続く include 整理後の差分 build は変更された2 TU のみを再コンパイルし、core/test を再リンク、CTest 1/1 成功した（launcher/bootstrap込み15.04 s）。さらに元の WebUI TU の直接 include 整理ではその TU だけを再コンパイルし、同 suite が成功した（launcher/bootstrap込み18.01 s、test 0.28 s）。条件は既存 build tree、15 jobs、MSYS2 GCC 16.2.0。時間はbootstrap起動の揺れを含むため、clean buildや別runと直接比較せず、再構成前後の同条件 TU compile time もないため短縮量は主張しない。

### 改訂 job cap での clean Release build（2026-12-09）

Windows x64、MSYS2 GCC 16.2.0、fresh ignored build tree、Release `-O1 -DNDEBUG -pipe`、ccache 無効で、全67 core TU と app TU 1件を project launcher 経由で clean build した。検出論理 thread 数の整数半分−1を上限とする Makefile に対して `BUILD_JOBS=99` を指定し、CMake build command が `--parallel 7` に clamp されることを確認。全 build は成功し、launcher/bootstrap込み **89.36 s**。別の `test-affected` に同じ `BUILD_JOBS=99` を指定した場合も `--parallel 7` と表示され、core suite は1/1成功（CTest 25.99 s）。この時間は新上限の full-build reference とし、従来の15-job profileとはCPU/job条件が異なるため速度比較には使わない。先行の fresh tree build は旧15-job上限で開始した直後にユーザーが cap を変更したため停止し、その未完了試行はこの clean result に含めない。

## 旧Visual Studio計測の再現方法（現行標準ではない）

以下はこのdirectoryに保存した旧MSVC測定を再現するためだけの条件で、現在のsupported compiler/build pathではありません。現行build性能の調査は `AGENTS.md` の GCC `-ftime-report` / Clang `-ftime-trace` を使い、Makefile job/cache条件とtranslation unit別の結果を記録します。

旧計測は Visual Studio 18 の同一 Developer Command Prompt／PTY、Release x64、`/t:Rebuild`、`/m:1`、`_CL_=/Bt+` で実施しました。`c1xx.dll` をfrontend、`c2.dll` をbackendとして翻訳単位別に集計し、LTCG link と IPDB/IOBJ 再利用はcompiler時間と分離しました。

## 再計測（2026-11-23、分割後）

同じ Visual Studio 18 環境・Release x64・`/t:Rebuild /m:1`・`_CL_=/Bt+` で再計測した。フルビルドは **177.14 s**で成功した。詳細は `release-x64-rebuild-2026-11-23-rerun.csv`、上位翻訳単位のグラフは `release-x64-rebuild-2026-11-23-rerun.svg`、生ログは `release-x64-rebuild-2026-11-23-rerun.log` に保存した。

変更前のボトルネックは `Hermit_parser.cpp` のフロントエンド **37.03 s**、`Hermit_parser_visitors.cpp` **17.32 s**だった。parser と visitor が共有実装ヘッダーを解析していた。2026-11-27 の分割後計測では両者の c1xx 合計が54.34 sから32.31 sへ約40.6 %短縮した。詳細は後述の parser template boundary 計測記録を参照。

LTCG は Hermit アプリで **53,688 関数**、テストでも IPDB が存在せず全再コンパイルとなった。従ってリンク入力の過剰さだけでなく、再利用可能な IPDB/IOBJ がないフルリビルド条件自体がリンク時間の主要因である。`test` Release x64 では `UseLibraryDependencyInputs=false` を明示し、HermitLib 静的ライブラリを入力とする構成を維持している。

parser 境界試作後の HermitLib 単独 `/t:Rebuild /m:1` 計測では、`Hermit_parser.cpp` が **35.52 s**（フロントエンド 35.11 s、コード生成 0.42 s）、`Hermit_parser_visitors.cpp` が **15.75 s**（フロントエンド 15.68 s、コード生成 0.07 s）となった。文法コンストラクター本体の除外により、前回の 37.44 s／17.38 sからそれぞれ約 5.1 %／9.4 % 短縮したが、parser が最大ボトルネックである状態は変わらない。計測ログは `hermitlib-boundary-rerun.log` に保存した。

## 方針再整理（2026-11-23計測時点、2026-11-27追記前）

最新のソリューションフルリビルドは **193.90 s**。最大の翻訳単位は `Hermit_parser.cpp` **35.62 s**、次いで `Hermit_llm.cpp` **15.47 s**、`Hermit_parser_visitors.cpp` **14.92 s**、`Hermit_cu.cpp` **13.81 s**、`Hermit_sb.cpp` **13.43 s**、`Hermit_sd.cpp` **11.83 s**、`test/test.cpp` **14.25 s**だった。型消去 API と ComfyUI adapter の追加で HTTP 境界は整理できたが、Boost.Beast を含む adapter 自体のコンパイル時間も発生している。

優先順位を次のように更新する。

1. parser の Spirit 文法・visitor テンプレートを別々の実装境界へ分割する（2026-11-27に実施、詳細は後述）。
2. `Hermit_llm.cpp` と `Hermit_cu.cpp` から Beast 実装依存を adapter `.cpp` へ移し、公開／backend ヘッダーの再解析を抑える。
3. test の公開 API 契約テストを軽量ヘッダー単位へ分離し、`test_public_api.cpp` の Beast 依存を削減する。
4. LTCG は維持し、IPDB/IOBJ 再利用とライブラリ入力を測定する。

今回の計測では `Hermit_public_http_adapter.cpp` に MSVC C4267（size_t から unsigned への変換）警告が出たため、次回は警告を解消してから再計測する。

### KoboldCpp music API 差分 build/test（2026-12-10）

`llm_speech_api.cpp` から `PrepareKcMusic` / `GenerateKcMusic` を `llm_music_api.cpp` へ移した。初回差分 compile で internal JSON content-type helper の名前空間指定漏れを検出し、`internal::` を付けて修正した。再実行では新 TU を compile し、`hermit_test_llm_backend` CTest 1/1 が成功。続く launcher incremental build で production target の `hermit.exe` link も成功した。複数の API 分割後に fresh full build を別項目で実施した。TU 別 compile-time の前後比較は未実施。

### llama.cpp native TTS 差分 build/test（2026-12-10）

`CreateLlamaCppTts` を `llm_speech_api.cpp` から `llm_llamacpp_tts_api.cpp` へ移した。CMake が追加 TU を検出して再 configure し、新旧 TU を compile。`hermit_test_llm_backend` CTest 1/1 と launcher incremental production link が成功した。TU 別 compile-time の前後比較は未実施。

### 複数 API TU 分割後の fresh Release build（2026-12-10）

`build-profile-output/gcc-api-splits-full-20261210` の新規 tree で全 production TU と `hermit.exe` を Release build した。Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1`。`BUILD_JOBS=99` は `--parallel 7` へ clamp され、build 成功（約90 s）。clean tree では CTest 未実施。backend suite は直前の差分 build で1/1成功済み。

### CLI generation option mapper 差分 build/test（2026-12-10）

backend-specific generation option merge と関連 route/date checks を `command_line.cpp` から `command_line_text_generation.cpp` へ分離し、internal declarations を feature-specific header に集約した。差分 build は既存 parser TU と新 TU を compile。`hermit_test_core` CTest 1/1 が成功し、launcher incremental app link も成功。次の複数分割後に fresh full build を行う。TU ごとの compile-time 比較は未実施。

### vLLM-Omni image segmentation/edit 差分 build/test（2026-12-10）

`SegmentVllmOmniImage` と `EditVllmOmniImage` を `llm_vllm_omni_image_api.cpp` へ分け、image multipart field/file serializer を internal header/source pair に移した。CMake は追加 TU を検出し、旧 image TU と2新 TUを compile。`hermit_test_llm_backend` CTest 1/1 と launcher incremental app link が成功。新 vLLM TU は Boost.URL dependency を持たない。次の分割群後に fresh full build を行い、TU compile-time 比較は未採取。

### CLI と vLLM-Omni image 分割後の fresh Release build（2026-12-10）

`build-profile-output/gcc-refactor-full-20261210c` の fresh tree で全 production TU と `hermit.exe` を Release build した。Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1`。`BUILD_JOBS=99` は `--parallel 7` に clamp され、build 成功（約90 s）。clean tree では CTest 未実施。差分 `hermit_test_llm_backend` は直前に1/1成功済み。

### Speech voice API 差分 build/test（2026-12-10）

KoboldCpp speaker listing と vLLM-Omni voice registry/mutation を `llm_speech_voice_api.cpp` へ分けた。既存 audio multipart internal helpers を利用し、CLI/public API は維持。差分 build は source/new voice TU を compileし、`hermit_test_llm_backend` CTest 1/1 と launcher incremental app link が成功。直近 full build はこの分割前。TU compile-time 比較は未実施。

### vLLM-Omni speech API 差分 build/test（2026-12-10）

SSE event validation と speech create/stream、audio generation、batch operations を `llm_vllm_omni_speech_api.cpp` へ抽出した。旧/new speech TUs を差分 compileし、`hermit_test_llm_backend` CTest 1/1 と launcher incremental app link が成功。fresh full build はこの分割直後に実施。TU compile-time 比較は未採取。

### Speech voice と vLLM-Omni speech 分割後の fresh Release build（2026-12-10）

`build-profile-output/gcc-refactor-full-20261210d` の新規 tree で全 production TU と `hermit.exe` を Release build した。Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1`。`BUILD_JOBS=99` は `--parallel 7` に clamp され、build 成功（約80 s）。clean tree では CTest 未実施。差分 `hermit_test_llm_backend` は直前に1/1成功済み。

### Health と server action 分割後の fresh Release build（2026-12-10）

`build-profile-output/gcc-refactor-full-20261210e` の新規 tree で全 production TU と `hermit.exe` を Release build した。Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1`。`BUILD_JOBS=99` は `--parallel 7` に clamp され、build 成功（launcher/bootstrap 込み約105 s）。CMake の `CONFIGURE_DEPENDS` が追加 TU を検出。clean tree では CTest 未実施。差分 `hermit_test_core` は直前に1/1成功済み。

### Ollama conversation / Cohere / audio 分割後の fresh Release build（2026-12-10）

`build-profile-output/gcc-refactor-full-20261210f` の新規 tree で全 production TU と `hermit.exe` を Release build した。Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1`。`BUILD_JOBS=99` は `--parallel 7` に clamp され、build 成功（launcher/bootstrap 込み約104 s）。clean tree では CTest 未実施。直前の差分 `hermit_test_llm_backend` は1/1成功済み。

### llama.cpp model API 差分 build/test（2026-12-10）

llama.cpp router model lifecycle を `llm_llamacpp_model_api.cpp` に分離し、load/unload/download/delete の success validator を同 TU に閉じた。backend suite と incremental app link は未実施。

### Ollama model API 差分 build/test（2026-12-10）

Ollama version/cloud status/blob/recommendation/model action handlers を `llm_ollama_model_api.cpp` へ分離。`llm_model_api.cpp` から filesystem/file reader の直接依存を外した。`hermit_test_llm_backend` と incremental app link は成功。

### OpenPI MessagePack 差分 build/test（2026-12-10）

OpenPI MessagePack encode/decode と string-key normalizer を `llm_openpi_messagepack_internal.cpp/.hpp` へ分離し、session/ndarray contract API は `llm_openpi_api.cpp` に残した。差分 `hermit_test_llm_backend` CTest 1/1（0.48 s）と launcher incremental app link が成功。3 split 後の fresh full build を次に実施。

### Model provider と OpenPI codec 分割後の fresh Release build（2026-12-10）

`build-profile-output/gcc-refactor-full-20261210g` の新規 tree で全 production TU と `hermit.exe` を Release build した。Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1`。`BUILD_JOBS=99` は `--parallel 7` に clamp され、build 成功（launcher/bootstrap 込み約104 s）。clean tree では CTest 未実施。差分 `hermit_test_llm_backend` は直前に1/1成功済み。

### Health API 差分 build/test（2026-12-10）

vLLM/llama.cpp/Ollama/KoboldCpp health operations を `llm_health_api.cpp` に移した。shared server header validation は小さな internal header を介して両 TU から呼び出す。差分 build は health/server TU を compileし、`hermit_test_core` CTest 1/1 と launcher incremental app link が成功。fresh full build は次の分割群後。TU compile-time 比較は未採取。

### vLLM server action 差分 build/test（2026-12-10）

health 分割後に残った vLLM management actions を `llm_vllm_server_api.cpp` へ移し、共通 request-header validation/error conversion を `llm_server_internal.cpp` へ分離した。差分 `hermit_test_core` CTest 1/1 と launcher incremental app build/link が成功。fresh full build は次の分割群後。TU compile-time 比較は未採取。

### Ollama native conversation 差分 build/test（2026-12-10）

Ollama chat/generate validation・request construction・NDJSON stream handling を `llm_ollama_native_conversation_api.cpp` に分離し、`llm_native_conversation_api.cpp` には LM Studio native conversation を残した。差分 `hermit_test_llm_backend` CTest 1/1 と launcher incremental app link が成功。fresh full build は数回の差分分割後に実施する。

### vLLM Cohere API 差分 build/test（2026-12-10）

Cohere Chat/Embed の HTTP/SSE request-response validation を `llm_vllm_cohere_api.cpp` へ分離した。差分 `hermit_test_llm_backend` CTest 1/1（0.15 s）と launcher incremental app link が成功。fresh full build はさらに数回の差分分割後に行う。

### Ollama audio API 差分 build/test（2026-12-10）

Audio transcription/translation の Ollama request/SSE contracts を `llm_ollama_audio_transcription_api.cpp` へ移し、multipart request builder を forward-declaration based internal API として共有した。差分 compile で missing declaration include と重複 default argument が見つかり修正。`hermit_test_llm_backend` CTest 1/1（0.51 s）と launcher incremental app link が成功。3 provider split 後の fresh full build を次に実施。

警告修正後の再計測では、Release x64 フルリビルドは **191.27 s**で成功した。`Hermit_parser.cpp` はフロントエンド **35.31 s**、`Hermit_parser_visitors.cpp` は **14.70 s**、`Hermit_llm.cpp` は **14.69 s**、`Hermit_cu.cpp` は約 **13.8 s**だった。修正後ログは `release-x64-rebuild-warning-fixed.log` に保存した。parser が引き続き第一優先であり、adapter 警告は解消済みである。

字句 rule component 移行後の HermitLib 単独 `/Bt+` 再計測も成功した。`Hermit_parser.cpp` はフロントエンド **43.95 s**、コード生成 **0.57 s**、`Hermit_parser_visitors.cpp` はフロントエンド **18.19 s**、コード生成 **0.13 s**だった。ログは `hermitlib-lexical-component.log` に保存した。単独再ビルドは他の翻訳単位と同時実行されるため、絶対値はソリューション計測と直接比較せず、同一条件での前後比較に用いる。

assignment／document component 移行後の再計測では、`Hermit_parser.cpp` はフロントエンド **34.69 s**、コード生成 **0.41 s**、`Hermit_parser_visitors.cpp` はフロントエンド **14.37 s**、コード生成 **0.08 s**だった。ログは `hermitlib-assignment-component.log` に保存した。parser 本体は前回の字句 component 単独計測より短縮し、カテゴリ分割後も最大ボトルネックであることを確認した。

公開 parser ヘッダーから grammar／component 定義を内部ヘッダーへ移した後の Hermit.sln フルリビルドは成功した。`Hermit_parser.cpp` は `/Bt+` のフロントエンド **43.92 s**、コード生成 **0.47 s**、`Hermit_parser_visitors.cpp` は **17.57 s**だった。リンクでは IPDB/IOBJ が再利用できず **53,649 関数**を全再コンパイルした。ログは `full-rebuild-opaque-parser-2026-11-23.log` に保存した。全テストは **60/60** 成功した。

## 再計測（2026-11-27、parser grammar/visitor 分割後）

Visual Studio 18、Release x64、solution `/t:Rebuild /m:1`、`_CL_=/Bt+` でフルリビルドし、302.94 s、警告0・エラー0で成功した。parser c1xx は37.02576 sから19.04035 s、visitor c1xx は17.31892 sから13.26766 sとなり、合計で約40.6 %短縮した。c2 backend合計は0.47699 sから0.55573 sへ増加し、効果は主にfrontend解析時間の短縮である。

旧共有ヘッダーを `Hermit_parser_grammar_impl.hpp` と `Hermit_parser_visitor_impl.hpp` に分け、非テンプレートの `Hermit_parser_evaluation_internal.hpp` で接続した。ログ、比較CSV、グラフは `release-x64-parser-boundary-2026-11-26.log`、`parser-template-boundary-2026-11-27.csv`、`parser-template-boundary-2026-11-27.svg` に保存する。既定Release x64は105/105 tests、Stage 8実験構成は128/128 tests成功。

### Realtime transcription API 差分 build/test（2026-12-10）

llama.cpp/vLLM Realtime transcription を llm_realtime_transcription_api.cpp に分離し、generic llm_websocket_api.cpp から Boost.URL と string utilities の依存を除いた。差分 backend test は CTest 1/1（0.51 s）、launcher incremental production link は成功。TU compile-time 前後比較は未計測。

### Video API contract 差分 build/test（2026-12-10）

vLLM-Omni video segmentation/depth option と response validation を `llm_video_contract_internal.cpp/.hpp` に分離した。video API 本体から検証専用の数値・set 依存を除去。差分 backend test は CTest 1/1（0.50 s）、launcher incremental production link は成功。TU compile-time 前後比較は未計測。

### Realtime / video contract 分割後の fresh Release build（2026-12-10）

`build-profile-output/gcc-refactor-full-20261210h` の新規 tree で全 production TU と `hermit.exe` を Release build した。Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1`。`BUILD_JOBS=99` は `--parallel 7` に clamp され、build 成功（launcher/bootstrap 込み約105 s）。clean tree では CTest 未実施。直前の差分 `hermit_test_llm_backend` は1/1成功済み。

### Runtime generation header dependency 差分 test/build（2026-12-10）

`iteration.cpp` から aggregate `generation.hpp` を除き、必要な ComfyUI / Style-Bert-VITS2 / Stable Diffusion runtime API headers を直接 include。`generation.hpp` は各機能 API header を束ねる互換 aggregate とし、runtime dispatch と実装 TU の宣言重複をなくした。差分 `hermit_test_core` は CTest 1/1（25.89 s）、launcher incremental production link は成功。後続の fresh no-ccache Release build `20261210i` で全 production TU と `hermit.exe` の成功を確認。`BUILD_JOBS=99` は7 jobへ clamp（launcher/bootstrap込み約107 s）。compile-time 比較値は未計測。後続の `hermit_test_core` 全体実行は1回成功後、2回の再実行でいずれも `ExceptionSafeMain.streams_backend_api_response_chunks_to_cli_output` の loopback `system:10054` により失敗した。該当ケース単独は1回失敗後に1回成功（0.04 s）。TCP/HTTP stream 実装は今回変更していないため、test flakiness として未解決記録。

### Feature-scoped generation header 後の fresh Release build（2026-12-10）

`build-profile-output/gcc-refactor-full-20261210i` の新規 tree で全 production TU と `hermit.exe` を Release build した。Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1`。`BUILD_JOBS=99` は `--parallel 7` に clamp され、build 成功（launcher/bootstrap 込み約107 s）。clean tree では CTest 未実施。直前の差分 `hermit_test_core` は1/1成功済み。

### CLI ComfyUI / backend-api 差分 build（2026-12-10）

ComfyUI API と generic backend API の command-line validation を private helper TU に分離。backend-api parser の regression filter は6ケース成功し、特定 request case の単独再実行も成功。差分ビルドでは新規 parser TU を compile 済み。incremental production link と次の fresh full build を続けて確認する。TU compile-time 前後比較は未計測。

### CLI 分岐分割後の fresh Release build（2026-12-10）

新規 `build-profile-output/gcc-refactor-full-20261210j` で全 production TU を再コンパイルし `hermit.exe` まで link 成功。Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1`。`BUILD_JOBS=99` は `--parallel 7` に clamp。launcher/bootstrap 込み約109 s。clean tree では CTest 未実施。直前の差分 parser filter は全6ケース成功。TU compile-time 比較は未計測。

### CLI parser regression sweep（2026-12-10）

ComfyUI/backend-api private TU 分割後、`hermit_test_core` の全 `ParseCommandLine.*` cases が成功（CTest 1/1、filter runtime 2.28 s）。loopback を使用する別の `ExceptionSafeMain` cases はこの filter では未実行。

### Text API command-routing 差分 build/test（2026-12-10）

Native chat/generate、Responses/Completions/Anthropic Messages、llama.cpp completion/slot-cache/infill routes を `command_line_text_api.cpp` に分離。`optional<ParseResult>` と forward-declared `variables_map` で private boundary を接続し、未対応 command は元の後続 route chain へ流す。初回 compile で internal helper 宣言元と namespace の誤りを検出し修正。全 `ParseCommandLine.*` filter が CTest 1/1 成功（2.21 s）、続いて `hermit_test_core` 全体が CTest 1/1 成功（25.99 s）。incremental production link が成功。TU compile-time 比較は未測定。

### CLI text/media route 分割後の差分検証（2026-12-10）

Native/OpenAI-compatible/Anthropic/llama.cpp text API routing を専用 TU に分けた後、全 parser cases と `hermit_test_core` 全体が成功し incremental app link も完了。続けて music/voices/audio/speech routes を専用 TU に分け、全 parser cases が CTest 1/1（2.25 s）、loopback HTTP/WebSocket の代表ケース10件が CTest 1/1（0.59 s）、incremental app link も成功。`BUILD_JOBS=99` は launcher から7 jobへ clamp。2 split 群後の fresh no-ccache Release build を次に確認する。翻訳単位個別の compile-time 前後比較は未計測。

### CLI text/media routing split 後の fresh Release build（2026-12-10）

新規 `build-profile-output/gcc-refactor-full-20261210k` で全 production TU を再コンパイルし `hermit.exe` を link。Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1`、約108 s。`BUILD_JOBS=99` は `--parallel 7` に clamp。clean tree では CTest 未実施。既存差分 tree で全 parser cases と media route 統合10ケースを直前に確認済み。翻訳単位の個別 compile-time 比較は未計測。

### LLM task command routing 差分検証（2026-12-10）

llama.cpp/vLLM/Cohere/Text Generation Web UI/OpenPI task routes 14件を `command_line_llm_task.cpp` へ分離。全 parser cases が CTest 1/1（2.25 s）、HTTP/WebSocket loopback 統合9ケースが CTest 1/1（0.54 s）、incremental production link が成功。差分 build では `command_line.cpp` と新 helper TU を再コンパイル。TU 単体の compile-time 前後比較は未測定。

### Backend health/LoRA routing 差分検証（2026-12-10）

health checks と backend LoRA 操作を `command_line_backend_management.cpp` に分離。全 parser cases は CTest 1/1（2.26 s）、health/LoRA loopback integration 10ケースは CTest 1/1（0.55 s）、incremental production link は成功。差分 compile では parser 本体と新 helper TU を再コンパイル。TU 単体 compile-time 比較は未計測。

### LLM task/backend management split 後の fresh Release build（2026-12-10）

新規 `build-profile-output/gcc-refactor-full-20261210l` で全 production TU を再コンパイルし `hermit.exe` を link。Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `CCACHE_DISABLE=1`、約105 s。`BUILD_JOBS=99` は `--parallel 7` に clamp。clean tree では CTest 未実施。直前の差分 tree で全 parser cases と health/LoRA loopback 10ケースを確認済み。翻訳単位ごとの compile-time 比較は未計測。

### ComfyUI Asset action routing split（2026-12-10）

`cu_manage_api.cpp` の Asset route/body/upload 準備を `cu_manage_asset_api.cpp` に分離し、non-Asset action は既存 dispatcher の後続 route に流す内部 helper boundary を追加。初回差分 build では helper の波括弧位置を検出して修正。最終版では fallback 判定を action 分岐末尾へ置き、重複 allowlist を排除した。差分 build は新 TU compile と app link に成功、Asset action integration filter は CTest 1/1（0.71 s）成功。最終調整後も差分 build と同 filter の再実行が成功。翻訳単位の個別 compile-time 前後比較は未測定。clean full build は直前の `20261210l` で完了済み。

### ComfyUI Asset / vLLM server option split 後の clean Release build（2026-12-10）

`build-profile-output/gcc-refactor-full-20261210m` の fresh tree で全 production TU を再コンパイルし `hermit.exe` を link 成功。Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / CCACHE_DISABLE=1、約112 s。`BUILD_JOBS` 未指定時の launcher 上限は `--parallel 7`。clean tree の test は未実施。差分 build の後、Asset action filter は CTest 1/1（0.71 s）、CLI parser + help filter は CTest 1/1（2.23 s）、CLI option inventory checker は359 option・288 binding を照合成功。分割単位別 compile-time 前後比較は未測定。

### Ollama native generation option schema の差分分割（2026-12-10）

`ollama-num-*`、repeat/sampling options の schema と登録を `command_line_ollama_generation_options.cpp` へ移動。通常の Ollama generate と all-options/help の group 順は既存通り。差分 build では schema TU と共通 builder TU を compile し app link 成功。全 `ParseCommandLine.*` と help filter は CTest 1/1（2.22 s）、CLI option inventory は359 option・288 direct Config binding・597 GTest references の照合に成功。最新 clean full build `20261210m` はこの split より前の Asset/vLLM 変更までを含む。翻訳単位ごとの compile-time 比較は未計測。

### Stable Diffusion API option schema の差分分割（2026-12-10）

Stable Diffusion connection と request/stream/WebSocket/Gradio option definitions および route scope を `command_line_stable_diffusion_api_options.cpp` に移動。共有 HTTP headers group の挿入位置と all-options group order は維持。差分 build では schema TU と共通 builder TU を compile し app link 成功。全 `ParseCommandLine.*` と help filter が CTest 1/1（2.23 s）成功。CLI option inventory は359 options・288 direct bindings・597 recognized GTest references の一致を確認。最新 clean full build `20261210m` の後に行った分割のため、今回の Stable Diffusion API TU はその full build には含まれない。compile-time の TU 単体比較は未測定。

### vLLM server response validation split and fresh Release build（2026-12-10）

`llm_vllm_server_api.cpp` delegates response schema/status checks and Omni stage ID/ACK validation to `llm_vllm_server_validation.cpp` through a private declaration header that forward-declares `Config`. Incremental compilation and app link succeeded; `llm_backend_parameters.executes_vllm_omni_sleep_and_wakeup_with_ack_validation` passed CTest 1/1 (0.41 s). A fresh tree, `build-profile-output/gcc-refactor-full-20261210n`, then compiled all production translation units and linked `hermit.exe` successfully on Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `--parallel 7`. CTest was not run in the clean tree. The full build includes the recent Ollama, Stable Diffusion API option, and vLLM response-validation splits. Per-TU compile-time comparison was not measured.

### CLI video/session option schema splits（2026-12-10）

Moved vLLM-Omni video job/upload/body/stream options and their route selection into `command_line_vllm_video_options.cpp`; moved llama.cpp slot-cache, resumable-stream, and realtime-speech options into `command_line_llamacpp_session_options.cpp`. Their private headers forward-declare `Config` and `options_description`, keeping Boost.Program_options definitions out of consumer headers. Incremental builds compiled each new TU and `command_line_options.cpp`, then linked the app. Video parser/CLI tests passed CTest 1/1 (0.25 s); llama.cpp slot, stream, and realtime parser plus slot/stream loopback cases passed CTest 1/1 (0.28 s). The CLI inventory matched 359 options, 288 direct Config bindings, and 597 recognized GTest references after each split. The fresh tree `gcc-refactor-full-20261210o` then completed production build and app link on Windows x64 / MSYS2 GCC 16.2.0 / `-O1 -DNDEBUG -pipe` / `--parallel 7` with ccache enabled; CTest was not run in that tree. Per-TU compile-time comparisons were not measured.

### Runtime CLI dispatcher split（2026-12-10）

Moved `ExceptionSafeMain` and its 162-mode HTTP command dispatch from `iteration.cpp` to `runtime_main.cpp`, reducing `iteration.cpp` from approximately 69 KiB to 11 KiB. The first incremental compile identified missing direct Nowide stream and local backend predicate declarations; those were added. The corrected incremental build and link succeeded, the dispatch coverage gate reported all 162 HTTP modes covered, and the complete `hermit_test_core` suite passed CTest 1/1 (26.08 s). Fresh full build `gcc-refactor-full-20261210q` later included this split and linked the production app successfully. Per-TU compile-time comparison was not measured.

### ComfyUI option schema split（2026-12-10）

Moved ComfyUI connection, generation, HTTP/WebSocket, asset/model, and userdata option groups plus action-specific registration into `command_line_comfyui_options.cpp`. Its internal header forward-declares `Config` and `options_description`; shared HTTP-header placement and all-options order remain at the former registration point. The first filtered integration run exposed a copied option-name/default mismatch and reached CTest's 300-second timeout; source/test comparison restored `--comfyui-host` with its `localhost` default. The corrected differential build linked successfully, all 34 ComfyUI parser/CLI cases passed CTest 1/1 (5.10 s), and inventory verification matched 359 options, 288 direct Config bindings, and 597 GTest references. Fresh full build `gcc-refactor-full-20261210q` later included this split and linked successfully. Per-TU compile-time comparison was not measured.

### Backend generation option schema splits（2026-12-10）

Moved Stable Diffusion WebUI txt2img/img2img plus Style-Bert-VITS2 generation/output/editor groups to `command_line_generation_backend_options.cpp`, then moved Text Generation Web UI and KoboldCpp generation groups to `command_line_legacy_generation_options.cpp`. Both private headers forward-declare `Config` and `options_description`. Removing the TG/KoboldCpp blocks also let `command_line_options.cpp` drop the now-local Boost.Algorithm dependency and sampler priority vector. Incremental builds linked successfully. Stable Diffusion/Style-Bert parser cases passed CTest 1/1 (0.21 s); TG Web UI/KoboldCpp parser cases passed CTest 1/1 (0.40 s). The inventory remains at 359 options, 288 direct Config bindings, and 597 recognized GTest references. Fresh full build `gcc-refactor-full-20261210q` included both new schema TUs and linked successfully. Per-TU compile-time comparisons were not measured.

### CLI help renderer split（2026-12-10）

Moved the static usage guide and dynamic `options_description` output into `command_line_help.cpp`. Its internal header forward-declares `options_description`. Differential production build/link succeeded and the canonical-name and scoped-help parser cases passed CTest 1/1 (0.12 s). A clean full build after this split remains pending.

### KoboldCpp image API split（2026-12-10）

Moved KoboldCpp image generation/edit/interrogation/progress/results/upscale implementation and private response decoders out of `llm_image_api.cpp` into `llm_koboldcpp_image_api.cpp`. The vLLM-Omni multi-image generation TU now retains only its own transport, JSON, and image validation dependencies. Incremental build/link succeeded after restoring the `internal::` qualification for a shared JSON-content-type helper. KoboldCpp image backend cases passed CTest 1/1 (0.51 s), and corresponding CLI loopback cases passed CTest 1/1 (0.96 s). A clean full build after this split remains pending.

### vLLM task API split（2026-12-10）

Moved vLLM batch chat, rerank, pooling, classification, score/generative-score, and token generation/streaming operations to `llm_vllm_task_api.cpp`; llama.cpp rerank and KoboldCpp JSON-to-grammar remain in `llm_task_api.cpp`. Differential build/link succeeded after retaining a local model-override helper for llama.cpp. All vLLM backend-filtered cases passed CTest 1/1 (0.54 s), and five CLI loopback task mappings passed CTest 1/1 (0.35 s). A clean full build after this split remains pending.

### CLI help, KoboldCpp image, and vLLM task splits: clean Release build（2026-12-10）

Fresh build tree `build-profile-output/gcc-refactor-full-20261210r` completed the production build and linked `hermit.exe` after the CLI help renderer, KoboldCpp image API, and vLLM task API splits. The project launcher applied its seven-job cap; `hermit.exe` and `libhermit_core.a` were present at completion. Focused parser/backend/loopback checks for each split are recorded above. CTest was not run in the fresh tree. This run's exact wall time and ccache state were not retained, and per-translation-unit compile-time comparisons remain unmeasured.
# Git 基準版との翻訳単位比較

2026-12-27 に依存整理前の `458e54d` と現行を同じ GCC flags で交互に3回測定しました。`iteration.cpp` は基準 5.95 / 6.77 / 5.96 秒、現行 5.74 / 6.00 / 5.83 秒でした。`llm.cpp` は基準 8.00 / 8.01 / 7.99 秒、現行 8.35 / 8.63 / 7.82 秒でした。中央値はそれぞれ 5.96 → 5.83 秒、8.00 → 8.35 秒です。翻訳単位全体の変更を含むため、header 整理単独の効果や全体 build の高速化率は確定できません。

同日の cache 無効の単回測定は `lru.cpp` 2.49 秒・377331712 bytes、`log.cpp` 6.68 秒・1072013312 bytes、`parser.cpp` 12.13 秒・1583906816 bytes でした。メモリは子プロセスを含む単一プロセスの最大 working set です。

Windows x64/MSYS2/GCC の `scripts/compare-header-builds.ps1` は Git の指定 revision の Hermit source を一時展開し、現行の CMake flags と同じ依存 header で単一翻訳単位を compile します。例として `-Source Hermit/iteration.cpp` を指定できます。測定後に一時展開と object を削除します。

HEAD と作業ツリーを交互に3回測定しました。`iteration.cpp` の基準版は 5.96 / 5.78 / 5.82 秒、現行版は 5.79 / 5.77 / 5.68 秒でした。`llm.cpp` の基準版は 7.86 / 11.35 / 13.82 秒、現行版は 7.61 / 7.52 / 7.94 秒でした。直接 GCC を起動し、並列 build と cache は使用していません。source 全体の変更を含み、基準版の測定にも大きなばらつきがあるため header 変更だけの短縮率は確定できません。

## CLI startup measurement

Windows x64/MSYS2/GCC の既存 build-network で `scripts/measure-startup.ps1 -Runs 21` を実行しました。ウォームアップ後の `--help` 起動、出力回収、終了を含む経過時間は最小 35.57 ms、中央値 40.98 ms、最大 54.70 ms でした。実行ファイルは 9,096,192 bytes でした。プロセス起動と PowerShell の計測処理を含み、モデル推論時間は含みません。

現行 build-network を再ビルドして同じ手順を実行した結果は最小 26.94 ms、中央値 27.95 ms、最大 35.18 ms、実行ファイル 9,183,232 bytes でした。ビルド内容と測定時の負荷が異なるため、差を特定の変更による高速化率とは解釈しません。

## 現行 production の clean build

Windows x64/MSYS2/GCC の新規 tree で `CCACHE_DISABLE=1` を指定し、Release `-O1 -DNDEBUG -pipe` を完全ビルドしました。153.31 秒、compile 133 件、link 3 件で成功しました。CLI は 9,183,232 bytes、DLL は 7,568,896 bytes でした。構成と起動を含む時間で、CTest はこの build tree では実行していません。
