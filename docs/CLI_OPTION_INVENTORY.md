# CLI option inventory

`Hermit/cli/command_line_options.cpp` の登録宣言を整理した long option 台帳です。349件のうち348件は通常 long option、残る1件は `--help` です。直接の C++ Config member binding は288件です。登録 group、default expression、直接のC++ `Config` member binding と scope gate はsourceに基づいて記録します（例:公開backend `koboldcpp` の内部memberは `cfg.kc`）。binding欄の `notifier:` はoption notifierが更新する値、`consumer:` は `variables_map` などから後段が読む値です。INI parser は同じ scoped option description を `parse_config_file` に渡すため、INI key はlong option名と同じです。台帳の機械的な確認は、source・台帳・SPECIFICATION の option 名集合、台帳内の重複名、および直接 Config binding の option/member 対応を Windows では `./build.ps1 check-cli-option-inventory`、POSIX では `bash ./bootstrap-posix-toolchain.sh check-cli-option-inventory` で検証します。launcher が選択するプロジェクトの CMake を使い、`make` や `cmake` を直接呼びません。group・default・意味上の scope は ISS-038 の監査対象です。


## Backend ごとの網羅状況

網羅確認の進捗は [`ISSUES.md`](ISSUES.md) の ISS-038 を参照してください。この台帳が答えるのは「option がどの command/backend/action で CLI・INI に登録され、どの Config 値へ結び付くか」です。backend ごとの網羅監査では、以下の入口から option 行を絞り込み、実際の consumer・専用テスト・利用者向け仕様まで追います。登録条件だけを確認した段階は「網羅済み」と扱いません。

| Backend / 共通範囲 | 台帳で見る option | 実装・契約テストの確認先 | API operation の対応 | 網羅判定 |
| --- | --- | --- | --- | --- |
| Text Generation Web UI | `backend == "text-generation-webui"`、`--text-generation-webui-*`、共有 task option | `Hermit/cli/`、`Hermit/llm*`、`test/test_core.cpp`、`test/test_llm_backend.cpp` | [BACKEND_WEB_API_COVERAGE.md](BACKEND_WEB_API_COVERAGE.md) の Text Generation Web UI | 登録・INI scope、全 consumer の値変換、既定値、拒否条件、対応 test と SPECIFICATION/README の一致を確認して ISS-038 に記録 |
| KoboldCpp | `backend == "koboldcpp"`、`--koboldcpp-*`、`cfg.kc` binding、共有 task option | `Hermit/cli/`、`Hermit/llm*`、`test/test_core.cpp`、`test/test_llm_backend.cpp` | coverage 台帳の KoboldCpp (`KC-*`) | 同上。typed operation と `backend-api` の raw forwarding を区別 |
| LM Studio | `backend == "lm-studio"`、LM Studio 固有 option、共有 task option | `Hermit/cli/`、`Hermit/llm*`、`test/test_core.cpp`、`test/test_llm_backend.cpp` | coverage 台帳の LM Studio | 同上。REST v0、OpenAI-compatible、native operation の consumer を別々に確認 |
| llama.cpp | `backend == "llama-cpp"`、`--llama-cpp-*`、共有 task option | `Hermit/cli/`、`Hermit/llm*`、`test/test_core.cpp`、`test/test_llm_backend.cpp` | coverage 台帳の llama.cpp (`LCP-*`) | 同上。router/native API、固定 route/選択可能 route、server action の scope を区別 |
| vLLM | `backend == "vllm"`、`--vllm-*`、共有 task option | `Hermit/cli/`、`Hermit/llm*`、`test/test_core.cpp`、`test/test_llm_backend.cpp` | coverage 台帳の vLLM (`VLLM-*`) | 同上。vLLM と vLLM-Omni、および version/feature 依存 operation を区別 |
| Ollama | `backend == "ollama"`、`--ollama-*`、共有 task option | `Hermit/cli/`、`Hermit/llm*`、`test/test_core.cpp`、`test/test_llm_backend.cpp` | coverage 台帳の Ollama (`OLL-*`) | 同上。hosted/local、native/OpenAI-compatible、cloud/account 操作の scope と credential/body mapping を確認 |
| Stable Diffusion WebUI | `backend == "stable-diffusion-webui"`、`--stable-diffusion-webui-*`、image generation option | `Hermit/cli/`、`Hermit/stable_diffusion*`、`test/test_core.cpp`、`test/test_stable_diffusion_webui.cpp` | coverage 台帳の Stable Diffusion WebUI | 同上。txt2img/img2img/upscale、生成設定と共通画像設定を区別 |
| ComfyUI | `backend == "comfyui"`、`--comfyui-*`、workflow/image option | `Hermit/cli/`、`Hermit/cu*`、`test/test_core.cpp`、`test/test_cu.cpp` | coverage 台帳の ComfyUI | 同上。workflow input、upload/download、history、WebSocket 各 consumer を確認 |
| Style-Bert-VITS2 | `backend == "style-bert-vits2"`、`--style-bert-vits2-*`、Editor option | `Hermit/cli/`、`Hermit/sb*`、`test/test_core.cpp`、`test/test_sb.cpp` | coverage 台帳の Style-Bert-VITS2 | 同上。voice generation と Editor 操作を分離 |
| 共通 HTTP/API task | `backend` を含む共有 option と `http_headers_options` / `request_json_options` 等の scope gate | CLI parser、各 backend adapter、該当 module test | coverage 台帳の該当 backend operation | backend ごとに option が実 request に使われること、適用外の CLI/INI が拒否されることを確認 |

### LM Studio option consumer map

LM Studio に固有の `--lm-studio-*` option はなく、backend 固有の差分は endpoint、task、共有値の wire mapping で表す。`--backend lm-studio` は既定 port `1234` と OpenAI-compatible `TgParameters` serializer を選び、legacy REST v0 は対応 typed route の `--http-path` で選択する。

| Route / task | Options と consumer | 確認根拠 |
| --- | --- | --- |
| `generate` / OpenAI-compatible completions/chat | `--max-tokens`, `--temperature`, `--top-p`, `--seed`, `--stop-sequence`, `--frequency-penalty`, `--presence-penalty` は shared generation config から OpenAI body fields へ反映。provider-specific TG fields は LM Studio schema に登録しない | parser/request matrix `maps_shared_text_generation_options_across_backends`; generic OpenAI serializer tests; backend route defaults in `configures_lmstudio_legacy_rest_v0_model_info` vicinity |
| `generate` / REST v0 completions/chat | 同じ `TgParameters` OpenAI-compatible serializer を使い、`--http-path /api/v0/completions` または `/api/v0/chat/completions` が request target を選ぶ。model、max tokens、sampling、stop、penalties、seed が body に残る | `sends_lmstudio_legacy_rest_v0_completions_contract`, `sends_lmstudio_legacy_rest_v0_chat_completions_contract`; streaming route test `streams_lmstudio_rest_v0_completion_routes_with_openai_sse_validation` |
| Typed `native-chat create` | `--request-json` の session/input fields を基礎に、明示 `--model`, `--max-tokens`, `--temperature`, `--top-p` を adapter が request JSON へ適用。`--http-headers` は HTTP transport に渡る | parser `configures_lmstudio_native_chat_create`; adapter `sends_lmstudio_native_chat_request_and_validates_response` |
| Other typed API tasks | `--request-json` / `--model` は Responses, Anthropic Messages, Decisions, Jev System One, embeddings の各 endpoint builder が読む。`--http-path` は documented alias のある task のみ、`--http-headers` は登録された HTTP task のみ受け付ける | `docs/BACKEND_WEB_API_COVERAGE.md` LMS operation rows; corresponding `configures_*` parser cases and `sends_*` / streaming contract tests in `test/test_core.cpp` and `test/test_llm_backend.cpp` |
| Model management and catalog | `--model-action-json` は load/unload/download lifecycle fields、`--model` は show/download-status path identifiers、`--models-target` は list endpoint を選択する。`--http-headers` は認証 proxy 用に登録される | `configures_lmstudio_model_management_commands`, `routes_lmstudio_model_management_with_json_and_encoded_job_path`, `shows_lmstudio_model_through_legacy_rest_v0_endpoint`, `lists_lmstudio_models_through_openai_compatible_endpoint`, `lists_lmstudio_models_through_legacy_rest_v0_endpoint` |

2026-12-07 の audit は LM Studio の source registration と adapter consumers を OpenAI-compatible、REST v0、native v1、typed API、model management に分けて既存 contract cases と照合した。網羅判定は local request/parser contract までで、LM Studio server version 別の実行確認は coverage ledger に残る。

### llama.cpp provider option consumer map

llama.cpp 固有 option は全 command 共通ではなく、router server operation ごとの task option として登録される。

| Option 群 | 登録 scope | Consumer と値の扱い | parser / API contract test |
| --- | --- | --- | --- |
| Slot availability | `server slots` のみ: `--llama-cpp-fail-on-no-slot` | `GET /slots` に `fail_on_no_slot=true` を付け、available slot がない場合 server 側の 503 挙動を要求 | `configures_llama_cpp_slot_status`, `requests_llama_cpp_slots_with_fail_on_no_slot` |
| Slot cache selection | `slot-cache save|restore|erase`: `--llama-cpp-slot-id`。save/restore のみ `--llama-cpp-slot-cache-file` | slot ID は対象 slot、filename は server-side save/restore path。erase は file を必要としない | `configures_llama_cpp_slot_cache_actions`, `saves_restores_and_erases_llama_cpp_slot_prompt_cache` |
| Resumable stream identity | `completion create --backend llama-cpp` と `stream-session resume|cancel`: `--llama-cpp-conversation-id`。resume のみ `--llama-cpp-stream-offset` | native completion adapter は request JSON の `stream:true` と併用された conversation ID を `X-Conversation-Id` header に変換。resume/cancel では `conv_id` query 値。byte offset は resume の `from` query 値になり、lookup と cancel では受け付けない。lookup は `--request-json` の `conversation_ids` array を使う | parser `configures_llama_cpp_native_completion`, `configures_llama_cpp_stream_sessions`; adapter `creates_llama_cpp_native_completion_and_streams_sse`, `manages_llama_cpp_resumable_stream_sessions` |
| Realtime transcription | `speech realtime-transcribe --backend llama-cpp|vllm`: `--llama-cpp-realtime-sample-rate` | llama.cpp は PCM16 mono session の input sample rate が必須で 8000..192000 Hz。vLLM は16 kHz固定で、省略可能だが明示時は16000のみ受理 | `configures_llama_cpp_realtime_transcription`, `transcribes_pcm_with_llama_cpp_realtime_session` |

2026-12-07 source audit では各 option description の登録 gate を `cfg.llama_cpp` の runtime consumer、operation validation、parser/adapter tests へ照合した。README/SPECIFICATION/adapter が案内する native completion の `X-Conversation-Id` が scoped schema では指定不能だった mismatch を修正し、native completion に option を登録した。その他の対象外 action での provider option 登録はなく、accepted-but-unused option は確認範囲で見つからなかった。server 版ごとの slot/cache/resume/realtime support は live llama.cpp を使っていないため未検証。

### vLLM server option consumer map

この表は `server` command の typed server-control options を対象にする。vLLM-Omni の speech/duplex/video options は別 task schemas で、個別 option row と API operation coverage に記録する。

| Option 群 | 登録 action | Consumer と値の変換 | 確認根拠 |
| --- | --- | --- | --- |
| Pause / checkpoint / sleep | `pause`; `checkpoint-prepare`; `sleep` | mode を route query に反映。sleep は level/mode と `reset_connector` を query へ反映し、response の level を検証する | parser/schema `configures_vllm_server_version_and_metrics`; executor `gets_vllm_server_version_and_prometheus_metrics`; `ExceptionSafeMain.maps_vllm_checkpoint_mode_to_prepare_query` が checkpoint mode、`maps_vllm_pause_sleep_and_cache_release_options_to_queries` が pause mode と sleep level/mode/reset connector の CLI→loopback query mapping を確認 |
| Cache controls | `release-kv-cache` は connector reset のみ; `reset-prefix-cache` は running request と external cache flags | cache route query fields へ変換し、指定 flags をそれぞれ保持 | parser release/cache cases; executor server action case; `ExceptionSafeMain.maps_vllm_cache_reset_flags_to_query_parameters` が両 reset-prefix flag、`maps_vllm_pause_sleep_and_cache_release_options_to_queries` が release-cache reset connector の CLI→loopback query mapping を確認 |
| Profiling / Elastic EP / weight transfer / collective RPC / weight checker | 各々 `start-profile`, `scale-elastic-ep`, transfer action set, `collective-rpc`, `weight-checker` | JSON object を parse・action-specific validate し、documented route/method/body へ送る。transfer action ごとの必須 key を検証 | executor server action case; `routes_vllm_sagemaker_and_elastic_ep_operations`, `routes_vllm_weight_checker_actions`; parser `configures_vllm_server_version_and_metrics`; `ExceptionSafeMain.maps_vllm_profile_options_to_start_profile_body`, `maps_vllm_elastic_ep_options_to_scale_body`, `maps_vllm_weight_transfer_options_to_action_body`, `maps_vllm_weight_checker_options_to_checksum_contract`, `maps_vllm_collective_rpc_options_to_worker_request` が各 JSON option の CLI→loopback POST contract を確認 |
| Wake / abort / world size | `wake-up`; `abort-requests` / `abort-token-requests`; `world-size` | memory tags を繰り返し `tags` query に追加。request ID 群を JSON `request_ids` にする。`abort-requests` は ID 省略で全 request を対象にし、`abort-token-requests` は1件以上の ID が必須。world-size boolean を `include_dp` query にする | parser `configures_vllm_server_version_and_metrics`; executor server action case; `ExceptionSafeMain.maps_vllm_wake_up_tags_to_repeated_query_parameters` が wake-up mapping、`maps_vllm_abort_token_request_ids_and_api_key` が tokens-only route の IDs/body と Bearer auth、`maps_vllm_world_size_boolean_to_include_dp_query` が明示 false mapping を loopback で確認 |
| Readiness timeout | `health ready` のみ | positive finite seconds を `timeout_s` query にする。liveness `health check` はこの field を受け付けない | parser readiness timeout cases in `configures_vllm_server_version_and_metrics`; executor `checks_vllm_liveness_and_generation_readiness`; `ExceptionSafeMain.maps_vllm_readiness_timeout_to_health_query` が timeout と proxy header を CLI→loopback request で確認 |
| API credential / proxy headers | `--api-key`: `run`; `fault-tolerance-apply|status`; `omni-sleep|wake-up`; `abort-token-requests`. `--http-headers`: supported server actions | API key は protected route への Bearer authorization。`--http-headers` は configured reverse-proxy headers を追加する。通常の root-level server control action では `--api-key` を CLI/INI schema が拒否する | `scopes_vllm_server_api_key_to_guarded_routes`, injected auth/header contracts; `ExceptionSafeMain.sends_api_key_for_vllm_protected_server_action` が CLI→loopback fault-tolerance status request で Bearer と proxy headers の併用、および response validation を確認 |

2026-12-07 audit は source gate、`command_line_server.cpp` validation、`llm_server_api.cpp` route/body consumer、および既存 parser/injected executor cases を対応付けた。out-of-scope CLI と scoped INI rejection、reset connector の release-cache 例外も同 suite が確認する。`wake-up` の繰り返し tags、`abort-token-requests` の request IDs、world-size boolean、protected server action の Bearer credential、profile/Elastic EP/weight-transfer/weight-checker/collective-RPC JSON body、readiness timeout query、pause mode、sleep level/mode/reset connector、release-cache reset connector、cache reset flags、checkpoint prepare mode は CLI dispatcher から loopback HTTP request まで追加で検証済み。これは client contract coverage で、利用可能な action やモデルへの効果は vLLM server version/configuration に依存し live server では未検証。

### Ollama provider option consumer map

この表は Ollama 固有 option の登録 scope と HTTP consumer を対応付ける。生成 route/native と OpenAI-compatible の共通 option は前掲の backend operation coverage を参照する。

| Option 群 | 登録 scope | Consumer と値の変換 | 確認根拠 |
| --- | --- | --- | --- |
| Blob digest / account key | `blobs exists|create`; `account disconnect` | digest を blob route/body に渡す。account key は path segment として encode して disconnect route を構成する | `configures_ollama_blob_operations`, `checks_and_creates_ollama_blobs`; `configures_ollama_account_operations`, `disconnects_ollama_account_key_as_an_encoded_path_segment` |
| Cloud usage | `usage show` | range (`24h`, `7d`, `30d`)、scope (`self`, `team`)、group-by (`model`) を `/api/usage` query に変換し、grouped bucket を検証する | `configures_ollama_cloud_usage_and_balance`, `gets_ollama_cloud_usage_and_validates_grouped_buckets` |
| Hosted/local web | `web search|fetch` | target に応じた hosted/local route を選択。search は shared `--query` と max-results (1–10)、fetch は absolute HTTP(S) URL を渡す。hosted は API key を要求し local は拒否する | `configures_ollama_hosted_web_search_and_fetch`, `configures_proxy_headers_for_web_search_and_fetch`, `searches_and_fetches_ollama_hosted_web_content` |
| Running models / model info | `models running`; `models show` | running target を `/api/ps`、model-info target と JSON options を `/api/show` request に変換する | `command_line_models.cpp`, `llm_model_api.cpp`; Ollama parser/injected API cases と `ExceptionSafeMain.applies_ollama_model_info_options_to_cli_request` が model-info target、reserved model field 以外の追加 JSON field、headers を CLI→loopback HTTP で確認 |
| Model lifecycle target | `models pull|push` | action target を pull/push API に渡す。create/copy/delete/pull/push の action body は共有 `--model-action-json` を使用 | `configures_ollama_model_lifecycle_commands`, `routes_ollama_model_lifecycle_actions_with_exact_methods_and_bodies`, `validates_ollama_model_lifecycle_status_records` |

2026-12-07 source audit は Ollama option の backend/command/action registration gate を cloud・web・blob・account・model API consumer と既存 parser/injected tests に照合した。確認範囲で accepted-but-unused の Ollama 固有 option は見つからなかった。KoboldCpp adapter も内部では `/api/ps` と `/api/show` の既定 route を使うが、この Ollama 固有 override option は Ollama backend の schema に限定される。hosted/local service の実稼働可否や server version 差は live service なしでは未検証。

### ComfyUI option の consumer map

| Option 群 | Canonical options | Consumer と action scope | 確認根拠 |
| --- | --- | --- | --- |
| 接続・生成 | `--comfyui-host`, `--comfyui-port`, `--comfyui-prompt-target`, `--comfyui-prompt`, `--comfyui-prompt-file`, `--comfyui-output-directory`, `--comfyui-upload-images`, `--comfyui-preserve-subdirectories`, `--comfyui-upload-image-target` | `generate --backend comfyui` が workflow JSON を prompt route へ送り、upload macro を画像 upload API へ置換し、history から取得した image metadata と binary data を output directory へ保存する。upload target は generate image macro と `comfyui upload-image` で使う | `command_line.cpp` generation backend setup、`cu_generation.cpp` prompt/upload macro、`cu_output.cpp` storage/subdirectory。parser `configures_comfyui_queue_and_control_operations` と runtime `generate_and_output_injects_comfyui_http_and_binary_writer` / `generated_files_use_injected_storage_and_preserve_subdirectories`; `ExceptionSafeMain.generates_comfyui_workflow_from_cli_and_saves_output` が CLI workflow POST、history lookup、output GET、output-directory 保存を確認 |
| Generic HTTP | `--comfyui-api-method`, `--comfyui-api-path`, `--comfyui-api-body-file`, `--comfyui-api-content-type`, `--comfyui-api-options`, `--comfyui-api-raw-response` | `comfyui request` 専用。method allowlist、absolute local path、安全な path、body file と raw JSON の排他、Content-Type control character を parser/adapter が検証。raw response は標準出力の binary/body formatting を選ぶ | parser cases `configures_comfyui_queue_and_control_operations`; executor `forwards_custom_node_route_methods_and_raw_bodies`; `ExceptionSafeMain.sends_comfyui_custom_request_options_to_loopback` が CLI から PATCH route、body file、Content-Type、header、raw response を loopback fixture で確認。任意 custom-node route の実 server compatibility は未検証 |
| WebSocket | `--comfyui-api-path`, `--comfyui-api-websocket-send`, `--comfyui-api-websocket-send-binary-file`, `--comfyui-api-websocket-receive-count`, `--comfyui-api-websocket-token` | `comfyui websocket` は GET handshake 専用。text/binary frame の送信、positive receive count、path/token query、configured `comfy-user` header を transport に渡す。`comfyui events` は event count/client id を使う shared event session | parser regression に required count、HTTP body rejection、full option values。adapter tests `sends_and_receives_generic_websocket_frames`, `rejects_invalid_generic_websocket_path_headers_and_frames`, `routes_event_receive_through_shared_session_executor`; `ExceptionSafeMain.maps_comfyui_websocket_options_to_loopback_frames` が CLI handshake path/token/header、text と file-backed binary outgoing frames、2種の受信 frame と receive count を loopback で確認 |
| API route/user context | `--comfyui-api-prefix`, `--comfyui-user-id` | prefix `legacy|api` は typed/generic route または WebSocket route を選択。user ID は safe character validation 後 `comfy-user` header へ変換し、settings と event/generic WebSocket handshake に適用 | `selects_api_prefixed_route_aliases_without_double_prefixing`, `forwards_user_settings_operations_with_user_header` と WebSocket header regression; `ExceptionSafeMain.maps_comfyui_settings_options_to_api_route_and_user_header` が CLI settings mapping、`ExceptionSafeMain.maps_comfyui_event_options_to_loopback_session` が `api` prefix、client ID、event count、user/proxy header と session close を loopback で確認 |
| Typed resource selectors | `--comfyui-prompt-id`, `--comfyui-asset-id`, `--comfyui-asset-hash`, `--comfyui-task-id`, `--comfyui-export-name`, `--comfyui-node-class`, `--comfyui-model-folder`, `--comfyui-model-file`, `--comfyui-model-path-index`, `--comfyui-metadata-folder`, `--comfyui-setting-id`, `--comfyui-subgraph-id`, `--comfyui-template-path`, `--comfyui-userdata-path`, `--comfyui-userdata-destination`, `--comfyui-upload-file`, `--comfyui-event-count`, `--comfyui-client-id` | Canonical option table に記載した action predicate に限定。path/query segments、UUID/hash、model path/index、template file、upload body、event session 等へそれぞれ写像し、必須値・安全な path・値域を parser/adapter が検証 | `configures_comfyui_queue_and_control_operations` が action 群の必須/optional option を確認。`test/test_cu.cpp` が asset、model preview、template、userdata、upload、event execution contract を検証 |
| Typed API fields | `--comfyui-api-options` | JSON object は `queue-update`、`history`/`history-update`、user/userdata、asset、view/metadata、job、settings-set 等の action-specific schema へ変換する。固定 body/status operation は登録対象外。generic `request` では生 body として扱い、body file との同時指定を拒否 | source action predicate と `ManageApi` branch を照合。parser case が対応 action 群、`test/test_cu.cpp` が typed query/body validation を確認; settings-set の CLI body mapping は `ExceptionSafeMain.maps_comfyui_settings_options_to_api_route_and_user_header` が確認 |

2026-12-07 の scope/source audit では、ComfyUI 固有 option の登録条件を `cfg.cu` consumers と action handlers に対応付けた。調査範囲で accepted-but-unused action は見つからなかった。`configures_comfyui_queue_and_control_operations` は typed action 一覧の CLI mapping を検証するが、すべての action/option の INI scope と実 server 版の availability を一括で保証するものではない。generic request の method/path/body/header/raw-response は CLI-to-loopback まで確認済み。Live ComfyUI compatibility は未確認。

### 共通接続・認証・timeout option の consumer

| Option | 登録された範囲 | 実際の consumer / 変換 | 注意点 |
| --- | --- | --- | --- |
| `--backend-host`, `--backend-port` | `backend_host_port_command` の API backend operation | Text Generation Web UI、KoboldCpp、LM Studio、llama.cpp、vLLM、Ollama、Style-Bert-VITS2 Editor と `backend-api` の HTTP request builders が `cfg.backend_connection` を参照する。command/backend が選んだ既定 port は parser が反映する | Ollama hosted API は host に `https://` scheme を含める。Style-Bert-VITS2 `generate` は `cfg.sb.host/port` を使うため共通 option を登録しない。Style-Bert-VITS2 Editor と汎用 `backend-api` は共通接続 option を使う |
| `--api-key` | API key が有効な route/action のみ | 通常の HTTP/WS request は Bearer Authorization に変換する。Anthropic Messages は Text Generation Web UI / LM Studio で `x-api-key`、KoboldCpp / vLLM / llama.cpp / Ollama で Bearer を使う。vLLM-Omni `robot-policy session` は OpenPI protocol の `Api-Key` scheme を使う。Text Generation Web UI admin route と KoboldCpp Admin route は同じ key を fallback credential として読む箇所がある | route ごとに upstream 認証 middleware が異なるため、公開 route、未認証 alias、ローカル process 操作、typed Style-Bert-VITS2 operation 等は登録外または明示拒否。詳細 predicate は option 行を参照 |
| `--network-connect-timeout`, `--network-request-timeout` | `backend_connection_command` と vLLM `robot-policy session` | HTTP request transport の接続期限と応答期限、WebSocket handshake/frame transport の期限、Style-Bert-VITS2 typed request が `cfg.timeout_connect/request` を参照 | request timeout `0` は無制限。接続先 host/port の登録とは別 gate であり、Style-Bert-VITS2 generate でも timeout は有効 |

2026-12-07 scope correction: Style-Bert-VITS2 typed `generate` の共通 `--backend-host/--backend-port` は実装が消費しないのに登録されていたため除外。専用 `--style-bert-vits2-host/--style-bert-vits2-port` を使う parser regression を追加し、network timeout は受理・消費されることも同じ test で確認した。共通接続先は Editor と `backend-api` で維持する。

### HTTP header の transport consumer

`--http-headers` の登録範囲は前掲の option row を参照します。以下は共通 HTTP adapter を迂回する transport が header をどこで適用するかの対応表です。

| Transport / backend | Header consumer | 適用範囲と制約 |
| --- | --- | --- |
| Typed HTTP API | `internal::AddApiHeaders` → `public_api::AddHttpHeaders` | HTTP request を作る登録済み typed action の request builder が適用。HTTP executor regression は `test/test_llm_backend.cpp` と各 backend module tests にある |
| Direct TCP generation | `public_api::AddHttpHeaders(cfg.http_headers, Tcp::Request&)` in `llm.cpp` | Completion/chat-completion request と内部 token-count request の両方へ適用。TCP と HTTP executor の header assertions は generation regression にある |
| Stable Diffusion WebUI | TCP `AddHttpHeaders`; typed API の `ParseApiHeaders`; Gradio request config | generate の TCP/HTTP 経路、typed API/Gradio requests と WebSocket handshake に適用。transport-owned header は typed API parser が拒否 |
| ComfyUI HTTP/WebSocket | `AddComfyApiHeaders`; `ValidateComfyWebsocketHeaders` | typed/generic HTTP operation と WebSocket handshake に適用。Host、Content-Length、Transfer-Encoding、Connection、Content-Type、WebSocket upgrade headers 等は指定不可 |
| Style-Bert-VITS2 | `public_api::AddHttpHeaders` in `sb.cpp` | typed generate と Editor HTTP requests に適用。共通 API header validation を使う |
| vLLM-Omni WebSocket | request `http_headers` configuration と handshake `AddApiHeaders` | speech/video/duplex/OpenPI の接続 handshake に適用し、接続後の WebSocket message には再付与しない |

2026-12-07 source review では `http_headers_command` と共通/直接 transport consumers を照合した。special transport の適用箇所は上表に整理し、登録済み scope で header が落ちる差は確認範囲で見つからなかった。Live backend/proxy の挙動は未検証。

### `--model-action-json` lifecycle body mapping

| Backend / action | Consumer | Validation / regression evidence |
| --- | --- | --- |
| Ollama `models create|copy|delete|pull|push` | `ManageOllamaModel` が action ごとに `/api/create`, `/api/copy`, `/api/delete`, pull/push target と method/body を選択 | `command_line_models.cpp` の必須 body と排他検証。`configures_ollama_model_lifecycle_commands` と `routes_ollama_model_lifecycle_actions_with_exact_methods_and_bodies` |
| LM Studio `models load|unload|download|download-status` | `ManageLmstudioModel` が JSON fields を保持し、job ID は URL segment encode | action-specific JSON validation。`configures_lmstudio_model_management_commands`、`routes_lmstudio_model_management_with_json_and_encoded_job_path`、`rejects_invalid_lmstudio_model_management_options` |
| Text Generation Web UI `models load`, `loras load` | `ManageTgModel` / `ManageTgLoras` が admin API JSON body を構成。model load と LoRA load で body fields は別 schema | `loads_and_unloads_tg_models_with_admin_auth`、`loads_and_unloads_tg_loras_with_admin_auth` |
| vLLM `loras load|unload|sagemaker-load|sagemaker-unload` | `ManageVllmLora` が vLLM native または SageMaker endpoint format に JSON body/path を変換 | action/name/path/boolean fields を adapter で検証。`loads_and_unloads_vllm_lora_adapters` と `routes_vllm_sagemaker_lora_adapter_aliases` |
| llama.cpp router `models download`, `models delete` | download は JSON body、delete は `--model` path/query と任意 `sidecar` JSON を別々に構成 | download は `--model` と排他で body 必須、delete は `--model` 必須で sidecar schema を検証。`configures_llama_cpp_router_model_download_and_delete` と `downloads_and_deletes_llama_cpp_router_models` |
| KoboldCpp `models reload-config` | `ReloadKcConfig` が必須 config filename と任意 `baseconfig` JSON field を同じ POST body に統合 | parser は filename 必須。adapter は単一の非空 string `baseconfig` のみ許可。`reloads_koboldcpp_admin_config` |

今回の source predicate と consumer の照合では、登録された backend/action はいずれも JSON body reader/adapter に到達し、単独 lifecycle action で受理後未使用となる body option は見つからなかった。全 group に parser/adapter regression があることを確認したが、この pass では再実行していない。

### `--model` の共通 scope と backend 例外

`model_option_command` は、model を body field、query parameter、または WebSocket session 設定に反映する command/backend/action に限定する。text generation/conversation、model を必要とする embeddings、vLLM task/Omni、media generation、llama.cpp router 管理の詳細は同 option 行、vLLM-Omni、Embeddings 各節を参照する。

| Backend / operation | Scope 判定の根拠 |
| --- | --- |
| Text Generation Web UI `embeddings create` | `CreateEmbeddings` は backend 側で選択済みの model を使い、body に `model` を追加しない。このため `model_option_command` と schema から除外。 |
| KoboldCpp `loras list` | `/sdapi/v1/loras` は全 LoRA catalog を返し、`cfg.llm.model` を読む consumer がない。CLI regression は `--model` の拒否を確認。 |
| llama.cpp `speech realtime-transcribe` | server が選択済み model を使う route で、`cfg.llm.model` を request に反映しない。vLLM realtime-transcribe は model field を送るため option を維持。 |
| llama.cpp native `speech create` | JSON request mode では model を body に反映する。multipart `--request-body-file` mode は model と併用不可として speech adapter が検証する。 |
| llama.cpp `loras list`, `slot-cache`, `server metrics|properties` | router 選択を `/lora-adapters` query、slot-cache body、metrics/properties query に反映する。slot-cache body で model を省略することも可能。 |

2026-12-07 source review では `model_option_command` の残る登録 action を各 request/session builder の model override と対応付け、登録 gate と consumer の差は見つからなかった。KoboldCpp LoRA list の拒否、llama.cpp realtime transcription の model option 不許可、llama.cpp router 操作の model 伝播には parser/adapter regression がある。回帰 suite はこの pass では再実行していない。

### `--models-target` model list route

`--models-target` は6 text backend の `models list` だけに登録され、`ConfigureModelsCommand` が未指定時の backend default を選ぶ。`ListModels` は backend default/canonical path で既知 response schema を検証し、それ以外の custom route は HTTP success 後の body をそのまま出力する。

| Backend | Default route | Known-route response validation | Credential behavior |
| --- | --- | --- | --- |
| Text Generation Web UI | `/v1/internal/model/list` | `model_names` string array | `--text-generation-webui-admin-key` 優先、未指定なら `--api-key` |
| KoboldCpp | `/api/tags` | Ollama-compatible `models` object array | 公開 `/api/tags` (query 付きも含む) では `--api-key` を拒否。custom route は Bearer key を使える |
| LM Studio | `/api/v1/models` | `/api/v1/models` native schema、`/api/v0/models` legacy REST schema | `--api-key` があれば Bearer auth |
| llama.cpp | `/v1/models` | `/v1/models` OpenAI-compatible schema、`/models` router schema | `--api-key` があれば Bearer auth |
| vLLM | `/v1/models` | canonical `/v1/models` と query 付き route は OpenAI-compatible `object: "list"` と `data[].id` string を検証。custom route は body passthrough | `--api-key` があれば Bearer auth |
| Ollama | `/api/tags` | exact default `/api/tags` のみ model metadata schema | `--api-key` があれば Bearer auth |

`configures_model_list_routes_for_local_llm_backends` は default route/port と custom route、KoboldCpp 公開 route の key 拒否/custom protected route の key 受理を確認する。backend tests は TG admin auth/response、Ollama records、LM Studio native/v0、llama.cpp router/OpenAI list、vLLM OpenAI-compatible list、KoboldCpp custom auth、HTTP error を検証する。vLLM の canonical `/v1/models` と query 付き route は `object: "list"`、`data` array、string `id` を検証し、custom route は opaque body passthrough を維持する。

### vLLM-Omni 共有 task option の照合

`--model` と `--request-json` は、同一 backend でも operation ごとに別の consumer があるため、CLI 登録 gate と request builder / WebSocket session builder を対にして確認します。

| operation | Model option | Request JSON option | 確認した consumer |
| --- | --- | --- | --- |
| `speech create`, `batch`, `stream` | 登録 | 登録 | audio speech/generation JSON body の model override。create/batch/stream は各 body/options を HTTP request へ反映 |
| `speech realtime-transcribe`, `duplex` | 登録 | duplex のみ登録 | realtime session の model 設定。duplex の session options と model override |
| `audio generate` | 登録 | 登録 | JSON body の model override と audio generation fields |
| `videos create`, `create-sync`, `segment`, `depth`, `bodies` | 登録 | 登録 | multipart fields / JSON fields に model を上書きし、operation 固有 options を送信 |
| `videos stream`, `stream-output` | 登録 | 登録 | WebSocket `session.config` / `session.start` に model を反映。request JSON の session/input options を読み取る |

2026-12-07 の source 照合では、この scope 内の二 option に受理後未使用となる action は見つかりませんでした。これは CLI/INI 登録、source consumer の確認結果です。個々の live vLLM-Omni release が各 operation を実装しているかは確認していません。

### vLLM-Omni action option consumer map

vLLM-Omni の action 固有 option は shared `--model` / `--request-json` とは別に action adapter が消費します。下表は登録 option から request/session consumer と既存 contract test への対応です。

| Operation | Option | Consumer と契約 | 確認根拠 |
| --- | --- | --- | --- |
| `videos show|content|delete` | `--video-id` | server-assigned job ID を path segment に使う。content/delete は job lifecycle の状態・存在条件を検証する | `manages_vllm_omni_video_jobs_and_content`; parser `configures_vllm_omni_video_job_lifecycle` |
| `videos content` | `--video-variant` | `video` は MP4 content、`lidar` は NPZ variant を選び、それぞれの response format を検証する | `manages_vllm_omni_video_jobs_and_content` |
| `videos create|create-sync` | `--video-upload` | 繰返し可能な `field=path` を multipart file part 名と file path に分け、upload body に追加する | parser `configures_vllm_omni_video_job_lifecycle`; `manages_vllm_omni_video_jobs_and_content` |
| `videos bodies` | `--video-frames-file`, `--video-intrinsics-file` | frames と camera intrinsics JSON file を各 multipart part として追加する。JSON/size validation 後に model、video、options と送信する | parser `configures_vllm_omni_video_bodies`; `estimates_vllm_omni_video_bodies_and_decodes_vertices` |
| `videos stream` | `--video-stream-events-file` | 非空 JSON array を読み、`video.frame` / `audio.chunk` の Base64 data と `video.query` の順序・text を検証して WebSocket session events にする | `streams_vllm_omni_video_events_and_validates_session_lifecycle` |
| `videos stream-output` | `--video-output-controls-file` | JSON event schedule を検証し、開始 event 後の control events と fragmented MP4 output lifecycle を扱う | `streams_vllm_omni_video_output_to_fragmented_mp4`; parser `configures_vllm_omni_video_job_lifecycle` |
| `voices upload|delete` | `--voice-name` | upload registry 名または delete path target。delete 前に uploaded registry を確認し built-in voice を拒否する | parser `configures_vllm_omni_voice_upload_and_delete`; `deletes_only_existing_vllm_omni_uploaded_voice` |
| `voices upload` | `--consent-record-id`, `--voice-reference-text`, `--voice-description`, `--replace-voice` | consent は必須 multipart field、reference text / description は任意 fields。既存 upload は `--replace-voice` の明示時のみ置換し、built-in voice は常に保護する | parser `configures_vllm_omni_voice_upload_and_delete`; `uploads_vllm_omni_voice_with_registry_guard` |
| `speech duplex` | `--vllm-omni-duplex-response-count` | `response.done` を数え、指定数に達したら Hermit が `session.close` を送る | parser `configures_vllm_omni_duplex_session`; `runs_vllm_omni_duplex_session_until_graceful_close`, `closes_vllm_omni_duplex_before_sending_events_after_response_limit` |
| `speech duplex` resume | `--vllm-omni-duplex-session-id`, `--vllm-omni-duplex-resume-token`, `--vllm-omni-duplex-last-server-event-seq` | 3 option を一括必須として検証し、session ID、最新 resume token、replay cursor を `session.resume` に送る。server event sequence / token rotation と replay を検証する | parser `configures_vllm_omni_duplex_session`; `resumes_vllm_omni_duplex_session_and_validates_replayed_events` |

Static source review と既存 parser/injected adapter tests で option-to-consumer 契約を確認しました。live vLLM-Omni server version ごとの action availability はこの監査に含みません。

### Embeddings option の backend 差

共有 option group は6 backend の `embeddings create` に登録されますが、入力件数・wire field・JSON input override は選択 endpoint によって異なります。

| backend / endpoint | 既定 route | Embedding input option | Embedding options input override | 個別 option |
| --- | --- | --- | --- | --- |
| Text Generation Web UI | `/v1/embeddings` | string または batch | 不可。`input` は専用 option と競合 | `--model` 不要。`--embedding-token-ids` は integer 配列またはその batch を指定し、テキスト入力と併用不可 |
| KoboldCpp | `/api/embed` | string または batch | 既定 route では不可。`/v1/embeddings` override は OpenAI `input` を受け付ける | `--model` 必須。`/api/extra/embeddings` override は単一 text / `input` と `truncate` を検証 |
| LM Studio | `/v1/embeddings` | text batch。REST v0 override (`/api/v0/embeddings`) は単一 text | 不可。REST v0 は `encoding_format` も拒否 | `--model` 必須。REST v0 request/response schema は専用処理 |
| llama.cpp | `/v1/embeddings` | text batch。native `/embedding` は単一 input | `/embedding` の `content` と `/embeddings`・`/v1/embeddings` の multimodal `input` を endpoint 別 schema で受理 | `--model` 必須。`/embedding`、`/embeddings`、`/v1/embeddings` は wire/response schema が異なる |
| vLLM | `/v1/embeddings` | text batch | 不可。`input` は専用 option と競合 | `--model` 必須。OpenAI-compatible response を検証 |
| Ollama | `/api/embed` | text batch | native route で string または text/image/audio input 配列を受理。`/v1/embeddings` override は OpenAI `input` を受理。legacy `/api/embeddings` は単一 prompt | `--model` 必須。native, OpenAI-compatible, legacy route の body/response を区別 |

2026-12-07 の照合では、全 backend の登録と既定 route、主要 override route の adapter 分岐、入力競合・値検証、および対応 parser/backend contract cases を確認しました。scope に対する未使用 option は見つかりませんでした。これは現在の source/test contract の確認であり、実 backend の version/model capability 確認ではありません。

### 画像・音声生成 backend の generate options

| backend / option group | 登録 scope | consumer と値の行き先 | scope 照合 |
| --- | --- | --- | --- |
| Stable Diffusion WebUI | `generate --backend stable-diffusion-webui`。共有画像設定、WebUI generation fields、txt2img/img2img fields、generation JSON override | `stable_diffusion_webui.cpp` が共有設定を request JSON に組み立て、mode に応じて txt2img または img2img fields・画像 file data を追加し、generation JSON object を最後に merge する。API target は mode と設定から選択 | parser と request builder の登録範囲・consumer を確認。JSON override は object を要求する |
| ComfyUI | `generate --backend comfyui`。connection、workflow prompt/file、upload、output directory/subdirectory options | `cu_generation.cpp` が workflow JSON を `/prompt` に送信し、生成履歴から出力 metadata を取得して `cu_output.cpp` の writer へ渡す。upload image macro は workflow 作成時に処理 | workflow input、image upload、output writer の値経路を確認 |
| Style-Bert-VITS2 | `generate --backend style-bert-vits2`。connection、voice synthesis parameters、text input、WAV output | `sb.cpp` が text と model/speaker、noise/length/language/split/style/reference audio などを `/voice` query に設定し、WAV response を検証して output file に書き込む。`audio-path` は合成を行わず既存 server-side WAV を取得する別経路 | synthesis と audio retrieval の値経路を確認。個別 option の wire mapping は下表。Editor options はこの group と別 scope |

2026-12-07 の source audit では3 backend の scoped option group と request/output consumers を照合し、受理後に未使用となる generate option は見つかりませんでした。これは source と既存 contract test の確認で、実 server/version ごとの option 対応状況は対象外です。

#### Style-Bert-VITS2 voice option の wire mapping

| Option group | CLI option | Consumer / wire mapping | Scope と根拠 |
| --- | --- | --- | --- |
| 接続・route | `--style-bert-vits2-host`, `--style-bert-vits2-port`, `--style-bert-vits2-target`, `--style-bert-vits2-audio-target` | `cfg.sb.host/port` は voice API と audio retrieval の接続先。target は `/voice` request path、audio target は server-side WAV GET path | `generate` 専用。共通 backend host/port と区別し、既定 route は `/voice` と `/tools/get_audio` |
| 入力 | `--style-bert-vits2-text`, `--style-bert-vits2-text-file` | `PromptFromStringOrFilePath` が直接値または text file を選び、macro 展開して query `text` に渡す | generate 専用。空の直接値は file input を使う |
| server-side audio | `--style-bert-vits2-audio-path` | 空なら synthesis request、非空なら synthesis を行わず audio target の `path` query で取得 | generate 専用。別 operation branch で、いずれも WAV validation 後に output file へ保存 |
| model/speaker | `--style-bert-vits2-model-name`, `--style-bert-vits2-model-id`, `--style-bert-vits2-speaker-name`, `--style-bert-vits2-speaker-id` | name が非空なら `model_name` / `speaker_name`、空なら `model_id` / `speaker_id` を送信 | generate 専用。name と ID は各組で排他的に wire 選択。default ID は `0` |
| synthesis controls | `--style-bert-vits2-encoding`, `--style-bert-vits2-stochastic-duration-predictor-ratio`, `--style-bert-vits2-noise`, `--style-bert-vits2-stochastic-duration-predictor-noise-scale`, `--style-bert-vits2-length`, `--style-bert-vits2-language`, `--style-bert-vits2-auto-split`, `--style-bert-vits2-split-interval` | Query keys: `encoding`, `sdp_ratio`, `noise`, `noisew`, `length`, `language`, `auto_split`, `split_interval` | generate 専用。encoding は空なら省略、その他は current builder が default を含めて送信 |
| conditioning/style | `--style-bert-vits2-assist-text`, `--style-bert-vits2-assist-text-weight`, `--style-bert-vits2-style`, `--style-bert-vits2-style-weight`, `--style-bert-vits2-reference-audio-path` | `assist_text` とその weight は assist text 指定時、`style` とその weight は style 指定時に送信。reference path は非空時 `reference_audio_path` として送信 | generate 専用。付随 weight は親文字列が空なら省略 |
| 音声出力 | `--style-bert-vits2-output-file` | synthesis または server-side WAV retrieval の検証済み binary body を保存。Editor synthesis/multi-synthesis もこの provider-specific option で response body を保存する。共通 `--output-file` は使わない | generate と Editor synthesis/multi-synthesis。`generate` default は `{{datetime}}.wav` |

`test/test_sb.cpp` の `request_url_includes_optional_parameters` は全 voice query key の値変換を確認し、`omits_associated_voice_parameters_when_parent_values_are_empty` は assist/style/reference の条件付き query を確認する。`ExceptionSafeMain.maps_style_bert_vits2_voice_options_to_cli_request_and_saves_wav` は CLI から全 voice query key、custom route、proxy header、検証済み WAV output までを loopback で確認する。server-side audio-path の injected executor/writer contract と `ExceptionSafeMain.retrieves_style_bert_vits2_audio_path_and_saves_wav` の CLI GET/output、Editor synthesis/multi-synthesis の専用 output option scope、接続先 scope、descriptive option binding、旧 alias 拒否、scoped INI header scope も既存 test で確認する。source-to-consumer の local contract は covered。live server/version compatibility は未確認。

#### Style-Bert-VITS2 Editor option の operation mapping

| Editor operation | Provider-specific option | Shared input / route contract | Consumer と確認根拠 |
| --- | --- | --- | --- |
| `version`, `models`, `g2p`, `normalize` | なし | 共通 host/port・HTTP headers・network timeout を使う。g2p/normalize は `--prompt` または `--prompt-file` から text を読み、JSON body にする | `ConfigureStyleBertVits2EditorVersion`, `ConfigureStyleBertVits2EditorTextOperation`; parser tests `configures_sb_editor_version`, `configures_sb_editor_text_operations`; injected request/response contracts in `test/test_llm_backend.cpp` |
| `synthesis`, `multi-synthesis` | `--style-bert-vits2-output-file` | `--request-json` が必須、`--request-body-file` は不可。固定 POST route、provider-specific output option で response body を保存。共通 `--output-file` はこの command では受け付けない | `ConfigureStyleBertVits2EditorSynthesis`; parser `configures_sb_editor_synthesis_operations`; injected synthesis and multi-synthesis request/WAV tests |
| `dictionary-list`, `dictionary-add` | なし | list は固定 GET/no body、add は `--request-json` 必須の固定 POST。raw body file 不可 | `ConfigureStyleBertVits2EditorDictionary`; parser `configures_sb_editor_dictionary_operations`; injected dictionary schema/response contracts |
| `dictionary-update`, `dictionary-delete` | `--style-bert-vits2-editor-word-id` 必須。canonical lowercase UUID path segment として adapter が検証 | update は request JSON 必須の PUT、delete は body なし DELETE。raw body file 不可 | 同 parser case; `ValidateStyleBertVits2EditorRequest` validates method/path before transport; injected malformed-path and UUID response cases |

この対応は Editor 固有 option が update/delete の ID 一つに限られ、他の Editor 操作は shared task/API option または固定 route を使うことを示す。CLI parser test は operation と必須 option を確認し、adapter test は UUID/method/body contract を確認する。個々の server version と永続化動作は live Editor server なしでは未確認。

#### Stable Diffusion WebUI option の payload / mode mapping

| Option group | request mapping | Scope rule |
| --- | --- | --- |
| prompt / output / connection | `--stable-diffusion-webui-prompt` と `--stable-diffusion-webui-negative-prompt` は macro 展開後に `prompt` / `negative_prompt`。各 `*-file` は空の直接値に対する入力元。`--stable-diffusion-webui-output-file` は response `images[]` の保存先。host/port、`--http-headers` は共通 transport request に適用 | generate + Stable Diffusion WebUI。共通 `--guidance-scale` は `cfg_scale` に対応 |
| 共通 generation payload | canonical option table の sampler/seed/size/steps, face restore, tiling, save flags, eta/denoising, sigma, override settings, refiner, scripts, infotext options は `StableDiffusionCommonParameters` JSON field へ写像。ADetailer/ABG Remover は enable 条件時に `alwayson_scripts` / `script_name` payload を加える | txt2img/img2img 共通。`generation-options` JSON object が最後に merge され、明示 field を上書き可能 |
| txt2img payload | `--stable-diffusion-webui-txt2img-target` と high-resolution option 群が `StableDiffusionTxt2ImgParameters` field へ写像。first-pass image は file reader で Base64 化 | txt2img mode 専用。img2img mode では明示指定を拒否 |
| img2img payload | `--stable-diffusion-webui-img2img-target`、initial images、mask/latent mask、resize/inpaint option 群が `StableDiffusionImg2ImgParameters` field へ写像。initial image、mask、latent mask はローカル画像 file path を読み、request 構築時に Base64 化。local img2img seed resize が `-1` の場合は共通 seed resize 値へ fallback | img2img mode 専用。txt2img mode では明示指定を拒否 |
| response | API response JSON の画像データを検証・復号し、指定 output path へ保存 | mode により txt2img/img2img target を選ぶ。API field の version/extension support は server dependent |

2026-12-07 の source/test 照合で、両 mode の fields が同一 CLI schema に登録され、未選択 mode の request builder がそれらを無視することを確認した。Explicit CLI と INI values を mode に応じて拒否する validation を追加し、descriptive option regression を mode 別に分割した。`ExceptionSafeMain.maps_stable_diffusion_generation_options_to_cli_request` は txt2img の prompt/negative prompt、shared guidance scale、steps/sampler/seed/size、first-pass image file の Base64 化、高解像度設定、追加 generation JSON、proxy header を CLI→loopback request で検証し、response image の保存も確認する。`ExceptionSafeMain.maps_stable_diffusion_img2img_files_and_options_to_cli_request` は img2img target、initial/mask/latent mask file の Base64 化、image guidance/resize、mask blur、shared/local seed resize を検証する。mode rejection は `rejects_stable_diffusion_options_for_inactive_generation_mode` が確認する。全 option の API release/model compatibility は live server を使っていないため未確認。

### Stable Diffusion WebUI API option consumer map

| Option group | Registration scope | Consumer and behavior | Contract evidence |
| --- | --- | --- | --- |
| Generic request/stream | `request` / `stream`: options, method, path, body file, content type; response headers only on `request` | `ManageApi` maps the method/path/body to HTTP transport. JSON options and body file are mutually exclusive. `show-response-headers` writes response headers to stderr for request; stream preserves streamed response handling | parser cases `configures_generic_stable_diffusion_api_request`, `configures_generic_stable_diffusion_api_stream`; API executor request/body/header tests in `test/test_stable_diffusion_webui.cpp` |
| WebSocket | `websocket`: path, text messages, binary files, receive count | text messages are sent as text frames, each binary file is read and sent as a binary frame, and the receive count controls bounded receive behavior; headers apply to the handshake | parser `configures_generic_stable_diffusion_api_websocket`; executor websocket send/receive and invalid count cases in `test/test_stable_diffusion_webui.cpp` |
| Gradio invocation | `gradio` / `gradio-call`: API name or legacy function index, JSON input array, file mapping, session hash, output directory, mounted path prefix | invocation selector chooses named API or dependency index; file map is serialized/uploaded; session hash and prefix are used for queue routes; output directory receives deserialized file outputs | parser `configures_stable_diffusion_gradio_call`, `configures_modern_stable_diffusion_gradio_call`; `test/test_stable_diffusion_webui.cpp` Gradio invocation/upload/download cases |
| Gradio status/reset | info, queue-status, startup-events, reset: path prefix; info may receive `serialize`; reset requires JSON `session_hash` and non-negative `fn_index` | fixed GET status routes and fixed POST reset body are built from validated values; these actions do not accept caller method/path/body-file overrides | parser `configures_stable_diffusion_gradio_info`, `configures_stable_diffusion_gradio_queue_status`, `configures_stable_diffusion_gradio_startup_events`, `configures_stable_diffusion_gradio_reset`; matching executor route/body cases |
| Typed API operations | action-specific `--stable-diffusion-api-options` on progress, internal-progress, interrogation, image utilities, options-set, embedding/hypernetwork create/train | action dispatcher validates the accepted JSON shape and builds the documented route/body; fixed read/control actions reject the JSON option | parser typed action cases; injected `ManageApi` validation/request tests in `test/test_stable_diffusion_webui.cpp` |

Source audit on 2026-12-07 matched each `stable_diffusion_api_*_command` registration gate in `command_line_options.cpp` to `ManageApi` consumers and existing parser/injected cases. No accepted-but-unused Stable Diffusion API-prefixed option was found. Shared host/port and `--http-headers` are documented in the shared connection/header maps above. Gradio extension availability and server-version behavior remain live-server dependent.

### Text Generation Web UI / KoboldCpp の generate 固有 options

| backend / option group | 登録 scope と mode 制約 | serializer consumer |
| --- | --- | --- |
| Text Generation Web UI | `generate --backend text-generation-webui`。backend 固有 option group。`echo`、`logprobs`、`response-count`、`suffix` は completions のみ、`negative-prompt` は chat-completions のみ、`stream` は completions のみ。stream と response-count の併用も拒否 | Native completions は `TgCommonParameters` と `TgCompletionsParameters` を JSON 化し、stream 時は `n` を省略する。native chat は common/chat fields を JSON 化する。`maps_text_generation_webui_native_options_to_request` は CLI parse から completions/chat serializer までの provider-specific mapping と stream/`n` behavior を確認。OpenAI-compatible serializer は common API subset のみを出力し、TG native-only option は適用しない |
| KoboldCpp | `generate --backend koboldcpp`。backend 固有 option group。`memory` と `replace-instruct-placeholders` は completions のみ、`images` は chat-completions のみ。`max-context-length >= 1`、`dynamic-temperature-range` は有限値 `-5..5`、`dry-penalty-last-n >= 0`。明示 sampler order は6要素以上の0始まり連続整数の順列 | `KcParameters` は native mode で common/completions/chat fields を request JSON に出力し、chat images を message content へ変換する。Ollama-compatible mode では `koboldcpp-*` group が登録されず、共通 sampling subset を `options` object へ出力する |

2026-12-07 の source audit では option registration、CLI/INI の mode rejection、`TgParameters` / `KcParameters` の native および Ollama-compatible serializers を照合しました。KoboldCpp 固有数値・sampler order の help 制約を parser でも検証し、`rejects_invalid_koboldcpp_generation_values` を追加しました。Text Generation Web UI は native provider-specific option を CLI から completions/chat JSON まで照合する `maps_text_generation_webui_native_options_to_request` を追加しました。確認範囲に受理後未使用の generate 固有 option は見つかりませんでした。これは source と parser/API contract test の確認で、実 backend version capability の確認ではありません。

### Text Generation Web UI admin / billing options

| Option group | Registration scope | Consumer and behavior | Contract evidence |
| --- | --- | --- | --- |
| Admin credential | `models load|unload` and `loras load|unload` on Text Generation Web UI | `--text-generation-webui-admin-key` takes precedence over shared `--api-key` for the admin request's Bearer credential; shared proxy headers and timeout options remain independent | `configures_tg_model_load_and_unload`, `configures_tg_lora_list_load_and_unload`; `loads_and_unloads_tg_models_with_admin_auth`, `loads_and_unloads_tg_loras_with_admin_auth` |
| Billing date range | `usage show --backend text-generation-webui` only | optional start/end values must each be a real calendar date in `YYYY-MM-DD` format and become `start_date` / `end_date` query parameters on GET `/v1/billing/usage`. Each can be sent independently. The pinned upstream handler currently ignores both parameters and returns fixed zero usage | `configures_textgen_billing_usage` covers valid values and rejects malformed/impossible dates; `gets_textgen_billing_usage` covers no dates, both dates, and either date independently; current pinned handler behavior is described in SPECIFICATION |

2026-12-07 source audit matched the Text Generation Web UI option gates to `ManageTgModel`, `ManageTgLoras`, and `GetTgBillingUsage`, including credential precedence and request query construction. No accepted-but-unused option was found. Billing date options are validated as Gregorian calendar dates before query construction; the pinned server still ignores them, so its current usage result remains fixed at zero.

### KoboldCpp の grammar/reload 専用 option

| Option | Registered scope | Consumer | Contract evidence |
| --- | --- | --- | --- |
| `--koboldcpp-json-to-grammar` | `grammar convert --backend koboldcpp` のみ | CLI は値を必須とし、`ConvertKcJsonToGrammar` が JSON object と `schema` object を検証して request JSON を作り、response の `grammar` string を検証する。共通接続・認証・timeout・HTTP headers を適用 | parser `configures_llama_cpp_tokenize_and_detokenize`; injected `converts_koboldcpp_json_schema_to_grammar`; `ExceptionSafeMain.sends_koboldcpp_grammar_schema_options_to_cli_request` が schema、Bearer credential、proxy header を CLI→loopback request で確認 |
| `--koboldcpp-config-filename` | `models reload-config --backend koboldcpp` のみ | filename は必須 POST body field。任意の `--model-action-json` は `baseconfig` string だけを追加し、`ReloadKcConfig` が admin auth と response success を検証 | parser `configures_koboldcpp_admin_config_reload`; injected `reloads_koboldcpp_admin_config`; `ExceptionSafeMain.maps_koboldcpp_config_reload_options_to_cli_request` が filename/baseconfig、Bearer credential、proxy header を CLI→loopback request で確認 |

2026-12-07 source review は registration gate、command validation、request builders と parser/injected/CLI-loopback tests を照合した。scoped INI も同じ command schema を通り、これらの option は他 backend/action で受理されない。scope mismatch は見つからず、reload による実 server config/model side effect と grammar 出力は live KoboldCpp で未確認。

### LM Studio / llama.cpp の generate option scope

この2 backend には `generate` 専用の provider option group はなく、6 text backend 共通の generation value group、seed/stop を使います。LM Studio と llama.cpp は OpenAI-compatible serializer (`TgParameters`) を選び、共通 max tokens、temperature、top-p、stop、seed、frequency/presence penalty を completions/chat-completions body に変換します。route は `--completions-target` / `--chat-completions-target` または該当 create operation の `--http-path` で選びます。API 固有 request JSON は separate `completions/chat-completions create --request-json` scope です。既存 parser/API contract cases (`maps_shared_text_generation_options_across_backends`、completion request tests) を確認し、option gate と serializer に scope mismatch は見つかりませんでした。実 server/version capability は未確認です。

### vLLM / Ollama の generate route と option mapping

| backend / route | serializer と共通 option mapping | request JSON の扱い |
| --- | --- | --- |
| vLLM `generate` | OpenAI-compatible `TgParameters` path。max tokens、temperature、top-p、stop、seed、frequency/presence penalty を API field に出力 | `generate` schema は共有 generation options を登録し、`--request-json` は登録しない。API 固有の追加 field は `completions/chat-completions create --request-json` の別 command scope |
| Ollama native `/api/generate` / `/api/chat` | endpoint 選択に応じて `KcParameters` native path。max tokens、temperature、top-p、stop、seed、frequency/presence penalty を native field または `options` に変換 | native target では `--request-json` を拒否する。API 固有 body は `native-chat/native-generate create --request-json` の別 command scope |
| Ollama OpenAI-compatible `/v1/completions` / `/v1/chat/completions` | endpoint 選択により `TgParameters` の OpenAI-compatible path を使う | `generate` は選択中 route に一致する場合のみ `--request-json` を登録し、completion/chat の追加 field allowlist と型を adapter で検証する。通常の request-json create override とは field allowlist が異なる |
| Ollama native `native-chat` / `native-generate` | `generate` とは別 command/action。native API body の `options` に共有指定値を反映 | `--request-json` object を基礎にし、明示共通値を `options` に merge する。route-specific field validation を適用 |

2026-12-07 の source audit では vLLM/Ollama の登録 scope、Ollama route による serializer 切替、native command の body merge、および create command の request-json consumer を確認しました。照合で見つけた Ollama OpenAI-compatible `generate` の未登録 option を実装で補い、native/mismatched route では拒否するようにしました。parser と executor regressions が成功しています。共有 generation 値の受理後未使用は確認範囲で見つかりませんでした。これは source と既存 contract cases の確認で、server version 別の field capability は未確認です。

### Generation endpoint target の consumer

| Option | Consumer | 適用と既定値 |
| --- | --- | --- |
| `--completions-target` | completions mode の `SendCompletionsRequest` が POST target として使用。Ollama は route が native/OpenAI-compatible のどちらかで adapter を選択する | Text Generation Web UI `/v1/completions`、KoboldCpp `/api/v1/generate`、OpenAI-compatible backend `/v1/completions`、Ollama `/api/generate`。Ollama OpenAI-compatible mode では `--token-count-target` が未指定なら同 target を token count にも使う |
| `--chat-completions-target` | chat-completions mode の `SendChatCompletionsRequest` が POST target として使用 | TG/KoboldCpp/LM Studio/llama.cpp/vLLM `/v1/chat/completions`、Ollama native `/api/chat`。Ollama OpenAI-compatible では `/v1/chat/completions` |
| `--token-count-target` | `CompletionsAndWriteFile` の prompt truncation / token count callback が mode によらず使用 | 明示値がなければ parser が backend default を設定する。TG `/v1/internal/token-count`、KoboldCpp `/api/extra/tokencount`、OpenAI-compatible `/v1/completions`、Ollama は completions target |

3 option は `generate` scoped schema と同じ INI schema で登録される。completions/chat route は同じ設定に併記でき、選択 mode の送信先がその invocation の主 consumer になる。`--token-count-target` は別 consumer なので completions route が token-count の既定にもなる backend では両方へ影響する。parser tests は default と Ollama native/OpenAI-compatible route 切替、LM Studio REST v0 overrides を確認し、executor tests は chat/completions/token-count custom targets を直接確認している。既存 cases の再実行は今回行っていない。

### Help と README の generate scope

CLI の usage は `generate --backend <...> [--seed <n>] [options]` という共通 synopsis で、`--help` の option list は `all_options` view です。どちらも backend 別の有効範囲を主張しません。実際の適用範囲は command/backend-scoped CLI/INI schema と上記 matrix を正とします。日英 README の Text Generation Web UI、KoboldCpp、LM Studio、llama.cpp、vLLM、Ollama、Stable Diffusion WebUI、Style-Bert-VITS2、ComfyUI の generate 例を登録 gate と照合し、backend/mode 固有 option の scope mismatch は見つかりませんでした。Ollama の OpenAI-compatible route でのみ使える `--request-json` は mode/route 条件を説明するよう日英 README と SPECIFICATION を同期済みです。これは静的な source/document review です。

### Raw request body option の consumer

| option | 登録 operation | 実 consumer | scope 確認 |
| --- | --- | --- | --- |
| `--request-body-file` | Ollama `blobs create`; KoboldCpp `music generate`; llama.cpp `speech create|transcribe`; `backend-api request|stream` | blob upload と music plan の file reader、llama.cpp multipart builder、backend-api raw HTTP request builder | 各登録 operation に body reader があり、Ollama `blobs exists`、KoboldCpp `music prepare|transcribe`、他の typed speech operation では CLI/INI schema が受理しない |
| `--request-content-type` | llama.cpp `speech create|transcribe`; llama.cpp `vertex-ai predict`; `backend-api request|stream` | llama.cpp multipart TTS/transcription、Vertex AI request construction、backend-api HTTP request construction | content type を明示する request builder が各登録経路にある。backend-api MCP は固定 JSON content type を使い、この option を登録しない |

2026-12-07 の source audit では登録 gate と file reader/request builder を照合しました。該当 parser/INI schema と injected adapter regressions が存在し、受理後に未使用となる operation は見つかりませんでした。live server は使用していません。

### HTTP method/path option の consumer

| option | 登録 operation | 実 consumer / route 選択 | scope 確認 |
| --- | --- | --- | --- |
| `--http-method` | `backend-api request|stream`; vLLM `server ping`; Ollama `health check` | 汎用 request builder が method を検証・設定。vLLM ping は GET/POST、Ollama health は GET/HEAD に制限 | handshake/WebSocket は GET 固定。その他の typed operation は adapter が method を決める |
| `--http-path` | `backend-api request|stream|handshake|websocket`; Responses、Chat Completions、Completions、llama.cpp completion; KoboldCpp/llama.cpp speech route; KoboldCpp speakers; vLLM/llama.cpp rerank; vLLM score/render/derender; KoboldCpp image route; llama.cpp health; vLLM abort-token-requests; llama.cpp Vertex AI predict | 汎用 builder は指定 path を request target に設定。typed adapter は allowlisted alias/endpoint selector を確認して対応 route を構成する | fixed route operation と backend-api MCP は受け付けず、それぞれの adapter 固定 route を使用 |

2026-12-07 の source audit では option registration predicate を `api_method` / `api_path` consumer、method/path validation、既存 parser/adapter contract tests と照合しました。accepted-but-unused operation は見つかりませんでした。live backend route availability は対象外です。

### Backend WebSocket option の送受信

| option | 登録先 | consumer / 値の変換 | 確認した制約 |
| --- | --- | --- | --- |
| `--websocket-send` | `backend-api websocket`; vLLM `speech duplex` | 繰り返し指定した JSON object を text event として送る。duplex は session lifecycle/event schema に従って処理 | 共通 option description に両方の scope を明記。scalar/array は拒否 |
| `--websocket-send-binary-file` | `backend-api websocket` | config path macro 解決後に FileReader で読み、text event 群の後へ binary frame を追加 | vLLM duplex は binary-file option を登録せず、audio/client events は duplex protocol が管理 |
| `--websocket-receive-count` | `backend-api websocket` | 正数を `WebsocketExecutor` の receive limit に渡す。既定値は1 | 0以下を拒否。HTTP body/Content-Type と同時指定不可。method は GET 固定 |

`configures_backend_api_websocket_messages` と vLLM duplex parser tests は scope/値を確認し、`sends_and_receives_backend_api_websocket_events_through_injected_executor` は JSON text、binary bytes、receive limit、Bearer auth、追加 header、connect/request timeout を executor boundary で確認する。WebSocket handshake が所有する `Upgrade` header は adapter が拒否する。これは transport contract の確認であり、各 backend server が指定 route/event を提供する保証ではありません。

### `--request-json` の body consumer

`--request-json` の値は operation ごとの入力として扱います。すべての登録先で同じ JSON schema や wire representation を使うわけではありません。

| operation group | consumer の形 | scope / value contract |
| --- | --- | --- |
| backend-api `request|stream` / KoboldCpp `mcp` | HTTP JSON body / MCP JSON message | raw API は object/array を転送。MCP は KoboldCpp 固有の JSON-RPC request を解析し、handshake/WebSocket は body を拒否 |
| completions、chat-completions、messages、Responses、native chat/generate、decisions/systemone | HTTP JSON request body | command と backend ごとの request schema を検証。明示した model/generation option がある operation では対応 field を上書き |
| speech transcription/translation (`text-generation-webui`, `vllm`, `ollama`) | JSON object を multipart form fields に変換 | `file`/`model` など option で予約された field を拒否し、backend 固有の stream/response format 制約を検証。KoboldCpp native transcription は `audio_data` JSON を送り、OpenAI-compatible route は音声 file multipart を使う |
| vLLM-Omni speech/audio/video/robot-policy、llama.cpp task/speech、KoboldCpp music/image/generation、Text Generation Web UI admin/task、Style-Bert-VITS2 Editor | JSON body、multipart fields、WebSocket session config/event input のいずれか | adapter/command が operation ごとの object・required field・enum・相互排他を検証。`--request-json` は常に wire 上の JSON body になるとは限らない |

2026-12-07 の source audit では `request_json_command` の全 operation group を CLI parser の必須・禁止条件、`cfg.llm.api_options` の adapter consumer、README/SPECIFICATION の operation 契約と照合しました。特に音声 multipart field 化と vLLM-Omni WebSocket session config も consumer として確認し、登録済みだが未消費の action は見つかりませんでした。既存 parser/backend tests を確認しましたが、この audit では再実行していません。

### Media input option の reader

| option | 登録 operation | reader / payload consumer | scope / input validation |
| --- | --- | --- | --- |
| `--input-image` | `generate` on six text backends; KoboldCpp image edit/interrogate/upscale/upscale-batch; vLLM image segment/edit | multimodal generation は file から image data URL を生成。typed image adapter は画像を JSON/base64 または multipart に読み込み | generation は `chat-completions` mode に限定。typed operation は必要数、追加画像、mask、raw body の競合を action ごとに検証 |
| `--input-audio` | `generate` on KoboldCpp/llama.cpp/Ollama/vLLM; vLLM voice upload; KoboldCpp music transcribe; speech transcribe on Text Generation Web UI/KoboldCpp/vLLM/Ollama; speech translate on vLLM/Ollama; speech realtime-transcribe on llama.cpp/vLLM | generation は Base64 multimodal field、typed speech は multipart form、KoboldCpp native transcription/music は音声 file または JSON `audio_data`、voice upload は multipart audio file、realtime は PCM frame | generation は `chat-completions` mode と対応 backend に限定。speech/music は model・音声形式・JSON audio_data との排他を action 別に検証 |
| `--input-video` | `generate` on llama.cpp/vLLM; vLLM `videos segment|depth|bodies` | generation は backend 対応の Base64 video content、analysis operation は reader が video bytes を取り込み frame/analysis request を構成 | generation は `chat-completions` mode、vLLM analysis は video が必須。非対応 backend/action では schema から除外し、action 固有の無効な media 組み合わせを拒否 |

2026-12-07 の source audit では option group gate を file reader、payload construction、CLI の media/backend validation と既存 parser/backend tests に照合しました。登録 scope に未消費の action は見つかりませんでした。実 backend/model が各 media modality を有効化しているかは live 環境で確認していません。

### `--output-file` の保存先 consumer

| command/backend group | registration scope | 保存形式・命名 | runtime write 検証 |
| --- | --- | --- | --- |
| `generate`、6 text backend | `generation_input` | text の extensionless path は `.txt` を補完し、結果を追記。Stable Diffusion と Style-Bert-VITS2 は専用 output option/config を使う | `generate_and_output_injects_llm_http_and_file_boundaries` が injected boundary を確認。`saves_vllm_generated_text_to_output_file` が vLLM CLI→loopback completions→nested `.txt` write を確認。6 backend 全体の CLI dispatch は未網羅 |
| `images generate|edit`、vLLM/KoboldCpp | typed image actions | KoboldCpp generate/edit と vLLM の単一非 ZIP image は extensionless path のみ形式 extension を補完し、指定 suffix を保持。vLLM の複数 image/ZIP は format suffix に置換して番号付け。KoboldCpp upscale は MIME suffix に置換し、batch は連番 prefix を付ける | `saves_single_koboldcpp_generated_image_with_png_extension`、`saves_koboldcpp_edited_image_after_multipart_upload`、`saves_single_vllm_generated_image_with_format_extension`、`saves_vllm_edited_image_with_mime_extension` が各 dispatcher の response→file write を loopback で確認。`saves_vllm_generated_images_with_numbered_format_extensions` が multi-image naming、`replaces_koboldcpp_upscale_output_suffix_with_image_format` と `replaces_koboldcpp_upscale_batch_output_suffixes_by_image_format` が KoboldCpp upscale の file read→HTTP→format-specific numbered file write を確認 |
| `videos create-sync|stream-output|content|depth|bodies`、vLLM | typed video output actions | `.mp4` / `.npz` は extensionless path に補完し、指定 suffix を保持。depth は常に MP4 と response に含まれる場合の NPZ、bodies は `return_vertices` 時に NPZ を保存。stream-output は最初の形式整合済み chunk で truncate し、その後 fMP4 chunks を追記 | `saves_vllm_sync_video_output_to_mp4_file`、`saves_vllm_video_depth_and_npz_outputs`、`saves_vllm_video_body_vertices_output` が各 HTTP dispatcher の file write を loopback で確認。`applies_vllm_video_content_output_extension_rules` が content download を確認。`saves_vllm_video_stream_output_to_mp4_file` が WebSocket handshake/session/chunk から `.mp4` file write まで確認し、adapter-only coverage を補完 |
| `audio generate`、vLLM | typed audio generation | response `Content-Type` から `.wav` / `.mp3` / `.flac` / `.pcm` / `.opus` を決め、extensionless path に補完して binary body を保存 | `saves_vllm_omni_audio_generation_with_wav_extension` が CLI→loopback HTTP→nested file write、WAV suffix、exact bytes を確認 |
| `speech batch`、vLLM | typed batch audio | output path の元 suffix を置換し、結果 index を `-0001` 形式で付け、各 `media_type` の suffix と base64 decoded bytes を保存。error result は file を作らず process status を失敗にする | `saves_vllm_speech_batch_with_numbered_media_extensions` が mixed WAV/MP3 の CLI→loopback HTTP→numbered files、extension replacement、exact bytes を確認 |
| `speech stream`、vLLM | typed streaming audio | `response_format` が `wav` / `pcm` から extension を選び、複数 WebSocket audio segment を `<stem>.0001.wav` 形式で保存 | `saves_vllm_speech_stream_as_numbered_wav_segments` が loopback WebSocket handshake、session config/input、2つの binary segment、番号付き WAV file write と exact bytes を確認 |
| `speech create`、vLLM | typed speech generation | response Content-Type から `.wav` / `.mp3` / `.flac` / `.opus` 等を選び、extensionless path に補完して binary body を保存 | `saves_vllm_omni_speech_with_mime_extension` が MP3 Content-Type、CLI→loopback HTTP、nested file write、exact bytes を確認 |
| `speech create`、Ollama | typed audio output | response Content-Type から `.wav` / `.pcm` を選び、extensionless path に補完して binary body を保存 | `saves_ollama_speech_with_mime_extension` が CLI request mapping、loopback HTTP、nested file write、WAV suffix、exact bytes を確認 |
| `speech create`、KoboldCpp | typed audio output | response Content-Type から `.wav` / `.mp3` を選び、extensionless path に補完して binary body を保存 | `saves_koboldcpp_speech_with_mime_extension` が typed route、loopback HTTP、MP3 suffix、exact bytes を確認 |
| `speech create`、llama.cpp | typed audio output | response Content-Type から `.wav` / `.pcm` 等を選び、extensionless path に補完して binary body を保存 | `saves_llama_cpp_speech_with_mime_extension` が `/v1/audio/speech`、loopback HTTP、WAV suffix、exact bytes を確認 |
| `music generate`、KoboldCpp | typed audio output | response Content-Type から `.wav` / `.mp3` を選び、extensionless path に補完して binary body を保存 | `saves_koboldcpp_music_with_mime_extension` が plan request、loopback HTTP、WAV suffix、exact bytes を確認 |

parser scope は `scopes_output_file_to_generation_and_file_output_operations` で CLI/INI の受理・拒否を確認し、仕様の既定値・形式・連番動作は SPECIFICATION の `--output-file` 行に記録する。vLLM text generate、audio generate/speech create/batch/stream、全 backend の現行 speech create と KoboldCpp music、全 video file output (create-sync/content/depth/bodies/stream-output)、KoboldCpp/vLLM image generate/edit と KoboldCpp single/batch upscale は CLI-level loopback fixture で file write/name behavior を検証した。他 media dispatcher の統合 coverage は未網羅。

### Generation mode/control option の consumer

| control group | 登録 scope | consumer / backend mapping | scope 判定 |
| --- | --- | --- | --- |
| `--generation-mode` | `generate` の6 text backend | completions/chat-completions の API mode と request format を選択。Ollama は選択 route に応じて native/OpenAI-compatible adapter を構成 | request-body を受け取る typed create command は mode option の代わりに command 自体が API operation を選ぶ |
| `--max-tokens`, `--temperature`, `--top-p` | `generate`、OpenAI-compatible completions/chat create、Responses create (KoboldCpp/LM Studio/llama.cpp/Ollama)、LM Studio/Ollama native create。`--max-tokens` は messages create も対象 | explicit request override は各 API schema に合わせる。generate は TG/KoboldCpp/Ollama/native/OpenAI-compatible adapters の設定へ写像 | LM Studio native-chat を含む各登録先に parser/body mapping regression がある。未指定値は raw request JSON に追加しない |
| `--presence-penalty`, `--frequency-penalty`, `--stop-sequence`, `--seed` | backend/API semantics に応じ、text generate、OpenAI-compatible create、messages、Ollama native create、Stable Diffusion seed に限定 | presence/frequency は `presence_penalty` / `frequency_penalty`、stop は endpoint 固有 field、seed は provider seed field へ写像 | KoboldCpp frequency penalty など意味が異なる組合せは登録しない。stop/seed の unsupported action は CLI と INI schema が拒否 |
| TG/KoboldCpp shared sampler | `generate` の Text Generation Web UI/KoboldCpp のみ | backend の共通 sampler config と request serializers が tfs、top-a、top-k/min-p、DRY、Mirostat、repetition/dynamic temperature 等を provider field へ写像 | 同じ意味・wire field を共有する2 backend に限定し、他 backend に登録しない |
| generation post-processing | `generate` の6 text backend | 最小追加 token/継続回数、reasoning marker stripping、code-block extraction を iteration/output pipeline が消費 | API body control と出力後処理を区別し、他 command/action は受理しない |

### Shared generation input option consumer map

| Option | Registered scope | Consumer | Mode rule / regression |
| --- | --- | --- | --- |
| `--prompt`, `--prompt-file` | generate と明示された非-generate task | generation adapter、embedding/tokenize/editor/speech の各入力 consumer | task ごとの入力 source に限定。詳細 scope は source option table の gate 欄 |
| `--chat-file` | `generate` の6 text backend | chat-completions conversation history reader/writer | completions mode では CLI/INI とも拒否。`rejects_shared_text_generation_inputs_outside_their_mode*` |
| `--generation-prefix`, `--generation-suffix` | `generate` の6 text backend | completions prompt builder / output post-processing | chat-completions mode では CLI/INI とも拒否。同 regression cases |
| `--paragraphs-file` | `generate` の6 text backend | iteration phase loader | completions/chat-completions 両 mode に適用 |

2026-12-07 の source audit では option group の gate、CLI/INI explicit-value detection、request override helpers、backend serializers、既存 parser/body tests を照合しました。仕様が宣言する LM Studio native-chat の max-token/temperature/top-p scope は source にも登録され、mapping regression に含まれます。accepted-but-unused option は見つかりませんでした。既存テストは確認のみで、この audit では再実行していません。

**一件の網羅判定条件:** 台帳の source gate が実 parser/INI scope と一致し、明示値が intended consumer へ変換されること、未対応 backend/action では受理されないこと、default と検証条件が仕様に記載され、各経路に対応する test があること。未実行 test、live backend でのみ決まる挙動、version/feature 差は未確認として残します。機械的 inventory gate は option 名と直接 binding のみを検査し、この意味上の判定を代替しません。
要求と移行方針は [`CLI_DESIGN.md`](CLI_DESIGN.md)、課題と残る監査は [`ISSUES.md`](ISSUES.md) の ISS-038 を参照してください。

| 現行 option | 登録 group | 宣言 default expression | 設定 binding / notifier / consumer | source registration gate |
| --- | --- | --- | --- | --- |
| `--help` | 一般設定 | `—` | `consumer: help parser` | `unconditional` |
| `--backend` | 一般設定 | `""` | `consumer: backend dispatcher (variables_map)` | `unconditional` |
| `--path-base` | 一般設定 | `"."` | `cfg.base_path` | `unconditional` |
| `--logging-level` | 一般設定 | `"info"` | `notifier: log_level_notifier` | `unconditional` |
| `--logging-file` | 一般設定 | `"log"` | `cfg.log_file` | `unconditional` |
| `--config` | 一般設定 | `"config.ini"` | `cfg.config_file` | `unconditional` |
| `--logging-console` | 一般設定 | `false` | `cfg.verbose` | `unconditional` |
| `--security-allow-process-exec` | 一般設定 | `false` | `cfg.allow_process_exec` | `unconditional` |
| `--iteration-count` | 一般設定 | `1` | `cfg.number_iterations` | `unconditional` |
| `--variable` | 一般設定 | `—` | `notifier: cfg.user_defined_variables` | `unconditional` |
| `--iteration-phases` | 一般設定 | `std::vector<std::string>{ "" }` | `notifier: cfg.phases` | `unconditional` |
| `--random-seed` | 一般設定 | `-1` | `cfg.seed` | `unconditional` |
| `--presence-penalty` | Shared text generation penalty | omitted | TG/KoboldCpp request `presence_penalty`; Ollama native `options.presence_penalty`; OpenAI-compatible create request field | text `generate`, OpenAI-compatible completion/chat create, Ollama native chat/generate create |
| `--max-tokens` | Text generation request values | `—` | `notifier: cfg.text_generation.max_tokens` | `all_options || (text_backend && (command == "generate" || ((command == "completions" || command == "chat-completions") && action == "create"))) || (command == "responses" && action == "create" && (backend == "koboldcpp" || backend == "lm-studio" || backend == "llama-cpp" || backend == "ollama")) || (text_backend && command == "messages" && action == "create") || (command == "native-chat" && action == "create" && (backend == "lm-studio" || backend == "ollama")) || (command == "native-generate" && action == "create" && backend == "ollama")` |
| `--stop-sequence` | Text generation request values | `—` | `notifier: TG/Kobold config for generate; consumer: command request builder (variables_map) otherwise` | `all_options || (text_backend && (command == "generate" || (command == "messages" && action == "create") || ((command == "completions" || command == "chat-completions") && action == "create"))) || (command == "native-chat" && action == "create" && backend == "ollama") || (command == "native-generate" && action == "create" && backend == "ollama")` |
| `--temperature` | Text generation request values | `—` | `notifier: cfg.text_generation.temperature` | `all_options || (text_backend && (command == "generate" || ((command == "completions" || command == "chat-completions") && action == "create"))) || (command == "responses" && action == "create" && (backend == "koboldcpp" || backend == "lm-studio" || backend == "llama-cpp" || backend == "ollama")) || (command == "native-chat" && action == "create" && (backend == "lm-studio" || backend == "ollama")) || (command == "native-generate" && action == "create" && backend == "ollama")` |
| `--top-p` | Text generation request values | `—` | `notifier: cfg.text_generation.top_p` | `all_options || (text_backend && (command == "generate" || ((command == "completions" || command == "chat-completions") && action == "create"))) || (command == "responses" && action == "create" && (backend == "koboldcpp" || backend == "lm-studio" || backend == "llama-cpp" || backend == "ollama")) || (command == "native-chat" && action == "create" && (backend == "lm-studio" || backend == "ollama")) || (command == "native-generate" && action == "create" && backend == "ollama")` |
| `--tail-free-sampling` | Shared text generation behavior | `1.0` | `notifier: cfg.tg.common.tfs or cfg.kc.common.tfs` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--top-a` | Shared text generation behavior | `backend == "text-generation-webui" ? 0.0 : 1.0` | `notifier: cfg.tg.common.top_a or cfg.kc.common.top_a` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--top-n-sigma` | Shared text generation behavior | `0.0` | `notifier: cfg.tg.common.top_n_sigma or cfg.kc.common.nsigma` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--repetition-penalty` | Shared text generation behavior | `1.0` | `notifier: cfg.tg.common.repetition_penalty or cfg.kc.common.rep_pen` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--seed` | Generation seed | — | `notifier: cfg.text_generation.seed`; `generate` maps to `cfg.tg.common.seed` / `cfg.kc.common.sampler_seed` / `cfg.stable_diffusion.common.seed` | `all_options || (command == "generate" && (text_backend || backend == "stable-diffusion-webui")) || (text_backend && (command == "completions" || command == "chat-completions") && action == "create")` |
| `--smoothing-factor` | Shared text generation behavior | `0.0` | `notifier: cfg.tg.common.smoothing_factor or cfg.kc.common.smoothing_factor` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--xtc-threshold` | Shared text generation behavior | `0.1` | `notifier: cfg.tg.common.xtc_threshold or cfg.kc.common.xtc_threshold` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--xtc-probability` | Shared text generation behavior | `0.0` | `notifier: cfg.tg.common.xtc_probability or cfg.kc.common.xtc_probability` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--dry-multiplier` | Shared text generation behavior | `0.0` | `notifier: cfg.tg.common.dry_multiplier or cfg.kc.common.dry_multiplier` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--dry-allowed-length` | Shared text generation behavior | `2` | `notifier: cfg.tg.common.dry_allowed_length or cfg.kc.common.dry_allowed_length` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--dry-base` | Shared text generation behavior | `1.75` | `notifier: cfg.tg.common.dry_base or cfg.kc.common.dry_base` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--dry-sequence-breakers` | Shared text generation behavior | Text Generation Web UI: `default_dry_sequence_breakers`; KoboldCpp: empty | `notifier: cfg.tg.common.dry_sequence_breakers as JSON-array string or cfg.kc.common.dry_sequence_breakers as string array` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--mirostat-tau` | Shared text generation behavior | `backend == "text-generation-webui" ? 5.0 : 0.0` | `notifier: cfg.tg.common.mirostat_tau or cfg.kc.common.mirostat_tau` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--mirostat-eta` | Shared text generation behavior | `backend == "text-generation-webui" ? 0.1 : 0.0` | `notifier: cfg.tg.common.mirostat_eta or cfg.kc.common.mirostat_eta` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--mirostat-mode` | Shared text generation behavior | `0` | `notifier: cfg.tg.common.mirostat_mode or cfg.kc.common.mirostat` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--top-k` | Shared text generation behavior | `0` | `notifier: cfg.tg.common.top_k or cfg.kc.common.top_k` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--min-p` | Shared text generation behavior | `0.0` | `notifier: cfg.tg.common.min_p or cfg.kc.common.min_p` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--typical-p` | Shared text generation behavior | `1.0` | `notifier: cfg.tg.common.typical_p or cfg.kc.common.typical` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--ban-end-of-sequence-token` | Text generation behavior | `—` | `notifier: cfg.tg.common.ban_eos_token or cfg.kc.common.use_default_badwordsids` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--repetition-penalty-range` | Text generation behavior | `—` | `notifier: cfg.tg.common.repetition_penalty_range or cfg.kc.common.rep_pen_range` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--backend-host` | バックエンド接続 | `"localhost"` | `cfg.backend_connection.host` | `all_options || backend_host_port_command` |
| `--backend-port` | バックエンド接続 | `"5000"` | `cfg.backend_connection.port` | `all_options || backend_host_port_command` |
| `--api-key` | Backend API authentication | `""` | `cfg.backend_connection.api_key` | `api_key_command` (vLLM root-level `server` actions outside guarded prefixes (`/v1`, `/v2`, `/inference`, `/cohere`), `health check|ready`, and `tokenize encode|decode`; Ollama local account/cloud, health check and blob operations, and KoboldCpp public model/info operations, `speech speakers`, `server properties`, and `server shutdown` exclude it; KoboldCpp `speech create --http-path /tts_to_audio` rejects it because XTTS does not use the password; local process `server start|stop` do not register backend connection options; vLLM token-generation abort rejects the key when the non-authenticated `/abort_requests` alias is selected; `models list` requires an explicit non-public `--models-target`; `models model` retains the partly protected route credential) |
| `--png-file` | PNG | `—` | `cfg.png.png_file` | `all_options || command == "png"` |
| `--executable` | Server process | `""` | `cfg.proc.server_executable_file` | `all_options || (command == "server" && action in {"start", "stop"})` |
| `--arguments` | Server startup readiness | `—` | `cfg.proc.server_arguments` | `all_options || (command == "server" && action == "start")` |
| `--ready-host` | Server startup readiness | `"localhost"` | `cfg.proc.server_host` | `all_options || (command == "server" && action == "start")` |
| `--ready-port` | Server startup readiness | `"5000"` | `cfg.proc.server_port` | `all_options || (command == "server" && action == "start")` |
| `--ready-retry-count` | Server startup readiness | `60` | `cfg.proc.server_max_retries` | `all_options || (command == "server" && action == "start")` |
| `--ready-retry-delay-ms` | Server startup readiness | `1000` | `cfg.proc.server_wait_ms` | `all_options || (command == "server" && action == "start")` |
| `--network-connect-timeout` | ネットワーク | `10` | `cfg.timeout_connect` | `all_options || backend_connection_command || (command == "robot-policy" && action == "session" && backend == "vllm")` |
| `--network-request-timeout` | ネットワーク | `0` | `cfg.timeout_request` | `all_options || backend_connection_command || (command == "robot-policy" && action == "session" && backend == "vllm")` |
| `--http-path` | HTTP route override | `"/"` | `cfg.llm.api_path` | `http_path_command` (speech transcribe only KoboldCpp/llama.cpp; TG/vLLM/Ollama use fixed routes); `all_options` |
| `--http-method` | HTTP method override | `"GET"` | `cfg.llm.api_method` | `(command == "backend-api" && (action == "request" || action == "stream")) || (command == "server" && action == "ping" && backend == "vllm") || (command == "health" && action == "check" && backend == "ollama"); all_options` |
| `--request-json` | JSON request body | `""` | `cfg.llm.api_options` | `request_json_command`: backend-api request/stream on supported LLM backends and mcp on KoboldCpp; completions/chat-completions/messages create on six text backends; chat-completions count-tokens on llama.cpp and messages count-tokens on vLLM/llama.cpp; responses create on KoboldCpp/LM Studio/llama.cpp/Ollama, compact on Ollama, and count-tokens on llama.cpp; decisions create on LM Studio/vLLM; vertex-ai predict on llama.cpp; systemone create on LM Studio/vLLM/Ollama; native-chat create on LM Studio/Ollama and native-generate create on Ollama; Cohere Chat create/stream on vLLM; completion create/infill complete on llama.cpp; speech create on llama.cpp/KoboldCpp/Ollama/vLLM, batch/stream/duplex on vLLM, and transcribe/translate on Text Generation Web UI/KoboldCpp/vLLM/Ollama; music prepare/generate/transcribe on KoboldCpp; audio generate on vLLM; images generate on Text Generation Web UI/KoboldCpp/vLLM, edit on KoboldCpp/vLLM, segment on vLLM, and interrogate/progress/cached-result/upscale/upscale-batch on KoboldCpp; videos create/create-sync/segment/depth/bodies/stream/stream-output on vLLM; robot-policy session on vLLM; server invocations/fault-tolerance-apply/omni-sleep/omni-wake-up/run on vLLM; batch-chat/rerank/pooling/classify/score/generative-score/token-generation/render/derender/cohere-embed create on vLLM (rerank also llama.cpp); chat-control reasoning-end/stream-session lookup/apply-template create/loras set on llama.cpp; moderations create/logits get/chat-prompt create on Text Generation Web UI; generation stream/check/abort/logprobs on KoboldCpp; admin-state save/load, shared-story status/set, and server-saves load/save on KoboldCpp; editor synthesis/multi-synthesis/dictionary-add/dictionary-update on Style-Bert-VITS2; `all_options` |
| `--output-file` | Generated or downloaded output destination | `"output"` | `cfg.llm.output_file` | `generate (text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama); images generate (koboldcpp|vllm), edit (koboldcpp|vllm), upscale|upscale-batch (koboldcpp); videos create-sync|stream-output|content|depth|bodies (vllm); speech create (koboldcpp|llama-cpp|ollama|vllm), batch|stream (vllm); audio generate (vllm); music generate (koboldcpp); all_options` |
| `--prompt` | Prompt text | `""` | `notifier: cfg.llm.prompt` | `generation_input; command == "speech" && action == "stream" && backend == "vllm"; command == "embeddings" && action == "create" && embedding_backend; command == "tokenize" && action == "encode"                     && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"); all_options; command == "editor" && (action == "g2p" || action == "normalize")` |
| `--prompt-file` | Prompt file | `"prompt"` | `cfg.llm.prompt_file` | `generation_input; command == "speech" && action == "stream" && backend == "vllm"; all_options; command == "editor" && (action == "g2p" || action == "normalize")` |
| `--chat-file` | Text generation input | `""` | `cfg.llm.chat_file` | `generation_input; all_options` |
| `--generation-prefix` | Text generation input | `""` | `notifier: cfg.llm.generation_prefix` | `generation_input; all_options` |
| `--generation-suffix` | Text generation input | `""` | `notifier: cfg.llm.generation_suffix` | `generation_input; all_options` |
| `--paragraphs-file` | Text generation input | `""` | `cfg.llm.paragraphs_file` | `generation_input; all_options` |
| `--input-image` | Image task input | `""` | `cfg.llm.image_file` | `generation_input || image_operation (includes vLLM images segment/edit); all_options` |
| `--input-images` | Image task input | `—` | `notifier: cfg.llm.image_files` | `command == "images" && action == "edit" && (backend == "koboldcpp" || backend == "vllm") || (command == "images" && action == "upscale-batch" && backend == "koboldcpp"); all_options` |
| `--input-mask` | Image edit input | `""` | `cfg.llm.image_mask_file` | `command == "images" && action == "edit" && (backend == "koboldcpp" || backend == "vllm"); all_options` |
| `--input-audio` | Audio task input | `""` | `cfg.llm.audio_file` | `audio_generation || (command == "music" && action == "transcribe" && backend == "koboldcpp") || (command == "speech" && action == "transcribe" && backend in {text-generation-webui, koboldcpp, vllm, ollama}) || (command == "speech" && action == "translate" && backend in {vllm, ollama}) || (command == "speech" && action == "realtime-transcribe" && backend in {llama-cpp, vllm}) || (command == "voices" && action == "upload" && backend == "vllm"); all_options` |
| `--video-id` | vLLM-Omni video ID | `""` | `cfg.vllm_omni_video.video_id` | `command == "videos" && (action == "show" || action == "content" || action == "delete") && backend == "vllm"; all_options` |
| `--video-variant` | vLLM-Omni video content variant | `"video"` | `cfg.vllm_omni_video.content_variant` | `command == "videos" && action == "content" && backend == "vllm"; all_options` |
| `--video-upload` | vLLM-Omni video file upload | `—` | `notifier: cfg.vllm_omni_video.upload_files` | `command == "videos" && (action == "create" || action == "create-sync") && backend == "vllm"; all_options` |
| `--video-frames-file` | vLLM-Omni video bodies JSON file parts | `""` | `cfg.vllm_omni_video.frames_file` | `command == "videos" && action == "bodies" && backend == "vllm"; all_options` |
| `--video-stream-events-file` | vLLM-Omni streaming video input | `""` | `cfg.vllm_omni_video.stream_events_file` | `command == "videos" && action == "stream" && backend == "vllm"; all_options` |
| `--video-output-controls-file` | vLLM-Omni streaming video output controls | `""` | `cfg.vllm_omni_video.output_controls_file` | `command == "videos" && action == "stream-output" && backend == "vllm"; all_options` |
| `--video-intrinsics-file` | vLLM-Omni video bodies JSON file parts | `""` | `cfg.vllm_omni_video.intrinsics_file` | `command == "videos" && action == "bodies" && backend == "vllm"; all_options` |
| `--voice-name` | vLLM-Omni voice registry name | `""` | `cfg.vllm_omni_voice.name` | `(command == "voices" && backend == "vllm" && (action == "upload" || action == "delete")); all_options` |
| `--consent-record-id` | vLLM-Omni voice upload | `""` | `cfg.vllm_omni_voice.consent_record_id` | `command == "voices" && backend == "vllm" && action == "upload"; all_options` |
| `--voice-reference-text` | vLLM-Omni voice upload | `""` | `cfg.vllm_omni_voice.reference_text` | `command == "voices" && backend == "vllm" && action == "upload"; all_options` |
| `--voice-description` | vLLM-Omni voice upload | `""` | `cfg.vllm_omni_voice.description` | `command == "voices" && backend == "vllm" && action == "upload"; all_options` |
| `--replace-voice` | vLLM-Omni voice upload | `false` | `cfg.vllm_omni_voice.replace_existing` | `command == "voices" && backend == "vllm" && action == "upload"; all_options` |
| `--input-video` | Video task input | `""` | `cfg.llm.video_file` | `video_generation || (command == "videos" && (action == "segment" || action == "depth" || action == "bodies") && backend == "vllm"); all_options` |
| `--llama-cpp-slot-id` | llama.cpp slot cache selection | `-1` | `cfg.llama_cpp.slot_id` | `backend == "llama-cpp" && command == "slot-cache"; all_options` |
| `--llama-cpp-slot-cache-file` | llama.cpp slot cache file | `""` | `cfg.llama_cpp.slot_cache_file` | `backend == "llama-cpp" && command == "slot-cache" && (action == "save" || action == "restore"); all_options` |
| `--llama-cpp-fail-on-no-slot` | llama.cpp slot availability | `false` | `cfg.llama_cpp.fail_on_no_slot` | `backend == "llama-cpp" && command == "server" && action == "slots"; all_options` |
| `--llama-cpp-conversation-id` | llama.cpp resumable completion / stream session | `""` | `cfg.llama_cpp.conversation_id` | `(backend == "llama-cpp" && command == "completion" && action == "create") || (backend == "llama-cpp" && command == "stream-session" && (action == "resume" || action == "cancel")); all_options`; native completion requires request JSON `stream: true` |
| `--llama-cpp-stream-offset` | llama.cpp stream resume | `0` | `cfg.llama_cpp.stream_offset` | `backend == "llama-cpp" && command == "stream-session" && action == "resume"; all_options` |
| `--llama-cpp-realtime-sample-rate` | realtime audio | `0` | `cfg.llama_cpp.realtime_sample_rate` | `((backend == "llama-cpp" || backend == "vllm") && command == "speech" && action == "realtime-transcribe"); all_options` |
| `--tokenize-target` | tokenize | `—` | `cfg.llm.tokenize_target` | `command == "tokenize" && action == "encode"                     && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"); all_options` |
| `--tokenize-json` | tokenize | `""` | `cfg.llm.tokenize_options` | `command == "tokenize" && action == "encode"                     && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"); all_options` |
| `--detokenize-target` | Detokenize | `—` | `cfg.llm.detokenize_target` | `command == "tokenize" && action == "decode"                     && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"); all_options` |
| `--token-ids` | Detokenize | `—` | `notifier: cfg.llm.token_ids` | `command == "tokenize" && action == "decode"                     && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"); all_options` |
| `--websocket-send` | Backend WebSocket | `—` | `notifier: cfg.llm.api_websocket_messages` | `(command == "backend-api" && action == "websocket") || (command == "speech" && action == "duplex" && backend == "vllm"); all_options` |
| `--websocket-send-binary-file` | Backend WebSocket | `—` | notifier appends values to `cfg.llm.api_websocket_binary_files` | `command == "backend-api" && action == "websocket"; all_options` |
| `--websocket-receive-count` | Backend WebSocket | `1` | `cfg.llm.api_websocket_receive_count` | `command == "backend-api" && action == "websocket"; all_options` |
| `--embedding-target` | Embeddings | `—` | `cfg.llm.embedding_target` | `command == "embeddings" && action == "create" && embedding_backend; all_options` |
| `--embedding-input` | Embeddings | `—` | `notifier: cfg.llm.embedding_inputs` | `command == "embeddings" && action == "create" && embedding_backend; all_options` |
| `--embedding-options` | Embeddings | `""` | `cfg.llm.embedding_options` | `command == "embeddings" && action == "create" && embedding_backend; all_options` |
| `--embedding-token-ids` | Text Generation Web UI token embeddings | `""` | `cfg.llm.embedding_token_ids` | `command == "embeddings" && action == "create" && backend == "text-generation-webui"; all_options` |
| `--koboldcpp-json-to-grammar` | Grammar conversion | `""` | `cfg.kc.json_to_grammar_options` | `all_options; command == "grammar" && backend == "koboldcpp"` |
| `--text-generation-webui-admin-key` | Text Generation Web UI administration | `""` | `cfg.tg.admin_api_key` | `all_options; backend == "text-generation-webui" && ((command == "models" && (action == "load" || action == "unload"))                 || (command == "loras" && (action == "load" || action == "unload")))` |
| `--text-generation-webui-usage-start-date` | Text Generation Web UI billing usage | `""` | `cfg.tg.billing_start_date` | `backend == "text-generation-webui" && command == "usage" && action == "show"; all_options` |
| `--text-generation-webui-usage-end-date` | Text Generation Web UI billing usage | `""` | `cfg.tg.billing_end_date` | `backend == "text-generation-webui" && command == "usage" && action == "show"; all_options` |
| `--request-body-file` | Raw request body file | `""` | `cfg.llm.api_body_file` | `raw_request_body_command; all_options` |
| `--ollama-blob-digest` | Ollama blobs | `""` | `cfg.ollama.blob_digest` | `backend == "ollama" && command == "blobs" && (action == "exists" || action == "create"); all_options` |
| `--ollama-account-encoded-key` | Ollama account | `""` | `cfg.ollama.account_encoded_key` | `backend == "ollama" && command == "account" && action == "disconnect"; all_options` |
| `--model` | Model selection | `""` | `cfg.llm.model` | `all_options || model_option_command (includes vLLM render and cohere-embed create plus cohere-chat create/stream; speech create on llama.cpp (JSON request only)/Ollama/vLLM, batch/stream/duplex on vLLM, transcribe on Text Generation Web UI/vLLM/Ollama, translate on vLLM/Ollama, and vLLM realtime-transcribe; audio generate on vLLM; images generate/segment/edit and videos create/create-sync/segment/depth/bodies/stream/stream-output; llama.cpp loras list filters with the /lora-adapters model query, while llama.cpp speech realtime-transcribe and KoboldCpp loras list do not consume a model)` |
| `--koboldcpp-config-filename` | KoboldCpp configuration reload | `""` | `cfg.kc.config_filename` | `command == "models" && action == "reload-config" && backend == "koboldcpp"; all_options` |
| `--http-headers` | HTTP request headers | `""` | `cfg.http_headers` | `http_headers_command (KoboldCpp grammar convert; generate on all six text backends; llama.cpp completion create, infill complete, chat-control reasoning-end, and stream-session resume|lookup|cancel; KoboldCpp generation stream|check|abort|logprobs; web search on KoboldCpp and Ollama, and web fetch on Ollama; models list on text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama and models openai-list on text-generation-webui|koboldcpp|lm-studio|ollama and openai-show on text-generation-webui|ollama and recommendations on ollama; cloud status, usage show, and balance show on ollama; Text Generation Web UI usage show, moderations create, images generate, models info|load|unload, generation stop, logits get, chat-prompt create, and loras list|load|unload; backend-api request|stream|handshake|websocket, backend-api mcp on koboldcpp, Ollama blobs exists|create and responses compact; Responses create on koboldcpp|lm-studio|llama-cpp|ollama, and Responses/Chat Completions count-tokens on llama-cpp and Anthropic Messages count-tokens on vllm|llama-cpp; Vertex AI predict on llama-cpp; native-chat create on LM Studio and Ollama; native-generate create on Ollama; embeddings create on text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama; tokenize encode\|decode on text-generation-webui|koboldcpp|llama-cpp|vllm; KoboldCpp models info, model, max-length, max-context-length, soft-prompt, soft-prompts-list, version, true-max-context-length, performance, preloadstory, show, running, ollama-version, admin-list, and reload-config; KoboldCpp admin-state check|save|load|clear; Ollama models show|running|version|ollama-version|create|copy|delete|pull|push|recommendations; cloud status on ollama; LM Studio models show|load|unload|download|download-status; llama.cpp models load|unload|download|delete; speech create on koboldcpp|llama-cpp|ollama|vllm, speech speakers on koboldcpp, voices list|upload|delete on vllm, speech batch on vllm, speech transcribe on text-generation-webui|koboldcpp|llama-cpp|vllm|ollama, speech translate on vllm|ollama, music prepare|generate|transcribe on koboldcpp; audio generate on vllm; health check|ready on vllm and health check on text-generation-webui|llama-cpp|Ollama; task APIs: vLLM batch-chat, rerank, pooling, classify, score, generative-score, token-generation, render, derender, cohere-embed, LM Studio/vLLM decisions, LM Studio/Ollama/vLLM systemone, and llama.cpp rerank; supported LLM HTTP operations including KoboldCpp Anthropic Messages and server properties, llama.cpp server metrics|properties, slots, slot-cache save|restore|erase, and apply-template create, images generate|edit|interrogate|models|loras|options|latent-upscale-modes|progress|cached-result|samplers|schedulers|upscalers|upscale|upscale-batch, vLLM loras list, load, unload, sagemaker-load, sagemaker-unload and llama.cpp loras list and set, all vLLM server API actions (excluding process start|stop), images generate|segment|edit and videos create|create-sync|list|show|content|delete|segment|depth|bodies|stream|stream-output, robot-policy session, WebSocket handshake and realtime speech; all Stable Diffusion API HTTP/WebSocket operations; and all ComfyUI HTTP/WebSocket actions and generate --backend comfyui; Style-Bert-VITS2 generate, typed editor actions, and models editor-list); stable_diffusion_generation_headers_command (generate on Stable Diffusion WebUI); all_options` |
| `--completions-target` | Generation endpoint targets | `—` | `cfg.llm.completions_target` | `generation_input; all_options` |
| `--token-count-target` | Generation endpoint targets | `—` | `cfg.llm.token_count_target` | `generation_input; all_options` |
| `--chat-completions-target` | Generation endpoint targets | `—` | `cfg.llm.chat_completions_target` | `generation_input; all_options` |
| `--models-target` | Model list endpoint | `—` | `cfg.llm.models_target` | `command == "models" && action == "list"                     && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"                         || backend == "llama-cpp" || backend == "vllm" || backend == "ollama"); all_options` |
| `--request-content-type` | Request content type | `""` | `cfg.llm.api_content_type` | `explicit_content_type_command; all_options` (backend-api mcp uses fixed application/json and does not accept this option) |
| `--ollama-usage-range` | Ollama cloud usage | `"7d"` | `cfg.ollama.usage_range` | `backend == "ollama" && command == "usage" && action == "show"; all_options` |
| `--ollama-usage-scope` | Ollama cloud usage | `"self"` | `cfg.ollama.usage_scope` | `backend == "ollama" && command == "usage" && action == "show"; all_options` |
| `--ollama-usage-group-by` | Ollama cloud usage | `""` | `cfg.ollama.usage_group_by` | `backend == "ollama" && command == "usage" && action == "show"; all_options` |
| `--ollama-web-target` | Ollama web target | `"hosted"` | `cfg.ollama.web_target` | `backend == "ollama" && command == "web" && (action == "search" || action == "fetch"); all_options` |
| `--query` | Web search | `""` | `cfg.llm.web_query` | `command == "web" && action == "search" && backend in {ollama,koboldcpp}; all_options` |
| `--ollama-web-max-results` | Ollama web search | `5` | `cfg.ollama.web_max_results` | `backend == "ollama" && command == "web" && action == "search"; all_options` |
| `--ollama-web-url` | Ollama web fetch | `""` | `cfg.ollama.web_url` | `backend == "ollama" && command == "web" && action == "fetch"; all_options` |
| `--ollama-running-models-target` | Ollama running models | `—` | `cfg.ollama.running_models_target` | `backend == "ollama" && command == "models" && action == "running"; all_options` |
| `--ollama-model-info-target` | Ollama model info | `—` | `cfg.ollama.model_info_target` | `backend == "ollama" && command == "models" && action == "show"; all_options` |
| `--ollama-model-info-json` | Ollama model info | `""` | `cfg.ollama.model_info_options` | `backend == "ollama" && command == "models" && action == "show"; all_options` |
| `--ollama-model-action-target` | Ollama model action | `—` | `cfg.ollama.model_action_target` | `backend == "ollama" && command == "models" && (action == "pull" || action == "push"); all_options` |
| `--model-action-json` | Model action request | `""` | `cfg.llm.model_action_options` | `model_action_json_command` (includes optional llama.cpp `models delete` sidecar body); `all_options` |
| `--vllm-server-pause-mode` | vLLM server | `"abort"` | `cfg.vllm.pause_mode` | `backend == "vllm" && command == "server" && action == "pause"; all_options` |
| `--vllm-server-health-timeout-seconds` | vLLM generation readiness | `—` | `notifier: cfg.vllm.health_timeout_s` | `backend == "vllm" && command == "health" && action == "ready"; all_options` |
| `--vllm-server-checkpoint-mode` | vLLM server | `"wait"` | `cfg.vllm.checkpoint_mode` | `backend == "vllm" && command == "server" && action == "checkpoint-prepare"; all_options` |
| `--vllm-server-sleep-level` | vLLM server | `1` | `cfg.vllm.sleep_level` | `backend == "vllm" && command == "server" && action == "sleep"; all_options` |
| `--vllm-server-sleep-mode` | vLLM server | `"abort"` | `cfg.vllm.sleep_mode` | `backend == "vllm" && command == "server" && action == "sleep"; all_options` |
| `--vllm-server-sleep-reset-connector` | vLLM server | `true` | `cfg.vllm.sleep_reset_connector` | `backend == "vllm" && command == "server" && action in {"sleep", "release-kv-cache"}; all_options` |
| `--vllm-server-reset-running-requests` | vLLM server | `false` | `cfg.vllm.reset_running_requests` | `backend == "vllm" && command == "server" && action == "reset-prefix-cache"; all_options` |
| `--vllm-server-reset-external-cache` | vLLM server | `false` | `cfg.vllm.reset_external_cache` | `backend == "vllm" && command == "server" && action == "reset-prefix-cache"; all_options` |
| `--vllm-server-profile-options` | vLLM server | `""` | `cfg.vllm.profile_options` | `backend == "vllm" && command == "server" && action == "start-profile"; all_options` |
| `--vllm-server-elastic-ep-options` | vLLM server | `""` | `cfg.vllm.elastic_ep_options` | `backend == "vllm" && command == "server" && action == "scale-elastic-ep"; all_options` |
| `--vllm-server-weight-transfer-options` | vLLM server | `""` | `cfg.vllm.weight_transfer_options` | `backend == "vllm" && command == "server" && action in {"init-weight-transfer", "start-weight-update", "start-draft-weight-update", "update-weights", "finish-weight-update", "set-weight-version", "shutdown-weight-transfer"}; all_options` |
| `--vllm-omni-duplex-response-count` | vLLM-Omni full-duplex session | `1` | `cfg.vllm_omni_duplex.response_count` | `command == "speech" && action == "duplex" && backend == "vllm"; all_options` |
| `--vllm-omni-duplex-session-id` | vLLM-Omni full-duplex resume | — | `cfg.vllm_omni_duplex.resume_session_id` | `command == "speech" && action == "duplex" && backend == "vllm"; all_options` |
| `--vllm-omni-duplex-resume-token` | vLLM-Omni full-duplex resume | — | `cfg.vllm_omni_duplex.resume_token` | `command == "speech" && action == "duplex" && backend == "vllm"; all_options` |
| `--vllm-omni-duplex-last-server-event-seq` | vLLM-Omni full-duplex resume | — | `notifier: cfg.vllm_omni_duplex.last_received_server_event_seq` | `command == "speech" && action == "duplex" && backend == "vllm"; all_options` |
| `--vllm-server-collective-rpc-options` | vLLM server | `""` | `cfg.vllm.collective_rpc_options` | `backend == "vllm" && command == "server" && action == "collective-rpc"; all_options` |
| `--vllm-server-weight-checker-options` | vLLM server | `""` | `cfg.vllm.weight_checker_options` | `backend == "vllm" && command == "server" && action == "weight-checker"; all_options` |
| `--vllm-server-wake-up-tags` | vLLM server | `—` | `notifier: cfg.vllm.wake_up_tags` | `backend == "vllm" && command == "server" && action == "wake-up"; all_options` |
| `--vllm-server-abort-request-ids` | vLLM server | `—` | `notifier: cfg.vllm.abort_request_ids` | `backend == "vllm" && command == "server" && action in {"abort-requests", "abort-token-requests"}; all_options` |
| `--vllm-server-world-size-include-data-parallelism` | vLLM server | `true` | `cfg.vllm.world_size_include_dp` | `backend == "vllm" && command == "server" && action == "world-size"; all_options` |
| `--min-completion-tokens` | Text generation behavior | `256` | `cfg.llm.min_completion_tokens` | `command == "generate" && text_backend; all_options` |
| `--max-completion-iterations` | Text generation behavior | `5` | `cfg.llm.max_completion_iterations` | `command == "generate" && text_backend; all_options` |
| `--reasoning-prefix` | Text generation behavior | `""` | `notifier: cfg.llm.reasoning_prefix` | `command == "generate" && text_backend; all_options` |
| `--reasoning-suffix` | Text generation behavior | `""` | `notifier: cfg.llm.reasoning_suffix` | `command == "generate" && text_backend; all_options` |
| `--code-block-extract` | Text generation behavior | `false` | `cfg.llm.code_block_extract` | `command == "generate" && text_backend; all_options` |
| `--generation-mode` | Text generation behavior | `"completions"` | `notifier: cfg.llm.mode` | `command == "generate" && text_backend; all_options` |
| `--text-generation-webui-echo` | Text Generation Web UI (text-generation-webui) | `false` | `cfg.tg.completions.echo` | `all_options || (command == "generate" && backend == "text-generation-webui")`; reject when `mode == "chat-completions"` |
| `--frequency-penalty` | Text Generation Web UI, LM Studio, llama.cpp, vLLM, Ollama | omitted | TG/OpenAI-compatible `frequency_penalty`; Ollama `options.frequency_penalty` | text `generate`, OpenAI-compatible completion/chat create, Ollama native chat/generate create; excludes KoboldCpp because the field aliases `presence_penalty` |
| `--text-generation-webui-logprobs` | Text Generation Web UI (text-generation-webui) | `0.0` | `cfg.tg.completions.logprobs` | `all_options || (command == "generate" && backend == "text-generation-webui")`; reject when `mode == "chat-completions"` |
| `--text-generation-webui-response-count` | Text Generation Web UI (text-generation-webui) | `1` | `cfg.tg.completions.n` | `all_options || (command == "generate" && backend == "text-generation-webui")`; reject when `mode == "chat-completions"` or `stream == true` |
| `--text-generation-webui-stream` | Text Generation Web UI (text-generation-webui) | `false` | `cfg.tg.common.stream` | `all_options || (command == "generate" && backend == "text-generation-webui")`; reject when `mode == "chat-completions"` |
| `--text-generation-webui-suffix` | Text Generation Web UI (text-generation-webui) | `""` | `cfg.tg.completions.suffix` | `all_options || (command == "generate" && backend == "text-generation-webui")`; reject when `mode == "chat-completions"` |
| `--text-generation-webui-dynamic-temperature-low` | Text Generation Web UI (text-generation-webui) | `0.75` | `cfg.tg.common.dynatemp_low` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-dynamic-temperature-high` | Text Generation Web UI (text-generation-webui) | `1.25` | `cfg.tg.common.dynatemp_high` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--dynamic-temperature-exponent` | Shared text generation behavior | `1.0` | `notifier: cfg.tg.common.dynatemp_exponent or cfg.kc.common.dynatemp_exponent` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp"))` |
| `--text-generation-webui-smoothing-curve` | Text Generation Web UI (text-generation-webui) | `1.0` | `cfg.tg.common.smoothing_curve` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-epsilon-cutoff` | Text Generation Web UI (text-generation-webui) | `0` | `cfg.tg.common.epsilon_cutoff` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-eta-cutoff` | Text Generation Web UI (text-generation-webui) | `0` | `cfg.tg.common.eta_cutoff` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-encoder-repetition-penalty` | Text Generation Web UI (text-generation-webui) | `1.0` | `cfg.tg.common.encoder_repetition_penalty` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-no-repeat-ngram-size` | Text Generation Web UI (text-generation-webui) | `0` | `cfg.tg.common.no_repeat_ngram_size` | `all_options || (command == "generate" && backend == "text-generation-webui")` |

| `--text-generation-webui-penalty-alpha` | Text Generation Web UI (text-generation-webui) | `0.9` | `cfg.tg.common.penalty_alpha` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--guidance-scale` | Shared classifier-free guidance | Text Generation Web UI `1.0`; Stable Diffusion WebUI `7.0` | `notifier: cfg.tg.common.guidance_scale` or `cfg.stable_diffusion.common.cfg_scale` | `all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "stable-diffusion-webui"))` |
| `--text-generation-webui-prompt-lookup-token-count` | Text Generation Web UI (text-generation-webui) | `0` | `cfg.tg.common.prompt_lookup_num_tokens` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-max-tokens-per-second` | Text Generation Web UI (text-generation-webui) | `0` | `cfg.tg.common.max_tokens_second` (tokens/second cap) | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-sampling-enabled` | Text Generation Web UI (text-generation-webui) | `true` | `cfg.tg.common.do_sample` (sampling toggle) | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-dynamic-temperature` | Text Generation Web UI (text-generation-webui) | `false` | `cfg.tg.common.dynamic_temperature` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-temperature-last` | Text Generation Web UI (text-generation-webui) | `false` | `cfg.tg.common.temperature_last` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-auto-max-new-tokens` | Text Generation Web UI (text-generation-webui) | `false` | `cfg.tg.common.auto_max_new_tokens` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-add-bos-token` | Text Generation Web UI (text-generation-webui) | `true` | `cfg.tg.common.add_bos_token` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-skip-special-tokens` | Text Generation Web UI (text-generation-webui) | `true` | `cfg.tg.common.skip_special_tokens` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-static-cache` | Text Generation Web UI (text-generation-webui) | `false` | `cfg.tg.common.static_cache` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-truncation-length` | Text Generation Web UI (text-generation-webui) | `4096` | `cfg.tg.common.truncation_length` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-sampler-priority` | Text Generation Web UI (text-generation-webui) | `default_sampler_priority` | `cfg.tg.common.sampler_priority` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-custom-token-bans` | Text Generation Web UI (text-generation-webui) | `""` | `cfg.tg.common.custom_token_bans` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--text-generation-webui-negative-prompt` | Text Generation Web UI (text-generation-webui) | `""` | `cfg.tg.chat_completions.negative_prompt` | `all_options || (command == "generate" && backend == "text-generation-webui")`; reject when `mode == "completions"` |
| `--text-generation-webui-grammar-string` | Text Generation Web UI (text-generation-webui) | `""` | `cfg.tg.common.grammar_string` | `all_options || (command == "generate" && backend == "text-generation-webui")` |
| `--koboldcpp-max-context-length` | KoboldCpp (koboldcpp) | `4096` | `cfg.kc.common.max_context_length` | `all_options || (command == "generate" && backend == "koboldcpp")` |

| `--koboldcpp-sampler-order` | KoboldCpp (koboldcpp) | `—` | `cfg.kc.common.sampler_order` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-dynamic-temperature-range` | KoboldCpp (koboldcpp) | `0.0` | `cfg.kc.common.dynatemp_range` | `all_options || (command == "generate" && backend == "koboldcpp")` |

| `--koboldcpp-genkey` | KoboldCpp (koboldcpp) | `""` | `cfg.kc.common.genkey` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-grammar` | KoboldCpp (koboldcpp) | `""` | `cfg.kc.common.grammar` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-grammar-retain-state` | KoboldCpp (koboldcpp) | `false` | `cfg.kc.common.grammar_retain_state` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-memory` | KoboldCpp (koboldcpp) | `""` | `cfg.kc.completions.memory` | `all_options || (command == "generate" && backend == "koboldcpp")`; reject when `mode == "chat-completions"` |
| `--koboldcpp-images` | KoboldCpp (koboldcpp) | `—` | `cfg.kc.chat_completions.images` | `all_options || (command == "generate" && backend == "koboldcpp")`; reject when `mode == "completions"` |
| `--koboldcpp-trim-stop` | KoboldCpp (koboldcpp) | `true` | `cfg.kc.common.trim_stop` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-render-special` | KoboldCpp (koboldcpp) | `false` | `cfg.kc.common.render_special` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-bypass-eos` | KoboldCpp (koboldcpp) | `false` | `cfg.kc.common.bypass_eos` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-banned-tokens` | KoboldCpp (koboldcpp) | `—` | `notifier: cfg.kc.common.banned_tokens` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-dry-penalty-last-n` | KoboldCpp (koboldcpp) | `0` | `cfg.kc.common.dry_penalty_last_n` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-logprobs` | KoboldCpp (koboldcpp) | `false` | `cfg.kc.common.logprobs` | `all_options || (command == "generate" && backend == "koboldcpp")` |
| `--koboldcpp-replace-instruct-placeholders` | KoboldCpp (koboldcpp) | `false` | `cfg.kc.completions.replace_instruct_placeholders` | `all_options || (command == "generate" && backend == "koboldcpp")`; reject when `mode == "chat-completions"` |
| `--stable-diffusion-webui-host` | Stable Diffusion connection | `"localhost"` | `cfg.stable_diffusion.host` | `all_options || command == "stable-diffusion-api" || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-port` | Stable Diffusion connection | `"7860"` | `cfg.stable_diffusion.port` | `all_options || command == "stable-diffusion-api" || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-api-options` | Stable Diffusion API JSON | `""` | `cfg.stable_diffusion.api_options` | `all_options || stable_diffusion_api_json_command` |
| `--stable-diffusion-api-method` | Stable Diffusion API method | `"GET"` | `cfg.stable_diffusion.api_method` | `all_options || stable_diffusion_api_method_command` |
| `--stable-diffusion-api-path` | Stable Diffusion API path | `"/openapi.json"` | `cfg.stable_diffusion.api_path` | `all_options || stable_diffusion_api_path_command` |
| `--stable-diffusion-api-body-file` | Stable Diffusion API request body | `""` | `cfg.stable_diffusion.api_body_file` | `all_options || stable_diffusion_api_body_command` |
| `--stable-diffusion-api-content-type` | Stable Diffusion API request body | `""` | `cfg.stable_diffusion.api_content_type` | `all_options || stable_diffusion_api_body_command` |
| `--stable-diffusion-api-show-response-headers` | Stable Diffusion API response headers | `false` | `cfg.stable_diffusion.api_show_response_headers` | `all_options || (stable_diffusion_api_command && action == "request")` |
| `--stable-diffusion-api-websocket-send` | Stable Diffusion API WebSocket | `—` | `notifier: cfg.stable_diffusion.api_websocket_messages` | `all_options || (stable_diffusion_api_command && action == "websocket")` |
| `--stable-diffusion-api-websocket-send-binary-file` | Stable Diffusion API WebSocket | `—` | notifier appends values to `cfg.stable_diffusion.api_websocket_binary_files` | `all_options || (stable_diffusion_api_command && action == "websocket")` |
| `--stable-diffusion-api-websocket-receive-count` | Stable Diffusion API WebSocket | `0` | `cfg.stable_diffusion.api_websocket_receive_count` | `all_options || (stable_diffusion_api_command && action == "websocket")` |
| `--stable-diffusion-api-gradio-function-index` | Gradio invocation | `-1` | `cfg.stable_diffusion.api_gradio_fn_index` | `all_options || (stable_diffusion_api_command && action == "gradio")` |
| `--stable-diffusion-api-gradio-api-name` | Gradio invocation | `""` | `cfg.stable_diffusion.api_gradio_api_name` | `all_options || (stable_diffusion_api_command && (action == "gradio" || action == "gradio-call"))` |
| `--stable-diffusion-api-gradio-files` | Gradio invocation | `""` | `cfg.stable_diffusion.api_gradio_files` | `all_options || (stable_diffusion_api_command && (action == "gradio" || action == "gradio-call"))` |
| `--stable-diffusion-api-gradio-output-dir` | Gradio invocation | `""` | `cfg.stable_diffusion.api_gradio_output_dir` | `all_options || (stable_diffusion_api_command && (action == "gradio" || action == "gradio-call"))` |
| `--stable-diffusion-api-gradio-session-hash` | Gradio invocation | `""` | `cfg.stable_diffusion.api_gradio_session_hash` | `all_options || (stable_diffusion_api_command && (action == "gradio" || action == "gradio-call"))` |
| `--stable-diffusion-api-gradio-path-prefix` | Gradio route | `""` | `cfg.stable_diffusion.api_gradio_path_prefix` | `all_options || stable_diffusion_api_gradio_command` |
| `--stable-diffusion-webui-generation-options` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.generation_options` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-prompt-file` | Stable Diffusion generation | `"prompt"` | `cfg.stable_diffusion.prompt_file` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-negative-prompt-file` | Stable Diffusion generation | `"negative_prompt"` | `cfg.stable_diffusion.negative_prompt_file` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-output-file` | Stable Diffusion generation | `"{{datetime}}.png"` | `cfg.stable_diffusion.output_file` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-prompt` | Stable Diffusion generation | `""` | `notifier: cfg.stable_diffusion.common.prompt` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-negative-prompt` | Stable Diffusion generation | `""` | `notifier: cfg.stable_diffusion.common.negative_prompt` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-styles` | Stable Diffusion generation | `—` | `cfg.stable_diffusion.common.styles` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-subseed` | Stable Diffusion generation | `-1` | `cfg.stable_diffusion.common.subseed` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-subseed-strength` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.common.subseed_strength` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-seed-resize-from-height` | Stable Diffusion generation | `-1` | `cfg.stable_diffusion.common.seed_resize_from_h` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-seed-resize-from-width` | Stable Diffusion generation | `-1` | `cfg.stable_diffusion.common.seed_resize_from_w` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-sampler-name` | Stable Diffusion generation | `"Euler a"` | `cfg.stable_diffusion.common.sampler_name` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-scheduler` | Stable Diffusion generation | `"Automatic"` | `cfg.stable_diffusion.common.scheduler` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-batch-size` | Stable Diffusion generation | `1` | `cfg.stable_diffusion.common.batch_size` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-iteration-count` | Stable Diffusion generation | `1` | `cfg.stable_diffusion.common.n_iter` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-steps` | Stable Diffusion generation | `30` | `cfg.stable_diffusion.common.steps` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-width` | Stable Diffusion generation | `1024` | `cfg.stable_diffusion.common.width` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-height` | Stable Diffusion generation | `1024` | `cfg.stable_diffusion.common.height` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-restore-faces` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.restore_faces` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-tiling` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.tiling` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-do-not-save-samples` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.do_not_save_samples` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-do-not-save-grid` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.do_not_save_grid` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-eta` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.common.eta` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-denoising-strength` | Stable Diffusion generation | `0.75` | `cfg.stable_diffusion.common.denoising_strength` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-negative-guidance-minimum-sigma` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.common.s_min_uncond` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-sigma-churn` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.common.s_churn` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-sigma-maximum` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.common.s_tmax` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-sigma-minimum` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.common.s_tmin` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-sigma-noise` | Stable Diffusion generation | `1` | `cfg.stable_diffusion.common.s_noise` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-override-settings` | Stable Diffusion generation | `—` | `notifier: cfg.stable_diffusion.common.override_settings` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-override-settings-restore-afterwards` | Stable Diffusion generation | `true` | `cfg.stable_diffusion.common.override_settings_restore_afterwards` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-refiner-checkpoint` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.refiner_checkpoint` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-refiner-switch-fraction` | Stable Diffusion generation | `0.8` | `cfg.stable_diffusion.common.refiner_switch_at` (step fraction) | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-disable-extra-networks` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.disable_extra_networks` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-comments` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.comments` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-force-task-id` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.force_task_id` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-sampler-index` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.sampler_index` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-script-name` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.script_name` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-script-args` | Stable Diffusion generation | `—` | `notifier: cfg.stable_diffusion.common.script_args` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-send-images` | Stable Diffusion generation | `true` | `cfg.stable_diffusion.common.send_images` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-save-images` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.save_images` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-adetailer-enable` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.ad_enable` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-adetailer-model` | Stable Diffusion generation | `"face_yolov8n.pt"` | `cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_model` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-adetailer-prompt` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_prompt` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-adetailer-negative-prompt` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_negative_prompt` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-infotext` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.common.infotext` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-mode` | Stable Diffusion generation | `"txt2img"` | `notifier: cfg.stable_diffusion.mode` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-txt2img-target` | Stable Diffusion generation | `"/sdapi/v1/txt2img"` | `cfg.stable_diffusion.txt2img.target` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-enable-high-resolution` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.txt2img.enable_hr` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-first-pass-image` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.txt2img.firstpass_image` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-first-phase-width` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.txt2img.firstphase_width` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-first-phase-height` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.txt2img.firstphase_height` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-high-resolution-scale` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.txt2img.hr_scale` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-high-resolution-upscaler` | Stable Diffusion generation | `"SwinIR_4x"` | `cfg.stable_diffusion.txt2img.hr_upscaler` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-high-resolution-second-pass-steps` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.txt2img.hr_second_pass_steps` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-high-resolution-resize-width` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.txt2img.hr_resize_x` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-high-resolution-resize-height` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.txt2img.hr_resize_y` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-high-resolution-checkpoint-name` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.txt2img.hr_checkpoint_name` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-img2img-target` | Stable Diffusion generation | `"/sdapi/v1/img2img"` | `cfg.stable_diffusion.img2img.target` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-initial-images` | Stable Diffusion generation | `—` | `cfg.stable_diffusion.img2img.init_images` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-img2img-seed-resize-from-height` | Stable Diffusion generation | `-1` | `cfg.stable_diffusion.img2img.seed_resize_from_h` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-img2img-seed-resize-from-width` | Stable Diffusion generation | `-1` | `cfg.stable_diffusion.img2img.seed_resize_from_w` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-resize-mode` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.img2img.resize_mode` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-image-guidance-scale` | Stable Diffusion generation | `1.0` | `cfg.stable_diffusion.img2img.image_cfg_scale` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-mask` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.img2img.mask` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-mask-blur-x` | Stable Diffusion generation | `4` | `cfg.stable_diffusion.img2img.mask_blur_x` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-mask-blur-y` | Stable Diffusion generation | `4` | `cfg.stable_diffusion.img2img.mask_blur_y` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-mask-blur` | Stable Diffusion generation | `4` | `cfg.stable_diffusion.img2img.mask_blur` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-mask-round` | Stable Diffusion generation | `true` | `cfg.stable_diffusion.img2img.mask_round` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-inpainting-fill` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.img2img.inpainting_fill` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-inpaint-full-resolution` | Stable Diffusion generation | `true` | `cfg.stable_diffusion.img2img.inpaint_full_res` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-inpaint-full-resolution-padding` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.img2img.inpaint_full_res_padding` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-inpainting-mask-invert` | Stable Diffusion generation | `0` | `cfg.stable_diffusion.img2img.inpainting_mask_invert` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-initial-noise-multiplier` | Stable Diffusion generation | `1.0` | `cfg.stable_diffusion.img2img.initial_noise_multiplier` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-latent-mask` | Stable Diffusion generation | `""` | `cfg.stable_diffusion.img2img.latent_mask` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--stable-diffusion-webui-abg-remover-enable` | Stable Diffusion generation | `false` | `cfg.stable_diffusion.abg_remover_enable` | `all_options || (command == "generate" && backend == "stable-diffusion-webui")` |
| `--style-bert-vits2-host` | Style-Bert-VITS2 voice generation | `"localhost"` | `cfg.sb.host` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-port` | Style-Bert-VITS2 voice generation | `"5001"` | `cfg.sb.port` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-target` | Style-Bert-VITS2 voice generation | `"/voice"` | `cfg.sb.target` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-audio-target` | Style-Bert-VITS2 voice generation | `"/tools/get_audio"` | `cfg.sb.audio_target` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-audio-path` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.audio_path` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-text-file` | Style-Bert-VITS2 voice generation | `"text"` | `cfg.sb.text_file` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-text` | Style-Bert-VITS2 voice generation | `""` | `notifier: cfg.sb.text` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-encoding` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.encoding` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-model-name` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.model_name` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-model-id` | Style-Bert-VITS2 voice generation | `0` | `cfg.sb.model_id` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-speaker-name` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.speaker_name` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-speaker-id` | Style-Bert-VITS2 voice generation | `0` | `cfg.sb.speaker_id` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-stochastic-duration-predictor-ratio` | Style-Bert-VITS2 voice generation | `0.2` | `cfg.sb.sdp_ratio` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-noise` | Style-Bert-VITS2 voice generation | `0.6` | `cfg.sb.noise` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-stochastic-duration-predictor-noise-scale` | Style-Bert-VITS2 voice generation | `0.8` | `cfg.sb.noisew` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-length` | Style-Bert-VITS2 voice generation | `1` | `cfg.sb.length` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-language` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.language` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-auto-split` | Style-Bert-VITS2 voice generation | `true` | `cfg.sb.auto_split` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-split-interval` | Style-Bert-VITS2 voice generation | `0.5` | `cfg.sb.split_interval` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-assist-text` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.assist_text` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-assist-text-weight` | Style-Bert-VITS2 voice generation | `1` | `cfg.sb.assist_text_weight` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-style` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.style` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-style-weight` | Style-Bert-VITS2 voice generation | `1` | `cfg.sb.style_weight` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-reference-audio-path` | Style-Bert-VITS2 voice generation | `""` | `cfg.sb.reference_audio_path` | `all_options || (command == "generate" && backend == "style-bert-vits2")` |
| `--style-bert-vits2-output-file` | Style-Bert-VITS2 synthesis output | `"{{datetime}}.wav"` | `cfg.sb.output_file` | `all_options || (command == "generate" && backend == "style-bert-vits2")                 || (command == "editor" && (action == "synthesis" || action == "multi-synthesis"))` |
| `--style-bert-vits2-editor-word-id` | Style-Bert-VITS2 Editor dictionary | `""` | `cfg.sb.editor_word_id` | `all_options || (command == "editor" && (action == "dictionary-update" || action == "dictionary-delete"))` |
| `--comfyui-host` | ComfyUI connection | `"localhost"` | `cfg.cu.host` | `all_options || command == "comfyui" || (command == "generate" && backend == "comfyui")` |
| `--comfyui-port` | ComfyUI connection | `"8188"` | `cfg.cu.port` | `all_options || command == "comfyui" || (command == "generate" && backend == "comfyui")` |
| `--comfyui-prompt-target` | ComfyUI generation | `"/prompt"` | `cfg.cu.prompt_target` | `all_options || (command == "generate" && backend == "comfyui")` |
| `--comfyui-prompt` | ComfyUI generation | `""` | `notifier: cfg.cu.prompt` | `all_options || (command == "generate" && backend == "comfyui")` |
| `--comfyui-prompt-file` | ComfyUI generation | `"prompt.json"` | `cfg.cu.prompt_file` | `all_options || (command == "generate" && backend == "comfyui")` |
| `--comfyui-output-directory` | ComfyUI generation | `"output"` | `cfg.cu.output_directory` | `all_options || (command == "generate" && backend == "comfyui")` |
| `--comfyui-upload-images` | ComfyUI generation | `—` | `cfg.cu.upload_images` | `all_options || (command == "generate" && backend == "comfyui")` |
| `--comfyui-preserve-subdirectories` | ComfyUI generation | `false` | `cfg.cu.preserve_subdirectories` | `all_options || (command == "generate" && backend == "comfyui")` |
| `--comfyui-upload-image-target` | ComfyUI image upload route | `"/upload/image"` | `cfg.cu.upload_image_target` | `all_options || (command == "generate" && backend == "comfyui")                 || (command == "comfyui" && action == "upload-image")` |
| `--comfyui-api-method` | ComfyUI raw HTTP request | `"GET"` | `cfg.cu.api_method` | `all_options || (command == "comfyui" && action == "request")` |
| `--comfyui-api-body-file` | ComfyUI API | `""` | `cfg.cu.api_body_file` | `all_options || (command == "comfyui" && action == "request")` |
| `--comfyui-api-content-type` | ComfyUI API | `""` | `cfg.cu.api_content_type` | `all_options || (command == "comfyui" && action == "request")` |
| `--comfyui-task-id` | ComfyUI asset export task | `""` | `cfg.cu.api_task_id` | `all_options || (command == "comfyui" && action == "asset-export-status")` |
| `--comfyui-export-name` | ComfyUI asset export archive | `""` | `cfg.cu.api_export_name` | `all_options || (command == "comfyui" && (action == "asset-export-url" || action == "asset-export-download"))` |
| `--comfyui-api-raw-response` | ComfyUI API | `false` | `cfg.cu.api_raw_response` | `all_options || (command == "comfyui" && action == "request")` |
| `--comfyui-api-path` | ComfyUI API | `""` | `cfg.cu.api_path` | `all_options || (command == "comfyui" && (action == "request" || action == "websocket"))` |
| `--comfyui-api-websocket-send` | ComfyUI WebSocket | `—` | `notifier: cfg.cu.api_websocket_messages` | `all_options || (command == "comfyui" && action == "websocket")` |
| `--comfyui-api-websocket-send-binary-file` | ComfyUI WebSocket | `—` | notifier appends values to `cfg.cu.api_websocket_binary_files` | `all_options || (command == "comfyui" && action == "websocket")` |
| `--comfyui-api-websocket-receive-count` | ComfyUI WebSocket | `0` | `cfg.cu.api_websocket_receive_count` | `all_options || (command == "comfyui" && action == "websocket")` |
| `--comfyui-api-websocket-token` | ComfyUI WebSocket | `""` | `cfg.cu.api_websocket_token` | `all_options || (command == "comfyui" && action == "websocket")` |
| `--comfyui-prompt-id` | ComfyUI API | `""` | `cfg.cu.api_prompt_id` | `all_options || (command == "comfyui" && (action == "history-item" || action == "job" || action == "job-cancel"))` |
| `--comfyui-asset-id` | ComfyUI API | `""` | `cfg.cu.api_asset_id` | `all_options || (command == "comfyui" && (action == "asset-get" || action == "asset-content" || action == "asset-update" || action == "asset-delete" || action == "asset-tags-add" || action == "asset-tags-remove"))` |
| `--comfyui-asset-hash` | ComfyUI API | `""` | `cfg.cu.api_asset_hash` | `all_options || (command == "comfyui" && action == "asset-hash-exists")` |
| `--comfyui-node-class` | ComfyUI API | `""` | `cfg.cu.api_node_class` | `all_options || (command == "comfyui" && action == "object-info")` |
| `--comfyui-model-folder` | ComfyUI API | `""` | `cfg.cu.api_model_folder` | `all_options || (command == "comfyui" && (action == "models-folder" || action == "models-experimental-folder" || action == "model-preview"))` |
| `--comfyui-model-file` | ComfyUI API | `""` | `cfg.cu.api_model_file` | `all_options || (command == "comfyui" && action == "model-preview")` |
| `--comfyui-model-path-index` | ComfyUI API | `""` | `cfg.cu.api_model_path_index` | `all_options || (command == "comfyui" && action == "model-preview")` |
| `--comfyui-metadata-folder` | ComfyUI API | `""` | `cfg.cu.api_metadata_folder` | `all_options || (command == "comfyui" && action == "view-metadata")` |
| `--comfyui-userdata-path` | ComfyUI API | `""` | `cfg.cu.userdata_path` | `all_options || (command == "comfyui" && (action == "userdata-get" || action == "userdata-put"                 || action == "userdata-delete" || action == "userdata-move"))` |
| `--comfyui-userdata-destination` | ComfyUI API | `""` | `cfg.cu.userdata_destination` | `all_options || (command == "comfyui" && action == "userdata-move")` |
| `--comfyui-template-path` | ComfyUI API | `""` | `cfg.cu.api_template_path` | `all_options || (command == "comfyui" && action == "template-file")` |
| `--comfyui-upload-file` | ComfyUI API | `""` | `cfg.cu.upload_file` | `all_options || (command == "comfyui" && (action == "upload-image" || action == "upload-mask"                 || action == "asset-upload" || action == "userdata-put"))` |
| `--comfyui-event-count` | ComfyUI WebSocket | `0` | `cfg.cu.event_count` | `all_options || (command == "comfyui" && action == "events")` |
| `--comfyui-client-id` | ComfyUI WebSocket | `""` | `cfg.cu.client_id` | `all_options || (command == "comfyui" && action == "events")` |
| `--comfyui-api-prefix` | ComfyUI API | `"legacy"` | `cfg.cu.api_prefix` | `all_options || command == "comfyui"` |
| `--comfyui-user-id` | ComfyUI API | `""` | `cfg.cu.api_user_id` | `all_options || command == "comfyui"` |
| `--comfyui-setting-id` | ComfyUI user settings | `""` | `cfg.cu.api_setting_id` | `all_options || (command == "comfyui" && (action == "settings-get" || action == "settings-set"))` |
| `--comfyui-subgraph-id` | ComfyUI global subgraph | `""` | `cfg.cu.api_subgraph_id` | `all_options || (command == "comfyui" && action == "subgraph")` |
| `--comfyui-api-options` | ComfyUI API action fields | `""` | `cfg.cu.api_options` | `all_options || (command == "comfyui" && (action == "request" || action == "user-create" || action == "userdata-list" || action == "userdata-list-v2" || action == "userdata-put" || action == "userdata-move" || action == "jobs" || action == "jobs-cancel" || action == "view" || action == "view-metadata" || action == "asset-upload" || action == "asset-create-from-hash" || action == "asset-list" || action == "asset-content" || action == "asset-update" || action == "asset-tags-add" || action == "asset-tags-remove" || action == "asset-tags" || action == "asset-tags-refine" || action == "asset-seed" || action == "asset-export" || action == "history" || action == "history-update" || action == "queue-update" || action == "upload-mask" || action == "settings-set"))` |
