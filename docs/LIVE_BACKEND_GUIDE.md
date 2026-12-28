# 実 backend 検証

llama.cpp の設定保存 API は `scripts/setup-live-llama-storage.ps1` で b13735 を準備し、project-local Python で `scripts/test-live-llama-storage.py --model <gguf-path>` を実行します。MSYS2 runtime と loopback 権限を使用します。設定先を一時 directory に隔離し、GET が報告する path を照合してから POST します。再取得結果と保存ファイルを照合し、終了時に一時 directory を削除します。b13603 の 404 は `-Backend llama-cpp -ProbeOperations -LlamaStorageUnavailable` で確認できます。

vLLM Messages の DLL 実測では system role、custom tool と自動 tool 選択設定を使用します。専用 launcher は `-DllMessages` 時に Hermes tool parser を有効にします。ほかの検証で必要な場合は `-EnableAutoToolChoice` を指定できます。応答の成功は tool 呼出しの生成自体を保証しません。

vLLM の隔離検証では `-GpuMemoryUtilization 0.24` のように GPU 利用枠を指定できます。既定は 0.75、fault 検証は 0.35 です。他の GPU 利用に応じて空き容量を確認し、起動できない場合は利用中のプロセスを維持して検証を延期します。利用枠を下げてもモデルと KV cache に必要な容量は確保する必要があります。

Windows の信頼済み WSS 接続は、初期 text frame を返す公開 endpoint を指定して
`scripts/probe-live-trusted-wss.py --host https://echo-websocket.fly.dev`
で確認できます。固定の非機密 JSON を送信し、DLL の upgrade、初期フレームと echo の一致を検査します。公開サービスの可用性に依存します。証明書ストアは変更しません。

vLLM LoRA の状態遷移は `test-live-wsl-vllm.ps1 -Task adapters -ProbeOperations -DllAdapters` で検証します。専用 DLL 操作で追加・削除し、モデル一覧の ID と通常 API の成功テキストを照合します。失敗時も隔離 server の一覧を確認して残った検証用 adapter を削除します。SageMaker alias の応答 bytes は上流依存のため、状態遷移で効果を確認します。

OpenAPI を取得した後、project-local Python で `scripts/check-openapi-inventory.py <capture-directory> docs/BACKEND_WEB_API_COVERAGE.md` を実行すると、取得した method/path と台帳の照合ができます。台帳上の対応記載を確認する検査で、実装や応答の成功は別途検証します。検査自体の回帰は `scripts/test-openapi-inventory.py` で確認できます。

Windows backend と WSL vLLM の launcher で `-CaptureOpenApi` を指定すると、取得した schema を台帳と自動照合します。未記載の経路や取得失敗は検証を失敗させます。

vLLM の取得時は Responses、chat tokenize、generate、chat の入力 field 名と、generate・chat の応答 field 名も配布 SDK 契約と照合します。field 名の存在を検査するため、型・入れ子・動作の確認には個別テストを使用します。

TextGen の取得時は generate・chat の入力と応答 field 名も SDK 契約と照合します。sampler の値と型、stream の終了条件は SDK と実モデルの検証で確認します。

Stable Diffusion の取得時は txt2img の入力 field 名を SDK 契約と照合します。img2img は共通 field と画像固有 field を SDK で検査し、画像生成結果を実モデルで確認します。

台帳に記載された Google Test の参照先は `scripts/check-api-test-references.py` で確認できます。テスト名の存在を確認する検査です。実行結果と操作ごとの検証内容は別途確認します。検査の回帰は `scripts/test-api-test-references.py` で確認できます。

`.\build.ps1 build-tests` 後、project-local Python で `scripts/check-api-test-execution-list.py build-network --run` を実行すると、登録済みの参照を確認して該当 Google Test を実行します。MSYS2 runtime の PATH が必要です。引数に別の build directory を指定できます。テスト内容の十分性は個別に確認してください。

Ollama の DLL カタログは `test-live-backends.ps1 -Backend ollama -ProbeOperations -DllOllamaCatalog` で確認します。版、一覧、実行中一覧、モデル詳細、単一モデル、推奨一覧の応答を検査します。LM Studio の単一モデルは `test-live-wsl-lm-studio.ps1 -ProbeOperations -DllCatalog` で検証します。証拠は CLI の結果と区別して記録します。

llama.cpp、KoboldCpp、TextGen、vLLM の SDK token 往復は `-ProbeOperations -DllTokenization` で確認します。KoboldCpp が先頭特殊トークンを文字列化する場合は、そのトークンと残りを個別に復号し、全体との連結および入力の復元を確認します。TextGen は BOS を含む場合があります。vLLM は専用の WSL launcher を使用します。

Ollama の `-ProbeOperations -DllModelLifecycle` は隔離 server で一時名へのコピー、一覧・詳細取得、削除、一覧からの消去を確認します。削除対象は生成した一時名に限ります。

Anthropic Messages の SDK 応答は `-ProbeOperations -DllMessages` で確認します。LM Studio と vLLM は専用の WSL launcher を使用します。

生成と callback 取消は `-DllGeneration` と `-DllGenerationStream`、モデル情報は `-DllModelInfo`、token count は `-DllTokenCounts`、template は `-DllTemplates` を `-ProbeOperations` と併用して確認します。各 switch は対応する backend と操作に限って実行します。

SDK の chat streaming と callback 取消は `-ProbeOperations -DllStream` で検証します。Ollama、llama.cpp、KoboldCpp、TextGen、LM Studio、vLLM を対象とします。LM Studio と vLLM は専用の WSL launcher を使用します。取消は SDK の終了状態と部分データを確認し、server 側の生成停止までは保証しません。

Ollama と llama.cpp の SDK 埋め込みは `test-live-backends.ps1 -Backend llama-cpp,ollama -ProbeOperations -DllEmbeddings` で検証します。専用モデルを起動し、2入力の結果件数、次元、数値、索引を確認します。JSON 応答 schema がある経路は実応答とも照合します。

SDK のモデル一覧は `-ProbeOperations -DllModels`、chat は `-ProbeOperations -DllChat` で確認できます。LM Studio と vLLM は専用の WSL launcher を使用します。Style-Bert-VITS2 は `-StyleDllSynthesis` を指定します。SDK consumer は先に `test-package` で構成してください。これらは代表経路の実測です。

2026-12-25 に Windows と WSL の既存隔離環境で全9 backend の SDK 代表経路を再実行しました。モデル一覧、chat、管理情報、WAV 合成の該当経路は成功しました。操作別の証拠は [実測一覧](LIVE_OPERATION_EVIDENCE.json) にあります。全 action と条件の成功を示すものではありません。

Windows x64 で実 server と既存モデルを使用する任意の検証です。通常の CTest は外部 server を必要としません。検証結果の対象範囲は [対応台帳](BACKEND_WEB_API_COVERAGE.md) と [ISS-030](ISSUES.md) を参照してください。

## 操作別の証拠

[操作別実測一覧](LIVE_OPERATION_EVIDENCE.json) は取得した証拠がある ID のみを収録します。未掲載 ID は未検証です。 `hermit_operation` は指定した CLI 操作の成功と応答チェック、`read_only_transport` は GET の到達確認です。後者は専用 adapter の検証を意味しません。GET/POST や alias を持つ行は、成功した経路だけの証拠であり、全経路の完了を意味しません。

Windows backend は `.\scripts\test-live-backends.ps1 -ProbeOperations -ProbeReadOnly`、LM Studio は `.\scripts\test-live-wsl-lm-studio.ps1 -ProbeOperations`、vLLM は `.\scripts\test-live-wsl-vllm.ps1 -ProbeOperations -DevMode` で実行します。Style-Bert-VITS2 Editor は `-Backend style-bert-vits2 -StyleEditor -ProbeOperations` を指定します。開発用操作は専用の隔離 server に限ります。結果は無視対象の `.tools/live-backends/evidence/` に保存します。

vLLM の `-Task docs-content -ProbeOperations` はモデル一覧、Prometheus 指標、OpenAPI の必須経路と Swagger・ReDoc の HTML 要素を検証します。資料と指標は汎用転送による確認です。

`test-live-backends.ps1 -Backend ollama -OllamaCatalog -ProbeOperations` はモデルの版、一覧、実行中一覧、詳細、推奨一覧の応答を Ollama 0.40.24 で確認します。実行中一覧は空でも有効です。

2026-12-24 に `test-live-backends.ps1 -Backend ollama -CurrentOllama -ProbeOperations` を再実行し、Ollama 0.40.24 の 25 operation を確認しました。認証を要する balance・usage は HTTP 401、公式配布版の pprof 5経路は HTTP 404 となり、機能成功には数えていません。

llama.cpp の `-LlamaMetrics` は Prometheus 指標を検証します。`-LlamaTasks` は隔離 server の背景タスクについて、作成、購読時の snapshot、出力位置、停止状態を確認します。いずれも `-Backend llama-cpp -ProbeOperations` と併用します。

`-LlamaCatalog` はモデル一覧、token 往復、3種類の token count を確認します。TextGen の `-TextGenCatalog` は一覧・詳細と token 往復を確認します。各 backend と `-ProbeOperations` を指定します。TextGen は encode 時に BOS を追加する場合があります。

LM Studio の `test-live-wsl-lm-studio.ps1 -ProbeOperations -Catalog` は native 一覧の loaded instance とモデル詳細、OpenAI 互換一覧を確認します。

`-ProbeOperations -DllLegacy` は DLL から LM Studio の native v0・OpenAI モデル一覧、v0 chat・completion・embedding を検証します。既存の embedding モデルを一時ロードし、終了時に隔離 server とともに解放します。生成 smoke は出力ファイルと会話履歴の assistant 内容の一致を確認します。

一覧の再生成には project-local Python で `scripts/summarize-live-evidence.py <evidence-directory> docs/BACKEND_WEB_API_COVERAGE.md docs/LIVE_OPERATION_EVIDENCE.json` を実行します。版と操作の対応は実行環境を確認して更新します。出力には応答内容を含めません。外部認証、専用モデル、起動条件を要する操作は、それぞれの環境で検証が必要です。

生成の JSON probe は選択肢、本文または reasoning、Messages の content、native output と Responses の状態を確認します。stream probe は生成 delta と終了イベントを確認します。トークン化、埋め込み、再順位付けでは応答形式と数値を検査します。検証ロジックの回帰は `scripts/test-live-generation-contract.py` で実行できます。過去の証拠にはこれらの強化前の確認も含まれます。

vLLM Responses の型付き操作は `test-live-wsl-vllm.ps1 -Task responses -ProbeOperations` と `-ProbeOperations -DllResponses` で確認できます。応答 store を有効にした隔離 server で、作成、取得、取消、取消後の状態を検証します。

vLLM-Omni の `-Task image-formats -ProbeOperations` は SDXL で複数 PNG、JPEG、WebP、単一ファイルと ZIP を確認します。ZIP は CRC と格納画像数を検査します。5経路が成功しました。

KoboldCpp 1.127.1 は `setup-live-kobold.ps1 -Version 1.127.1` で配置し、`test-live-backends.ps1 -Backend koboldcpp -KoboldVersion 1.127.1 -ProbeOperations -KoboldBatchUnavailable` または `-KoboldUtilities` で確認できます。batch upscale は HTTP 404、slots は HTTP 501 でした。成功経路には数えません。

`scripts/audit-live-evidence.py <evidence-directory>` は定義済み probe と結果を照合します。期待した HTTP エラーも probe の検証成功に含むため、終了コード 0 は全操作の成功を意味しません。旧形式の記録は ID の順序で照合し、重複結果は追加の証拠に数えません。経路別の確認内容と環境制約は各 probe と本書の記録を参照してください。

新しい probe 結果は定義の SHA-256 を含みます。質問や選択肢の順序を含む定義が変わると監査は不一致を報告し、集計から除外します。旧記録は定義との対応が未確認です。再実測した記録だけを要求する場合は `--require-fingerprints` を指定します。

Ollama の隔離 proxy・account・local cloud・local web の DLL 検証は `ollama_dll_fixture_cases.py` の要求と検査名を指紋に含めます。専用 fixture の定義は通常の CLI probe と分けて照合します。指紋付き結果が現行定義に対応しない場合、監査は失敗します。

通常の監査は旧記録も照合し、未結合件数を別に表示します。失敗記録を置換する場合は、対応する現行定義の fingerprint と成功結果の検査種別を確認します。記録件数には同じ操作の複数経路や重複が含まれ、全操作の成功率を表しません。

`scripts/report-live-operation-gaps.py --gaps` は台帳の ID ごとに実サーバー成功、条件付き成功、仕様上の恒久非対応確認、期待エラーのみ、未確認、退役重複を区別します。`--dll-gaps` は DLL 操作の証拠を独立して表示し、CLI 成功や転送だけの証拠を DLL 成功に数えません。2026-12-27 時点で 551 ID 中、DLL の実サーバー成功 519、条件付き成功 24、恒久非対応確認 1、期待エラーのみ 4、退役重複 3 です。実サーバー成功は少なくとも一経路の証拠です。認証、alias、モデル、起動条件ごとの完了は個別に確認します。分類の回帰は `scripts/test-live-operation-gaps.py` で確認できます。

`hermit_transport` は `backend-api` 経由の到達確認です。専用 adapter の証拠とは区別します。成功した ID も alias、stream、異なるモデルや設定をすべて検証したことにはなりません。台帳の各条件と照合して追加検証します。

alias の追加検証には llama.cpp の `-LlamaAliases`、`-LlamaTtsAlias`、`-LlamaAudioAlias`、`-LlamaRerankAliases` を使用します。

llama.cpp の `-LlamaRouterLifecycle -ProbeOperations` は実 router の SSE を購読し、load/unload に伴う状態遷移を確認します。b13603 は `status_change` で loaded/unloaded を通知しました。初回イベントだけの確認は `-LlamaRouter` で実行できます。

`-LlamaDownloadEvents -ProbeOperations` は隔離 cache にモデルを取得し、進捗の done/total、完了イベント、一覧反映、削除後の一覧からの消失を確認します。取得にネットワークを使用します。

`-LlamaDownloadInterrupt -ProbeOperations` は取得中の unload、停止を示すイベント、再取得の完了と削除を確認します。

`-LlamaSidecar -ProbeOperations` は公開 SmolVLM の projector を取得し、モデルを unload してから sidecar だけを削除します。モデル本体が一覧に残ることも確認します。

`-LlamaSessionOffset -ProbeOperations` は生成した SSE の byte-offset 再開、lookup、cancel、取消後の 404 を確認します。

vLLM の `-Task weight-checker -ProbeOperations` は checksum と一致・不一致比較を確認します。 `-Task weight-checker-reset` は専用の一時 server で重みを reset し、checksum の変化を確認して server を終了します。

`-Task sleep-lifecycle -ProbeOperations` は sleep level 0/1、KV cache 解放、wake の tags と状態の復元を確認します。`-Task pause-lifecycle -ProbeOperations` は abort、wait、keep の各 mode で生成中に pause し、状態と resume 後の stream 終了理由を確認します。生成が先に終了すると abort の検証は失敗する場合があります。どちらも検証専用 server を使用し、実サーバーで成功しました。

llama.cpp b13603 の CORS proxy は `-LlamaProxyPublic` で公開 URL の GET、POST の HTTP 405、private URL の HTTP 400、`-LlamaProxyDisabled` で無効時の HTTP 403 を確認します。`-LlamaProxy` は隔離 loopback 宛てに限って private URL を許可します。いずれも `-Backend llama-cpp -ProbeOperations` と併用します。

KoboldCpp の `-KoboldAliases`、`-KoboldAudioAlias`、`-KoboldImageAliases`、`-KoboldViewAliases`、`-KoboldModelAliases` をそれぞれ `-ProbeOperations` と併用します。Style-Bert-VITS2 の旧 audio path は `-StyleAudioAlias` で HTTP 404 を確認します。Stable Diffusion の GET/POST は `-StableDiffusionOptionsMethods` を使用します。vLLM の score alias は `test-live-wsl-vllm.ps1 -Task rerank -ScoreAlias -ProbeOperations` を使用します。証拠の `path` は検証した経路を示します。

`expected_error` は実サーバーの指定 HTTP エラーと Hermit の失敗終了を確認した記録です。機能の成功には数えません。`hermit_transport` は汎用転送、`hermit_operation` は専用操作を使った記録です。

Stable Diffusion の内部 UI API は `--nowebui` では登録されません。`-StableDiffusionOptionsMethods -ProbeOperations` は UI を有効にして設定取得・更新と内部 API を確認します。Gradio 5.49.1 は `/gradio_api/file=` で取得でき、`/file=` と `/c/file=` は 404 でした。Gradio の検証には `test-live-gradio-modern.ps1` を使用します。

Style-Bert-VITS2 の DLL `synthesize` は `-StyleDllSynthesis -ProbeOperations` で POST の WAV 応答を確認します。Windows の shared library と package test の consumer を含む build が必要です。CLI の GET 合成と別の証拠として `dll_operation` に記録します。

2026-12-24 の台帳 545 ID のうち、539 ID に成功経路の証拠があります。うち 439 ID は専用操作を使用しました。ソースビルドと隔離 upstream fixture の結果を含みます。成功数は全条件の完了数を表しません。個別の経路は実測一覧で確認してください。

各証拠の `environment` は `local_server` が実サーバー、`server_with_untrained_model` が未学習モデル、`loopback_fixture` が代替サーバーを示します。`alternate_backend_server` は別 backend の互換経路を示します。`patched_server` 系は変更したサーバー、`server_with_*_fixture` と `router_with_engine_fixture` は依存先を隔離した検証です。実クラウドや実 GPU recovery の成功とは区別します。

`test-live-wsl-omni.ps1 -Task depth-outputs -ProbeOperations` は Video Depth Anything Small で MP4 と NPZ の内容、および深度データを省略した MP4 出力を検証します。フレーム間隔の指定はモデル依存です。上流の [Video Depth API](https://docs.vllm.ai/projects/vllm-omni/en/latest/serving/video_depth_api/) では Depth Anything 3 が対応し、Video Depth Anything は指定を拒否します。[DA3 Small](https://huggingface.co/depth-anything/DA3-SMALL) は `setup-live-da3.ps1` で固定 revision と checksum を照合し、`-Task depth-da3` で間隔 2 のフレーム番号、カメラ行列、MP4・NPZ を検証しました。

実サーバーで成功した経路は 517 ID です。SB-020 は標準の status、g2p、音声 stream を `-StyleNativeTransport` で検証しました。WebSocket は拡張 fixture を使用します。

FLUX.2 Klein 4B は `scripts/setup-live-flux-klein.py` で固定 revision と SHA-256 を照合し、`test-live-wsl-omni.ps1 -Task edit-trained -ProbeOperations` で画像編集を検証しました。GPU メモリ節約に layerwise offload を使用します。

画像の DLL 検証は `test-live-wsl-omni.ps1 -Task image-formats -ProbeOperations -Dll` で PNG/JPEG/WebP と ZIP を確認します。`-Task edit -ProbeOperations -Dll` と `-Task edit-trained -ProbeOperations -Dll` は通常編集と単一段階 pipeline の streaming 拒否を確認します。vLLM-Omni 0.34.0 は単一段階で `stream:true` を HTTP 400 にします。複数段階の実 streaming は未検証です。

`test-live-image-edit-serializer.ps1` は上流の SSE serializer に合成した段階出力を渡し、その結果を DLL と SDK で検証します。途中で段階が失敗した場合のエラーイベントと終端も検査します。実モデルによる複数段階推論の検証には対応モデルと GPU 資源が必要です。

SAM 3 と Stable Audio Open の学習済みモデルは HF アクセスを用意できないため保留です。小型の未学習モデルによる API 検証は成功しています。学習済みモデルの推論品質と互換性は未確認です。アクセス権が得られた場合に限り、各モデルの利用条件を確認して再開します。

π0 は Gemma 条件の確認と取得・隔離利用の承認後、`setup-live-pi0-trained.py` で固定 revision と重みの SHA-256 を照合しました。WSL の `convert-live-pi0-tokenizer.py` で tokenizer を変換し、`test-live-wsl-omni.ps1 -Task pi0-trained -ProbeOperations` で学習済みモデルの推論・50×32 action・reset を確認しました。2026-12-24 に再検証し、`VLLM-064` が成功しました。現行 DLL の `-Dll` でも `VLLM-064` の推論と reset を再確認しました。合成観測を使用し、物理機器は接続しません。

SAM3 の `-Task segment-tracker -ProbeOperations` は画像 RLE と動画の複数 prompt・mask video を検証します。`setup-live-omni-fixtures.ps1 -Task segment` と `scripts/setup-live-sam3-tracker-overlay.sh` で準備します。0.35.0rc1 の tracker では複数 frame の object pointer の次元結合が失敗したため、隔離 overlay で shape を補正しました。補正済みサーバーと未学習モデルの証拠として記録します。未変更サーバーの成功証拠は別の `-Task segment-native` に記録します。

`-Task audio-formats -ProbeOperations` は未学習 Stable Audio で WAV、MP3、FLAC、PCM を検証します。API の `audio_length` で 0.04 秒を指定し、WAV の実フレーム数とサンプルレートから長さを照合します。0.35.0rc1 は 44.1 kHz の Opus 書き込みを libsndfile が拒否しました。`scripts/setup-live-opus-overlay.sh` と `-Task audio-opus-overlay` は 48 kHz への再サンプリングを加えた隔離環境で Opus を検証します。補正環境の成功は別の証拠に記録します。

Omni 0.35.0rc1 の未変更 server でも `-Task segment-native`、`-Task audio-native`、`-Task pi0-native` で未学習モデルによる検証が成功しました。π0 は一部の起動で policy_server_config が取得できず handshake が失敗しました。同じ設定で再実行した 2 回は推論と reset が成功しました。起動時の差異の原因は未特定です。

公式 MCP server-everything 1.0.0 は `setup-live-mcp-everything.ps1` で配置し、`-KoboldMcpReal -ProbeOperations` で initialize・一覧・echo を検証します。

KoboldCpp の `-KoboldUtilities -ProbeOperations` は隔離した読み取り専用 stdio MCP サーバーを起動し、initialize・tools/list・tools/call の結果を確認します。KoboldCpp 自体の MCP 経路を使用します。Ollama 0.40.24 の balance・usage は未認証時の HTTP 401 と CLI の失敗終了を確認しました。認証済みの応答は隔離 upstream で検証しています。

### 成功証拠がない ID

| ID | 条件と結果 |
| --- | --- |
| LCP-028、LCP-046、KC-040 | 台帳上の重複。対応先はそれぞれ LCP-003、LCP-038、KC-019 |
| KC-024、KC-104 | KoboldCpp 1.127 は batch upscale が 404、slots が 501 |
| CU-049、CU-050 | 所有権移譲は無効なテスト用 credential で 403。Agent events の未所有 workflow 購読は unauthorized。認証済み移譲・購読は未確認 |

OLL-008、009、022、023 は合成した無効キーで公式 hosted API が HTTP 401 を返し、Hermit が失敗終了することを確認しました。再現には `probe-live-ollama-hosted-auth.py` を使います。専用 CLI の成功応答と要求は隔離 HTTPS fixture で確認済みです。現在の `test-live-ollama-hosted-fixture.ps1` は既に信頼されている localhost 証明書と秘密鍵を引数に取り、OS の信頼ストアを変更しません。実クラウドの認証済み応答は未検証です。

CU-045 は実 ComfyUI の builder URL のみを隔離 loopback fixture に差し替え、Hermit から送信した bundle と応答を確認しました。再現には ComfyUI の project-local Python で `test-live-comfy-deploy-bundle.py` を実行します。実クラウドへのアップロードは未実施です。

VLLM-040、084 は vLLM 0.35.0 の実 HTTP router と隔離 engine fixture で専用 CLI の成功を確認しました。`test-live-wsl-vllm-fault-router.ps1` で再現できます。実 GPU recovery は未確認です。単一 DP は上流設定で拒否され、2 rank の NIXL と Mooncake EP は engine 起動時に失敗しました。`test-live-wsl-vllm.ps1 -Task fault -FaultBackend <backend> -ProbeOperations` で再現できます。

KC-024 は専用 batch CLI から実 KoboldCpp 1.127 の未実装 route へ送信し、404 と失敗終了を確認しました。`test-live-backends.ps1 -Backend koboldcpp -KoboldBatchUnavailable -ProbeOperations` を使います。KC-104 の 501 と合わせて成功経路には数えません。

CU-050 は隔離 ComfyUI の userdata に workflow を保存し、Agent の一覧 ID を取得して購読しました。Agent は `unauthorized` を返しました。thread へのメッセージも HTTP 403 でした。再現には `test-live-comfy-agent-local.ps1` を使います。認証済みの購読と所有権移譲は未検証です。

`-Backend comfyui -ProbeOperations -DllComfyChat` は隔離モデル directory と待機ノードを使い、chat の作成、一覧、履歴、入力待機、返信、別 client と prompt 不一致の拒否、reset を DLL 経由で確認します。返信後のノード出力、待機解除、重複返信の拒否も確認します。実際の生成モデルは使用しません。定向 interrupt は直接 HTTP で送信し、2秒以内に待機が解除されない場合は chat input でノードを解放します。固定版の上流では解除されないことを確認しました。この経路は取消成功の証拠には含めません。`test-live-comfy-route-registry.py` は CPU server の登録 route と台帳を比較します。static mount と alias は別に扱います。

KC-024 は `test-live-backends.ps1 -Backend stable-diffusion-webui -ProbeOperations -DllKoboldBatchAlternate` で、SD WebUI の batch endpoint を KoboldCpp DLL client から呼び出し、PNG 2枚を確認しました。実 KoboldCpp の成功を示す証拠ではありません。

同じ ComfyUI 隔離環境で DLL の CU-049 は HTTP 403、CU-050 は workflow ID が一致する unauthorized フレームを確認しました。

隔離 Comfy アカウントと追加 GPU は用意できないことを確認しました。CU-049/050 の認証済み成功と VLLM-040/084 の実 GPU recovery は環境が変わるまで未検証です。router fixture の成功は GPU recovery を保証しません。

OLL-018、047～050 は公式配布の Windows/Linux 0.40.24 と Windows 0.40.14 で HTTP 404 でした。固定 revision の 0.40.24 ソースに Go 標準の `net/http/pprof` import を追加した Linux 検証ビルドでは、5経路の応答形式を確認しました。配布版の対応を示す証拠には含めません。再現には `setup-live-wsl-ollama-pprof-source.ps1` と `test-live-wsl-ollama-pprof-source.ps1` を使います。公式 Windows 配布の 404 は `setup-live-ollama-pprof.ps1` と `test-live-ollama-pprof.ps1` で再現できます。

OLL-019、026、042、043 は公式ソースのローカル proxy と隔離 upstream fixture で成功しました。検証用署名キーを WSL 内に生成し、実アカウントへの接続は行いません。再現には `test-live-wsl-ollama-proxy.ps1` を使います。実クラウドの認証済み応答は未確認です。

OLL-041、046 は signout の固定接続先だけを loopback に差し替えたソースビルドと隔離 upstream fixture で成功しました。`setup-live-ollama-account-overlay.sh` でビルドし、`test-live-wsl-ollama-proxy.ps1 -Account` で再現します。実アカウントの変更は未実施です。

VLLM-062 は Wan fixture の動画出力 stream で MP4 保存を確認しました。Windows で終端イベント受信後の切断を内部エラーとして扱う問題を修正し、再実行で成功しました。

公式 Wan 2.1 T2V 1.3B Diffusers の固定 revision を `scripts/setup-live-vllm-video.py` で取得し、全重みの SHA-256 を確認しました。`scripts/stage-live-wan.sh <project-root>` は共有モデルへの project-local リンクを照合します。WSL はその path を使用します。`test-live-wsl-omni.ps1 -Task video-trained -ProbeOperations` で動画の生成・取得・削除・stream 保存の 6 probe が成功しました。保存 MP4 の container、video track、media data を検査します。実測は `vllm-omni-video-trained` に分離して記録します。生成品質の評価は実施していません。

VLLM-061 は未学習の小型 Qwen2.5-Omni thinker で動画入力、テキスト応答、session 終了を確認しました。`test-live-wsl-omni.ps1 -Task video-input -ProbeOperations` で再実行できます。公式 3B モデルは `setup-live-qwen-omni.ps1` で取得し、`-Task video-input-trained -ProbeOperations` で動画入力から応答・session 終了まで確認しました。12GB GPU では KV cache を 128 MiB、最大文脈長を 1024 に設定して検証しました。小型 fixture は `-ConfigOnly` で設定と tokenizer を取得後、WSL の Omni Python で `create-live-tiny-qwen-omni.py <source> <target>` を実行して再生成します。

## 残る実測条件

未補正 Haru DLL の取消なし試験では、入力 commit と音声 delta まで到達しました。再試験でも240秒以内に `response.done` は届きませんでした。0.35.0rc1 の Haru duplex の data plane は `end_of_turn` に常に `False` を返し、plugin は外部 turn signal と client commit を非対応と宣言します。上流はフレーム単位の継続入力を前提とします。自然終了は未確認です。既存の取消付き成功を自然終了の証拠には数えません。

未補正の vLLM-Omni 0.35.0rc1 と学習済み Haru-4B の DLL duplex は `test-live-wsl-omni.ps1 -Task haru-native -ProbeOperations -Dll` で確認します。VLLM-063 は音声 delta、応答完了、session close を照合します。自然な応答終了の検証は引き続き別条件です。

自然終了専用の検証は同じコマンドに `-NaturalHaru` を指定します。音声を commit して cancel を送らず、session ID と capabilities、event sequence、応答開始から音声 delta、`response.done` の `completed`、session close の順序を検査します。再試験では音声 delta を受信しましたが、240秒以内に完了通知は届きませんでした。timeout は環境保留として記録し、成功証拠に含めません。

- Ollama の compaction は Qwen3 4B で成功しました。小型モデルでは HTTP 500 / 400 でした。クラウド認証を要する検索・アカウント操作は未実施です。pprof は Windows/Linux 0.40.24 と Windows 0.40.14 で HTTP 404 でした。Linux の検証は `setup-live-ollama-linux.ps1` と `test-live-wsl-ollama-profile.ps1` で再現できます。クラウド残高・使用量は認証条件に依存します。
- ComfyUI は `setup-live-comfy-agent.ps1` で公式 Agent 0.2.3 を追加し、`-ComfyAgent` で identity と workflow 一覧を確認しました。events は公式形式の文書購読に対する unauthorized 応答を確認しました。所有権移譲は既存 credential が必要なため未実施です。offline 構成のクラウド操作は 403 でした。Stable Diffusion の拡張転送は隔離した拡張で確認しました。Gradio の経路は導入版と生成する component に依存します。
- KoboldCpp の batch upscale は v1.127 で 404、slots は 501 でした。vLLM の分散 fault tolerance は外部 LB、複数 rank、FT 対応 all-to-all backend を必要とします。NIXL を隔離導入して再試行しましたが、単一 GPU での複数 rank 接続が失敗しました。DeepEP のビルドには CUDA toolkit が必要です。`setup-live-tiny-moe.ps1` と `test-live-wsl-vllm.ps1 -Task fault -ProbeOperations` は起動条件の確認用です。Responses の生成・SSE・取得・取消は応答 store を有効にして検証しました。

Omni 0.34.0 の動画生成、画像編集、音声、SAM3、OpenPI は専用の小型またはランダム初期化モデルで実 API を検証しました。OpenPI は合成観測で推論と reset を実行し、物理機器は接続しません。品質評価や学習済みモデルの互換性は対象外です。`test-live-wsl-omni.ps1 -Task video|edit|audio|segment|pi0 -ProbeOperations` を個別に実行します。fixture の準備には `setup-live-omni-fixtures.ps1` と `setup-live-pi0.ps1` を使用します。動画入力ストリームには対応 multimodal モデルが必要です。動画 body の route は 0.34.0 にありません。0.35.0rc1 の隔離環境は `setup-live-omni-bodies.ps1` で準備し、`test-live-wsl-omni.ps1 -Task bodies-route -ProbeOperations` で非対応モデルの HTTP 400 を確認します。承認済み SAM License のモデルを setup-live-sam3d-body.py で配置し、-Task bodies -ProbeOperations で成功推論を確認しました。公式配布物と公開ミラーの Git/LFS ハッシュを照合し、固定 revision から取得します。duplex route は対応モデルと session mode の指定が必要です。

`-StableDiffusionExtension` は隔離した A1111 拡張の HTTP 転送を確認します。`-OllamaCompact` は既存の Qwen2.5-VL 7B で compaction を試します。`test-live-wsl-omni.ps1 -Task run` は Omni の run 操作を独立した stage で確認します。

A1111 拡張の Gradio 3.41.2 音声ストリームで byte 列の保存を確認しました。modern API は A1111 の固定依存と分離し、`setup-live-gradio-modern.ps1` と `test-live-gradio-modern.ps1` で Gradio 5.49.1 の upload、SSE、ファイル取得を確認します。Windows の native path と API prefix の差を含みます。A1111 本体を Gradio 5 に更新した構成の互換性は未確認です。

Omni の `test-live-wsl-omni.ps1 -Task video-list -ProbeOperations` は既存モデルで動画ジョブ一覧と存在しない ID の 404 を確認します。動画生成成功は別途 Wan fixture で検証しました。エラー確認は生成成功に数えません。

llama.cpp の音声検証には `setup-live-llama-audio.ps1` と `setup-live-llama-stream-audio.ps1` を使用します。`-LlamaAudio` は Qwen3-ASR の通常文字起こし、`-LlamaStreamAudio` は LFM3 の realtime、`-LlamaTts` は Kokoro の WAV 合成を確認します。各指定に `-Backend llama-cpp -ProbeOperations` を組み合わせます。

KoboldCpp の vision と upscale は `setup-live-kobold-vision.ps1` で配布ハッシュを照合し、`-KoboldVision` と `-KoboldImages` で検証します。音声は `setup-live-kobold-audio.ps1` と `-KoboldAudio` を使用します。v1.127 の batch upscale は対象 route が 404 のため成功に含めません。

llama.cpp の Vertex、proxy、task は `-LlamaVertex`、`-LlamaProxy`、`-LlamaTasks` を使用します。task は隔離 server の shell tool を明示的に有効化します。Stable Diffusion の `-StableDiffusionRestart` は restart 要求と process 終了までを確認します。外部 supervisor の再起動は対象外です。

TextGen の画像生成は `setup-live-textgen-images.ps1` と変換済み SDXL を使い、`-Backend text-generation-webui -TextGenImages -ProbeOperations` で検証します。DLL 経由の生成には `-DllTextGenImage` を指定します。PNG のチャンク CRC、寸法、枚数、応答形式を照合します。TextGen 4.9 の Windows CPU 環境で画像生成が成功しています。CPU 実行には時間がかかります。

KoboldCpp の音楽操作は `setup-live-kobold-music.ps1` で公式モデルを取得します。`-KoboldMusic` は計画と WAV 生成、`-KoboldTranscribeMusic` は既存 WAV fixture の SheetSage2 文字起こしを確認します。各指定に `-Backend koboldcpp -ProbeOperations` を組み合わせます。fixture が 24 kHz mono PCM16 でなければ、ffmpeg で形式だけを変換します。検証コードは合成音を作りません。

Ollama の音声検証は `setup-live-llama-stream-audio.ps1` と `setup-live-ollama-speech.ps1` を順に実行します。後者は公式 manifest と照合した LFM3 の GGUF と projector を隔離 store に配置します。`-Backend ollama -CurrentOllama -OllamaAudio -ProbeOperations` で合成、文字起こし、翻訳を確認します。Phonon の公開 tag は Windows で MLX runtime を要求したため、この検証では使用しません。

追加の隔離検証は `-LlamaRouter`、`-LlamaDownload`、`-KoboldFeatures`、`-KoboldEmbedding`、`-KoboldShutdown`、`-ComfyUsers`、`-ComfyStatic`、`-ComfyExtension`、`-StableDiffusionGradio`、`-StableDiffusionTraining` を対象 backend とともに `-ProbeOperations` に指定します。拡張検証は検証用 custom node のみを読み込みます。学習は SD 1.5 と隔離 fixture を使い、HTTP 成功に加えて本文の学習エラーも検査します。

KoboldCpp の Admin feature probes は実 server にランダムな一時 Admin password を設定し、Admin list、reload、state 操作を同じ値の Bearer credential で確認します。credential は証拠ファイルに保存しません。

llama.cpp の `-LlamaVertex` は Vertex prediction モードを起動します。vLLM の `-Task weight-control -ProbeOperations` は sparse disk backend と元の checkpoint 値を保持する patch を使い、初期化、開始、更新、終了、版更新、停止を確認します。IPC/NCCL の通信経路の検証を意味しません。KoboldCpp の `-KoboldUtilities` は Responses と native alias も確認します。

Ollama の compaction は Windows の Qwen3 4B で成功しました。Linux 0.40.24 の pprof も HTTP 404 でした。認証済みクラウド操作と複数 GPU の分散検証には追加環境が必要です。

llama.cpp の FIM は `setup-live-fim-model.ps1` で公式コードモデルを取得し、`-Backend llama-cpp -FimModel -ProbeOperations` で確認します。router の load/unload は `-LlamaRouter` を指定します。vLLM の renderer と token generation は `-ScaleOut` で検証します。2026-12-22 の実測では TextGen 4.9 の logits が数値マップを直接返し、Ollama 0.32.6 の copy/delete が空の成功応答を返したため、両形式を扱う実装と回帰テストを追加しました。

vLLM の専用モデルは `setup-live-vllm-pooling.ps1` と `setup-live-vllm-whisper.ps1` で取得し、`test-live-wsl-vllm.ps1 -Task embedding|rerank|whisper -ProbeOperations` の各値を個別に指定して検証します。Whisper には公式 audio extra が必要です。LoRA fixture は `create-live-vllm-lora.py` を WSL の vLLM 仮想環境で実行して生成します。`-Task controls -ProbeOperations -DevMode` は隔離した loopback server で LoRA、sleep、RPC、profiling を実行します。profiling trace は WSL 仮想ディスク内に生成されます。

vLLM-Omni は同じ WSL 内の別仮想環境を使用します。`setup-live-vllm-omni.sh` で構築し、既存 SDXL checkpoint を `convert-live-omni-sdxl.py` で Diffusers 形式へ変換します。`test-live-wsl-omni.ps1 -ProbeOperations` で画像生成、`-Task controls` で stage sleep/wake を検証します。`setup-live-vllm-tts.ps1` で Qwen TTS を取得し、`-Task tts -ProbeOperations` で音声生成、バッチ、voice 登録・削除、WebSocket を検証します。0.34.0 で成功しました。他の対応モデルと検証条件は「残る実測条件」を参照してください。

llama.cpp の `-LlamaSession` は stream の開始、lookup、resume、cancel を隔離 server で確認します。vLLM の `-Task abort -ProbeOperations` は生成中の中断を確認します。旧 `/abort_requests` は `-Task abort-legacy -ProbeOperations` で tokens-only server を起動して確認します。

Omni の Haru は `-Task haru-native` で 0.35.0rc1 の未変更 server を検証します。音声 delta、cancel、done、closed を確認します。複数ターンの自然終了は検証できていません。

vLLM の `-Task realtime` は `setup-live-vllm-realtime.ps1` で取得する Qwen3-ASR を使用します。音声 fixture は `setup-live-speech-fixture.ps1` で生成できます。`-Task generative-score|derender|cohere|docs-head` も個別に指定できます。derender は実生成した token response を入力します。Cohere SDK は隔離環境に導入します。vLLM 0.35.0 の実応答が derender 入力に `choices`、Omni の制御応答が `status` / `acks` envelope を使うため、Hermit の対応と回帰 test を追加しました。

`-Task checkpoint -ProbeOperations` は sleep mode で checkpoint の準備・状態・復元と elastic 状態を確認します。elastic scale は同一 DP サイズへの操作です。実際の複数 engine 間の拡縮は未検証です。fault tolerance は外部 load balancer と複数 DP engine を要し、単一 GPU の現環境では起動条件を満たせませんでした。

KoboldCpp の `-KoboldUtilities -ProbeOperations` は UI/utility、legacy request、WebSocket handshake を確認します。`expected_error` は仕様上の HTTP エラーを別途照合した結果で、成功応答とは区別します。

追加検証では llama.cpp の reranker モデルと tool 対応起動、Stable Diffusion の Gradio UI、vLLM の decision モデルも使用します。llama.cpp は `-RerankModel`、`-LlamaTools`、`-LlamaSession`、Stable Diffusion は `-StableDiffusionUi`、vLLM は `-Task decisions` を指定します。取得にはそれぞれ `setup-live-llama-reranker.ps1` と `setup-live-vllm-decisions.ps1` を使用します。vLLM decision は Qwen3 と raw logprobs を使用します。

Ollama 0.40.24 は `setup-live-ollama-current.ps1` で取得し、`-Backend ollama -CurrentOllama -ProbeOperations` で検証します。System One は `setup-live-ollama-decision.ps1` と `-OllamaDecision` で Tev1 0.8B を使用します。モデル管理は隔離 store 内で実施します。compaction は `setup-live-ollama-compact.ps1` と `-OllamaCompact` で Qwen3 4B を使用します。balance・usage はクラウド無効時に 403、pprof は 404 のため成功証拠に含めません。サインインや外部アカウント変更は自動実行しません。

`-CurrentOllama -OllamaPull -ProbeOperations` は公開 SmolLM2 を隔離 store に取得して pull の応答を検証します。取得したモデルは再利用のため保持します。

Stable Diffusion の `-StableDiffusionControls` は `setup-live-sd15.ps1` で取得した SD 1.5 を使い、checkpoint 制御と隔離 directory 内の embedding・hypernetwork 作成を確認します。`-StableDiffusionStop` は隔離 server の stop を確認します。SDXL では textual inversion 作成が失敗したため、対応するモデルを使用します。

`setup-live-sd-interrogate.ps1` は CLIP、BLIP、分類辞書を取得し SHA-256 を確認します。`-StableDiffusionInterrogate -ProbeOperations` は実画像の説明を検証します。`-StableDiffusionKill -ProbeOperations` は接続切断後に起動した server の終了を確認します。辞書は隔離した作業 directory に複製します。

ComfyUI の `-Backend comfyui -ComfyAssets -ProbeOperations` は隔離したモデル・入出力 directory で Assets と hashing を有効にします。起動時の走査完了後に、アップロード、ハッシュ参照、タグ操作、走査、prune、ZIP エクスポートを確認します。取得した PNG と ZIP 内の画像は入力 fixture とバイト単位で照合します。

LM Studio の判断 API は通常の chat モデルでは HTTP 400 になります。`setup-live-lm-studio-decision.ps1` は [TurinTech D3 Mini Artemis](https://lmstudio.ai/turintech/d3-mini-artemis) を固定 revision と SHA-256 で取得し、WSL 内にリンクします。`test-live-wsl-lm-studio.ps1 -ProbeOperations -TimeoutSeconds 600` は判断モデルもロードします。

`-ProbeOperations -DownloadProbe -TimeoutSeconds 600` は専用 WSL の llmster で SmolLM2 135M の取得を開始し、返された job ID の進捗を取得します。モデルは専用 WSL 内に残ります。既取得時に job ID が返らない場合は新規 job の検証ができません。

TextGen の埋め込み・moderation・音声文字起こしには追加 Python 依存と BGE・Whisper モデルを使います。`setup-live-vllm-pooling.ps1` で BGE を取得し、`setup-live-speech-fixture.ps1` で音声 fixture を作成します。`setup-live-textgen-extra.ps1` は依存と Whisper tiny を project-local に導入します。検証 launcher は追加依存を優先し、モデルを offline で読み込みます。TextGen 4.9 の音声 handler と pydub・Starlette の型/API 差は検証 launcher で補正しています。この補正を使わない配布環境での文字起こし成功は未確認です。追加依存は主要 package のみ版を固定しています。

Haru-4B の duplex は `setup-live-haru.ps1` の後に `test-live-wsl-omni.ps1 -Task haru -ProbeOperations` で検証します。音声 fixture は `setup-live-speech-fixture.ps1` で準備します。Omni 0.34.0 の MRv2 は Haru の legacy sampling hook を呼ばないため、専用 WSL 仮想環境に限り `patch-live-haru-omni.py` で補正します。音声 delta の受信、response.cancel、response.done、session.closed を確認します。未補正 0.35.0rc1 は `-Task haru-native` で音声 delta と終了イベントを確認しました。自然な応答終了は未確認です。

`-Backend ollama -OllamaAccountLocal -ProbeOperations` は隔離した未認証 server で account show のサインイン案内と signout・disconnect の HTTP 401 を確認します。後二者は認証済み操作の成功には数えません。

`-Backend ollama -OllamaWebOffline -ProbeOperations` は cloud 無効時の web search・fetch の HTTP 403 と CLI の失敗終了を確認します。認証済みの検索・取得は別途検証が必要です。

`setup-live-oci-registry.ps1` と `test-live-ollama-push.ps1` は隔離 WSL の Distribution 3.1.5 と Ollama を使用し、公開テストモデルをローカル TLS registry に push します。専用証明書で manifest と全 blob の存在・サイズを照合します。外部 registry への認証済み push は未確認です。

## 準備

構築済み環境は `.tools/live-backends/` に永続化します。Git の管理対象外です。backend runtime、Python 本体、仮想環境、モデルへのリンク、Ollama store をここに保持します。同じ workspace では再インストールせず検証を再実行できます。仮想環境は絶対 path を持つため、workspace を移動した場合は再構築してください。Windows、PowerShell 7、Hermit の build が必要です。

### 共有モデル

`MODELS_DIRECTORY` を共有領域に設定します。配布元の固定リビジョン、取得 URL、SHA-256、検証根拠は [live-model-manifest.json](../scripts/live-model-manifest.json) に記録します。共有ファイルの配置は `sha256/<先頭2桁>/<SHA-256>` です。セットアップは共有ファイルの内容を照合し、存在しなければ検証済みの既存ファイルを取り込むか、配布元から取得します。検証時も使用するモデルのハッシュを確認します。

既存の project-local ファイルを登録するには次を実行します。配布ハッシュに一致しないファイルは変更せず、相対 path を表示してスキップします。取り込みはネットワークに接続しません。共有領域と workspace が同じボリュームの場合はハードリンクを使用します。別ボリュームでは共有領域への取り込みにコピーが必要です。実行用リンクにはシンボリックリンク権限が必要になる場合があります。リンク先のモデルは読み取り専用として扱ってください。

```powershell
.\scripts\prepare-live-models.ps1 -ImportExisting
.\scripts\prepare-live-models.ps1 -Group 'vllm-realtime'
.\scripts\prepare-live-models.ps1 -VerifyGroup 'vllm-realtime'
```

既存ファイルが配布ハッシュと異なる場合、通常のセットアップは停止します。配布版への切り替えを選ぶ場合は `-Group <group> -ReplaceMismatched` を指定します。元の project-local ファイルは `.unverified-<ID>` に退避します。共有 blob 自体が不一致の場合は自動修復しません。Ollama の可変 manifest は独立したファイルとして扱い、隔離 store の blob はリンクします。

一覧の更新には `update-live-model-manifest.py` を明示的に実行し、配布元の固定リビジョンと差分を確認します。Ollama の tag が変わった場合は更新を停止します。既存の固定値を変更する際は新しい manifest とモデルハッシュを確認してください。Git/LFS メタデータから得た値、配布 URL に含まれる値、既存の固定値は `evidence` で区別します。配布元のハッシュは `source_hash` に記録します。Git 管理ファイルの SHA-256 は Git blob の SHA-1 を照合した内容から計算します。

```powershell
.\build.ps1 build -Compact
.\scripts\setup-live-ollama.ps1
.\scripts\setup-live-models.ps1
.\scripts\setup-live-llama.ps1
.\scripts\setup-live-kobold.ps1
.\scripts\setup-live-comfyui.ps1
.\scripts\setup-live-stable-diffusion.ps1
.\scripts\setup-live-textgen.ps1
.\scripts\setup-live-style-bert.ps1
.\scripts\test-live-backends.ps1
```

再利用時は `.\scripts\test-live-backends.ps1` のみ実行します。Python backend の初回構築には Git と uv が必要です。環境とモデルは自動削除しません。再構築用 script は取得元と版を確認してから実行してください。

セットアップは公式配布から取得します。llama.cpp と KoboldCpp は版と SHA-256、ComfyUI と Stable Diffusion WebUI は commit と CPU PyTorch 版を固定します。Python 依存は完全な lock ではありません。Ollama は初回に PATH の CLI と runtime を複製します。取得物と仮想環境は `.tools/live-backends/` に保存されます。検証用モデルの共有実体は `MODELS_DIRECTORY` に配置します。ComfyUI は CPU、custom node 無効、offline で起動します。

`-Backend ollama,llama-cpp` のように対象を選択できます。`-LlamaModel` と `-EmbeddingModel` はモデル保存先からの相対 path、`-OllamaModel` はローカル manifest の `model:tag` です。`-TimeoutSeconds` は起動・各操作の上限です。検証 server は空き port の loopback に bind し、終了時に起動した process tree を終了します。失敗時は対象と段階を表示し、終了コード 1 を返します。

## 検証範囲

| backend | 操作 | 条件 |
| --- | --- | --- |
| Ollama | health、models、chat、stream、native generate、embeddings | 既存 manifest と専用 embedding GGUF |
| llama.cpp | health、models、chat、stream、generate、tokenize、embeddings | b13603、CPU、会話 GGUF と専用 embedding GGUF の別起動 |
| KoboldCpp | health、models、chat、stream、generate、tokenize | v1.127、CPU、会話 GGUF |
| ComfyUI | system-stats、models、workflow submission、history、画像取得 | 固定 commit、CPU、EmptyImage → SaveImage。拡散モデル推論は未検証 |
| Stable Diffusion WebUI | routes、画像生成・保存 | 固定 commit、CPU、既存 SDXL checkpoint、2 steps |
| TextGen | health、models、chat、stream、generate | 4.9 Windows CPU portable、GGUF、既定 Assistant character |
| Style-Bert-VITS2 | models、voice、WAV 保存 | 固定 commit、CPU、公開日本語 JVNV F1 と DeBERTa |
| LM Studio | native/OpenAI models、chat、stream、generate | llmster 0.1.6-1 Linux、WSL2、Gemma GGUF、CPU |
| vLLM | health、models、chat、stream、generate | 0.35.0、WSL2 Ubuntu 24.04、Qwen2.5 0.5B Instruct、CUDA GPU |

2026-12-22 に Windows の Hermit から上表の経路が成功しました。LM Studio と vLLM の server は WSL2 で起動しました。生成品質、性能、認証、他の model/版は網羅していません。操作別の実測範囲は上記一覧を参照してください。KoboldCpp の `ids` 応答差を検出し、既存 `tokens` 形式とともに回帰 test を追加しました。

Hermit 自体の非 Windows 全体検証は既定保留を維持します。実測した経路の成功で REQ-005 全体の完了とは判定しません。

TextGen と日本語音声モデルは固定 revision と SHA-256 を検証しました。音声モデルと BERT は [JVNV](https://huggingface.co/litagin/style_bert_vits2_jvnv) と [日本語 DeBERTa](https://huggingface.co/ku-nlp/deberta-v2-large-japanese-char-wwm) を使用します。音声品質や話者の比較は対象外です。上流 worker の起動時に隔離用 working directory によって module path が変わるため、検証 launcher で正規 module 名を指定します。

WSL2 Ubuntu 24.04 を `Hermit-vLLM` として project-local の `.tools/live-backends/wsl-vllm/distro/` に登録しました。GPU は `nvidia-smi` で確認済みです。登録には Windows の WSL 登録情報が残ります。`wsl --unregister` は仮想ディスクを削除するため自動実行しません。公式 [vLLM GPU guide](https://docs.vllm.ai/en/latest/getting_started/installation/gpu/) と [Ubuntu rootfs](https://cloud-images.ubuntu.com/wsl/releases/24.04/current/) を参照します。Hermit の Windows から WSL の loopback に接続して検証します。

## WSL backend の再利用

```powershell
.\scripts\setup-live-wsl-vllm.ps1 -Install
.\scripts\setup-live-wsl-lm-studio.ps1
.\scripts\test-live-wsl-lm-studio.ps1
.\scripts\test-live-wsl-vllm.ps1
```

セットアップは初回のみ実行します。WSL 登録済みの場合、vLLM セットアップは既存環境を保持して停止します。llmster は [公式 Linux 配布](https://lmstudio.ai/docs/developer/core/headless_llmster) の SHA-512 を確認し、専用 WSL 内に配置します。Ubuntu の `libgomp1` と `libatomic1` を使用します。検証は既存の llmster server・ロード済みモデルがあれば停止し、起動した server とモデルだけを終了します。WSL 自体は停止しません。

TextGen 4.9 の Windows CPU portable と llmster 0.1.6-1 の Linux 配布は `download-ranged.py` による分割取得と digest 照合を使用します。各 setup は取得済みの検証済み archive を再利用します。Style-Bert-VITS2 は `setup-live-style-bert.ps1` で固定 revision の JVNV と BERT を配置し、実モデルで音声生成を確認しました。

llmster 0.1.6-1 の native `/api/v1/models` はロード設定に `flash_attention: "auto"` を返しました。Hermit は一覧応答で boolean と `"auto"` を受理します。API の load request に同値を送信する仕様はありません。

SAM3 の `-Task segment-variants -ProbeOperations` は画像の text と box prompt を検証します。WSL では `scripts/setup-live-torchvision-cu130.sh` で CUDA 版 TorchVision 0.29.0 を隔離配置し、CUDA ROI 演算を確認します。CPU 版では box prompt の ROI 演算が失敗します。検証には未変更の Omni server と未学習モデルを使用します。

KoboldCpp 1.127.1 の固定上流ソースには `/sdapi/v1/extra-batch-images` route がなく、同版での実成功経路はありません。Hermit の batch client は、互換性検証として Stable Diffusion WebUI 1937682a の実 route に2画像を送り、2つの PNG を保存できました。これは KoboldCpp の対応を示さず、条件付き evidence に分類します。再現は `test-live-backends.ps1 -Backend stable-diffusion-webui -StableDiffusionKoboldBatchClient -ProbeOperations` です。

KoboldCpp の native generation は `-KoboldAuthenticatedGeneration` でランダムな一時 password を設定した実 server に接続し、同じ `--api-key` の Bearer 認証で成功することと、credential を省いた同 route が HTTP 401 になることを確認します。

SAM3 の `-Task segment-video-single -ProbeOperations` は1フレーム MP4 で未変更 server の video endpoint を検証します。1フレームで単一 prompt と複数 prompt の両方を送り、各応答の object と mask video を確認します。複数フレームの tracker overlay 検証は別の `-Task segment-tracker` です。両方とも未学習モデルを使います。

動画生成の SDK lifecycle は `test-live-wsl-omni.ps1 -Task video -ProbeOperations -Dll` で確認します。学習済み Wan では `-Task video-trained` を指定します。job 完了まで待機し、取得・削除と削除後の 404、同期 MP4 を検証します。

画像・動画 segmentation、動画深度、body 推定の SDK 検証には `test-live-wsl-omni.ps1 -Task <segment-variants|segment-video-single|depth-da3|bodies> -ProbeOperations -Dll` を使います。深度と body は学習済みモデル、segmentation は未学習 SAM3 を使用します。body は vertices の有無も検証します。

llama.cpp の SDK slot 操作は `-Backend llama-cpp -ProbeOperations -DllSlots` で検証します。隔離 server の slot 0 を保存・復元・消去します。専用 rerank は `-DllRerank` と `-RerankModel` を併用します。vLLM の batch chat・derender・rerank は WSL launcher の対応 switch を使用します。

vLLM の SDK 管理応答は -ProbeOperations -DllServerActions -DevMode で確認します。管理 endpoint の一部は開発モードを必要とします。

ComfyUI の SDK asset 読み取りは -Backend comfyui -ProbeOperations -DllComfyAssets で確認します。隔離したモデル directory と asset 機能を使用します。

一時 asset の SDK 作成・取得・タグ変更・改名・削除と一覧からの消去は -Backend comfyui -ProbeOperations -DllComfyLifecycle で確認します。既存 asset は変更しません。

-DllComfyExport は隔離 asset の export、完了 polling、URL、ZIP 取得と asset 削除を SDK 経由で検証します。

LM Studio の SDK model load・embedding・unload は WSL launcher の -ProbeOperations -DllLifecycle で確認します。専用の embedding model を使用し、終了時に unload します。

llama.cpp の SDK stream session は -Backend llama-cpp -ProbeOperations -DllLlamaSession で再生・取消を検証します。

llama.cpp の SDK router load・unload は `-Backend llama-cpp -ProbeOperations -DllLlamaRouter` で確認できます。load は非同期のため、loaded 状態への遷移を待ちます。

KoboldCpp の SDK 管理状態と共有ストーリー・保存操作は `-Backend koboldcpp -ProbeOperations -DllKoboldAdmin` または `-DllKoboldStory` で検証できます。専用の一時 server と保存領域を使用します。

Stable Diffusion WebUI の SDK カタログ16操作は `-Backend stable-diffusion-webui -ProbeOperations -DllStableDiffusionCatalog` で確認できます。

ComfyUI の SDK カタログは `-Backend comfyui -ProbeOperations -DllComfyCatalog` で検証します。

`-Backend comfyui -ProbeOperations -DllComfyGeneration` は隔離した CPU workflow を実行し、SDK が取得した PNG の寸法を確認します。

TextGen の DLL 埋め込みは `-Backend text-generation-webui -ProbeOperations -DllTextGenEmbeddings` で確認できます。隔離環境のローカル埋め込みモデルで float と base64 の入力件数・索引・次元を検査します。

TextGen の SDK model unload・load は `-Backend text-generation-webui -ProbeOperations -DllTextGenLifecycle` で確認できます。

vLLM の SDK 実測は `test-live-wsl-vllm.ps1` に `-ProbeOperations` と次の組み合わせを指定します。各実行は専用モデルの server を起動して終了します。

| Task | SDK 検証 |
| --- | --- |
| `embedding` | `-DllPooling` で pooling、embeddings、Cohere embed |
| `decisions` | `-DllDecisions` で decision、`-DllSystemOne` で System One の3質問型 |
| `rerank` | `-DllScore` で score |
| `generative-score` | `-DllGenerativeScore` で generative score |
| `cohere` | `-DllCohere` で chat、render |
| `whisper` | `-DllWhisper` で文字起こし・翻訳の通常応答、stream、取消 |
| `realtime` | `-DllRealtime` で PCM 文字起こしと callback 取消 |

llama.cpp の realtime は `-Backend llama-cpp -ProbeOperations -DllLlamaRealtime` で確認します。LFM3 Audio を使用します。native embedding の `/embedding` と `/embeddings` は `-DllLlamaEmbeddingRoutes` で確認します。

llama.cpp の隔離 router のモデル取得・削除は `-DllLlamaDownload`、TextGen の停止は `-DllTextGenStop` を指定します。LM Studio は `-DllOpenAiChat` と `-DllDownload` を指定できます。`-DllDownloadJob` は未取得モデルの job ID と status を検証します。取得後の再実行では `already_downloaded` が返るため、未取得の量子化版を `live-operation-cases.json` の該当 probe に指定してから実行します。既存モデルは削除しません。

llama.cpp の `-DllLlamaGeneric` は props と tool の汎用転送、`-DllLlamaRouterEvents` は SDK callback を通した load・unload の SSE を確認します。TextGen の `-DllTextGenTokenCount` は token count の汎用転送を確認します。
Ollama の SDK 生成・stream・compaction は `-Backend ollama -ProbeOperations -DllOllamaGeneration` と `-DllOllamaCompact` でそれぞれ確認します。KoboldCpp の画像カタログと生成・編集・拡大は `-Backend koboldcpp -ProbeOperations -DllKoboldImageCatalog` と `-DllKoboldImageGeneration` で確認します。画像生成には隔離した checkpoint が必要です。


### 追加の DLL 実測

`test-live-wsl-omni.ps1 -Task audio-opus-overlay -ProbeOperations -Dll` は 48 kHz 補正済み server の Opus を DLL 経由で検証します。Ogg と OpusHead を確認します。

`test-live-wsl-omni.ps1 -Task segment-tracker -ProbeOperations -Dll` は補正済み SAM3 tracker の画像 RLE と複数フレーム動画を DLL・SDK で検証します。未学習モデルを使用します。

`test-live-wsl-omni.ps1 -Task audio -ProbeOperations -Dll` は未学習 Stable Audio の WAV、MP3、FLAC、PCM を DLL 経由で検証します。各形式のヘッダーまたは PCM のバイト長を確認します。

各コマンドは隔離環境を起動して終了時に停止します。複数の切替を同時に指定せず、対象ごとに実行してください。

| Backend | コマンドまたは追加切替 | 確認範囲 |
| --- | --- | --- |
| Style-Bert-VITS2 | `test-live-backends.ps1 -Backend style-bert-vits2 -ProbeOperations -StyleDllEditorSynthesis` | editor の単一・複数行 WAV |

| Style-Bert-VITS2 | 同上の `-StyleDllRuntime`、`-StyleDllTransport` | モデル更新・WAV 取得、隔離拡張の HTTP・stream・WebSocket |
| Stable Diffusion | `test-live-backends.ps1 -Backend stable-diffusion-webui -ProbeOperations` に `-DllStableDiffusionGradio`、`-DllStableDiffusionGradioFiles`、`-DllStableDiffusionAssets`、`-DllStableDiffusionExtension` のいずれか | 認証付き UI、ファイル転送、静的配信、拡張経路 |
| KoboldCpp | `test-live-backends.ps1 -Backend koboldcpp -ProbeOperations` に `-DllKoboldView` または `-DllKoboldEdges` | 画像・音声互換経路、非対応 slots、handshake |
| ComfyUI | `test-live-backends.ps1 -Backend comfyui -ProbeOperations` に `-DllComfyAgent` または `-DllComfyDeploy` | Agent identity・一覧、deploy summary |
| ComfyUI | project-local ComfyUI Python で `scripts/test-live-comfy-deploy-bundle.py --dll` | 隔離 builder を使用した bundle |
| vLLM | `test-live-wsl-vllm.ps1 -Task weight-control -DevMode -ProbeOperations -DllWeightControl` | sparse disk の重み転送と版更新 |
| Ollama | `test-live-backends.ps1 -Backend ollama -ProbeOperations -DllOllamaCodex` | HEAD と Codex 状態 |
| Ollama | `test-live-wsl-ollama-pprof-source.ps1 -DllPprof` | Linux source build の pprof |

Editor 合成の DLL プローブは WAV を読み取り、宣言された PCM フレームが揃い、非無音のサンプルがあることを確認します。複数行では2行を送信し、指定した行間の無音の前後に音声があることも確認します。音声の内容や品質は判定しません。

プローブの判定を強化した場合は、該当する定義の `check_version` を更新して再測定します。この値は定義指紋に含まれ、旧判定の証拠を新判定の成功として扱いません。
 
Ollama hosted の CLI は隔離 upstream fixture で確認済みです。DLL は実 hosted API の認証拒否を確認しました。認証済み成功には有効な API key と利用可能なアカウント、または既に信頼された HTTPS fixture が必要です。UDEC-033 により OS の trust store を変更する検証は実行しません。ComfyUI Agent の認証済み所有権移譲・購読には隔離アカウントと所有 workflow が必要です。

Ollama のローカル Web 検索・取得は、隔離 HTTP fixture で DLL の要求と応答を確認しました。再現には `scripts/test-live-ollama-hosted-fixture.py --dll --local-web` を project-local Python で実行します。hosted の DLL 検証は既存の信頼済み localhost 証明書と秘密鍵を指定して `test-live-ollama-hosted-fixture.ps1 -CertificatePem <certificate> -PrivateKeyPem <key> -Dll` を実行します。証明書ストアは変更しません。

Ollama のローカル cloud proxy の balance・usage は `test-live-wsl-ollama-proxy.ps1 -Dll` で、実 Ollama と隔離 upstream を通る balance・usage は DLL の汎用転送、Web 検索・取得は専用 DLL 操作で確認しました。

KoboldCpp の MCP は `test-live-backends.ps1 -Backend koboldcpp -ProbeOperations -DllKoboldMcpReal` で検証できます。隔離した MCP server を使用し、初期化、tool 一覧、echo 呼出しの応答を確認します。停止操作は `-DllKoboldShutdown` を単独で指定します。検証用に起動した server の停止まで待機します。

Ollama の未ログイン状態は `test-live-backends.ps1 -Backend ollama -ProbeOperations -DllOllamaAccountLocal` で確認します。アカウント変更は隔離 upstream を使う `test-live-wsl-ollama-proxy.ps1 -Account -Dll` で検証します。vLLM の fault router は `test-live-wsl-vllm-fault-router.ps1 -Dll` で確認できます。engine fixture を使用するため、複数 GPU の recovery は未検証です。

KoboldCpp の native API は `-DllKoboldNativeRoutes` で汎用転送を検証します。Responses alias は `-DllKoboldResponsesAlias`、batch upscale の非対応応答は `-DllKoboldBatchUnavailable` で確認します。いずれも `test-live-backends.ps1 -Backend koboldcpp -ProbeOperations` に指定します。

取得済みの証拠を再確認する場合は project-local Python で `scripts/audit-live-evidence.py .tools/live-backends/evidence` を実行します。旧失敗結果の置換は対応する成功結果が確認できる場合に限ります。`scripts/summarize-live-evidence.py` は証拠 directory、API 台帳、出力 JSON の順に引数を取ります。ID 単位の証拠と派生経路の網羅は別に評価します。

`--verify-tracked docs/LIVE_OPERATION_EVIDENCE.json` は専用 DLL 操作 ID と、操作ごとの証拠種別・状態・環境分類を再生成結果と照合します。fixture を使用した成功は実 server 単独の成功と区別します。

派生経路の記録は project-local Python で `scripts/report-live-probe-cases.py .tools/live-backends/evidence --details` を実行して集計します。定義の指紋が一致する成功、失敗、未検証、環境保留をプローブごとに数えます。同じ ID の異なる入力は別件です。成功には期待した拒否や fixture の確認も含むため、実 backend の成功分類は `report-live-operation-gaps.py --dll-gaps` と併せて確認します。未定義の派生経路はこの集計に含みません。全契約の網羅を保証する数値ではありません。

同じ指紋の失敗と成功が混在すると失敗として集計します。明示的に置換された旧プローブは厳格監査と同じ置換規則を適用し、置換先の成功はその定義で数えます。
