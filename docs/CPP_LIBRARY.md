# C++ ライブラリ

最初の導入は [DLL クイックスタート](DLL_QUICKSTART.md) を参照してください。

関数、field、所有権、callback の詳細は [DLL API リファレンス](DLL_API_REFERENCE.md) を参照してください。本書は導入と operation の利用を案内します。

用途別の入力例と障害診断は [DLL 操作ガイド](DLL_OPERATION_GUIDE.md) を参照してください。

操作名ごとの入力と結果は [DLL operation リファレンス](DLL_OPERATION_REFERENCE.md) を参照してください。

管理 action の入力は [管理 action リファレンス](DLL_ACTION_REFERENCE.md)、上流の schema は [backend 契約の参照先](DLL_BACKEND_CONTRACTS.md) を参照してください。
モデル、LoRA と server 管理の入力は [モデルと管理操作](DLL_MODEL_ACTIONS.md) にまとめています。

Hermit は CLI と共通の backend 実装を共有ライブラリとして提供します。C++20 の `hermit/library.hpp` は Boost.DLL で明示したファイルを読み込みます。DLL 境界ではバージョン付き C ABI を使い、C++ 標準ライブラリの型や例外を渡しません。

## build と利用

Windows x64/MSYS2/GCC で `.\build.ps1 build-library` を実行すると `build-network/hermit_library.dll` を生成します。CMake の `HERMIT_BUILD_SHARED` は既定で ON です。Linux/macOS の共有ライブラリ構成は保持していますが実行検証は未実施です。

CMake の `cmake --install <build-directory> --prefix <prefix>` で header、共有ライブラリ、CMake package とライセンス通知を配置できます。通知の配置先は既定で `share/licenses/Hermit` です。利用側は Boost の filesystem を検出できる環境で `find_package(Hermit CONFIG REQUIRED)` を呼び、`hermit::cpp` に link します。インストール先は `CMAKE_PREFIX_PATH` に指定できます。独立した利用例は [library/examples](../library/examples) にあります。DLL と依存する runtime DLL を読み込めるよう配置してください。依存と再配布条件は [DEPENDENCIES.md](DEPENDENCIES.md) と [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md) を参照してください。

```cpp
#include <hermit/library.hpp>
#include <iostream>

int main()
{
    hermit::Library library{ "hermit_library.dll" };
    hermit::LibraryRequest request;
    request.backend = "ollama";
    request.operation = "generate";
    request.body_json = R"({"model":"llama3.2","prompt":"Hello","stream":false})";
    const auto result = library.Execute(request);
    if (result.status != HERMIT_OK) return 1;
    std::cout << result.data;
}
```

接続先は `host` と文字列の `port` で指定します。既定は localhost と backend の既定 port です。Ollama の hosted usage・balance・web 操作で `https://` host を指定した場合、port の既定値は 443 です。その他の HTTPS 接続では必要な port を指定してください。認証には `api_key` または `headers_json` を使用します。TLS は OS/platform adapter の設定に従います。

## リクエスト

`Execute` は `LibraryRequest` または UTF-8 JSON object の `string_view` を受け取ります。JSON では `body`、`headers`、`inputs`、`tokens` を直接指定できます。C++ 構造体では対応する `*_json` に JSON 文を渡します。重複キーは拒否します。

| field | 内容 |
| --- | --- |
| `backend`, `operation` | 必須。backend 名と操作名。 |
| `host`, `port`, `api_key`, `headers_json` | 接続先、認証、追加 HTTP header。予約 header と競合する認証は拒否します。 |
| `connect_timeout`, `request_timeout` | 秒単位の正整数。既定は 10、300。 |
| `model`, `prompt` | 対応する型付き操作のモデルと入力テキスト。generate と responses では body の同名入力と競合すると拒否します。vLLM の token-generation、batch-chat、rerank、pooling、classify、score、generative-score、cohere-embed、cohere-chat、cohere-chat-stream でも独立した model と body.model の不一致を拒否します。 |
| `body_json` | backend 固有の JSON option または request body。操作ごとの上流契約に従います。 |
| `method`, `path`, `content_type` | 汎用 request/stream の HTTP method、ローカル絶対 route、Content-Type。 |
| `inputs_json`, `tokens_json` | embedding 用文字列配列、detokenize 用整数配列。 |
| `action` | model 操作の backend 固有 action。 |
| `data_base64`, `filename` | request/stream の生 body、または transcribe の音声。音声名の既定は input.wav。filename は安全な basename のみ。 |
| `parameters_json` | 操作固有の追加設定を持つ JSON object。 |
| `media_json` | 安全な basename をキー、base64 データを値とする object。parameters のメディア名はこの辞書を参照します。 |
| `messages_json`, `receive_count` | WebSocket の送信フレーム配列と受信数。受信数の既定は 1。 |

`request` は全 backend の HTTP API に接続します。`stream` は ComfyUI を除く backend の対応 stream route に使用します。JSON body と `data_base64` は併用できません。raw multipart の場合は Content-Type の boundary を含め、body を base64 で渡します。任意のローカルファイルは読み込みません。

型付き操作の対応は次の一覧を参照してください。

## 操作一覧

下表は operation と backend の対応です。対応しない組み合わせは拒否します。

| operation | backend |
| --- | --- |
| models, embeddings | text-generation-webui、koboldcpp、lm-studio、llama-cpp、vllm、ollama |
| router-models, router-model-events | llama-cpp。前者は parameters.reload で再読込、後者は callback 必須の SSE |
| tokenize, detokenize | text-generation-webui、koboldcpp、llama-cpp、vllm |
| generate, chat | text backend。Ollama は native API、LM Studio の chat は既定で native API |
| completion, infill, apply-template, vertex-predict | llama-cpp |
| responses | ollama、llama-cpp、koboldcpp、vllm、lm-studio |
| response-get, response-cancel | vllm |
| ollama-response, compact | ollama |
| messages | 6 種の text backend |
| count-message-tokens | vllm、llama-cpp |
| count-response-tokens, count-chat-tokens | llama-cpp |
| model | ollama、llama-cpp、lm-studio、text-generation-webui |
| get-model | text-generation-webui、ollama |
| health | text-generation-webui、koboldcpp、llama-cpp、vllm、ollama |
| metrics, slots, slot, tools-list, tools-call, stream-control, stream-lookup, stream-cancel, stream-resume | llama-cpp |
| storage-settings | llama-cpp。action は get または set。set は body に設定オブジェクトを指定 |
| task-output | llama-cpp。body に conv_id、id、任意の from を指定 |
| task-stop | llama-cpp。body に conv_id、id を指定して背景 task を停止 |
| task-create | llama-cpp。body に conv_id、from_exec_id を指定し実行中の task を背景へ移動 |
| task-events | llama-cpp。body に conversation_ids を指定し task イベントを callback で取得 |
| properties | llama-cpp、koboldcpp |
| version | ollama、koboldcpp |
| usage, balance, cloud-status, account, signout, disconnect, blob-check, create-blob, recommendations, web-fetch | ollama |
| running-models | ollama、koboldcpp |
| show-model | ollama、koboldcpp、lm-studio |
| web-search | ollama、koboldcpp |
| rerank | vllm、llama-cpp |
| pooling, classify, score, generative-score, batch-chat, render, derender, token-generation, cohere-chat, cohere-chat-stream, cohere-embed, server-action | vllm |
| decision | vllm、lm-studio |
| systemone | vllm、lm-studio、ollama |
| loras | vllm、llama-cpp、text-generation-webui、koboldcpp |
| lora | vllm、text-generation-webui。llama-cpp は action=set |
| model-info, billing, logits, moderations, tg-image, chat-prompt, stop | text-generation-webui |
| info, admin-options, reload-config, admin-state, server-feature, mcp, kc-generation, kc-generation-stream, json-to-grammar | koboldcpp |
| speech | ollama、llama-cpp、vllm |
| image, image-edit | koboldcpp、vllm |
| image-segment, audio-generate, speech-batch, voice-upload, voice-delete | vllm |
| voices | koboldcpp、vllm |
| image-interrogate, image-progress, image-result, image-options, image-models, image-loras, image-samplers, image-schedulers, image-upscalers, image-latent-upscale-modes, image-upscale, image-upscale-batch, music-prepare, music, music-transcribe | koboldcpp |
| tts | llama-cpp、koboldcpp |
| transcribe | ollama、vllm、llama-cpp、text-generation-webui、koboldcpp |
| translate | ollama、vllm |
| transcribe-realtime | llama-cpp、vllm |
| duplex, openpi-session, video-stream, video-stream-output, speech-stream | vllm |
| video, video-sync, video-download, video-segment, video-depth, video-bodies, video-list, video-get, video-delete | vllm |
| synthesize, audio-get, sb-models, sb-refresh, sb-status, phonemes | style-bert-vits2 |
| sd-generate, stable-diffusion-api, gradio | stable-diffusion-webui |
| comfy-generate, comfy | comfyui |
| request, websocket | 全 backend |
| stream | comfyui 以外 |
| websocket-handshake | text backend、style-bert-vits2 |

## 入出力の指定

生成・評価・管理操作の body は上流 API の JSON object を指定します。操作により model、prompt を併用できます。model 管理、LoRA、slot、server-action、kc-generation、admin-state、server-feature、comfy、stable-diffusion-api では action を指定します。comfy と stable-diffusion-api の action は CLI の同名コマンドに従います。

| parameters の用途 | field |
| --- | --- |
| メディア入力 | image、mask、audio、video、images、frames、intrinsics、upload。単一値は media のキー、images はキーの配列。 |
| 動画 upload | uploads は field=media-key の配列。 |
| 動画 job | video_id、variant。 |
| 音声と voice | sample_rate、voice、consent、reference_text、description。 |
| slot と stream | slot_id、slot_file、conversation_id、offset、fail_on_no_slot。slot_file は server 側の名前。 |
| LM Studio の API 経路 | http_path。models は /api/v1/models、/api/v0/models、/v1/models。embeddings は /v1/embeddings、/api/v0/embeddings。generate は /v1/completions、/api/v0/completions。chat は /api/v1/chat、/v1/chat/completions、/api/v0/chat/completions。省略時は各操作の既定経路。 |
| TextGen のモデル一覧 | http_path に /v1/internal/model/list または /v1/models を指定します。前者は model_names、後者は object と data を返します。 |
| TextGen の課金照会 | billing_start_date、billing_end_date。省略または空文字で送信しません。指定時は YYYY-MM-DD の有効な暦日を使用します。 |
| ComfyUI | prefix、prompt_id、asset_id、asset_hash、task_id、export_name、node_class、model_folder、model_file、model_path_index、metadata_folder、user_id、setting_id、subgraph_id、userdata_path、userdata_destination、template_path、client_id、prompt_target、upload_target。 |
| Style-Bert-VITS2 | synthesize は target、model_id、model_name、encoding、speaker_id、speaker_name、language、assist_text、assist_text_weight、style、style_weight、sdp_ratio、noise、noisew、length、auto_split、split_interval、reference_audio_path。非空の model_name は model_id に優先します。audio-get は audio_path を使用します。これらの指定は対応する操作でのみ受理します。 |
| SD | negative_prompt。parameters.image と parameters.mask は media のキーを指定します。mask には image が必要です。生成 option は body で上書きできます。画像入力は parameters で指定します。 |
| Gradio | gradio_fn_index または gradio_api_name、gradio_files、gradio_session_hash、gradio_path_prefix、gradio_output。body は入力配列。 |
| Ollama service | query、url、digest、max_results、web_target、usage_range、usage_scope、usage_group_by、account_key。hosted web は HTTPS と API key が必要です。 |
| server 管理 | config_filename、pause_mode、pause_clear_cache、server_info_format、checkpoint_mode、sleep_mode、sleep_level、sleep_reset_connector、reset_running_requests、reset_external_cache、world_size_include_dp、wake_up_tags、abort_request_ids。 |
| vLLM session | events_file、controls_file は media の JSON データを参照します。duplex は response_count、resume_mode、resume_session_id、resume_token、last_received_server_event_seq を使用します。 |

Ollama の web-search・web-fetch は `parameters.web_target` に `hosted`（既定）または `local` を指定します。local では `api_key` を指定できません。hosted は HTTPS の host と API key が必要です。web-search の max_results は1〜10です。

Style-Bert-VITS2 の synthesize と phonemes は空でない prompt、audio-get は空でない parameters.audio_path を必要とします。model_id と speaker_id は 0〜2147483647 の整数、language は空文字または JP / EN / ZH、split_interval は有限の0以上です。synthesize、audio-get、sb-models、sb-refresh、sb-status、phonemes は body、body_json、data_base64 を受け付けません。HTTP body を直接送る場合は request または stream を使用してください。

Style-Bert-VITS2 Editor の固定経路を request で呼ぶ場合は、経路に対応する method と JSON body を指定します。辞書更新・削除の UUID は小文字の正規形式を使用します。synthesis は正の speed、multi_synthesis は空でない lines と非最終行の非負 silenceAfter を必要とします。SDK の check はこれらの入力を送信前に検査します。

SDK の checkResult は Editor の version、normalize、g2p、models_info、user_dict と辞書更新系の JSON 応答を検査します。辞書更新・削除では応答 UUID と要求 path の一致も検査します。音声 bytes は JSON 応答検査の対象外です。

comfy-generate の body は workflow object です。結果は name と data_base64 の配列です。vLLM image と image-edit は content_type と data_base64 の配列、sd-generate、speech、tts、synthesize、audio-get はバイト列を返します。speech-stream は音声の base64 配列を返します。video-depth と video-bodies は metadata と base64 メディアを含む object を返します。

llama.cpp の transcribe は multipart 全体を data_base64 と content_type で渡します。その他の transcribe は音声データを data_base64 で渡します。transcribe には音声と併せて body または body_json で追加の送信項目を指定できます。translate と realtime transcription には media に音声を置き、parameters.audio を指定します。vLLM の transcribe・translate は callback 指定時に stream を有効にします。

llama.cpp の embeddings は `parameters.http_path` で `/v1/embeddings`、`/embeddings`、`/embedding` を選択できます。後二者は native の配列応答を返します。pooling 設定によって各 embedding がベクトルまたはベクトルの配列になります。

llama.cpp の model load・unload はトップレベルの `model` を指定し、body を省略します。download は body の `model` と任意の `sidecars` を指定します。delete はトップレベルの `model` と任意の body の `sidecar` を指定します。

LM Studio の native chat は body に model と input、OpenAI 互換 chat は model と messages を指定します。応答形式は経路によって異なります。

WebSocket の messages は [{"text":"{\"type\":\"ping\"}"},{"binary_base64":"YQBi"}] の形式です。text は JSON object を表す文字列で、binary は text の後に指定します。受信 callback は text または binary_base64 を持つ JSON object を受け取ります。duplex は messages に client event の text を指定します。video-stream-output の callback はイベント JSON と video_chunk_base64 の object を受け取ります。

duplex の callback bytes を連結した JSON Lines は `checkStream` で検査できます。session の開始・終了、event sequence、応答の開始と終了、指定した response_count を確認します。再開時は切断前に開始した応答の終了も受理します。音声 delta は上流の `delta` と `data` 形式を検査します。`completed`、`cancelled`、`incomplete` を終了 status として受理し、`failed` は拒否します。自然終了と取消の区別には `response.done` の status を参照してください。

openpi-session も `checkStream` に対応します。policy の宣言、要求順の infer/reset、ndarray の dtype・byte 数・shape と action の制約を検査します。

入力の `check` は OpenPI の endpoint、sampling count、ndarray の shape・dtype・正規 Base64 と 64 MiB 上限も検査します。speech-stream は非空 prompt と対応する音声設定を検査します。

video-stream と video-stream-output の callback は各 JSON object を個別に受け取ります。各 callback を改行で区切った JSON Lines として `checkStream` に渡すと、終了 event と video chunk の順序・byte 数・件数を検査できます。

speech-stream の結果は文ごとの Base64 音声文字列の配列です。`checkResult` は空の配列、空の segment、不正な Base64 を拒否します。

KoboldCpp の `music` の生バイトは `checkBytes(request, bytes)` で検査できます。`bytes` は Buffer または Uint8Array です。要求に応じて WAV の RIFF/WAVE または MP3 の ID3・frame 同期を確認します。DLL 結果には HTTP header がないため media type は検査できません。対象外の操作では `null` を返します。CLI 検査では `--bytes` に `request` と `data_base64` を含む JSON を渡します。

vLLM の `speech` と `audio-generate` も `checkBytes` に対応します。WAV、MP3、FLAC、Opus は形式識別情報、PCM は非空で偶数の byte 数を検査します。音声の内容や完全な復号可能性はこの検査では保証しません。


## 結果とストリーミング

`LibraryResult.status` は `HERMIT_OK`、`HERMIT_INVALID_REQUEST`、`HERMIT_BACKEND_ERROR`、`HERMIT_INTERNAL_ERROR`、`HERMIT_CANCELLED` のいずれかです。`http_status` は取得できた HTTP status で、取得できない場合は 0 です。成功時の `data` は backend の応答またはバイナリです。失敗時は機密情報を含まない診断文です。

共通 JSON 応答検証で検出した不正な応答と stream event 上限超過は `HERMIT_BACKEND_ERROR` として報告します。取消と独立した障害は障害状態を確認してください。

`Execute(request, handler)` の handler は chunk を受け取り、続行時に true を返します。false で中断します。chunk は callback 中だけ有効です。callback の C++ 例外は DLL 境界を越えず、呼び出し元で再送出されます。型付き generate/chat/responses で streaming を使う場合は body に `"stream":true` を指定します。汎用 stream には handler が必須です。

## C ABI

低水準の利用には [abi.h](../library/include/hermit/abi.h) と Boost.DLL の `hermit_get_api_v1` alias を使用します。取得した table の version と size を確認し、UTF-8 JSON の pointer と byte length を execute に渡します。入力は呼び出し中保持してください。入力上限は 128 MiB です。返された buffer は同じ table の release で必ず解放し、DLL の unload は全呼び出しと解放の終了後に行ってください。callback は同期実行されます。並行呼び出しは可能ですが、共有 callback 状態の同期は呼び出し元の責任です。
