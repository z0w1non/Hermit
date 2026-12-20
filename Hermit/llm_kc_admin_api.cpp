#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>
#include <string>
#include <utility>

#include <boost/container/flat_map.hpp>
#include "nlohmann/json.hpp"

#include "model_action_json_internal.hpp"
#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

namespace hermit::llm
{
    static std::string GetKcInfoForAction(const Config& cfg, std::string_view action,
        const public_api::HttpExecutor& executor)
        {
            static const boost::container::flat_map<std::string_view, std::string_view> targets{
                { "info", "/api/extra/version" }, { "model", "/api/v1/model" },
                { "max-length", "/api/v1/config/max_length" }, { "max-context-length", "/api/v1/config/max_context_length" },
                { "soft-prompt", "/api/v1/config/soft_prompt" }, { "soft-prompts-list", "/api/v1/config/soft_prompts_list" },
                { "version", "/api/v1/info/version" }, { "true-max-context-length", "/api/extra/true_max_context_length" },
                { "performance", "/api/extra/perf" }, { "preloadstory", "/api/extra/preloadstory" }
            };
            const auto target{ targets.find(action) };
            if (target == targets.end())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Unsupported KoboldCpp info action" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty() && action == "model")
                options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target->second, {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            try
            {
                internal::AddApiHeaders(cfg, request);
            }
            catch (const std::bad_alloc&) { throw; }
            catch (const std::exception&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid HTTP request headers" });
            }
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }

        std::string GetKcInfo(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            return GetKcInfoForAction(cfg, cfg.llm.model_action, executor);
        }

        int GetKcMaxContextLength(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const std::string response_body{ GetKcInfoForAction(cfg, "max-context-length", executor) };
            try
            {
                const nlohmann::json response = llm::internal::ParseResponseJson(response_body);
                if (!response.is_object() || !response.contains("value") || !response.at("value").is_number_integer())
                {
                    throw std::invalid_argument{ "response must contain an integer value" };
                }
                const nlohmann::json& value{ response.at("value") };
                std::uint64_t context_length{};
                if (value.is_number_unsigned())
                {
                    context_length = value.get<std::uint64_t>();
                }
                else
                {
                    const std::int64_t signed_value{ value.get<std::int64_t>() };
                    if (signed_value < 8) throw std::invalid_argument{ "value must be at least 8" };
                    context_length = static_cast<std::uint64_t>(signed_value);
                }
                if (context_length < 8 || context_length > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
                {
                    throw std::invalid_argument{ "value is outside the supported context length range" };
                }
                return static_cast<int>(context_length);
            }
            catch (const std::bad_alloc&) { throw; }
            catch (const std::exception&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Invalid KoboldCpp /api/v1/config/max_context_length response" });
            }
        }

        int GetKcMaxLength(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const std::string response_body{ GetKcInfoForAction(cfg, "max-length", executor) };
            try
            {
                const nlohmann::json response = llm::internal::ParseResponseJson(response_body);
                if (!response.is_object() || !response.contains("value") || !response.at("value").is_number_integer())
                {
                    throw std::invalid_argument{ "response must contain an integer value" };
                }
                const nlohmann::json& value{ response.at("value") };
                std::uint64_t max_length{};
                if (value.is_number_unsigned())
                {
                    max_length = value.get<std::uint64_t>();
                }
                else
                {
                    const std::int64_t signed_value{ value.get<std::int64_t>() };
                    if (signed_value < 1) throw std::invalid_argument{ "value must be at least 1" };
                    max_length = static_cast<std::uint64_t>(signed_value);
                }
                if (max_length < 1 || max_length > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
                {
                    throw std::invalid_argument{ "value is outside the supported generation length range" };
                }
                return static_cast<int>(max_length);
            }
            catch (const std::bad_alloc&) { throw; }
            catch (const std::exception&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Invalid KoboldCpp /api/v1/config/max_length response" });
            }
        }

        std::string GetKcProperties(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/props", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            try
            {
                internal::AddApiHeaders(cfg, request);
            }
            catch (const std::bad_alloc&) { throw; }
            catch (const std::exception&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid HTTP request headers" });
            }
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            try
            {
                const nlohmann::json properties = llm::internal::ParseResponseJson(response.body);
                if (!properties.is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp /props response must be a JSON object" });
                }
            }
            catch (const nlohmann::json::parse_error&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp /props response must be a JSON object" });
            }
            return response.body;
        }

        std::string ReloadKcConfig(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.kc.config_filename.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp config reload requires --koboldcpp-config-filename" });
            }
            nlohmann::json body{ { "filename", cfg.kc.config_filename } };
            if (!cfg.llm.model_action_options.empty())
            {
                const nlohmann::json model_options = internal::ParseModelActionJson(cfg.llm.model_action_options);
                if (!model_options.is_object() || model_options.size() != 1 || !model_options.contains("baseconfig")
                    || !model_options.at("baseconfig").is_string() || model_options.at("baseconfig").get_ref<const std::string&>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp reload-config options must be an object containing only a non-empty baseconfig string" });
                }
                body["baseconfig"] = model_options.at("baseconfig");
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/admin/reload_config", body.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("success") || !response_json.at("success").is_boolean()
                || !response_json.at("success").get<bool>())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp /api/admin/reload_config response must contain success=true" });
            }
            return response.body;
        }

        std::string ListKcAdminOptions(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.backend_connection.api_key.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Admin option listing requires --api-key" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/admin/list_options", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!response_json.is_array() || !std::all_of(response_json.begin(), response_json.end(), [](const nlohmann::json& option)
                { return option.is_string() && !option.get_ref<const std::string&>().empty(); }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp /api/admin/list_options response must be an array of non-empty filename strings" });
            }
            return response.body;
        }

        std::string ManageKcAdminState(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.backend_connection.api_key.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Admin state operation requires --api-key" });
            }
            std::string target;
            std::string request_body;
            if (cfg.llm.model_action == "check")
            {
                target = "/api/admin/check_state";
            }
            else if (cfg.llm.model_action == "save" || cfg.llm.model_action == "load")
            {
                target = cfg.llm.model_action == "save" ? "/api/admin/save_state" : "/api/admin/load_state";
                const nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
                if (!body.is_object() || body.size() != 1 || !body.contains("slot") || !body.at("slot").is_number_integer()
                    || (body.at("slot").is_number_integer() && !body.at("slot").is_number_unsigned()
                        && body.at("slot").get<std::int64_t>() < 0))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Admin state save/load requires --request-json with one non-negative integer slot" });
                }
                request_body = body.dump();
            }
            else if (cfg.llm.model_action == "clear")
            {
                target = "/api/admin/clear_state";
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Admin state action must be check, save, load, or clear" });
            }
            if ((cfg.llm.model_action == "check" || cfg.llm.model_action == "clear") && !cfg.llm.api_options.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Admin state check/clear does not accept request options" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, std::move(request_body), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("success") || !response_json.at("success").is_boolean()
                || !response_json.at("success").get<bool>())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Admin state response must contain success=true" });
            }
            auto optional_number{ [&response_json](std::string_view key)
            {
                return !response_json.contains(std::string{ key }) || response_json.at(std::string{ key }).is_number();
            } };
            if (!optional_number("new_state_size") || !optional_number("new_tokens"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Admin state response size and token fields must be numbers" });
            }
            if (response_json.contains("old_states"))
            {
                const nlohmann::json& old_states{ response_json.at("old_states") };
                if (!old_states.is_array() || !std::all_of(old_states.begin(), old_states.end(), [](const nlohmann::json& state)
                    {
                        return state.is_object() && (!state.contains("tokens") || state.at("tokens").is_number())
                            && (!state.contains("size") || state.at("size").is_number());
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Admin check_state old_states must be an array of objects with numeric token/size fields" });
                }
            }
            return response.body;
        }

    }
