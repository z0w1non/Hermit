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
#include "generation_json_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "stream_buffer_internal.hpp"
#include "public_http_api.hpp"
#include "vllm_cache_salt_internal.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {
            bool IsNonnegativeTokenCount(const nlohmann::json& value)
            {
                return value.is_number_unsigned() || (value.is_number_integer() && value.get<std::int64_t>() >= 0);
            }

            void ValidateAnthropicMessagesRequest(const nlohmann::json& body, bool require_model,
                bool require_max_tokens, bool allow_empty_messages, bool allow_null_stream = false, bool allow_system_role = false)
            {
                if (!body.is_object()
                    || (require_model && (!body.contains("model") || !body.at("model").is_string()
                        || body.at("model").get_ref<const std::string&>().empty()))
                    || (require_max_tokens && (!body.contains("max_tokens") || !body.at("max_tokens").is_number_integer()
                        || (body.at("max_tokens").is_number_unsigned()
                            ? body.at("max_tokens").get<std::uint64_t>() == 0
                            : body.at("max_tokens").get<std::int64_t>() <= 0)))
                    || !body.contains("messages") || !body.at("messages").is_array()
                    || (!allow_empty_messages && body.at("messages").empty()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic Messages requires a messages array; model and positive max_tokens are required by this operation" });
                }
                for (const nlohmann::json& message : body.at("messages"))
                {
                    if (!message.is_object() || !message.contains("role") || !message.at("role").is_string()
                        || (message.at("role") != "user" && message.at("role") != "assistant"
                            && !(allow_system_role && message.at("role") == "system"))
                        || !message.contains("content") || (!message.at("content").is_string() && !message.at("content").is_array()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic Messages entries require a supported role and string or array content" });
                    }
                    if (allow_system_role && message.at("role") != "system" && message.at("content").is_array()
                        && std::any_of(message.at("content").begin(), message.at("content").end(), [](const auto& block)
                        {
                            return block.is_object() && block.contains("type")
                                && (block.at("type") == "tool_addition" || block.at("type") == "tool_removal");
                        }))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM tool changes require a system message" });
                }
                if (body.contains("stream") && !body.at("stream").is_boolean()
                    && !(allow_null_stream && body.at("stream").is_null()))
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

            void ValidateVllmAnthropicMessagesRequest(const nlohmann::json& body, bool count_tokens = false)
            {
                const auto invalid = []()
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Invalid vLLM Anthropic Messages tool or thinking configuration" });
                };
                const auto nullable_type = [&body](const char* key, const auto& predicate)
                {
                    return !body.contains(key) || body.at(key).is_null() || predicate(body.at(key));
                };
                const auto string = [](const auto& v) { return v.is_string(); };
                const auto object = [](const auto& v) { return v.is_object(); };
                const auto boolean = [](const auto& v) { return v.is_boolean(); };
                const auto number = [](const auto& v) { return v.is_number(); };
                for (const char* key : { "temperature", "top_p" }) if (!nullable_type(key, number)) invalid();
                for (const char* key : { "return_mm_kwargs", "watermarking" }) if (!nullable_type(key, boolean)) invalid();
                for (const char* key : { "output_config", "metadata", "kv_transfer_params", "ec_transfer_params", "vllm_xargs", "chat_template_kwargs" })
                    if (!nullable_type(key, object)) invalid();
                if (!nullable_type("top_k", [](const auto& v) { return v.is_number_integer(); })
                    || !nullable_type("system", [](const auto& v) { return v.is_string() || v.is_array(); })) invalid();
                if (body.contains("min_tokens") && !body.at("min_tokens").is_number_integer()) invalid();
                if (body.contains("mm_payload") && body.at("mm_payload") != "tensors"
                    && body.at("mm_payload") != "metadata" && body.at("mm_payload") != "none") invalid();
                if (body.contains("system") && body.at("system").is_array())
                    for (const auto& block : body.at("system"))
                        if (!block.is_object() || !block.contains("type") || !string(block.at("type"))
                            || (block.at("type") != "text" && block.at("type") != "image" && block.at("type") != "tool_use"
                                && block.at("type") != "tool_result" && block.at("type") != "tool_reference"
                                && block.at("type") != "thinking" && block.at("type") != "redacted_thinking")) invalid();
                for (const auto& message : body.at("messages"))
                {
                    if (!message.at("content").is_array()) continue;
                    for (const auto& block : message.at("content"))
                    {
                        if (!block.is_object() || !block.contains("type")) invalid();
                        const auto& type = block.at("type");
                        if (type == "text" || type == "image" || type == "tool_use" || type == "tool_result"
                            || type == "tool_reference" || type == "thinking" || type == "redacted_thinking") continue;
                        if ((type != "tool_addition" && type != "tool_removal") || message.at("role") != "system"
                            || !block.contains("tool") || !block.at("tool").is_object() || !block.at("tool").contains("type")) invalid();
                        const auto& tool = block.at("tool");
                        if (tool.at("type") == "tool_reference")
                        {
                            if (!tool.contains("name") || !string(tool.at("name"))) invalid();
                        }
                        else if (type == "tool_addition" && tool.at("type") == "tool_definition")
                        {
                            if (!tool.contains("definition") || !tool.at("definition").is_object()) invalid();
                            const auto& definition = tool.at("definition");
                            if (!definition.contains("name") || !string(definition.at("name"))
                                || !definition.contains("input_schema") || !object(definition.at("input_schema"))) invalid();
                        }
                        else invalid();
                    }
                }
                if (body.contains("output_config") && !body.at("output_config").is_null())
                {
                    const auto& output = body.at("output_config");
                    if (output.contains("effort") && !output.at("effort").is_null())
                    {
                        const auto& effort = output.at("effort");
                        if (effort != "low" && effort != "medium" && effort != "high" && effort != "xhigh" && effort != "max") invalid();
                    }
                    if (output.contains("format") && !output.at("format").is_null())
                    {
                        const auto& format = output.at("format");
                        if (!format.is_object() || !format.contains("type") || format.at("type") != "json_schema"
                            || (format.contains("schema") && !format.at("schema").is_null() && !object(format.at("schema")))) invalid();
                    }
                }
                if (body.contains("tools") && !body.at("tools").is_null())
                {
                    const auto& tools = body.at("tools");
                    if (!tools.is_array()) invalid();
                    for (const auto& tool : tools)
                    {
                        if (!tool.is_object() || !tool.contains("name") || !tool.at("name").is_string()
                            || !tool.contains("input_schema") || !tool.at("input_schema").is_object()
                            || (tool.contains("type") && !tool.at("type").is_null() && tool.at("type") != "custom")
                            || (tool.contains("description") && !tool.at("description").is_null() && !string(tool.at("description")))
                            || (tool.contains("strict") && !tool.at("strict").is_null() && !boolean(tool.at("strict")))
                            || (tool.contains("defer_loading") && !tool.at("defer_loading").is_null() && !boolean(tool.at("defer_loading")))) invalid();
                    }
                }
                if (body.contains("tool_choice") && !body.at("tool_choice").is_null())
                {
                    const auto& choice = body.at("tool_choice");
                    if (!choice.is_object() || !choice.contains("type") || !choice.at("type").is_string()) invalid();
                    const auto& type = choice.at("type");
                    if (type != "auto" && type != "any" && type != "tool" && type != "none") invalid();
                    if (type == "tool" && (!choice.contains("name") || !choice.at("name").is_string()
                        || choice.at("name").get_ref<const std::string&>().empty())) invalid();
                    if ((choice.contains("name") && !choice.at("name").is_null() && !string(choice.at("name")))
                        || (choice.contains("disable_parallel_tool_use") && !choice.at("disable_parallel_tool_use").is_null()
                            && !boolean(choice.at("disable_parallel_tool_use")))) invalid();
                }
                if (body.contains("thinking") && !body.at("thinking").is_null())
                {
                    const auto& thinking = body.at("thinking");
                    if (!thinking.is_object() || !thinking.contains("type")) invalid();
                    const auto& type = thinking.at("type");
                    if (type != "enabled" && type != "disabled" && type != "adaptive" && type != "between_tools") invalid();
                    if (type != "disabled" && type != "between_tools" && thinking.contains("display")
                        && !thinking.at("display").is_null() && thinking.at("display") != "summarized"
                        && thinking.at("display") != "omitted" && thinking.at("display") != "updates") invalid();
                    if (type == "enabled")
                    {
                        if (!thinking.contains("budget_tokens") || !thinking.at("budget_tokens").is_number_integer()
                            || (!thinking.at("budget_tokens").is_number_unsigned() && thinking.at("budget_tokens").get<std::int64_t>() < 1024)
                            || thinking.at("budget_tokens").get<std::uint64_t>() < 1024) invalid();
                        const bool remote_decode = body.contains("kv_transfer_params") && body.at("kv_transfer_params").is_object()
                            && body.at("kv_transfer_params").contains("do_remote_decode")
                            && body.at("kv_transfer_params").at("do_remote_decode") == true;
                        if (!count_tokens && !remote_decode
                            && thinking.at("budget_tokens").get<std::uint64_t>() >= body.at("max_tokens").get<std::uint64_t>()) invalid();
                    }
                }
                if (body.contains("cache_salt") && !internal::IsValidVllmCacheSalt(body.at("cache_salt")))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Invalid vLLM cache_salt" });
                if (body.contains("stop_sequences") && !body.at("stop_sequences").is_null())
                {
                    const auto& stops = body.at("stop_sequences");
                    if (!stops.is_array() || stops.size() > 4
                        || !std::all_of(stops.begin(), stops.end(), [](const auto& value) { return value.is_string(); }))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM Anthropic stop_sequences must contain at most four strings" });
                }
            }

            void ValidateTgAnthropicRequestOptions(const nlohmann::json& body)
            {
                const auto nullable_type = [&body](const char* key, const auto& predicate)
                {
                    return !body.contains(key) || body.at(key).is_null() || predicate(body.at(key));
                };
                const auto string = [](const auto& v) { return v.is_string(); };
                const auto number = [](const auto& v) { return v.is_number(); };
                const auto object = [](const auto& v) { return v.is_object(); };
                const auto array_of = [](const auto& v, const auto& predicate)
                {
                    return v.is_array() && std::all_of(v.begin(), v.end(), predicate);
                };
                if (!nullable_type("model", string) || !nullable_type("temperature", number)
                    || !nullable_type("top_p", number) || !nullable_type("tool_choice", object)
                    || !nullable_type("thinking", object) || !nullable_type("metadata", object)
                    || !nullable_type("system", [](const auto& v) { return v.is_string() || v.is_array(); }))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI Anthropic Messages contains invalid option types" });
                if (!nullable_type("stop_sequences", [&](const auto& v) { return array_of(v, string); })
                    || !nullable_type("tools", [&](const auto& v) { return array_of(v, object); }))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI Anthropic Messages stop_sequences and tools must be typed arrays" });
                const auto has_string = [](const auto& v, const char* key)
                {
                    return v.is_object() && v.contains(key) && v.at(key).is_string();
                };
                const auto text_block = [&has_string](const auto& v)
                {
                    return has_string(v, "type") && v.at("type") == "text" && has_string(v, "text");
                };
                const auto valid_block = [&](const auto& block, bool assistant)
                {
                    if (!has_string(block, "type")) return false;
                    const auto& type = block.at("type");
                    if (type == "text") return text_block(block);
                    if (type == "thinking") return has_string(block, "thinking");
                    if (assistant && type == "tool_use")
                        return has_string(block, "id") && has_string(block, "name")
                            && block.contains("input") && block.at("input").is_object();
                    if (!assistant && type == "image")
                    {
                        if (!block.contains("source")) return false;
                        const auto& source = block.at("source");
                        return has_string(source, "type") && source.at("type") == "base64"
                            && has_string(source, "data") && (!source.contains("media_type") || has_string(source, "media_type"));
                    }
                    if (!assistant && type == "tool_result")
                        return has_string(block, "tool_use_id") && block.contains("content")
                            && (block.at("content").is_string() || array_of(block.at("content"), text_block));
                    return false;
                };
                if (body.contains("system") && body.at("system").is_array()
                    && !array_of(body.at("system"), text_block))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI Anthropic system blocks must contain text" });
                for (const auto& message : body.at("messages"))
                {
                    const auto& content = message.at("content");
                    if (content.is_array() && !array_of(content, [&](const auto& block)
                        { return valid_block(block, message.at("role") == "assistant"); }))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic message contains an invalid or unsupported content block" });
                }
                if (body.contains("tools") && body.at("tools").is_array())
                    for (const auto& tool : body.at("tools"))
                        if (!has_string(tool, "name") || tool.at("name").get_ref<const std::string&>().empty()
                            || (tool.contains("description") && !has_string(tool, "description"))
                            || (tool.contains("input_schema") && !tool.at("input_schema").is_object()))
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "Text Generation Web UI Anthropic tool definition is invalid" });
                if (body.contains("tool_choice") && body.at("tool_choice").is_object())
                {
                    const auto& choice = body.at("tool_choice");
                    if (!has_string(choice, "type") || (choice.at("type") != "auto" && choice.at("type") != "any"
                        && choice.at("type") != "none" && choice.at("type") != "tool")
                        || (choice.at("type") == "tool" && (!has_string(choice, "name")
                            || choice.at("name").get_ref<const std::string&>().empty())))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Text Generation Web UI Anthropic tool_choice is invalid" });
                }
            }

            void ValidateOllamaAnthropicMessagesResponse(const nlohmann::json& response)
            {
                if (!response.contains("stop_reason") || !response.at("stop_reason").is_string()
                    || (response.at("stop_reason") != "end_turn" && response.at("stop_reason") != "max_tokens"
                        && response.at("stop_reason") != "tool_use" && response.at("stop_reason") != "stop_sequence")
                    || !response.contains("usage") || !response.at("usage").is_object()
                    || !response.at("usage").contains("input_tokens") || !IsNonnegativeTokenCount(response.at("usage").at("input_tokens"))
                    || !response.at("usage").contains("output_tokens") || !IsNonnegativeTokenCount(response.at("usage").at("output_tokens")))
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
                    const std::string& type{ block.at("type").get_ref<const std::string&>() };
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

            void ValidateCompatibleAnthropicMessagesResponse(const nlohmann::json& response, bool vllm)
            {
                const auto count_field = [](const nlohmann::json& value, const char* key)
                {
                    return value.is_object() && value.contains(key) && IsNonnegativeTokenCount(value.at(key));
                };
                bool valid{ (!response.contains("stop_reason") || response.at("stop_reason").is_string()
                        || (vllm && response.at("stop_reason").is_null()))
                    && (!response.contains("stop_sequence") || response.at("stop_sequence").is_null()
                        || response.at("stop_sequence").is_string())
                    && (!response.contains("usage") || (vllm && response.at("usage").is_null()) || (count_field(response.at("usage"), "input_tokens")
                        && count_field(response.at("usage"), "output_tokens"))) };
                if (vllm && response.contains("stop_reason") && !response.at("stop_reason").is_null())
                {
                    const auto& reason = response.at("stop_reason");
                    valid = valid && (reason == "end_turn" || reason == "max_tokens"
                        || reason == "stop_sequence" || reason == "tool_use");
                }
                for (const auto& block : response.at("content"))
                {
                    const auto string_field = [&block](const char* key)
                    {
                        return block.is_object() && block.contains(key) && block.at(key).is_string();
                    };
                    if (!string_field("type")) { valid = false; break; }
                    const auto& type = block.at("type");
                    valid = valid && ((type == "text" && string_field("text"))
                        || (type == "thinking" && string_field("thinking"))
                        || (type == "tool_use" && string_field("id") && string_field("name")
                            && block.contains("input") && block.at("input").is_object()));
                }
                if (!valid)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic Messages response contains invalid content or stop metadata" });
            }

            void ValidateTgAnthropicMessagesResponse(const nlohmann::json& response)
            {
                if (!response.contains("stop_reason") || !response.at("stop_reason").is_string()
                    || !response.contains("stop_sequence")
                    || (!response.at("stop_sequence").is_null() && !response.at("stop_sequence").is_string())
                    || !response.contains("usage") || !response.at("usage").is_object()
                    || !response.at("usage").contains("input_tokens")
                    || !IsNonnegativeTokenCount(response.at("usage").at("input_tokens"))
                    || !response.at("usage").contains("output_tokens")
                    || !IsNonnegativeTokenCount(response.at("usage").at("output_tokens")))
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
                    const std::string& type{ block.at("type").get_ref<const std::string&>() };
                    if ((type == "text" && (!block.contains("text") || !block.at("text").is_string()))
                        || (type == "thinking" && (!block.contains("thinking") || !block.at("thinking").is_string()))
                        || (type == "tool_use" && (!block.contains("id") || !block.at("id").is_string()
                            || block.at("id").get_ref<const std::string&>().empty() || !block.contains("name")
                            || !block.at("name").is_string() || block.at("name").get_ref<const std::string&>().empty()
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
                std::string required_tool_name;
                bool saw_required_tool{};
                bool saw_message_start{};
                bool saw_message_delta{};
                bool saw_message_stop{};
                bool saw_error{};
                bool has_open_content_block{};
                bool consumer_cancelled{};
                std::size_t next_content_block_index{};
                std::size_t open_content_block_index{};
                std::string open_content_block_type;
                std::string tool_input_json;
                bool saw_tool_input_delta{};
            };

            void ValidateAnthropicSseEvent(AnthropicSseState& state, std::string_view event, bool allow_omitted_stop_fields)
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

                const nlohmann::json value = internal::ParseStreamJson(data);
                if (!value.is_object() || !value.contains("type") || !value.at("type").is_string())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic stream data must contain an event type" });
                const std::string& type{ value.at("type").get_ref<const std::string&>() };
                if (!event_name.empty() && event_name != type)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic SSE event name and JSON type must match" });
                if (state.saw_message_stop)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic stream emitted data after message_stop" });

                if (type == "error")
                {
                    if (state.saw_error || !value.contains("error") || !value.at("error").is_object()
                        || !value.at("error").contains("type") || !value.at("error").at("type").is_string()
                        || !value.at("error").contains("message") || !value.at("error").at("message").is_string())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic error event requires error type and message" });
                    state.saw_error = true;
                    return;
                }
                if (state.saw_error)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic stream emitted a normal event after an error" });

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
                            "Anthropic ping event is out of order" });
                }
                else if (type == "message_start")
                {
                    if (state.saw_message_start || !value.contains("message") || !value.at("message").is_object())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic message_start requires a message object" });
                    const nlohmann::json& message{ value.at("message") };
                    if (!message.contains("id") || !message.at("id").is_string() || message.at("id").get_ref<const std::string&>().empty()
                        || !message.contains("type") || message.at("type") != "message"
                        || !message.contains("role") || message.at("role") != "assistant"
                        || !message.contains("content") || !message.at("content").is_array()
                        || !message.contains("model") || !message.at("model").is_string()
                        || (!message.contains("stop_reason") ? !allow_omitted_stop_fields : !message.at("stop_reason").is_null())
                        || (!message.contains("stop_sequence") ? !allow_omitted_stop_fields : !message.at("stop_sequence").is_null())
                        || !message.contains("usage") || !has_non_negative_integer(message.at("usage"), "input_tokens")
                        || !has_non_negative_integer(message.at("usage"), "output_tokens"))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic message_start contains an invalid message" });
                    state.saw_message_start = true;
                }
                else if (type == "content_block_start")
                {
                    if (!state.saw_message_start || state.saw_message_delta || state.has_open_content_block
                        || !has_index(state.next_content_block_index) || !value.contains("content_block")
                        || !value.at("content_block").is_object())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic content_block_start is out of order or malformed" });
                    const nlohmann::json& block{ value.at("content_block") };
                    if (!block.contains("type") || !block.at("type").is_string())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic content block requires a type" });
                    const std::string& block_type{ block.at("type").get_ref<const std::string&>() };
                    if ((block_type == "text" && (!block.contains("text") || !block.at("text").is_string()))
                        || (block_type == "thinking" && (!block.contains("thinking") || !block.at("thinking").is_string()))
                        || (block_type == "tool_use" && (!block.contains("id") || !block.at("id").is_string()
                            || block.at("id").get_ref<const std::string&>().empty() || !block.contains("name")
                            || !block.at("name").is_string() || block.at("name").get_ref<const std::string&>().empty()
                            || !block.contains("input") || !block.at("input").is_object()))
                        || (block_type != "text" && block_type != "thinking" && block_type != "tool_use"))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic stream contains an unsupported or invalid content block" });
                    if (block_type == "tool_use" && block.at("name") == state.required_tool_name)
                        state.saw_required_tool = true;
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
                            "Anthropic content_block_delta is out of order or malformed" });
                    const nlohmann::json& delta{ value.at("delta") };
                    const std::string& delta_type{ delta.at("type").get_ref<const std::string&>() };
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
                            "Anthropic content_block_delta has an invalid delta" });
                    if (delta_type == "input_json_delta")
                    {
                        state.saw_tool_input_delta = true;
                        const auto& fragment = delta.at("partial_json").get_ref<const std::string&>();
                        constexpr std::size_t limit{ 16 * 1024 * 1024 };
                        if (fragment.size() > limit - state.tool_input_json.size())
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "Anthropic streamed tool input exceeds the size limit" });
                        state.tool_input_json += fragment;
                    }
                }
                else if (type == "content_block_stop")
                {
                    if (!state.has_open_content_block || !has_index(state.open_content_block_index))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic content_block_stop has no matching start" });
                    if (state.saw_tool_input_delta)
                    {
                        const auto input = internal::ParseStreamJson(state.tool_input_json);
                        if (!input.is_object())
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "Anthropic streamed tool input must be a JSON object" });
                        state.tool_input_json.clear();
                        state.saw_tool_input_delta = false;
                    }
                    state.has_open_content_block = false;
                    state.open_content_block_type.clear();
                    ++state.next_content_block_index;
                }
                else if (type == "message_delta")
                {
                    if (!state.saw_message_start || state.saw_message_delta || state.has_open_content_block
                        || !value.contains("delta") || !value.at("delta").is_object()
                        || !value.at("delta").contains("stop_reason") || !value.at("delta").at("stop_reason").is_string()
                        || (!value.at("delta").contains("stop_sequence") ? !allow_omitted_stop_fields
                            : !value.at("delta").at("stop_sequence").is_null() && !value.at("delta").at("stop_sequence").is_string())
                        || !value.contains("usage") || !has_non_negative_integer(value.at("usage"), "output_tokens"))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic message_delta is out of order or malformed" });
                    state.saw_message_delta = true;
                }
                else if (type == "message_stop")
                {
                    if (!state.saw_message_delta || state.has_open_content_block)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic message_stop requires a completed message_delta" });
                    state.saw_message_stop = true;
                }
                else
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic stream contains an unsupported event type" });
                }
            }

            void ConsumeAnthropicSseEvents(std::string& event_buffer, std::size_t& scanned, AnthropicSseState& state, bool flush, bool allow_omitted_stop_fields)
            {
                internal::ConsumeStreamFrames(event_buffer, scanned, [&](std::string_view frame)
                {
                    ValidateAnthropicSseEvent(state, frame, allow_omitted_stop_fields);
                });
                if (flush && !event_buffer.empty())
                {
                    ValidateAnthropicSseEvent(state, event_buffer, allow_omitted_stop_fields);
                    event_buffer.clear();
                }
            }

        }

        namespace
        {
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
        std::string CreateAnthropicMessages(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            ValidateAnthropicMessagesRequest(body, cfg.llm.backend_name != "text-generation-webui", true, false,
                cfg.llm.backend_name == "vllm", cfg.llm.backend_name == "vllm");
            if (cfg.llm.backend_name == "text-generation-webui") ValidateTgAnthropicRequestOptions(body);
            if (cfg.llm.backend_name == "ollama") ValidateOllamaAnthropicMessagesRequest(body);
            if (cfg.llm.backend_name == "vllm") ValidateVllmAnthropicMessagesRequest(body);
            if (body.contains("stream") && body.at("stream").is_boolean() && body.at("stream").get<bool>())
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
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
                || response_json.at("id").get_ref<const std::string&>().empty()
                || !response_json.contains("type") || response_json.at("type") != "message"
                || !response_json.contains("role") || response_json.at("role") != "assistant"
                || !response_json.contains("content") || !response_json.at("content").is_array()
                || !response_json.contains("model") || !response_json.at("model").is_string()
                || response_json.at("model").get_ref<const std::string&>().empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Anthropic Messages API returned an invalid response object" });
            }
            if (cfg.llm.backend_name == "ollama") ValidateOllamaAnthropicMessagesResponse(response_json);
            if (cfg.llm.backend_name == "text-generation-webui") ValidateTgAnthropicMessagesResponse(response_json);
            if (cfg.llm.backend_name != "ollama" && cfg.llm.backend_name != "text-generation-webui")
                ValidateCompatibleAnthropicMessagesResponse(response_json, cfg.llm.backend_name == "vllm");
            if (cfg.llm.backend_name == "vllm" && body.contains("tool_choice") && body.at("tool_choice").is_object()
                && body.at("tool_choice").value("type", "") == "tool")
            {
                const auto& name = body.at("tool_choice").at("name");
                if (std::none_of(response_json.at("content").begin(), response_json.at("content").end(), [&](const auto& block)
                    { return block.is_object() && block.contains("type") && block.at("type") == "tool_use"
                        && block.contains("name") && block.at("name") == name; }))
                    hermit::ThrowBackendResponse("Anthropic response did not return the requested tool");
            }
            return response.body;
        }

        std::string CreateAnthropicMessages(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (body.is_object() && body.contains("stream") && body.at("stream").is_boolean() && body.at("stream").get<bool>())
            {
                ValidateAnthropicMessagesRequest(body, cfg.llm.backend_name != "text-generation-webui", true, false,
                    cfg.llm.backend_name == "vllm", cfg.llm.backend_name == "vllm");
                if (cfg.llm.backend_name == "text-generation-webui") ValidateTgAnthropicRequestOptions(body);
                if (cfg.llm.backend_name == "ollama") ValidateOllamaAnthropicMessagesRequest(body);
                if (cfg.llm.backend_name == "vllm") ValidateVllmAnthropicMessagesRequest(body);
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
                if (cfg.llm.backend_name == "vllm" && body.contains("tool_choice")
                    && body.at("tool_choice").is_object() && body.at("tool_choice").value("type", "") == "tool")
                    stream_state.required_tool_name = body.at("tool_choice").at("name").get<std::string>();
                std::string event_buffer;
                std::size_t scanned{};
                const bool allow_omitted_stop_fields{ cfg.llm.backend_name != "text-generation-webui" };
                const public_api::HttpStreamHandler forwarding_handler{ [&handler, &stream_state, &event_buffer, &scanned,
                    allow_omitted_stop_fields](std::string_view chunk)
                {
                    internal::FeedStreamChunks(event_buffer, chunk, [&](std::size_t previous_size)
                    {
                        internal::NormalizeAppendedStreamLineEndings(event_buffer, previous_size, &scanned);
                        ConsumeAnthropicSseEvents(event_buffer, scanned, stream_state, false, allow_omitted_stop_fields);
                        return true;
                    });
                    const bool keep_streaming{ handler(chunk) };
                    stream_state.consumer_cancelled = !keep_streaming;
                    return keep_streaming;
                } };
                const public_api::HttpStreamResponseData response{ stream_executor(request, forwarding_handler) };
                public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
                if (response.stopped_by_handler) return {};
                if (!internal::IsEventStreamContentType(response.content_type))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic Messages streaming API did not return text/event-stream" });
                }
                if (!stream_state.consumer_cancelled)
                {
                    ConsumeAnthropicSseEvents(event_buffer, scanned, stream_state, true, allow_omitted_stop_fields);
                    if (!stream_state.saw_error && !stream_state.saw_message_stop)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic stream ended before message_stop" });
                    if (!stream_state.saw_error && !stream_state.required_tool_name.empty() && !stream_state.saw_required_tool)
                        hermit::ThrowBackendResponse("Anthropic stream did not return the requested tool");
                }
                return {};
            }
            return CreateAnthropicMessages(cfg, executor);
        }

        std::string CountAnthropicMessageTokens(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            ValidateAnthropicMessagesRequest(body, true, false, true, false, cfg.llm.backend_name == "vllm");
            if (cfg.llm.backend_name == "vllm") ValidateVllmAnthropicMessagesRequest(body, true);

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
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("input_tokens")
                || !IsNonnegativeTokenCount(response_json.at("input_tokens"))
                || (response_json.contains("context_management") && !response_json.at("context_management").is_object()
                    && !response_json.at("context_management").is_null())
                || (response_json.contains("context_management") && response_json.at("context_management").is_object()
                    && cfg.llm.backend_name == "vllm" && !response_json.at("context_management").contains("original_input_tokens"))
                || (response_json.contains("context_management") && response_json.at("context_management").is_object()
                    && response_json.at("context_management").contains("original_input_tokens")
                    && !IsNonnegativeTokenCount(response_json.at("context_management").at("original_input_tokens"))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Anthropic count_tokens API returned an invalid response object" });
            }
            return response.body;
        }

    } // namespace llm
} // namespace hermit
