#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "stream_buffer_internal.hpp"
#include "token_usage_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {
            void ValidateOllamaChatMessage(const nlohmann::json& message)
            {
                if (!message.is_object() || !message.contains("role") || !message.at("role").is_string()
                    || (message.contains("content") && !message.at("content").is_string())
                    || (message.contains("tool_calls") && !message.at("tool_calls").is_array()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama chat messages require a role, optional string content, and optional tool_calls array" });
                }
                if (message.contains("tool_calls"))
                {
                    for (const nlohmann::json& tool_call : message.at("tool_calls"))
                    {
                        if (!tool_call.is_object() || !tool_call.contains("function")
                            || !tool_call.at("function").is_object() || !tool_call.at("function").contains("name")
                            || !tool_call.at("function").at("name").is_string()
                            || !tool_call.at("function").contains("arguments")
                            || !tool_call.at("function").at("arguments").is_object())
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "Ollama chat tool calls require function name and object arguments" });
                        }
                    }
                }
            }

            void ValidateOllamaChatRequest(const nlohmann::json& body)
            {
                if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                    || body.at("model").get<std::string>().empty() || !body.contains("messages")
                    || !body.at("messages").is_array() || body.at("messages").empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama chat requires a non-empty model and messages array" });
                }
                for (const nlohmann::json& message : body.at("messages")) ValidateOllamaChatMessage(message);
                if (body.contains("tools") && !body.at("tools").is_array())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{ "Ollama chat tools must be an array" });
                }
                if (body.contains("tools"))
                {
                    for (const nlohmann::json& tool : body.at("tools"))
                    {
                        if (!tool.is_object() || !tool.contains("type") || !tool.at("type").is_string()
                            || tool.at("type") != "function"
                            || !tool.contains("function") || !tool.at("function").is_object()
                            || !tool.at("function").contains("name") || !tool.at("function").at("name").is_string()
                            || !tool.at("function").contains("parameters") || !tool.at("function").at("parameters").is_object())
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "Ollama chat tools require type=function and function name/parameters" });
                        }
                    }
                }
            }

            void ValidateOllamaChatRecord(const nlohmann::json& chunk, bool& done)
            {
                if (!chunk.is_object() || !chunk.contains("model") || !chunk.at("model").is_string()
                    || chunk.at("model").get<std::string>().empty() || !chunk.contains("created_at")
                    || !chunk.at("created_at").is_string() || !chunk.contains("message")
                    || !chunk.at("message").is_object() || !chunk.contains("done") || !chunk.at("done").is_boolean())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama chat returned an invalid response record" });
                }
                ValidateOllamaChatMessage(chunk.at("message"));
                if (chunk.at("message").at("role") != "assistant")
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama chat response message role must be assistant" });
                }
                for (const char* field : { "total_duration", "load_duration", "prompt_eval_duration", "eval_duration" })
                {
                    if (chunk.contains(field) && (!chunk.at(field).is_number_integer()
                        || chunk.at(field).get<std::int64_t>() < 0))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama chat response metrics must be non-negative integers" });
                    }
                }
                try
                {
                    for (const char* field : { "prompt_eval_count", "prompt_eval_cached_count", "eval_count" })
                        if (chunk.contains(field) && chunk.at(field).is_null()) throw std::invalid_argument{ "Null count" };
                    static_cast<void>(internal::ParseOllamaTokenUsage(chunk));
                }
                catch (const std::invalid_argument&)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama chat token counts must be non-negative integers" });
                }
                if (chunk.contains("done_reason") && !chunk.at("done_reason").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama chat response done_reason must be a string" });
                }
                done = chunk.at("done").get<bool>();
            }

            void ValidateOllamaGenerateRequest(const nlohmann::json& body)
            {
                if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                    || body.at("model").get<std::string>().empty()
                    || (body.contains("prompt") && !body.at("prompt").is_string())
                    || (body.contains("stream") && !body.at("stream").is_boolean()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama generate requires a non-empty model, optional string prompt, and optional boolean stream" });
                }
            }

            void ValidateOllamaGenerateRecord(const nlohmann::json& chunk, bool& done)
            {
                if (!chunk.is_object() || !chunk.contains("model") || !chunk.at("model").is_string()
                    || chunk.at("model").get<std::string>().empty() || !chunk.contains("created_at")
                    || !chunk.at("created_at").is_string() || !chunk.contains("response")
                    || !chunk.at("response").is_string() || !chunk.contains("done") || !chunk.at("done").is_boolean()
                    || (chunk.contains("thinking") && !chunk.at("thinking").is_string()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama generate returned an invalid response record" });
                }
                for (const char* field : { "total_duration", "load_duration", "prompt_eval_duration", "eval_duration" })
                {
                    if (chunk.contains(field) && (!chunk.at(field).is_number_integer()
                        || chunk.at(field).get<std::int64_t>() < 0))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama generate response metrics must be non-negative integers" });
                    }
                }
                try
                {
                    for (const char* field : { "prompt_eval_count", "prompt_eval_cached_count", "eval_count" })
                        if (chunk.contains(field) && chunk.at(field).is_null()) throw std::invalid_argument{ "Null count" };
                    static_cast<void>(internal::ParseOllamaTokenUsage(chunk));
                }
                catch (const std::invalid_argument&)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama generate token counts must be non-negative integers" });
                }
                if (chunk.contains("done_reason") && !chunk.at("done_reason").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama generate response done_reason must be a string" });
                }
                done = chunk.at("done").get<bool>();
            }

            public_api::HttpRequestData MakeOllamaGenerateRequest(const Config& cfg, const nlohmann::json& body)
            {
                public_api::HttpTransportOptions options;
                options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
                options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
                if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
                public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                    cfg.backend_connection.host, cfg.backend_connection.port, "/api/generate", body.dump(), std::move(options)) };
                request.content_type = "application/json";
                internal::AddApiHeaders(cfg, request);
                return request;
            }        }
        std::string CreateOllamaChat(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            ValidateOllamaChatRequest(body);
            if (body.contains("stream") && (!body.at("stream").is_boolean() || body.at("stream").get<bool>()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama chat streaming requires the streaming executor" });
            }
            nlohmann::json request_body = body ;
            request_body["stream"] = false;
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/chat", request_body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            bool done{};
            ValidateOllamaChatRecord(response_json, done);
            if (!done)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama non-streaming chat response must be terminal" });
            }
            return response.body;
        }

        std::string CreateOllamaChat(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            ValidateOllamaChatRequest(body);
            if (!body.contains("stream") || !body.at("stream").is_boolean() || !body.at("stream").get<bool>())
            {
                return CreateOllamaChat(cfg, executor);
            }
            if (!stream_executor || !handler) throw std::invalid_argument{ "Ollama chat stream executor and handler are required" };

            nlohmann::json request_body = body ;
            request_body["stream"] = true;
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/chat", request_body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);

            std::string pending{};
            bool saw_chunk{};
            bool saw_done{};
            const public_api::HttpStreamHandler validator{ [&](std::string_view chunk)
            {
                internal::AppendStreamEvent(pending, chunk);
                std::size_t line_end{};
                while ((line_end = pending.find('\n')) != std::string::npos)
                {
                    std::string line{ pending.substr(0, line_end + 1) };
                    pending.erase(0, line_end + 1);
                    std::string_view json_line{ line };
                    if (!json_line.empty() && json_line.back() == '\n') json_line.remove_suffix(1);
                    if (!json_line.empty() && json_line.back() == '\r') json_line.remove_suffix(1);
                    if (json_line.empty() || saw_done)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama chat stream contains an empty line or data after its terminal chunk" });
                    }
                    const nlohmann::json stream_chunk = nlohmann::json::parse(json_line);
                    bool chunk_done{};
                    ValidateOllamaChatRecord(stream_chunk, chunk_done);
                    saw_chunk = true;
                    saw_done = chunk_done;
                    if (!handler(line)) return false;
                }
                return true;
            } };

            const public_api::HttpStreamResponseData response{ stream_executor(request, validator) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
            if (response.stopped_by_handler) return {};
            std::string content_type{ response.content_type.substr(0, response.content_type.find(';')) };
            std::transform(content_type.begin(), content_type.end(), content_type.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (content_type != "application/x-ndjson")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama chat streaming API did not return application/x-ndjson" });
            }
            if (!pending.empty() || !saw_chunk || !saw_done)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama chat stream ended without a complete terminal NDJSON chunk" });
            }
            return {};
        }

        std::string CreateOllamaGenerate(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            ValidateOllamaGenerateRequest(body);
            if (body.value("stream", false))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama generate streaming requires the streaming executor" });
            }
            body["stream"] = false;
            const public_api::HttpResponseData response{ executor(MakeOllamaGenerateRequest(cfg, body)) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            bool done{};
            ValidateOllamaGenerateRecord(response_json, done);
            if (!done)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama non-streaming generate response must be terminal" });
            }
            return response.body;
        }

        std::string CreateOllamaGenerate(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            ValidateOllamaGenerateRequest(body);
            if (body.contains("stream") && !body.at("stream").get<bool>()) return CreateOllamaGenerate(cfg, executor);
            if (!stream_executor || !handler) throw std::invalid_argument{ "Ollama generate stream executor and handler are required" };
            body["stream"] = true;

            std::string pending{};
            bool saw_record{};
            bool saw_done{};
            const public_api::HttpStreamHandler validator{ [&](std::string_view bytes)
            {
                pending.append(bytes);
                std::size_t line_end{};
                while ((line_end = pending.find('\n')) != std::string::npos)
                {
                    std::string line{ pending.substr(0, line_end + 1) };
                    pending.erase(0, line_end + 1);
                    std::string_view json_line{ line };
                    json_line.remove_suffix(1);
                    if (!json_line.empty() && json_line.back() == '\r') json_line.remove_suffix(1);
                    if (json_line.empty() || saw_done)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama generate stream contains an empty line or data after its terminal record" });
                    }
                    const nlohmann::json record = nlohmann::json::parse(json_line);
                    bool record_done{};
                    ValidateOllamaGenerateRecord(record, record_done);
                    saw_record = true;
                    saw_done = record_done;
                    if (!handler(line)) return false;
                }
                return true;
            } };
            const public_api::HttpStreamResponseData response{ stream_executor(MakeOllamaGenerateRequest(cfg, body), validator) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
            std::string content_type{ response.content_type.substr(0, response.content_type.find(';')) };
            std::transform(content_type.begin(), content_type.end(), content_type.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (content_type != "application/x-ndjson" || !pending.empty() || !saw_record || !saw_done)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama generate stream requires application/x-ndjson and a complete terminal record" });
            }
            return {};
        }

    } // namespace llm
} // namespace hermit
