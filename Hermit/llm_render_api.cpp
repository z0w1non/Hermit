#include <algorithm>
#include <chrono>
#include <cstddef>
#include <string>
#include <utility>

#include "nlohmann/json.hpp"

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
        std::string CreateVllmRender(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            if (body.is_object() && !cfg.llm.model.empty()) body["model"] = cfg.llm.model;
            const std::string target{ cfg.llm.api_path };
            const bool completion{ target == "/v1/completions/render" };
            const bool chat{ target == "/v1/chat/completions/render" };
            const bool messages{ target == "/v1/messages/render" };
            const bool responses{ target == "/v1/responses/render" };
            const bool cohere_chat{ target == "/cohere/v2/chat/render" };
            const auto valid_completion_prompt = [](const nlohmann::json& prompt)
            {
                if (prompt.is_string()) return true;
                if (!prompt.is_array() || prompt.empty()) return false;
                return std::all_of(prompt.begin(), prompt.end(), [](const nlohmann::json& item)
                {
                    return item.is_string() || (item.is_number_integer() && item >= 0)
                        || (item.is_array() && std::all_of(item.begin(), item.end(), [](const nlohmann::json& id)
                            { return id.is_number_integer() && id >= 0; }));
                });
            };
            if (!completion && !chat && !messages && !responses && !cohere_chat)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM render API path must select a supported completion or chat render endpoint" });
            }
            if (!body.is_object() || (body.contains("model") && !body.at("model").is_string())
                || (completion && (!body.contains("prompt") || !valid_completion_prompt(body.at("prompt"))))
                || ((chat || messages || cohere_chat) && (!body.contains("messages") || !body.at("messages").is_array() || body.at("messages").empty()
                    || std::any_of(body.at("messages").begin(), body.at("messages").end(), [](const nlohmann::json& message)
                        { return !message.is_object() || !message.contains("role") || !message.at("role").is_string(); })))
                || (responses && (!body.contains("input") || !(body.at("input").is_string() || body.at("input").is_array())
                    || body.contains("previous_response_id")))
                || (body.contains("stream") && (!body.at("stream").is_boolean() || body.at("stream").get<bool>())))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM render requires the selected endpoint's prompt, messages, or stateless input field; streaming is unsupported" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            const auto has_token_ids = [](const nlohmann::json& value)
            {
                return value.is_object() && value.contains("token_ids") && value.at("token_ids").is_array()
                    && !value.at("token_ids").empty()
                    && std::all_of(value.at("token_ids").begin(), value.at("token_ids").end(), [](const nlohmann::json& id)
                        { return id.is_number_integer() && id >= 0; });
            };
            const bool valid_result{ completion
                ? response_json.is_array() && !response_json.empty()
                    && std::all_of(response_json.begin(), response_json.end(), has_token_ids)
                : has_token_ids(response_json) };
            if (!valid_result)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM render response must contain non-empty non-negative token_ids for each generated request" });
            }
            return response.body;
        }

        std::string CreateVllmDerender(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            const std::string target{ cfg.llm.api_path };
            const bool completion{ target == "/v1/completions/derender" };
            const bool chat{ target == "/v1/chat/completions/derender" };
            if (!completion && !chat)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM derender API path must select completions or chat completions derender" });
            }
            const auto is_token_response = [](const nlohmann::json& value)
            {
                return value.is_object() && (!value.contains("output_mode") || value.at("output_mode") == "tokens")
                    && (value.contains("choices") || value.contains("outputs"))
                    && (value.contains("choices") ? value.at("choices") : value.at("outputs")).is_array()
                    && !(value.contains("choices") ? value.at("choices") : value.at("outputs")).empty()
                    && std::all_of((value.contains("choices") ? value.at("choices") : value.at("outputs")).begin(),
                        (value.contains("choices") ? value.at("choices") : value.at("outputs")).end(), [](const nlohmann::json& output)
                        {
                            return output.is_object() && output.contains("token_ids") && output.at("token_ids").is_array()
                                && std::all_of(output.at("token_ids").begin(), output.at("token_ids").end(), [](const nlohmann::json& id)
                                    { return id.is_number_integer() && id >= 0; });
                        });
            };
            const bool valid_response{ body.is_object() && (chat
                ? body.contains("generate_response") && is_token_response(body.at("generate_response"))
                : body.contains("generate_responses") && body.at("generate_responses").is_array()
                    && !body.at("generate_responses").empty()
                    && std::all_of(body.at("generate_responses").begin(), body.at("generate_responses").end(), is_token_response)) };
            const std::size_t response_count{ completion && body.is_object() && body.contains("generate_responses")
                && body.at("generate_responses").is_array() ? body.at("generate_responses").size() : 0U };
            const bool valid_context{ body.is_object() && (!body.contains("stream")
                    || (body.at("stream").is_boolean() && !body.at("stream").get<bool>()))
                && (!body.contains("prompt_tokens") || (chat ? body.at("prompt_tokens").is_number_integer()
                    && body.at("prompt_tokens") >= 0 : body.at("prompt_tokens").is_array()
                    && body.at("prompt_tokens").size() == response_count
                    && std::all_of(body.at("prompt_tokens").begin(), body.at("prompt_tokens").end(), [](const nlohmann::json& count)
                        { return count.is_number_integer() && count >= 0; })))
                && (!body.contains("prompt_token_ids") || (chat
                    ? body.at("prompt_token_ids").is_array()
                        && std::all_of(body.at("prompt_token_ids").begin(), body.at("prompt_token_ids").end(), [](const nlohmann::json& id)
                            { return id.is_number_integer() && id >= 0; })
                    : body.at("prompt_token_ids").is_array()
                        && body.at("prompt_token_ids").size() == response_count
                        && std::all_of(body.at("prompt_token_ids").begin(), body.at("prompt_token_ids").end(), [](const nlohmann::json& ids)
                            {
                                return ids.is_null() || (ids.is_array()
                                    && std::all_of(ids.begin(), ids.end(), [](const nlohmann::json& id)
                                        { return id.is_number_integer() && id >= 0; }));
                            }))) };
            if (!valid_response || !valid_context
                || (chat && body.contains("chat_request") && !body.at("chat_request").is_object())
                || (completion && body.contains("completion_request") && !body.at("completion_request").is_object()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM derender requires token-mode generate response(s), matching optional prompt context, and non-streaming input" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            const auto valid_choice = [completion](const nlohmann::json& choice)
            {
                if (!choice.is_object() || !choice.contains("index") || !choice.at("index").is_number_integer()
                    || choice.at("index") < 0) return false;
                if (completion) return choice.contains("text") && choice.at("text").is_string();
                return choice.contains("message") && choice.at("message").is_object()
                    && choice.at("message").contains("role") && choice.at("message").at("role").is_string();
            };
            if (!response_json.is_object() || !response_json.contains("choices") || !response_json.at("choices").is_array()
                || response_json.at("choices").empty()
                || std::any_of(response_json.at("choices").begin(), response_json.at("choices").end(),
                    [&valid_choice](const nlohmann::json& choice) { return !valid_choice(choice); }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM derender response must contain a choices array" });
            }
            return response.body;
        }
    } // namespace llm
} // namespace hermit
