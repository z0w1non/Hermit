const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const read = file => fs.readFileSync(path.join(root, file), "utf8");
const spec = read("docs/SPECIFICATION.md");
const comfy = read("Hermit/cu_manage_api.cpp") + read("Hermit/cu_manage_asset_api.cpp");
const sd = read("Hermit/stable_diffusion_webui.cpp");
const rows = { comfy: new Map(), "stable-diffusion-api": new Map() };
const overrides = {
    comfy: {
        "deploy-summary": "GET /api/deploy/summary。custom_nodes と models の件数を取得。",
        "deploy-bundle": "POST /api/deploy/bundle。body に任意の workflow object と name を指定。認証は headers の Authorization Bearer または X-API-Key。cloud に bundle を作成。",
        "chat-files": "GET /chat/files。chat extension の状態名一覧を取得。body は指定しません。",
        "chat-create": "POST /chat/files。body.filename で状態を作成。",
        "chat-history": "GET /chat/history。body.filename を query に指定。",
        "chat-waiting": "GET /chat/waiting。body.client_id を query に指定。",
        "chat-input": "POST /chat/input。body に prompt_id、request_id、client_id、text を指定。",
        "chat-reset": "POST /chat/reset。body.filename の状態ファイルを削除。",
        "history-item": "parameters.prompt_id を指定。GET /history/{prompt_id} の JSON。",
        "history": "body の整数 max_items、offset を query に指定。GET /history の JSON。",
        "history-update": "body に clear の boolean または delete の ID 配列を指定。POST /history。",
        "queue-update": "body に clear または delete を含む非空 object を指定。POST /queue。",
        "models-experimental": "GET /experiment/models の JSON。",
        "models-experimental-folder": "parameters.model_folder を指定。GET /experiment/models/{folder} の JSON。",
        "model-preview": "parameters.model_folder、model_path_index（数字の文字列）、model_file（安全な相対 path）を指定。WebP bytes を返す。",
        "asset-hash-exists": "parameters.asset_hash に blake3: と64桁の16進数を指定。HEAD の結果を exists boolean に変換。",
        "upload-image": "parameters.upload で media の画像キーを指定。body は任意の multipart 設定。overwrite は未指定時 true。",
        "upload-mask": "parameters.upload で media の mask キーを指定。body.original_ref.filename が必須。",
        "userdata-list": "body.dir が必須。recurse、full_info、split を任意の query として指定。",
        "userdata-list-v2": "body.path、recurse、full_info、split を任意の query として指定。",
        "userdata-get": "parameters.userdata_path に安全な相対 path を指定。raw bytes を返す。",
        "userdata-put": "parameters.userdata_path と parameters.upload の media キーを指定。body に任意の full_info、overwrite。",
        "userdata-delete": "parameters.userdata_path を指定して削除。",
        "userdata-move": "parameters.userdata_path、userdata_destination を指定。body に任意の full_info、overwrite。",
        "view": "body.filename が必須。任意の type、subfolder、preview、channel は文字列。画像 bytes を返す。",
        "view-metadata": "parameters.metadata_folder と body.filename が必須。metadata JSON を返す。",
        "settings-get": "parameters.setting_id は任意。未指定なら全 settings JSON。",
        "settings-set": "parameters.setting_id は任意。body に設定 object、ID 指定時はその値を指定。",
        "asset-list": "body に include_tags、exclude_tags、tags_all、tags_any、tags_none の配列、name_contains、limit（1〜500）、offset、after、sort、order を指定。",
        "asset-export": "body に job_ids または asset_ids の配列が必要。naming_strategy、job_asset_name_filters、include_previews は任意。task JSON を返す。",
        "asset-upload": "parameters.upload の media キー、または body の既存 hash を指定。body に tags、name、user_metadata を指定可能。multipart を送る。"
    },
    "stable-diffusion-api": {
        "pending-tasks": "GET /internal/pending-tasks。body は指定しない。",
        "internal-progress": "POST /internal/progress。body に JSON object を指定。",
        "progress": "GET /sdapi/v1/progress。body.skip_current_image は任意の boolean。",
        "routes": "GET /openapi.json。body は指定しない。",
        "create-embedding": "POST /sdapi/v1/create/embedding。body に非空 object を指定。",
        "create-hypernetwork": "POST /sdapi/v1/create/hypernetwork。body に非空 object を指定。",
        "train-embedding": "POST /sdapi/v1/train/embedding。body に非空 object を指定。",
        "train-hypernetwork": "POST /sdapi/v1/train/hypernetwork。body に非空 object を指定。",
        "gradio-info": "GET Gradio /info。body.serialize は任意の boolean。parameters.gradio_path_prefix で prefix を指定。",
        "gradio-reset": "POST Gradio /reset。body に session_hash と非負整数 fn_index を指定。"
    }
};
for (const line of spec.split(/\r?\n/)) {
    if (!line.startsWith("| `")) continue;
    const [, label, description] = line.split("|").map(s => s.trim());
    const expanded = label.replace(/`(comfyui|stable-diffusion-api) ([a-z0-9-]+)`(?:(?:\s*\/\s*|,\s*)`[a-z0-9-]+`)*/g,
        (group, family) => group.replace(/`([a-z0-9-]+)`/g, (_, action) => "`" + family + " " + action + "`"));
    for (const match of expanded.matchAll(/`(comfyui|stable-diffusion-api) ([a-z0-9-]+)`/g)) {
        const [, family, action] = match;
        if (["request", "stream", "websocket", "events", "gradio", "gradio-call"].includes(action)) continue;
        const group = family === "comfyui" ? "comfy" : family;
        const text = description
            .replace(/--comfyui-api-options|--stable-diffusion-api-options/g, "body")
            .replace(/--comfyui-upload-file/g, "parameters.upload")
            .replace(/--comfyui-([a-z-]+)/g, (_, name) => "parameters." + name.replace(/-/g, "_"))
            .replace(/標準出力へ出力/g, "結果の data として返す")
            .replace(/標準出力へ出す/g, "結果の data として返す")
            .replace(/標準出力に出力/g, "結果の data として返す")
            .replace(/stdout に出力/g, "結果の data として返す");
        if (rows[group].has(action)) throw new Error("Duplicate action " + action);
        rows[group].set(action, overrides[group][action] || text.replace(/stdout に出力/g, "結果の data として返す"));
    }
}
for (const [group, source, pattern] of [
    ["comfy", comfy, /cfg\.cu\.api_action\s*==\s*"([a-z0-9-]+)"/g],
    ["stable-diffusion-api", sd, /action\s*==\s*"([a-z0-9-]+)"/g]
]) {
    for (const match of source.matchAll(pattern)) {
        const action = match[1];
        if (["request", "websocket"].includes(action) || action.startsWith("asset-") && group !== "comfy") continue;
        if (!rows[group].has(action)) throw new Error("Missing " + group + " action " + action);
    }
}
const output = ["# DLL 管理 action リファレンス", "",
    "JSON の operation に以下の名前、action に表の値を指定します。CLI のファイル指定は DLL では media と parameters の参照を使用します。body は JSON 値です。結果は LibraryResult.data または C ABI の data として受け取ります。", "",
    "ComfyUI の prefix は parameters.prefix で legacy（既定）または api を指定します。api は対象 route に /api を付けます。asset API は server の対応状況に依存します。", ""];
for (const [group, entries] of Object.entries(rows)) {
    output.push("## " + group, "", "| action | 入力・動作 |", "| --- | --- |");
    for (const [action, description] of entries) output.push("| `" + action + "` | " + description.replace(/(?<!\\)\|/g, "\\|") + " |");
    output.push("");
}
output.push("Gradio の呼出しは operation=gradio と callback を使用します。汎用 HTTP と WebSocket は request、stream、websocket を使用してください。", "");
const content = output.join("\n");
const destination = path.join(root, "docs/DLL_ACTION_REFERENCE.md");
if (process.argv.includes("--check")) {
    if (!fs.existsSync(destination) || read("docs/DLL_ACTION_REFERENCE.md").replace(/\r\n/g, "\n") !== content)
        throw new Error("DLL action reference is stale");
} else fs.writeFileSync(destination, content);
