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
                bool require_max_tokens, bool allow_empty_messages)
            {
                if (!body.is_object()
                    || (require_model && (!body.contains("model") || !body.at("model").is_string()
                        || body.at("model").get_ref<const std::string&>().empty()))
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

                const nlohmann::json value = internal::ParseStreamJson(data);
                if (!value.is_object() || !value.contains("type") || !value.at("type").is_string())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI Anthropic stream data must contain an event type" });
                const std::string& type{ value.at("type").get_ref<const std::string&>() };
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
                    if (!message.contains("id") || !message.at("id").is_string() || message.at("id").get_ref<const std::string&>().empty()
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
                    const std::string& block_type{ block.at("type").get_ref<const std::string&>() };
                    if ((block_type == "text" && (!block.contains("text") || !block.at("text").is_string()))
                        || (block_type == "thinking" && (!block.contains("thinking") || !block.at("thinking").is_string()))
                        || (block_type == "tool_use" && (!block.contains("id") || !block.at("id").is_string()
                            || block.at("id").get_ref<const std::string&>().empty() || !block.contains("name")
                            || !block.at("name").is_string() || block.at("name").get_ref<const std::string&>().empty()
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

        void ConsumeTgAnthropicSseEvents(std::string& event_buffer, std::size_t& scanned, AnthropicSseState& state, bool flush)
            {
            internal::ConsumeStreamFrames(event_buffer, scanned, [&](std::string_view frame)
                {
                    ValidateTgAnthropicSseEvent(state, frame);
                });
                if (flush && !event_buffer.empty())
                {
                    ValidateTgAnthropicSseEvent(state, event_buffer);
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
            return response.body;
        }

        std::string CreateAnthropicMessages(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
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
                std::size_t scanned{};
                const public_api::HttpStreamHandler forwarding_handler{ cfg.llm.backend_name == "text-generation-webui"
                    ? public_api::HttpStreamHandler{ [&handler, &stream_state, &event_buffer, &scanned](std::string_view chunk)
                    {
                        internal::FeedStreamChunks(event_buffer, chunk, [&](std::size_t previous_size)
                        {
                            internal::NormalizeAppendedStreamLineEndings(event_buffer, previous_size, &scanned);
                            ConsumeTgAnthropicSseEvents(event_buffer, scanned, stream_state, false);
                            return true;
                        });
                        const bool keep_streaming{ handler(chunk) };
                        stream_state.consumer_cancelled = !keep_streaming;
                        return keep_streaming;
                    } }
                    : handler };
                const public_api::HttpStreamResponseData response{ stream_executor(request, forwarding_handler) };
                public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
                if (response.stopped_by_handler) return {};
                if (!internal::IsEventStreamContentType(response.content_type))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic Messages streaming API did not return text/event-stream" });
                }
                if (cfg.llm.backend_name == "text-generation-webui" && !stream_state.consumer_cancelled)
                {
                    ConsumeTgAnthropicSseEvents(event_buffer, scanned, stream_state, true);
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
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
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
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("input_tokens")
                || !IsNonnegativeTokenCount(response_json.at("input_tokens"))
                || (response_json.contains("context_management") && !response_json.at("context_management").is_object()
                    && !response_json.at("context_management").is_null())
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
