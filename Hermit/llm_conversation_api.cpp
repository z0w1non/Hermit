#include <algorithm>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "llm.hpp"
#include "public_http_adapter.hpp"

namespace hermit
{
    namespace llm
    {
        std::string CreateLmstudioChat(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio native chat requires a non-empty model and string or array input" });
            }
            if (body.contains("stream") && !body.at("stream").is_boolean())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio native chat stream must be a boolean" });
            }
            if (body.value("stream", false))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio native chat streaming requires the streaming executor" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/api/v1/chat", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("model_instance_id")
                || !response_json.at("model_instance_id").is_string() || !response_json.contains("output")
                || !response_json.at("output").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio native chat API returned an invalid response object" });
            }
            return response.body;
        }

        std::string CreateLmstudioChat(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (body.is_object() && body.contains("stream") && body.at("stream").is_boolean() && body.at("stream").get<bool>())
            {
                if (!body.contains("model") || !body.at("model").is_string() || body.at("model").get<std::string>().empty()
                    || !body.contains("input") || (!body.at("input").is_string() && !body.at("input").is_array()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat streaming requires model and string or array input" });
                }
                if (!stream_executor || !handler) throw std::invalid_argument{ "LM Studio native chat stream executor and handler are required" };
                public_api::HttpTransportOptions options;
                options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
                options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
                if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
                public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                    cfg.llm.host, cfg.llm.port, "/api/v1/chat", body.dump(), std::move(options)) };
                request.content_type = "application/json";
                const public_api::HttpStreamResponseData response{ stream_executor(request, handler) };
                public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
                if (response.content_type.find("text/event-stream") == std::string::npos)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat streaming API did not return text/event-stream" });
                }
                return {};
            }
            return CreateLmstudioChat(cfg, executor);
        }

        std::string CreateLmstudioResponse(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Responses request requires a non-empty model and string or array input" });
            }
            if (body.contains("stream") && !body.at("stream").is_boolean())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Responses stream must be a boolean" });
            }
            if (body.value("stream", false))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Responses streaming is not supported by this command" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/responses", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
                || !response_json.contains("output") || !response_json.at("output").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Responses API returned an invalid response object" });
            }
            return response.body;
        }

        public_api::HttpStreamResponseData CreateLmstudioResponseStream(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array())
                || !body.contains("stream") || !body.at("stream").is_boolean() || !body.at("stream").get<bool>())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Responses streaming requires model, string or array input, and stream:true" });
            }
            if (!executor || !handler) throw std::invalid_argument{ "LM Studio Responses stream executor and handler are required" };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/responses", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpStreamResponseData response{ executor(request, handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
            if (response.content_type.find("text/event-stream") == std::string::npos)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Responses streaming API did not return text/event-stream" });
            }
            return response;
        }

        std::string CreateLmstudioResponse(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (body.is_object() && body.contains("stream") && body.at("stream").is_boolean() && body.at("stream").get<bool>())
            {
                CreateLmstudioResponseStream(cfg, stream_executor, handler);
                return {};
            }
            return CreateLmstudioResponse(cfg, executor);
        }

        std::string CreateLmstudioDecision(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array())
                || !body.contains("questions") || !body.at("questions").is_array()
                || body.at("questions").empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Decisions request requires a non-empty model, string or array input, and non-empty questions array" });
            }
            const nlohmann::json& questions{ body.at("questions") };
            if (std::any_of(questions.begin(), questions.end(), [](const nlohmann::json& question)
                { return !question.is_object() || !question.contains("type") || !question.at("type").is_string()
                    || !question.contains("instructions") || (!question.at("instructions").is_string() && !question.at("instructions").is_array()); }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Decisions questions require type and string or array instructions" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/decisions", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("answers") || !response_json.at("answers").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Decisions API returned an invalid response object" });
            }
            return response.body;
        }

        std::string CreateLmstudioMessages(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            const bool requires_model{ cfg.llm.backend_name != "tg" };
            if (!body.is_object() || (requires_model && (!body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty())) || !body.contains("max_tokens")
                || !body.at("max_tokens").is_number_integer() || body.at("max_tokens").get<std::int64_t>() <= 0
                || !body.contains("messages") || !body.at("messages").is_array() || body.at("messages").empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Anthropic Messages requires positive max_tokens and a non-empty messages array; model is required by this backend" });
            }
            for (const nlohmann::json& message : body.at("messages"))
            {
                if (!message.is_object() || !message.contains("role") || !message.at("role").is_string()
                    || (message.at("role") != "user" && message.at("role") != "assistant")
                    || !message.contains("content") || (!message.at("content").is_string() && !message.at("content").is_array()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic Messages entries require user/assistant role and string or array content" });
                }
            }
            if (body.contains("stream") && !body.at("stream").is_boolean())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic Messages stream must be a boolean" });
            }
            if (body.value("stream", false))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Anthropic Messages streaming requires the streaming executor" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/messages", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            if (!cfg.llm.api_key.empty()) request.headers.emplace("x-api-key", cfg.llm.api_key);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("type") || response_json.at("type") != "message"
                || !response_json.contains("role") || response_json.at("role") != "assistant"
                || !response_json.contains("content") || !response_json.at("content").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Anthropic Messages API returned an invalid response object" });
            }
            return response.body;
        }

        std::string CreateLmstudioMessages(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (body.is_object() && body.contains("stream") && body.at("stream").is_boolean() && body.at("stream").get<bool>())
            {
                if ((cfg.llm.backend_name != "tg" && (!body.contains("model") || !body.at("model").is_string()
                    || body.at("model").get<std::string>().empty()))
                    || !body.contains("max_tokens") || !body.at("max_tokens").is_number_integer()
                    || body.at("max_tokens").get<std::int64_t>() <= 0 || !body.contains("messages")
                    || !body.at("messages").is_array() || body.at("messages").empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic Messages streaming requires positive max_tokens and messages; model is required by this backend" });
                }
                for (const nlohmann::json& message : body.at("messages"))
                {
                    if (!message.is_object() || !message.contains("role") || !message.at("role").is_string()
                        || (message.at("role") != "user" && message.at("role") != "assistant")
                        || !message.contains("content") || (!message.at("content").is_string() && !message.at("content").is_array()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic Messages entries require user/assistant role and string or array content" });
                    }
                }
                if (!stream_executor || !handler) throw std::invalid_argument{ "Anthropic Messages stream executor and handler are required" };
                public_api::HttpTransportOptions options;
                options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
                options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
                public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                    cfg.llm.host, cfg.llm.port, "/v1/messages", body.dump(), std::move(options)) };
                request.content_type = "application/json";
                if (!cfg.llm.api_key.empty()) request.headers.emplace("x-api-key", cfg.llm.api_key);
                const public_api::HttpStreamResponseData response{ stream_executor(request, handler) };
                public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
                if (response.content_type.find("text/event-stream") == std::string::npos)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio Anthropic Messages streaming API did not return text/event-stream" });
                }
                return {};
            }
            return CreateLmstudioMessages(cfg, executor);
        }

        std::string CreateLmstudioSystemOne(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("state")
                || (!body.at("state").is_string() && !body.at("state").is_object() && !body.at("state").is_array())
                || !body.contains("questions") || !body.at("questions").is_object() || body.at("questions").empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio System One requires model, state, and a non-empty questions object" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (question_id.empty() || !question.is_object() || !question.contains("type")
                    || !question.at("type").is_string()
                    || (question.at("type") != "noul" && question.at("type") != "choice" && question.at("type") != "score")
                    || !question.contains("instructions") || !question.at("instructions").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio System One questions require IDs, supported type, and string instructions" });
                }
                if ((question.at("type") == "choice" && (!question.contains("criteria")
                        || !question.at("criteria").is_object() || question.at("criteria").empty()))
                    || (question.at("type") == "score" && (!question.contains("criteria")
                        || !question.at("criteria").is_array() || question.at("criteria").empty())))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio System One choice/score questions require non-empty criteria" });
                }
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/systemone", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("answers") || !response_json.at("answers").is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio System One API returned an invalid response object" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (!response_json.at("answers").contains(question_id))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio System One response is missing an answer for question: " + question_id });
                }
            }
            return response.body;
        }

        std::string CreateVllmBatchChat(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("messages")
                || !body.at("messages").is_array() || body.at("messages").empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM batch chat requires a non-empty model and conversations array" });
            }
            for (const nlohmann::json& conversation : body.at("messages"))
            {
                if (!conversation.is_array() || conversation.empty()
                    || std::any_of(conversation.begin(), conversation.end(), [](const nlohmann::json& message)
                    {
                        return !message.is_object() || !message.contains("role") || !message.at("role").is_string()
                            || !message.contains("content") || (!message.at("content").is_string() && !message.at("content").is_array());
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM batch chat conversations must be non-empty arrays of role/content messages" });
                }
            }
            if ((body.contains("stream") && (!body.at("stream").is_boolean() || body.at("stream").get<bool>()))
                || body.contains("tools") || (body.contains("n") && (!body.at("n").is_number_integer() || body.at("n") != 1)))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM batch chat does not support streaming/tools and requires n=1" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/chat/completions/batch", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("choices") || !response_json.at("choices").is_array()
                || response_json.at("choices").size() != body.at("messages").size())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM batch chat response must contain one choice for each conversation" });
            }
            return response.body;
        }
    } // namespace llm
} // namespace hermit
