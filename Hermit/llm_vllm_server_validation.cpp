#include <algorithm>
#include <cstdint>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <boost/url/grammar/hexdig_chars.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "llm_vllm_server_validation_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        namespace detail
        {
            bool IsJsonInteger(const nlohmann::json& value)
            {
                return value.is_number_integer() || value.is_number_unsigned();
            }

            std::vector<std::int64_t> GetVllmOmniStageIds(const Config& cfg)
            {
                const nlohmann::json request_body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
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
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response_body);
                // The Omni HTTP API wraps worker acknowledgements in a status envelope.
                const nlohmann::json* acks = &response_json;
                if (response_json.is_object() && response_json.contains("status")
                    && response_json.at("status") == "SUCCESS" && response_json.contains("acks"))
                {
                    acks = &response_json.at("acks");
                }
                if (!acks->is_array() || acks->empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni control response must be a non-empty array of ACK objects" });
                }
                const std::set<std::int64_t> requested(requested_stage_ids.begin(), requested_stage_ids.end());
                std::set<std::int64_t> acknowledged;
                for (const nlohmann::json& ack : *acks)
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
                    if (!requested.contains(stage_id))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni ACK stage_id must be requested" });
                    }
                    acknowledged.insert(stage_id);
                }
                for (const std::int64_t requested_stage_id : requested_stage_ids)
                {
                    if (!acknowledged.contains(requested_stage_id))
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
            void ValidateVllmServerActionResponse(const Config& cfg, const public_api::HttpResponseData& response,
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
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    if (!response_json.is_object())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni /v1/run response must be a JSON object" });
                    }
                }
    
                if (cfg.llm.model_action == "version")
                {
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    if (!response_json.is_object() || !response_json.contains("version")
                        || !response_json.at("version").is_string() || response_json.at("version").get_ref<const std::string&>().empty())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM version response must contain a non-empty string version" });
                    }
                }
                else if (cfg.llm.model_action == "load")
                {
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    if (!response_json.is_object())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM tokenizer info response must be a JSON object" });
                    }
                }
                else if (cfg.llm.model_action == "kv-event-sources")
                {
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    if (!response_json.is_object() || !response_json.contains("vllm_config")
                        || (cfg.vllm.server_info_format == "text" ? !response_json.at("vllm_config").is_string()
                            : !response_json.at("vllm_config").is_object())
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
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    if (!response_json.is_object() || response_json.value("status", std::string{}) != expected_status)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM server control response status must be " + expected_status });
                    }
                }
                else if (cfg.llm.model_action == "is-paused")
                {
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    if (!response_json.is_object() || !response_json.contains("is_paused")
                        || !response_json.at("is_paused").is_boolean())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM pause status response must contain a boolean is_paused" });
                    }
                }
                else if (cfg.llm.model_action == "weight-info")
                {
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    if (!response_json.is_object())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM weight info response must be a JSON object" });
                    }
                }
                else if (cfg.llm.model_action == "world-size")
                {
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    if (!response_json.is_object() || !response_json.contains("is_sleeping")
                        || !response_json.at("is_sleeping").is_boolean())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM sleep status response must contain a boolean is_sleeping" });
                    }
                }
                else if (cfg.llm.model_action == "sleep")
                {
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    if (!response_json.is_object() || response_json.value("status", std::string{}) != "kv_cache_released")
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM KV cache release response status must be kv_cache_released" });
                    }
                }
                else if (cfg.llm.model_action == "reset-prefix-cache")
                {
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    if (!response_json.is_object() || !response_json.contains("message") || !response_json.at("message").is_string())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM elastic EP scale response must contain a string message" });
                    }
                }
                else if (cfg.llm.model_action == "is-scaling-elastic-ep")
                {
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    if (!response_json.is_object() || !response_json.contains("message") || !response_json.at("message").is_string()
                        || !response_json.contains("request_id") || response_json.at("request_id") != fault_tolerance_options.at("request_id"))
                    {
                        hermit::ThrowBackendResponse("vLLM fault-tolerance apply response must acknowledge the request_id with a message");
                    }
                }
                else if (cfg.llm.model_action == "fault-tolerance-status")
                {
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    bool valid_status{ response_json.is_object() && response_json.contains("schema_version")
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
                    if (valid_status)
                    {
                        std::set<std::uint64_t> ids;
                        for (const auto& engine : response_json.at("engines"))
                        {
                            const auto& id{ engine.at("id") };
                            if ((!id.is_number_unsigned() && id.get<std::int64_t>() < 0)
                                || !ids.insert(id.get<std::uint64_t>()).second) valid_status = false;
                        }
                        valid_status = valid_status && response_json.at("total_engines") == ids.size();
                    }
                    if (!valid_status)
                    {
                        hermit::ThrowBackendResponse("vLLM fault-tolerance status response must contain schema_version=1 and matching unique engine IDs");
                    }
                }
                else if (cfg.llm.model_action == "weight-checker")
                {
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    const bool valid_response{ weight_checker_action == "checksum"
                        ? response_json.is_object() && response_json.contains("checksums") && response_json.at("checksums").is_object()
                            && std::all_of(response_json.at("checksums").begin(), response_json.at("checksums").end(), [](const nlohmann::json& digest_value)
                            {
                                if (!digest_value.is_string()) return false;
                                const std::string& digest{ digest_value.get_ref<const std::string&>() };
                                return digest.size() == 64 && std::all_of(digest.begin(), digest.end(),
                                    boost::urls::grammar::hexdig_chars);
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
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                    const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                    if (!response_json.is_object() || !response_json.contains("results") || !response_json.at("results").is_array())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM collective RPC response must contain an array of worker results" });
                    }
                }
    
            }
        }
    }
}
