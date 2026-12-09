#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

namespace hermit::llm
{
    std::string Tokenize(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        const bool is_kc{ cfg.llm.backend_name == "koboldcpp" };
        const bool is_vllm{ cfg.llm.backend_name == "vllm" };
        const std::string_view prompt_key{ is_kc || is_vllm ? "prompt" : "content" };
        nlohmann::json body{ { prompt_key, cfg.llm.prompt } };
        if (is_vllm && !cfg.llm.model.empty()) body["model"] = cfg.llm.model;
        if (!cfg.llm.tokenize_options.empty())
        {
            const nlohmann::json extra_options = nlohmann::json::parse(cfg.llm.tokenize_options);
            const bool has_chat_messages{ is_vllm && extra_options.is_object() && extra_options.contains("messages") };
            const bool non_vllm_messages{ !is_vllm && extra_options.is_object() && extra_options.contains("messages") };
            const bool invalid_vllm_options{ is_vllm && (!extra_options.is_object()
                || (extra_options.contains("add_special_tokens") && !extra_options.at("add_special_tokens").is_boolean())
                || (extra_options.contains("return_token_strs") && !extra_options.at("return_token_strs").is_boolean())
                || (extra_options.contains("messages") && (!extra_options.at("messages").is_array()
                    || extra_options.at("messages").empty()
                    || !std::all_of(extra_options.at("messages").begin(), extra_options.at("messages").end(),
                        [](const nlohmann::json& message)
                        {
                            return message.is_object() && message.contains("role") && message.at("role").is_string();
                        })))
                || (has_chat_messages && (!cfg.llm.prompt.empty() || extra_options.contains("prompt")))) };
            if (!extra_options.is_object() || extra_options.contains(prompt_key) || non_vllm_messages
                || (is_vllm && extra_options.contains("model")) || invalid_vllm_options)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    is_vllm ? "vLLM --tokenize-json must be an object with either prompt text or non-empty messages and valid tokenizer fields"
                        : is_kc ? "--tokenize-json must be a JSON object without the reserved prompt field"
                            : "--tokenize-json must be a JSON object without the reserved content field" });
            }
            if (has_chat_messages)
            {
                body.erase("prompt");
            }
            body.update(extra_options);
        }
        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!is_vllm && !cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
        const std::string target{ cfg.llm.tokenize_target.empty()
            ? is_kc ? "/api/extra/tokencount" : is_vllm ? "/tokenize" : cfg.llm.tokenize_target
            : cfg.llm.tokenize_target };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(options)) };
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (is_kc)
        {
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("value") || !response_json.at("value").is_number()
                || !response_json.contains("tokens") || !response_json.at("tokens").is_array()
                || !std::all_of(response_json.at("tokens").begin(), response_json.at("tokens").end(),
                    [](const nlohmann::json& token) { return token.is_number_integer(); }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Tokenize response must contain numeric value and integer tokens" });
            }
        }
        else if (is_vllm)
        {
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("count") || !response_json.at("count").is_number_integer()
                || response_json.at("count").get<std::int64_t>() < 0 || !response_json.contains("max_model_len")
                || !response_json.at("max_model_len").is_number_integer() || response_json.at("max_model_len").get<std::int64_t>() <= 0
                || !response_json.contains("tokens") || !response_json.at("tokens").is_array()
                || response_json.at("count").get<std::uint64_t>() != response_json.at("tokens").size()
                || !std::all_of(response_json.at("tokens").begin(), response_json.at("tokens").end(), [](const nlohmann::json& token)
                {
                    return token.is_number_integer() && (token.is_number_unsigned() || token.get<std::int64_t>() >= 0);
                })
                || (response_json.contains("token_strs") && !response_json.at("token_strs").is_null()
                    && (!response_json.at("token_strs").is_array()
                        || response_json.at("token_strs").size() != response_json.at("tokens").size()
                        || !std::all_of(response_json.at("token_strs").begin(), response_json.at("token_strs").end(),
                            [](const nlohmann::json& token) { return token.is_string(); }))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Tokenize response must contain count, positive max_model_len, integer tokens, and aligned optional token_strs" });
            }
        }
        return response.body;
    }

    std::string Detokenize(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        const bool is_kc{ cfg.llm.backend_name == "koboldcpp" };
        const nlohmann::json body{ { is_kc ? "ids" : "tokens", cfg.llm.token_ids } };
        const bool is_vllm{ cfg.llm.backend_name == "vllm" };
        if (is_vllm && (!std::all_of(cfg.llm.token_ids.begin(), cfg.llm.token_ids.end(), [](int token_id) { return token_id >= 0; })))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM token IDs must be non-negative integers" });
        }
        nlohmann::json vllm_body{ { "tokens", cfg.llm.token_ids } };
        if (is_vllm && !cfg.llm.model.empty()) vllm_body["model"] = cfg.llm.model;
        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!is_vllm && !cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
        const std::string target{ cfg.llm.detokenize_target.empty()
            ? is_kc ? "/api/extra/detokenize" : is_vllm ? "/detokenize" : cfg.llm.detokenize_target
            : cfg.llm.detokenize_target };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, target, (is_vllm ? vllm_body : body).dump(), std::move(options)) };
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (is_kc)
        {
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("result") || !response_json.at("result").is_string()
                || !response_json.contains("success") || !response_json.at("success").is_boolean())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Detokenize response must contain string result and boolean success" });
            }
        }
        else if (is_vllm)
        {
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("prompt") || !response_json.at("prompt").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Detokenize response must contain a string prompt" });
            }
        }
        return response.body;
    }
}
