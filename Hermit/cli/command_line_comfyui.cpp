#include <string>

#include <boost/nowide/iostream.hpp>
#include <nlohmann/json.hpp>

#include "command_line_comfyui_internal.hpp"
#include "config.hpp"

namespace hermit::command_line::internal
{
    ParseResult ConfigureComfyuiCommand(const std::string& action, Config& cfg)
    {
        if (cfg.cu.api_prefix != "legacy" && cfg.cu.api_prefix != "api")
        {
            boost::nowide::cerr << "--comfyui-api-prefix は legacy または api を指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action != "request" && action != "queue" && action != "queue-update" && action != "history" && action != "history-item"
            && action != "history-update" && action != "interrupt" && action != "free" && action != "events"
            && action != "chat-files" && action != "chat-create" && action != "chat-history"
            && action != "chat-waiting" && action != "chat-input" && action != "chat-reset"
            && action != "deploy-summary" && action != "deploy-bundle"
            && action != "object-info" && action != "models" && action != "models-folder"
            && action != "models-experimental" && action != "models-experimental-folder" && action != "model-preview"
            && action != "embeddings" && action != "extensions" && action != "features"
            && action != "upload-image" && action != "upload-mask" && action != "asset-upload" && action != "asset-create-from-hash" && action != "asset-list"
            && action != "asset-get" && action != "asset-content" && action != "asset-update" && action != "asset-delete"
            && action != "asset-hash-exists" && action != "asset-tags" && action != "asset-tags-refine"
            && action != "asset-tags-add" && action != "asset-tags-remove" && action != "view" && action != "view-metadata"
            && action != "asset-seed" && action != "asset-seed-status" && action != "asset-seed-cancel" && action != "asset-prune"
            && action != "asset-export" && action != "asset-export-status" && action != "asset-export-url" && action != "asset-export-download"
            && action != "system-stats" && action != "default-workflow"
            && action != "prompt-status"
            && action != "workflow-templates" && action != "i18n" && action != "web-ui"
            && action != "template-file"
            && action != "users" && action != "user-create"
            && action != "userdata-list" && action != "userdata-list-v2" && action != "userdata-get"
            && action != "userdata-put" && action != "userdata-delete" && action != "userdata-move"
            && action != "settings-get" && action != "settings-set"
            && action != "subgraphs" && action != "subgraph" && action != "node-replacements"
            && action != "jobs" && action != "job" && action != "job-cancel" && action != "jobs-cancel"
            && action != "websocket")
        {
            boost::nowide::cerr << "未対応の ComfyUI API 操作です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "request" || action == "websocket")
        {
            if (cfg.cu.api_method.empty()) cfg.cu.api_method = "GET";
            const std::string& method{ cfg.cu.api_method };
            if (action == "request" && method != "GET" && method != "POST" && method != "PUT" && method != "PATCH"
                && method != "DELETE" && method != "HEAD" && method != "OPTIONS")
            {
                boost::nowide::cerr << "comfyui request の --comfyui-api-method は GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS のいずれかです。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.cu.api_path.empty() || cfg.cu.api_path.front() != '/')
            {
                boost::nowide::cerr << "comfyui " << action << " には '/' から始まる --comfyui-api-path が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (!cfg.cu.api_body_file.empty() && !cfg.cu.api_options.empty())
            {
                boost::nowide::cerr << "--comfyui-api-options と --comfyui-api-body-file は併用できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "request" && !cfg.http_headers.empty() && !cfg.http_headers.starts_with("{"))
            {
                boost::nowide::cerr << "--http-headers には JSON object を指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "websocket" && (method != "GET" || !cfg.cu.api_options.empty()
                || !cfg.cu.api_body_file.empty() || !cfg.cu.api_content_type.empty() || cfg.cu.api_raw_response))
            {
                boost::nowide::cerr << "comfyui websocket は GET handshake 専用で HTTP body/Content-Type/raw-response を指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "websocket" && cfg.cu.api_websocket_receive_count <= 0)
            {
                boost::nowide::cerr << "comfyui websocket には正の --comfyui-api-websocket-receive-count が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
        }
        if ((action == "chat-create" || action == "chat-history" || action == "chat-waiting"
            || action == "chat-input" || action == "chat-reset") && cfg.cu.api_options.empty())
        {
            boost::nowide::cerr << "comfyui " << action << " requires --comfyui-api-options.\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "chat-files" && !cfg.cu.api_options.empty())
        {
            boost::nowide::cerr << "comfyui chat-files does not accept --comfyui-api-options.\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "deploy-summary" && !cfg.cu.api_options.empty())
        {
            boost::nowide::cerr << "comfyui deploy-summary does not accept --comfyui-api-options.\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "queue-update" && cfg.cu.api_options.empty())
        {
            boost::nowide::cerr << "comfyui queue-update には --comfyui-api-options が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "history-update" && cfg.cu.api_options.empty())
        {
            boost::nowide::cerr << "comfyui history-update には --comfyui-api-options が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "history-item" && cfg.cu.api_prompt_id.empty())
        {
            boost::nowide::cerr << "comfyui history-item には --comfyui-prompt-id が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if ((action == "asset-get" || action == "asset-content" || action == "asset-update" || action == "asset-delete"
            || action == "asset-tags-add" || action == "asset-tags-remove") && cfg.cu.api_asset_id.empty())
        {
            boost::nowide::cerr << "comfyui " << action << " には --comfyui-asset-id が必要です。" << std::endl;
            return ParseResult::kProgramOptionsError;
        }
        if (action == "asset-hash-exists" && cfg.cu.api_asset_hash.empty())
        {
            boost::nowide::cerr << "comfyui asset-hash-exists には --comfyui-asset-hash が必要です。" << std::endl;
            return ParseResult::kProgramOptionsError;
        }
        if (action == "asset-export" && cfg.cu.api_options.empty())
        {
            boost::nowide::cerr << "comfyui asset-export には --comfyui-api-options が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "asset-export-status" && cfg.cu.api_task_id.empty())
        {
            boost::nowide::cerr << "comfyui asset-export-status には --comfyui-task-id が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if ((action == "asset-export-url" || action == "asset-export-download") && cfg.cu.api_export_name.empty())
        {
            boost::nowide::cerr << "comfyui " << action << " には --comfyui-export-name が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action.starts_with("asset-export") && !cfg.http_headers.empty() && !cfg.http_headers.starts_with("{"))
        {
            boost::nowide::cerr << "--http-headers には JSON object を指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        if ((action == "job" || action == "job-cancel") && cfg.cu.api_prompt_id.empty())
        {
            boost::nowide::cerr << "comfyui " << action << " には --comfyui-prompt-id が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "userdata-list" && cfg.cu.api_options.empty())
        {
            boost::nowide::cerr << "comfyui userdata-list には --comfyui-api-options dir が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if ((action == "models-folder" || action == "models-experimental-folder" || action == "model-preview")
            && cfg.cu.api_model_folder.empty())
        {
            boost::nowide::cerr << "comfyui " << action << " には --comfyui-model-folder が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "model-preview" && (cfg.cu.api_model_file.empty() || cfg.cu.api_model_path_index.empty()
            || !std::all_of(cfg.cu.api_model_path_index.begin(), cfg.cu.api_model_path_index.end(), [](unsigned char c) { return c >= '0' && c <= '9'; })))
        {
            boost::nowide::cerr << "comfyui model-preview には非負の --comfyui-model-path-index と --comfyui-model-file が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "settings-get" && !cfg.cu.api_options.empty())
        {
            boost::nowide::cerr << "comfyui settings-get は --comfyui-api-options を受け取りません。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "settings-set" && cfg.cu.api_options.empty())
        {
            boost::nowide::cerr << "comfyui settings-set には --comfyui-api-options が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "settings-set")
        {
            try
            {
                const nlohmann::json settings_value = nlohmann::json::parse(cfg.cu.api_options);
                if (cfg.cu.api_setting_id.empty() && !settings_value.is_object())
                {
                    boost::nowide::cerr << "comfyui settings-set は ID なしの場合 JSON object が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            catch (const nlohmann::json::exception&)
            {
                boost::nowide::cerr << "comfyui settings-set の --comfyui-api-options は有効な JSON が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
        }
        if (action != "settings-get" && action != "settings-set" && !cfg.cu.api_setting_id.empty())
        {
            boost::nowide::cerr << "--comfyui-setting-id は settings-get/settings-set 専用です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "subgraph" && cfg.cu.api_subgraph_id.empty())
        {
            boost::nowide::cerr << "comfyui subgraph には --comfyui-subgraph-id が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action != "subgraph" && !cfg.cu.api_subgraph_id.empty())
        {
            boost::nowide::cerr << "--comfyui-subgraph-id は subgraph 専用です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if ((action == "userdata-get" || action == "userdata-put" || action == "userdata-delete" || action == "userdata-move")
            && cfg.cu.userdata_path.empty())
        {
            boost::nowide::cerr << "comfyui " << action << " には --comfyui-userdata-path が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "userdata-put" && cfg.cu.upload_file.empty())
        {
            boost::nowide::cerr << "comfyui userdata-put には --comfyui-upload-file が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "userdata-move" && cfg.cu.userdata_destination.empty())
        {
            boost::nowide::cerr << "comfyui userdata-move には --comfyui-userdata-destination が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "events" && cfg.cu.event_count < 0)
        {
            boost::nowide::cerr << "comfyui events の --comfyui-event-count は 0 以上で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        if ((action == "upload-image" || action == "upload-mask") && cfg.cu.upload_file.empty())
        {
            boost::nowide::cerr << "comfyui " << action << " には --comfyui-upload-file が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "asset-upload" && cfg.cu.upload_file.empty() && cfg.cu.api_options.empty())
        {
            boost::nowide::cerr << "comfyui asset-upload には --comfyui-upload-file または --comfyui-api-options hash が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "asset-upload" && cfg.cu.upload_file.empty())
        {
            bool has_hash{};
            try
            {
                const nlohmann::json asset_options = nlohmann::json::parse(cfg.cu.api_options);
                has_hash = asset_options.is_object() && asset_options.contains("hash")
                    && asset_options.at("hash").is_string() && !asset_options.at("hash").get_ref<const std::string&>().empty();
            }
            catch (const nlohmann::json::exception&)
            {
            }
            if (!has_hash)
            {
                boost::nowide::cerr << "file なしの comfyui asset-upload には --comfyui-api-options hash が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
        }
        if (action == "view-metadata" && cfg.cu.api_metadata_folder.empty())
        {
            boost::nowide::cerr << "comfyui view-metadata には --comfyui-metadata-folder が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "template-file" && cfg.cu.api_template_path.empty())
        {
            boost::nowide::cerr << "comfyui template-file には --comfyui-template-path が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        cfg.cu.api_action = action;
        cfg.command_mode = CommandMode::kManageComfyuiApi;

        return ParseResult::kSuccess;
    }
}
