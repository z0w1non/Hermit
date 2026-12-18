# Backend 統合の開発手順

改善の実施順と受入条件は [開発計画](DEVELOPMENT_PLAN.md#完了計画-backend-統合契約と検証の改善) を参照します。以下は現行の手順です。

追加の統合改善は [現行計画](DEVELOPMENT_PLAN.md#現行計画-backend-統合の拡張と互換性検証) で段階管理します。計画中の機能は検証ゲートを満たした後に本手順へ反映します。

## 操作を追加・更新するとき

1. 公式 API の版、route、入力・応答、streaming、既定値、認証と model 固有条件を確認します。既存の [API 台帳](BACKEND_WEB_API_COVERAGE.md) と [option 台帳](CLI_OPTION_INVENTORY.md) に根拠を対応させます。
2. 同じ意味と適用範囲の設定だけを共有します。省略が server default を意味する field は送信しません。競合や情報損失を検出できる入力を用意します。
3. テキスト backend の名前・port・既定 route は `Hermit/text_backend_catalog.hpp` を確認します。固有の request/response は担当 handler に実装し、CLI/INI の適用範囲と runtime dispatch を確認します。
4. `test/core/fixtures/backend-contracts.json` の合成例と注入 executor を参考に、送信内容、応答、失敗を検証します。streaming は分割、終端、途中切断を確認します。非対称な変換に往復一致を要求しません。
5. 変更パスを `scripts/suggest-affected-tests.ps1 -Paths <path>,<path>` に渡し、提示された対象と [テスト手順](TESTING.md) を照合します。未知のパスは全体テストを推奨します。CLI/API 台帳と [利用仕様](SPECIFICATION.md) を同期します。

## 上流変更と障害の調査

ローカルに保存した OpenAPI JSON は `scripts/compare-backend-schema.ps1 -Previous <old.json> -Current <new.json>` で比較できます。`-Coverage docs/BACKEND_WEB_API_COVERAGE.md` を加えると route を含む台帳行の候補を表示します。共通 schema は新旧両方のローカル `$ref` を推移的に追跡し、循環を停止します。文書ルートへの参照と直接変更された route を両方候補に含めます。外部参照・解決不能な参照・未対応の変更は手動確認します。配列の順序変更も差分として表示します。変更の分類は互換性レビューの候補です。

`scripts/compare-backend-replay.ps1 -Previous <old.json> -Current <new.json>` は合成 request/response の構造と値を比較し、変更 path と種類だけを表示します。`-IgnorePath` は指定した JSON pointer の部分木を除外します。`scripts/compare-generation-settings.ps1` は OpenAI と Ollama の明示的な共通設定を比較します。各入力に `-PreviousFormat` と `-CurrentFormat` を指定します。変換不能な設定名も表示します。数値の一致は model の生成結果の一致を保証しません。いずれも `-SelfTest` で検証できます。

`max_completion_tokens` は reasoning token を含む場合があるため、他形式との値一致は `conditional` と報告します。両 token limit field の併記は未変換として報告します。

同 script の `-CheckRoundTrip -InputFile <request.json> -Format openai|ollama` は共通設定を反対形式へ変換して戻し、元の設定と比較します。本文や provider 固有 field は変換対象外です。変換不能な設定は名前だけを報告します。stop の単一文字列と配列は同じ停止列として比較し、JSON 表記そのものの復元は保証しません。実際の request は送信しません。

往復の対象は Hermit の共通 CLI 値域に収まる temperature、top_p、seed、生成 token 上限、frequency/presence penalty、stop です。上流固有の値や範囲外の値は変換不能として報告します。OpenAI の max_tokens と Ollama の num_predict を対応付けます。max_completion_tokens は reasoning token を含み得るため、往復時は `conditional-unconverted` と報告して変換しません。Responses の上限も対象外です。

ファイル入力は重複キーを拒否し、PowerShell の JSON 変換で値が変わる場合は比較を中止します。生成 token 上限は CLI の 32 bit 整数範囲で判定します。停止文字列は Unicode のコード単位で比較し、明示した null の `options` は不正として拒否します。

`scripts/inspect-backend-capabilities.ps1 -Schema <openapi.json> -Route <path> -Method <verb>` は保存済み schema の route の記載と版を確認します。未記載は unknown とし、完全な schema と確認できた場合だけ `-CompleteSchema` を指定します。model、起動 flag、認証、拡張機能による実行可否は別途確認します。自動接続は行いません。

JSON の重複キーと不正な構文は拒否します。path item に未解決の `$ref` があり、対象 method が直接記載されていない場合は、完全 schema の指定時も unknown とします。

path または operation が object でない場合は `invalid-schema` とします。HTTP method の入力は小文字へ正規化し、JSON field と route は大小文字を区別します。

`scripts/inspect-structured-output.ps1 -Request <request.json> -Format responses|chat|ollama` は保存済み request の構造化出力指定を分類します。Responses の `text.format`、Chat Completions の `response_format`、Ollama の `format` を確認し、schema 名・本体・strict の型と tool 選択の不足を報告します。重複 JSON キーと変換で値が変わる入力は拒否します。schema の全制約、model 対応、生成結果の適合性は検証しません。値は出力せず、`-SelfTest` で合成例を確認できます。[OpenAI](https://developers.openai.com/api/docs/guides/structured-outputs) と [Ollama](https://docs.ollama.com/capabilities/structured-outputs) の形式を参照します。

`scripts/check-backend-removal.ps1 -Backend <name>` は source・test・資料に残る名前と行番号を表示します。履歴や否定テストも該当するため、削除候補は個別に確認します。`-Paths` で対象を限定できます。

再現入力は合成データを優先します。`scripts/minimize-contract-json.ps1 -Path <input.json> -Keep <field>,<field>` は指定 field のみ抽出します。-SyntheticValues を指定すると値を型に応じた合成値へ置換します。キー名は保持するため、機密情報や利用者データが残っていないことを確認し、実入力を Git 管理へ追加しません。

`scripts/new-backend-reproduction.ps1 -InputFile <input.json> -Backend <name> -Operation <name>` は許可した field 名と型だけを使い、値を合成した記録を stdout に出します。配列は先頭3件、深さは8階層までです。未登録 field や値の意味は保持しないため、再現性は別途確認し、必要な固有 field は手書きの合成例で補います。`-SelfTest` は秘密値の混入と構造の保持を確認します。

`scripts/check-backend-contract-fixtures.ps1` は固定例の出典、確認日、操作、入出力のメタデータを検査します。`-SelfTest` は不正な例の拒否を確認します。`source_revision` は取得できた Git commit を記録します。wiki の値は wiki repository の snapshot です。可変 URL の資料は上流更新時に根拠を再確認します。schema 比較の候補には台帳の ID、backend、実装・テスト欄を表示します。未登録 route は手動確認します。

## 効果の測定

`scripts/measure-backend-change.ps1 -Base <revision>` は作業ツリーと指定 revision の差分を分類し、代表 source の backend 名参照数を比較します。参照数は固有処理も含みます。工数や再コンパイル時間の代用にはせず、同じ操作・build tree・target・並列数で差分 build/test の時間を別途測定します。

`-Operation generation|embedding|management` は代表 source の変更数を操作別に表示します。`-BuildDirectory build-network` を加えると GCC の記録から共有 header の依存 TU 数を表示します。代表 source の選択は全変更箇所の網羅や追加工数を保証しません。

`scripts/measure-backend-validation.ps1` は Windows launcher で対象テストを実行し、経過時間と core の再生成 object 数を表示します。既存 build tree の再実行は増分作業がない場合もあるため、変更内容と build 条件を併記します。

`scripts/compare-option-contracts.ps1` は JSON object の field 順序を無視し、配列順序、null、欠測を区別します。値は表示せず変更された契約の項目を示します。

比較はキーの大小文字と十進数値を厳密に扱い、重複キーを拒否します。数値の表記だけが異なる場合は同値として扱います。

`scripts/compare-backend-compile.ps1 -Base HEAD -Source Hermit/llm_embedding_api.cpp -Rounds 2` は Git archive と現行 source の同じ TU を同一 GCC flags で交互にコンパイルします。単独 TU の計測であり、全体 build の時間や cache 効果を表しません。

`scripts/compare-backend-build.ps1 -Base HEAD` は archive と現行 source をそれぞれ新しい build tree で構成し、ccache を無効にして全 test まで計測します。baseline から順に実行するため、OS の file cache や実行時負荷の差は残ります。比較専用 tree は終了時に削除します。

`-RecompileSource Hermit/<source>.cpp` は対象 source の更新時刻を一時的に変更して再コンパイルを測り、終了時に元へ戻します。並行 build 中は使用しません。`scripts/compare-toolchain-packages.ps1 -Previous <old-packages.txt> -Current <new-packages.txt> -BuildDirectory build-network` は版差分と現行 GCC 依存ファイルから影響 TU 候補を表示します。build tool、runtime DLL、license の影響は別途確認します。

`scripts/compare-backend-registration.ps1 -Base HEAD` は仮想 backend の登録 anchor をメモリ上で置換し、変更候補ファイル数を比較します。実装、option、資料、test の追加工数は含みません。anchor が変わった場合は対象 source を確認して更新します。

`scripts/measure-backend-dependencies.ps1 -Header <name.hpp>` は現行 GCC 依存ファイルから対象 TU を表示します。直近の build に存在しない依存と他 platform の TU は含みません。

## 共通化の判断

一覧取得は各 command が指定された1ページを取得します。ComfyUI asset list は `limit`、`offset`、`after` を query に渡し、応答の `has_more` と任意の `next_cursor` を保持します。自動巡回は行わず、空ページや cursor の重複で追加通信を開始しません。複数ページの順序や snapshot の一貫性は server の契約に依存します。自動巡回を追加する場合は cursor の重複、上限、途中失敗を別途検証します。

失敗分類の retry advice は idempotent かつ未送信の場合に限る参考情報です。認証失敗と入力不正は再試行対象にしません。現在の HTTP executor は分類に基づく自動再送を行いません。送信済みか不明な場合も再送しない方針です。

schema からの型生成は、版固定された完全な schema が得られ、生成差分と保守費を手書き実装より抑えられる場合に再評価します。現在の代表契約は複数の guide と handler に分散しているため、全面的な型生成は採用していません。固定 fixture の field 削除・値変更で検証の感度を確認します。設定の出所は CLI/INI の明示状態と wire の省略をテストで確認し、機密値を記録する追跡機構は追加しません。

生成結果の測定値は scripts/compare-generation-results.ps1 -Previous <old.json> -Current <new.json> で比較できます。未報告値は null のまま比較し、実測条件は別途揃えます。-SelfTest でローカル検証できます。HTTP stream executor の `delivered_bytes` は consumer に渡した body の byte 数で、取消を返した chunk を含みます。HTTP header、圧縮前後の通信量、プロセスの peak memory は含みません。peak memory は外部計測が必要です。

OpenAPI、埋め込み metadata、生成結果の比較は、重複 JSON キーと PowerShell の変換で値が変わる入力を拒否します。深い入れ子や高精度数値を含む入力は変換可能か確認してください。

`-CompareConditions` を指定すると backend、model、revision、版、seed、settings digest の一致・相違・不明を値を表示せず比較します。文字列条件は空でない文字列、seed は整数を要求し、不正な型と欠測は不明とします。欠測条件がある場合や全条件が一致する場合も、生成結果の再現性は保証しません。

`-DurationUnit nanoseconds|milliseconds|seconds` を指定すると報告された duration を millisecond に換算します。入力元の単位が異なる場合は `-PreviousDurationUnit` と `-CurrentDurationUnit` を両方指定します。単位は入力元の契約を確認して指定します。Ollama の duration は nanosecond です。timestamp は経過時間へ換算せず、欠測は null のまま保持します。

同じ指定で `eval_count` と `eval_duration` が揃う場合は評価 token 毎秒も比較します。duration がゼロまたは欠測なら速度は null です。総処理時間や絶対時刻を評価時間の代わりには使いません。

`-CompareUnixTimestamps` は `created_at` が Unix 秒の整数である入力に限り、UTC 時刻と時刻間の秒差を表示します。文字列形式の時刻は変換せず、この比較を指定した場合は拒否します。欠測時の差は null です。

生成結果 JSON の ISO 形式の文字列は文字列として保持します。PowerShell が日時へ暗黙変換して JSON の往復で値が変わる環境では、入力の読み取りを中止します。

`scripts/inspect-conversation-migration.ps1 -Messages <history.json> -Destination openai|ollama` は履歴の role、内容の欠落、multipart、tool ID と結果の対応、引数表現、未知 field を調べ、位置と確認理由を出力します。履歴を書き換えません。対象は代表的な chat message 形式です。Ollama の [Message と ToolCall 型](https://github.com/ollama/ollama/blob/main/api/types.go) は tool_call_id と id を保持できます。ID を持つ場合は結果との対応を検査し、ID のない Ollama の tool 結果は tool_name を確認します。tool 実行や backend 固有の添付変換の可否は別途確認します。`-CheckTextRoundTrip` は role と文字列 content だけの履歴について JSON の往復一致を確認します。backend の応答を含む往復を保証しません。`-CheckToolRoundTrip` は指定先と反対の形式を入力として、ID 付き tool call と文字列 content の代表部分集合を双方向変換し、JSON の意味上の一致を検査します。引数の object キー順と空白を正規化します。ID のない呼出し、未対応 field、曖昧な対応は変換不能とします。自己テストは `-SelfTest` で実行できます。

OpenAI Chat 宛ての multipart は [入力型](https://github.com/openai/openai-python/blob/main/src/openai/types/chat/chat_completion_content_part_param.py)と [assistant 型](https://github.com/openai/openai-python/blob/main/src/openai/types/chat/chat_completion_assistant_message_param.py)を基準に、role と text、image_url、input_audio、file、refusal の必須構造を検査します。未知型は未対応として報告します。URL・Base64 の実体、任意 field の全制約、model の対応能力は検証しません。

`scripts/compare-embedding-spaces.ps1 -Previous <old.json> -Current <new.json>` は backend、model、revision、dimensions、normalization、input_purpose の申告メタデータを比較します。次元一致だけでは互換と判定しません。全項目一致も互換性の証明にはなりません。相違がある場合は上流の契約を確認し、必要なら再 embedding を検討します。欠測は不明として扱い、値は出力しません。

Windows では `scripts/measure-stream-test-memory.ps1` が固定 buffer 境界テストのプロセス working set をサンプリングします。起動時のメモリを含み、短時間のピークを取り逃す可能性があります。実生成やネットワーク転送のメモリ使用量を示す値ではありません。

## 利用量の参考見積もり

`scripts/estimate-usage-cost.ps1 -Usage <usage.json> -Rates <rates.json>` はローカル料金表で参考額を計算します。usage は `source: "measured"`、`backend`、`model`、`timestamp`、単位名から数量への `units` object を持ちます。料金表は JSON array で、各行に `backend`、`model`、`unit`、`from`、`until`、`currency`、`price`、`per` を指定します。期間は開始を含み終了を含みません。

usage と料金表では重複 JSON キーと PowerShell の変換で値が変わる入力を拒否します。

`scripts/inspect-context-budget.ps1 -InputFile <budget.json>` は `context_limit`、`input_tokens`、`reserved_output_tokens`、`template_tokens` の差を確認します。`input_source` と `template_source` が `backend` で、各値が重複しないことを `counts_disjoint: true` で確認した場合に判定します。欠測や推定は unknown とします。実際の template 計数を取得する機能は含みません。重複 JSON キーと変換で値が変わる入力は拒否します。`-SelfTest` で境界値を確認できます。

報告元が実測した互いに重複しない単位だけを入力します。総 token と内訳、入力 token と cached 内訳、出力 token と reasoning 内訳の同時指定は不明として扱います。名前が `_tokens` で終わる計数は非負整数で指定します。時刻と料金期間には UTC の Z または明示的な offset が必要です。料金欠測・期間重複・通貨混在・推定 usage では金額を出しません。結果は実請求額を表しません。自己テストは `-SelfTest` で実行できます。

CLI の移行レビューでは `scripts/compare-option-contracts.ps1 -Previous <old.json> -Current <new.json>` を利用できます。入力は `options` object の key に完全な option 名、各値に `default`、`scope`、`type`、`replacement` を持つ手動または生成済みの snapshot です。欠落と明示的な null を区別し、追加・削除・変更 field のみ表示します。replacement は根拠を確認して記録します。設定を書き換えたり旧名を復活させたりしません。自己テストは `-SelfTest` で実行できます。

削除された option の `Migration` は、明示した移行先が現行 snapshot に存在し、既定値・型・適用範囲が一致する場合に `rename-candidate` を示します。候補名は `Replacement` に表示します。明示的な null の移行先は `retired`、根拠不足や不一致は `manual-review` です。候補の意味と wire effect は別途確認します。設定値は結果に表示しません。

`scripts/inspect-model-selection.ps1 -Models <models.json> -RequestModel <id> [-ResponseInstance <id>]` は LM Studio の保存済み一覧と生成要求・応答の識別子を照合します。key と instance ID を大文字小文字を区別して比較し、未ロード、複数 instance、衝突、不完全な一覧を区別します。能力の欠測は null とし、識別子の値は表示しません。一覧取得後の状態変更や別名の解決規則は判定できません。選択やロードは行いません。`-SelfTest` で合成例を検証できます。[一覧](https://lmstudio.ai/docs/developer/rest/list)と[生成](https://lmstudio.ai/docs/developer/rest/chat)の契約を参照します。

再取得した一覧を `-RefreshModels <refreshed.json>` で指定すると、順序を除いた key・instance・vision・tool 能力を比較します。照会に失敗した場合は `-RefreshFailed` を指定します。未再取得、照会失敗、不完全な一覧、観測状態の変更・一致を区別します。一致しても照会後の状態は保証しません。

`scripts/inspect-download-lifecycle.ps1 -Observations <observations.json>` は LM Studio の download 応答列を時系列の JSON array として検査します。job ID の変化、終端後の応答、未知状態を区別します。`already_downloaded` は開始時の job ID なし応答として扱います。取消や polling は実行せず、ID の値は表示しません。合成例は `-SelfTest` で確認できます。

`scripts/inspect-attachment-lifecycle.ps1 -Observations <observations.json>` は添付参照の観測列を検査します。各 record に `reference`、`backend`、`connection`、`kind`（`server-id`、`url`、`local-file`）、`owner`（`user`、`server`）、`event`（`created`、`use`、`deleted`）を指定します。利用時の `freshness` は `current` または `expired` とし、省略時は不明とします。接続先の異なる参照、削除済み参照、所有者の不一致、利用者所有資源の削除を区別します。出力は位置と状態だけです。実際の資源照会・削除は行いません。`-SelfTest` で合成例を確認できます。

model snapshot と download 観測列の検査は、重複 JSON キーと PowerShell の変換で値が変わる入力を拒否します。
