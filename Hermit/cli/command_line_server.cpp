#include <algorithm>
#include <string>
#include <string_view>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options.hpp>

#include "command_line_server_internal.hpp"
#include "config.hpp"

namespace hermit::command_line::internal
{
    namespace
    {
        bool ValidateVllmServerActionOptions(std::string_view action, const Config& cfg)
        {
            if (action == "pause" && cfg.vllm.pause_mode != "abort"
                && cfg.vllm.pause_mode != "wait" && cfg.vllm.pause_mode != "keep")
            {
                boost::nowide::cerr << "--vllm-server-pause-mode は abort、wait、keep のいずれかです。\n";
                return false;
            }
            if (action == "checkpoint-prepare"
                && cfg.vllm.checkpoint_mode != "abort" && cfg.vllm.checkpoint_mode != "wait"
                && cfg.vllm.checkpoint_mode != "keep")
            {
                boost::nowide::cerr << "--vllm-server-checkpoint-mode は abort、wait、keep のいずれかです。\n";
                return false;
            }
            if (action == "ping" && !cfg.llm.api_method.empty()
                && cfg.llm.api_method != "GET" && cfg.llm.api_method != "POST")
            {
                boost::nowide::cerr << "vLLM server ping の --http-method は GET または POST です。\n";
                return false;
            }
            if (action == "invocations" && cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "vLLM server invocations には JSON body を表す --request-json が必要です。\n";
                return false;
            }
            if (action == "fault-tolerance-apply" && cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "vLLM server fault-tolerance-apply には --request-json が必要です。\n";
                return false;
            }
            if (action == "fault-tolerance-status" && !cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "--request-json は vLLM server fault-tolerance-apply でのみ指定できます。\n";
                return false;
            }
            if (action == "scale-elastic-ep" && cfg.vllm.elastic_ep_options.empty())
            {
                boost::nowide::cerr << "vLLM server scale-elastic-ep には --vllm-server-elastic-ep-options が必要です。\n";
                return false;
            }
            if (action != "scale-elastic-ep" && !cfg.vllm.elastic_ep_options.empty())
            {
                boost::nowide::cerr << "--vllm-server-elastic-ep-options は vLLM server scale-elastic-ep でのみ指定できます。\n";
                return false;
            }
            if (action == "weight-checker" && cfg.vllm.weight_checker_options.empty())
            {
                boost::nowide::cerr << "vLLM server weight-checker には --vllm-server-weight-checker-options が必要です。reset は model weight をゼロにします。\n";
                return false;
            }
            if (action != "weight-checker" && !cfg.vllm.weight_checker_options.empty())
            {
                boost::nowide::cerr << "--vllm-server-weight-checker-options は vLLM server weight-checker でのみ指定できます。\n";
                return false;
            }
            if (action == "sleep" && (cfg.vllm.sleep_level < 0 || cfg.vllm.sleep_level > 2
                || (cfg.vllm.sleep_mode != "abort" && cfg.vllm.sleep_mode != "wait" && cfg.vllm.sleep_mode != "keep")))
            {
                boost::nowide::cerr << "--vllm-server-sleep-level は 0〜2、--vllm-server-sleep-mode は abort、wait、keep のいずれかです。\n";
                return false;
            }
            if (action == "wake-up" && std::any_of(cfg.vllm.wake_up_tags.begin(), cfg.vllm.wake_up_tags.end(),
                [](const std::string& tag) { return tag != "weights" && tag != "kv_cache" && tag != "scheduling"; }))
            {
                boost::nowide::cerr << "--vllm-server-wake-up-tags は weights、kv_cache、scheduling のみ指定できます。\n";
                return false;
            }
            if (action == "abort-token-requests" && (cfg.vllm.abort_request_ids.empty()
                || std::any_of(cfg.vllm.abort_request_ids.begin(), cfg.vllm.abort_request_ids.end(),
                    [](const std::string& request_id) { return request_id.empty(); })))
            {
                boost::nowide::cerr << "vLLM server abort-token-requests には空でない request ID を --vllm-server-abort-request-ids で指定します。\n";
                return false;
            }
            if (action == "abort-token-requests" && cfg.llm.api_path == "/abort_requests"
                && !cfg.backend_connection.api_key.empty())
            {
                boost::nowide::cerr << "vLLM tokens-only /abort_requests alias does not accept --api-key.\n";
                return false;
            }
            if (action == "abort-token-requests" && !cfg.llm.api_path.empty()
                && cfg.llm.api_path != "/inference/v1/abort_requests" && cfg.llm.api_path != "/abort_requests")
            {
                boost::nowide::cerr << "vLLM abort-token-requests の --http-path は /inference/v1/abort_requests または tokens-only alias /abort_requests です。\n";
                return false;
            }
            return true;
        }
    }

    ParseResult ConfigureServerCommand(std::string_view action, Config& cfg,
        const boost::program_options::variables_map& vm)
    {
        if (action == "start")
        {
            if (cfg.proc.server_executable_file.empty())
            {
                boost::nowide::cerr << "server start には --executable が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.command_mode = CommandMode::kCreateProcess;
            return ParseResult::kSuccess;
        }
        if (action == "stop")
        {
            if (cfg.proc.server_executable_file.empty())
            {
                boost::nowide::cerr << "server stop には --executable が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.command_mode = CommandMode::kTerminateProcess;
            return ParseResult::kSuccess;
        }
        if (action == "shutdown" && vm.contains("backend") && vm.at("backend").as<std::string>() == "koboldcpp")
        {
            if (!cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                || !cfg.http_headers.empty())
            {
                boost::nowide::cerr << "KoboldCpp server shutdown does not accept a request body, content type, or extra headers.\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "koboldcpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
            cfg.llm.api_method = "POST";
            cfg.llm.api_path = "/api/extra/shutdown";
            cfg.llm.model_action = "server-shutdown";
            cfg.command_mode = CommandMode::kManageKcServerFeature;
            return ParseResult::kSuccess;
        }
        if (action == "slots" && vm.contains("backend") && vm.at("backend").as<std::string>() == "llama-cpp")
        {
            cfg.llm.backend_name = "llama-cpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kGetLlamaCppSlots;
            return ParseResult::kSuccess;
        }
        if (action == "metrics" && vm.contains("backend") && vm.at("backend").as<std::string>() == "llama-cpp")
        {
            cfg.llm.backend_name = "llama-cpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kGetLlamaCppMetrics;
            return ParseResult::kSuccess;
        }
        if (action == "properties" && vm.contains("backend") && vm.at("backend").as<std::string>() == "llama-cpp")
        {
            cfg.llm.backend_name = "llama-cpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kGetLlamaCppProperties;
            return ParseResult::kSuccess;
        }

        const bool is_vllm_action{ action == "version" || action == "load" || action == "metrics"
            || action == "kv-event-sources" || action == "tokenizer-info" || action == "info" || action == "pause"
            || action == "resume" || action == "is-paused" || action == "weight-info" || action == "world-size"
            || action == "is-sleeping" || action == "sleep" || action == "wake-up" || action == "release-kv-cache"
            || action == "reset-prefix-cache" || action == "reset-mm-cache" || action == "reset-encoder-cache"
            || action == "checkpoint-prepare" || action == "checkpoint-status" || action == "checkpoint-restore"
            || action == "ping" || action == "invocations" || action == "scale-elastic-ep" || action == "is-scaling-elastic-ep"
            || action == "fault-tolerance-apply" || action == "fault-tolerance-status" || action == "start-profile"
            || action == "stop-profile" || action == "weight-checker" || action == "init-weight-transfer"
            || action == "start-weight-update" || action == "start-draft-weight-update" || action == "update-weights"
            || action == "finish-weight-update" || action == "set-weight-version" || action == "shutdown-weight-transfer"
            || action == "abort-requests" || action == "abort-token-requests" || action == "collective-rpc" };
        if (is_vllm_action && vm.contains("backend") && vm.at("backend").as<std::string>() == "vllm")
        {
            if (action == "abort-token-requests")
            {
                const auto path_option{ vm.find("http-path") };
                if (path_option != vm.end() && path_option->second.defaulted()) cfg.llm.api_path = "/inference/v1/abort_requests";
            }
            if (!ValidateVllmServerActionOptions(action, cfg)) return ParseResult::kProgramOptionsError;
            cfg.llm.backend_name = "vllm";
            cfg.llm.model_action = action;
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kExecuteVllmServerAction;
            return ParseResult::kSuccess;
        }

        boost::nowide::cerr << "server の操作は start、stop、llama-cpp の slots|metrics|properties、または vLLM の version、load、metrics、kv-event-sources、tokenizer-info、info、ping、invocations、scale-elastic-ep、is-scaling-elastic-ep、fault-tolerance-apply、fault-tolerance-status、pause、resume、is-paused、weight-info、weight-checker、world-size、is-sleeping、sleep、wake-up、release-kv-cache、reset-prefix-cache、reset-mm-cache、reset-encoder-cache、checkpoint-prepare、checkpoint-status、checkpoint-restore、start-profile、stop-profile、init-weight-transfer、start-weight-update、start-draft-weight-update、update-weights、finish-weight-update、set-weight-version、shutdown-weight-transfer、abort-requests、abort-token-requests、collective-rpc です。\n";
        return ParseResult::kProgramOptionsError;
    }
}
