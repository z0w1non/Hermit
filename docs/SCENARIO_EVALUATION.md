# 利用シナリオの比較評価

## 比較条件

Windows x64 で同じ loopback HTTP fixture、同じモデル ID と入力を使います。モデル一覧、chat、streaming chat を Ollama と llama.cpp で比較します。直接 HTTP は Node.js の fetch を使います。Hermit は各操作で CLI を起動します。

成功時は一覧の ID と chat の本文を確認します。streaming は本文の連結と終端を確認します。HTTP 503 と不正 JSON・SSE をそれぞれ再現し、対象 route への送信が1回であることを確認します。chat の role と本文も照合します。2 backend、3操作、2方式、3条件の計36実行です。

比較結果の `transport_success` は CLI の終了成功または直接 HTTP の 2xx を表します。`valid_result` は期待した内容を取得できたかを表します。不正 JSON ではモデル一覧の CLI は失敗します。chat の非 streaming 出力は原文を返すため、終了成功だけでは JSON の妥当性を判断できません。直接 HTTP でも 2xx と内容の妥当性を分けて確認します。streaming の不正イベントは CLI が拒否します。

## 再現

Windows の project launcher で build した後、Hermit の runtime DLL を読み込める環境で次を実行します。

```powershell
node tools/compare_hermit_scenarios.cjs .\build-network\hermit.exe
node tools/compare_media_workflow.cjs .\build-network\hermit.exe .\.tools\live-backends
node tools/compare_sdk_scenario.cjs .\build-network\library-package-test\consumer\hermit_execute_example.exe .\build-network\hermit_library.dll .\.tools\live-backends
```

最初の command は JSON に backend、操作、方式、成功・失敗条件、対象 route の呼出し数、経過時間を出力します。2番目は一時 directory に画像・音声を保存し、text の出力を両方の生成へ渡します。音声の503を再現し、画像を再生成せず音声だけ再実行します。合成ファイルの byte 一致と送信順序を検査し、終了時に作成した一時 directory を削除します。

3番目は package test で生成した C++ consumer を使い、SDK と直接 HTTP のモデル一覧と503時の失敗を照合します。

回帰 test は `HERMIT_TEST_EXECUTABLE` に実行ファイル、`HERMIT_TEST_TEMP_DIRECTORY` に一時出力先の親 directory を設定して `node --test tools/test_compare_hermit_scenarios.cjs tools/test_compare_media_workflow.cjs` で実行します。SDK test はさらに `HERMIT_TEST_SDK_EXAMPLE` と `HERMIT_TEST_DLL` を設定し、`tools/test_compare_sdk_scenario.cjs` を指定します。

Windows package test は CLI、installed SDK consumer、DLL を用意し、上記の比較と SDK 反復呼出しの回帰を自動実行します。全体 test でも CLI を build します。単独の package test は CLI と DLL を build してから配布例を構成します。

## 実装量の比較

backend 切り替えの直接 HTTP 例は [backend_switch_direct.cjs](../tools/examples/backend_switch_direct.cjs) です。Ollama と llama.cpp の一覧経路・応答形式を切り替え、同一の chat 入力を送ります。`node tools/examples/backend_switch_direct.cjs <backend> <base-url> <model> <prompt>` で実行できます。切替時の送信内容とモデル不在時の停止は比較回帰で確認します。

対応する [Hermit PowerShell 例](../tools/examples/backend_switch_hermit.ps1) は `./tools/examples/backend_switch_hermit.ps1 -Backend <backend> -Model <model> -Prompt <prompt>` で実行します。必要なら `-BackendHost` と `-Port` を指定します。両方式とも一覧取得後に指定モデルの chat を1回呼び、モデル不在時は生成しません。Windows package 回帰で両 backend の経路と入力、停止条件を確認しました。PowerShell と JavaScript の実装量は言語と出力処理が異なるため、そのまま開発時間には換算しません。

`node tools/measure_backend_switch_lines.cjs` の空行・単独コメントを除く集計は Hermit PowerShell 29行、直接 HTTP 30行です。接続先、引数検査、一覧確認、応答検査を含みます。実装時間と保守費用は測定していません。

制作工程の直接 HTTP 側は [独立した実行例](../tools/examples/media_workflow_direct.cjs) にまとめ、比較 tool も同じ関数を使用します。Node.js の fetch と標準 file API で text、画像、音声を順に取得し、既存 file を上書きしません。音声失敗時は保存済み画像を保持します。再開時は保存済み text を使って audio 関数だけを呼び出します。Hermit 側の同じ復旧順序と loopback で照合します。実装時間と保守費用はこの比較では測定できていません。

実行例は `node tools/examples/media_workflow_direct.cjs generate <llama-url> <diffusion-url> <voice-url> <model> <prompt> <text-file> <image-file> <audio-file>` で開始します。音声だけ再開する場合は `node tools/examples/media_workflow_direct.cjs audio <voice-url> <text-file> <audio-file>` を使います。text-file は保存済みの説明文を指定します。CLI の失敗時は途中の生成物を確認してください。

対応する [Hermit PowerShell 例](../tools/examples/media_workflow_hermit.ps1) も生成と音声再開を提供します。`node tools/measure_media_example_lines.cjs` による空行・単独コメントを除く集計は PowerShell 43行、直接 HTTP の JavaScript 75行です。短いチュートリアルの生成7行・再開3行には引数検査や出力保護を含みません。言語と責務の差があるため、この差を開発時間の削減率とは扱いません。両例の loopback 再開を回帰検証します。

生成文に `{{datetime}}` が含まれる場合も検証します。Hermit 側は macro を無効にして、画像・音声へ元の文字列を渡します。直接 HTTP 側と送信内容を照合します。

`compare_media_workflow.cjs` は各方式の実際の受信要求から text 1回、image 1回、audio 2回を集計します。`recovery_ms` は503確認後から音声の再取得完了までの経過時間です。Windows では PowerShell 例の復旧も別行で報告します。利用者が障害原因を調べた時間は含みません。

Windows x64 の loopback 単回測定では、復旧は Hermit CLI 呼出し32.31 ms、直接 HTTP 3.45 ms、Hermit PowerShell 例506.72 ms でした。いずれも画像の再生成は0回でした。PowerShell の起動を含む範囲が異なるため、実運用の復旧時間や開発時間の差はこの値から推定できません。保存済み文章の空白・改行も送信時に保持します。Windows の Hermit text file は text mode の改行変換を受けます。

Ollama のモデル一覧について、[直接 HTTP の例](../tools/examples/list_ollama_models_direct.cjs) と [C++ quickstart](DLL_QUICKSTART.md) のコードを比較しました。空行と単独コメント行を除く行数はそれぞれ18行と26行です。HTTP 例は Node.js の組込み fetch、C++ 例は Hermit header と Boost の依存、DLL の配置を必要とします。言語とエラー処理が異なるため、行数だけで開発時間や保守負担は推定できません。直接 HTTP 例の正常・503・不正応答は `tools/test_direct_models_example.cjs` で確認します。

## 解釈

この測定はローカルの合成応答を対象とします。CLI・consumer 起動と Node.js fetch の初回接続費用を含みます。単回の経過時間からモデル速度や実環境での優劣は判定できません。制作工程では各段階の呼出し数と復旧順序を確認しました。直接 HTTP の実装時間と保守負担は未測定です。実モデルの品質と費用も未測定です。

## 実モデルでの比較

`scripts/compare-live-llama.ps1` と `scripts/compare-live-ollama.ps1` は既存の隔離モデルを使用し、loopback server を起動して終了時に停止します。両方式に同じ chat 入力、temperature 0、最大16 token を指定します。各方式の warmup 1回を分離し、3回ずつ交互に測定します。本文の存在と経過時間を確認し、生成内容は記録しません。

| backend | Hermit の経過時間 | 直接 HTTP の経過時間 | 条件 |
| --- | --- | --- | --- |
| llama.cpp b13603 | 93.81 / 95.83 / 88.99 ms | 55.83 / 53.51 / 54.34 ms | CPU、Qwen Coder 0.5B、warmup 113.22 / 198.91 ms |
| Ollama 0.40.24 | 82.97 / 81.44 / 81.64 ms | 50.15 / 50.83 / 48.10 ms | Qwen3 0.6B、warmup 97.39 / 2062.83 ms |

測定値は各方式の実行順です。warmup 欄は Hermit、直接 HTTP の順です。Ollama の直接 HTTP の warmup はモデルロードを含みます。品質の同等性、開発時間、保守費用はこの測定では確認していません。

両 script に `-Stream` を指定すると streaming を比較できます。最大128 token、temperature 0 を両方式に指定し、Ollama では reasoning_effort を none にします。本文、finish_reason、DONE を確認し、warmup と3回の測定を分けます。生成内容は記録しません。

`first_content_ms` は呼出し開始から最初の非空 content を含む完全な SSE frame を受信するまでの時間です。Hermit は子 process の stdout、直接 HTTP は response body の受信時点で測定します。role のみの frame は数えません。プロセス起動や stdout buffering の影響を含みます。

遅延を制御した loopback では、CLI が server の終端送信前に本文を出力することを確認します。途中切断では部分出力が残り、終了状態は1になります。実行側は終了状態を確認してから結果を確定してください。

| backend | Hermit 初回本文 | 直接 HTTP 初回本文 |
| --- | --- | --- |
| llama.cpp b13603 | 48.37 / 46.75 / 45.99 ms | 18.78 / 20.73 / 18.83 ms |
| Ollama 0.40.24 | 40.87 / 38.73 / 37.92 ms | 14.63 / 15.43 / 13.27 ms |

| backend | Hermit の経過時間 | 直接 HTTP の経過時間 | 条件 |
| --- | --- | --- | --- |
| llama.cpp b13603 | 74.08 / 74.17 / 72.42 ms | 46.26 / 48.48 / 45.05 ms | CPU、Qwen Coder 0.5B、warmup 79.43 / 196.70 ms |
| Ollama 0.40.24 | 65.07 / 64.79 / 65.28 ms | 36.51 / 37.62 / 35.30 ms | Qwen3 0.6B、warmup 68.91 / 2095.64 ms |

## 評価と採否

- 両 backend の chat は共通の CLI 引数と同一 JSON で切り替えられました。接続先と model ID の設定は backend ごとに必要です。
- 測定した chat では Hermit の経過時間が長くなりました。CLI 起動を含む測定であり、server の生成速度の差は推定できません。常駐 consumer の比較は「SDK の反復呼出し」に記録しました。
- 合成応答では streaming の終端と失敗時の単一送信を確認しました。制作工程では保存済み画像を保持して音声のみ再実行できました。再実行の編成は呼出し側が担当します。
- 現時点で自動再送や backend 自動切替は追加しません。生成済み処理の重複を避け、失敗した工程を明示的に再実行できます。実装時間や保守負担の優劣は追加の比較が必要です。

## CLI の利用開始

help の先頭にモデル一覧、生成、保存、backend 切り替えの基本例を追加しました。詳細 option は従来どおり command と backend に応じて表示します。基本例が詳細一覧より先に現れることを CLI 回帰で検査します。切り替えと制作工程の手順は [backend 切り替え](WORKFLOW_TUTORIAL.md) と [画像・音声の連携](MEDIA_WORKFLOW_TUTORIAL.md) にまとめました。

Stable Diffusion の negative prompt は inline が空の場合に既定の file を読みます。既存利用への影響と明示空文字列の意味が変わるため、現段階では既定動作を変更していません。未指定時の空文字列送信を採用するには公開契約の判断が必要です。

既定 file がない場合の runtime status 1 と path を含まない診断を CLI 回帰で確認しました。現行動作で画像生成を試す際は、negative prompt を inline で指定するか、対応する file を用意します。file 指定と inline の優先順位は [技術仕様書](SPECIFICATION.md) に従います。

画像生成失敗からの再開も両実行例に追加しました。保存済み文章の再利用、失敗時の未出力、既存画像の上書き拒否を package の loopback 回帰で確認します。再開では文章生成と音声生成を呼び出しません。

`scripts/compare-live-media.ps1` は隔離した llama.cpp、Stable Diffusion WebUI、Style-Bert-VITS2 を起動し、直接 HTTP と Hermit PowerShell の制作工程を順に実行します。既存モデルの照合後に loopback のみで接続し、一時成果物と server を終了時に片付けます。画像は両方式で 256×256、2 steps を指定します。長時間生成に対応するため直接 HTTP 例は Node.js の HTTP transport を使用します。

Windows x64 の単回実測で直接 HTTP は 10232.28 ms、Hermit PowerShell は 9347.92 ms でした。文章・PNG・WAV の生成を確認しました。生成文と成果物のサイズは異なり、品質や速度の優劣をこの一回から判断できません。モデル起動時間は含みません。

制作例は履歴を保存しない chat API を使い、取得した文章を新規ファイルへ保存します。直接 HTTP 例では途中切断、不正 JSON、PNG・WAV の署名不一致を保存前に拒否します。署名の確認はファイル全体の妥当性を保証しません。Windows package で保存済み文章の保持と復旧を確認します。

再実測では Style-Bert-VITS2 の既定の100文字制限を超える生成文が HTTP 422 となりました。比較用 prompt を短い文の指定に変更し、直接 HTTP 7791 ms、Hermit PowerShell 7152.56 ms で両方式の成果物を確認しました。生成文は一致せず、速度の優劣は判断できません。利用者の server では設定された入力上限を確認してください。

## 一覧確認を含む実環境の切り替え

`scripts/compare-live-llama.ps1 -SwitchWorkflow` と `scripts/compare-live-ollama.ps1 -SwitchWorkflow` は隔離 server を起動し、配布例の一覧確認と chat を直接 HTTP の例と比較します。各方式で warmup 1回、交互順で3回測定します。PowerShell と CLI の起動、一覧取得、生成を含みます。

Windows x64 の今回の測定では llama.cpp の Hermit が 562.48 / 576.69 / 565.27 ms、直接 HTTP が 90.39 / 49.94 / 34.07 ms でした。Ollama はそれぞれ 1163.30 / 1274.03 / 850.80 ms、662.96 / 573.46 / 581.83 ms でした。モデルと server が異なるため backend 間の速度比較には使えません。実装時間と保守費用は未測定です。

## SDK の反復呼出し

`library/examples/repeated_models.cpp` は同じ Library instance からモデル一覧を4回取得する配布例です。package test 後に `tools/compare_repeated_sdk.cjs` へ installed consumer、DLL、CLI の path を渡すと、同じ loopback 応答で SDK・CLI・直接 HTTP を比較します。

今回の各呼出し時間は SDK が 6.87 / 2.13 / 1.81 / 1.39 ms、CLI が 47.02 / 32.23 / 33.11 / 33.28 ms、直接 HTTP が 30.23 / 3.05 / 1.19 / 1.05 ms でした。SDK の各値は関数呼出しのみ、CLI は起動を含みます。SDK consumer の起動を含む総時間も tool が出力します。単回の結果であり、接続再利用や実モデル性能を保証しません。

## エージェントの操作選択

配布物の `examples/validate_request.cjs` は標準入力の要求を検証し、操作索引から副作用と再試行時の案内を出力します。検証後の通信は行いません。正常、未知の操作、破損・重複キーの JSON を package test で確認します。終了状態と操作後の扱いは [SDK ガイド](../library/SDK_GUIDE.md) を参照してください。
