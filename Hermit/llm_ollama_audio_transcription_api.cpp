#include <algorithm>
#include <cctype>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "generation_json_internal.hpp"
#include "llm_audio_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "stream_buffer_internal.hpp"
#include "public_http_api.hpp"

namespace hermit::llm
{
    using internal::BuildAudioRequestData;
    using internal::IsJsonResponseContentType;
    using internal::ValidateAudioJsonResponse;
    static std::string CreateOllamaSpeechRequest(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader, std::string_view target)
    {
        if (!executor) throw std::invalid_argument{ "Ollama speech HTTP executor is required" };
        const nlohmann::json options = internal::ParseGenerationJson(cfg.llm.api_options.empty() ? "{}" : cfg.llm.api_options);
        if (!options.is_object() || options.contains("file") || options.contains("model"))
            throw std::invalid_argument{ "Ollama speech --request-json must be an object without file or model" };
        if (options.contains("timestamp_granularities"))
            throw std::invalid_argument{ "Ollama speech does not support timestamp_granularities" };
        if (options.contains("stream") && (!options.at("stream").is_boolean() || options.at("stream").get<bool>()))
            throw std::invalid_argument{ "Ollama typed speech operations require stream:false; use backend-api stream for SSE" };
        if (options.contains("response_format") && (!options.at("response_format").is_string()
            || (options.at("response_format") != "json" && options.at("response_format") != "text"
                && options.at("response_format") != "verbose_json")))
            throw std::invalid_argument{ "Ollama speech response_format must be json, text, or verbose_json" };

        const public_api::HttpRequestData request{ BuildAudioRequestData(cfg, reader, target) };
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (IsJsonResponseContentType(response.content_type)) ValidateAudioJsonResponse(response.body);
        return response.body;
    }

    std::string TranscribeOllamaAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        return CreateOllamaSpeechRequest(cfg, executor, reader, "/v1/audio/transcriptions");
    }

    enum class OllamaTranscriptionEvent { kIgnored, kData, kDone, kTerminator };

    static OllamaTranscriptionEvent ValidateOllamaTranscriptionEvent(std::string_view event_block)
    {
        std::string data;
        std::size_t line_start{};
        while (line_start <= event_block.size())
        {
            const std::size_t line_end{ event_block.find('\n', line_start) };
            const std::string_view line{ event_block.data() + line_start,
                (line_end == std::string_view::npos ? event_block.size() : line_end) - line_start };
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
        if (data.empty()) return OllamaTranscriptionEvent::kIgnored;
        if (data == "[DONE]") return OllamaTranscriptionEvent::kTerminator;
        const nlohmann::json event = internal::ParseStreamJson(data);
        if (!event.is_object() || !event.contains("type") || !event.at("type").is_string())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama transcription stream event requires a string type" });
        if (event.contains("error") || event.at("type") == "error")
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama transcription stream returned an error event" });
        const std::string& type{ event.at("type").get_ref<const std::string&>() };
        if (type == "transcript.text.delta"
            && (!event.contains("delta") || !event.at("delta").is_string()))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama transcript delta event requires string delta" });
        if (type == "transcript.text.done")
        {
            if (!event.contains("text") || !event.at("text").is_string()
                || (event.contains("usage") && !event.at("usage").is_object()))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama transcript done event requires string text and object optional usage" });
            return OllamaTranscriptionEvent::kDone;
        }
        return OllamaTranscriptionEvent::kData;
    }

    static bool StreamOllamaAudioRequest(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler, std::string_view target)
    {
        if (!executor || !stream_executor || !handler)
            throw std::invalid_argument{ "Ollama audio HTTP executors and stream handler are required" };
        const nlohmann::json options = internal::ParseGenerationJson(cfg.llm.api_options.empty() ? "{}" : cfg.llm.api_options);
        if (!options.is_object())
            throw std::invalid_argument{ "Ollama audio --request-json must be a JSON object" };
        if (options.contains("stream") && !options.at("stream").is_boolean())
            throw std::invalid_argument{ "Ollama audio stream option must be a boolean" };
        if (!options.contains("stream") || !options.at("stream").get<bool>())
        {
            const std::string response{ CreateOllamaSpeechRequest(cfg, executor, reader, target) };
            handler(response);
            return false;
        }

        const public_api::HttpRequestData request{ BuildAudioRequestData(cfg, reader, target) };
        std::string event_buffer;
        std::size_t scanned{};
        bool saw_done_event{};
        bool saw_terminator{};
        const auto consume_event{ [&saw_done_event, &saw_terminator](std::string_view frame)
        {
            const auto event{ ValidateOllamaTranscriptionEvent(frame) };
            if (event == OllamaTranscriptionEvent::kIgnored) return;
            if (saw_terminator || (saw_done_event && event != OllamaTranscriptionEvent::kTerminator)
                || (!saw_done_event && event == OllamaTranscriptionEvent::kTerminator))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama transcription stream has an invalid terminal event sequence" });
            if (event == OllamaTranscriptionEvent::kDone) saw_done_event = true;
            if (event == OllamaTranscriptionEvent::kTerminator) saw_terminator = true;
        } };
        const public_api::HttpStreamHandler validating_handler{ [&handler, &event_buffer, &scanned, &consume_event](std::string_view chunk)
        {
            internal::FeedStreamChunks(event_buffer, chunk, [&](std::size_t previous_size)
            {
                internal::NormalizeAppendedStreamLineEndings(event_buffer, previous_size, &scanned);
                internal::ConsumeStreamFrames(event_buffer, scanned, [&](std::string_view frame)
                {
                    consume_event(frame);
                });
                return true;
            });
            return handler(chunk);
        } };
        const public_api::HttpStreamResponseData response{ stream_executor(request, validating_handler) };
        public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
        if (response.stopped_by_handler) return true;
        if (!internal::IsEventStreamContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama audio streaming response must use text/event-stream" });
        if (!event_buffer.empty())
        {
            consume_event(event_buffer);
        }
        if (!saw_done_event)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama audio stream ended without transcript.text.done" });
        return true;
    }

    std::string TranslateOllamaAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        return CreateOllamaSpeechRequest(cfg, executor, reader, "/v1/audio/translations");
    }

    bool TranscribeOllamaAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler)
    {
        return StreamOllamaAudioRequest(cfg, executor, stream_executor, reader, handler,
            "/v1/audio/transcriptions");
    }

    bool TranslateOllamaAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler)
    {
        return StreamOllamaAudioRequest(cfg, executor, stream_executor, reader, handler,
            "/v1/audio/translations");
    }


}
