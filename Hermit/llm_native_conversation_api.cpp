#include <algorithm>
#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "json_object_keys_internal.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "stream_buffer_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {
            public_api::HttpRequestData BuildLmstudioChatRequest(const Config& cfg, const nlohmann::json& body)
            {
                if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                    || body.at("model").get_ref<const std::string&>().empty() || !body.contains("input")
                    || (!body.at("input").is_string() && !body.at("input").is_array()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat requires a non-empty model and string or array input" });
                }
                if (body.contains("stream") && !body.at("stream").is_boolean())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat stream must be a boolean" });
                public_api::HttpTransportOptions options;
                options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
                options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
                if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
                auto request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                    "/api/v1/chat", body.dump(), std::move(options)) };
                request.content_type = "application/json";
                internal::AddApiHeaders(cfg, request);
                return request;
            }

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
                    || result.at("model_instance_id").get_ref<const std::string&>().empty()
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
                    && (!result.at("response_id").is_string() || result.at("response_id").get_ref<const std::string&>().empty()))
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
                    const std::string& type{ item.at("type").get_ref<const std::string&>() };
                    if ((type == "message" || type == "reasoning")
                        && (!item.contains("content") || !item.at("content").is_string()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio native chat message and reasoning items require string content" });
                    }
                    if (type == "tool_call")
                    {
                        if (!item.contains("tool") || !item.at("tool").is_string() || item.at("tool").get_ref<const std::string&>().empty()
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

            void ValidateLmstudioChatStreamEvent(std::string_view event_block, bool& saw_start,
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
                        std::string_view name{ line.substr(6) };
                        name.remove_prefix(std::min(name.find_first_not_of(' '), name.size()));
                        event_name.assign(name);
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
                nlohmann::json payload;
                try { payload = hermit::internal::ParseJsonWithUniqueKeys(data); }
                catch (const std::invalid_argument&)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat stream requires unique JSON keys and at most 128 nesting levels" });
                }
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
                        || payload.at("model_instance_id").get_ref<const std::string&>().empty())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio native chat stream chat.start requires model_instance_id" });
                    }
                    saw_start = true;
                }
                else if (event_name == "model_load.start" || event_name == "model_load.progress" || event_name == "model_load.end")
                {
                    if (!payload.contains("model_instance_id") || !payload.at("model_instance_id").is_string()
                        || payload.at("model_instance_id").get_ref<const std::string&>().empty())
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
                    if (!payload.contains("tool") || !payload.at("tool").is_string() || payload.at("tool").get_ref<const std::string&>().empty()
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
                std::size_t& scanned, std::size_t& next_normalize, bool& saw_start, bool& saw_end, bool& saw_error)
            {
                internal::FeedStreamChunks(pending, chunk, [&](std::size_t previous_size)
                {
                    internal::NormalizeAppendedStreamLineEndingsOnce(pending, previous_size, next_normalize, scanned);
                    const std::size_t normalized_size{ pending.size() };
                    internal::ConsumeStreamFrames(pending, scanned, [&](std::string_view frame)
                    {
                        ValidateLmstudioChatStreamEvent(frame, saw_start, saw_end, saw_error);
                    });
                    internal::AdjustStreamSearchAfterConsumption(next_normalize, normalized_size, pending.size());
                    return true;
                });
            }


        }
        std::string CreateLmstudioChat(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            const auto request{ BuildLmstudioChatRequest(cfg, body) };
            if (body.value("stream", false))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio native chat streaming requires the streaming executor" });
            }
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            ValidateLmstudioChatResult(response_json);
            return response.body;
        }

        std::string CreateLmstudioChat(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (body.is_object() && body.contains("stream") && body.at("stream").is_boolean() && body.at("stream").get<bool>())
            {
                const auto request{ BuildLmstudioChatRequest(cfg, body) };
                if (!stream_executor || !handler) throw std::invalid_argument{ "LM Studio native chat stream executor and handler are required" };
                std::string event_buffer;
                std::size_t scanned{};
                std::size_t next_normalize{};
                bool saw_start{};
                bool saw_end{};
                bool saw_error{};
                const public_api::HttpStreamHandler validating_handler{ [&handler, &event_buffer, &scanned, &next_normalize,
                    &saw_start, &saw_end, &saw_error](std::string_view chunk)
                {
                    ConsumeLmstudioChatStreamChunk(chunk, event_buffer, scanned, next_normalize, saw_start, saw_end, saw_error);
                    return handler(chunk);
                } };
                const public_api::HttpStreamResponseData response{ stream_executor(request, validating_handler) };
                public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
                if (response.stopped_by_handler) return {};
                if (!internal::IsEventStreamContentType(response.content_type))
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
