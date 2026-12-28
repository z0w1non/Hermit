#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options.hpp>
#include <nlohmann/json.hpp>

#include "command_line_server_internal.hpp"
#include "config.hpp"

namespace hermit::command_line::internal
{
    namespace
    {
        bool ValidateVllmServerActionOptions(std::string_view action, const Config& cfg)
        {
            if (action == "info" && cfg.vllm.server_info_format != "text" && cfg.vllm.server_info_format != "json")
            {
                boost::nowide::cerr << "--vllm-server-info-format は text または json です。\n";
                return false;
            }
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
            if (action == "run")
            {
                nlohmann::json body;
                try { body = nlohmann::json::parse(cfg.llm.api_options); }
                catch (const nlohmann::json::exception&)
                {
                    boost::nowide::cerr << "vLLM server run には --request-json で有効な JSON object を指定してください。\n";
                    return false;
                }
                const bool valid_replica_id{ !body.is_object() || !body.contains("replica_id")
                    || body.at("replica_id").is_number_unsigned()
                    || (body.at("replica_id").is_number_integer() && !body.at("replica_id").is_number_unsigned()
                        && body.at("replica_id").get<std::int64_t>() >= 0) };
                if (!body.is_object() || !body.contains("stage_input") || !body.at("stage_input").is_object() || !valid_replica_id)
                {
                    boost::nowide::cerr << "vLLM server run の --request-json は object の stage_input と任意の非負整数 replica_id を含めます。\n";
                    return false;
                }
            }
            if (action == "omni-sleep" || action == "omni-wake-up")
            {
                nlohmann::json body;
                try { body = nlohmann::json::parse(cfg.llm.api_options); }
                catch (const nlohmann::json::exception&)
                {
                    boost::nowide::cerr << "vLLM-Omni server control には --request-json で有効な JSON object を指定してください。\n";
                    return false;
                }
                const bool valid_stages{ body.is_object() && body.size() == (action == "omni-sleep" ? 2U : 1U)
                    && body.contains("stage_ids") && body.at("stage_ids").is_array() && !body.at("stage_ids").empty()
                    && std::all_of(body.at("stage_ids").begin(), body.at("stage_ids").end(), [](const nlohmann::json& stage_id)
                    {
                        if (stage_id.is_number_unsigned())
                            return stage_id.get<std::uint64_t>() <= static_cast<std::uint64_t>(std::numeric_limits<int>::max());
                        return stage_id.is_number_integer() && stage_id.get<std::int64_t>() >= 0
                            && stage_id.get<std::int64_t>() <= std::numeric_limits<int>::max();
                    }) };
                const bool valid_level{ action != "omni-sleep" || (body.contains("level")
                    && (body.at("level").is_number_integer() || body.at("level").is_number_unsigned())
                    && (body.at("level") == 1 || body.at("level") == 2)) };
                if (!valid_stages || !valid_level)
                {
                    boost::nowide::cerr << (action == "omni-sleep"
                        ? "vLLM-Omni omni-sleep の --request-json は stage_ids の非空整数配列と level 1 または 2 のみを含めます。\n"
                        : "vLLM-Omni omni-wake-up の --request-json は stage_ids の非空整数配列のみを含めます。\n");
                    return false;
                }
            }
            if (action != "invocations" && action != "run" && action != "fault-tolerance-apply"
                && action != "omni-sleep" && action != "omni-wake-up" && !cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "--request-json はこの vLLM server action では使用できません。\n";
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
        if ((action == "task-output" || action == "task-stop" || action == "task-create" || action == "task-events") && vm.contains("backend") && vm.at("backend").as<std::string>() == "llama-cpp")
        {
            if (cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
            {
                boost::nowide::cerr << "llama.cpp task operations require a JSON request.\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "llama-cpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.command_mode = action == "task-events" ? CommandMode::kStreamLlamaCppTaskEvents
                : action == "task-output" ? CommandMode::kGetLlamaCppTaskOutput
                : action == "task-stop" ? CommandMode::kStopLlamaCppTask : CommandMode::kCreateLlamaCppTask;
            return ParseResult::kSuccess;
        }
        if ((action == "storage-settings-get" || action == "storage-settings-set")
            && vm.contains("backend") && vm.at("backend").as<std::string>() == "llama-cpp")
        {
            const bool write{ action == "storage-settings-set" };
            if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                || (write ? !nlohmann::json::parse(cfg.llm.api_options, nullptr, false).is_object() : !cfg.llm.api_options.empty()))
            {
                boost::nowide::cerr << "llama.cpp storage settings requires a JSON object for set and no body for get.\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "llama-cpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.llm.model_action = write ? "set" : "get";
            cfg.command_mode = CommandMode::kLlamaCppStorageSettings;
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
        if (action == "tools-call" && vm.contains("backend") && vm.at("backend").as<std::string>() == "llama-cpp")
        {
            if (cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
            {
                boost::nowide::cerr << "llama.cpp tools-call requires a JSON request.\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "llama-cpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kCallLlamaCppTool;
            return ParseResult::kSuccess;
        }
        if (action == "tools-list" && vm.contains("backend") && vm.at("backend").as<std::string>() == "llama-cpp")
        {
            if (!cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
            {
                boost::nowide::cerr << "llama.cpp tools-list does not accept a request body.\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "llama-cpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kListLlamaCppTools;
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
        if (action == "properties" && vm.contains("backend") && vm.at("backend").as<std::string>() == "koboldcpp")
        {
            if (!cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
            {
                boost::nowide::cerr << "KoboldCpp server properties does not accept a request body or content type.\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "koboldcpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kGetKcProperties;
            return ParseResult::kSuccess;
        }

        const bool is_vllm_action{ action == "version" || action == "load" || action == "metrics"
            || action == "kv-event-sources" || action == "tokenizer-info" || action == "info" || action == "pause"
            || action == "resume" || action == "is-paused" || action == "weight-info" || action == "world-size"
            || action == "is-sleeping" || action == "sleep" || action == "wake-up" || action == "omni-sleep" || action == "omni-wake-up" || action == "release-kv-cache"
            || action == "reset-prefix-cache" || action == "reset-mm-cache" || action == "reset-encoder-cache"
            || action == "checkpoint-prepare" || action == "checkpoint-status" || action == "checkpoint-restore"
            || action == "ping" || action == "invocations" || action == "run" || action == "scale-elastic-ep" || action == "is-scaling-elastic-ep"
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

        boost::nowide::cerr << "server の操作は llama-cpp の slots|metrics|properties|storage-settings-get|storage-settings-set|task-create|task-output|task-stop、または vLLM の version、load、metrics、kv-event-sources、tokenizer-info、info、ping、invocations、run、scale-elastic-ep、is-scaling-elastic-ep、fault-tolerance-apply、fault-tolerance-status、pause、resume、is-paused、weight-info、weight-checker、world-size、is-sleeping、sleep、wake-up、omni-sleep、omni-wake-up、release-kv-cache、reset-prefix-cache、reset-mm-cache、reset-encoder-cache、checkpoint-prepare、checkpoint-status、checkpoint-restore、start-profile、stop-profile、init-weight-transfer、start-weight-update、start-draft-weight-update、update-weights、finish-weight-update、set-weight-version、shutdown-weight-transfer、abort-requests、abort-token-requests、collective-rpc です。\n";
        return ParseResult::kProgramOptionsError;
    }
}
