#include <chrono>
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

    } // namespace llm
} // namespace hermit
