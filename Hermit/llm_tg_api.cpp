#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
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
#include "string_utils.hpp"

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
            const auto positive_integer = [&body](const char* field, bool nullable = false)
            {
                if (!body.contains(field) || (nullable && body.at(field).is_null())) return true;
                return body.at(field).is_number_integer() && body.at(field) >= 1;
            };
            const auto optional_string = [&body](const char* field, bool nullable = false)
            {
                return !body.contains(field) || (nullable && body.at(field).is_null()) || body.at(field).is_string();
            };
            if (!positive_integer("steps") || !positive_integer("batch_size", true) || !positive_integer("n")
                || !positive_integer("batch_count") || !optional_string("negative_prompt") || !optional_string("size")
                || !optional_string("model", true) || !optional_string("user", true) || !optional_string("response_format")
                || (body.contains("image_seed") && !body.at("image_seed").is_number_integer())
                || (body.contains("cfg_scale") && (!body.at("cfg_scale").is_number()
                    || !std::isfinite(body.at("cfg_scale").get<double>()) || body.at("cfg_scale").get<double>() < 0)))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI image generation options have invalid types or ranges" });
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
            const bool base64_format{ !body.contains("response_format") || body.at("response_format") == "b64_json" };
            const auto valid_count = [&body](std::size_t count)
            {
                const auto size = body.contains("batch_size") && !body.at("batch_size").is_null()
                    ? body.at("batch_size") : body.value("n", nlohmann::json(1));
                const auto batches = body.value("batch_count", nlohmann::json(1));
                const auto per_batch = size.get<std::uint64_t>();
                const auto batch_count = batches.get<std::uint64_t>();
                return count % per_batch == 0 && count / per_batch == batch_count;
            };
            const auto valid_image = [base64_format](const nlohmann::json& image)
            {
                if (!image.is_object()) return false;
                const char* field = base64_format ? "b64_json" : "url";
                if (!image.contains(field) || !image.at(field).is_string()) return false;
                std::string_view encoded{ image.at(field).get_ref<const std::string&>() };
                if (!base64_format)
                {
                    constexpr std::string_view prefix{ "data:image/png;base64," };
                    if (!encoded.starts_with(prefix)) return false;
                    encoded.remove_prefix(prefix.size());
                }
                try
                {
                    return std::string_view{ string_utils::Base64Decode(encoded) }.starts_with(
                        std::string_view{ "\x89PNG\r\n\x1a\n", 8 });
                }
                catch (const std::invalid_argument&) { return false; }
            };
            if (!response_json.is_object() || !response_json.contains("created") || !response_json.at("created").is_number_integer()
                || !response_json.contains("data") || !response_json.at("data").is_array()
                || response_json.at("data").empty() || !valid_count(response_json.at("data").size())
                || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), valid_image))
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
            const auto nullable_integer = [&body](const char* field)
            {
                return !body.contains(field) || body.at(field).is_null() || body.at(field).is_number_integer();
            };
            const auto nullable_number = [&body](const char* field)
            {
                return !body.contains(field) || body.at(field).is_null() || body.at(field).is_number();
            };
            bool invalid_sampler{ false };
            for (const char* field : { "dynatemp_low", "dynatemp_high", "dynatemp_exponent", "smoothing_factor",
                "smoothing_curve", "min_p", "typical_p", "xtc_threshold", "xtc_probability", "epsilon_cutoff",
                "eta_cutoff", "tfs", "top_a", "top_n_sigma", "adaptive_target", "adaptive_decay", "dry_multiplier",
                "dry_base", "repetition_penalty", "encoder_repetition_penalty", "penalty_alpha", "guidance_scale",
                "mirostat_tau", "mirostat_eta" })
                invalid_sampler |= body.contains(field) && !body.at(field).is_number();
            for (const char* field : { "top_k", "dry_allowed_length", "no_repeat_ngram_size", "repetition_penalty_range",
                "mirostat_mode", "prompt_lookup_num_tokens", "max_tokens_second", "truncation_length", "seed" })
                invalid_sampler |= body.contains(field) && !body.at(field).is_number_integer();
            for (const char* field : { "do_sample", "dynamic_temperature", "temperature_last", "auto_max_new_tokens",
                "ban_eos_token", "add_bos_token", "enable_thinking", "preserve_thinking", "skip_special_tokens", "static_cache" })
                invalid_sampler |= body.contains(field) && !body.at(field).is_boolean();
            for (const char* field : { "custom_token_bans", "negative_prompt", "dry_sequence_breakers",
                "grammar_string", "reasoning_effort" })
                invalid_sampler |= body.contains(field) && !body.at(field).is_string();
            if (body.contains("preset") && !body.at("preset").is_null() && !body.at("preset").is_string())
                invalid_sampler = true;
            if (body.contains("sampler_priority") && !body.at("sampler_priority").is_null()
                && !body.at("sampler_priority").is_string())
            {
                const auto& priority = body.at("sampler_priority");
                invalid_sampler |= !priority.is_array() || !std::all_of(priority.begin(), priority.end(),
                    [](const auto& entry) { return entry.is_string(); });
            }
            if ((body.contains("use_samplers") && !body.at("use_samplers").is_boolean())
                || !nullable_integer("top_logits") || !nullable_integer("max_tokens")
                || !nullable_number("frequency_penalty") || !nullable_number("presence_penalty")
                || !nullable_number("temperature") || !nullable_number("top_p") || invalid_sampler)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI logits options have invalid types" });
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
                    if (!message.is_object() || !message.contains("role") || !message.at("role").is_string()
                        || message.at("role") == "function") return true;
                    if (!message.contains("content") || message.at("content").is_null())
                        return message.at("role") != "assistant" || !message.contains("tool_calls")
                            || !message.at("tool_calls").is_array() || message.at("tool_calls").empty();
                    const auto& content = message.at("content");
                    if (content.is_string()) return false;
                    if (!content.is_array()) return true;
                    return std::any_of(content.begin(), content.end(), [](const auto& part)
                    {
                        if (!part.is_object() || !part.contains("type") || !part.at("type").is_string()) return true;
                        if (part.at("type") == "text")
                            return !part.contains("text") || !part.at("text").is_string();
                        if (part.at("type") == "image_url")
                            return !part.contains("image_url") || !part.at("image_url").is_object()
                                || !part.at("image_url").contains("url") || !part.at("image_url").at("url").is_string();
                        return true;
                    });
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
