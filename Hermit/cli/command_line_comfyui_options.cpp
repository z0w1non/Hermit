#include <charconv>
#include <string>
#include <string_view>
#include <vector>

#include <boost/program_options.hpp>

#include "command_line_comfyui_options_internal.hpp"
#include "config.hpp"
#include "string_utils.hpp"

namespace hermit
{
    namespace command_line
    {
        namespace detail
        {
            void AddComfyUiOptions(Config& cfg, std::string_view command, std::string_view action,
                std::string_view backend, bool all_options, const boost::program_options::options_description& http_headers,
                boost::program_options::options_description& target)
            {
                namespace po = boost::program_options;

                const auto unescape_string = [](auto& ref)
                {
                    return [&ref](const auto& value) { ref = string_utils::UnescapeString(value); };
                };
                po::options_description connection("ComfyUI connection");
                connection.add_options()
                    ("comfyui-host", po::value(&cfg.cu.host)->default_value("localhost"),
                        "ComfyUI host (lowercase http:// or https:// scheme optional; port is separate)")
                    ("comfyui-port", po::value(&cfg.cu.port)->default_value("8188")->notifier([](const std::string& value)
                    {
                        unsigned int port{};
                        const auto [end, error]{ std::from_chars(value.data(), value.data() + value.size(), port) };
                        if (error != std::errc{} || end != value.data() + value.size() || port == 0 || port > 65535)
                            throw po::invalid_option_value{ value };
                    }), "Comfy UI port (1..65535)");

                po::options_description generation("ComfyUI generation");
                generation.add_options()
                    ("comfyui-prompt-target", po::value(&cfg.cu.prompt_target)->default_value("/prompt")->notifier([&cfg](const std::string& value)
                    {
                        cfg.cu.prompt_target = value.empty() || value.front() != '/' ? '/' + value : value;
                    }), "Comfy UI prompt target")
                    ("comfyui-prompt", po::value(&cfg.cu.prompt)->default_value(""), "Comfy UI workflow JSON")
                    ("comfyui-prompt-file", po::value(&cfg.cu.prompt_file)->default_value("prompt.json"), "Comfy UI prompt file")
                    ("comfyui-output-directory", po::value(&cfg.cu.output_directory)->default_value("output"), "Comfy UI output directory")
                    ("comfyui-upload-images", po::value(&cfg.cu.upload_images)->multitoken(), "Comfy UI upload images (macro_name=local_path)")
                    ("comfyui-preserve-subdirectories", po::bool_switch(&cfg.cu.preserve_subdirectories)->default_value(false), "Comfy UI preserve server side sub-directories");

                po::options_description image_upload_target("ComfyUI image upload route");
                image_upload_target.add_options()
                    ("comfyui-upload-image-target", po::value(&cfg.cu.upload_image_target)->default_value("/upload/image")
                        ->notifier([&cfg](const std::string& value)
                        {
                            cfg.cu.upload_image_target = value.empty() || value.front() != '/' ? '/' + value : value;
                        }), "Comfy UI upload image target");

                po::options_description request("ComfyUI raw HTTP request");
                request.add_options()
                    ("comfyui-api-method", po::value(&cfg.cu.api_method)->default_value("GET"), "HTTP method for comfyui request: GET, POST, PUT, PATCH, DELETE, HEAD, OPTIONS")
                    ("comfyui-api-body-file", po::value(&cfg.cu.api_body_file)->default_value(""), "Raw request body file for comfyui request")
                    ("comfyui-api-content-type", po::value(&cfg.cu.api_content_type)->default_value(""), "Content-Type for comfyui request")
                    ("comfyui-api-raw-response", po::bool_switch(&cfg.cu.api_raw_response)->default_value(false), "Write comfyui request response bytes without a trailing newline");

                po::options_description asset_export_task("ComfyUI asset export task");
                asset_export_task.add_options()
                    ("comfyui-task-id", po::value(&cfg.cu.api_task_id)->default_value(""), "ComfyUI Asset Export task UUID");

                po::options_description asset_export_name("ComfyUI asset export archive");
                asset_export_name.add_options()
                    ("comfyui-export-name", po::value(&cfg.cu.api_export_name)->default_value(""), "ComfyUI Asset Export ZIP filename");

                po::options_description api_path("ComfyUI route selection");
                api_path.add_options()
                    ("comfyui-api-path", po::value(&cfg.cu.api_path)->default_value(""), "Absolute local route path for comfyui request or websocket");

                po::options_description websocket("ComfyUI WebSocket");
                websocket.add_options()
                    ("comfyui-api-websocket-send", po::value<std::vector<std::string>>()->multitoken()->notifier([&cfg](const auto& messages)
                        { cfg.cu.api_websocket_messages = messages; }), "Text JSON frame(s) for comfyui websocket")
                    ("comfyui-api-websocket-send-binary-file", po::value<std::vector<std::string>>()->multitoken()->notifier([&cfg](const auto& files)
                        { cfg.cu.api_websocket_binary_files.insert(cfg.cu.api_websocket_binary_files.end(), files.begin(), files.end()); }),
                        "Raw binary frame file(s) for comfyui websocket after text frames")
                    ("comfyui-api-websocket-receive-count", po::value(&cfg.cu.api_websocket_receive_count)->default_value(0), "ComfyUI generic WebSocket frame count to receive")
                    ("comfyui-api-websocket-token", po::value(&cfg.cu.api_websocket_token)->default_value(""), "Token query parameter for comfyui websocket routes that require it");

                po::options_description prompt_id("ComfyUI prompt selection");
                prompt_id.add_options()
                    ("comfyui-prompt-id", po::value(&cfg.cu.api_prompt_id)->default_value(""), "ComfyUI prompt/job ID");

                po::options_description asset_id("ComfyUI asset selection");
                asset_id.add_options()
                    ("comfyui-asset-id", po::value(&cfg.cu.api_asset_id)->default_value(""), "ComfyUI Asset UUID for asset read, update, delete, and tag operations");

                po::options_description asset_hash("ComfyUI asset hash selection");
                asset_hash.add_options()
                    ("comfyui-asset-hash", po::value(&cfg.cu.api_asset_hash)->default_value(""), "ComfyUI BLAKE3 hash for asset-hash-exists");

                po::options_description node_class("ComfyUI node selection");
                node_class.add_options()
                    ("comfyui-node-class", po::value(&cfg.cu.api_node_class)->default_value(""), "ComfyUI node class for object-info");

                po::options_description model_folder("ComfyUI model folder selection");
                model_folder.add_options()
                    ("comfyui-model-folder", po::value(&cfg.cu.api_model_folder)->default_value(""), "ComfyUI model folder for model listing and preview");

                po::options_description model_preview("ComfyUI experimental model preview");
                model_preview.add_options()
                    ("comfyui-model-file", po::value(&cfg.cu.api_model_file)->default_value(""), "Relative model file path for model-preview")
                    ("comfyui-model-path-index", po::value(&cfg.cu.api_model_path_index)->default_value(""), "Non-negative model path index for model-preview");

                po::options_description metadata_folder("ComfyUI metadata folder selection");
                metadata_folder.add_options()
                    ("comfyui-metadata-folder", po::value(&cfg.cu.api_metadata_folder)->default_value(""), "ComfyUI model folder for view-metadata");

                po::options_description userdata_path("ComfyUI userdata path");
                userdata_path.add_options()
                    ("comfyui-userdata-path", po::value(&cfg.cu.userdata_path)->default_value(""), "Relative ComfyUI userdata path");

                po::options_description userdata_destination("ComfyUI userdata move destination");
                userdata_destination.add_options()
                    ("comfyui-userdata-destination", po::value(&cfg.cu.userdata_destination)->default_value(""), "Destination path for comfyui userdata-move");

                po::options_description template_path("ComfyUI workflow template path");
                template_path.add_options()
                    ("comfyui-template-path", po::value(&cfg.cu.api_template_path)->default_value(""), "ComfyUI custom-node workflow template path module/relative-file");

                po::options_description upload_file("ComfyUI upload file");
                upload_file.add_options()
                    ("comfyui-upload-file", po::value(&cfg.cu.upload_file)->default_value(""), "Local file for comfyui image, asset, or userdata upload");

                po::options_description event_count("ComfyUI event limit");
                event_count.add_options()
                    ("comfyui-event-count", po::value(&cfg.cu.event_count)->default_value(0), "ComfyUI WebSocket event limit (0 means no limit)");

                po::options_description client_id("ComfyUI WebSocket client");
                client_id.add_options()
                    ("comfyui-client-id", po::value(&cfg.cu.client_id)->default_value(""), "ComfyUI WebSocket client ID");

                po::options_description api("ComfyUI API (comfyui)");
                api.add_options()
                    ("comfyui-user-id", po::value(&cfg.cu.api_user_id)->default_value(""), "ComfyUI user ID sent in the comfy-user header");

                po::options_description api_prefix("ComfyUI API route prefix");
                api_prefix.add_options()
                    ("comfyui-api-prefix", po::value(&cfg.cu.api_prefix)->default_value("legacy"), "ComfyUI API route prefix: legacy or api");

                po::options_description setting_id("ComfyUI user settings");
                setting_id.add_options()
                    ("comfyui-setting-id", po::value(&cfg.cu.api_setting_id)->default_value(""), "ComfyUI setting ID for settings-get or settings-set");

                po::options_description subgraph_id("ComfyUI global subgraph");
                subgraph_id.add_options()
                    ("comfyui-subgraph-id", po::value(&cfg.cu.api_subgraph_id)->default_value(""), "ComfyUI global subgraph ID");

                po::options_description json("ComfyUI API action fields");
                json.add_options()
                    ("comfyui-api-options", po::value(&cfg.cu.api_options)->default_value(""), "ComfyUI API action fields as JSON; raw body for comfyui request");

                if (all_options || command == "comfyui" || (command == "generate" && backend == "comfyui")) target.add(connection);
                if (all_options || (command == "generate" && backend == "comfyui")) target.add(generation);
                if (all_options || (command == "generate" && backend == "comfyui")
                    || (command == "comfyui" && action == "upload-image")) target.add(image_upload_target);
                if (all_options || command == "comfyui") target.add(api);
                if (all_options || (command == "generate" && backend == "comfyui")
                    || (command == "comfyui" && action != "upload-image" && action != "upload-mask" && action != "websocket")) target.add(api_prefix);
                if (all_options || (command == "comfyui" && action == "request")) target.add(request);
                if (all_options || (command == "comfyui" && (action == "settings-get" || action == "settings-set"))) target.add(setting_id);
                if (all_options || (command == "comfyui" && action == "subgraph")) target.add(subgraph_id);
                if (all_options || (command == "comfyui" && (action == "request" || action == "websocket"))) target.add(api_path);
                if (all_options || (command == "comfyui" && action == "websocket")) target.add(websocket);
                if (all_options || (command == "comfyui" && action == "asset-export-status")) target.add(asset_export_task);
                if (all_options || (command == "comfyui" && (action == "asset-export-url" || action == "asset-export-download"))) target.add(asset_export_name);
                if (!all_options && command == "comfyui") target.add(http_headers);
                if (all_options || (command == "comfyui" && (action == "history-item" || action == "job" || action == "job-cancel"))) target.add(prompt_id);
                if (all_options || (command == "comfyui" && (action == "asset-get" || action == "asset-content"
                    || action == "asset-update" || action == "asset-delete" || action == "asset-tags-add" || action == "asset-tags-remove"))) target.add(asset_id);
                if (all_options || (command == "comfyui" && action == "asset-hash-exists")) target.add(asset_hash);
                if (all_options || (command == "comfyui" && action == "object-info")) target.add(node_class);
                if (all_options || (command == "comfyui" && (action == "models-folder" || action == "models-experimental-folder" || action == "model-preview"))) target.add(model_folder);
                if (all_options || (command == "comfyui" && action == "model-preview")) target.add(model_preview);
                if (all_options || (command == "comfyui" && action == "view-metadata")) target.add(metadata_folder);
                if (all_options || (command == "comfyui" && (action == "userdata-get" || action == "userdata-put" || action == "userdata-delete" || action == "userdata-move"))) target.add(userdata_path);
                if (all_options || (command == "comfyui" && action == "userdata-move")) target.add(userdata_destination);
                if (all_options || (command == "comfyui" && action == "template-file")) target.add(template_path);
                if (all_options || (command == "comfyui" && (action == "upload-image" || action == "upload-mask" || action == "asset-upload" || action == "userdata-put"))) target.add(upload_file);
                if (all_options || (command == "comfyui" && action == "events")) target.add(event_count).add(client_id);
                if (all_options || (command == "comfyui" && (action == "request" || action == "user-create"
                    || action == "userdata-list" || action == "userdata-list-v2" || action == "userdata-put"
                    || action == "userdata-move" || action == "jobs" || action == "jobs-cancel" || action == "view"
                    || action == "view-metadata" || action == "asset-upload" || action == "asset-create-from-hash"
                    || action == "asset-list" || action == "asset-content" || action == "asset-update" || action == "asset-tags-add"
                    || action == "asset-tags-remove" || action == "asset-tags" || action == "asset-tags-refine"
                    || action == "asset-seed" || action == "asset-export" || action == "history" || action == "history-update"
                    || action == "chat-create" || action == "chat-history" || action == "chat-waiting"
                    || action == "chat-input" || action == "chat-reset" || action == "deploy-bundle"
                    || action == "queue-update" || action == "interrupt" || action == "upload-mask" || action == "settings-set"))) target.add(json);
            }
        }
    }
}
