# Backend 統合の開発手順

改善の実施順と受入条件は [開発計画](DEVELOPMENT_PLAN.md#完了計画-backend-統合契約と検証の改善) を参照します。以下は現行の手順です。

## 操作を追加・更新するとき

1. 公式 API の版、route、入力・応答、streaming、既定値、認証と model 固有条件を確認します。既存の [API 台帳](BACKEND_WEB_API_COVERAGE.md) と [option 台帳](CLI_OPTION_INVENTORY.md) に根拠を対応させます。
2. 同じ意味と適用範囲の設定だけを共有します。省略が server default を意味する field は送信しません。競合や情報損失を検出できる入力を用意します。
3. テキスト backend の名前・port・既定 route は `Hermit/text_backend_catalog.hpp` を確認します。固有の request/response は担当 handler に実装し、CLI/INI の適用範囲と runtime dispatch を確認します。
4. `test/core/fixtures/backend-contracts.json` の合成例と注入 executor を参考に、送信内容、応答、失敗を検証します。streaming は分割、終端、途中切断を確認します。非対称な変換に往復一致を要求しません。
5. 変更パスを `scripts/suggest-affected-tests.ps1 -Paths <path>,<path>` に渡し、提示された対象と [テスト手順](TESTING.md) を照合します。未知のパスは全体テストを推奨します。CLI/API 台帳と [利用仕様](SPECIFICATION.md) を同期します。

## 上流変更と障害の調査

ローカルに保存した OpenAPI JSON は `scripts/compare-backend-schema.ps1 -Previous <old.json> -Current <new.json>` で比較できます。`-Coverage docs/BACKEND_WEB_API_COVERAGE.md` を加えると route を含む台帳行の候補を表示します。共通 schema の変更は route を特定できないため、参照元を別途確認します。配列の順序変更も差分として表示します。

再現入力は合成データを優先します。`scripts/minimize-contract-json.ps1 -Path <input.json> -Keep <field>,<field>` は指定 field のみ抽出します。-SyntheticValues を指定すると値を型に応じた合成値へ置換します。キー名は保持するため、機密情報や利用者データが残っていないことを確認し、実入力を Git 管理へ追加しません。

`scripts/new-backend-reproduction.ps1 -InputFile <input.json> -Backend <name> -Operation <name>` は許可した field 名と型だけを使い、値を合成した記録を stdout に出します。配列は先頭3件、深さは8階層までです。未登録 field や値の意味は保持しないため、再現性は別途確認し、必要な固有 field は手書きの合成例で補います。`-SelfTest` は秘密値の混入と構造の保持を確認します。

`scripts/check-backend-contract-fixtures.ps1` は固定例の出典、確認日、操作、入出力のメタデータを検査します。`-SelfTest` は不正な例の拒否を確認します。`source_revision` は取得できた Git commit を記録します。wiki の値は wiki repository の snapshot です。可変 URL の資料は上流更新時に根拠を再確認します。schema 比較の候補には台帳の ID、backend、実装・テスト欄を表示します。共通 schema や未登録 route は手動確認します。

## 効果の測定

`scripts/measure-backend-change.ps1 -Base <revision>` は作業ツリーと指定 revision の差分を分類し、代表 source の backend 名参照数を比較します。参照数は固有処理も含みます。工数や再コンパイル時間の代用にはせず、同じ操作・build tree・target・並列数で差分 build/test の時間を別途測定します。

`scripts/measure-backend-validation.ps1` は Windows launcher で対象テストを実行し、経過時間と core の再生成 object 数を表示します。既存 build tree の再実行は増分作業がない場合もあるため、変更内容と build 条件を併記します。

`scripts/compare-backend-compile.ps1 -Base HEAD -Source Hermit/llm_embedding_api.cpp -Rounds 2` は Git archive と現行 source の同じ TU を同一 GCC flags で交互にコンパイルします。単独 TU の計測であり、全体 build の時間や cache 効果を表しません。

`scripts/compare-backend-build.ps1 -Base HEAD` は archive と現行 source をそれぞれ新しい build tree で構成し、ccache を無効にして全 test まで計測します。baseline から順に実行するため、OS の file cache や実行時負荷の差は残ります。比較専用 tree は終了時に削除します。

`-RecompileSource Hermit/<source>.cpp` は対象 source の更新時刻を一時的に変更して再コンパイルを測り、終了時に元へ戻します。並行 build 中は使用しません。`scripts/compare-toolchain-packages.ps1 -Previous <old-packages.txt> -Current <new-packages.txt> -BuildDirectory build-network` は版差分と現行 GCC 依存ファイルから影響 TU 候補を表示します。build tool、runtime DLL、license の影響は別途確認します。

`scripts/compare-backend-registration.ps1 -Base HEAD` は仮想 backend の登録 anchor をメモリ上で置換し、変更候補ファイル数を比較します。実装、option、資料、test の追加工数は含みません。anchor が変わった場合は対象 source を確認して更新します。

## 共通化の判断

schema からの型生成は、版固定された完全な schema が得られ、生成差分と保守費を手書き実装より抑えられる場合に再評価します。現在の代表契約は複数の guide と handler に分散しているため、全面的な型生成は採用していません。固定 fixture の field 削除・値変更で検証の感度を確認します。設定の出所は CLI/INI の明示状態と wire の省略をテストで確認し、機密値を記録する追跡機構は追加しません。

生成結果の測定値は scripts/compare-generation-results.ps1 -Previous <old.json> -Current <new.json> で比較できます。未報告値は null のまま比較し、実測条件は別途揃えます。-SelfTest でローカル検証できます。HTTP stream executor の `delivered_bytes` は consumer に渡した body の byte 数で、取消を返した chunk を含みます。HTTP header、圧縮前後の通信量、プロセスの peak memory は含みません。peak memory は外部計測が必要です。

Windows では `scripts/measure-stream-test-memory.ps1` が固定 buffer 境界テストのプロセス working set をサンプリングします。起動時のメモリを含み、短時間のピークを取り逃す可能性があります。実生成やネットワーク転送のメモリ使用量を示す値ではありません。
