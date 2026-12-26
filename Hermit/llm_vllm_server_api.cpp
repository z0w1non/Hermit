#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/url/grammar/hexdig_chars.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "json_object_keys_internal.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_server_internal.hpp"
#include "llm_vllm_server_validation_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {
            std::string GetVllmServerActionTarget(const Config& cfg)
            {
                const std::string& action{ cfg.llm.model_action };
                if (action == "info") return "/server_info?config_format=" + cfg.vllm.server_info_format;
                if (action == "abort-token-requests")
                {
                    return cfg.llm.api_path == "/abort_requests" ? "/abort_requests" : "/inference/v1/abort_requests";
                }
                if (action == "pause")
                {
                    return "/pause?mode=" + cfg.vllm.pause_mode + "&clear_cache="
                        + (cfg.vllm.pause_clear_cache ? "true" : "false");
                }
                if (action == "world-size")
                {
                    return cfg.vllm.world_size_include_dp ? "/get_world_size?include_dp=true" : "/get_world_size?include_dp=false";
                }
                if (action == "sleep")
                {
                    return "/sleep?level=" + std::to_string(cfg.vllm.sleep_level) + "&mode=" + cfg.vllm.sleep_mode
                        + "&reset_connector=" + (cfg.vllm.sleep_reset_connector ? "true" : "false");
                }
                if (action == "omni-sleep") return "/v1/omni/sleep";
                if (action == "omni-wake-up") return "/v1/omni/wakeup";
                if (action == "release-kv-cache")
                {
                    return std::string{ "/release_kv_cache_memory?reset_connector=" }
                        + (cfg.vllm.sleep_reset_connector ? "true" : "false");
                }
                if (action == "reset-prefix-cache")
                {
                    return std::string{ "/reset_prefix_cache?reset_running_requests=" }
                        + (cfg.vllm.reset_running_requests ? "true" : "false") + "&reset_external="
                        + (cfg.vllm.reset_external_cache ? "true" : "false");
                }
                if (action == "checkpoint-prepare")
                {
                    return "/checkpoint/prepare?mode=" + cfg.vllm.checkpoint_mode;
                }

                constexpr std::array kStaticTargets{
                    std::pair{ std::string_view{ "version" }, std::string_view{ "/version" } },
                    std::pair{ std::string_view{ "load" }, std::string_view{ "/load" } },
                    std::pair{ std::string_view{ "metrics" }, std::string_view{ "/metrics" } },
                    std::pair{ std::string_view{ "kv-event-sources" }, std::string_view{ "/kv_event_sources" } },
                    std::pair{ std::string_view{ "tokenizer-info" }, std::string_view{ "/tokenizer_info" } },
                    std::pair{ std::string_view{ "resume" }, std::string_view{ "/resume" } },
                    std::pair{ std::string_view{ "is-paused" }, std::string_view{ "/is_paused" } },
                    std::pair{ std::string_view{ "weight-info" }, std::string_view{ "/weight_info" } },
                    std::pair{ std::string_view{ "is-sleeping" }, std::string_view{ "/is_sleeping" } },
                    std::pair{ std::string_view{ "wake-up" }, std::string_view{ "/wake_up" } },
                    std::pair{ std::string_view{ "reset-mm-cache" }, std::string_view{ "/reset_mm_cache" } },
                    std::pair{ std::string_view{ "reset-encoder-cache" }, std::string_view{ "/reset_encoder_cache" } },
                    std::pair{ std::string_view{ "checkpoint-status" }, std::string_view{ "/checkpoint/status" } },
                    std::pair{ std::string_view{ "checkpoint-restore" }, std::string_view{ "/checkpoint/restore" } },
                    std::pair{ std::string_view{ "ping" }, std::string_view{ "/ping" } },
                    std::pair{ std::string_view{ "invocations" }, std::string_view{ "/invocations" } },
                    std::pair{ std::string_view{ "run" }, std::string_view{ "/v1/run" } },
                    std::pair{ std::string_view{ "scale-elastic-ep" }, std::string_view{ "/scale_elastic_ep" } },
                    std::pair{ std::string_view{ "is-scaling-elastic-ep" }, std::string_view{ "/is_scaling_elastic_ep" } },
                    std::pair{ std::string_view{ "fault-tolerance-apply" }, std::string_view{ "/v1/fault_tolerance/apply" } },
                    std::pair{ std::string_view{ "fault-tolerance-status" }, std::string_view{ "/v1/fault_tolerance/status" } },
                    std::pair{ std::string_view{ "weight-checker" }, std::string_view{ "/weight_checker" } },
                    std::pair{ std::string_view{ "start-profile" }, std::string_view{ "/start_profile" } },
                    std::pair{ std::string_view{ "stop-profile" }, std::string_view{ "/stop_profile" } },
                    std::pair{ std::string_view{ "init-weight-transfer" }, std::string_view{ "/init_weight_transfer_engine" } },
                    std::pair{ std::string_view{ "start-weight-update" }, std::string_view{ "/start_weight_update" } },
                    std::pair{ std::string_view{ "start-draft-weight-update" }, std::string_view{ "/start_draft_weight_update" } },
                    std::pair{ std::string_view{ "update-weights" }, std::string_view{ "/update_weights" } },
                    std::pair{ std::string_view{ "finish-weight-update" }, std::string_view{ "/finish_weight_update" } },
                    std::pair{ std::string_view{ "set-weight-version" }, std::string_view{ "/update_weight_version" } },
                    std::pair{ std::string_view{ "shutdown-weight-transfer" }, std::string_view{ "/shutdown_weight_transfer_engine" } },
                    std::pair{ std::string_view{ "abort-requests" }, std::string_view{ "/abort_requests" } },
                    std::pair{ std::string_view{ "abort-token-requests" }, std::string_view{ "/inference/v1/abort_requests" } },
                    std::pair{ std::string_view{ "collective-rpc" }, std::string_view{ "/collective_rpc" } },
                };
                const auto target{ std::find_if(kStaticTargets.begin(), kStaticTargets.end(), [&action](const auto& route)
                {
                    return route.first == action;
                }) };
                return target == kStaticTargets.end() ? std::string{} : std::string{ target->second };
            }

            bool IsVllmApiKeyProtectedRoute(std::string_view target)
            {
                constexpr std::array<std::string_view, 4> kGuardedPrefixes{ "/v1", "/v2", "/inference", "/cohere" };
                return std::any_of(kGuardedPrefixes.begin(), kGuardedPrefixes.end(), [target](std::string_view prefix)
                {
                    return target.starts_with(prefix);
                });
            }


        }

        std::string ExecuteVllmServerAction(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const bool is_vllm_omni_control{ cfg.llm.model_action == "omni-sleep" || cfg.llm.model_action == "omni-wake-up" };
            const std::vector<std::int64_t> omni_stage_ids{ is_vllm_omni_control ? detail::GetVllmOmniStageIds(cfg) : std::vector<std::int64_t>{} };
            if (cfg.llm.model_action == "run")
            {
                const nlohmann::json run_options = llm::internal::ParseGenerationJson(cfg.llm.api_options);
                const bool valid_replica_id{ !run_options.is_object() || !run_options.contains("replica_id")
                    || (run_options.at("replica_id").is_number_unsigned()
                        && run_options.at("replica_id").get<std::uint64_t>() <= static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
                    || (run_options.at("replica_id").is_number_integer() && !run_options.at("replica_id").is_number_unsigned()
                        && run_options.at("replica_id").get<std::int64_t>() >= 0
                        && run_options.at("replica_id").get<std::int64_t>() <= std::numeric_limits<int>::max()) };
                if (!run_options.is_object() || !run_options.contains("stage_input")
                    || !run_options.at("stage_input").is_object() || !valid_replica_id)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni /v1/run requires an object stage_input and an optional non-negative integer replica_id" });
                }
            }
            const bool is_weight_transfer_action{ cfg.llm.model_action == "init-weight-transfer" || cfg.llm.model_action == "start-weight-update"
                || cfg.llm.model_action == "start-draft-weight-update"
                || cfg.llm.model_action == "update-weights" || cfg.llm.model_action == "finish-weight-update"
                || cfg.llm.model_action == "set-weight-version" || cfg.llm.model_action == "shutdown-weight-transfer" };
            nlohmann::json weight_transfer_options;
            if (is_weight_transfer_action && !cfg.vllm.weight_transfer_options.empty())
            {
                weight_transfer_options = hermit::internal::ParseJsonWithUniqueKeys(cfg.vllm.weight_transfer_options);
                if (!weight_transfer_options.is_object()
                    || (cfg.llm.model_action == "init-weight-transfer"
                        && (!weight_transfer_options.contains("init_info") || !weight_transfer_options.at("init_info").is_object()))
                    || (cfg.llm.model_action == "update-weights"
                        && (!weight_transfer_options.contains("update_info") || !weight_transfer_options.at("update_info").is_object()))
                    || (cfg.llm.model_action == "set-weight-version" && (!weight_transfer_options.contains("new_version")
                        || !weight_transfer_options.at("new_version").is_string()
                        || weight_transfer_options.at("new_version").get_ref<const std::string&>().empty()))
                    || (cfg.llm.model_action == "finish-weight-update" && weight_transfer_options.contains("weight_version")
                        && (!weight_transfer_options.at("weight_version").is_string()
                            || weight_transfer_options.at("weight_version").get_ref<const std::string&>().empty())))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM weight-transfer options must be a JSON object; init requires object init_info, update requires object update_info, and finish weight_version must be a non-empty string" });
                }
            }
            else if ((cfg.llm.model_action == "init-weight-transfer" || cfg.llm.model_action == "update-weights"
                || cfg.llm.model_action == "set-weight-version")
                && cfg.vllm.weight_transfer_options.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM init-weight-transfer requires init_info, update-weights requires update_info, and set-weight-version requires new_version in --vllm-server-weight-transfer-options" });
            }
            nlohmann::json profile_options;
            if (cfg.llm.model_action == "start-profile" && !cfg.vllm.profile_options.empty())
            {
                profile_options = hermit::internal::ParseJsonWithUniqueKeys(cfg.vllm.profile_options);
                if (!profile_options.is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM profile options must be a JSON object" });
                }
            }
            nlohmann::json collective_rpc_options;
            if (cfg.llm.model_action == "collective-rpc")
            {
                if (cfg.vllm.collective_rpc_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM collective RPC requires --vllm-server-collective-rpc-options with a method" });
                }
                collective_rpc_options = hermit::internal::ParseJsonWithUniqueKeys(cfg.vllm.collective_rpc_options);
                const bool valid_args{ collective_rpc_options.is_object() && collective_rpc_options.contains("args")
                    && collective_rpc_options.at("args").is_array() };
                const bool valid_kwargs{ collective_rpc_options.is_object() && collective_rpc_options.contains("kwargs")
                    && collective_rpc_options.at("kwargs").is_object() };
                const bool valid_timeout{ !collective_rpc_options.is_object() || !collective_rpc_options.contains("timeout")
                    || collective_rpc_options.at("timeout").is_null()
                    || (collective_rpc_options.at("timeout").is_number() && collective_rpc_options.at("timeout").get<double>() >= 0) };
                if (!collective_rpc_options.is_object() || !collective_rpc_options.contains("method")
                    || !collective_rpc_options.at("method").is_string()
                    || collective_rpc_options.at("method").get_ref<const std::string&>().empty()
                    || (collective_rpc_options.contains("args") && !valid_args)
                    || (collective_rpc_options.contains("kwargs") && !valid_kwargs) || !valid_timeout)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM collective RPC options must contain a non-empty method, array args, object kwargs, and non-negative timeout" });
                }
            }
            if (cfg.llm.model_action == "info" && cfg.vllm.server_info_format != "text" && cfg.vllm.server_info_format != "json")
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid vLLM server info format" });
            if (cfg.llm.model_action == "pause" && cfg.vllm.pause_mode != "abort"
                && cfg.vllm.pause_mode != "wait" && cfg.vllm.pause_mode != "keep")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM pause mode must be abort, wait, or keep" });
            }
            if (cfg.llm.model_action == "checkpoint-prepare"
                && cfg.vllm.checkpoint_mode != "abort" && cfg.vllm.checkpoint_mode != "wait"
                && cfg.vllm.checkpoint_mode != "keep")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM checkpoint mode must be abort, wait, or keep" });
            }
            nlohmann::json invocation_options;
            if (cfg.llm.model_action == "invocations")
            {
                if (cfg.llm.api_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM SageMaker invocations requires a JSON object request body" });
                }
                invocation_options = llm::internal::ParseGenerationJson(cfg.llm.api_options);
                if (!invocation_options.is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM SageMaker invocations request body must be a JSON object" });
                }
            }
            nlohmann::json fault_tolerance_options;
            if (cfg.llm.model_action == "fault-tolerance-apply")
            {
                fault_tolerance_options = llm::internal::ParseGenerationJson(cfg.llm.api_options);
                const bool valid_instruction{ fault_tolerance_options.is_object() && fault_tolerance_options.contains("instruction")
                    && fault_tolerance_options.at("instruction").is_string()
                    && (fault_tolerance_options.at("instruction") == "retry" || fault_tolerance_options.at("instruction") == "scale_down") };
                const bool valid_params{ !fault_tolerance_options.is_object() || !fault_tolerance_options.contains("params")
                    || fault_tolerance_options.at("params").is_object() };
                const bool valid_abort{ !fault_tolerance_options.is_object() || !fault_tolerance_options.contains("params")
                    || !fault_tolerance_options.at("params").is_object() || !fault_tolerance_options.at("params").contains("abort")
                    || fault_tolerance_options.at("params").at("abort").is_boolean() };
                if (!valid_instruction || !valid_params || !valid_abort || !fault_tolerance_options.contains("request_id")
                    || !fault_tolerance_options.at("request_id").is_string()
                    || fault_tolerance_options.at("request_id").get_ref<const std::string&>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM fault-tolerance apply requires instruction retry or scale_down, a non-empty request_id, object params, and an optional boolean params.abort" });
                }
            }
            nlohmann::json elastic_ep_options;
            if (cfg.llm.model_action == "scale-elastic-ep")
            {
                if (cfg.vllm.elastic_ep_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM scale-elastic-ep requires --vllm-server-elastic-ep-options" });
                }
                elastic_ep_options = hermit::internal::ParseJsonWithUniqueKeys(cfg.vllm.elastic_ep_options);
                const auto is_positive_integer = [](const nlohmann::json& value)
                {
                    return value.is_number_unsigned() ? value.get<std::uint64_t>() > 0
                        : value.is_number_integer() && value.get<std::int64_t>() > 0;
                };
                if (!elastic_ep_options.is_object() || !elastic_ep_options.contains("new_data_parallel_size")
                    || !is_positive_integer(elastic_ep_options.at("new_data_parallel_size"))
                    || (elastic_ep_options.contains("drain_timeout")
                        && !is_positive_integer(elastic_ep_options.at("drain_timeout"))))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM scale-elastic-ep options require positive integer new_data_parallel_size and optional positive integer drain_timeout" });
                }
            }
            nlohmann::json weight_checker_options;
            std::string weight_checker_action;
            if (cfg.llm.model_action == "weight-checker")
            {
                if (cfg.vllm.weight_checker_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM weight checker requires --vllm-server-weight-checker-options" });
                }
                weight_checker_options = hermit::internal::ParseJsonWithUniqueKeys(cfg.vllm.weight_checker_options);
                if (!weight_checker_options.is_object() || !weight_checker_options.contains("action")
                    || !weight_checker_options.at("action").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM weight checker options must contain action=checksum, reset, or compare" });
                }
                weight_checker_action = weight_checker_options.at("action").get<std::string>();
                if (weight_checker_action != "checksum" && weight_checker_action != "reset" && weight_checker_action != "compare")
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM weight checker action must be checksum, reset, or compare" });
                }
                if (weight_checker_action == "compare")
                {
                    if (!weight_checker_options.contains("baseline") || !weight_checker_options.at("baseline").is_object()
                        || !std::all_of(weight_checker_options.at("baseline").begin(), weight_checker_options.at("baseline").end(),
                            [](const nlohmann::json& digest_value)
                            {
                                if (!digest_value.is_string()) return false;
                                const std::string& digest{ digest_value.get_ref<const std::string&>() };
                                return digest.size() == 64 && std::all_of(digest.begin(), digest.end(),
                                    boost::urls::grammar::hexdig_chars);
                            }))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM weight checker compare requires a baseline object mapping tensor names to 64-digit SHA-256 hex strings" });
                    }
                }
                else if (weight_checker_options.contains("baseline"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM weight checker baseline is accepted only for action=compare" });
                }
            }
            if (cfg.llm.model_action == "ping" && cfg.llm.api_method != "GET" && cfg.llm.api_method != "POST")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM ping method must be GET or POST" });
            }
            std::string target{ GetVllmServerActionTarget(cfg) };
            if (target.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Unsupported vLLM server action" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (IsVllmApiKeyProtectedRoute(target) && !cfg.backend_connection.api_key.empty())
                options.authorization = "Bearer " + cfg.backend_connection.api_key;
            if (cfg.llm.model_action == "wake-up")
                for (const std::string& tag : cfg.vllm.wake_up_tags) target += (target.find('?') == std::string::npos ? "?tags=" : "&tags=") + tag;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, {}, std::move(options)) };
            if (cfg.llm.model_action == "checkpoint-status") request.accepted_status_codes = { 500, 503 };
            const bool is_control_action{ cfg.llm.model_action == "pause" || cfg.llm.model_action == "resume"
                || cfg.llm.model_action == "sleep" || cfg.llm.model_action == "wake-up" || cfg.llm.model_action == "release-kv-cache"
                || cfg.llm.model_action == "reset-prefix-cache" || cfg.llm.model_action == "reset-mm-cache"
                || cfg.llm.model_action == "reset-encoder-cache"
                || cfg.llm.model_action == "checkpoint-prepare" || cfg.llm.model_action == "checkpoint-restore"
                || cfg.llm.model_action == "invocations" || cfg.llm.model_action == "run" || cfg.llm.model_action == "scale-elastic-ep"
                || cfg.llm.model_action == "is-scaling-elastic-ep"
                || cfg.llm.model_action == "fault-tolerance-apply"
                || cfg.llm.model_action == "weight-checker"
                || cfg.llm.model_action == "start-profile" || cfg.llm.model_action == "stop-profile"
                || is_weight_transfer_action
                || cfg.llm.model_action == "abort-requests" || cfg.llm.model_action == "abort-token-requests"
                || cfg.llm.model_action == "collective-rpc" || is_vllm_omni_control };
            request.method = is_control_action ? public_api::HttpMethod::kPost : public_api::HttpMethod::kGet;
            if (cfg.llm.model_action == "ping")
                request.method = cfg.llm.api_method == "POST" ? public_api::HttpMethod::kPost : public_api::HttpMethod::kGet;
            if (cfg.llm.model_action == "abort-requests" || cfg.llm.model_action == "abort-token-requests")
            {
                request.method = public_api::HttpMethod::kPost;
                request.body = cfg.vllm.abort_request_ids.empty() ? "{}"
                    : nlohmann::json{ { "request_ids", cfg.vllm.abort_request_ids } }.dump();
                request.headers.emplace("Content-Type", "application/json");
            }
            else if (cfg.llm.model_action == "start-profile" && !profile_options.empty())
            {
                request.body = profile_options.dump();
                request.headers.emplace("Content-Type", "application/json");
            }
            else if (is_weight_transfer_action && !weight_transfer_options.empty())
            {
                request.body = weight_transfer_options.dump();
                request.headers.emplace("Content-Type", "application/json");
            }
            else if (cfg.llm.model_action == "collective-rpc")
            {
                request.body = collective_rpc_options.dump();
                request.headers.emplace("Content-Type", "application/json");
            }
            else if (is_vllm_omni_control)
            {
                request.body = llm::internal::ParseGenerationJson(cfg.llm.api_options).dump();
                request.headers.emplace("Content-Type", "application/json");
            }
            else if (cfg.llm.model_action == "invocations")
            {
                request.body = invocation_options.dump();
                request.headers.emplace("Content-Type", "application/json");
            }
            else if (cfg.llm.model_action == "run")
            {
                request.body = cfg.llm.api_options;
                request.headers.emplace("Content-Type", "application/json");
            }
            else if (cfg.llm.model_action == "fault-tolerance-apply")
            {
                request.body = fault_tolerance_options.dump();
                request.headers.emplace("Content-Type", "application/json");
            }
            else if (cfg.llm.model_action == "scale-elastic-ep")
            {
                request.body = elastic_ep_options.dump();
                request.headers.emplace("Content-Type", "application/json");
            }
            else if (cfg.llm.model_action == "weight-checker")
            {
                request.body = weight_checker_options.dump();
                request.headers.emplace("Content-Type", "application/json");
            }
            internal::ApplyServerApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            detail::ValidateVllmServerActionResponse(cfg, response, fault_tolerance_options, weight_transfer_options, weight_checker_action);
            if (is_vllm_omni_control) detail::ValidateVllmOmniAcks(cfg, response.body, omni_stage_ids);
            return response.body;
        }


    } // namespace llm
} // namespace hermit
