# 生成結果の比較と追跡

## オフライン比較

`tools/evaluate_results.cjs` は保存済みの結果を比較する。生成、ネットワーク接続、課金、外部送信は行わない。実行には Node.js を使う。生成時の入力と設定は利用者が別途管理する。

```powershell
node --test tools/test_evaluate_results.cjs
node tools/evaluate_results.cjs tools/fixtures/evaluation-suite.json tools/fixtures/evaluation-results.jsonl
```

同梱例は合成データである。suite の `variants` に設定 ID、`cases` に入力 ID と期待条件を指定する。 `input` は手順用の記録で、ツールは実行しない。期待型は null、boolean、number、string、array、object を使う。object の `required` は必須キー、string の `contains` は部分文字列を検査する。

複数条件は `{"all":[...]}`、`{"any":[...]}`、`{"not":{...}}` で組み合わせる。例えば `{"all":[{"type":"string"},{"not":{"type":"string","contains":"error"}}]}` は文字列を要求し、error を含む場合は不一致にする。各条件は既存の型指定を使い、深さ8、条件数128までとする。

`{"at":"/choices/0/message/content","expect":{"json":{"type":"object","required":["answer"]}}}` のように JSON Pointer で応答の一部を選び、文字列中の JSON を検査できる。存在しない位置と null は区別する。Pointer の `~0` と `~1` はそれぞれ `~` と `/` を表す。

評価以外で JSON の一部を取り出す場合は `tools/select_json.cjs` を使う。標準入力の JSON または JSONL から指定 Pointer の値を JSON として1行ずつ出力する。

```powershell
Get-Content -Raw response.json | node tools/select_json.cjs /response
Get-Content results.jsonl | node tools/select_json.cjs /status jsonl
```

入力上限は16 MiB。Pointer が存在しない場合や不正な JSON では終了状態 2 とし、結果を出力しない。

各結果を JSON Lines の1行にまとめ、`case_id`、`variant`、`status` を指定する。成功は `status: "ok"` と `output`、実行失敗は `status: "error"` を使う。結果がない組合せは missing として集計する。重複、未知 ID、不正な形式は入力エラーにする。

各入力ファイルは16 MiB、設定と入力の組合せは100,000件までとする。大きな比較は suite を分割する。

任意の `metrics` に client_duration_ms、client_first_output_ms、server_input_tokens、server_output_tokens を記録できる。時間はクライアント測定の ms、token 数は server 報告の非負整数とする。未取得項目は省略する。平均は取得できた件数だけを分母とし、失敗結果の測定値も含む。値のない項目は count 0、mean null となる。

server が報告した場合は server_total_tokens、server_cached_input_tokens、server_reasoning_tokens も集計する。native 生成応答の total_duration、load_duration、eval_duration は ns から ms へ変換し、それぞれ server_duration_ms、server_load_ms、server_output_ms に記録する。これらは client の経過時間と測定範囲が異なる。

任意の `finish_reason` は stop、length、tool_calls、content_filter、cancelled、error、other のいずれかに正規化して指定する。省略時は unknown に集計する。元の backend 応答本文は記録しない。

出力は設定別・入力別の判定と集計を含む。生成本文と期待値は出力しない。終了状態は全件成功で 0、不一致・失敗・欠測で 1、入力・引数エラーで 2 となる。入力ファイルには生成内容が含まれ得るため、安全な場所で管理する。

suite に `"baseline": "設定ID"` を指定すると、同じ入力の基準設定と各設定を比較し、改善・退行・同判定・判定不能を集計する。失敗と欠測は判定不能とする。判定は期待条件の一致に基づき、主観的な品質の優劣は示さない。

人手などで評価した品質を比較する場合は suite に `"review_scale":{"min":0,"max":5}` を指定し、成功結果に `review_score` を追加する。高い値を良い評価とし、設定別の平均と同じ入力の基準との差を別に集計する。採点は自動実行しない。欠測は平均に含めず、対応する件数を表示する。

## 明示的な収集

`tools/collect_evaluation.cjs` は指定された実行ファイルを引数配列で逐次起動する。実行前に manifest の全項目を確認する。生成 command を指定すると通信・課金が発生し得る。信頼できる manifest と実行ファイルだけを使う。

```json
{
  "executable": "Hermit",
  "runs": [
    { "case_id": "greeting", "variant": "baseline", "format": "text",
      "args": ["generate", "--backend", "ollama", "--prompt", "Say hello"] }
  ]
}
```

引数は実際に使用する Hermit の command に合わせて指定する。標準入力は閉じ、stderr は保存しない。出力先は新規ファイルに限定し、成功時の stdout を JSONL の `output` に保存する。`format` は `text`、`json`、`sse` とする。sse は元の文字列を保存する。各 stdout は16 MiBまでとし、上限超過時は子プロセスを終了して `output_limit` を記録する。失敗時に再実行しない。収集結果には生成内容が含まれるため、共有・保存先に注意する。

入力と設定を再利用する場合は `runs` の代わりに `cases` と `variants` を指定する。設定の引数に入力の引数を順に連結し、設定ごとに全入力を実行する。シェル展開や文字列置換は行わない。

各 run または variant に `timeout_ms` を指定すると、子プロセスの実行期限を設定できる。値は1～2147483647の整数とする。期限を超えた場合は子プロセスを終了し、`failure_kind: "timeout"` を記録して次の run へ進む。部分出力は保存しない。省略時は収集側の期限を設けない。server 側の処理停止は保証しない。

期限時には収集側の stdout pipe も閉じる。子孫プロセスが pipe を保持していても収集を待ち続けない。子孫プロセスの終了は保証しない。

`ndjson` は空行を除く各行を JSON として検査する。不正な行や空の応答は `invalid_output` とし、出力を保存しない。

`json`、`ndjson`、`sse` の stdout は UTF-8 として厳密に復号する。不正なバイト列は `invalid_output` とする。`text` は不正なバイトを置換文字に変換する。

```json
{
  "executable": "Hermit",
  "variants": [
    { "id": "local", "format": "text", "args": ["generate", "--backend", "ollama"] }
  ],
  "cases": [
    { "id": "greeting", "args": ["--prompt", "Say hello"] },
    { "id": "summary", "args": ["--prompt", "Summarize this text"] }
  ]
}
```

```powershell
node tools/collect_evaluation.cjs manifest.json results.jsonl
node tools/evaluate_results.cjs suite.json results.jsonl
node --test tools/test_collect_evaluation.cjs tools/test_evaluate_results.cjs
```

収集の終了状態は全件成功で 0、子プロセス失敗または JSON 解析失敗で 1、入力・保存エラーで 2 となる。途中まで保存された結果は自動削除しない。

失敗結果には `failure_kind` を記録する。Hermit の終了状態 1、2、70 はそれぞれ runtime、usage、internal として扱う。起動失敗、出力上限、JSON 解析失敗、プロセス終了も分類する。stderr や引数は分類に含めない。評価結果は分類別の件数を集計する。

比較 tool は入力ファイル全体を16 MiBまで受け付ける。大きな収集結果は入力 ID と設定 ID の対応を保って分割する。

時間は子プロセス起動から終了までと、最初の stdout バイト受信までの ms である。モデルの初回 token 時間とは異なる。JSON または SSE が OpenAI Chat Completions または Responses の応答そのものである場合だけ、run の `metrics` に `openai-chat` または `openai-responses` を指定できる。認識できる server token 数と Chat の終了理由のみを取得する。変換済み出力からは推定しない。

Ollama native の応答をそのまま取得する場合は `metrics: "ollama"` を指定する。単一 JSON は `format: "json"`、改行区切り JSON は `format: "ndjson"` を使う。完了応答の `prompt_eval_count`、`eval_count`、`done_reason` を読み取る。通常の生成 CLI が本文だけを出力する場合は使用できない。[応答形式](https://docs.ollama.com/api/generate)を確認する。

## 実生成との比較

同じ入力を各設定で実行し、入力 ID、設定 ID、終了状態、結果を対応させる。backend、model、明示設定、対応する場合の seed と版情報を別途記録する。seed が同じでも生成結果の一致は保証されない。主観的な品質評価は型・文字列の決定的検査と分ける。

実 backend の実行には通信や費用が発生し得る。保存した結果を比較するだけなら追加の生成は発生しない。入力ファイルと結果の保管・削除は利用者が管理する。

## 非同期生成の追跡

生成時に得た ID を使い、対象 backend の履歴または job 取得を利用する。例えば対応 server では `comfyui history-item --comfyui-prompt-id <id>` と `comfyui job --comfyui-prompt-id <id>` が使える。対応 route と認証は server の版・設定に依存する。

履歴の取得失敗、実行中、完了、server 側失敗を区別する。待機には期限を設け、期限切れ後は状態不明として ID を保持し、生成を再送しない。取消操作は対応する job の契約と影響を確認して明示的に実行する。生成 command の既存の履歴待機は `--network-request-timeout` に従う。

1. 生成応答の ID を手元で保持する。読み取りには `comfyui job --comfyui-prompt-id <id>` または `comfyui history-item --comfyui-prompt-id <id>` を使う。
2. 完了時は履歴の出力を確認する。取得失敗や期限切れでは同じ ID を再照会できる。生成要求を再送しない。
3. 取消が必要な場合だけ `comfyui job-cancel --comfyui-prompt-id <id>` を明示実行する。取消要求の成功後も必要に応じて状態を再取得する。権限失敗や状態不明を取消完了として扱わない。

接続条件は対応する `models list` や機能取得操作で確認する。取得失敗や情報不足は非対応を意味しない。これらは通信と認証を要する場合がある。ID や認証情報を診断ログへ転記しない。

履歴を期限付きで照会する場合は、読み取り専用の補助 tool を利用できる。

```powershell
node tools/track_comfy_history.cjs <Hermit-executable> <prompt-id> 30000
```

第4引数に設定ファイルを指定できる。期限は ms で、照会間隔は1秒を基本とする。状態は completed、failed、期限切れの timeout、解釈できない応答の unknown、照会失敗の unavailable となる。履歴に ID がない場合は待機し、期限切れでも ID の有効性は断定しない。取消や生成要求は実行しない。終了状態は完了で 0、その他で 1、引数エラーで 2 とする。
