# Hermit 技術仕様書

この文書は Hermit の利用に必要な現行仕様です。command、option、設定、backend ごとの動作、macro、入出力、エラーを記載します。各 command の操作方法、option の値域・既定値・適用範囲、設定方法、request と response の扱いは該当する節を参照してください。

## 内容

- [概要](#概要)
- [対応環境](#対応環境)
- [アプリケーション固有用語](#アプリケーション固有用語)
- [起動コマンドと設定](#起動コマンドと設定)
  - [共通オプション](#共通オプション)
  - [コマンドラインオプション一覧](#コマンドラインオプション一覧)
  - [テキスト生成オプション](#テキスト生成オプション)
  - [画像・音声・ComfyUI](#画像音声comfyui)
- [マクロ言語](#マクロ言語)
  - [サポート範囲](#サポート範囲)
  - [基本構文](#基本構文)
  - [組み込み変数](#組み込み変数)
  - [組み込み関数](#組み込み関数)
- [ファイルとログ](#ファイルとログ)
- [エラーと終了状態](#エラーと終了状態)
- [関連資料](#関連資料)

## 概要

Hermit は、ローカルまたはネットワーク上の生成 AI server を CLI から利用するツールです。本書は利用可能な command、backend、設定、macro と生成結果の扱いを説明します。

## 対応環境

Windows x64 では build と実行を確認しています。Linux/macOS は実行環境で検証しておらず、対応状況は未確認です。

## アプリケーション固有用語

| 用語 | 意味 | 関連する指定 |
| --- | --- | --- |
| text-generation-webui / koboldcpp / lm-studio / llama-cpp / vllm / ollama | Text Generation Web UI、KoboldCpp、OpenAI 互換 LLM server 3種、Ollama native API と KoboldCpp Ollama-compatible API のテキスト生成モード。 | `--backend` |
| stable-diffusion-webui / style-bert-vits2 / comfyui | Stable Diffusion 画像生成・`stable-diffusion-api` 操作 / Style-Bert-VITS2 / ComfyUI の連携モード。 | `--backend` |
| LLM | 大規模言語モデル。テキスト生成の接続先。 | `--backend`, `--model`, `--prompt` |
| Completions | prompt 文字列を送る生成 API。 | `--generation-mode completions` |
| Chat Completions | messages 配列と会話履歴を使う生成 API。 | `--generation-mode chat-completions` |
| prompt | 生成要求としてバックエンドへ渡す入力文。 | `--prompt`, `--stable-diffusion-webui-prompt` など |
| generation prefix / suffix | 生成前後に自動付加する文字列。 | `--generation-prefix`, `--generation-suffix` |
| macro | prompt 内で展開される変数記法。 | `--variable`, 組み込みマクロ |
| context | macro 名と値を保持する評価環境。 | `--variable` |
| iteration | 現在の反復番号（1 始まり）。 | 組み込み変数 `iteration` |
| token count | prompt のトークン数。上限超過時の分割・継続判定に使う。 | `--token-count-target` |
| LRU cache | 生成済み入力・応答を保存して再利用するキャッシュ。 | backend の server-side 機能。slot cache は `slot-cache` command から操作する。 |
| base path | 相対パスを解決する基準ディレクトリ。 | `--path-base` |

## 起動コマンドと設定

CLI は位置引数のサブコマンドで操作を選択し、生成・モデル一覧取得で `--backend` を指定します。

```text
Hermit generate --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama|stable-diffusion-webui|style-bert-vits2|comfyui> [options]
Hermit server shutdown --backend koboldcpp [options]
Hermit server slots --backend llama-cpp [--llama-cpp-fail-on-no-slot] [options]
Hermit slot-cache <save|restore|erase> --backend llama-cpp --llama-cpp-slot-id <id> [--llama-cpp-slot-cache-file <name>] [options]
Hermit server metrics --backend llama-cpp [--model <model-id>] [options]
Hermit server properties --backend llama-cpp [--model <model-id>] [options]
Hermit server properties --backend koboldcpp [options]
Hermit apply-template create --backend llama-cpp --request-json <json> [options]
Hermit infill complete --backend llama-cpp --request-json <json> [options]
Hermit speech create --backend llama-cpp [--http-path </v1/audio/speech|/audio/speech|/tts>] --request-json <json> [--model <id>] [options]
Hermit speech create --backend llama-cpp [--http-path /tts] --request-body-file <multipart-body> --request-content-type <type> [options]
Hermit speech create --backend koboldcpp [--http-path </api/extra/tts|/v1/audio/speech|/audio/speech|/tts_to_audio>] --request-json <json> [options]
Hermit speech create --backend ollama --request-json <json> [--model <id>] [options]
Hermit speech create --backend vllm --request-json <json> [--model <id>] [options]
Hermit audio generate --backend vllm --request-json <json> [--model <id>] [--output-file <path>] [options]
Hermit speech batch --backend vllm --request-json <json> [--model <id>] [--output-file <path>] [options]
Hermit speech stream --backend vllm (--prompt <text>|--prompt-file <file>) [--request-json <session-config>] [--model <id>] [options]
Hermit speech duplex --backend vllm (--model <id> --request-json <session-config> --websocket-send <JSON event>... | --vllm-omni-duplex-session-id <id> --vllm-omni-duplex-resume-token <token> --vllm-omni-duplex-last-server-event-seq <n>) [--vllm-omni-duplex-response-count <count>] [options]
Hermit robot-policy session --backend vllm --request-json <session-script> [options]
Hermit videos create --backend vllm --request-json <json> [--model <id>] [--video-upload <field=path> ...] [options]
Hermit videos create-sync --backend vllm --request-json <json> --output-file <file> [--video-upload <field=path> ...] [options]
Hermit videos stream --backend vllm --video-stream-events-file <json> [--request-json <session-config>] [--model <id>] [options]
Hermit videos stream-output --backend vllm --request-json <session-start> [--model <id>] --output-file <file> [--video-output-controls-file <json>] [options]
Hermit videos segment --backend vllm --input-video <file> [--request-json <json>] [--model <id>] [options]
Hermit videos depth --backend vllm --input-video <file> [--request-json <json>] [--model <id>] [--output-file <base>] [options]
Hermit videos bodies --backend vllm --input-video <file> [--request-json <json>] [--video-frames-file <json>] [--video-intrinsics-file <json>] [--model <id>] [--output-file <base>] [options]
Hermit videos list --backend vllm [options]
Hermit videos show --backend vllm --video-id <id> [options]
Hermit videos content --backend vllm --video-id <id> [--video-variant video|lidar] --output-file <file> [options]
Hermit videos delete --backend vllm --video-id <id> [options]
Hermit speech speakers --backend koboldcpp [options]
Hermit voices <list|upload|delete> --backend vllm [options]
Hermit music prepare --backend koboldcpp --request-json <json> [options]
Hermit music generate --backend koboldcpp (--request-json <json>|--request-body-file <plan.json>) [options]
Hermit music transcribe --backend koboldcpp [--input-audio <audio-file>] [--request-json <json>] [options]
Hermit speech transcribe --backend llama-cpp --request-body-file <multipart-body> --request-content-type <multipart-content-type> [options]
Hermit speech transcribe --backend koboldcpp [--http-path </api/extra/transcribe|/v1/audio/transcriptions|/audio/transcriptions>] [--input-audio <wav|mp3|flac>] [--request-json <json>] [options]
Hermit speech transcribe --backend text-generation-webui --input-audio <audio-file> [--model <whisper-model>] [--request-json <json>] [options]
Hermit speech transcribe --backend vllm --input-audio <audio-file> --model <model> [--request-json <json>] [options]
Hermit speech translate --backend vllm --input-audio <audio-file> --model <model> [--request-json <json>] [options]
Hermit speech transcribe|translate --backend ollama --input-audio <audio-file> --model <model> [--request-json <json>] [options]
Hermit speech realtime-transcribe --backend llama-cpp --input-audio <pcm16-mono> --llama-cpp-realtime-sample-rate <rate> [--model <id>] [options]
Hermit speech realtime-transcribe --backend vllm --input-audio <pcm16-mono> --model <id> [options]
Hermit chat-control reasoning-end --backend llama-cpp --request-json <json> [options]
Hermit stream-session <resume|lookup|cancel> --backend llama-cpp [options]
Hermit server <version|load|metrics|kv-event-sources|tokenizer-info|info|fault-tolerance-apply|fault-tolerance-status|pause|resume|is-paused|weight-info|world-size|is-sleeping|sleep|wake-up|omni-sleep|omni-wake-up|run|release-kv-cache|reset-prefix-cache|reset-mm-cache|reset-encoder-cache|start-profile|stop-profile|init-weight-transfer|start-weight-update|start-draft-weight-update|update-weights|finish-weight-update|set-weight-version|shutdown-weight-transfer|abort-requests|abort-token-requests|collective-rpc> --backend vllm [options]
Hermit server abort-token-requests --backend vllm --vllm-server-abort-request-ids <request-id...> [options]
Hermit server abort-token-requests --backend vllm --http-path /abort_requests --vllm-server-abort-request-ids <request-id...> [options] # --tokens-only server only
Hermit token-generation create --backend vllm --request-json <json> [options]
Hermit models list --backend <lm-studio|llama-cpp|vllm|ollama|text-generation-webui|koboldcpp> [options]
Hermit models <load|unload> --backend llama-cpp --model <model> [options]
Hermit models download --backend llama-cpp --model-action-json <json> [options]
Hermit models delete --backend llama-cpp --model <model> [--model-action-json <json>] [options]
Hermit models openai-list --backend <text-generation-webui|koboldcpp|lm-studio|ollama> [options]
Hermit models admin-list --backend koboldcpp --api-key <admin-password> [options]
Hermit models reload-config --backend koboldcpp --koboldcpp-config-filename <filename> [--model-action-json <json>] [options]
Hermit admin-state <check|clear> --backend koboldcpp --api-key <admin-password> [options]
Hermit admin-state <save|load> --backend koboldcpp --api-key <admin-password> --request-json '{"slot":0}' [options]
Hermit shared-story get --backend koboldcpp [options]
Hermit shared-story status --backend koboldcpp [--request-json <json>] [options]
Hermit shared-story set --backend koboldcpp --request-json <json> [options]
Hermit server-saves list --backend koboldcpp [options]
Hermit server-saves <load|save> --backend koboldcpp --request-json <json> [options]
Hermit models openai-show --backend <text-generation-webui|ollama> --model <model> [options]

Hermit models show --backend <lm-studio|ollama|koboldcpp> --model <model> [options]
Hermit models running --backend <ollama|koboldcpp> [options]
Hermit models version --backend ollama [options]
Hermit models ollama-version --backend koboldcpp [options]
Hermit models recommendations --backend ollama [options]
Hermit usage show --backend ollama [--ollama-usage-range <24h|7d|30d>] [--ollama-usage-scope <self|team>] [--ollama-usage-group-by model] [options]
Hermit usage show --backend text-generation-webui [--text-generation-webui-usage-start-date <YYYY-MM-DD>] [--text-generation-webui-usage-end-date <YYYY-MM-DD>] [options]
Hermit balance show --backend ollama [options]
Hermit cloud status --backend ollama [options]
Hermit account <show|signout|disconnect> --backend ollama [--ollama-account-encoded-key <key>] [options]
Hermit web search --backend ollama --query <query> [--ollama-web-target <hosted|local>] [--ollama-web-max-results <1-10>] [options]
Hermit web search --backend koboldcpp --query <query> [options]
Hermit web fetch --backend ollama --ollama-web-url <url> [--ollama-web-target <hosted|local>] [options]
Hermit shared-story <status|get|set> --backend koboldcpp [--request-json <json>] [options]
Hermit server-saves <list|load|save> --backend koboldcpp [--request-json <json>] [options]
Hermit models <create|copy|delete|pull|push> --backend ollama --model-action-json <json> [options]
Hermit models <load|unload|download|download-status> --backend lm-studio --model-action-json <json> [options]
Hermit responses create --backend <koboldcpp|lm-studio|llama-cpp|vllm|ollama> --request-json <json> [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [options]
Hermit responses <get|cancel> --backend vllm --request-json <json> [options]
Hermit responses compact --backend ollama --request-json <json> [options]
Hermit responses count-tokens --backend llama-cpp --request-json <json> [options]
Hermit completions create --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama> --request-json <json> [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--stop-sequence <text>...] [--http-path <route>] [options]
Hermit native-chat create --backend lm-studio --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [options]
Hermit native-chat create --backend ollama|koboldcpp --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--stop-sequence <text>...] [options]
Hermit native-generate create --backend ollama|koboldcpp --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--stop-sequence <text>...] [options]
Hermit decisions create --backend <lm-studio|vllm> --request-json <json> [options]
Hermit messages create --backend <text-generation-webui|koboldcpp|lm-studio|vllm|llama-cpp|ollama> --request-json <json> [--model <id>] [--max-tokens <n>] [--stop-sequence <text>...] [options]
Hermit messages count-tokens --backend <vllm|llama-cpp> --request-json <json> [options]
Hermit chat-completions create --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama> --request-json <json> [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--stop-sequence <text>...] [--http-path <route>] [options]
Hermit vertex-ai predict --backend llama-cpp --request-json <json> [--http-path <path>] [options]
Hermit systemone create --backend <lm-studio|ollama|vllm> --request-json <json> [options]
Hermit batch-chat create --backend vllm --request-json <json> [options]
Hermit rerank create --backend <vllm|llama-cpp> --request-json <json>
Hermit pooling|classify|score|generative-score create --backend vllm --request-json <json> [options]
Hermit render|derender create --backend vllm --http-path <path> --request-json <json> [options]
Hermit cohere-embed create --backend vllm --request-json <json> [options]
Hermit cohere-chat create|stream --backend vllm --request-json <json> [--model <id>] [options]
Hermit moderations create --backend text-generation-webui --request-json <json> [options]
Hermit images generate --backend text-generation-webui --request-json <json> [options]
Hermit images generate --backend koboldcpp --request-json <json> [--output-file <file>] [options]
Hermit images generate --backend vllm --request-json <json> [--model <id>] [--output-file <file>] [options]
Hermit images edit --backend koboldcpp --input-image <file> --request-json <json> [--input-images <files...>] [--input-mask <file>] [--output-file <file>] [options]
Hermit images interrogate --backend koboldcpp --input-image <file> [--request-json <json>] [options]
Hermit images progress --backend koboldcpp [--request-json <json>] [options]
Hermit images cached-result --backend koboldcpp --request-json <json> [options]
Hermit images samplers --backend koboldcpp [options]
Hermit images models --backend koboldcpp [options]
Hermit images options --backend koboldcpp [options]
Hermit images latent-upscale-modes --backend koboldcpp [options]
Hermit images schedulers --backend koboldcpp [options]
Hermit images upscalers --backend koboldcpp [options]
Hermit images upscale --backend koboldcpp --input-image <file> [--request-json <json>] [--output-file <file>] [options]
Hermit images upscale-batch --backend koboldcpp [--input-image <file>] --input-images <files...> [--request-json <json>] [--output-file <prefix>] [options]
Hermit health check --backend text-generation-webui [options]
Hermit health check --backend llama-cpp [options]
Hermit health check --backend ollama [--http-method GET|HEAD] [options]
Hermit completion create --backend llama-cpp --request-json <json> [options]
Hermit health <check|ready> --backend vllm [options]
Hermit generation stop --backend text-generation-webui [options]
Hermit logits get --backend text-generation-webui --request-json <json> [options]
Hermit chat-prompt create --backend text-generation-webui --request-json <json> [options]
Hermit loras list --backend text-generation-webui [options]
Hermit loras <load|unload> --backend text-generation-webui [--model-action-json <json>] [options]
Hermit loras <list|load|unload|sagemaker-load|sagemaker-unload> --backend vllm [--model-action-json <json>] [options]
Hermit loras list --backend llama-cpp [options]
Hermit loras list --backend koboldcpp [options]
Hermit loras set --backend llama-cpp --request-json <json-array> [options]
Hermit models info --backend text-generation-webui [options]
Hermit models <info|model|max-length|max-context-length|soft-prompt|soft-prompts-list|version|true-max-context-length|performance|preloadstory> --backend koboldcpp [options]
Hermit models <load|unload> --backend text-generation-webui [--model-action-json <json>] [options]
Hermit comfyui <queue|queue-update|history|history-item|history-update|interrupt|free|events|object-info|models|models-folder|models-experimental|models-experimental-folder|model-preview|embeddings|extensions|features|upload-image|upload-mask|asset-upload|asset-create-from-hash|asset-list|asset-get|asset-content|asset-update|asset-delete|asset-hash-exists|asset-tags|asset-tags-refine|asset-tags-add|asset-tags-remove|asset-seed|asset-seed-status|asset-seed-cancel|asset-prune|asset-export|asset-export-status|asset-export-url|asset-export-download|view|view-metadata|system-stats|default-workflow|prompt-status|workflow-templates|template-file|i18n|web-ui|users|user-create|userdata-list|userdata-list-v2|userdata-get|userdata-put|userdata-delete|userdata-move|jobs|job|job-cancel|jobs-cancel> [options]
Hermit stable-diffusion-api <request|stream|websocket|gradio|gradio-call|routes|pending-tasks|internal-progress|quicksettings-hint|ping|profile-startup|sysinfo|sysinfo-download|progress|interrogate|interrupt|skip|extra-single-image|extra-batch-images|png-info|options|options-set|create-embedding|create-hypernetwork|train-embedding|train-hypernetwork|cmd-flags|samplers|schedulers|upscalers|latent-upscale-modes|stable-diffusion-webui-models|stable-diffusion-webui-vae|hypernetworks|face-restorers|realesrgan-models|prompt-styles|embeddings|refresh-embeddings|refresh-checkpoints|refresh-vae|memory|scripts|script-info|extensions|unload-checkpoint|reload-checkpoint|server-kill|server-restart|server-stop> [options]
Hermit embeddings create --backend text-generation-webui [options]
Hermit embeddings create --backend <koboldcpp|lm-studio|llama-cpp|vllm|ollama> --model <model> [options]
Hermit tokenize <encode|decode> --backend <llama-cpp|text-generation-webui|koboldcpp|vllm> [options]
```

`--mode` とドット区切りの旧オプション名は廃止しました。設定オプションは `--request-json value` のように小文字 kebab-case、INI キーは `request-json = value` とし、両方で同じ名前を使います。Boost.Program_options の long-option guessing は無効で、option 名全体の一致が必要です。短縮形は明示宣言した `-h`（`--help`）のみです。CLI 値は設定ファイルより優先されます。

Text Generation Web UI と Ollama の `models openai-show` は `--http-headers` を `GET /v1/models/{model}` request に転送します。llama.cpp の `server slots|metrics|properties`、`slot-cache save|restore|erase`、`apply-template create` も同 option を typed HTTP request に転送します。CLI と scoped INI は同じ operation scope を使います。

6つの text backend の `generate` は追加 headers を通常・streaming Completions/Chat Completions request と内部 token-count preflight request に転送します。Stable Diffusion WebUI の `generate` も TCP と HTTP の双方で画像生成 request に追加 headers を転送します。

| 値 | 動作 |
| --- | --- |
| `generate --backend text-generation-webui` | text-generation-webui とのテキスト生成 |
| `generate --backend koboldcpp` | KoboldCpp とのテキスト生成 |
| `generate --backend lm-studio` | LM Studio の OpenAI 互換 Completions / Chat Completions。Completions / Chat Completions target を `/api/v0/completions` / `/api/v0/chat/completions` に上書きすると REST v0 を使用 |
| `models load\|unload\|download\|download-status --backend lm-studio` | LM Studio native REST のモデル管理・download status |
| `generate --backend llama-cpp` | llama.cpp server の OpenAI 互換 Completions / Chat Completions |
| `models load\|unload --backend llama-cpp` | llama.cpp router mode のモデル instance をロードまたは unload |
| `generate --backend vllm` | vLLM の OpenAI 互換 Completions / Chat Completions |
| `generate --backend ollama` | Ollama native `/api/generate` / `/api/chat` |
| `generate --backend stable-diffusion-webui` | AUTOMATIC1111 Stable Diffusion WebUI の txt2img/img2img 画像生成。追加 request header は `--http-headers` で指定可能 |
| `stable-diffusion-api progress` | A1111 の `GET /sdapi/v1/progress`。`--stable-diffusion-api-options` で boolean の `skip_current_image` query を指定できる。未知 field は送信前に拒否する |
| `stable-diffusion-api routes` | A1111 FastAPI の `GET /openapi.json` から実行中 API schema を取得 |
| `stable-diffusion-api request` | 任意 A1111 route に HTTP method/path/body/header を指定。JSON object/array body は `--stable-diffusion-api-options`、raw/binary body は `--stable-diffusion-api-body-file`、Content-Type は `--stable-diffusion-api-content-type`、追加 headers は JSON map の `--http-headers`。非 text/JSON/XML 応答は bytes を stdout へ出力し、`--stable-diffusion-api-show-response-headers` 指定時は response headers を stderr に出力 |
| `stable-diffusion-api stream` | 同じ任意 HTTP request 設定を使用し、応答 body chunk を解析せず stdout へ逐次出力。SSE 等に対応 |
| `stable-diffusion-api websocket` | 任意 path に WebSocket 接続し、`--stable-diffusion-api-websocket-send` の JSON object text frames と `--stable-diffusion-api-websocket-send-binary-file` の raw binary file frames を順に送信し、最大 `--stable-diffusion-api-websocket-receive-count` 件の text/binary frame を stdout へ出力。peer が早期 close すればそこで終了する。text frame の JSON escape は CLI/INI から受け取ったまま保持し、制御文字を含む JSON string を壊さない。 |
| `stable-diffusion-api gradio-info` | Gradio `/info` の named/unnamed endpoint schema を取得し、`serialize` boolean を query option として指定できる。reverse proxy path prefix に対応 |
| `stable-diffusion-api gradio-queue-status` | GET `/queue/status` の queue size、推定 wait time、任意 metrics を取得し schema を検証する。reverse proxy path prefix に対応 |
| `stable-diffusion-api gradio-startup-events` | GET `/startup-events` を呼び、startup callback を今回実行したかを boolean で返す。未実行の場合は callback を起動する。reverse proxy path prefix に対応 |
| `stable-diffusion-api gradio-reset` | POST `/reset` に指定 session hash と function index を送り iterator をリセットし、boolean success を検証する。reverse proxy path prefix に対応 |
| `stable-diffusion-api gradio` | `/config` dependency index または `api_name` を指定して Gradio function を呼ぶ。file/uploadbutton multipart upload と標準 image/file/video/JSON component serializer に対応。Gradio 3.2+ の queue 有効時は WebSocket、その他は `/api/predict/` HTTP を使用 |
| `stable-diffusion-api gradio-call` | modern Gradio `POST /call/{api_name}` に `data` JSON array と任意 session hash を送り、`event_id` を得て `GET /call/{api_name}/{event_id}` の SSE stream を消費する。`generating`/`complete` の JSON array を検証し、最終 `complete` array を出力する。`error`、不明 event、非 SSE response、欠けた完了 event は失敗。local file input は `{"path":"<local-path>"}` を指定するか、`--stable-diffusion-api-gradio-files` に data index と path の JSON object を渡す。どちらも `/gradio_api/upload` の multipart upload と server path への置換を行う。URL file value と完全な FileData object はそのまま送信する。`--stable-diffusion-api-gradio-output-dir` 指定時は標準 `gradio.FileData` 出力を設定済み Gradio host の `/gradio_api/file=`、`/file=`、`/c/file=` route から取得し、保存 path に置換する。返却 URL の origin は利用しない。`--http-headers` は upload、submission、result、file request へ転送する |
| `stable-diffusion-api pending-tasks`, `internal-progress` | A1111 `GET /internal/pending-tasks` と `POST /internal/progress`。後者の request は `--stable-diffusion-api-options` |
| `stable-diffusion-api quicksettings-hint`, `ping`, `profile-startup`, `sysinfo`, `sysinfo-download` | A1111 の UI 内部 API。download は応答 bytes を stdout に出力 |
| `stable-diffusion-api interrogate` | A1111 の `POST /sdapi/v1/interrogate`。`--stable-diffusion-api-options` に Base64 `image` と `clip` / `deepdanbooru` の `model` を指定 |
| `stable-diffusion-api interrupt` | A1111 の `POST /sdapi/v1/interrupt` で実行中処理を停止 |
| `stable-diffusion-api skip` | A1111 の `POST /sdapi/v1/skip` で現在の処理を skip |
| `stable-diffusion-api extra-single-image` | A1111 の `POST /sdapi/v1/extra-single-image` で画像を処理。`--stable-diffusion-api-options` に Base64 `image` と任意の upscaler fields を指定 |
| `stable-diffusion-api extra-batch-images` | A1111 の `POST /sdapi/v1/extra-batch-images` で画像一覧を処理。`--stable-diffusion-api-options` に `{name,data}` 配列の `imageList` と任意の upscaler fields を指定 |
| `stable-diffusion-api png-info` | A1111 の `POST /sdapi/v1/png-info` で PNG 情報を解析。`--stable-diffusion-api-options` に Base64 `image` を指定 |
| `stable-diffusion-api options` | A1111 の `GET /sdapi/v1/options` で WebUI 設定を取得 |
| `stable-diffusion-api options-set` | A1111 の `POST /sdapi/v1/options` で設定を更新。`--stable-diffusion-api-options` に非空 JSON object を指定 |
| `stable-diffusion-api create-embedding`, `create-hypernetwork`, `train-embedding`, `train-hypernetwork` | A1111 の各 POST API へ `--stable-diffusion-api-options` の非空 JSON object を転送。request fields はサーバー版・設定に依存 |
| `stable-diffusion-api cmd-flags` | A1111 の command-line flags JSON を取得 |
| `stable-diffusion-api samplers`, `schedulers`, `upscalers`, `latent-upscale-modes` | A1111 の sampler/scheduler/upscaler 選択肢を JSON で取得 |
| `stable-diffusion-api stable-diffusion-webui-models`, `stable-diffusion-webui-vae`, `hypernetworks`, `face-restorers`, `realesrgan-models`, `prompt-styles`, `embeddings` | A1111 のモデル・VAE・hypernetwork・restorer・style・embedding 情報を JSON で取得 |
| `stable-diffusion-api refresh-embeddings`, `refresh-checkpoints`, `refresh-vae` | A1111 の embedding/checkpoint/VAE 一覧を再読込。body は指定しない |
| `stable-diffusion-api memory`, `scripts`, `script-info`, `extensions` | A1111 の memory、txt2img/img2img script 名、script API metadata、extension metadata を取得 |
| `stable-diffusion-api unload-checkpoint`, `reload-checkpoint` | A1111 の現在の model weights を unload、または current model を device へ reload。body は指定しない |
| `stable-diffusion-api server-kill`, `server-restart`, `server-stop` | A1111 の server control API。server 起動時に `--api-server-stop` が必要。body は指定しない |
| `generate --backend style-bert-vits2` | Style-Bert-VITS2 との音声生成 |
| `generate --backend comfyui` | ComfyUI の prompt API への送信、画像アップロード |
| `comfyui deploy-summary`, `comfyui deploy-bundle` | cloud deploy の件数を取得、または bundle を作成。bundle の options は任意の workflow object と200文字以内の name を指定できます。認証には `--http-headers` で Bearer または X-API-Key を指定します。接続先は固定の /api/deploy route です。 |
| `comfyui chat-files`, `comfyui chat-create`, `comfyui chat-history`, `comfyui chat-waiting`, `comfyui chat-input`, `comfyui chat-reset` | chat extension の状態一覧・作成・履歴・入力待ち・返信・初期化を実行。options は順に省略、filename、filename、client_id、prompt_id/request_id/client_id/text、filename を持つ JSON object。GET の条件は query に変換します。 |
| `comfyui queue` | ComfyUI の `GET /queue` で実行中・待機中の queue を取得 |
| `comfyui queue-update` | ComfyUI の `POST /queue` で pending queue を clear または prompt ID 指定で削除 |
| `comfyui history` | ComfyUI の `GET /history` で履歴を取得。`--comfyui-api-options` で `max_items` / `offset` query を指定 |
| `comfyui history-item` | ComfyUI の `GET /history/{prompt_id}` で指定 prompt の履歴を取得 |
| `comfyui history-update` | ComfyUI の `POST /history` で履歴全消去または prompt ID 指定削除 |
| `comfyui interrupt` | ComfyUI の `POST /interrupt` で実行中処理を停止 |
| `comfyui free` | ComfyUI の `POST /free` で指定モデルを unload、memory を解放 |
| `comfyui events` | ComfyUI の WebSocket `/ws` からイベントを受信。text frame は JSON のまま、binary frame は Base64 JSON envelope で出力 |
| `comfyui websocket` | `--comfyui-api-path` の WebSocket route へ JSON object text frames と file-backed raw binary frames を送信し、指定数を受信。binary frames は text frames の後に送る。handshake header と受信 binary frame envelope に対応 |
| `comfyui object-info` | ComfyUI の `GET /object_info` または `GET /object_info/{node_class}` で node schema を取得 |
| `comfyui subgraphs` | `GET /global_subgraphs` で blueprint / custom-node subgraph index を取得 |
| `comfyui subgraph` | `--comfyui-subgraph-id` に指定した ID の `GET /global_subgraphs/{id}` detail を取得。存在しない ID の response は JSON null |
| `comfyui node-replacements` | `GET /node_replacements` で node replacement mappings を取得 |
| `comfyui models` | ComfyUI の `GET /models` で model folder type を取得 |
| `comfyui models-folder` | ComfyUI の `GET /models/{folder}` で指定 folder の model list を取得 |
| `comfyui models-experimental` / `models-experimental-folder` | `GET /experiment/models` と `/experiment/models/{folder}` の実験的モデル一覧を取得 |
| `comfyui model-preview` | `GET /experiment/models/preview/{folder}/{path_index}/{filename}` の WebP preview を出力。folder は単一 segment、filename は traversal のない相対 slash-separated path に限定し、ComfyUI v0.28.0 以降を推奨 |
| `comfyui embeddings` | ComfyUI の `GET /embeddings` で embedding 一覧を取得 |
| `comfyui extensions` | ComfyUI の `GET /extensions` で web extension 一覧を取得 |
| `comfyui features` | ComfyUI の `GET /features` で server capability を取得 |
| `comfyui upload-image` | ComfyUI の `POST /upload/image` へ multipart で画像をアップロード |
| `comfyui upload-mask` | ComfyUI の `POST /upload/mask` へ `--comfyui-upload-file` の mask と `--comfyui-api-options` の `original_ref.filename`（任意の安全な `subfolder` を含む）を multipart で送り、uploaded mask reference を取得 |
| `comfyui asset-list` | Optional Asset API の `GET /api/assets` へ repeated tag filters と name/cursor/offset pagination を query で送り、AssetsList と各 Asset record を検証 |
| `comfyui asset-get` | `--comfyui-asset-id` の UUID を使って Optional Asset API の `GET /api/assets/{id}` を呼び、Asset record schema を検証 |
| `comfyui asset-content` | 同じ UUID で `GET /api/assets/{id}/content` を呼び、binary response を改行なしで標準出力へ出す。`--comfyui-api-options` の string `disposition` は query に指定する |
| `comfyui asset-hash-exists` | `--comfyui-asset-hash` の BLAKE3 hash を前後空白除去・小文字化して `HEAD /api/assets/hash/{hash}` を呼び、endpoint 固有に許容した HTTP 200 / 404 を `{"exists":true\|false}` に変換する。その他の非2xx status は通常どおり失敗する |
| `comfyui asset-tags` | Optional Asset API の `GET /api/tags` に prefix、pagination、order、include-zero query を送り、TagsList / TagUsage response を検証 |
| `comfyui asset-tags-refine` | Optional Asset API の `GET /api/assets/tags/refine` に反復 tag filters、name_contains、limit を送り、TagHistogram の tag_counts object を検証 |
| `comfyui asset-update` | `--comfyui-asset-id` と `--comfyui-api-options` の name / user_metadata / preview_id を使って `PUT /api/assets/{id}` を呼び、Asset response を検証 |
| `comfyui asset-delete` | `--comfyui-asset-id` で `DELETE /api/assets/{id}` を呼び、空の HTTP 204 を検証。record は削除されるが通常の content row / file は残る |
| `comfyui asset-tags-add` | `--comfyui-asset-id` と `tags` 配列で `POST /api/assets/{id}/tags` を呼び、TagsAdd response を検証 |
| `comfyui asset-tags-remove` | `--comfyui-asset-id` と `tags` 配列を JSON body として `DELETE /api/assets/{id}/tags` へ送り、TagsRemove response を検証 |
| `comfyui asset-upload` | Optional Asset API の `POST /api/assets` へ file または既存 content hash、repeated tags、任意 metadata を multipart 送信し、AssetCreated response を検証 |
| `comfyui asset-create-from-hash` | `--comfyui-api-options` の BLAKE3 hash と任意 metadata を JSON で `POST /api/assets/from-hash` へ送り、AssetCreated response と HTTP 201 を検証 |
| `comfyui asset-seed` | optional `roots` と `wait` を受け取り、filesystem scan の `POST /api/assets/seed` を呼ぶ。202 started または完了 response の schema を検証 |
| `comfyui asset-seed-status` | `GET /api/assets/seed/status` の state、progress、errors schema を検証 |
| `comfyui asset-seed-cancel` | `POST /api/assets/seed/cancel` を呼び、`cancelling` / `idle` response を検証 |
| `comfyui asset-prune` | `POST /api/assets/prune` を呼び、marked count と `completed` / `cancelled` status を検証。欠落 content の記録を更新し、asset record / file は削除しない |
| `comfyui asset-export` | `POST /api/assets/export` に job/asset IDs、naming strategy、filter、preview 指定を送り、202 `created` と task UUID を検証 |
| `comfyui asset-export-status` | `GET /api/tasks/{task_id}` の task identity、status、payload、optional result schema を検証 |
| `comfyui asset-export-url` | `GET /api/assets/exports/{exportName}` の `/api/view` URL を検証 |
| `comfyui asset-export-download` | `GET /api/view?filename={exportName}&type=temp&subfolder=exports` の ZIP bytes を無加工で標準出力へ出す |
| `comfyui view` | ComfyUI の `GET /view` から画像 bytes を取得して標準出力へ出力 |
| `comfyui view-metadata` | ComfyUI の `GET /view_metadata/{folder_name}` から safetensors metadata を取得 |
| `comfyui system-stats` | ComfyUI の `GET /system_stats` から system/device 状態を取得 |
| `comfyui default-workflow` | ComfyUI の `GET /default_workflow` から既定 workflow JSON を取得 |
| `comfyui prompt-status` | ComfyUI の `GET /prompt` から現在の queue status を取得 |
| `comfyui workflow-templates` | ComfyUI の `GET /workflow_templates` から custom node workflow template 一覧を取得 |
| `comfyui template-file` | ComfyUI の `/api/workflow_templates/{module}/...` から `--comfyui-template-path` の template file を取得 |
| `comfyui i18n` | ComfyUI の `GET /i18n` から custom node 翻訳を取得 |
| `comfyui web-ui` | ComfyUI の `GET /` から frontend HTML を標準出力へ出力 |
| `comfyui users` | ComfyUI の `GET /users` で storage 状態・ユーザー情報を取得。response は multi-user 設定により異なる |
| `comfyui user-create` | ComfyUI の `POST /users` で `--comfyui-api-options` の username を使って user を作成 |
| `comfyui settings-get` | `GET /settings` または `GET /settings/{id}` で user settings の JSON を取得。`--comfyui-setting-id` は任意 |
| `comfyui settings-set` | `POST /settings` で JSON object を merge、または `POST /settings/{id}` で指定 key の任意 JSON value を置換。`--comfyui-api-options` が必須 |
| `comfyui userdata-list` | ComfyUI の `GET /userdata` で `dir` 配下のファイル一覧を取得 |
| `comfyui userdata-list-v2` | ComfyUI の `GET /v2/userdata` で directory/file の一覧を取得 |
| `comfyui userdata-get` | ComfyUI の `GET /userdata/{file}` から raw file bytes を取得し標準出力へ出力 |
| `comfyui userdata-put` | ComfyUI の `POST /userdata/{file}` へ `--comfyui-upload-file` の raw bytes を送信 |
| `comfyui userdata-delete` | ComfyUI の `DELETE /userdata/{file}` でファイルを削除 |
| `comfyui userdata-move` | ComfyUI の `POST /userdata/{file}/move/{dest}` でファイルを移動 |
| `comfyui jobs` | ComfyUI の `GET /api/jobs` で job 一覧を取得。`--comfyui-api-options` に status/workflow_id/sort_by/sort_order/limit/offset を指定 |
| `comfyui job` | ComfyUI の `GET /api/jobs/{job_id}` で `--comfyui-prompt-id` の job を取得 |
| `comfyui job-cancel` | ComfyUI の `POST /api/jobs/{job_id}/cancel` で `--comfyui-prompt-id` の job を取消 |
| `comfyui jobs-cancel` | ComfyUI の `POST /api/jobs/cancel` で `--comfyui-api-options` の `job_ids` 配列にある job を取消。配列には UUID を1〜100件指定し、他の field は指定できない。応答は server の結果をそのまま出力する |
| `models list --backend lm-studio\|llama-cpp\|vllm\|ollama\|text-generation-webui\|koboldcpp` | 指定した LLM server のモデル一覧 API を呼び出し、JSON を標準出力へ出力。LM Studio native `/api/v1/models` は model、quantization、loaded instance/config、format、optional capabilities/reasoning・variants を検証する。loaded instance の `flash_attention` は boolean または `"auto"` を受理する。llama.cpp は既定 `/v1/models` の list envelope/model ID と router `/models` の `data`/model ID を検証し、TG は admin key を使う。全6 backend で reverse proxy 用の追加 request header を `--http-headers` から転送する。KoboldCpp 既定 `/api/tags` は公開のため `--api-key` を拒否し、認証対象の別 route を `--models-target` で明示した場合のみ key を使える |
| `models download --backend llama-cpp` | Router mode の `POST /models` で model と任意 sidecar の非同期取得を開始し、`success: true` を検証 |
| `models delete --backend llama-cpp` | Router mode の `DELETE /models` で指定 model または停止中 cache の sidecar を削除し、`success: true` を検証 |
| `models openai-list --backend text-generation-webui\|koboldcpp\|lm-studio\|ollama` | OpenAI 互換 `/v1/models` を取得する。list envelope と model ID を検証し、TG/Ollama は `object`/`created`/`owned_by` も検証して JSON を出力。KoboldCpp の既定 port は `5001`、model discovery は password 不要 |
| `models admin-list --backend koboldcpp` | KoboldCpp Admin `/api/admin/list_options` から切替可能な config/model filename 配列を取得する。非 router Admin mode を含み、既定 port は 5001、`--api-key` の Admin password が必須。reverse-proxy header は `--http-headers` で指定する |
| `models reload-config --backend koboldcpp` | KoboldCpp Admin `/api/admin/reload_config` へ `--koboldcpp-config-filename` の server-side target を送り、任意の `baseconfig` を加えたうえで `success: true` を検証する。target は Admin directory の model/config、または `initial_model` / `unload_model` special name。呼び出しは runtime model/config を切替・reload・unload し、Admin mode を要する。既定 port は 5001、設定されている admin password は Bearer `--api-key` で渡し、reverse-proxy header は `--http-headers` で指定する |
| `admin-state check\|save\|load\|clear --backend koboldcpp` | KoboldCpp Admin `/api/admin/{check_state,save_state,load_state,clear_state}` を Bearer 認証付きで呼び出す。save/load は `--request-json` の非負整数 `slot`、check/clear は body なし。成功フラグと既知の数値 response fields を検証し JSON を出力。save は既存 slot を上書きし、clear は全保存 state を解放する。reverse-proxy header は `--http-headers` で指定する |
| `models openai-show --backend text-generation-webui\|ollama` | OpenAI 互換 `/v1/models/{model}` から詳細を取得する。model ID を path segment として encode し、`id`/`object`/`created`/`owned_by` を検証して JSON を出力 |
| `models show --backend lm-studio` | LM Studio REST v0 `GET /api/v0/models/{model}` で指定モデルの詳細を取得し、モデル schema を検証して JSON を出力。追加 header は `--http-headers` で指定する |
| `models show --backend ollama\|koboldcpp` | Ollama の `/api/show` で指定モデルの詳細を取得し、Ollama は既知 metadata field 型（thinking descriptor、template message、tensor shape、manifest summary を含む）と `all_manifests:true` の `manifests` 配列/各 entry、KoboldCpp は固定 placeholder object を検証して JSON を出力。追加 header は `--http-headers` で指定する |
| `models running --backend ollama\|koboldcpp` | Ollama/KoboldCpp の `/api/ps` で稼働中モデル一覧を取得。Ollama の model record schema、KoboldCpp の `models` object array を検証して JSON を出力。追加 header は `--http-headers` で指定する |
| `models version --backend ollama` (supports `--http-headers`) / `models ollama-version --backend koboldcpp` | Ollama/KoboldCpp の `/api/version` で非空の version string を取得して JSON を出力。KoboldCpp の native `/api/v1/info/version` は `models version --backend koboldcpp` を維持し、追加 header は `--http-headers` で指定する |
| `models info --backend text-generation-webui` | Text Generation Web UI `/v1/internal/model/info` から現在のモデル名と LoRA 名を取得し、JSON を出力 |
| `models editor-list --backend style-bert-vits2` | Style-Bert-VITS2 Editor `/api/models_info` から TTS model metadata を取得する。既定 port は 5000、既知の response schema を検証する |
| `editor version --backend style-bert-vits2` | Style-Bert-VITS2 Editor `/api/version` から version string を取得し、JSON string response を検証する。method/path/body は固定し、既定 port は 5000 |
| `editor g2p\|normalize --backend style-bert-vits2` | `--prompt` または `--prompt-file` のテキストを JSON request として Editor `/api/g2p` または `/api/normalize` へ送り、既知の response schema を検証する |
| `editor synthesis\|multi-synthesis --backend style-bert-vits2` | `--request-json` の `SynthesisRequest` または `lines` request を Editor へ POST し、WAV response を検証して `--style-bert-vits2-output-file` へ保存する。合成数値は有限値とし、`speed` は正数、mora tone は0または1を要求する。`silenceAfter` は複数行合成の最終行以外で使われ、その値だけ非負に制限する。複数行合成は1行以上必要とする |
| `editor dictionary-list\|dictionary-add\|dictionary-update\|dictionary-delete --backend style-bert-vits2` | `/api/user_dict` の取得と `/api/user_dict_word` の CRUD を行う。update/delete は `--style-bert-vits2-editor-word-id` の canonical UUID を使用し、既存 request/response schema を検証する |

Editor の単一行合成は `speaker` を指定できます。複数行合成では上流が `speaker` を推論に渡さないため、各行の非 null の指定を拒否します。
| `models info\|model\|max-length\|max-context-length\|soft-prompt\|soft-prompts-list\|version\|true-max-context-length\|performance\|preloadstory --backend koboldcpp` | KoboldCpp のモデル・設定・バージョン・性能情報・preloaded story を取得して出力。`--http-headers` で追加 HTTP header を指定可能 |
| `models load --backend text-generation-webui` | Text Generation Web UI `/v1/internal/model/load` へ `model_name` と任意の loader/template field を送り、`"OK"` を受け取る |
| `models unload --backend text-generation-webui` | Text Generation Web UI `/v1/internal/model/unload` を呼び、`"OK"` を受け取る |
| `models create\|copy\|delete\|pull\|push --backend ollama` | Ollama の model lifecycle API を呼び、JSON/NDJSON 応答を標準出力へ出力。追加 header は `--http-headers` で指定する |
| `models load\|unload\|download\|download-status --backend lm-studio` | LM Studio native REST のモデル管理・download status API を呼び、load/unload/download/job status ごとの公式 JSON schema と状態を検証して応答 JSON を標準出力へ出力。追加 header は `--http-headers` で指定する |
| `models load\|unload\|download\|delete --backend llama-cpp` | llama.cpp router mode の `/models/load`・`/models/unload`・`/models` に操作を送り、`success=true` を検証する。追加 header は `--http-headers` で指定する |
| `server tools-list --backend llama-cpp` | 有効な server tools と MCP tools の一覧を取得し、各 tool の名前、種類、権限、定義を検証して JSON を出力する。server 側で tools の有効化が必要 |
| `server tools-call --backend llama-cpp` | `--request-json` に `tool` と `params` を指定して server tool を実行する。必要なら `--llama-cpp-conversation-id` を指定する。stream は `backend-api stream` を使用する |
| `server slots --backend llama-cpp` | llama.cpp `GET /slots` から slot state array を取得し、各 record の `id` と `is_processing` を検証して JSON を出力。`--llama-cpp-fail-on-no-slot` は空き slot がないときの HTTP 503 を要求 |
| `server storage-settings-get\|storage-settings-set --backend llama-cpp` | server の UI 設定を取得または置換する。set は `--request-json` に設定 object を指定する。応答は `writable` と、書き込み可能な場合の `path`、`settings` を含む。アクセス条件を満たさない場合は `writable:false` が返る |
| `server task-create --backend llama-cpp` | `--request-json` に `conv_id` と正の整数 `from_exec_id` を指定し、実行中の tool を背景 task へ移動する。応答の task ID、会話 ID、状態、offset を検証する |
| `server task-events --backend llama-cpp` | `--request-json` の `conversation_ids` に空でない会話 ID の配列を指定し、背景 task の snapshot と更新を SSE で標準出力へ送る。ID にカンマは使用できない |
| `server task-output --backend llama-cpp` | `--request-json` に `conv_id`、正の整数 `id`、任意の非負整数 `from` を指定し、background task の出力を取得する。応答の ID、会話 ID、`next`、`skipped` を検証する |
| `server task-stop --backend llama-cpp` | `--request-json` に `conv_id` と正の整数 `id` を指定し、background task を停止する。応答の ID と停止・終了状態を検証する |
| `slot-cache <save\|restore\|erase> --backend llama-cpp` | llama.cpp `POST /slots/{id_slot}?action=...` で prompt cache を保存・復元・消去する。router mode は body の `model` で選択し、成功応答の slot ID、cache filename、件数を検証 |
| `server metrics --backend llama-cpp` | llama.cpp `GET /metrics` の Prometheus text を標準出力へ出力し、`llamacpp:` metric records を検証。`--model` があれば `model` query として URL encode する。server 起動時に `--metrics` が必要で、router mode では model が必須 |
| `server properties --backend llama-cpp` | llama.cpp `GET /props` から既定 generation settings、slot 数、modalities、sleep 状態などの JSON を取得・検証。runtime metadata を保持し、router mode では `--model` を `model` query に encode する |
| `server properties --backend koboldcpp` | KoboldCpp 公開 `GET /props` の JSON object を取得し、追加 metadata を保持して出力。`--api-key` は受け付けず、reverse proxy 用 `--http-headers` を適用できる。既定 port は 5001 |
| `apply-template create --backend llama-cpp` | llama.cpp `POST /apply-template` に chat `messages` を送り、推論せず model chat template 適用後の `prompt` を取得・検証する |
| `speech transcribe --backend llama-cpp` | llama.cpp `POST /v1/audio/transcriptions` または `--http-path /audio/transcriptions` で選ぶ alias へ multipart body file と Content-Type boundary を送り、JSON 応答の `text` field を検証する。他応答形式は body をそのまま出力する |
| `speech transcribe --backend text-generation-webui` | TG `POST /v1/audio/transcriptions` へ `--input-audio` から multipart `file` と optional `language` / Whisper `model` を送り、JSON response の string `text` を検証して出力する。model 省略時は `tiny`。upstream handler は `speech_recognition` と `pydub` を request 時に import して音声を decode し Whisper を実行するため、サーバー環境に package・audio decoder・利用可能な Whisper model/runtime が必要。route は固定で `--http-path` を受け付けない |
| `speech transcribe --backend koboldcpp` | 既定では KoboldCpp native `POST /api/extra/transcribe` を呼び出す。`--input-audio` から WAV/MP3/FLAC multipart `file` を送るか、native route に限り `--request-json` の base64/data-URL `audio_data` を送る。JSON input は optional `language` / `langcode` / `prompt` string と `suppress_non_speech` boolean を受け付け、multipart の `--request-json` は `language` / `prompt` を form fields にする。`--http-path /v1/audio/transcriptions\|/audio/transcriptions` は OpenAI-compatible route/alias を選び、`--input-audio` を必須とする。両入力方式は併用できない。JSON response の string `text` と optional word timestamps を検証し、Bearer password を送る。既定 port は 5001 |
| `speech transcribe --backend vllm` | vLLM `POST /v1/audio/transcriptions` へ `--input-audio` と `--model` から multipart `file` / `model` を作り、`--request-json` の追加 form fields を送る。JSON 応答の `text` と optional transcription metadata を検証する。`stream:true` は既定の `json` response format で `transcription.chunk` choice/delta/usage と `[DONE]` を検証する。`response_format:diarized_json` は SSE event と `transcript.text.done` / `[DONE]` 終端を検証する。どちらも受信 chunk を逐次出力する。server は `vllm[audio]` extra を必要とし、upload は既定25 MiB（`VLLM_MAX_AUDIO_CLIP_FILESIZE_MB` で変更可能。上流は設定値を `MiB_bytes` で bytes に換算）。600 sを超える音声では `VLLM_MAX_AUDIO_DECODE_DURATION_S` の調整が必要。Transformers modeling backend は Transformers 5.23+ が必要。route は固定で `--http-path` を受け付けない |
| `speech translate --backend vllm` | vLLM `POST /v1/audio/translations` へ `--input-audio` と `--model` から multipart `file` / `model` を作り、`--request-json` の追加 form fields を送る。JSON 応答の `text` と optional translation metadata を検証する。`stream:true` は Chat Completions 形式の SSE choice/delta/usage と `[DONE]` を検証し、受信 chunk を逐次出力する |
| `speech transcribe\|translate --backend ollama` | Ollama OpenAI-compatible transcription / translation routes へ multipart `file` / `model` と追加 form fields を送り、JSON `text` / segment / word metadata を検証する。両 operation の `stream:true` は SSE transcript delta/final event を検証しながら逐次出力。`json` / `text` / `verbose_json` を受け付け、`timestamp_granularities` と `srt` / `vtt` は未対応として拒否する。route は固定で `--http-path` を受け付けない |
| `speech translate --backend ollama` | Ollama v0.40.12+ `POST /v1/audio/translations` へ multipart `file` / `model` と `to_language` などの追加 form fields を送り、JSON `text` / metadata を検証する。対応する response format は `json` / `text` / `verbose_json` |
| `speech realtime-transcribe --backend llama-cpp` | llama.cpp WebSocket `/v1/realtime?intent=transcription` へ rate を指定した PCM16 mono 音声 file を約100 ms単位で送る。`--llama-cpp-realtime-sample-rate` は必須で 8000〜192000 Hz。`session.created` 後に `session.update` で設定し、acknowledgement 後に音声を開始する。現行 server docs は異なる model rate への server-side resampling を記載する。`--model` は任意で、指定時は router `model` query に設定し、省略時は接続先の選択済み model を使う。transcript delta を標準出力へ逐次出力し completion event まで受信する |
| `speech realtime-transcribe --backend vllm` | vLLM WebSocket `/v1/realtime` へ Realtime 対応 model を設定し、PCM16 mono 16 kHz 音声 file を送る。server に `vllm[audio]` extra が必要。`session.created` 後に session.update と初期 commit を送り、最後の commit の後に `transcription.done` を受信するまで transcript delta を標準出力へ逐次出力する |
| `chat-control reasoning-end --backend llama-cpp` | llama.cpp `POST /v1/chat/completions/control` に in-flight chat `id` と `reasoning_end` action、任意 router model を送り、`success` と optional `message` を検証する。対象 completion は開始時に `reasoning_control:true` を指定している必要がある |
| `stream-session resume\|lookup\|cancel --backend llama-cpp` | native streaming completion に `--llama-cpp-conversation-id` を付けて開始し、`X-Conversation-Id` で同じ ID を登録する。resume は `GET /v1/stream` へ `conv_id` と byte `from` offset を送り SSE を逐次出力。lookup は `POST /v1/streams/lookup`、cancel は `DELETE /v1/stream` を使う。ID は session の resume/cancel capability として秘匿し、信頼できない利用者が共有する server では server 側認証と利用者間の session 分離を必須とする |
| `loras list\|set --backend llama-cpp` | `GET /lora-adapters` から loaded adapter と global scale を取得し、`POST /lora-adapters` で adapter ID ごとの global scale を更新。POST 応答の `success:true` を検証する。router mode の list は `--model` で対象を選択できる。set は `--request-json` で `{id,scale}` object array を送り、router の POST body routing と array body が両立しないため single-model server のみ対応。reverse proxy 等の追加 header は両操作で `--http-headers` を指定できる |
| `loras list\|load\|unload\|sagemaker-load\|sagemaker-unload --backend vllm` | vLLM の `/v1/models`、`/v1/load_lora_adapter`、`/v1/unload_lora_adapter` と SageMaker alias `/adapters` を使う。`load` は `--model-action-json` に非空 `lora_name` / `lora_path` と任意 boolean `load_inplace` / `is_3d_lora_weight` を取り、native route へ保持して送る。`unload` は非空 `lora_name` を送る。SageMaker `load` は `lora_name` / `lora_path` を `name` / `src` へ変換し、任意 boolean を保持する。SageMaker `unload` は `lora_name` を URL path segment として percent-encode した `DELETE /adapters/{name}` を空 body で送る。全 action で `--http-headers` による reverse proxy header を指定でき、設定済み `--api-key` は Bearer header として転送する。SageMaker alias 自体は vLLM の組み込み API key 保護対象外 |
| `loras list --backend koboldcpp` | `GET /sdapi/v1/loras` から KoboldCpp の画像LoRAを取得し、name/alias/path と任意の metadata を検証して出力。公開 route のため `--api-key` は適用外。reverse proxy の追加 header は `--http-headers` で指定できる |
| `completion create --backend llama-cpp` | llama.cpp native `POST /completion` に prompt/options JSON を送り、completion object または複数 prompt の array を検証。`--http-path /completions` で同一 handler alias を選択できる。`stream:true` は SSE を逐次出力 |
| `infill complete --backend llama-cpp` | llama.cpp native `POST /infill` に prefix/suffix、optional extra code context、generation options を送り、completion response または `stream:true` の SSE を出力。FIM token のある model が必要 |
| `speech create --backend llama-cpp\|ollama` | OpenAI-compatible `POST /v1/audio/speech` の WAV/PCM binary response を `--output-file` へ保存。`--http-headers` で追加 request header を指定できる。llama.cpp は JSON request の model を `--model` で上書きでき、`--http-path /audio/speech` で unversioned alias も選択可能。Ollama は v0.40.8+、model、voice string、speed 1 に対応し、既定 port は 11434。llama.cpp は任意で native `POST /tts` を選択でき、JSON body では `--model` が model field を上書きする。caller-supplied multipart body は opaque なため `--model` と併用できない。JSON/multipart speaker reference、WAV/PCM/PCM16、音声生成 response streaming に対応し、こちらにも `--http-headers` を転送する。native 応答は media type と形式を照合し、WAV は RIFF/WAVE signature、PCM は非空かつ偶数 byte 長を要求する |
| `audio generate --backend vllm` | vLLM-Omni `POST /v1/audio/generate`。必須 `input` と任意の model/response_format/speed/diffusion fields を JSON で送り、response_format に対応する非空バイナリ音声を検証して `--output-file` に保存する。`--http-headers` で追加 request header を指定できる。response_format は WAV/MP3/FLAC/PCM/Opus、speed は 0.25〜4。利用可能な形式と diffusion parameters は model と server configuration に依存する |
| `videos segment --backend vllm` | vLLM-Omni `POST /v1/videos/segmentations` に `--input-video` と multipart JSON options を送る。`--http-headers` で追加 request header を指定できる。prompt または prompts から最大16 distinct concepts を指定でき、optional `mask_video` を返す。各 frame/object の ID、box/score、COCO uncompressed RLE mask と optional base64 MP4 を検証する。最大512 MiB/2048 frames。対応 model と route availability は vLLM-Omni の版・server configuration に依存する |
| `videos depth --backend vllm` | vLLM-Omni `POST /v1/videos/depth` に `--input-video` と `input_size` / `max_res` / `frame_stride` / `colormap` / `return_depth` を multipart 送信する。`--http-headers` で追加 request header を指定できる。base64 MP4 と任意 NPZ を検証・復号し、`--output-file` に `.mp4` / `.npz` として保存する。応答に含まれる frame indices と任意 camera intrinsics/extrinsics の shape・有限値を検証する。frame_stride 指定時は frame indices を必須とし、指定間隔との一致を検証する。最大512 MiB/2048入力frames。Video Depth Anything と Depth Anything 3 で option constraints が異なるため、利用 model に対応する値を指定する |
| `videos bodies --backend vllm` | vLLM-Omni `POST /v1/videos/bodies` に multipart video と caller-supplied frames/boxes、任意 intrinsics を送る。`--http-headers` で追加 request header を指定できる。frame/instance 上限、box、COCO RLE mask、intrinsics、70 keypoints、camera translation、MHR rig arrays と optional vertices NPZ signature を検証し、vertices は `--output-file` の `.npz` に保存する。最大512 MiB/2048 frames、vertices 使用時1024 instances。SAM 3D Body checkpoint は非OSS SAM License で、利用・配布条件を確認する。互換 checkpoint と対応 server configuration が必要 |
| `videos create\|create-sync\|list\|show\|content\|delete --backend vllm` | vLLM-Omni Videos API の非同期 multipart job 作成、同期 MP4 作成、job 一覧・状態取得、MP4/LiDAR NPZ content download、削除を行う。`--http-headers` で追加 request header を指定できる。create 系は JSON body と `--video-upload field=path` を繰り返して upload role/file を指定する。`create-sync` と `content` は binary response を `--output-file` へ保存する。利用可能な操作と model features は server configuration と model に依存する |
| `videos stream-output --backend vllm` | `/v1/realtime/video` へ m4s session を開始し、metadata に続く binary frame の byte length を検証して受信順に `.mp4` へ保存する。`error` event も JSON Lines として stdout へ出し、その後 message を stderr へ報告して command failure とする。metadata は JSON Lines で stdout に出る。`--video-output-controls-file` は任意の JSON array を読み、finite・非負・非減少の `at` 秒と `event` object を持つ各 item から `session.playback` / `session.interaction` / `session.ping` / `session.stop` を `video.start` 後に送信する。playback は非負 finite の `position_seconds`、interaction は object の `interaction.event`、ping/stop は `type` のみを受け付け、stop は最終 item に限る。空 array は有効。pacing 有効時は playback event が最低1つ必要。予定時刻は実際の player 状態に追従しない。fragmented MP4 は progressive MP4 と異なり、必要なら外部 remux を行う。 |
| `speech create --backend vllm` | vLLM-Omni `POST /v1/audio/speech`。必須 `input` と任意 `model`/voice/拡張 JSON fields、WAV/MP3/FLAC/PCM/Opus の binary response を検証して `--output-file` に保存。`--http-headers` で追加 request header を指定できる。`stream_format:"audio"` は WAV/PCM raw byte streaming、SSE (`stream:true` または `stream_format:"sse"`) は `speech.audio.delta` Base64 decode、`speech.audio.done` usage/終端、error event 検証に対応。vLLM-Omni と TTS model が必要 |
| `speech batch --backend vllm` | vLLM-Omni `POST /v1/audio/speech/batch`。1〜32件の `items[].input` と per-item override、部分失敗を含む応答・音声形式・Base64・token usage/count を検証。`--http-headers` で追加 request header を指定できる。成功音声を `--output-file` を基に `-0001` 等の番号付きファイルへ保存し、JSON summary を出力。項目失敗時は成功項目を保存した上で exit 1 |
| `speech stream --backend vllm` | vLLM-Omni WebSocket `/v1/audio/speech/stream`。`--prompt` または `--prompt-file` の UTF-8 テキストを code point boundary で分けて `input.text` として送り、最後に `input.done` を送る。`--request-json` は `session.config` の REST speech parameters として使い、`input`/`stream`/`stream_format` は含めない。buffered/commitment、sentence/clause split、PCM/WAV、binary `stream_audio` に対応。`audio.start`/binary/`audio.done` の segment index と byte count を検証し、`session.done` の完了 segment 数を検証する。各 segment を別ファイルに保存し、複数 segment は `--output-file` の basename に `.0001` などを付ける。vLLM-Omni TTS model が必要 |
| `speech duplex --backend vllm` | vLLM-Omni WebSocket `/v1/realtime?duplex=1`。新規 session は `--request-json` object を `session.update` 内へ送り、`--model` を適用する。複数の `--websocket-send` JSON event を `session.created` 後に順番に送信し、server event sequence と session lifecycle を検証する。応答中も入力 event を送信し、後続の `response.create` は応答完了まで保留する。barge-in と audio truncate event は server capabilities により送信可否を検査する。`input.text.append` は `optional_input_modalities` の text 宣言と `auto_response` を検査し、空入力を拒否する。切断済み session は session ID、最新 resume token、最後に受信した sequence で `autostart=0` に接続し、`session.resume` / `session.resumed` と replay sequence を検証する。受信 event は `session.event_ack` で確認する。resume token は再接続資格情報として秘密情報扱いし、JSON Lines 出力を保護する。`response.done` 指定数の後に `session.close` を送り `session.closed` を待つ。応答 event は JSON Lines として標準出力へ出す。`--network-request-timeout` は省略時600 s、指定値は1..2147483 s。duplex plugin と `session_mode: duplex` deployment が必要。物理 audio device の入出力は行わない |
| `robot-policy session --backend vllm` | vLLM-Omni OpenPI WebSocket `/v1/realtime/robot/openpi`。`--api-key` は `Api-Key` authorization scheme で送る。`--request-json` は非空 `requests` array を持つ script object とし、各 object は既定で infer、または `endpoint: reset` を指定する。infer には任意の `session_id`、`seed`、model-dependent `sampling_params.n` を含められる。`sampling_params.n > 1` の場合は response action array が3次元で、先頭 batch 軸が要求 sample 数と一致することを検証する。接続直後の binary MessagePack `policy_server_config` と各 response を JSON Lines で出力する。infer/reset は一件ずつ同じ接続で binary MessagePack として送信し、NumPy ndarray marker は `__ndarray__`、`dtype`、`shape`、Base64 `data_base64` で表す。受信 decoder は official OpenPI client が map key を MessagePack bin で送る形式を string key に正規化する。推論応答は単一 ndarray または各値が ndarray の string-keyed object であることを検証し、その他の schema はロード済み policy に依存する。payload 上限は64 MiB。`--network-request-timeout` は省略時600 s、指定値は1..2147483 s。物理ロボット制御は行わない |
| `speech create --backend koboldcpp` | 既定では KoboldCpp native `POST /api/extra/tts` へ JSON `input` と voice/language/seed options を送信する。native/OpenAI-compatible TTS は起動時に TTS model (`--ttsmodel`) を必要とする。Qwen3TTS と OuteTTS は追加で WavTokenizer model (`--ttswavtokenizer`) が必要。voice cloning は speaker encoder 対応の Qwen3TTS と `--ttsdir` に配置した音声に依存する。`--http-headers` は各 speech route に追加 header を渡す。`--http-path /v1/audio/speech\|/audio/speech` は OpenAI-compatible endpoint/alias を使い Bearer password を送る。`--http-path /tts_to_audio` では XTTS `POST /tts_to_audio` へ JSON `text`、optional `speaker_wav`/`language` を送信し、Bearer password を使わず `--api-key` を拒否する。各経路で WAV/MP3 content type の非空 binary response を検証し `--output-file` へ保存。native 経路のみ `use_mp3` alias を受け付ける。既定 port は 5001 |
| `speech speakers --backend koboldcpp` | KoboldCpp `GET /api/extra/speakers_list` を既定で呼び出し、または `--http-path /v1/audio/voices\|/audio/voices\|/speakers_list\|/speakers` で OpenAI/XTTS 互換 route を選択する。ネイティブ/XTTS speaker-list JSON string array、OpenAI 互換 `{status:"ok",voices:string[]}`、XTTS `/speakers` JSON object array を検証し、応答 JSON を標準出力へ返す。endpoint は公開され API password 不要のため `--api-key` を拒否し、reverse proxy header は `--http-headers` で指定できる。既定 port は 5001 |
| `voices list --backend vllm` | vLLM-Omni `GET /v1/audio/voices` を呼び出し、built-in voice string array と uploaded voice metadata array の schema を検証して JSON を標準出力へ返す。`--api-key` による Bearer auth と `--http-headers` による追加 header に対応。既定 port は 8000 |
| `voices upload --backend vllm` | `--input-audio`、`--voice-name`、`--consent-record-id` を multipart `POST /v1/audio/voices` へ送る。対応拡張子と10 MiB上限を検証し、先に registry を取得して built-in 名との衝突を拒否する。同名 uploaded voice は upstream default に従って置換する。上書き禁止は server の immutable registration policy で設定する。任意の `--voice-reference-text` と `--voice-description`、Bearer auth と `--http-headers` に対応。 |
| `voices delete --backend vllm` | `--voice-name` の upload 済み存在を先に registry で確認してから `DELETE /v1/audio/voices/{name}` を呼び出す。built-in voice は削除対象にできない。Bearer auth と `--http-headers` に対応 |
| `music prepare\|generate\|transcribe --backend koboldcpp` | KoboldCpp native `/api/extra/music/prepare` は JSON options を送り plan object を出力。`/api/extra/music/generate` は `--request-json` または JSON `--request-body-file` から plan を読み、requested WAV/MP3 binary response を `--output-file` に保存。`/api/extra/music/transcribe` は `--input-audio` の multipart `file` または `--request-json` の base64/data-URL `audio_data` を受け付け、`text` と `abc` を含む JSON を出力する。両入力方式は併用できない。JSON options で MP3 を選べる。既定 port は 5001 |
| `--llama-cpp-realtime-sample-rate` | llama.cpp Realtime transcription の PCM16 mono sample rate。`speech realtime-transcribe --backend llama-cpp` でのみ登録し、8000〜192000 Hz を必須とする。vLLM は 16000 Hz 固定のためこの option を登録せず、CLI/INI で指定すると unknown option として拒否する。入力 file に WAV header は含めない |
| `responses create --backend koboldcpp\|lm-studio\|llama-cpp\|vllm\|ollama` | OpenAI Responses `POST /v1/responses` へ model/input を含む JSON を送り、通常は response object、`stream:true` では受信 SSE event の JSON `type` と event 名を照合し、terminal event の欠落・後続 event・失敗 event を検出してから受信 chunk bytes を逐次標準出力へ出力。SSE の空行 delimiter 前に EOF となった trailing frame は dispatch せず、terminal event 欠落として扱う。追加 request header は `--http-headers` で指定でき、`stream:true` の request にも転送する。明示した `--max-tokens` / `--temperature` / `--top-p` は対応する JSON field を上書きし、ほかの field は保持する。token 上限は KoboldCpp の `max_tokens`、他4 backend の `max_output_tokens` へ mapping する。KoboldCpp は既定 port 5001 で `--http-path /responses` により documented alias を選択可能。llama.cpp は既定 port 9931 で同 alias を選択可能、Responses input を Chat Completions request に変換する。Ollama は v0.13.3+ の stateless API のみ対応し、`previous_response_id` と `conversation` を拒否 |
| `responses compact --backend ollama` | Ollama v0.34.0+ の `POST /v1/responses/compact` へ stateless `model`/`input` を送り、`response.compaction` envelope と compaction item / usage を検証して `encrypted_content` を保持した JSON を出力。任意の `--http-headers` を proxy 等の追加 header として送信 |
| `responses get` / `responses cancel`（vLLM） | `--request-json '{"response_id":"resp_123"}'` で保存済み応答を取得、または実行中の background 応答を取り消す。ID は ASCII 英数字、underscore、hyphen のみ。server の Responses store 有効化が必要。応答 ID と output を検証し、取消時は status が cancelled であることを確認して JSON を出力する。取得時は `stream:true` で SSE を出力できる。任意の非負整数 `starting_after` は stream 時に指定し、その sequence number より後の event を取得する。vLLM 0.35.0 では再取得用の event を保存するため、作成時に `background:true` と `stream:true` を指定する。追加 header は `--http-headers` で指定できる。 |
| `responses count-tokens --backend llama-cpp` | `POST /v1/responses/input_tokens` へ Responses input を送り、`response.input_tokens` object と非負の `input_tokens` を検証して出力。追加 proxy header は `--http-headers` で指定できる。`--http-path /responses/input_tokens` で route alias を選択可能 |
| `completions create --backend text-generation-webui\|koboldcpp\|lm-studio\|llama-cpp\|vllm\|ollama` | OpenAI-compatible `POST /v1/completions` へ string/array `prompt` を含む JSON を転送し、JSON response を出力。明示した `--max-tokens` / `--temperature` / `--top-p` は対応する JSON field を上書きし、repeated `--stop-sequence` は `stop` array を上書きする。他 field は保持する。`stream:true` は SSE choices/usage/`[DONE]` を検証しながら原文 bytes を逐次出力する。llama.cpp は `/completions`、LM Studio は REST v0 `/api/v0/completions` を `--http-path` で選択可能 |
| `chat-completions create --backend text-generation-webui\|koboldcpp\|lm-studio\|llama-cpp\|vllm\|ollama` | OpenAI-compatible `POST /v1/chat/completions` へ messages JSON を転送し、JSON response を出力。明示した `--max-tokens` / `--temperature` / `--top-p` は対応する JSON field を上書きし、repeated `--stop-sequence` は `stop` array を上書きする。他 field は保持する。`stream:true` は SSE の choice/usage/`[DONE]` を検証しながら原文 bytes を逐次出力する。KoboldCpp/llama.cpp は `/chat/completions`、LM Studio は REST v0 `/api/v0/chat/completions` を `--http-path` で選択可能。`tools`/`tool_choice`/`tool_calls` を保持し、tool execution は呼び出し側が行う |
| `chat-completions count-tokens --backend llama-cpp` | `POST /v1/chat/completions/input_tokens` へ model/messages を送り、`response.input_tokens` object と非負の `input_tokens` を検証して出力。追加 proxy header は `--http-headers` で指定できる。`--http-path /chat/completions/input_tokens` で unversioned alias を選択可能 |
| `native-chat create --backend lm-studio` | LM Studio native `POST /api/v1/chat` へ model/input を含む JSON を送り、明示した `--max-tokens` / `--temperature` / `--top-p` を `max_output_tokens` / `temperature` / `top_p` に反映し、通常は chat response object、`stream:true` では named SSE events を byte 単位で逐次標準出力へ出力。event 名と JSON type、`chat.start` / `chat.end` の完了、終端 result を検証し、`error` event は出力後に command failure とする。`--http-headers` は両 transport で proxy 用 header を追加する |
| `native-chat create --backend ollama` | Ollama native `POST /api/chat` へ model/messages/tools を含む JSON を送り、明示した `--max-tokens` / `--temperature` / `--top-p` / repeated `--stop-sequence` を `options.num_predict` / `options.temperature` / `options.top_p` / `options.stop` に反映し、非 streaming response JSON または `stream:true` の NDJSON records を出力。streaming records は assistant message、metrics、終端 chunk を検証し、原文を保持する。API key は Bearer authorization で送る。`--http-headers` は両 transport で proxy 用 header を追加する。 |
| `native-chat create --backend ollama\|koboldcpp` | Ollama native-compatible `POST /api/chat` へ model/messages/tools を含む JSON を送り、明示した `--max-tokens` / `--temperature` / `--top-p` / repeated `--stop-sequence` を `options.num_predict` / `options.temperature` / `options.top_p` / `options.stop` に反映し、非 streaming response JSON または `stream:true` の NDJSON records を出力。streaming records は assistant message、metrics、終端 chunk を検証し、原文を保持する。KoboldCpp の既定 port は 5001、Ollama は 11434。両 backend の API key/password は Bearer authorization で送る。`--http-headers` は両 transport で proxy 用 header を追加する。 |
| `native-generate create --backend ollama\|koboldcpp` | Ollama native-compatible `POST /api/generate` へ model/prompt と API 固有 JSON fields を送り、明示した `--max-tokens` / `--temperature` / `--top-p` / repeated `--stop-sequence` を `options.num_predict` / `options.temperature` / `options.top_p` / `options.stop` に反映し、`stream:false` の JSON response または既定/`stream:true` の NDJSON records を出力。response field、metrics、終端 record、NDJSON media type を検証し、record bytes を保持する。KoboldCpp の既定 port は 5001、Ollama は 11434。KoboldCpp password は `--api-key` で Bearer authorization として送る。 |
| `usage show --backend ollama` | `GET https://ollama.com/api/usage` に Bearer API key と `range`/`scope`/optional `group_by=model` を送り、totals、時刻付き buckets、model groups の response contract を検証して JSON を出力。期間は開始より終了が後で、bucket は要求期間内の昇順で重複できません。current plan の `usage_usd`/token counts と、legacy plan の request-count-only metrics を扱う。included/purchased credit balance は別操作 `balance show` が取得する。`--http-headers` は追加 header を転送します。既定 range は7日。 |
| `usage show --backend text-generation-webui` | `GET /v1/billing/usage` を呼び出し、任意の日付 option は実在する暦日 `YYYY-MM-DD` として検証してから `start_date` / `end_date` query に渡し、非負の numeric `total_usage` を検証して JSON を出力。既定 port は5000。API key が設定されている場合は Bearer authorization を使う。現在の upstream handler は fixed zero を返し、date query parameters を無視する。 |
| `balance show --backend ollama` | `GET https://ollama.com/api/balance` に Bearer API key を送り、current credits または legacy session/weekly limits を検証して JSON を出力。current plan の period は開始より終了が後である必要があります。`--http-headers` は追加 header を転送します。 |
| `cloud status --backend ollama` | Local Ollama の experimental `GET /api/status` を呼び出し、`cloud.disabled` と `cloud.source` (`one`/`env`/`config`/`both`) を検証して JSON を出力。v0.16.2 以降。`--http-headers` は追加 header を転送します。 |
| `account show --backend ollama` | Local Ollama `POST /api/me` を呼び出す。signed-in 時は UUID/email/name と optional profile fields の JSON を検証し、signed-out の HTTP 401 は `error: unauthorized` と HTTPS `signin_url` を検証して JSON を出力。 |
| `account signout --backend ollama` | Local Ollama `POST /api/signout` を呼び出し、HTTP success と JSON `null` または空 body を検証。サーバーに保持された account を Ollama Cloud から切断する。 |
| `account disconnect --backend ollama --ollama-account-encoded-key <key>` | Local Ollama `DELETE /api/user/keys/{encodedKey}` を呼び出し、HTTP success を検証する。`encodedKey` は path segment として percent-encode される。 |
| `blobs exists --backend ollama --ollama-blob-digest sha256:<64-lowercase-hex>` | `HEAD /api/blobs/{digest}` を呼び出し、200/404 を `exists` JSON に変換。 |
| `blobs create --backend ollama --ollama-blob-digest sha256:<64-lowercase-hex> --request-body-file <file>` | file reader 注入で raw bytes を読み、`application/octet-stream` の `POST /api/blobs/{digest}` を行い、新規作成の201または既存 blob の200を検証。 |
| `models recommendations --backend ollama` | Ollama の experimental `GET /api/experimental/model-recommendations` を呼び出し、model recommendation fields、thinking controls、app mapping の schema を検証して JSON を出力。v0.22.1 以降。`--http-headers` は追加 header を転送します。 |
| `web search --backend ollama` | `--ollama-web-target hosted`（既定）は `POST https://ollama.com/api/web_search`、`local` は v0.18.0 以降の Ollama server に `POST /api/experimental/web_search` を送る。local route は experimental で、Ollama server 自身が hosted route へ署名付きで中継するため、server の sign-in と cloud enabled が必要（`OLLAMA_NO_CLOUD=1` では 403）。client の `--api-key` は local target で禁止。query と max_results（1～10、既定5）を送る。results は null または配列を許容し、各 result の title/url/content は存在時に型を検証して JSON を出力。 |
| `web search --backend koboldcpp --query <text>` | `POST /api/extra/websearch` に `{"q":"<text>"}` を送信し、Bearer API key があれば認証に使う。各結果の `title`、`url`、`desc`、`content` が文字列であることを検証して JSON を出力。機能無効時は空配列が返る。 |
| `web fetch --backend ollama` | `--ollama-web-target hosted`（既定）は `POST https://ollama.com/api/web_fetch`、`local` は v0.18.0 以降の Ollama server に `POST /api/experimental/web_fetch` を送る。local route は experimental で、Ollama server 自身が hosted route へ署名付きで中継するため、server の sign-in と cloud enabled が必要（`OLLAMA_NO_CLOUD=1` では 403）。client の `--api-key` は local target で禁止。`--ollama-web-url` の URL を送り、必須の title/content は string、links は string 配列または null として検証し、JSON を出力。 |
| `embeddings create --backend ollama\|koboldcpp` | Native `/api/embed` を既定で使い、入力数と一致する同一次元ベクトルを検証。Ollama で正の整数の `dimensions` を指定した場合はベクトル長も照合します。KC は既定 port 5001、Ollama は 11434。KC は `--embedding-target /v1/embeddings` で OpenAI-compatible route、`/api/extra/embeddings` で native route を選択できる。後者は単一の非空 `input` 文字列と任意の boolean `truncate` を送り、OpenAI-style records/model/usage response を検証する。`--embedding-target /api/embeddings` では `--prompt` に単一の非空入力を要求し、deprecated な旧形式の `embedding` vector を扱う。`/v1/embeddings` では OpenAI-compatible の data record/index/model/usage schema を検証し、`encoding_format` が `float` の場合は数値 vector、KoboldCpp で `base64` の場合は有効な Base64 文字列 vector を受け付けます。 |
| `embeddings create --backend vllm` | OpenAI-compatible `/v1/embeddings` に text input/batch、token-ID array、または `--embedding-options` の `input` override として messages-shaped multimodal input を送り、input 件数に対応する record、index、model、non-negative usage を検証する。override は typed `--prompt`、`--embedding-input`、`--embedding-token-ids` と併用できない。`encoding_format:float` は同一次元の numeric vector を検証し、正の整数の `dimensions` 指定時は長さを照合する。`base64` は有効な Base64 文字列 vector を受け付ける。利用可能性は embedding model/task/server chat template に依存する。 |
| `generate --backend ollama` with OpenAI completion target override | `/v1/completions` または `/v1/chat/completions` を選択すると OpenAI-compatible request/response path を使う。片方だけを指定したときはもう片方も compatibility endpoint を既定にする。OpenAI-compatible route を使う typed `generate` は、選択中 mode に対応した route の場合に限り `--request-json` で completion の suffix/best_of/echo/logit_bias/user/n:1 と chat の response_format/reasoning_effort/reasoning を追加できる。native `/api/generate` / `/api/chat` では `--request-json` を拒否する。generated fields は override 不可。native routes は default。 |
| `decisions create --backend lm-studio` | LM Studio `POST /v1/decisions` へ model/input/questions JSON を送り、answers を含む response JSON を標準出力へ出力。`--http-headers` で追加 header を指定可能 |
| `decisions create --backend vllm` | vLLM `POST /v1/decisions` へ text input と 1〜200件の predicate/choice/score questions を送り、質問数に対応する answers を含む response JSON を出力。`cache_salt` と `safety_identifier` は省略または null を指定可能。`--http-headers` で追加 header を指定可能 |
| `messages create --backend text-generation-webui\|koboldcpp\|lm-studio\|vllm\|llama-cpp\|ollama` | Anthropic `POST /v1/messages` へ Messages JSON を送り、明示した `--max-tokens` は `max_tokens` を、`--stop-sequence` は `stop_sequences` array を上書きし、他の JSON field は保持する。stop sequence は複数指定できる。`--temperature` / `--top-p` は共通 option として登録しない。message JSON または `stream:true` の SSE events を標準出力へ出力。既定 port は TG 5000、KoboldCpp 5001、LM Studio 1234、vLLM 8000、llama.cpp 9931、Ollama 11434。TG は model 省略時にロード中の model を使い、他 backend では model が必須。TG/LM Studio は `x-api-key`、KoboldCpp/vLLM/llama.cpp/Ollama は Bearer API key を使う。Ollama には既定 `anthropic-version: 2023-06-01` を付け、未対応の `tool_choice`、`metadata`、prompt cache fields を拒否する。Ollama の count-tokens は非対応で、count-tokens は vLLM/llama.cpp のみ |
| `messages count-tokens --backend vllm\|llama-cpp` | Anthropic `POST /v1/messages/count_tokens` へ model/messages と optional token-count settings を送り、非負整数 `input_tokens` と任意の context-management summary を検証して出力。既定 port は vLLM 8000、llama.cpp 9931。`--http-headers` で reverse-proxy header を指定可能。 |
| `vertex-ai predict --backend llama-cpp` | llama.cpp `AIP_MODE=PREDICTION` の `POST /predict`（`AIP_PREDICT_ROUTE` により変更可能）へ Vertex AI JSON を送り、`--http-headers` で reverse-proxy header を転送して 1〜128件の `instances` と `predictions` の件数を照合する。各 prediction に `error` がある場合も全結果を出力し、終了状態は1とする。直接入力と streaming は受理しない。`@requestFormat` で内部 route の alias/path を選択。既定 port は 9931。 |
| `systemone create --backend lm-studio` | LM Studio Jev-compatible `POST /v1/systemone` へ model/state/questions JSON を送り、question ID 対応の answers JSON を標準出力へ出力。`--http-headers` で追加 header を指定可能 |
| `systemone create --backend vllm` | vLLM `POST /v1/systemone` へ state/questions JSON を送り、各 question ID に対応する answers を検証して JSON を標準出力へ出力。model、media、instructions、joint、cache_salt、priority、request_id、chat_template_kwargs を指定可能。 cache_salt は省略または null、もしくは @、/、バックスラッシュ、NUL を含まない1〜128文字の文字列。質問数と選択肢数の上限は model/server 設定に依存。質問と選択肢の JSON object の記載順を保持する。`--http-headers` で追加 header を指定可能 |
| `systemone create --backend ollama` | Ollama `POST /v1/systemone` へ model/state/questions と任意 images/keep_alive を送り、各 question ID の answer と input/output token usage を検証して JSON を標準出力へ出力。`--http-headers` で追加 header を指定可能。Ollama v0.35.0+。クラウド model はサインイン済み local server 経由で v0.40.5+。 |
| `batch-chat create --backend vllm` | vLLM `POST /v1/chat/completions/batch` へ複数 conversation を送り、conversation ごとの choices JSON を標準出力へ出力 |
| `rerank create --backend vllm\|llama-cpp` | vLLM の `/v1/rerank` または llama.cpp の `/reranking` へ request JSON を送り、結果形式別に index と score を検証して標準出力へ出力。llama.cpp は Jina `documents` / object response と TEI `texts` / array response に対応 |
| `pooling create --backend vllm` | vLLM `POST /pooling` へ model/input と任意 task を送り、任意の入れ子構造を保った pooling JSON を検証して標準出力へ出力 |
| `classify create --backend vllm` | vLLM `POST /classify` へ input を送り、各入力の label・probability vector・class 数を検証して標準出力へ出力 |
| `score create --backend vllm` | vLLM `POST /score` または `/v1/score` へ queries/documents を送り、各 score と input index を検証して出力。route は `--http-path` で選択 |
| `cohere-embed create --backend vllm` | vLLM `POST /v2/embed` へ Cohere Embed v2 の texts/images/inputs と embedding options を送り、各 requested type の vector 数・値型を検証して出力 |
| `cohere-chat create\|stream --backend vllm` | vLLM の任意 `POST /cohere/v2/chat` に Cohere Chat v2 JSON を送り、通常 JSON response envelope または Cohere SSE `message-start` → `message-end` event lifecycle を検証。Streaming は元 event chunk を標準出力へ転送し、明示 `--model` は body の model を上書きする。server には Cohere SDK と `VLLM_ENABLE_COHERE_API=1` が必要 |
| `render create --backend vllm --http-path /cohere/v2/chat/render` | Cohere Chat v2 request を vLLM token-in renderer に送り、token IDs を検証。Cohere SDK・`VLLM_ENABLE_COHERE_API=1` に加え、server の scale-out または tokens-only 設定が必要 |
| `moderations create --backend text-generation-webui` | Text Generation Web UI `POST /v1/moderations` へ input を送り、moderation results JSON を標準出力へ出力 |
| `images generate --backend text-generation-webui` | Text Generation Web UI `POST /v1/images/generations` へ prompt と任意の画像生成 JSON fields を送る。steps・n・batch_size・batch_count は指定時に1以上、cfg_scale は0以上とする。batch_size 省略または null 時は n を使う。created と data[] の PNG Base64 または data URI、要求枚数を検証して標準出力へ出す。endpoint は固定で `--http-path` は受け付けず、画像を直接保存しないため `--output-file` も受け付けない |
| `images generate --backend koboldcpp` | KoboldCpp OpenAI-compatible `POST /v1/images/generations` または `/images/generations` は `created` と単一 base64 PNG を検証して保存する。`--http-path /sdapi/v1/txt2img` は A1111 JSON request を送信し、単一画像応答 envelope を検証して PNG を保存する。A1111 animated/video response は全 JSON を保持する `backend-api request` で扱う。追加 HTTP headers を `--http-headers` で指定可能 |
| `images generate --backend vllm` | vLLM-Omni `POST /v1/images/generations` へ OpenAI-compatible JSON を送り、`n` は1〜10を指定できる。PNG/JPEG/WebP base64 を形式署名検証・復号して連番保存する。`--http-headers` で reverse proxy 用の追加 header を指定できる。`output_compression` は0〜100。`response_format:"file"` は1件なら指定画像形式、複数なら ZIP 応答を検証して保存。`model` は `--model` で上書き可能。形式・拡張 parameter はモデル依存 |
| `images segment --backend vllm` | vLLM-Omni `POST /v1/images/segmentations` へ画像1件と JSON parameter を multipart 送信する。画像は `--input-image` で指定し、`--request-json` の `image` と `image[]` は拒否する。`--http-headers` で reverse proxy 用の追加 header を指定できる。prompt または最大64件の exemplar boxes が必要。score/mask threshold、box labels、PNG base64/RLE mask の response schema を検証して JSON を標準出力へ返す。Segmentation 対応モデルが必要 |
| `images edit --backend vllm` | vLLM-Omni `POST /v1/images/edits` へ prompt と local image/mask file または URL を multipart 送信する。画像は `--input-image` / `--input-images` または `--request-json` の `url` で指定し、JSON 内の `image` と `image[]` は拒否する。`--http-headers` で追加 HTTP header を指定できる。JSON response は要求数の PNG/JPEG/WebP base64 image を形式署名検証して保存する。`stream:true` は SSE の AR text delta、final image、`[DONE]` を検証し、delta を標準出力へ出す。streaming は multi-stage image edit pipeline のみ対応 |
| `images edit --backend koboldcpp` | OpenAI-compatible `POST /v1/images/edits` または `/images/edits` は画像・任意 mask と JSON options を multipart 送信する。`--http-path /sdapi/v1/img2img` は画像を base64 `init_images` にし、任意 mask を JSON field として A1111 route へ送り、単一画像応答 envelope を検証して PNG を保存する |
| `images interrogate --backend koboldcpp` | KoboldCpp の A1111互換 `POST /sdapi/v1/interrogate` へ1画像を Base64 JSON で送り、CLIP/DeepDanbooru caption を検証して出力 |
| `images progress --backend koboldcpp` | KoboldCpp の A1111互換 `GET /sdapi/v1/progress` から genkey/skip_current_image を指定して進捗 JSON を検証・取得 |
| `images cached-result --backend koboldcpp` | `--request-json` に必須 `genkey` を指定して A1111互換 `GET /sdapi/v1/get_last.json` の cached result object を検証・取得。未キャッシュ key の 404 はエラーとして扱う |
| `images samplers --backend koboldcpp` | 公開 A1111互換 `GET /sdapi/v1/samplers` を呼び、required `name`、`aliases[]`、string-valued `options` と追加fieldを検証・出力。認証を要求せず `--api-key` は適用外。reverse proxy の追加 header は `--http-headers` で指定できる |
| `images models --backend koboldcpp` | 公開 A1111互換 `GET /sdapi/v1/sd-models` を呼び、checkpoint `title`、`model_name`、`filename` と nullable hash/config 情報を検証・出力。認証を要求せず `--api-key` は適用外。reverse proxy の追加 header は `--http-headers` で指定できる |
| `images options --backend koboldcpp` | 公開 A1111互換 `GET /sdapi/v1/options` を呼び、実行中 WebUI の設定 object を拡張 field を含めて JSON 出力。`--http-headers` で追加 header を指定でき、`--api-key` は適用外 |
| `images latent-upscale-modes --backend koboldcpp` | 公開 A1111互換 `GET /sdapi/v1/latent-upscale-modes` を呼び、KoboldCpp が常に返す空 array を確認・出力。`--http-headers` で追加 header を指定でき、`--api-key` は適用外 |
| `images schedulers --backend koboldcpp` | 公開 A1111互換 `GET /sdapi/v1/schedulers` を呼び、required `name`/`label` と optional `aliases[]`/`default_rho` / `need_inner_model` の型を検証して出力。認証を要求せず `--api-key` は適用外。reverse proxy の追加 header は `--http-headers` で指定できる |
| `images upscalers --backend koboldcpp` | KoboldCpp の A1111互換 `GET /sdapi/v1/upscalers` を呼び、利用可能な upscaler 名と任意 metadata を検証・取得 |
| `images upscale --backend koboldcpp` | KoboldCpp の A1111互換 `POST /sdapi/v1/upscale` へ1画像と Extras options を送り、base64 PNG/JPEG/WebP を検証・復号して拡張子を合わせて保存 |
| `images upscale-batch --backend koboldcpp` | KoboldCpp の A1111互換 `POST /sdapi/v1/extra-batch-images` へ複数画像を一括送信し、結果数と各画像データを検証して `--output-file` を基に連番・形式別ファイルへ保存 |
| `health check --backend text-generation-webui` | Text Generation Web UI `GET /v1/internal/health` を呼び、health JSON を標準出力へ出力。`--http-headers` で追加 header を指定可能 |
| `health check --backend llama-cpp` | llama.cpp public `GET /health` を呼び、`status=ok` を含む JSON を検証して出力。`--http-path /v1/health` で versioned alias を選択可能。モデル準備中の HTTP 503 は失敗、API key は送信せず、追加 header は `--http-headers` で指定可能 |
| `health check --backend koboldcpp` | KoboldCpp v1.97 以降の公開 `GET /ping` を呼び、2xx を healthy として応答本文を標準出力へ出力。既定 port は 5001。reverse proxy 用の追加 header は `--http-headers` で指定でき、`--api-key` は受け付けない |
| `health check --backend ollama` | Ollama の `GET /` を呼び、HTTP 成功と本文 `Ollama is running` を検証して出力。`--http-method HEAD` は空本文の HEAD request を実行し、HTTP 成功を検証する。指定可能な method は GET/HEAD。`--http-headers` で reverse proxy 用の追加 header を送信できる。既定 port は `11434` |
| `health check --backend vllm` | vLLM `GET /health` liveness probe を呼び、2xx 応答を成功として body を標準出力へ出力。reverse proxy 等の追加 header は `--http-headers` で指定できる |
| `health ready --backend vllm [--vllm-server-health-timeout-seconds <seconds>]` | vLLM `GET /health_generate` generation-readiness probe を呼ぶ。`timeout_s` は各 engine rank の probe 応答待ち時間で、正の有限秒数を指定できる。省略時は server default 20 s。endpoint は sleeping/paused、engine dead、probe timeout/failure 等で503となり得るため、liveness 判定には `health check` (`/health`) を使う。これは HTTP client deadline ではない。client 側は別途 `--network-request-timeout` の制約を受け、小さい値が先に満了すると server probe 完了前に接続を終了する場合がある。`--http-headers` で追加 header を指定でき、readiness endpoint は API-key 認証対象外。2xx 応答を成功、HTTP 503 等を失敗として扱う |
| `server version --backend vllm` | vLLM `GET /version` を呼び、`version` が空でない文字列の JSON object を検証 |
| `server load --backend vllm` | vLLM `GET /load` を呼び、非負整数 `server_load` を含む JSON object を検証 |
| `server metrics --backend vllm` | vLLM `GET /metrics` を呼び、Prometheus HELP/TYPE records を含む body を標準出力へ出力 |
| `server tokenizer-info --backend vllm` | vLLM `GET /tokenizer_info` を呼び、tokenizer configuration JSON object を標準出力へ出力。endpoint は既定で無効なため server 起動時に `--enable-tokenizer-info-endpoint` が必要。tokenizer/chat template 情報を公開するため、必要な環境に限って有効化する。vLLM の現行 Rust frontend は route を未実装として501を返すため、Python frontend を使用する |
| `server info --backend vllm` | vLLM `GET /server_info` を呼び、設定・環境情報を含む JSON object を検証して出力。Hermit は `config_format=json` を既定とし、`text` も指定できる。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server pause --backend vllm` | vLLM `POST /pause?mode=<abort\|wait\|keep>&clear_cache=<bool>` で generation を pause。`--vllm-server-pause-mode` の既定 `abort` は実行中 request を中断する。cache clear の既定は true。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server checkpoint-prepare\|checkpoint-status\|checkpoint-restore --backend vllm` | vLLM process checkpoint lifecycle を実行・照会する。prepare は POST で `--vllm-server-checkpoint-mode` (`abort`/`wait`/`keep`、既定 `wait`) を渡し、status は GET で200/503/500の state response を返し、restore は POST で復帰する。server 起動時に `--enable-sleep-mode` が必要 |
| `server ping --backend vllm` / `server invocations --backend vllm` | SageMaker health check は GET (任意 `--http-method POST`) で空応答、invocations は JSON `--request-json` を POST し model task に応じた inference response をそのまま返す。どちらも `--api-key` で保護されない |
| `server scale-elastic-ep --backend vllm` / `is-scaling-elastic-ep` | `--vllm-server-elastic-ep-options` の JSON body を POST `/scale_elastic_ep` へ送り、POST `/is_scaling_elastic_ep` で scaling status を取得する。必要な server configuration は `enable_expert_parallel`、`enable_elastic_ep`、`enable_eplb`、Ray data-parallel backend、および目標以上の `elastic_ep_max_dp_size`。scale route は `--api-key` の認証対象外で、Rust frontend では HTTP 501。 |
| `server resume --backend vllm` | vLLM `POST /resume` で generation を再開。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server is-paused --backend vllm` | vLLM `GET /is_paused` から pause 状態の boolean を取得。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server weight-info --backend vllm` | vLLM `GET /weight_info` から最新の確定済み weight version JSON object を取得。server 起動時の `VLLM_SERVER_DEV_MODE=1` が必要 |
| `server world-size --backend vllm` | vLLM `GET /get_world_size?include_dp=true` から data parallelism を含む positive integer `world_size` を取得。`include_dp=true` は TP × PP × DP、`--vllm-server-world-size-include-data-parallelism false` は TP × PP を返す。server は `VLLM_SERVER_DEV_MODE=1` が必要で、この endpoint は API-key 認証対象外 |
| `server is-sleeping --backend vllm` | vLLM `GET /is_sleeping` から boolean `is_sleeping` を取得。server 起動時の `VLLM_SERVER_DEV_MODE=1` と `--enable-sleep-mode` が必要 |
| `server sleep --backend vllm` | vLLM `POST /sleep` で level 0〜2 の sleep と既存 request の処理 mode を指定 |
| `server wake-up --backend vllm` | vLLM `POST /wake_up` で engine を復帰。`--vllm-server-wake-up-tags` により weights、KV cache、scheduling を選択可能 |
| `server omni-sleep --backend vllm --request-json <json>` | vLLM-Omni `POST /v1/omni/sleep` へ `stage_ids` と level 1 または 2 を送り、OmniACK fields を検証する。`--http-headers` で追加 header を指定可能 |
| `server omni-wake-up --backend vllm --request-json <json>` | vLLM-Omni `POST /v1/omni/wakeup` へ `stage_ids` を送り、OmniACK fields を検証する。`--http-headers` で追加 header を指定可能 |
| `server run --backend vllm --request-json <json>` | vLLM-Omni experimental `POST /v1/run` へ object `stage_input` と任意の非負整数 `replica_id` を送る。`--http-headers` で追加 header を渡す。request JSON と response body は stage 間転送用に保持する。server 側で `VLLM_OMNI_ENABLE_RUN_ENDPOINT=1` が必要で、stage 0 の入力構築と final output の decode は caller が行う。信頼できる caller のみに公開し、長時間推論用 timeout を指定する |
| `server release-kv-cache --backend vllm` | level 0 pause 完了後に vLLM `POST /release_kv_cache_memory` で KV cache の物理 GPU memory を解放 |
| `server reset-prefix-cache --backend vllm` | vLLM `POST /reset_prefix_cache` で prefix cache を reset。`--vllm-server-reset-running-requests` と `--vllm-server-reset-external-cache` で実行中 request と external connector cache の扱いを指定 |
| `server reset-mm-cache --backend vllm` | vLLM `POST /reset_mm_cache` で multimodal processor cache を reset。`VLLM_SERVER_DEV_MODE=1` が必要 |
| `server reset-encoder-cache --backend vllm` | vLLM `POST /reset_encoder_cache` で encoder output cache を reset。weight update 後の stale encoder output invalidation に使う。`VLLM_SERVER_DEV_MODE=1` が必要 |
| `server kv-event-sources --backend vllm` | vLLM `GET /kv_event_sources` から DP rank ごとの KV event publisher 設定 object を取得する。engine core のない render-only server では空 object を返す。internal endpoint の情報を含む場合があり、API key 保護対象外 |
| `server fault-tolerance-apply --backend vllm` / `fault-tolerance-status` | vLLM `POST /v1/fault_tolerance/apply` で retry/scale_down を各 engine に指示し、`GET /v1/fault_tolerance/status` で `schema_version`、engine count、rank status を取得する。apply body は `--request-json` で渡し、`--http-headers` で追加 header を指定できる。両 operation は `--enable-fault-tolerance`、`--enable-expert-parallel`、FT 対応 all2all backend が必要で、scale_down は EPLB/redundant experts と checkpoint へのアクセスも必要 |
| `server start-profile --backend vllm` / `stop-profile` | vLLM `POST /start_profile` / `POST /stop_profile` で profiler を開始・停止する。開始には server 起動時の profiler configuration が必要で、trace は server 側に保存される。用途は local development/profiling で、推論に大きな overhead が加わる。開始時の任意 JSON body は `--vllm-server-profile-options` で渡す |
| `server init-weight-transfer\|start-weight-update\|start-draft-weight-update\|update-weights\|finish-weight-update\|set-weight-version\|shutdown-weight-transfer --backend vllm` | vLLM の weight-transfer control-plane lifecycle。`--vllm-server-weight-transfer-options` は JSON object を各 action の body として送る。init は `init_info` object、update は `update_info` object、finish は任意の `weight_version` non-empty string、set-version は必須の `new_version` non-empty string。その他の lifecycle action は空 body を既定とする |
| `server abort-requests --backend vllm` | vLLM `POST /abort_requests` で in-flight request を中断。`--vllm-server-abort-request-ids` を省略すると全件を対象とする。開発 endpoint は `VLLM_SERVER_DEV_MODE=1` が必要で、API key 認証対象外 |
| `server abort-token-requests --backend vllm` | vLLM `POST /inference/v1/abort_requests` で token-generation request を非同期中断。server が返す `request_id`（`generate-tokens-` prefix 付き）を `--vllm-server-abort-request-ids` で1件以上指定する。`/inference` の API-key 認証を適用する。`--tokens-only` server では `--http-path /abort_requests` で alias を明示できるが、この alias は API-key を受け付けない |
| `server collective-rpc --backend vllm` | vLLM `POST /collective_rpc` を実行し、all worker の result array を受け取る。CLI/INI は `VLLM_SERVER_DEV_MODE=1` の開発 endpoint が必要。任意 worker method を実行できるため信頼できる server に限定する。upstream は data-plane data ではなく control message のみを送ることを推奨する。 |
| `server weight-checker --backend vllm` | vLLM `POST /weight_checker` に `action=checksum\|reset\|compare` を送り、checksum map、reset status、または baseline 比較結果を検証する。`reset` は checker 対象の model parameter をゼロ化する（buffer、draft model、LoRA adapter は対象外）。操作中は inference を pause し、weight restore と compare 完了まで resume しない |
| `token-generation create --backend vllm` | token ID prompt と `sampling_params` を vLLM `POST /inference/v1/generate` へ渡す。`--model` は JSON の model を上書きする。SDK の独立した model と body の model が異なる場合は拒否する。`output_mode` に応じ token IDs、text、または `parse_context` を使った assistant message/delta を検証する。`stream:true` では SSE choices、usage chunk、`[DONE]` を検証し、raw bytes を逐次出力する。route は `--enable-scale-out` または `--tokens-only` で利用可能。derender で `parse_context.include_reasoning:false` の場合、上流が非表示にする `token_ids:null` を許容する |
| `generation stop --backend text-generation-webui` | Text Generation Web UI `POST /v1/internal/stop-generation` を呼び、JSON string `"OK"` を受け取る |
| `logits get --backend text-generation-webui` | Text Generation Web UI `POST /v1/internal/logits` へ文字列 prompt と任意の sampler options を送る。use_samplers は boolean、top_logits・max_tokens は整数または null、temperature・top_p・penalty は数値または null とする。数値マップまたは logits に数値マップを持つ JSON を検証してそのまま出力 |
| `chat-prompt create --backend text-generation-webui` | Text Generation Web UI `POST /v1/internal/chat-prompt` へ messages/options を送る。messages は空でない配列とし、各 role と content を指定する。function role は受け付けず、assistant の content 省略・null は tool_calls がある場合に限る。content 配列は text または image_url を使う。整形済み prompt JSON を出力 |
| `loras list --backend text-generation-webui` | Text Generation Web UI の admin API `GET /v1/internal/lora/list` から LoRA 名一覧を取得 |
| `loras load --backend text-generation-webui` | admin API `POST /v1/internal/lora/load` に `lora_names` 配列を送り、`"OK"` を受け取る |
| `loras unload --backend text-generation-webui` | admin API `POST /v1/internal/lora/unload` を呼び、`"OK"` を受け取る |
| `loras list --backend vllm` | `GET /v1/models` を呼び、served model とロード済み LoRA adapter を確認できるモデル一覧を検証して出力 |
| `loras load --backend vllm` | `POST /v1/load_lora_adapter` に `lora_name` / `lora_path` と任意 dynamic load option を送り、成功 body を出力 |
| `loras unload --backend vllm` | `POST /v1/unload_lora_adapter` に `lora_name` を送り、成功 body を出力 |
| `loras sagemaker-load --backend vllm` | `POST /adapters` に `name` / `src` と任意 dynamic load option を送り、成功 body を出力。入力 options は `lora_name` / `lora_path` を受け付ける |
| `loras sagemaker-unload --backend vllm` | `DELETE /adapters/{adapter_name}` を呼ぶ。入力 options の `lora_name` を path segment として URL encode する |
| `backend-api request\|stream --backend <text-generation-webui\|koboldcpp\|style-bert-vits2\|lm-studio\|llama-cpp\|vllm\|ollama>` | 任意 backend HTTP route へ method/path と JSON または raw body、Content-Type、追加 header を送る。`request` は応答全体、`stream` は受信 chunk を標準出力へ逐次出力。Style-Bert-VITS2 も共通の `--backend-host` / `--backend-port` を使用し、既定 port は 5000 とし、FastAPI OpenAPI/docs/custom routes にもアクセスできる。KoboldCpp は websearch、multiplayer、server-side data API、llama.cpp は conditional `/tools/tasks` JSON/SSE management API もこの経路で利用できる |
| `backend-api mcp --backend koboldcpp` | JSON-RPC 2.0 `initialize`、`tools/list`、`tools/call` を KoboldCpp `/mcp` へ POST し、request params、response ID、success/error envelope、および method-specific result を検証する。JSON-RPC error と tool content はそのまま出力 |
| `backend-api handshake --backend <text-generation-webui\|koboldcpp\|style-bert-vits2\|lm-studio\|llama-cpp\|vllm\|ollama>` | 指定 route へ WebSocket Upgrade handshake を送り、成功後に normal close する。request body と Content-Type は使わず、application frame の送受信はしない。 |
| `backend-api websocket --backend <text-generation-webui\|koboldcpp\|style-bert-vits2\|lm-studio\|llama-cpp\|vllm\|ollama>` | 指定 route で JSON object text frames と file-backed binary frames を送受信する。binary frames は text frames の後に指定順で送る。送信は `--websocket-send` / `--websocket-send-binary-file`、受信上限は `--websocket-receive-count` で指定する。peer が上限より前に close した場合は受信を終え、`style-bert-vits2` でも共通の `--backend-host` / `--backend-port` を使う。 |
| `embeddings create --backend text-generation-webui\|koboldcpp\|lm-studio\|llama-cpp\|vllm\|ollama` | 指定した LLM server の embeddings API を呼び出し、応答 JSON を標準出力へ出力 |
| `tokenize encode --backend llama-cpp` | llama.cpp の既定 `/tokenize` へテキストと tokenizer option を送り、token JSON を標準出力へ出力。`--http-headers` で追加 HTTP header を指定可能 |
| `tokenize decode --backend llama-cpp` | llama.cpp の既定 `/detokenize` へ token ID を送り、テキスト JSON を標準出力へ出力 |
| `tokenize encode --backend text-generation-webui` | Text Generation Web UI の `/v1/internal/encode` へ text を送り、token ID と長さの JSON を標準出力へ出力。`--http-headers` で追加 HTTP header を指定可能 |
| `tokenize decode --backend text-generation-webui` | Text Generation Web UI の `/v1/internal/decode` へ token ID を送り、text の JSON を標準出力へ出力 |
| `tokenize encode\|decode --backend koboldcpp` | KoboldCpp の `/api/extra/tokencount` または `/api/extra/detokenize` へ prompt / token ID を送り、応答 JSON を出力。`--http-headers` で追加 HTTP header を指定可能 |
| `tokenize encode --backend vllm` | vLLM `POST /tokenize` へ text prompt または `--tokenize-json` の chat messages/template/media fields を送り、token/count/model-length response schema を検証。`--http-headers` で追加 HTTP header を指定可能。route は API-key middleware 対象外のため `--api-key` は指定不可 |
| `tokenize decode --backend vllm` | vLLM `POST /detokenize` へ token ID を送り、`prompt` string response を検証。route は API-key middleware 対象外のため `--api-key` は指定不可 |
| `generation stream --backend koboldcpp` | generation JSON を `/api/extra/generate/stream` へ送り、SSE event を逐次標準出力へ出力 |
| `generation check\|abort\|logprobs --backend koboldcpp` | generation check/abort または `/api/extra/last_logprobs` を呼び出す。`check` / `logprobs` は `--request-json` に空でない string `genkey` を指定すると POST で対象 request を選択し、省略時は GET。`abort` は `--request-json` を省略可能で、指定する場合は JSON object とし `genkey` は空でない string。`logprobs` は object envelope と optional nullable `logprobs` object を検証し、詳細値を保持して JSON を出力する |
| `server shutdown --backend koboldcpp` | KoboldCpp `/api/extra/shutdown` を呼び出す。対象 server は `--singleinstance` で起動し、Hermit は localhost から接続する必要がある。公開 route のため `--api-key` は受け付けない。 |

vLLM の route 登録は対応 task、`VLLM_SERVER_DEV_MODE`、sleep/fault-tolerance flags、FastAPI docs flags で変わる。endpoint plugin は `VLLM_PLUGINS` の明示 allowlist と task 条件を満たすと core route を追加または同じ method/path で置換でき、`--middleware` も認証挙動を変更できる。標準 `--api-key` middleware が保護する path prefix は `/v1`、`/v2`、`/inference`、`/cohere` に限られる。管理 route は専用 command を使う前に接続先の frontend、task、feature flags、plugin/middleware、外部認証を確認する。

テキスト生成バックエンドでは `--generation-mode completions`（既定）または `chat-completions` を選べます。Completions はプロンプト文字列を API に送り、トークン数を確認しながら複数回に分けて生成を継続できます。

backend が context length を公開しない場合、prompt truncation は入力を保持し、各 request に backend の max-token 値を使います。Text Generation Web UI は `/v1/internal/token-count` に `{text}` を送り、`length` を読みます。

OpenAI-compatible backends は標準 Completions/chat request JSON を使い、token count を `usage.prompt_tokens` から読みます。Ollama は native generate/chat JSON を使い、token count は `prompt_eval_count` から読みます。

Chat Completions は会話 JSON を保存します。画像入力は既存の chat message 形式で送信します。

専用 adapter のない HTTP operation は `backend-api request` で呼び出せます。SSE 等の HTTP streaming response は `backend-api stream` で raw chunk を逐次転送します。

Text Generation Web UI の typed `generate --text-generation-webui-stream` は completions SSE を検証し、`choices[0].text` を生成結果へ集約します。Text Generation Web UI、KoboldCpp、vLLM、Ollama、LM Studio、llama.cpp の OpenAI-compatible Completions/chat streams は request mode、SSE choice/usage fields、`[DONE]` 終端を検証します。

LM Studio は OpenAI-compatible `/v1/*` に加え、旧 REST v0 の `/api/v0/completions` と `/api/v0/chat/completions` を同じ validator で扱います。llama.cpp の `/completions` と `/chat/completions` unversioned aliases も同じ validator を使い、query string と元の response chunks を保持します。

llama.cpp router `/models/sse` は `model` / `event` と optional `data` envelope を検証します。KoboldCpp stream が `finish_reason: "error"` または error object を返した場合、Hermit は raw chunk を転送した後に command failure を返します。

`backend-api handshake` は WebSocket Upgrade と normal close を実行し、application frame は処理しません。`backend-api websocket` は JSON object text frame と raw binary file frame を送信し、text/binary の受信 frame を出力します。

binary file frames は JSON text frames の後に指定順で送ります。WebSocket connect、handshake、frame 操作、close はそれぞれ設定した network connect/request timeout を TCP stream の期限として適用します。

backend の route と request field は、この章の operation 一覧と各 option の説明を参照してください。

KoboldCpp の `completions create --http-path` は `/v1/completions` に加え、公式 alias `/v1/completion` と `/completions` を受け付けます。

### 共通オプション

| オプション | 既定値・動作 |
| --- | --- |
| `--help`, `-h` | ヘルプを表示して終了 |
| `generate --backend` | `text-generation-webui`, `koboldcpp`, `lm-studio`, `llama-cpp`, `vllm`, `ollama`, `stable-diffusion-webui`, `style-bert-vits2`, `comfyui` のいずれか。生成コマンドで必須 |
| `--path-base` | `.`。相対パスの基準 |
| `--logging-level` | `info`。`trace`, `debug`, `info`, `warning`, `error`, `fatal` |
| `--logging-file` | `log`。空文字ならファイルログなし |
| `--config` | `config.ini` |
| `--logging-console` | 既定 `false`。true はログを標準エラーへ追加する。生成結果の標準出力には影響しない。generic/API command は各出力契約を維持する。 |
| `--macros-enabled` | `true`。macro 展開を全体で切り替え、false では placeholder を評価せず入力を保持する。無効時は `stdin` builtin のための読み込みも行わない。 |
| `--iteration-count` | `1`。`-1` は無限反復。それ以外は1以上 |
| `--variable` | `key=value` 形式のマクロ変数を複数指定 |
| `--random-seed` | 省略時は backend default。明示 `-1` は反復ごとに1..999999から seed を決定し、正数は全反復に固定 |

設定ファイルは INI 形式で、`--config` の既定値は `config.ini` です。空文字列を指定すると読み込みを無効化します。初回は CLI または既定の `--config` と `--path-base` で INI を読み、backend selector を取得します。その後、選択した command/backend の strict option schema で CLI と INI を再解析し、適用外の option/key はエラーにします。CLI の明示値が同じ INI key より優先されます。ファイルを開けない場合は読み込みを省略します。初回に読んだ INI の `config` / `path-base` 値は strict schema の再読込先にも使うため、1段階の config path redirect が可能です。起動後に `--variable` の値をマクロ変数として登録します。

### コマンドラインオプション一覧

以下の表は command ごとに利用できる option とその動作を示します。短縮形の `—` は短縮形がありません。共通 option 表は既定値を、backend 別の表は送信する API field と用途を示します。 TextGen/KoboldCpp/Ollama の sampler では、API が省略時に server/model 設定を使う field は、既定値を wire request に注入せず明示時だけ送信します。表の Config 初期値と wire default は別に説明します。全項目の既定値は `Hermit --help` でも確認できます。

#### 共通・制御

| オプション名 | 省略形 | 既定値 | 機能 |
| --- | --- | --- | --- |
| `--help` | `-h` | — | ヘルプを表示する。 |
| `--backend` | — | なし | 接続先 backend を選択する。利用できる組み合わせは command ごとに異なり、各 command の一覧に記載する。 |
| `--vllm-server-collective-rpc-options` | — | `""` | `server collective-rpc --backend vllm` 専用で、空 default。必須の非空 `method` string、任意の JSON value array `args`、任意の JSON value object `kwargs`、任意の非負数 seconds `timeout` を含む JSON object。`args`/`kwargs` の値は scalar、array、object、null を許可する。`timeout` の null または省略は server default（無期限待機）を使う。未知の field も body に保持して upstream へ送る。 |
| `--vllm-server-health-timeout-seconds` | — | なし | vLLM `health ready` の `/health_generate?timeout_s=...` query を指定する正の有限秒数。各 engine rank の probe wait に適用し、省略時は server default 20 s。HTTP client の `--network-request-timeout` とは別であり、client timeout が短い場合は server の probe timeout より前に接続が切れる。`health check` では使用できない。 |
| `--vllm-server-weight-checker-options` | — | なし | vLLM weight checker の action と baseline を JSON object で指定する。`checksum`/`reset`/`compare` を受け付け、compare baseline は tensor name から64桁 SHA-256 hex への object。reset は checker 対象 parameter をゼロ化する破壊的操作で、buffer/draft model/LoRA adapter は対象外。pause 中に実行し、weight restore と compare 完了まで resume しない。checksum は weights を CPU へコピーするため高 latency path で実行しない。HTTP endpoint は `VLLM_SERVER_DEV_MODE=1` が必要で API-key 保護外。 |
| `--path-base` | — | `.` | 相対パスの基準ディレクトリを指定する。 |
| `--logging-level` | — | `info` | `trace`、`debug`、`info`、`warning`、`error`、`fatal` から記録する最低ログレベルを指定する。 |
| `--logging-file` | — | `log` | ログ出力先を指定する。空文字は file sink を無効にする。拡張子がなければ `.txt` を補い、相対 path は `--path-base` から解決して親 directory を作成する。 |
| `--config` | — | `config.ini` | 設定ファイルを指定する。 |
| `--logging-console` | — | `false` | error 未満の診断ログを標準エラーへ追加する。最終例外エラーは常に標準エラーへ表示する。生成結果の標準出力には影響しない。 |
| `--macros-enabled` | — | `true` | macro 展開の全体切替。false のとき展開対象の入力文字列をそのまま保持する。INI key も同名。 |
| `--iteration-count` | — | `1` | `generate` の反復回数を指定する。`-1` または1以上を指定する。 |
| `--variable` | — | なし | マクロ変数を key=value 形式で定義する。 |
| `--random-seed` | — | なし | `generate` で backend seed を上書きする。`-1` は反復ごとに1..999999からランダムに選び、正数は全反復で固定する。省略時は backend default を使う。 |
| `--network-connect-timeout` | — | `10` | backend API 接続確立 timeout。1..2147483 を許可し、0、負値、上限超過を拒否する。TCP transport は DNS 解決と接続確立で同じ期限を使う。 |
| `--network-request-timeout` | — | `300`（vLLM `speech duplex` / `robot-policy session` は省略時600 s） | backend HTTP/TCP request と WebSocket operation の timeout。1..2147483 を許可し、適用単位は transport に従う。TCP は request の送信と応答読取りに期限を適用する。 |
| `--backend-host` | — | `localhost` | 選択 backend API の host。Ollama hosted API は `https://` scheme も指定できる。Style-Bert-VITS2 generate は専用 host option を使う。 |
| `--backend-port` | — | command/backend default（schema default `5000`） | backend API の port。明示値は ASCII 数字の1..65535。Style-Bert-VITS2 generate は専用 port option を使う。 |
| `--api-key` | — | 空 | 対応 operation の認証 credential。多くは Bearer Authorization を使いますが、認証方式と option scope は operation ごとに異なります。各 command の説明を確認してください。 |

#### 共通テキスト生成値と sampler

`--max-tokens`、`--temperature`、`--top-p` は6 text backend の `generate` と OpenAI-compatible completions/chat create、KoboldCpp/LM Studio/llama.cpp/Ollama の Responses create、LM Studio/Ollama/KoboldCpp の native-chat create、Ollama/KoboldCpp の native-generate create で使用する。同じ task meaning を backend adapter ごとに API field へ変換する。

`--max-tokens` は1以上、`--temperature` と `--top-p` は有限値0..1。`generate` の未指定 token limit は wire request から省略し、backend の既定値を使う。

Hermit のローカル反復予算は KoboldCpp では `/api/v1/config/max_length`、他 backend では512を初期値にするが、この値は API へ送らない。明示した `--max-tokens` だけを request field に設定する。

temperature/top-p の Config 初期値は1.0だが、6 text backend は API が server/model default を使う未指定 field として扱い、明示値だけ送信する。API create も未指定値を JSON に追加せず、明示値のみ対応 field を上書きする。

vLLM Chat Completions は `max_completion_tokens`、KoboldCpp Responses は `max_tokens`、他の Responses API は `max_output_tokens` を使います。各 command の field mapping は、この節の option 表に記載します。Anthropic Messages create は `--max-tokens` のみを受け付け、sampling option は受け付けません。

TextGen の Messages 本文では system の配列は text block を使います。message content の配列は text、thinking、assistant の tool_use、user の base64 image または tool_result を使えます。tool_result の content は文字列または text block 配列です。上流で処理されない block や不正な tool 定義・tool_choice は送信前に拒否します。上流は入力の thinking block を会話本文から除きます。SDK の本文 JSON では上流の sampling fields も指定できます。

これらの option は上記 operation scope 外の command と画像・音声・workflow backend では受け付けない。`--stop-sequence` は `generate` の6 backendで共通化する。

明示値は Text Generation Web UI/LM Studio/llama.cpp/vLLM の `stop`、KoboldCpp の `stop_sequence`、Ollama の `options.stop` に反映する。省略時は各 backend の停止条件を維持し、request に stop field を注入しない。

KoboldCpp の stop sequence の trim behavior と seed は provider option のままとする。`--presence-penalty` は有限値 -2..2、未指定時0とする。

`generate` と OpenAI-compatible create の6 text backend、および Ollama/KoboldCpp native-compatible chat/generate create で使え、明示時は各 `presence_penalty` field へ変換する。未指定の generate は0 fieldを省き、raw request create は既存 field を保持して値を追加しない。

Responses、Messages、LM Studio native-chat には登録しない。`--frequency-penalty` は意味とAPI fieldが一致する Text Generation Web UI、LM Studio、llama.cpp、vLLM、Ollamaに限定し、text `generate`、OpenAI-compatible completion/chat create、および Ollama native-compatible chat/generate create で明示時のみ反映する。

範囲は有限値 -2..2。Ollama native APIでは `options.frequency_penalty` を使う。

KoboldCpp native-compatible API は同名 field を `presence_penalty` の alias として扱うため、`--frequency-penalty` は KoboldCpp のどの operation にも登録しない。省略時は request JSON に値を追加しない。

`generate --backend ollama` の native `/api/generate` と `/api/chat` は、Ollama API の既定 `stream:true` に従い、`stream` field を省略する。Hermit は NDJSON を内部で検証・集約して通常の生成文字列として返す。token-count preflight は同期 JSON を必要とするため `stream:false` を指定する。Ollama OpenAI-compatible route は選択した OpenAI API の streaming 設定に従う。

KoboldCpp Completions / Chat Completions では、sampler option は明示した値だけを request に含めます。省略した値は server 設定や `--gendefaults` に委ねます。

Completions は prompt と実効 context length を使い、`--max-tokens` が明示された場合だけ `max_length` を送ります。Chat Completions は `frequency_penalty` を除き、messages と明示値を API request に反映します。画像入力は user message content に変換します。

Text Generation Web UI では、server 側の既定 sampler 値を保ちます。sampler priority や prompt truncation など生成処理に必要な値は別途 request に設定します。

Ollama native API では sampler 値を `options` object に入れます。各 option の適用 command と値域は、この節の option 表に記載します。

`generate --backend text-generation-webui|koboldcpp|ollama` では、Typical-P の意味と0から1の範囲が一致するため `--typical-p` を共有する。未指定時は3 backendすべてで field を送らず、server/model default を保つ。明示値は Text Generation Web UI の `typical_p`、KoboldCpp の `typical`、Ollama native route の `options.typical_p` へ変換する。Ollama の current schema は per-request `typical_p` を受け付けるが deprecated として request 時に warning を記録する。Ollama OpenAI-compatible route と token-count preflight では使わない。以前のbackend別名は受け付けない。

| オプション名 | 既定値 | 機能 |
| --- | --- | --- |
| `--max-tokens` | `generate`: wire default は backend に委譲; request create: なし | 生成 token 数。1以上。`generate` は明示時だけ Text Generation Web UI/LM Studio/llama.cpp/vLLM の `max_tokens`、KoboldCpp の `max_length`、Ollama の `num_predict` に設定する。未指定時は全 backend で field を省略する。ローカル反復予算は Text Generation Web UI/LM Studio/llama.cpp/vLLM/Ollama で512、KoboldCpp で `/api/v1/config/max_length` を使うが、wire default にはしない。Responses create では KoboldCpp は `max_tokens`、他3 backend は `max_output_tokens` に変換する。Messages create では `max_tokens` に変換する。 |
| `--temperature` | Config initial value `1.0`; generate/request field is omitted unless explicit | sampling temperature。共通 option では0から1までの有限値。 |
| `--top-p` | Config initial value `1.0`; generate/request field is omitted unless explicit | nucleus sampling 値。0から1の有限値。 |
| `--presence-penalty` | なし（`generate` のゼロは request へ出力しない） | Presence penalty を有限値 -2..2 で指定する。6 text backend の `generate` と OpenAI-compatible create、および Ollama/KoboldCpp native-compatible chat/generate create に対応する。Responses、Messages、LM Studio native-chat には登録しない。 |
| `--frequency-penalty` | なし（`generate` のゼロは request へ出力しない） | Frequency penalty を有限値 -2..2 で指定する。5 text backend (Text Generation Web UI、LM Studio、llama.cpp、vLLM、Ollama) の `generate` と OpenAI-compatible create、および Ollama native-compatible chat/generate create に対応する。KoboldCpp native-compatible API は同名 field が presence penalty の alias なので typed option を登録しない。 |
| `--tail-free-sampling` | `generate`: `1` | Text Generation Web UI / KoboldCpp の Tail-Free Sampling 値。有限値0..1を受け付け、1でsamplingを無効化する。両backendの `tfs` fieldへ対応する。 |
| `--top-a` | TG `0`, KoboldCpp `1` | Top-A cutoff係数。0以上の有限値。両backendのAPI field `top_a` に対応する。 |
| `--top-n-sigma` | `generate`: `0` | 平均log probabilityからの標準偏差数に基づき候補tokenを制限する。0以上の有限値。0は無効。TG `top_n_sigma`、KoboldCpp `sigma` に対応する。 |
| `--repetition-penalty` | `generate`: `1.0` | 反復抑制の倍率。1.0は無効。Text Generation Web UIは0より大きい有限値を受け付け、1未満は反復を促す。KoboldCppはAPI下限に合わせ1以上の有限値を受け付ける。API field `repetition_penalty` / `rep_pen` に対応する。 |
| `--seed` | 未指定時は backend default | 6つのテキスト backend の `generate` と OpenAI-compatible completions/chat create、および Stable Diffusion WebUI の `generate` で使う。整数1..999999。TG/Ollama OpenAI-compatible と他 text backend は `seed`、KoboldCpp generate は `sampler_seed`、Ollama native generate は明示時のみ `options.seed`、Stable Diffusion は明示時のみ `seed` に変換し、省略時は API default `-1`（ランダム seed）を維持する。明示値は `--random-seed` より優先するが、両方の同時指定は generate で拒否する。OpenAI-compatible create では明示時のみ request JSON の `seed` を上書きする。Ollama/KoboldCpp native-compatible chat/generate API create には登録しない。 |
| `--smoothing-factor` | `generate`: `0` | Text Generation Web UI / KoboldCppでQuadratic/Smoothing samplingを指定する。0以上の有限値。0で無効。API field `smoothing_factor` に対応する。 |
| `--xtc-threshold` | `generate`: `0.1` | Text Generation Web UI / KoboldCppのExclude Top Choices (XTC)で候補tokenを除外する確率threshold。0から1の有限値。API field `xtc_threshold` に対応する。 |
| `--xtc-probability` | `generate`: `0` | threshold成立時にXTCを適用する確率。0から1の有限値。API field `xtc_probability` に対応する。 |
| `--dry-multiplier` | `generate`: `0` | Text Generation Web UI / KoboldCppでDRY repetition penaltyの強度を指定する。0以上の有限値。0で無効。両backendの completions/chat request field `dry_multiplier` に対応する。 |
| `--dry-allowed-length` | `generate`: `2` | DRYでpenaltyを適用せず繰り返せる最長sequence長。0以上の整数。API field `dry_allowed_length` に対応する。 |
| `--dry-base` | `generate`: `1.75` | Text Generation Web UI / KoboldCppでDRY penalty増加率のbaseを指定する。0以上の有限値。両backendの completions/chat request field `dry_base` に対応する。 |
| `--dry-sequence-breakers` | Text Generation Web UI: newline, colon, quote, asterisk; KoboldCpp: empty array | DRY matchingを区切る文字列列を複数指定する。CLIでは複数値、INIでは同じ key を各 breaker に1回ずつ記述する。既定列はbackendごとに異なる。TextGenにはJSON配列表記の文字列、KoboldCppには文字列配列を送る。 |
| `--mirostat-tau` | TG `5`, KoboldCpp `0` | Mirostatのtarget perplexity。0以上の有限値。API field `mirostat_tau` に対応し、各backendの既定値は維持する。 |
| `--mirostat-eta` | TG `0.1`, KoboldCpp `0` | Mirostatのlearning rate。0以上の有限値。API field `mirostat_eta` に対応し、各backendの既定値は維持する。 |
| `--mirostat-mode` | `generate`: `0` | Text Generation Web UI / KoboldCpp のMirostat mode。0で無効、1/2でversionを指定する。整数0..2。API field `mirostat_mode` / `mirostat` に対応する。 |
| `--top-k` | Config default: TG/KoboldCpp `0`; Ollama: server default `40`; all omitted unless explicit | 候補に残す最大token数を指定する。0以上の整数。明示した0は対応 backend で top-k filtering を無効にする。3 backendで共有し、TG/KoboldCppは `top_k`、Ollama native routeは `options.top_k` に送る。Ollamaで明示した0の効果はserver/modelに依存する。未指定時はOllamaへfieldを送らずserver/model defaultを維持し、Ollama OpenAI-compatible routeでは拒否する。 |
| `--min-p` | 全 backend で未指定時は省略 | 3 backend で最有力 token に対する相対確率閾値を指定する。0から1の有限値で、明示した0は cutoff を無効にする。Text Generation Web UI / KoboldCpp は `min_p`、Ollama native は `options.min_p` へ写す。未指定なら server/model の値を維持する。Ollama の OpenAI-compatible route では登録しない。 |
| `--typical-p` | 全 backend で未指定時は省略 | Text Generation Web UI / KoboldCpp / Ollama native generate の Typical-P sampling 値。0から1の有限値。Ollama では明示値を `options.typical_p` に送り、deprecated request option warning の対象になる。 |
| `--stop-sequence` | backend 既定値 | `generate` と text API create で停止文字列を指定する。Text Generation Web UI/LM Studio/llama.cpp/vLLM は `stop`、KoboldCpp generate は `stop_sequence`、Ollama generate/native create は `options.stop`、Anthropic Messages create は `stop_sequences` に変換する。OpenAI-compatible completions/chat create は最大4件、Messages/native create は件数無制限。省略時は各 backend の既定動作を保ち、request に stop field を注入しない。現状 `generate` では CLI escape (`\n` 等) を unescape し、API create では入力文字列をそのまま送る。KoboldCpp の `--koboldcpp-trim-stop` は停止文字列を出力へ含めるかを個別に制御する。 |
| `--ban-end-of-sequence-token` | `false`（request 省略） | `generate --backend text-generation-webui\|koboldcpp` でEOS/end-of-text token の出力を抑止する。Text Generation Web UI は `ban_eos_token`、KoboldCpp は `use_default_badwordsids` に対応する。未指定時は field を省略して backend default を維持し、明示した true/false だけ送る。他の stop condition と最大 token 数は引き続き適用される。 |
| `--repetition-penalty-range` | `generate`: `0` | `generate --backend text-generation-webui\|koboldcpp` で反復ペナルティ対象の直近 token 数を指定する。0 は全contextを対象とし、1以上は最近のtoken数を制限する。 |

OpenAI-compatible Chat Completions ではvLLM adapterのみ `max_completion_tokens` を使用する。これはvLLMの現行ChatCompletionRequestがOpenAIの推奨fieldを提供するためである。Completions APIと他の5つのChat Completions backendは `max_tokens` を使用する。

vLLM の `chat-completions create` で JSON に両 token limit field を指定する場合、`--max-tokens` の明示値がなければ競合として拒否します。明示値がある場合は `max_completion_tokens` に反映し、`max_tokens` を除去します。

#### バックエンド接続 / 認証

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |

#### LLM task 設定

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--prompt` | — | 空既定の共通 text option。CLI/INI の `\n` などの escape を unescape する。6 text backend の `generate`、6 embedding backend の `embeddings create`、Text Generation Web UI/KoboldCpp/llama.cpp/vLLM の `tokenize encode`、vLLM `speech stream`、Style-Bert-VITS2 editor の g2p/normalize で使う。wire field は operation/backend ごとに異なる。embeddings で `--embedding-input` も指定した場合はそちらが優先し、tokenize の vLLM `messages` 形式とは併用できない。speech stream は `--prompt-file` とちょうど一方を指定する。 |
| `--prompt-file` | `prompt` | Text Generation Web UI / KoboldCpp / LM Studio / llama.cpp / vLLM / Ollama の `generate`、vLLM `speech stream`、Style-Bert-VITS2 editor の g2p/normalize で使うテキスト入力元。`--prompt` が非空ならファイルを読まず、その文字列を優先する。空ならこのファイルを読み、拡張子のない path には `.txt` を補完するため既定 path は `prompt.txt` になる。相対 path は `--path-base` 基準で解決し、file path と base path の runtime macro を展開する。vLLM `speech stream` では inline text と明示された file のちょうど一方が必要。embeddings と tokenize には登録しない。 |
| `--output-file` | — | `generate` (text-generation-webui, koboldcpp, lm-studio, llama-cpp, vllm, ollama)、画像 generate (KoboldCpp/vLLM)、edit (KoboldCpp/vLLM)、upscale/upscale-batch (KoboldCpp)、vLLM videos create-sync/stream-output/content/depth/bodies、speech create/batch/stream、vLLM audio generate、KoboldCpp music generate の結果出力先を指定する。Text Generation Web UI `images generate` の JSON-only response は標準出力へ出し、画像 file output はサポートしない。read-only command や JSON-only response の操作では受理しない。binary audio/image/video は response format に合わせた拡張子を補う。`videos stream-output` は fragmented MP4 binary chunks を受信順に `.mp4` へ追記する。`videos depth` は `.mp4` と、要求時の `.npz` を同じ basename へ保存し、`videos bodies` は要求時の vertices `.npz` を保存する。`speech batch` は basename を基に `-0001` 形式の番号と各 result の拡張子を付ける。vLLM-Omni WebSocket は複数 segment の場合に `.0001` 形式の番号を拡張子前へ付ける。 |
| `--chat-file` | — | `generate --generation-mode chat-completions` の会話履歴 JSON 入出力先を指定する。相対 path は `--path-base` 基準で解決する。extensionless path は read/write の両方で `.txt` を補完し、指定済み拡張子は保持する。既存の JSON message array を読み、missing/empty file では新規 history から開始し、応答後に user/assistant turn を含む history を同じ path へ保存する。履歴の重複キー、128階層を超える入れ子、非配列は送信前に拒否する。省略時は入力 history なしで日時・UUID付き JSON file を生成する。completions mode では CLI/INI とも受け付けない。 |
| `--generation-prefix` | — | `generate --generation-mode completions` で、入力 prompt の後ろに追加する文字列を指定する。runtime macro を展開し、追加後の prompt を token count と backend request に使う。context 長が指定されている場合は生成予約を差し引き、改行を保持した全文の token count で予算を確認する。超過時は末尾の行を除き、候補全文を再計数する。prefix が残った場合は生成結果にも含む。chat-completions mode では CLI/INI とも受け付けない。 |
| `--generation-suffix` | — | `generate --generation-mode completions` で、生成結果の後ろに追加する文字列を指定する。backend request/token count に含まず、runtime macro を展開しない。chat-completions mode では CLI/INI とも受け付けない。 |
| `--input-image` | — | `generate` では `--generation-mode chat-completions` を指定して LLM に送る画像ファイル。画像操作では操作の主画像。 |
| `--input-images` | — | `images edit --backend koboldcpp\|vllm` に追加画像を指定する。`images upscale-batch --backend koboldcpp` では batch 対象を指定し、任意の `--input-image` と併用する場合は1件以上、単独では2件以上が必要。 |
| `--input-mask` | — | `images edit --backend koboldcpp\|vllm` に使う mask image を指定する。 |
| `--input-audio` | — | `generate --backend koboldcpp\|llama-cpp\|ollama\|vllm` では `--generation-mode chat-completions` の multimodal request に追加する。KoboldCpp と llama.cpp は base64 `input_audio.data`、Ollama は OpenAI-compatible route の base64 `input_audio.data`、vLLM は base64 data とファイル拡張子由来の `input_audio.format` を使う。Ollama は `/v1/chat/completions` へ自動 routing し、native `/api/chat` を明示した場合は拒否する。speech `transcribe` は Text Generation Web UI、KoboldCpp、vLLM、Ollama、`translate` は vLLM/Ollama、`realtime-transcribe` は llama.cpp/vLLM、vLLM-Omni `voices upload` の sample にも使う。llama.cpp の通常 transcription は caller が multipart body 全体を `--request-body-file` で渡す。 |
| `--llama-cpp-realtime-sample-rate` | `0` | `speech realtime-transcribe --backend llama-cpp` の PCM16 mono input rate (Hz)。llama.cpp では必須で 8000〜192000。vLLM scope には登録せず、CLI/INI で指定すると拒否する。0 は内部 Config default/sentinel であり、llama.cpp CLI の有効な実行値ではない。 |
| `--input-video` | `""` | `generate --backend llama-cpp\|vllm --generation-mode chat-completions` で user message に追加する動画 file。path は macro と `--path-base` で解決する。llama.cpp は binary を Base64 化して `input_video.data` に入れ、vLLM は拡張子を小文字化して `.avi` / `.m4v` / `.mkv` / `.mov` / `.mp4` / `.webm` を MIME-bearing `video_url` data URL にする（その他は拒否）。`videos segment\|depth\|bodies --backend vllm` では必須 multipart `video` file として送信し、空 file または512 MiB超は拒否する。`videos create\|create-sync` の job upload は `--video-upload` を使う。モデルと video decoder の availability は server/runtime に依存する。 |
| `--video-id` | `""` | vLLM-Omni `videos show\|content\|delete` の job ID。 |
| `--video-variant` | `video` | vLLM-Omni `videos content` のみ。`video` は既定 MP4 route を使って query を省略し、`lidar` は `variant=lidar` を指定する。他の値は拒否する。LiDAR が個別 job で利用可能かは server-side descriptor に依存する。受信 content の MIME/signature を検証し、extensionless output に `.mp4` / `.npz` を補う。 |
| `--video-upload` | — | vLLM-Omni `videos create\|create-sync` 専用。`field=path` を繰り返し、最初の `=` で file role と path を分ける。role は `input_reference`、`input_references`、`guide_files`、`control_reference`、`source_reference`、`mask_reference`、`source_video`、`source_audio`、`video_noise_mask`、`audio_noise_mask` に限定する。path は macro 展開と `--path-base` で解決し、binary read 後に multipart file として送る。empty file、未対応 role、malformed syntax、`--request-json` との role 重複は拒否する。filename を安全な文字に正規化し、拡張子から Content-Type を設定する。CLI/INI で複数指定可能。 |
| `--video-frames-file` | `""` | vLLM-Omni `videos bodies` 専用。必須 `frames` JSON を multipart `frames` file part として送る。非空の有効 JSON に限り最大32 MiB。inline `request-json.frames` とは併用できず、file path は macro 展開と `--path-base` で解決する。option 未指定時は `request-json.frames` が必要で、その inline JSON は1 MiB以下。 |
| `--video-intrinsics-file` | `""` | `videos bodies` の任意 camera intrinsics JSON を multipart `intrinsics` file part として送る。inline `request-json.intrinsics` と排他的。JSON は全 frame 共通の3×3行列、frame index 順の行列配列、または frame index 文字列を key とする行列 object。要求対象 frame ごとに行列を持ち、`fx == fy`、焦点距離は1..10^7、主点の絶対値は10^7以下。file は非空・有効 JSON で最大32 MiB、path は macro 展開と `--path-base` で解決する。省略時は vLLM-Omni の画像対角線由来 default intrinsics を使う。 |
| `--video-output-controls-file` | `""` | `videos stream-output` の 任意 JSON array（空配列可）。各項目は finite・非負かつ非減少の `at` 秒と object `event` を持つ。playback は非負 finite の `position_seconds`、interaction は object の `interaction.event`、ping/stop は `type` のみ。stop は末尾に限り、pacing 有効なら playback を含める。 |
| `--video-stream-events-file` | `""`（`videos stream` では必須） | 非空 JSON array file。入力 order の `video.frame` と `video.query` を各1件以上含め、`video.query` より前に frame が必要。`audio.chunk` は任意。frame/audio の `data` は非空 Base64 形式を検証するが、frame が JPEG/PNG、audio が PCM16 16 kHz mono であることはローカル decode せず、server 側の検証に委ねる。event は `session.config` の後、記載順に送信し、末尾に `video.done` を送る。file path は macro 展開と `--path-base` で解決する。 |
| `--voice-name` | `""`（upload/delete では必須） | vLLM-Omni `voices upload\|delete` の registry voice 名。ASCII letter/digit/underscore/hyphen/dot のみを許可し `.` / `..` は拒否する。upload は multipart `name` field、delete は validated name を URL path に使う。upload/delete 前に registry を取得し、built-in voice の上書き・削除を拒否する。同名 uploaded voice の upload は upstream default で置換する。 |
| `--consent-record-id` | `""` | vLLM-Omni `voices upload` で必須の non-empty consent record ID。multipart string field `consent` に値を変更せず渡す。upstream schema は string を要求するが format / length は定義せず、Hermit も空値以外を制約しない。 |
| `--voice-reference-text` | `""` | vLLM-Omni `voices upload` の音声 sample transcript。任意の文字列を multipart `ref_text` に変更せず渡し、空なら field を省略する。upstream は指定時に in-context voice cloning（higher quality）を有効にする。 |
| `--voice-description` | `""` | vLLM-Omni `voices upload` に付ける任意の free-form metadata。文字列は multipart `speaker_description` に変更せず渡し、空なら field を省略する。upstream は metadata として保存し、voices list の uploaded voice record で返す。 |
| `--ollama-usage-range` | `7d` | `usage show --backend ollama` の期間。`24h`、`7d`、`30d` を指定する。 |
| `--text-generation-webui-usage-start-date` | `""` | `usage show --backend text-generation-webui` の `start_date` query 値。指定時は実在する暦日を `YYYY-MM-DD` で指定する。 |
| `--text-generation-webui-usage-end-date` | `""` | `usage show --backend text-generation-webui` の `end_date` query 値。指定時は実在する暦日を `YYYY-MM-DD` で指定する。 |
| `--ollama-usage-scope` | `self` | `usage show --backend ollama` の対象。`self` または team admin 用 `team` を指定する。 |
| `--ollama-usage-group-by` | `""` | `usage show --backend ollama` の grouping。省略または明示的な空値では grouping query を省略する。`model` のみ指定でき、totals と各 bucket の model groups を要求する。bucket は totals のモデル順を維持し、非アクティブなモデルを省略できる。重複・未知モデルは拒否する。 |
| `--query` | `""` | Web search の検索語。 |
| `--ollama-web-max-results` | `5` | Ollama web search の検索結果数。hosted API と local server target の両方で1～10を指定する。 |
| `--ollama-web-url` | — | Ollama web fetch の取得先に渡す absolute HTTP または HTTPS URL。hosted API と local server target の両方で使う。 |
| `--ollama-web-target` | `hosted` | Ollama hosted web API または `local` experimental route を選ぶ。local route は server v0.18.0 以降、server sign-in、cloud enabled が必要で、`--api-key` は併用できない。 |
| `--ollama-blob-digest` | — | Ollama `blobs exists\|create` の必須 SHA-256 digest。`sha256:` と64桁の小文字16進数で指定する。省略時は空文字列の既定値を使うが、両 action の CLI validation が拒否する。 |
| `--ollama-account-encoded-key` | `""` | `account disconnect --backend ollama` で切断する encoded key。省略できない。 |
| `--text-generation-webui-admin-key` | — | Text Generation Web UI の `models list\|load\|unload` と `loras list\|load\|unload` の admin route 認証に使う key を指定する。これらの操作では未指定時に `--api-key` を使う。その他の operation では受理しない。 |
| `--http-method` | `GET` | 大文字の operation-specific allowlist 値のみ受理し、大小文字は正規化しない。`backend-api request\|stream` は GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS、vLLM server ping は GET/POST、Ollama health check は GET/HEAD。handshake/WebSocket は GET 固定で登録せず、MCP は POST 固定。 |
| `--http-path` | `/` | `backend-api request\|stream\|handshake\|websocket` と、documented endpoint alias を持つ typed operation のみで登録する。fixed route 操作と `mcp` では受け付けない。authority、fragment、traversal、空白を含められない。`backend-api request\|stream` は不正な percent encoding と 繰り返し decode した path の制御文字・backslash・dot segment も拒否する。ComfyUI の HTTP/WebSocket も同じ検査を使う。 |
| `--request-json` | — | `backend-api request\|stream\|mcp`、admin-state save/load、shared-story set と任意 status body、server-saves load/save、対応 typed request と vLLM server invocations/run/fault-tolerance-apply の operation-specific JSON body/input。vLLM-Omni server sleep は `{"stage_ids":[0],"level":1}` または level 2、wake-up は `{"stage_ids":[0]}`、run は object `stage_input` と任意の非負整数 `replica_id` を指定する。run は experimental endpoint 用で upstream flag と trusted caller が必要。vLLM-Omni `videos create\|create-sync\|segment\|depth\|bodies` は multipart の JSON fields として送信し、`videos stream` は session.config、`videos stream-output` は `prompt` を含む session.start の設定を指定する。bodies では frames/intrinsics JSON を inline 指定できる。KoboldCpp `images cached-result` は `genkey` のみを受け付ける。固定 body/status-only operation では受け付けない。Ollama の OpenAI-compatible `generate` target では限定された追加 generation fields を指定できる。 |
| `--request-json-file` | — | `--request-json` と同じ操作で JSON ファイルまたは `-` による標準入力を指定する。 |
| `--request-merge-patch` | — | JSON object に Merge Patch を適用する。 |
| `--request-set` | — | JSON Pointer と JSON 値を `/path=<JSON>` で指定する。繰り返し指定できる。 |
| `--request-inspect` | — | `validate`、`preview`、`schema`、`template`、`wire` で通信せず入力を確認する。wire は embeddings create、対応 backend の tokenize encode/decode、models 管理、backend-api request/stream に対応する。tokenize と models 管理では wire のみを受け付ける。 |
| `--llama-cpp-conversation-id` | `""` | llama.cpp native completion stream の再接続 ID。`stream:true` の開始時に `X-Conversation-Id` として送信する。`stream-session resume\|cancel` では `conv_id` query に使う。lookup は `--request-json` の `conversation_ids` を使う。control character と non-streaming completion との併用は拒否する。ID は session capability として秘匿する。信頼できない利用者が同じ server を共有する場合は server 側認証と利用者間の session 分離を構成する。client-side restriction は upstream semantics を変えるため設けない。 |
| `--llama-cpp-stream-offset` | `0` | `stream-session resume` の `from` query に送る `uint64_t` SSE byte offset。範囲外・保持済み buffer より古い位置の可否は server が判断する。 |
| `--llama-cpp-slot-id` | `-1` | llama.cpp `slot-cache save\|restore\|erase` の対象 slot ID。0以上を指定する。slot の存在と実際の上限は接続先 server が判断する。 |
| `--llama-cpp-slot-cache-file` | `""` | 既定は空。llama.cpp `slot-cache save\|restore` では非空必須の server-side filename string を JSON `filename` field へそのまま送る。ローカル file path として展開・読み書きせず、接続先 server が `--slot-save-path` を基準に解決する。この server setting は upstream で既定無効。`erase` の strict schema では受け付けない。 |
| `--llama-cpp-fail-on-no-slot` | `false` | `server slots --backend llama-cpp` で `GET /slots?fail_on_no_slot=1` を要求し、空き slot がない場合に upstream の HTTP 503 を返す。 |
| `--request-body-file` | — | Ollama blobs create と `backend-api request\|stream` は raw file bytes、llama.cpp speech create/transcribe は multipart bytes、KoboldCpp music generate は JSON plan file を受け取る。各 file は `--path-base` を基準に解決する。KoboldCpp music と backend-api では `--request-json` と併用できない。 |
| `--request-content-type` | — | llama.cpp speech create の `/tts` multipart mode と speech transcribe は multipart Content-Type と非空 boundary が必須。Vertex AI predict は省略時 `application/json`、明示値は `application/json` または `+json` media type。`backend-api request\|stream` は任意 Content-Type を受け取り、未指定なら POST/PUT/PATCH は HTTP adapter が `application/json` を付ける。MCP はこの option を受け付けず `application/json` 固定。 |
| `--websocket-send-binary-file` | — | `backend-api websocket` で raw binary frame として送る file。複数指定可能で、相対 path は `--path-base` 基準で解決し、全 text frames の後に指定順で送る。vLLM `speech duplex` は event protocol が送信内容を管理するためこの option を受け付けない。 |
| `--websocket-receive-count` | `1` | `backend-api websocket` で受信する message 数の上限。正の `int` が必要で、0以下は parse 時に拒否する。peer が上限より前に close した場合は早期終了する。 |
| `--http-headers` | `""` | `generate`（全6 text backend）、llama.cpp `completion create`、`infill complete`、`chat-control reasoning-end`、`stream-session resume\|lookup\|cancel`、KoboldCpp `generation stream\|check\|abort\|logprobs` と `grammar convert`、web search（KoboldCpp、Ollama）と web fetch（Ollama）、Text Generation Web UI の `usage show`、`moderations create`、`images generate`、`models info\|load\|unload`、`generation stop`、`logits get`、`chat-prompt create`、`loras list\|load\|unload`、`models list`（全6 text backend）と `models openai-list`（Text Generation Web UI、KoboldCpp、LM Studio、Ollama）、`models recommendations`（Ollama）、`cloud status`（Ollama）、`responses create`（KoboldCpp、LM Studio、llama.cpp、vLLM、Ollama）、native-chat create（LM Studio、Ollama）、native-generate create（Ollama）、`embeddings create`（Text Generation Web UI、KoboldCpp、LM Studio、llama.cpp、vLLM、Ollama）、typed speech `transcribe`（Text Generation Web UI、KoboldCpp、llama.cpp、vLLM、Ollama）と `translate`（vLLM、Ollama）、KoboldCpp `music prepare\|generate\|transcribe`、llama.cpp `vertex-ai predict`、`backend-api mcp`（KoboldCpp）と Ollama `blobs exists\|create`、vLLM task API `batch-chat\|rerank\|pooling\|classify\|score\|generative-score\|token-generation\|render\|derender\|cohere-embed\|decisions\|systemone`、llama.cpp `rerank`、LLM HTTP操作（KoboldCpp Anthropic `messages create`、`server properties`、画像操作・画像/LoRA catalog、vLLM と llama.cpp の LoRA 操作、vLLM-Omni `images generate\|segment\|edit`、`videos create\|create-sync\|list\|show\|content\|delete\|segment\|depth\|bodies\|stream\|stream-output`、`robot-policy session` を含む）、Ollama `responses compact` と cloud `usage show` / `balance show`、HTTP API の vLLM `server` action、`backend-api handshake\|websocket`、llama.cpp/vLLM realtime speech、すべての `stable-diffusion-api` HTTP/WebSocket operation と対応するGradio typed operations、ComfyUI の全 typed/generic HTTP・WebSocket operation と `generate --backend comfyui`、LM Studio/Ollama/KoboldCpp/llama.cpp の対応モデル詳細・管理操作の追加headerをJSON string mapで指定する。対象操作だけで利用可能。header 名の大文字小文字を区別せず、JSON 内の重複名や既存の認証指定との競合を拒否する。Cookie等の認証headerを渡せる。Host、Content-Length、Transfer-Encoding、Connection、Content-Type とWebSocket transport-owned handshake headersは指定できない。 |
| `--model` | — | モデルを選択する操作で model ID/name を指定する。6 text backend の `generate`、対応する Responses/Completions/Chat Completions/Messages/native-chat/native-generate/Decisions/System One、vLLM task/batch-chat/render と llama.cpp rerank、vLLM `tokenize encode\|decode`、speech create (llama.cpp JSON request/Ollama/vLLM)、vLLM の speech batch/stream/duplex、llama.cpp/vLLM の realtime-transcribe (llama.cpp は model query、vLLM は session.update)、Text Generation Web UI/vLLM/Ollama speech transcribe、vLLM/Ollama speech translate、vLLM audio generate と images generate/segment/edit、videos create/create-sync/segment/depth/bodies/stream/stream-output に登録する。model management は Text Generation Web UI/Ollama `openai-show`、LM Studio/KoboldCpp/Ollama `show`、llama.cpp `load\|unload\|delete` に限る。Embeddings は Text Generation Web UI を除く KoboldCpp/LM Studio/llama.cpp/vLLM/Ollama が対象。llama.cpp router の slot-cache/LoRA/metrics/properties も対象とし、`chat-control reasoning-end` では `model` query parameter に設定する。各 request create では明示値が JSON `model` field を上書きし、他の field は保持する。KoboldCpp reload-config の server-side filename は `--koboldcpp-config-filename` を使う。 |
| `--koboldcpp-config-filename` | — | `models reload-config --backend koboldcpp` で切り替える Admin-directory server-side model/config name、または KoboldCpp special target `initial_model` / `unload_model`。server が選択肢を管理する。 |
| `--completions-target` | — | `generate` で使う Completions API のパスを指定する。LM Studio 0.3.6+ は `/api/v0/completions` に override できる。 |
| `--token-count-target` | — | `generate` の token count に使う API path を指定する。 |
| `--chat-completions-target` | — | `generate` で使う Chat Completions API のパスを指定する。 |
| `--models-target` | — | `models list` で呼び出すモデル一覧 API のパスを指定する。llama.cpp router の `/models?reload=1` は model source を再読込して一覧を返す。vLLM の canonical `/v1/models`（query 付きも含む）は OpenAI-compatible `object: "list"`、`data` array、各 record の string `id` を検証する。custom route は成功応答 body をそのまま返す。 |
| `--embedding-target` | — | 6 backend の `embeddings create` で呼び出す API path を指定する。既定値は Text Generation Web UI/LM Studio/llama.cpp/vLLM が `/v1/embeddings`、Ollama/KoboldCpp が `/api/embed`。登録済み endpoint path では backend 固有の body と response contract を使う。未登録の custom path は target だけを置き換え、共通 `input`/`model`/`encoding_format` body を送り、HTTP 成功 response body を schema 検証せず出力する。API key の Bearer auth と追加 HTTP headers は適用されるが、custom endpoint の schema 互換性は保証しない。LM Studio REST v0 は `/api/v0/embeddings`、llama.cpp は `/embedding`・`/embeddings`、Ollama は deprecated `/api/embeddings`、KoboldCpp は `/api/extra/embeddings` を明示指定できる。 |
| `--embedding-input` | — | `embeddings create` の6対応 backend で1個以上のテキストを指定する。複数入力を受け付ける target では `input` string array として batch 化する。LM Studio REST v0、llama.cpp `/embedding`、Ollama `/api/embeddings`、KoboldCpp `/api/extra/embeddings` は単一入力だけを受け付け、2個以上は送信前に拒否する。省略時は単一入力として `--prompt` を使う。両 option が指定された場合は `--embedding-input` が優先される。Text 入力は `--embedding-token-ids` と併用できない。 |
| `--embedding-token-ids` | Text Generation Web UI、vLLM | `embeddings create` の Text Generation Web UI または vLLM `/v1/embeddings` で、非負 JSON integer の非空 token-ID array、または非空 array を要素とする非空 batch を指定する。値は `input` field にそのまま設定し、負数、浮動小数点、空配列、文字列混在、空 batch を送信前に拒否する。`--prompt` / `--embedding-input` と併用しない。vLLM では `--model` が必要。Text Generation Web UI は起動済み embedding model を使うため model option を登録しない。 |
| `--embedding-options` | — | `embeddings create` の6 backend で追加 request fields を JSON object で指定する（既定は空、object parse は request 作成時）。`model` は常に予約され、`input`/`content` override は専用の text/token input と併用できず、target 固有に制限される。Ollama `/api/embed` は string または text/image/audio item 配列、llama.cpp `/embedding` は native `content`、llama.cpp `/embeddings`・`/v1/embeddings` と Ollama/KoboldCpp `/v1/embeddings` は multimodal content-part array の override を受け付ける。KoboldCpp `/api/extra/embeddings`、Text Generation Web UI、LM Studio、Ollama legacy `/api/embeddings` は `input` override を受け付けない。 `input` と `content` のうち選択 route と異なる field は常に拒否する。Ollama legacy の `prompt` も予約 field として拒否する。vLLM `/v1/embeddings` は messages array の override を受け付け、各 message に string `role` と `content`（string または非空の typed content-part array）が必要。既定 `encoding_format:float` は追加 fields で変更できるが、LM Studio REST v0 は `input`、`model`、`encoding_format` を拒否する。 |
| `--tokenize-target` | — | `tokenize encode` の path override。省略時は KoboldCpp `/api/extra/tokencount`、llama.cpp/vLLM `/tokenize` を使い、指定値は request target へそのまま設定する。request body schema は backend ごとに異なる。Text Generation Web UI は固定 `/v1/internal/encode` route の専用 adapter を使うため受け付けない。 |
| `--detokenize-target` | — | `tokenize decode` の path override。省略時は KoboldCpp `/api/extra/detokenize`、llama.cpp/vLLM `/detokenize` を使い、指定値は request target へそのまま設定する。token ID body は KoboldCpp `{ids}`、llama.cpp/vLLM `{tokens}` で、vLLM では任意の `--model` も送る。Text Generation Web UI は固定 `/v1/internal/decode` route の専用 adapter を使うため CLI/strict INI の両方で受け付けない。 |
| `--tokenize-json` | `""` | KoboldCpp/llama.cpp/vLLM の tokenize request に backend-specific fields を追加する JSON object を指定する。base `prompt` (KoboldCpp/vLLM) または `content` (llama.cpp) は予約済みで上書き不可。llama.cpp は boolean の `add_special` / `parse_special` / `with_pieces`、vLLM completion は boolean `add_special_tokens` / `return_token_strs`、chat は `messages` array (非空、各要素に string `role`) と boolean `add_special_tokens` / `return_token_strs` を受け付ける。vLLM の `model` は `--model` が設定するため予約済み。chat 形式では JSON `prompt` および CLI `--prompt` を併用しない。他の vLLM fields は server/model の対応に依存する。Text Generation Web UI の fixed-schema encode adapter は追加 fields を消費しないため、CLI と strict INI の両方でこの option を受け付けない。 |
| `--token-ids` | — | `tokenize decode` に渡す CLI `int` 型で表現可能な0以上の整数 token ID を1件以上指定する。全 backend の公開入力値域を共通化し、負値は parse 時に拒否する。adapter は KoboldCpp の `{ids}`、他3 backend の `{tokens}` へ変換し、vLLM では任意の `--model` を加える。 |
| `--koboldcpp-json-to-grammar` | — | KoboldCpp `grammar convert` に渡す `schema` object を含む JSON request body を指定する。応答は string の `grammar`、または `success:true` と string の `result` を必要とし、受信 JSON をそのまま出力する。 |
| `--ollama-running-models-target` | `/api/ps` | `models running --backend ollama` 専用の GET path override。上書き後も Ollama running-model response schema を検証する。 |
| `--ollama-model-info-target` | — | `models show --backend ollama` の POST target を上書きする。既定 `/api/show`。custom target も Ollama model-info response schema 検証を受けるため、同等の応答を返す proxy route に使う。request body、API-key、追加 HTTP headers の契約は変更しない。 |
| `--ollama-model-info-json` | `""` | 空なら追加 field なし。指定値は JSON object に限り、必須 `model` field を含む request body に shallow merge する。`model` key は予約済みで上書き不可。他の field は backend へ転送する。Ollama response は既知 metadata field の型を検証する。`{"verbose":true}` は詳細情報、`{"all_manifests":true}` は対応する Ollama server の全 manifest 情報を要求する。 |
| `--ollama-model-action-target` | pull: `/api/pull`; push: `/api/push` | `models pull` / `models push --backend ollama` 専用の POST path override。空値なら action ごとの既定 path を使い、指定値は正規化せず request target に設定する。body は共通 `--model-action-json`、API key/追加 headers、action 別 success・NDJSON progress response validation は維持する。create/copy/delete では受け付けない。 |
| `--model-action-json` | — | Ollama `models create\|copy\|delete\|pull\|push`、LM Studio `models load\|unload\|download\|download-status`、Text Generation Web UI `models load` / `loras load`、vLLM `loras load\|unload\|sagemaker-load\|sagemaker-unload`、llama.cpp router `models download` の必須 JSON body と `models delete` の任意 JSON body、および任意の KoboldCpp `models reload-config` JSON body を指定する。KoboldCpp `reload-config` は `baseconfig` string だけを受け付ける。llama.cpp `models delete` では任意の `sidecar` string だけを指定する。LM Studio `download-status` は `job_id` のみを指定する。 |
| `--vllm-server-pause-mode` | `abort` | `server pause --backend vllm` 専用。`abort` は実行中 request を中断、`wait` は実行中 request の完了を待機、`keep` は request を queue に保持して resume 後に再開する。`POST /pause?mode=...` の query に設定する。vLLM server で開発用 endpoint が有効 (`VLLM_SERVER_DEV_MODE=1`) である必要がある。mode の意味は [vLLM pause API](https://docs.vllm.ai/en/latest/api/vllm/entrypoints/rl/online/api_router/) を参照。 |
| `--vllm-server-pause-clear-cache` | `true` | `server pause --backend vllm` の deprecated な `clear_cache` query を指定する。`keep` mode では true の場合に実行中 request を preempt して resume 後に再計算し、false の場合は保持する。 |
| `--vllm-server-info-format` | `json` | `server info --backend vllm` の `config_format` query を `json` または `text` に指定する。`text` は `vllm_config` を文字列として返す。 |
| `--vllm-server-checkpoint-mode` | `wait` | `server checkpoint-prepare --backend vllm` のみ。`abort` は進行中の request を中断し、`wait` は完了まで処理して drain、`keep` は処理を凍結し restore 後に再開する。値は `abort`/`wait`/`keep` に制限し、`POST /checkpoint/prepare?mode=...` に送る。利用には vLLM server の sleep mode が必要。 |
| `--vllm-server-elastic-ep-options` | — | `server scale-elastic-ep --backend vllm` 専用で必須。JSON object の `new_data_parallel_size` は正整数の DP target、任意 `drain_timeout` は正整数の秒数。省略時、現行 upstream Python route は120 sを使う。Hermit は target 上限や追加 key を検証せず、server が runtime config と target capacity を確認する。詳細な前提は vLLM [Elastic Expert Parallel Deployment](https://docs.vllm.ai/en/stable/serving/expert_parallel_deployment/) を参照。 |
| `--vllm-server-sleep-level` | `1` | `server sleep --backend vllm` 専用の整数（0–2）。`POST /sleep?level=...` に設定する。level 0 は scheduling を停止するが GPU memory を解放しない。level 1 は weights を CPU に退避して KV cache を破棄する。level 2 は model parameters と KV cache を破棄し、残りの GPU state を CPU に退避する。server 側で `VLLM_SERVER_DEV_MODE=1` が必要。詳細は [vLLM Sleep Mode](https://docs.vllm.ai/en/latest/features/sleep_mode/) を参照。 |
| `--vllm-server-sleep-mode` | `abort` | `server sleep --backend vllm` 専用。`abort` は in-flight request を中断し、`wait` は完了を待ち、`keep` は queue に保持して wake-up 後に処理する。`POST /sleep?mode=...` に設定する。server 側で `VLLM_SERVER_DEV_MODE=1` が必要。mode の意味は [vLLM sleep API](https://docs.vllm.ai/en/latest/api/vllm/entrypoints/llm/) を参照。 |
| `--vllm-server-sleep-reset-connector` | `true` | `server sleep` と `server release-kv-cache` 専用。`reset_connector` query に反映し、true では KV connector cache（CPU offload または外部 store 上の block cache など）も破棄する。false は保持した cache を再利用するが、weight が変わる可能性がある場合は古い weight で計算した block の再利用を避けるため true のままにする。sleep level 0 では無視される。`release-kv-cache` は `sleep(level=0)` 完了後、executor memory が resident の場合に使う。その他 action では CLI/INI に登録しない。詳細は [vLLM Sleep Mode](https://docs.vllm.ai/en/latest/features/sleep_mode/) を参照。 |
| `--vllm-server-wake-up-tags` | 無指定 | vLLM wake-up で再確保する `weights`、`kv_cache`、`scheduling` tag を複数指定し、反復 query parameter として送る。省略時はすべての memory allocation を復帰する。部分 wake は scheduling を自動再開せず、推論前に必要な全 tag を復帰させる。level 0 pause の再開には `scheduling` を指定する。server は `VLLM_SERVER_DEV_MODE=1` と `--enable-sleep-mode` が必要。 |
| `--vllm-server-abort-request-ids` | `—` | vLLM `server abort-requests` または `abort-token-requests` 用の複数 request ID。開発用 abort は省略時に全件を対象とする。token-generation abort は server が返す `generate-tokens-` prefix 付き request ID が1件以上必須で、標準 `/inference` route は API-key を適用する。 |
| `--vllm-server-reset-running-requests` | `false` | `server reset-prefix-cache --backend vllm` 専用。`reset_running_requests` query に設定する。true の場合は実行中 request を preempt して待機 queue に戻し、KV prefix cache を reset する。false の場合は KV cache を使用中の request がないときだけ reset し、稼働中 request がある場合は reset できないことがある。既定 false は稼働中 request を中断しない。詳細は [vLLM reset_prefix_cache API](https://docs.vllm.ai/en/latest/api/vllm/v1/core/sched/scheduler/) を参照。 |
| `--vllm-server-reset-external-cache` | `false` | `server reset-prefix-cache --backend vllm` 専用。`reset_external` query に設定する。true なら local KV prefix cache と共に external connector が管理する prefix cache も reset する。false は external cache を変更せず、local cache だけを対象にする。`--vllm-server-reset-running-requests` とは独立して指定できる。connector 実装によっては in-flight KV block が残ると reset が失敗し、API の `success` が false になる。詳細は [vLLM reset_prefix_cache endpoint](https://docs.vllm.ai/en/v0.34.0/api/vllm/entrypoints/serve/dev/cache/api_router/) を参照。 |
| `--vllm-server-profile-options` | — | vLLM `server start-profile` 専用。空の既定値は body を省略し、server 側 profiler configuration を使う。明示値は JSON object でなければならず、object 全体を `POST /start_profile` body として転送する。現行 upstream の session fields は `profile_prefix`、`delay_iterations`、`max_iterations`、`profiler_kwargs`。`profile_prefix`/iteration bounds の妥当性や profiler 固有 kwargs は server が検証し、trace は server 側へ出力する。endpoint は profiling が server 起動時に有効な場合だけ利用できる。 |
| `--vllm-server-weight-transfer-options` | — | weight-transfer action 専用の JSON object request body。init は `init_info` object、update は `update_info` object、finish は任意の `weight_version` non-empty string、set-version は必須の `new_version` non-empty string。backend 固有 schema の検証・tensor transfer は vLLM 側が担当し、HTTP control endpoint は `VLLM_SERVER_DEV_MODE=1` で有効になる |
| `--vllm-omni-duplex-response-count` | `speech duplex --backend vllm` | 1回の CLI 実行内で数える terminal `response.done` event 数。既定 `1`、範囲は1..`INT_MAX`。event の `response.status` にかかわらず数え、指定数の event を ACK した後に Hermit が `session.close` を送る。request field ではなく client-side の終了条件。CLI/INI は当該 command/backend scope のみで受理する。 |
| `--vllm-omni-duplex-session-id` | `speech duplex --backend vllm` | `session.created` / `session.resumed` が返した server-assigned session ID。resume は session ID、resume token、受信 cursor の3 option をすべて指定する。 |
| `--vllm-omni-duplex-resume-token` | `speech duplex --backend vllm` | `session.created` または最新 `session.resumed` event の `resume_token`。再接続 capability を持つ secret として扱い、保護する。resume 成功時に server が token を rotation し、その event に新 token を出力する。 |
| `--vllm-omni-duplex-last-server-event-seq` | `speech duplex --backend vllm` | 切断前に最後まで受信した `server_event_seq` を示す0以上の符号なし整数（既定値なし）。resume handshake の replay cursor として送り、上流はこれより大きい sequence の event を再送する。session ID と最新 resume token とともに指定する。CLI/INI の両方で使える。 |
| `--websocket-send` | `backend-api websocket`、`speech duplex --backend vllm` | JSON object event を複数回指定し、入力順に text frame として送る。JSON 内の escape は変更せず保持する。Generic WebSocket は object であることだけを検証する。vLLM-Omni duplex は `session.created` 後に送信し、`response.cancel` は `response.created` を待つ。session lifecycle は Hermit が管理する。 |
| `--vllm-server-world-size-include-data-parallelism` | `true` | vLLM `server world-size` 専用の `include_dp` query。true は TP × PP × DP、false は TP × PP の world size を返す。Development endpoint は `VLLM_SERVER_DEV_MODE=1` が必要で API-key 保護外。 |
| `--min-completion-tokens` | — | completions mode 専用。継続生成を終了する最小追加トークン数を指定する。0以上。 |
| `--max-completion-iterations` | — | completions mode 専用。Completions の最大継続 request 数を指定する。0以上。 |
| `--strip-section-start` | — | 6 text backend の `generate` で、削除する区間の開始 marker を指定する。 |
| `--strip-section-end` | — | 6 text backend の `generate` で、削除する区間の終了 marker を指定する。 |
| `--generation-mode` | — | Completions または Chat Completions を選択する。 |

#### Text Generation Web UI (`text-generation-webui`)

`embeddings create` の `/v1/embeddings` は空の入力を送信前に拒否します。成功応答は入力ごとの index、同一次元の数値ベクトルまたは指定した base64 float32、model と usage を検査し、元の JSON を出力します。埋め込みモデルは TextGen server の設定を使用します。

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--text-generation-webui-echo` | `generate --backend text-generation-webui --generation-mode completions` | 既定 false は completion request から省略し、明示した true/false だけ `echo` に送る。true で上流が対応する場合は応答に prompt を含める。chat-completions mode では拒否する。token-count request の `echo: true` は独立した内部設定。 |
| `--dynamic-temperature-exponent` | `generate`: `1.0` | Dynamic temperature の曲線指数を有限値で指定する。Text Generation Web UI と KoboldCpp で共通し、両 API の `dynatemp_exponent` に対応する。 |
| `--text-generation-webui-logprobs` | `generate --backend text-generation-webui --generation-mode completions` | 既定 `0` は request から省略し、明示値だけ上流 completion schema の integer field に送る。小数は受け付けない。上流 server の値域・実際の log probability availability は runtime/version/model に依存する。chat-completions mode では拒否する。 |
| `--text-generation-webui-response-count` | `generate --backend text-generation-webui --generation-mode completions` | 既定1は request の `n` から省略し、明示値だけ送る。chat-completions mode と `n > 1` を拒否する。stream と `n=1` は併用可能。 |
| `--text-generation-webui-stream` | `generate --backend text-generation-webui --generation-mode completions` | 既定 false。true は request に `stream: true` を設定して SSE executor を使い、`choices[0].text` の断片を連結する。`text/event-stream` content type と `[DONE]` terminator を検証してから最終文字列を返すため、CLI は chunk ごとには出力しない。chat-completions mode と `n > 1` は拒否する。stream と既定 `n=1` は併用できる。 |
| `--text-generation-webui-suffix` | `generate --backend text-generation-webui --generation-mode completions` | 既定の空文字は request から省略し、明示値だけ `suffix` field に送る。参照した upstream revision `c93f8871239550de2ccfe1e95d469aa82616f07e` では生成後に各 completion 文字列へ連結される。Hermit の共通 `--generation-suffix` は最終出力へ追加する別機能。chat-completions mode では拒否する。 |
| `--text-generation-webui-dynamic-temperature-low` | `0.75` | completions/chat 共通の `dynatemp_low` float 値。未指定時は field を省略して server preset を使い、明示値だけ送信する。Dynamic temperature を有効にするには `--text-generation-webui-dynamic-temperature` も指定する。Text Generation Web UI の guide に従い、Mirostat mode が0以外のとき dynamic temperature との併用を CLI/INI parser が拒否する。CLI は finite/range/high 値との順序を検証せず、上流 schema も float 型以外の制約を宣言しない。 |
| `--text-generation-webui-dynamic-temperature-high` | `1.25` | completions/chat 共通の `dynatemp_high` float 値。未指定時は field を省略して server preset を使い、明示値だけ送信する。Dynamic temperature を有効にするには `--text-generation-webui-dynamic-temperature` も指定する。CLI は finite/range/low 値との順序を検証せず、上流 schema も float 型以外の制約を宣言しない。 |
| `--text-generation-webui-smoothing-curve` | `1.0` | completions/chat 共通の `smoothing_curve` float 値。未指定時は field を省略して server preset を使い、明示値だけ送信する。上流では Quadratic Sampling の dropoff curve を調整し、`--smoothing-factor` が設定された場合だけ作用する。CLI は finite/range を検証せず、upstream schema も float 型以外の制約を宣言しない。 |
| `--text-generation-webui-epsilon-cutoff` | `0` | completions/chat 共通の `epsilon_cutoff` float 値。値は `1e-4` 単位（上流ガイドの目安は3）で 未指定時は field を省略して server preset を使い、明示値だけ送る。上流ガイドは利用時に `top_p`、`top_k`、`eta_cutoff` を0にするよう案内する。CLI は値域を検証せず、backend/model による利用可否は実行環境に依存する。 |
| `--text-generation-webui-eta-cutoff` | `0` | completions/chat 共通の `eta_cutoff` float 値。値は `1e-4` 単位（上流ガイドの目安は3）で 未指定時は field を省略して server preset を使い、明示値だけ送る。上流ガイドは利用時に `top_p`、`top_k`、`epsilon_cutoff` を0にするよう案内する。CLI は値域を検証せず、backend/model による利用可否は実行環境に依存する。 |
| `--text-generation-webui-encoder-repetition-penalty` | `1.0` | completions/chat 共通の `encoder_repetition_penalty` float 値。未指定時は field を省略して server preset を使い、明示値だけ送信する。Hugging Face の encoder repetition processor では1.0が中立で、1超は prompt の token を選びやすくする。処理の適用可否は Text Generation Web UI の loader/model に依存し、CLI は値域を検証しない。 |
| `--text-generation-webui-no-repeat-ngram-size` | `0` | completions/chat 共通の integer `no_repeat_ngram_size`。0は反復禁止を無効化し、正数NはN token の n-gram 再出現を禁止する。未指定時は field を省略して server preset を使い、明示値だけ送信する。CLI は負値を拒否しないが、その値の upstream 動作は保証しない。 |
| `--text-generation-webui-penalty-alpha` | `0.9` | completions/chat 共通の `penalty_alpha` float 値。未指定時は field を省略し、明示値だけ送信する。上流ガイドでは Contrastive Search を使うには alphaを正数にし、samplingを無効化して低い `top_k`（例4）を設定する。Hermit の既定は `--text-generation-webui-sampling-enabled=true` なので alpha optionだけでは Contrastive Search は有効にならない。CLI は値域を検証せず、loader/model の対応は server に依存する。 |
| `--guidance-scale` | Text Generation Web UIは`1.0`、Stable Diffusion WebUIは`7.0`。 | finite な double を受け付け、値域 clamp はしない。Text Generation Web UI では native request の `guidance_scale`、Stable Diffusion WebUI では txt2img/img2img の `cfg_scale` に設定する。TextGen の negative prompt はscaleが1以外の場合のみ使われ、CFGの実効性はloader/modelに依存する。一部loaderはserver側の `--cfg-cache` を必要とする。Stable Diffusion WebUI の UI slider は1〜30だが、Hermitはその範囲を強制しない。img2img の `image_cfg_scale` は別 option `--stable-diffusion-webui-image-guidance-scale` で指定する。 |
| `--text-generation-webui-prompt-lookup-token-count` | `0` | completions/chat 共通の integer `prompt_lookup_num_tokens`。0は Prompt Lookup Decoding を無効化し、正数は speculative decoding が prompt 内で照合する token 数を指定する。native request に常時送る。Text Generation Web UI のガイドでは Transformers loader 対応の機能とされ、他 loader の利用可否は未保証。 |
| `--text-generation-webui-max-tokens-per-second` | `0` | integer `max_tokens_second`。上流実装は streaming output の間隔だけを制限するため、Hermit は completions streaming 時だけ明示指定を受理し、それ以外は CLI・INI とも拒否する。 |
| `--text-generation-webui-sampling-enabled` | `true` | completions/chat 共通の bool `do_sample`。未指定時は field を省略して server preset を使い、明示 true/false だけ送信する。false は通常 greedy decoding になり、Contrastive Search を使う場合は正の `--text-generation-webui-penalty-alpha` と低い `--top-k` を併用する。flag 単体は true、明示 `true`/`false` も受理する。 |
| `--text-generation-webui-dynamic-temperature` | `false` | completions/chat 共通の bool `dynamic_temperature`。未指定時は field を省略し、明示 true/false だけ送信する。true は entropy-based scaling で temperature を `dynatemp_low`〜`dynatemp_high` に変化させ、曲線を `dynatemp_exponent` で調整する。TextGen の guide に従い、`--mirostat-mode` が0以外なら CLI/INI parser は併用を拒否する。 |
| `--text-generation-webui-temperature-last` | `false` | completions/chat 共通の bool `temperature_last`。未指定時は field を省略し、明示 true/false だけ送信する。true は temperature、dynamic-temperature、quadratic-sampling sampler を priority stack の末尾へ移す。この動作は `--text-generation-webui-sampler-priority` より優先し、sampling disabled 時は効果がない。 |
| `--text-generation-webui-auto-max-new-tokens` | `false` | completions/chat 共通の bool `auto_max_new_tokens`。未指定時は field を省略し、明示 true/false だけ送信する。true は生成上限を利用可能な context 長まで拡張する。上限は server の `truncation_length` と model/server 設定に依存し、指定した `--max-tokens` を超えることがある。 |
| `--text-generation-webui-add-bos-token` | `true` | completions/chat 共通の bool `add_bos_token`。未指定時は field を省略して server default を使う。明示値を送り、flag 単体は true とする。通常の tokenizer 経路では true の場合 prompt 冒頭に BOS token がなければ追加し、二重 BOS を除く。false は明示的な追加を止めるが、tokenizer 自身が `add_special_tokens` で加える BOS は残り得る。llama.cpp は専用 tokenizer 引数で処理するが、ExllamaV3/TensorRTLLM 経路では上流がこの値を参照しない。 |
| `--text-generation-webui-skip-special-tokens` | `true` | completions/chat 共通の bool `skip_special_tokens`。未指定時は field を省略して server default を使い、生成 token の text decode 時に BOS/EOS/UNK/PAD など tokenizer が special token と定義した token を表示するか制御する。true は省略、false は表示を許可する。prompt tokenization と生成時の token 選択は変更しない。flag 単体は true、明示 true/false を指定できる。実際の token 表現は loader/tokenizer に依存する。 |
| `--text-generation-webui-static-cache` | `false` | completions/chat 共通の bool `static_cache`。未指定時は field を省略し、明示 true/false だけ送信する。true は TextGen の Transformers loader に `cache_implementation="static"` を渡し、固定長 KV cache を要求する。対応 model では decode compilation による高速化が期待できる一方、非対応 model があり、固定長 cache は memory と attention 計算の負担を増やす。Transformers 以外の loader では設定を使わない。 |
| `--text-generation-webui-truncation-length` | `0` (上流 API default) | completions/chat 共通の integer `truncation_length`。既定0は request から省略して server/model の context 設定を使う。正数を明示した場合だけ native request に送り、prompt と生成を合わせた context 上限として使われる。TextGen は通常 prompt を `truncation_length - max_new_tokens` token までに切り詰め、`auto_max_new_tokens` が有効なら残り枠を生成上限へ回す。正数を明示する場合、auto-max 無効時は `--max-tokens` より大きくし、auto-max 時は2以上にして prompt に正の token budget を残す。model の context 長は自動検出しない。 |
| `--text-generation-webui-sampler-priority` | TextGen `default_preset_values` sampler order | completions/chat 共通の ordered string array。先頭の sampler から順に適用される。TextGen upstream default と一致するため既定順序を送信する。個別 loader が扱える sampler は異なり、llama.cpp では upstream の whitelist mapping が適用される。`temperature_last` は本順序より優先する。 |
| `--text-generation-webui-custom-token-bans` | `""` | completions/chat 共通の string `custom_token_bans`。未指定時は field を省略し、明示した非空値を comma-separated の model tokenizer token ID を TextGen に送り、生成候補から抑制する。TextGen の標準 generation handler は `suppress_tokens` に追加し、llama.cpp は `logit_bias` として適用する。Hermit は ID を検証せず、loader/backend で解釈される。 |
| `--text-generation-webui-negative-prompt` | `""` | `generate --backend text-generation-webui --generation-mode chat-completions` 専用の string `negative_prompt`。既定の空文字は API default と同じ値で送信し、TextGen の Transformers generation が `negative_prompt_ids` として token 化し、上流は `guidance_scale != 1` の場合だけ使う。既定 `guidance_scale=1` では prompt 単独で効果がない。macro 展開せず文字列を送る。TextGen llama.cpp route では処理されない。completions mode は拒否する。 |
| `--text-generation-webui-grammar-string` | `""` | completions/chat 共通の string `grammar_string`。空でなければ GBNF grammar text を native request に送り、生成 token を制約する。Transformers generation は upstream grammar parser/logits processor、llama.cpp route は server の `grammar` field を使う。他 loader は実装依存。Hermit は grammar を parse/validate せず、macro 展開もしない。 |

#### KoboldCpp (`koboldcpp`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--koboldcpp-max-context-length` | なし | 明示値は1以上とし、request と local prompt budget に使う。省略時は generation 前に `GET /api/v1/config/max_context_length` を呼び、`{"value": integer}` の値を両方に使う。取得失敗、HTTP error、schema 不正、8未満、int 範囲外では fallback せず generation を中止する。 |
| `--koboldcpp-sampler-order` | — | `generate --backend koboldcpp` の native completions/chat で sampler 適用順を指定する。省略時は request field を省略して KoboldCpp の既定順に委ねる。明示時は6要素以上の0から N-1 までの整数の順列を送る。 |
| `--koboldcpp-dynamic-temperature-range` | `0.0` | native completions/chat の `dynatemp_range`。0で Dynamic temperature を無効化し、非0では model certainty に応じて基準 temperature の周囲を変化させる。有限値 -5..5。実際の適用は upstream/model の対応に従う。 |
| `--koboldcpp-genkey` | `""` | KoboldCpp native completions/chat request の generation 識別 key。既定の空文字では field を省略する。値は呼び出し側が指定し、Hermit は生成・一意性検査をしない。shared server で特定 generation の progress check/abort を行うときは一意値を設定し、その値を後続 `generation check` / `generation abort --request-json` に含める。 |
| `--koboldcpp-grammar` | `""` | native completions/chat request の `grammar` string。既定の空文字も request に含める。非空値は変更せず送り、Hermit は GBNF syntax validation と macro expansion をしない。現行 KoboldCpp は文字列の JSON parse と JSON Schema→GBNF 変換を試み、変換できない場合は GBNF text として使う。別途 `POST /api/extra/json_to_grammar` で JSON Schema を変換できる。 |
| `--koboldcpp-grammar-retain-state` | `false` | native completions/chat の `grammar_retain_state`。true は前回 generation の grammar state を維持するよう指示する。current KoboldCpp は true の request を continuous batching 対象外にする。 |
| `--koboldcpp-memory` | `""` | native `generate --generation-mode completions` の `/api/v1/generate` request に literal memory string を渡す。KoboldCpp が prompt の先頭へ挿入し、context を超える場合は元 prompt の先頭を削って memory を保持する。Hermit の事前 prompt truncation は memory token 数を考慮せず、macro 展開もしない。chat-completions mode では CLI/INI とも受け付けない。 |
| `--koboldcpp-images` | — | `generate --generation-mode chat-completions` 専用。base64 文字列の JSON 配列を指定し、KoboldCpp chat-Completions の最後の user message に画像を追加する。OpenAI 互換では対応画像の signature を判別して data URL にし、Ollama 互換では message の `images` 配列へ raw base64 を追加する。画像がない user message の場合は新しい user message を作る。completions mode では受け付けない。KoboldCpp は1 request 最大64画像を使い、超過分では最後の64枚を採用する。Hermit は枚数を検証しない。vision-capable model と一致する mmproj が必要で、Hermit は server の vision modality を事前確認しない。 |
| `--koboldcpp-trim-stop` | `true` | native completions/chat request の `trim_stop` に boolean 値を送る。true は検出した stop sequence を応答から除き、その後の文字列を切り詰める。false は stop sequence とその後の追加文字が応答に含まれる場合がある。stop sequence 自体による生成停止と、応答からの除去を区別する。 |
| `--koboldcpp-render-special` | `false` | native completions/chat request の `render_special` に boolean 値を送る。true は GGUF model の special token を返却テキストに表示する。token の生成可否を制御する `--koboldcpp-bypass-eos` とは別の出力設定。 |
| `--koboldcpp-bypass-eos` | `false` | native completions/chat request の `bypass_eos` に boolean 値を送る。true は EOS token を出力可能にするが、その token で生成を停止しない。stop sequence や最大生成長など他の終了条件は別に適用されるため、EOS 後も出力が続く場合がある。 |
| `--koboldcpp-banned-tokens` | `[]` | 1個以上の文字列を指定し、native completions/chat request の `banned_tokens` array に送る。各要素は出力を禁止する word/phrase で、KoboldCpp は vocabulary を調整するか、出力後に phrase を検出した場合に backtracking/regeneration を使う。Hermit は要素の tokenizer 化や ban 可能性を事前検証せず、CLI escape を unescape して渡す。結果は model/tokenizer と KoboldCpp の実装に依存する。 |
| `--koboldcpp-dry-penalty-last-n` | `0` | native completions/chat request の `dry_penalty_last_n` に0以上の整数を送る。DRY が repetition を調べる直近 token 数を示し、0はscan/penaltyを無効化する。default 0は upstream の暗黙 default ではなく、Hermit が明示的に送る値。DRY multiplier 等が非0でも window 0 なら penalty は働かない。正数の最大値は Hermit で制限しない。 |
| `--koboldcpp-logprobs` | `false` | native completions/chat request の `logprobs` に boolean 値を送る。true は生成 token の log probability を要求し、現行 KoboldCpp schema は token ごとに最大10候補を案内する。`generate` の stdout と output file は本文だけを保持し、確率情報は `generation logprobs --backend koboldcpp` の別操作で JSON として取得する。multiuser mode で対象 generation を選ぶ場合は、その generation の `genkey` を `--request-json` に指定する。 |
| `--koboldcpp-replace-instruct-placeholders` | `false` | native `generate --generation-mode completions` の `/api/v1/generate` request に boolean 値を送る。true は prompt 中の `{{[INPUT]}}` / `{{[OUTPUT]}}` を KoboldCpp server が選択した instruct template の tags に置換するよう指示する。Hermit はこの upstream placeholder を展開しない。chat-completions mode では CLI/INI とも受け付けない。 |

#### Text Generation Web UI / LM Studio / llama.cpp / vLLM / Ollama

##### Ollama native generate オプションの対応

| オプション | 適用範囲 | API への反映と制約 |
| --- | --- | --- |
| `--ollama-num-ctx` | `generate --backend ollama` の native route | `options.num_ctx` に1以上の整数を設定し、生成と token-count preflight の両方へ送る。省略時は field を省略し、Ollama/server/model の既定値に委ねる。OpenAI-compatible route では受け付けない。 |
| `--ollama-num-batch` | `generate --backend ollama` の native route | `options.num_batch` に正の整数を設定し、生成と token-count request へ送る。省略時は field を省略し、Ollama が model と利用可能な hardware/memory に基づいて決定する。 |
| `--ollama-num-gpu` | `generate --backend ollama` の native route | `options.num_gpu` に -1 以上の整数を設定する。-1 は GPU layer の選択を Ollama に委ね、0 は CPU のみ、正数は指定数の layer を GPU に offload する。省略時は field を省略する。 |
| `--ollama-main-gpu` | `generate --backend ollama` の native route | `options.main_gpu` に0以上の整数を設定する。省略時は field を省略する。指定時、現在の Ollama llama-server runner は `--split-mode none --main-gpu N` を使う。生成と token-count request へ送る。 |
| `--ollama-use-mmap` | `generate --backend ollama` の native route | 任意の `options.use_mmap` boolean を指定する。省略時は field を省略し、値なしで指定した場合は true、明示的な false も受け付ける。false は現在の Ollama llama-server runner で memory mapping を無効にする（`--load-mode none`）。 |
| `--ollama-num-thread` | `generate --backend ollama` の native route | `options.num_thread` に0以上の整数を設定し、生成と token-count request へ送る。省略時は field を省略する。明示値0は送信するが、現在の runner は `-t` を渡さず thread 数を自動検出する。正数は `-t N` として渡す。 |
| `--ollama-num-keep` | `generate --backend ollama` の native route | `options.num_keep` に -1 以上の整数を設定する。context shift/truncation 時、-1 は prompt 全体、0 は prefix token なし、正数は先頭から指定数の token を保持する。省略時は field を省略する。生成 request のみで使用し、token-count preflight から除外する。 |
| `--ollama-draft-num-predict` | `generate --backend ollama` の native route | `options.draft_num_predict` に0以上の整数を設定する。0は speculative drafting を無効にし、正数は draft model または speculative decoding mode がある場合の draft token 上限を指定する。この option は draft model を提供しない。生成 request のみで使用し、token-count preflight から除外する。 |
| `--ollama-repeat-last-n` | `generate --backend ollama` の native route | `options.repeat_last_n` に -1 以上の整数を設定する。-1 は context window、0 は repetition lookback 無効、正数は token window を指定する。省略時は field を省略し、Ollama/model の既定値（現行 Modelfile docs は64）を使う。token-count preflight から除外する。 |
| `--ollama-repeat-penalty` | `generate --backend ollama` の native route | `options.repeat_penalty` に正の有限値を設定する。省略時は field を省略し、Ollama/model 設定に委ねる。Modelfile docs の既定値は1.0で、1.0は中立、1.0より大きい値は反復抑制を強め、0〜1.0の値は弱める。token-count preflight から除外する。 |
Text Generation Web UI (`text-generation-webui`) は既定 port 5000 の OpenAI-compatible API を使います。生成時は stop field を未指定なら省略して server 側の停止文字列設定を使い、`--stop-sequence` の明示値は request の `stop` に送ります。

token count は `/v1/completions` に `max_tokens: 0` と `echo: true` を付けて問い合わせ、`usage.prompt_tokens` を読みます。Text Generation Web UI の `embeddings create` は `/v1/embeddings` に入力と `encoding_format` を送り、文字列入力には `--prompt` / `--embedding-input`、token ID 入力には `--embedding-token-ids` の JSON 配列または配列 batch を使います。

vLLM の `/v1/embeddings` も同じ option で token ID を受け付けます。これら入力方法は併用できません。

Text Generation Web UI のモデルはサーバー起動時の `OPENEDAI_EMBEDDING_MODEL` / `OPENEDAI_EMBEDDING_DEVICE` で選択するため `--model` は不要ですが、vLLM は `--model` を指定します。Text Generation Web UI の embedding handler は `numpy` / `transformers` を必要とし、実行時に `sentence-transformers` package と選択 model weights を読み込みます。

model loading は遅延されるため、route が登録されていても依存 package / model / device が利用可能とは限りません。

LM Studio (`lm-studio`)、llama.cpp server (`llama-cpp`)、vLLM (`vllm`) は OpenAI 互換 Completions / Chat Completions / Embeddings API を利用できます。既定 port はそれぞれ 1234 / 9931 / 8000 です。

`--model` にサーバーが返す model ID を指定してください。LM Studio 0.3.6+ の legacy REST v0 Completions、Chat Completions、Embeddings は、それぞれ `--completions-target /api/v0/completions`、`--chat-completions-target /api/v0/chat/completions`、`--embedding-target /api/v0/embeddings` で選択できます。

REST v0 embeddings は単一のテキスト入力を送り、OpenAI 専用の `encoding_format` は送信しません。Text Generation Web UI の生成時は `--stop-sequence` の明示値だけを `stop` field に送り、省略時は field を送らず server の停止文字列設定を使います。

token count は `/v1/completions` に `max_tokens: 0` と `echo: true` を付けて問い合わせ、`usage.prompt_tokens` を読みます。OpenAI-compatible `embeddings create` は `/v1/embeddings` に `--embedding-input` のテキスト配列（省略時は `--prompt`）を送り、返された JSON を標準出力へ出します。

llama.cpp の `/v1/embeddings` は入力ごとの record、index、model、非負の usage と vector 形式を検証します。 OpenAI-compatible route の Base64 vector は float32 の byte 長と record 間の次元を照合し、対応 route では指定された正の dimensions も照合します。

llama.cpp では `--embedding-target` で native `/embedding`（`content` / `embd_normalize`。`content` は native `prompt_string` / `multimodal_data` object も可）、全 token pooling の `/embeddings`、multimodal object input を受け付ける `/v1/embeddings` を選択できます。

`--embedding-options` は encoding format や server 固有 field を JSON object で指定します。対象サーバーで embedding 対応モデルを読み込んでください。

`rerank create --backend vllm` は `/v1/rerank` へ query/documents を送り、各結果の index と relevance score を検証します。llama.cpp は `--rerank`/`--reranking` 起動時に `/reranking` と3 aliasを使え、Jina `documents` / object response と TEI `texts` / array response を検証します。llama.cpp の score は有限数を受け付けます。

rerank の結果 index は入力配列の範囲内で一意である必要があります。結果の並び順は保持します。単一の非配列入力では index 0 のみ受理します。

vLLM batch chat は streaming、tools、beam search を受理せず、`n` は省略または1とします。応答には会話数と同数の choice、範囲内で一意の index、assistant message が必要です。順序は保持します。[vLLM batch API](https://docs.vllm.ai/en/latest/api/vllm/entrypoints/openai/chat_completion/batch_serving/)

Ollama (`ollama`) は native `/api/generate`、`/api/chat`、`/api/embed` を使い、既定 port は 11434 です。`--model` には model name/tag を指定します。token count は `/api/generate` に `stream: false` と `options.num_predict: 0` を送り、`prompt_eval_count` を読みます。`embeddings create` は `/api/embed` に入力テキスト配列を送り、`--embedding-options` で native route 用の text/image/audio object を指定できます。画像・音声は Base64 raw bytes で渡し、応答 vector は入力数と次元を検証します。

`native-chat create --backend ollama` と `native-generate create --backend ollama` は native API を使います。typed `generate` の Ollama 固有 option は native route の `options` object に写します。runner/resource option は token-count preflight にも送り、`num_keep`、`draft_num_predict`、sampling option は除外します。native 専用 option は OpenAI-compatible route では受け付けません。

Ollama の OpenAI Responses API は v0.13.3 以降 `/v1/responses` から利用でき、JSON と `stream:true` の SSE に対応します。stateful continuation field は受け付けません。Anthropic Messages compatibility は `messages create --backend ollama` で `/v1/messages` の JSON/SSE を使い、既定で `anthropic-version: 2023-06-01` を送ります。`tool_choice`、`metadata`、prompt cache fields は受け付けません。Ollama には count-tokens route がないため、`messages count-tokens` は vLLM/llama.cpp のみ対応します。tool execution は呼び出し側で行い、結果を次の messages に含めます。
vLLM `pooling create` は model の pooling task を `/pooling` へ送り、任意の入れ子構造を持つ `data` を保ちます。`classify create` は `/classify` へ input を送り、各結果の index、label、probability vector、class 数を検証します。pooling/classification model と task の組み合わせは vLLM の版と model config に依存します。

Messages の JSON 応答では、6 backend の message 外枠と content block の型を検査します。text、thinking、tool_use を受け付けます。llama.cpp、vLLM、LM Studio、KoboldCpp では stop_reason、stop_sequence、usage は省略可能です。指定された場合は型と token 数を検査します。stream の SSE は block の順序と message_stop を検査し、TextGen 以外では初期 stop field と delta の stop_sequence の省略を許容します。

#### Stable Diffusion (`stable-diffusion-webui`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--stable-diffusion-webui-host` | `localhost` | Stable Diffusion WebUI の接続先 host。`generate --backend stable-diffusion-webui` の txt2img/img2img request と `stable-diffusion-api` の HTTP/WebSocket operation に使う。port は別 option `--stable-diffusion-webui-port` で設定する。 |
| `--stable-diffusion-webui-port` | `7860` | Stable Diffusion WebUI の接続先 port/service name。`generate --backend stable-diffusion-webui` と `stable-diffusion-api` の接続に使い、string のまま HTTP/TCP transport に渡す。CLI 側では数値形式・1〜65535の範囲を検証せず、接続時に transport/resolver が解決する。 |
| `--stable-diffusion-api-options` | `""` | `stable-diffusion-api` の JSON input。`request` / `stream` は object/array、`gradio` / `gradio-call` は component 入力順 array、`progress` / `internal-progress` / `gradio-info` / `gradio-reset` は action 固有 fields を使う。画像、settings、embedding/hypernetwork action では、その command の説明にある object fields を指定する。固定 route action と WebSocket では受け付けない。 |

| `--stable-diffusion-api-method` | `GET` | `stable-diffusion-api request\|stream` 専用の HTTP method。大文字で GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS のいずれかを完全一致で指定する。小文字や TRACE など未許可 method は CLI/INI で拒否する。WebSocket は GET 固定で、この option は受け付けない。typed action も endpoint 固有 method を使う。 |
| `--stable-diffusion-api-path` | `/openapi.json` | `stable-diffusion-api request\|stream\|websocket` 用の absolute local path。`/` で始まり、authority (`//`)、fragment、backslash、traversal segment、空白、制御文字を含められない。query は許可する。percent decode 後にも traversal と authority を検査する。Gradio `/file=` payload path 内の encoded separator は許可する。 |
| `--stable-diffusion-api-body-file` | `""` | `stable-diffusion-api request\|stream` 専用の任意 raw/binary body file。空 default は file body なしを表し、指定時は path macro を展開してから相対 path を設定 base path 基準で解決し、binary mode で全 byte を読み込む。`--stable-diffusion-api-options` と併用できず、`websocket` と typed action では登録されない。Content-Type は別 option `--stable-diffusion-api-content-type` で指定する。 |
| `--stable-diffusion-api-content-type` | `""` | `stable-diffusion-api request\|stream` 専用の Content-Type override。空 default は明示 header なしを表し、非空値は request field にそのまま設定する。CR、LF、NUL を含む全 control character (U+0000–001F, U+007F) は request 構築時に拒否する。media-type syntax や multipart boundary は解析・補完せず、caller が正しい値を指定する。 |
| `--stable-diffusion-api-show-response-headers` | `false` | `stable-diffusion-api request` 専用。HTTP status が成功した場合だけ、response header pair を `name: value` 形式で各1行 stderr へ出し、body は stdout に出す。HTTP error status では success check が先に例外となるため headers は表示しない。header は filter/redact されず、`Set-Cookie` 等の認証情報を含み得るので必要な場合だけ指定する。 |
| `--stable-diffusion-api-websocket-send` | `[]` | `stable-diffusion-api websocket` 専用の JSON object text frame。複数回または複数値を指定でき、JSON escape を unescape せず raw JSON text のまま保持する。各値は transport を起動する前に object として parse し、array/scalar/不正 JSON は送信前に拒否する。text frame は binary-file frame より先に送る。 |
| `--stable-diffusion-api-websocket-send-binary-file` | `[]` | `stable-diffusion-api websocket` 専用の raw binary frame file path。複数値を指定でき、各 path macro を展開してから相対 path を設定 base path 基準で解決し、全 file を binary mode で読み取る。読み取った binary frame は全 JSON text frame の後に入力順で送る。全 file の read と text JSON validation を transport 起動前に済ませる。 |
| `--stable-diffusion-api-websocket-receive-count` | `0` | `stable-diffusion-api websocket` 専用の最大受信 message 数。1〜`INT_MAX` の正整数が必要。peer が上限前に WebSocket を close した場合は残りを待たず正常終了する。指定値まで受信したら client が connection を close する。 |
| `--stable-diffusion-api-gradio-function-index` | `-1` | `stable-diffusion-api gradio` 専用の `/config` `dependencies` array index。`-1` は未指定 sentinel、それ以外は0以上の signed int に限る。API 名 selector とちょうど一方だけ指定し、index を使う場合は server dependency の範囲内にあり、`backend_fn: true` で API exposure を明示的に無効化していないことを runtime が確認する。server configuration が変われば index の指す関数も変わる。 |
| `--stable-diffusion-api-gradio-api-name` | `""` | `gradio` / `gradio-call` 専用の必須 selector。legacy `gradio` は文字列を `/config` dependency の `api_name` と完全一致で検索し、複数一致・未一致は失敗する。legacy 名は `/predict` のような leading `/` を含められる。modern `gradio-call` は空でない unprefixed name を要求し、`/call/{api_name}` route に path-safe encoding を施して使う。`gradio` では function index と排他、`gradio-call` では function index を使えない。 |
| `--stable-diffusion-api-gradio-files` | `""` | `gradio` / `gradio-call` 専用の optional JSON object。key は Gradio input data index、value は local path string または非空 path string array。path macro を展開し、relative path は設定 base path 基準で解決する。legacy `gradio` は `/config` dependency input と component serializer を照合し、file/upload は `/upload` multipart、image/video/JSON は component 形式へ serialize、Gallery は `captions.json` directory を読む。single-file-only serializer に path array は使えない。modern `gradio-call` は local path を `/gradio_api/upload` へ multipart upload し、server path に置換して `data` array に渡す。既存 URL file value は local upload 対象にしない。input index bounds、path/string 型、空値、serializer が受け付けない複数 path は runtime で拒否する。 |
| `--stable-diffusion-api-gradio-output-dir` | `""` | `gradio` / `gradio-call` 専用の optional local output directory prefix。空なら出力 file を取得・decode せず response data を保持する。非空なら path macro を展開し、relative path は `--path-base` 基準で解決して binary file を書き、response JSON/SSE completion data の file 値を相対保存 path に置き換える。default filename は `gradio-output-{index}.{extension}` で、同じ directory への再実行は同名 file を上書きする。legacy `gradio` は image/file/video/gallery/標準 JSON serializer に従い、Gallery は画像と `captions.json` を持つ directory にする。server-side file は設定 host の `/file=` route、streaming FileData は `/stream/{session_hash}/{run}/{component_id}` から取得する。modern `gradio-call` は standard `gradio.FileData` の file URL route を設定 host に対して取得し、URL origin は使わない。 |
| `--stable-diffusion-api-gradio-session-hash` | `""` | `gradio` / `gradio-call` 専用の optional session ID。非空値は ASCII letter/digit/hyphen/underscore のみを許可し、長さは Hermit 側で制限しない。legacy `gradio` は指定値を payload と queue messages に使い、省略時は呼び出しごとに `std::random_device` を使って32桁の lowercase hex ID を生成する。modern `gradio-call` は指定時に request JSON の `session_hash` として送り、省略時は field を送らない。`gradio-reset` には適用せず、reset body 内で別途 hash を指定する。 |
| `--stable-diffusion-api-gradio-path-prefix` | — | `gradio`, `gradio-call`, `gradio-info`, `gradio-queue-status`, `gradio-startup-events`, `gradio-reset` の route に付ける任意の mount prefix。空または `/` は prefix なし。設定値は `/` 始まりの local absolute path とし、`//`、query/fragment、backslash、ASCII whitespace/control、不正 percent encoding を拒否する。decode 後の traversal segment、backslash、制御文字も拒否する。末尾 slash は除去する。 |
| `--stable-diffusion-webui-generation-options` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img request に merge する任意の JSON object。空なら追加 field はない。request 構築時に JSON parse し、object 以外、同一 object 内の重複キー、128 を超える入れ子は拒否する。標準 fields、mode-specific fields、ADetailer・generic script・Refiner fields の後に top-level update するため同名 key は置換され、nested object は deep merge しない。必須 field を含む既存 field も上書きできる。ただし画像保存に必要な `send_images` は boolean の true のみ受け付ける。独自 field の処理は WebUI の extension/fork に依存する。標準 AUTOMATIC1111 API は処理 constructor fields と明示 API fields から request model を作るため、Hermit が送信しただけでは未知 field の作用を保証しない ([API model construction](https://github.com/AUTOMATIC1111/stable-diffusion-webui/blob/master/modules/api/models.py), [generation request handling](https://github.com/AUTOMATIC1111/stable-diffusion-webui/blob/master/modules/api/api.py))。 |
| `--stable-diffusion-webui-prompt-file` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 prompt file。inline prompt が空の場合だけ読み込む。option default は `prompt` で text reader が `.txt` を補う。path macro 展開後、relative path は `--path-base` に相当する config base path から解決し、読み込んだ text の macro を展開する。 |
| `--stable-diffusion-webui-negative-prompt-file` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 negative prompt file。inline negative prompt が空の場合だけ読み込む。option default は `negative_prompt` で text reader が `.txt` を補う。path macro 展開後、relative path は `--path-base` に相当する config base path から解決し、読み込んだ text の macro を展開する。 |
| `--stable-diffusion-webui-output-file` | — | `generate --backend stable-diffusion-webui` で返された `images[0]` の base64 image を decode して保存する binary destination。既定は `{{datetime}}.png`。path macro を展開し、relative path は `--path-base` 相当の config base path 基準で解決する。binary write のため拡張子は補完せず、親 directory を作成し、既存 file は truncate/overwrite する。複数 response image のうち先頭のみ保存する。 |
| `--stable-diffusion-webui-prompt` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 inline prompt。既定は空で、empty は prompt file に fallback する。CLI/INI 値の backslash escape を展開した後、生成処理で `{{...}}` macro を展開し、request `prompt` field に設定する。 |
| `--stable-diffusion-webui-negative-prompt` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 inline negative prompt。既定は空で、empty は negative prompt file に fallback する。CLI/INI 値の backslash escape を展開した後、生成処理で `{{...}}` macro を展開し、request `negative_prompt` field に設定する。 |
| `--stable-diffusion-webui-styles` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 style 名。option を繰り返し指定すると同じ順序の文字列 array として `styles` request field に送る。既定は空 array で、style 名の存在確認・重複除去はせず WebUI に委ねる。 |
| `--stable-diffusion-webui-subseed` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 variation seed。整数で、既定 `-1` も省略せず request の `subseed` field に送る。`-1` は WebUI にランダムな variation seed を選ばせる。 |
| `--stable-diffusion-webui-subseed-strength` | — | `generate --backend stable-diffusion-webui` の txt2img/img2img 共通 variation strength。`double` で、既定 `0` も省略せず `subseed_strength` field に送る。AUTOMATIC1111 UI slider は0〜1だが、Hermit は値域・有限性を追加検証せず値を渡す。 |
| `--stable-diffusion-webui-seed-resize-from-height` | `-1` | txt2img/img2img 共通の sampling noise source height を pixel 単位の整数で指定する。img2img 専用の `--stable-diffusion-webui-img2img-seed-resize-from-height` が `-1` の場合は共通値を使い、他の値なら上書きする。AUTOMATIC1111 は有効な height/width が両方正数の場合だけ noise を指定 latent size（各寸法 `// 8`）で生成して中央 crop/pad し、main seed noise に適用する。variation seed blending 時は subseed noise にも適用する。Hermit は値域・step・寸法 pair を検証しない。 |
| `--stable-diffusion-webui-seed-resize-from-width` | `-1` | txt2img/img2img 共通の sampling noise source width を pixel 単位の整数で指定する。img2img 専用の `--stable-diffusion-webui-img2img-seed-resize-from-width` が `-1` の場合は共通値を使い、他の値なら上書きする。AUTOMATIC1111 は height/width が両方正数の場合だけ resize し、各寸法を8で整数除算して latent size に変換する。Hermit は値域・step・寸法 pair を検証しない。 |
| `--stable-diffusion-webui-sampler-name` | — | `generate --backend stable-diffusion-webui` の sampler selector。既定では `sampler_name` を省略して API の sampler default を使う。明示した name は送信し、sampler-index を明示した場合は name を省く。2つの selector を同時に明示すると拒否する。 |
| `--stable-diffusion-webui-scheduler` | — | txt2img/img2img 共通で scheduler 名を request の `scheduler` field に送る。既定では省略し、選択 sampler と server 設定の scheduler default を使う。明示名は値を検証せず送信し、名前の妥当性は WebUI に委ねる。 |
| `--stable-diffusion-webui-batch-size` | — | txt2img/img2img 共通の1 batch あたり生成画像数を整数で指定し、`batch_size` request field に送る。既定は `1`、0以下は CLI/INI で拒否し、正数の上限は設けない。WebUI UI slider は1〜8だが、dynamic API model は整数型で上限を検証しない。`--stable-diffusion-webui-iteration-count` が指定する batch 反復回数とは別で、生成数は両方の値に依存する。API response には複数画像が含まれ得るが、Hermit は現行契約どおり `images[0]` だけを `--stable-diffusion-webui-output-file` に保存する。 |
| `--stable-diffusion-webui-iteration-count` | — | txt2img/img2img 共通の batch 反復回数を整数で指定し、request の `n_iter` field に送る。既定は `1`。`batch-size` は各 batch 内の画像数を表すため別の設定であり、総画像数は両方の値に依存する。Hermit は正数・上限を検証せず、server に委ねる。 |
| `--stable-diffusion-webui-steps` | — | txt2img/img2img 共通の sampling step 数を整数で指定し、request の `steps` field に送る。既定は上流 API processing default の `50`。1画像あたりの denoising step を表し、batch-size や iteration-count とは別の設定。Hermit は正数・上限を検証せず、server に委ねる。 |
| `--stable-diffusion-webui-width` | — | txt2img/img2img 共通の画像幅を pixel 単位の整数で指定し、request の `width` field に送る。既定は上流 API processing default の `512`。Hermit は正数・server 固有の倍数条件・上限を検証せず、server に委ねる。 |
| `--stable-diffusion-webui-height` | — | txt2img/img2img 共通の画像高さを pixel 単位の整数で指定し、request の `height` field に送る。既定は上流 API processing default の `512`。Hermit は正数・server 固有の倍数条件・上限を検証せず、server に委ねる。 |
| `--stable-diffusion-webui-restore-faces` | — | txt2img/img2img 共通の face restoration flag。指定すると request の `restore_faces` を `true` にする。未指定時は field を省略して WebUI の server setting を継承する。明示した boolean 値は false を含め送信する。復元処理の有効性・実装は WebUI 側に委ねる。 |
| `--stable-diffusion-webui-tiling` | — | txt2img/img2img 共通の tileable image generation flag。指定すると request の `tiling` を `true` にし、画像を継ぎ目なく反復可能にする処理を WebUI に要求する。未指定時は field を省略して WebUI の server setting を継承する。明示した boolean 値は false を含め送信する。|
| `--stable-diffusion-webui-eta` | — | sampler の eta/noise multiplier を浮動小数点で指定し、共通 request の `eta` field に送る。既定では省略し、AUTOMATIC1111 の server-side sampler 設定を継承する。明示値は `0` を含め送信する。効果は sampler に依存し、AUTOMATIC1111 は DDIM と k-diffusion sampler 用の別 eta 設定を案内する。WebUI UI の値域0〜1は Hermit では検証せず server に委ねる。 |
| `--stable-diffusion-webui-denoising-strength` | — | 浮動小数点の denoising strength を共通 request field `denoising_strength` に送る。既定は `0.75`。img2img では入力画像に対する denoise 量、txt2img では `--stable-diffusion-webui-enable-high-resolution` を指定した場合の second-pass strength として使われる。high-resolution 無効の txt2img では通常の生成効果がない。AUTOMATIC1111 UI の範囲は0〜1だが、Hermit は範囲検証をせず server に委ねる。 |
| `--stable-diffusion-webui-negative-guidance-minimum-sigma` | — | 浮動小数点の最小 sigma 閾値を共通 request field `s_min_uncond` に送る。既定では省略して server-side sampler 設定を継承する。AUTOMATIC1111 の sampler が負の guidance を省略し始める sigma を指定する。効果は対応 sampler に依存し、Hermit は範囲を検証しない。 |
| `--stable-diffusion-webui-sigma-churn` | — | 浮動小数点の stochasticity 量を common request field `s_churn` に送る。既定では省略して server-side sampler 設定を継承する。AUTOMATIC1111 の現行説明では Euler、Heun、DPM2 sampler のみで作用し、UI 値域は0〜100だが Hermit は検証しない。 |
| `--stable-diffusion-webui-sigma-maximum` | — | 浮動小数点の stochasticity を適用する sigma の上限を common request field `s_tmax` に送る。既定では省略して server-side sampler 設定を継承する。AUTOMATIC1111 では Euler、Heun、DPM2 sampler のみで作用し、UI 値域は0〜999だが Hermit は検証しない。 |
| `--stable-diffusion-webui-sigma-minimum` | — | 浮動小数点の stochasticity 開始 sigma を common request field `s_tmin` に送る。既定では省略して server-side sampler 設定を継承する。AUTOMATIC1111 では Euler、Heun、DPM2 sampler のみで作用し、UI 値域は0〜10だが Hermit は検証しない。 |
| `--stable-diffusion-webui-sigma-noise` | — | 浮動小数点の追加 noise multiplier を共通 request field `s_noise` に送る。既定では省略して server-side sampler 設定を継承する。AUTOMATIC1111 は sampling 中の detail loss を補う追加 noise と説明する。UI 値域は0〜1.1だが Hermit は検証せず、実際の作用は sampler に依存する。 |
| `--stable-diffusion-webui-override-settings` | — | Stable Diffusion WebUI generation API の `override_settings` に渡す JSON object。設定名と値は WebUI の API が解釈し、1回の generation request に適用する。Hermit は JSON object であることを検証するが、key・value の設定固有の型や対応可否は検証しない。未指定時は空の object ではなく nullable field を送る。 |
| `--stable-diffusion-webui-override-settings-restore-afterwards` | — | `override_settings` で変更した WebUI 設定を generation 後に復元するか boolean で指定する。既定 `true`。`false` の場合は request 後も WebUI process 内に変更を残す。 |
| `--stable-diffusion-webui-refiner-checkpoint` | — | WebUI が認識する refiner checkpoint 名を指定する。既定の空文字列は refiner を無効にする。非空の場合は `alwayson_scripts.Refiner.args` を有効化して checkpoint 名と switch fraction を渡す。checkpoint の解決と互換性確認は server が行い、一致しない名前は generation error になる。 |
| `--stable-diffusion-webui-refiner-switch-fraction` | — | Refiner script の切り替え閾値を浮動小数点で指定する（既定 `0.8`）。checkpoint が選択されている場合だけ作用し、`1` は切り替えなしを表す。AUTOMATIC1111 UI の範囲は0.01〜1.0だが Hermit は範囲検証をせず、step ratio と model-timestep ratio のどちらで解釈するかは WebUI の `refiner_switch_by_sample_steps` 設定に従う。 |
| `--stable-diffusion-webui-disable-extra-networks` | — | true の場合、generation 時に解析済み prompt の extra network を activate する処理を skip する。既定 `false` は通常どおり activation する。prompt parse、sampling、他の script callback は無効化しない。 |
| `--stable-diffusion-webui-force-task-id` | — | 任意の task ID を txt2img/img2img request body の `force_task_id` に指定する。既定の空文字列では上流がそれぞれ `txt2img` / `img2img` 用 ID を生成する ([AUTOMATIC1111 API implementation](https://github.com/AUTOMATIC1111/stable-diffusion-webui/blob/master/modules/api/api.py))。 |
| `--stable-diffusion-webui-sampler-index` | — | 任意の sampler index を request の `sampler_index` に送る。明示時は既定 sampler-name を省略する。sampler-name と同時指定すると拒否する。AUTOMATIC1111 は `sampler_name or sampler_index` を使う。 |
| `--stable-diffusion-webui-script-name` | — | WebUI の selectable script 名を txt2img/img2img request body の `script_name` に指定する。既定の空文字列は script を選択しない。選択可能な名前は mode・導入済み script に依存し、未知の名前は WebUI が request error にする。引数は `--stable-diffusion-webui-script-args` で渡す。ABG Remover 専用 option とは併用できない。 |
| `--stable-diffusion-webui-script-args` | — | 選択した WebUI script 用の positional arguments を JSON として txt2img/img2img request body の `script_args` に指定する。AUTOMATIC1111 API は array を要求し、`script-name` がない場合は selectable script に適用しない。Hermit は現在 JSON shape を事前検証しない。ABG Remover 専用 option とは併用できない。 |
| `--stable-diffusion-webui-send-images` | — | 既定 `true`。txt2img/img2img API の `send_images` に送る。false は返却画像を必要とする Hermit の契約に合わないため request 前に拒否する。 |
| `--stable-diffusion-webui-save-images` | — | 既定 `false`。txt2img/img2img API の `save_images` に送り、AUTOMATIC1111 はその否定値で `do_not_save_samples` と `do_not_save_grid` を上書きする。true は WebUI 側の生成 sample/grid 保存を有効にし、false は無効にする。これは response の先頭画像を `--stable-diffusion-webui-output-file` へ保存する Hermit 側の動作とは別である。 |
| `--stable-diffusion-webui-adetailer-enable` | — | 既定 `false`。true の場合に `alwayson_scripts.ADetailer.args` を `[true, false, {"ad_model": ...}]` として txt2img/img2img request に追加する。第2引数 `skip_img2img` は false なので img2img でも skip しない。model の既定値は `face_yolov8n.pt`。空の `ad_prompt` / `ad_negative_prompt` は送らず、extension に通常 generation prompt を使わせる。WebUI 側に互換性のある ADetailer extension と detector model が必要で、Hermit は導入・model availability を検査しない。Refiner の always-on script 設定とは同じ object に併存するが、最後に適用する `--stable-diffusion-webui-generation-options` は `alwayson_scripts` を置換できる。 |
| `--stable-diffusion-webui-adetailer-model` | — | 既定は `face_yolov8n.pt`。`--stable-diffusion-webui-adetailer-enable` が true の場合に限り、値を変更せず `alwayson_scripts.ADetailer.args[2].ad_model` へ渡す。enable=false では無視する。値の形式・detector model の導入確認はせず、WebUI 側 extension が解決する。 |
| `--stable-diffusion-webui-adetailer-prompt` | — | 既定は空文字列。空なら `ad_prompt` を request から省き、ADetailer extension に通常の generation prompt を使わせる。非空時は値を macro 展開せず `alwayson_scripts.ADetailer.args[2].ad_prompt` へ渡す。ADetailer が無効なら値は request に使われない。 |
| `--stable-diffusion-webui-adetailer-negative-prompt` | — | 既定は空文字列。空なら `ad_negative_prompt` を request から省き、ADetailer extension に通常の generation negative prompt を使わせる。非空時は値を macro 展開せず `alwayson_scripts.ADetailer.args[2].ad_negative_prompt` へ渡す。ADetailer が無効なら値は request に使われない。 |
| `--stable-diffusion-webui-infotext` | — | 既定は空文字列。txt2img/img2img API の `infotext` に文字列を送り、AUTOMATIC1111 が generation parameter text として解析して、request で明示されていない field や script parameter を補う。Hermit は多くの common field を既定値も含めて request に明示するため、それらは infotext で上書きされない。これは生成画像の出力 metadata ではなく server-side request population 用の入力である。 |
| `--stable-diffusion-webui-mode` | — | 既定 `txt2img`。大文字小文字を区別し、`txt2img` または `img2img` のみ受け付けて request builder/target を選択する。選択していない mode 専用 option を CLI または INI で明示した場合は parse error とする。共通 option から mode は推定しない。 |
| `--stable-diffusion-webui-txt2img-target` | — | 既定 `/sdapi/v1/txt2img`。設定済み host/port に対する txt2img POST の HTTP request target（path/query）を変更する。値は transport に渡し、Hermit は endpoint 形式や WebUI での有効性を事前検証しない。txt2img mode 専用で、img2img 時に明示すると parse error とする。 |
| `--stable-diffusion-webui-enable-high-resolution` | — | 既定 `false`、txt2img 専用。true で AUTOMATIC1111 Highres. fix を有効にし、初回 image を upscale した後の second sampling pass を行う。関連する `hr_*` field は flag の状態にかかわらず request に含まれるが、false 時には WebUI は high-resolution pass を行わない。upscaler 名や model 互換性は Hermit では検証しない。img2img mode で明示すると parse error。 |
| `--stable-diffusion-webui-high-resolution-scale` | `2.0` | txt2img request の `hr_scale` に常時送る。Highres. fix が有効で resize width/height が両方0なら、AUTOMATIC1111 は base width/height にこの倍率を掛けて target dimensions を計算する。Hermit は upstream API default の2.0を採用し、明示値は有限の正数に限定する。 |
| `--stable-diffusion-webui-high-resolution-upscaler` | なし | 未指定時は省略し、server の選択を維持する。明示名だけ送信する。 |
| `--stable-diffusion-webui-high-resolution-second-pass-steps` | `0` | txt2img request に `hr_second_pass_steps` として常時送る。Highres. fix が無効なら effect はない。有効時の `0` は first-pass の `steps` と同数を second pass に使い、正数はその値を使う。Hermit は CLI/INI の負値を拒否する。API field は整数で、WebUI UI の slider 範囲は0〜150だが、この UI 専用上限は強制しない。 |
| `--stable-diffusion-webui-high-resolution-resize-width` | `0` | txt2img request に `hr_resize_x` として常時送る。width/height とも0なら `hr_scale` を使う。width のみ正数なら first-pass aspect ratio から height を決め、両方が正数なら指定 box に fit して exact dimensions へ truncate/crop する。Hermit は負値を拒否するが、API processing field が unconstrained integer のため UI 範囲0〜2048・step 8は強制しない。 |
| `--stable-diffusion-webui-high-resolution-resize-height` | `0` | txt2img request に `hr_resize_y` として常時送る。width/height とも0なら `hr_scale` を使う。height のみ正数なら first-pass aspect ratio から width を決め、両方が正数なら指定 box に fit して exact dimensions へ truncate/crop する。Hermit は負値を拒否するが、API processing field が unconstrained integer のため UI 範囲0〜2048・step 8は強制しない。 |
| `--stable-diffusion-webui-img2img-target` | `/sdapi/v1/img2img` | img2img の POST route path を指定する。request body の `target` field には含めず、img2img mode 専用。 |
| `--stable-diffusion-webui-initial-images` | — | img2img mode 専用。入力画像の local path を1つ以上指定し、順番を保って読み込み Base64 化し、`init_images` array に送る。空なら request 前にエラーとする。relative path は `--path-base` 基準。 |
| `--stable-diffusion-webui-img2img-seed-resize-from-height` | `-1` | img2img mode 専用の sampling noise source height を指定する。`-1` は共通オプション `--stable-diffusion-webui-seed-resize-from-height` を継承し、他の値は height のみ上書きする。effective width も正数の場合にだけ resize が働く。 |
| `--stable-diffusion-webui-img2img-seed-resize-from-width` | — | img2img mode 専用の元画像幅。`-1` の場合は共通オプション `--stable-diffusion-webui-seed-resize-from-width` の値を使う。 |
| `--stable-diffusion-webui-resize-mode` | `0` | img2img mode 専用。`0` は指定寸法へ直接 resize、`1` は aspect ratio を保って target を満たしてから中央 crop、`2` は aspect ratio を保って target 内に収めて余白を埋める、`3` は画像を pixel resize せず VAE latent を target 寸法へ補間する。AUTOMATIC1111 UI の選択肢は0〜3。Hermit は整数値を検証せず、上流では0/1/3以外は mode 2 の fill branch として扱われる。 |
| `--stable-diffusion-webui-image-guidance-scale` | なし | img2img mode の `image_cfg_scale` を明示指定する。未指定時は field を省略し、AUTOMATIC1111 API default の `None` を維持する。明示値は finite double のみ受理し、範囲は server に委ねる。 |
| `--stable-diffusion-webui-mask` | `""` | img2img 専用。`--path-base` を基準に local file を読み、binary bytes を Base64 化して JSON `mask` に設定する。空 default は request から `mask` field を省略し、API default `None` に委ねる。明示時は API が値を画像として decode し、mask conditioning に使う。Hermit は file の存在・読込以外に画像 format、mask 寸法、色・channel を検証しない。 |
| `--stable-diffusion-webui-mask-blur-x` | なし | img2img mask の horizontal Gaussian blur sigma (`mask_blur_x`) を明示指定する。未指定時は field を省略する。 |
| `--stable-diffusion-webui-mask-blur-y` | なし | img2img mask の vertical Gaussian blur sigma (`mask_blur_y`) を明示指定する。未指定時は field を省略する。 |
| `--stable-diffusion-webui-mask-blur` | なし | img2img request に scalar `mask_blur` を明示指定する。axis blur option と同時指定した場合は request 前に拒否する。axis 値と競合しないよう未指定時は field を省略する。 |
| `--stable-diffusion-webui-mask-round` | `true` | `mask_round` boolean を img2img request に送る。AUTOMATIC1111 processing が消費し、true は非不透明 RGBA mask alpha を `>128` で二値化し、false は grayscale alpha を保持する。API default もtrue。 |
| `--stable-diffusion-webui-inpainting-fill` | `0` | integer の `inpainting_fill` を img2img request に送る。現行 AUTOMATIC1111 processing/API field は0〜3を消費し、0=`fill`、1=`original`、2=`latent noise`、3=`latent nothing`。API/processing default 0 に準拠する。UI default `original` (1) とは異なる。 |
| `--stable-diffusion-webui-inpaint-full-resolution` | `true` | `inpaint_full_res` boolean を img2img request に送る。true は mask bounding region を padding 付きで crop して target dimensions に resize し、生成後に元画像へ貼り戻す。API default true に準拠する。UI default `Whole picture` (false) とは異なる。 |
| `--stable-diffusion-webui-inpaint-full-resolution-padding` | `0` | integer の `inpaint_full_res_padding` を img2img request に送る。full-resolution inpainting が有効な場合に mask bounding box を各辺へこの pixel 数だけ広げてから crop する。API/processing default 0 に準拠する。UI の slider range/step/default は API contract に適用しない。 |
| `--stable-diffusion-webui-inpainting-mask-invert` | `0` | integer の `inpainting_mask_invert` を img2img request に送る。0 は mask をそのまま使う「Inpaint masked」、非0は grayscale mask を反転する「Inpaint not masked」。API と UI の既定はともに0。Hermit は0/1に限定せず、非0を受け付ける。 |
| `--stable-diffusion-webui-initial-noise-multiplier` | なし | img2img request の `initial_noise_multiplier` を finite double で明示指定する。未指定時は field を省略し、server 設定を継承する。 |
| `--stable-diffusion-webui-abg-remover-enable` | — | 既定は `false`。有効時は txt2img/img2img request の `script_name` を `abg remover`、`script_args` を `[false, false, false, "#000000", false]` に固定して送る。WebUI 側に互換性のある ABG Remover extension が導入・有効化されている必要があり、Hermit はその有無や extension の引数構成を検出しない。`--stable-diffusion-webui-script-name` / `--stable-diffusion-webui-script-args` とは併用できない。 |

txt2img 専用 option は txt2img target と high-resolution pass 群、img2img 専用 option は img2img target・input image・seed resize・mask/inpainting 群である。反対 mode の option は CLI および INI の parse 時に拒否する。共通 generation fields と `--stable-diffusion-webui-generation-options` は両 mode で利用できる。

#### Style-Bert-VITS2 (`style-bert-vits2`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--style-bert-vits2-host` | — | 音声生成 API の host を指定する。既定値は `localhost`。`generate --backend style-bert-vits2` 専用。 |
| `--style-bert-vits2-port` | — | 音声生成 API の port を指定する。既定値は `5000`。`generate --backend style-bert-vits2` 専用。 |
| `--style-bert-vits2-target` | — | 音声生成 API の route target を指定する。既定値は `/voice`。CLI と DLL は上流推奨の POST を使い、voice parameters は URL query に送る。custom path に query parameters を含められ、同じ key は生成時の voice parameters で置き換える。`generate --backend style-bert-vits2` 専用。 |
| `--style-bert-vits2-audio-target` | — | server-side WAV 取得 route を指定する。既定値は `/tools/get_audio`。custom path に query parameters を含められ、`path` は要求する音声 path に設定される。`generate --backend style-bert-vits2` 専用。 |
| `--style-bert-vits2-audio-path` | — | 空でなければ音声合成を行わず、値を `path` query として server-side WAV を取得する。値は接続先 server 上の path であり、Hermit のローカル file input には使わない。取得後の WAV は `--style-bert-vits2-output-file` へ保存する。空の場合は通常の音声合成を行う。 |
| `--style-bert-vits2-text-file` | `text` | 直接入力 `--style-bert-vits2-text` が空の場合に読み込む text file を指定する。拡張子がなければ `.txt` を補い、相対 path は `--path-base` を基準にする。 |
| `--style-bert-vits2-output-file` | `{{datetime}}.wav` | `generate --backend style-bert-vits2` と `editor synthesis\|multi-synthesis` の WAV 保存先を指定する。動的 `datetime` macro を展開した後に相対 path を `--path-base` へ解決し、binary write のため拡張子補完はしない。親 directory は自動作成する。response の `audio/wav` content type と RIFF/WAVE-compatible body を検証してから保存する。 |
| `--style-bert-vits2-editor-word-id` | — | `editor dictionary-update\|dictionary-delete` の対象 word ID を指定する。送信前に36文字の小文字 UUID 形式を検証し、他の Editor action では受け付けない。 |
| `--style-bert-vits2-text` | `""` | 直接 text を指定する。非空なら `--style-bert-vits2-text-file` より優先し、空の場合は file input を使う。選択した text に macro を展開して `/voice` の URL-encoded `text` query として送る。 |
| `--style-bert-vits2-encoding` | `""` | 空なら省略する。指定時は encoding 名を `/voice` query に送り、上流は通常の URL query decode 後の `text` に `unquote(text, encoding=...)` を追加適用する。percent-encoded text を別 encoding として復号する用途であり、encoding 名は server 側の Python codec registry で解決される。 |
| `--style-bert-vits2-model-name` | — | バックエンド設定の「model name」に対応する値を指定する。 |
| `--style-bert-vits2-model-id` | — | バックエンド設定の「model id」に対応する値を指定する。 |
| `--style-bert-vits2-speaker-name` | — | バックエンド設定の「speaker name」に対応する値を指定する。 |
| `--style-bert-vits2-speaker-id` | — | バックエンド設定の「speaker id」に対応する値を指定する。 |
| `--style-bert-vits2-stochastic-duration-predictor-ratio` | `0.2` | `/voice` の `sdp_ratio` query。0はDuration Predictorのみ、1はStochastic Duration Predictorのみを使い、値を上げるほどテンポの変動が大きくなる。FastAPI query に範囲制約はなく、Hermit は clamp しない。 |
| `--style-bert-vits2-noise` | `0.6` | `/voice` の `noise` query。Duration Predictor に与えるノイズで、値を上げるほどランダム性が高まる。FastAPI query に範囲制約はなく、Hermit は clamp しない。 |
| `--style-bert-vits2-stochastic-duration-predictor-noise-scale` | `0.8` | `/voice` の `noisew` query。Stochastic Duration Predictor に与えるノイズで、値を上げるほど発音間隔の変動が大きくなりやすい。FastAPI query に範囲制約はなく、Hermit は clamp しない。 |
| `--style-bert-vits2-length` | `1` | `/voice` の `length` query として送信し、上流推論の `length_scale` として合成時間を調整する。API に数値範囲の制約はなく、Hermit は clamp しない。 |
| `--style-bert-vits2-language` | `""` | 非空の場合だけ `/voice` の `language` query として送信する。CLI/INI は上流 `Languages` enum の `JP` / `EN` / `ZH` のみ受け付け、他の値を request 前に拒否する。省略時は query を省き、上流 server の `config.yml` 設定言語を使う。選択 model の対応言語に従う。 |
| `--style-bert-vits2-auto-split` | `true` | `/voice` の `auto_split` query として分割動作を指定する。既定 true は改行単位（空行を除く）に分けて推論し、分割間へ `--style-bert-vits2-split-interval` 秒の無音を挿入する。false は全文を1回の推論に渡す。 |
| `--style-bert-vits2-split-interval` | `0.5` | `/voice` の `split_interval` query として秒数を送信する。CLI/INI は有限の0以上を受け付け、0は無音を挿入しない。上流 API schema は数値 range を制約しないため、Hermitにも上限を設けない。`auto-split=false` の場合は上流で使用しないが値は送信される。上流実装は分割間へ `int(44100 * interval)` 個の zero sample を足すため、出力 sample rate が44.1 kHz でないモデルでは実時間と指定秒数が一致しない可能性がある。 |
| `--style-bert-vits2-assist-text` | `""` | 空でない場合に `/voice` の `assist_text` query として送信し、BERT特徴量生成の補助テキストにする。上流はその文章に似た声音・感情へ寄せる一方、抑揚やテンポを犠牲にする傾向を説明している。通常の `--style-bert-vits2-text` と異なりfile fallback・macro展開は行わず、URL query encoding のみ行う。 |
| `--style-bert-vits2-assist-text-weight` | `1` | assist text が空でない場合に `assist_text_weight` query として送信する。主テキストと補助テキストのBERT特徴を `(1-weight)` / `weight` で線形混合する係数。上流GUIのsliderは0..1/0.1刻みだが、HTTP APIは範囲制約のないfloatとして受け、CLI/INIもその値域を保持する。 |
| `--style-bert-vits2-style` | `""` | 非空の場合に `/voice` の `style` query として送信する。省略時は上流 API の既定 `Neutral` を使う。値は選択モデルの `style2id` に存在する必要がある。参照音声指定時も上流 API は style 名を検証する。 |
| `--style-bert-vits2-style-weight` | `1` | style または参照音声から得る style vector の重みとして `/voice` の `style_weight` query に送信する。上流は `mean + (vector - mean) * weight` で適用し、0 は mean、1 は元 vector、1超は mean からの外挿となる。API に範囲制約はなく、Hermit は clamp しない。style または参照音声のいずれかを指定した場合に送信する。 |
| `--style-bert-vits2-reference-audio-path` | `""` | 非空の場合に `/voice` の `reference_audio_path` query として送信する値は接続先サーバー上の読み込み可能な音声 file path。音声 file 自体を upload せず、`--path-base` によるローカル path 解決も行わない。上流は `pyannote.audio` と speaker embedding model を使って音声から style vector を推論する。handler は参照音声指定中も style 名を検証する。 |

#### ComfyUI (`comfyui`)

| オプション名 | 省略形 | 機能 |
| --- | --- | --- |
| `--comfyui-host` | `localhost` | ComfyUI generation と `comfyui` command の接続 host を指定する。値の先頭に付けた lowercase `http://` / `https://` scheme は transport を選択し、HTTPS は secure HTTP、WebSocket では WSS に対応する。port は host から解析せず `--comfyui-port` で別に指定する。scheme による port 推定はなく、既定値は HTTPS を含む全 scheme で `8188`。 |
| `--comfyui-port` | `8188` | ComfyUI generation と `comfyui` command の HTTP/HTTPS/WebSocket 接続 port を指定する。CLI/INI とも ASCII 数字のみの1〜65535を受け付ける。 |
| `--comfyui-prompt-target` | `/prompt` | `generate --backend comfyui` 専用。workflow の POST submission route を指定し、後続の history / output routes は変更しない。先頭 `/` がない値には補い、全 OS で origin-form request target に揃える。 |
| `--comfyui-prompt` | `""` | `generate --backend comfyui` 専用の inline workflow JSON。JSON escape は CLI/INI からそのまま保持し、generic text `--prompt` のような unescape はしない。空なら `--comfyui-prompt-file`（既定 `prompt.json`）を読む。選択した workflow に runtime macro を展開して JSON parse し、その値を request body の `prompt` field に入れる。 |
| `--comfyui-prompt-file` | `prompt.json` | `generate --backend comfyui` 専用。inline `--comfyui-prompt` が空の場合に読む workflow file。相対 path は `--path-base` で解決し、file の内容を runtime macro 展開後に JSON parse する。明示的な拡張子は保持し、拡張子を省略すると共通 text reader により `.txt` が補われる。 |
| `--comfyui-output-directory` | `output` | `generate --backend comfyui` 専用のローカル出力先 directory。生成された各画像の basename の前に指定し、既定では server subdirectory を保存先に含めない。relative path は `--path-base` に対して解決し、path macro を展開する。binary output のため拡張子補完はしない。 |
| `--comfyui-upload-images` | なし | `generate --backend comfyui` 専用。`macro_name=local_path` mapping を1回の option occurrence に複数渡せる。各 local path は macro 展開後に `--path-base` 基準で読み、generation 前に multipart upload する。response の `name` を同名 macro variable に設定し、workflow 内の `{{macro_name}}` を server path に展開する。値は最初の `=` で分割するため path に `=` を含められる。区切りなしの値は warning を出して無視し、macro name が空の値は無視する。 |
| `--comfyui-preserve-subdirectories` | `false` | `generate --backend comfyui` 専用。既定では各画像を output directory 直下に保存する。有効時は ComfyUI が返す server-side subfolder を保存 path に含める。subfolder を lexical normalization し、absolute/rooted path、`{{...}}` macro delimiter、正規化後も残る `..` component は file download request 前に拒否する。 |
| `--comfyui-upload-image-target` | `/upload/image` | `generate --backend comfyui` の画像 macro upload と `comfyui upload-image` 専用。先頭 `/` がない値には補い、全 OS で origin-form request target に揃える。`upload-mask` を含む他 action は固定 route を使う。 |
| `--comfyui-api-prefix` | `legacy` | route を選択する `generate --backend comfyui` と ComfyUI HTTP action で受理し、HTTP target の prefix (`legacy` または `api`) を選ぶ。`api` は既に `/api` で始まる target と generic `/internal/...` を除いて `/api` を加える。`comfyui events` は `/ws` または `/api/ws` に接続する。固定 route の `upload-image`/`upload-mask` と利用者が absolute path を指定する raw `comfyui websocket` では route selection に使われないため CLI/INI とも受理しない。 |
| `--comfyui-api-options` | `""` | 対応する typed `comfyui` API action では valid JSON として parse し、`settings-set` の setting ID 指定時を除いて object を要求したうえで action 固有の fields を検証する。generic `comfyui request` では JSON parse せず文字列全体を raw body として送り、`--comfyui-api-body-file` とは併用できない。登録 action は user-create、settings-set、userdata-list/list-v2/put/move、jobs/jobs-cancel、view/view-metadata、asset-upload、asset-create-from-hash、asset-list、asset-content、asset-update、asset-tags、asset-tags-refine、asset-tags-add、asset-tags-remove、asset-seed、asset-export、history/history-update、queue-update、interrupt、upload-mask。`interrupt` の任意 `prompt_id` は `{"prompt_id":"..."}` で渡す。`upload-mask` は `original_ref.filename` と任意の安全な `original_ref.subfolder` を受け付ける。`settings-set` は setting ID 指定時には JSON scalar/array も許可し、ID なしでは object を要求する。 |
| `--comfyui-api-method` | `GET` | `comfyui request` 専用の HTTP method。大文字の `GET`/`POST`/`PUT`/`PATCH`/`DELETE`/`HEAD`/`OPTIONS` を指定する。小文字と他の method token は拒否する。 |
| `--comfyui-api-path` | `""` | `comfyui request\|websocket` 専用。`/` から始まるローカル absolute path を指定し、空値・`//` 始まり・fragment・backslash・空白/control character・不正 percent encoding を拒否する。decode 後の `//` 始まり・backslash・制御文字・`.`/`..` path segment も拒否する。query は許可する。generic HTTP request は API prefix 適用後の target を送信し、raw WebSocket は指定 path をそのまま handshake target に使う（API prefix は適用しない）。 |
| `--comfyui-api-body-file` | `""` | `comfyui request` 専用の raw HTTP body file。相対 path は `--path-base` を基準に解決し、binary mode で byte 列を変更せず送信する。`--comfyui-api-options` と併用できず、`comfyui websocket` では拒否する。 |
| `--comfyui-api-content-type` | `""` | `comfyui request` 専用の送信 `Content-Type` header override。空でない場合は method/body の有無にかかわらず指定文字列を送信する。未指定なら POST/PUT/PATCH は `application/json`、他の method は自動設定しない。CR/LF を含む control character は実行時に拒否し、`--http-headers` からの `Content-Type` 指定も予約 header として拒否する。 |
| `--comfyui-api-raw-response` | `false` | `comfyui request` 専用。成功した HTTP response body を標準出力へ byte 列のまま書き、末尾改行を追加しない。空 body なら出力は空。非 2xx は通常の HTTP error 判定となり body を raw 出力しない。未指定時は response body をテキスト出力し末尾に改行を追加する。 |
| `--comfyui-prompt-id` | `""` | `comfyui history-item`、`job`、`job-cancel` 専用の resource ID。history route は `/history/{id}`、job route は `/api/jobs/{id}`、cancel は `/api/jobs/{id}/cancel` に使う。3 action で必須。path segment として URL encode し、ドット成分・backslash・制御文字を拒否する。 |
| `--comfyui-user-id` | `""` | `comfyui` command の optional user ID。空なら header を送らず、非空なら ASCII letters/digits、`-`、`_` のみを受け付け、`comfy-user` header に設定する。HTTP action（upload-image/mask を含む）と `events` / `websocket` handshake に適用する。`generate --backend comfyui` には登録しない。 |
| `--comfyui-setting-id` | `""` | `comfyui settings-get` / `settings-set` 専用の任意 selector。非空なら `/settings/{id}` の単一 URL path segment として encode する。空の `settings-get` は `/settings` で全設定を取得し、空の `settings-set` は object JSON を `/settings` に POST して merge する。ID 指定時の `settings-set` は `--comfyui-api-options` の任意 JSON 値を `/settings/{id}` に POST する。ID の形式検証はしない。 |
| `--comfyui-subgraph-id` | `""` | `comfyui subgraph` 専用で必須の global subgraph ID。値の形式検証はせず、`/global_subgraphs/{id}` の単一 URL path segment として encode する。 |
| `--comfyui-userdata-path` | `""` | `userdata-get` / `userdata-put` / `userdata-delete` / `userdata-move` 専用で必須の remote path。`--path-base` を使うローカルファイル path ではない。slash 区切りの相対 path を受け付け、空 segment、`.` / `..` segment、先頭 slash/backslash、backslash、colon、percent、ASCII 制御文字を拒否する。階層全体を1つの URL segment として encode する。`userdata-put` のローカル入力は別 option `--comfyui-upload-file` で指定する。 |
| `--comfyui-userdata-destination` | `""` | `comfyui userdata-move` 専用で必須。source と同じ remote 相対 path 規則を使い、空 segment、`.` / `..` segment、先頭 slash/backslash、backslash、colon、percent、ASCII 制御文字を拒否する。階層は1つの URL segment として encode する。ローカル path 解決には使わない。 |
| `--comfyui-template-path` | `""` | `comfyui template-file` 専用で必須の ComfyUI server 上の `module/relative-file` selector。ローカル file ではなく `--path-base` も使わない。slash 区切りの相対 path を受け付け、空値、先頭 slash/backslash、backslash、colon、percent、空/`.`/`..` segment を request 前に拒否する。各 segment を URL encode して `GET /api/workflow_templates/{module}/{relative-file}` に使い、response body を text として stdout に出力して改行する。 |
| `--comfyui-node-class` | `""` | `comfyui object-info` 専用の optional selector。未指定または空の場合は全 node class を取得する。非空値は単一 URL path segment として encode し、dot segment、backslash、ASCII 制御文字を拒否する。 |
| `--comfyui-model-folder` | `""` | `comfyui models-folder`、`models-experimental-folder`、`model-preview` で必須。`models-folder` は slash を含む値を1つの route segment として encode し、nested folder を扱う。dot segment、backslash、U+0000–U+001F / U+007F は拒否する。experimental folder と preview は単一安全 segment のみ許し、slash も拒否する。 |
| `--comfyui-model-path-index` | `""` | `comfyui model-preview` 専用で必須。ASCII digits のみからなる非負の10進文字列を受け付け、そのまま route segment に使う。整数へ変換しないため先頭ゼロを保持し、数値上限は設けない。 |
| `--comfyui-model-file` | `""` | `comfyui model-preview` 専用で必須。ComfyUI server 上の相対 model file path を slash 区切りで指定する。empty、absolute、backslash、ASCII control、empty/`.`/`..` segment を拒否し、各 path segment を URL encode する。local file や `--path-base` は参照しない。 |
| `--comfyui-metadata-folder` | `""` | `comfyui view-metadata` 専用で必須。値は `/view_metadata/{folder}` の1 route segment として URL encode する。empty、`..` を含む値、slash、backslash は request 前に拒否する。`--comfyui-api-options` では非空文字列の `filename` だけを指定できる。 |
| `--comfyui-asset-id` | `comfyui asset-get`, `asset-content`, `asset-update`, `asset-delete`, `asset-tags-add`, `asset-tags-remove` | 6 action で必須。Asset API の36文字、ハイフン区切り、16進 UUID 形式を指定する。文字の大小は許容し、route 構築前に形式を検証する。UUID version/variant bit は検証しない。 |
| `--comfyui-asset-hash` | `comfyui asset-hash-exists` | この action で必須。空 default。入力の前後 whitespace を除去し、大文字小文字を無視して `blake3:` と64桁 hexadecimal digest を検証した後、小文字化した値を `HEAD /api/assets/hash/{hash}` に使う。HTTP 200 は exists=true、空の404は exists=false に変換し、それ以外の status または404 bodyは error にする。 |
| `--comfyui-task-id` | `comfyui asset-export-status` | この action 専用で必須の Asset Export task ID。36文字のハイフン区切り hexadecimal UUID を受け付け、大文字小文字を許容する。version/variant bit は検証せず、値を正規化せず `/api/tasks/{id}` の route に使う。runtime adapter は request 前に形式を検証する。 |
| `--comfyui-export-name` | `comfyui asset-export-url`, `asset-export-download` | 両 action で必須の server-side export filename。basename 部分は ASCII 英数字、`_`、`-` の1文字以上で、extension は小文字の `.zip` 固定。slash、percent、空白、`.` のみの basename、別 extension は runtime adapter が送信前に拒否する。`asset-export-url` は `/api/assets/exports/{name}` から viewer URL JSON を取得し、`asset-export-download` は `/api/view?filename={name}&type=temp&subfolder=exports` から ZIP bytes を取得する。ローカル path や `--path-base` には使わない。 |
| `--comfyui-upload-file` | `""` | `comfyui upload-image` / `upload-mask` / `asset-upload` / `userdata-put` 専用のローカルファイル。相対 path は `--path-base` で解決し、binary mode で読む。`upload-image`、`upload-mask`、`userdata-put` では必須。`asset-upload` では file と `--comfyui-api-options hash` の少なくとも一方が必要で、hash-only はローカルファイルを読まない。image/mask と asset upload は multipart、userdata-put は raw binary body (`application/octet-stream`) を送信する。 |
| `--comfyui-client-id` | `""` | `comfyui events` 専用の optional WebSocket client ID。空なら `clientId` query を付けない。非空は形式検証・正規化せず、URL-encode して `/ws` または `/api/ws` の `clientId` query value にする。route prefix は `--comfyui-api-prefix` に従う。 |
| `--comfyui-event-count` | `0` | `comfyui events` 専用の WebSocket message 上限。0 は無制限、正の signed int は最大件数で、text/binary message を各1件として数え、到達時に接続を終了する。負値と `int` 範囲外は拒否する。 |
| `--comfyui-api-websocket-send` | — | `comfyui websocket` handshake 後に送る JSON object text frame。1回の指定で複数 frame を渡せ、各値は実行時に JSON object として検証する。JSON text は unescape せずそのまま保持・送信する。 |
| `--comfyui-api-websocket-send-binary-file` | — | `comfyui websocket` 専用。複数 file を指定でき、相対 path は `--path-base` 基準で解決する。各 file を binary mode で全読込し、byte を変更せず binary frame として送る。全 text frames の後に指定順で送信する。読み込み失敗時は handshake を開始せずエラーにする。 |
| `--comfyui-api-websocket-receive-count` | `0` | `comfyui websocket` 専用の受信 frame 上限。未指定の `0`、負数、signed `int` に収まらない値は拒否し、正数を必須とする。上限に達すると正常終了し、peer が先に close した場合も受信を終了して正常終了する。 |
| `--comfyui-api-websocket-token` | `""` | `comfyui websocket` 専用。空値なら `token` query parameter を追加・置換しない。非空値は URL encode して `token` query parameter に設定し、他の既存 query を保持する。既存の `token` parameter がある場合は指定値に置き換える。 |
| `--comfyui-prompt` | — | `generate --backend comfyui` に渡す inline workflow JSON。既定・escape の扱い・file fallback は上記 ComfyUI option table を参照。 |
| `--comfyui-prompt-file` | — | inline prompt が空の場合に読む ComfyUI workflow JSON file。path 解決と既定値は上記 ComfyUI option table を参照。 |
| `--comfyui-output-directory` | — | ComfyUI 生成物の出力先 directory。既定値、相対 path、macro、保存 filename の扱いは上記 ComfyUI option table を参照。 |
| `--comfyui-upload-images` | — | ComfyUI workflow 用画像を `macro_name=local_path` mapping で指定する。複数指定、path 解決、upload と workflow macro 展開の順序は上記 ComfyUI option table を参照。 |
| `--comfyui-preserve-subdirectories` | — | ComfyUI が返す server-side subfolder を local output path に保持する boolean option。既定値と安全性検証は上記 ComfyUI option table を参照。 |

`--stable-diffusion-webui-seed-resize-from-height/w` は txt2img と img2img の sampling noise source dimensions です。両方の effective value が正数の場合に AUTOMATIC1111 は各寸法を8で整数除算した latent noise を中央 crop/pad して適用します。これは main seed noise と、variation seed blending 時の subseed noise に作用します。img2img だけに異なる寸法を使う場合は専用 height/width option を指定し、専用値 `-1` は対応する共通値を引き継ぎます。Hermit は pair・値域・8刻みを検証しません。画像生成のステップ数オプション名は `--stable-diffusion-webui-steps` です。
パス区切りは `/` を使用します。相対パスは `--path-base` を基準にします。拡張子の補完・置換は option と operation ごとに異なり、各 option の説明に従います。例えば `--prompt-file` の既定名 `prompt` は `prompt.txt` になり、画像・音声・動画の出力は response format に応じた拡張子が付く場合があります。テキスト入力 file は文字コード変換や UTF-8 BOM の除去を行わないため、prompt file は UTF-8（BOM なし）で保存してください。出力先の親ディレクトリは自動作成されます。

### JSON 入力とオフライン確認

`--request-json <JSON>` は操作固有の JSON を指定します。同じ操作で `--request-json-file <path>` により UTF-8 JSON ファイルを指定できます。値 `-` は標準入力を読みます。相対 path は `--path-base` を基準にします。inline と file は排他的です。raw bytes を扱う `--request-body-file` とは併用できません。JSON 入力は最大16 MiB、入れ子は128階層までで、同一 object 内の重複キーを拒否します。ファイル名を inline JSON として自動解釈しません。backend-api の raw body file は JSON 検査を行わず、そのまま送信します。

OpenAI 互換 completion の stream では `stream` と `stream_options` を確認するため、raw body file を使う場合も JSON の重複キーと128階層を超える入れ子を拒否します。検証に成功した raw body は元の byte 列で送信します。

`--embedding-options`、`--tokenize-json`、`--model-action-json`、`--ollama-model-info-json` も JSON 入力と同じサイズ、深さ、重複キー、整数範囲の検証を受けます。JSON 内の NUL は `\u0000` としてエスケープしてください。型と必須 field は操作ごとの規則に従います。

`--request-merge-patch <JSON>` は object に JSON Merge Patch を適用します。null は該当キーを削除し、配列は全体を置換します。続いて繰り返し指定した `--request-set '/path=<JSON>'` を順に適用します。JSON Pointer の親は存在する必要があります。配列では既存の要素だけを変更できます。最後に操作が対応する明示的な typed option が適用されます。省略した typed option は JSON の値を上書きしません。予約 field と操作固有の競合は各操作の規則に従います。編集の構文エラーには入力値を含めず、段階と編集番号を表示します。

`--request-inspect validate|preview|schema|template` は操作の引数を解析した後、通信せず結果を stdout に出します。validate は JSON 入力の構文と編集を確認します。preview は値とキー名を表示せず JSON の型、要素数、入力元の種類を示します。schema は入力で観測した object のキーと型から JSON Schema を生成します。template はキーを維持し、値を空文字、0、false、空配列または null に置き換えます。schema と template はキー名を出力するため、機密キーを含む入力では出力の取り扱いに注意してください。通常の入力確認では backend の実行時契約を検証しません。wire は対応操作の typed option 適用後に request を構築します。

wire は request 本文や header の値を表示せず、サイズ、認証の有無、固定 option の由来を示します。embeddings、tokenize encode/decode、backend-api request/stream、models 管理の対応操作で JSON object を構築した場合、`known_field_types` に既知の固定 field の型だけを含めます。models 管理は Ollama の create/copy/delete/pull/push、LM Studio の load/unload/download/download-status、llama.cpp の load/unload に対応します。inspect は管理要求を送信しません。省略された field の server 側既定値は推定しません。

llama.cpp の tokenize 応答は `with_pieces` に応じて整数 ID または `id` と `piece` を持つ object の配列を検証します。piece は文字列または 0〜255 の byte 配列です。detokenize は文字列 `content` を要求します。

JSON 整数は符号付きまたは符号なし64 bit の範囲を受け付けます。小数・指数表記は有限の倍精度浮動小数点数として扱います。JSON object の未知 field は操作ごとの adapter が許可する範囲で保持または拒否します。追加 fields 専用の `--embedding-options`、`--tokenize-json`、`--model-action-json` は同一 object 内の重複キーを拒否し、入れ子は128階層までです。各操作固有の予約 field 検証も適用します。生成・会話・画像・音声・動画の構造化 adapter と管理操作の JSON 検査も重複キーと128階層を超える入れ子を拒否します。raw body として転送する入力は各操作の raw body 規則に従います。

wire の `field_sources` は対応する既知の top-level field について CLI・INI・request JSON の明示元を示します。出所を確定できない field と入れ子の field は省略します。値や任意の JSON key は出力しません。

`generate --request-inspect sources` は通信せず、生成入力の種類と設定元を JSON で表示します。inline が空の場合は既存の file 選択規則に従い、`input_sources` に `inline` または `file` と `cli`、`ini`、`default` を示します。prompt file 自体は読みません。設定と指定された JSON 入力は通常の解析対象です。

テキスト生成では `common_option_sources` に共通 option の明示元を示します。CLI・INI の明示値を優先し、対応する request JSON field があれば `request-json`、どちらもなければ `unspecified` と表示します。省略時の実際の送信値や server 既定値は推定しません。値、file path、prompt は出力しません。

command を指定した `--help` は選択した scope の option を表示します。generate の help は登録 scope に基づく共通 option の backend 対応表も表示します。mode による追加制約は各 option の説明に従います。適用外 option の診断は登録済みの名前と help の案内を表示し、未知の入力文字列は表示しません。

### テキスト生成オプション

共通の task option と Text Generation Web UI / KoboldCpp で共有する sampler option は次の通りです。backend固有の追加samplerや停止文字列の出力制御は `--text-generation-webui-*` / `--koboldcpp-*` に残ります。

OpenAI-compatible `completions create` / `chat-completions create` で `--stop-sequence` を使う場合、指定できるのは最大4件です。`request-json` 内の `stop` field や Messages/native API の停止文字列にはこのCLI optionの件数制限を適用しません。

| オプション | 既定値・動作 |
| --- | --- |
| `--prompt` | 空。CLI/INI の escape sequence を unescape する。非空なら `--prompt-file` より優先する |
| `--prompt-file` | `prompt`。inline `--prompt` が空のとき読む。extensionless の既定 path は `prompt.txt` に解決する |
| `--output-file` | `output`。`generate` のテキスト結果は追記する。images generate/edit/upscale、videos create-sync/stream-output/content/depth/bodies、speech create/batch/stream、vLLM audio generate、KoboldCpp music generate は結果を保存する。binary output の suffix 処理は operation ごとに異なる。`ComplementExtension` を使う通常の単一 output は format extension を extensionless path に補完し、明示 suffix を保持する。vLLM multi-image/ZIP、KoboldCpp upscale、vLLM speech batch は response format に合わせ suffix を置換する。batch/複数 segment は出力名へ連番を付ける。`videos stream-output` は最初の byte-length 整合済み binary chunk を受信してから出力を truncate し、その後 fMP4 chunk を逐次追記する。 |
| `--video-output-controls-file` | 空。省略時は session.start のみを送る。指定時は event type ごとの schema を検証し、`video.start` からの `at` 秒で送信する。予定時刻は実際の player 状態に追従しない。 |
| `--chat-file` | 空。空の場合は日時と UUID を含むチャット JSON ファイル名を自動生成 |
| `--generation-prefix`, `--generation-suffix` | 空 |
| `--input-image` | 空。Chat Completions で画像を送信 |
| `--input-audio`, `--input-video` | どちらも空。`--input-audio` は `generate --backend koboldcpp\|llama-cpp\|ollama\|vllm`、`--input-video` は llama.cpp / vLLM の Chat Completions と vLLM `videos segment\|depth\|bodies` で使う。各 backend の wire schema に変換し、vLLM video analysis は file を multipart 送信する。 |
| `--backend-host`, `--backend-port` | Host は `localhost`。port の option schema default は `5000` だが、未指定時は command/backend の標準 port に置き換える。CLI/INI で明示した port が優先される。各 backend の既定 port は本書の該当 command/backend 記述に従う。 |
| `--api-key` | 空。対応 operation に credential を送り、方式と適用範囲は各 command の説明に従う。 |
| `--text-generation-webui-admin-key` | 空。Text Generation Web UI の `models list\|load\|unload` と `loras list\|load\|unload` では `--api-key` に fallback |
| `--completions-target` | `text-generation-webui` / LM Studio / llama.cpp / vLLM: `/v1/completions`; `koboldcpp`: `/api/v1/generate`; Ollama: `/api/generate` default, `/v1/completions` for OpenAI-compatible completion requests |
| `--token-count-target` | `text-generation-webui`: `/v1/internal/token-count`; `koboldcpp`: `/api/extra/tokencount`; OpenAI-compatible: `/v1/completions`; Ollama: `/api/generate` |
| `--chat-completions-target` | `text-generation-webui` / `koboldcpp` / LM Studio / llama.cpp / vLLM: `/v1/chat/completions`; LM Studio 0.3.6+ REST v0: `/api/v0/chat/completions` に override 可; Ollama: `/api/chat` default, `/v1/chat/completions` for OpenAI-compatible chat |
| `--generation-mode` | `generate` の6 text backend で有効。既定 `completions`。`completions` は completion pipeline、`chat-completions` は chat message pipeline を選ぶ。値そのものは共通 request field として送信せず、各 backend adapter が対応する route と body schema を構成する。typed create command は command 自体が operation を選ぶため本 option を使わない。 |
| `--min-completion-tokens` | `256`。初期 prompt と generation prefix の token 数からの追加量を backend に照会し、閾値到達後は次の request 前に終了。明示値は0以上。 |
| `--max-completion-iterations` | `5`。1回の CLI 実行内で送る completion generation request 数の上限。明示値は0以上。0では generation request を送らず、token-count preflight のみ行う。chat-completions での明示指定と負数は拒否。 |
| `--strip-section-start`, `--strip-section-end` | 各空文字。両方が非空の場合、response の各 start marker からその直後にある end marker まで（両 marker を含む）を除去する。対応する end marker がない start marker とその後の本文は保持する。Completions/chat-completions の表示結果と chat history に適用する。 |

Completions のプロンプトは、テンプレート展開と generation prefix の追加後にトークン数を問い合わせます。残りコンテキストと backend の最大生成数を考慮して生成し、応答を次の要求の末尾に加えて継続します。`Completions()` が generation suffix を追加し、ファイル出力側では追加しません。通常の `text-generation-webui` / `koboldcpp` 出力と `generate()` / `summarize()` macro で suffix は一度だけ付加されます。

Chat Completions はプロンプトを user message として追加し、必要に応じて画像、音声、動画を typed content part として含めます。KoboldCpp、llama.cpp、Ollama は base64 `input_audio.data`、vLLM は `input_audio` に format を設定します。Ollama は audio input に OpenAI-compatible `/v1/chat/completions` を選びます。video は llama.cpp の `input_video.data` と vLLM の MIME type 付き `video_url.url` に変換します。応答後に assistant message を追加し、messages JSON をチャットファイルに保存します。既存チャットファイルが読めない場合は空の会話から開始します。プロンプトにはサーバー側のチャットテンプレートを使うための本文を渡します。

### 画像・音声・ComfyUI

- `stable-diffusion-webui` は `--stable-diffusion-webui-*` で指定した txt2img または img2img パラメーターを JSON API に送り、画像をバイナリ保存します。主な設定は host `localhost`、port `7860`、mode `txt2img`、output `{{datetime}}.png` です。
- `style-bert-vits2` は `--style-bert-vits2-*` で指定したテキスト、モデル、話者、言語等を Style-Bert-VITS2 API に送り、音声をバイナリ保存します。既定の port は `5000`、voice target は `/voice`、audio retrieval target は `/tools/get_audio`、出力名は `{{datetime}}.wav` です。モデル名は非空なら model ID より優先し、話者名も非空なら speaker ID より優先します。name が空の場合は既定 ID `0` を使用します。ID は0以上に限定され、負数はCLI/INIで拒否します。`--style-bert-vits2-audio-path` を指定すると、音声合成を行わず server-side WAV を取得します。Editor synthesis は出力 path を解決する直前に date/time builtin を設定し、既定 filename の datetime macro を展開します。`generate`、typed Editor 操作、`models editor-list` は `--http-headers` で追加 header を指定できます。
- `comfyui` は `--comfyui-*` で指定した ComfyUI prompt JSON を送信します。`--http-headers` で追加した header は prompt、history、画像 upload/download と ComfyUI HTTP/WebSocket API operation に送信されます。`--comfyui-user-id` は `comfy-user` header として HTTP および WebSocket session に送ります。既定 host は `localhost`、port は `8188`、target は `/prompt`。画像のアップロード指定、サーバー側サブディレクトリ保持も設定できます。
- 各 mode の prompt/text の直接指定が空の場合、対応するファイルから読み込みます。`stable-diffusion-webui` の正負 prompt と `style-bert-vits2` の text は送信前にマクロ展開されます。

wire は対応操作の typed option 適用後の request を通信せず構築し、本文の byte 数、JSON 型と要素数、header 数、認証設定の有無を出力します。認証設定の有無は Authorization、X-API-Key、API-Key header を大小文字を区別せず判定します。本文、header 値、接続先は出力しません。非対応操作では終了状態2になります。

追加 HTTP header は名前を大文字小文字を区別せず照合します。同名の重複や、`--api-key` で設定した Authorization と追加 Authorization の併用は拒否します。API key を指定しない場合は追加 Authorization を使用できます。

### KoboldCpp music prepare

`music prepare` の `--request-json` は空でない JSON object を指定します。`caption`、`lyrics` は文字列、`bpm`、`duration` は数値、`seed` は整数です。`musicfamily` は `acestep` または `yue2`、`response_format` は `wav` または `mp3` を受け付けます。既知の field は上流 OpenAPI の型を検査し、追加 field も送信します。応答は JSON plan です。利用には server 側の音楽モデルが必要です。

`music generate` も JSON plan の既知 field を検査します。`inference_steps` は生成では数値、準備では整数です。生成結果は要求形式の media type と WAV または MP3 の先頭 signature を確認して binary として保存します。準備応答の既知 field の型が不正な場合は backend 応答エラーになります。

## マクロ言語

マクロは `{{...}}` で囲みます。文字列中に変数 `{{name}}`、関数 `{{function(arg, ...)}}` を記述できます。各ファイル内容とファイルパス等、コード上で展開を呼び出す箇所で評価されます。`--macros-enabled`（INI key も同名）は既定 true で、false にすると共通展開器は入力文字列をそのまま返し、placeholder 内の式や関数を評価しません。式は Boost.Spirit Qi の AST と visitor で解析・評価され、最大再帰深度は 32 です。placeholder は式のみを受け付けます。制御構文と statement parser の実験経路は廃止され、再有効化可能な AST・rule・visitor は残していません。

### サポート範囲

| 機能 | 状態 | 記法・備考 |
| --- | --- | --- |
| マクロ展開 | 対応 | `{{ expression }}`。通常のテキスト中に複数記述可能 |
| マクロ変数参照 | 対応 | `{{name}}` |
| 組み込み関数呼び出し | 対応 | `{{function(arg1, arg2)}}` |
| リテラル | 対応 | bool、整数、浮動小数点数、文字、文字列 |
| 代入・複合代入・前置/後置増減 | 無効 | placeholder 式では使用不可 |
| 比較・算術・論理式 | 対応 | 比較、シフト、四則演算、ビット演算、論理演算、条件式 |
| 式の連結 | 対応 | カンマ区切りの式列。評価結果は最後の式 |
| 式 | 対応 | 評価結果を文字列化して placeholder の展開結果にする |
| ステートメント | 廃止 | parser、AST、evaluator の実験経路を削除 |
| `if`／`else`／`while`／`for` 等の制御構文 | 廃止 | macro grammar では解析・評価されない。式内 `?:` 条件演算子は維持 |
| ポインター・参照 | 未対応 | マクロ言語の値型に含まれない |

公開placeholderは式だけを受け付け、式の結果を文字列展開します。statement syntax、制御構文、代入演算子、前置/後置の増減演算子はparseできません。`if`、`else`、`while` は予約語ではなく識別子として利用できます。

### 基本構文

```ebnf
placeholder            = "{{", expression, "}}" ;
expression             = conditional-expression, { ",", conditional-expression } ;
conditional-expression = logical-or-expression
                        | logical-or-expression, "?", expression, ":", conditional-expression ;
logical-or-expression  = logical-and-expression, { "||", logical-and-expression } ;
logical-and-expression = bitwise-or-expression, { "&&", bitwise-or-expression } ;
bitwise-or-expression  = bitwise-xor-expression, { "|", bitwise-xor-expression } ;
bitwise-xor-expression = bitwise-and-expression, { "^", bitwise-and-expression } ;
bitwise-and-expression = equality-expression, { "&", equality-expression } ;
equality-expression    = relational-expression, { ("==" | "!="), relational-expression } ;
relational-expression  = shift-expression, { ("<" | ">" | "<=" | ">="), shift-expression } ;
shift-expression       = additive-expression, { ("<<" | ">>"), additive-expression } ;
additive-expression    = multiplicative-expression, { ("+" | "-"), multiplicative-expression } ;
multiplicative-expression = unary-expression, { ("*" | "/" | "%"), unary-expression } ;
unary-expression       = ("+" | "-" | "!" | "~"), unary-expression
                        | primary-expression ;
primary-expression     = literal
                        | name, [ "(", [ argument-list ], ")" ]
                        | "(", expression, ")" ;
argument-list          = conditional-expression, { ",", conditional-expression } ;
literal                = boolean | integer | floating-point | character | string ;
name                   = identifier ;
```

この EBNF は公開式構文を示します。引数リスト内のカンマは引数を区切り、placeholder 本文や括弧内の式にあるカンマは式列として評価します。statement grammar はありません。

空白は構文上の区切りとして扱われます。文字列リテラルは `"..."`、文字リテラルは `'...'` で記述し、エスケープを使用できます。式の評価結果は文字列化して展開します。制御構文は使用できません。`if`、`else`、`while` は通常の識別子ですが、`true`、`false` は boolean literal です。

変数の値は bool, int, char, double, string です。`context::erase` は現在のスコープの値を消去し、親スコープに同名値があればそれを再び参照します。

公開placeholderからの変数代入は無効です。`--variable` で起動時に `key=value` を渡せます。

分割は最初の `=` で行い、後続定義は同じ key の値を置き換えます。`=` を含まない定義は警告して無視し、空の key は無視します。

CLI/INI の定義は runtime context に登録され、shared macro expander を使う入力 consumer（設定対象 path、対応する生成入力など）で参照できます。ただし `--logging-file` は user variable 登録前に初期化されるため、この path からは参照できません。

runtime builtin は、その実行経路が値を設定するときだけ同名の user variable を上書きします。`generate` の反復 loop は `stdin` を開始前に、`iteration` と date/time を反復ごとに設定します。

loop 前に終了する one-shot API command は原則これらの runtime 値を設定しませんが、Style-Bert-VITS2 Editor synthesis は出力 filename の解決直前に date/time を設定します。マクロ評価でエラーが発生した場合、そのマクロ全体を空文字にし警告を記録します。

組み込み `file` は設定に基づいてテキストファイルを読み込みます。ファイルが読めない場合は macro error となり、該当 placeholder は空文字へ置き換わり warning が記録されます。

使用可能な演算子:

- 比較: `==`, `!=`, `<`, `>`, `<=`, `>=`
- 二項: `<<`, `>>`, `+`, `-`, `*`, `/`, `%`, `|`, `^`, `&`
- 前置: `+`, `-`, `!`, `~`

ポインターや参照は提供しません。

### 組み込み変数

| 変数 | 内容 |
| --- | --- |
| `{{iteration}}` | 1 から始まる現在の反復番号 |
| `{{date}}` | ローカル日付 `yyyyMMdd` |
| `{{time}}` | ローカル時刻 `HHmmss` |
| `{{datetime}}` | ローカル日時 `yyyyMMddHHmmss` |
| `{{stdin}}` | 非対話入力時の標準入力全体。対話端末では空 |

### 組み込み関数

| 関数 | 仕様 |
| --- | --- |
| `int(value)` / `double(value)` / `char(value)` / `string(value)` | 引数1個をそれぞれ整数、浮動小数点数、文字、文字列へ変換する。引数が1個でない場合、または変換できない場合は macro error |
| `file(path)` | テキストファイル全体を読む |
| `head(text, max_tokens)` / `tail(text, max_tokens)` | 有効なテキスト LLM backend の tokenizer で数えた先頭 / 末尾トークン数に切り詰める |
| `head_and_tail(text, head_tokens, tail_tokens)` | 有効なテキスト LLM backend の tokenizer で数え、先頭と末尾を残し、中間を `...` にする |
| `json_escape(text)` | JSON 文字列の内容として使えるようエスケープ。引用符自体は追加しない |
| `get_env(key)` | 環境変数。未設定なら空文字 |
| `set_env(key, value)` | 引数は key と value のちょうど2つ。環境変数を設定し、空文字を返す。追加・不足引数は環境変更前に macro error |
| `generate(prompt)` | 引数は prompt ちょうど1つ。有効なテキスト LLM backend の Completions API でサブプロンプトを実行し、追加・不足引数は request 前に macro error |
| `summarize(prompt, target, max_tokens)` | 有効なテキスト LLM backend で `target` と `max_tokens` 変数をサブプロンプトに設定して生成し、結果を max_tokens 以下に切り詰める |
| `random(min?, max?)` | 整数乱数。既定範囲は 0 から UINT32_MAX |
| `choice(value, ...)` | 引数からランダムに一つ選ぶ |
| `root_path(path)`, `parent_path(path)`, `file_stem(path)`, `file_extension(path)` | パスの root、親、拡張子を除くファイル名、拡張子を返す |

組み込み macro 名はこの表にある名前だけを受け付けます。旧名は alias として受理しません。既存 prompt を移行する場合は `head_tail` → `head_and_tail`、`json_literal` → `json_escape`、`getenv` / `setenv` → `get_env` / `set_env`、`generated` / `summary` → `generate` / `summarize`、`root` / `parent` / `stem` / `extension` → `root_path` / `parent_path` / `file_stem` / `file_extension`、`N` → `iteration` に置き換えてください。

`head` / `tail` / `head_and_tail` は有効なテキスト LLM backend が提供する token count API に依存します。画像・音声などテキスト LLM を使わない backend の prompt でこれらを評価すると macro error になり、該当 placeholder は空文字へ置き換わって warning が記録されます。backend の確認は token count cache の参照より先に行うため、非 LLM backend では cache hit を含め token count API やネットワークを使用しません。LLM prompt の切り詰めも同 API を利用します。token count cache は最大 1000 件のプロセス内 LRU で、実行中に重複する token count 呼び出しを再利用します。プロセス終了時に破棄し、ファイルへ保存・復元しません。

`generate` / `summarize` は有効なテキスト LLM backend への追加 Completions request を行います。非 LLM backend の prompt で評価すると macro error になり、該当 placeholder は空文字へ置き換わって warning が記録されます。backend の確認を request/token-count 処理より先に行うため、HTTP executor、token-count cache、network は使いません。

## ファイルとログ

ログは `--logging-level` 以上の severity を記録します。`--logging-console` が有効なら error 未満の診断ログを標準エラーへ出力し、`--logging-file` が空でなければファイルにも追記します。例外による最終エラーは分類を付けて `--logging-console` の設定にかかわらず標準エラーへ一度表示します。例外本文は重複や機微情報の記録を避けるため log sink へ送りません。ログファイルを開けない場合は警告を標準エラーに表示し、その実行中は標準エラーへログを継続します。ログファイルのパスは `--variable` 登録前に初期化時の macro context で展開され、その後は同じファイルに書き続けます。ログには prompt、生成内容、HTTP request/response body、認証情報、利用者指定の変数名・値や path を記録しません。HTTP body や prompt の診断は byte 数だけを trace/debug log に記録します。例外表示と CLI validation error は分類・固定説明を使い、server error body、任意の例外 `what()`、macro 名、未解析入力をそのまま診断へ含めません。

`--output-file` を受け付ける operation は、その契約に従って結果をファイルへ保存します。テキスト生成結果は追記し、画像・音声・動画などのバイナリ結果は operation ごとの形式・命名規則で書き込みます。出力先の親ディレクトリは必要に応じて作成します。標準出力には生成テキストのほか、API response や raw bytes を返す operation の結果を出力します。診断ログは標準エラーへ分離します。

ログファイルへの書込みまたは flush が実行中に失敗した場合も警告を一度表示し、以降のログを標準エラーへ送ります。TCP の debug log は process 内の request 連番、処理段階、接続・応答の経過時間を含みます。接続先や本文は含みません。JSON 入力の構文エラーでは byte 位置、行、byte 単位の列を表示します。

`head` / `tail` / `head_and_tail` の token budget は非負整数で指定します。切り詰めは改行で区切った行を単位とし、採用した行の区切り改行は結果に含みません。backend の token count は整数かつ 0 以上で、Hermit の整数範囲内である必要があります。行ごとの計数の合計は、全文を一度に tokenize した結果と一致しない場合があります。

## URL の識別子

ComfyUI 生成は history を1秒間隔で照会します。`--network-request-timeout` は待機と HTTP 処理を含む履歴照会の期限にも適用します。期限到達、server の失敗、ファイルなしの完了で失敗します。生成を再送・取消しません。

OpenAI 互換モデル取得、LM Studio モデル取得・download status、Ollama account disconnect、vLLM-Omni video job、SageMaker LoRA unload、ComfyUI の設定・subgraph・job・history の識別子は URL segment として送信します。識別子中の予約文字は percent-encode します。空の必須 ID、`.` または `..` のパス成分、backslash、制御文字を含む ID は送信前に拒否します。省略可能な設定 ID の空値は一覧操作として扱います。

Gradio の upload 応答は入力ファイル数と一致する非空の path string を必要とします。制御文字、dot segment、外部 URL、network path を含む参照は後続の生成要求へ渡しません。modern call の `event_id` は一つの URL segment として送信し、ドット成分や制御文字を拒否します。upload 済み資源の暗黙の削除や生成要求の再送は行いません。

`--stable-diffusion-api-gradio-files` の入力 index は数値として一意である必要があります。`0` と `00` のように同じ index を指す指定は拒否します。

vLLM-Omni 画像生成の `response_format: "file"` で `n` が2以上の場合、ZIP のディレクトリ構造と指定画像形式の拡張子を持つ項目数を検査します。画像の展開・復号や CRC 検証は行いません。ZIP64 と分割 ZIP は受理しません。

vLLM Messages の `stop_sequences` は省略、null、または最大4件の文字列配列です。`cache_salt` は省略、null、または `@`、`/`、バックスラッシュ、NUL を含まない1〜128文字の文字列です。CLI・DLL・SDK は不正な値を送信前に拒否します。
vLLM Messages の `stream` は null も指定できます。null と省略は通常応答です。DLL で streaming を使う場合は `stream:true` と callback の両方を指定します。
vLLM Messages の message role は `user`、`assistant`、`system` を指定できます。`tool_addition` と `tool_removal` は `system` message 内で使用します。
Messages の SSE で tool 入力が `input_json_delta` に分割される場合、block 終了時に連結した内容を重複キーのない JSON object として検査します。tool 入力の累積上限は16 MiBです。
vLLM Messages で `tool_choice.type` に `tool` を指定した場合、応答に指定名の `tool_use` が含まれることを検査します。streaming では message_stop まで受信した時点で判定します。
vLLM の `messages count-tokens` は system role、custom tools、tool_choice、thinking、output_config、chat_template_kwargs を受け付けます。生成を行わないため `max_tokens` は必須ではなく、thinking の予算と生成上限の比較は行いません。
vLLM の custom tool は `name` と `input_schema` を指定します。`tool_choice.type` が `tool` の場合は `name` が必要です。`thinking.type` が `enabled` の場合、`budget_tokens` は1024以上で `max_tokens` 未満とします。`kv_transfer_params.do_remote_decode:true` の prefill では後者の制約を適用しません。

## エラーと終了状態

未処理の stream event が16 MiBの上限を超えた場合は runtime error として終了状態 `1` を返します。DLL では backend/runtime failure として返します。

標準出力への書込みまたは flush が失敗した場合は runtime error として終了状態 `1` を返し、
標準エラーへ診断を出します。stream 中の書込み失敗では受信処理を中断します。

成功と help は `0`、CLI usage/configuration error は `2`、処理中の既知の runtime error は `1`、予期しない例外と内部 logic error は `70` で終了します。CLI parse 中の option/configuration 変換例外は usage error として `2` に分類し、parse 中に発生した内部 logic error は `70` を維持します。未知 option の診断は識別に必要な option 名だけを表示し、無効な値や任意の例外本文は表示しません。例外表示は分類名と安全な固定説明で標準エラーへ一行で表示し、改行・制御文字は空白へ置き換えます。予期しない `std::exception` は本文を表示せず一般化します。長い例外表示は4096 byteで打ち切ります。例外本文は log sink へ記録しません。例外発生時の表示は logger 初期化前後を問わず行います。生成データ・通常の API response は従来どおり stdout または指定 output file に出力します。

backend が返した JSON、stream、binary の内容が操作の契約に適合しない場合は runtime error の終了状態 `1` になります。DLL は backend error を返します。利用者の request が送信前の入力条件に適合しない場合は CLI usage error `2` または DLL の invalid request を返します。

## 関連資料

導入と最初の操作は [チュートリアル](TUTORIAL.md) を参照してください。
