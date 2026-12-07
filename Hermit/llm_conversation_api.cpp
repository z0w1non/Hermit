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
#include "llm.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_adapter.hpp"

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

            void ValidateAnthropicMessagesRequest(const nlohmann::json& body, bool require_model,
                bool require_max_tokens, bool allow_empty_messages)
            {
                if (!body.is_object()
                    || (require_model && (!body.contains("model") || !body.at("model").is_string()
                        || body.at("model").get<std::string>().empty()))
                    || (require_max_tokens && (!body.contains("max_tokens") || !body.at("max_tokens").is_number_integer()
                        || body.at("max_tokens").get<std::int64_t>() <= 0))
                    || !body.contains("messages") || !body.at("messages").is_array()
                    || (!allow_empty_messages && body.at("messages").empty()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic Messages requires a messages array; model and positive max_tokens are required by this operation" });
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
            }

            void ValidateOllamaAnthropicMessagesRequest(const nlohmann::json& body)
            {
                if (body.contains("tool_choice") || body.contains("metadata"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama Anthropic Messages does not support tool_choice or metadata" });
                }
                const auto has_cache_control = [](const auto& self, const nlohmann::json& value) -> bool
                {
                    if (value.is_object())
                    {
                        if (value.contains("cache_control")) return true;
                        return std::any_of(value.begin(), value.end(), [&self](const auto& entry)
                        {
                            return self(self, entry);
                        });
                    }
                    if (value.is_array())
                    {
                        return std::any_of(value.begin(), value.end(), [&self](const nlohmann::json& item)
                        {
                            return self(self, item);
                        });
                    }
                    return false;
                };
                if (has_cache_control(has_cache_control, body))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama Anthropic Messages does not support cache_control blocks" });
                }
            }

            void ValidateOllamaAnthropicMessagesResponse(const nlohmann::json& response)
            {
                if (!response.contains("stop_reason") || !response.at("stop_reason").is_string()
                    || (response.at("stop_reason") != "end_turn" && response.at("stop_reason") != "max_tokens"
                        && response.at("stop_reason") != "tool_use")
                    || !response.contains("usage") || !response.at("usage").is_object()
                    || !response.at("usage").contains("input_tokens") || !response.at("usage").at("input_tokens").is_number_integer()
                    || response.at("usage").at("input_tokens").get<std::int64_t>() < 0
                    || !response.at("usage").contains("output_tokens") || !response.at("usage").at("output_tokens").is_number_integer()
                    || response.at("usage").at("output_tokens").get<std::int64_t>() < 0)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama Anthropic Messages response requires a valid stop_reason and non-negative token usage" });
                }
                for (const nlohmann::json& block : response.at("content"))
                {
                    if (!block.is_object() || !block.contains("type") || !block.at("type").is_string())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama Anthropic Messages response contains an invalid content block" });
                    }
                    const std::string type{ block.at("type").get<std::string>() };
                    if ((type == "text" && (!block.contains("text") || !block.at("text").is_string()))
                        || (type == "thinking" && (!block.contains("thinking") || !block.at("thinking").is_string()))
                        || (type == "tool_use" && (!block.contains("id") || !block.at("id").is_string()
                            || !block.contains("name") || !block.at("name").is_string()
                            || !block.contains("input") || !block.at("input").is_object()))
                        || (type != "text" && type != "thinking" && type != "tool_use"))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama Anthropic Messages response contains an unsupported or invalid content block" });
                    }
                }
            }

            void ValidateTgAnthropicMessagesResponse(const nlohmann::json& response)
            {
                if (!response.contains("stop_reason") || !response.at("stop_reason").is_string()
                    || !response.contains("stop_sequence")
                    || (!response.at("stop_sequence").is_null() && !response.at("stop_sequence").is_string())
                    || !response.contains("usage") || !response.at("usage").is_object()
                    || !response.at("usage").contains("input_tokens")
                    || !response.at("usage").at("input_tokens").is_number_integer()
                    || response.at("usage").at("input_tokens").get<std::int64_t>() < 0
                    || !response.at("usage").contains("output_tokens")
                    || !response.at("usage").at("output_tokens").is_number_integer()
                    || response.at("usage").at("output_tokens").get<std::int64_t>() < 0)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI Anthropic Messages response requires stop metadata and non-negative token usage" });
                }
                for (const nlohmann::json& block : response.at("content"))
                {
                    if (!block.is_object() || !block.contains("type") || !block.at("type").is_string())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic Messages response contains an invalid content block" });
                    }
                    const std::string type{ block.at("type").get<std::string>() };
                    if ((type == "text" && (!block.contains("text") || !block.at("text").is_string()))
                        || (type == "thinking" && (!block.contains("thinking") || !block.at("thinking").is_string()))
                        || (type == "tool_use" && (!block.contains("id") || !block.at("id").is_string()
                            || block.at("id").get<std::string>().empty() || !block.contains("name")
                            || !block.at("name").is_string() || block.at("name").get<std::string>().empty()
                            || !block.contains("input") || !block.at("input").is_object()))
                        || (type != "text" && type != "thinking" && type != "tool_use"))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic Messages response contains an unsupported or invalid content block" });
                    }
                }
            }

            struct AnthropicSseState
            {
                bool saw_message_start{};
                bool saw_message_delta{};
                bool saw_message_stop{};
                bool saw_error{};
                bool has_open_content_block{};
                bool consumer_cancelled{};
                std::size_t next_content_block_index{};
                std::size_t open_content_block_index{};
                std::string open_content_block_type;
            };

            void ValidateTgAnthropicSseEvent(AnthropicSseState& state, std::string_view event)
            {
                std::string event_name;
                std::string data;
                std::size_t line_start{};
                while (line_start <= event.size())
                {
                    const std::size_t line_end{ event.find('\n', line_start) };
                    const std::size_t line_size{ (line_end == std::string_view::npos ? event.size() : line_end) - line_start };
                    std::string_view line{ event.substr(line_start, line_size) };
                    if (line.ends_with('\r')) line.remove_suffix(1);
                    if (line.starts_with("event:"))
                    {
                        std::string_view value{ line.substr(6) };
                        if (value.starts_with(' ')) value.remove_prefix(1);
                        event_name.assign(value);
                    }
                    else if (line.starts_with("data:"))
                    {
                        std::string_view value{ line.substr(5) };
                        if (value.starts_with(' ')) value.remove_prefix(1);
                        if (!data.empty()) data.push_back('\n');
                        data.append(value);
                    }
                    if (line_end == std::string_view::npos) break;
                    line_start = line_end + 1;
                }
                if (data.empty()) return;

                const nlohmann::json value = nlohmann::json::parse(data);
                if (!value.is_object() || !value.contains("type") || !value.at("type").is_string())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI Anthropic stream data must contain an event type" });
                const std::string type{ value.at("type").get<std::string>() };
                if (!event_name.empty() && event_name != type)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI Anthropic SSE event name and JSON type must match" });
                if (state.saw_message_stop)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI Anthropic stream emitted data after message_stop" });

                if (type == "error")
                {
                    if (state.saw_error || !value.contains("error") || !value.at("error").is_object()
                        || !value.at("error").contains("type") || !value.at("error").at("type").is_string()
                        || !value.at("error").contains("message") || !value.at("error").at("message").is_string())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic error event requires error type and message" });
                    state.saw_error = true;
                    return;
                }
                if (state.saw_error)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI Anthropic stream emitted a normal event after an error" });

                const auto has_non_negative_integer = [](const nlohmann::json& object, std::string_view key)
                {
                    return object.is_object() && object.contains(key) && object.at(key).is_number_integer()
                        && !object.at(key).is_number_unsigned() ? object.at(key).get<std::int64_t>() >= 0
                        : object.is_object() && object.contains(key) && object.at(key).is_number_unsigned();
                };
                const auto has_index = [&value](std::size_t expected)
                {
                    return value.contains("index") && value.at("index").is_number_integer()
                        && value.at("index").get<std::uint64_t>() == expected;
                };
                if (type == "ping")
                {
                    if (!state.saw_message_start || state.saw_message_delta)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic ping event is out of order" });
                }
                else if (type == "message_start")
                {
                    if (state.saw_message_start || !value.contains("message") || !value.at("message").is_object())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic message_start requires a message object" });
                    const nlohmann::json& message{ value.at("message") };
                    if (!message.contains("id") || !message.at("id").is_string() || message.at("id").get<std::string>().empty()
                        || !message.contains("type") || message.at("type") != "message"
                        || !message.contains("role") || message.at("role") != "assistant"
                        || !message.contains("content") || !message.at("content").is_array()
                        || !message.contains("model") || !message.at("model").is_string()
                        || !message.contains("stop_reason") || !message.at("stop_reason").is_null()
                        || !message.contains("stop_sequence") || !message.at("stop_sequence").is_null()
                        || !message.contains("usage") || !has_non_negative_integer(message.at("usage"), "input_tokens")
                        || !has_non_negative_integer(message.at("usage"), "output_tokens"))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic message_start contains an invalid message" });
                    state.saw_message_start = true;
                }
                else if (type == "content_block_start")
                {
                    if (!state.saw_message_start || state.saw_message_delta || state.has_open_content_block
                        || !has_index(state.next_content_block_index) || !value.contains("content_block")
                        || !value.at("content_block").is_object())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic content_block_start is out of order or malformed" });
                    const nlohmann::json& block{ value.at("content_block") };
                    if (!block.contains("type") || !block.at("type").is_string())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic content block requires a type" });
                    const std::string block_type{ block.at("type").get<std::string>() };
                    if ((block_type == "text" && (!block.contains("text") || !block.at("text").is_string()))
                        || (block_type == "thinking" && (!block.contains("thinking") || !block.at("thinking").is_string()))
                        || (block_type == "tool_use" && (!block.contains("id") || !block.at("id").is_string()
                            || block.at("id").get<std::string>().empty() || !block.contains("name")
                            || !block.at("name").is_string() || block.at("name").get<std::string>().empty()
                            || !block.contains("input") || !block.at("input").is_object()))
                        || (block_type != "text" && block_type != "thinking" && block_type != "tool_use"))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic stream contains an unsupported or invalid content block" });
                    state.has_open_content_block = true;
                    state.open_content_block_index = state.next_content_block_index;
                    state.open_content_block_type = block_type;
                }
                else if (type == "content_block_delta")
                {
                    if (!state.saw_message_start || !state.has_open_content_block || !has_index(state.open_content_block_index)
                        || !value.contains("delta") || !value.at("delta").is_object()
                        || !value.at("delta").contains("type") || !value.at("delta").at("type").is_string())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic content_block_delta is out of order or malformed" });
                    const nlohmann::json& delta{ value.at("delta") };
                    const std::string delta_type{ delta.at("type").get<std::string>() };
                    if ((delta_type == "text_delta" && (state.open_content_block_type != "text"
                            || !delta.contains("text") || !delta.at("text").is_string()))
                        || (delta_type == "thinking_delta" && (state.open_content_block_type != "thinking"
                            || !delta.contains("thinking") || !delta.at("thinking").is_string()))
                        || (delta_type == "signature_delta" && (state.open_content_block_type != "thinking"
                            || !delta.contains("signature") || !delta.at("signature").is_string()))
                        || (delta_type == "input_json_delta" && (state.open_content_block_type != "tool_use"
                            || !delta.contains("partial_json") || !delta.at("partial_json").is_string()))
                        || (delta_type != "text_delta" && delta_type != "thinking_delta"
                            && delta_type != "signature_delta" && delta_type != "input_json_delta"))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic content_block_delta has an invalid delta" });
                }
                else if (type == "content_block_stop")
                {
                    if (!state.has_open_content_block || !has_index(state.open_content_block_index))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic content_block_stop has no matching start" });
                    state.has_open_content_block = false;
                    state.open_content_block_type.clear();
                    ++state.next_content_block_index;
                }
                else if (type == "message_delta")
                {
                    if (!state.saw_message_start || state.saw_message_delta || state.has_open_content_block
                        || !value.contains("delta") || !value.at("delta").is_object()
                        || !value.at("delta").contains("stop_reason") || !value.at("delta").at("stop_reason").is_string()
                        || !value.at("delta").contains("stop_sequence")
                        || (!value.at("delta").at("stop_sequence").is_null()
                            && !value.at("delta").at("stop_sequence").is_string())
                        || !value.contains("usage") || !has_non_negative_integer(value.at("usage"), "output_tokens"))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic message_delta is out of order or malformed" });
                    state.saw_message_delta = true;
                }
                else if (type == "message_stop")
                {
                    if (!state.saw_message_delta || state.has_open_content_block)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic message_stop requires a completed message_delta" });
                    state.saw_message_stop = true;
                }
                else
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI Anthropic stream contains an unsupported event type" });
                }
            }

            void ConsumeTgAnthropicSseEvents(std::string& event_buffer, AnthropicSseState& state, bool flush)
            {
                std::size_t event_end{};
                while ((event_end = event_buffer.find("\n\n")) != std::string::npos)
                {
                    ValidateTgAnthropicSseEvent(state, std::string_view{ event_buffer }.substr(0, event_end));
                    event_buffer.erase(0, event_end + 2);
                }
                if (flush && !event_buffer.empty())
                {
                    ValidateTgAnthropicSseEvent(state, event_buffer);
                    event_buffer.clear();
                }
            }

            struct OpenAiResponsesSseState
            {
                std::string event_buffer;
                bool saw_terminal_event{};
                bool saw_error_event{};
                bool consumer_cancelled{};
            };

            void ValidateOpenAiResponsesSseEvent(OpenAiResponsesSseState& state, const std::string_view event)
            {
                std::string event_name;
                std::string data;
                std::size_t line_start{};
                while (line_start <= event.size())
                {
                    const std::size_t line_end{ event.find('\n', line_start) };
                    const std::size_t line_size{ (line_end == std::string_view::npos ? event.size() : line_end) - line_start };
                    std::string_view line{ event.substr(line_start, line_size) };
                    if (line.ends_with('\r')) line.remove_suffix(1);
                    if (!line.empty() && !line.starts_with(':'))
                    {
                        const std::size_t separator{ line.find(':') };
                        const std::string_view field{ line.substr(0, separator) };
                        std::string_view value{ separator == std::string_view::npos
                            ? std::string_view{} : line.substr(separator + 1) };
                        if (value.starts_with(' ')) value.remove_prefix(1);
                        if (field == "event") event_name.assign(value);
                        else if (field == "data")
                        {
                            if (!data.empty()) data.push_back('\n');
                            data.append(value);
                        }
                    }
                    if (line_end == std::string_view::npos) break;
                    line_start = line_end + 1;
                }
                if (event_name.empty() && data.empty()) return;
                if (data.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenAI Responses SSE event requires a JSON data field" });
                }
                nlohmann::json payload;
                try
                {
                    payload = nlohmann::json::parse(data);
                }
                catch (const nlohmann::json::exception&)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenAI Responses SSE data must contain valid JSON" });
                }
                if (!payload.is_object() || !payload.contains("type") || !payload.at("type").is_string()
                    || payload.at("type").get_ref<const std::string&>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenAI Responses SSE data must contain a non-empty string type" });
                }
                const std::string& type{ payload.at("type").get_ref<const std::string&>() };
                if (!event_name.empty() && event_name != type)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenAI Responses SSE event name must match its JSON type" });
                }
                if (state.saw_terminal_event)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenAI Responses SSE stream emitted an event after its terminal event" });
                }
                if (type == "response.completed" || type == "response.failed" || type == "response.incomplete"
                    || type == "error")
                {
                    state.saw_terminal_event = true;
                    state.saw_error_event = type == "response.failed" || type == "error";
                }
            }

            void ConsumeOpenAiResponsesSseEvents(OpenAiResponsesSseState& state, const bool flush)
            {
                for (;;)
                {
                    const std::size_t lf_end{ state.event_buffer.find("\n\n") };
                    const std::size_t crlf_end{ state.event_buffer.find("\r\n\r\n") };
                    if (lf_end == std::string::npos && crlf_end == std::string::npos) break;
                    const bool crlf{ crlf_end != std::string::npos
                        && (lf_end == std::string::npos || crlf_end <= lf_end) };
                    const std::size_t event_end{ crlf ? crlf_end : lf_end };
                    ValidateOpenAiResponsesSseEvent(state,
                        std::string_view{ state.event_buffer }.substr(0, event_end));
                    state.event_buffer.erase(0, event_end + (crlf ? 4U : 2U));
                }
                if (flush && !state.event_buffer.empty())
                {
                    // SSE dispatches an event only after its blank-line terminator.
                    // An unterminated trailing frame is discarded at end of stream.
                    state.event_buffer.clear();
                }
            }

            void AddAnthropicMessagesHeaders(const Config& cfg, public_api::HttpRequestData& request)
            {
                internal::AddApiHeaders(cfg, request);
                if (cfg.llm.backend_name != "ollama") return;
                const bool has_version{ std::any_of(request.headers.begin(), request.headers.end(), [](const auto& header)
                {
                    std::string name{ header.first };
                    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char character)
                    {
                        return static_cast<char>(std::tolower(character));
                    });
                    return name == "anthropic-version";
                }) };
                if (!has_version) request.headers.emplace("anthropic-version", "2023-06-01");
            }

            void AddAnthropicMessagesAuthentication(public_api::HttpRequestData& request, const Config& cfg)
            {
                if (cfg.backend_connection.api_key.empty()) return;
                if (cfg.llm.backend_name == "vllm" || cfg.llm.backend_name == "llama-cpp" || cfg.llm.backend_name == "ollama"
                    || cfg.llm.backend_name == "koboldcpp")
                {
                    request.options.authorization = "Bearer " + cfg.backend_connection.api_key;
                }
                else
                {
                    request.headers.emplace("x-api-key", cfg.backend_connection.api_key);
                }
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

        std::string CreateOpenAiResponse(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI Responses request requires a non-empty model and string or array input" });
            }
            if (cfg.llm.backend_name == "ollama" && (body.contains("previous_response_id") || body.contains("conversation")))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama Responses supports stateless requests; previous_response_id and conversation are unsupported" });
            }
            if (body.contains("stream") && !body.at("stream").is_boolean())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI Responses stream must be a boolean" });
            }
            if (body.value("stream", false))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI Responses streaming is not supported by this command" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            const std::string target{ (cfg.llm.backend_name == "llama-cpp" || cfg.llm.backend_name == "koboldcpp")
                && cfg.llm.api_path == "/responses"
                ? "/responses" : "/v1/responses" };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
                || !response_json.contains("output") || !response_json.at("output").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI Responses API returned an invalid response object" });
            }
            return response.body;
        }

        static std::string SendOpenAiInputTokenCount(const Config& cfg, const public_api::HttpExecutor& executor,
            const nlohmann::json& body, const std::string_view target)
        {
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
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("object")
                || response_json.at("object") != "response.input_tokens" || !response_json.contains("input_tokens")
                || !response_json.at("input_tokens").is_number_integer()
                || response_json.at("input_tokens").get<std::int64_t>() < 0)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible input token count returned an invalid response object" });
            }
            return response.body;
        }

        std::string CountOpenAiResponseInputTokens(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            if (cfg.llm.backend_name != "llama-cpp"
                || (!cfg.llm.api_path.empty() && cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/responses/input_tokens"
                    && cfg.llm.api_path != "/responses/input_tokens") || !body.is_object()
                || !body.contains("model") || !body.at("model").is_string() || body.at("model").get<std::string>().empty()
                || !body.contains("input") || (!body.at("input").is_string() && !body.at("input").is_array()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp Responses input token count requires model and string or array input" });
            }
            const std::string target{ cfg.llm.api_path == "/responses/input_tokens"
                ? "/responses/input_tokens" : "/v1/responses/input_tokens" };
            return SendOpenAiInputTokenCount(cfg, executor, body, target);
        }

        std::string CountOpenAiChatCompletionInputTokens(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            if (cfg.llm.backend_name != "llama-cpp"
                || (!cfg.llm.api_path.empty() && cfg.llm.api_path != "/"
                    && cfg.llm.api_path != "/v1/chat/completions/input_tokens"
                    && cfg.llm.api_path != "/chat/completions/input_tokens")
                || !body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("messages")
                || !body.at("messages").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp chat-completion input token count requires model and messages array" });
            }
            const std::string target{ cfg.llm.api_path == "/chat/completions/input_tokens"
                ? "/chat/completions/input_tokens" : "/v1/chat/completions/input_tokens" };
            return SendOpenAiInputTokenCount(cfg, executor, body, target);
        }

        std::string CreateOllamaResponse(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.backend_name != "ollama")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama Responses requires the ollama backend" });
            }
            return CreateOpenAiResponse(cfg, executor);
        }

        std::string CompactOllamaResponse(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            if (cfg.llm.backend_name != "ollama" || !body.is_object()
                || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty()
                || !body.contains("input") || (!body.at("input").is_string() && !body.at("input").is_array())
                || (body.contains("stream") && (!body.at("stream").is_boolean() || body.at("stream").get<bool>()))
                || body.contains("previous_response_id") || body.contains("conversation"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama Responses compaction requires a stateless model/input request with stream disabled" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/responses/compact", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            const auto is_non_negative_integer = [](const nlohmann::json& value)
            {
                return value.is_number_unsigned() || (value.is_number_integer() && value.get<std::int64_t>() >= 0);
            };
            const bool valid_usage{ response_json.is_object() && response_json.contains("usage")
                && (response_json.at("usage").is_null() || (response_json.at("usage").is_object()
                    && response_json.at("usage").contains("input_tokens")
                    && is_non_negative_integer(response_json.at("usage").at("input_tokens"))
                    && response_json.at("usage").contains("output_tokens")
                    && is_non_negative_integer(response_json.at("usage").at("output_tokens"))
                    && response_json.at("usage").contains("total_tokens")
                    && is_non_negative_integer(response_json.at("usage").at("total_tokens"))
                    && response_json.at("usage").at("input_tokens").get<std::uint64_t>()
                        <= response_json.at("usage").at("total_tokens").get<std::uint64_t>()
                    && response_json.at("usage").at("output_tokens").get<std::uint64_t>()
                        == response_json.at("usage").at("total_tokens").get<std::uint64_t>()
                            - response_json.at("usage").at("input_tokens").get<std::uint64_t>())) };
            if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
                || response_json.at("id").get_ref<const std::string&>().empty()
                || !response_json.contains("object") || response_json.at("object") != "response.compaction"
                || !response_json.contains("created_at") || !is_non_negative_integer(response_json.at("created_at"))
                || !response_json.contains("output") || !response_json.at("output").is_array()
                || response_json.at("output").size() != 1 || !response_json.at("output").front().is_object()
                || !response_json.at("output").front().contains("type")
                || !response_json.at("output").front().at("type").is_string()
                || response_json.at("output").front().at("type") != "compaction"
                || !response_json.at("output").front().contains("encrypted_content")
                || !response_json.at("output").front().at("encrypted_content").is_string()
                || response_json.at("output").front().at("encrypted_content").get_ref<const std::string&>().empty()
                || !valid_usage)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama Responses compaction returned an invalid response object" });
            }
            return response.body;
        }

        public_api::HttpStreamResponseData CreateOpenAiResponseStream(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array())
                || !body.contains("stream") || !body.at("stream").is_boolean() || !body.at("stream").get<bool>())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI Responses streaming requires model, string or array input, and stream:true" });
            }
            if (cfg.llm.backend_name == "ollama" && (body.contains("previous_response_id") || body.contains("conversation")))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama Responses supports stateless requests; previous_response_id and conversation are unsupported" });
            }
            if (!executor || !handler) throw std::invalid_argument{ "OpenAI Responses stream executor and handler are required" };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            const std::string target{ (cfg.llm.backend_name == "llama-cpp" || cfg.llm.backend_name == "koboldcpp")
                && cfg.llm.api_path == "/responses"
                ? "/responses" : "/v1/responses" };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            OpenAiResponsesSseState stream_state;
            const public_api::HttpStreamHandler validating_handler{ [&stream_state, &handler](const std::string_view chunk)
            {
                stream_state.event_buffer.append(chunk);
                ConsumeOpenAiResponsesSseEvents(stream_state, false);
                const bool keep_streaming{ handler(chunk) };
                if (!keep_streaming) stream_state.consumer_cancelled = true;
                return keep_streaming;
            } };
            const public_api::HttpStreamResponseData response{ executor(request, validating_handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
            if (response.content_type.find("text/event-stream") == std::string::npos)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI Responses streaming API did not return text/event-stream" });
            }
            ConsumeOpenAiResponsesSseEvents(stream_state, true);
            if (!stream_state.consumer_cancelled && !stream_state.saw_terminal_event)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI Responses SSE stream ended without a terminal event" });
            }
            if (stream_state.saw_error_event)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI Responses stream reported a failed, incomplete, or error event" });
            }
            return response;
        }

        std::string CreateOpenAiResponse(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            if (body.is_object() && body.contains("stream") && body.at("stream").is_boolean() && body.at("stream").get<bool>())
            {
                CreateOpenAiResponseStream(cfg, stream_executor, handler);
                return {};
            }
            return CreateOpenAiResponse(cfg, executor);
        }

        std::string CreateOllamaResponse(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            if (cfg.llm.backend_name != "ollama")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama Responses requires the ollama backend" });
            }
            return CreateOpenAiResponse(cfg, executor, stream_executor, handler);
        }

        std::string CreateLmstudioDecision(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/decisions", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("answers") || !response_json.at("answers").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Decisions API returned an invalid response object" });
            }
            return response.body;
        }

        std::string CreateVllmDecision(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.backend_name != "vllm" || !executor)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Decisions requires the vllm backend and an HTTP executor" });
            }
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array())
                || !body.contains("questions") || !body.at("questions").is_array()
                || body.at("questions").empty() || body.at("questions").size() > 64
                || (body.contains("safety_identifier") && !body.at("safety_identifier").is_string())
                || (body.contains("joint") && !body.at("joint").is_boolean()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Decisions requires a model, text input, 1 to 64 questions, and valid optional fields" });
            }
            if (body.at("input").is_array())
            {
                for (const nlohmann::json& message : body.at("input"))
                {
                    if (!message.is_object() || !message.contains("role") || message.at("role") != "user"
                        || !message.contains("content")
                        || (!message.at("content").is_string() && !message.at("content").is_array()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM Decisions input messages require user role and string or input_text content" });
                    }
                    if (message.at("content").is_array())
                    {
                        for (const nlohmann::json& part : message.at("content"))
                        {
                            if (!part.is_object() || !part.contains("type") || part.at("type") != "input_text"
                                || !part.contains("text") || !part.at("text").is_string())
                            {
                                hermit::ThrowException(CommandLineException{} << error_info::Description{
                                    "vLLM Decisions input content parts must be input_text objects with string text" });
                            }
                        }
                    }
                }
            }
            const auto is_text_instruction{ [](const nlohmann::json& instructions)
            {
                if (instructions.is_string()) return true;
                return instructions.is_array() && !instructions.empty()
                    && std::all_of(instructions.begin(), instructions.end(), [](const nlohmann::json& part)
                        { return part.is_object() && part.contains("type") && part.at("type") == "input_text"
                            && part.contains("text") && part.at("text").is_string(); });
            } };
            for (const nlohmann::json& question : body.at("questions"))
            {
                if (!question.is_object() || !question.contains("type") || !question.at("type").is_string()
                    || !question.contains("instructions") || !is_text_instruction(question.at("instructions"))
                    || (question.contains("name") && !question.at("name").is_null() && !question.at("name").is_string()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Decisions questions require a supported type, string instructions, and an optional string name" });
                }
                const std::string& type{ question.at("type").get_ref<const std::string&>() };
                if (type == "predicate") continue;
                if (type == "choice")
                {
                    if (!question.contains("choices") || !question.at("choices").is_array()
                        || question.at("choices").size() < 2 || question.at("choices").size() > 255
                        || std::any_of(question.at("choices").begin(), question.at("choices").end(), [](const nlohmann::json& choice)
                            { return !choice.is_object() || !choice.contains("value")
                                || (!choice.at("value").is_string() && !choice.at("value").is_boolean()); }))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM Decisions choice questions require 2 to 255 choices with string or boolean values" });
                    }
                    continue;
                }
                if (type == "score")
                {
                    if (!question.contains("levels") || !question.at("levels").is_array()
                        || question.at("levels").size() < 2 || question.at("levels").size() > 10
                        || std::any_of(question.at("levels").begin(), question.at("levels").end(), [](const nlohmann::json& level)
                            { return !level.is_object() || !level.contains("label") || !level.at("label").is_string()
                                || (level.contains("description") && !level.at("description").is_string()); }))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM Decisions score questions require 2 to 10 labeled levels" });
                    }
                    continue;
                }
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Decisions question type must be predicate, choice, or score" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/decisions", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("answers") || !response_json.at("answers").is_array()
                || response_json.at("answers").size() != body.at("questions").size()
                || (response_json.contains("usage") && !response_json.at("usage").is_object()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Decisions API response must contain one answer per question and optional object usage" });
            }
            for (const nlohmann::json& answer : response_json.at("answers"))
            {
                if (!answer.is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Decisions API answers must be objects" });
                }
            }
            return response.body;
        }

        std::string CreateAnthropicMessages(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            ValidateAnthropicMessagesRequest(body, cfg.llm.backend_name != "text-generation-webui", true, false);
            if (cfg.llm.backend_name == "ollama") ValidateOllamaAnthropicMessagesRequest(body);
            if (body.value("stream", false))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Anthropic Messages streaming requires the streaming executor" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/messages", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            AddAnthropicMessagesAuthentication(request, cfg);
            AddAnthropicMessagesHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
                || response_json.at("id").get<std::string>().empty()
                || !response_json.contains("type") || response_json.at("type") != "message"
                || !response_json.contains("role") || response_json.at("role") != "assistant"
                || !response_json.contains("content") || !response_json.at("content").is_array()
                || !response_json.contains("model") || !response_json.at("model").is_string()
                || response_json.at("model").get<std::string>().empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Anthropic Messages API returned an invalid response object" });
            }
            if (cfg.llm.backend_name == "ollama") ValidateOllamaAnthropicMessagesResponse(response_json);
            if (cfg.llm.backend_name == "text-generation-webui") ValidateTgAnthropicMessagesResponse(response_json);
            return response.body;
        }

        std::string CreateAnthropicMessages(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            if (body.is_object() && body.contains("stream") && body.at("stream").is_boolean() && body.at("stream").get<bool>())
            {
                ValidateAnthropicMessagesRequest(body, cfg.llm.backend_name != "text-generation-webui", true, false);
                if (cfg.llm.backend_name == "ollama") ValidateOllamaAnthropicMessagesRequest(body);
                if (!stream_executor || !handler) throw std::invalid_argument{ "Anthropic Messages stream executor and handler are required" };
                public_api::HttpTransportOptions options;
                options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
                options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
                public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                    cfg.backend_connection.host, cfg.backend_connection.port, "/v1/messages", body.dump(), std::move(options)) };
                request.content_type = "application/json";
                AddAnthropicMessagesAuthentication(request, cfg);
                AddAnthropicMessagesHeaders(cfg, request);
                AnthropicSseState stream_state;
                std::string event_buffer;
                const public_api::HttpStreamHandler forwarding_handler{ cfg.llm.backend_name == "text-generation-webui"
                    ? public_api::HttpStreamHandler{ [&handler, &stream_state, &event_buffer](std::string_view chunk)
                    {
                        event_buffer.append(chunk);
                        std::size_t line_ending{};
                        while ((line_ending = event_buffer.find("\r\n")) != std::string::npos)
                            event_buffer.replace(line_ending, 2, "\n");
                        ConsumeTgAnthropicSseEvents(event_buffer, stream_state, false);
                        const bool keep_streaming{ handler(chunk) };
                        stream_state.consumer_cancelled = !keep_streaming;
                        return keep_streaming;
                    } }
                    : handler };
                const public_api::HttpStreamResponseData response{ stream_executor(request, forwarding_handler) };
                public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
                if (response.content_type.find("text/event-stream") == std::string::npos)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic Messages streaming API did not return text/event-stream" });
                }
                if (cfg.llm.backend_name == "text-generation-webui" && !stream_state.consumer_cancelled)
                {
                    ConsumeTgAnthropicSseEvents(event_buffer, stream_state, true);
                    if (!stream_state.saw_error && !stream_state.saw_message_stop)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic stream ended before message_stop" });
                }
                return {};
            }
            return CreateAnthropicMessages(cfg, executor);
        }

        std::string CountAnthropicMessageTokens(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            ValidateAnthropicMessagesRequest(body, true, false, true);

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/messages/count_tokens", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("input_tokens")
                || !response_json.at("input_tokens").is_number_integer()
                || response_json.at("input_tokens").get<std::int64_t>() < 0
                || (response_json.contains("context_management") && !response_json.at("context_management").is_object()
                    && !response_json.at("context_management").is_null())
                || (response_json.contains("context_management") && response_json.at("context_management").is_object()
                    && response_json.at("context_management").contains("original_input_tokens")
                    && (!response_json.at("context_management").at("original_input_tokens").is_number_integer()
                        || response_json.at("context_management").at("original_input_tokens").get<std::int64_t>() < 0)))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Anthropic count_tokens API returned an invalid response object" });
            }
            return response.body;
        }

        std::string CreateLmstudioSystemOne(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/systemone", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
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

        std::string CreateOllamaSystemOne(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.backend_name != "ollama" || !executor)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama System One requires the ollama backend and an HTTP executor" });
            }
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            const bool valid_state{ body.is_object() && body.contains("state")
                && ((body.at("state").is_string() && !body.at("state").get_ref<const std::string&>().empty())
                    || body.at("state").is_object() || body.at("state").is_array()) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !valid_state
                || !body.contains("questions") || !body.at("questions").is_object()
                || body.at("questions").empty() || body.at("questions").size() > 64
                || (body.contains("images") && (!body.at("images").is_array()
                    || std::any_of(body.at("images").begin(), body.at("images").end(), [](const auto& image)
                        { return !image.is_string(); })))
                || (body.contains("keep_alive") && !body.at("keep_alive").is_string()
                    && !body.at("keep_alive").is_number_integer())
                || body.contains("stream") || body.contains("tools"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama System One requires model, non-empty string/object/array state, 1 to 64 questions, optional base64 images and keep_alive; streaming and tools are unsupported" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (question_id.empty() || !question.is_object() || !question.contains("type")
                    || !question.at("type").is_string()
                    || (question.at("type") != "choice" && question.at("type") != "noul" && question.at("type") != "score")
                    || (question.contains("instructions") && !question.at("instructions").is_string()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama System One questions require an ID, supported type, and optional string instructions" });
                }
                if (question.at("type") == "choice")
                {
                    bool valid_criteria{ question.contains("criteria") && question.at("criteria").is_object()
                        && question.at("criteria").size() >= 2 && question.at("criteria").size() <= 26 };
                    if (valid_criteria)
                    {
                        for (const auto& [criterion_name, description] : question.at("criteria").items())
                        {
                            static_cast<void>(criterion_name);
                            valid_criteria = valid_criteria && description.is_string();
                        }
                    }
                    if (!valid_criteria)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama System One choice questions require 2 to 26 named string criteria" });
                    }
                }
                else if (question.at("type") == "score"
                    && (!question.contains("criteria") || !question.at("criteria").is_array()
                        || question.at("criteria").size() < 2 || question.at("criteria").size() > 10
                        || std::any_of(question.at("criteria").begin(), question.at("criteria").end(), [](const auto& criterion)
                            { return !criterion.is_string(); })))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama System One score questions require 2 to 10 string criteria" });
                }
                else if (question.at("type") == "noul" && question.contains("criteria"))
                {
                    bool valid_criteria{ question.at("criteria").is_object() };
                    if (valid_criteria)
                    {
                        for (const auto& [criterion_name, description] : question.at("criteria").items())
                        {
                            valid_criteria = valid_criteria && (criterion_name == "true" || criterion_name == "false")
                                && description.is_string();
                        }
                    }
                    if (!valid_criteria)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama System One noul criteria must be an object with string true/false descriptions" });
                    }
                }
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/systemone", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("model") || !response_json.at("model").is_string()
                || response_json.at("model") != body.at("model")
                || !response_json.contains("answers") || !response_json.at("answers").is_object()
                || !response_json.contains("usage") || !response_json.at("usage").is_object()
                || !response_json.at("usage").contains("input_tokens") || !response_json.at("usage").at("input_tokens").is_number_integer()
                || response_json.at("usage").at("input_tokens").get<std::int64_t>() < 0
                || !response_json.at("usage").contains("output_tokens") || !response_json.at("usage").at("output_tokens").is_number_integer()
                || response_json.at("usage").at("output_tokens").get<std::int64_t>() < 0)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama System One API returned an invalid response object" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                static_cast<void>(question);
                if (!response_json.at("answers").contains(question_id)
                    || !response_json.at("answers").at(question_id).is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama System One response is missing an answer for question: " + question_id });
                }
            }
            return response.body;
        }

        std::string CreateVllmSystemOne(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.backend_name != "vllm" || !executor)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM System One requires the vllm backend and an HTTP executor" });
            }
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !body.contains("state")
                || !body.contains("questions") || !body.at("questions").is_object()
                || body.at("questions").empty() || body.at("questions").size() > 64
                || (body.contains("joint") && !body.at("joint").is_boolean())
                || (body.contains("cache_salt") && !body.at("cache_salt").is_string()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM System One requires model, state, and 1 to 64 questions with valid optional fields" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (question_id.empty() || !question.is_object() || !question.contains("type")
                    || !question.at("type").is_string()
                    || (question.at("type") != "choice" && question.at("type") != "noul" && question.at("type") != "score")
                    || (question.contains("instructions") && !question.at("instructions").is_string()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM System One questions require an ID, supported type, and optional string instructions" });
                }
                if (question.at("type") == "choice")
                {
                    bool valid_criteria{ question.contains("criteria") && question.at("criteria").is_object()
                        && !question.at("criteria").empty() && question.at("criteria").size() <= 255 };
                    if (valid_criteria)
                    {
                        for (const auto& [criterion_name, description] : question.at("criteria").items())
                        {
                            static_cast<void>(criterion_name);
                            valid_criteria = valid_criteria && (description.is_null() || description.is_string());
                        }
                    }
                    if (!valid_criteria)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM System One choice questions require 1 to 255 named criteria with string or null descriptions" });
                    }
                }
                else if (question.at("type") == "score")
                {
                    if (!question.contains("criteria") || !question.at("criteria").is_array()
                        || question.at("criteria").size() < 2 || question.at("criteria").size() > 10
                        || std::any_of(question.at("criteria").begin(), question.at("criteria").end(), [](const auto& criterion)
                            { return !criterion.is_string(); }))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM System One score questions require 2 to 10 string criteria" });
                    }
                }
                else
                {
                    bool valid_criteria{ !question.contains("criteria") || question.at("criteria").is_null()
                        || question.at("criteria").is_object() };
                    if (valid_criteria && question.contains("criteria") && question.at("criteria").is_object())
                    {
                        for (const auto& [criterion_name, description] : question.at("criteria").items())
                        {
                            valid_criteria = valid_criteria && (criterion_name == "true" || criterion_name == "false")
                                && description.is_string();
                        }
                    }
                    if (!valid_criteria)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM System One noul criteria must be null or an object with string true/false descriptions" });
                    }
                }
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/systemone", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("answers") || !response_json.at("answers").is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM System One API returned an invalid response object" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (!response_json.at("answers").contains(question_id) || !response_json.at("answers").at(question_id).is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM System One response is missing an answer for question: " + question_id });
                }
            }
            return response.body;
        }

    } // namespace llm
} // namespace hermit
