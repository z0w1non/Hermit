#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "json_object_keys_internal.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "stream_buffer_internal.hpp"
#include "token_usage_internal.hpp"
#include "public_http_api.hpp"
#include "vllm_cache_salt_internal.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {
            struct OpenAiResponsesSseState
            {
                std::string event_buffer;
                std::size_t scanned{};
                bool saw_terminal_event{};
                bool saw_error_event{};
                bool consumer_cancelled{};
                std::string expected_response_id;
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
                    payload = hermit::internal::ParseJsonWithUniqueKeys(data);
                }
                catch (const std::exception&)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenAI Responses SSE data must contain valid JSON with unique keys and at most 128 nesting levels" });
                }
                if (!payload.is_object() || !payload.contains("type") || !payload.at("type").is_string()
                    || payload.at("type").get_ref<const std::string&>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenAI Responses SSE data must contain a non-empty string type" });
                }
                const std::string& type{ payload.at("type").get_ref<const std::string&>() };
                if (!state.expected_response_id.empty() && payload.contains("response")
                    && (!payload.at("response").is_object() || !payload.at("response").contains("id")
                        || payload.at("response").at("id") != state.expected_response_id))
                    hermit::ThrowBackendResponse("vLLM response stream returned an unexpected response ID");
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
                internal::ConsumeStreamFrames(state.event_buffer, state.scanned, [&](std::string_view frame)
                {
                    ValidateOpenAiResponsesSseEvent(state, frame);
                }, true);
                if (flush && !state.event_buffer.empty())
                {
                    // SSE dispatches an event only after its blank-line terminator.
                    // An unterminated trailing frame is discarded at end of stream.
                    state.event_buffer.clear();
                    state.scanned = 0;
                }
            }

        }
        std::string CreateOpenAiResponse(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (cfg.llm.backend_name == "vllm" && body.is_object() && body.contains("cache_salt")
                && !internal::IsValidVllmCacheSalt(body.at("cache_salt")))
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid vLLM cache_salt" });
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !body.contains("input")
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
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
                || !response_json.contains("output") || !response_json.at("output").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI Responses API returned an invalid response object" });
            }
            return response.body;
        }

        static std::string AccessVllmResponse(const Config& cfg, const public_api::HttpExecutor& executor, const bool cancel)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (cfg.llm.backend_name != "vllm" || (!cfg.llm.api_path.empty() && cfg.llm.api_path != "/")
                || !body.is_object() || !body.contains("response_id")
                || !body.at("response_id").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM response access requires only a response_id" });
            }
            const std::string id{ body.at("response_id").get<std::string>() };
            for (const auto& [key, value] : body.items())
            {
                if (key == "response_id") continue;
                if (!cancel && key == "starting_after" && value.is_number_integer()
                    && (value.is_number_unsigned() || value.get<std::int64_t>() >= 0)) continue;
                if (!cancel && key == "stream" && value.is_boolean() && !value.get<bool>()) continue;
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Invalid vLLM response retrieval options" });
            }
            if (body.contains("starting_after") && !body.value("stream", false))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "starting_after requires streaming response retrieval" });
            if (id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM response_id must contain only ASCII letters, digits, underscores or hyphens" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            boost::urls::url target{ "/v1/responses/" + id + (cancel ? "/cancel" : "") };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_target(), {}, std::move(options)) };
            request.method = cancel ? public_api::HttpMethod::kPost : public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json result = internal::ParseResponseJson(response.body);
            if (!result.is_object() || !result.contains("id") || result.at("id") != id
                || !result.contains("output") || !result.at("output").is_array()
                || (cancel && (!result.contains("status") || result.at("status") != "cancelled")))
            {
                hermit::ThrowBackendResponse("vLLM Responses API returned an invalid response object");
            }
            return response.body;
        }

        std::string GetVllmResponse(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            return AccessVllmResponse(cfg, executor, false);
        }

        std::string GetVllmResponse(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("stream") || !body.at("stream").is_boolean()
                || !body.at("stream").get<bool>())
                return GetVllmResponse(cfg, executor);
            if (cfg.llm.backend_name != "vllm" || (!cfg.llm.api_path.empty() && cfg.llm.api_path != "/")
                || !body.contains("response_id") || !body.at("response_id").is_string() || !stream || !handler)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM streaming retrieval requires a response_id and stream executor" });
            const auto id{ body.at("response_id").get<std::string>() };
            if (id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos)
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid response_id" });
            boost::urls::url target{ "/v1/responses/" + id };
            target.params().set("stream", "true");
            for (const auto& [key, value] : body.items())
            {
                if (key == "response_id" || key == "stream") continue;
                if (key == "starting_after" && value.is_number_integer()
                    && (value.is_number_unsigned() || value.get<std::int64_t>() >= 0))
                {
                    target.params().set("starting_after", value.dump());
                    continue;
                }
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid response retrieval option" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            auto request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                target.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            OpenAiResponsesSseState state;
            state.expected_response_id = id;
            const public_api::HttpStreamHandler validate{ [&](std::string_view chunk)
            {
                internal::FeedStreamChunks(state.event_buffer, chunk, [&](std::size_t)
                {
                    ConsumeOpenAiResponsesSseEvents(state, false);
                    return true;
                });
                const bool keep{ handler(chunk) };
                if (!keep) state.consumer_cancelled = true;
                return keep;
            } };
            const auto response{ stream(request, validate) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
            if (!internal::IsEventStreamContentType(response.content_type))
                hermit::ThrowBackendResponse("vLLM response retrieval requires an event stream");
            if (!state.consumer_cancelled && !response.stopped_by_handler)
            {
                ConsumeOpenAiResponsesSseEvents(state, true);
                if (!state.saw_terminal_event || state.saw_error_event)
                    hermit::ThrowBackendResponse("vLLM response retrieval stream ended without successful completion");
            }
            return {};
        }

        std::string CancelVllmResponse(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            return AccessVllmResponse(cfg, executor, true);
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
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("object")
                || response_json.at("object") != "response.input_tokens" || !response_json.contains("input_tokens")
                || !response_json.at("input_tokens").is_number_integer()
                || (!response_json.at("input_tokens").is_number_unsigned()
                    && response_json.at("input_tokens").get<std::int64_t>() < 0))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible input token count returned an invalid response object" });
            }
            return response.body;
        }

        std::string CountOpenAiResponseInputTokens(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (cfg.llm.backend_name != "llama-cpp"
                || (!cfg.llm.api_path.empty() && cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/responses/input_tokens"
                    && cfg.llm.api_path != "/responses/input_tokens") || !body.is_object()
                || !body.contains("model") || !body.at("model").is_string() || body.at("model").get_ref<const std::string&>().empty()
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
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (cfg.llm.backend_name != "llama-cpp"
                || (!cfg.llm.api_path.empty() && cfg.llm.api_path != "/"
                    && cfg.llm.api_path != "/v1/chat/completions/input_tokens"
                    && cfg.llm.api_path != "/chat/completions/input_tokens")
                || !body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !body.contains("messages")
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
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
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
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            const auto is_non_negative_integer = [](const nlohmann::json& value)
            {
                return value.is_number_unsigned() || (value.is_number_integer() && value.get<std::int64_t>() >= 0);
            };
            bool valid_usage{};
            if (response_json.is_object() && response_json.contains("usage"))
            {
                const auto& usage = response_json.at("usage");
                if (usage.is_null()) valid_usage = true;
                else if (usage.is_object())
                {
                    try
                    {
                        const auto counts = internal::ParseOpenAiResponsesTokenUsage(usage);
                        valid_usage = counts.input && counts.output && counts.total;
                    }
                    catch (const std::invalid_argument&) {}
                }
            }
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
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (cfg.llm.backend_name == "vllm" && body.is_object() && body.contains("cache_salt")
                && !internal::IsValidVllmCacheSalt(body.at("cache_salt")))
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid vLLM cache_salt" });
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !body.contains("input")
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
                internal::FeedStreamChunks(stream_state.event_buffer, chunk, [&](std::size_t)
                {
                    ConsumeOpenAiResponsesSseEvents(stream_state, false);
                    return true;
                });
                const bool keep_streaming{ handler(chunk) };
                if (!keep_streaming) stream_state.consumer_cancelled = true;
                return keep_streaming;
            } };
            const public_api::HttpStreamResponseData response{ executor(request, validating_handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
            if (!internal::IsEventStreamContentType(response.content_type))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI Responses streaming API did not return text/event-stream" });
            }
            if (stream_state.consumer_cancelled || response.stopped_by_handler) return response;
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
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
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
