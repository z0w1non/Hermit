# CLI オプション設計

## 目的

本書は、全バックエンドを同じ CLI から扱う公開 command/option の方針を定める。要求は [`REQUIREMENTS.md`](REQUIREMENTS.md) の REQ-006、進捗は [`ISSUES.md`](ISSUES.md) の ISS-038、実装済み仕様は [`SPECIFICATION.md`](SPECIFICATION.md)、source option registration inventory は [`CLI_OPTION_INVENTORY.md`](CLI_OPTION_INVENTORY.md) を参照する。

目標は option 数やコード量の削減そのものではなく、必要な backend API と共通 task/API 操作を一貫して提供することです。バックエンド統合に直接関わらない周辺機能は、利用価値・保守負荷・移行影響を見直して縮小または削除できます。現行 CLI/INI 文法との互換性と旧名 alias は要件にしません。

公開 root command と action 名も小文字 kebab-case に統一する。旧 `Tokenize` command は `tokenize` へ移行し、CLI command 名と C++ の `Tokenize` API / upstream route 名は区別する。

## 現行設計の監査

ComfyUI は接続先、workflow generation、image-upload route、raw HTTP request、任意 route、WebSocket、ID/path/file 入力を分け、leaf action に適用される option だけを登録する。`--comfyui-api-options` は複数の API operation が異なる JSON fields を使うため、operation-specific validation と併用する。

ComfyUI の全 typed/generic HTTP・WebSocket operation と `generate --backend comfyui` は `--http-headers` を受け付け、reverse proxy や session 用の追加 header を API request、prompt、history、file upload/download、WebSocket handshake に転送する。transport-owned header は指定できない。CLI と scoped INI は同じ leaf scope を使う。

OpenAI 互換 model detail (`models openai-show`) は Text Generation Web UI と Ollama で `--http-headers` を受け付け、`GET /v1/models/{model}` に追加 header を転送する。CLI と scoped INI は同じ leaf scope を使う。

`server properties` は llama.cpp と KoboldCpp の `/props` を取得する共通操作です。llama.cpp は router 用 `--model` query と properties schema を使い、KoboldCpp は public JSON object を取得します。KoboldCpp operation は `--api-key` を拒否し、reverse proxy 用の `--http-headers` を受け付けます。

llama.cpp の `server slots|metrics|properties`、`slot-cache save|restore|erase`、`apply-template create` は `--http-headers` を受け付け、typed request に追加 header を転送します。CLI と scoped INI は同じ leaf scope を使います。

Ollama の experimental `cloud status` と `models recommendations`、および cloud `usage show` / `balance show` は `--http-headers` を受け付け、各 endpoint に追加 header を転送します。CLI と scoped INI は同じ leaf scope を使います。

KoboldCpp の `grammar convert` は reverse proxy 用の `--http-headers` を受け付け、JSON-to-grammar request に追加 header を転送します。CLI と scoped INI は同じ operation scope を使います。

vLLM-Omni の `voices list|upload|delete` は `--http-headers` を受け付け、registry lookup と voice mutation に追加 header を転送します。scoped INI は同じ action scope を使います。

KoboldCpp の `--koboldcpp-memory` と `--koboldcpp-replace-instruct-placeholders` は native `/api/v1/generate` の completions request 専用です。`--koboldcpp-images` は chat-completions のみで使えます。各 option は反対側の `--generation-mode` で無視されるのではなく、明示指定を CLI/INI の両方で拒否します。

Text Generation Web UI の `--text-generation-webui-echo`、`--text-generation-webui-logprobs`、`--text-generation-webui-response-count`、`--text-generation-webui-suffix` と `--text-generation-webui-stream` は completions request 専用です。`--text-generation-webui-negative-prompt` は chat-completions request 専用です。serializer が選択中 mode の parameter group だけを送るため、反対側 mode の明示指定は CLI/INI の両方で拒否します。upstream completions API の `best_of` は現在未使用のため typed option として公開せず、`stream:true` は SSE completion を検証して生成テキストへ集約します。

共有 text-generation input の `--generation-prefix` / `--generation-suffix` は completions 専用、`--chat-file` は chat-completions 専用です。反対側 mode の明示指定は CLI/INI の両方で拒否します。

`--min-completion-tokens` と `--max-completion-iterations` は6つの text backend の completions mode 専用です。completion 継続要求を制御する client-side option であり、chat-completions mode での明示指定は CLI/INI とも拒否します。値は0以上で、0は completion 生成 request を行わない設定です（token-count preflight は行います）。

Ollama の typed `generate` は既定の native `/api/generate`・`/api/chat` route では `--request-json` を受け付けません。`--completions-target /v1/completions` または `--chat-completions-target /v1/chat/completions` で OpenAI-compatible route を選ぶ場合に限り、mode と一致する route の追加 field を `--request-json` で指定できます。completion/chat それぞれの許可 field と型は adapter が検証し、native route や mode と一致しない route では CLI が拒否します。

Ollama native の `generate` には8つの runner/resource/prediction option（`--ollama-num-ctx`、`--ollama-num-batch`、`--ollama-num-gpu`、`--ollama-main-gpu`、`--ollama-use-mmap`、`--ollama-num-thread`、`--ollama-num-keep`、`--ollama-draft-num-predict`）と、現行 `api.Options` に対応する repeat control `--ollama-repeat-last-n` / `--ollama-repeat-penalty` を登録する。共通 sampling option は共通名で受け付け、明示値を `/api/generate` または `/api/chat` の `options` に写像する。token-count preflight には `--ollama-num-keep` と `--ollama-draft-num-predict` を除く runner/resource option を送り、generation-only prediction と sampling option は除外する。全 provider option は Ollama native route 限定で、OpenAI-compatible route では拒否する。現行 upstream schema にない sampler field は typed CLI に追加せず、version 固有 field には `native-generate create --request-json` を使う。

`command_line_options.cpp` は option を task/backend group に分ける。従来はそれら全てを単一 `options_description` へ結合し、全 command の解析に使っていたため、個別 validation がない適用外 option も受理され得た。現在は selector/config path を先に解決し、command/backend の scoped schema で CLI と INI を厳密に再解析する。Boost.Program_options の自動 long-option guessing は無効化し、完全一致するoption名だけを受け付ける（明示宣言した `-h` などは利用可能）。一般設定は全 command に残し、ComfyUI、Editor、Stable Diffusion、Text Generation Web UI、KoboldCpp、Ollama、vLLM、llama.cpp の group は対応 scope にだけ加える。Ollama account/blob/web/usage/model 操作、llama.cpp slot/stream/realtime、モデル操作 JSON、encode/decode、Embeddings create、backend-api WebSocket は leaf action に応じた group 登録を行う。HTTP reverse-proxy headers は実際に HTTP request を作る task 操作にだけ公開し、vLLM batch-chat/rerank/pooling/classify/score/generative-score/token-generation/render/derender/cohere-embed と llama.cpp rerank を含む。媒体入力は通常画像、画像編集、speech 操作、text generation の consumer に基づいて分けた。Stable Diffusion の connection/API/generation group と Style-Bert-VITS2 の voice-generation/Editor dictionary/output group も分離し、生成専用 field を API 操作や Editor の適用外操作で受理しない。

vLLM `server` 固有 option は全 server action に一括登録せず、pause/checkpoint/sleep/cache/profile/elastic/weight-transfer/collective-RPC/weight-checker/wake-up/abort/world-size の consumer action に限って CLI と INI の両 schema へ登録する。`--vllm-server-sleep-reset-connector` は `sleep` と `release-kv-cache` の両方で使う。適用外 action では unknown option として拒否する。

vLLM-Omni Videos は `videos create|create-sync|stream|stream-output|segment|depth|bodies|list|show|content|delete` を用意する。first-pass selector parse が unknown option で停止しないよう video 専用 option を all-options schema に含め、その後の strict schema では各 action に限定する。`--request-json` と `--model` は create/create-sync/segment/depth/bodies/stream/stream-output、`--input-video` は segment/depth/bodies、`--video-stream-events-file` は stream、`--video-output-controls-file` は stream-output、`--output-file` は create-sync/stream-output/content/depth/bodies、upload option は create/create-sync、video JSON file parts は bodies に限る。`videos stream` は必須の `--video-stream-events-file` から非空 JSON event array を読み、最低1つの `video.frame` と1つの `video.query`（frame の後）を含む event を記載順に WebSocket 送信し、末尾に `video.done` を送る。`audio.chunk` は任意。frame/audio の `data` は非空 Base64 形式まで検証し、JPEG/PNG・PCM16 mono 16 kHz の payload 内容は server 側で検証する。応答 event は JSON Lines で出力する。`videos stream-output` は `session.start` を送信し、`video.chunk_metadata` と直後の binary frame を検証して fMP4 を順番通り保存する。optional control file は `video.start` 後の経過秒 `at` で順序付けた `session.playback` / `session.interaction` / `session.ping` / `session.stop` を指定する。これは固定 schedule で、player の停止や再生遅延を自動追跡しない。depth は `.mp4` / `.npz`、body vertices は `.npz` で保存する。SAM 3D Body は caller-supplied frame/person boxes を受け取り、SAM License 非OSS checkpoint の利用・配布条件は別途確認する。

従来の45件の `--llm-*` は意味別に移行し、source に `--llm-*` option は残していない。HTTP 操作は `--http-method` / `--http-path` / `--http-headers`、raw JSON/body は `--request-json` / `--request-body-file`、media input は `--input-image` / `--input-audio` / `--input-video`、モデル選択は `--model` とした。`--http-path` は route 選択や documented alias のある operation に登録し、fixed endpoint は adapter の path を使う。KoboldCpp の画像 generation/edit/single-image upscale は route 選択可能、catalog や progress 等の固定path operation は `--http-path` を受け付けない。`--http-headers` は追加 header を適用する操作だけ（4 backend の Responses create、6 backend の embeddings、Ollama Responses compaction、4 backend の health check、KoboldCpp の typed 画像操作と画像/LoRA catalog、vLLM と llama.cpp の LoRA 操作、KoboldCpp/llama.cpp/Ollama/vLLM の typed speech synthesis、vLLM-Omni の speech batch/audio generation、image/video operation と server run を含む）、`--model` は値を消費する operation だけに登録する。KoboldCpp config reload は Admin directory の model/config 名、`initial_model` または `unload_model` を受ける Admin target であり、model ID option と分けて `--koboldcpp-config-filename` にした。task、route、body、header、model の scope を引き続き全 option matrix と照合する。

vLLM-Omni TTS は標準 vLLM の全モデル機能とは区別し、`speech create --backend vllm` の leaf scope に `--request-json`、`--model`、`--output-file`、API key と timeout options を登録する。route は `/v1/audio/speech` に固定し、JSON extension fields を保持する。バイナリ response format、raw audio stream、SSE の音声 event と usage を型付き operation で検証する。汎用 `backend-api stream` でも SSE bytes をそのまま利用できる。

vLLM-Omni の音声生成は TTS と区別し、`audio generate --backend vllm` に限定する。`POST /v1/audio/generate` へ raw JSON fields を保持して送り、指定形式と応答 content type を対応付けた非空 binary response を保存する。`--request-json`、`--model`、`--output-file` をこの leaf scope に登録し、モデル依存の diffusion fields は任意 JSON のまま渡す。

Typed `speech transcribe` で route override を公開するのは KoboldCpp と llama.cpp に限る。Text Generation Web UI、vLLM、Ollama は固定 transcription route を使うため、明示 `--http-path` と同名 INI key を拒否する。独自 route が必要な場合は `backend-api request` を使う。

llama.cpp の `speech transcribe` は multipart body 全体を `--request-body-file` と `--request-content-type` で受け取る。ファイル単体を読む `--input-audio` はこの操作では受け付けず、Text Generation Web UI/KoboldCpp/vLLM/Ollama の typed transcription と llama.cpp/vLLM realtime transcription で使う。llama.cpp realtime は `--model` を省略すると server 選択 model を使い、指定時は WebSocket handshake の router `model` query に渡す。

vLLM-Omni experimental independent stage execution は `server run --backend vllm --request-json` とする。object `stage_input` と任意の非負 `replica_id` を検証し、stage 間 payload と応答を変換せず保持する。`/v1/run` は upstream で明示的に有効化し、信頼 caller のみに公開する必要がある。長時間処理向け request timeout は共有 network option で指定する。

vLLM-Omni full-duplex Realtime は `speech duplex --backend vllm` とする。新規 session では `--request-json` を `session.update` の session object、繰り返し指定する `--websocket-send` を `session.created` 後に送る client JSON events として扱い、`--model` を session config へ適用する。`--vllm-omni-duplex-response-count` に達したら Hermit が `session.close` を送り、`session.closed` を待つ。切断済み session の再接続では `--vllm-omni-duplex-session-id`、`--vllm-omni-duplex-resume-token`、`--vllm-omni-duplex-last-server-event-seq` を使い、`autostart=0` で `session.resume` handshake を行う。受信済み server event sequence を `session.event_ack` で確認し、replay と再接続後の server events を JSON Lines で出力する。duplex plugin と `session_mode: duplex` が必要で、audio device の実 I/O は行わない。

vLLM-Omni OpenPI robot policy は `robot-policy session --backend vllm` とする。`--request-json` の `requests` array に複数の model-specific observation と `endpoint: reset` を記載し、接続直後の binary `policy_server_config` handshake を受けた後、各 infer/reset を同じ WebSocket connection で一件ずつ送受信する。infer request の `sampling_params.n` は、2以上なら response action array の batch 軸と照合する。NumPy array は `__ndarray__`、`dtype`、`shape`、Base64 の `data_base64` を持つ JSON object で表現し、server response array も JSON/Base64 marker に変換して JSON Lines で出す。モデル固有の観測 schema は正規化せずに維持し、policy server へ物理ロボット制御は行わない。


vLLM-Omni 画像生成は `images generate --backend vllm` から `POST /v1/images/generations` を呼ぶ。`--request-json` の OpenAI-compatible parameter を保持し、`n` に応じた PNG/JPEG/WebP base64 response または file response（単一画像 / 複数 ZIP）を検証して保存する。`--model`、`--output-file`、API key はこの operation で利用できる。画像 concept segmentation は独立した `images segment --backend vllm --input-image <file>` とし、multipart upload、prompt/boxes、PNG/RLE mask の schema を検証する。画像編集は `images edit --backend vllm --request-json <json>` から multipart `POST /v1/images/edits` を呼び、local image/mask upload または URL を受け付ける。JSON base64 response は要求数と形式署名を検証して保存し、`stream:true` は対応する multi-stage model の AR text delta、final image、`[DONE]` を検証する。

`--http-headers` は backend が追加 request header を受け取れる typed task operation にも適用する。vLLM の batch-chat、rerank、pooling、classify、score、generative-score、token-generation、render、derender、Cohere embed と、LM Studio/vLLM の Decisions、LM Studio/Ollama/vLLM の System One、llama.cpp rerank が対象で、CLI と INI の scope は実際の request builder と一致させる。

`models list` は6つの text backend、`models openai-list` は Text Generation Web UI、KoboldCpp、LM Studio、Ollama で追加 header を受け付け、各 model-list request に転送する。

モデル管理・詳細操作では LM Studio の `models show|load|unload|download|download-status`、Ollama の `models show|running|ollama-version|create|copy|delete|pull|push`、KoboldCpp の `models show|running|ollama-version|admin-list|reload-config` と `admin-state check|save|load|clear`、llama.cpp の `models load|unload|download|delete` が `--http-headers` を受け付け、backend request に転送する。対応する INI key も同じ scope を使う。

`generate` は6つの text backend すべてで `--http-headers` を受け付け、Completions/Chat Completions の通常・streaming request と内部 token-count preflight request に転送する。Stable Diffusion WebUI の `generate` も同 option を受け付け、TCP/HTTP の両実行経路で画像生成 request に転送する。INI の `http-headers` も同じ scope を使う。

Style-Bert-VITS2 の `generate`、全 typed `editor` action、`models editor-list` は追加 HTTP header を受け付け、FastAPI または Editor API request に転送する。INI の `http-headers` も同じ scope を使う。

Style-Bert-VITS2 の `--style-bert-vits2-model-name` / `--style-bert-vits2-model-id` と `--style-bert-vits2-speaker-name` / `--style-bert-vits2-speaker-id` は `generate` 専用です。name が非空なら対応する ID より優先し、空の場合は既定 `0` を含む ID を使います。ID は0以上です。

llama.cpp の native `completion create`、`infill complete`、`chat-control reasoning-end`、`stream-session resume|lookup|cancel` と KoboldCpp の `generation stream|check|abort|logprobs` も追加 header を受け付け、各 HTTP request に転送する。

llama.cpp の `responses count-tokens` と `chat-completions count-tokens` も `--http-headers` を受け付け、専用 token-count request に転送する。CLI と scoped INI は同じ leaf scope を使う。

vLLM の `responses get` と `responses cancel` は `--request-json` の `response_id` を対象識別子として使う。追加 header は `--http-headers` で指定できる。

Anthropic `messages count-tokens` は vLLM と llama.cpp で `--http-headers` を受け付け、token-count request に追加 header を転送する。CLI と scoped INI は同じ backend scope を使う。

`web search` は KoboldCpp と Ollama、`web fetch` は Ollama で `--http-headers` を受け付ける。Ollama は hosted/local 両方の web endpoint に転送し、CLI と INI の scope は一致させる。

Ollama の `native-generate create` も `--http-headers` を受け付け、non-streaming と NDJSON streaming の `/api/generate` request に転送する。

Text Generation Web UI の `usage show`、`moderations create`、`images generate`、`models info|load|unload`、`generation stop`、`logits get`、`chat-prompt create`、`loras list|load|unload` も `--http-headers` を受け付け、typed request に転送する。INI の `http-headers` は同じ scope を使う。

vLLM `render create` は request JSON に `model` を持てるため、`--model` を受け付けて明示値で body field を上書きする。`derender` と token-generation は model を選ぶ request field を持たないため対象外とする。

vLLM-Omni voice registry は `voices list|upload|delete --backend vllm` に集約する。upload/delete は mutation 前に registry を取得して built-in voice との衝突と削除対象の存在を確認する。voice 名は path traversal を避ける ASCII identifier に制限する。同名 uploaded voice の upload は upstream default に従い置換する。上書きを禁止する運用では server の `VLLM_OMNI_SPEAKER_REGISTRATION_POLICY=immutable` を設定する。

vLLM の Cohere Chat v2 は `cohere-chat create|stream --backend vllm` として独立させる。Cohere request JSON と vLLM response envelope を扱い、明示 `--model` は body の model を上書きする。Typed streaming は Cohere v2 event lifecycle を検証しながら元の SSE chunk を保つ。server 側の任意 Cohere SDK / `VLLM_ENABLE_COHERE_API=1` と route prefix 認証を資料に明記する。Cohere render は typed `render create` に統合する。

## option namespace inventory

`Hermit/cli/command_line_options.cpp` と command/backend-scoped schema TU 群には340件の long option が登録されている（通常 option 339件と `--help`）。以下は canonical [`CLI_OPTION_INVENTORY.md`](CLI_OPTION_INVENTORY.md) の現行 option 名を prefix/group で分類した件数である。prefix は現行登録名の分類であり、共通性・適用 scope の正しさを単独で示さない。

| 現行 prefix/group | 件数 | 現在の主な owner |
| --- | ---: | --- |
| `llm-*` | 0 | namespace を廃止。HTTP/task/backend owner へ移行済み |
| `text-generation-webui-*` | 30 | Text Generation Web UI provider fields/admin key/billing usage filters |
| `koboldcpp-*` | 17 | KoboldCpp provider generation/Admin fields |
| `stable-diffusion-webui-*` | 70 | Stable Diffusion WebUI generation fields |
| `stable-diffusion-api-*` | 15 | Stable Diffusion API / Gradio operations |
| `comfyui-*` | 39 | ComfyUI prompt/API/asset/userdata fields |
| `style-bert-vits2-*` | 26 | Style-Bert-VITS2 / Editor fields |
| `ollama-*` | 22 | Ollama native generation runner/prediction/sampling と account/cloud/blob/model route fields |
| `vllm-*` | 20 | vLLM server / vLLM-Omni options |
| `llama-cpp-*` | 6 | llama.cpp stream/slot/realtime options |
| `backend-*` | 2 | LLM系HTTP backendの共通接続先 host/port |
| `api-key` | 1 | 認証を適用する operation のみで共有。backend/provider が認証方式を決める |
| application/task/transport/other | 92 | help、logging、iteration、network、HTTP/request/task、embedding/tokenization、shared generation behavior、vLLM-Omni voice registry options 等 |

旧 `--llm-*` namespace の後継名は以下の option inventory と各 option group に記録する。sourceと台帳のoption名集合は Windows では `.\build.ps1 check-cli-option-inventory`、POSIX では `bash ./bootstrap-posix-toolchain.sh check-cli-option-inventory` で検証する。移行先は実際の reader/command/backend と意味を照合して決め、旧名は受け付けない。

```text
text-generation-webui-admin-key, request-body-file, request-content-type, http-headers, http-method, request-json, http-path, websocket-receive-count, websocket-send, websocket-send-binary-file, comfyui-api-websocket-send-binary-file, stable-diffusion-api-websocket-send-binary-file, input-audio, chat-completions-target, chat-file, completions-target, detokenize-target, embedding-input, embedding-options, embedding-target, embedding-token-ids, generation-prefix, generation-suffix, input-image, input-images, input-mask, koboldcpp-json-to-grammar, max-completion-iterations, min-completion-tokens, generation-mode, model, model-action-json, ollama-model-action-target, ollama-model-info-json, ollama-model-info-target, models-target, output-file, prompt, prompt-file, strip-section-start, strip-section-end, ollama-running-models-target, token-count-target, token-ids, tokenize-json, tokenize-target, input-video
```

## 設計原則

### JSON 入力の合成

generate の `--request-inspect sources` は入力の種類と設定元を値なしで表示する。共通 option は CLI・INI・request JSON の明示元を示し、省略時は `unspecified` とする。選択した command の help は scoped schema を表示し、generate の共通 option 対応表は各 backend の登録 schema から生成する。実行 mode の追加制約は別途適用する。

操作が `--request-json` を受け付ける場合、同じ scope で `--request-json-file`、`--request-merge-patch`、`--request-set`、`--request-inspect` を登録する。inline/file は排他的で、入力、Merge Patch、順序付き Pointer 編集、操作固有の明示 typed option の順に処理する。省略した typed option は上書きしない。

tokenize encode/decode の対応 backend では `--request-inspect wire` も利用できる。専用 request builder を通信なしで実行し、固定 field の型だけを示す。

対応する models 管理操作でも wire inspect を利用できる。操作固有 builder は request を構築するだけとし、管理操作の送信は行わない。対象 backend と action は仕様に示す。

JSON の読み込みと構文検証は CLI 境界で共有し、予約 field、route、型、必須 field と wire 変換は操作の adapter が担当する。raw body、multipart、WebSocket event は各 transport の既存契約を維持する。追加 field 専用の `--embedding-options` と `--tokenize-json` は固有の予約 field 検証を持つため独立した option とする。

オフライン inspection は入力構造に限定し、実 server の schema や送信 body の保証を行わない。preview は値とキー名を表示しない。schema/template は利用者が入力したキー名を含むため、秘密情報のない入力を使用する。

1. 共通 option は値の意味、単位、既定値、検証規則が同一で、adapter が意味を保って変換できる場合に限る。同じ語の API field があるだけでは共有しない。
2. option の所有範囲は task/command を基準に決める。`llm` を画像・音声・汎用 backend API を含む root namespace にしない。
3. backend 固有機能は backend ID と feature を示す namespace に置く。共有のため provider-specific semantics を隠さない。
4. leaf command と選択 backend に応じた option schema を使い、適用外 option は parse 時に拒否する。
5. transport と operation input を分ける。raw API の method/path/header/body-file は transport、operation 固有の JSON body や session input は `--request-json` のように明示する。同じ option でも wire 上は JSON body、multipart field、WebSocket session/event input になり得るため、その変換は consumer adapter に閉じ込める。typed task option は vendor JSON field 名に依存させない。
6. typed backend command は共通の backend selection、endpoint override、credential input を使い、各 provider の既定 endpoint と auth scheme は adapter が扱う。
7. option と INI key は小文字 kebab-case。command/task/backend の意味順で命名し、同義語と無用な領域 prefix を重ねない。`ws` など機能名の略記を避け、`websocket` のように読み下せる語を使う。
8. REQ-005 で対象とする backend API operation の網羅性を維持する。option の scope 整理と周辺機能の縮小は分けて評価し、backend 統合に直接関わらない機能は利用価値・保守負荷・移行影響を見直してユーザー判断に従う。
9. Sampler option はbackend間で意味が一致する場合に共有する。DRY (Don't Repeat Yourself)、XTC (Exclude Top Choices)、Min-P、Top-K、Mirostatのような上流が定める手法名はCLI名に残せるが、helpとguideには略称の展開と役割を記載する。Text Generation Web UI では guide に従い、Mirostat と Dynamic Temperature の同時指定を拒否する。API field名はwire mapping用の識別子であり、利用者向けoption名の規範にはしない。

wire inspection は embeddings create と backend-api request/stream の request builder を使用します。認証値と本文を表示せず、未対応操作では明示的に失敗します。操作固有の response 検証は通信後に行います。

## 仕様差のある backend 機能を統合する手順

複数 backend に似た機能があることだけを理由に、同一の公開契約へまとめない。統合企画では対象 backend と API/version、公式根拠、operation、入力・出力 schema、単位と値域、既定値、endpoint の選択、認証、streaming、エラー、availability 条件を先に列挙し、差異を確認できる形で [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) に記録する。未確認事項は推測で埋めず、未確認として扱う。

公開 option の既定値、効果、併用制約は対象 backend の公式 API・guide を基準にし、Hermit 独自の挙動がそれと食い違う場合は backend 契約へ合わせる。backend 間で対応範囲、値域、上書き・保存などの副作用が異なる場合は、情報損失・意図しない変更・危険な入力を避ける安全側の共通動作を選ぶ。安全な共通動作が明確なら適用外指定や競合値を拒否し、暗黙の無視・切り詰め・別動作への fallback をしない。公式資料自体に複数の選択肢がある場合だけ、判断事項として残す。

各差異は次の結果のいずれかに分類する。

| 判定 | 採用条件 | CLI / adapter の扱い |
| --- | --- | --- |
| 共通 task と option | ユーザーが行う作業と option の意味が同一で、値域・単位・指定時の効果を backend 間で一貫して説明できる | 共通 command/option とし、adapter が各 wire schema へ変換する。backend 固有の既定値や制約は保持し、共通値域に丸める場合はその理由と結果を明記する |
| 共通 task、異なる option semantics | 目的は共通だが値の意味、単位、既定値、効果のいずれかが異なる | task は共有してよいが option は無理に共有しない。明示的な backend-specific option または明確に区別できる入力形式を使う |
| backend-specific capability | operation、route、モデル/extension 要件、API version の一部に限られる | 共通 task 配下で backend を選んだ場合だけ専用 option を登録するか、backend 固有 command に置く。利用不能・未導入時は明示エラーにし、別機能へ黙って代替しない |
| 不明・根拠不足 | 公式 schema、実装挙動、条件付き availability のいずれかを確認できない | 共通 option として公開しない。必要なら raw request/API 操作で拡張できる境界を案内し、確認事項を coverage ledger または issue に残す |

共通 task の対応 backend が一部に限られる場合、共通化のために全 backend へ同じ能力があるように見せない。task を提供する backend と API/version、必要条件、非対応 backend を coverage ledger に明記し、選択した backend で利用できない task/option は実行前にエラーにする。backend 固有 option は明示的な名前と scope を持たせ、共通 option の alias として別の意味を持たせない。API/version や extension により利用可否が変わる capability は、確認済みの条件を記録し、実行時に判定できない場合も成功扱いや無言の代替にしない。

共通化する場合も wire request/response の形が同じだとは仮定しない。backend adapter が schema、route、認証方式、stream event を変換し、ユーザー指定の値や情報を失わないことを確認する。provider 固有 field や応答情報は、共通表現へ安全に写せる根拠がなければ保持または明示的に扱い、無言で捨てない。未対応値を無視せず、parse/validation error にするか、範囲を明確にした provider extension とする。

共通出力モデルに provider 固有の応答情報を表現できない場合は、情報を黙って落とさない。安定した共通意味を定義できる情報だけを共通 field に写し、残りは provider extension/raw response として保持するか、当該情報を要求する操作を明示的に非対応とする。変換で値の精度・順序・stream event 境界を失う場合は、その制約を契約に含め、必要な情報を要求する入力は拒否する。

企画から公開までの判断順は次のとおりとする。

1. 公式 API/schema と実装を照合し、backend/version ごとの operation、capability、availability 条件、入力・出力・エラーを coverage ledger に記録する。
2. 利用者が達成する task を特定し、共通 task、共通 option、backend 固有 capability を別々に分類する。名前や wire field の類似だけでは共通化しない。
3. 値の意味・単位・既定値・値域・指定時の効果を比較し、差を吸収できる adapter mapping と検証規則を定義する。吸収により情報や指定値を失う場合は共通化を見送るか、損失のない明示的な拡張境界を設ける。
4. 対応 backend、非対応時の動作、CLI/INI scope、出力保証、raw/provider extension の境界を決めてから実装する。選択済み backend で未対応なら、別 route や近似機能へ黙って fallback しない。
5. 成功経路だけでなく、適用外 option、範囲外値、非対応 capability、availability 条件、schema/stream/error mapping の回帰を追加し、help、仕様、option inventory、coverage ledger を同期する。README は導入手順・代表例・利用機能の入口に影響する場合だけ更新する。

実装前の計画では、対象機能を backend ごとの operation/capability と公開 option に分解し、件数を単位に見積もる。共通契約、差分 adapter、backend 固有経路、根拠不足の各分類の件数と依存関係を記録し、option が複数 operation に適用される場合は重複計上しない。進捗は機能/option 単位の完了条件（根拠、登録 scope、wire mapping、成功・拒否回帰、資料同期）で数え、単なる option 登録数やコード行数を完成率として扱わない。

受け入れ確認は少なくとも次を対象にする。

- 各 backend/version での対応可否と利用条件、および未対応時の明示動作。
- CLI と scoped INI の option 登録範囲、値域/既定値、適用外指定の拒否。
- backend ごとの wire schema、route、認証、response/event 変換と情報保持。
- backend-specific limitation を含む例と説明、および operation coverage 台帳の根拠・test 索引。

この分類・根拠・件数は企画と追跡に使う。利用者向けの公開契約は実装と同期した [`SPECIFICATION.md`](SPECIFICATION.md) と README に記録し、将来案や未解決判断を現行仕様として記述しない。

## 目標 option family

| 所有範囲 | 目標例 | 規則 |
| --- | --- | --- |
| application | `--config`, `--path-base`, `--logging-level`, `--iteration-count`, `--network-request-timeout` | command をまたいで意味が同じ実行環境設定のみ。request timeout は共通の正整数秒を受け付け、0/unbounded sentinel は公開しない |
| backend connection and selection | `--backend`, `--backend-host`, `--backend-port`, `--api-key`, `--model` | host/port は backend command に、credential と model は各値を消費する operation にだけ登録。KoboldCpp の public model/info routes では `--api-key` を拒否し、部分保護された `models model` と `models list --models-target <protected-route>` では受け付ける。vLLM の `/tokenize`・`/detokenize` と root-level `server` routes は API-key middleware の対象外のため `--api-key` を拒否し、reverse proxy 認証には `--http-headers` を使う。server actions は middleware が保護する `/v1`、`/v2`、`/inference`、`/cohere` prefix の route のみ `--api-key` を受け付ける。`--model` は generate と対応 API 操作で model を明示する。request JSON の model field を持つ create API では body を上書きし、llama.cpp chat-control では API の model query parameter に変換する。値を消費しない operation には登録しない。backend default は保持 |
| task input/output | `--prompt`, `--input-image`, `--input-audio`, `--input-video`, `--output-file` | 意味の共通する task に限定 |
| guidance | `--guidance-scale`, `--stable-diffusion-webui-image-guidance-scale` | Text Generation Web UI と Stable Diffusion WebUI で同じ classifier-free guidance scale を共有し、backendごとの既定値を維持する。img2img image guidance scale は別optionとする。 |
| generation randomness | `--seed` | 対応する text `generate`、OpenAI-compatible completion/chat create、Stable Diffusion WebUI `generate` で共通化し、値域を `1..999999` にそろえる。native-compatible API command は typed option から除外する。 |
| portable text generation | `--max-tokens`, `--temperature`, `--top-p`, `--seed`, `--stop-sequence`, penalty and sampler options | 同じ option 名は意味と値域を共有できる scope にだけ登録する。backend/API ごとの適用範囲、既定値、wire field は [CLI option inventory](CLI_OPTION_INVENTORY.md) を正本とする。 |
| raw API | `--http-method`, `--http-path`, `--http-headers`, `--request-json`, `--request-body-file` | `backend-api request\|stream` は対応 LLM backend の任意 JSON body に `--request-json` を使い、KoboldCpp MCP も JSON body を受け付ける。すべての HTTP API vLLM `server` action は `--http-headers` をHTTP requestへ渡し、transport と body option は対応する raw request または typed operation にだけ登録。追加 header は適用実装がある LLM HTTP/WebSocket handshake、embeddings、Ollama Responses compaction、KoboldCpp JSON-to-grammar conversion/MCP と Ollama blob、speech transcription/translation/synthesis、KoboldCpp music prepare/generate/transcription、llama.cpp Vertex AI predict、realtime speech、vLLM batch speech/audio generation/image operation、Stable Diffusion API と画像生成、ComfyUI operationで共有する |
| provider extension | `--<backend-id>-<feature>-<field>` | provider 固有または portable mapping のない機能 |
| operation input | command に固有の入力名 | 他 operation の JSON/body/flag と混同しない |

### Text generation option の設計判断

- `--max-tokens`、`--temperature`、`--top-p`、`--stop-sequence` は、operation の request schema が対応する場合にだけ登録し、adapter が provider field へ変換する。Messages API は model により sampling 制約が異なるため、共通の temperature / top-p option を公開しない。未指定値は request に補わず backend の既定動作を保つ。
- `--seed` は6つの text backend の `generate` と OpenAI-compatible completion/chat create、および Stable Diffusion WebUI `generate` に登録する。値域は `1..999999`。native API command には typed `--seed` を設けず、必要な provider field は `--request-json` で指定する。
- Presence penalty と frequency penalty は別の意味として扱う。KoboldCpp の `frequency_penalty` は presence penalty の alias なので、その native-compatible command では typed frequency option を拒否する。両方の正確な登録 scope と mapping は option inventory に記録する。
- sampler option は値の意味と適用 scope が一致する backend 間だけで共有する。TG/KoboldCpp 固有 sampler と Ollama native schema の対応状況、field 名、既定値、除外 option は option inventory に記録し、未対応 field は provider-specific な raw request JSON に限定する。

Web search は共通の `web search --backend <id> --query <text>` を使う。provider ごとの検索範囲や結果数など、意味を共有できない項目だけ provider option として追加する。

共通 option は adapter mapping を確認できた範囲から段階的に追加する。未対応値を黙って捨てず、明確な validation error または provider extension にする。

## namespace 移行

- `--llm-*` は登録しない。接続、HTTP transport、task/media input、embedding/tokenization、provider-specific option を、それぞれ owner を示す名前へ移行した。
- vLLM `--vllm-server-*` と llama.cpp `--llama-cpp-*` は owner namespace へ移行済み。残る provider option も所有 command/backend group に整理する。
- `--request-json` は command/backend ごとに異なる request JSON を渡す。raw API、typed task の拡張 body、provider operation body の scope と validation を call site ごとに限定する。
- `--text-generation-webui-*` / `--koboldcpp-*` generation options は意味・範囲・既定値を比較し、portable adapter が成立したものだけ共通化する。`--min-p` は `generate` の Text Generation Web UI / KoboldCpp / Ollama native route で共有し、最有力 token に対する相対確率として 0..1 の有限値を受け付ける。明示値はそれぞれ `min_p` / `options.min_p` に写す。未指定時は Text Generation Web UI と KoboldCpp が 0 を送り cutoff を無効にする一方、Ollama は field を省略して model/server default を保つ。明示した 0 は Ollama にも送る。Ollama OpenAI-compatible route では受け付けない。`--typical-p` は同じ sampling 機能と 0..1 の有限範囲で `generate` の Text Generation Web UI / KoboldCpp / Ollama native route に共有する。Text Generation Web UI/KoboldCpp は1.0を送り、Ollamaは省略時に field を送らない。Ollama では `typical_p` が現行 request schema に残り per-request 指定は可能だが deprecated で、明示すると server warning の対象になるため help と資料で明示する。現行 schema にあるため typed option は維持し、Ollama OpenAI-compatible route では拒否する。`--mirostat-tau` / `--mirostat-eta` は非負有限値として共有するが、既定値はTGで5/0.1、KoboldCppで0/0を保つ。DRY multiplier/base/allowed-lengthは同じAPI field、意味、0/1.75/2既定値、非負範囲であるため共有する。DRY sequence breakers はどちらも文字列列だが、既定はTextGenの改行/コロン/引用符/アスタリスクとKoboldCppの空配列で異なり、wire型もTextGenのJSON配列文字列とKoboldCppのJSON配列に分かれる。CLIは複数値、INIは同一keyの反復で値列を指定する。XTC threshold/probabilityもfield、意味、0.1/0既定値が一致するため共有し、両値を0..1で検証する。Smoothing Factorも両APIで同field・意味・0既定値・0以上の範囲を持つため共有する。Tail-Free Samplingも両APIで同field・意味・1既定値・0..1範囲を持つ。Top-AとTop-N-Sigmaもfieldとsampling semanticsが一致するため共通optionにする。Top-Aの既定値はTGの0/KoboldCppの1を保ち、Top-N-Sigmaは両backendで0（無効）とする。両方で有限・非負を検証する。
- 旧 option 名と INI key は受け付けない。help、設定例、仕様書、option inventory を同じ変更単位で更新し、README の代表例に対象名がある場合はその例も更新する。

## 実装順

1. 全 option の owner、意味、default、有効 command/backend、内部 consumer、INI key、資料参照を matrix 化する。登録一覧だけではなく、dispatch 分岐・設定 reader・backend adapter を追い、重複意味と backend 専用意味を確定する。
2. parser を二段階にする。第1段階は command/action、global option、backend selector を解決し、第2段階で選択した leaf command/backend の schema だけを使って CLI と INI を parse する。`--help` は command index と選択済み leaf の help を分ける。適用外 option/key と未対応 backend/task の組み合わせを明示的に拒否する。
3. endpoint/auth と raw request transport を task option から分離し、provider adapter が endpoint、認証方式、route default を供給する。設定に route override を指定した場合は adapter の default より優先する。
4. portable task/generation meaning と各 backend adapter の対応表を決める。backend が値を同じ意味で受け取れない option は共通 schema に登録せず、非対応を黙って無視しない。
5. `llm` 設定構造を task/API transport/provider extension の責務へ分ける。route override、provider-specific field、media/stream/WebSocket/management 操作は機能を保ったまま owner schema へ移す。共通値と provider override の優先順位を一箇所で定義する。
6. parser migration 完了後に旧 CLI/INI 名を受け付けないこと、help/INI/README/SPECIFICATION/API coverage が新 schema と一致することを確認し、build・回帰検証と未対応差分を記録する。

## 実装状態

- Provider option を誤って「LLM 共通」と説明していた source help group を改名した。
- `generate` の画像・音声・動画入力は Chat Completions だけで消費するため、既定の Completions mode で指定された場合は parser が拒否する。
- `generate` の file-backed audio は KoboldCpp、llama.cpp、Ollama、vLLM の公式 Chat Completions schema に合わせ、video は llama.cpp と vLLM に限定する。Ollama audio は OpenAI-compatible `/v1/chat/completions` へ自動 routing し、native `/api/chat` target が明示された場合は拒否する。backend ごとの wire schema を adapter で変換し、確認できない backend は file option を受け付けない。image input は別の backend capability に従う。
- vLLM / llama.cpp / Ollama の provider-owned option group を分離し、選択した backend の schema にだけ登録する。
- `--max-tokens`、`--temperature`、`--top-p` は6 text backend の `generate` と OpenAI-compatible completion/chat create、4つの Responses backend、LM Studio/Ollama/KoboldCpp native chat、Ollama/KoboldCpp native generate で共有する。Anthropic Messages は max tokens と stop sequence のみ共有し、sampling option は登録しない。明示値は `request-json` の対応 field を上書きし、その他の field は保持する。未指定 field は追加せず、backend/API 既定を使う。native chat は LM Studio の top-level `max_output_tokens` / `temperature` / `top_p`、Ollama/KoboldCpp の `options.num_predict` / `options.temperature` / `options.top_p` に変換する。native generate は Ollama/KoboldCpp の `options` 内の同じ field に変換する。[OpenAI Chat Completions](https://platform.openai.com/docs/api-reference/chat.md)、[Ollama API schema](https://github.com/ollama/ollama/blob/main/docs/openapi.yaml)。共通の値域は `--max-tokens` が1以上、`--temperature` と `--top-p` が有限値0..1で、適用外 command/backend では拒否する。
- Shared `--temperature` は0..1に制限する。LM Studio native prediction contract がこの値域を指定するため、より広い値域を受け付けるOpenAI-compatible endpointも含む共通optionでは全対応operationの共通範囲を使う。LM Studioは[公式 prediction config](https://github.com/lmstudio-ai/docs/blob/main/1_python/_7_api-reference/llm-prediction-config-input.md)でtemperatureを0..1としている。
- OpenAI Chat Completions は `max_tokens` を非推奨として `max_completion_tokens` を推奨する。vLLM Chat Completions adapter は明示した `--max-tokens` を `max_completion_tokens` に変換し、request JSON に同時指定された `max_tokens` を除去する。vLLM Completions と他5つの互換 Chat Completions backend は各APIで共通して受理される `max_tokens` を使う ([OpenAI API](https://developers.openai.com/api/reference/resources/chat.md), [vLLM ChatCompletionRequest](https://docs.vllm.ai/en/stable/api/vllm/entrypoints/openai/chat_completion/protocol/), [llama.cpp Chat Completions tests](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/tests/unit/test_chat_completion.py)).
- vLLM Chat Completions の request JSON に両 limit field があり、`--max-tokens` の明示値がない場合は競合を拒否する。
- OpenAI-compatible `completions create` / `chat-completions create` の `--stop-sequence` は OpenAI API の上限に合わせ最大4件とする。Messages/native API と raw `request-json.stop` の入力はこの制約の対象外 ([Completions API](https://developers.openai.com/api/reference/resources/completions.md), [Chat Completions API](https://developers.openai.com/api/reference/resources/chat.md)).
- parser は selector と config path を先に解決し、選択した command/backend の option description で CLI と INI を厳密に再解析する。provider group は backend selector に、ComfyUI/Editor/server API group は対応 command に制限する。未指定 command の汎用 help と `MakeOptionsDescription(cfg)` は全 option を表示する。
- Text Generation Web UI tokenize/decode は fixed `/v1/internal/encode` / `/v1/internal/decode` contract の専用 adapter を使うため、`--tokenize-target`、`--tokenize-json`、`--detokenize-target` は受け付けない。`--token-ids` は decode body に使うため受け付ける。
- `--llm-*` の45 option name はtask/API/provider meaning に移行し、旧名は受け付けない。Ollama、llama.cpp、vLLM の operation group と tokenize/embeddings/WebSocket の一部は leaf action 単位で登録する。KoboldCpp grammar conversion と Text Generation Web UI admin credential も対応 operation に限定し、後者は `models list|load|unload` と `loras list|load|unload` で受け付ける。
- Provider-only configuration is stored in the owning `TgParameters`, `KcParameters`, `OllamaParameters`, `VllmServerParameters`, `VllmOmniVoiceParameters`, or `LlamaCppParameters` type; the generic `LlmParameters` contains shared task, model selection, and transport state.
- Text Generation Web UI の generation field `n` / `prompt_lookup_num_tokens` は公開 option 名に露出させず、`--text-generation-webui-response-count` / `--text-generation-webui-prompt-lookup-token-count` で意味を表す。Completions API の `best_of` は upstream で未使用のため typed option を設けない。Stable Diffusion WebUI の `n_iter` も `--stable-diffusion-webui-iteration-count` とし、provider API の短縮 field は adapter 側だけに置く。
- `--request-json` は操作 allowlist で schema に登録し、固定 body/status-only 操作では parse 時に拒否する。`http-method`、`http-path`、generation/model endpoint target も使用する operation にだけ登録する。媒体 input、prompt/generation input、generated output、raw body/content-type/header、model selection、text generation behavior を consumer に沿って分割した。inventory は全340 long option（通常 option は339、`--help` を含む）の宣言 default、直接設定 binding、source registration gate を記録し、INI key は同一 long option name と確認済み。Text Generation Web UI と Stable Diffusion WebUI の Classifier-Free Guidanceを `--guidance-scale` に統合し、img2img の image guidance scale は別optionとした。Style-Bert-VITS2 の SDP/noise scale option は公開名を正式名称に変更した。ISSUES/DEVELOPMENT_PLAN の過去の作業記録にある旧名は記録当時の CLI を指す。
- Stable Diffusion WebUI generation の txt2img-only high-resolution/input-target と img2img-only input/mask/inpainting option は選択中 mode で消費するものに限定し、反対 mode で明示した CLI/INI value は拒否する。mode-independent generation fields と JSON extension override は両 mode 共通とする。
- `generate` では Text Generation Web UI と KoboldCpp が同じ「EOS tokenの生成抑止」を使うため、`--ban-end-of-sequence-token` に統一する。Config の既定値 `false` をTGの `ban_eos_token` またはKoboldCppの `use_default_badwordsids` として通常のrequest bodyに送り、明示した true/false は同じfieldを上書きする。両APIの現在の既定もfalseであり、trueはEOS tokenの生成を抑止する。
- KoboldCpp `rep_pen_range` と Text Generation Web UI `repetition_penalty_range` は、対象にする直近 token 数（`0` は全 context）という意味・既定値・非負整数範囲が一致するため、`generate` 限定の `--repetition-penalty-range` に統合した。各 backend の API field へ対応付ける。係数 `rep_pen` / `repetition_penalty` は `--repetition-penalty` に統合する。既定値は両backendで1.0（反復抑制なし）とし、Text Generation Web UIの公式[既定preset](https://github.com/oobabooga/textgen/blob/main/modules/presets.py)とKoboldCppの[API既定](https://koboldcpp.dev/samplers/)に合わせる。Text Generation Web UI は0より大きい有限値を受け付け、1未満は反復を促す。KoboldCpp はAPI下限に合わせ1以上の有限値を受け付ける。

- 共通 `--max-tokens` / `--temperature` / `--top-p` の parser regression は、6つの text backend の generate adapter と completion/chat request JSON、4つの Responses backend の request JSON、LM Studio native chat と Ollama/KoboldCpp native chat/generate の CLI request mapping、6つの Messages backend の max_tokens/stop_sequences mapping と sampling option 拒否、6つの OpenAI-compatible completion/chat backend の stop array override、Ollama/KoboldCpp native chat/generate の options.stop mappingを確認する。対応 API create operation 全 backend で `--model` body override と拡張 field 保持も検証する。

## 公開 backend ID / command / option 名

公開 backend selector は提供元を識別できる完全名に統一する。`--backend`、INI の `backend`、生成モード引数で同じ ID を使い、短縮 ID は受け付けない。ComfyUI の root command は `comfyui`、Stable Diffusion WebUI の API root command は `stable-diffusion-api` とする。

| 公開対象 | canonical name |
| --- | --- |
| backend ID | `text-generation-webui`, `koboldcpp`, `stable-diffusion-webui`, `style-bert-vits2`, `comfyui`, `lm-studio`, `llama-cpp`, `vllm`, `ollama` |
| root command | `comfyui`, `stable-diffusion-api` |
| provider-native task command | `native-chat`, `native-generate` (backend selected by `--backend`: LM Studio, Ollama, or KoboldCpp Ollama-compatible API) |
| provider/subsystem option prefix | `--text-generation-webui-*`, `--koboldcpp-*`, `--stable-diffusion-webui-*`, `--stable-diffusion-api-*`, `--style-bert-vits2-*`, `--comfyui-*`, `--ollama-*`, `--vllm-*`, `--llama-cpp-*` |

アプリケーション内の backend 設定識別子は正式名称を使い、公開 parser schema や INI key に実装構造を流出させない。外部 API が規定する route/header/body 名はそのまま保持する。

Text Generation Web UI の `--text-generation-webui-max-tokens-per-second` は upstream が streaming 時のみ適用するため、completions streaming の組合せに限定する。sampler priority の既定順序も upstream preset に合わせる。
Stable Diffusion WebUI の sampler selector は upstream の `sampler_name or sampler_index` に合わせ、sampler-index の明示時は既定 sampler-name を省略し、両 selector の明示指定は拒否する。
