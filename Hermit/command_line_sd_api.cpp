#include "command_line_sd_api_internal.hpp"

#include <exception>
#include <stdexcept>
#include <string>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options/variables_map.hpp>
#include <nlohmann/json.hpp>

#include "config.hpp"

namespace hermit::command_line::internal
{
    ParseResult ConfigureStableDiffusionApiCommand(std::string_view action_value, Config& cfg,
        const boost::program_options::variables_map& vm)
    {
        const std::string action{ action_value };
        if (cfg.sd.api_show_response_headers && action != "request")
        {
            boost::nowide::cerr << "--sd-api-show-response-headers は sd-api request 専用です。応答には認証情報が含まれる場合があります。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action != "progress" && action != "routes" && action != "pending-tasks" && action != "internal-progress"
            && action != "quicksettings-hint" && action != "ping" && action != "profile-startup" && action != "sysinfo" && action != "sysinfo-download"
            && action != "request" && action != "stream" && action != "websocket" && action != "gradio" && action != "gradio-info" && action != "gradio-queue-status" && action != "gradio-startup-events" && action != "gradio-reset" && action != "interrogate" && action != "interrupt" && action != "skip"
            && action != "extra-single-image" && action != "extra-batch-images" && action != "png-info"
            && action != "options" && action != "options-set" && action != "cmd-flags" && action != "samplers"
            && action != "create-embedding" && action != "create-hypernetwork" && action != "train-embedding" && action != "train-hypernetwork"
            && action != "memory" && action != "scripts" && action != "script-info" && action != "extensions"
            && action != "schedulers" && action != "upscalers" && action != "latent-upscale-modes"
            && action != "sd-models" && action != "sd-vae" && action != "hypernetworks"
            && action != "face-restorers" && action != "realesrgan-models" && action != "prompt-styles" && action != "embeddings"
            && action != "refresh-embeddings" && action != "refresh-checkpoints" && action != "refresh-vae"
            && action != "unload-checkpoint" && action != "reload-checkpoint"
            && action != "server-kill" && action != "server-restart" && action != "server-stop")
        {
            boost::nowide::cerr << "未対応の Stable Diffusion API 操作です: " << action << '\n';
            return ParseResult::kProgramOptionsError;
        }
        if (action != "gradio" && action != "gradio-info" && action != "gradio-queue-status" && action != "gradio-startup-events" && action != "gradio-reset" && (cfg.sd.api_gradio_fn_index != -1 || !cfg.sd.api_gradio_api_name.empty() || !cfg.sd.api_gradio_files.empty()
            || !cfg.sd.api_gradio_output_dir.empty()
            || !cfg.sd.api_gradio_session_hash.empty() || !cfg.sd.api_gradio_path_prefix.empty()))
        {
            boost::nowide::cerr << "--sd-api-gradio-* は sd-api gradio 専用です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "request" || action == "stream" || action == "websocket")
        {
            const std::string& method{ cfg.sd.api_method };
            if (action == "websocket" ? method != "GET" : method != "GET" && method != "POST" && method != "PUT" && method != "PATCH" && method != "DELETE" && method != "HEAD" && method != "OPTIONS")
            {
                boost::nowide::cerr << "sd-api websocket は GET のみ、request/stream は GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS を指定できます。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.sd.api_path.empty() || cfg.sd.api_path.front() != '/')
            {
                boost::nowide::cerr << "sd-api request/stream/websocket には '/' から始まる --sd-api-path が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "websocket")
            {
                if (cfg.sd.api_websocket_receive_count <= 0 || !cfg.sd.api_options.empty() || !cfg.sd.api_body_file.empty() || !cfg.sd.api_content_type.empty())
                {
                    boost::nowide::cerr << "sd-api websocket には正の --sd-api-ws-receive-count が必要で、HTTP body は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.command_mode = CommandMode::kWebsocketSdApi;
            }
            else
            {
            if (!cfg.sd.api_body_file.empty() && !cfg.sd.api_options.empty())
            {
                boost::nowide::cerr << "sd-api request/stream では --sd-api-body-file と --sd-api-options を併用できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.command_mode = action == "stream" ? CommandMode::kStreamSdApi : CommandMode::kRequestSdApi;
            }
            return ParseResult::kSuccess;
        }
        if (action == "gradio")
        {
            if (cfg.sd.api_method != "GET" || (cfg.sd.api_gradio_fn_index < 0) == cfg.sd.api_gradio_api_name.empty() || cfg.sd.api_options.empty()
                || !cfg.sd.api_body_file.empty() || !cfg.sd.api_content_type.empty()
                || !cfg.sd.api_websocket_messages.empty() || cfg.sd.api_websocket_receive_count != 0)
            {
                boost::nowide::cerr << "sd-api gradio には --sd-api-gradio-fn-index または --sd-api-gradio-api-name のどちらか一方と、--sd-api-options の JSON array が必要です。HTTP body / method / WebSocket flags は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            try
            {
                if (!nlohmann::json::parse(cfg.sd.api_options).is_array())
                    throw std::invalid_argument{ "sd-api gradio options must be a JSON array" };
                if (!cfg.sd.api_gradio_files.empty()
                    && !nlohmann::json::parse(cfg.sd.api_gradio_files).is_object())
                {
                    throw std::invalid_argument{ "sd-api gradio files must be a JSON object mapping input indexes to paths" };
                }
            }
            catch (const std::exception& error)
            {
                boost::nowide::cerr << error.what() << '\n';
                return ParseResult::kProgramOptionsError;
            }
            cfg.command_mode = CommandMode::kGradioSdApi;
            return ParseResult::kSuccess;
        }
        if (action == "gradio-queue-status")
        {
            if (cfg.sd.api_method != "GET" || !cfg.sd.api_options.empty() || cfg.sd.api_gradio_fn_index != -1
                || !cfg.sd.api_gradio_api_name.empty() || !cfg.sd.api_gradio_files.empty()
                || !cfg.sd.api_gradio_output_dir.empty() || !cfg.sd.api_gradio_session_hash.empty()
                || !cfg.sd.api_body_file.empty() || !cfg.sd.api_content_type.empty()
                || !cfg.sd.api_websocket_messages.empty()
                || cfg.sd.api_websocket_receive_count != 0)
            {
                boost::nowide::cerr << "sd-api gradio-queue-status は GET 専用で、request body/options は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.sd.api_action = action;
            cfg.command_mode = CommandMode::kManageSdApi;
            return ParseResult::kSuccess;
        }
        if (action == "gradio-startup-events")
        {
            if (cfg.sd.api_method != "GET" || !cfg.sd.api_options.empty() || cfg.sd.api_gradio_fn_index != -1
                || !cfg.sd.api_gradio_api_name.empty() || !cfg.sd.api_gradio_files.empty()
                || !cfg.sd.api_gradio_output_dir.empty() || !cfg.sd.api_gradio_session_hash.empty()
                || !cfg.sd.api_body_file.empty() || !cfg.sd.api_content_type.empty()
                || !cfg.sd.api_websocket_messages.empty() || cfg.sd.api_websocket_receive_count != 0)
            {
                boost::nowide::cerr << "sd-api gradio-startup-events は GET 専用で、request body/options は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.sd.api_action = action;
            cfg.command_mode = CommandMode::kManageSdApi;
            return ParseResult::kSuccess;
        }
        if (action == "gradio-reset")
        {
            if ((cfg.sd.api_method != "GET" && cfg.sd.api_method != "POST") || cfg.sd.api_gradio_fn_index != -1 || !cfg.sd.api_gradio_api_name.empty()
                || !cfg.sd.api_gradio_files.empty() || !cfg.sd.api_gradio_output_dir.empty()
                || !cfg.sd.api_gradio_session_hash.empty() || !cfg.sd.api_body_file.empty()
                || !cfg.sd.api_content_type.empty() || !cfg.sd.api_websocket_messages.empty()
                || cfg.sd.api_websocket_receive_count != 0)
            {
                boost::nowide::cerr << "sd-api gradio-reset は method を POST に固定し、session/function options 以外の body flags は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            try
            {
                const nlohmann::json reset_options{ nlohmann::json::parse(cfg.sd.api_options) };
                if (!reset_options.is_object() || reset_options.size() != 2
                    || !reset_options.contains("session_hash") || !reset_options.at("session_hash").is_string()
                    || reset_options.at("session_hash").get_ref<const std::string&>().empty()
                    || !reset_options.contains("fn_index") || !reset_options.at("fn_index").is_number_integer()
                    || reset_options.at("fn_index") < 0)
                {
                    throw std::invalid_argument{ "sd-api gradio-reset requires session_hash and non-negative fn_index" };
                }
            }
            catch (const std::exception& error)
            {
                boost::nowide::cerr << error.what() << '\n';
                return ParseResult::kProgramOptionsError;
            }
            cfg.sd.api_action = action;
            cfg.command_mode = CommandMode::kManageSdApi;
            return ParseResult::kSuccess;
        }
        if (action == "gradio-info")
        {
            if (cfg.sd.api_method != "GET" || cfg.sd.api_gradio_fn_index != -1 || !cfg.sd.api_gradio_api_name.empty()
                || !cfg.sd.api_gradio_files.empty() || !cfg.sd.api_gradio_output_dir.empty()
                || !cfg.sd.api_gradio_session_hash.empty() || !cfg.sd.api_body_file.empty()
                || !cfg.sd.api_content_type.empty() || !cfg.sd.api_websocket_messages.empty()
                || cfg.sd.api_websocket_receive_count != 0)
            {
                boost::nowide::cerr << "sd-api gradio-info は GET 専用です。Gradio の function/input/output options は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            try
            {
                if (!cfg.sd.api_options.empty())
                {
                    const nlohmann::json info_options{ nlohmann::json::parse(cfg.sd.api_options) };
                    if (!info_options.is_object() || info_options.size() > 1
                        || (info_options.contains("serialize") && !info_options.at("serialize").is_boolean()))
                    {
                        throw std::invalid_argument{ "sd-api gradio-info options must contain only boolean serialize" };
                    }
                }
            }
            catch (const std::exception& error)
            {
                boost::nowide::cerr << error.what() << '\n';
                return ParseResult::kProgramOptionsError;
            }
            cfg.sd.api_action = action;
            cfg.command_mode = CommandMode::kManageSdApi;
            return ParseResult::kSuccess;
        }
        if (!cfg.sd.api_websocket_messages.empty() || cfg.sd.api_websocket_receive_count != 0)
        {
            boost::nowide::cerr << "--sd-api-ws-send と --sd-api-ws-receive-count は sd-api websocket 専用です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (!cfg.sd.api_body_file.empty() || !cfg.sd.api_content_type.empty() || !cfg.sd.api_headers.empty())
        {
            boost::nowide::cerr << "--sd-api-body-file、--sd-api-content-type、--sd-api-headers は sd-api request 専用です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "internal-progress" && cfg.sd.api_options.empty())
        {
            boost::nowide::cerr << "sd-api internal-progress には --sd-api-options が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if ((action == "interrogate" || action == "extra-single-image" || action == "extra-batch-images"
            || action == "png-info" || action == "options-set" || action == "create-embedding"
            || action == "create-hypernetwork" || action == "train-embedding" || action == "train-hypernetwork")
            && cfg.sd.api_options.empty())
        {
            boost::nowide::cerr << "sd-api " << action << " には --sd-api-options が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if ((action == "interrupt" || action == "skip" || action == "routes" || action == "pending-tasks"
            || action == "quicksettings-hint" || action == "ping" || action == "profile-startup" || action == "sysinfo" || action == "sysinfo-download"
            || action == "cmd-flags" || action == "samplers"
            || action == "schedulers" || action == "upscalers" || action == "latent-upscale-modes"
            || action == "sd-models" || action == "sd-vae" || action == "hypernetworks"
            || action == "face-restorers" || action == "realesrgan-models" || action == "prompt-styles" || action == "embeddings"
            || action == "memory" || action == "scripts" || action == "script-info" || action == "extensions"
            || action == "refresh-embeddings" || action == "refresh-checkpoints" || action == "refresh-vae"
            || action == "unload-checkpoint" || action == "reload-checkpoint"
            || action == "server-kill" || action == "server-restart" || action == "server-stop")
            && !cfg.sd.api_options.empty())
        {
            boost::nowide::cerr << "sd-api " << action << " は --sd-api-options を受け取りません。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "options" && !cfg.sd.api_options.empty())
        {
            boost::nowide::cerr << "sd-api options は --sd-api-options を受け取りません。値の変更には options-set を使ってください。\n";
            return ParseResult::kProgramOptionsError;
        }
        cfg.sd.api_action = action;
        cfg.command_mode = CommandMode::kManageSdApi;

        return ParseResult::kSuccess;
    }
}
