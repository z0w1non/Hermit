const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const source = fs.readFileSync(path.join(root, "docs/CPP_LIBRARY.md"), "utf8");
const implementation = ["library/hermit_library.cpp", "library/operation_dispatch.cpp"]
    .map(file => fs.readFileSync(path.join(root, file), "utf8")).join("\n");
const section = source.split("## 操作一覧")[1].split("## 入出力の指定")[0];
const backendGroups = ["text-generation-webui", "koboldcpp", "lm-studio", "vllm", "llama-cpp", "ollama"];
const declaredPairs = new Set();
const details = {
    models: "モデル一覧 JSON を返します。LM Studio は native /api/v1/models を使用します。",
    health: "backend の health endpoint の応答を返します。",
    metrics: "llama-cpp の metrics を取得します。server 側の metrics 有効化が必要です。",
    slots: "llama-cpp の slot 一覧を取得します。parameters.fail_on_no_slot を指定できます。",
    "tools-list": "llama-cpp の有効な tool 定義一覧を JSON で取得します。body は指定できません。",
    "tools-call": "llama-cpp の tool と params を body で指定して実行します。会話 ID は parameters.conversation_id で指定できます。",
    "storage-settings": "llama-cpp の設定を get で取得し、set で body の設定オブジェクトに置換します。",
    "task-output": "llama-cpp の background task 出力を body の conv_id、id、任意の from で取得します。",
    "task-stop": "llama-cpp の background task を body の conv_id、id で停止します。",
    "task-create": "llama-cpp の実行中 task を body の conv_id、from_exec_id で背景へ移動します。",
    "task-events": "llama-cpp の body.conversation_ids に属する task イベントを callback に SSE bytes で渡します。",
    properties: "backend の server properties JSON を取得します。",
    version: "/api/version の version JSON を取得します。",
    usage: "parameters.usage_range、usage_scope、usage_group_by を使用して usage を取得します。既定は HTTPS と api_key が必要です。parameters.http_path=/api/usage はローカル server のアカウントを使用し api_key を指定しません。",
    balance: "Ollama account の balance JSON を取得します。既定は HTTPS と api_key が必要です。parameters.http_path=/api/balance はローカル server のアカウントを使用し api_key を指定しません。",
    "cloud-status": "Ollama cloud 接続状態 JSON を取得します。",
    account: "Ollama account の情報 JSON を取得します。",
    signout: "Ollama account の signout を実行します。",
    disconnect: "Ollama account の disconnect を実行します。",
    recommendations: "Ollama のモデル推奨一覧 JSON を取得します。",
    "running-models": "稼働中のモデル一覧 JSON を取得します。",
    "model-info": "text-generation-webui のモデル情報 JSON を取得します。",
    billing: "text-generation-webui の billing usage JSON を取得します。",
    info: "KoboldCpp server 情報 JSON を取得します。",
    "admin-options": "KoboldCpp の管理 option 一覧を取得します。",
    voices: "backend の利用可能な voice 一覧 JSON を取得します。",
    stop: "text-generation-webui の生成を停止します。",
    "image-progress": "KoboldCpp の画像生成進捗 JSON を取得します。",
    "image-result": "KoboldCpp の画像生成結果を取得します。",
    "image-options": "KoboldCpp の画像生成設定 JSON を取得します。",
    "image-models": "KoboldCpp の画像モデル一覧 JSON を取得します。",
    "image-loras": "KoboldCpp の画像 LoRA 一覧 JSON を取得します。",
    "image-samplers": "KoboldCpp の画像 sampler 一覧 JSON を取得します。",
    "image-schedulers": "KoboldCpp の画像 scheduler 一覧 JSON を取得します。",
    "image-upscalers": "KoboldCpp の画像 upscaler 一覧 JSON を取得します。",
    "image-latent-upscale-modes": "KoboldCpp の latent upscale mode 一覧 JSON を取得します。",
    generate: "model、prompt または body。stream:true には callback を指定。KoboldCpp は parameters.http_path=/api/generate または /v1/completions で API を選択できます。",
    chat: "body に backend の messages を指定。stream:true には callback を指定。KoboldCpp は parameters.http_path=/api/chat で Ollama 互換 API を選択できます。",
    embeddings: "prompt、inputs または body。結果は backend の JSON。",
    tokenize: "prompt または body。結果は token JSON。",
    detokenize: "tokens または tokens_json の整数配列。結果は JSON。",
    model: "action を指定。load/unload/delete は model、download は backend に応じ body が必要。",
    lora: "action と body を指定。llama-cpp の set は JSON 配列。vLLM の load/unload は上流の成功テキストを返します。SageMaker 操作の応答は上流の bytes を返します。",
    slot: "action=save/restore/erase、parameters.slot_id。save/restore は slot_file が必要。",
    request: "path、任意の method、body または data_base64。結果は応答 bytes。",
    stream: "path と callback が必要。callback が false を返すと取消。",
    websocket: "path、messages、receive_count。callback に受信フレームの JSON を通知。",
    "router-models": "parameters.reload=true で再読込。結果は JSON。",
    "router-model-events": "callback 必須。SSE bytes を通知。method は省略または `GET`。",
    transcribe: "data_base64 と任意の filename。llama-cpp は multipart 全体と content_type を指定。",
    "comfy-generate": "body に workflow。結果は name、data_base64 の配列。",
    "sd-generate": "prompt と任意の body、parameters.negative_prompt。画像入力は parameters.image、parameters.mask に media のキーを指定。mask には image が必要。画像 bytes を返す。",
    synthesize: "prompt と parameters の音声設定。音声 bytes を返す。",
    "audio-get": "parameters.audio_path に server 側 path。音声 bytes を返す。",
    speech: "body に音声生成設定。音声 bytes を返す。",
    tts: "backend の音声設定を body に指定。llama.cpp は native /tts の WAV・PCM または content_type と data_base64 による multipart を使用。KoboldCpp の /voice/vits は body に text のみを指定し WAV を返す。",
    comfy: "action と parameters を指定。出力は action に依存。",
    "stable-diffusion-api": "action と必要な body を指定。応答形式は action に依存。",
    gradio: "action=gradio/gradio-call、body に入力配列、parameters に Gradio 設定。callback 必須。"
};
Object.assign(details, {
    "get-model": "model に ID を指定。OpenAI 互換 model JSON。",
    "show-model": "model に名前を指定。モデル詳細 JSON。",
    "blob-check": "parameters.digest に digest。存在確認を行う。",
    "web-search": "parameters.query と任意の max_results。検索 JSON。",
    rerank: "body に query と documents、model。結果は順位と score の JSON。",
    completion: "body に prompt と生成設定。stream:true なら callback で SSE を受信。",
    infill: "body に input_prefix、input_suffix と生成設定。stream:true は callback。",
    "ollama-response": "body に Responses 入力。stream:true は callback。",
    compact: "body に Responses の圧縮入力。圧縮結果 JSON。",
    "response-get": "body に response_id。stream:true と callback で SSE を取得。starting_after は任意の非負 sequence number。",
    "response-cancel": "body に response_id。バックグラウンド応答を取消し、Responses JSON を返す。",
    messages: "body に model、messages、max_tokens。stream:true は callback。",
    "token-generation": "body に token_ids と sampling_params を指定。stream:true では callback が必要。output_mode は tokens、text、derender。",
    "cohere-chat": "body に model と messages。Cohere chat JSON。",
    "cohere-chat-stream": "body に Cohere chat 入力。callback 必須。",
    "kc-generation": "body に文字列 prompt。KoboldCpp 生成 JSON。",
    "kc-generation-stream": "body に文字列 prompt。callback 必須。",
    "json-to-grammar": "body に JSON schema。KoboldCpp の grammar 応答。",
    phonemes: "prompt にテキストを指定。音素 JSON。",
    "systemone": "body に backend の systemone 入力。JSON 応答。",
    "tg-image": "body に画像生成 JSON。生成結果 JSON。",
    "music-prepare": "body に music 準備設定。backend の JSON 応答。",
    "server-feature": "action に KoboldCpp の機能名。body は操作固有。",
    "admin-state": "action に管理操作名。body は操作固有。状態変更を伴う。",
    "reload-config": "parameters.config_filename を指定。server 設定を再読込。",
    "loras": "backend の LoRA 一覧 JSON。llama-cpp では model による router 選択が可能。",
    "video-list": "vLLM の動画 job 一覧 JSON。",
    "sb-models": "Style-Bert-VITS2 のモデル情報 JSON。",
    "sb-refresh": "Style-Bert-VITS2 のモデルを再読込し JSON を返す。",
    "sb-status": "Style-Bert-VITS2 の状態 JSON。",
    "websocket": "path と messages、receive_count。callback で text/binary_base64 の JSON を受信。",
    responses: "body に input と model。stream:true には callback。Responses JSON または stream。",
    score: "body に model と text_1/text_2 または queries/documents。score JSON。",
    "generative-score": "body に model、query、items。score JSON。",
    render: "body に model と入力。rendered prompt JSON。",
    derender: "body に model と token ID。derender JSON。",
    decision: "body に backend の decision 入力。JSON 応答。",
    systemone: "body に backend の systemone 入力。JSON 応答。",
    logits: "body に text-generation-webui の logits 入力。JSON 応答。",
    moderations: "body に model と input。moderation JSON。",
    "chat-prompt": "body に chat messages。整形された prompt の JSON。",
    mcp: "body に JSON-RPC request。MCP JSON 応答。",
    "websocket-handshake": "path を指定。WebSocket handshake を検証する。",
    "count-message-tokens": "body は Anthropic Messages の入力 object。token count JSON を返す。",
    "count-response-tokens": "body は Responses の入力 object。input_tokens 応答。",
    "count-chat-tokens": "body は chat completion の入力 object。input_tokens 応答。",
    "apply-template": "body に messages 配列。prompt JSON を返す。",
    "vertex-predict": "body に instances 配列。predictions JSON を返す。",
    rerank: "body に query と documents、model。結果は順位と score の JSON。",
    pooling: "body に model と input。pooling 結果の JSON。",
    classify: "body に model と input。分類結果の JSON。",
    "batch-chat": "body に model と messages の会話配列。stream、tools、beam search は不可。n は 1。",
    "cohere-embed": "body に model と texts。Cohere embedding JSON。",
    "server-action": "action に server 操作名、parameters に pause_mode 等、body に操作固有 JSON。ping は既定 GET。操作名は末尾の一覧を参照。",
    "stream-control": "body に id と action=reasoning_end。JSON 応答。",
    "stream-lookup": "body に conversation_ids の非空文字列配列。stream 情報の JSON。",
    "stream-cancel": "parameters.conversation_id を指定。成功時は空の data。",
    "stream-resume": "parameters.conversation_id、offset と callback。SSE bytes。",
    "blob-check": "parameters.digest に digest。存在確認を行う。",
    "create-blob": "data_base64 に非空の bytes。digest を指定して upload。",
    "web-search": "parameters.query と任意の max_results。検索 JSON。",
    "web-fetch": "parameters.url に取得 URL。取得結果 JSON。",
    "voice-upload": "media に音声、parameters.audio、voice、consent を指定。JSON 応答。",
    "voice-delete": "parameters.voice に削除対象名。server の voice を削除する。",
    "video-get": "parameters.video_id に job ID。job JSON。",
    "video-delete": "parameters.video_id に job ID。server の job を削除する。",
    "video-download": "parameters.video_id と variant。動画 bytes。",
    "video-depth": "media と parameters.frames または video。metadata、video_base64、depth_base64 の JSON。",
    "video-bodies": "media と parameters.frames、intrinsics。metadata、vertices_base64 の JSON。",
    "image-edit": "media に画像、parameters.image と任意の mask、body に生成設定。画像結果。",
    "image-segment": "media と parameters.image、body に segment 設定。JSON 応答。",
    translate: "media に音声、parameters.audio と body にモデル設定。転写 JSON または callback。",
    "transcribe-realtime": "media に音声、parameters.audio と sample_rate、callback。WebSocket でイベントを通知。",
    "speech-stream": "body に音声生成設定。結果は音声 base64 の配列。",
    duplex: "messages に client event、parameters に response_count 等、callback 必須。",
    "openpi-session": "messages と callback を指定。WebSocket event を通知。",
    "video-stream": "media と parameters.events_file、callback を指定。イベントを通知。",
    "video-stream-output": "media と parameters.controls_file、callback。動画 chunk を通知。",
    "stream-cancel": "parameters.conversation_id が必要。204 を受けると空の結果。",
    "count-chat-tokens": "body に messages。input_tokens JSON。",
    "audio-generate": "body と必要に応じ media を指定。音声 bytes。",
    "music": "body と media の音声入力。音声 bytes。",
    "music-transcribe": "media と parameters.audio を指定。転写 JSON。",
    "image-interrogate": "media と parameters.image を指定。JSON 応答。",
    "image-upscale": "media と parameters.image を指定。画像 bytes。",
    "image-upscale-batch": "media と parameters.images を指定。画像配列。",
    "image": "body に生成設定。backend により画像 bytes または base64 配列。",
    "speech-batch": "body に batch 設定。JSON 応答。",
    "video": "body に生成設定、media と parameters.uploads に入力。job JSON。",
    "video-sync": "body と media に生成入力。動画 bytes。",
    "video-segment": "media と parameters.video に動画。segment JSON。",
    "websocket-handshake": "path を指定。WebSocket handshake を検証。"
});
function describe(name) {
    if (details[name]) return details[name];
    if (["models", "running-models", "version", "health", "metrics", "slots", "properties", "loras",
        "voices", "image-progress", "image-options", "image-models", "image-loras", "image-samplers",
        "image-schedulers", "image-upscalers", "image-latent-upscale-modes", "info", "admin-options",
        "account", "balance", "cloud-status", "usage", "recommendations", "model-info", "billing",
        "sb-models", "sb-status", "sb-refresh", "image-result", "video-list"].includes(name))
        return "取得系操作。backend の応答を返します。認証・server 起動条件によって失敗する場合があります。";
    if (["show-model", "get-model", "blob-check", "video-get", "video-download"].includes(name))
        return "対象を model または parameters の識別子で指定。応答は backend の JSON または bytes。";
    if (["signout", "disconnect", "stop", "stream-cancel", "voice-delete", "video-delete", "reload-config",
        "admin-state", "server-feature", "server-action"].includes(name))
        return "状態変更を伴う操作。action または対象識別子を指定し、backend の応答を返します。";
    if (["messages", "ollama-response", "completion", "infill", "token-generation", "cohere-chat",
        "cohere-chat-stream", "kc-generation", "kc-generation-stream", "batch-chat", "compact"].includes(name))
        return "body に backend の生成 JSON。stream 系は callback 必須。結果は JSON または通知 chunk。";
    if (["duplex", "openpi-session", "video-stream", "video-stream-output", "speech-stream", "transcribe-realtime"].includes(name))
        return "media または messages と parameters を指定。通知を受ける場合は callback を渡します。";
    if (["image", "image-edit", "image-segment", "image-interrogate", "image-upscale", "image-upscale-batch",
        "tg-image", "music", "music-prepare", "music-transcribe", "audio-generate", "voice-upload",
        "video", "video-sync", "video-segment", "video-depth", "video-bodies", "speech-batch"].includes(name))
        return "body に生成設定。必要な入力は media と parameters の名前で指定。結果形式は操作に依存します。";
    if (["translate", "phonemes", "web-search", "web-fetch", "create-blob", "json-to-grammar"].includes(name))
        return "音声・検索等の入力を data_base64、prompt、body または parameters で指定。結果は backend 応答。";
    if (["stream-cancel", "stream-resume"].includes(name))
        return "parameters.conversation_id と必要に応じ offset を指定。resume は callback 必須。";
    return "backend の JSON を body に指定。結果は JSON。未対応 field と入力制約は backend の契約に従います。";
}
const output = ["# DLL operation リファレンス", "",
    "[操作一覧](CPP_LIBRARY.md)から生成した対応表です。共通契約は末尾を参照してください。", "",
    "| operation | backend | 入力・結果 |", "| --- | --- | --- |"];
const listed = new Set();
for (const line of section.split(/\r?\n/)) {
    if (!line.startsWith("| ") || line.startsWith("| operation") || line.startsWith("| ---")) continue;
    const [, names, backends] = line.split("|").map(s => s.trim());
    for (const name of names.split(", ")) {
        if (listed.has(name)) throw new Error("Duplicate operation: " + name);
        listed.add(name);
        if (!implementation.includes('"' + name + '"'))
            throw new Error("Operation missing from implementation: " + name);
        if (!details[name] && !["models", "health", "metrics", "slots", "properties", "version", "usage",
            "balance", "cloud-status", "account", "recommendations", "running-models", "model-info", "billing",
            "info", "admin-options", "voices", "image-progress", "image-result", "image-options", "image-models",
            "image-loras", "image-samplers", "image-schedulers", "image-upscalers", "image-latent-upscale-modes",
            "stop", "signout", "disconnect"].includes(name))
            throw new Error("Missing operation contract: " + name);
        const detail = describe(name);
        const backendNames = backends.split("。")[0]
            .replace("6 種の text backend", "text-generation-webui、koboldcpp、lm-studio、vllm、llama-cpp、ollama")
            .replace("text backend", "text-generation-webui、koboldcpp、lm-studio、vllm、llama-cpp、ollama");
        const allBackends = [...backendGroups, "comfyui", "stable-diffusion-webui", "style-bert-vits2"];
        const selected = backendNames === "全 backend" ? allBackends
            : backendNames === "comfyui 以外" ? allBackends.filter(name => name !== "comfyui")
            : backendNames.split("、");
        for (const backend of selected) declaredPairs.add(name + "/" + backend);
        output.push("| `" + name + "` | " + backendNames + " | " + detail + " |");
    }
}
for (const match of implementation.matchAll(/Operation\{\s*"([a-z0-9-]+)",\s*"([a-z0-9-]+)"/g)) {
    if (!declaredPairs.has(match[1] + "/" + match[2]))
        throw new Error("Undocumented backend operation pair: " + match[1] + "/" + match[2]);
}
for (const match of implementation.matchAll(/(?:operation\s*==\s*|Operation\{\s*)"([a-z0-9-]+)"/g)) {
    if (!listed.has(match[1])) throw new Error("Undocumented operation: " + match[1]);
}
output.push("", "## 共通契約", "",
    "backend と operation は必須です。host は localhost、port は backend の既定値です。timeout は connect_timeout=10、request_timeout=300 秒です。正整数を指定します。", "",
    "body と body_json、headers と headers_json、inputs と inputs_json、tokens と tokens_json はそれぞれ併用できません。data_base64 は非空の base64 です。media のキーは英数字、点、ハイフン、アンダースコアからなる basename で、128文字以内です。未知の parameters は拒否します。", "",
    "成功は HERMIT_OK、入力不正は HERMIT_INVALID_REQUEST、通信・応答失敗は HERMIT_BACKEND_ERROR、内部失敗は HERMIT_INTERNAL_ERROR、callback 取消は HERMIT_CANCELLED です。http_status は取得できない場合 0 です。streaming の chunk は callback 中のみ有効です。", "",
    "操作固有の parameters と結果形式は [入力指定](CPP_LIBRARY.md#入出力の指定)、所有権は [API リファレンス](DLL_API_REFERENCE.md)を参照してください。", "");
output.push("## parameters の field", "",
    "省略時は以下の値を使用します。空欄に相当する値は空文字列または空配列です。操作が参照する field のみ指定してください。", "",
    "| field | 型・既定 | 用途 |", "| --- | --- | --- |",
    ...[
        ["image, mask, audio, video, upload", "string、空", "media のキー"],
        ["images", "string[]、空", "画像の media キー"],
        ["uploads", "string[]、空", "field=media-key"],
        ["frames, intrinsics", "string、空", "動画の media キー"],
        ["events_file, controls_file", "string、空", "JSON の media キー"],
        ["video_id, voice, consent, reference_text, description", "string、空", "vLLM job と voice"],
        ["variant", "string、video", "動画 download の種類"],
        ["slot_id", "integer、-1", "llama-cpp slot。0 以上を指定"],
        ["slot_file, conversation_id", "string、空", "server 側 slot filename と stream ID"],
        ["offset", "unsigned integer、0", "stream 再開位置"],
        ["fail_on_no_slot", "boolean、false", "slot 一覧の query"],
        ["http_path", "string、空", "対応操作の route 選択"],
        ["billing_start_date, billing_end_date", "string、空", "TextGen 課金照会の YYYY-MM-DD 暦日"],
        ["prefix", "string、legacy", "ComfyUI API prefix"],
        ["prompt_id, asset_id, asset_hash, task_id, export_name, node_class", "string、空", "ComfyUI 対象 ID"],
        ["model_folder, model_file, model_path_index, metadata_folder", "string、空", "ComfyUI model 選択"],
        ["user_id, setting_id, subgraph_id, userdata_path, userdata_destination, template_path, client_id", "string、空", "ComfyUI 管理"],
        ["prompt_target, upload_target", "string、/prompt と /upload/image", "ComfyUI 送信先"],
        ["target, audio_path", "string、/voice と空", "Style-Bert API と server audio path"],
        ["model_id, speaker_id", "integer、0", "Style-Bert model と speaker"],
        ["model_name, encoding, speaker_name, style, assist_text, reference_audio_path", "string、空", "Style-Bert 音声設定。model_name は model_id に優先"],
        ["language", "string、空", "Style-Bert 言語。空は server 設定を継承。JP / EN / ZH を指定可能"],
        ["assist_text_weight, style_weight, length", "number、1", "Style-Bert 音声設定"],
        ["sdp_ratio, noise, noisew, split_interval", "number、0.2 / 0.6 / 0.8 / 0.5", "Style-Bert 音声設定"],
        ["auto_split", "boolean、true", "Style-Bert 分割"],
        ["negative_prompt", "string、空", "SD 生成"],
        ["gradio_fn_index", "integer、-1", "Gradio function index"],
        ["gradio_api_name, gradio_session_hash, gradio_path_prefix", "string、空", "Gradio 接続設定"],
        ["gradio_files", "JSON、空", "Gradio file 指定"],
        ["gradio_output", "boolean、false", "Gradio file callback"],
        ["query, url, digest, account_key, usage_group_by, config_filename", "string、空", "backend 固有の検索・管理"],
        ["max_results", "integer、5", "Ollama web 検索"],
        ["web_target, usage_range, usage_scope", "string、hosted / 7d / self", "Ollama service"],
        ["sample_rate", "integer、24000", "realtime 音声"],
        ["pause_mode, checkpoint_mode, sleep_mode", "string、abort / wait / abort", "vLLM server action"],
        ["pause_clear_cache", "boolean、true", "vLLM pause"],
        ["server_info_format", "string、json", "vLLM info。text または json"],
        ["sleep_level", "integer、1", "vLLM sleep"],
        ["sleep_reset_connector, world_size_include_dp", "boolean、true", "vLLM server action"],
        ["reset_running_requests, reset_external_cache", "boolean、false", "vLLM cache"],
        ["wake_up_tags, abort_request_ids", "string[]、空", "vLLM server action"],
        ["response_count", "integer、1", "vLLM duplex"],
        ["resume_mode", "boolean、false", "vLLM duplex"],
        ["resume_session_id, resume_token", "string、空", "vLLM duplex"],
        ["last_received_server_event_seq", "unsigned integer、0", "vLLM duplex"],
        ["reload", "boolean、false", "llama-cpp router models"]
    ].map(row => "| " + row.join(" | ") + " |"), "",
    "## 管理 action", "",
    "llama-cpp model は load、unload、download、delete。load と unload は model を指定し body を省略します。download は body に model と任意の sidecars を指定し、トップレベルの model は省略します。delete は model と任意の body.sidecar を指定します。sidecar は mmproj、mtp、dflash、eagle3、dspark です。", "",
    "slot は save、restore、erase。save と restore は slot_file が必要です。stream-lookup は body.conversation_ids の配列を指定します。", "",
    "vllm server-action の action は version、load、metrics、kv-event-sources、tokenizer-info、info、resume、is-paused、weight-info、is-sleeping、wake-up、reset-mm-cache、reset-encoder-cache、checkpoint-status、checkpoint-restore、ping、invocations、run、scale-elastic-ep、is-scaling-elastic-ep、fault-tolerance-apply、fault-tolerance-status、weight-checker、start-profile、stop-profile、init-weight-transfer、start-weight-update、start-draft-weight-update、update-weights、finish-weight-update、set-weight-version、shutdown-weight-transfer、abort-requests、abort-token-requests、collective-rpc、pause、sleep、release-kv-cache、reset-prefix-cache、checkpoint-prepare、omni-sleep、omni-wake-up です。上流の起動条件に依存します。", "");
const parameterSection = implementation.split("const std::vector<std::string> parameter_names{")[1].split("};")[0];
for (const match of parameterSection.matchAll(/"([a-z_]+)"/g)) {
    if (!output.some(line => line.startsWith("| ") && line.includes(match[1])))
        throw new Error("Undocumented parameter: " + match[1]);
}
const content = output.join("\n");
const destination = path.join(root, "docs/DLL_OPERATION_REFERENCE.md");
if (process.argv.includes("--check")) {
    if (!fs.existsSync(destination) || fs.readFileSync(destination, "utf8").replace(/\r\n/g, "\n") !== content)
        throw new Error("DLL operation reference is stale");
} else fs.writeFileSync(destination, content);
