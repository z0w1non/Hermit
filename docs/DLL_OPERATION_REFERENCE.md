# DLL operation リファレンス

[操作一覧](CPP_LIBRARY.md)から生成した対応表です。共通契約は末尾を参照してください。

| operation | backend | 入力・結果 |
| --- | --- | --- |
| `models` | text-generation-webui、koboldcpp、lm-studio、llama-cpp、vllm、ollama | モデル一覧 JSON を返します。LM Studio は native /api/v1/models を使用します。 |
| `embeddings` | text-generation-webui、koboldcpp、lm-studio、llama-cpp、vllm、ollama | prompt、inputs または body。結果は backend の JSON。 |
| `router-models` | llama-cpp | parameters.reload=true で再読込。結果は JSON。 |
| `router-model-events` | llama-cpp | callback 必須。SSE bytes を通知。method は省略または `GET`。 |
| `tokenize` | text-generation-webui、koboldcpp、llama-cpp、vllm | prompt または body。結果は token JSON。 |
| `detokenize` | text-generation-webui、koboldcpp、llama-cpp、vllm | tokens または tokens_json の整数配列。結果は JSON。 |
| `generate` | text-generation-webui、koboldcpp、lm-studio、vllm、llama-cpp、ollama | model、prompt または body。stream:true には callback を指定。KoboldCpp は parameters.http_path=/api/generate または /v1/completions で API を選択できます。 |
| `chat` | text-generation-webui、koboldcpp、lm-studio、vllm、llama-cpp、ollama | body に backend の messages を指定。stream:true には callback を指定。KoboldCpp は parameters.http_path=/api/chat で Ollama 互換 API を選択できます。 |
| `completion` | llama-cpp | body に prompt と生成設定。stream:true なら callback で SSE を受信。 |
| `infill` | llama-cpp | body に input_prefix、input_suffix と生成設定。stream:true は callback。 |
| `apply-template` | llama-cpp | body に messages 配列。prompt JSON を返す。 |
| `vertex-predict` | llama-cpp | body に instances 配列。predictions JSON を返す。 |
| `responses` | ollama、llama-cpp、koboldcpp、vllm、lm-studio | body に input と model。stream:true には callback。Responses JSON または stream。 |
| `response-get` | vllm | body に response_id。stream:true と callback で SSE を取得。starting_after は任意の非負 sequence number。 |
| `response-cancel` | vllm | body に response_id。バックグラウンド応答を取消し、Responses JSON を返す。 |
| `ollama-response` | ollama | body に Responses 入力。stream:true は callback。 |
| `compact` | ollama | body に Responses の圧縮入力。圧縮結果 JSON。 |
| `messages` | text-generation-webui、koboldcpp、lm-studio、vllm、llama-cpp、ollama | body に model、messages、max_tokens。stream:true は callback。 |
| `count-message-tokens` | vllm、llama-cpp | body は Anthropic Messages の入力 object。token count JSON を返す。 |
| `count-response-tokens` | llama-cpp | body は Responses の入力 object。input_tokens 応答。 |
| `count-chat-tokens` | llama-cpp | body に messages。input_tokens JSON。 |
| `model` | ollama、llama-cpp、lm-studio、text-generation-webui | action を指定。load/unload/delete は model、download は backend に応じ body が必要。 |
| `get-model` | text-generation-webui、ollama | model に ID を指定。OpenAI 互換 model JSON。 |
| `health` | text-generation-webui、koboldcpp、llama-cpp、vllm、ollama | backend の health endpoint の応答を返します。 |
| `metrics` | llama-cpp | llama-cpp の metrics を取得します。server 側の metrics 有効化が必要です。 |
| `slots` | llama-cpp | llama-cpp の slot 一覧を取得します。parameters.fail_on_no_slot を指定できます。 |
| `slot` | llama-cpp | action=save/restore/erase、parameters.slot_id。save/restore は slot_file が必要。 |
| `tools-list` | llama-cpp | llama-cpp の有効な tool 定義一覧を JSON で取得します。body は指定できません。 |
| `tools-call` | llama-cpp | llama-cpp の tool と params を body で指定して実行します。会話 ID は parameters.conversation_id で指定できます。 |
| `stream-control` | llama-cpp | body に id と action=reasoning_end。JSON 応答。 |
| `stream-lookup` | llama-cpp | body に conversation_ids の非空文字列配列。stream 情報の JSON。 |
| `stream-cancel` | llama-cpp | parameters.conversation_id が必要。204 を受けると空の結果。 |
| `stream-resume` | llama-cpp | parameters.conversation_id、offset と callback。SSE bytes。 |
| `storage-settings` | llama-cpp | llama-cpp の設定を get で取得し、set で body の設定オブジェクトに置換します。 |
| `task-output` | llama-cpp | llama-cpp の background task 出力を body の conv_id、id、任意の from で取得します。 |
| `task-stop` | llama-cpp | llama-cpp の background task を body の conv_id、id で停止します。 |
| `task-create` | llama-cpp | llama-cpp の実行中 task を body の conv_id、from_exec_id で背景へ移動します。 |
| `task-events` | llama-cpp | llama-cpp の body.conversation_ids に属する task イベントを callback に SSE bytes で渡します。 |
| `properties` | llama-cpp、koboldcpp | backend の server properties JSON を取得します。 |
| `version` | ollama、koboldcpp | /api/version の version JSON を取得します。 |
| `usage` | ollama | parameters.usage_range、usage_scope、usage_group_by を使用して usage を取得します。既定は HTTPS と api_key が必要です。parameters.http_path=/api/usage はローカル server のアカウントを使用し api_key を指定しません。 |
| `balance` | ollama | Ollama account の balance JSON を取得します。既定は HTTPS と api_key が必要です。parameters.http_path=/api/balance はローカル server のアカウントを使用し api_key を指定しません。 |
| `cloud-status` | ollama | Ollama cloud 接続状態 JSON を取得します。 |
| `account` | ollama | Ollama account の情報 JSON を取得します。 |
| `signout` | ollama | Ollama account の signout を実行します。 |
| `disconnect` | ollama | Ollama account の disconnect を実行します。 |
| `blob-check` | ollama | parameters.digest に digest。存在確認を行う。 |
| `create-blob` | ollama | data_base64 に非空の bytes。digest を指定して upload。 |
| `recommendations` | ollama | Ollama のモデル推奨一覧 JSON を取得します。 |
| `web-fetch` | ollama | parameters.url に取得 URL。取得結果 JSON。 |
| `running-models` | ollama、koboldcpp | 稼働中のモデル一覧 JSON を取得します。 |
| `show-model` | ollama、koboldcpp、lm-studio | model に名前を指定。モデル詳細 JSON。 |
| `web-search` | ollama、koboldcpp | parameters.query と任意の max_results。検索 JSON。 |
| `rerank` | vllm、llama-cpp | body に query と documents、model。結果は順位と score の JSON。 |
| `pooling` | vllm | body に model と input。pooling 結果の JSON。 |
| `classify` | vllm | body に model と input。分類結果の JSON。 |
| `score` | vllm | body に model と text_1/text_2 または queries/documents。score JSON。 |
| `generative-score` | vllm | body に model、query、items。score JSON。 |
| `batch-chat` | vllm | body に model と messages の会話配列。stream、tools、beam search は不可。n は 1。 |
| `render` | vllm | body に model と入力。rendered prompt JSON。 |
| `derender` | vllm | body に model と token ID。derender JSON。 |
| `token-generation` | vllm | body に token_ids と sampling_params を指定。stream:true では callback が必要。output_mode は tokens、text、derender。 |
| `cohere-chat` | vllm | body に model と messages。Cohere chat JSON。 |
| `cohere-chat-stream` | vllm | body に Cohere chat 入力。callback 必須。 |
| `cohere-embed` | vllm | body に model と texts。Cohere embedding JSON。 |
| `server-action` | vllm | action に server 操作名、parameters に pause_mode 等、body に操作固有 JSON。ping は既定 GET。操作名は末尾の一覧を参照。 |
| `decision` | vllm、lm-studio | body に backend の decision 入力。JSON 応答。 |
| `systemone` | vllm、lm-studio、ollama | body に backend の systemone 入力。JSON 応答。 |
| `loras` | vllm、llama-cpp、text-generation-webui、koboldcpp | backend の LoRA 一覧 JSON。llama-cpp では model による router 選択が可能。 |
| `lora` | vllm、text-generation-webui | action と body を指定。llama-cpp の set は JSON 配列。vLLM の load/unload は上流の成功テキストを返します。SageMaker 操作の応答は上流の bytes を返します。 |
| `model-info` | text-generation-webui | text-generation-webui のモデル情報 JSON を取得します。 |
| `billing` | text-generation-webui | text-generation-webui の billing usage JSON を取得します。 |
| `logits` | text-generation-webui | body に text-generation-webui の logits 入力。JSON 応答。 |
| `moderations` | text-generation-webui | body に model と input。moderation JSON。 |
| `tg-image` | text-generation-webui | body に画像生成 JSON。生成結果 JSON。 |
| `chat-prompt` | text-generation-webui | body に chat messages。整形された prompt の JSON。 |
| `stop` | text-generation-webui | text-generation-webui の生成を停止します。 |
| `info` | koboldcpp | KoboldCpp server 情報 JSON を取得します。 |
| `admin-options` | koboldcpp | KoboldCpp の管理 option 一覧を取得します。 |
| `reload-config` | koboldcpp | parameters.config_filename を指定。server 設定を再読込。 |
| `admin-state` | koboldcpp | action に管理操作名。body は操作固有。状態変更を伴う。 |
| `server-feature` | koboldcpp | action に KoboldCpp の機能名。body は操作固有。 |
| `mcp` | koboldcpp | body に JSON-RPC request。MCP JSON 応答。 |
| `kc-generation` | koboldcpp | body に文字列 prompt。KoboldCpp 生成 JSON。 |
| `kc-generation-stream` | koboldcpp | body に文字列 prompt。callback 必須。 |
| `json-to-grammar` | koboldcpp | body に JSON schema。KoboldCpp の grammar 応答。 |
| `speech` | ollama、llama-cpp、vllm | body に音声生成設定。音声 bytes を返す。 |
| `image` | koboldcpp、vllm | body に生成設定。backend により画像 bytes または base64 配列。 |
| `image-edit` | koboldcpp、vllm | media に画像、parameters.image と任意の mask、body に生成設定。画像結果。 |
| `image-segment` | vllm | media と parameters.image、body に segment 設定。JSON 応答。 |
| `audio-generate` | vllm | body と必要に応じ media を指定。音声 bytes。 |
| `speech-batch` | vllm | body に batch 設定。JSON 応答。 |
| `voice-upload` | vllm | media に音声、parameters.audio、voice、consent を指定。JSON 応答。 |
| `voice-delete` | vllm | parameters.voice に削除対象名。server の voice を削除する。 |
| `voices` | koboldcpp、vllm | backend の利用可能な voice 一覧 JSON を取得します。 |
| `image-interrogate` | koboldcpp | media と parameters.image を指定。JSON 応答。 |
| `image-progress` | koboldcpp | KoboldCpp の画像生成進捗 JSON を取得します。 |
| `image-result` | koboldcpp | KoboldCpp の画像生成結果を取得します。 |
| `image-options` | koboldcpp | KoboldCpp の画像生成設定 JSON を取得します。 |
| `image-models` | koboldcpp | KoboldCpp の画像モデル一覧 JSON を取得します。 |
| `image-loras` | koboldcpp | KoboldCpp の画像 LoRA 一覧 JSON を取得します。 |
| `image-samplers` | koboldcpp | KoboldCpp の画像 sampler 一覧 JSON を取得します。 |
| `image-schedulers` | koboldcpp | KoboldCpp の画像 scheduler 一覧 JSON を取得します。 |
| `image-upscalers` | koboldcpp | KoboldCpp の画像 upscaler 一覧 JSON を取得します。 |
| `image-latent-upscale-modes` | koboldcpp | KoboldCpp の latent upscale mode 一覧 JSON を取得します。 |
| `image-upscale` | koboldcpp | media と parameters.image を指定。画像 bytes。 |
| `image-upscale-batch` | koboldcpp | media と parameters.images を指定。画像配列。 |
| `music-prepare` | koboldcpp | body に music 準備設定。backend の JSON 応答。 |
| `music` | koboldcpp | body と media の音声入力。音声 bytes。 |
| `music-transcribe` | koboldcpp | media と parameters.audio を指定。転写 JSON。 |
| `tts` | llama-cpp、koboldcpp | backend の音声設定を body に指定。llama.cpp は native /tts の WAV・PCM または content_type と data_base64 による multipart を使用。KoboldCpp の /voice/vits は body に text のみを指定し WAV を返す。 |
| `transcribe` | ollama、vllm、llama-cpp、text-generation-webui、koboldcpp | data_base64 と任意の filename。llama-cpp は multipart 全体と content_type を指定。 |
| `translate` | ollama、vllm | media に音声、parameters.audio と body にモデル設定。転写 JSON または callback。 |
| `transcribe-realtime` | llama-cpp、vllm | media に音声、parameters.audio と sample_rate、callback。WebSocket でイベントを通知。 |
| `duplex` | vllm | messages に client event、parameters に response_count 等、callback 必須。 |
| `openpi-session` | vllm | messages と callback を指定。WebSocket event を通知。 |
| `video-stream` | vllm | media と parameters.events_file、callback を指定。イベントを通知。 |
| `video-stream-output` | vllm | media と parameters.controls_file、callback。動画 chunk を通知。 |
| `speech-stream` | vllm | body に音声生成設定。結果は音声 base64 の配列。 |
| `video` | vllm | body に生成設定、media と parameters.uploads に入力。job JSON。 |
| `video-sync` | vllm | body と media に生成入力。動画 bytes。 |
| `video-download` | vllm | parameters.video_id と variant。動画 bytes。 |
| `video-segment` | vllm | media と parameters.video に動画。segment JSON。 |
| `video-depth` | vllm | media と parameters.frames または video。metadata、video_base64、depth_base64 の JSON。 |
| `video-bodies` | vllm | media と parameters.frames、intrinsics。metadata、vertices_base64 の JSON。 |
| `video-list` | vllm | vLLM の動画 job 一覧 JSON。 |
| `video-get` | vllm | parameters.video_id に job ID。job JSON。 |
| `video-delete` | vllm | parameters.video_id に job ID。server の job を削除する。 |
| `synthesize` | style-bert-vits2 | prompt と parameters の音声設定。音声 bytes を返す。 |
| `audio-get` | style-bert-vits2 | parameters.audio_path に server 側 path。音声 bytes を返す。 |
| `sb-models` | style-bert-vits2 | Style-Bert-VITS2 のモデル情報 JSON。 |
| `sb-refresh` | style-bert-vits2 | Style-Bert-VITS2 のモデルを再読込し JSON を返す。 |
| `sb-status` | style-bert-vits2 | Style-Bert-VITS2 の状態 JSON。 |
| `phonemes` | style-bert-vits2 | prompt にテキストを指定。音素 JSON。 |
| `sd-generate` | stable-diffusion-webui | prompt と任意の body、parameters.negative_prompt。画像入力は parameters.image、parameters.mask に media のキーを指定。mask には image が必要。画像 bytes を返す。 |
| `stable-diffusion-api` | stable-diffusion-webui | action と必要な body を指定。応答形式は action に依存。 |
| `gradio` | stable-diffusion-webui | action=gradio/gradio-call、body に入力配列、parameters に Gradio 設定。callback 必須。 |
| `comfy-generate` | comfyui | body に workflow。結果は name、data_base64 の配列。 |
| `comfy` | comfyui | action と parameters を指定。出力は action に依存。 |
| `request` | 全 backend | path、任意の method、body または data_base64。結果は応答 bytes。 |
| `websocket` | 全 backend | path と messages、receive_count。callback で text/binary_base64 の JSON を受信。 |
| `stream` | comfyui 以外 | path と callback が必要。callback が false を返すと取消。 |
| `websocket-handshake` | text-generation-webui、koboldcpp、lm-studio、vllm、llama-cpp、ollama、style-bert-vits2 | path を指定。WebSocket handshake を検証。 |

## 共通契約

backend と operation は必須です。host は localhost、port は backend の既定値です。timeout は connect_timeout=10、request_timeout=300 秒です。正整数を指定します。

body と body_json、headers と headers_json、inputs と inputs_json、tokens と tokens_json はそれぞれ併用できません。data_base64 は非空の base64 です。media のキーは英数字、点、ハイフン、アンダースコアからなる basename で、128文字以内です。未知の parameters は拒否します。

成功は HERMIT_OK、入力不正は HERMIT_INVALID_REQUEST、通信・応答失敗は HERMIT_BACKEND_ERROR、内部失敗は HERMIT_INTERNAL_ERROR、callback 取消は HERMIT_CANCELLED です。http_status は取得できない場合 0 です。streaming の chunk は callback 中のみ有効です。

操作固有の parameters と結果形式は [入力指定](CPP_LIBRARY.md#入出力の指定)、所有権は [API リファレンス](DLL_API_REFERENCE.md)を参照してください。

## parameters の field

省略時は以下の値を使用します。空欄に相当する値は空文字列または空配列です。操作が参照する field のみ指定してください。

| field | 型・既定 | 用途 |
| --- | --- | --- |
| image, mask, audio, video, upload | string、空 | media のキー |
| images | string[]、空 | 画像の media キー |
| uploads | string[]、空 | field=media-key |
| frames, intrinsics | string、空 | 動画の media キー |
| events_file, controls_file | string、空 | JSON の media キー |
| video_id, voice, consent, reference_text, description | string、空 | vLLM job と voice |
| variant | string、video | 動画 download の種類 |
| slot_id | integer、-1 | llama-cpp slot。0 以上を指定 |
| slot_file, conversation_id | string、空 | server 側 slot filename と stream ID |
| offset | unsigned integer、0 | stream 再開位置 |
| fail_on_no_slot | boolean、false | slot 一覧の query |
| http_path | string、空 | 対応操作の route 選択 |
| billing_start_date, billing_end_date | string、空 | TextGen 課金照会の YYYY-MM-DD 暦日 |
| prefix | string、legacy | ComfyUI API prefix |
| prompt_id, asset_id, asset_hash, task_id, export_name, node_class | string、空 | ComfyUI 対象 ID |
| model_folder, model_file, model_path_index, metadata_folder | string、空 | ComfyUI model 選択 |
| user_id, setting_id, subgraph_id, userdata_path, userdata_destination, template_path, client_id | string、空 | ComfyUI 管理 |
| prompt_target, upload_target | string、/prompt と /upload/image | ComfyUI 送信先 |
| target, audio_path | string、/voice と空 | Style-Bert API と server audio path |
| model_id, speaker_id | integer、0 | Style-Bert model と speaker |
| model_name, encoding, speaker_name, style, assist_text, reference_audio_path | string、空 | Style-Bert 音声設定。model_name は model_id に優先 |
| language | string、空 | Style-Bert 言語。空は server 設定を継承。JP / EN / ZH を指定可能 |
| assist_text_weight, style_weight, length | number、1 | Style-Bert 音声設定 |
| sdp_ratio, noise, noisew, split_interval | number、0.2 / 0.6 / 0.8 / 0.5 | Style-Bert 音声設定 |
| auto_split | boolean、true | Style-Bert 分割 |
| negative_prompt | string、空 | SD 生成 |
| gradio_fn_index | integer、-1 | Gradio function index |
| gradio_api_name, gradio_session_hash, gradio_path_prefix | string、空 | Gradio 接続設定 |
| gradio_files | JSON、空 | Gradio file 指定 |
| gradio_output | boolean、false | Gradio file callback |
| query, url, digest, account_key, usage_group_by, config_filename | string、空 | backend 固有の検索・管理 |
| max_results | integer、5 | Ollama web 検索 |
| web_target, usage_range, usage_scope | string、hosted / 7d / self | Ollama service |
| sample_rate | integer、24000 | realtime 音声 |
| pause_mode, checkpoint_mode, sleep_mode | string、abort / wait / abort | vLLM server action |
| pause_clear_cache | boolean、true | vLLM pause |
| server_info_format | string、json | vLLM info。text または json |
| sleep_level | integer、1 | vLLM sleep |
| sleep_reset_connector, world_size_include_dp | boolean、true | vLLM server action |
| reset_running_requests, reset_external_cache | boolean、false | vLLM cache |
| wake_up_tags, abort_request_ids | string[]、空 | vLLM server action |
| response_count | integer、1 | vLLM duplex |
| resume_mode | boolean、false | vLLM duplex |
| resume_session_id, resume_token | string、空 | vLLM duplex |
| last_received_server_event_seq | unsigned integer、0 | vLLM duplex |
| reload | boolean、false | llama-cpp router models |

## 管理 action

llama-cpp model は load、unload、download、delete。load と unload は model を指定し body を省略します。download は body に model と任意の sidecars を指定し、トップレベルの model は省略します。delete は model と任意の body.sidecar を指定します。sidecar は mmproj、mtp、dflash、eagle3、dspark です。

slot は save、restore、erase。save と restore は slot_file が必要です。stream-lookup は body.conversation_ids の配列を指定します。

vllm server-action の action は version、load、metrics、kv-event-sources、tokenizer-info、info、resume、is-paused、weight-info、is-sleeping、wake-up、reset-mm-cache、reset-encoder-cache、checkpoint-status、checkpoint-restore、ping、invocations、run、scale-elastic-ep、is-scaling-elastic-ep、fault-tolerance-apply、fault-tolerance-status、weight-checker、start-profile、stop-profile、init-weight-transfer、start-weight-update、start-draft-weight-update、update-weights、finish-weight-update、set-weight-version、shutdown-weight-transfer、abort-requests、abort-token-requests、collective-rpc、pause、sleep、release-kv-cache、reset-prefix-cache、checkpoint-prepare、omni-sleep、omni-wake-up です。上流の起動条件に依存します。
