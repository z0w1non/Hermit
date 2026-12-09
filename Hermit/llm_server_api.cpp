#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "http.hpp"
#include "llm_api.hpp"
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
                if (action == "abort-token-requests")
                {
                    return cfg.llm.api_path == "/abort_requests" ? "/abort_requests" : "/inference/v1/abort_requests";
                }
                if (action == "pause")
                {
                    return cfg.vllm.pause_mode == "abort" ? "/pause?mode=abort"
                        : cfg.vllm.pause_mode == "wait" ? "/pause?mode=wait" : "/pause?mode=keep";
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
                    std::pair{ std::string_view{ "info" }, std::string_view{ "/server_info?config_format=json" } },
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

            void ApplyApiHeaders(const Config& cfg, public_api::HttpRequestData& request)
            {
                try
                {
                    public_api::AddHttpHeaders(cfg.http_headers, request);
                }
                catch (const std::invalid_argument& error)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{ error.what() });
                }
            }

            bool IsVllmApiKeyProtectedRoute(std::string_view target)
            {
                constexpr std::array<std::string_view, 4> kGuardedPrefixes{ "/v1", "/v2", "/inference", "/cohere" };
                return std::any_of(kGuardedPrefixes.begin(), kGuardedPrefixes.end(), [target](std::string_view prefix)
                {
                    return target.starts_with(prefix);
                });
            }

            bool IsJsonInteger(const nlohmann::json& value)
            {
                return value.is_number_integer() || value.is_number_unsigned();
            }

            std::vector<std::int64_t> GetVllmOmniStageIds(const Config& cfg)
            {
                const nlohmann::json request_body = nlohmann::json::parse(cfg.llm.api_options);
                const std::size_t expected_size{ cfg.llm.model_action == "omni-sleep" ? 2U : 1U };
                if (!request_body.is_object() || request_body.size() != expected_size || !request_body.contains("stage_ids")
                    || !request_body.at("stage_ids").is_array() || request_body.at("stage_ids").empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni control request must contain stage_ids and only the fields supported by the selected action" });
                }
                if (cfg.llm.model_action == "omni-sleep"
                    && (!request_body.contains("level") || !IsJsonInteger(request_body.at("level"))
                        || (request_body.at("level") != 1 && request_body.at("level") != 2)))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni sleep level must be integer 1 or 2" });
                }
                std::vector<std::int64_t> stage_ids;
                for (const nlohmann::json& value : request_body.at("stage_ids"))
                {
                    if (value.is_number_unsigned())
                    {
                        const std::uint64_t stage_id{ value.get<std::uint64_t>() };
                        if (stage_id > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "vLLM-Omni stage IDs must be non-negative 32-bit integers" });
                        }
                        stage_ids.push_back(static_cast<std::int64_t>(stage_id));
                    }
                    else if (value.is_number_integer() && value.get<std::int64_t>() >= 0
                        && value.get<std::int64_t>() <= std::numeric_limits<int>::max())
                    {
                        stage_ids.push_back(value.get<std::int64_t>());
                    }
                    else
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni stage IDs must be non-negative 32-bit integers" });
                    }
                }
                return stage_ids;
            }

            void ValidateVllmOmniAcks(const Config& cfg, const std::string& response_body,
                const std::vector<std::int64_t>& requested_stage_ids)
            {
                const nlohmann::json response_json = nlohmann::json::parse(response_body);
                if (!response_json.is_array() || response_json.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni control response must be a non-empty array of ACK objects" });
                }
                std::vector<std::int64_t> acknowledged_stage_ids;
                for (const nlohmann::json& ack : response_json)
                {
                    if (!ack.is_object() || !ack.contains("task_id") || !ack.at("task_id").is_string()
                        || ack.at("task_id").get_ref<const std::string&>().empty() || !ack.contains("status")
                        || ack.at("status") != "SUCCESS" || !ack.contains("stage_id") || !IsJsonInteger(ack.at("stage_id"))
                        || !ack.contains("rank") || !IsJsonInteger(ack.at("rank")) || !ack.contains("freed_bytes")
                        || !IsJsonInteger(ack.at("freed_bytes")) || !ack.contains("metadata") || !ack.at("metadata").is_object())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni ACK must contain task_id, SUCCESS status, integer stage_id/rank/freed_bytes, and metadata object" });
                    }
                    const auto is_nonnegative_int64{ [](const nlohmann::json& value)
                    {
                        if (value.is_number_unsigned())
                            return value.get<std::uint64_t>() <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
                        return value.is_number_integer() && value.get<std::int64_t>() >= 0;
                    } };
                    if (!is_nonnegative_int64(ack.at("stage_id")) || !is_nonnegative_int64(ack.at("rank"))
                        || !is_nonnegative_int64(ack.at("freed_bytes")))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni ACK stage_id, rank, and freed_bytes must be non-negative signed integers" });
                    }
                    const std::int64_t stage_id{ ack.at("stage_id").get<std::int64_t>() };
                    if (std::find(requested_stage_ids.begin(), requested_stage_ids.end(), stage_id) == requested_stage_ids.end())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni ACK stage_id must be requested" });
                    }
                    acknowledged_stage_ids.push_back(stage_id);
                }
                for (const std::int64_t requested_stage_id : requested_stage_ids)
                {
                    if (std::find(acknowledged_stage_ids.begin(), acknowledged_stage_ids.end(), requested_stage_id) == acknowledged_stage_ids.end())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni ACK response must include each requested stage" });
                    }
                }
                if (cfg.llm.model_action != "omni-sleep" && cfg.llm.model_action != "omni-wake-up")
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni ACK validation requires an Omni sleep or wake-up action" });
                }
            }

        }

        std::string CheckVllmHealth(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const std::string_view default_target{ cfg.llm.model_action == "check" ? "/health"
                : cfg.llm.model_action == "ready" ? "/health_generate" : std::string_view{} };
            if (default_target.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM health action must be check or ready" });
            }
            if (cfg.vllm.health_timeout_s && cfg.llm.model_action != "ready")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM health timeout can only be used with the readiness action" });
            }
            boost::urls::url target{ default_target };
            if (cfg.vllm.health_timeout_s)
            {
                if (!std::isfinite(*cfg.vllm.health_timeout_s) || *cfg.vllm.health_timeout_s <= 0.0)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM health timeout must be a finite number greater than zero" });
                }
                UrlParamsSetter{ target }("timeout_s", *cfg.vllm.health_timeout_s);
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            ApplyApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            if (cfg.llm.model_action == "ready" && response.status_code == 503)
            {
                std::string description{ "vLLM generation readiness probe returned HTTP 503" };
                try
                {
                    const nlohmann::json body = nlohmann::json::parse(response.body);
                    if (body.is_object())
                    {
                        if (body.contains("reason") && body.at("reason").is_string())
                            description += " (" + body.at("reason").get<std::string>() + ")";
                        if (body.contains("message") && body.at("message").is_string())
                            description += ": " + body.at("message").get<std::string>();
                        else if (body.contains("error") && body.at("error").is_string())
                            description += ": " + body.at("error").get<std::string>();
                    }
                }
                catch (const nlohmann::json::exception&)
                {
                    // Keep the HTTP failure even when a frontend returns a non-JSON body.
                }
                hermit::ThrowException(HttpStatusException{}
                    << error_info::http::response::Status{ response.status_code }
                    << error_info::http::response::Reason{ std::to_string(response.status_code) }
                    << error_info::Description{ std::move(description) });
            }
            public_api::EnsureSuccess(response);
            return response.body;
        }

        std::string CheckLlamaCppHealth(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.llm.api_path == "/v1/health" ? "/v1/health" : "/health",
                {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            ApplyApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("status") || response_json.at("status") != "ok")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp health response must contain status=ok" });
            }
            return response.body;
        }

        std::string CheckOllamaHealth(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const bool use_head{ cfg.llm.api_method == "HEAD" };
            if (!cfg.llm.api_method.empty() && cfg.llm.api_method != "GET" && !use_head)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama health check HTTP method must be GET or HEAD" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/", {}, std::move(options)) };
            request.method = use_head ? public_api::HttpMethod::kHead : public_api::HttpMethod::kGet;
            ApplyApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (use_head)
            {
                if (!response.body.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama HEAD health response must have an empty body" });
                }
                return {};
            }
            if (response.body != "Ollama is running")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama health response must be 'Ollama is running'" });
            }
            return response.body;
        }

        std::string CheckKcHealth(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/ping", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            ApplyApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }

        static void ValidateVllmServerActionResponse(const Config& cfg, const public_api::HttpResponseData& response,
            const nlohmann::json& fault_tolerance_options, const nlohmann::json& weight_transfer_options,
            std::string_view weight_checker_action)
        {
            if (cfg.llm.model_action == "checkpoint-status")
            {
                if (response.status_code != 200 && response.status_code != 500 && response.status_code != 503)
                    public_api::EnsureSuccess(response);
            }
            else
            {
                public_api::EnsureSuccess(response);
            }
            if (cfg.llm.model_action == "fault-tolerance-apply" && response.status_code != 202)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM fault-tolerance apply response must use HTTP 202 Accepted" });
            }
            if (cfg.llm.model_action == "run")
            {
                try
                {
                    const nlohmann::json response_json = nlohmann::json::parse(response.body);
                    if (!response_json.is_object())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni /v1/run response must be a JSON object" });
                    }
                }
                catch (const nlohmann::json::exception&)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni /v1/run response must be a JSON object" });
                }
            }

            if (cfg.llm.model_action == "version")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("version")
                    || !response_json.at("version").is_string() || response_json.at("version").get_ref<const std::string&>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM version response must contain a non-empty string version" });
                }
            }
            else if (cfg.llm.model_action == "load")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("server_load")
                    || (!response_json.at("server_load").is_number_unsigned()
                        && (!response_json.at("server_load").is_number_integer()
                            || response_json.at("server_load").get<std::int64_t>() < 0)))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM load response must contain a non-negative integer server_load" });
                }
            }
            else if (cfg.llm.model_action == "metrics" && (response.body.empty() || response.body.find("# HELP ") == std::string::npos
                || response.body.find("# TYPE ") == std::string::npos))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM metrics response must contain Prometheus HELP and TYPE records" });
            }
            else if (cfg.llm.model_action == "tokenizer-info")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM tokenizer info response must be a JSON object" });
                }
            }
            else if (cfg.llm.model_action == "kv-event-sources")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object()
                    || !std::all_of(response_json.begin(), response_json.end(), [](const auto& source_entry)
                        { return source_entry.is_object(); }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM KV event sources response must map data-parallel ranks to configuration objects" });
                }
            }
            else if (cfg.llm.model_action == "info")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("vllm_config")
                    || !response_json.contains("vllm_env") || !response_json.at("vllm_env").is_object()
                    || !response_json.contains("system_env") || !response_json.at("system_env").is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM server info response must contain vllm_config, vllm_env, and system_env" });
                }
            }
            else if (cfg.llm.model_action == "pause" || cfg.llm.model_action == "resume")
            {
                const std::string expected_status{ cfg.llm.model_action == "pause" ? "paused" : "resumed" };
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || response_json.value("status", std::string{}) != expected_status)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM server control response status must be " + expected_status });
                }
            }
            else if (cfg.llm.model_action == "is-paused")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("is_paused")
                    || !response_json.at("is_paused").is_boolean())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM pause status response must contain a boolean is_paused" });
                }
            }
            else if (cfg.llm.model_action == "weight-info")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM weight info response must be a JSON object" });
                }
            }
            else if (cfg.llm.model_action == "world-size")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("world_size"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM world size response must contain a positive integer world_size" });
                }
                const nlohmann::json& world_size_value{ response_json.at("world_size") };
                const bool has_positive_world_size{ world_size_value.is_number_unsigned()
                    ? world_size_value.get<std::uint64_t>() > 0
                    : world_size_value.is_number_integer() && world_size_value.get<std::int64_t>() > 0 };
                if (!has_positive_world_size)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM world size response must contain a positive integer world_size" });
                }
            }
            else if (cfg.llm.model_action == "is-sleeping")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("is_sleeping")
                    || !response_json.at("is_sleeping").is_boolean())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM sleep status response must contain a boolean is_sleeping" });
                }
            }
            else if (cfg.llm.model_action == "sleep")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || response_json.value("status", std::string{}) != "sleeping"
                    || !response_json.contains("level") || !response_json.at("level").is_number_integer()
                    || response_json.at("level").get<int>() != cfg.vllm.sleep_level)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM sleep response must contain status sleeping and the requested level" });
                }
            }
            else if (cfg.llm.model_action == "wake-up")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("status") || !response_json.at("status").is_string()
                    || (response_json.at("status") != "awake" && response_json.at("status") != "sleeping")
                    || !response_json.contains("tags") || (!response_json.at("tags").is_null() && !response_json.at("tags").is_array()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM wake-up response must contain status awake or sleeping and optional tags" });
                }
                if (response_json.at("tags").is_array()
                    && std::any_of(response_json.at("tags").begin(), response_json.at("tags").end(),
                        [](const nlohmann::json& tag) { return !tag.is_string(); }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM wake-up response tags must contain strings" });
                }
            }
            else if (cfg.llm.model_action == "release-kv-cache")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || response_json.value("status", std::string{}) != "kv_cache_released")
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM KV cache release response status must be kv_cache_released" });
                }
            }
            else if (cfg.llm.model_action == "reset-prefix-cache")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("success")
                    || !response_json.at("success").is_boolean() || !response_json.at("success").get<bool>())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM prefix cache reset response must contain success=true" });
                }
            }
            else if (cfg.llm.model_action == "checkpoint-prepare" || cfg.llm.model_action == "checkpoint-status"
                || cfg.llm.model_action == "checkpoint-restore")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("state") || !response_json.at("state").is_string()
                    || (response_json.contains("error") && !response_json.at("error").is_string()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM checkpoint response must contain a string state and an optional string error" });
                }
            }
            else if (cfg.llm.model_action == "ping")
            {
                if (!response.body.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM SageMaker ping response must be empty" });
                }
            }
            else if (cfg.llm.model_action == "invocations")
            {
                if (response.body.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM SageMaker invocations response must not be empty" });
                }
            }
            else if (cfg.llm.model_action == "scale-elastic-ep")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("message") || !response_json.at("message").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM elastic EP scale response must contain a string message" });
                }
            }
            else if (cfg.llm.model_action == "is-scaling-elastic-ep")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("is_scaling_elastic_ep")
                    || !response_json.at("is_scaling_elastic_ep").is_boolean()
                    || !response_json.contains("phase") || !response_json.at("phase").is_string()
                    || !response_json.contains("epoch") || (!response_json.at("epoch").is_null()
                        && !response_json.at("epoch").is_number_integer())
                    || !response_json.contains("error") || (!response_json.at("error").is_null()
                        && !response_json.at("error").is_string())
                    || !response_json.contains("requested_data_parallel_size")
                    || (!response_json.at("requested_data_parallel_size").is_null()
                        && !response_json.at("requested_data_parallel_size").is_number_integer()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM elastic EP status response must contain scaling state and phase metadata" });
                }
            }
            else if (cfg.llm.model_action == "fault-tolerance-apply")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("message") || !response_json.at("message").is_string()
                    || !response_json.contains("request_id") || response_json.at("request_id") != fault_tolerance_options.at("request_id"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM fault-tolerance apply response must acknowledge the request_id with a message" });
                }
            }
            else if (cfg.llm.model_action == "fault-tolerance-status")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                const bool valid_status{ response_json.is_object() && response_json.contains("schema_version")
                    && response_json.at("schema_version") == 1 && response_json.contains("total_engines")
                    && (response_json.at("total_engines").is_number_unsigned()
                        || (response_json.at("total_engines").is_number_integer()
                            && response_json.at("total_engines").get<std::int64_t>() >= 0))
                    && response_json.contains("engines")
                    && response_json.at("engines").is_array()
                    && std::all_of(response_json.at("engines").begin(), response_json.at("engines").end(), [](const nlohmann::json& engine_status)
                    {
                        return engine_status.is_object() && engine_status.contains("id") && engine_status.at("id").is_number_integer()
                            && engine_status.contains("status") && engine_status.at("status").is_string();
                    }) };
                if (!valid_status)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM fault-tolerance status response must contain schema_version=1, total_engines, and engine id/status records" });
                }
            }
            else if (cfg.llm.model_action == "weight-checker")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                const bool valid_response{ weight_checker_action == "checksum"
                    ? response_json.is_object() && response_json.contains("checksums") && response_json.at("checksums").is_object()
                        && std::all_of(response_json.at("checksums").begin(), response_json.at("checksums").end(), [](const nlohmann::json& digest_value)
                        {
                            if (!digest_value.is_string()) return false;
                            const std::string& digest{ digest_value.get_ref<const std::string&>() };
                            return digest.size() == 64 && std::all_of(digest.begin(), digest.end(), [](unsigned char character)
                                { return std::isxdigit(character) != 0; });
                        })
                    : weight_checker_action == "reset"
                        ? response_json.is_object() && response_json.value("status", std::string{}) == "reset"
                    : response_json.is_object() && response_json.contains("match") && response_json.at("match").is_boolean()
                        && response_json.contains("mismatches") && response_json.at("mismatches").is_array()
                        && std::all_of(response_json.at("mismatches").begin(), response_json.at("mismatches").end(),
                            [](const nlohmann::json& key) { return key.is_string(); })
                        && response_json.at("match").get<bool>() == response_json.at("mismatches").empty() };
                if (!valid_response)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM weight checker response does not match the requested checksum, reset, or compare contract" });
                }
            }
            else if (cfg.llm.model_action == "set-weight-version")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("success")
                    || response_json.at("success") != true || !response_json.contains("new_version")
                    || !response_json.at("new_version").is_string()
                    || response_json.at("new_version") != weight_transfer_options.at("new_version"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM weight version response must confirm the requested new_version" });
                }
            }
            else if (cfg.llm.model_action == "collective-rpc" && !response.body.empty())
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("results") || !response_json.at("results").is_array())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM collective RPC response must contain an array of worker results" });
                }
            }
        }

        std::string ExecuteVllmServerAction(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const bool is_vllm_omni_control{ cfg.llm.model_action == "omni-sleep" || cfg.llm.model_action == "omni-wake-up" };
            const std::vector<std::int64_t> omni_stage_ids{ is_vllm_omni_control ? GetVllmOmniStageIds(cfg) : std::vector<std::int64_t>{} };
            if (cfg.llm.model_action == "run")
            {
                const nlohmann::json run_options = nlohmann::json::parse(cfg.llm.api_options);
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
                weight_transfer_options = nlohmann::json::parse(cfg.vllm.weight_transfer_options);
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
                profile_options = nlohmann::json::parse(cfg.vllm.profile_options);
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
                collective_rpc_options = nlohmann::json::parse(cfg.vllm.collective_rpc_options);
                const bool valid_args{ collective_rpc_options.is_object() && collective_rpc_options.contains("args")
                    && collective_rpc_options.at("args").is_array()
                    && std::all_of(collective_rpc_options.at("args").begin(), collective_rpc_options.at("args").end(),
                        [](const nlohmann::json& value) { return value.is_string(); }) };
                const bool valid_kwargs{ collective_rpc_options.is_object() && collective_rpc_options.contains("kwargs")
                    && collective_rpc_options.at("kwargs").is_object()
                    && std::all_of(collective_rpc_options.at("kwargs").begin(), collective_rpc_options.at("kwargs").end(),
                        [](const nlohmann::json& value) { return value.is_string(); }) };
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
                        "vLLM collective RPC options must contain a non-empty method, string args/kwargs, and non-negative timeout" });
                }
            }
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
                invocation_options = nlohmann::json::parse(cfg.llm.api_options);
                if (!invocation_options.is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM SageMaker invocations request body must be a JSON object" });
                }
            }
            nlohmann::json fault_tolerance_options;
            if (cfg.llm.model_action == "fault-tolerance-apply")
            {
                fault_tolerance_options = nlohmann::json::parse(cfg.llm.api_options);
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
                elastic_ep_options = nlohmann::json::parse(cfg.vllm.elastic_ep_options);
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
                weight_checker_options = nlohmann::json::parse(cfg.vllm.weight_checker_options);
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
                                return digest.size() == 64 && std::all_of(digest.begin(), digest.end(), [](unsigned char character)
                                    { return std::isxdigit(character) != 0; });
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
                request.body = nlohmann::json::parse(cfg.llm.api_options).dump();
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
            ApplyApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            ValidateVllmServerActionResponse(cfg, response, fault_tolerance_options, weight_transfer_options, weight_checker_action);
            if (is_vllm_omni_control) ValidateVllmOmniAcks(cfg, response.body, omni_stage_ids);
            return response.body;
        }


    } // namespace llm
} // namespace hermit
