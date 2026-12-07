# CLI オプション設計

## 目的

本書は、全バックエンドを同じ CLI から扱う公開 command/option の方針を定める。要求は [`REQUIREMENTS.md`](REQUIREMENTS.md) の REQ-006、進捗は [`ISSUES.md`](ISSUES.md) の ISS-038、実装済み仕様は [`SPECIFICATION.md`](SPECIFICATION.md)、source option registration inventory は [`CLI_OPTION_INVENTORY.md`](CLI_OPTION_INVENTORY.md) を参照する。

目標は option 数やコード量の削減ではない。全 backend の実質的な機能を維持し、共通 task/API 操作を一貫した方法で提供する。現行 CLI/INI 文法との互換性と旧名 alias は要件にしない。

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

共有 text-generation input の `--generation-prefix` / `--generation-suffix` は completions 専用、`--chat-file` は chat-completions 専用です。反対側 mode の明示指定は CLI/INI の両方で拒否し、`--paragraphs-file` は両 mode で利用できます。

Ollama の typed `generate` は既定の native `/api/generate`・`/api/chat` route では `--request-json` を受け付けません。`--completions-target /v1/completions` または `--chat-completions-target /v1/chat/completions` で OpenAI-compatible route を選ぶ場合に限り、mode と一致する route の追加 field を `--request-json` で指定できます。completion/chat それぞれの許可 field と型は adapter が検証し、native route や mode と一致しない route では CLI が拒否します。

`command_line_options.cpp` は option を task/backend group に分ける。従来はそれら全てを単一 `options_description` へ結合し、全 command の解析に使っていたため、個別 validation がない適用外 option も受理され得た。現在は selector/config path を先に解決し、command/backend の scoped schema で CLI と INI を厳密に再解析する。Boost.Program_options の自動 long-option guessing は無効化し、完全一致するoption名だけを受け付ける（明示宣言した `-h` などは利用可能）。一般設定は全 command に残し、PNG、server process、ComfyUI、Editor、Stable Diffusion、Text Generation Web UI、KoboldCpp、Ollama、vLLM、llama.cpp の group は対応 scope にだけ加える。Ollama account/blob/web/usage/model 操作、llama.cpp slot/stream/realtime、モデル操作 JSON、encode/decode、Embeddings create、backend-api WebSocket は leaf action に応じた group 登録を行う。HTTP reverse-proxy headers は実際に HTTP request を作る task 操作にだけ公開し、vLLM batch-chat/rerank/pooling/classify/score/generative-score/token-generation/render/derender/cohere-embed と llama.cpp rerank を含む。媒体入力は通常画像、画像編集、speech 操作、text generation の consumer に基づいて分けた。Stable Diffusion の connection/API/generation group と Style-Bert-VITS2 の voice-generation/Editor dictionary/output group も分離し、生成専用 field を API 操作や Editor の適用外操作で受理しない。

vLLM `server` 固有 option は全 server action に一括登録せず、pause/checkpoint/sleep/cache/profile/elastic/weight-transfer/collective-RPC/weight-checker/wake-up/abort/world-size の consumer action に限って CLI と INI の両 schema へ登録する。`--vllm-server-sleep-reset-connector` は `sleep` と `release-kv-cache` の両方で使う。適用外 action では unknown option として拒否する。

vLLM-Omni Videos は `videos create|create-sync|stream|stream-output|segment|depth|bodies|list|show|content|delete` を用意する。first-pass selector parse が unknown option で停止しないよう video 専用 option を all-options schema に含め、その後の strict schema では各 action に限定する。`--request-json` と `--model` は create/create-sync/segment/depth/bodies/stream/stream-output、`--input-video` は segment/depth/bodies、`--video-stream-events-file` は stream、`--video-output-controls-file` は stream-output、`--output-file` は create-sync/stream-output/content/depth/bodies、upload option は create/create-sync、video JSON file parts は bodies に限る。`videos stream` は Base64 の JPEG/PNG frame と PCM16 mono 16 kHz audio を含む JSON event array を順に WebSocket 送信し、応答 event を JSON Lines で出力する。`videos stream-output` は `session.start` を送信し、`video.chunk_metadata` と直後の binary frame を検証して fMP4 を順番通り保存する。optional control file は `video.start` 後の経過秒 `at` で順序付けた `session.playback` / `session.interaction` / `session.ping` / `session.stop` を指定する。これは固定 schedule で、player の停止や再生遅延を自動追跡しない。depth は `.mp4` / `.npz`、body vertices は `.npz` で保存する。SAM 3D Body は caller-supplied frame/person boxes を受け取り、SAM License 非OSS checkpoint の利用・配布条件は別途確認する。

従来の45件の `--llm-*` は意味別に移行し、source に `--llm-*` option は残していない。HTTP 操作は `--http-method` / `--http-path` / `--http-headers`、raw JSON/body は `--request-json` / `--request-body-file`、media input は `--input-image` / `--input-audio` / `--input-video`、モデル選択は `--model` とした。`--http-path` は route 選択や documented alias のある operation に登録し、fixed endpoint は adapter の path を使う。KoboldCpp の画像 generation/edit/single-image upscale は route 選択可能、catalog や progress 等の固定path operation は `--http-path` を受け付けない。`--http-headers` は追加 header を適用する操作だけ（4 backend の Responses create、6 backend の embeddings、Ollama Responses compaction、4 backend の health check、KoboldCpp の typed 画像操作と画像/LoRA catalog、vLLM と llama.cpp の LoRA 操作、KoboldCpp/llama.cpp/Ollama/vLLM の typed speech synthesis、vLLM-Omni の speech batch/audio generation、image/video operation と server run を含む）、`--model` は値を消費する operation だけに登録する。KoboldCpp config reload の server-side filename は model ID と区別して `--koboldcpp-config-filename` とした。task、route、body、header、model の scope を引き続き全 option matrix と照合する。

vLLM-Omni TTS は標準 vLLM の全モデル機能とは区別し、`speech create --backend vllm` の leaf scope に `--request-json`、`--model`、`--output-file`、API key と timeout options を登録する。route は `/v1/audio/speech` に固定し、JSON extension fields を保持する。バイナリ response format、raw audio stream、SSE の音声 event と usage を型付き operation で検証する。汎用 `backend-api stream` でも SSE bytes をそのまま利用できる。

vLLM-Omni の音声生成は TTS と区別し、`audio generate --backend vllm` に限定する。`POST /v1/audio/generate` へ raw JSON fields を保持して送り、指定形式と応答 content type を対応付けた非空 binary response を保存する。`--request-json`、`--model`、`--output-file` をこの leaf scope に登録し、モデル依存の diffusion fields は任意 JSON のまま渡す。

Typed `speech transcribe` で route override を公開するのは KoboldCpp と llama.cpp に限る。Text Generation Web UI、vLLM、Ollama は固定 transcription route を使うため、明示 `--http-path` と同名 INI key を拒否する。独自 route が必要な場合は `backend-api request` を使う。

llama.cpp の `speech transcribe` は multipart body 全体を `--request-body-file` と `--request-content-type` で受け取る。ファイル単体を読む `--input-audio` はこの操作では受け付けず、Text Generation Web UI/KoboldCpp/vLLM/Ollama の typed transcription と llama.cpp/vLLM realtime transcription で使う。

vLLM-Omni experimental independent stage execution は `server run --backend vllm --request-json` とする。object `stage_input` と任意の非負 `replica_id` を検証し、stage 間 payload と応答を変換せず保持する。`/v1/run` は upstream で明示的に有効化し、信頼 caller のみに公開する必要がある。長時間処理向け request timeout は共有 network option で指定する。

vLLM-Omni full-duplex Realtime は `speech duplex --backend vllm` とする。新規 session では `--request-json` を `session.update` の session object、繰り返し指定する `--websocket-send` を `session.created` 後に送る client JSON events として扱い、`--model` を session config へ適用する。`--vllm-omni-duplex-response-count` に達したら Hermit が `session.close` を送り、`session.closed` を待つ。切断済み session の再接続では `--vllm-omni-duplex-session-id`、`--vllm-omni-duplex-resume-token`、`--vllm-omni-duplex-last-server-event-seq` を使い、`autostart=0` で `session.resume` handshake を行う。受信済み server event sequence を `session.event_ack` で確認し、replay と再接続後の server events を JSON Lines で出力する。duplex plugin と `session_mode: duplex` が必要で、audio device の実 I/O は行わない。

vLLM-Omni OpenPI robot policy は `robot-policy session --backend vllm` とする。`--request-json` の `requests` array に複数の model-specific observation と `endpoint: reset` を記載し、接続直後の binary `policy_server_config` handshake を受けた後、各 infer/reset を同じ WebSocket connection で一件ずつ送受信する。infer request の `sampling_params.n` は、2以上なら response action array の batch 軸と照合する。NumPy array は `__ndarray__`、`dtype`、`shape`、Base64 の `data_base64` を持つ JSON object で表現し、server response array も JSON/Base64 marker に変換して JSON Lines で出す。モデル固有の観測 schema は正規化せずに維持し、policy server へ物理ロボット制御は行わない。


vLLM-Omni 画像生成は `images generate --backend vllm` から `POST /v1/images/generations` を呼ぶ。`--request-json` の OpenAI-compatible parameter を保持し、`n` に応じた PNG/JPEG/WebP base64 response または file response（単一画像 / 複数 ZIP）を検証して保存する。`--model`、`--output-file`、API key はこの operation で利用できる。画像 concept segmentation は独立した `images segment --backend vllm --input-image <file>` とし、multipart upload、prompt/boxes、PNG/RLE mask の schema を検証する。画像編集は `images edit --backend vllm --request-json <json>` から multipart `POST /v1/images/edits` を呼び、local image/mask upload または URL を受け付ける。JSON base64 response は要求数と形式署名を検証して保存し、`stream:true` は対応する multi-stage model の AR text delta、final image、`[DONE]` を検証する。

`--http-headers` は backend が追加 request header を受け取れる typed task operation にも適用する。vLLM の batch-chat、rerank、pooling、classify、score、generative-score、token-generation、render、derender、Cohere embed と、LM Studio/vLLM の Decisions、LM Studio/Ollama/vLLM の System One、llama.cpp rerank が対象で、CLI と INI の scope は実際の request builder と一致させる。

`models list` は6つの text backend、`models openai-list` は Text Generation Web UI、KoboldCpp、LM Studio、Ollama で追加 header を受け付け、各 model-list request に転送する。

モデル管理・詳細操作では LM Studio の `models show|load|unload|download|download-status`、Ollama の `models show|running|ollama-version|create|copy|delete|pull|push`、KoboldCpp の `models show|running|ollama-version|admin-list|reload-config` と `admin-state check|save|load|clear`、llama.cpp の `models load|unload|download|delete` が `--http-headers` を受け付け、backend request に転送する。対応する INI key も同じ scope を使う。

`generate` は6つの text backend すべてで `--http-headers` を受け付け、Completions/Chat Completions の通常・streaming request と内部 token-count preflight request に転送する。Stable Diffusion WebUI の `generate` も同 option を受け付け、TCP/HTTP の両実行経路で画像生成 request に転送する。INI の `http-headers` も同じ scope を使う。

Style-Bert-VITS2 の `generate`、全 typed `editor` action、`models editor-list` は追加 HTTP header を受け付け、FastAPI または Editor API request に転送する。INI の `http-headers` も同じ scope を使う。

llama.cpp の native `completion create`、`infill complete`、`chat-control reasoning-end`、`stream-session resume|lookup|cancel` と KoboldCpp の `generation stream|check|abort|logprobs` も追加 header を受け付け、各 HTTP request に転送する。

llama.cpp の `responses count-tokens` と `chat-completions count-tokens` も `--http-headers` を受け付け、専用 token-count request に転送する。CLI と scoped INI は同じ leaf scope を使う。

Anthropic `messages count-tokens` は vLLM と llama.cpp で `--http-headers` を受け付け、token-count request に追加 header を転送する。CLI と scoped INI は同じ backend scope を使う。

`web search` は KoboldCpp と Ollama、`web fetch` は Ollama で `--http-headers` を受け付ける。Ollama は hosted/local 両方の web endpoint に転送し、CLI と INI の scope は一致させる。

Ollama の `native-generate create` も `--http-headers` を受け付け、non-streaming と NDJSON streaming の `/api/generate` request に転送する。

Text Generation Web UI の `usage show`、`moderations create`、`images generate`、`models info|load|unload`、`generation stop`、`logits get`、`chat-prompt create`、`loras list|load|unload` も `--http-headers` を受け付け、typed request に転送する。INI の `http-headers` は同じ scope を使う。

vLLM `render create` は request JSON に `model` を持てるため、`--model` を受け付けて明示値で body field を上書きする。`derender` と token-generation は model を選ぶ request field を持たないため対象外とする。

vLLM-Omni voice registry は `voices list|upload|delete --backend vllm` に集約する。upload/delete は mutation 前に一覧を取得し、built-in voice との衝突、上書き許可、削除対象の存在を確認する。voice 名は path traversal を避ける ASCII identifier に制限し、既存 uploaded voice の上書きには明示的な `--replace-voice` を要求する。

vLLM の Cohere Chat v2 は `cohere-chat create|stream --backend vllm` として独立させる。Cohere request JSON と vLLM response envelope を扱い、明示 `--model` は body の model を上書きする。Typed streaming は Cohere v2 event lifecycle を検証しながら元の SSE chunk を保つ。server 側の任意 Cohere SDK / `VLLM_ENABLE_COHERE_API=1` と route prefix 認証を資料に明記する。Cohere render は typed `render create` に統合する。

## option namespace inventory

`Hermit/cli/command_line_options.cpp` には `--help` を含む349件の long option が登録されている（通常 option は348件。短縮 alias を除く）。宣言行を基準に prefix ごとに数えた構成は次のとおりである。prefix は現行登録名の分類であり、全てが共通性・適用 scope の正しさを意味しない。

| 現行 prefix/group | 件数 | 現在の主な owner |
| --- | ---: | --- |
| `llm-*` | 0 | namespace を廃止。HTTP/task/backend owner へ移行済み |
| `text-generation-webui-*` | 30 | Text Generation Web UI provider fields/admin key/billing usage filters |
| `koboldcpp-*` | 17 | KoboldCpp provider generation/Admin fields |
| `stable-diffusion-webui-*` | 78 | Stable Diffusion WebUI generation fields |
| `stable-diffusion-api-*` | 15 | Stable Diffusion API / Gradio operations |
| `comfyui-*` | 39 | ComfyUI prompt/API/asset/userdata fields |
| `style-bert-vits2-*` | 26 | Style-Bert-VITS2 / Editor fields |
| `ollama-*` | 12 | Ollama account/cloud/blob/model route fields |
| `vllm-*` | 20 | vLLM server / vLLM-Omni options |
| `llama-cpp-*` | 6 | llama.cpp専用 stream/slot/realtime options（namespace移行済み） |
| `backend-*` | 2 | LLM系HTTP backendの共通接続先 host/port |
| `api-key` | 1 | 認証を適用する operation のみで共有。backend/provider が認証方式を決める |
| application/task/transport/other | 103 | help、logging、iteration、process、network、HTTP/request/task、embedding/tokenization、shared generation behavior、vLLM-Omni voice registry options 等 |

旧 `--llm-*` namespace の後継名は以下の option inventory と各 option group に記録する。sourceと台帳のoption名集合は Windows では `./build.ps1 check-cli-option-inventory`、POSIX では `bash ./bootstrap-posix-toolchain.sh check-cli-option-inventory` で検証する。移行先は実際の reader/command/backend と意味を照合して決め、旧名は受け付けない。

```text
text-generation-webui-admin-key, request-body-file, request-content-type, http-headers, http-method, request-json, http-path, websocket-receive-count, websocket-send, websocket-send-binary-file, comfyui-api-websocket-send-binary-file, stable-diffusion-api-websocket-send-binary-file, input-audio, chat-completions-target, chat-file, code-block-extract, completions-target, detokenize-target, embedding-input, embedding-options, embedding-target, embedding-token-ids, generation-prefix, generation-suffix, input-image, input-images, input-mask, koboldcpp-json-to-grammar, max-completion-iterations, min-completion-tokens, generation-mode, model, model-action-json, ollama-model-action-target, ollama-model-info-json, ollama-model-info-target, models-target, output-file, paragraphs-file, prompt, prompt-file, reasoning-prefix, reasoning-suffix, ollama-running-models-target, token-count-target, token-ids, tokenize-json, tokenize-target, input-video
```
## 設計原則

1. 共通 option は値の意味、単位、既定値、検証規則が同一で、adapter が意味を保って変換できる場合に限る。同じ語の API field があるだけでは共有しない。
2. option の所有範囲は task/command を基準に決める。`llm` を画像・音声・汎用 backend API を含む root namespace にしない。
3. backend 固有機能は backend ID と feature を示す namespace に置く。共有のため provider-specific semantics を隠さない。
4. leaf command と選択 backend に応じた option schema を使い、適用外 option は parse 時に拒否する。
5. transport と payload を分ける。raw API の method/path/header/body-file は transport、JSON request body は `--request-json` のように明示する。typed task option は vendor JSON field 名に依存させない。
6. typed backend command は共通の backend selection、endpoint override、credential input を使い、各 provider の既定 endpoint と auth scheme は adapter が扱う。
7. option と INI key は小文字 kebab-case。command/task/backend の意味順で命名し、同義語と無用な領域 prefix を重ねない。`ws` など機能名の略記を避け、`websocket` のように読み下せる語を使う。
8. option 整理を理由に既存の API operation、task、stream/WebSocket、media、model/server 管理機能を削除しない。
9. Sampler option はbackend間で意味が一致する場合に共有する。DRY (Don't Repeat Yourself)、XTC (Exclude Top Choices)、Min-P、Top-K、Mirostatのような上流が定める手法名はCLI名に残せるが、helpとguideには略称の展開と役割を記載する。API field名はwire mapping用の識別子であり、利用者向けoption名の規範にはしない。

## 目標 option family

| 所有範囲 | 目標例 | 規則 |
| --- | --- | --- |
| application | `--config`, `--path-base`, `--logging-level`, `--iteration-count`, `--network-request-timeout` | command をまたいで意味が同じ実行環境設定のみ |
| backend connection and selection | `--backend`, `--backend-host`, `--backend-port`, `--api-key`, `--model` | host/port は backend command に、credential と model は各値を消費する operation にだけ登録。KoboldCpp の public model/info routes では `--api-key` を拒否し、部分保護された `models model` と `models list --models-target <protected-route>` では受け付ける。vLLM の `/tokenize`・`/detokenize` と root-level `server` routes は API-key middleware の対象外のため `--api-key` を拒否し、reverse proxy 認証には `--http-headers` を使う。server actions は middleware が保護する `/v1`、`/v2`、`/inference`、`/cohere` prefix の route のみ `--api-key` を受け付ける。`--model` は generate と対応 API 操作で model を明示する。request JSON の model field を持つ create API では body を上書きし、llama.cpp chat-control では API の model query parameter に変換する。値を消費しない operation には登録しない。backend default は保持 |
| task input/output | `--prompt`, `--input-image`, `--input-audio`, `--input-video`, `--output-file` | 意味の共通する task に限定 |
| guidance | `--guidance-scale`, `--stable-diffusion-webui-image-guidance-scale` | Text Generation Web UI と Stable Diffusion WebUI で同じ classifier-free guidance scale を共有し、backendごとの既定値を維持する。img2img image guidance scale は別optionとする。 |
| generation randomness | `--seed` | text generation backend と Stable Diffusion WebUI の `generate` で同じ seed option を使い、provider field へ adapter mapping する。KoboldCpp の `sampler_seed` 共通有効範囲 `1..999999` にそろえ、Stable Diffusion WebUI の provider 固有 seed 名は廃止する。 |
| portable text generation | `--temperature`, `--top-p`, `--max-tokens`, `--presence-penalty`, `--frequency-penalty`, `--dynamic-temperature-exponent`, `--stop-sequence`, `--smoothing-factor`, `--dry-multiplier`, `--dry-allowed-length`, `--dry-base`, `--dry-sequence-breakers`, `--xtc-threshold`, `--xtc-probability`, `--min-p`, `--mirostat-mode`, `--mirostat-tau`, `--mirostat-eta`, `--top-k`, `--typical-p`, `--tail-free-sampling`, `--top-a`, `--top-n-sigma`, `--repetition-penalty` | `generate`、OpenAI-compatible `completions create` / `chat-completions create`、対応4 backend の `responses create` に加え、LM Studio/Ollama の `native-chat create` と Ollama の `native-generate create` で max-token/sampling option を共有する。`--min-p` は両 backend で同じ相対確率閾値の意味と0..1範囲を持つため `generate` に限って共有し、既定値は0（無効）とする。Text Generation Web UIの[公式既定preset](https://github.com/oobabooga/textgen/blob/main/modules/presets.py)とKoboldCppの[標準sampler設定](https://koboldcpp.dev/samplers/)に一致する。`--top-k` も同じ候補 token 数の意味、非負整数範囲、0の既定値を持つため同じ2 backendで共有する。`--mirostat-mode` はどちらも0..2の整数、0既定値で無効・1/2は各versionを選ぶため共有する。`--typical-p` も同じsampling semantics/default/rangeを持つ Text Generation Web UI と KoboldCpp の `generate` に限って共有する。`--tail-free-sampling` は同じ`tfs` field、意味、1既定値、0..1範囲を持つ。`--top-a` は両APIで同じ cutoff semantics/field、非負範囲を持ち、既定値の差はbackend別に保つ。`--top-n-sigma` は両APIで平均log probabilityの標準偏差 cutoffを表し、TG `top_n_sigma` / KoboldCpp `nsigma`へ変換する。既定値は両backendで0（無効）とする。Text Generation Web UIの公式[既定preset](https://github.com/oobabooga/textgen/blob/main/modules/presets.py)も0。`--stop-sequence` は6つの `generate` backendで共通化し、Text Generation Web UI/LM Studio/llama.cpp/vLLM は `stop`、KoboldCpp は `stop_sequence`、Ollama は `options.stop` に変換する。明示値がない場合は各 backend の既定動作を保ち、Text Generation Web UI の既存既定 stop 値も維持する。OpenAI-compatible completion/chat create は `stop` array、Ollama native chat/generate は `options.stop`、Anthropic Messages create は `stop_sequences` に変換する。native API は明示値を body field / Ollama `options` field に mapping し、その他の JSON field は保持する。Messages sampling field は API での存在だけでは portable と判断しない。Anthropic は新しいモデルで non-default の temperature / top_p を拒否し、モデル世代によって併用条件も異なるため、model を個別に判定できない共通 option にはせず、必要な場合は `--request-json` で明示する ([Anthropic parameter deprecations](https://docs.anthropic.com/en/docs/about-claude/model-deprecations)、[Claude 4 migration](https://docs.anthropic.com/en/docs/about-claude/models/migrating-to-claude-4))。request で未指定 field は補わず、backend/API の既定動作に任せる。`--repetition-penalty` は field semantics が共通するため共有し、KoboldCpp API の下限1を選択 backend に基づいて検証する。`--seed` は6 text backend と Stable Diffusion WebUI の `generate`、および OpenAI-compatible completion/chat create で共有する。1..999999 の明示値を TG `seed`、KoboldCpp `sampler_seed`、Ollama `options.seed`、Stable Diffusion `seed`、その他の text backend `seed` field へ写像し、request create では未指定 field を補わない。`generate` では明示 seed を反復ごとに固定し、`--random-seed` との併用を拒否する。`--random-seed` は `-1` または1..999999を受け付け、`-1` は各反復でこの共通範囲から乱数 seed を選ぶ。`--presence-penalty` は text `generate` と OpenAI-compatible completion/chat create の6 backend、および Ollama native chat/generate create に適用し、TG/KoboldCpp/OpenAI-compatible request では `presence_penalty`、Ollama native では `options.presence_penalty` へ写像する。有限値 -2..2 を検証する。`--frequency-penalty` は `generate` と OpenAI-compatible create の Text Generation Web UI、LM Studio、llama.cpp、vLLM、Ollama、および Ollama native chat/generate create に適用する。`--dry-sequence-breakers` はText Generation Web UIとKoboldCppのgenerateでDRY matchingを区切る文字列列を共有し、省略時の既定列（TextGenは改行・コロン・引用符・アスタリスク、KoboldCppは空列）を保つ。共通CLIの複数文字列をTextGenのJSON配列表記文字列とKoboldCppの配列へ変換する。仕様は[TextGen parameters](https://github.com/oobabooga/textgen/wiki/03-%E2%80%90-Parameters-Tab)と[KoboldCpp API schema](https://github.com/LostRuins/lite.koboldai.net/blob/main/koboldcpp_api.json)を参照。`--dynamic-temperature-exponent` はText Generation Web UIとKoboldCppで同じ曲線指数を意味し、1.0既定値、有限値として共有する。Text Generation Web UIの `dynatemp_exponent` とKoboldCppの同名fieldへ写像する ([Text Generation Web UI parameters](https://github.com/oobabooga/textgen/wiki/03-%E2%80%90-Parameters-Tab)、[KoboldCpp API schema](https://github.com/LostRuins/lite.koboldai.net/blob/main/koboldcpp_api.json))。KoboldCppは`frequency_penalty`を`presence_penalty`のaliasとして扱うため除外する ([KoboldCpp API schema](https://github.com/LostRuins/lite.koboldai.net/blob/main/koboldcpp_api.json))。Presence penalty の mapping は [Text Generation Web UI](https://github.com/oobabooga/textgen/blob/main/modules/api/typing.py)、[LM Studio](https://lmstudio.ai/docs/developer/openai-compat/chat-completions)、[llama.cpp](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md)、[Ollama](https://github.com/ollama/ollama/blob/main/api/types.go)、[vLLM SamplingParams](https://docs.vllm.ai/en/stable/api/vllm/sampling_params/) の API field と照合する。両penaltyは有限値 -2..2 で検証し、raw request JSON では明示値だけを上書きする。
| raw API | `--http-method`, `--http-path`, `--http-headers`, `--request-json`, `--request-body-file` | `backend-api request|stream` は対応 LLM backend の任意 JSON body に `--request-json` を使い、KoboldCpp MCP も JSON body を受け付ける。すべての HTTP API vLLM `server` action は `--http-headers` をHTTP requestへ渡し、process `start|stop` では拒否する。transport と body option は対応する raw request または typed operation にだけ登録。追加 header は適用実装がある LLM HTTP/WebSocket handshake、embeddings、Ollama Responses compaction、KoboldCpp JSON-to-grammar conversion/MCP と Ollama blob、speech transcription/translation/synthesis、KoboldCpp music prepare/generate/transcription、llama.cpp Vertex AI predict、realtime speech、vLLM batch speech/audio generation/image operation、Stable Diffusion API と画像生成、ComfyUI operationで共有する |
| provider extension | `--<backend-id>-<feature>-<field>` | provider 固有または portable mapping のない機能 |
| operation input | command に固有の入力名 | 他 operation の JSON/body/flag と混同しない |

Web search は共通の `web search --backend <id> --query <text>` を使う。provider ごとの検索範囲や結果数など、意味を共有できない項目だけ provider option として追加する。

`--seed` は6つのテキスト backend と Stable Diffusion WebUI の `generate`、および6 text backend の OpenAI-compatible completion/chat create で共有する。各 API は同じ RNG seed 概念を持つが、field は `seed`、KoboldCpp native `sampler_seed`、Ollama native `options.seed` に分かれるため adapter が変換する。KoboldCpp native が定める有効範囲との共通範囲1..999999を採用し、Stable Diffusion WebUI の txt2img/img2img `seed` にもこの値域を送る。request JSON の `seed` は明示した `--seed` だけで上書きする。根拠: [Text Generation Web UI OpenAI API](https://github.com/oobabooga/textgen/wiki/12-%E2%80%90-OpenAI-API)、[KoboldCpp API schema](https://github.com/LostRuins/lite.koboldai.net/blob/main/koboldcpp_api.json)、[LM Studio chat completion parameters](https://lmstudio.ai/docs/developer/openai-compat/chat-completions)、[llama.cpp server API](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md)、[vLLM chat request schema](https://docs.vllm.ai/en/stable/api/vllm/entrypoints/openai/chat_completion/protocol/)、[Ollama API](https://github.com/ollama/ollama/blob/main/docs/api.md)、[AUTOMATIC1111 txt2img API test payload](https://github.com/AUTOMATIC1111/stable-diffusion-webui/blob/master/test/test_txt2img.py).

共通 option は adapter mapping を確認できた範囲から段階的に追加する。未対応値を黙って捨てず、明確な validation error または provider extension にする。

## namespace 移行

- `--llm-*` は登録しない。接続、HTTP transport、task/media input、embedding/tokenization、provider-specific option を、それぞれ owner を示す名前へ移行した。
- vLLM `--vllm-server-*` と llama.cpp `--llama-cpp-*` は owner namespace へ移行済み。残る provider option も所有 command/backend group に整理する。
- `--request-json` は command/backend ごとに異なる request JSON を渡す。raw API、typed task の拡張 body、provider operation body の scope と validation を call site ごとに限定する。
- `--text-generation-webui-*` / `--koboldcpp-*` generation options は意味・範囲・既定値を比較し、portable adapter が成立したものだけ共通化する。`--min-p`は0..1範囲・0既定値（無効）で`--mirostat-mode`、`--top-k`、`--typical-p`、`--tail-free-sampling`と同じくgenerateに限り共有し、各API fieldへ変換する。`--mirostat-tau` / `--mirostat-eta` は非負有限値として共有するが、既定値はTGで5/0.1、KoboldCppで0/0を保つ。DRY multiplier/base/allowed-lengthは同じAPI field、意味、0/1.75/2既定値、非負範囲であるため共有する。XTC threshold/probabilityもfield、意味、0.1/0既定値が一致するため共有し、両値を0..1で検証する。Smoothing Factorも両APIで同field・意味・0既定値・0以上の範囲を持つため共有する。Tail-Free Samplingも両APIで同field・意味・1既定値・0..1範囲を持つ。Top-AとTop-N-Sigmaもfieldとsampling semanticsが一致するため共通optionにする。Top-Aの既定値はTGの0/KoboldCppの1を保ち、Top-N-Sigmaは両backendで0（無効）とする。両方で有限・非負を検証する。
- 旧 option 名と INI key は受け付けない。help、README、設定例、仕様書を同じ変更単位で更新する。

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
- `generate`、OpenAI-compatible `completions create` / `chat-completions create`、4つの Responses backend、LM Studio/Ollama の native chat、Ollama native generate で `--max-tokens`、`--temperature`、`--top-p` を共有する。native chat は LM Studio で `max_output_tokens` / `temperature` / `top_p`、Ollama で `options.num_predict` / `options.temperature` / `options.top_p`、native generate は Ollama `options` 内の同じ field に mapping する。6つの Anthropic Messages backend では `--max-tokens` と `--stop-sequence` を共有するが、sampling option は登録しない。generate の `--stop-sequence` は6 backendに登録し、API fieldへ backend ごとに変換する。OpenAI-compatible completion/chat の6 backendでも `stop` arrayに、Ollama native chat/generateでは `options.stop`に変換する。[OpenAI Chat Completions](https://platform.openai.com/docs/api-reference/chat/create)、[Ollama API schema](https://github.com/ollama/ollama/blob/main/docs/openapi.yaml)。明示値は `request-json` の対応 field を上書きし、その他の field は保持する。未指定 field は追加せず、backend/API 既定を使う。共通の値域は `--max-tokens` が1以上、`--temperature` と `--top-p` が0から1とし、適用外 command/backend では拒否する。
- Shared `--temperature` は0..1に制限する。LM Studio native prediction contract がこの値域を指定するため、より広い値域を受け付けるOpenAI-compatible endpointも含む共通optionでは全対応operationの共通範囲を使う。LM Studioは[公式 prediction config](https://github.com/lmstudio-ai/docs/blob/main/1_python/_7_api-reference/llm-prediction-config-input.md)でtemperatureを0..1としている。
- OpenAI Chat Completions は `max_tokens` を非推奨として `max_completion_tokens` を推奨する。vLLM Chat Completions adapter は明示した `--max-tokens` を `max_completion_tokens` に変換し、request JSON に同時指定された `max_tokens` を除去する。vLLM Completions と他5つの互換 Chat Completions backend は各APIで共通して受理される `max_tokens` を使う ([OpenAI API](https://developers.openai.com/api/reference/resources/chat.md), [vLLM ChatCompletionRequest](https://docs.vllm.ai/en/stable/api/vllm/entrypoints/openai/chat_completion/protocol/), [llama.cpp Chat Completions tests](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/tests/unit/test_chat_completion.py)).
- OpenAI-compatible `completions create` / `chat-completions create` の `--stop-sequence` は OpenAI API の上限に合わせ最大4件とする。Messages/native API と raw `request-json.stop` の入力はこの制約の対象外 ([Completions API](https://developers.openai.com/api/reference/resources/completions.md), [Chat Completions API](https://developers.openai.com/api/reference/resources/chat.md)).
- parser は selector と config path を先に解決し、選択した command/backend の option description で CLI と INI を厳密に再解析する。provider group は backend selector に、PNG/ComfyUI/Editor/server process group は対応 command に制限する。未指定 command の汎用 help と `MakeOptionsDescription(cfg)` は全 option を表示する。
- `--llm-*` の45 option name はtask/API/provider meaning に移行し、旧名は受け付けない。Ollama、llama.cpp、vLLM の operation group と tokenize/embeddings/WebSocket の一部は leaf action 単位で登録する。KoboldCpp grammar conversion と Text Generation Web UI admin credential も対応 operation に限定する。
- Provider-only configuration is stored in the owning `TgParameters`, `KcParameters`, `OllamaParameters`, `VllmServerParameters`, `VllmOmniVoiceParameters`, or `LlamaCppParameters` type; the generic `LlmParameters` contains shared task, model selection, and transport state.
- Local process control is exposed only as `server start|stop`. The required executable is named `--executable`; start-only arguments and readiness-check settings use `--arguments`, `--ready-host`, `--ready-port`, `--ready-retry-count`, and `--ready-retry-delay-ms`. Starting or stopping without an executable is rejected.
- Text Generation Web UI の generation field `n` / `prompt_lookup_num_tokens` は公開 option 名に露出させず、`--text-generation-webui-response-count` / `--text-generation-webui-prompt-lookup-token-count` で意味を表す。Completions API の `best_of` は upstream で未使用のため typed option を設けない。Stable Diffusion WebUI の `n_iter` も `--stable-diffusion-webui-iteration-count` とし、provider API の短縮 field は adapter 側だけに置く。
- `--request-json` は操作 allowlist で schema に登録し、固定 body/status-only 操作では parse 時に拒否する。`http-method`、`http-path`、generation/model endpoint target も使用する operation にだけ登録する。媒体 input、prompt/generation input、generated output、raw body/content-type/header、model selection、text generation behavior を consumer に沿って分割した。inventory は全349 long option（通常 option は348、`--help` を含む）の宣言 default、直接設定 binding、source registration gate を記録し、INI key は同一 long option name と確認済み。Text Generation Web UI と Stable Diffusion WebUI の Classifier-Free Guidanceを `--guidance-scale` に統合し、img2img の image guidance scale は別optionとした。条件変数の command/backend/action 展開、全 consumer の意味・既定値・adapter mapping、README/API coverage の機能説明の全体同期は継続中。Style-Bert-VITS2 の SDP/noise scale option は公開名を正式名称に変更した。ISSUES/DEVELOPMENT_PLAN の過去の作業記録にある旧名は記録当時の CLI を指す。
- Stable Diffusion WebUI generation の txt2img-only high-resolution/input-target と img2img-only input/mask/inpainting option は選択中 mode で消費するものに限定し、反対 mode で明示した CLI/INI value は拒否する。mode-independent generation fields と JSON extension override は両 mode 共通とする。
- `generate` では Text Generation Web UI と KoboldCpp が同じ「EOS tokenの生成抑止」を使うため、`--ban-end-of-sequence-token` に統一する。明示された値だけをTGの `ban_eos_token` またはKoboldCppの `use_default_badwordsids` に対応させ、未指定時は既存のbackend既定値を保つ。
- KoboldCpp `rep_pen_range` と Text Generation Web UI `repetition_penalty_range` は、対象にする直近 token 数（`0` は全 context）という意味・既定値・非負整数範囲が一致するため、`generate` 限定の `--repetition-penalty-range` に統合した。各 backend の API field へ対応付ける。係数 `rep_pen` / `repetition_penalty` は `--repetition-penalty` に統合する。既定値は両backendで1.0（反復抑制なし）とし、Text Generation Web UIの公式[既定preset](https://github.com/oobabooga/textgen/blob/main/modules/presets.py)とKoboldCppの[API既定](https://koboldcpp.dev/samplers/)に合わせ、KoboldCppではAPI下限1を検証する。

- 共通 `--max-tokens` / `--temperature` / `--top-p` の parser regression は、6つの text backend の generate adapter と completion/chat request JSON、4つの Responses backend の request JSON、LM Studio/Ollama native chat と Ollama native generate の JSON mapping、6つの Messages backend の max_tokens/stop_sequences mapping と sampling option 拒否、6つの OpenAI-compatible completion/chat backend の stop array override、Ollama native chat/generate の options.stop mappingを確認する。対応 API create operation 全 backend で `--model` body override と拡張 field 保持も検証する。

## 公開 backend ID / command / option 名

公開 backend selector は提供元を識別できる完全名に統一する。`--backend`、INI の `backend`、生成モード引数で同じ ID を使い、短縮 ID は受け付けない。ComfyUI の root command は `comfyui`、Stable Diffusion WebUI の API root command は `stable-diffusion-api` とする。

| 公開対象 | canonical name |
| --- | --- |
| backend ID | `text-generation-webui`, `koboldcpp`, `stable-diffusion-webui`, `style-bert-vits2`, `comfyui`, `lm-studio`, `llama-cpp`, `vllm`, `ollama` |
| root command | `comfyui`, `stable-diffusion-api` |
| provider-native task command | `native-chat`, `native-generate` (backend selected by `--backend`) |
| provider/subsystem option prefix | `--text-generation-webui-*`, `--koboldcpp-*`, `--stable-diffusion-webui-*`, `--stable-diffusion-api-*`, `--style-bert-vits2-*`, `--comfyui-*`, `--ollama-*`, `--vllm-*`, `--llama-cpp-*` |

アプリケーション内の backend 設定識別子は正式名称を使い、公開 parser schema や INI key に実装構造を流出させない。外部 API が規定する route/header/body 名はそのまま保持する。
