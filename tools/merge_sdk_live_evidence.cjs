const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const versions = {
    "ollama": "0.32.6", "llama-cpp": "b13603", "text-generation-webui": "4.9",
    "koboldcpp": "1.127", "comfyui": "dd235f0d", "stable-diffusion-webui": "1937682a",
    "lm-studio": "llmster 0.1.6-1", "vllm": "0.35.0", "style-bert": "66de777e"
};
const file = path.join(root, "docs/LIVE_OPERATION_EVIDENCE.json");
const rows = JSON.parse(fs.readFileSync(file, "utf8"));
const byId = new Map(rows.map(row => [row.id, row]));
for (const name of process.argv.slice(2)) {
    if (name === "comfyui-agent-dll-auth-operations.json") {
        const data = JSON.parse(fs.readFileSync(path.join(root, ".tools/live-backends/evidence", name), "utf8"));
        if (data.results.length !== 2) throw new Error("Incomplete Comfy agent rejection evidence");
        for (const id of ["CU-049", "CU-050"]) {
            const result = data.results.find(r => r.id === id);
            if (!result?.valid || result.exit !== (id === "CU-049" ? 1 : 0))
                throw new Error("Invalid Comfy agent rejection evidence " + id);
            const row = byId.get(id);
            const entry = { backend: "comfyui-agent-dll-auth", version: "dd235f0d / local agent, unauthorized through DLL",
                environment: "local_server", kind: "expected_error", status: "passed",
                check: id === "CU-049" ? "http_auth_rejection" : "websocket_unauthorized" };
            const index = row.evidence.findIndex(e => e.backend === entry.backend);
            if (index < 0) row.evidence.push(entry); else row.evidence[index] = entry;
        }
        continue;
    }
    if (name === "koboldcpp-dll-batch-alternate-operations.json") {
        const data = JSON.parse(fs.readFileSync(path.join(root, ".tools/live-backends/evidence", name), "utf8"));
        const result = data.results[0];
        if (data.results.length !== 1 || result.id !== "KC-024" || !result.valid || result.exit !== 0 ||
            result.check !== "dll_kobold_batch_alternate") throw new Error("Invalid alternate batch evidence");
        const row = byId.get(result.id);
        const entry = { backend: "koboldcpp-dll-batch-alternate", version: "1937682a / SD WebUI batch endpoint with KoboldCpp DLL client",
            environment: "alternate_backend_server", kind: "dll_operation", status: "passed", check: result.check };
        const index = row.evidence.findIndex(e => e.backend === entry.backend);
        if (index < 0) row.evidence.push(entry); else row.evidence[index] = entry;
        continue;
    }
    if (name === "ollama-hosted-dll-auth-operations.json") {
        const data = JSON.parse(fs.readFileSync(path.join(root, ".tools/live-backends/evidence", name), "utf8"));
        for (const id of ["OLL-008", "OLL-022", "OLL-009", "OLL-023"]) {
            const result = data.results.find(r => r.id === id);
            if (!result?.valid || ![401, 403].includes(result.status) || result.exit !== 1)
                throw new Error("Invalid hosted rejection evidence " + id);
            const row = byId.get(id);
            const entry = { backend: "ollama-hosted-dll-auth", version: "hosted API / invalid synthetic credential through DLL",
                environment: "external_service", kind: "expected_error", status: "passed", check: "http_auth_rejection" };
            const index = row.evidence.findIndex(e => e.backend === entry.backend);
            if (index < 0) row.evidence.push(entry); else row.evidence[index] = entry;
        }
        continue;
    }
    if (name === "ollama-dll-proxy-operations.json") {
        const data = JSON.parse(fs.readFileSync(path.join(root, ".tools/live-backends/evidence", name), "utf8"));
        for (const id of ["OLL-042", "OLL-043"]) {
            const result = data.results.find(r => r.id === id);
            if (!result?.valid || result.exit !== 0 || result.check !== "dll_ollama_local_cloud")
                throw new Error("Invalid Ollama proxy evidence " + id);
            const row = byId.get(id);
            const entry = { backend: "ollama-dll-proxy", version: "0.40.24 / isolated upstream fixture",
                environment: "server_with_upstream_fixture", kind: "dll_operation", status: "passed", check: result.check };
            const index = row.evidence.findIndex(e => e.backend === entry.backend);
            if (index < 0) row.evidence.push(entry); else row.evidence[index] = entry;
        }
        continue;
    }
    if (name === "ollama-local-cloud-dll-fixture-operations.json") {
        const data = JSON.parse(fs.readFileSync(path.join(root, ".tools/live-backends/evidence", name), "utf8"));
        if (data.results.length !== 2 || !["OLL-042", "OLL-043"].every(id =>
            data.results.some(r => r.id === id && r.valid && r.exit === 0 && r.check === "dll_ollama_local_cloud")))
            throw new Error("Invalid local cloud fixture evidence");
        for (const result of data.results) {
            const row = byId.get(result.id);
            const entry = { backend: "ollama-local-cloud-dll-fixture", version: "isolated HTTP fixture",
                environment: "loopback_fixture", kind: "dll_operation", status: "passed", check: result.check };
            const index = row.evidence.findIndex(e => e.backend === entry.backend);
            if (index < 0) row.evidence.push(entry); else row.evidence[index] = entry;
        }
        continue;
    }
    const match = name.match(/^([a-z0-9-]+)-dll-([a-z0-9-]+)-operations\.json$/);
    const style = name === "style-bert-dll-synthesis-operations.json";
    if ((!match || !versions[match[1] === "style-bert-vits2" ? "style-bert" : match[1]]) && !style) throw new Error("Unknown evidence group " + name);
    const backend = style || match[1] === "style-bert-vits2" ? "style-bert" : match[1];
    const mode = style ? "synthesis" : match[2];
    const data = JSON.parse(fs.readFileSync(path.join(root, ".tools/live-backends/evidence", name), "utf8"));
    if (!data.results.length) throw new Error("Empty evidence " + name);
    const checksById = new Map();
    const pathsById = new Map();
    const aliasCases = ["score-aliases", "rerank-aliases"].includes(mode)
        ? JSON.parse(fs.readFileSync(path.join(root, "scripts/live-operation-cases.json"), "utf8"))["dll-live-vllm-" + mode] : null;
    for (const result of data.results) {
        const legacyVoiceUnavailable = backend === "koboldcpp" && result.check === "dll_kobold_legacy_voice"
            && result.valid && result.exit !== 0;
        // A server may terminate the connection before returning an HTTP response.
        // The launcher separately verifies the isolated server's exit.
        const expectedUnavailable = backend === "koboldcpp" && mode === "batch-unavailable"
            && result.check === "dll_kobold_batch_unavailable" && result.exit === 1;
        const shutdownDisconnect = backend === "stable-diffusion-webui" && ["sd-kill", "sd-restart"].includes(mode)
            && result.check === "dll_sd_kill" && result.exit === 1;
        if (!result.valid || (result.exit !== 0 && !legacyVoiceUnavailable && !shutdownDisconnect && !expectedUnavailable))
            throw new Error("Unsuccessful evidence " + result.id);
        if (result.check?.startsWith("sdk_transport_response_")) {
            const row = byId.get(result.id);
            if (backend !== "vllm" || !row || !["sdk_transport_response_retrieve", "sdk_transport_response_cancel",
                "sdk_transport_response_verify_cancel"].includes(result.check)) throw new Error("Unknown response transport");
            const key = "vllm-dll-responses-transport";
            const entry = { backend: key, version: "0.35.0 / Responses store enabled", environment: "local_server",
                kind: "dll_transport", status: "passed",
                path: "/v1/responses/{response_id}" + (result.check.endsWith("_cancel") &&
                    result.check !== "sdk_transport_response_verify_cancel" ? "/cancel" : "") };
            const index = row.evidence.findIndex(item => item.backend === key);
            if (index < 0) row.evidence.push(entry);
            else row.evidence[index] = entry;
            continue;
        }
        const alias = aliasCases?.[result.case_index];
        if (alias && alias.id !== result.id) throw new Error("Alias evidence mismatch");
        const observedPath = result.path || alias?.dll_request.parameters.http_path;
        if (observedPath) {
            if (!pathsById.has(result.id)) pathsById.set(result.id, new Set());
            pathsById.get(result.id).add(observedPath);
        }
        for (const id of new Set([result.id, ...(result.related_ids || []), ...(mode === "tokenization" ? [result.decode_id] : []),
            ...(mode === "model-lifecycle" || mode === "lm-model-lifecycle" || mode === "comfy-lifecycle" ? [result.delete_id] : [])])) {
            const row = byId.get(id);
            if (!row) throw new Error("Unknown evidence " + id);
            const key = backend + "-dll-" + mode;
            const check = style ? "wav" : ["dll_kobold_batch_unavailable", "dll_sd_kill"].includes(result.check) ? result.check : ["dll_kobold_native_route", "dll_kobold_legacy_voice", "dll_kobold_model_list", "dll_kobold_speaker_details", "kobold_mcp_initialize", "kobold_mcp_real_list", "kobold_mcp_real_call"].includes(result.check) ? result.check
                : ["dll_png", "dll_image", "dll_comfy_generation", "dll_generic", "dll_generic_stream_cancel", "dll_router_events", "dll_kobold_story", "dll_kobold_admin", "dll_vllm_sleep_lifecycle", "dll_vllm_pause_lifecycle", "dll_vllm_adapters", "dll_vllm_render", "dll_vllm_weight_checker", "dll_vllm_scale", "dll_vllm_controls", "dll_lms_download_job", "dll_ollama_transcript", "dll_kobold_native_conversation", "dll_kobold_completion", "dll_wav", "dll_comfy_queue", "dll_comfy_userdata", "dll_comfy_upload_view", "dll_comfy_settings", "dll_comfy_model_catalog", "dll_comfy_static", "dll_ollama_openai", "dll_ollama_blob", "dll_ollama_health", "dll_sd_management", "dll_kobold_utility", "dll_tg_options", "dll_kobold_info", "dll_style_editor", "dll_llama_tasks", "dll_llama_proxy", "dll_ollama_management", "dll_ollama_create", "dll_comfy_extension", "dll_kobold_alias", "dll_vllm_basic", "dll_comfy_content", "dll_comfy_seed", "dll_comfy_prune", "dll_comfy_events", "dll_comfy_jobs", "dll_comfy_users", "dll_comfy_internal", "dll_kobold_generation_state", "dll_kobold_embeddings", "dll_kobold_voices", "dll_kobold_transcribe", "dll_sd_runtime", "dll_sd_create", "dll_ollama_transfer", "dll_vllm_docs", "dll_vllm_control_extra", "dll_vllm_profile", "dll_vllm_abort_active", "dll_vllm_checkpoint", "dll_vllm_plugin", "dll_vllm_weight_control", "dll_style_editor_synthesis", "dll_style_refresh", "dll_style_audio", "dll_sd_gradio", "dll_sd_gradio_files", "dll_kobold_view", "dll_style_transport", "dll_comfy_agent", "dll_comfy_deploy", "dll_sd_assets", "dll_ollama_codex", "dll_ollama_pprof", "dll_kobold_edges", "dll_comfy_bundle"].includes(result.check) ? result.check : result.check === "dll_generation_stream" ? "dll_generation_stream_cancel"
                    : result.check === "dll_response_create" ? "dll_json"
                    : result.check === "dll_realtime" ? "dll_realtime_cancel"
                    : ["dll_stream", "dll_native_completion_stream"].includes(result.check) ? "dll_stream_cancel"
                    : result.check === "dll_llama_download" ? "dll_download_cached" : result.check === "dll_lms_download" ? "dll_download"
                    : result.check === "dll_native_embedding" ? "dll_native_embedding" : result.check === "dll_embeddings" ? "dll_embeddings"
                    : mode === "stream" || mode === "legacy-stream" ? "dll_stream_cancel"
                    : mode === "embeddings" ? "dll_embeddings" : mode === "tokenization" ? "dll_token_roundtrip"
                        : mode === "model-lifecycle" ? "dll_model_lifecycle" : mode === "generation-stream" ? "dll_generation_stream" : "dll_json";
            if (!checksById.has(id)) checksById.set(id, new Set());
            checksById.get(id).add(check);
            const checks = [...checksById.get(id)];
            const evidence = { backend: key, version: backend === "koboldcpp" && mode === "native-routes" ? (checks.includes("dll_kobold_completion") ? "1.127 / OpenAI completion" : checks.includes("dll_kobold_model_list") ? "1.127 / OpenAI model list" : checks.includes("dll_kobold_native_conversation") ? "1.127 / Ollama-compatible conversation" : "1.127 / native API transport") : mode === "pprof" ? "source build / Linux" : backend === "ollama" && ["systemone", "generation-contracts", "compact", "audio", "openai", "blob", "cloud-status", "create", "pull", "push", "codex"].includes(mode) ? "0.40.24" : versions[backend], environment: mode === "pprof" ? "wsl_source" : mode === "bundle" ? "server_with_upstream_fixture" : "local_server",
                kind: expectedUnavailable || shutdownDisconnect ? "expected_error" : checks.every(c => ["dll_kobold_native_route"].includes(c)) ? "dll_transport" : "dll_operation",
                status: "passed", check: checks[0], ...(checks.length > 1 ? { checks } : {}) };
            if (checks.includes("dll_kobold_legacy_voice")) evidence.version = "1.127 / Kokoro TTS";
            if (pathsById.has(id)) evidence.paths = [...pathsById.get(id)];
            // Preserve independently verified stream cancellation for response groups.
            if (mode === "responses" && checks.includes("dll_stream_cancel") && checks.includes("dll_json")) {
                evidence.check = "dll_json";
                evidence.checks = ["dll_json", "dll_stream_cancel"];
            }
            if (mode === "generation-contracts" && checks.some(c => c.includes("stream"))) {
                evidence.check = "dll_json";
                evidence.checks = ["dll_json", ...checks.filter(c => c !== "dll_json")];
            }
            if (mode === "native-routes" && checks.includes("dll_kobold_completion") && checks.includes("dll_stream_cancel")) {
                evidence.check = "dll_kobold_completion";
                evidence.checks = ["dll_kobold_completion", "dll_stream_cancel"];
            }
            if (mode === "native-routes" && checks.includes("dll_kobold_native_conversation") && checks.includes("dll_stream_cancel")) {
                evidence.check = "dll_kobold_native_conversation";
                evidence.checks = ["dll_kobold_native_conversation", "dll_stream_cancel"];
            }
            if (mode === "audio" && backend === "ollama" && checks.includes("dll_ollama_transcript") && checks.includes("dll_stream")) {
                evidence.check = "dll_ollama_transcript";
                evidence.checks = ["dll_ollama_transcript", "dll_stream_cancel"];
            }
            if (mode === "server-actions") evidence.condition = "VLLM_SERVER_DEV_MODE=1";
            const index = row.evidence.findIndex(item => item.backend === key || item.backend === backend + "-dll-" + mode);
            if (index >= 0) row.evidence = row.evidence.filter((item, i) => i === index || item.backend !== key
                && item.backend !== backend + "-dll-" + mode);
            const replacement = row.evidence.findIndex(item => item.backend === key || item.backend === backend + "-dll-" + mode);
            if (replacement < 0) row.evidence.push(evidence);
            else row.evidence[replacement] = evidence;
        }
    }
}
const content = "[\n" + rows.map(row => "  " + JSON.stringify(row)).join(",\n") + "\n]\n";
fs.writeFileSync(file, content);
