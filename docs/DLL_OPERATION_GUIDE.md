# DLL 操作ガイド

TextGen の `messages` は `body.messages` と正の整数 `max_tokens` を指定します。`system` は文字列または配列、`stop_sequences` は文字列配列、`tools` は object の配列です。`tool_choice`、`thinking`、`metadata` は object を指定でき、任意の nullable field は null を許容します。stream を有効にする場合は callback を指定します。

TextGen の `tokenize` は `prompt` を指定します。TextGen・KoboldCpp・llama.cpp・vLLM の `detokenize` は `tokens` または `tokens_json` に非空の整数配列を指定します。各 ID の範囲は 0〜2147483647 です。TextGen の両操作では `body` を受け付けません。encode 応答の length は tokens の件数と一致する必要があります。

TextGen の `model` の load は `body.model_name` と任意の `args`、`instruction_template`、`instruction_template_str` を指定します。文字列テンプレートが指定された場合は上流で優先されます。`lora` の load は `body.lora_names` の文字列配列を指定します。両操作の unload には本文を指定しません。

vLLM-Omni の `image-edit` で `body.stream=true` を指定する場合は callback が必要です。callback は AR の text delta を UTF-8 bytes で受け取ります。成功時の最終結果は通常時と同じ画像配列です。callback が 0 を返すと取消状態になります。単一段階の画像編集 pipeline は上流が HTTP 400 を返します。対応する多段階 pipeline が必要です。

配布 `validate.cjs` の `checkStream(request, bytes)` は上流 SSE の AR delta、画像の件数と形式、終端を検査します。DLL callback の bytes は上流 SSE そのものではありません。最終画像は実行結果から取得します。

vLLM-Omni の `speech` で SSE を使用する場合、`checkStream` は上流の音声 delta、形式、usage と終端を検査します。DLL の実行結果は合成した音声 bytes です。上流 SSE の検査には上流のイベント列を渡します。

`speech` の `stream_format:audio` と vLLM-Omni の `stream_format:sse` または `stream:true` では callback が必要です。callback は受信した音声または SSE の bytes を通知します。成功時の実行結果には組み立てた音声 bytes が入ります。callback の bytes と実行結果を連結しないでください。callback が 0 を返すと取消状態になります。

配布 execute 例で音声だけを保存する場合は `--stream --discard-chunks` を指定します。

vLLM の `cohere-chat-stream` は callback で SSE bytes を返します。SDK の `checkStream` は message-start から message-end までの順序を検査し、末尾の `[DONE]` を許容します。callback が 0 を返すと取消状態になります。llama.cpp の `router-model-events` では model・event・任意の data の型を検査します。購読は取消または接続終了まで続きます。

TextGen の `messages` で `stream:true` を指定すると callback に SSE bytes を渡します。SDK の `checkStream` は message_start、content block、message_delta、message_stop の順序と block index・delta 型を検査します。callback 取消時の部分出力は完全な SSE として検査できません。

Ollama、llama.cpp、vLLM、LM Studio、KoboldCpp の `messages` も同じ SSE 検査を利用できます。これらの経路では初期 stop_reason・stop_sequence と delta の stop_sequence の省略を許容します。JSON 応答の stop_reason は stop_sequence も受け付けます。

vLLM の tokenize は prompt または body.messages のどちらかを指定します。body には add_special_tokens、return_token_strs、chat_template、chat_template_kwargs などの tokenizer 設定を指定できます。model は request の model に指定します。返却される count と tokens の件数は一致し、token_strs がある場合も同じ件数です。

vLLM の responses は prompt または body.input に入力を指定します。body には background、store、stream、生成条件、tool 設定などを指定できます。stream が true の場合は streaming callback が必要です。利用可能な機能は server の設定と版に依存します。

実行可能な C/C++ 例と用途別入力は [SDK 実行サンプル](DLL_EXAMPLES.md) を参照してください。

全 operation と backend の対応は [CPP_LIBRARY.md](CPP_LIBRARY.md) を参照してください。JSON overload は UTF-8 JSON object を受け取ります。以下の例は request の内容です。

## 認証と HTTP

`api_key` は backend の認証に使用します。追加 header は `headers` object、C++ 構造体では `headers_json` に指定します。Authorization header と api_key の重複は避けてください。HTTPS の接続先は `host` に `https://` を付け、port を文字列で指定します。

```json
{"backend":"ollama","operation":"request","host":"localhost","method":"GET","path":"/api/tags"}
```

HTTP の結果は status と http_status を確認し、成功時の data を byte 数で扱います。JSON を期待する場合は利用側の JSON parser で解析してください。

## 生成と埋め込み

| operation | 入力 | 結果 |
| --- | --- | --- |
| generate | backend、model、prompt。追加 option は body。 | backend の JSON。stream:true の場合は callback で受信。 |
| embeddings | backend、model、prompt または inputs。 | backend の埋め込み JSON。 |
| tokenize | 対応 backend と prompt。 | token ID を含む JSON。 |

```json
{"backend":"ollama","operation":"generate","model":"llama3.2","prompt":"Hello","body":{"stream":false}}
```

generate と responses の body に model または prompt/input を重複指定する場合、値が異なると入力エラーになります。backend 固有の field は上流 API の契約に従います。認証には api_key または headers を使用します。秘密値をログへ記録しないでください。

Ollama の chat と KoboldCpp の `/api/chat` は `body.model` と `body.messages` を指定します。トップレベルの model を併記する場合は一致が必要です。prompt は指定できません。メッセージには role を指定し、content は文字列、tool_calls は配列で指定します。

JSON の body は操作により object または配列です。省略できる field の server default は上流に従います。操作固有の parameters は [操作一覧と入力指定](CPP_LIBRARY.md#入出力の指定) にまとめています。未対応の backend と operation の組合せは入力エラーです。

## ストリーミングと WebSocket

streaming では handler を渡します。false を返すと取消します。WebSocket の messages は text または binary_base64 のフレーム配列です。受信 callback は JSON envelope を受け取ります。

`generate` と `chat` の非 Ollama 共通経路では handler を渡すと `stream:true` を設定します。Ollama の generate/chat は handler 使用時、body の `stream:false` で非 streaming を選択できます。chunk は HTTP 境界で分割される場合があるため、JSON や SSE の一行として扱わず、必要に応じて蓄積してください。

```json
{"backend":"vllm","operation":"websocket","path":"/v1/realtime","receive_count":1,"messages":[{"text":"{\"type\":\"ping\"}"}]}
```

## メディアと管理

transcribe は data_base64 に音声を指定します。llama-cpp では content_type に multipart boundary を含めた body を使用します。画像や動画を参照する操作では media に名前と base64 を格納し、parameters で名前を指定します。

model 操作では action を指定します。削除や停止などの操作は server の状態を変更するため、利用側で対象を確認してください。server 側の権限や起動設定によって利用できない場合があります。

## 入出力の例と制約

| 操作 | 必須入力 | 出力・制約 |
| --- | --- | --- |
| request | path、必要に応じて method、body または data_base64 | 応答 bytes。body と data_base64 は併用不可。 |
| stream | path、callback | chunk を順次通知。取消時は HERMIT_CANCELLED。 |
| websocket | path、messages、receive_count | callback に text または binary_base64 の JSON object。 |
| model | action、操作に応じて model または body | backend の管理応答。対応 action は backend に依存。 |
| slot | action、parameters.slot_id | save/restore には parameters.slot_file が必要。server 側のファイル名を指定。 |
| comfy-generate | workflow object の body | name、data_base64 を持つ object の配列。 |
| sd-generate | prompt、必要に応じて body | 生成画像の bytes。negative_prompt は parameters で指定。 |
| transcribe | data_base64、必要に応じて model、filename | 転写 JSON。llama-cpp は multipart body と content_type を指定。 |
| router-model-events | callback、llama-cpp | SSE bytes。購読を終了する場合は false を返す。 |

```json
{"backend":"llama-cpp","operation":"slot","action":"save","parameters":{"slot_id":0,"slot_file":"cache.bin"}}
```

media は basename をキー、base64 を値とする object です。画像入力には parameters.image、複数画像には parameters.images の配列を指定します。出力が binary の操作では result.data の長さを使ってください。

## 共通の検証と既定値

JSON request は最大 128 MiB です。重複キー、未知の最上位 field と未知の parameters は拒否します。port は 1〜65535 の十進数字からなる最大5桁の文字列です。timeout は秒単位の整数で 1〜2147483 を指定します。media と filename は英数字、点、ハイフン、アンダースコアからなる 128文字以内の basename を使用します。空データは指定できません。

WebSocket の receive_count は 1〜10000 です。messages の text を binary_base64 より先に指定します。callback は同期実行され、false を返した後は結果を HERMIT_CANCELLED として扱います。通信先が切断した場合は backend error になります。

Style-Bert-VITS2 の model_id と speaker_id は 0、assist_text_weight は 1、auto_split は true が既定です。language の省略または空文字は server 設定を継承します。JP / EN / ZH を指定できます。split_interval は有限の0以上です。slot_id は明示指定が必要です。vLLM の server-action で pause_mode は abort、pause_clear_cache は true、server_info_format は json、checkpoint_mode は wait、sleep_level は 1 が既定です。info の text 形式では vllm_config が文字列になります。

モデルや API の版によって利用可能な option が異なります。body の backend 固有 field は上流の仕様に従い、省略時は server の既定値を使用します。入力エラーと backend 応答検証の失敗は status と http_status を併せて判定してください。

## 障害診断

status が HERMIT_OK であることを確認し、失敗時は http_status と診断文を確認します。HTTP status が 0 の場合は取得できていません。通信失敗では接続先、TLS、認証、timeout、backend の起動条件を確認してください。callback の取消は HERMIT_CANCELLED で判定します。
