#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "model_action_json_internal.hpp"
#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        std::string GetTgBillingUsage(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            boost::urls::url target{ "/v1/billing/usage" };
            if (!cfg.tg.billing_start_date.empty()) target.params().set("start_date", cfg.tg.billing_start_date);
            if (!cfg.tg.billing_end_date.empty()) target.params().set("end_date", cfg.tg.billing_end_date);
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
                cfg.backend_connection.port, target.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);

            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("total_usage")
                || !response_json.at("total_usage").is_number()
                || !std::isfinite(response_json.at("total_usage").get<double>())
                || response_json.at("total_usage").get<double>() < 0.0)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI billing usage response must contain a non-negative numeric total_usage" });
            }
            return response.body;
        }

        std::string CreateTgModerations(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("input"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI moderation requires a non-empty input" });
            }
            const nlohmann::json& input{ body.at("input") };
            const bool valid_input{ input.is_string() ? !input.get_ref<const std::string&>().empty()
                : input.is_array() && !input.empty() && std::all_of(input.begin(), input.end(), [](const nlohmann::json& value)
                {
                    return value.is_string();
                }) };
            if (!valid_input)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI moderation input must be a non-empty string or a non-empty array of strings" });
            }
            const std::size_t expected_result_count{ input.is_array() ? input.size() : 1U };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/moderations", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            const bool has_results_array{ response_json.is_object() && response_json.contains("results")
                && response_json.at("results").is_array() };
            const nlohmann::json* results{ has_results_array ? &response_json.at("results") : nullptr };
            const bool valid_results{ results != nullptr && std::none_of(results->begin(), results->end(), [](const nlohmann::json& result)
                {
                    return !result.is_object() || !result.contains("flagged") || !result.at("flagged").is_boolean()
                        || !result.contains("categories") || !result.at("categories").is_object()
                        || !result.contains("category_scores") || !result.at("category_scores").is_object()
                        || !std::all_of(result.at("categories").begin(), result.at("categories").end(),
                            [](const nlohmann::json& value) { return value.is_boolean(); })
                        || !std::all_of(result.at("category_scores").begin(), result.at("category_scores").end(),
                            [](const nlohmann::json& value) { return value.is_number(); });
                }) };
            const bool disabled_moderation_stub{ valid_results && expected_result_count > 1U && results != nullptr && results->size() == 1U
                && !results->front().at("flagged").get<bool>()
                && std::all_of(results->front().at("categories").begin(), results->front().at("categories").end(),
                    [](const nlohmann::json& value) { return !value.get<bool>(); })
                && std::all_of(results->front().at("category_scores").begin(), results->front().at("category_scores").end(),
                    [](const nlohmann::json& value) { return value.get<double>() == 0.0; }) };
            if (!valid_results || (results->size() != expected_result_count && !disabled_moderation_stub))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI moderation response must contain results with flagged, categories, and category_scores" });
            }
            return response.body;
        }

        std::string CreateTgImageGeneration(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("prompt") || !body.at("prompt").is_string()
                || body.at("prompt").get_ref<const std::string&>().empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI image generation requires a non-empty prompt" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/images/generations", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("created") || !response_json.at("created").is_number_integer()
                || !response_json.contains("data") || !response_json.at("data").is_array()
                || std::any_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& image)
                {
                    return !image.is_object()
                        || !((image.contains("b64_json") && image.at("b64_json").is_string())
                            || (image.contains("url") && image.at("url").is_string()));
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI image generation response must contain created and image data" });
            }
            return response.body;
        }

        std::string CheckTgHealth(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/internal/health", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("status") || !response_json.at("status").is_string()
                || response_json.at("status") != "ok")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI health response must contain status 'ok'" });
            }
            return response.body;
        }

        std::string GetTgModelInfo(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/internal/model/info", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("model_name") || !response_json.at("model_name").is_string()
                || !response_json.contains("lora_names") || !response_json.at("lora_names").is_array()
                || !std::all_of(response_json.at("lora_names").begin(), response_json.at("lora_names").end(), [](const nlohmann::json& name)
                {
                    return name.is_string();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI model info response must contain string model_name and string lora_names" });
            }
            return response.body;
        }

        std::string ManageTgModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = nlohmann::json::object();
            std::string_view target;
            if (cfg.llm.model_action == "load")
            {
                body = internal::ParseModelActionJson(cfg.llm.model_action_options);
                if (!body.is_object() || !body.contains("model_name") || !body.at("model_name").is_string()
                    || body.at("model_name").get_ref<const std::string&>().empty()
                    || (body.contains("args") && !body.at("args").is_null() && !body.at("args").is_object())
                    || (body.contains("instruction_template") && !body.at("instruction_template").is_null()
                        && !body.at("instruction_template").is_string())
                    || (body.contains("instruction_template_str") && !body.at("instruction_template_str").is_null()
                        && !body.at("instruction_template_str").is_string()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI model load requires model_name and valid optional args/template fields" });
                }
                target = "/v1/internal/model/load";
            }
            else if (cfg.llm.model_action == "unload")
            {
                target = "/v1/internal/model/unload";
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI model action must be load or unload" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            const std::string& auth_key{ cfg.tg.admin_api_key.empty() ? cfg.backend_connection.api_key : cfg.tg.admin_api_key };
            if (!auth_key.empty()) options.authorization = "Bearer " + auth_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, cfg.llm.model_action == "load" ? body.dump() : std::string{}, std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            if (cfg.llm.model_action == "load") request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_string() || response_json.get_ref<const std::string&>() != "OK")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI model action response must be JSON string 'OK'" });
            }
            return response.body;
        }

        std::string StopTgGeneration(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/internal/stop-generation", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_string() || response_json.get_ref<const std::string&>() != "OK")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI stop response must be JSON string 'OK'" });
            }
            return response.body;
        }

        std::string GetTgLogits(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("prompt") || !body.at("prompt").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI logits requires a string prompt" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/internal/logits", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            // TextGen 4.9 returns the token-to-probability map directly.
            const nlohmann::json& logits = response_json.is_object() && response_json.contains("logits")
                && response_json.at("logits").is_object() ? response_json.at("logits") : response_json;
            if (!logits.is_object() || std::any_of(logits.begin(), logits.end(), [](const auto& entry)
                {
                    return !entry.is_number();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI logits response must contain numeric logits" });
            }
            return response.body;
        }

        std::string CreateTgChatPrompt(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("messages") || !body.at("messages").is_array()
                || body.at("messages").empty()
                || std::any_of(body.at("messages").begin(), body.at("messages").end(), [](const auto& message)
                {
                    return !message.is_object();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI chat prompt requires a non-empty array of message objects" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/internal/chat-prompt", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("prompt") || !response_json.at("prompt").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI chat prompt response must contain a string prompt" });
            }
            return response.body;
        }

        std::string ListTgLoras(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            const std::string& auth_key{ cfg.tg.admin_api_key.empty() ? cfg.backend_connection.api_key : cfg.tg.admin_api_key };
            if (!auth_key.empty()) options.authorization = "Bearer " + auth_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/internal/lora/list", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("lora_names") || !response_json.at("lora_names").is_array()
                || !std::all_of(response_json.at("lora_names").begin(), response_json.at("lora_names").end(), [](const auto& name)
                {
                    return name.is_string();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI LoRA list must contain string lora_names" });
            }
            return response.body;
        }

        std::string ManageTgLoras(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = nlohmann::json::object();
            std::string_view target;
            if (cfg.llm.model_action == "load")
            {
                body = internal::ParseModelActionJson(cfg.llm.model_action_options);
                if (!body.is_object() || !body.contains("lora_names") || !body.at("lora_names").is_array()
                    || !std::all_of(body.at("lora_names").begin(), body.at("lora_names").end(), [](const auto& name)
                    {
                        return name.is_string();
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI LoRA load requires an array of string lora_names" });
                }
                target = "/v1/internal/lora/load";
            }
            else if (cfg.llm.model_action == "unload")
            {
                target = "/v1/internal/lora/unload";
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI LoRA action must be load or unload" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            const std::string& auth_key{ cfg.tg.admin_api_key.empty() ? cfg.backend_connection.api_key : cfg.tg.admin_api_key };
            if (!auth_key.empty()) options.authorization = "Bearer " + auth_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, cfg.llm.model_action == "load" ? body.dump() : std::string{}, std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            if (cfg.llm.model_action == "load") request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_string() || response_json.get_ref<const std::string&>() != "OK")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI LoRA action response must be JSON string 'OK'" });
            }
            return response.body;
        }

        std::string EncodeTgTokens(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ { "text", cfg.llm.prompt } };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/internal/encode", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("tokens") || !response_json.at("tokens").is_array()
                || !std::all_of(response_json.at("tokens").begin(), response_json.at("tokens").end(), [](const nlohmann::json& token)
                {
                    return token.is_number_integer();
                }) || !response_json.contains("length") || !response_json.at("length").is_number_integer()
                || response_json.at("length").get<std::size_t>() != response_json.at("tokens").size())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI encode response must contain integer tokens and matching length" });
            }
            return response.body;
        }

        std::string DecodeTgTokens(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ { "tokens", cfg.llm.token_ids } };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/internal/decode", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("text") || !response_json.at("text").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI decode response must contain string text" });
            }
            return response.body;
        }
    } // namespace llm
} // namespace hermit
