#include <exception>
#include <new>
#include <stdexcept>
#include <string>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options/variables_map.hpp>
#include <nlohmann/json.hpp>

#include "config.hpp"

#include "command_line_stable_diffusion_api_internal.hpp"

namespace hermit::command_line::internal
{
    ParseResult ConfigureStableDiffusionApiCommand(std::string_view action_value, Config& cfg,
        const boost::program_options::variables_map& vm)
    {
        const std::string action{ action_value };
        if (cfg.stable_diffusion.api_method.empty()) cfg.stable_diffusion.api_method = "GET";
        if (cfg.stable_diffusion.api_show_response_headers && action != "request")
        {
            boost::nowide::cerr << "--stable-diffusion-api-show-response-headers は stable-diffusion-api request 専用です。応答には認証情報が含まれる場合があります。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action != "progress" && action != "routes" && action != "pending-tasks" && action != "internal-progress"
            && action != "quicksettings-hint" && action != "ping" && action != "profile-startup" && action != "sysinfo" && action != "sysinfo-download"
            && action != "request" && action != "stream" && action != "websocket" && action != "gradio" && action != "gradio-call" && action != "gradio-info" && action != "gradio-queue-status" && action != "gradio-startup-events" && action != "gradio-reset" && action != "interrogate" && action != "interrupt" && action != "skip"
            && action != "extra-single-image" && action != "extra-batch-images" && action != "png-info"
            && action != "options" && action != "options-set" && action != "cmd-flags" && action != "samplers"
            && action != "create-embedding" && action != "create-hypernetwork" && action != "train-embedding" && action != "train-hypernetwork"
            && action != "memory" && action != "scripts" && action != "script-info" && action != "extensions"
            && action != "schedulers" && action != "upscalers" && action != "latent-upscale-modes"
            && action != "stable-diffusion-webui-models" && action != "stable-diffusion-webui-vae" && action != "hypernetworks"
            && action != "face-restorers" && action != "realesrgan-models" && action != "prompt-styles" && action != "embeddings"
            && action != "refresh-embeddings" && action != "refresh-checkpoints" && action != "refresh-vae"
            && action != "unload-checkpoint" && action != "reload-checkpoint"
            && action != "server-kill" && action != "server-restart" && action != "server-stop")
        {
            boost::nowide::cerr << "未対応の Stable Diffusion API 操作です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action != "gradio" && action != "gradio-call" && action != "gradio-info" && action != "gradio-queue-status" && action != "gradio-startup-events" && action != "gradio-reset" && (cfg.stable_diffusion.api_gradio_fn_index != -1 || !cfg.stable_diffusion.api_gradio_api_name.empty() || !cfg.stable_diffusion.api_gradio_files.empty()
            || !cfg.stable_diffusion.api_gradio_output_dir.empty()
            || !cfg.stable_diffusion.api_gradio_session_hash.empty() || !cfg.stable_diffusion.api_gradio_path_prefix.empty()))
        {
            boost::nowide::cerr << "--stable-diffusion-api-gradio-* は stable-diffusion-api gradio 専用です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "request" || action == "stream" || action == "websocket")
        {
            const std::string& method{ cfg.stable_diffusion.api_method };
            if (action == "websocket" ? method != "GET" : method != "GET" && method != "POST" && method != "PUT" && method != "PATCH" && method != "DELETE" && method != "HEAD" && method != "OPTIONS")
            {
                boost::nowide::cerr << "stable-diffusion-api websocket は GET のみ、request/stream は GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS を指定できます。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.stable_diffusion.api_path.empty() || cfg.stable_diffusion.api_path.front() != '/')
            {
                boost::nowide::cerr << "stable-diffusion-api request/stream/websocket には '/' から始まる --stable-diffusion-api-path が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "websocket")
            {
                if (cfg.stable_diffusion.api_websocket_receive_count <= 0 || !cfg.stable_diffusion.api_options.empty() || !cfg.stable_diffusion.api_body_file.empty() || !cfg.stable_diffusion.api_content_type.empty())
                {
                    boost::nowide::cerr << "stable-diffusion-api websocket には正の --stable-diffusion-api-websocket-receive-count が必要で、HTTP body は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.command_mode = CommandMode::kWebsocketSdApi;
            }
            else
            {
            if (!cfg.stable_diffusion.api_body_file.empty() && !cfg.stable_diffusion.api_options.empty())
            {
                boost::nowide::cerr << "stable-diffusion-api request/stream では --stable-diffusion-api-body-file と --stable-diffusion-api-options を併用できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.command_mode = action == "stream" ? CommandMode::kStreamSdApi : CommandMode::kRequestSdApi;
            }
            return ParseResult::kSuccess;
        }
        if (action == "gradio-call")
        {
            if (cfg.stable_diffusion.api_method != "GET" || cfg.stable_diffusion.api_gradio_fn_index != -1
                || cfg.stable_diffusion.api_gradio_api_name.empty()
                || !cfg.stable_diffusion.api_body_file.empty()
                || !cfg.stable_diffusion.api_content_type.empty() || !cfg.stable_diffusion.api_websocket_messages.empty()
                || !cfg.stable_diffusion.api_websocket_binary_files.empty() || cfg.stable_diffusion.api_websocket_receive_count != 0
                || cfg.stable_diffusion.api_options.empty())
            {
                boost::nowide::cerr << "stable-diffusion-api gradio-call には --stable-diffusion-api-gradio-api-name と JSON 入力 array が必要です。HTTP body/method と WebSocket flags は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            try
            {
                if (!nlohmann::json::parse(cfg.stable_diffusion.api_options).is_array())
                    throw std::invalid_argument{ "stable-diffusion-api gradio-call inputs must be a JSON array" };
                if (!cfg.stable_diffusion.api_gradio_files.empty()
                    && !nlohmann::json::parse(cfg.stable_diffusion.api_gradio_files).is_object())
                {
                    throw std::invalid_argument{ "stable-diffusion-api gradio-call files must be a JSON object mapping data indexes to paths" };
                }
            }
            catch (const std::bad_alloc&) { throw; }
            catch (const std::exception&)
            {
                boost::nowide::cerr << "Invalid Stable Diffusion API option values.\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.stable_diffusion.api_action = action;
            cfg.command_mode = CommandMode::kGradioSdApi;
            return ParseResult::kSuccess;
        }
        if (action == "gradio")
        {
            if (cfg.stable_diffusion.api_method != "GET" || cfg.stable_diffusion.api_gradio_fn_index < -1
                || (cfg.stable_diffusion.api_gradio_fn_index < 0) == cfg.stable_diffusion.api_gradio_api_name.empty() || cfg.stable_diffusion.api_options.empty()
                || !cfg.stable_diffusion.api_body_file.empty() || !cfg.stable_diffusion.api_content_type.empty()
                || !cfg.stable_diffusion.api_websocket_messages.empty() || !cfg.stable_diffusion.api_websocket_binary_files.empty()
                || cfg.stable_diffusion.api_websocket_receive_count != 0)
            {
                boost::nowide::cerr << "stable-diffusion-api gradio には --stable-diffusion-api-gradio-function-index または --stable-diffusion-api-gradio-api-name のどちらか一方と、--stable-diffusion-api-options の JSON array が必要です。HTTP body / method / WebSocket flags は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            try
            {
                if (!nlohmann::json::parse(cfg.stable_diffusion.api_options).is_array())
                    throw std::invalid_argument{ "stable-diffusion-api gradio options must be a JSON array" };
                if (!cfg.stable_diffusion.api_gradio_files.empty()
                    && !nlohmann::json::parse(cfg.stable_diffusion.api_gradio_files).is_object())
                {
                    throw std::invalid_argument{ "stable-diffusion-api gradio files must be a JSON object mapping input indexes to paths" };
                }
            }
            catch (const std::bad_alloc&) { throw; }
            catch (const std::exception&)
            {
                boost::nowide::cerr << "Invalid Stable Diffusion API option values.\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.command_mode = CommandMode::kGradioSdApi;
            return ParseResult::kSuccess;
        }
        if (action == "gradio-queue-status")
        {
            if (cfg.stable_diffusion.api_method != "GET" || !cfg.stable_diffusion.api_options.empty() || cfg.stable_diffusion.api_gradio_fn_index != -1
                || !cfg.stable_diffusion.api_gradio_api_name.empty() || !cfg.stable_diffusion.api_gradio_files.empty()
                || !cfg.stable_diffusion.api_gradio_output_dir.empty() || !cfg.stable_diffusion.api_gradio_session_hash.empty()
                || !cfg.stable_diffusion.api_body_file.empty() || !cfg.stable_diffusion.api_content_type.empty()
                || !cfg.stable_diffusion.api_websocket_messages.empty() || !cfg.stable_diffusion.api_websocket_binary_files.empty()
                || cfg.stable_diffusion.api_websocket_receive_count != 0)
            {
                boost::nowide::cerr << "stable-diffusion-api gradio-queue-status は GET 専用で、request body/options は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.stable_diffusion.api_action = action;
            cfg.command_mode = CommandMode::kManageSdApi;
            return ParseResult::kSuccess;
        }
        if (action == "gradio-startup-events")
        {
            if (cfg.stable_diffusion.api_method != "GET" || !cfg.stable_diffusion.api_options.empty() || cfg.stable_diffusion.api_gradio_fn_index != -1
                || !cfg.stable_diffusion.api_gradio_api_name.empty() || !cfg.stable_diffusion.api_gradio_files.empty()
                || !cfg.stable_diffusion.api_gradio_output_dir.empty() || !cfg.stable_diffusion.api_gradio_session_hash.empty()
                || !cfg.stable_diffusion.api_body_file.empty() || !cfg.stable_diffusion.api_content_type.empty()
                || !cfg.stable_diffusion.api_websocket_messages.empty() || !cfg.stable_diffusion.api_websocket_binary_files.empty()
                || cfg.stable_diffusion.api_websocket_receive_count != 0)
            {
                boost::nowide::cerr << "stable-diffusion-api gradio-startup-events は GET 専用で、request body/options は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.stable_diffusion.api_action = action;
            cfg.command_mode = CommandMode::kManageSdApi;
            return ParseResult::kSuccess;
        }
        if (action == "gradio-reset")
        {
            if ((cfg.stable_diffusion.api_method != "GET" && cfg.stable_diffusion.api_method != "POST") || cfg.stable_diffusion.api_gradio_fn_index != -1 || !cfg.stable_diffusion.api_gradio_api_name.empty()
                || !cfg.stable_diffusion.api_gradio_files.empty() || !cfg.stable_diffusion.api_gradio_output_dir.empty()
                || !cfg.stable_diffusion.api_gradio_session_hash.empty() || !cfg.stable_diffusion.api_body_file.empty()
                || !cfg.stable_diffusion.api_content_type.empty() || !cfg.stable_diffusion.api_websocket_messages.empty()
                || !cfg.stable_diffusion.api_websocket_binary_files.empty()
                || cfg.stable_diffusion.api_websocket_receive_count != 0)
            {
                boost::nowide::cerr << "stable-diffusion-api gradio-reset は method を POST に固定し、session/function options 以外の body flags は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            try
            {
                const nlohmann::json reset_options = nlohmann::json::parse(cfg.stable_diffusion.api_options);
                if (!reset_options.is_object() || reset_options.size() != 2
                    || !reset_options.contains("session_hash") || !reset_options.at("session_hash").is_string()
                    || reset_options.at("session_hash").get_ref<const std::string&>().empty()
                    || !reset_options.contains("fn_index") || !reset_options.at("fn_index").is_number_integer()
                    || reset_options.at("fn_index") < 0)
                {
                    throw std::invalid_argument{ "stable-diffusion-api gradio-reset requires session_hash and non-negative fn_index" };
                }
            }
            catch (const std::bad_alloc&) { throw; }
            catch (const std::exception&)
            {
                boost::nowide::cerr << "Invalid Stable Diffusion API option values.\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.stable_diffusion.api_action = action;
            cfg.command_mode = CommandMode::kManageSdApi;
            return ParseResult::kSuccess;
        }
        if (action == "gradio-info")
        {
            if (cfg.stable_diffusion.api_method != "GET" || cfg.stable_diffusion.api_gradio_fn_index != -1 || !cfg.stable_diffusion.api_gradio_api_name.empty()
                || !cfg.stable_diffusion.api_gradio_files.empty() || !cfg.stable_diffusion.api_gradio_output_dir.empty()
                || !cfg.stable_diffusion.api_gradio_session_hash.empty() || !cfg.stable_diffusion.api_body_file.empty()
                || !cfg.stable_diffusion.api_content_type.empty() || !cfg.stable_diffusion.api_websocket_messages.empty()
                || !cfg.stable_diffusion.api_websocket_binary_files.empty()
                || cfg.stable_diffusion.api_websocket_receive_count != 0)
            {
                boost::nowide::cerr << "stable-diffusion-api gradio-info は GET 専用です。Gradio の function/input/output options は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            try
            {
                if (!cfg.stable_diffusion.api_options.empty())
                {
                    const nlohmann::json info_options = nlohmann::json::parse(cfg.stable_diffusion.api_options);
                    if (!info_options.is_object() || info_options.size() > 1
                        || (info_options.contains("serialize") && !info_options.at("serialize").is_boolean()))
                    {
                        throw std::invalid_argument{ "stable-diffusion-api gradio-info options must contain only boolean serialize" };
                    }
                }
            }
            catch (const std::bad_alloc&) { throw; }
            catch (const std::exception&)
            {
                boost::nowide::cerr << "Invalid Stable Diffusion API option values.\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.stable_diffusion.api_action = action;
            cfg.command_mode = CommandMode::kManageSdApi;
            return ParseResult::kSuccess;
        }
        if (!cfg.stable_diffusion.api_websocket_messages.empty() || !cfg.stable_diffusion.api_websocket_binary_files.empty()
            || cfg.stable_diffusion.api_websocket_receive_count != 0)
        {
            boost::nowide::cerr << "--stable-diffusion-api-websocket-send と --stable-diffusion-api-websocket-receive-count は stable-diffusion-api websocket 専用です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if ((!cfg.stable_diffusion.api_body_file.empty() || !cfg.stable_diffusion.api_content_type.empty())
            && action != "request" && action != "stream")
        {
            boost::nowide::cerr << "--stable-diffusion-api-body-file と --stable-diffusion-api-content-type は stable-diffusion-api request|stream 専用です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "internal-progress" && cfg.stable_diffusion.api_options.empty())
        {
            boost::nowide::cerr << "stable-diffusion-api internal-progress には --stable-diffusion-api-options が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if ((action == "interrogate" || action == "extra-single-image" || action == "extra-batch-images"
            || action == "png-info" || action == "options-set" || action == "create-embedding"
            || action == "create-hypernetwork" || action == "train-embedding" || action == "train-hypernetwork")
            && cfg.stable_diffusion.api_options.empty())
        {
            boost::nowide::cerr << "stable-diffusion-api " << action << " には --stable-diffusion-api-options が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if ((action == "interrupt" || action == "skip" || action == "routes" || action == "pending-tasks"
            || action == "quicksettings-hint" || action == "ping" || action == "profile-startup" || action == "sysinfo" || action == "sysinfo-download"
            || action == "cmd-flags" || action == "samplers"
            || action == "schedulers" || action == "upscalers" || action == "latent-upscale-modes"
            || action == "stable-diffusion-webui-models" || action == "stable-diffusion-webui-vae" || action == "hypernetworks"
            || action == "face-restorers" || action == "realesrgan-models" || action == "prompt-styles" || action == "embeddings"
            || action == "memory" || action == "scripts" || action == "script-info" || action == "extensions"
            || action == "refresh-embeddings" || action == "refresh-checkpoints" || action == "refresh-vae"
            || action == "unload-checkpoint" || action == "reload-checkpoint"
            || action == "server-kill" || action == "server-restart" || action == "server-stop")
            && !cfg.stable_diffusion.api_options.empty())
        {
            boost::nowide::cerr << "stable-diffusion-api " << action << " は --stable-diffusion-api-options を受け取りません。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "options" && !cfg.stable_diffusion.api_options.empty())
        {
            boost::nowide::cerr << "stable-diffusion-api options は --stable-diffusion-api-options を受け取りません。値の変更には options-set を使ってください。\n";
            return ParseResult::kProgramOptionsError;
        }
        cfg.stable_diffusion.api_action = action;
        cfg.command_mode = CommandMode::kManageSdApi;

        return ParseResult::kSuccess;
    }
}

