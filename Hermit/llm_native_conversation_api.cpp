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
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {
            void ValidateLmstudioProviderInfo(const nlohmann::json& provider_info)
            {
                if (!provider_info.is_object() || !provider_info.contains("type") || !provider_info.at("type").is_string()
                    || (provider_info.at("type") != "plugin" && provider_info.at("type") != "ephemeral_mcp")
                    || (provider_info.contains("plugin_id") && !provider_info.at("plugin_id").is_string())
                    || (provider_info.contains("server_label") && !provider_info.at("server_label").is_string()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat provider_info has an invalid provider type or identifier" });
                }
            }

            void ValidateLmstudioToolFailure(const nlohmann::json& reason, const nlohmann::json& metadata)
            {
                if (!reason.is_string() || !metadata.is_object() || !metadata.contains("type")
                    || !metadata.at("type").is_string()
                    || (metadata.at("type") != "invalid_name" && metadata.at("type") != "invalid_arguments")
                    || !metadata.contains("tool_name") || !metadata.at("tool_name").is_string()
                    || (metadata.contains("arguments") && !metadata.at("arguments").is_object()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat tool failure has invalid reason or metadata" });
                }
                if (metadata.contains("provider_info")) ValidateLmstudioProviderInfo(metadata.at("provider_info"));
            }

            void ValidateLmstudioChatResult(const nlohmann::json& result)
            {
                if (!result.is_object() || !result.contains("model_instance_id")
                    || !result.at("model_instance_id").is_string()
                    || result.at("model_instance_id").get<std::string>().empty()
                    || !result.contains("output") || !result.at("output").is_array()
                    || !result.contains("stats") || !result.at("stats").is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat response requires model_instance_id, output, and stats" });
                }
                for (const char* field : { "input_tokens", "total_output_tokens", "reasoning_output_tokens",
                    "tokens_per_second", "time_to_first_token_seconds" })
                {
                    if (!result.at("stats").contains(field) || !result.at("stats").at(field).is_number()
                        || result.at("stats").at(field).get<double>() < 0.0)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio native chat stats require non-negative token and timing values" });
                    }
                }
                if (result.at("stats").contains("model_load_time_seconds")
                    && (!result.at("stats").at("model_load_time_seconds").is_number()
                        || result.at("stats").at("model_load_time_seconds").get<double>() < 0.0))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat model_load_time_seconds must be a non-negative number" });
                }
                if (result.contains("response_id")
                    && (!result.at("response_id").is_string() || result.at("response_id").get<std::string>().empty()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat response_id must be a non-empty string when present" });
                }
                for (const nlohmann::json& item : result.at("output"))
                {
                    if (!item.is_object() || !item.contains("type") || !item.at("type").is_string())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio native chat output items require a string type" });
                    }
                    const std::string type{ item.at("type").get<std::string>() };
                    if ((type == "message" || type == "reasoning")
                        && (!item.contains("content") || !item.at("content").is_string()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio native chat message and reasoning items require string content" });
                    }
                    if (type == "tool_call")
                    {
                        if (!item.contains("tool") || !item.at("tool").is_string() || item.at("tool").get<std::string>().empty()
                            || !item.contains("arguments") || !item.at("arguments").is_object()
                            || !item.contains("output") || !item.at("output").is_string() || !item.contains("provider_info"))
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "LM Studio native chat tool_call items require a tool, object arguments, output, and provider_info" });
                        }
                        ValidateLmstudioProviderInfo(item.at("provider_info"));
                    }
                    if (type == "invalid_tool_call")
                    {
                        if (!item.contains("reason") || !item.contains("metadata"))
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "LM Studio native chat invalid_tool_call item has invalid reason or metadata" });
                        }
                        ValidateLmstudioToolFailure(item.at("reason"), item.at("metadata"));
                    }
                    if (type != "message" && type != "reasoning" && type != "tool_call" && type != "invalid_tool_call")
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio native chat returned an unsupported output item type" });
                    }
                }
            }

            void ValidateLmstudioChatStreamEvent(const std::string& event_block, bool& saw_start,
                bool& saw_end, bool& saw_error)
            {
                std::string event_name;
                std::string data;
                std::size_t line_start{};
                while (line_start <= event_block.size())
                {
                    const std::size_t line_end{ event_block.find('\n', line_start) };
                    const std::string_view line{ event_block.data() + line_start,
                        (line_end == std::string::npos ? event_block.size() : line_end) - line_start };
                    if (line.starts_with("event:"))
                    {
                        event_name = line.substr(6);
                        while (!event_name.empty() && event_name.front() == ' ') event_name.erase(0, 1);
                    }
                    else if (line.starts_with("data:"))
                    {
                        if (!data.empty()) data.push_back('\n');
                        std::string_view data_line{ line.substr(5) };
                        if (!data_line.empty() && data_line.front() == ' ') data_line.remove_prefix(1);
                        data.append(data_line);
                    }
                    if (line_end == std::string::npos) break;
                    line_start = line_end + 1;
                }
                if (event_name.empty() && data.empty()) return;
                const nlohmann::json payload = nlohmann::json::parse(data);
                if (!payload.is_object() || !payload.contains("type") || !payload.at("type").is_string()
                    || payload.at("type").get<std::string>() != event_name)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat stream event name and data type must match" });
                }
                if (saw_end || (!saw_start && event_name != "chat.start")
                    || (saw_start && event_name == "chat.start"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat stream must begin with one chat.start and end with chat.end" });
                }
                if (event_name == "chat.start")
                {
                    if (!payload.contains("model_instance_id") || !payload.at("model_instance_id").is_string()
                        || payload.at("model_instance_id").get<std::string>().empty())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio native chat stream chat.start requires model_instance_id" });
                    }
                    saw_start = true;
                }
                else if (event_name == "model_load.start" || event_name == "model_load.progress" || event_name == "model_load.end")
                {
                    if (!payload.contains("model_instance_id") || !payload.at("model_instance_id").is_string()
                        || payload.at("model_instance_id").get<std::string>().empty())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio model_load events require a non-empty model_instance_id" });
                    }
                    if (event_name == "model_load.progress"
                        && (!payload.contains("progress") || !payload.at("progress").is_number()
                            || payload.at("progress").get<double>() < 0.0 || payload.at("progress").get<double>() > 1.0))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio model_load.progress requires progress from 0 through 1" });
                    }
                    if (event_name == "model_load.end"
                        && (!payload.contains("load_time_seconds") || !payload.at("load_time_seconds").is_number()
                            || payload.at("load_time_seconds").get<double>() < 0.0))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio model_load.end requires a non-negative load_time_seconds" });
                    }
                }
                else if (event_name == "prompt_processing.progress")
                {
                    if (!payload.contains("progress") || !payload.at("progress").is_number()
                        || payload.at("progress").get<double>() < 0.0 || payload.at("progress").get<double>() > 1.0)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio prompt_processing.progress requires progress from 0 through 1" });
                    }
                }
                else if (event_name == "reasoning.delta" || event_name == "message.delta")
                {
                    if (!payload.contains("content") || !payload.at("content").is_string())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio reasoning.delta and message.delta events require string content" });
                    }
                }
                else if (event_name == "tool_call.start" || event_name == "tool_call.arguments" || event_name == "tool_call.success")
                {
                    if (!payload.contains("tool") || !payload.at("tool").is_string() || payload.at("tool").get<std::string>().empty()
                        || !payload.contains("provider_info"))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio tool_call events require a tool name and provider_info" });
                    }
                    ValidateLmstudioProviderInfo(payload.at("provider_info"));
                    if (event_name != "tool_call.start"
                        && (!payload.contains("arguments") || !payload.at("arguments").is_object()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio tool_call.arguments and tool_call.success events require object arguments" });
                    }
                    if (event_name == "tool_call.success" && (!payload.contains("output") || !payload.at("output").is_string()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio tool_call.success requires string output" });
                    }
                }
                else if (event_name == "tool_call.failure")
                {
                    if (!payload.contains("reason") || !payload.contains("metadata"))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio tool_call.failure requires reason and metadata" });
                    }
                    ValidateLmstudioToolFailure(payload.at("reason"), payload.at("metadata"));
                }
                else if (event_name == "error")
                {
                    if (!payload.contains("error") || !payload.at("error").is_object()
                        || !payload.at("error").contains("type") || !payload.at("error").at("type").is_string()
                        || !payload.at("error").contains("message") || !payload.at("error").at("message").is_string()
                        || (payload.at("error").at("type") != "invalid_request" && payload.at("error").at("type") != "unknown"
                            && payload.at("error").at("type") != "mcp_connection_error"
                            && payload.at("error").at("type") != "plugin_connection_error"
                            && payload.at("error").at("type") != "not_implemented"
                            && payload.at("error").at("type") != "model_not_found"
                            && payload.at("error").at("type") != "job_not_found"
                            && payload.at("error").at("type") != "internal_error")
                        || (payload.at("error").contains("code") && !payload.at("error").at("code").is_string())
                        || (payload.at("error").contains("param") && !payload.at("error").at("param").is_string()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio native chat error event has an invalid error payload" });
                    }
                    saw_error = true;
                }
                else if (event_name == "chat.end")
                {
                    if (!payload.contains("result"))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio native chat stream chat.end requires a result object" });
                    }
                    ValidateLmstudioChatResult(payload.at("result"));
                    saw_end = true;
                }
                else if (event_name != "prompt_processing.start" && event_name != "prompt_processing.end"
                    && event_name != "reasoning.start" && event_name != "reasoning.end"
                    && event_name != "message.start" && event_name != "message.end")
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat stream returned an unsupported event type" });
                }
            }

            void ConsumeLmstudioChatStreamChunk(std::string_view chunk, std::string& pending,
                bool& saw_start, bool& saw_end, bool& saw_error)
            {
                pending.append(chunk);
                std::size_t carriage_return{};
                while ((carriage_return = pending.find("\r\n", carriage_return)) != std::string::npos)
                {
                    pending.replace(carriage_return, 2, "\n");
                    ++carriage_return;
                }
                std::size_t event_end{};
                while ((event_end = pending.find("\n\n")) != std::string::npos)
                {
                    ValidateLmstudioChatStreamEvent(pending.substr(0, event_end), saw_start, saw_end, saw_error);
                    pending.erase(0, event_end + 2);
                }
            }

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
                for (const char* field : { "total_duration", "load_duration", "prompt_eval_count", "prompt_eval_duration",
                    "prompt_eval_cached_count", "eval_count", "eval_duration" })
                {
                    if (chunk.contains(field) && (!chunk.at(field).is_number_integer()
                        || chunk.at(field).get<std::int64_t>() < 0))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama chat response metrics must be non-negative integers" });
                    }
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
                for (const char* field : { "total_duration", "load_duration", "prompt_eval_count", "prompt_eval_duration",
                    "prompt_eval_cached_count", "eval_count", "eval_duration" })
                {
                    if (chunk.contains(field) && (!chunk.at(field).is_number_integer()
                        || chunk.at(field).get<std::int64_t>() < 0))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama generate response metrics must be non-negative integers" });
                    }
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
            }
        }
        std::string CreateLmstudioChat(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/v1/chat", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            ValidateLmstudioChatResult(response_json);
            return response.body;
        }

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
                pending.append(chunk);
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

        std::string CreateLmstudioChat(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
                if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
                public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                    cfg.backend_connection.host, cfg.backend_connection.port, "/api/v1/chat", body.dump(), std::move(options)) };
                request.content_type = "application/json";
                internal::AddApiHeaders(cfg, request);
                std::string event_buffer;
                bool saw_start{};
                bool saw_end{};
                bool saw_error{};
                const public_api::HttpStreamHandler validating_handler{ [&handler, &event_buffer,
                    &saw_start, &saw_end, &saw_error](std::string_view chunk)
                {
                    ConsumeLmstudioChatStreamChunk(chunk, event_buffer, saw_start, saw_end, saw_error);
                    return handler(chunk);
                } };
                const public_api::HttpStreamResponseData response{ stream_executor(request, validating_handler) };
                public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
                if (response.content_type.find("text/event-stream") == std::string::npos)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat streaming API did not return text/event-stream" });
                }
                if (!event_buffer.empty() || !saw_start || !saw_end)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat stream requires complete chat.start and chat.end events" });
                }
                if (saw_error)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat stream reported an error event" });
                }
                return {};
            }
            return CreateLmstudioChat(cfg, executor);
        }

    } // namespace llm
} // namespace hermit
