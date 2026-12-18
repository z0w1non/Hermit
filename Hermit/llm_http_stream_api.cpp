#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "json_object_keys_internal.hpp"
#include "token_usage_internal.hpp"
#include "stream_buffer_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        using internal::BuildApiRequestData;
        using internal::ValidateVllmTranscriptionEvent;

        static bool IsVllmAudioTranscriptionTarget(const Config& cfg)
        {
            if (cfg.llm.backend_name != "vllm") return false;
            const std::string& path{ cfg.llm.api_path };
            const std::size_t query_position{ path.find('?') };
            const std::string_view path_only{ path.data(), query_position == std::string::npos ? path.size() : query_position };
            return path_only == "/v1/audio/transcriptions";
        }

        static bool IsOpenAiCompletionStreamTarget(const Config& cfg, bool& is_chat_completion)
        {
            if (cfg.llm.backend_name != "text-generation-webui" && cfg.llm.backend_name != "vllm"
                && cfg.llm.backend_name != "ollama" && cfg.llm.backend_name != "lm-studio"
                && cfg.llm.backend_name != "llama-cpp" && cfg.llm.backend_name != "koboldcpp") return false;
            const std::string& path{ cfg.llm.api_path };
            const std::size_t query_position{ path.find('?') };
            const std::string_view path_only{ path.data(), query_position == std::string::npos ? path.size() : query_position };
            if (path_only == "/v1/completions"
                || (cfg.llm.backend_name == "llama-cpp" && path_only == "/completions")
                || (cfg.llm.backend_name == "lm-studio" && path_only == "/api/v0/completions"))
            {
                is_chat_completion = false;
                return true;
            }
            if (path_only == "/v1/chat/completions"
                || (cfg.llm.backend_name == "koboldcpp" && path_only == "/chat/completions")
                || (cfg.llm.backend_name == "llama-cpp" && path_only == "/chat/completions")
                || (cfg.llm.backend_name == "lm-studio" && path_only == "/api/v0/chat/completions"))
            {
                is_chat_completion = true;
                return true;
            }
            return false;
        }

        static bool IsLlamaCppRouterModelsStreamTarget(const Config& cfg)
        {
            if (cfg.llm.backend_name != "llama-cpp") return false;
            const std::string& path{ cfg.llm.api_path };
            const std::size_t query_position{ path.find('?') };
            const std::string_view path_only{ path.data(), query_position == std::string::npos ? path.size() : query_position };
            return path_only == "/models/sse";
        }

        static void ValidateLlamaCppRouterModelsSseEvent(std::string_view event)
        {
            std::string data;
            std::size_t line_start{};
            while (line_start <= event.size())
            {
                const std::size_t line_end{ event.find('\n', line_start) };
                const std::size_t line_size{ (line_end == std::string_view::npos ? event.size() : line_end) - line_start };
                std::string_view line{ event.substr(line_start, line_size) };
                if (line.ends_with('\r')) line.remove_suffix(1);
                if (line.starts_with("data:"))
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
            nlohmann::json payload;
            try { payload = hermit::internal::ParseJsonWithUniqueKeys(data); }
            catch (const std::invalid_argument&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp router model stream requires unique JSON keys and at most 128 nesting levels" });
            }
            if (!payload.is_object() || !payload.contains("model") || !payload.at("model").is_string()
                || !payload.contains("event") || !payload.at("event").is_string()
                || (payload.contains("data") && !payload.at("data").is_object()
                    && !payload.at("data").is_null()))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp router model SSE data must contain a string model and event, with optional object data" });
        }

        static void ConsumeLlamaCppRouterModelsSseEvents(std::string& event_buffer, std::size_t& scanned, bool flush)
        {
            internal::ConsumeStreamFrames(event_buffer, scanned, [&](std::string_view frame)
            {
                ValidateLlamaCppRouterModelsSseEvent(frame);
            });
            if (flush && !event_buffer.empty())
            {
                ValidateLlamaCppRouterModelsSseEvent(event_buffer);
                event_buffer.clear();
            }
        }

        static void ValidateOpenAiCompletionStreamRequest(const public_api::HttpRequestData& request,
            bool& include_usage, bool& continuous_usage_stats, bool supports_continuous_usage_stats,
            bool rejects_continuous_usage_stats)
        {
            if (request.method != public_api::HttpMethod::kPost || !internal::IsJsonResponseContentType(request.content_type))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible completion streaming requires a JSON POST request" });
            nlohmann::json body;
            try { body = hermit::internal::ParseJsonWithUniqueKeys(request.body); }
            catch (const std::invalid_argument&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible completion streaming requires unique JSON keys and at most 128 nesting levels" });
            }
            if (!body.is_object() || !body.contains("stream") || !body.at("stream").is_boolean()
                || !body.at("stream").get<bool>()
                || (body.contains("stream_options") && !body.at("stream_options").is_object()))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible completion streaming requires stream:true and an optional stream_options object" });
            if (!body.contains("stream_options")) return;
            const nlohmann::json& stream_options{ body.at("stream_options") };
            if ((stream_options.contains("include_usage") && !stream_options.at("include_usage").is_boolean()
                    && !stream_options.at("include_usage").is_null())
                || (stream_options.contains("continuous_usage_stats")
                    && !stream_options.at("continuous_usage_stats").is_boolean()
                    && !stream_options.at("continuous_usage_stats").is_null()))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible stream_options include_usage and continuous_usage_stats must be booleans or null" });
            include_usage = stream_options.contains("include_usage") && stream_options.at("include_usage").is_boolean()
                && stream_options.at("include_usage").get<bool>();
            const bool requested_continuous_usage_stats{ stream_options.contains("continuous_usage_stats")
                && stream_options.at("continuous_usage_stats").is_boolean()
                && stream_options.at("continuous_usage_stats").get<bool>() };
            if (rejects_continuous_usage_stats && requested_continuous_usage_stats)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible continuous_usage_stats is not supported by this backend" });
            continuous_usage_stats = supports_continuous_usage_stats && include_usage
                && requested_continuous_usage_stats;
        }

        static void ValidateOpenAiUsage(const nlohmann::json& usage)
        {
            if (!usage.is_object() || !usage.contains("prompt_tokens") || !usage.at("prompt_tokens").is_number_integer()
                || usage.at("prompt_tokens") < 0 || !usage.contains("completion_tokens")
                || !usage.at("completion_tokens").is_number_integer() || usage.at("completion_tokens") < 0
                || !usage.contains("total_tokens") || !usage.at("total_tokens").is_number_integer()
                || usage.at("total_tokens") < 0)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible streaming usage must contain consistent non-negative prompt, completion, and total token counts" });
            const std::uint64_t prompt_tokens{ usage.at("prompt_tokens").get<std::uint64_t>() };
            const std::uint64_t completion_tokens{ usage.at("completion_tokens").get<std::uint64_t>() };
            const std::uint64_t total_tokens{ usage.at("total_tokens").get<std::uint64_t>() };
            if (prompt_tokens > std::numeric_limits<std::uint64_t>::max() - completion_tokens
                || total_tokens != prompt_tokens + completion_tokens)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible streaming usage must contain consistent non-negative prompt, completion, and total token counts" });
            try
            {
                internal::ParseOpenAiTokenUsage(usage);
            }
            catch (const std::invalid_argument&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible streaming token details are invalid" });
            }
        }

        static void ValidateOpenAiChatDelta(const nlohmann::json& delta)
        {
            if ((delta.contains("content") && !delta.at("content").is_string() && !delta.at("content").is_null())
                || (delta.contains("refusal") && !delta.at("refusal").is_null() && !delta.at("refusal").is_string())
                || (delta.contains("role") && !delta.at("role").is_null() && (!delta.at("role").is_string()
                    || delta.at("role").get_ref<const std::string&>().empty()))
                || (delta.contains("name") && (!delta.at("name").is_string()
                    || delta.at("name").get_ref<const std::string&>().empty())))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible chat stream delta content/refusal/role/name fields have invalid types" });
            if (delta.contains("tool_calls") && !delta.at("tool_calls").is_null())
            {
                if (!delta.at("tool_calls").is_array())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenAI-compatible chat stream delta tool_calls must be an array" });
                std::unordered_set<std::uint64_t> tool_indexes;
                for (const nlohmann::json& tool_call : delta.at("tool_calls"))
                {
                    if (!tool_call.is_object() || !tool_call.contains("index")
                        || !tool_call.at("index").is_number_integer() || tool_call.at("index") < 0
                        || (tool_call.contains("id") && !tool_call.at("id").is_null() && (!tool_call.at("id").is_string() || tool_call.at("id").get<std::string>().empty()))
                        || (tool_call.contains("type") && !tool_call.at("type").is_null() && (!tool_call.at("type").is_string() || tool_call.at("type") != "function"))
                        || (tool_call.contains("function") && !tool_call.at("function").is_null() && !tool_call.at("function").is_object()))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "OpenAI-compatible chat stream tool call requires a non-negative index and valid optional id, type, and function fields" });
                    if (!tool_indexes.insert(tool_call.at("index").get<std::uint64_t>()).second)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "OpenAI-compatible chat stream delta contains duplicate tool call indexes" });
                    if (tool_call.contains("function") && !tool_call.at("function").is_null())
                    {
                        const nlohmann::json& function{ tool_call.at("function") };
                        if ((function.contains("name") && !function.at("name").is_null() && (!function.at("name").is_string() || function.at("name").get<std::string>().empty()))
                            || (function.contains("arguments") && !function.at("arguments").is_null() && !function.at("arguments").is_string()))
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "OpenAI-compatible chat stream tool function name and argument fragments must be strings" });
                    }
                }
            }
            if (delta.contains("function_call") && !delta.at("function_call").is_null())
            {
                const nlohmann::json& function_call{ delta.at("function_call") };
                if (!function_call.is_object()
                    || (function_call.contains("name") && !function_call.at("name").is_null() && (!function_call.at("name").is_string() || function_call.at("name").get<std::string>().empty()))
                    || (function_call.contains("arguments") && !function_call.at("arguments").is_null() && !function_call.at("arguments").is_string()))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenAI-compatible chat stream legacy function_call name and argument fragments must be strings" });
            }
        }

        static void ValidateOpenAiCompletionSseEvent(std::string_view event, bool is_chat_completion,
            bool include_usage, bool continuous_usage_stats, bool recognize_kc_error,
            bool& saw_usage, bool& saw_done, bool& saw_kc_error, std::string* completion_text = nullptr)
        {
            std::string data;
            std::size_t line_start{};
            while (line_start <= event.size())
            {
                const std::size_t line_end{ event.find('\n', line_start) };
                const std::size_t line_size{ (line_end == std::string_view::npos ? event.size() : line_end) - line_start };
                std::string_view line{ event.substr(line_start, line_size) };
                if (line.ends_with('\r')) line.remove_suffix(1);
                if (line.starts_with("data:"))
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
            if (saw_done)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible completion stream emitted data after its [DONE] terminator" });
            if (data == "[DONE]")
            {
                if (include_usage && !saw_usage && !saw_kc_error)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "stream_options.include_usage requires a final usage chunk before [DONE]" });
                saw_done = true;
                return;
            }
            if (saw_usage)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible completion stream emitted data after its final usage chunk" });
            nlohmann::json chunk;
            try { chunk = hermit::internal::ParseJsonWithUniqueKeys(data); }
            catch (const std::invalid_argument&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible completion SSE data requires unique JSON keys and at most 128 nesting levels" });
            }
            if (recognize_kc_error && chunk.is_object() && chunk.contains("error"))
            {
                if (!chunk.at("error").is_object())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp OpenAI streaming error data must contain an error object" });
                saw_kc_error = true;
                return;
            }
            if (!chunk.is_object() || !chunk.contains("choices") || !chunk.at("choices").is_array())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible completion SSE data must contain a choices array" });
            const bool has_usage{ chunk.contains("usage") && !chunk.at("usage").is_null() };
            if (has_usage)
            {
                ValidateOpenAiUsage(chunk.at("usage"));
            }
            const nlohmann::json& choices{ chunk.at("choices") };
            if (choices.empty() && !has_usage)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible completion stream may emit an empty choices array only for a usage chunk" });
            if (choices.empty()) saw_usage = true;
            if (continuous_usage_stats && !has_usage)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "stream_options.continuous_usage_stats requires usage on each stream chunk" });
            std::unordered_set<std::uint64_t> choice_indexes;
            for (const nlohmann::json& choice : choices)
            {
                const bool has_index{ choice.is_object() && choice.contains("index") && choice.at("index").is_number_integer()
                    && choice.at("index") >= 0 };
                const bool has_finish_reason{ !choice.is_object() || !choice.contains("finish_reason")
                    || choice.at("finish_reason").is_null() || choice.at("finish_reason").is_string() };
                const bool has_delta{ choice.is_object() && choice.contains(is_chat_completion ? "delta" : "text")
                    && (is_chat_completion ? choice.at("delta").is_object() : choice.at("text").is_string()) };
                if (!has_index || !has_finish_reason || !has_delta)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        is_chat_completion
                            ? "OpenAI-compatible chat completion stream choice requires a non-negative index, delta object, and optional string finish_reason"
                            : "OpenAI-compatible completion stream choice requires a non-negative index, text string, and optional string finish_reason" });
                if (!choice_indexes.insert(choice.at("index").get<std::uint64_t>()).second)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenAI-compatible completion stream chunk contains duplicate choice indexes" });
                if (is_chat_completion) ValidateOpenAiChatDelta(choice.at("delta"));
                else if (completion_text && choice.at("index") == 0)
                    completion_text->append(choice.at("text").get_ref<const std::string&>());
                if (recognize_kc_error && choice.contains("finish_reason")
                    && choice.at("finish_reason") == "error") saw_kc_error = true;
            }
        }

        static void ConsumeOpenAiCompletionStreamEvents(std::string& event_buffer, std::size_t& scanned, bool is_chat_completion,
            bool include_usage, bool continuous_usage_stats, bool recognize_kc_error,
            bool& saw_usage, bool& saw_done, bool& saw_kc_error, bool flush, std::string* completion_text = nullptr)
        {
            internal::ConsumeStreamFrames(event_buffer, scanned, [&](std::string_view frame)
            {
                ValidateOpenAiCompletionSseEvent(frame,
                    is_chat_completion, include_usage, continuous_usage_stats, recognize_kc_error,
                    saw_usage, saw_done, saw_kc_error, completion_text);
            });
            if (flush && !event_buffer.empty())
            {
                ValidateOpenAiCompletionSseEvent(event_buffer, is_chat_completion,
                    include_usage, continuous_usage_stats, recognize_kc_error,
                    saw_usage, saw_done, saw_kc_error, completion_text);
                event_buffer.clear();
            }
        }

        public_api::HttpStreamResponseData internal::StreamOpenAiChatCompletionRequest(
            const public_api::HttpRequestData& request, const public_api::HttpStreamExecutor& executor,
            const public_api::HttpStreamHandler& handler, const bool include_usage,
            const bool continuous_usage_stats)
        {
            if (!executor || !handler)
                throw std::invalid_argument{ "OpenAI chat completion stream executor and handler are required" };
            if (request.method != public_api::HttpMethod::kPost)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI chat completion streaming requires an HTTP POST request" });

            std::string event_buffer;
            std::size_t scanned{};
            bool saw_usage{};
            bool saw_done{};
            bool saw_error{};
            const public_api::HttpStreamHandler validating_handler{ [&handler, &event_buffer, &scanned, include_usage,
                continuous_usage_stats, &saw_usage, &saw_done, &saw_error](std::string_view chunk)
            {
                internal::FeedStreamChunks(event_buffer, chunk, [&](std::size_t previous_size)
                {
                    internal::NormalizeAppendedStreamLineEndings(event_buffer, previous_size, &scanned);
                    ConsumeOpenAiCompletionStreamEvents(event_buffer, scanned, true, include_usage,
                        continuous_usage_stats, false, saw_usage, saw_done, saw_error, false);
                    return true;
                });
                return handler(chunk);
            } };

            const public_api::HttpStreamResponseData response{ executor(request, validating_handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
            if (response.stopped_by_handler) return response;
            if (!internal::IsEventStreamContentType(response.content_type))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI chat completion streaming response must use text/event-stream" });
            ConsumeOpenAiCompletionStreamEvents(event_buffer, scanned, true, include_usage,
                continuous_usage_stats, false, saw_usage, saw_done, saw_error, true);
            if (!saw_done)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI chat completion stream ended without its [DONE] terminator" });
            return response;
        }

        std::string internal::StreamOpenAiCompletionRequest(const public_api::HttpRequestData& request,
            const public_api::HttpStreamExecutor& executor)
        {
            if (!executor) throw std::invalid_argument{ "OpenAI completion stream executor is required" };
            bool include_usage{};
            bool continuous_usage_stats{};
            ValidateOpenAiCompletionStreamRequest(request, include_usage, continuous_usage_stats, false, true);

            std::string event_buffer;
            std::size_t scanned{};
            std::string completion_text;
            bool saw_usage{};
            bool saw_done{};
            bool saw_error{};
            const public_api::HttpStreamHandler validating_handler{ [&event_buffer, &scanned, &completion_text, include_usage,
                continuous_usage_stats, &saw_usage, &saw_done, &saw_error](std::string_view chunk)
            {
                internal::FeedStreamChunks(event_buffer, chunk, [&](std::size_t previous_size)
                {
                    internal::NormalizeAppendedStreamLineEndings(event_buffer, previous_size, &scanned);
                    ConsumeOpenAiCompletionStreamEvents(event_buffer, scanned, false, include_usage,
                        continuous_usage_stats, false, saw_usage, saw_done, saw_error, false, &completion_text);
                    return true;
                });
                return true;
            } };

            const public_api::HttpStreamResponseData response{ executor(request, validating_handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
            if (response.stopped_by_handler) return completion_text;
            if (!internal::IsEventStreamContentType(response.content_type))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI completion streaming response must use text/event-stream" });
            ConsumeOpenAiCompletionStreamEvents(event_buffer, scanned, false, include_usage,
                continuous_usage_stats, false, saw_usage, saw_done, saw_error, true, &completion_text);
            if (!saw_done)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI completion stream ended without its [DONE] terminator" });
            return completion_text;
        }

        public_api::HttpStreamResponseData StreamApiRequest(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            return StreamApiRequest(cfg, executor, handler, reader);
        }

        public_api::HttpStreamResponseData StreamApiRequest(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler,
            const filesystem::FileReader& reader)
        {
            if (!executor || !handler) throw std::invalid_argument{ "backend-api stream executor and handler are required" };
            const public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader) };
            std::string event_buffer;
            std::size_t scanned{};
            bool is_chat_completion{};
            const bool is_openai_completion{ IsOpenAiCompletionStreamTarget(cfg, is_chat_completion) };
            const bool supports_continuous_usage_stats{ cfg.llm.backend_name == "vllm" };
            const bool rejects_continuous_usage_stats{ cfg.llm.backend_name == "text-generation-webui"
                || cfg.llm.backend_name == "lm-studio" || cfg.llm.backend_name == "ollama" };
            bool include_usage{};
            bool continuous_usage_stats{};
            bool saw_usage{};
            bool saw_done{};
            bool saw_kc_error{};
            const bool is_llama_cpp_router_models_stream{ IsLlamaCppRouterModelsStreamTarget(cfg) };
            if (is_openai_completion)
                ValidateOpenAiCompletionStreamRequest(request, include_usage, continuous_usage_stats,
                    supports_continuous_usage_stats, rejects_continuous_usage_stats);
            if (is_llama_cpp_router_models_stream && request.method != public_api::HttpMethod::kGet)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp router model event streaming requires GET /models/sse" });
            const public_api::HttpStreamHandler forwarding_handler{ is_openai_completion
                ? public_api::HttpStreamHandler{ [&handler, &event_buffer, &scanned, is_chat_completion, &include_usage,
                    &continuous_usage_stats, &saw_usage, &saw_done, &saw_kc_error,
                    recognize_kc_error = cfg.llm.backend_name == "koboldcpp"](std::string_view chunk)
                {
                    internal::FeedStreamChunks(event_buffer, chunk, [&](std::size_t previous_size)
                    {
                        internal::NormalizeAppendedStreamLineEndings(event_buffer, previous_size, &scanned);
                        ConsumeOpenAiCompletionStreamEvents(event_buffer, scanned, is_chat_completion,
                            include_usage, continuous_usage_stats, recognize_kc_error,
                            saw_usage, saw_done, saw_kc_error, false);
                        return true;
                    });
                    return handler(chunk);
                } }
                : is_llama_cpp_router_models_stream
                ? public_api::HttpStreamHandler{ [&handler, &event_buffer, &scanned](std::string_view chunk)
                {
                    internal::FeedStreamChunks(event_buffer, chunk, [&](std::size_t previous_size)
                    {
                        internal::NormalizeAppendedStreamLineEndings(event_buffer, previous_size, &scanned);
                        ConsumeLlamaCppRouterModelsSseEvents(event_buffer, scanned, false);
                        return true;
                    });
                    return handler(chunk);
                } }
                : IsVllmAudioTranscriptionTarget(cfg)
                ? public_api::HttpStreamHandler{ [&handler, &event_buffer, &scanned](std::string_view chunk)
                {
                    internal::FeedStreamChunks(event_buffer, chunk, [&](std::size_t previous_size)
                    {
                        internal::NormalizeAppendedStreamLineEndings(event_buffer, previous_size, &scanned);
                        internal::ConsumeStreamFrames(event_buffer, scanned, [&](std::string_view frame)
                        {
                            ValidateVllmTranscriptionEvent(frame);
                        });
                        return true;
                    });
                    return handler(chunk);
                } }
                : handler };
            const public_api::HttpStreamResponseData response{ executor(request, forwarding_handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
            if (response.stopped_by_handler) return response;
            if (is_openai_completion)
            {
                if (!internal::IsEventStreamContentType(response.content_type))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenAI-compatible completion streaming response must use text/event-stream" });
                ConsumeOpenAiCompletionStreamEvents(event_buffer, scanned, is_chat_completion,
                    include_usage, continuous_usage_stats, cfg.llm.backend_name == "koboldcpp",
                    saw_usage, saw_done, saw_kc_error, true);
                if (!saw_done && !saw_kc_error)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenAI-compatible completion stream ended without its [DONE] terminator" });
                if (cfg.llm.backend_name == "koboldcpp" && saw_kc_error)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp reported a generation error in the OpenAI-compatible stream" });
            }
            else if (is_llama_cpp_router_models_stream)
            {
                if (!internal::IsEventStreamContentType(response.content_type))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp router model stream response must use text/event-stream" });
                ConsumeLlamaCppRouterModelsSseEvents(event_buffer, scanned, true);
            }
            else if (!event_buffer.empty()) ValidateVllmTranscriptionEvent(event_buffer);
            return response;
        }

    }
}
