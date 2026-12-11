<h1><img src="assets/branding/hermit-mark.svg" alt="" width="44"> Hermit</h1>

言語: 日本語 | [English](docs/README/en/README.md)

![Hermit workflow: prompt through connected AI backends to generated outputs](assets/branding/hermit-workflow-hero.png)

Hermit は、ローカルまたはネットワーク上の生成 AI サーバーを使う C++20 製 CLI です。テキスト・画像・音声・動画の生成、ComfyUI workflow の実行、プロンプトの反復処理をコマンドラインから行えます。

## まず使う

Hermit と利用する backend を用意し、その API server を起動します。たとえば Ollama でテキストを生成する場合:

```powershell
Hermit.exe generate --backend ollama --model llama3.2 --prompt "短い自己紹介を書いてください" --output-file answer.txt
```

Ollama native `/api/generate` では sampling と context window の option も指定できます。`--ollama-num-ctx` を省略すると Ollama の server/model default が使われます。これらの provider 専用 option は native route に限られ、OpenAI-compatible route では受け付けません。

```powershell
Hermit.exe generate --backend ollama --model llama3.2 --prompt "短い自己紹介を書いてください" --ollama-num-ctx 8192 --ollama-num-gpu -1 --top-k 40 --min-p 0.05
```

KoboldCpp は Ollama 互換 `/api/chat` と `/api/generate` も提供します。native request JSON を渡して利用できます。`health check --backend koboldcpp` は v1.97 以降の公開 `/ping` を確認します。`--koboldcpp-max-context-length` は省略時に `/api/v1/config/max_context_length` から取得し、取得に失敗した場合は生成を中止します。明示値は1以上です。既定ポートは 5001 です。

`generate --backend koboldcpp --koboldcpp-logprobs` は token log probabilities を backend に要求しますが、stdout と output file には生成本文だけを出します。結果は別コマンド `generation logprobs --backend koboldcpp` で JSON として取得します。multiuser mode で特定の生成を選ぶ場合は `--request-json '{"genkey":"..."}'` を指定します。

```powershell
Hermit.exe native-chat create --backend koboldcpp --request-json '{"model":"model-name","messages":[{"role":"user","content":"こんにちは"}]}' --api-key "<server-password>"
```

モデル指定が必要な backend では、server にロード済みのモデル名を使います。標準ポートは下表のとおりです。server 側で変更した場合は、そのポートを指定してください。

| Backend | 用途 | 標準ポート |
| --- | --- | ---: |
| Ollama (`ollama`) | テキスト生成、対応する音声・web 操作 | 11434 |
| LM Studio (`lm-studio`) | OpenAI 互換 API によるテキスト生成 | 1234 |
| llama.cpp (`llama-cpp`) | OpenAI 互換 API によるテキスト・マルチモーダル処理 | 9931 |
| vLLM (`vllm`) | OpenAI 互換 API と vLLM-Omni 機能 | 8000 |
| Text Generation Web UI (`text-generation-webui`) | テキスト生成と対応 API 操作 | 5000 |
| KoboldCpp (`koboldcpp`) | テキスト生成と対応 API 操作 | 5001 |
| AUTOMATIC1111 (`stable-diffusion-webui`) | 画像生成と WebUI 操作 | 7860 |
| Style-Bert-VITS2 (`style-bert-vits2`) | 音声合成 | 5001 |
| ComfyUI (`comfyui`) | workflow 実行と成果物取得 | 8188 |

`--backend-port` は CLI/INI とも ASCII 十進数字の1〜65535を指定します。service 名、0、範囲外・不正値は受け付けません（INI は値の前後空白を読み込み時に除去します）。省略時は選択した command/backend の標準 port を使います。Style-Bert-VITS2 の `generate` は専用 host/port option を使い、Editor API は共有 host/port option と既定 port 8000 を使います。ComfyUI と Stable Diffusion WebUI もそれぞれの backend 専用 host/port option を使います。

llama.cpp の再開可能 stream では `--llama-cpp-conversation-id` が同じ server-side session の resume/cancel に使われます。この ID は session を操作できる capability として秘密にしてください。信頼できない利用者が同じ server を使う場合は、server 側認証と利用者ごとの session 分離を構成してください。Hermit は ID の意味を変える client-side 制限を加えません。

Hermit が各 backend の全 API に対応しているわけではありません。操作ごとの対応状況と制約は[バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md)を参照してください。

## よく使う操作

| 用途 | command |
| --- | --- |
| テキスト生成 | `generate` |
| 画像生成 | `generate --backend stable-diffusion-webui` |
| 音声合成 | `generate --backend style-bert-vits2` |
| 音声をリアルタイム文字起こし | `speech realtime-transcribe --backend llama-cpp` |
| llama.cpp slot prompt cache | `slot-cache <save|restore|erase> --backend llama-cpp --llama-cpp-slot-id <id>` |
| ComfyUI workflow | `generate --backend comfyui` |
| backend API を直接呼び出す | `backend-api request` |
| Ollama Web 検索・取得 | `web search --backend ollama` / `web fetch --backend ollama` |
| Ollama 稼働中モデル一覧 | `models running --backend ollama`（既定 `/api/ps`、path override は `--ollama-running-models-target`） |
| Ollama モデルの pull/push | `models pull|push --backend ollama --model-action-json <json>`（既定 `/api/pull` / `/api/push`、path override は `--ollama-model-action-target`） |
| embeddings を作成する | `embeddings create --backend vllm --model <model> --embedding-input "text"` |
| token ID をテキストへ戻す | `tokenize decode --backend llama-cpp --token-ids 101 102` |

Style-Bert-VITS2 で既存の server-side WAV を取得する場合は `generate --backend style-bert-vits2 --style-bert-vits2-audio-path <server-path>` を指定します。値は接続先 server 上の path で、取得した WAV は `--style-bert-vits2-output-file` に保存します。空の場合は通常の音声合成です。

合成・取得した WAV は `--style-bert-vits2-output-file` に保存します。既定値は日時 macro を含む `{{datetime}}.wav` です。相対 path は macro 展開後に `--path-base` へ解決し、親 directory を作成します。明示した保存 path に拡張子は自動追加しません。

`--style-bert-vits2-assist-text` は補助テキストを音声の声音・感情へ反映します。非空のときだけ送信され、既定 weight は1です。上流 GUI の weight slider は0〜1ですが、HTTP API は範囲制約なしの数値として受け付けます。通常の読み上げ text と違い、file fallback や `{{...}}` macro 展開は行いません。

`--style-bert-vits2-style` はモデルに登録された style 名を指定します。省略時は option を送らず、上流 API の既定 `Neutral` を使います。style 名は選択モデルに存在する必要があります。`--style-bert-vits2-reference-audio-path` は接続先サーバー上の読み込み可能な音声ファイル path で、HTTP query に渡します。音声データ自体は upload せず、`--path-base` によるローカル path 解決もしません。指定すると上流 server は `pyannote.audio` と speaker embedding model を使って style vector を推論します。API は参照音声の指定中も style 名を検証するため、モデルに存在する style 名（通常は `Neutral`）を指定または省略してください。`--style-bert-vits2-style-weight` は登録 style または参照音声 vector へ `mean + (vector - mean) * weight` で適用されます。既定は1で、API に範囲制約はなく Hermit は値を clamp しません。

`--style-bert-vits2-language` は `JP`、`EN`、`ZH` を指定できます。それ以外の値は CLI/INI の parse 時に拒否します。省略時は query を送らず、上流 server の `config.yml` に設定された言語を使います。選択モデルが対応する言語に従います。

`--style-bert-vits2-auto-split` は既定で有効です。入力を改行ごとに分け、空行を除いた各行を合成します。分割の間には `--style-bert-vits2-split-interval`（既定0.5秒）の無音を挟みます。無効にすると全文をまとめて合成します。

`--style-bert-vits2-split-interval` は有限の0以上の秒数を指定できます（0で無音なし）。上流は値域の上限を定めていません。上流実装は無音部分を44.1 kHz換算の zero sample 数で追加するため、異なる sample rate のモデルでは実時間が指定秒数とずれる場合があります。

`--style-bert-vits2-length` は既定値1で、`/voice` の `length` query として送信します。上流は推論の `length_scale` として使い、合成時間を調整します。API は数値範囲を制約しないため、Hermit は clamp しません。

ComfyUI の TLS endpoint を使う場合は、generate と `comfyui` command の `--comfyui-host` に `https://` scheme を付けます。scheme から port は推定せず、既定の8188を使う場合以外は `--comfyui-port` で指定してください（HTTPS port が443の場合は明示が必要です）。WebSocket actions も同じ設定で WSS を使います。`generate --backend comfyui` では inline workflow JSON の `--comfyui-prompt`、または `--comfyui-prompt-file`（既定 `prompt.json`）を使います。`--comfyui-upload-images reference=images/ref.png` のようにローカル画像を upload して workflow macro に割り当てられます。取得した生成画像は `--comfyui-output-directory`（既定 `output`）に保存します。相対 path は `--path-base` を基準にします。既定では server subfolder を保存先に含めず、`--comfyui-preserve-subdirectories` を有効にすると安全な相対階層を保持します。`comfyui template-file --comfyui-template-path module/relative-file` は server 上の custom node template を取得して stdout に出力します。この値はローカル file path ではありません。`comfyui` command の `--comfyui-user-id` は有効な値を `comfy-user` header として HTTP action と WebSocket handshake に送ります。

`server collective-rpc --backend vllm --vllm-server-collective-rpc-options '{"method":"get_cache_block_count","args":[],"kwargs":{},"timeout":5}'` は指定した worker method を全 worker で実行します。`args` は JSON array、`kwargs` は JSON object とし、値には JSON 型を指定できます。`timeout` は秒数で、省略または `null` は server の無期限待機です。この開発 endpoint は `VLLM_SERVER_DEV_MODE=1` が必要で、upstream は control message のみを送るよう推奨しています。

Text Generation Web UI では backend guide の併用制約に従い、`--mirostat-mode` が0以外の場合 `--text-generation-webui-dynamic-temperature` を同時に指定できません（CLI/INI 共通）。
`--text-generation-webui-max-tokens-per-second` は Text Generation Web UI の completions streaming と組み合わせた場合だけ指定できます。sampler priority の既定順序は TextGen upstream preset に合わせています。Stable Diffusion WebUI で sampler index を指定する場合は既定 sampler name を自動で省き、name と index の同時指定は拒否します。
TextGen の通常生成では `--max-tokens` を1以上にし、`--text-generation-webui-truncation-length` をその値より大きくしてください。auto-max 時は truncation length を2以上にします。prompt と生成の両方に token budget を残すため、条件を満たさない値は CLI/INI の読み込み時に拒否します。

Text Generation Web UI と vLLM の `/v1/embeddings` では、`--embedding-token-ids '[[11,12],[21,22,23]]'` で非負整数 token ID の batch を指定できます。単一入力は `'[11,12]'` と書けます。空配列や負数は拒否され、`--prompt` / `--embedding-input` とは併用できません。vLLM では `--model` も指定してください。
`tokenize decode` は Text Generation Web UI、KoboldCpp、llama.cpp、vLLM に対応し、`--token-ids` には0以上の整数を1件以上指定します。

Text Generation Web UI の billing usage は `usage show --backend text-generation-webui` で取得します。`--text-generation-webui-usage-start-date` と `--text-generation-webui-usage-end-date` は任意で個別に指定でき、実在する `YYYY-MM-DD` 日付が usage API の `start_date` / `end_date` query に渡されます。現在の pinned upstream handler は両 query を無視して固定の0使用量を返します。

vLLM の開発用 server endpoint を使う場合は `server pause --backend vllm --vllm-server-pause-mode <abort|wait|keep>` で generation を一時停止できます。既定の `abort` は実行中 request を中断し、`wait` は完了を待ち、`keep` は request を queue に保持して再開時に処理します。`server sleep --backend vllm --vllm-server-sleep-level <0|1|2>` では sleep の深さを選べます。level 0 は GPU memory を解放せず scheduling を止め、level 1 は weights を CPU に退避して KV cache を破棄し、level 2 は model parameters と KV cache を破棄して weights の再ロードを前提にします。sleep 時も `--vllm-server-sleep-mode <abort|wait|keep>` で in-flight request の扱いを指定でき、既定値は `abort` です。`--vllm-server-sleep-reset-connector` は既定 true で KV connector cache も破棄します。false にすると cache を保持できますが、weights が変わる場合は以前の weights による cache を再利用しないよう true を保ちます。level 0 ではこの option は無視されます。`server reset-prefix-cache --backend vllm` は prefix cache を clear します。既定では実行中 request を preempt せず、request が cache を使っている間は reset できないことがあります。`--vllm-server-reset-running-requests` を付けると実行中 request を待機 queue に戻して reset します。`--vllm-server-reset-external-cache` を付けると external connector-managed cache も対象にします。server 側で `VLLM_SERVER_DEV_MODE=1` が必要です。

llama.cpp の realtime transcription では `--llama-cpp-realtime-sample-rate <Hz>` が必須です（8000〜192000 Hz）。入力はその rate の PCM16 mono raw file（WAV header なし）を指定します。`--model <id>` は任意で、router の model を選択し、省略時は server 側で選択済みの model を使います。vLLM は PCM16 mono 16 kHz 固定で、この llama.cpp 固有 option を登録しません。CLI/INI での指定は拒否します。`slot-cache` は server-side prompt cache を操作します。slot ID は0以上で、slot の実在・上限は server が判断します。save/restore には filename と server 起動時の `--slot-save-path` が必要です（upstream の既定は無効）。filename は remote server 側で解決し、Hermit がローカル file を読み書きするものではありません。

Ollama の Web search/fetch は hosted target が既定で、API key を使います。`--ollama-web-target local` は Ollama v0.18.0 以降の experimental route を選びます。Ollama server 自身の sign-in と cloud access が必要で、client の `--api-key` は併用できません。

まずは上の Ollama 例を試してください。他の backend では `--backend` と必要な option が異なります。個別 command の設定は `Hermit.exe <command> --help` で確認できます。
全 option の既定値・適用範囲は[技術仕様書](docs/SPECIFICATION.md)、登録状況は[CLI option 台帳](docs/CLI_OPTION_INVENTORY.md)を参照してください。

### プロンプトと設定

`--prompt` で文章を直接渡すか、`--prompt-file` でファイルを指定します。`--output-file` は生成結果の保存先です。INI 設定を使う場合は同名 option を `config.ini` に記述できます。コマンドラインの値が優先されます。

Text Generation Web UI / KoboldCpp の DRY 区切り文字は `--dry-sequence-breakers STOP END` のように複数指定できます。INI では `dry-sequence-breakers = STOP` と `dry-sequence-breakers = END` のように同じ key を繰り返します。既定値と API wire 形式は backend ごとに異なります。詳しくは[仕様書](docs/SPECIFICATION.md)を参照してください。

`--reasoning-prefix` と `--reasoning-suffix` を両方指定すると、6つの text backend の生成結果から marker で囲まれた部分を除去します。片方が空なら除去しません。CLI と INI の両方で設定できます。

`--code-block-extract` を有効にすると、6つの text backend の応答にある名前付き fenced code block を別ファイルにも保存します。通常の生成 Markdown はそのまま出力・保存し、block 名 `stdout` は標準出力に書きます。既定は無効です。

`--guidance-scale` は Text Generation Web UI では既定 `1.0`、Stable Diffusion WebUI では既定 `7.0` です。送信先の field は backend ごとに異なり、Stable Diffusion img2img の `--stable-diffusion-webui-image-guidance-scale` は別設定です。TextGen の CFG は loader/model によって利用条件が異なります。

Style-Bert-VITS2 の `--style-bert-vits2-model-name` は `--style-bert-vits2-model-id` より優先され、`--style-bert-vits2-speaker-name` も `--style-bert-vits2-speaker-id` より優先されます。name が空なら対応する ID（既定値 `0`）を使います。ID は0以上で、負数は CLI/INI で拒否します。これらの option は `generate --backend style-bert-vits2` 専用です。

Style-Bert-VITS2 の sampler option は `--style-bert-vits2-stochastic-duration-predictor-ratio`（既定 `0.2`）、`--style-bert-vits2-noise`（既定 `0.6`）、`--style-bert-vits2-stochastic-duration-predictor-noise-scale`（既定 `0.8`）です。順に Duration Predictor/SDP の混合比（0でDPのみ、1でSDPのみ）、DPへ与えるノイズ、SDPへ与えるノイズを指定します。上流 API は制約のない float として受け取り、Hermit は値を clamp しません。いずれも生成専用で、INI は option 名を key に使います。

`--style-bert-vits2-text` が空でなければ直接入力を使い、空なら `--style-bert-vits2-text-file`（既定 `text`）を読み込みます。file の拡張子は省略時に `.txt` を補い、相対 path は `--path-base` 基準です。選ばれた text に macro を展開して `/voice` の `text` query に送ります。

`--min-completion-tokens`（既定 `256`）と `--max-completion-iterations`（既定 `5`）は、6つの text backend の completions mode で client-side 継続生成を制御します。1 iteration ごとに completion request を送り、token 閾値は request 間で確認します。最大 request 数に達すると先に終了できます。明示値は0以上で、0は completion 生成 request を送りません（token-count preflight は行います）。chat-completions mode での指定は拒否します。

`--logging-level` は最低記録レベルを `trace`、`debug`、`info`、`warning`、`error`、`fatal` から選びます（既定 `info`）。`--logging-file` の既定は `log.txt` で、拡張子を省略した場合は `.txt` を補います。相対 path は `--path-base` 基準で、親 directory は自動作成します。空文字は file sink を無効にします。`--logging-console` はログを stderr に出力します。生成結果は有効時も stdout に維持されます。詳細な出力 channel の扱いは[仕様書](docs/SPECIFICATION.md)を参照してください。

`--network-connect-timeout` は backend への接続 timeout 秒数で、既定値は10秒です (1..2147483)。`--network-request-timeout` は backend request の timeout 秒数で、既定値は300秒、指定可能範囲は1..2147483秒です。vLLM `speech duplex` と `robot-policy session` は省略時600秒です。0はCLI/INIで拒否します。request timeout の適用単位は HTTP/WebSocket transport によって異なり、共通の応答完了時間を保証しません。vLLM `health ready --backend vllm --vllm-server-health-timeout-seconds 45` は各 engine rank の probe wait を server に指定します（server default 20秒）。これは client request timeout と別なので、client timeout が先に満了すると probe 結果を待てません。

```ini
backend = ollama
model = llama3.2
prompt-file = prompt.txt
output-file = answer.txt
```

生成の反復、prompt 内の `{{...}}` macro によるファイル・日時・乱数の利用にも対応します。反復ペナルティは `--repetition-penalty` で指定でき、`1.0` は無効です。Text Generation Web UI は0より大きい有限値を受け付け、1未満は反復を促します。KoboldCpp は1以上を受け付けます。子 process を起動する `exec(...)` macro は既定で無効です。詳細は[macro 仕様](docs/SPECIFICATION.md#マクロ言語)を参照してください。

### API を直接呼び出す

専用 command がない endpoint は、対応 backend で `backend-api request` を使って呼び出せます。HTTP stream と WebSocket にも対応します。WebSocket の `--websocket-send` には JSON object event を指定し、JSON 内の escape はそのまま保持します。vLLM `speech duplex` では event type と session lifecycle に沿って処理します。汎用 transport で接続できることは、その endpoint 専用の schema 検証や workflow に対応していることを意味しません。詳しくは[API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md)を参照してください。

vLLM `speech duplex` の再接続には `--vllm-omni-duplex-session-id`、最新の `--vllm-omni-duplex-resume-token`、切断前に最後まで受信した sequence を示す `--vllm-omni-duplex-last-server-event-seq` が必要です。上流はこの cursor より大きい `server_event_seq` の event を replay します。cursor は0以上の整数で、INI からも設定できます。

`--vllm-omni-duplex-response-count` は、Hermit が `session.close` を送るまでに数える `response.done` event 数です。既定値は1で、正の整数を指定します。response の status にかかわらず terminal `response.done` event を数え、対象 event の ACK 後に session を閉じます。これは client-side の終了条件で、server request field にはなりません。

AUTOMATIC1111 / Stable Diffusion WebUI では `stable-diffusion-api gradio` から legacy Gradio endpoint を呼び出せます。`--stable-diffusion-api-gradio-function-index` は `/config` dependency index の0以上を指定し、`--stable-diffusion-api-gradio-api-name` とどちらか一方を使います。省略時の `-1` は index 未指定を表します。`gradio` の API name は `/config` の値と完全一致で選び、modern `gradio-call` では leading `/` のない名前を使います。`--stable-diffusion-api-gradio-files` では input index から local file path(s) へ対応付け、relative path を `--path-base` 基準で解決します。`--stable-diffusion-api-gradio-output-dir` は受信した Gradio file を保存し、response data の file 値を保存 path に置き換えます。session ID は `--stable-diffusion-api-gradio-session-hash` で指定でき、legacy `gradio` は未指定なら自動生成します。reverse proxy 配下では `--stable-diffusion-api-gradio-path-prefix` を設定します。空または `/` は prefix なしで、末尾 slash は正規化時に除去されます。`--stable-diffusion-webui-mode` は `txt2img`（既定）または `img2img` を明示し、mode と合わない専用 option は拒否します。 `--stable-diffusion-webui-img2img-target` は img2img POST の route path を変更し、JSON body には含めません。 `--stable-diffusion-webui-batch-size` は1 batch あたりの画像数（既定1、最小1）で、`--stable-diffusion-webui-iteration-count` の batch 回数とは別です。UI slider の上限8は API に適用されないため正数の上限は設けず、server に委ねます。`--stable-diffusion-webui-high-resolution-resize-width` / `--stable-diffusion-webui-high-resolution-resize-height` は0で自動計算し、正数なら片方だけでも指定できます。負値は拒否します。 `--stable-diffusion-webui-high-resolution-second-pass-steps` は既定0で first-pass と同じ step 数を使い、正数なら second-pass の step 数を指定します。負値は拒否し、UI の上限150は強制しません。両値から複数画像が生成される場合も、Hermit の `--stable-diffusion-webui-output-file` が保存するのは response の先頭画像です。 `--stable-diffusion-webui-initial-images` では img2img の入力 local path を1つ以上指定します。指定順に Base64 化して送り、空指定は送信前に拒否します。 `--stable-diffusion-webui-resize-mode` は既定 `0` で、`0` は直接 resize、`1` は crop、`2` は余白を埋める resize、`3` は latent upscale です。UI にない整数も Hermit は検証せず送り、上流では `0`/`1`/`3` 以外は `2` 相当です。 `--stable-diffusion-webui-image-guidance-scale` は img2img の `image_cfg_scale` を明示指定し、未指定時は API default `None` を保つため field を省略します。明示値は有限値に限り、値域は server に委ねます。 `--stable-diffusion-webui-mask` は img2img 用の local image path で、`--path-base` 基準に binary 読込して Base64 化します。未指定時は AUTOMATIC1111 API default の `None` に委ねます。画像 format や mask dimensions は Hermit で検証しません。`--stable-diffusion-webui-mask-blur-x` / `--stable-diffusion-webui-mask-blur-y` は mask の横 / 縦方向 Gaussian blur sigma（未指定時は各 field を省略して API default に委ねます）です。mask がある場合に正値だけを適用し、AUTOMATIC1111 UI の combined slider 0〜64 / 1刻み範囲を Hermit は検証しません。 `--stable-diffusion-webui-mask-blur` は API の property setter で x/y 両値へ反映されます。combined blur を明示した場合だけ scalar field を送り、軸別値との併用は拒否します。軸別の明示値は各 field へ送信します。 `--stable-diffusion-webui-mask-round` は標準 processing で消費され、既定 true は RGBA alpha を threshold、false は grayscale alpha を保持します。 `--stable-diffusion-webui-inpainting-fill` は img2img processing が消費する0〜3の値（fill/original/latent noise/latent nothing）を送り、API default は0、UI default は original (1) です。Hermit は API default 0 を採用します。`--stable-diffusion-webui-inpaint-full-resolution` は API default true で mask 部分を crop して処理しますが、UI default Whole picture は false です。Hermit は API default true を採用します。 `--stable-diffusion-webui-inpaint-full-resolution-padding` は crop 領域を mask の各辺に広げる pixel 数です。API default は0、UI default は32（0〜256、4刻み）で、Hermit は範囲を検証しません。Hermit は API default 0 を採用します。`--stable-diffusion-webui-inpainting-mask-invert` は img2img の mask を反転する integer option です。既定 `0` は Inpaint masked、非0は Inpaint not masked を指定し、現行 UI/API と default が一致します。`--stable-diffusion-webui-initial-noise-multiplier` は img2img の初期 noise を乗算します。未指定時は省略し、server 設定を継承します。明示値のみ送信します。`--stable-diffusion-webui-txt2img-target` では txt2img POST の request path/query を変更できます。`--stable-diffusion-webui-enable-high-resolution` を有効にすると Highres. fix の upscale 後 second pass を行います。 `--stable-diffusion-webui-high-resolution-second-pass-steps` の既定0は first-pass と同じ step 数を使い、非0値は second pass の step 数です。負数も CLI では拒否せず送ります。 `--stable-diffusion-webui-high-resolution-resize-width/height` は既定0で、片側指定なら aspect ratio を維持して他方を計算し、両方指定なら指定枠へ fit した後 crop します。0〜2048/8刻みの UI 範囲は Hermit では検証しません。 `--stable-diffusion-webui-high-resolution-scale` は API default の2.0を使い、明示値は有限の正数に限定します。 `--stable-diffusion-webui-high-resolution-upscaler` は未指定時に省略し、利用可能な upscaler の選択を server に委ねます。 `--stable-diffusion-webui-prompt-file` は inline prompt が空のときに読む text file で、既定は `prompt.txt` です。relative path は `--path-base` を基準にし、path と読み込んだ prompt の macro を展開します。inline prompt が非空なら file は読みません。inline 値の `\n` などの backslash escape を展開してから prompt macro を処理します。negative prompt も `--stable-diffusion-webui-negative-prompt-file` で別 file を指定でき、既定は `negative_prompt.txt` です。非空の inline negative prompt を優先し、empty は negative prompt file を読みます。backslash escape を展開してから macro を処理し、path・relative base は prompt file と同じ規則です。`--stable-diffusion-webui-styles` は style 名を繰り返し指定し、request の `styles` array に指定順で送れます。style 名の存在確認は WebUI 側が行います。sampler name と index は同時指定できません。いずれか一方だけを明示します。`--stable-diffusion-webui-scheduler` は sampler と別の値で、既定 `Automatic` は選択した sampler の既定 scheduler を WebUI に選ばせます。sampling noise の source dimensions は `--stable-diffusion-webui-seed-resize-from-height` / `--stable-diffusion-webui-seed-resize-from-width` で設定できます。両方の有効寸法が正数のとき、AUTOMATIC1111 は各寸法を8で整数除算した latent size の noise を中央 crop/pad して適用します。main seed と、variation seed blending 時の subseed noise に作用します。既定値は `-1` で、img2img の専用 height/width option も `-1` なら共通値を継承し、他の値なら個別に上書きします。variation seed は `--stable-diffusion-webui-subseed`（既定 `-1`、ランダム）と `--stable-diffusion-webui-subseed-strength`（既定 `0`）で指定します。WebUI UI の strength slider は `0`〜`1` ですが、Hermit はこの値域を検証せず API に送ります。`--stable-diffusion-webui-generation-options` では任意の JSON object を渡せます。request 構築時に parse し、object 以外は拒否します。標準・mode-specific・script fields を作った後に top-level merge するため同名 key は置き換わり、nested object は deep merge しません。任意 field は送信できますが、標準 AUTOMATIC1111 が認識しない field の効果は extension/fork に依存します。`--stable-diffusion-webui-batch-size` では1 batch あたりの生成画像数を指定し（既定 `1`）、`--stable-diffusion-webui-iteration-count` では batch の反復回数を指定します（既定 `1`）。両方の積が生成画像数の目安となり、値の検証と実行資源の扱いは WebUI に委ねます。`--stable-diffusion-webui-steps` は各画像の sampling step 数を指定し（既定 `30`）、正数・上限の検証も WebUI に委ねます。`--stable-diffusion-webui-width` は生成画像の幅を pixel 単位で指定し（既定 `1024`）、値域や WebUI 固有条件の検証はサーバーに委ねます。`--stable-diffusion-webui-height` は生成画像の高さを pixel 単位で指定し（既定 `1024`）、同様に server の条件を検証しません。`--stable-diffusion-webui-restore-faces` を指定すると顔補正を要求し、未指定時の `false` も request に送ります。`--stable-diffusion-webui-tiling` を指定すると、タイル状に継ぎ目なく反復できる画像の生成を要求します。 `--stable-diffusion-webui-eta` は sampler の noise multiplier を浮動小数点で指定し（既定 `0`）、効果は sampler に依存します。 `--stable-diffusion-webui-denoising-strength` は img2img の denoise 量、または txt2img high-resolution second pass の denoise 量を指定します（既定 `0.75`）。txt2img では high-resolution を有効にした場合に使われ、値域は WebUI に委ねます。 `--stable-diffusion-webui-negative-guidance-minimum-sigma` は浮動小数点の sigma 閾値（既定 `0`）を送り、対応 sampler でこの閾値未満の sigma における negative guidance を省略します。Hermit は値域を検証しません。 `--stable-diffusion-webui-sigma-churn` は stochasticity 量を浮動小数点で指定し（既定 `0`）、AUTOMATIC1111 では Euler、Heun、DPM2 sampler にだけ作用します。UI の0〜100範囲は Hermit では検証しません。 `--stable-diffusion-webui-sigma-maximum` は stochasticity を適用する sigma の上限を浮動小数点で指定し（既定 `0` は無限大）、同じ3種の sampler にだけ作用します。UI の0〜999範囲は Hermit では検証しません。 `--stable-diffusion-webui-sigma-minimum` は stochasticity を適用し始める sigma を浮動小数点で指定し（既定 `0`）、同じ3種の sampler にだけ作用します。UI の0〜10範囲は Hermit では検証しません。 `--stable-diffusion-webui-sigma-noise` は追加 noise multiplier を浮動小数点で指定し（既定 `1`）、sampling 中の detail loss を補う noise を制御します。UI の0〜1.1範囲は Hermit では検証せず、効果は sampler に依存します。 `--stable-diffusion-webui-override-settings` は WebUI generation API に渡す一回限りの設定を JSON object で指定します。key と値の有効性は WebUI 側が判定します。既定では `--stable-diffusion-webui-override-settings-restore-afterwards` が true で、生成後に設定を戻します。false にすると変更を残します。 `--stable-diffusion-webui-refiner-checkpoint` は WebUI にある refiner checkpoint 名を指定し、空（既定）なら無効です。指定すると built-in Refiner script を有効にします。`--stable-diffusion-webui-refiner-switch-fraction` は既定 `0.8` の切り替え閾値で、`1` は切り替えなしを意味し、WebUI の設定に応じて sampling step または model timestep の比率として解釈されます。checkpoint の検索と互換性確認は WebUI 側が行います。switch fraction は checkpoint が選択されている場合だけ作用し、UI 範囲0.01〜1.0を Hermit は検証しません。 `--stable-diffusion-webui-disable-extra-networks` は generation 中の extra network activation を省略します。既定は通常どおり activation し、true にしても prompt parsing や他の script callbacks は止めません。 `--stable-diffusion-webui-force-task-id` は任意の task ID を指定し、空（既定）なら WebUI が txt2img/img2img 用 ID を生成します。`--stable-diffusion-webui-script-name` は WebUI に登録された mode 対応 selectable script を選び、空（既定）なら選択しません。`--stable-diffusion-webui-script-args` は選択 script の positional arguments を JSON array で渡します。script name がないと arguments は適用されず、Hermit は array shape を事前検証しません。`--stable-diffusion-webui-infotext` は生成 parameter text を WebUI に渡し、request に指定されていない field の補完に使います。Hermit が既定値も request に送る field は infotext で上書きされません。`--stable-diffusion-webui-adetailer-enable`（既定 false）は WebUI に導入された ADetailer extension を有効にし、既定 detector model `face_yolov8n.pt` を使い、`--stable-diffusion-webui-adetailer-model` で名前を上書きできます（ADetailer を有効にした場合のみ適用）。extension と model は server 側に必要で、Hermit は有無を検査しません。`--stable-diffusion-webui-adetailer-prompt` / `--stable-diffusion-webui-adetailer-negative-prompt` は各々空（既定）なら通常の generation prompt / negative prompt を継承し、非空なら extension 用の値として渡します。`--stable-diffusion-webui-save-images`（既定 false）は WebUI server 側の sample/grid 保存を制御し、Hermit の local output 保存とは別です。`--stable-diffusion-webui-send-images`（既定 true）は false を request 前に拒否します。Hermit の generate は返却画像を保存する契約です。Stable Diffusion WebUI が返す `images[0]` は `--stable-diffusion-webui-output-file` に binary 保存され、既定名は日時付き `.png` です。relative path は `--path-base` 基準で解決され、親 directory は自動作成されます。

対応 route の credentials は `--api-key` で指定します。通常は Bearer authorization ですが、Anthropic Messages は backend に応じて `x-api-key` または Bearer、vLLM-Omni の OpenPI session は `Api-Key` scheme を使います。option の登録は command/backend/route ごとに異なり、公開 endpoint や未認証 alias の一部では拒否されます。個々の scope と例外は [CLI option 台帳](docs/CLI_OPTION_INVENTORY.md#api-key-の-credential-consumer)を参照してください。その他の認証 header は `--http-headers` で指定します。

## ビルドと開発

現在の開発・検証対象は Windows x64 です。`./build.ps1` で build と test を実行します。Linux/macOS 用 bootstrap は source に保持していますが、環境準備と実測は無期限保留です。

```powershell
./build.ps1 build
./build.ps1 test
```

toolchain、test、platform の保留範囲は[ビルドとテストの手順](docs/TESTING.md)、依存関係と license は[依存関係一覧](docs/DEPENDENCIES.md)を参照してください。Linux/macOS の build・runtime 検証は無期限保留で、対応済みとは扱いません。

## 資料

- [はじめての Hermit](docs/TUTORIAL.md): Ollama を使った接続確認から、生成・反復・INI 設定までのチュートリアル
- [技術仕様書](docs/SPECIFICATION.md): CLI、設定、macro、ファイル処理など現行実装の説明
- [バックエンド API 対応台帳](docs/BACKEND_WEB_API_COVERAGE.md): upstream API ごとの対応・未対応範囲
- [CLI option 台帳](docs/CLI_OPTION_INVENTORY.md): option の登録、適用範囲、consumer
- [ビルドとテスト](docs/TESTING.md): toolchain と test の実行手順
- [課題一覧](docs/ISSUES.md): 既知課題と次の作業
- [資料ガイド](docs/README.md): 資料の役割と正本

## ライセンス

本プロジェクトは [MIT License](LICENSE) の下で提供されています。
第三者依存のライセンス・通知は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) を参照してください。

Stable Diffusion WebUI の inpainting option は API/processing default に従います（fill=0、full-resolution=true、padding=0）。UI の初期値とは異なる項目があります。
